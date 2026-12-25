// SPDX-License-Identifier: AGPL-3.0-or-later
// cfatest: prueba las 4 variantes de patron Bayer (RGGB/BGGR/GRBG/GBRG) y saca BMP.
// Uso: cfatest in.raw out-prefix [w] [h] [--black N]
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

static int W, H, black = 4;
static float wbg[3] = {1.0f, 1.0f, 1.0f};

static inline int color_at(int y, int x, int pat) {
    int py = y & 1, px = x & 1;
    switch (pat) {
    case 0: return (py == 0 && px == 0) ? 0 : (py == 1 && px == 1) ? 2 : 1; /* RGGB */
    case 1: return (py == 0 && px == 0) ? 2 : (py == 1 && px == 1) ? 0 : 1; /* BGGR */
    case 2: return (py == 0 && px == 0) ? 1 : (py == 0 && px == 1) ? 0 : (py == 1 && px == 0) ? 2 : 1; /* GRBG */
    default: return (py == 0 && px == 0) ? 1 : (py == 0 && px == 1) ? 2 : (py == 1 && px == 0) ? 0 : 1; /* GBRG */
    }
}

static void escribir_bmp(const char *path, unsigned char *pix, int fila, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    unsigned char hdr[54] = {0};
    hdr[0]='B'; hdr[1]='M';
    uint32_t fsz = 54 + (uint32_t)fila*h; memcpy(hdr+2,&fsz,4);
    uint32_t off = 54; memcpy(hdr+10,&off,4);
    uint32_t hs = 40; memcpy(hdr+14,&hs,4);
    int32_t ww=w, hh=h; memcpy(hdr+18,&ww,4); memcpy(hdr+22,&hh,4);
    uint16_t pl=1, bpp=24; memcpy(hdr+26,&pl,2); memcpy(hdr+28,&bpp,2);
    uint32_t isz=(uint32_t)fila*h; memcpy(hdr+34,&isz,4);
    fwrite(hdr,1,54,f); fwrite(pix,1,(size_t)fila*h,f); fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "uso: %s in.raw prefijo [w] [h] [--black N]\n", argv[0]); return 2; }
    W = argc > 3 ? atoi(argv[3]) : 4096;
    H = argc > 4 ? atoi(argv[4]) : 3072;
    for (int i = 5; i < argc; i++) {
        if (!strcmp(argv[i], "--black") && i+1 < argc) black = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--wb") && i+1 < argc) sscanf(argv[++i], "%f,%f,%f", &wbg[0], &wbg[1], &wbg[2]);
    }
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "no leo raw\n"); return 1; }
    size_t npix = (size_t)W*H;
    uint16_t *raw = malloc(npix*sizeof(uint16_t));
    if (!raw) return 1;
    for (size_t p = 0; p < npix; p += 4) {
        uint16_t px[4]; r10_unpack(buf, bufsz, p/4, px);
        for (int k = 0; k < 4 && p+k < npix; k++) raw[p+k] = px[k];
    }
    int fila = (W*3+3)&~3;
    unsigned char *pix = calloc((size_t)fila*H, 1);
    for (int pat = 0; pat < 4; pat++) {
        memset(pix, 0, (size_t)fila*H);
        for (int y = 0; y < H; y++) {
            unsigned char *dst = pix + (size_t)(H-1-y)*fila;
            for (int x = 0; x < W; x++) {
                float rgb[3]; int c0 = color_at(y, x, pat);
                for (int t = 0; t < 3; t++) {
                    if (c0 == t) { rgb[t] = raw[(size_t)y*W + x]; continue; }
                    double s = 0; int n = 0;
                    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                        int yy = y+dy, xx = x+dx;
                        if (yy < 0 || yy >= H || xx < 0 || xx >= W) continue;
                        if (color_at(yy, xx, pat) == t) { s += raw[(size_t)yy*W+xx]; n++; }
                    }
                    rgb[t] = n ? (float)(s/n) : raw[(size_t)y*W+x];
                }
                for (int t = 0; t < 3; t++) { rgb[t] -= black; if (rgb[t] < 0) rgb[t] = 0; rgb[t] *= wbg[t]; rgb[t] /= 1023.0f; rgb[t] = powf(rgb[t], 1.0f/2.2f); }
                dst[x*3+0] = (unsigned char)(rgb[2]*255 > 255 ? 255 : rgb[2]*255);
                dst[x*3+1] = (unsigned char)(rgb[1]*255 > 255 ? 255 : rgb[1]*255);
                dst[x*3+2] = (unsigned char)(rgb[0]*255 > 255 ? 255 : rgb[0]*255);
            }
        }
        char path[256]; snprintf(path, sizeof path, "%s-%d.bmp", argv[2], pat);
        escribir_bmp(path, pix, fila, W, H);
        printf("%s (patron %d)\n", path, pat);
    }
    return 0;
}
