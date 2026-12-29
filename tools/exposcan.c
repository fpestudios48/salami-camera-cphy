// SPDX-License-Identifier: AGPL-3.0-or-later
// exposcan: captura N exposiciones del IMX890 cambiando el control exposure/analogue_gain
// del subdev mientras se hace streaming (el control debe fijarse con el stream activo).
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

#define W 4096
#define H 3072
static int bpl = W * 10 / 8;
static size_t fsize = (size_t)(W * 10 / 8) * H;

static int i2c_fd = -1, vfd = -1, sfd = -1;
#define NBUFS 4
static void *bufs[NBUFS];
static int nbufs = 0;
static size_t buf_len;

static int subdev_open(const char *dev) {
    sfd = open(dev, O_RDWR);
    if (sfd < 0) { perror(dev); return -1; }
    return 0;
}

static double frame_mean(const uint8_t *f) {
    size_t stride = (size_t)bpl;
    double sum = 0; long n = 0;
    for (int y = 0; y < H; y += 16) {
        const uint8_t *row = f + (size_t)y * stride;
        for (int x = 0; x < W; x += 16) {
            size_t bit = (size_t)x * 10, byte = bit >> 3;
            unsigned v = row[byte] | ((unsigned)row[byte + 1] << 8);
            sum += (v >> (bit & 7)) & 0x3ff; n++;
        }
    }
    return n ? sum/n : 0;
}

static int set_ctrl(int id, int val) {
    struct v4l2_control c;
    c.id = id; c.value = val;
    if (ioctl(sfd, VIDIOC_S_CTRL, &c) < 0) { perror("S_CTRL"); return -1; }
    return 0;
}

static uint16_t px10(const uint8_t *row, int x) {
    size_t bit = (size_t)x * 10;
    size_t byte = bit >> 3;
    unsigned v = row[byte] | ((unsigned)row[byte + 1] << 8);
    return (uint16_t)((v >> (bit & 7)) & 0x3ff);
}

static double sharpness(const uint8_t *f) {
    double sum = 0, sum2 = 0; long n = 0;
    int step = 4;
    for (int y = step; y < H - step; y += step) {
        const uint8_t *row = f + (size_t)y * bpl;
        const uint8_t *up = f + (size_t)(y - step) * bpl;
        const uint8_t *dn = f + (size_t)(y + step) * bpl;
        for (int x = step + 1; x < W - step; x += step) {
            double c = px10(row, x);
            if (c < 1.0) continue;
            double l = -4 * c + px10(up, x) + px10(dn, x) + px10(row, x - step) + px10(row, x + step);
            sum += l; sum2 += l * l; n++;
        }
    }
    if (!n) return 0;
    double mean = sum / n;
    return sum2 / n - mean * mean;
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

/* Devuelve el buffer SIN reencolarlo: reencolar antes de escribir el RAW deja
 * que el DMA lo sobrescriba a mitad de escritura (frames corruptos y medias
 * que no siguen a la exposicion). Se libera con release(). */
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
    ioctl(vfd, VIDIOC_QBUF, &b);
    g_idx = -1;
}

static int i2c_open_vcm(void) {
    i2c_fd = open("/dev/i2c-0", O_RDWR);
    if (i2c_fd < 0) { perror("/dev/i2c-0"); return -1; }
    if (ioctl(i2c_fd, I2C_SLAVE, 0x0c) < 0) { perror("I2C_SLAVE"); return -1; }
    return 0;
}

static int i2c_wr(uint8_t reg, uint8_t val) {
    uint8_t b[2] = { reg, val };
    struct i2c_msg m = { .addr = 0x0c, .flags = 0, .len = 2, .buf = b };
    struct i2c_rdwr_ioctl_data d = { .msgs = &m, .nmsgs = 1 };
    return ioctl(i2c_fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}

static int i2c_wr16(uint16_t reg, uint16_t val) {
    uint8_t b[4] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xff), (uint8_t)(val >> 8), (uint8_t)(val & 0xff) };
    struct i2c_msg m = { .addr = 0x10, .flags = 0, .len = 4, .buf = b };
    struct i2c_rdwr_ioctl_data d = { .msgs = &m, .nmsgs = 1 };
    return ioctl(i2c_fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}

int main(int argc, char **argv) {
    const char *video = "/dev/video6";
    const char *subdev = "/dev/v4l-subdev30";
    int exposures[8] = {800, 3400, 12000, 0, 0, 0, 0, 0};
    int nexp = 3, gain = 64, vblank = 0, focus = -1, direct = 0;
    const char *outdir = "/tmp";   /* /tmp es tmpfs de 512 MB: los RAW van a /home */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) outdir = argv[++i];
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) video = argv[++i];
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) subdev = argv[++i];
        else if (!strcmp(argv[i], "-g") && i + 1 < argc) gain = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) vblank = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-f") && i + 1 < argc) focus = (int)strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-D")) direct = 1;
        else if (!strcmp(argv[i], "-x") && i + 1 < argc) {
            nexp = 0; char *t = argv[++i];
            while (*t && nexp < 8) { exposures[nexp++] = atoi(t); while (*t && *t != ',') t++; if (*t) t++; }
        }
    }
    if (subdev_open(subdev) < 0) return 2;
    if (i2c_open_vcm() < 0) return 2;
    vfd = open(video, O_RDWR | O_NONBLOCK);
    if (vfd < 0) { perror(video); return 2; }
    if (video_setup() < 0) return 2;
    usleep(300000);
    /* activar VCM (standby off) y fijar foco antes de exponer */
    i2c_wr(0x02, 0x00);
    if (focus >= 0) i2c_wr(0x00, (uint8_t)focus);
    if (set_ctrl(V4L2_CID_ANALOGUE_GAIN, gain) < 0) fprintf(stderr, "aviso: ganancia no aplicada\n");
    if (vblank > 0 && set_ctrl(V4L2_CID_VBLANK, vblank) < 0) fprintf(stderr, "aviso: vblank no aplicado\n");
    for (int i = 0; i < nexp; i++) {
        uint8_t *frame; char path[128];
        if (direct) {
            if (i2c_wr16(0x0202, (uint16_t)exposures[i]) < 0) printf("exp directa %d fallo\n", exposures[i]);
        } else if (set_ctrl(V4L2_CID_EXPOSURE, exposures[i]) < 0) printf("exposicion %d fallo\n", exposures[i]);
        struct v4l2_control gc = { .id = V4L2_CID_EXPOSURE };
        ioctl(sfd, VIDIOC_G_CTRL, &gc);
        usleep(1500000);
        for (int k = 0; k < 8; k++) {
            if (grab(&frame) < 0) break;
            /* descartar los frames de asentamiento, liberando cada buffer */
            if (k < 7) { release_buf(); continue; }
            double v = sharpness(frame);
            printf("exposicion=%d (ctrl=%d) media=%.1f lapvar=%.2f\n", exposures[i], gc.value, frame_mean(frame), v);
            snprintf(path, sizeof path, "%s/expo-%d.raw", outdir, exposures[i]);
            FILE *f = fopen(path, "wb");
            if (f) { fwrite(frame, 1, fsize, f); fclose(f); printf("  guardado %s\n", path); }
            release_buf();
        }
    }
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    ioctl(vfd, VIDIOC_STREAMOFF, &t);
    close(vfd);
    return 0;
}
