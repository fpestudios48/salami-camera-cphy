// afavg: AF por contraste promediando N frames por posicion de foco (reduce ruido temporal).
// Uso: afavg [-s inicio] [-e fin] [-i paso] [-n frames] [-o salida.raw]
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <math.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <linux/videodev2.h>

#define W 4096
#define H 3072

static int i2c_fd = -1, vfd = -1;
static int bpl = W * 10 / 8;
static size_t fsize = (size_t)(W * 10 / 8) * H;
#define NBUFS 4
static void *bufs[NBUFS];

static int i2c_open(const char *dev, int addr) {
    i2c_fd = open(dev, O_RDWR);
    if (i2c_fd < 0) { perror(dev); return -1; }
    if (ioctl(i2c_fd, I2C_SLAVE, addr) < 0) { perror("I2C_SLAVE"); return -1; }
    return 0;
}

static int i2c_wr(uint8_t reg, uint8_t val) {
    uint8_t b[2] = { reg, val };
    struct i2c_msg m = { .addr = 0x0c, .flags = 0, .len = 2, .buf = b };
    struct i2c_rdwr_ioctl_data d = { .msgs = &m, .nmsgs = 1 };
    return ioctl(i2c_fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}

static int set_focus(int pos) {
    return i2c_wr(0x00, (uint8_t)pos);
}

static uint16_t px10(const uint8_t *row, int x) {
    size_t bit = (size_t)x * 10, byte = bit >> 3;
    unsigned v = row[byte] | ((unsigned)row[byte + 1] << 8);
    return (uint16_t)((v >> (bit & 7)) & 0x3ff);
}

static int video_setup(void) {
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof fmt);
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    fmt.fmt.pix_mp.width = W; fmt.fmt.pix_mp.height = H;
    fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_SRGGB10P;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (ioctl(vfd, VIDIOC_S_FMT, &fmt) < 0) fprintf(stderr, "aviso S_FMT\n");
    if (ioctl(vfd, VIDIOC_G_FMT, &fmt) == 0) {
        bpl = fmt.fmt.pix_mp.plane_fmt[0].bytesperline ? (int)fmt.fmt.pix_mp.plane_fmt[0].bytesperline : (W*10/8);
        fsize = fmt.fmt.pix_mp.plane_fmt[0].sizeimage ? fmt.fmt.pix_mp.plane_fmt[0].sizeimage : (size_t)bpl*H;
        printf("fmt %dx%d bpl=%d size=%zu\n", fmt.fmt.pix_mp.width, fmt.fmt.pix_mp.height, bpl, fsize);
    }
    struct v4l2_requestbuffers rb;
    memset(&rb, 0, sizeof rb);
    rb.count = NBUFS; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(vfd, VIDIOC_REQBUFS, &rb) < 0) { perror("REQBUFS"); return -1; }
    for (int i = 0; i < rb.count && i < NBUFS; i++) {
        struct v4l2_buffer b; struct v4l2_plane planes[1];
        memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        b.m.planes = planes; b.length = 1;
        if (ioctl(vfd, VIDIOC_QUERYBUF, &b) < 0) { perror("QUERYBUF"); return -1; }
        bufs[i] = mmap(NULL, planes[0].length, PROT_READ|PROT_WRITE, MAP_SHARED, vfd, planes[0].m.mem_offset);
        if (bufs[i] == MAP_FAILED) { perror("mmap"); return -1; }
        if (ioctl(vfd, VIDIOC_QBUF, &b) < 0) { perror("QBUF"); return -1; }
    }
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (ioctl(vfd, VIDIOC_STREAMON, &t) < 0) { perror("STREAMON"); return -1; }
    return 0;
}

static uint8_t *grab(void) {
    struct v4l2_buffer b; struct v4l2_plane planes[1];
    for (int i = 0; i < 40; i++) {
        memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP;
        b.m.planes = planes; b.length = 1;
        if (ioctl(vfd, VIDIOC_DQBUF, &b) < 0) { if (errno == EAGAIN) { usleep(10000); continue; } return NULL; }
        uint8_t *f = bufs[b.index];
        if (ioctl(vfd, VIDIOC_QBUF, &b) < 0) return NULL;
        return f;
    }
    return NULL;
}

int main(int argc, char **argv) {
    int start = 0x08, end = 0x60, step = 0x08, navg = 8;
    const char *out = "/tmp/afavg-best.raw";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s") && i+1 < argc) start = (int)strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-e") && i+1 < argc) end = (int)strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-i") && i+1 < argc) step = (int)strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-n") && i+1 < argc) navg = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-o") && i+1 < argc) out = argv[++i];
    }
    if (i2c_open("/dev/i2c-0", 0x0c) < 0) return 2;
    vfd = open("/dev/video6", O_RDWR | O_NONBLOCK);
    if (vfd < 0) { perror("/dev/video6"); return 2; }
    if (video_setup() < 0) return 2;
    usleep(300000);
    if (i2c_wr(0x02, 0x00) < 0) fprintf(stderr, "aviso: no se pudo activar VCM\n");
    int roiw = W/4, roih = H/4; /* frame completo, muestreo cada 4 px */
    uint32_t *acc = calloc((size_t)roiw*roih, sizeof(uint32_t));
    if (!acc) return 2;
    int best = -1; double bestv = -1;
    for (int p = start; p <= end; p += step) {
        set_focus(p);
        usleep(40000);
        memset(acc, 0, (size_t)roiw*roih*sizeof(uint32_t));
        int ok = 0;
        for (int k = 0; k < navg; k++) {
            uint8_t *f = grab();
            if (!f) break;
            for (int y = 0; y < roih; y++) {
                int yy = y*4 + 2;
                const uint8_t *row = f + (size_t)yy * bpl;
                uint32_t *dst = acc + (size_t)y*roiw;
                for (int x = 0; x < roiw; x++) {
                    int xx = x*4 + 2;
                    if (((xx + yy) & 1) == 0) xx++;
                    dst[x] += px10(row, xx);
                }
            }
            ok++;
        }
        if (!ok) continue;
        double sumg = 0, sumgrad = 0; long n = 0;
        for (int y = 1; y < roih-1; y++) {
            for (int x = 1; x < roiw-1; x++) {
                double c = (double)acc[(size_t)y*roiw + x] / ok;
                double gx = fabs((double)acc[(size_t)y*roiw + x+1]/ok - c);
                double gy = fabs((double)acc[(size_t)(y+1)*roiw + x]/ok - c);
                sumgrad += gx + gy; sumg += c; n++;
            }
        }
        double v = (n && sumg > 1.0) ? sumgrad / sumg : 0.0;
        printf("pos=0x%02x metrica=%.6f\n", p, v);
        if (v > bestv) { bestv = v; best = p; }
    }
    if (best >= 0) {
        uint8_t *f = grab();
        if (f) {
            set_focus(best);
            usleep(100000);
            f = grab();
            FILE *o = fopen(out, "wb");
            if (o && f) { fwrite(f, 1, fsize, o); fclose(o); printf("mejor=0x%02x metrica=%.6f -> %s\n", best, bestv, out); }
            else printf("no se pudo guardar\n");
        }
    }
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    ioctl(vfd, VIDIOC_STREAMOFF, &t);
    close(vfd);
    return 0;
}
