// SPDX-License-Identifier: AGPL-3.0-or-later
/* hdrfuse: fusion de exposiciones (Mertens) para imagenes BMP 24-bit del pipeline.
 * Uso: hdrfuse out.bmp in1.bmp in2.bmp [in3.bmp ...]
 * Pesos: contraste (laplaciano), saturacion y buena exposicion (gaussiana en 0.5).
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

typedef struct { int w, h, stride; unsigned char *px; } img;

static img *leer_bmp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }
    unsigned char hdr[54];
    if (fread(hdr, 1, 54, f) != 54) { fclose(f); return NULL; }
    if (hdr[0] != 'B' || hdr[1] != 'M') { fclose(f); return NULL; }
    int w = *(int32_t*)(hdr+18), h = *(int32_t*)(hdr+22);
    int bpp = *(uint16_t*)(hdr+28);
    if (bpp != 24) { fprintf(stderr, "%s: solo BMP 24-bit\n", path); fclose(f); return NULL; }
    img *im = malloc(sizeof(img));
    im->w = w; im->h = h; im->stride = (w*3+3)&~3;
    im->px = malloc((size_t)im->stride * h);
    if (!im->px) { fclose(f); return NULL; }
    fseek(f, 54, SEEK_SET);
    size_t n = fread(im->px, 1, (size_t)im->stride*h, f);
    fclose(f);
    if (n != (size_t)im->stride*h) return NULL;
    return im;
}

static unsigned char *px(img *im, int x, int y) { return im->px + (size_t)(im->h-1-y)*im->stride + x*3; }

static double lum(unsigned char *p) { return (0.114*p[0] + 0.587*p[1] + 0.299*p[2]) / 255.0; }

static double bien_exp(double c) { double d = c - 0.5; return exp(-(d*d)/(2*0.20*0.20)); }

static double peso(img *im, int x, int y) {
    unsigned char *p = px(im,x,y);
    double l = lum(p);
    double cont = 0;
    if (x > 0 && x < im->w-1 && y > 0 && y < im->h-1) {
        cont = fabs(4*l - lum(px(im,x-1,y)) - lum(px(im,x+1,y)) - lum(px(im,x,y-1)) - lum(px(im,x,y+1)));
    }
    double m = (p[0]+p[1]+p[2])/3.0/255.0;
    double sat = sqrt(((p[0]/255.0-m)*(p[0]/255.0-m) + (p[1]/255.0-m)*(p[1]/255.0-m) + (p[2]/255.0-m)*(p[2]/255.0-m))/3.0);
    double we = bien_exp(p[0]/255.0) * bien_exp(p[1]/255.0) * bien_exp(p[2]/255.0);
    return (cont + 0.01) * (sat + 0.01) * (we + 0.001);
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "uso: %s out.bmp in1.bmp in2.bmp [in3...]\n", argv[0]); return 2; }
    int n = argc - 2;
    img **ims = calloc(n, sizeof(img*));
    for (int i = 0; i < n; i++) {
        ims[i] = leer_bmp(argv[i+2]);
        if (!ims[i]) return 1;
        if (ims[i]->w != ims[0]->w || ims[i]->h != ims[0]->h) { fprintf(stderr, "tamanos distintos\n"); return 1; }
    }
    int w = ims[0]->w, h = ims[0]->h;
    int stride = (w*3+3)&~3;
    unsigned char *out = calloc((size_t)stride*h, 1);
    double *wts = malloc(n * sizeof(double));
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            double sw = 0;
            for (int i = 0; i < n; i++) { wts[i] = peso(ims[i], x, y); sw += wts[i]; }
            if (sw <= 0) sw = 1;
            double r = 0, g = 0, b = 0;
            for (int i = 0; i < n; i++) {
                unsigned char *p = px(ims[i], x, y);
                double k = wts[i]/sw;
                b += k*p[0]; g += k*p[1]; r += k*p[2];
            }
            unsigned char *o = out + (size_t)(h-1-y)*stride + x*3;
            o[0] = (unsigned char)(b < 0 ? 0 : (b > 255 ? 255 : b));
            o[1] = (unsigned char)(g < 0 ? 0 : (g > 255 ? 255 : g));
            o[2] = (unsigned char)(r < 0 ? 0 : (r > 255 ? 255 : r));
        }
    }
    FILE *f = fopen(argv[1], "wb");
    if (!f) { perror("fopen"); return 1; }
    unsigned char hdr[54] = {0};
    hdr[0]='B'; hdr[1]='M';
    uint32_t fsz = 54 + (uint32_t)stride*h; memcpy(hdr+2,&fsz,4);
    uint32_t off=54; memcpy(hdr+10,&off,4);
    uint32_t hs=40; memcpy(hdr+14,&hs,4);
    int32_t ww=w, hh=h; memcpy(hdr+18,&ww,4); memcpy(hdr+22,&hh,4);
    uint16_t planes=1, bpp=24; memcpy(hdr+26,&planes,2); memcpy(hdr+28,&bpp,2);
    uint32_t imsz=(uint32_t)stride*h; memcpy(hdr+34,&imsz,4);
    fwrite(hdr,1,54,f); fwrite(out,1,(size_t)stride*h,f); fclose(f);
    printf("hdrfuse %dx%d con %d exposiciones -> %s\n", w, h, n, argv[1]);
    return 0;
}
