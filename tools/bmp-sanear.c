// SPDX-License-Identifier: AGPL-3.0-or-later
/* bmp-sanear.c — mediana 3x3 + enfoque suave para fotos BMP 24-bit. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static int mediana(unsigned char *v, int n) {
    for (int i = 1; i < n; i++) { int x = v[i], j = i - 1; while (j >= 0 && v[j] > x) { v[j+1] = v[j]; j--; } v[j+1] = x; }
    return v[n/2];
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "uso: %s in.bmp out.bmp\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb"); if (!f) { perror("in"); return 1; }
    unsigned char h[54]; if (fread(h,1,54,f)!=54 || h[0]!='B' || h[1]!='M') return 1;
    uint32_t off; memcpy(&off,h+10,4); int32_t w,hgt; memcpy(&w,h+18,4); memcpy(&hgt,h+22,4);
    uint16_t bpp; memcpy(&bpp,h+28,2);
    if (bpp != 24 || w <= 2 || hgt <= 2) { fprintf(stderr, "solo BMP 24-bit positivo\n"); return 1; }
    int W=w,H=hgt; int row=(W*3+3)&~3; size_t sz=(size_t)row*H;
    unsigned char *src=malloc(sz), *dst=malloc(sz), *tmp=malloc(sz);
    if(!src||!dst||!tmp) return 1;
    fseek(f,off,SEEK_SET); if(fread(src,1,sz,f)!=sz) return 1; fclose(f);
    /* mediana 3x3 por canal, guardando top-down */
    for(int y=0;y<H;y++){
        int sy = H-1-y; (void)sy;
        for(int x=0;x<W;x++){
            unsigned char rr[9],gg[9],bb[9]; int n=0;
            for(int dy=-1;dy<=1;dy++) for(int dx=-1;dx<=1;dx++){
                int xx=x+dx, yy=y+dy; if(xx<0)xx=0; if(xx>=W)xx=W-1; if(yy<0)yy=0; if(yy>=H)yy=H-1;
                unsigned char *p=src+(size_t)(H-1-yy)*row+xx*3; /* BMP bottom-up */
                bb[n]=p[0]; gg[n]=p[1]; rr[n]=p[2]; n++;
            }
            unsigned char *d=dst+(size_t)y*row+x*3; d[0]=mediana(bb,9); d[1]=mediana(gg,9); d[2]=mediana(rr,9);
        }
    }
    /* enfoque: original + 0.7*(original - media 3x3) */
    for(int y=0;y<H;y++){
        for(int x=0;x<W;x++){
            int sum[3]={0,0,0}, n=0;
            for(int dy=-1;dy<=1;dy++) for(int dx=-1;dx<=1;dx++){
                int xx=x+dx, yy=y+dy; if(xx<0)xx=0; if(xx>=W)xx=W-1; if(yy<0)yy=0; if(yy>=H)yy=H-1;
                unsigned char *p=dst+(size_t)yy*row+xx*3; sum[0]+=p[0];sum[1]+=p[1];sum[2]+=p[2];n++;
            }
            unsigned char *p=dst+(size_t)y*row+x*3; unsigned char *o=tmp+(size_t)y*row+x*3;
            for(int c=0;c<3;c++){ int avg=sum[c]/n; int v=(int)p[c]+ (int)(0.7*((int)p[c]-avg)); if(v<0)v=0; if(v>255)v=255; o[c]=(unsigned char)v; }
        }
    }
    /* tono: brillo 0.86, contraste 1.12, saturacion 1.25 */
    for(int y=0;y<H;y++){
        for(int x=0;x<W;x++){
            unsigned char *p=tmp+(size_t)y*row+x*3;
            double r=p[2], g=p[1], b=p[0];
            double lum=0.299*r+0.587*g+0.114*b;
            r=lum+(r-lum)*1.25; g=lum+(g-lum)*1.25; b=lum+(b-lum)*1.25;
            r*=0.86; g*=0.86; b*=0.86;
            r=(r-128)*1.12+128; g=(g-128)*1.12+128; b=(b-128)*1.12+128;
            if (r < 0) r = 0;
            if (r > 255) r = 255;
            if (g < 0) g = 0;
            if (g > 255) g = 255;
            if (b < 0) b = 0;
            if (b > 255) b = 255;
            p[2]=(unsigned char)r; p[1]=(unsigned char)g; p[0]=(unsigned char)b;
        }
    }
    FILE *g=fopen(argv[2],"wb"); if(!g) return 1;
    fwrite(h,1,54,g);
    /* escribir bottom-up */
    for(int y=H-1;y>=0;y--) fwrite(tmp+(size_t)y*row,1,row,g);
    fclose(g);
    printf("bmp %dx%d saneado\n",W,H);
    return 0;
}
