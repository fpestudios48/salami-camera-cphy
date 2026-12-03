/* hdrraw.c: fusion HDR en dominio de radiancia desde varios RAW10 con distinta exposicion.
 * Uso: hdrraw out.bmp w h expo1,expo2,... raw1 raw2 ... [--black N] [--wb R,G,B]
 *       [--ccm m0..m8] [--gamma G] [--tone FILE] [--clip N]
 * Fusiona por canal tras demosaico: radiancia = (pixel - negro) / expo.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

static int W, H;
static inline int clip8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

static int raw_get(const uint8_t *buf, size_t bufsz, int y, int x, int black) {
    uint16_t px[4];
    if (y < 0) y = 0; if (y >= H) y = H-1;
    if (x < 0) x = 0; if (x >= W) x = W-1;
    size_t p = (size_t)y*W + x;
    r10_unpack(buf, bufsz, p/4, px);
    int v = (int)px[p%4] - black;
    return v < 0 ? 0 : v;
}

/* demosaico bilineal RGGB */
static void demosaico(const uint8_t *buf, size_t bufsz, int black, float *R, float *G, float *B) {
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        int v = raw_get(buf, bufsz, y, x, black);
        float r, g, b;
        int ey = !(y&1), ex = !(x&1);
        if (ey && ex) {
            r = v;
            g = (raw_get(buf,bufsz,y-1,x,black)+raw_get(buf,bufsz,y+1,x,black)+raw_get(buf,bufsz,y,x-1,black)+raw_get(buf,bufsz,y,x+1,black))/4.0f;
            b = (raw_get(buf,bufsz,y-1,x-1,black)+raw_get(buf,bufsz,y-1,x+1,black)+raw_get(buf,bufsz,y+1,x-1,black)+raw_get(buf,bufsz,y+1,x+1,black))/4.0f;
        } else if (!ey && !ex) {
            b = v;
            g = (raw_get(buf,bufsz,y-1,x,black)+raw_get(buf,bufsz,y+1,x,black)+raw_get(buf,bufsz,y,x-1,black)+raw_get(buf,bufsz,y,x+1,black))/4.0f;
            r = (raw_get(buf,bufsz,y-1,x-1,black)+raw_get(buf,bufsz,y-1,x+1,black)+raw_get(buf,bufsz,y+1,x-1,black)+raw_get(buf,bufsz,y+1,x+1,black))/4.0f;
        } else {
            g = v;
            if (ey) { r = (raw_get(buf,bufsz,y,x-1,black)+raw_get(buf,bufsz,y,x+1,black))/2.0f; b = (raw_get(buf,bufsz,y-1,x,black)+raw_get(buf,bufsz,y+1,x,black))/2.0f; }
            else { b = (raw_get(buf,bufsz,y,x-1,black)+raw_get(buf,bufsz,y,x+1,black))/2.0f; r = (raw_get(buf,bufsz,y-1,x,black)+raw_get(buf,bufsz,y+1,x,black))/2.0f; }
        }
        size_t i = (size_t)y*W + x; R[i]=r; G[i]=g; B[i]=b;
    }
}

static int cargar_tono(const char *path, float *lut, int n) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    float xs[512], ys[512]; int k = 0;
    while (k < 512 && fscanf(f, " %f , %f ,", &xs[k], &ys[k]) == 2) k++;
    fclose(f);
    if (k < 2) return -1;
    for (int i = 0; i < n; i++) {
        float x = (float)i/(n-1), y;
        if (x <= xs[0]) y = ys[0];
        else if (x >= xs[k-1]) y = ys[k-1];
        else { int j=1; while (j<k && xs[j]<x) j++; float t=(x-xs[j-1])/(xs[j]-xs[j-1]); y=ys[j-1]+t*(ys[j]-ys[j-1]); }
        lut[i]=y;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 6) { fprintf(stderr, "uso: %s out.bmp w h expo1,expo2,... raw1 raw2 ... [opciones]\n", argv[0]); return 2; }
    const char *out = argv[1];
    W = atoi(argv[2]); H = atoi(argv[3]);
    float expos[16]; int nexp = 0;
    { char *t = argv[4]; while (*t && nexp<16) { expos[nexp++] = (float)atof(t); while (*t && *t != ',') t++; if (*t) t++; } }
    int nraw = 0;
    while (5 + nraw < argc && strncmp(argv[5 + nraw], "--", 2)) nraw++;
    if (nraw != nexp) { fprintf(stderr, "expos (%d) y raws (%d) no coinciden\n", nexp, nraw); return 2; }
    int black = 4; float wr=1, wg=1, wb=1, gamma=2.2f;
    float ccm[9] = {1,0,0, 0,1,0, 0,0,1};
    const char *tonefile = NULL;
    for (int a = 5 + nraw; a < argc; a++) {
        if (!strcmp(argv[a], "--black") && a+1<argc) black = atoi(argv[++a]);
        else if (!strcmp(argv[a], "--wb") && a+1<argc) sscanf(argv[++a], "%f,%f,%f", &wr,&wg,&wb);
        else if (!strcmp(argv[a], "--ccm") && a+1<argc) sscanf(argv[++a], "%f,%f,%f,%f,%f,%f,%f,%f,%f", &ccm[0],&ccm[1],&ccm[2],&ccm[3],&ccm[4],&ccm[5],&ccm[6],&ccm[7],&ccm[8]);
        else if (!strcmp(argv[a], "--gamma") && a+1<argc) gamma = (float)atof(argv[++a]);
        else if (!strcmp(argv[a], "--tone") && a+1<argc) tonefile = argv[++a];
    }
    size_t npix = (size_t)W*H;
    uint8_t **bufs = calloc(nraw, sizeof(uint8_t*));
    size_t *sizes = calloc(nraw, sizeof(size_t));
    for (int i = 0; i < nraw; i++) {
        if (r10_read(argv[5+i], &bufs[i], &sizes[i])) { fprintf(stderr, "no leo %s\n", argv[5+i]); return 1; }
        if (sizes[i] < npix*10/8) { fprintf(stderr, "raw corto %s\n", argv[5+i]); return 1; }
    }
    float maxexpo = 0;
    for (int i = 0; i < nraw; i++) if (expos[i] > maxexpo) maxexpo = expos[i];
    float *accR = calloc(npix, sizeof(float));
    float *accG = calloc(npix, sizeof(float));
    float *accB = calloc(npix, sizeof(float));
    float *wsum = calloc(npix, sizeof(float));
    float *fbR = calloc(npix, sizeof(float)), *fbG = calloc(npix, sizeof(float)), *fbB = calloc(npix, sizeof(float));
    for (int i = 0; i < nraw; i++) {
        float *R = malloc(npix*sizeof(float)), *G = malloc(npix*sizeof(float)), *B = malloc(npix*sizeof(float));
        demosaico(bufs[i], sizes[i], black, R, G, B);
        for (size_t k = 0; k < npix; k++) {
            float v = R[k] > G[k] ? (R[k] > B[k] ? R[k] : B[k]) : (G[k] > B[k] ? G[k] : B[k]);
            /* validez: evitar saturados (>1000) y muy oscuros; peso suave */
            float w = 1.0f;
            if (v > 1000.0f) w = 0.0f;
            else if (v > 900.0f) w = (1000.0f - v) / 100.0f;
            else if (v < 16.0f) w = 0.0f;
            else if (v < 64.0f) w = (v - 16.0f) / 48.0f;
            /* preferir las exposiciones largas cuando son validas (mejor SNR) */
            w *= expos[i] / maxexpo;
            if (w <= 0.0f) continue;
            if (i == 0) { fbR[k] = R[k] / expos[i]; fbG[k] = G[k] / expos[i]; fbB[k] = B[k] / expos[i]; }
            accR[k] += w * R[k] / expos[i];
            accG[k] += w * G[k] / expos[i];
            accB[k] += w * B[k] / expos[i];
            wsum[k] += w;
        }
        free(R); free(G); free(B);
    }
    for (size_t k = 0; k < npix; k++) {
        if (wsum[k] > 0) { accR[k]/=wsum[k]; accG[k]/=wsum[k]; accB[k]/=wsum[k]; }
        else { accR[k]=fbR[k]; accG[k]=fbG[k]; accB[k]=fbB[k]; }
    }
    /* rellenar huecos sin exposicion valida con la media de vecinos validos (quita motas) */
    for (int y = 1; y < H-1; y++) {
        for (int x = 1; x < W-1; x++) {
            size_t k = (size_t)y*W + x;
            if (wsum[k] > 0) continue;
            double sr = 0, sg = 0, sb = 0; int n = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    size_t j = (size_t)(y+dy)*W + (x+dx);
                    if (wsum[j] > 0) { sr += accR[j]; sg += accG[j]; sb += accB[j]; n++; }
                }
            }
            if (n) { accR[k] = (float)(sr/n); accG[k] = (float)(sg/n); accB[k] = (float)(sb/n); }
        }
    }
    free(fbR); free(fbG); free(fbB);
    /* Tone mapping: WB -> CCM -> escala por log-average -> ACES -> sRGB. */
    int fila = (W*3+3)&~3; size_t imgsz = (size_t)fila*H;
    unsigned char *pix = calloc(imgsz,1);
    float *rr_a = malloc(npix*sizeof(float)), *gg_a = malloc(npix*sizeof(float)), *bb_a = malloc(npix*sizeof(float));
    double logsum = 0; long ln = 0;
    for (size_t k = 0; k < npix; k++) {
        float r = accR[k]*wr, g = accG[k]*wg, b = accB[k]*wb;
        float rr = ccm[0]*r+ccm[1]*g+ccm[2]*b;
        float gg = ccm[3]*r+ccm[4]*g+ccm[5]*b;
        float bb = ccm[6]*r+ccm[7]*g+ccm[8]*b;
        if (rr < 0) rr = 0; if (gg < 0) gg = 0; if (bb < 0) bb = 0;
        rr_a[k]=rr; gg_a[k]=gg; bb_a[k]=bb;
        float lum = 0.2126f*rr + 0.7152f*gg + 0.0722f*bb;
        if (lum > 1e-5f && ((k/97)%13) == 0) { logsum += log((double)lum); ln++; }
    }
    double logavg = ln ? exp(logsum/ln) : 1.0;
    /* contraste local en el dominio log de la radiancia (antes del tone mapping global):
     * comprime el rango local para que las ventanas no se coman la escena. */
    {
        float *logl = malloc(npix*sizeof(float)), *logb = malloc(npix*sizeof(float));
        for (size_t k = 0; k < npix; k++) {
            float l = 0.2126f*rr_a[k] + 0.7152f*gg_a[k] + 0.0722f*bb_a[k];
            logl[k] = logf(l + 1e-6f);
        }
        int RAD = 16;
        float *tmp = malloc(npix*sizeof(float));
        for (size_t k = 0; k < npix; k++) {
            int y = (int)(k / W), x = (int)(k % W);
            int y0 = y - RAD < 0 ? 0 : y - RAD, y1 = y + RAD >= H ? H-1 : y + RAD;
            int x0 = x - RAD < 0 ? 0 : x - RAD, x1 = x + RAD >= W ? W-1 : x + RAD;
            float s = 0; int c = 0;
            for (int yy = y0; yy <= y1; yy += 4) for (int xx = x0; xx <= x1; xx += 4) { s += logl[(size_t)yy*W+xx]; c++; }
            tmp[k] = c ? s/c : logl[k];
        }
        memcpy(logb, tmp, npix*sizeof(float));
        for (size_t k = 0; k < npix; k++) {
            float f = expf(0.8f*(logl[k] - logb[k]));
            if (f > 8.0f) f = 8.0f;
            if (f < 0.125f) f = 0.125f;
            rr_a[k] *= f; gg_a[k] *= f; bb_a[k] *= f;
        }
        free(logl); free(logb); free(tmp);
    }
    float scale = (float)(0.18 / (logavg > 1e-6 ? logavg : 1.0));
    const float AA = 2.51f, BB = 0.03f, CC = 2.43f, DD = 0.59f, EE = 0.14f;
    float *dr = malloc(npix*sizeof(float)), *dg = malloc(npix*sizeof(float)), *db = malloc(npix*sizeof(float));
    float *lum = malloc(npix*sizeof(float)), *lumb = malloc(npix*sizeof(float));
    for (size_t k = 0; k < npix; k++) {
        float rgb[3] = { rr_a[k]*scale, gg_a[k]*scale, bb_a[k]*scale };
        float outv[3];
        for (int cc = 0; cc < 3; cc++) {
            float v = rgb[cc];
            float t = (v*(AA*v+BB))/(v*(CC*v+DD)+EE);
            if (t < 0) t = 0; if (t > 1) t = 1;
            outv[cc] = powf(t, 1.0f/2.2f);
        }
        dr[k]=outv[0]; dg[k]=outv[1]; db[k]=outv[2];
        lum[k] = 0.2126f*outv[0] + 0.7152f*outv[1] + 0.0722f*outv[2];
    }
    free(rr_a); free(gg_a); free(bb_a);
    /* contraste local: desenfoque de la luminancia (box 25x25) y micro-contraste */
    {
        int RAD = 12;
        float *tmp = malloc(npix*sizeof(float));
        for (int y = 0; y < H; y++) {
            int x0 = 0; double sum = 0; int cnt = 0;
            for (int x = 0; x < W; x++) {
                sum += lum[(size_t)y*W + x]; cnt++;
                int xr = x + RAD; if (xr < W) { sum += lum[(size_t)y*W + xr]; cnt++; }
                int xl = x - RAD - 1; if (xl >= 0) { sum -= lum[(size_t)y*W + xl]; cnt--; }
                tmp[(size_t)y*W + x] = (float)(sum/cnt);
            }
        }
        for (int x = 0; x < W; x++) {
            int y0 = 0; double sum = 0; int cnt = 0;
            for (int y = 0; y < H; y++) {
                sum += tmp[(size_t)y*W + x]; cnt++;
                int yr = y + RAD; if (yr < H) { sum += tmp[(size_t)yr*W + x]; cnt++; }
                int yl = y - RAD - 1; if (yl >= 0) { sum -= tmp[(size_t)yl*W + x]; cnt--; }
                lumb[(size_t)y*W + x] = (float)(sum/cnt);
            }
        }
        free(tmp);
    }
    for (size_t k = 0; k < npix; k++) {
        float l = lum[k], b = lumb[k];
        float ln2 = l + 0.6f*(l - b);
        if (ln2 < 0) ln2 = 0; if (ln2 > 1) ln2 = 1;
        float s = (l > 1e-4f) ? (ln2 / l) : 1.0f;
        dr[k] *= s; dg[k] *= s; db[k] *= s;
        if (dr[k] > 1) dr[k] = 1; if (dg[k] > 1) dg[k] = 1; if (db[k] > 1) db[k] = 1;
    }
    for (int y = 0; y < H; y++) {
        unsigned char *dst = pix + (size_t)(H-1-y)*fila;
        for (int x = 0; x < W; x++) {
            size_t k = (size_t)y*W + x;
            dst[x*3+0] = clip8((int)(db[k]*255+0.5f));
            dst[x*3+1] = clip8((int)(dg[k]*255+0.5f));
            dst[x*3+2] = clip8((int)(dr[k]*255+0.5f));
        }
    }
    free(dr); free(dg); free(db); free(lum); free(lumb);
    FILE *f = fopen(out, "wb");
    if (!f) { perror("fopen"); return 1; }
    unsigned char hdr[54]={0}; hdr[0]='B'; hdr[1]='M';
    uint32_t fsz=54+(uint32_t)imgsz; memcpy(hdr+2,&fsz,4);
    uint32_t off=54; memcpy(hdr+10,&off,4); uint32_t hs=40; memcpy(hdr+14,&hs,4);
    int32_t ww=W, hh=H; memcpy(hdr+18,&ww,4); memcpy(hdr+22,&hh,4);
    uint16_t planes=1,bpp=24; memcpy(hdr+26,&planes,2); memcpy(hdr+28,&bpp,2);
    uint32_t imsz=(uint32_t)imgsz; memcpy(hdr+34,&imsz,4);
    fwrite(hdr,1,54,f); fwrite(pix,1,imgsz,f); fclose(f);
    printf("hdrraw %dx%d %d exposiciones -> %s\n", W,H,nraw,out);
    return 0;
}
