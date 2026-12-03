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
static int xioctl(int r, unsigned long req, void *arg){int v;do{v=ioctl(r,req,arg);}while(v<0&&errno==EINTR);return v;}
static int cmp(const void *a,const void *b){float x=*(const float*)a,y=*(const float*)b;return (x>y)-(x<y);}
static void jpeg_write(const unsigned char *rgb,int W,int H,const char *ruta){
    struct jpeg_compress_struct c; struct jpeg_error_mgr e; FILE *f=fopen(ruta,"wb"); if(!f)return;
    c.err=jpeg_std_error(&e); jpeg_create_compress(&c); jpeg_stdio_dest(&c,f);
    c.image_width=W;c.image_height=H;c.input_components=3;c.in_color_space=JCS_RGB;
    jpeg_set_defaults(&c); jpeg_set_quality(&c,55,TRUE); jpeg_start_compress(&c,TRUE);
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
        size_t m=20000; if(npix<m)m=npix; size_t k=0,paso=npix/m; if(!paso)paso=1;
        for(size_t i=0;i<npix&&k<m;i+=paso)mu[k++]=lum[i];
        qsort(mu,k,sizeof(float),cmp);
        float lo=mu[(size_t)(0.01*(k?k-1:0))], hi=mu[(size_t)(0.99*(k?k-1:0))]; if(hi<=lo)hi=lo+1;
        double sr=0,sg=0,sb=0; for(size_t i=0;i<npix;i++){sr+=rr[i];sg+=gg[i];sb+=bb[i];}
        double kr=sr>1?sg/sr:1.0, kb=sb>1?sg/sb:1.0;
        for(size_t i=0;i<npix;i++){double r=rr[i]*kr,g=gg[i],b=bb[i]*kb; double n=(r+g+b)/3.0;
            double t=(n-lo)/(hi-lo); if(t<0)t=0; if(t>1)t=1; double gam=pow(t,1.0/2.2); double esc=(n>1.0)?(gam*255.0/n):0.0;
            double lum=(r+g+b)/3.0; r=lum+(r-lum)*1.35; g=lum+(g-lum)*1.35; b=lum+(b-lum)*1.35;
            int R=(int)(r*esc),G=(int)(g*esc),Bl=(int)(b*esc); if(R>255)R=255;if(G>255)G=255;if(Bl>255)Bl=255;
            rgb[i*3]=R;rgb[i*3+1]=G;rgb[i*3+2]=Bl;}
        jpeg_write(rgb,OW,OH,"/tmp/salami-preview.jpg.tmp"); rename("/tmp/salami-preview.jpg.tmp","/tmp/salami-preview.jpg");
        if(xioctl(fd,VIDIOC_QBUF,&b)<0){perror("QBUF2");return 1;}
        if(!(++frames%10)) fprintf(stderr,"frame %lu\n",frames);
        usleep(10000);
    }
}
