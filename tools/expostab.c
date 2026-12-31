// SPDX-License-Identifier: AGPL-3.0-or-later
// expostab: exposure ladder in a SINGLE stream, with long settling and frame averaging.
// Usage: expostab -x 100,200,400,... [-g gain] [-b vblank] [-f focus] [-w settle_ms] [-n frames]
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
#define NBUFS 4
static int vfd = -1, sfd = -1, i2c_fd = -1;
static int bpl = W * 10 / 8;
static size_t fsize = (size_t)(W * 10 / 8) * H;
static void *bufs[NBUFS];

static int i2c_open_vcm(void) {
    i2c_fd = open("/dev/i2c-0", O_RDWR);
    if (i2c_fd < 0) { perror("/dev/i2c-0"); return -1; }
    if (ioctl(i2c_fd, I2C_SLAVE, 0x0c) < 0) { perror("I2C_SLAVE"); return -1; }
    return 0;
}
static int i2c_wr16(uint16_t reg, uint16_t val) {
    uint8_t b[4] = { (uint8_t)(reg>>8), (uint8_t)(reg&0xff), (uint8_t)(val>>8), (uint8_t)(val&0xff) };
    struct i2c_msg m = { .addr = 0x10, .flags = 0, .len = 4, .buf = b };
    struct i2c_rdwr_ioctl_data d = { .msgs = &m, .nmsgs = 1 };
    return ioctl(i2c_fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}

static int i2c_wr(uint8_t reg, uint8_t val) {
    uint8_t b[2] = { reg, val };
    struct i2c_msg m = { .addr = 0x0c, .flags = 0, .len = 2, .buf = b };
    struct i2c_rdwr_ioctl_data d = { .msgs = &m, .nmsgs = 1 };
    return ioctl(i2c_fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}
static int subdev_open(const char *dev) {
    sfd = open(dev, O_RDWR);
    if (sfd < 0) { perror(dev); return -1; }
    return 0;
}
static int set_ctrl(int id, int val) {
    struct v4l2_control c; c.id = id; c.value = val;
    if (ioctl(sfd, VIDIOC_S_CTRL, &c) < 0) { perror("S_CTRL"); return -1; }
    return 0;
}
static int video_setup(void) {
    struct v4l2_format fmt; memset(&fmt, 0, sizeof fmt);
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    fmt.fmt.pix_mp.width = W; fmt.fmt.pix_mp.height = H;
    fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_SRGGB10P;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE; fmt.fmt.pix_mp.num_planes = 1;
    if (ioctl(vfd, VIDIOC_S_FMT, &fmt) < 0) fprintf(stderr, "warning: S_FMT failed\n");
    if (ioctl(vfd, VIDIOC_G_FMT, &fmt) == 0) {
        bpl = fmt.fmt.pix_mp.plane_fmt[0].bytesperline ? (int)fmt.fmt.pix_mp.plane_fmt[0].bytesperline : (W*10/8);
        fsize = fmt.fmt.pix_mp.plane_fmt[0].sizeimage ? fmt.fmt.pix_mp.plane_fmt[0].sizeimage : (size_t)bpl*H;
    }
    struct v4l2_requestbuffers rb; memset(&rb, 0, sizeof rb);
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
static int g_idx = -1;
static uint8_t *grab(void) {
    struct v4l2_buffer b; struct v4l2_plane planes[1];
    for (int i = 0; i < 60; i++) {
        memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP;
        b.m.planes = planes; b.length = 1;
        if (ioctl(vfd, VIDIOC_DQBUF, &b) < 0) { if (errno == EAGAIN) { usleep(10000); continue; } return NULL; }
        g_idx = b.index;
        return bufs[g_idx];
    }
    return NULL;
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
static uint16_t px10(const uint8_t *row, int x) {
    size_t bit = (size_t)x*10, byte = bit>>3;
    unsigned v = row[byte] | ((unsigned)row[byte+1] << 8);
    return (uint16_t)((v >> (bit & 7)) & 0x3ff);
}
static double frame_mean(const uint8_t *f) {
    double s = 0; long n = 0;
    for (int y = 0; y < H; y += 16) {
        const uint8_t *row = f + (size_t)y*bpl;
        for (int x = 0; x < W; x += 16) { s += px10(row, x); n++; }
    }
    return n ? s/n : 0;
}
int main(int argc, char **argv) {
    int exposures[16] = {100,200,400,800,1600,3200,6400,12800,0};
    int nexp = 8, gain = 64, vblank = 15000, focus = 0x30, settle = 3000, nframes = 12, zero_hdr = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-x") && i+1 < argc) { nexp = 0; char *t = argv[++i]; while (*t && nexp < 16) { exposures[nexp++] = atoi(t); while (*t && *t != ',') t++; if (*t) t++; } }
        else if (!strcmp(argv[i], "-g") && i+1 < argc) gain = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-b") && i+1 < argc) vblank = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-f") && i+1 < argc) focus = (int)strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-w") && i+1 < argc) settle = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i+1 < argc) nframes = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-z")) zero_hdr = 1;
    }
    if (subdev_open("/dev/v4l-subdev30") < 0) return 2;
    if (i2c_open_vcm() < 0) return 2;
    vfd = open("/dev/video6", O_RDWR | O_NONBLOCK);
    if (vfd < 0) { perror("/dev/video6"); return 2; }
    if (video_setup() < 0) return 2;
    usleep(300000);
    i2c_wr(0x02, 0x00);
    i2c_wr(0x00, (uint8_t)focus);
    if (zero_hdr) {
        i2c_wr16(0x0224, 0x0000);
        i2c_wr16(0x313a, 0x0000);
        fprintf(stderr, "HDR regs 0x0224/0x313a set to zero\n");
    }
    if (set_ctrl(V4L2_CID_ANALOGUE_GAIN, gain) < 0) fprintf(stderr, "warning: gain not applied\n");
    if (vblank > 0 && set_ctrl(V4L2_CID_VBLANK, vblank) < 0) fprintf(stderr, "warning: vblank not applied\n");
    for (int i = 0; i < nexp; i++) {
        uint8_t *frame = NULL; char path[128];
        if (set_ctrl(V4L2_CID_EXPOSURE, exposures[i]) < 0)
            fprintf(stderr, "exposure %d failed\n", exposures[i]);
        usleep(settle*1000);
        for (int k = 0; k < nframes; k++) {
            if (frame) release_buf();
            frame = grab();
        }
        if (!frame) { printf("%d no frame\n", exposures[i]); continue; }
        printf("exposure=%d mean=%.1f\n", exposures[i], frame_mean(frame));
        snprintf(path, sizeof path, "/tmp/stab-%d.raw", exposures[i]);
        FILE *o = fopen(path, "wb");
        if (o) { fwrite(frame, 1, fsize, o); fclose(o); }
        release_buf();
    }
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    ioctl(vfd, VIDIOC_STREAMOFF, &t);
    close(vfd);
    return 0;
}
