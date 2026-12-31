// SPDX-License-Identifier: AGPL-3.0-or-later
/* camlib.c — implementacion de los helpers comunes de camara (ver camlib.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "camlib.h"
#include "raw10.h"

int cam_cargar_tono(const char *ruta, float *lut, int n) {
    FILE *f = fopen(ruta, "r");
    if (!f) return -1;
    float xs[512], ys[512]; int k = 0;
    while (k < 512 && fscanf(f, " %f , %f ,", &xs[k], &ys[k]) == 2) k++;
    fclose(f);
    if (k < 2 || n < 2) return -1;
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

int cam_leer_perfil_awb(const char *ruta, double *kr, double *kg, double *kb) {
    FILE *f = fopen(ruta, "r");
    if (!f) return 0;
    char lin[128]; int vistos = 0;
    while (fgets(lin, sizeof lin, f)) {
        double v;
        if (sscanf(lin, "kr=%lf", &v) == 1) { *kr = v; vistos |= 1; }
        else if (sscanf(lin, "kg=%lf", &v) == 1) { *kg = v; vistos |= 2; }
        else if (sscanf(lin, "kb=%lf", &v) == 1) { *kb = v; vistos |= 4; }
    }
    fclose(f);
    return vistos;
}

double cam_pctil_hist(const unsigned long *hist, int nbin, long total, double q) {
    if (nbin <= 0 || total <= 0 || !hist) return 0.0;
    long acc = 0, obj = (long)(total * q);
    for (int i = 0; i < nbin; i++) {
        acc += (long)hist[i];
        if (acc >= obj) return (double)i;
    }
    return (double)(nbin - 1);
}

float cam_pctil_float(float *v, size_t n, double q) {
    if (!n || !v) return 0.0f;
    qsort(v, n, sizeof(float), r10_cmpf);
    if (q < 0) q = 0;
    if (q > 1) q = 1;
    size_t i = (size_t)(q * (double)(n - 1));
    return v[i];
}

int cam_escribir_bmp24(const char *ruta, const unsigned char *pix, int w, int h) {
    if (w <= 0 || h <= 0 || !pix) return -1;
    int fila = (w * 3 + 3) & ~3;
    size_t imgsz = (size_t)fila * (size_t)h;
    FILE *f = fopen(ruta, "wb");
    if (!f) return -1;
    unsigned char hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    uint32_t fsz = (uint32_t)(54 + imgsz);
    memcpy(hdr + 2, &fsz, 4);
    uint32_t off = 54; memcpy(hdr + 10, &off, 4);
    uint32_t hs = 40; memcpy(hdr + 14, &hs, 4);
    int32_t ww = w, hh = h; memcpy(hdr + 18, &ww, 4); memcpy(hdr + 22, &hh, 4);
    uint16_t planes = 1, bpp = 24;
    memcpy(hdr + 26, &planes, 2); memcpy(hdr + 28, &bpp, 2);
    uint32_t imsz = (uint32_t)imgsz; memcpy(hdr + 34, &imsz, 4);
    int ok = fwrite(hdr, 1, 54, f) == 54 && fwrite(pix, 1, imgsz, f) == imgsz;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

int cam_leer_bmp24(const char *ruta, unsigned char **px_out, int *w_out, int *h_out,
                   unsigned char hdr_out[54]) {
    FILE *f = fopen(ruta, "rb");
    if (!f) return -1;
    unsigned char hdr[54];
    if (fread(hdr, 1, 54, f) != 54 || hdr[0] != 'B' || hdr[1] != 'M') { fclose(f); return -1; }
    uint32_t off; int32_t w, h; uint16_t bpp;
    memcpy(&off, hdr + 10, 4);
    memcpy(&w, hdr + 18, 4);
    memcpy(&h, hdr + 22, 4);
    memcpy(&bpp, hdr + 28, 2);
    if (bpp != 24 || w <= 0 || h <= 0 || off < 54) { fclose(f); return -1; }
    size_t fila = ((size_t)w * 3 + 3) & ~(size_t)3;
    if ((uint64_t)fila * (uint64_t)h > (uint64_t)SIZE_MAX) { fclose(f); return -1; }
    size_t sz = fila * (size_t)h;
    unsigned char *px = malloc(sz);
    if (!px) { fclose(f); return -1; }
    if (fseek(f, (long)off, SEEK_SET) != 0 || fread(px, 1, sz, f) != sz) {
        free(px); fclose(f); return -1;
    }
    fclose(f);
    *px_out = px; *w_out = (int)w; *h_out = (int)h;
    if (hdr_out) memcpy(hdr_out, hdr, 54);
    return 0;
}
