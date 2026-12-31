// SPDX-License-Identifier: AGPL-3.0-or-later
/* camlib.h — shared utilities for the camera tools (salami-camera-cphy).
 *
 * Collects the helpers that used to be copied across several C tools:
 * 24-bit BMP read/write, AWB profile and tone-curve loading, percentiles and
 * clamps. Standard C only; links against camlib.c.
 */
#ifndef CAMLIB_H
#define CAMLIB_H

#include <stddef.h>
#include <stdint.h>

/* Path to the calibrated AWB profile used by raw10bmp/raw10jpg (and raw10preview). */
#define CAM_PERFIL_AWB "/home/salami/.config/salami/awb.conf"

/* --- Clamps (inline in the header for pixel loops) --- */
static inline int cam_clip(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline double cam_clipd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* --- Perfiles --- */
/* Load a DNG tone curve (comma-separated x,y pairs) into an n-entry LUT
 * normalised to 0..1. Returns 0 and fills lut; -1 on failure. */
int cam_cargar_tono(const char *ruta, float *lut, int n);

/* Read an AWB profile (kr=, kg=, kb=; one key per line). Fills the values
 * found and returns a mask: 1=kr, 2=kg, 4=kb (0 if none).
 * A usable profile needs kr and kb: (found & 5) == 5. */
int cam_leer_perfil_awb(const char *ruta, double *kr, double *kg, double *kb);

/* --- Percentiles --- */
/* Percentile q (0..1) of a histogram with nbin buckets and total samples. */
double cam_pctil_hist(const unsigned long *hist, int nbin, long total, double q);
/* Percentile q (0..1) of a float sample; sorts v in place. */
float cam_pctil_float(float *v, size_t n, double q);

/* --- 24-bit BMP (bottom-up, row aligned to 4 bytes) --- */
/* Write pix (bottom-up rows, stride = (w*3+3)&~3) as a 24-bit BMP. 0 or -1. */
int cam_escribir_bmp24(const char *ruta, const unsigned char *pix, int w, int h);
/* Read a bottom-up 24-bit BMP. Allocates *px (free with free()); if hdr_out is
 * not NULL, saves the 54 header bytes. Returns 0 or -1. */
int cam_leer_bmp24(const char *ruta, unsigned char **px, int *w, int *h, unsigned char hdr_out[54]);

#endif /* CAMLIB_H */
