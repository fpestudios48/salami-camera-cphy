// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10pipe.c — conversor RAW10 (Bayer RGGB) con pipeline de color completo:
 * BLC -> balance de blancos -> CCM -> gamma + curva S, con demosaico bilineal a resolucion
 * completa (no promedia canales). Sustituye al promedio 2x2/4x4 de raw10bmp/raw10jpg para fotos.
 *
 * Uso: raw10pipe in.raw out.bmp [ancho] [alto] [opciones]
 *   --black N        nivel de negro a restar (default 0)
 *   --wb R,G,B       ganancias de balance de blancos (default 1,1,1)
 *   --ccm m0..m8     matriz 3x3 en fila (default identidad)
 *   --gamma G        gamma (default 2.2)
 *   --contrast C     exponente de la curva S (default 1.0 = sin curva)
 *   --white auto|N   nivel de blanco para normalizar (default auto = p99.9)
 *   --ae             auto-exposicion: escala a p99.9 ~ 900/1023 (despues de WB)
 *   --tone FILE      curva de tono DNG (pares x,y) en vez de gamma
 *   --denoise S      filtro sigma (edge-preserving) con S en unidades RAW (0=off)
 *   --lsc FILE       ganancias de viñeteo: "cols rows" + cols*rows trios r,g,b
 *   --stats          imprime estadisticas del RAW y del pipeline
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

/* Curva de tono DNG: pares x,y normalizados; se rellena una LUT de 1024. */
static int cargar_tono(const char *path, float *lut, int n) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    float xs[512], ys[512]; int k = 0;
    while (k < 512 && fscanf(f, " %f , %f ,", &xs[k], &ys[k]) == 2) k++;
    fclose(f);
    if (k < 2) return -1;
    for (int i = 0; i < n; i++) {
        float x = (float)i / (n - 1), y;
        if (x <= xs[0]) y = ys[0];
        else if (x >= xs[k-1]) y = ys[k-1];
        else {
            int j = 1; while (j < k && xs[j] < x) j++;
            float t = (x - xs[j-1]) / (xs[j] - xs[j-1]);
            y = ys[j-1] + t * (ys[j] - ys[j-1]);
        }
        lut[i] = y;
    }
    return 0;
}

/* Filtro sigma 5x5 (preserva bordes): promedio de vecinos dentro de +-sigma. */
static void denoise_sigma(float *R, float *G, float *B, int W, int H, float sigma) {
    if (sigma <= 0) return;
    size_t n = (size_t)W * H;
    float *r2 = malloc(n*sizeof(float)), *g2 = malloc(n*sizeof(float)), *b2 = malloc(n*sizeof(float));
    if (!r2 || !g2 || !b2) return;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y*W + x;
            float cr = R[i], cg = G[i], cb = B[i];
            float sr = 0, sg = 0, sb = 0; int cnt = 0;
            for (int dy = -2; dy <= 2; dy++) {
                int yy = y + dy; if (yy < 0 || yy >= H) continue;
                for (int dx = -2; dx <= 2; dx++) {
                    int xx = x + dx; if (xx < 0 || xx >= W) continue;
                    size_t j = (size_t)yy*W + xx;
                    if (fabsf(R[j]-cr) <= sigma && fabsf(G[j]-cg) <= sigma && fabsf(B[j]-cb) <= sigma) {
                        sr += R[j]; sg += G[j]; sb += B[j]; cnt++;
                    }
                }
            }
            r2[i] = sr/cnt; g2[i] = sg/cnt; b2[i] = sb/cnt;
        }
    }
    memcpy(R, r2, n*sizeof(float)); memcpy(G, g2, n*sizeof(float)); memcpy(B, b2, n*sizeof(float));
    free(r2); free(g2); free(b2);
}

/* Ganancias LSC: "cols rows" y cols*rows trios r,g,b (1.0 = sin correccion). */
static int cargar_lsc(const char *path, int *cols, int *rows, float **gains) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    if (fscanf(f, "%d %d", cols, rows) != 2 || *cols < 1 || *rows < 1 || *cols > 256 || *rows > 256) { fclose(f); return -1; }
    size_t n = (size_t)(*cols) * (*rows) * 3;
    *gains = malloc(n * sizeof(float));
    if (!*gains) { fclose(f); return -1; }
    for (size_t i = 0; i < n; i++) if (fscanf(f, " %f", &(*gains)[i]) != 1) { fclose(f); return -1; }
    fclose(f);
    return 0;
}

static float interp2(const float *g, int cols, int rows, float fx, float fy, int ch) {
    if (fx < 0) fx = 0; if (fx > cols-1) fx = cols-1;
    if (fy < 0) fy = 0; if (fy > rows-1) fy = rows-1;
    int x0 = (int)fx, y0 = (int)fy; int x1 = x0+1 < cols ? x0+1 : x0; int y1 = y0+1 < rows ? y0+1 : y0;
    float tx = fx-x0, ty = fy-y0;
    float a = g[((size_t)y0*cols + x0)*3 + ch], b = g[((size_t)y0*cols + x1)*3 + ch];
    float c = g[((size_t)y1*cols + x0)*3 + ch], d = g[((size_t)y1*cols + x1)*3 + ch];
    return (a*(1-tx)+b*tx)*(1-ty) + (c*(1-tx)+d*tx)*ty;
}


static inline int clip(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline int bordes(int v, int max) { return v < 0 ? 0 : (v > max ? max : v); }

/* Valor RAW10 en (y,x) con BLC y coordenadas acotadas. */
static int raw_get(const uint8_t *buf, size_t bufsz, int W, int H, int y, int x, int black) {
    uint16_t px[4];
    y = bordes(y, H - 1);
    x = bordes(x, W - 1);
    size_t p = (size_t)y * W + x;
    if ((p / 4) * 5 + 5 > bufsz) return 0;
    r10_unpack(buf, bufsz, p / 4, px);
    int v = (int)px[p % 4] - black;
    return v < 0 ? 0 : v;
}

/* Demosaico bilineal RGGB a resolucion completa; resta BLC. */
static void demosaico(const uint8_t *buf, size_t bufsz, int W, int H, int black,
                      float *R, float *G, float *B) {
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int v = raw_get(buf, bufsz, W, H, y, x, black);
            float r, g, b;
            int par_y = !(y & 1), par_x = !(x & 1);
            if (par_y && par_x) {
                r = (float)v;
                g = (raw_get(buf, bufsz, W, H, y - 1, x, black) + raw_get(buf, bufsz, W, H, y + 1, x, black) +
                     raw_get(buf, bufsz, W, H, y, x - 1, black) + raw_get(buf, bufsz, W, H, y, x + 1, black)) / 4.0f;
                b = (raw_get(buf, bufsz, W, H, y - 1, x - 1, black) + raw_get(buf, bufsz, W, H, y - 1, x + 1, black) +
                     raw_get(buf, bufsz, W, H, y + 1, x - 1, black) + raw_get(buf, bufsz, W, H, y + 1, x + 1, black)) / 4.0f;
            } else if (!par_y && !par_x) {
                b = (float)v;
                g = (raw_get(buf, bufsz, W, H, y - 1, x, black) + raw_get(buf, bufsz, W, H, y + 1, x, black) +
                     raw_get(buf, bufsz, W, H, y, x - 1, black) + raw_get(buf, bufsz, W, H, y, x + 1, black)) / 4.0f;
                r = (raw_get(buf, bufsz, W, H, y - 1, x - 1, black) + raw_get(buf, bufsz, W, H, y - 1, x + 1, black) +
                     raw_get(buf, bufsz, W, H, y + 1, x - 1, black) + raw_get(buf, bufsz, W, H, y + 1, x + 1, black)) / 4.0f;
            } else {
                g = (float)v;
                if (par_y) {
                    r = (raw_get(buf, bufsz, W, H, y, x - 1, black) + raw_get(buf, bufsz, W, H, y, x + 1, black)) / 2.0f;
                    b = (raw_get(buf, bufsz, W, H, y - 1, x, black) + raw_get(buf, bufsz, W, H, y + 1, x, black)) / 2.0f;
                } else {
                    b = (raw_get(buf, bufsz, W, H, y, x - 1, black) + raw_get(buf, bufsz, W, H, y, x + 1, black)) / 2.0f;
                    r = (raw_get(buf, bufsz, W, H, y - 1, x, black) + raw_get(buf, bufsz, W, H, y + 1, x, black)) / 2.0f;
                }
            }
            size_t i = (size_t)y * W + x;
            R[i] = r; G[i] = g; B[i] = b;
        }
    }
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "uso: %s in.raw out.bmp [w] [h] [opciones]\n", argv[0]); return 2; }
    int W = 4096, H = 3072;
    int black = 0;
    float wr = 1.0f, wg = 1.0f, wb_ = 1.0f;
    float ccm[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float gamma = 2.2f, contrast = 1.0f, white = 0.0f;
    int stats = 0, ae = 0, awb = 0, wp = 0, swaprb = 0;
    float loglin = 0.0f;
    const char *tonefile = NULL, *lscfile = NULL, *csfile = NULL;
    float denoise = 0.0f;
    if (argc > 3 && argv[3][0] != '-') W = atoi(argv[3]);
    if (argc > 4 && argv[4][0] != '-') H = atoi(argv[4]);
    for (int a = 3; a < argc; a++) {
        if (!strcmp(argv[a], "--black") && a + 1 < argc) black = atoi(argv[++a]);
        else if (!strcmp(argv[a], "--wb") && a + 1 < argc) sscanf(argv[++a], "%f,%f,%f", &wr, &wg, &wb_);
        else if (!strcmp(argv[a], "--ccm") && a + 1 < argc)
            sscanf(argv[++a], "%f,%f,%f,%f,%f,%f,%f,%f,%f",
                   &ccm[0], &ccm[1], &ccm[2], &ccm[3], &ccm[4], &ccm[5], &ccm[6], &ccm[7], &ccm[8]);
        else if (!strcmp(argv[a], "--gamma") && a + 1 < argc) gamma = (float)atof(argv[++a]);
        else if (!strcmp(argv[a], "--contrast") && a + 1 < argc) contrast = (float)atof(argv[++a]);
        else if (!strcmp(argv[a], "--white") && a + 1 < argc) {
            a++;
            if (!strcmp(argv[a], "auto")) white = 0.0f;
            else white = (float)atof(argv[a]);
        } else if (!strcmp(argv[a], "--stats")) stats = 1;
        else if (!strcmp(argv[a], "--ae")) ae = 1;
        else if (!strcmp(argv[a], "--awb")) awb = 1;
        else if (!strcmp(argv[a], "--wb-white")) wp = 1;
        else if (!strcmp(argv[a], "--swaprb")) swaprb = 1;
        else if (!strcmp(argv[a], "--loglin") && a + 1 < argc) loglin = (float)atof(argv[++a]);
        else if (!strcmp(argv[a], "--tone") && a + 1 < argc) tonefile = argv[++a];
        else if (!strcmp(argv[a], "--denoise") && a + 1 < argc) denoise = (float)atof(argv[++a]);
        else if (!strcmp(argv[a], "--lsc") && a + 1 < argc) lscfile = argv[++a];
        else if (!strcmp(argv[a], "--cs") && a + 1 < argc) csfile = argv[++a];
    }
    if (W <= 1 || H <= 1 || W > 16384 || H > 16384) { fprintf(stderr, "dimensiones invalidas\n"); return 2; }
    if (!isfinite(gamma) || gamma <= 0 || !isfinite(contrast) || contrast <= 0 ||
        !isfinite(white) || (white != 0.0f && white < 1.0f)) {
        fprintf(stderr, "gamma/contrast/white fuera de rango\n");
        return 2;
    }
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "no puedo leer %s\n", argv[1]); return 1; }
    size_t esperado = (size_t)W * H * 10 / 8;
    if (bufsz < esperado) { fprintf(stderr, "tamano %zu < %zu\n", bufsz, esperado); return 1; }

    size_t npix = (size_t)W * H;
    float *R = malloc(npix * sizeof(float));
    float *G = malloc(npix * sizeof(float));
    float *B = malloc(npix * sizeof(float));
    if (!R || !G || !B) return 1;
    demosaico(buf, bufsz, W, H, black, R, G, B);
    if (swaprb) { for (size_t i = 0; i < npix; i++) { float t = R[i]; R[i] = B[i]; B[i] = t; } }
    if (loglin > 0.0f) {
        /* El sensor responde de forma logaritmica (medido): code = a + B*log2(E).
         * Se linealiza con L = 2^(code/B) - 1 antes de WB/CCM. */
        for (size_t i = 0; i < npix; i++) {
            R[i] = exp2f(R[i] / loglin) - 1.0f;
            G[i] = exp2f(G[i] / loglin) - 1.0f;
            B[i] = exp2f(B[i] / loglin) - 1.0f;
            if (R[i] < 0) R[i] = 0; if (G[i] < 0) G[i] = 0; if (B[i] < 0) B[i] = 0;
        }
        if (stats) printf("loglin B=%.1f aplicado\n", loglin);
    }

    if (denoise > 0.0f) {
        denoise_sigma(R, G, B, W, H, denoise);
        if (stats) printf("denoise sigma=%.1f aplicado\n", denoise);
    }

    if (lscfile) {
        int cols = 0, rows = 0; float *gains = NULL;
        if (cargar_lsc(lscfile, &cols, &rows, &gains) == 0) {
            for (int y = 0; y < H; y++) {
                float fy = (float)y / (H - 1) * (rows - 1);
                for (int x = 0; x < W; x++) {
                    float fx = (float)x / (W - 1) * (cols - 1);
                    size_t i = (size_t)y*W + x;
                    R[i] *= interp2(gains, cols, rows, fx, fy, 0);
                    G[i] *= interp2(gains, cols, rows, fx, fy, 1);
                    B[i] *= interp2(gains, cols, rows, fx, fy, 2);
                }
            }
            free(gains);
            if (stats) printf("lsc %dx%d aplicado\n", cols, rows);
        } else fprintf(stderr, "aviso: no puedo leer LSC %s\n", lscfile);
    }

    if (csfile) {
        /* Color shading de la EEPROM (rejilla 4x4 de respuestas R/G/B): se
         * corrige dividiendo por la respuesta relativa a G. */
        int cols = 0, rows = 0; float *cs = NULL;
        if (cargar_lsc(csfile, &cols, &rows, &cs) == 0) {
            for (int y = 0; y < H; y++) {
                float fy = (float)y / (H - 1) * (rows - 1);
                for (int x = 0; x < W; x++) {
                    float fx = (float)x / (W - 1) * (cols - 1);
                    size_t i = (size_t)y*W + x;
                    float r = interp2(cs, cols, rows, fx, fy, 0);
                    float g = interp2(cs, cols, rows, fx, fy, 1);
                    float b = interp2(cs, cols, rows, fx, fy, 2);
                    if (r > 0.01f) R[i] *= g / r;
                    if (b > 0.01f) B[i] *= g / b;
                }
            }
            free(cs);
            if (stats) printf("color shading %dx%d aplicado\n", cols, rows);
        } else fprintf(stderr, "aviso: no puedo leer color shading %s\n", csfile);
    }

    if (awb) {
        /* gray-world: iguala las medias R/G/B en el centro, ignorando saturados y negros */
        double sr = 0, sg = 0, sb = 0; long n = 0;
        int x0 = W/4, x1 = 3*W/4, y0 = H/4, y1 = 3*H/4;
        for (int y = y0; y < y1; y += 2) {
            for (int x = x0; x < x1; x += 2) {
                size_t i = (size_t)y*W + x;
                if (R[i] > 900.0f || G[i] > 900.0f || B[i] > 900.0f) continue;
                if (R[i] < 8.0f || G[i] < 8.0f || B[i] < 8.0f) continue;
                sr += R[i]; sg += G[i]; sb += B[i]; n++;
            }
        }
        if (n > 100 && sr > 0 && sb > 0) {
            wr *= (float)(sg/sr); wb_ *= (float)(sg/sb);
            if (stats) printf("awb gray-world: R=%.3f B=%.3f (n=%ld)\n", (float)(sg/sr), (float)(sg/sb), n);
        }
    }

    if (wp) {
        /* AWB por parche blanco: pixeles brillantes y poco saturados del centro
         * (el marco de la ventana es blanco) fijan las ganancias. */
        int x0 = 0, x1 = W, y0 = 0, y1 = H;
        size_t cap = 400000, m = 0; float *lum = malloc(cap*sizeof(float));
        if (lum) {
            for (int y = y0; y < y1; y += 3) for (int x = x0; x < x1; x += 3) {
                size_t i = (size_t)y*W + x;
                float l = 0.299f*R[i] + 0.587f*G[i] + 0.114f*B[i];
                if (l < 8.0f) continue;
                if (m < cap) lum[m++] = l;
            }
            qsort(lum, m, sizeof(float), r10_cmpf);
            float thr = m ? lum[(size_t)(0.85*(m-1))] : 700.0f;
            free(lum);
            double sr = 0, sg = 0, sb = 0; long n = 0;
            for (int y = y0; y < y1; y += 2) for (int x = x0; x < x1; x += 2) {
                size_t i = (size_t)y*W + x;
                float r = R[i], g = G[i], b = B[i];
                float l = 0.299f*r + 0.587f*g + 0.114f*b;
                if (l < thr) continue;
                float mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
                float mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
                if (mx < 1.0f || (mx - mn) / mx > 0.35f) continue;
                sr += r; sg += g; sb += b; n++;
            }
            if (n > 50 && sr > 0 && sb > 0) {
                wr *= (float)(sg/sr); wb_ *= (float)(sg/sb);
                if (stats) printf("wb-white: R=%.3f B=%.3f (n=%ld, thr=%.0f)\n", (float)(sg/sr), (float)(sg/sb), n, thr);
            }
        }
    }

    for (size_t i = 0; i < npix; i++) { R[i] *= wr; G[i] *= wg; B[i] *= wb_; }

    if (ae) {
        /* AE con proteccion de altas luces: p99.9 solo de pixeles no saturados
         * (luma < 1000). Asi se levantan las sombras aunque la ventana quede
         * quemada, que es lo correcto con una sola exposicion. */
        size_t paso = npix / 200000; if (!paso) paso = 1;
        float *mu = malloc(200000 * sizeof(float)); size_t k = 0;
        for (size_t i = 0; i < npix && k < 200000; i += paso) {
            float l = 0.299f*R[i] + 0.587f*G[i] + 0.114f*B[i];
            if (l < 1000.0f && l > 2.0f) mu[k++] = l;
        }
        if (k < 1000) { free(mu); white = 1023.0f; }
        else {
            qsort(mu, k, sizeof(float), r10_cmpf);
            float p = mu[(size_t)(0.999 * (k - 1))];
            float factor = (p > 1.0f) ? 950.0f / p : 1.0f;
            if (factor > 8.0f) factor = 8.0f;
            for (size_t i = 0; i < npix; i++) { R[i] *= factor; G[i] *= factor; B[i] *= factor; }
            if (stats) printf("ae factor=%.3f (p99.9 sin saturar=%.1f -> 950)\n", factor, p);
            free(mu);
            white = 1023.0f;
        }
    }

    float tonelut[1024];
    int usatono = 0;
    if (tonefile) usatono = cargar_tono(tonefile, tonelut, 1024) == 0;
    if (tonefile && !usatono) fprintf(stderr, "aviso: no puedo leer tono %s\n", tonefile);
    if (white <= 0.0f) {
        size_t paso = npix / 200000; if (!paso) paso = 1;
        float *mu = malloc(200000 * sizeof(float)); size_t k = 0;
        for (size_t i = 0; i < npix && k < 200000; i += paso)
            mu[k++] = 0.299f * R[i] + 0.587f * G[i] + 0.114f * B[i];
        qsort(mu, k, sizeof(float), r10_cmpf);
        white = mu[(size_t)(0.999 * (k ? k - 1 : 0))];
        if (white < 1.0f) white = 1023.0f;
        free(mu);
    }
    if (stats) {
        size_t sat = 0;
        for (size_t i = 0; i < npix; i++)
            if (R[i] >= 1000.0f || G[i] >= 1000.0f || B[i] >= 1000.0f) sat++;
        printf("raw %dx%d negro=%d wb=%.2f,%.2f,%.2f blanco=%.1f saturados=%.3f%%\n",
               W, H, black, wr, wg, wb_, white, 100.0 * sat / npix);
        if (white < 900.0f && white > 1.0f)
            printf("sugerencia: subir la exposicion ~%.1fx (p99.9=%.0f de 1023)\n", 1000.0f / white, white);
    }

    int fila = (W * 3 + 3) & ~3;
    size_t imgsz = (size_t)fila * H;
    unsigned char *pix = calloc(imgsz, 1);
    if (!pix) return 1;
    for (int y = 0; y < H; y++) {
        unsigned char *dst = pix + (size_t)(H - 1 - y) * fila;
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            float r = R[i] / white, g = G[i] / white, b = B[i] / white;
            float rr = ccm[0]*r + ccm[1]*g + ccm[2]*b;
            float gg = ccm[3]*r + ccm[4]*g + ccm[5]*b;
            float bb = ccm[6]*r + ccm[7]*g + ccm[8]*b;
            rr = rr < 0 ? 0 : (rr > 1 ? 1 : rr);
            gg = gg < 0 ? 0 : (gg > 1 ? 1 : gg);
            bb = bb < 0 ? 0 : (bb > 1 ? 1 : bb);
            if (usatono) {
                rr = tonelut[(int)(rr * 1023.0f)];
                gg = tonelut[(int)(gg * 1023.0f)];
                bb = tonelut[(int)(bb * 1023.0f)];
            } else {
                rr = powf(rr, 1.0f / gamma);
                gg = powf(gg, 1.0f / gamma);
                bb = powf(bb, 1.0f / gamma);
                if (contrast != 1.0f) {
                    rr = rr < 0.5f ? 0.5f * powf(rr / 0.5f, contrast) : 1.0f - 0.5f * powf((1.0f - rr) / 0.5f, contrast);
                    gg = gg < 0.5f ? 0.5f * powf(gg / 0.5f, contrast) : 1.0f - 0.5f * powf((1.0f - gg) / 0.5f, contrast);
                    bb = bb < 0.5f ? 0.5f * powf(bb / 0.5f, contrast) : 1.0f - 0.5f * powf((1.0f - bb) / 0.5f, contrast);
                }
            }
            dst[x*3+0] = (unsigned char)clip((int)(bb * 255.0f + 0.5f), 0, 255);
            dst[x*3+1] = (unsigned char)clip((int)(gg * 255.0f + 0.5f), 0, 255);
            dst[x*3+2] = (unsigned char)clip((int)(rr * 255.0f + 0.5f), 0, 255);
        }
    }
    FILE *f = fopen(argv[2], "wb");
    if (!f) { perror("fopen"); return 1; }
    unsigned char hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    uint32_t fsz = 54 + (uint32_t)imgsz; memcpy(hdr + 2, &fsz, 4);
    uint32_t off = 54; memcpy(hdr + 10, &off, 4);
    uint32_t hs = 40; memcpy(hdr + 14, &hs, 4);
    int32_t ww = W, hh = H; memcpy(hdr + 18, &ww, 4); memcpy(hdr + 22, &hh, 4);
    uint16_t planes = 1, bpp = 24; memcpy(hdr + 26, &planes, 2); memcpy(hdr + 28, &bpp, 2);
    uint32_t imsz = (uint32_t)imgsz; memcpy(hdr + 34, &imsz, 4);
    fwrite(hdr, 1, 54, f); fwrite(pix, 1, imgsz, f); fclose(f);
    printf("bmp %dx%d listo (%s)\n", W, H, argv[2]);
    return 0;
}
