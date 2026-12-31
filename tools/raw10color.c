// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10color.c - MIPI RAW10 (4096x3072) -> 24-bit BMP with real white balance.
 *
 * Why it exists (2026-12-09): raw10bmp/raw10jpg stretch EACH IMAGE's percentiles and
 * compute grey-world over the whole scene WITHOUT subtracting the black level (the
 * pedestal is at 64 counts), so the gains come out almost neutral and the colour
 * stays green/magenta. This program:
 *   - subtracts fixed black (default 64) and clips to 0;
 *   - estimates white balance with shades-of-gray (Minkowski p=6) over the image,
 *     or uses fixed gains with -k;
 *   - maps with FIXED levels (black..white) and gamma, with no per-frame auto-levels;
 *   - optional: 3x3 colour matrix (-m), saturation (-s).
 *
 * Usage: raw10color in.raw out.bmp [w] [h] [block] [options]
 *   block     demosaic block size. 2 = averages the Bayer quad (half resolution,
 *             the preview path); 1 = full resolution (4096x3072), meant for photos.
 *   -b N      black level (default 64)
 *   -w N      white level (default 1023)
 *   -g X      gamma (default 2.2; 1 = linear)
 *   -s X      saturation (default 1.10)
 *   -k R,G,B  fixed AWB gains (default: white from p95 percentiles)
 *   --gris-mundo  scene grey-world AWB (R,G,B means with pedestal included, like
 *             raw10jpg): kr=mg/mr, kb=mg/mb. Adapts to each shot's light.
 *   --tinte R,B  multiplies the kr and kb gains (fixed tint compensation,
 *             calibrated against OOS; default 1,1).
 *   --hdesat K  desaturates highlights whose channel maximum exceeds K towards
 *             luma (0..1, on the gamma output; default 0 = off). With K=0.78 the
 *             sensor's clipped highlights come out WHITE instead of pink from the
 *             AWB red gain (measured 2026-12-27: sky R/G 1.08 -> 1.00).
 *   --csombra N  with -C: smooths chroma ONLY in shadows (green-based mask)
 *             with N-pixel tiles; removes the green/magenta mottling of dark
 *             frames without touching detail or colour outside shadows
 *             (measured 2026-12-27 in 7 scenes: shadow HF chroma -7..-50 %,
 *             global L/R-G/B-G unchanged; default 0 = off)
 *   --csombra-umbral A,B  green (linear, with gains) weight 1 at A and 0 at B
 *             (default 20,120)
 *   -m m0,..,m8  colour matrix row by row (default: identity)
 *   -D 0|1|2  block 1 only: 0 = bilinear, 1 = colour differences,
 *             2 = Malvar-He-Cutler (gradient-corrected bilinear, default)
 *   -q        do not print the gains
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"
#include "camlib.h"
/* The LSC grid is stored per channel (R, G, B). The OTP one carries only one: in that case it is
 * copied to all three and behaves as before. The flat-field one carries three and also corrects
 * the corner colour, which is what stays skewed when only brightness is corrected. */
#define LSC_COLS 32
#define LSC_ROWS 24
static float lsc[3][LSC_ROWS][LSC_COLS];
static int lsc_on = 0;
static int lsc_planos = 1;
/* --- Full-resolution demosaic (block 1). SGRBG10 pattern: R at (even,even),
 * B at (odd,odd), G elsewhere. Three modes:
 *   0 = classic bilinear (measured lower error than colour differences in the
 *       cam-demosaic-test.py bench: MAE 1.10 vs 1.20 noiseless and 7.96 vs 8.89 noisy);
 *   1 = colour differences: bilinear green, then (R-G) and (B-G) interpolated as their
 *       own planes, as ISPs do. Smooths chroma more (in the real kitchen, sd of
 *       (R-G) 9.81 vs 10.34), so it may be interesting at night;
 *   2 = Malvar-He-Cutler (2004): 5x5 linear filters that correct the bilinear result
 *       with the local gradient. Default since 2026-12-27 after measuring on real RAW
 *       (122148, 1:1 crop of the building: gradient 4.02 -> 4.26 = +6 %, local noise
 *       2.78 -> 3.09 = +11 %). NOTE: in the synthetic cam-demosaic-test.py bench
 *       bilinear gives lower MAE (1.10 vs 1.24 at edges; 7.96 vs 9.33 with noise);
 *       what matters here is the real RAW.
 * Edges are resolved by mirroring (preserves Bayer phase). The pedestal is subtracted once
 * per sample. */
static int demo_mode = 2;

static inline uint16_t raw_at(const uint16_t *P, int W, int H, int y, int x) {
    /* Mirror, not clamp: reflecting preserves the PARITY (Bayer phase) of the edge. With
     * clamp the same pixel from another phase was repeated and the last row/column came
     * out with the wrong channel (measured 2026-12-10: row 15 of a flat image gave 201
     * instead of 100). */
    if (y < 0) y = -y; else if (y >= H) y = 2 * (H - 1) - y;
    if (x < 0) x = -x; else if (x >= W) x = 2 * (W - 1) - x;
    if (y < 0) y = 0; else if (y >= H) y = H - 1;
    if (x < 0) x = 0; else if (x >= W) x = W - 1;
    return P[(size_t)y * W + x];
}

static inline float grid_at(const float *g, int gw, int gh, int gy, int gx) {
    if (gy < 0) gy = -gy; else if (gy >= gh) gy = 2 * (gh - 1) - gy;
    if (gx < 0) gx = -gx; else if (gx >= gw) gx = 2 * (gw - 1) - gx;
    if (gy < 0) gy = 0; else if (gy >= gh) gy = gh - 1;
    if (gx < 0) gx = 0; else if (gx >= gw) gx = gw - 1;
    return g[(size_t)gy * gw + gx];
}

/* Cross mean (green interpolated in an R/B cell) and diagonal mean (opposite channel). */
static double bil_cross(const uint16_t *P, int W, int H, int y, int x) {
    return (raw_at(P, W, H, y - 1, x) + raw_at(P, W, H, y + 1, x) +
            raw_at(P, W, H, y, x - 1) + raw_at(P, W, H, y, x + 1)) / 4.0;
}
static double bil_diag(const uint16_t *P, int W, int H, int y, int x) {
    return (raw_at(P, W, H, y - 1, x - 1) + raw_at(P, W, H, y - 1, x + 1) +
            raw_at(P, W, H, y + 1, x - 1) + raw_at(P, W, H, y + 1, x + 1)) / 4.0;
}
static double bil_pair(const uint16_t *P, int W, int H, int y, int x, int horizontal) {
    if (horizontal) return (raw_at(P, W, H, y, x - 1) + raw_at(P, W, H, y, x + 1)) / 2.0;
    return (raw_at(P, W, H, y - 1, x) + raw_at(P, W, H, y + 1, x)) / 2.0;
}

/* Malvar-He-Cutler (2004) on the SGRBG10 pattern (R at even,even; B at odd,odd).
 * Q copy with two mirrored border samples per side to index the 5x5 without calling raw_at
 * per pixel. Returns 0 on success; -1 when out of memory (caller falls back to bilinear). */
static int demo_malvar(const uint16_t *P, int W, int H, double black, int accum,
                       float *R, float *G, float *B) {
    int PW = W + 4, PH = H + 4;
    float *Q = malloc((size_t)PW * PH * sizeof(float));
    if (!Q) return -1;
    for (int y = -2; y < H + 2; y++)
        for (int x = -2; x < W + 2; x++)
            Q[(size_t)(y + 2) * PW + (x + 2)] = (float)((double)raw_at(P, W, H, y, x) - black);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            int c = r10_canal(y, x);
            float *q = Q + (size_t)(y + 2) * PW + (x + 2);
            double gr_gb = (4.0 * q[0]
                            + 2.0 * (q[-PW] + q[PW] + q[-1] + q[1])
                            - (q[-2 * PW] + q[2 * PW] + q[-2] + q[2])) / 8.0;
            double a = (5.0 * q[0] + 4.0 * (q[-1] + q[1])
                        - (q[-2] + q[2])
                        - (q[-PW - 1] + q[-PW + 1] + q[PW - 1] + q[PW + 1])
                        + 0.5 * (q[-2 * PW] + q[2 * PW])) / 8.0;
            double at = (5.0 * q[0] + 4.0 * (q[-PW] + q[PW])
                         - (q[-2 * PW] + q[2 * PW])
                         - (q[-PW - 1] + q[-PW + 1] + q[PW - 1] + q[PW + 1])
                         + 0.5 * (q[-2] + q[2])) / 8.0;
            double rb_rr = (6.0 * q[0]
                            + 2.0 * (q[-PW - 1] + q[-PW + 1] + q[PW - 1] + q[PW + 1])
                            - 1.5 * (q[-2 * PW] + q[2 * PW] + q[-2] + q[2])) / 8.0;
            double r, g, b;
            if (c == 0) { r = q[0]; g = gr_gb; b = rb_rr; }
            else if (c == 2) { b = q[0]; g = gr_gb; r = rb_rr; }
            else if (!(y & 1)) { r = a; g = q[0]; b = at; }   /* G in R row */
            else { r = at; g = q[0]; b = a; }                /* G in B row */
            if (r < 0) r = 0;
            if (g < 0) g = 0;
            if (b < 0) b = 0;
            if (accum) { R[i] += (float)r; G[i] += (float)g; B[i] += (float)b; }
            else { R[i] = (float)r; G[i] = (float)g; B[i] = (float)b; }
        }
    free(Q);
    return 0;
}

static void demo_full(const uint16_t *P, int W, int H, double black, int mode, int accum,
                      float *R, float *G, float *B) {
    if (mode == 2) {
        if (demo_malvar(P, W, H, black, accum, R, G, B) == 0) return;
        mode = 0;                             /* out of memory: fall back to bilinear */
    }
    if ((W & 1) || (H & 1)) mode = 0;      /* the chroma grid needs even dimensions */
    size_t np = (size_t)W * H;
    float *Gp = malloc(np * sizeof(float));
    if (!Gp) return;
    /* 1) green in every cell (in green cells it is the sample itself) */
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            double g = (r10_canal(y, x) == 1) ? (double)P[i] - black
                                              : bil_cross(P, W, H, y, x) - black;
            Gp[i] = (float)(g > 0 ? g : 0);
        }
    float *RG = NULL, *BG = NULL;
    int gw = 0, gh = 0;
    if (mode) {
        gw = W / 2; gh = H / 2;
        RG = malloc((size_t)gw * gh * sizeof(float));
        BG = malloc((size_t)gw * gh * sizeof(float));
        if (!RG || !BG) { free(RG); free(BG); free(Gp); demo_full(P, W, H, black, 0, accum, R, G, B); return; }
        /* 2) colour-difference planes in their cells (quarter resolution) */
        for (int gy = 0; gy < gh; gy++)
            for (int gx = 0; gx < gw; gx++) {
                int yr = 2 * gy, xr = 2 * gx;
                RG[(size_t)gy * gw + gx] =
                    (float)((double)P[(size_t)yr * W + xr] - black - Gp[(size_t)yr * W + xr]);
                int yb = 2 * gy + 1, xb = 2 * gx + 1;
                BG[(size_t)gy * gw + gx] =
                    (float)((double)P[(size_t)yb * W + xb] - black - Gp[(size_t)yb * W + xb]);
            }
    }
    /* 3) reconstruction */
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            int c = r10_canal(y, x);
            double g = Gp[i];
            double r, b;
            if (mode) {
                int gy = y / 2, gx = x / 2;
                double rg, bg;
                if (c == 0) {                    /* R cell: its plane and B interpolated from the diagonal */
                    rg = grid_at(RG, gw, gh, gy, gx);
                    bg = (grid_at(BG, gw, gh, gy - 1, gx - 1) + grid_at(BG, gw, gh, gy - 1, gx) +
                          grid_at(BG, gw, gh, gy, gx - 1) + grid_at(BG, gw, gh, gy, gx)) / 4.0;
                } else if (c == 2) {             /* B cell: symmetric */
                    bg = grid_at(BG, gw, gh, gy, gx);
                    rg = (grid_at(RG, gw, gh, gy, gx) + grid_at(RG, gw, gh, gy, gx + 1) +
                          grid_at(RG, gw, gh, gy + 1, gx) + grid_at(RG, gw, gh, gy + 1, gx + 1)) / 4.0;
                } else if (!(y & 1)) {           /* green with R on the sides */
                    rg = (grid_at(RG, gw, gh, gy, gx) + grid_at(RG, gw, gh, gy, gx + 1)) / 2.0;
                    bg = (grid_at(BG, gw, gh, gy - 1, gx) + grid_at(BG, gw, gh, gy, gx)) / 2.0;
                } else {                         /* green with R above/below */
                    rg = (grid_at(RG, gw, gh, gy, gx) + grid_at(RG, gw, gh, gy + 1, gx)) / 2.0;
                    bg = (grid_at(BG, gw, gh, gy, gx - 1) + grid_at(BG, gw, gh, gy, gx)) / 2.0;
                }
                r = g + rg;
                b = g + bg;
            } else {                             /* pure bilinear */
                double v = (double)P[i] - black;
                if (c == 0) { r = v; b = bil_diag(P, W, H, y, x) - black; }
                else if (c == 2) { b = v; r = bil_diag(P, W, H, y, x) - black; }
                else {
                    r = bil_pair(P, W, H, y, x, !(y & 1)) - black;
                    b = bil_pair(P, W, H, y, x, (y & 1)) - black;
                }
            }
            if (r < 0) r = 0;
            if (g < 0) g = 0;
            if (b < 0) b = 0;
            if (accum) { R[i] += (float)r; G[i] += (float)g; B[i] += (float)b; }
            else { R[i] = (float)r; G[i] = (float)g; B[i] = (float)b; }
        }
    free(Gp); free(RG); free(BG);
}

/* Green mean (without black) per block of the current image, from a given RAW. */
static int lsc_desde_raw(const char *path, int W, int H, double black, int verbose) {
    uint8_t *buf; size_t bufsz;
    if (r10_read((char *)path, &buf, &bufsz)) return -1;
    if (bufsz < (size_t)W * H * 10 / 8) { free(buf); return -1; }
    static double sum[3][LSC_ROWS][LSC_COLS];
    static long cnt[3][LSC_ROWS][LSC_COLS];
    memset(sum, 0, sizeof sum); memset(cnt, 0, sizeof cnt);
    uint16_t px[4];
    /* The four photosite positions of the pattern, each to its channel: the grid must also
     * correct the corner colour. (Before, every 4th pixel was sampled, which only hits R, and the
     * comment said "green only": it did not matter, because a single-channel grid cannot tell.) */
    for (int oy = 0; oy < 2; oy++)
        for (int ox = 0; ox < 2; ox++)
            for (int y = oy; y < H; y += 2) {
                int by = y * LSC_ROWS / H; if (by >= LSC_ROWS) by = LSC_ROWS - 1;
                for (int x = ox; x < W; x += 2) {
                    size_t pi = (size_t)y * W + x;
                    if ((pi / 4) * 5 + 5 > bufsz) continue;
                    r10_unpack(buf, bufsz, pi / 4, px);
                    int c = r10_canal(y, x);
                    int bx = x * LSC_COLS / W; if (bx >= LSC_COLS) bx = LSC_COLS - 1;
                    double v = px[pi % 4] - black; if (v < 0) v = 0;
                    sum[c][by][bx] += v; cnt[c][by][bx]++;
                }
            }
    for (int c = 0; c < 3; c++) {
        /* per-channel reference: mean of the central blocks of that same channel */
        double ref = 0; int nr = 0;
        for (int by = LSC_ROWS / 4; by < 3 * LSC_ROWS / 4; by++)
            for (int bx = LSC_COLS / 4; bx < 3 * LSC_COLS / 4; bx++)
                if (cnt[c][by][bx]) { ref += sum[c][by][bx] / cnt[c][by][bx]; nr++; }
        if (!nr) return -1;
        ref /= nr; if (ref < 1) return -1;
        for (int by = 0; by < LSC_ROWS; by++)
            for (int bx = 0; bx < LSC_COLS; bx++) {
                double m = cnt[c][by][bx] ? sum[c][by][bx] / cnt[c][by][bx] : ref;
                double g = (m > 1) ? ref / m : 1.0;
                if (g < 0.3) g = 0.3;
                if (g > 4.0) g = 4.0;
                lsc[c][by][bx] = (float)g;
            }
        if (verbose)
            fprintf(stderr, "lsc[%s]: corners=%.3f/%.3f/%.3f/%.3f centre=%.3f\n",
                    c == 0 ? "R" : (c == 1 ? "G" : "B"),
                    lsc[c][0][0], lsc[c][0][LSC_COLS-1], lsc[c][LSC_ROWS-1][0],
                    lsc[c][LSC_ROWS-1][LSC_COLS-1], lsc[c][LSC_ROWS/2][LSC_COLS/2]);
    }
    lsc_planos = 3;
    lsc_on = 1;
    free(buf);
    return 0;
}

static float lsc_gain(int x, int y, int OW, int OH, int canal) {
    if (!lsc_on) return 1.0f;
    if (lsc_planos < 3 || canal < 0 || canal > 2) canal = 0;
    double fx = (double)x * (LSC_COLS - 1) / (OW > 1 ? OW - 1 : 1);
    double fy = (double)y * (LSC_ROWS - 1) / (OH > 1 ? OH - 1 : 1);
    int x0 = (int)fx, y0 = (int)fy; int x1 = x0 + 1, y1 = y0 + 1;
    if (x1 >= LSC_COLS) x1 = LSC_COLS - 1;
    if (y1 >= LSC_ROWS) y1 = LSC_ROWS - 1;
    double dx = fx - x0, dy = fy - y0;
    double a = lsc[canal][y0][x0] * (1 - dx) + lsc[canal][y0][x1] * dx;
    double b = lsc[canal][y1][x0] * (1 - dx) + lsc[canal][y1][x1] * dx;
    return (float)(a * (1 - dy) + b * dy);
}

static int cmpf_p(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s in.raw out.bmp [w] [h] [block] [-b N] [-w N] [-g X] [-s X] [-k R,G,B | --gris-mundo] [--tinte R,B] [--hdesat K] [--csombra N] [--csombra-umbral A,B] [-m 9 numbers] [-D 0|1|2] [-q] [-r N]\n               [-F flat.raw] [-L grid.txt | --grid-color grid3.txt] [--save-grid f] [--save-grid-color f]\n", argv[0]); return 2; }
    int W = 4096, H = 3072, B = 2;
    if (argc > 3 && argv[3][0] != '-') W = atoi(argv[3]);
    if (argc > 4 && argv[4][0] != '-') H = atoi(argv[4]);
    if (argc > 5 && argv[5][0] != '-') B = atoi(argv[5]);
    double black = 64, white = 1023, gamma = 2.2, sat = 1.10; int wfijo = 0;
    /* The chroma filter scales with output resolution: 5x5 at 4096 stays close to
     * the relative footprint of 3x3 at 2048. Measured on the phone 2026-12-10: chroma
     * noise on a flat area 3.50 -> 2.60 (-26 %), time 3.70 -> 3.68 s and luma Laplacian
     * 1.71 -> 1.73. -r N forces it. Details: RE/CAMARA-FULLRES-LSC-EN-MOVIL-2026-12-10.md section 8. */
    int cdenoise = 0; int crad = ((W / (B > 0 ? B : 1)) >= 3000) ? 2 : 1;
    int denoise = 0; double scurve = 0.0; double hdesat = 0.0;
    int csombra = 0; double csombra0 = 20, csombra1 = 120;
    double kR = 0, kG = 1, kB = 0; int kfijo = 0; int awb_gris = 0;
    double tR = 1.0, tB = 1.0;
    double M[9] = {1,0,0, 0,1,0, 0,0,1}; int quiet = 0;
    const char *flatfile = NULL, *gridfile = NULL, *gridcolor = NULL;
    const char *savegrid = NULL, *savegridcolor = NULL;
    const char *extra[3] = { NULL, NULL, NULL }; int nextra = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-b") && i + 1 < argc) black = atof(argv[++i]);
        else if (!strcmp(argv[i], "-w") && i + 1 < argc) { white = atof(argv[++i]); wfijo = 1; }
        else if (!strcmp(argv[i], "-g") && i + 1 < argc) gamma = atof(argv[++i]);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) sat = atof(argv[++i]);
        else if (!strcmp(argv[i], "-d")) denoise = 1;
        else if (!strcmp(argv[i], "-C")) cdenoise = 1;
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) { crad = atoi(argv[++i]); if (crad < 1) crad = 1; if (crad > 4) crad = 4; }
        else if (!strcmp(argv[i], "-D") && i + 1 < argc) demo_mode = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-S") && i + 1 < argc) scurve = atof(argv[++i]);
        else if (!strcmp(argv[i], "--hdesat") && i + 1 < argc) hdesat = atof(argv[++i]);
        else if (!strcmp(argv[i], "--csombra") && i + 1 < argc) csombra = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--csombra-umbral") && i + 1 < argc) { double a, b; if (sscanf(argv[++i], "%lf,%lf", &a, &b) == 2 && b > a) { csombra0 = a; csombra1 = b; } }
        else if (!strcmp(argv[i], "-k") && i + 1 < argc) { if (sscanf(argv[++i], "%lf,%lf,%lf", &kR, &kG, &kB) == 3) kfijo = 1; }
        else if (!strcmp(argv[i], "--gris-mundo")) awb_gris = 1;
        else if (!strcmp(argv[i], "--tinte") && i + 1 < argc) { double a, b; if (sscanf(argv[++i], "%lf,%lf", &a, &b) == 2 && a > 0 && b > 0) { tR = a; tB = b; } }
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) { if (sscanf(argv[++i], "%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf", &M[0],&M[1],&M[2],&M[3],&M[4],&M[5],&M[6],&M[7],&M[8]) != 9) { fprintf(stderr, "matrix: 9 numbers required\n"); return 2; } }
        else if (!strcmp(argv[i], "-F") && i + 1 < argc) flatfile = argv[++i];
        else if (!strcmp(argv[i], "-L") && i + 1 < argc) gridfile = argv[++i];
        else if (!strcmp(argv[i], "--grid-color") && i + 1 < argc) gridcolor = argv[++i];
        else if (!strcmp(argv[i], "--save-grid") && i + 1 < argc) savegrid = argv[++i];
        else if (!strcmp(argv[i], "--save-grid-color") && i + 1 < argc) savegridcolor = argv[++i];
        else if (!strcmp(argv[i], "-a") && i + 1 < argc && nextra < 3) extra[nextra++] = argv[++i];
        else if (!strcmp(argv[i], "-q")) quiet = 1;
    }
    if (W <= 0 || H <= 0 || B <= 0 || W > 16384 || H > 16384 || B > 4096) return 2;
    if (!isfinite(gamma) || gamma <= 0 || !isfinite(black) || !isfinite(white) ||
        !isfinite(sat) || !isfinite(scurve) || !isfinite(hdesat) ||
        hdesat < 0 || hdesat >= 1 || csombra < 0 || csombra > 4096) {
        fprintf(stderr, "parameters out of range\n");
        return 2;
    }
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
    size_t esperado = (size_t)W * H * 10 / 8;
    if (bufsz < esperado) { fprintf(stderr, "size %zu < %zu\n", bufsz, esperado); return 1; }
    int full = (B == 1);
    int OW = full ? W : W / B, OH = full ? H : H / B;
    if (OW <= 0 || OH <= 0) {
        fprintf(stderr, "block %d does not fit in %dx%d\n", B, W, H);
        return 2;
    }
    size_t npix = (size_t)OW * OH;
    float *R = malloc(npix * sizeof(float)), *G = malloc(npix * sizeof(float)), *Bl = malloc(npix * sizeof(float));
    if (!R || !G || !Bl) return 1;
    uint16_t px[4];
    uint16_t *raw = NULL;
    if (full) {
        /* block 1: full-resolution demosaic (whole frame) */
        raw = malloc((size_t)W * H * sizeof(uint16_t));
        if (!raw) return 1;
        for (size_t p = 0; p < (size_t)W * H; p++) {
            if ((p / 4) * 5 + 5 > bufsz) { raw[p] = 0; continue; }
            r10_unpack(buf, bufsz, p / 4, px);
            raw[p] = px[p % 4];
        }
        demo_full(raw, W, H, black, demo_mode, 0, R, G, Bl);
        if (!quiet) fprintf(stderr, "demosaic: %s %dx%d\n", demo_mode == 2 ? "malvar" : demo_mode ? "colour differences" : "bilinear", OW, OH);
    } else {
    /* 1) block demosaic + black subtraction */
    /* Iterate the OUTPUT grid (OW x OH), not by < W/H: with W/H not
     * divisible by B, ceil(W/B)*ceil(H/B) elements were written into a
     * floor(W/B)*floor(H/B) array (heap overflow; ASan 10x10 B=4). */
    for (int oy = 0; oy < OH; oy++) {
        int by = oy * B;
        for (int ox = 0; ox < OW; ox++) {
            int bx = ox * B;
            size_t idx = (size_t)oy * OW + ox;
            double sr = 0, sg = 0, sb = 0; int nr = 0, ng = 0, nb = 0;
            for (int y = by; y < by + B; y++) for (int x = bx; x < bx + B; x++) {
                size_t p = (size_t)y * W + x;
                if ((p / 4) * 5 + 5 > bufsz) continue;
                r10_unpack(buf, bufsz, p / 4, px);
                int v = px[p % 4]; int canal = r10_canal(y, x);
                if (canal == 0) { sr += v; nr++; } else if (canal == 2) { sb += v; nb++; } else { sg += v; ng++; }
            }
            double r = nr ? sr / nr - black : 0, g = ng ? sg / ng - black : 0, b = nb ? sb / nb - black : 0;
            R[idx] = (float)(r > 0 ? r : 0); G[idx] = (float)(g > 0 ? g : 0); Bl[idx] = (float)(b > 0 ? b : 0);
        }
    }
    }
    /* 1d) temporal average (night noise): each extra RAW is added to the main one. With 3 shots
     * random noise drops ~1/sqrt(3), which is what is needed when VTS increases (2026-12-10). */
    for (int e = 0; e < nextra; e++) {
        uint8_t *b2 = NULL; size_t s2 = 0;
        if (r10_read((char *)extra[e], &b2, &s2) || s2 < (size_t)W * H * 10 / 8) {
            fprintf(stderr, "extra: cannot read %s\n", extra[e]); free(b2); continue;
        }
        uint16_t px2[4];
        if (full) {
            for (size_t p = 0; p < (size_t)W * H; p++) {
                if ((p / 4) * 5 + 5 > s2) { raw[p] = 0; continue; }
                r10_unpack(b2, s2, p / 4, px2);
                raw[p] = px2[p % 4];
            }
            demo_full(raw, W, H, black, demo_mode, 1, R, G, Bl);
            free(b2);
            continue;
        }
        for (int oy = 0; oy < OH; oy++) for (int ox = 0; ox < OW; ox++) {
            int by = oy * B, bx = ox * B;
            size_t idx2 = (size_t)oy * OW + ox;
            double sr = 0, sg = 0, sb = 0; int nr = 0, ng = 0, nb = 0;
            for (int y = by; y < by + B; y++) for (int x = bx; x < bx + B; x++) {
                size_t pp = (size_t)y * W + x;
                if ((pp / 4) * 5 + 5 > s2) continue;
                r10_unpack(b2, s2, pp / 4, px2);
                int v = px2[pp % 4]; int canal = r10_canal(y, x);
                if (canal == 0) { sr += v; nr++; } else if (canal == 2) { sb += v; nb++; } else { sg += v; ng++; }
            }
            /* NOTE: black must be subtracted here too; otherwise each extra shot adds its pedestal
             * (64 counts) and the average comes out washed out (measured 2026-12-10: mean 134 vs 33). */
            double r2 = (nr ? sr / nr : 0) - black, g2 = (ng ? sg / ng : 0) - black, b2 = (nb ? sb / nb : 0) - black;
            R[idx2] += (float)(r2 > 0 ? r2 : 0);
            G[idx2] += (float)(g2 > 0 ? g2 : 0);
            Bl[idx2] += (float)(b2 > 0 ? b2 : 0);
        }
        free(b2);
    }
    if (nextra > 0) {
        double n = nextra + 1;
        for (size_t i = 0; i < npix; i++) { R[i] /= n; G[i] /= n; Bl[i] /= n; }
        if (!quiet) fprintf(stderr, "temporal: %d shots averaged\n", nextra + 1);
    }
    /* 2) white balance: percentile "white patch" (2026-12-10).
     * With a lamp or a bright surface in the frame, the brightest NON-saturated area is the
     * scene white; the mean of the whole image gets dragged by the lamp and makes the photo
     * green (measured: white table with torch, R 65 / G 92 / B 58). The 95th percentile of each
     * plane is taken and normalised to green. If there is not enough signal, neutral. */
    if (awb_gris) {
        /* Per-scene AWB: grey-world over the whole image, with the pedestal included
         * in the means (same criterion as raw10jpg, validated 2026-12-27 against
         * OOS in 7 scenes: kr 1.18-1.86 / kb 1.14-2.12 depending on the light). */
        double sr = 0, sg = 0, sb = 0;
        for (size_t i = 0; i < npix; i++) { sr += R[i]; sg += G[i]; sb += Bl[i]; }
        sr = sr / (double)npix + black; sg = sg / (double)npix + black; sb = sb / (double)npix + black;
        if (sg > 1 && sr > 1 && sb > 1) { kR = sg / sr; kB = sg / sb; kG = 1.0; kfijo = 1; }
        if (!quiet) fprintf(stderr, "awb: gray-world scene R=%.1f G=%.1f B=%.1f (with black=%.0f)\n", sr, sg, sb, black);
    } else if (!kfijo) {
        size_t paso = npix / 200000; if (!paso) paso = 1;
        double *sr = malloc(200001 * sizeof(double)), *sg = malloc(200001 * sizeof(double)), *sb = malloc(200001 * sizeof(double));
        size_t k = 0;
        if (sr && sg && sb) {
            /* 2026-12-23: sensor saturation is 1023-64=959 in the units below
             * (R,G,B already without pedestal), not 990: with 990 no pixel was excluded and in a
             * clipped scene p95 came out 959 in all three channels -> AWB 1/1/1 (green tint,
             * measured in 154048 with median AE). Exclusion starts at sat-20. */
            double sat_awb = 1023.0 - black - 20.0;
            for (size_t i = 0; i < npix && k < 200000; i += paso) {
                if (G[i] < 3) continue;
                if (R[i] > sat_awb || G[i] > sat_awb || Bl[i] > sat_awb) continue;  /* saturated: not useful white */
                sr[k] = R[i]; sg[k] = G[i]; sb[k] = Bl[i]; k++;
            }
            if (k > 100) {
                qsort(sr, k, sizeof(double), cmpf_p);
                qsort(sg, k, sizeof(double), cmpf_p);
                qsort(sb, k, sizeof(double), cmpf_p);
                double r95 = sr[(size_t)(0.95 * (k - 1))];
                double g95 = sg[(size_t)(0.95 * (k - 1))];
                double b95 = sb[(size_t)(0.95 * (k - 1))];
                if (g95 < 6) { kR = 1; kG = 1; kB = 1; if (!quiet) fprintf(stderr, "awb: scene without signal (%.1f), keeping neutral\n", g95); }
                else if (r95 > 2 && b95 > 2) { kR = g95 / r95; kG = 1.0; kB = g95 / b95; }
            }
        }
        free(sr); free(sg); free(sb);
        if (kR <= 0 || kB <= 0) { kR = 1; kG = 1; kB = 1; }
    }
    /* 2a) noise reduction: 3x3 median per plane (cheap and does not invent colour). */
    if (denoise) {
        float *T = malloc(npix * sizeof(float));
        if (T) {
            for (int pasada = 0; pasada < 3; pasada++) {
                float *src = (pasada == 0) ? R : (pasada == 1) ? G : Bl;
                for (int y = 0; y < OH; y++) {
                    for (int x = 0; x < OW; x++) {
                        float v[9]; int n = 0;
                        for (int dy = -1; dy <= 1; dy++)
                            for (int dx = -1; dx <= 1; dx++) {
                                int yy = y + dy, xx = x + dx;
                                if (yy < 0 || yy >= OH || xx < 0 || xx >= OW) continue;
                                v[n++] = src[(size_t)yy * OW + xx];
                            }
                        /* insertion sort: at most 9 elements */
                        for (int i = 1; i < n; i++) { float k = v[i]; int j = i - 1; while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; } v[j + 1] = k; }
                        T[(size_t)y * OW + x] = v[n / 2];
                    }
                }
                memcpy(src, T, npix * sizeof(float));
            }
            free(T);
            if (!quiet) fprintf(stderr, "denoise: 3x3 median applied\n");
        }
    }

    /* 1c) CHROMA noise reduction: (R-G) and (B-G) are smoothed and reconstructed with
     * green untouched, so luminance and detail are not affected. */
    if (cdenoise) {
        float *d1 = malloc(npix * sizeof(float)), *d2 = malloc(npix * sizeof(float));
        float *t1 = malloc(npix * sizeof(float)), *t2 = malloc(npix * sizeof(float));
        if (d1 && d2 && t1 && t2) {
            for (size_t i = 0; i < npix; i++) {
                d1[i] = R[i] * kR - G[i] * kG;
                d2[i] = Bl[i] * kB - G[i] * kG;
            }
            for (int y = 0; y < OH; y++)
                for (int x = 0; x < OW; x++) {
                    double s1 = 0, s2 = 0; int n = 0;
                    for (int dy = -crad; dy <= crad; dy++) {
                        int yy = y + dy; if (yy < 0 || yy >= OH) continue;
                        for (int dx = -crad; dx <= crad; dx++) {
                            int xx = x + dx; if (xx < 0 || xx >= OW) continue;
                            size_t j = (size_t)yy * OW + xx;
                            s1 += d1[j]; s2 += d2[j]; n++;
                        }
                    }
                    t1[(size_t)y * OW + x] = (float)(s1 / n);
                    t2[(size_t)y * OW + x] = (float)(s2 / n);
                }
            if (csombra > 0) {
                /* Shadow chroma: where green is low, colour noise shows up as
                 * green/magenta blotches. (R-G,B-G) is blended with a weighted average
                 * over a shadow mask (tile means, bilinearly interpolated). The average
                 * is mask-weighted: a white area next to it does not bleed colour into the shadow. */
                int tw = (OW - 1) / csombra + 1, th = (OH - 1) / csombra + 1;
                double *st1 = calloc((size_t)tw * th, sizeof(double));
                double *st2 = calloc((size_t)tw * th, sizeof(double));
                double *std = calloc((size_t)tw * th, sizeof(double));
                if (st1 && st2 && std) {
                    for (int y = 0; y < OH; y++)
                        for (int x = 0; x < OW; x++) {
                            size_t i = (size_t)y * OW + x;
                            double g = G[i] * kG;
                            double w = (csombra1 - g) / (csombra1 - csombra0);
                            if (w <= 0) continue;
                            if (w > 1) w = 1;
                            w = w * w * (3 - 2 * w);
                            size_t t = (size_t)(y / csombra) * tw + (x / csombra);
                            st1[t] += t1[i] * w; st2[t] += t2[i] * w; std[t] += w;
                        }
                    for (int y = 0; y < OH; y++)
                        for (int x = 0; x < OW; x++) {
                            size_t i = (size_t)y * OW + x;
                            double g = G[i] * kG;
                            double w = (csombra1 - g) / (csombra1 - csombra0);
                            if (w <= 0) continue;
                            if (w > 1) w = 1;
                            w = w * w * (3 - 2 * w);
                            double fx = ((double)x + 0.5) / csombra - 0.5;
                            double fy = ((double)y + 0.5) / csombra - 0.5;
                            int x0 = (int)floor(fx), y0 = (int)floor(fy);
                            double dx = fx - x0, dy = fy - y0;
                            int xa = x0 < 0 ? 0 : (x0 >= tw ? tw - 1 : x0);
                            int xb = x0 + 1 < 0 ? 0 : (x0 + 1 >= tw ? tw - 1 : x0 + 1);
                            int ya = y0 < 0 ? 0 : (y0 >= th ? th - 1 : y0);
                            int yb = y0 + 1 < 0 ? 0 : (y0 + 1 >= th ? th - 1 : y0 + 1);
                            size_t ta = (size_t)ya * tw, tb = (size_t)yb * tw;
                            double d = (std[ta+xa] * (1-dx) + std[ta+xb] * dx) * (1-dy)
                                     + (std[tb+xa] * (1-dx) + std[tb+xb] * dx) * dy;
                            if (d <= 1e-9) continue;
                            double b1 = ((st1[ta+xa] * (1-dx) + st1[ta+xb] * dx) * (1-dy)
                                       + (st1[tb+xa] * (1-dx) + st1[tb+xb] * dx) * dy) / d;
                            double b2 = ((st2[ta+xa] * (1-dx) + st2[ta+xb] * dx) * (1-dy)
                                       + (st2[tb+xa] * (1-dx) + st2[tb+xb] * dx) * dy) / d;
                            t1[i] = (float)(t1[i] + w * (b1 - t1[i]));
                            t2[i] = (float)(t2[i] + w * (b2 - t2[i]));
                        }
                    if (!quiet) fprintf(stderr, "csombra: shadow chroma with tile %d and green thresholds %.0f-%.0f\n",
                                        csombra, csombra0, csombra1);
                }
                free(st1); free(st2); free(std);
            }
            for (size_t i = 0; i < npix; i++) {
                double g = G[i] * kG;
                R[i] = (float)((g + t1[i]) / (kR != 0 ? kR : 1));
                Bl[i] = (float)((g + t2[i]) / (kB != 0 ? kB : 1));
            }
            if (!quiet) fprintf(stderr, "cdenoise: chroma smoothed %dx%d (radius %d)\n",
                                2 * crad + 1, 2 * crad + 1, crad);
        }
        free(d1); free(d2); free(t1); free(t2);
    }

    /* 2b) adaptive white with the gains already applied: 99.9 percentile of the corrected
     * luminance. Black is NOT touched (the pedestal is not stretched). */
    if (!wfijo) {
        double *lv = malloc(200000 * sizeof(double));
        if (lv) {
            size_t k = 0; size_t paso = npix / 200000; if (!paso) paso = 1;
            for (size_t i = 0; i < npix && k < 200000; i += paso)
                lv[k++] = 0.25 * R[i] * kR + 0.5 * G[i] * kG + 0.25 * Bl[i] * kB;
            if (k) {
                qsort(lv, k, sizeof(double), cmpf_p);
                double p = lv[(size_t)(0.999 * (k - 1))];
                white = (p > 200) ? p : 200;
                if (white > 1023) white = 1023;
            }
            free(lv);
        }
    }
    /* 2c) LSC: computed from the flat-field (-F) or loaded from a file (-L). */
    if (flatfile) {
        if (lsc_desde_raw(flatfile, W, H, black, !quiet) != 0)
            fprintf(stderr, "lsc: could not use %s\n", flatfile);
    } else if (gridcolor) {
        FILE *gf = fopen(gridcolor, "r");
        int c = 0, r = 0, p = 0;
        if (gf && fscanf(gf, "%d %d %d", &c, &r, &p) == 3 && c == LSC_COLS && r == LSC_ROWS && p == 3) {
            for (int k = 0; k < 3; k++)
                for (int by = 0; by < LSC_ROWS; by++)
                    for (int bx = 0; bx < LSC_COLS; bx++)
                        if (fscanf(gf, "%f", &lsc[k][by][bx]) != 1) lsc[k][by][bx] = 1.0f;
            lsc_planos = 3;
            lsc_on = 1;
            if (!quiet) fprintf(stderr, "lsc: colour grid loaded from %s\n", gridcolor);
        } else {
            fprintf(stderr, "lsc: %s is invalid (expected %d %d 3)\n", gridcolor, LSC_COLS, LSC_ROWS);
        }
        if (gf) fclose(gf);
    } else if (gridfile) {
        FILE *gf = fopen(gridfile, "r");
        int c = 0, r = 0;
        if (gf && fscanf(gf, "%d %d", &c, &r) == 2 && c == LSC_COLS && r == LSC_ROWS) {
            for (int by = 0; by < LSC_ROWS; by++)
                for (int bx = 0; bx < LSC_COLS; bx++)
                    if (fscanf(gf, "%f", &lsc[0][by][bx]) != 1) lsc[0][by][bx] = 1.0f;
            for (int by = 0; by < LSC_ROWS; by++)
                for (int bx = 0; bx < LSC_COLS; bx++)
                    lsc[1][by][bx] = lsc[2][by][bx] = lsc[0][by][bx];
            lsc_planos = 1;
            lsc_on = 1;
            if (!quiet) fprintf(stderr, "lsc: grid loaded from %s\n", gridfile);
        } else {
            fprintf(stderr, "lsc: %s is invalid (expected %d %d)\n", gridfile, LSC_COLS, LSC_ROWS);
        }
        if (gf) fclose(gf);
    }
    if (savegrid && lsc_on) {
        FILE *gf = fopen(savegrid, "w");
        if (gf) {
            fprintf(gf, "%d %d\n", LSC_COLS, LSC_ROWS);
            for (int by = 0; by < LSC_ROWS; by++) {
                for (int bx = 0; bx < LSC_COLS; bx++) fprintf(gf, "%.5f ", lsc[0][by][bx]);
                fprintf(gf, "\n");
            }
            fclose(gf);
            if (!quiet) fprintf(stderr, "lsc: grid saved to %s\n", savegrid);
        }
    }
    if (savegridcolor && lsc_on) {
        FILE *gf = fopen(savegridcolor, "w");
        if (gf) {
            fprintf(gf, "%d %d 3\n", LSC_COLS, LSC_ROWS);
            for (int k = 0; k < 3; k++) {
                for (int by = 0; by < LSC_ROWS; by++) {
                    for (int bx = 0; bx < LSC_COLS; bx++) fprintf(gf, "%.5f ", lsc[k][by][bx]);
                    fprintf(gf, "\n");
                }
            }
            fclose(gf);
            if (!quiet) fprintf(stderr, "lsc: colour grid saved to %s\n", savegridcolor);
        }
    }

    /* 2d) adaptive white AFTER LSC (2026-12-23): 99.9 percentile of luma with the grid
     * already applied. Before, it was computed without the grid and with -L the corrected areas
     * went above white: measured in 124314 with the OTP grid, 46.6 % of pixels >=250 and 31.1 %
     * at 255 (none without the grid). The cap rises to 4096 because corrected luma can exceed
     * 1023. Without -L/-F nothing changes (lsc_on=0); with fixed -w it is not touched. */
    if (!wfijo && lsc_on) {
        double *lv = malloc(200000 * sizeof(double));
        if (lv) {
            size_t k = 0; size_t paso = npix / 200000; if (!paso) paso = 1;
            size_t total = 0, sat = 0;
            double sat_hi = 1023.0 - black - 10.0;
            for (size_t i = 0; i < npix && k < 200000; i += paso) {
                total++;
                if (R[i] >= sat_hi || G[i] >= sat_hi || Bl[i] >= sat_hi) sat++;
                int x = (int)(i % OW), y = (int)(i / OW);
                double lgR = lsc_gain(x, y, OW, OH, 0);
                double lgG = lsc_gain(x, y, OW, OH, 1);
                double lgB = lsc_gain(x, y, OW, OH, 2);
                lv[k++] = 0.25 * R[i] * kR * lgR + 0.5 * G[i] * kG * lgG + 0.25 * Bl[i] * kB * lgB;
            }
            if (k) {
                qsort(lv, k, sizeof(double), cmpf_p);
                double p = lv[(size_t)(0.999 * (k - 1))];
                white = (p > 200) ? p : 200;
                if (white > 4096) white = 4096;
                /* 2026-12-23: with a significant part of the sensor clipped (>10 % of pixels
                 * with some channel near saturation; 154048: 36.5 %), p99.9 after LSC goes to
                 * 3000-4000 and rescaling darkens the frame. White cap to the sensor full scale
                 * (1023 with the pedestal): clipped highlights come out white and midtones keep
                 * the exposure. 153834: 0 %; 154242: 5.1 % (does not trigger). */
                if (total && sat * 10 > total && white > 1023.0) white = 1023.0;
            }
            free(lv);
        }
    }
    kR *= tR; kB *= tB;
    if (!quiet) fprintf(stderr, "awb: kr=%.4f kg=%.4f kb=%.4f (black=%.0f white=%.0f tint=%.2f,%.2f)\n", kR, kG, kB, black, white, tR, tB);
    /* 3) 24-bit bottom-up BMP, with colour matrix, gamma and fixed levels */
    double esc = 255.0 / cam_clipd(white - black, 1, 65535);
    int fila = (OW * 3 + 3) & ~3;
    size_t imgsz = (size_t)fila * OH;
    unsigned char *pix = calloc(imgsz, 1);
    if (!pix) return 1;
    for (int y = 0; y < OH; y++) {
        unsigned char *dst = pix + (size_t)(OH - 1 - y) * fila;
        for (int x = 0; x < OW; x++) {
            size_t i = (size_t)y * OW + x;
            /* One gain per channel, not per pixel: at the demosaic output each pixel already
             * has R, G and B, and its Bayer phase says nothing about the pixel's colour. (With a single
             * grid all three return the same and it behaves as before.) */
            double lgR = lsc_gain(x, y, OW, OH, 0);
            double lgG = lsc_gain(x, y, OW, OH, 1);
            double lgB = lsc_gain(x, y, OW, OH, 2);
            double r = R[i] * kR * lgR, g = G[i] * kG * lgG, b = Bl[i] * kB * lgB;
            double r2 = M[0] * r + M[1] * g + M[2] * b;
            double g2 = M[3] * r + M[4] * g + M[5] * b;
            double b2 = M[6] * r + M[7] * g + M[8] * b;
            double lum = (r2 + g2 + b2) / 3.0;
            r2 = lum + (r2 - lum) * sat; g2 = lum + (g2 - lum) * sat; b2 = lum + (b2 - lum) * sat;
            double t = cam_clipd(r2 * esc / 255.0, 0, 1), tg = cam_clipd(g2 * esc / 255.0, 0, 1), tb = cam_clipd(b2 * esc / 255.0, 0, 1);
            double e = 1.0 / gamma;
            double ot = pow(t, e), og = pow(tg, e), ob = pow(tb, e);
            if (scurve > 0) {
                double st = ot * ot * (3 - 2 * ot), sg = og * og * (3 - 2 * og), sb = ob * ob * (3 - 2 * ob);
            ot = ot * (1 - scurve) + st * scurve;
            og = og * (1 - scurve) + sg * scurve;
            ob = ob * (1 - scurve) + sb * scurve;
        }
            if (hdesat > 0) {
                /* Highlights: as the channel maximum approaches saturation, colour converges
                 * to luma. Without this the clipped sky comes out pink: R has a 2.79 gain
                 * from the tint and clips much earlier than G and B (which stay around 230). */
                double yl = 0.299 * ot + 0.587 * og + 0.114 * ob;
                double mx = ot; if (og > mx) mx = og; if (ob > mx) mx = ob;
                double f = (mx - hdesat) / (1.0 - hdesat);
                if (f > 0) {
                    if (f > 1) f = 1;
                    ot += f * (yl - ot);
                    og += f * (yl - og);
                    ob += f * (yl - ob);
                }
            }
            dst[x * 3 + 0] = (unsigned char)(ob * 255.0 + 0.5);
            dst[x * 3 + 1] = (unsigned char)(og * 255.0 + 0.5);
            dst[x * 3 + 2] = (unsigned char)(ot * 255.0 + 0.5);
        }
    }
    if (cam_escribir_bmp24(argv[2], pix, OW, OH) != 0) { perror("fopen"); return 1; }
    free(buf); free(raw); free(R); free(G); free(Bl); free(pix);
    return 0;
}
