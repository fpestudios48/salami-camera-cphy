// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10avg.c — promedia N frames RAW10 consecutivos del mismo stream. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static int unpack(const unsigned char *b, uint16_t *p) {
    p[0]=(b[0]<<2)|((b[4]>>6)&3); p[1]=(b[1]<<2)|((b[4]>>4)&3);
    p[2]=(b[2]<<2)|((b[4]>>2)&3); p[3]=(b[3]<<2)|(b[4]&3); return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "uso: %s in.raw N out.raw\n", argv[0]); return 2; }
    int N = atoi(argv[2]); if (N < 1) return 2;
    FILE *f = fopen(argv[1], "rb"); if (!f) { perror("in"); return 1; }
    fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,0,SEEK_SET);
    const size_t frame = 4096u*3072u*10u/8u;
    if ((size_t)sz < frame*(size_t)N) { fprintf(stderr,"tamano insuficiente\n"); return 1; }
    unsigned char *in = malloc(frame); unsigned char *out = malloc(frame);
    if (!in || !out) return 1;
    memset(out, 0, frame);
    uint32_t *acc = calloc(frame/5*4, sizeof(uint32_t));
    if(!acc) return 1;
    for (int n=0;n<N;n++) {
        if (fread(in,1,frame,f)!=frame) return 1;
        for (size_t g=0; g<frame/5; g++) {
            uint16_t p[4]; unpack(in+g*5,p);
            for(int k=0;k<4;k++) acc[g*4+k]+=p[k];
        }
    }
    fclose(f);
    for (size_t g=0; g<frame/5; g++) {
        uint16_t p[4]; for(int k=0;k<4;k++) p[k]=acc[g*4+k]/N;
        unsigned char *b=out+g*5;
        b[0]=p[0]>>2; b[1]=p[1]>>2; b[2]=p[2]>>2; b[3]=p[3]>>2;
        b[4]=((p[0]&3)<<6)|((p[1]&3)<<4)|((p[2]&3)<<2)|(p[3]&3);
    }
    FILE *o=fopen(argv[3],"wb"); if(!o) return 1; fwrite(out,1,frame,o); fclose(o);
    printf("raw10avg %d frames -> %s\n",N,argv[3]); return 0;
}
