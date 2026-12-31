// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10jpg.c — convert MIPI RAW10 to 2x2 binned JPEG with libjpeg.
 * Usage: raw10jpg in.raw out.jpg [width] [height] [quality] [rotation] [--black N]
 *   rotation: 0 (default), 90, -90 or 180. Portrait photos use -90, the same
 *   orientation rotate24 applies; rotation is done on the binned RGB before
 *   encoding (the demosaic is already done).
 *   --black N: sensor black pedestal (default 64, the IMX890's).
 *
 * White balance (2026-12-09):
 *  - Without a calibrated profile the historical behaviour is kept (grey-world
 *    on the RAW as-is): no photo that already worked changes.
 *  - With /home/salami/.config/salami/awb.conf (written by salami-awb-calibrar,
 *    in salami-shell, from a white wall) the pedestal is subtracted and the
 *    profile kr/kg/kb gains are applied. Before this, the converter - the one
 *    that saves the photo - ignored awb.conf: it was calibrated but the photo
 *    stayed green, even though the preview already looked fine.
 *  - Measured 2026-12-09 (white sheet, linear RAW): G/R 1.34 with the pedestal
 *    included and 1.97 with the pedestal subtracted; with the profile applied
 *    the sheet ends up G/R 0.97-1.00 (white). The pedestal was diluting the gains.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <jpeglib.h>
#include "raw10.h"
#include "camlib.h"

#ifndef PERFIL_AWB
#define PERFIL_AWB CAM_PERFIL_AWB
#endif

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s in.raw out.jpg [w] [h] [quality] [rotation] [--black N]\n", argv[0]); return 2; }
    int W = argc > 3 ? atoi(argv[3]) : 4096;
    int H = argc > 4 ? atoi(argv[4]) : 3072;
    int Q = argc > 5 ? atoi(argv[5]) : 82;
    int ROT = argc > 6 ? atoi(argv[6]) : 0;
    int black = 64;
    for (int a = 7; a < argc; a++) {
        if (!strcmp(argv[a], "--black") && a + 1 < argc) black = atoi(argv[++a]);
        else { fprintf(stderr, "unknown option: %s\n", argv[a]); return 2; }
    }
    if (black < 0) black = 0;
    if (W <= 0 || H <= 0 || (W & 1) || (H & 1)) {
        fprintf(stderr, "W and H must be positive and even (got %dx%d)\n", W, H);
        return 2;
    }
    if (ROT != 0 && ROT != 90 && ROT != -90 && ROT != 180) {
        fprintf(stderr, "unsupported rotation: %d (0, 90, -90, 180)\n", ROT);
        return 2;
    }
    double pkr = 1.0, pkg = 1.0, pkb = 1.0;
    int con_perfil = (cam_leer_perfil_awb(PERFIL_AWB, &pkr, &pkg, &pkb) & 5) == 5;
    if (!con_perfil) black = 0;  /* no profile: historical behaviour */
    /* The luma used by tone (n, second pass) is AFTER WB. With a profile the
     * gains are already known here: measure the percentiles in the same scale.
     * Without a profile the historical path is kept (grey-world gains at the end). */
    double gkr = con_perfil ? pkr : 1.0;
    double gkg = con_perfil ? pkg : 1.0;
    double gkb = con_perfil ? pkb : 1.0;
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
    if (bufsz < (size_t)W * H * 10 / 8) { fprintf(stderr, "short raw\n"); return 1; }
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
    /* luminance percentiles */
    size_t m = 20000; if (npix < m) m = npix;
    float *mu = malloc(m * sizeof(float));
    if (!mu) return 1;
    size_t k = 0; size_t paso = npix / m; if (!paso) paso = 1;
    for (size_t i = 0; i < npix && k < m; i += paso) mu[k++] = lum[i];
    float lo = cam_pctil_float(mu, k, 0.01);
    float hi = cam_pctil_float(mu, k, 0.99);
    if (hi <= lo) hi = lo + 1;
    free(mu); free(lum);
    double kr = sr > 1 ? sg / sr : 1.0, kb = sb > 1 ? sg / sb : 1.0, kg = 1.0;
    const char *metodo = "gray-world";
    if (con_perfil) { kr = pkr; kg = pkg; kb = pkb; metodo = "profile"; }
    /* second pass: write RGB */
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
    /* Rotate the already binned RGB if requested. */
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
    printf("jpg %dx%d %s black=%d kr=%.3f kg=%.3f kb=%.3f %s\n",
           EW, EH, argv[2], black, kr, kg, kb, metodo);
    return 0;
}
