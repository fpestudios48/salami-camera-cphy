// SPDX-License-Identifier: AGPL-3.0-or-later
/* camlib.h — utilidades comunes de las herramientas de camara (salami-camera-cphy).
 *
 * Reune los helpers que antes estaban copiados en varias herramientas C:
 * escritura/lectura de BMP 24 bits, carga de perfil AWB y de curva de tono,
 * percentiles y clamps. Solo C estandar; se enlaza con camlib.c.
 */
#ifndef CAMLIB_H
#define CAMLIB_H

#include <stddef.h>
#include <stdint.h>

/* Ruta del perfil AWB calibrado que usan raw10bmp/raw10jpg (y raw10preview). */
#define CAM_PERFIL_AWB "/home/salami/.config/salami/awb.conf"

/* --- Clamps (inline en cabecera para los bucles de pixel) --- */
static inline int cam_clip(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline double cam_clipd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* --- Perfiles --- */
/* Carga una curva de tono DNG (pares x,y separados por comas) en una LUT de n
 * entradas normalizadas 0..1. Devuelve 0 y rellena lut; -1 si falla. */
int cam_cargar_tono(const char *ruta, float *lut, int n);

/* Lee un perfil AWB (kr=, kg=, kb=; una clave por linea). Rellena los valores
 * encontrados y devuelve una mascara: 1=kr, 2=kg, 4=kb (0 si no hay ninguno).
 * Para un perfil utilizable hacen falta kr y kb: (vistos & 5) == 5. */
int cam_leer_perfil_awb(const char *ruta, double *kr, double *kg, double *kb);

/* --- Percentiles --- */
/* Percentil q (0..1) de un histograma de nbin cubos con total muestras. */
double cam_pctil_hist(const unsigned long *hist, int nbin, long total, double q);
/* Percentil q (0..1) de una muestra float; ordena v in-place. */
float cam_pctil_float(float *v, size_t n, double q);

/* --- BMP 24 bits (bottom-up, fila alineada a 4 bytes) --- */
/* Escribe pix (filas bottom-up, stride = (w*3+3)&~3) como BMP 24-bit. 0 o -1. */
int cam_escribir_bmp24(const char *ruta, const unsigned char *pix, int w, int h);
/* Lee un BMP 24-bit bottom-up. Reserva *px (liberar con free); si hdr_out no
 * es NULL guarda los 54 bytes de cabecera. Devuelve 0 o -1. */
int cam_leer_bmp24(const char *ruta, unsigned char **px, int *w, int *h, unsigned char hdr_out[54]);

#endif /* CAMLIB_H */
