// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10preview.c — vista previa JPEG continua del IMX890 (RAW10 pRAA) usando la
 * misma conversion que raw10jpg (bloques 4x4, percentiles, gamma y balance gris). */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>
#include <jpeglib.h>

static int fd; static unsigned char *buf[8]; static size_t buflen[8];
/* Balance de blancos temporal: evita que el color salte de una escena a otra
 * y mantiene las ganancias buenas al mover la camara. */
static double g_kr = 1.0, g_kb = 1.0; static int g_init = 0;
static int xioctl(int r, unsigned long req, void *arg){int v;do{v=ioctl(r,req,arg);}while(v<0&&errno==EINTR);return v;}
static int cmp(const void *a,const void *b){float x=*(const float*)a,y=*(const float*)b;return (x>y)-(x<y);}
static void jpeg_write(const unsigned char *rgb,int W,int H,const char *ruta){
    struct jpeg_compress_struct c; struct jpeg_error_mgr e; FILE *f=fopen(ruta,"wb"); if(!f)return;
    c.err=jpeg_std_error(&e); jpeg_create_compress(&c); jpeg_stdio_dest(&c,f);
    c.image_width=W;c.image_height=H;c.input_components=3;c.in_color_space=JCS_RGB;
    jpeg_set_defaults(&c); jpeg_set_quality(&c,80,TRUE); jpeg_start_compress(&c,TRUE);
    while(c.next_scanline<(JDIMENSION)H){JSAMPROW row=(JSAMPROW)(rgb+(size_t)c.next_scanline*W*3);jpeg_write_scanlines(&c,&row,1);}
    jpeg_finish_compress(&c); jpeg_destroy_compress(&c); fclose(f);
}

int main(int argc,char **argv){
    const char *dev=argc>1?argv[1]:"/dev/video6"; int W=4096,H=3072,B=argc>2?atoi(argv[2]):4; if(B<2)B=4;
    int OW=W/B, OH=H/B; size_t npix=(size_t)OW*OH;
    fd=open(dev,O_RDWR|O_NONBLOCK); if(fd<0){perror("open");return 1;}
    struct v4l2_format f; memset(&f,0,sizeof f); f.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    f.fmt.pix_mp.width=W; f.fmt.pix_mp.height=H; f.fmt.pix_mp.num_planes=1;
    f.fmt.pix_mp.pixelformat=v4l2_fourcc('p','R','A','A'); f.fmt.pix_mp.field=V4L2_FIELD_NONE;
    if(xioctl(fd,VIDIOC_S_FMT,&f)<0){perror("S_FMT");return 1;}
    struct v4l2_requestbuffers rb; memset(&rb,0,sizeof rb); rb.count=4; rb.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; rb.memory=V4L2_MEMORY_MMAP;
    if(xioctl(fd,VIDIOC_REQBUFS,&rb)<0){perror("REQBUFS");return 1;}
    for(unsigned i=0;i<rb.count;i++){struct v4l2_plane pl[1]; struct v4l2_buffer b; memset(pl,0,sizeof pl); memset(&b,0,sizeof b);
        b.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory=V4L2_MEMORY_MMAP; b.index=i; b.m.planes=pl; b.length=1;
        if(xioctl(fd,VIDIOC_QUERYBUF,&b)<0){perror("QUERYBUF");return 1;} buflen[i]=pl[0].length;
        buf[i]=mmap(NULL,buflen[i],PROT_READ|PROT_WRITE,MAP_SHARED,fd,pl[0].m.mem_offset); if(buf[i]==MAP_FAILED){perror("mmap");return 1;}
        if(xioctl(fd,VIDIOC_QBUF,&b)<0){perror("QBUF");return 1;}}
    int type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; if(xioctl(fd,VIDIOC_STREAMON,&type)<0){perror("STREAMON");return 1;}
    unsigned long frames=0;
    float *rr=malloc(npix*sizeof(float)), *gg=malloc(npix*sizeof(float)), *bb=malloc(npix*sizeof(float)), *lum=malloc(npix*sizeof(float));
    unsigned char *rgb=malloc(npix*3); float *mu=malloc(20000*sizeof(float)); if(!rr||!gg||!bb||!lum||!rgb||!mu)return 1;
    for(;;){
        struct v4l2_plane pl[1]; struct v4l2_buffer b; memset(pl,0,sizeof pl); memset(&b,0,sizeof b);
        b.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory=V4L2_MEMORY_MMAP; b.m.planes=pl; b.length=1;
        if(xioctl(fd,VIDIOC_DQBUF,&b)<0){if(errno==EAGAIN){usleep(3000);continue;}perror("DQBUF");return 1;}
        unsigned char *p=buf[b.index]+pl[0].data_offset; int stride=W*10/8;
        if (access("/tmp/salami-capture.req", F_OK) == 0) {
            size_t need=(size_t)W*H*10/8;
            if (pl[0].bytesused && pl[0].bytesused < need) need=pl[0].bytesused;
            FILE *sf=fopen("/tmp/salami-capture.raw.tmp","wb");
            if (sf) { fwrite(p,1,need,sf); fclose(sf); rename("/tmp/salami-capture.raw.tmp","/tmp/salami-capture.raw"); }
            unlink("/tmp/salami-capture.req");
        }
        for(int oy=0;oy<OH;oy++)for(int ox=0;ox<OW;ox++){
            double sr=0,sg=0,sb=0; int nr=0,ng=0,nb=0;
            for(int dy=0;dy<B;dy++)for(int dx=0;dx<B;dx++){
                int x=ox*B+dx,y=oy*B+dy; unsigned char *rp=p+(size_t)y*stride+(size_t)(x/4)*5;
                int idx=x&3; unsigned short v=(rp[idx]<<2)|((rp[4]>>((3-idx)*2))&3);
                int er=((y&1)==0)&&((x&1)==0), eb=((y&1)==1)&&((x&1)==1);
                if(er){sr+=v;nr++;} else if(eb){sb+=v;nb++;} else {sg+=v;ng++;}
            }
            size_t i=(size_t)oy*OW+ox; rr[i]=nr?sr/nr:0; gg[i]=ng?sg/ng:0; bb[i]=nb?sb/nb:0; lum[i]=(rr[i]+gg[i]+bb[i])/3.0;
        }
        /* Mismo criterio que raw10bmp: pedestal, balance robusto y luces
         * recortadas desaturadas, para que la preview se parezca a la foto. */
        const double BLACK=60.0;
        for(size_t i=0;i<npix;i++){rr[i]-=BLACK;gg[i]-=BLACK;bb[i]-=BLACK;
            if(rr[i]<0)rr[i]=0; if(gg[i]<0)gg[i]=0; if(bb[i]<0)bb[i]=0;}
        double sr=0,sg=0,sb=0; for(size_t i=0;i<npix;i++){sr+=rr[i];sg+=gg[i];sb+=bb[i];}
        double mr=sr/npix, mg=sg/npix, mb=sb/npix; if(mr<1)mr=1; if(mg<1)mg=1; if(mb<1)mb=1;
        size_t m=20000; if(npix<m)m=npix; size_t k=0,paso=npix/m; if(!paso)paso=1;
        for(size_t i=0;i<npix&&k<m;i+=paso)mu[k++]=(rr[i]+gg[i]+bb[i])/3.0;
        qsort(mu,k,sizeof(float),cmp);
        double lo=mu[(size_t)(0.01*(k?k-1:0))], hi=mu[(size_t)(0.995*(k?k-1:0))];
        if(hi<=lo)hi=lo+1;
        double kr=mg/mr, kb=mg/mb;
        double sumr=0,sumg=0,sumb=0; long cnt=0,sat=0;
        for(size_t i=0;i<npix;i++){
            double r=rr[i],g=gg[i],b=bb[i];
            double mx=r>g?(r>b?r:b):(g>b?g:b), mn=r<g?(r<b?r:b):(g<b?g:b);
            if(mx>950)sat++;
            if((r+g+b)/3.0 < 0.70*hi) continue;
            if(mx<=1 || (mx-mn)>0.40*mx) continue;
            sumr+=r;sumg+=g;sumb+=b;cnt++;
        }
        if(cnt>npix/5000){double rr2=sumr/cnt,gg2=sumg/cnt,bb2=sumb/cnt;
            kr=gg2/rr2; kb=gg2/bb2;
            if(kr<0.6)kr=0.6; if(kr>2.0)kr=2.0; if(kb<0.6)kb=0.6; if(kb>2.0)kb=2.0;}
        else if(g_init){kr=g_kr;kb=g_kb;}
        else {kr=1.0;kb=1.0;}
        if(sat>npix/100){kr=0.5*kr+0.5;kb=0.5*kb+0.5;}
        if(mg<40){kr=1.0;kb=1.0;}
        FILE *pf=fopen("/home/salami/.config/salami/awb.conf","r");
        if(pf){double a=0,bv=0;char l[128];while(fgets(l,sizeof l,pf)){if(sscanf(l,"kr=%lf",&a)==1)kr=a;else if(sscanf(l,"kb=%lf",&bv)==1)kb=bv;}fclose(pf);}
        if(!g_init){g_kr=kr;g_kb=kb;g_init=1;}
        else {g_kr=0.80*g_kr+0.20*kr; g_kb=0.80*g_kb+0.20*kb;}
        kr=g_kr; kb=g_kb;
        double blanco=hi; if(blanco<128)blanco=128;
        for(size_t i=0;i<npix;i++){double r=rr[i]*kr,g=gg[i],b=bb[i]*kb;
            double lum=0.299*r+0.587*g+0.114*b;
            r=lum+(r-lum)*1.15; g=lum+(g-lum)*1.15; b=lum+(b-lum)*1.15;
            double nr=r/blanco, ng=g/blanco, nb=b/blanco;
            double mx=nr>ng?(nr>nb?nr:nb):(ng>nb?ng:nb);
            if(mx>0.80){double ff=(mx-0.80)/0.20; if(ff>1)ff=1;
                double l2=0.299*nr+0.587*ng+0.114*nb;
                nr=nr*(1-ff)+l2*ff; ng=ng*(1-ff)+l2*ff; nb=nb*(1-ff)+l2*ff;}
            if(nr>1)nr=1; if(ng>1)ng=1; if(nb>1)nb=1;
            rgb[i*3]=(unsigned char)(255.0*pow(nr,1.0/2.2));
            rgb[i*3+1]=(unsigned char)(255.0*pow(ng,1.0/2.2));
            rgb[i*3+2]=(unsigned char)(255.0*pow(nb,1.0/2.2));}
        jpeg_write(rgb,OW,OH,"/tmp/salami-preview.jpg.tmp"); rename("/tmp/salami-preview.jpg.tmp","/tmp/salami-preview.jpg");
        if(xioctl(fd,VIDIOC_QBUF,&b)<0){perror("QBUF2");return 1;}
        if(!(++frames%10)) fprintf(stderr,"frame %lu\n",frames);
        usleep(10000);
    }
}
