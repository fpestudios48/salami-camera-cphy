// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10.h — shared utilities for the MIPI RAW10 converters (salami-camera-cphy).
 * Header-only: each tool compiles its own copy, with no external dependencies.
 * Keeps the same unpacking and Bayer classification the converters had, so the
 * structural change does not alter the output.
 */
#ifndef RAW10_H
#define RAW10_H
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

/* Read the whole file. Returns 0 and fills buf/sz; -1 on failure. */
static inline int r10_read(const char *ruta, uint8_t **buf_out, size_t *sz_out) {
    FILE *f = fopen(ruta, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
    uint8_t *b = malloc((size_t)n);
    if (!b) { fclose(f); return -1; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return -1; }
    fclose(f);
    *buf_out = b; *sz_out = (size_t)n;
    return 0;
}

/* Unpack a group of 4 RAW10 pixels (5 bytes). */
static inline void r10_unpack(const uint8_t *buf, size_t bufsz, size_t grupo, uint16_t *px) {
    size_t o = grupo * 5;
    if (o + 5 > bufsz) { px[0] = px[1] = px[2] = px[3] = 0; return; }
    uint8_t b0 = buf[o], b1 = buf[o + 1], b2 = buf[o + 2], b3 = buf[o + 3], b4 = buf[o + 4];
    px[0] = (uint16_t)((b0 << 2) | ((b4 >> 6) & 3));
    px[1] = (uint16_t)((b1 << 2) | ((b4 >> 4) & 3));
    px[2] = (uint16_t)((b2 << 2) | ((b4 >> 2) & 3));
    px[3] = (uint16_t)((b3 << 2) | (b4 & 3));
}

/* Bayer channel of the SGRBG10 pattern: 0 = R, 1 = G, 2 = B. */
static inline int r10_canal(int y, int x) {
    if (!(y & 1) && !(x & 1)) return 0;
    if ((y & 1) && (x & 1)) return 2;
    return 1;
}

/* Comparator for qsort on float (luminance percentiles). */
static inline int r10_cmpf(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

#endif /* RAW10_H */
