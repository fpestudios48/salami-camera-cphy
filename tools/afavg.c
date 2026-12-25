// SPDX-License-Identifier: AGPL-3.0-or-later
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

/* Devuelve el buffer SIN reencolarlo: si se hace QBUF antes de leer, el DMA
 * puede sobrescribirlo mientras se procesa (ruido/tearing en las metricas). */
static int g_idx = -1;
static uint8_t *grab(void) {
    struct v4l2_buffer b; struct v4l2_plane planes[1];
    for (int i = 0; i < 40; i++) {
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
    ioctl(vfd, VIDIOC_QBUF, &b);
    g_idx = -1;
}

/* Metricas globales del muestreo (una sola ventana reutilizada). */
static int roiw, roih;
static uint32_t *acc_g;

/* Mide el contraste normalizado en una posicion de foco. Devuelve -1 si no
 * llegan frames. Espera al VCM, descarta los primeros frames (STREAMON) y
 * promedia navg frames. */
static double medir_pos(int p, int navg) {
    set_focus(p);
    usleep(getenv("AF_SETTLE") ? atoi(getenv("AF_SETTLE")) : 250000);
    for (int fl = 0; fl < 8; fl++) if (grab()) release_buf();
    memset(acc_g, 0, (size_t)roiw*roih*sizeof(uint32_t));
    int ok = 0;
    for (int k = 0; k < navg; k++) {
        uint8_t *f = grab();
        if (!f) break;
        for (int y = 0; y < roih; y++) {
            int yy = y*4 + 2;
            const uint8_t *row = f + (size_t)yy * bpl;
            uint32_t *dst = acc_g + (size_t)y*roiw;
            for (int x = 0; x < roiw; x++) {
                int xx = x*4 + 2;
                if (((xx + yy) & 1) == 0) xx++;
                dst[x] += px10(row, xx);
            }
        }
        release_buf();
        ok++;
    }
    if (!ok) return -1.0;
    double sumg = 0, sumgrad = 0; long n = 0;
    for (int y = 1; y < roih-1; y++) {
        for (int x = 1; x < roiw-1; x++) {
            double c = (double)acc_g[(size_t)y*roiw + x] / ok;
            double gx = fabs((double)acc_g[(size_t)y*roiw + x+1]/ok - c);
            double gy = fabs((double)acc_g[(size_t)(y+1)*roiw + x]/ok - c);
            sumgrad += gx + gy; sumg += c; n++;
        }
    }
    return (n && sumg > 1.0) ? sumgrad / sumg : 0.0;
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
    roiw = W/4; roih = H/4; /* frame completo, muestreo cada 4 px */
    acc_g = calloc((size_t)roiw*roih, sizeof(uint32_t));
    double metricas[256]; int posiciones[256]; int npos = 0;
    if (!acc_g) return 2;
    int best = -1; double bestv = -1;
    for (int p = start; p <= end; p += step) {
        double v = medir_pos(p, navg);
        if (v < 0) continue;
        printf("pos=0x%02x metrica=%.6f\n", p, v);
        if (npos < 256) { posiciones[npos] = p; metricas[npos] = v; npos++; }
        if (v > bestv) { bestv = v; best = p; }
    }
    /* Estabilidad: repetir la medida en el mejor punto; si la metrica cambia
     * mas de un 5 %, la escena no es estatica y el AF no es fiable. */
    double dif_rel = 0;
    if (best >= 0) {
        double v2 = medir_pos(best, navg);
        if (v2 >= 0 && bestv > 1e-9) dif_rel = fabs(v2 - bestv) / bestv * 100.0;
    }
    /* Prominencia del pico frente a la mediana de la curva: si la escena no
     * tiene contraste el "mejor" no significa nada. */
    double mediana = 0;
    if (npos > 0) {
        double copia[256];
        for (int i = 0; i < npos; i++) copia[i] = metricas[i];
        for (int i = 0; i < npos; i++) for (int j = i+1; j < npos; j++) if (copia[j] < copia[i]) { double t=copia[i];copia[i]=copia[j];copia[j]=t; }
        mediana = copia[npos/2];
    }
    double prominencia = (mediana > 1e-9) ? bestv/mediana : 0.0;
    printf("estabilidad=%.2f prominencia=%.2f\n", dif_rel, prominencia);
    /* Refinar el pico con una parabola usando los vecinos del barrido. */
    int best_idx = -1;
    for (int i = 0; i < npos; i++) if (posiciones[i] == best) { best_idx = i; break; }
    if (best_idx > 0 && best_idx < npos-1) {
        double y0 = metricas[best_idx-1], y1 = metricas[best_idx], y2 = metricas[best_idx+1];
        double den = (y0 - 2*y1 + y2);
        double dx = (fabs(den) > 1e-12) ? 0.5*(y0 - y2)/den : 0.0;
        if (dx > 0.5) dx = 0.5; if (dx < -0.5) dx = -0.5;
        int fino = (int)lround(best + dx*step);
        if (fino < 0) fino = 0; if (fino > 255) fino = 255;
        best = fino;
    }
    int rc = 0;
    if (dif_rel > 5.0) { printf("aviso=escena_inestable\n"); rc = 5; }
    if (prominencia < 1.20) { printf("aviso=sin_contraste\n"); rc = 6; }
    if (best >= 0) {
        uint8_t *f = grab();
        if (f) release_buf();
        set_focus(best);
        usleep(150000);
        f = grab();
        if (f) {
            FILE *o = fopen(out, "wb");
            if (o) { fwrite(f, 1, fsize, o); fclose(o); printf("mejor=0x%02x metrica=%.6f -> %s\n", best, bestv, out); }
            else printf("no se pudo guardar\n");
            release_buf();
        }
    }
    free(acc_g);
    if (rc) return rc;
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    ioctl(vfd, VIDIOC_STREAMOFF, &t);
    close(vfd);
    return 0;
}
