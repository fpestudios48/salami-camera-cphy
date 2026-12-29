// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10bmp.c — convierte RAW10 MIPI a BMP RGB (foto/preview).
 *
 * Revision color 2026-12-04:
 *  - resta el pedestal negro antes de calcular nada (sin esto el balance queda flojo);
 *  - balance de blancos robusto: white-patch (percentil alto, pixeles neutros) mezclado
 *    con gris-mundo, con limites; se puede fijar con /home/salami/.config/salami/awb.conf
 *    (kr=..., kg=..., kb=... tras medir una referencia blanca);
 *  - tono por canal con gamma 1/2.2 sobre el blanco estimado (sin el escalado raro anterior);
 *  - saturacion 1.15 en vez de 1.35 (la anterior amplificaba los dominantes).
 *
 * Uso: raw10bmp in.raw out.bmp [ancho] [alto] [bloque]
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

#define NBIN 1024

static double pctil(const long *h, long total, double p) {
    long acc = 0, obj = (long)(total * p);
    for (int i = 0; i < NBIN; i++) { acc += h[i]; if (acc >= obj) return (double)i; }
    return NBIN - 1;
}

static int leer_perfil(double *kr, double *kg, double *kb) {
    FILE *f = fopen("/home/salami/.config/salami/awb.conf", "r");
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
    if (argc < 3) { fprintf(stderr, "uso: %s in.raw out.bmp [w] [h] [bloque]\n", argv[0]); return 2; }
    int W = argc > 3 ? atoi(argv[3]) : 4096;
    int H = argc > 4 ? atoi(argv[4]) : 3072;
    int B = argc > 5 ? atoi(argv[5]) : 4;
    if (W <= 0 || H <= 0 || B <= 0) return 2;
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "no puedo leer %s\n", argv[1]); return 1; }
    size_t esperado = (size_t)W * H * 10 / 8;
    if (bufsz < esperado) { fprintf(stderr, "tamano %zu < %zu\n", bufsz, esperado); return 1; }

    int OW = W / B, OH = H / B;
    if (OW <= 0 || OH <= 0) {
        fprintf(stderr, "bloque %d no cabe en %dx%d\n", B, W, H);
        return 2;
    }
    size_t npix = (size_t)OW * OH;
    float *R = malloc(npix * sizeof(float));
    float *G = malloc(npix * sizeof(float));
    float *Bl = malloc(npix * sizeof(float));
    if (!R || !G || !Bl) return 1;
    long *hr = calloc(NBIN, sizeof(long));
    long *hg = calloc(NBIN, sizeof(long));
    long *hb = calloc(NBIN, sizeof(long));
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
    /* pedestal: percentil 0.1 de los tres canales juntos */
    for (size_t i = 0; i < npix; i++) {
        int r = (int)R[i], g = (int)G[i], b = (int)Bl[i];
        if (r >= 0 && r < NBIN) hr[r]++;
        if (g >= 0 && g < NBIN) hg[g]++;
        if (b >= 0 && b < NBIN) hb[b]++;
    }
    long tot = (long)npix;
    double pr = pctil(hr, tot, 0.001), pg = pctil(hg, tot, 0.001), pb = pctil(hb, tot, 0.001);
    double black = pr < pg ? (pr < pb ? pr : pb) : (pg < pb ? pg : pb);
    if (black < 0) black = 0;
    if (black > 200) black = 200;
    for (size_t i = 0; i < npix; i++) {
        R[i] = (float)((double)R[i] - black); if (R[i] < 0) R[i] = 0;
        G[i] = (float)((double)G[i] - black); if (G[i] < 0) G[i] = 0;
        Bl[i] = (float)((double)Bl[i] - black); if (Bl[i] < 0) Bl[i] = 0;
    }
    /* estadisticas */
    double sumr = 0, sumg = 0, sumb = 0;
    memset(hr, 0, NBIN * sizeof(long)); memset(hg, 0, NBIN * sizeof(long)); memset(hb, 0, NBIN * sizeof(long));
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
    double wr = pctil(hr, tot, 0.995), wg = pctil(hg, tot, 0.995), wb = pctil(hb, tot, 0.995);
    if (wr < 1) wr = 1;
    if (wg < 1) wg = 1;
    if (wb < 1) wb = 1;
    double kr_g = mg / mr, kb_g = mg / mb;                 /* gris-mundo */
    double kr_w = wg / wr, kb_w = wg / wb;                 /* white patch */
    double kr = 0.45 * kr_g + 0.55 * kr_w;
    double kb = 0.45 * kb_g + 0.55 * kb_w;
    double kg = 1.0;
    /* White-patch por percentiles falla con luces recortadas (una bombilla
     * blanca salia morada). Mejor: pixeles luminosos y poco saturados. */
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
    /* Escena sin senal (objetivo tapado o exposicion minima): las ganancias
     * calculadas sobre ruido se disparan y salen manchas magenta. */
    if (wg < 40.0) { kr = 1.0; kg = 1.0; kb = 1.0; }
    else if (wg < 120.0) { kr = 0.5 * kr + 0.5; kb = 0.5 * kb + 0.5; }
    double prf = 1.0, pgf = 1.0, pbf = 1.0;
    if (leer_perfil(&prf, &pgf, &pbf)) { kr = prf; kg = pgf; kb = pbf; }
    if (kr < 0.4) kr = 0.4;
    if (kr > 3.0) kr = 3.0;
    if (kb < 0.4) kb = 0.4;
    if (kb > 3.0) kb = 3.0;
    if (kg < 0.4) kg = 0.4;
    if (kg > 3.0) kg = 3.0;
    double blanco = wg;
    if (wr * kr > blanco) blanco = wr * kr;
    if (wb * kb > blanco) blanco = wb * kb;
    if (blanco < 128) blanco = 128;  /* no reventar escenas casi negras */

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
            /* Luces recortadas: desaturar hacia la luminancia en vez de recortar
             * canal a canal (una bombilla blanca salia verde/morada). */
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
    FILE *f = fopen(argv[2], "wb");
    if (!f) { perror("fopen"); return 1; }
    unsigned char hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    uint32_t fsz = 54 + (uint32_t)imgsz;
    memcpy(hdr + 2, &fsz, 4);
    uint32_t off = 54; memcpy(hdr + 10, &off, 4);
    uint32_t hs = 40; memcpy(hdr + 14, &hs, 4);
    int32_t ww = OW, hh = OH;
    memcpy(hdr + 18, &ww, 4); memcpy(hdr + 22, &hh, 4);
    uint16_t planes = 1, bpp = 24;
    memcpy(hdr + 26, &planes, 2); memcpy(hdr + 28, &bpp, 2);
    uint32_t imsz = (uint32_t)imgsz; memcpy(hdr + 34, &imsz, 4);
    fwrite(hdr, 1, 54, f); fwrite(pix, 1, imgsz, f); fclose(f);
    fprintf(stderr, "awb: black=%.0f kr=%.3f kb=%.3f blanco=%.0f\n", black, kr, kb, blanco);
    fprintf(stderr, "dbg: wg=%.1f wr=%.1f wb=%.1f mr=%.1f mg=%.1f mb=%.1f sat=%ld cnt=%ld npix=%zu\n",
            wg, wr, wb, mr, mg, mb, saturados, cuenta, npix);
    printf("bmp %dx%d listo (%s)\n", OW, OH, argv[2]);
    return 0;
}
