// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10.h — utilidades comunes de los conversores RAW10 MIPI (salami-camera-cphy).
 * Header-only: cada herramienta compila su propia copia, sin dependencias externas.
 * Mantiene el mismo desempaquetado y la misma clasificacion Bayer que tenian los
 * conversores, para que el cambio de estructura no altere la salida.
 */
#ifndef RAW10_H
#define RAW10_H
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

/* Lee el fichero entero. 0 y deja buf/sz; -1 si falla. */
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

/* Desempaqueta un grupo de 4 pixeles RAW10 (5 bytes). */
static inline void r10_unpack(const uint8_t *buf, size_t bufsz, size_t grupo, uint16_t *px) {
    size_t o = grupo * 5;
    if (o + 5 > bufsz) { px[0] = px[1] = px[2] = px[3] = 0; return; }
    uint8_t b0 = buf[o], b1 = buf[o + 1], b2 = buf[o + 2], b3 = buf[o + 3], b4 = buf[o + 4];
    px[0] = (uint16_t)((b0 << 2) | ((b4 >> 6) & 3));
    px[1] = (uint16_t)((b1 << 2) | ((b4 >> 4) & 3));
    px[2] = (uint16_t)((b2 << 2) | ((b4 >> 2) & 3));
    px[3] = (uint16_t)((b3 << 2) | (b4 & 3));
}

/* Canal Bayer del patron SGRBG10: 0 = R, 1 = G, 2 = B. */
static inline int r10_canal(int y, int x) {
    if (!(y & 1) && !(x & 1)) return 0;
    if ((y & 1) && (x & 1)) return 2;
    return 1;
}

/* Comparador para qsort sobre float (percentiles de luminancia). */
static inline int r10_cmpf(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

#endif /* RAW10_H */
