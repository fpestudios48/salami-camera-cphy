// SPDX-License-Identifier: AGPL-3.0-or-later
/* hdrraw.c: fusion HDR en dominio de radiancia desde varios RAW10 con distinta exposicion.
 *
 * Uso: hdrraw out.bmp w h expo1,expo2,... raw1 raw2 ... [opciones]
 *   --black auto|N       nivel de negro (por defecto auto: moda del histograma bajo).
 *                        El IMX890 entrega pedestal ~64 en 10 bits; restarlo es lo que
 *                        convierte la fusion en HDR real (antes se restaba 4 y el
 *                        pedestal aplastaba el contraste).
 *   --denoise N          suavizado con preservacion de bordes 0..100 (por defecto 8).
 *   --contrast C         micro-contraste local 0..1 (por defecto 0.35).
 *   --gamma G            gamma de salida (por defecto 2.2).
 *   --wb R,G,B --ccm m0..m8   balance de blancos y matriz de color del modulo.
 *   --tone FILE          LUT de tono opcional (x,y en 0..1 por lineas).
 *
 * Fusion: radiancia_i = (pixel_i - negro) / (expo_i / expo_max)
 *   peso_i = confianza(valor normalizado) * sqrt(expo_i / expo_max)
 *   confianza = rampa suave que descarta negros (sin senal) y saturados.
 * Tono: niveles automaticos por percentiles en log2 de la luminancia, gamma,
 * micro-contraste y denoise. Sin el pedestal, niveles y pesos trabajan sobre
 * senal real.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

static int W, H;
static inline int clip8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

/* Lee un pixel Bayer de un RAW10; devuelve el valor 10 bits. */
static int raw_get(const uint8_t *buf, size_t bufsz, int y, int x) {
    uint16_t px[4];
    if (y < 0) y = 0; if (y >= H) y = H-1;
    if (x < 0) x = 0; if (x >= W) x = W-1;
    size_t p = (size_t)y*W + x;
    r10_unpack(buf, bufsz, p/4, px);
    return (int)px[p%4];
}

/* Demosaico bilineal RGGB; guarda senal por encima del negro. */
static void demosaico(const uint8_t *buf, size_t bufsz, int black, float *R, float *G, float *B) {
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        int v = raw_get(buf, bufsz, y, x) - black;
        if (v < 0) v = 0;
        float r, g, b;
        int ey = !(y&1), ex = !(x&1);
        if (ey && ex) {
            r = v;
            g = (raw_get(buf,bufsz,y-1,x)+raw_get(buf,bufsz,y+1,x)+raw_get(buf,bufsz,y,x-1)+raw_get(buf,bufsz,y,x+1))/4.0f - black;
            b = (raw_get(buf,bufsz,y-1,x-1)+raw_get(buf,bufsz,y-1,x+1)+raw_get(buf,bufsz,y+1,x-1)+raw_get(buf,bufsz,y+1,x+1))/4.0f - black;
        } else if (!ey && !ex) {
            b = v;
            g = (raw_get(buf,bufsz,y-1,x)+raw_get(buf,bufsz,y+1,x)+raw_get(buf,bufsz,y,x-1)+raw_get(buf,bufsz,y,x+1))/4.0f - black;
            r = (raw_get(buf,bufsz,y-1,x-1)+raw_get(buf,bufsz,y-1,x+1)+raw_get(buf,bufsz,y+1,x-1)+raw_get(buf,bufsz,y+1,x+1))/4.0f - black;
        } else {
            g = v;
            if (ey) { r = (raw_get(buf,bufsz,y,x-1)+raw_get(buf,bufsz,y,x+1))/2.0f - black; b = (raw_get(buf,bufsz,y-1,x)+raw_get(buf,bufsz,y+1,x))/2.0f - black; }
            else { b = (raw_get(buf,bufsz,y,x-1)+raw_get(buf,bufsz,y,x+1))/2.0f - black; r = (raw_get(buf,bufsz,y-1,x)+raw_get(buf,bufsz,y+1,x))/2.0f - black; }
        }
        if (r < 0) r = 0; if (g < 0) g = 0; if (b < 0) b = 0;
        size_t i = (size_t)y*W + x; R[i]=r; G[i]=g; B[i]=b;
    }
}

/* Negro por histograma: la moda en el rango bajo. Pedestal del IMX890 = 64. */
static int negro_auto(const uint8_t *buf, size_t bufsz) {
    long hist[256]; memset(hist, 0, sizeof hist);
    for (int y = 0; y < H; y += 3) for (int x = 0; x < W; x += 3) {
        int v = raw_get(buf, bufsz, y, x);
        if (v < 0) v = 0; if (v > 255) v = 255;
        hist[v]++;
    }
    int mejor = 0; long mejor_n = -1;
    for (int v = 0; v < 200; v++) if (hist[v] > mejor_n) { mejor_n = hist[v]; mejor = v; }
    return mejor;
}

/* Desenfoque de caja separable por media movil; RAD fijo por radio. */
static void box_blur(const float *in, float *out, float *tmp, int radio) {
    for (int y = 0; y < H; y++) {
        double suma = 0; int cnt = 0;
        for (int i = 0; i < radio && i < W; i++) { suma += in[(size_t)y*W + i]; cnt++; }
        for (int x = 0; x < W; x++) {
            int xr = x + radio; if (xr < W) { suma += in[(size_t)y*W + xr]; cnt++; }
            tmp[(size_t)y*W + x] = (float)(suma / cnt);
            int xl = x - radio; if (xl >= 0) { suma -= in[(size_t)y*W + xl]; cnt--; }
        }
    }
    for (int x = 0; x < W; x++) {
        double suma = 0; int cnt = 0;
        for (int i = 0; i < radio && i < H; i++) { suma += tmp[(size_t)i*W + x]; cnt++; }
        for (int y = 0; y < H; y++) {
            int yr = y + radio; if (yr < H) { suma += tmp[(size_t)yr*W + x]; cnt++; }
            out[(size_t)y*W + x] = (float)(suma / cnt);
            int yl = y - radio; if (yl >= 0) { suma -= tmp[(size_t)yl*W + x]; cnt--; }
        }
    }
}

static int cargar_tono(const char *path, float *lut, int n) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    float xs[512], ys[512]; int k = 0;
    while (k < 512 && fscanf(f, " %f , %f ,", &xs[k], &ys[k]) == 2) k++;
    fclose(f);
    if (k < 2) return -1;
    for (int i = 0; i < n; i++) {
        float x = (float)i/(n-1), y;
        if (x <= xs[0]) y = ys[0];
        else if (x >= xs[k-1]) y = ys[k-1];
        else { int j=1; while (j<k && xs[j]<x) j++; float t=(x-xs[j-1])/(xs[j]-xs[j-1]); y=ys[j-1]+t*(ys[j]-ys[j-1]); }
        lut[i]=y;
    }
    return 0;
}

static int cmp_float(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv) {
    if (argc < 6) { fprintf(stderr, "uso: %s out.bmp w h expo1,expo2,... raw1 raw2 ... [opciones]\n", argv[0]); return 2; }
    const char *out = argv[1];
    W = atoi(argv[2]); H = atoi(argv[3]);
    float expos[16]; int nexp = 0;
    { char *t = argv[4]; while (*t && nexp<16) { expos[nexp++] = (float)atof(t); while (*t && *t != ',') t++; if (*t) t++; } }
    int nraw = 0;
    while (5 + nraw < argc && strncmp(argv[5 + nraw], "--", 2)) nraw++;
    if (nraw != nexp) { fprintf(stderr, "expos (%d) y raws (%d) no coinciden\n", nexp, nraw); return 2; }
    int black = -1;            /* -1 = auto */
    float wr=1, wg=1, wb=1, gamma=2.2f;
    float ccm[9] = {1,0,0, 0,1,0, 0,0,1};
    const char *tonefile = NULL;
    float denoise = 8.0f, contraste = 0.35f, pct_lo = 2.0f, pct_hi = 99.5f;
    for (int a = 5 + nraw; a < argc; a++) {
        if (!strcmp(argv[a], "--black") && a+1<argc) { const char *v=argv[++a]; black = strcmp(v,"auto") ? atoi(v) : -1; }
        else if (!strcmp(argv[a], "--wb") && a+1<argc) sscanf(argv[++a], "%f,%f,%f", &wr,&wg,&wb);
        else if (!strcmp(argv[a], "--ccm") && a+1<argc) sscanf(argv[++a], "%f,%f,%f,%f,%f,%f,%f,%f,%f", &ccm[0],&ccm[1],&ccm[2],&ccm[3],&ccm[4],&ccm[5],&ccm[6],&ccm[7],&ccm[8]);
        else if (!strcmp(argv[a], "--gamma") && a+1<argc) gamma = (float)atof(argv[++a]);
        else if (!strcmp(argv[a], "--denoise") && a+1<argc) denoise = (float)atof(argv[++a]);
        else if (!strcmp(argv[a], "--contrast") && a+1<argc) contraste = (float)atof(argv[++a]);
        else if (!strcmp(argv[a], "--levels") && a+1<argc) sscanf(argv[++a], "%f,%f", &pct_lo, &pct_hi);
        else if (!strcmp(argv[a], "--tone") && a+1<argc) tonefile = argv[++a];
    }
    size_t npix = (size_t)W*H;
    uint8_t **bufs = calloc(nraw, sizeof(uint8_t*));
    size_t *sizes = calloc(nraw, sizeof(size_t));
    int *negros = calloc(nraw, sizeof(int));
    for (int i = 0; i < nraw; i++) {
        if (r10_read(argv[5+i], &bufs[i], &sizes[i])) { fprintf(stderr, "no leo %s\n", argv[5+i]); return 1; }
        if (sizes[i] < npix*10/8) { fprintf(stderr, "raw corto %s\n", argv[5+i]); return 1; }
        negros[i] = (black >= 0) ? black : negro_auto(bufs[i], sizes[i]);
        fprintf(stderr, "raw %d negro=%d\n", i, negros[i]);
    }
    float maxexpo = 0;
    for (int i = 0; i < nraw; i++) if (expos[i] > maxexpo) maxexpo = expos[i];
    float *accR = calloc(npix, sizeof(float));
    float *accG = calloc(npix, sizeof(float));
    float *accB = calloc(npix, sizeof(float));
    float *wsum = calloc(npix, sizeof(float));
    float *fbR = calloc(npix, sizeof(float)), *fbG = calloc(npix, sizeof(float)), *fbB = calloc(npix, sizeof(float));
    /* Umbral de saturacion en cuentas 10 bits; el blanco nominal es 1023. */
    for (int i = 0; i < nraw; i++) {
        float *R = malloc(npix*sizeof(float)), *G = malloc(npix*sizeof(float)), *B = malloc(npix*sizeof(float));
        demosaico(bufs[i], sizes[i], negros[i], R, G, B);
        float ganancia_expo = maxexpo / expos[i];  /* radiancia normalizada al expo mas largo */
        float peso_exp = sqrtf(expos[i] / maxexpo);
        for (size_t k = 0; k < npix; k++) {
            float v = R[k] > G[k] ? (R[k] > B[k] ? R[k] : B[k]) : (G[k] > B[k] ? G[k] : B[k]);
            /* confianza: 0 en negro sin senal, 0 al saturar, rampas suaves */
            float c = 1.0f;
            if (v < 4.0f) c = 0.0f;
            else if (v < 24.0f) c = (v - 4.0f) / 20.0f;
            else if (v > 960.0f) c = 0.0f;
            else if (v > 880.0f) c = (960.0f - v) / 80.0f;
            float w = c * peso_exp;
            if (w <= 0.0f) {
                /* sin peso: guardar la primera lectura valida como relleno */
                if (wsum[k] == 0.0f && i == 0) { fbR[k] = R[k] * ganancia_expo; fbG[k] = G[k] * ganancia_expo; fbB[k] = B[k] * ganancia_expo; }
                continue;
            }
            accR[k] += w * R[k] * ganancia_expo;
            accG[k] += w * G[k] * ganancia_expo;
            accB[k] += w * B[k] * ganancia_expo;
            wsum[k] += w;
        }
        free(R); free(G); free(B);
    }
    /* Relleno de huecos: media 3x3 de radiancias validas. */
    for (size_t k = 0; k < npix; k++) if (wsum[k] > 0) { accR[k]/=wsum[k]; accG[k]/=wsum[k]; accB[k]/=wsum[k]; }
    for (int y = 1; y < H-1; y++) {
        for (int x = 1; x < W-1; x++) {
            size_t k = (size_t)y*W + x;
            if (wsum[k] > 0) continue;
            double sr=0, sg=0, sb=0; int n=0;
            for (int dy=-1; dy<=1; dy++) for (int dx=-1; dx<=1; dx++) {
                size_t j = (size_t)(y+dy)*W + (x+dx);
                if (wsum[j] > 0) { sr+=accR[j]; sg+=accG[j]; sb+=accB[j]; n++; }
            }
            if (n) { accR[k]=(float)(sr/n); accG[k]=(float)(sg/n); accB[k]=(float)(sb/n); }
        }
    }
    /* Huecos que el relleno 3x3 no alcanza (bordes) o sin ningun vecino valido:
     * usar la primera lectura como relleno en vez de dejarlos a negro. */
    for (size_t k = 0; k < npix; k++) if (wsum[k] == 0.0f) {
        accR[k] = fbR[k]; accG[k] = fbG[k]; accB[k] = fbB[k];
    }
    free(fbR); free(fbG); free(fbB);
    /* WB y CCM sobre radiancia. */
    for (size_t k = 0; k < npix; k++) {
        float r = accR[k]*wr, g = accG[k]*wg, b = accB[k]*wb;
        float rr = ccm[0]*r+ccm[1]*g+ccm[2]*b;
        float gg = ccm[3]*r+ccm[4]*g+ccm[5]*b;
        float bb = ccm[6]*r+ccm[7]*g+ccm[8]*b;
        accR[k] = rr > 0 ? rr : 0; accG[k] = gg > 0 ? gg : 0; accB[k] = bb > 0 ? bb : 0;
    }
    /* Luminancia de radiancia. */
    float *lum = malloc(npix*sizeof(float));
    for (size_t k = 0; k < npix; k++) lum[k] = 0.2126f*accR[k] + 0.7152f*accG[k] + 0.0722f*accB[k];
    /* Niveles automaticos por percentiles en log2 (robusto a escenas oscuras). */
    float *muestra = malloc(npix*sizeof(float)); size_t nm = 0;
    for (size_t k = 0; k < npix; k += 7) if (lum[k] > 1e-6f) muestra[nm++] = lum[k];
    if (nm < 1000) { fprintf(stderr, "escena sin senal\n"); return 1; }
    qsort(muestra, nm, sizeof(float), cmp_float);
    if (pct_lo < 0) pct_lo = 0; if (pct_lo > 50) pct_lo = 50;
    if (pct_hi < 50) pct_hi = 50; if (pct_hi > 100) pct_hi = 100;
    float p_lo = muestra[(size_t)(nm*pct_lo/100.0f)];
    float p_hi = muestra[(size_t)(nm*(pct_hi/100.0f) < nm ? nm*pct_hi/100.0f : nm-1)];
    if (p_hi <= p_lo) p_hi = p_lo * 4.0f + 1e-5f;
    double lo = log2((double)p_lo), hi = log2((double)p_hi);
    free(muestra);
    float *base = malloc(npix*sizeof(float));   /* luminancia display 0..1 */
    for (size_t k = 0; k < npix; k++) {
        double l = log2((double)lum[k] + 1e-9);
        double x = (l - lo) / (hi - lo);
        if (x < 0) x = 0; if (x > 1) x = 1;
        base[k] = (float)pow(x, 0.85);
    }
    /* DENOISE con preservacion de bordes sobre la luminancia display:
     * separa detalle (x - blur) y lo comprime; el ruido de sombra desaparece
     * y los bordes fuertes se conservan. */
    if (denoise > 0.0f) {
        float *blur = malloc(npix*sizeof(float)), *tmp = malloc(npix*sizeof(float));
        box_blur(base, blur, tmp, 2);
        float sigma = denoise / 100.0f * 0.12f;
        for (size_t k = 0; k < npix; k++) {
            float d = base[k] - blur[k];
            float mag = fabsf(d);
            float d2 = mag > sigma ? (mag - sigma) : 0.0f;
            base[k] = blur[k] + (d < 0 ? -d2 : d2);
            if (base[k] < 0) base[k] = 0; if (base[k] > 1) base[k] = 1;
        }
        free(blur); free(tmp);
    }
    /* Micro-contraste local (unsharp sobre la luminancia). */
    if (contraste > 0.0f) {
        float *blur = malloc(npix*sizeof(float)), *tmp = malloc(npix*sizeof(float));
        box_blur(base, blur, tmp, 12);
        for (size_t k = 0; k < npix; k++) {
            float l = base[k] + contraste*(base[k]-blur[k]);
            if (l < 0) l = 0; if (l > 1) l = 1;
            base[k] = l;
        }
        free(blur); free(tmp);
    }
    /* LUT de tono opcional. */
    if (tonefile) {
        static float lut[1024];
        if (cargar_tono(tonefile, lut, 1024) == 0)
            for (size_t k = 0; k < npix; k++) { int i=(int)(base[k]*1023); base[k]=lut[i]; }
    }
    /* Pasar de luminancia a RGB conservando las proporciones de radiancia. */
    int fila = (W*3+3)&~3; size_t imgsz = (size_t)fila*H;
    unsigned char *pix = calloc(imgsz,1);
    for (int y = 0; y < H; y++) {
        unsigned char *dst = pix + (size_t)(H-1-y)*fila;
        for (int x = 0; x < W; x++) {
            size_t k = (size_t)y*W + x;
            float l = lum[k];
            float l2 = base[k];
            float s = (l > 1e-6f) ? (l2 / l) : 0.0f;
            float r = accR[k]*s, g = accG[k]*s, b = accB[k]*s;
            if (r > 1) r = 1; if (g > 1) g = 1; if (b > 1) b = 1;
            dst[x*3+0] = clip8((int)(powf(b, 1.0f/gamma)*255+0.5f));
            dst[x*3+1] = clip8((int)(powf(g, 1.0f/gamma)*255+0.5f));
            dst[x*3+2] = clip8((int)(powf(r, 1.0f/gamma)*255+0.5f));
        }
    }
    free(accR); free(accG); free(accB); free(wsum); free(lum); free(base);
    FILE *f = fopen(out, "wb");
    if (!f) { perror("fopen"); return 1; }
    unsigned char hdr[54]={0}; hdr[0]='B'; hdr[1]='M';
    uint32_t fsz=54+(uint32_t)imgsz; memcpy(hdr+2,&fsz,4);
    uint32_t off=54; memcpy(hdr+10,&off,4); uint32_t hs=40; memcpy(hdr+14,&hs,4);
    int32_t ww=W, hh=H; memcpy(hdr+18,&ww,4); memcpy(hdr+22,&hh,4);
    uint16_t planes=1,bpp=24; memcpy(hdr+26,&planes,2); memcpy(hdr+28,&bpp,2);
    uint32_t imsz=(uint32_t)imgsz; memcpy(hdr+34,&imsz,4);
    fwrite(hdr,1,54,f); fwrite(pix,1,imgsz,f); fclose(f);
    (void)bufs; (void)sizes; (void)negros;
    printf("hdrraw %dx%d %d exposiciones -> %s\n", W,H,nraw,out);
    return 0;
}
