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
 *   --stats          imprime estadisticas del RAW y del pipeline
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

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
    int stats = 0;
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
            if (strcmp(argv[a], "auto")) white = (float)atof(argv[a]);
        } else if (!strcmp(argv[a], "--stats")) stats = 1;
    }
    if (W <= 1 || H <= 1) { fprintf(stderr, "dimensiones invalidas\n"); return 2; }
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

    for (size_t i = 0; i < npix; i++) { R[i] *= wr; G[i] *= wg; B[i] *= wb_; }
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
            rr = powf(rr, 1.0f / gamma);
            gg = powf(gg, 1.0f / gamma);
            bb = powf(bb, 1.0f / gamma);
            if (contrast != 1.0f) {
                rr = rr < 0.5f ? 0.5f * powf(rr / 0.5f, contrast) : 1.0f - 0.5f * powf((1.0f - rr) / 0.5f, contrast);
                gg = gg < 0.5f ? 0.5f * powf(gg / 0.5f, contrast) : 1.0f - 0.5f * powf((1.0f - gg) / 0.5f, contrast);
                bb = bb < 0.5f ? 0.5f * powf(bb / 0.5f, contrast) : 1.0f - 0.5f * powf((1.0f - bb) / 0.5f, contrast);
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
