// SPDX-License-Identifier: AGPL-3.0-or-later
/* camquality.c - captura RAW10 del IMX890 con los controles aplicados DESPUES de
 * STREAMON, y estadisticas por canal (color) por frame. Tambien analiza un .raw ya
 * capturado.
 *
 * Captura:
 *   camquality -e EXP [-g GAIN] [-b VBLANK] [-n N] [-k K] [-w S] [-o DIR]
 *              [-d /dev/video6] [-s /dev/v4l-subdev30] [-r WxH+X+Y] [-p]
 *   -e  exposicion (lineas)   -g  ganancia analogica (0..978)   -b  vblank (0=no tocar)
 *   -n  frames utiles (3)     -k  frames a descartar (3; con -p: 0)
 *   -w  asentamiento en segundos (1)   -o  directorio donde guardar el ultimo .raw
 *   -p  aplica los controles ANTES de STREAMON (demuestra el fallo: el frame 0 sale
 *       con el valor de la tabla de modo, no con el pedido)
 *
 * Analisis:
 *   camquality -f fichero.raw [-r WxH+X+Y]
 *
 * Salida por frame/fichero:
 *   hash FNV-1a, p99.9 de luma, % saturados (4 canales), medias R/Gr/Gb/B del frame
 *   completo y del ROI, y sobre el ROI: G/R, B/G, balance = max/min-1; ademas los
 *   cocientes con el pedestal (64 counts) restado.
 */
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
#include <linux/videodev2.h>

#define W 4096
#define H 3072
#define NBUFS 4
#define BLACK 64.0

static int bpl = W * 10 / 8;
static size_t fsize = (size_t)(W * 10 / 8) * H;
static int vfd = -1, sfd = -1;
static void *bufs[NBUFS];
static int nbufs = 0;

/* RAW10 MIPI: 4 pixeles en 5 bytes; los 2 bits bajos van en el 5o byte. */
static inline uint16_t px10(const uint8_t *row, int x)
{
	size_t o = (size_t)(x >> 2) * 5;
	unsigned b4 = row[o + 4];
	switch (x & 3) {
	case 0:  return (uint16_t)((row[o] << 2) | ((b4 >> 6) & 3));
	case 1:  return (uint16_t)((row[o + 1] << 2) | ((b4 >> 4) & 3));
	case 2:  return (uint16_t)((row[o + 2] << 2) | ((b4 >> 2) & 3));
	default: return (uint16_t)((row[o + 3] << 2) | (b4 & 3));
	}
}

static uint64_t fnv1a(const uint8_t *p, size_t n)
{
	uint64_t h = 1469598103934665603ULL;
	for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
	return h;
}

typedef struct {
	double mean[4];              /* R, Gr, Gb, B */
	double p999[4], p50[4];      /* por canal */
	double luma_p999, luma_p50;
	double sat_pct;              /* % de muestras (4 canales) >= 1000 */
	long nsamp;                  /* bloques 2x2 muestreados */
} q_t;

static double pct(const unsigned *h, long n, double q)
{
	long target = (long)(n * q);
	long acc = 0;
	for (int i = 0; i < 1024; i++) {
		acc += h[i];
		if (acc >= target) return i;
	}
	return 1023;
}

static void quant(const uint8_t *f, int rx, int ry, int rw, int rh, q_t *q)
{
	static unsigned h[5][1024];
	memset(q, 0, sizeof *q);
	memset(h, 0, sizeof h);
	if (rx < 0) rx = 0;
	if (ry < 0) ry = 0;
	if (rx + rw > W) rw = W - rx;
	if (ry + rh > H) rh = H - ry;
	if (rw <= 0 || rh <= 0) return;
	double sum[4] = { 0, 0, 0, 0 };
	long n = 0, sat = 0;
	for (int y = ry; y + 1 < ry + rh; y += 2) {
		const uint8_t *r0 = f + (size_t)y * bpl;
		const uint8_t *r1 = r0 + bpl;
		for (int x = rx; x + 1 < rx + rw; x += 2) {
			unsigned R = px10(r0, x), Gr = px10(r0, x + 1);
			unsigned Gb = px10(r1, x), B = px10(r1, x + 1);
			unsigned l = (R + Gr + Gb + B) >> 2;
			h[0][R & 1023]++; h[1][Gr & 1023]++; h[2][Gb & 1023]++; h[3][B & 1023]++;
			h[4][l & 1023]++;
			sum[0] += R; sum[1] += Gr; sum[2] += Gb; sum[3] += B;
			sat += (R >= 1000) + (Gr >= 1000) + (Gb >= 1000) + (B >= 1000);
			n++;
		}
	}
	q->nsamp = n;
	if (!n) return;
	for (int c = 0; c < 4; c++) {
		q->mean[c] = sum[c] / n;
		q->p50[c] = pct(h[c], n, 0.50);
		q->p999[c] = pct(h[c], n, 0.999);
	}
	q->luma_p50 = pct(h[4], n, 0.50);
	q->luma_p999 = pct(h[4], n, 0.999);
	q->sat_pct = 100.0 * sat / (4.0 * n);
}

static void line(const char *name, const uint8_t *f, uint64_t hash, int rx, int ry, int rw, int rh)
{
	q_t full, roi;
	quant(f, 0, 0, W, H, &full);
	quant(f, rx, ry, rw, rh, &roi);
	double R = roi.mean[0], Gr = roi.mean[1], Gb = roi.mean[2], B = roi.mean[3];
	double G = (Gr + Gb) / 2.0;
	double sigR = R - BLACK, sigG = G - BLACK, sigB = B - BLACK;
	double gr = R > 0 ? G / R : 0, bg = G > 0 ? B / G : 0;
	double grs = sigR > 0 ? sigG / sigR : 0, bgs = sigG > 0 ? sigB / sigG : 0;
	double mn = R < G ? (R < B ? R : B) : (G < B ? G : B);
	double mx = R > G ? (R > B ? R : B) : (G > B ? G : B);
	double bal = mn > 0 ? 100.0 * (mx / mn - 1.0) : 0;
	/* p50 = mediana del ROI central (misma region que p999); fp50 = mediana del fotograma
	 * completo. Los dos tokens van al final para no romper los parsers que buscan
	 * "p999=... sat=..." seguidos (salami-flat-captura) ni el ".*p999=" de las colas. */
	printf("%s hash=%016llx p999=%.0f sat=%.4f%% | full R=%.1f Gr=%.1f Gb=%.1f B=%.1f"
	       " | roi R=%.2f Gr=%.2f Gb=%.2f B=%.2f G/R=%.4f B/G=%.4f bal=%.1f%%"
	       " sig G/R=%.4f B/G=%.4f p50=%.0f fp50=%.0f\n",
	       name, (unsigned long long)hash, roi.luma_p999, full.sat_pct,
	       full.mean[0], full.mean[1], full.mean[2], full.mean[3],
	       R, Gr, Gb, B, gr, bg, bal, grs, bgs, roi.luma_p50, full.luma_p50);
}

static int video_setup(void)
{
	struct v4l2_format fmt;
	memset(&fmt, 0, sizeof fmt);
	fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	fmt.fmt.pix_mp.width = W; fmt.fmt.pix_mp.height = H;
	fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_SRGGB10P;
	fmt.fmt.pix_mp.field = V4L2_FIELD_NONE; fmt.fmt.pix_mp.num_planes = 1;
	ioctl(vfd, VIDIOC_S_FMT, &fmt);
	if (ioctl(vfd, VIDIOC_G_FMT, &fmt) == 0) {
		if (fmt.fmt.pix_mp.plane_fmt[0].bytesperline) bpl = (int)fmt.fmt.pix_mp.plane_fmt[0].bytesperline;
		if (fmt.fmt.pix_mp.plane_fmt[0].sizeimage) fsize = fmt.fmt.pix_mp.plane_fmt[0].sizeimage;
	}
	struct v4l2_requestbuffers rb;
	memset(&rb, 0, sizeof rb);
	rb.count = NBUFS; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; rb.memory = V4L2_MEMORY_MMAP;
	if (ioctl(vfd, VIDIOC_REQBUFS, &rb) < 0) { perror("REQBUFS"); return -1; }
	nbufs = rb.count;
	for (int i = 0; i < nbufs; i++) {
		struct v4l2_buffer b; struct v4l2_plane planes[1];
		memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
		b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
		b.m.planes = planes; b.length = 1;
		if (ioctl(vfd, VIDIOC_QUERYBUF, &b) < 0) { perror("QUERYBUF"); return -1; }
		bufs[i] = mmap(NULL, planes[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, vfd, planes[0].m.mem_offset);
		if (bufs[i] == MAP_FAILED) { perror("mmap"); return -1; }
		if (ioctl(vfd, VIDIOC_QBUF, &b) < 0) { perror("QBUF"); return -1; }
	}
	enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	if (ioctl(vfd, VIDIOC_STREAMON, &t) < 0) { perror("STREAMON"); return -1; }
	return 0;
}

static int g_idx = -1;

static int grab(uint8_t **out)
{
	struct v4l2_buffer b; struct v4l2_plane planes[1];
	for (int i = 0; i < 300; i++) {
		memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
		b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP;
		b.m.planes = planes; b.length = 1;
		if (ioctl(vfd, VIDIOC_DQBUF, &b) < 0) {
			if (errno == EAGAIN) { usleep(20000); continue; }
			perror("DQBUF"); return -1;
		}
		g_idx = b.index;
		*out = bufs[g_idx];
		return 0;
	}
	return -1;
}

/* Reencola DESPUES de leer: con QBUF antes, el DMA puede sobrescribir el frame
 * mientras se calculan hash/estadisticas o se guarda con -o. */
static void release_buf(void)
{
	if (g_idx < 0) return;
	struct v4l2_buffer b; struct v4l2_plane planes[1];
	memset(&b, 0, sizeof b); memset(planes, 0, sizeof planes);
	b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_MMAP;
	b.index = g_idx; b.m.planes = planes; b.length = 1;
	if (ioctl(vfd, VIDIOC_QBUF, &b) < 0) perror("QBUF2");
	g_idx = -1;
}

static int s_ctrl(int id, int v)
{
	struct v4l2_control c = { .id = id, .value = v };
	return ioctl(sfd, VIDIOC_S_CTRL, &c);
}

static int g_ctrl(int id)
{
	struct v4l2_control c = { .id = id };
	return ioctl(sfd, VIDIOC_G_CTRL, &c) ? -1 : c.value;
}

static void apply_controls(int exp, int gain, int vblank, const char *tag)
{
	if (vblank > 0) {
		printf("%s vblank(%d)=%d\n", tag, vblank, s_ctrl(V4L2_CID_VBLANK, vblank));
		usleep(200000);
	}
	printf("%s exposure(%d)=%d gain(%d)=%d\n", tag,
	       exp, s_ctrl(V4L2_CID_EXPOSURE, exp), gain, s_ctrl(V4L2_CID_ANALOGUE_GAIN, gain));
	printf("%s readback exposure=%d gain=%d vblank=%d\n", tag,
	       g_ctrl(V4L2_CID_EXPOSURE), g_ctrl(V4L2_CID_ANALOGUE_GAIN), g_ctrl(V4L2_CID_VBLANK));
}

int main(int argc, char **argv)
{
	const char *video = "/dev/video6", *subdev = "/dev/v4l-subdev30", *dir = NULL, *file = NULL;
	int exp = 3400, gain = 0, vblank = 0, n = 3, discard = 3, settle = 1, pre = 0;
	int rx = 1024, ry = 768, rw = 2048, rh = 1536;
	int c;
	while ((c = getopt(argc, argv, "e:g:b:n:k:w:o:d:s:r:f:ph")) != -1) {
		switch (c) {
		case 'e': exp = atoi(optarg); break;
		case 'g': gain = atoi(optarg); break;
		case 'b': vblank = atoi(optarg); break;
		case 'n': n = atoi(optarg); break;
		case 'k': discard = atoi(optarg); break;
		case 'w': settle = atoi(optarg); break;
		case 'o': dir = optarg; break;
		case 'd': video = optarg; break;
		case 's': subdev = optarg; break;
		case 'r': sscanf(optarg, "%dx%d+%d+%d", &rw, &rh, &rx, &ry); break;
		case 'f': file = optarg; break;
		case 'p': pre = 1; discard = 0; break;
		case 'h': default:
			printf("uso: camquality -e EXP [-g G] [-b VB] [-n N] [-k K] [-w S] [-o DIR] [-p]\n"
			       "     camquality -f FILE.raw [-r WxH+X+Y]\n");
			return c == 'h' ? 0 : 2;
		}
	}
	if (file) {
		FILE *f = fopen(file, "rb");
		if (!f) { perror(file); return 2; }
		uint8_t *buf = malloc(fsize);
		if (!buf) { fclose(f); return 2; }
		size_t got = fread(buf, 1, fsize, f);
		fclose(f);
		if (got != fsize) { fprintf(stderr, "%s: corto (%zu)\n", file, got); free(buf); return 2; }
		line(file, buf, fnv1a(buf, fsize), rx, ry, rw, rh);
		free(buf);
		return 0;
	}
	sfd = open(subdev, O_RDWR);
	if (sfd < 0) { perror(subdev); return 2; }
	vfd = open(video, O_RDWR | O_NONBLOCK);
	if (vfd < 0) { perror(video); return 2; }
	if (pre) apply_controls(exp, gain, vblank, "pre-STREAMON");
	if (video_setup() < 0) return 2;
	printf("fmt bpl=%d size=%zu roi=%dx%d+%d+%d exp=%d gain=%d pre=%d\n",
	       bpl, fsize, rw, rh, rx, ry, exp, gain, pre);
	if (!pre) apply_controls(exp, gain, vblank, "post-STREAMON");
	if (settle > 0) sleep(settle);
	uint8_t *frame = NULL;
	for (int i = 0; i < discard; i++) {
		if (grab(&frame) < 0) { fprintf(stderr, "sin frame (descarte)\n"); return 3; }
		release_buf();
	}
	for (int i = 0; i < n; i++) {
		if (grab(&frame) < 0) { fprintf(stderr, "sin frame\n"); return 3; }
		char name[64];
		snprintf(name, sizeof name, "f=%d", i);
		line(name, frame, fnv1a(frame, fsize), rx, ry, rw, rh);
		fflush(stdout);
		if (i != n - 1) release_buf();   /* el ultimo se conserva para -o */
	}
	if (dir && frame) {
		char path[512];
		snprintf(path, sizeof path, "%s/e%d-g%d.raw", dir, exp, gain);
		FILE *f = fopen(path, "wb");
		if (f) { fwrite(frame, 1, fsize, f); fclose(f); printf("guardado %s\n", path); }
	}
	release_buf();
	enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	ioctl(vfd, VIDIOC_STREAMOFF, &t);
	close(vfd); close(sfd);
	return 0;
}
