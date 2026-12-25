// SPDX-License-Identifier: AGPL-3.0-or-later
/* bmp-thumb.c - reduce un BMP 24-bit por un factor entero, sin dependencias.
 * Uso: bmp-thumb entrada.bmp salida.bmp [factor]
 * Existe porque la galeria pedia miniaturas a ImageMagick, que en el movil no esta:
 * sin esto pinta los BMP de 9 MB a pelo y la galeria va a tirones (2026-12-10).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint32_t le32(const unsigned char *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void put32(unsigned char *p, uint32_t v) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = (v >> 24) & 0xff; }
static void put16(unsigned char *p, uint16_t v) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; }

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "uso: %s entrada.bmp salida.bmp [factor]\n", argv[0]); return 2; }
    int f = argc > 3 ? atoi(argv[3]) : 4;
    if (f < 1) f = 1;
    FILE *in = fopen(argv[1], "rb");
    if (!in) { perror("entrada"); return 1; }
    unsigned char hdr[54];
    if (fread(hdr, 1, 54, in) != 54 || hdr[0] != 'B' || hdr[1] != 'M') { fprintf(stderr, "no es BMP\n"); return 1; }
    uint32_t off = le32(hdr + 10);
    int32_t W = (int32_t)le32(hdr + 18), H = (int32_t)le32(hdr + 22);
    uint16_t bpp = (uint16_t)(hdr[28] | (hdr[29] << 8));
    if (bpp != 24 || W <= 0 || H <= 0) { fprintf(stderr, "solo BMP 24-bit positivo\n"); return 1; }
    size_t srcRow = ((size_t)W * 3 + 3) & ~(size_t)3;
    unsigned char *src = malloc(srcRow * H);
    if (!src) return 1;
    if (fseek(in, (long)off, SEEK_SET) != 0 || fread(src, 1, srcRow * H, in) != srcRow * H) { fprintf(stderr, "lectura corta\n"); return 1; }
    fclose(in);
    int OW = W / f, OH = H / f;
    if (OW < 1) OW = 1;
    if (OH < 1) OH = 1;
    size_t dstRow = ((size_t)OW * 3 + 3) & ~(size_t)3;
    size_t dsz = dstRow * OH;
    unsigned char *dst = calloc(dsz, 1);
    if (!dst) return 1;
    for (int y = 0; y < OH; y++) {
        unsigned char *d = dst + (size_t)(OH - 1 - y) * dstRow;
        for (int x = 0; x < OW; x++) {
            unsigned long sr = 0, sg = 0, sb = 0; int n = 0;
            for (int dy = 0; dy < f; dy++) {
                int sy = y * f + dy; if (sy >= H) break;
                const unsigned char *s = src + (size_t)(H - 1 - sy) * srcRow;
                for (int dx = 0; dx < f; dx++) {
                    int sx = x * f + dx; if (sx >= W) break;
                    sb += s[sx * 3 + 0]; sg += s[sx * 3 + 1]; sr += s[sx * 3 + 2]; n++;
                }
            }
            if (!n) n = 1;
            d[x * 3 + 0] = (unsigned char)(sb / n);
            d[x * 3 + 1] = (unsigned char)(sg / n);
            d[x * 3 + 2] = (unsigned char)(sr / n);
        }
    }
    FILE *out = fopen(argv[2], "wb");
    if (!out) { perror("salida"); return 1; }
    unsigned char h[54]; memcpy(h, hdr, 54);
    put32(h + 2, (uint32_t)(54 + dsz));
    put32(h + 18, (uint32_t)OW);
    put32(h + 22, (uint32_t)OH);
    put32(h + 34, (uint32_t)dsz);
    put16(h + 28, 24);
    fwrite(h, 1, 54, out);
    fwrite(dst, 1, dsz, out);
    fclose(out);
    free(src); free(dst);
    return 0;
}
