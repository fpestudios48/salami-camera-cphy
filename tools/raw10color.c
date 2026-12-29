// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10color.c - RAW10 MIPI (4096x3072) -> BMP 24 bits con balance de blancos de verdad.
 *
 * Por que existe (2026-12-09): raw10bmp/raw10jpg estiran los percentiles DE CADA IMAGEN y
 * calculan el gris-mundo sobre toda la escena SIN restar el nivel de negro (el pedestal esta
 * en 64 counts), asi que las ganancias salen casi neutras y el color queda verde/magenta.
 * Este programa:
 *   - resta negro fijo (por defecto 64) y recorta a 0;
 *   - estima el balance de blancos con shades-of-gray (Minkowski p=6) sobre la imagen,
 *     o usa ganancias fijas con -k;
 *   - mapea con niveles FIJOS (negro..blanco) y gamma, sin auto-niveles por frame;
 *   - opcional: matriz de color 3x3 (-m), saturacion (-s).
 *
 * Uso: raw10color in.raw out.bmp [w] [h] [bloque] [opciones]
 *   bloque    tamano de bloque del demosaico. 2 = promedia el cuadro de Bayer (mitad de
 *             resolucion, es la ruta de la vista previa); 1 = resolucion completa (4096x3072),
 *             pensado para la foto.
 *   -b N      nivel de negro (default 64)
 *   -w N      nivel de blanco (default 1023)
 *   -g X      gamma (default 2.2; 1 = lineal)
 *   -s X      saturacion (default 1.10)
 *   -k R,G,B  ganancias AWB fijas (default: blanco por percentiles p95)
 *   --gris-mundo  AWB gris-mundo de la escena (medias R,G,B con pedestal, como
 *             raw10jpg): kr=mg/mr, kb=mg/mb. Se adapta a la luz de cada toma.
 *   --tinte R,B  multiplica las ganancias kr y kb (compensacion de tinte fija,
 *             calibrada contra OOS; default 1,1).
 *   --hdesat K  desatura hacia la luma las altas luces cuyo maximo de canal supera K
 *             (0..1, sobre la salida gamma; default 0 = apagado). Con K=0.78 las
 *             luces recortadas del sensor salen BLANCAS en vez de rosadas por la
 *             ganancia de rojo del AWB (medido 2026-12-27: cielo R/G 1,08 -> 1,00).
 *   --csombra N  con -C: suaviza la crominancia SOLO en sombras (mascara por la verde)
 *             con teselas de N pixeles; quita el moteado verde/magenta de los
 *             marcos oscuros sin tocar el detalle ni el color fuera de sombra
 *             (medido 2026-12-27 en 7 escenas: croma HF en sombra -7..-50 %,
 *             L/R-G/B-G globales iguales; default 0 = apagado)
 *   --csombra-umbral A,B  verde (lineal, con ganancias) de peso 1 en A y 0 en B
 *             (default 20,120)
 *   -m m0,..,m8  matriz de color fila a fila (default: identidad)
 *   -D 0|1|2  solo con bloque 1: 0 = bilineal, 1 = diferencias de color,
 *             2 = Malvar-He-Cutler (bilineal corregido por gradiente, default)
 *   -q        no imprime las ganancias
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

static double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
/* La rejilla LSC se guarda por canal (R, G, B). La de la OTP trae uno solo: en ese caso se copia a
 * los tres y se comporta como antes. La del flat-field trae tres y corrige tambien el color de la
 * esquina, que es lo que queda torcido cuando solo se corrige el brillo. */
#define LSC_COLS 32
#define LSC_ROWS 24
static float lsc[3][LSC_ROWS][LSC_COLS];
static int lsc_on = 0;
static int lsc_planos = 1;
/* --- Demosaico a resolucion completa (bloque 1). Patron SGRBG10: R en (par,par),
 * B en (impar,impar), G en el resto. Tres modos:
 *   0 = bilineal clasico (midio menos error que las diferencias de color en el banco
 *       cam-demosaic-test.py: MAE 1,10 vs 1,20 sin ruido y 7,96 vs 8,89 con ruido);
 *   1 = diferencias de color: verde bilineal y despues (R-G) y (B-G) interpoladas como planos
 *       propios, como hacen los ISP. Suaviza mas la crominancia (en la cocina real, sd de
 *       (R-G) 9,81 vs 10,34) y por eso puede interesar de noche;
 *   2 = Malvar-He-Cutler (2004): filtros lineales 5x5 que corrigen el bilineal con el gradiente
 *       local. Es el default desde 2026-12-27 por medirse en RAW reales (122148, recorte 1:1 del
 *       edificio: gradiente 4,02 -> 4,26 = +6 %, ruido local 2,78 -> 3,09 = +11 %). OJO: en el
 *       banco sintetico cam-demosaic-test.py el bilineal da menos MAE (1,10 vs 1,24 en bordes;
 *       7,96 vs 9,33 con ruido); lo que importa aqui es el RAW real.
 * Los bordes se resuelven por espejo (conserva la fase Bayer). El pedestal se resta una vez
 * por muestra. */
static int demo_mode = 2;

static inline uint16_t raw_at(const uint16_t *P, int W, int H, int y, int x) {
    /* Espejo, no clamp: al reflejar se conserva la PARIDAD (fase Bayer) del borde. Con clamp
     * se repetia el mismo pixel de otra fase y la ultima fila/columna salia con el canal
     * equivocado (medido 2026-12-10: fila 15 de una imagen plana daba 201 en vez de 100). */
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

/* Media de la cruz (verde interpolado en una celda R/B) y de la diagonal (canal opuesto). */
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

/* Malvar-He-Cutler (2004) sobre el patron SGRBG10 (R en par,par; B en impar,impar).
 * Copia Q con dos muestras de borde espejo por lado para indexar los 5x5 sin llamar a raw_at
 * por pixel. Devuelve 0 si lo hizo; -1 si no hay memoria (el llamador cae a bilineal). */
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
            else if (!(y & 1)) { r = a; g = q[0]; b = at; }   /* G en fila R */
            else { r = at; g = q[0]; b = a; }                /* G en fila B */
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
        mode = 0;                             /* sin memoria: se queda en bilineal */
    }
    if ((W & 1) || (H & 1)) mode = 0;      /* la rejilla de croma pide dimensiones pares */
    size_t np = (size_t)W * H;
    float *Gp = malloc(np * sizeof(float));
    if (!Gp) return;
    /* 1) verde en todas las celdas (en las verdes es el propio dato) */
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
        /* 2) planos de diferencia de color en sus celdas (cuarto de resolucion) */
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
    /* 3) reconstruccion */
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            int c = r10_canal(y, x);
            double g = Gp[i];
            double r, b;
            if (mode) {
                int gy = y / 2, gx = x / 2;
                double rg, bg;
                if (c == 0) {                    /* celda R: su plano y B interpolado de la diagonal */
                    rg = grid_at(RG, gw, gh, gy, gx);
                    bg = (grid_at(BG, gw, gh, gy - 1, gx - 1) + grid_at(BG, gw, gh, gy - 1, gx) +
                          grid_at(BG, gw, gh, gy, gx - 1) + grid_at(BG, gw, gh, gy, gx)) / 4.0;
                } else if (c == 2) {             /* celda B: simetrico */
                    bg = grid_at(BG, gw, gh, gy, gx);
                    rg = (grid_at(RG, gw, gh, gy, gx) + grid_at(RG, gw, gh, gy, gx + 1) +
                          grid_at(RG, gw, gh, gy + 1, gx) + grid_at(RG, gw, gh, gy + 1, gx + 1)) / 4.0;
                } else if (!(y & 1)) {           /* verde con R a los lados */
                    rg = (grid_at(RG, gw, gh, gy, gx) + grid_at(RG, gw, gh, gy, gx + 1)) / 2.0;
                    bg = (grid_at(BG, gw, gh, gy - 1, gx) + grid_at(BG, gw, gh, gy, gx)) / 2.0;
                } else {                         /* verde con R arriba/abajo */
                    rg = (grid_at(RG, gw, gh, gy, gx) + grid_at(RG, gw, gh, gy + 1, gx)) / 2.0;
                    bg = (grid_at(BG, gw, gh, gy, gx - 1) + grid_at(BG, gw, gh, gy, gx)) / 2.0;
                }
                r = g + rg;
                b = g + bg;
            } else {                             /* bilineal puro */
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

/* Media de verde (sin negro) por bloque de la imagen actual, sobre un RAW dado. */
static int lsc_desde_raw(const char *path, int W, int H, double black, int verbose) {
    uint8_t *buf; size_t bufsz;
    if (r10_read((char *)path, &buf, &bufsz)) return -1;
    if (bufsz < (size_t)W * H * 10 / 8) { free(buf); return -1; }
    static double sum[3][LSC_ROWS][LSC_COLS];
    static long cnt[3][LSC_ROWS][LSC_COLS];
    memset(sum, 0, sizeof sum); memset(cnt, 0, sizeof cnt);
    uint16_t px[4];
    /* Los cuatro fotositos del patron, cada uno a su canal: la rejilla tiene que corregir tambien
     * el color de la esquina. (Antes se muestreaba cada 4 pixeles, que solo caen en R, y el
     * comentario decia "solo verdes": daba igual, porque una rejilla de un canal no distingue.) */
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
        /* referencia por canal: media de los bloques centrales de ese mismo canal */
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
            fprintf(stderr, "lsc[%s]: esquinas=%.3f/%.3f/%.3f/%.3f centro=%.3f\n",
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
    if (argc < 3) { fprintf(stderr, "uso: %s in.raw out.bmp [w] [h] [bloque] [-b N] [-w N] [-g X] [-s X] [-k R,G,B | --gris-mundo] [--tinte R,B] [--hdesat K] [--csombra N] [--csombra-umbral A,B] [-m 9 numeros] [-D 0|1|2] [-q] [-r N]\n               [-F flat.raw] [-L rejilla.txt | --grid-color rejilla3.txt] [--save-grid f] [--save-grid-color f]\n", argv[0]); return 2; }
    int W = 4096, H = 3072, B = 2;
    if (argc > 3 && argv[3][0] != '-') W = atoi(argv[3]);
    if (argc > 4 && argv[4][0] != '-') H = atoi(argv[4]);
    if (argc > 5 && argv[5][0] != '-') B = atoi(argv[5]);
    double black = 64, white = 1023, gamma = 2.2, sat = 1.10; int wfijo = 0;
    /* El filtro de crominancia escala con la resolucion de salida: 5x5 a 4096 se queda cerca de
     * la huella relativa de 3x3 a 2048. Medido en el movil el 2026-12-10: ruido de croma en
     * plano 3,50 -> 2,60 (-26 %), tiempo 3,70 -> 3,68 s y Laplaciano de luma 1,71 -> 1,73.
     * -r N lo fuerza. Detalle: RE/CAMARA-FULLRES-LSC-EN-MOVIL-2026-12-10.md seccion 8. */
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
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) { if (sscanf(argv[++i], "%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf", &M[0],&M[1],&M[2],&M[3],&M[4],&M[5],&M[6],&M[7],&M[8]) != 9) { fprintf(stderr, "matriz: hacen falta 9 numeros\n"); return 2; } }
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
        fprintf(stderr, "parametros fuera de rango\n");
        return 2;
    }
    uint8_t *buf; size_t bufsz;
    if (r10_read(argv[1], &buf, &bufsz)) { fprintf(stderr, "no puedo leer %s\n", argv[1]); return 1; }
    size_t esperado = (size_t)W * H * 10 / 8;
    if (bufsz < esperado) { fprintf(stderr, "tamano %zu < %zu\n", bufsz, esperado); return 1; }
    int full = (B == 1);
    int OW = full ? W : W / B, OH = full ? H : H / B;
    if (OW <= 0 || OH <= 0) {
        fprintf(stderr, "bloque %d no cabe en %dx%d\n", B, W, H);
        return 2;
    }
    size_t npix = (size_t)OW * OH;
    float *R = malloc(npix * sizeof(float)), *G = malloc(npix * sizeof(float)), *Bl = malloc(npix * sizeof(float));
    if (!R || !G || !Bl) return 1;
    uint16_t px[4];
    uint16_t *raw = NULL;
    if (full) {
        /* bloque 1: demosaico a resolucion completa (todo el frame) */
        raw = malloc((size_t)W * H * sizeof(uint16_t));
        if (!raw) return 1;
        for (size_t p = 0; p < (size_t)W * H; p++) {
            if ((p / 4) * 5 + 5 > bufsz) { raw[p] = 0; continue; }
            r10_unpack(buf, bufsz, p / 4, px);
            raw[p] = px[p % 4];
        }
        demo_full(raw, W, H, black, demo_mode, 0, R, G, Bl);
        if (!quiet) fprintf(stderr, "demosaico: %s %dx%d\n", demo_mode == 2 ? "malvar" : demo_mode ? "diferencias de color" : "bilineal", OW, OH);
    } else {
    /* 1) demosaico por bloques + resta de negro */
    /* Iterar la rejilla de SALIDA (OW x OH), no por < W/H: con W/H no
     * divisibles por B se escribian ceil(W/B)*ceil(H/B) elementos en un array
     * de floor(W/B)*floor(H/B) (heap overflow; ASan 10x10 B=4). */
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
    /* 1d) promedio temporal (ruido de noche): cada RAW extra se suma al principal. Con 3 tomas el
     * ruido aleatorio baja ~1/sqrt(3), que es lo que hace falta cuando sube el VTS (2026-12-10). */
    for (int e = 0; e < nextra; e++) {
        uint8_t *b2 = NULL; size_t s2 = 0;
        if (r10_read((char *)extra[e], &b2, &s2) || s2 < (size_t)W * H * 10 / 8) {
            fprintf(stderr, "extra: no puedo leer %s\n", extra[e]); free(b2); continue;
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
            /* OJO: hay que restar el negro tambien aqui; si no, cada toma extra suma su pedestal
             * (64 counts) y el promedio sale lavado (medido 2026-12-10: media 134 vs 33). */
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
        if (!quiet) fprintf(stderr, "temporal: %d tomas promediadas\n", nextra + 1);
    }
    /* 2) balance de blancos: "white patch" por percentiles (2026-12-10).
     * Con una lampara o una superficie clara en el encuadre, lo mas brillante NO saturado es el
     * blanco de la escena; la media de toda la imagen se deja llevar por la lampara y saca la foto
     * verde (medido: mesa blanca con antorcha, R 65 / G 92 / B 58). Se toma el percentil 95 de cada
     * plano y se normaliza al verde. Si no hay senal suficiente, neutro. */
    if (awb_gris) {
        /* AWB por escena: gris-mundo sobre toda la imagen, con el pedestal incluido
         * en las medias (mismo criterio que raw10jpg, validado el 2026-12-27 contra
         * OOS en 7 escenas: kr 1,18-1,86 / kb 1,14-2,12 segun la luz). */
        double sr = 0, sg = 0, sb = 0;
        for (size_t i = 0; i < npix; i++) { sr += R[i]; sg += G[i]; sb += Bl[i]; }
        sr = sr / (double)npix + black; sg = sg / (double)npix + black; sb = sb / (double)npix + black;
        if (sg > 1 && sr > 1 && sb > 1) { kR = sg / sr; kB = sg / sb; kG = 1.0; kfijo = 1; }
        if (!quiet) fprintf(stderr, "awb: gris-mundo escena R=%.1f G=%.1f B=%.1f (con negro=%.0f)\n", sr, sg, sb, black);
    } else if (!kfijo) {
        size_t paso = npix / 200000; if (!paso) paso = 1;
        double *sr = malloc(200001 * sizeof(double)), *sg = malloc(200001 * sizeof(double)), *sb = malloc(200001 * sizeof(double));
        size_t k = 0;
        if (sr && sg && sb) {
            /* 2026-12-23: la saturacion del sensor es 1023-64=959 en las unidades de abajo
             * (R,G,B ya sin pedestal), no 990: con 990 no se excluia ningun pixel y en una
             * escena recortada el p95 salia 959 en los tres canales -> AWB 1/1/1 (tinte verde,
             * medido en 154048 con el AE por mediana). Se excluye a partir de sat-20. */
            double sat_awb = 1023.0 - black - 20.0;
            for (size_t i = 0; i < npix && k < 200000; i += paso) {
                if (G[i] < 3) continue;
                if (R[i] > sat_awb || G[i] > sat_awb || Bl[i] > sat_awb) continue;  /* saturados: no son blanco util */
                sr[k] = R[i]; sg[k] = G[i]; sb[k] = Bl[i]; k++;
            }
            if (k > 100) {
                qsort(sr, k, sizeof(double), cmpf_p);
                qsort(sg, k, sizeof(double), cmpf_p);
                qsort(sb, k, sizeof(double), cmpf_p);
                double r95 = sr[(size_t)(0.95 * (k - 1))];
                double g95 = sg[(size_t)(0.95 * (k - 1))];
                double b95 = sb[(size_t)(0.95 * (k - 1))];
                if (g95 < 6) { kR = 1; kG = 1; kB = 1; if (!quiet) fprintf(stderr, "awb: escena sin senal (%.1f), se deja neutro\n", g95); }
                else if (r95 > 2 && b95 > 2) { kR = g95 / r95; kG = 1.0; kB = g95 / b95; }
            }
        }
        free(sr); free(sg); free(sb);
        if (kR <= 0 || kB <= 0) { kR = 1; kG = 1; kB = 1; }
    }
    /* 2a) reduccion de ruido: mediana 3x3 por plano (barata y sin inventar color). */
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
                        /* insercion: 9 elementos como mucho */
                        for (int i = 1; i < n; i++) { float k = v[i]; int j = i - 1; while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; } v[j + 1] = k; }
                        T[(size_t)y * OW + x] = v[n / 2];
                    }
                }
                memcpy(src, T, npix * sizeof(float));
            }
            free(T);
            if (!quiet) fprintf(stderr, "denoise: mediana 3x3 aplicada\n");
        }
    }

    /* 1c) reduccion de ruido de CROMINANCIA: se suavizan (R-G) y (B-G) y se reconstruye con el
     * verde intacto, asi la luminancia y el detalle no se tocan. */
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
                /* Croma de sombras: donde la verde es baja el ruido de color se ve como
                 * manchas verdes/magentas. Se funde (R-G,B-G) con una media ponderada por
                 * una mascara de sombra (media por teselas, interpolada bilineal). La media
                 * es ponderada por la mascara: un blanco al lado no mete color en la sombra. */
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
                    if (!quiet) fprintf(stderr, "csombra: croma de sombras con tesela %d y umbral verde %.0f-%.0f\n",
                                        csombra, csombra0, csombra1);
                }
                free(st1); free(st2); free(std);
            }
            for (size_t i = 0; i < npix; i++) {
                double g = G[i] * kG;
                R[i] = (float)((g + t1[i]) / (kR != 0 ? kR : 1));
                Bl[i] = (float)((g + t2[i]) / (kB != 0 ? kB : 1));
            }
            if (!quiet) fprintf(stderr, "cdenoise: crominancia suavizada %dx%d (radio %d)\n",
                                2 * crad + 1, 2 * crad + 1, crad);
        }
        free(d1); free(d2); free(t1); free(t2);
    }

    /* 2b) blanco adaptativo con las ganancias ya aplicadas: percentil 99,9 de la luminancia
     * corregida. El negro NO se toca (el pedestal no se estira). */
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
    /* 2c) LSC: se calcula del flat-field (-F) o se carga de un fichero (-L). */
    if (flatfile) {
        if (lsc_desde_raw(flatfile, W, H, black, !quiet) != 0)
            fprintf(stderr, "lsc: no pude usar %s\n", flatfile);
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
            if (!quiet) fprintf(stderr, "lsc: rejilla de color cargada de %s\n", gridcolor);
        } else {
            fprintf(stderr, "lsc: %s no vale (esperaba %d %d 3)\n", gridcolor, LSC_COLS, LSC_ROWS);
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
            if (!quiet) fprintf(stderr, "lsc: rejilla cargada de %s\n", gridfile);
        } else {
            fprintf(stderr, "lsc: %s no vale (esperaba %d %d)\n", gridfile, LSC_COLS, LSC_ROWS);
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
            if (!quiet) fprintf(stderr, "lsc: rejilla guardada en %s\n", savegrid);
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
            if (!quiet) fprintf(stderr, "lsc: rejilla de color guardada en %s\n", savegridcolor);
        }
    }

    /* 2d) blanco adaptativo DESPUES de la LSC (2026-12-23): percentil 99,9 de la luma con la
     * rejilla ya aplicada. Antes se calculaba sin rejilla y con -L las zonas corregidas se iban
     * por encima del blanco: medido en 124314 con la rejilla OTP, 46,6 % de pixeles >=250 y 31,1 %
     * a 255 (ninguno sin rejilla). El tope sube a 4096 porque la luma corregida puede pasar de 1023.
     * Sin -L/-F no cambia nada (lsc_on=0); con -w fijo no se toca. */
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
                /* 2026-12-23: con una parte apreciable del sensor recortada (>10 % de pixeles
                 * con algun canal cerca de la saturacion; 154048: 36,5 %), el p99.9 tras LSC se
                 * va a 3000-4000 y el reescalado oscurece el cuadro. Tope de blanco al fondo de
                 * escala del sensor (1023 con el pedestal): las luces recortadas salen blancas
                 * y los medios conservan la exposicion. 153834: 0 %; 154242: 5,1 % (no salta). */
                if (total && sat * 10 > total && white > 1023.0) white = 1023.0;
            }
            free(lv);
        }
    }
    kR *= tR; kB *= tB;
    if (!quiet) fprintf(stderr, "awb: kr=%.4f kg=%.4f kb=%.4f (negro=%.0f blanco=%.0f tinte=%.2f,%.2f)\n", kR, kG, kB, black, white, tR, tB);
    /* 3) BMP 24 bits bottom-up, con matriz de color, gamma y niveles fijos */
    double esc = 255.0 / clampd(white - black, 1, 65535);
    int fila = (OW * 3 + 3) & ~3;
    size_t imgsz = (size_t)fila * OH;
    unsigned char *pix = calloc(imgsz, 1);
    if (!pix) return 1;
    for (int y = 0; y < OH; y++) {
        unsigned char *dst = pix + (size_t)(OH - 1 - y) * fila;
        for (int x = 0; x < OW; x++) {
            size_t i = (size_t)y * OW + x;
            /* Una ganancia por canal, no una por pixel: en la salida del demosaico cada pixel ya
             * tiene R, G y B, y su fase de Bayer no dice nada del color de ese pixel. (Con una sola
             * rejilla las tres devuelven lo mismo y se comporta como antes.) */
            double lgR = lsc_gain(x, y, OW, OH, 0);
            double lgG = lsc_gain(x, y, OW, OH, 1);
            double lgB = lsc_gain(x, y, OW, OH, 2);
            double r = R[i] * kR * lgR, g = G[i] * kG * lgG, b = Bl[i] * kB * lgB;
            double r2 = M[0] * r + M[1] * g + M[2] * b;
            double g2 = M[3] * r + M[4] * g + M[5] * b;
            double b2 = M[6] * r + M[7] * g + M[8] * b;
            double lum = (r2 + g2 + b2) / 3.0;
            r2 = lum + (r2 - lum) * sat; g2 = lum + (g2 - lum) * sat; b2 = lum + (b2 - lum) * sat;
            double t = clampd(r2 * esc / 255.0, 0, 1), tg = clampd(g2 * esc / 255.0, 0, 1), tb = clampd(b2 * esc / 255.0, 0, 1);
            double e = 1.0 / gamma;
            double ot = pow(t, e), og = pow(tg, e), ob = pow(tb, e);
            if (scurve > 0) {
                double st = ot * ot * (3 - 2 * ot), sg = og * og * (3 - 2 * og), sb = ob * ob * (3 - 2 * ob);
            ot = ot * (1 - scurve) + st * scurve;
            og = og * (1 - scurve) + sg * scurve;
            ob = ob * (1 - scurve) + sb * scurve;
        }
            if (hdesat > 0) {
                /* Altas luces: al acercarse al maximo del canal, el color converge a la
                 * luma. Sin esto el cielo recortado sale rosado: R tiene ganancia 2,79
                 * por el tinte y recorta mucho antes que G y B (que se quedan en ~230). */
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
    FILE *f = fopen(argv[2], "wb");
    if (!f) { perror("fopen"); return 1; }
    unsigned char hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    uint32_t fsz = (uint32_t)(54 + imgsz); memcpy(hdr + 2, &fsz, 4);
    uint32_t off = 54; memcpy(hdr + 10, &off, 4);
    uint32_t hs = 40; memcpy(hdr + 14, &hs, 4);
    int32_t ww = OW, hh = OH; memcpy(hdr + 18, &ww, 4); memcpy(hdr + 22, &hh, 4);
    uint16_t planos = 1; memcpy(hdr + 26, &planos, 2);
    uint16_t bpp = 24; memcpy(hdr + 28, &bpp, 2);
    memcpy(hdr + 34, &imgsz, 4);
    fwrite(hdr, 1, 54, f); fwrite(pix, 1, imgsz, f); fclose(f);
    free(buf); free(raw); free(R); free(G); free(Bl); free(pix);
    return 0;
}
