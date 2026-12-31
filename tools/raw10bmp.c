// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10bmp.c — convert MIPI RAW10 to RGB BMP (photo/preview).
 *
 * Colour revision 2026-12-04:
 *  - subtracts the black pedestal before computing anything (without it the balance
 *    comes out weak);
 *  - robust white balance: white-patch (high percentile, neutral pixels) mixed
 *    with grey-world, with limits; can be set with /home/salami/.config/salami/awb.conf
 *    (kr=..., kg=..., kb=... after measuring a white reference);
 *  - per-channel tone with gamma 1/2.2 over the estimated white (without the old odd
 *    scaling);
 *  - saturation 1.15 instead of 1.35 (the previous one amplified dominant channels).
 *
 * Usage: raw10bmp in.raw out.bmp [width] [height] [block]
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"
#include "camlib.h"

#define NBIN 1024

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s in.raw out.bmp [w] [h] [block]\n", argv[0]); return 2; }
    int W = argc > 3 ? atoi(argv[3]) : 4096;
    int H = argc > 4 ? atoi(argv[4]) : 3072;
    int B = argc > 5 ? atoi(argv[5]) : 4;
    if (W <= 0 || H <= 0 || B <= 0) return 2;
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
    size_t esperado = (size_t)W * H * 10 / 8;
    if (bufsz < esperado) { fprintf(stderr, "size %zu < %zu\n", bufsz, esperado); return 1; }

    int OW = W / B, OH = H / B;
    if (OW <= 0 || OH <= 0) {
        fprintf(stderr, "block %d does not fit in %dx%d\n", B, W, H);
        return 2;
    }
    size_t npix = (size_t)OW * OH;
    float *R = malloc(npix * sizeof(float));
    float *G = malloc(npix * sizeof(float));
    float *Bl = malloc(npix * sizeof(float));
    if (!R || !G || !Bl) return 1;
    unsigned long *hr = calloc(NBIN, sizeof(unsigned long));
    unsigned long *hg = calloc(NBIN, sizeof(unsigned long));
    unsigned long *hb = calloc(NBIN, sizeof(unsigned long));
    if (!hr || !hg || !hb) return 1;

    uint16_t px[4];
    for (int oy = 0; oy < OH; oy++) {
        int by = oy * B;
        for (int ox = 0; ox < OW; ox++) {
            int bx = ox * B;
            size_t idx = (size_t)oy * OW + ox;
            double sr = 0, sg = 0, sb = 0; int nr = 0, ng = 0, nb = 0;
            for (int y = by; y < by + B; y++) {
                for (int x = bx; x < bx + B; x++) {
                    size_t p = (size_t)y * W + x;
                    if ((p / 4) * 5 + 5 > bufsz) continue;
                    r10_unpack(buf, bufsz, p / 4, px);
                    int v = px[p % 4];
                    int canal = r10_canal(y, x);
                    if (canal == 0) { sr += v; nr++; }
                    else if (canal == 2) { sb += v; nb++; }
                    else { sg += v; ng++; }
                }
            }
            float r = nr ? (float)(sr / nr) : 0.0f;
            float g = ng ? (float)(sg / ng) : 0.0f;
            float b = nb ? (float)(sb / nb) : 0.0f;
            R[idx] = r; G[idx] = g; Bl[idx] = b;
        }
    }
    /* pedestal: 0.1 percentile of the three channels together */
    for (size_t i = 0; i < npix; i++) {
        int r = (int)R[i], g = (int)G[i], b = (int)Bl[i];
        if (r >= 0 && r < NBIN) hr[r]++;
        if (g >= 0 && g < NBIN) hg[g]++;
        if (b >= 0 && b < NBIN) hb[b]++;
    }
    long tot = (long)npix;
    double pr = cam_pctil_hist(hr, NBIN, tot, 0.001), pg = cam_pctil_hist(hg, NBIN, tot, 0.001), pb = cam_pctil_hist(hb, NBIN, tot, 0.001);
    double black = pr < pg ? (pr < pb ? pr : pb) : (pg < pb ? pg : pb);
    if (black < 0) black = 0;
    if (black > 200) black = 200;
    for (size_t i = 0; i < npix; i++) {
        R[i] = (float)((double)R[i] - black); if (R[i] < 0) R[i] = 0;
        G[i] = (float)((double)G[i] - black); if (G[i] < 0) G[i] = 0;
        Bl[i] = (float)((double)Bl[i] - black); if (Bl[i] < 0) Bl[i] = 0;
    }
    /* statistics */
    double sumr = 0, sumg = 0, sumb = 0;
    memset(hr, 0, NBIN * sizeof(unsigned long)); memset(hg, 0, NBIN * sizeof(unsigned long)); memset(hb, 0, NBIN * sizeof(unsigned long));
    for (size_t i = 0; i < npix; i++) {
        int r = (int)(R[i] > NBIN - 1 ? NBIN - 1 : R[i]);
        int g = (int)(G[i] > NBIN - 1 ? NBIN - 1 : G[i]);
        int b = (int)(Bl[i] > NBIN - 1 ? NBIN - 1 : Bl[i]);
        hr[r]++; hg[g]++; hb[b]++;
        sumr += R[i]; sumg += G[i]; sumb += Bl[i];
    }
    double mr = sumr / npix, mg = sumg / npix, mb = sumb / npix;
    if (mr < 1) mr = 1;
    if (mg < 1) mg = 1;
    if (mb < 1) mb = 1;
    double wr = cam_pctil_hist(hr, NBIN, tot, 0.995), wg = cam_pctil_hist(hg, NBIN, tot, 0.995), wb = cam_pctil_hist(hb, NBIN, tot, 0.995);
    if (wr < 1) wr = 1;
    if (wg < 1) wg = 1;
    if (wb < 1) wb = 1;
    double kr_g = mg / mr, kb_g = mg / mb;                 /* grey-world */
    double kr_w = wg / wr, kb_w = wg / wb;                 /* white patch */
    double kr = 0.45 * kr_g + 0.55 * kr_w;
    double kb = 0.45 * kb_g + 0.55 * kb_w;
    double kg = 1.0;
    /* Percentile white-patch fails with clipped highlights (a white bulb came
     * out purple). Better: bright, low-saturation pixels. */
    double suma_r = 0, suma_g = 0, suma_b = 0;
    long cuenta = 0;
    long saturados = 0;
    double umbral_lum = 0.70 * (wr > wg ? (wr > wb ? wr : wb) : (wg > wb ? wg : wb));
    for (size_t i = 0; i < npix; i++) {
        double r = R[i], g = G[i], b = Bl[i];
        double mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
        double mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
        if (mx > 950) saturados++;
        double lum = 0.299 * r + 0.587 * g + 0.114 * b;
        if (lum < umbral_lum) continue;
        if (mx <= 1 || (mx - mn) > 0.30 * mx) continue;
        suma_r += r; suma_g += g; suma_b += b; cuenta++;
    }
    if (cuenta > (long)(npix / 2000)) {
        double rr = suma_r / cuenta, gg = suma_g / cuenta, bb = suma_b / cuenta;
        if (rr > 1 && bb > 1) { kr = gg / rr; kb = gg / bb; }
        if (kr < 0.6) kr = 0.6;
        if (kr > 2.2) kr = 2.2;
        if (kb < 0.6) kb = 0.6;
        if (kb > 2.2) kb = 2.2;
    }
    if (saturados > (long)(npix / 100)) { kr = 0.5 * kr + 0.5; kb = 0.5 * kb + 0.5; }
    /* Scene without signal (lens capped or minimum exposure): gains computed
     * over noise blow up and magenta blotches appear. */
    if (wg < 40.0) { kr = 1.0; kg = 1.0; kb = 1.0; }
    else if (wg < 120.0) { kr = 0.5 * kr + 0.5; kb = 0.5 * kb + 0.5; }
    double prf = 1.0, pgf = 1.0, pbf = 1.0;
    if ((cam_leer_perfil_awb(CAM_PERFIL_AWB, &prf, &pgf, &pbf) & 5) == 5) { kr = prf; kg = pgf; kb = pbf; }
    if (kr < 0.4) kr = 0.4;
    if (kr > 3.0) kr = 3.0;
    if (kb < 0.4) kb = 0.4;
    if (kb > 3.0) kb = 3.0;
    if (kg < 0.4) kg = 0.4;
    if (kg > 3.0) kg = 3.0;
    double blanco = wg;
    if (wr * kr > blanco) blanco = wr * kr;
    if (wb * kb > blanco) blanco = wb * kb;
    if (blanco < 128) blanco = 128;  /* do not blow up nearly black scenes */

    int fila = (OW * 3 + 3) & ~3;
    size_t imgsz = (size_t)fila * OH;
    unsigned char *pix = calloc(imgsz, 1);
    if (!pix) return 1;
    for (int y = 0; y < OH; y++) {
        unsigned char *dst = pix + (size_t)(OH - 1 - y) * fila;
        for (int x = 0; x < OW; x++) {
            size_t i = (size_t)y * OW + x;
            double r = R[i] * kr, g = G[i] * kg, b = Bl[i] * kb;
            double lum = 0.299 * r + 0.587 * g + 0.114 * b;
            r = lum + (r - lum) * 1.15;
            g = lum + (g - lum) * 1.15;
            b = lum + (b - lum) * 1.15;
            double nr = r / blanco, ng = g / blanco, nb = b / blanco;
            /* Clipped highlights: desaturate towards luminance instead of clipping
             * channel by channel (a white bulb came out green/purple). */
            double mx = nr > ng ? (nr > nb ? nr : nb) : (ng > nb ? ng : nb);
            if (mx > 0.80) {
                double ff = (mx - 0.80) / 0.20;
                if (ff > 1.0) ff = 1.0;
                double lum = 0.299 * nr + 0.587 * ng + 0.114 * nb;
                nr = nr * (1.0 - ff) + lum * ff;
                ng = ng * (1.0 - ff) + lum * ff;
                nb = nb * (1.0 - ff) + lum * ff;
            }
            if (nr > 1) nr = 1;
            if (ng > 1) ng = 1;
            if (nb > 1) nb = 1;
            int rr = (int)(255.0 * pow(nr, 1.0 / 2.2));
            int gg = (int)(255.0 * pow(ng, 1.0 / 2.2));
            int bb = (int)(255.0 * pow(nb, 1.0 / 2.2));
            if (rr > 255) rr = 255;
            if (gg > 255) gg = 255;
            if (bb > 255) bb = 255;
            dst[x * 3 + 0] = (unsigned char)bb;
            dst[x * 3 + 1] = (unsigned char)gg;
            dst[x * 3 + 2] = (unsigned char)rr;
        }
    }
    if (cam_escribir_bmp24(argv[2], pix, OW, OH) != 0) { perror("fopen"); return 1; }
    fprintf(stderr, "awb: black=%.0f kr=%.3f kb=%.3f white=%.0f\n", black, kr, kb, blanco);
    fprintf(stderr, "dbg: wg=%.1f wr=%.1f wb=%.1f mr=%.1f mg=%.1f mb=%.1f sat=%ld cnt=%ld npix=%zu\n",
            wg, wr, wb, mr, mg, mb, saturados, cuenta, npix);
    printf("bmp %dx%d ready (%s)\n", OW, OH, argv[2]);
    return 0;
}
