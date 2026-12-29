// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10jpg.c — convierte RAW10 MIPI a JPEG binned 2x2 con libjpeg.
 * Uso: raw10jpg in.raw out.jpg [ancho] [alto] [calidad] [rotacion] [--black N]
 *   rotacion: 0 (por defecto), 90, -90 o 180. Para foto vertical se usa -90,
 *   la misma orientacion que aplica rotate24; la rotacion se hace sobre el RGB
 *   binned antes de codificar (el demosaico ya esta hecho).
 *   --black N: pedestal negro del sensor (por defecto 64, el del IMX890).
 *
 * Balance de blancos (2026-12-09):
 *  - Sin perfil calibrado se mantiene el comportamiento historico (gris-mundo
 *    sobre el RAW tal cual): no cambia ninguna foto que ya funcionaba.
 *  - Con /home/salami/.config/salami/awb.conf (lo escribe salami-awb-calibrar, en salami-shell, con una
 *    pared blanca) se resta el pedestal y se aplican las ganancias kr/kg/kb
 *    del perfil. Antes este conversor -el que guarda la foto- ignoraba
 *    awb.conf: se calibraba y la foto seguia verde, aunque el preview ya
 *    saliera bien.
 *  - Medido 2026-12-09 (folio blanco, RAW lineal): G/R 1.34 con el pedestal
 *    dentro y 1.97 con el pedestal restado; con el perfil aplicado el folio
 *    queda G/R 0.97-1.00 (blanco). El pedestal es lo que diluia las ganancias.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <jpeglib.h>
#include "raw10.h"

#ifndef PERFIL_AWB
#define PERFIL_AWB "/home/salami/.config/salami/awb.conf"
#endif
/* Perfil de balance calibrado: /home/salami/.config/salami/awb.conf (kr= kg= kb=). */
static int leer_perfil(double *kr, double *kg, double *kb) {
    FILE *f = fopen(PERFIL_AWB, "r");
    if (!f) return 0;
    char lin[128]; int vistos = 0;
    while (fgets(lin, sizeof lin, f)) {
        double v;
        if (sscanf(lin, "kr=%lf", &v) == 1) { *kr = v; vistos |= 1; }
        else if (sscanf(lin, "kg=%lf", &v) == 1) { *kg = v; vistos |= 2; }
        else if (sscanf(lin, "kb=%lf", &v) == 1) { *kb = v; vistos |= 4; }
    }
    fclose(f);
    return (vistos & 5) == 5;  /* hacen falta kr y kb */
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "uso: %s in.raw out.jpg [w] [h] [calidad] [rotacion] [--black N]\n", argv[0]); return 2; }
    int W = argc > 3 ? atoi(argv[3]) : 4096;
    int H = argc > 4 ? atoi(argv[4]) : 3072;
    int Q = argc > 5 ? atoi(argv[5]) : 82;
    int ROT = argc > 6 ? atoi(argv[6]) : 0;
    int black = 64;
    for (int a = 7; a < argc; a++) {
        if (!strcmp(argv[a], "--black") && a + 1 < argc) black = atoi(argv[++a]);
        else { fprintf(stderr, "opcion desconocida: %s\n", argv[a]); return 2; }
    }
    if (black < 0) black = 0;
    if (W <= 0 || H <= 0 || (W & 1) || (H & 1)) {
        fprintf(stderr, "W y H deben ser positivos y pares (recibi %dx%d)\n", W, H);
        return 2;
    }
    if (ROT != 0 && ROT != 90 && ROT != -90 && ROT != 180) {
        fprintf(stderr, "rotacion no soportada: %d (0, 90, -90, 180)\n", ROT);
        return 2;
    }
    double pkr = 1.0, pkg = 1.0, pkb = 1.0;
    int con_perfil = leer_perfil(&pkr, &pkg, &pkb);
    if (!con_perfil) black = 0;  /* sin perfil, comportamiento historico */
    /* La luma que usa el tono (n, segunda pasada) es DESPUES de WB. Con perfil
     * las ganancias ya se conocen aqui: medir los percentiles en la misma escala.
     * Sin perfil se conserva el camino historico (ganancias gris-mundo al final). */
    double gkr = con_perfil ? pkr : 1.0;
    double gkg = con_perfil ? pkg : 1.0;
    double gkb = con_perfil ? pkb : 1.0;
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "no puedo leer %s\n", argv[1]); return 1; }
    if (bufsz < (size_t)W * H * 10 / 8) { fprintf(stderr, "raw corto\n"); return 1; }
    int OW = W / 2, OH = H / 2;
    uint8_t *rgb = malloc((size_t)OW * OH * 3);
    if (!rgb) return 1;
    double sr = 0, sg = 0, sb = 0; size_t npix = 0;
    float *lum = malloc((size_t)OW * OH * sizeof(float));
    if (!lum) return 1;
    uint16_t p[4];
    for (int by = 0; by < H; by += 2) {
        for (int bx = 0; bx < W; bx += 2) {
            double r = 0, g = 0, b = 0; int nr = 0, ng = 0, nb = 0;
            for (int y = by; y < by + 2; y++) for (int x = bx; x < bx + 2; x++) {
                size_t pi = (size_t)y * W + x;
                if (pi / 4 >= bufsz / 5) continue;
                r10_unpack(buf, bufsz, pi / 4, p);
                int v = (int)p[pi % 4] - black;
                if (v < 0) v = 0;
                if (!(y & 1) && !(x & 1)) { r += v; nr++; }
                else if ((y & 1) && (x & 1)) { b += v; nb++; }
                else { g += v; ng++; }
            }
            float rr = nr ? r / nr : 0, gg = ng ? g / ng : 0, bb = nb ? b / nb : 0;
            sr += rr; sg += gg; sb += bb;
            size_t idx = (size_t)(by / 2) * OW + bx / 2;
            lum[idx] = (float)((rr * gkr + gg * gkg + bb * gkb) / 3.0);
            npix++;
        }
    }
    /* percentiles de luminancia */
    size_t m = 20000; if (npix < m) m = npix;
    float *mu = malloc(m * sizeof(float));
    if (!mu) return 1;
    size_t k = 0; size_t paso = npix / m; if (!paso) paso = 1;
    for (size_t i = 0; i < npix && k < m; i += paso) mu[k++] = lum[i];
    qsort(mu, k, sizeof(float), r10_cmpf);
    float lo = mu[(size_t)(0.01 * (k ? k - 1 : 0))], hi = mu[(size_t)(0.99 * (k ? k - 1 : 0))];
    if (hi <= lo) hi = lo + 1;
    free(mu); free(lum);
    double kr = sr > 1 ? sg / sr : 1.0, kb = sb > 1 ? sg / sb : 1.0, kg = 1.0;
    const char *metodo = "gris-mundo";
    if (con_perfil) { kr = pkr; kg = pkg; kb = pkb; metodo = "perfil"; }
    /* segunda pasada: escribir RGB */
    for (int by = 0; by < H; by += 2) {
        for (int bx = 0; bx < W; bx += 2) {
            double r = 0, g = 0, b = 0; int nr = 0, ng = 0, nb = 0;
            for (int y = by; y < by + 2; y++) for (int x = bx; x < bx + 2; x++) {
                size_t pi = (size_t)y * W + x;
                if (pi / 4 >= bufsz / 5) continue;
                r10_unpack(buf, bufsz, pi / 4, p);
                int v = (int)p[pi % 4] - black;
                if (v < 0) v = 0;
                if (!(y & 1) && !(x & 1)) { r += v; nr++; }
                else if ((y & 1) && (x & 1)) { b += v; nb++; }
                else { g += v; ng++; }
            }
            double rr = nr ? r / nr : 0, gg = ng ? g / ng : 0, bb = nb ? b / nb : 0;
            rr *= kr; gg *= kg; bb *= kb;
            double n = (rr + gg + bb) / 3.0;
            double t = (n - lo) / (hi - lo);
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            double gamma = pow(t, 1.0 / 2.2);
            double esc = (n > 1.0) ? (gamma * 255.0 / n) : 0.0;
            size_t idx = (size_t)(by / 2) * OW + bx / 2;
            int R = (int)(rr * esc), G = (int)(gg * esc), B = (int)(bb * esc);
            if (R > 255) R = 255;
            if (G > 255) G = 255;
            if (B > 255) B = 255;
            rgb[idx * 3 + 0] = R; rgb[idx * 3 + 1] = G; rgb[idx * 3 + 2] = B;
        }
    }
    struct jpeg_compress_struct ci; struct jpeg_error_mgr je;
    FILE *out = fopen(argv[2], "wb");
    if (!out) { perror("jpg"); return 1; }
    ci.err = jpeg_std_error(&je);
    jpeg_create_compress(&ci);
    jpeg_stdio_dest(&ci, out);
    /* Rotar el RGB ya binned si se pide. */
    int EW = OW, EH = OH;
    uint8_t *rgb_rot = NULL;
    const uint8_t *entrada = rgb;
    if (ROT != 0) {
        EW = (ROT == 180) ? OW : OH;
        EH = (ROT == 180) ? OH : OW;
        rgb_rot = malloc((size_t)EW * EH * 3);
        if (!rgb_rot) return 1;
        for (int y = 0; y < OH; y++) {
            for (int x = 0; x < OW; x++) {
                int dx, dy;
                if (ROT == 90) { dx = OH - 1 - y; dy = x; }
                else if (ROT == -90) { dx = y; dy = OW - 1 - x; }
                else { dx = OW - 1 - x; dy = OH - 1 - y; }
                memcpy(rgb_rot + ((size_t)dy * EW + dx) * 3, rgb + ((size_t)y * OW + x) * 3, 3);
            }
        }
        entrada = rgb_rot;
    }
    ci.image_width = EW; ci.image_height = EH; ci.input_components = 3; ci.in_color_space = JCS_RGB;
    jpeg_set_defaults(&ci);
    jpeg_set_quality(&ci, Q, TRUE);
    jpeg_start_compress(&ci, TRUE);
    while (ci.next_scanline < (JDIMENSION)EH) {
        JSAMPROW row = (JSAMPROW)(entrada + (size_t)ci.next_scanline * EW * 3);
        jpeg_write_scanlines(&ci, &row, 1);
    }
    jpeg_finish_compress(&ci); jpeg_destroy_compress(&ci); fclose(out);
    printf("jpg %dx%d %s negro=%d kr=%.3f kg=%.3f kb=%.3f %s\n",
           EW, EH, argv[2], black, kr, kg, kb, metodo);
    return 0;
}
