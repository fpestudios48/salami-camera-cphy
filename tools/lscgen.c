// SPDX-License-Identifier: AGPL-3.0-or-later
/* lscgen: genera tabla de correccion de viñeteo (LSC) desde un RAW10 plano.
 * Uso: lscgen flat.raw out.lsc [w] [h] [--black N] [--cols C] [--rows R]
 * Salida: "cols rows" y cols*rows trios r,g,b con ganancia relativa al centro.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "uso: %s flat.raw out.lsc [w] [h] [--black N] [--cols C] [--rows R]\n", argv[0]); return 2; }
    int W = 4096, H = 3072, black = 4, cols = 16, rows = 12;
    if (argc > 3 && argv[3][0] != '-') W = atoi(argv[3]);
    if (argc > 4 && argv[4][0] != '-') H = atoi(argv[4]);
    for (int a = 3; a < argc; a++) {
        if (!strcmp(argv[a], "--black") && a+1 < argc) black = atoi(argv[++a]);
        else if (!strcmp(argv[a], "--cols") && a+1 < argc) cols = atoi(argv[++a]);
        else if (!strcmp(argv[a], "--rows") && a+1 < argc) rows = atoi(argv[++a]);
    }
    if (W <= 0 || H <= 0 || W > 16384 || H > 16384 || cols < 1 || rows < 1 || cols > 512 || rows > 512) {
        fprintf(stderr, "lscgen: dimensiones o rejilla fuera de rango\n");
        return 2;
    }
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "no puedo leer %s\n", argv[1]); return 1; }
    if (bufsz < (size_t)W*H*10/8) { fprintf(stderr, "raw demasiado pequeno\n"); free(buf); return 1; }
    double *sum = calloc((size_t)cols*rows*4, sizeof(double));
    long *cnt = calloc((size_t)cols*rows*4, sizeof(long));
    if (!sum || !cnt) { free(buf); free(sum); free(cnt); return 1; }
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            size_t p = (size_t)y*W + x;
            uint16_t px[4]; r10_unpack(buf, bufsz, p/4, px);
            int v = (int)px[p%4] - black; if (v < 0) v = 0;
            int c = (x & 1) + 2 * (y & 1); /* 0=R,1=Gr,2=Gb,3=B */
            int cx = x * cols / W, cy = y * rows / H;
            size_t k = ((size_t)cy*cols + cx)*4 + c;
            sum[k] += v; cnt[k]++;
        }
    }
    /* referencia: media del bloque central para cada canal */
    int cx0 = cols/2, cy0 = rows/2;
    double ref[4];
    for (int c = 0; c < 4; c++) {
        size_t k = ((size_t)cy0*cols + cx0)*4 + c;
        ref[c] = cnt[k] ? sum[k]/cnt[k] : 1.0;
    }
    FILE *f = fopen(argv[2], "w");
    if (!f) { perror("fopen"); return 1; }
    fprintf(f, "%d %d\n", cols, rows);
    for (int cy = 0; cy < rows; cy++) {
        for (int cx = 0; cx < cols; cx++) {
            double val[3] = {0, 0, 0};
            /* R=0, G=(1+2)/2, B=3 */
            double mR = (cnt[((size_t)cy*cols+cx)*4+0]) ? sum[((size_t)cy*cols+cx)*4+0]/cnt[((size_t)cy*cols+cx)*4+0] : 1.0;
            double mG1 = (cnt[((size_t)cy*cols+cx)*4+1]) ? sum[((size_t)cy*cols+cx)*4+1]/cnt[((size_t)cy*cols+cx)*4+1] : 1.0;
            double mG2 = (cnt[((size_t)cy*cols+cx)*4+2]) ? sum[((size_t)cy*cols+cx)*4+2]/cnt[((size_t)cy*cols+cx)*4+2] : 1.0;
            double mB = (cnt[((size_t)cy*cols+cx)*4+3]) ? sum[((size_t)cy*cols+cx)*4+3]/cnt[((size_t)cy*cols+cx)*4+3] : 1.0;
            val[0] = ref[0] / (mR > 1 ? mR : 1);
            val[1] = (ref[1]+ref[2]) / 2 / (((mG1+mG2)/2) > 1 ? ((mG1+mG2)/2) : 1);
            val[2] = ref[3] / (mB > 1 ? mB : 1);
            if (val[0] > 4) val[0] = 4; if (val[1] > 4) val[1] = 4; if (val[2] > 4) val[2] = 4;
            fprintf(f, "%.4f %.4f %.4f%s", val[0], val[1], val[2], (cy==rows-1 && cx==cols-1) ? "\n" : " ");
        }
        fprintf(f, "\n");
    }
    fclose(f);
    free(sum); free(cnt);
    printf("lsc %dx%d escrito en %s\n", cols, rows, argv[2]);
    return 0;
}
