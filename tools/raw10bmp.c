/* raw10bmp.c — convierte RAW10 MIPI (4096x3072) a BMP RGB de vista previa.
 * Sin dependencias: pensado para compilarse en el movil (gcc) y usarse desde salami-foto.
 * Uso: raw10bmp in.raw out.bmp [ancho] [alto] [bloque]
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

static uint8_t *buf;
static size_t bufsz;

static int leer(const char *ruta) {
    FILE *f = fopen(ruta, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return -1; }
    buf = malloc((size_t)n);
    if (!buf) { fclose(f); return -1; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); return -1; }
    fclose(f); bufsz = (size_t)n; return 0;
}

static inline int desempacar(size_t grupo, uint16_t *px) {
    size_t o = grupo * 5;
    if (o + 5 > bufsz) return -1;
    uint8_t b0=buf[o], b1=buf[o+1], b2=buf[o+2], b3=buf[o+3], b4=buf[o+4];
    px[0] = (uint16_t)((b0 << 2) | ((b4 >> 6) & 3));
    px[1] = (uint16_t)((b1 << 2) | ((b4 >> 4) & 3));
    px[2] = (uint16_t)((b2 << 2) | ((b4 >> 2) & 3));
    px[3] = (uint16_t)((b3 << 2) | (b4 & 3));
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "uso: %s in.raw out.bmp [w] [h] [bloque]\n", argv[0]); return 2; }
    int W = argc > 3 ? atoi(argv[3]) : 4096;
    int H = argc > 4 ? atoi(argv[4]) : 3072;
    int B = argc > 5 ? atoi(argv[5]) : 4;
    if (W <= 0 || H <= 0 || B <= 0) return 2;
    if (leer(argv[1])) { fprintf(stderr, "no puedo leer %s\n", argv[1]); return 1; }
    size_t esperado = (size_t)W * H * 10 / 8;
    if (bufsz < esperado) { fprintf(stderr, "tamano %zu < %zu\n", bufsz, esperado); return 1; }

    int OW = W / B, OH = H / B;
    size_t npix = (size_t)OW * OH;
    float *R = malloc(npix * sizeof(float));
    float *G = malloc(npix * sizeof(float));
    float *Bl = malloc(npix * sizeof(float));
    if (!R || !G || !Bl) return 1;
    float rmin=1e9f, rmax=-1e9f;
    size_t idx = 0;
    uint16_t px[4];
    for (int by = 0; by < H; by += B) {
        for (int bx = 0; bx < W; bx += B) {
            double sr=0, sg=0, sb=0; int nr=0, ng=0, nb=0;
            for (int y = by; y < by + B; y++) {
                for (int x = bx; x < bx + B; x++) {
                    size_t p = (size_t)y * W + x;
                    if (desempacar(p / 4, px)) continue;
                    int v = px[p % 4];
                    int es_r = ((y & 1) == 0) && ((x & 1) == 0);
                    int es_b = ((y & 1) == 1) && ((x & 1) == 1);
                    /* SRGGB10: fila par R G, fila impar G B */
                    if (es_r) { sr += v; nr++; }
                    else if (es_b) { sb += v; nb++; }
                    else { sg += v; ng++; }
                }
            }
            float r = nr ? (float)(sr / nr) : 0.0f;
            float g = ng ? (float)(sg / ng) : 0.0f;
            float b = nb ? (float)(sb / nb) : 0.0f;
            R[idx] = r; G[idx] = g; Bl[idx] = b;
            float media = (r + g + b) / 3.0f;
            if (media < rmin) rmin = media;
            if (media > rmax) rmax = media;
            idx++;
        }
    }
    if (rmax <= rmin) rmax = rmin + 0.5f;
    /* balance de blancos gris-mundo */
    double sumr=0, sumg=0, sumb=0;
    for (size_t i = 0; i < npix; i++) { sumr += R[i]; sumg += G[i]; sumb += Bl[i]; }
    double kr = sumr > 1 ? sumg / sumr : 1.0;
    double kb = sumb > 1 ? sumg / sumb : 1.0;
    /* BMP 24 bits bottom-up */
    int fila = (OW * 3 + 3) & ~3;
    size_t imgsz = (size_t)fila * OH;
    unsigned char *pix = calloc(imgsz, 1);
    if (!pix) return 1;
    for (int y = 0; y < OH; y++) {
        unsigned char *dst = pix + (size_t)(OH - 1 - y) * fila;
        for (int x = 0; x < OW; x++) {
            size_t i = (size_t)y * OW + x;
            double r = R[i] * kr, g = G[i], b = Bl[i] * kb;
            double n = (r + g + b) / 3.0;
            double t = (n - rmin) / (rmax - rmin);
            if (t < 0) t = 0; if (t > 1) t = 1;
            double gamma = pow(t, 1.0 / 2.2);
            double esc = (n > 1.0) ? (gamma * 255.0 / n) : 0.0;
            double lum = (r + g + b) / 3.0;
            r = lum + (r - lum) * 1.35; g = lum + (g - lum) * 1.35; b = lum + (b - lum) * 1.35;
            int rr = (int)(r * esc), gg = (int)(g * esc), bb = (int)(b * esc);
            if (rr > 255) rr = 255; if (gg > 255) gg = 255; if (bb > 255) bb = 255;
            dst[x*3+0] = (unsigned char)bb;
            dst[x*3+1] = (unsigned char)gg;
            dst[x*3+2] = (unsigned char)rr;
        }
    }
    FILE *f = fopen(argv[2], "wb");
    if (!f) { perror("fopen"); return 1; }
    unsigned char hdr[54] = {0};
    hdr[0]='B'; hdr[1]='M';
    uint32_t fsz = 54 + (uint32_t)imgsz;
    memcpy(hdr+2, &fsz, 4);
    uint32_t off = 54; memcpy(hdr+10, &off, 4);
    uint32_t hs = 40; memcpy(hdr+14, &hs, 4);
    int32_t ww = OW, hh = OH;
    memcpy(hdr+18, &ww, 4); memcpy(hdr+22, &hh, 4);
    uint16_t planes = 1, bpp = 24;
    memcpy(hdr+26, &planes, 2); memcpy(hdr+28, &bpp, 2);
    uint32_t imsz = (uint32_t)imgsz; memcpy(hdr+34, &imsz, 4);
    fwrite(hdr, 1, 54, f); fwrite(pix, 1, imgsz, f); fclose(f);
    printf("bmp %dx%d listo (%s)\n", OW, OH, argv[2]);
    return 0;
}
