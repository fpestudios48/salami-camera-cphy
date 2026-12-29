// SPDX-License-Identifier: AGPL-3.0-or-later
// afscan: barrido de foco del IMX890 (actuador VCM en i2c-0 0x0c) midiendo nitidez
// por varianza del laplaciano en el canal G de frames RAW10 SRGGB10P (4096x3072).
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <linux/videodev2.h>
#include <math.h>

#define W 4096
#define H 3072
static int bpl = W * 10 / 8;
static size_t fsize = (size_t)(W * 10 / 8) * H;

static int i2c_fd = -1, vfd = -1;
#define NBUFS 4
static void *bufs[NBUFS];
static int nbufs = 0;
static size_t buf_len;

static int i2c_open(const char *dev, int addr) {
    i2c_fd = open(dev, O_RDWR);
    if (i2c_fd < 0) { perror(dev); return -1; }
    if (ioctl(i2c_fd, I2C_SLAVE, addr) < 0) { perror("I2C_SLAVE"); return -1; }
    return 0;
}

static int set_focus(int pos) {
    uint8_t b[2] = { 0x00, (uint8_t)pos };
    if (write(i2c_fd, b, 2) != 2) return -1;
    return 0;
}

static uint16_t px10(const uint8_t *row, int x) {
    size_t bit = (size_t)x * 10;
    size_t byte = bit >> 3;
    unsigned v = row[byte] | ((unsigned)row[byte + 1] << 8);
    return (uint16_t)((v >> (bit & 7)) & 0x3ff);
}

static double sharpness(const uint8_t *f) {
    /* Gradiente medio normalizado por brillo, en la ventana central (25%-75%):
     * robusto frente a ruido y a cambios de exposición. */
    double sumg = 0, sumgrad = 0; long n = 0;
    int step = 2;
    int x0 = W/4, x1 = 3*W/4, y0 = H/4, y1 = 3*H/4;
    for (int y = y0; y < y1 - step; y += step) {
        const uint8_t *row = f + (size_t)y * bpl;
        const uint8_t *dn = f + (size_t)(y + step) * bpl;
        for (int x = x0 + 1; x < x1 - step; x += step) {
            int xx = x;
            if (((xx + y) & 1) == 0) xx++;
            double c = px10(row, xx);
            if (c < 1.0) continue;
            double gx = fabs(px10(row, xx + step) - c);
            double gy = fabs(px10(dn, xx) - c);
            sumgrad += gx + gy; sumg += c; n++;
        }
    }
    if (!n || sumg < 1.0) return 0;
    return sumgrad / sumg;
}

static int video_setup(void) {
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof fmt);
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    fmt.fmt.pix_mp.width = W; fmt.fmt.pix_mp.height = H;
    fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_SRGGB10P;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (ioctl(vfd, VIDIOC_S_FMT, &fmt) < 0)
        fprintf(stderr, "aviso: S_FMT falla (%s)\n", strerror(errno));
    if (ioctl(vfd, VIDIOC_G_FMT, &fmt) == 0) {
        bpl = fmt.fmt.pix_mp.plane_fmt[0].bytesperline ? (int)fmt.fmt.pix_mp.plane_fmt[0].bytesperline : (W * 10 / 8);
        fsize = fmt.fmt.pix_mp.plane_fmt[0].sizeimage ? fmt.fmt.pix_mp.plane_fmt[0].sizeimage : (size_t)bpl * H;
        printf("fmt: %dx%d bpl=%d size=%zu fourcc=%08x\n", fmt.fmt.pix_mp.width, fmt.fmt.pix_mp.height, bpl, fsize, fmt.fmt.pix_mp.pixelformat);
    }
    if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_SRGGB10P || fmt.fmt.pix.width != W)
        fprintf(stderr, "aviso: formato ajustado por el driver\n");
    struct v4l2_requestbuffers rb;
    memset(&rb, 0, sizeof rb);
    rb.count = NBUFS; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(vfd, VIDIOC_REQBUFS, &rb) < 0) { perror("REQBUFS"); return -1; }
    nbufs = rb.count;
    for (int i = 0; i < nbufs; i++) {
        struct v4l2_buffer b; struct v4l2_plane planes[1]; memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP; b.index = i; b.m.planes = planes; b.length = 1;
        if (ioctl(vfd, VIDIOC_QUERYBUF, &b) < 0) { perror("QUERYBUF"); return -1; }
        buf_len = planes[0].length;
        bufs[i] = mmap(NULL, planes[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, vfd, planes[0].m.mem_offset);
        if (bufs[i] == MAP_FAILED) { perror("mmap"); return -1; }
        if (ioctl(vfd, VIDIOC_QBUF, &b) < 0) { perror("QBUF"); return -1; }
    }
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (ioctl(vfd, VIDIOC_STREAMON, &t) < 0) { perror("STREAMON"); return -1; }
    return 0;
}

static int g_idx = -1;

static int grab(uint8_t **out) {
    struct v4l2_buffer b;
    for (int i = 0; i < 20; i++) {
        struct v4l2_plane planes[1]; memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP; b.m.planes = planes; b.length = 1;
        if (ioctl(vfd, VIDIOC_DQBUF, &b) < 0) {
            if (errno == EAGAIN) { usleep(10000); continue; }
            perror("DQBUF"); return -1;
        }
        g_idx = b.index;
        *out = bufs[g_idx];
        return 0;
    }
    return -1;
}

static void release_buf(void) {
    if (g_idx < 0) return;
    struct v4l2_buffer b; struct v4l2_plane planes[1];
    memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP;
    b.index = g_idx; b.m.planes = planes; b.length = 1;
    if (ioctl(vfd, VIDIOC_QBUF, &b) < 0) perror("QBUF2");
    g_idx = -1;
}

int main(int argc, char **argv) {
    const char *video = "/dev/video6";
    const char *i2cdev = "/dev/i2c-0";
    int addr = 0x0c;
    int start = 0x10, end = 0x58, step = 0x08;
    const char *out = "/tmp/af-best.raw";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d") && i + 1 < argc) video = argv[++i];
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) i2cdev = argv[++i];
        else if (!strcmp(argv[i], "-a") && i + 1 < argc) addr = strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) start = strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) end = strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-i") && i + 1 < argc) step = strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
    }
    if (i2c_open(i2cdev, addr) < 0) return 2;
    vfd = open(video, O_RDWR | O_NONBLOCK);
    if (vfd < 0) { perror(video); return 2; }
    if (video_setup() < 0) return 2;
    usleep(300000);
    int best = -1; double bestv = -1;
    for (int p = start; p <= end; p += step) {
        uint8_t *frame;
        set_focus(p);
        usleep(80000);
        if (grab(&frame) < 0) continue;
        release_buf();
        if (grab(&frame) < 0) continue;
        double v = sharpness(frame);
        printf("pos=0x%02x lapvar=%.2f\n", p, v);
        if (getenv("AF_SAVE_ALL")) {
            char path[96];
            snprintf(path, sizeof path, "/tmp/af-%02x.raw", p);
            FILE *pf = fopen(path, "wb");
            if (pf) { fwrite(frame, 1, fsize, pf); fclose(pf); }
        }
        if (v > bestv) { bestv = v; best = p; }
        release_buf();
    }
    if (best >= 0) {
        uint8_t *frame;
        set_focus(best);
        usleep(100000);
        if (grab(&frame) == 0) {
            FILE *f = fopen(out, "wb");
            if (f) { fwrite(frame, 1, fsize, f); fclose(f); }
            release_buf();
        }
        printf("mejor=0x%02x lapvar=%.2f salida=%s\n", best, bestv, out);
    } else printf("sin muestras\n");
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    ioctl(vfd, VIDIOC_STREAMOFF, &t);
    close(vfd);
    return best >= 0 ? 0 : 1;
}
