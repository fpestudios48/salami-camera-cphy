// SPDX-License-Identifier: AGPL-3.0-or-later
/* raw10dng.c — export a MIPI RAW10 (4096x3072) to DNG with IMX890 metadata.
 *
 * Equivalent to raw10dng.py but without Python/numpy: intended for the phone.
 * Writes TIFF/DNG: 16-bit RGGB CFA, black/white levels, ActiveArea/DefaultCrop,
 * ColorMatrix1 (illuminant A) and ColorMatrix2 (D65) from the ODM and the RAW's AsShotNeutral.
 *
 * Usage: raw10dng in.raw out.dng [width] [height] [black]
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "raw10.h"

#define RAW_OFF 0x10000u   /* data starts at 64 KiB (aligned) */

typedef struct { uint16_t tag, type; uint32_t count; uint16_t val[4]; int ext; } Ent;
static Ent ents[64]; static int ne;
static uint8_t *pay; static size_t pay_len, pay_cap;

static void pay_add(const void *data, size_t len, uint32_t *off) {
    if (pay_len + len > pay_cap) { pay_cap = (pay_len + len) * 2 + 64; pay = realloc(pay, pay_cap); }
    *off = (uint32_t)pay_len;
    memcpy(pay + pay_len, data, len); pay_len += len;
}
static void add(uint16_t tag, uint16_t type, uint32_t count, const void *data, size_t len) {
    Ent *e = &ents[ne++]; e->tag = tag; e->type = type; e->count = count;
    uint16_t sz = (type == 3) ? 2 : (type == 4 || type == 9) ? 4 : (type == 5 || type == 10) ? 8 : 1;
    size_t bytes = (size_t)count * sz;
    e->ext = bytes > 4;
    if (!e->ext) {
        memset(e->val, 0, sizeof(e->val)); memcpy(e->val, data, bytes);
    } else {
        uint32_t off; pay_add(data, len, &off);
        memcpy(e->val, &off, 4);
    }
}
static void add_long(uint16_t tag, uint32_t v) { add(tag, 4, 1, &v, 4); }
static void add_short(uint16_t tag, uint16_t v) { add(tag, 3, 1, &v, 2); }
static void add_ascii(uint16_t tag, const char *s) { add(tag, 2, (uint32_t)strlen(s) + 1, s, strlen(s) + 1); }
static void add_rationals(uint16_t tag, const int32_t *num, const int32_t *den, int n, int sign) {
    uint8_t buf[9 * 8];
    for (int i = 0; i < n; i++) {
        memcpy(buf + i * 8, &num[i], 4); memcpy(buf + i * 8 + 4, &den[i], 4);
    }
    add(tag, sign ? 10 : 5, (uint32_t)n, buf, (size_t)n * 8);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s in.raw out.dng [w] [h] [black]\n", argv[0]); return 2; }
    int W = argc > 3 ? atoi(argv[3]) : 4096;
    int H = argc > 4 ? atoi(argv[4]) : 3072;
    int black = argc > 5 ? atoi(argv[5]) : 64;
    if (W < 4 || H < 4 || W > 16384 || H > 16384) {
        fprintf(stderr, "DNG: invalid dimensions (4..16384)\n");
        return 2;
    }
    uint8_t *buf; size_t sz;
    if (r10_read(argv[1], &buf, &sz)) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
    if (sz < (size_t)W * H * 10 / 8) { fprintf(stderr, "short RAW\n"); return 1; }
    uint16_t *raw = calloc((size_t)W * H, 2);
    if (!raw) { free(buf); return 1; }
    uint16_t px[4];
    for (size_t i = 0; i < (size_t)W * H / 4; i++) {
        r10_unpack(buf, sz, i, px);
        for (int k = 0; k < 4; k++) raw[i * 4 + k] = px[k];
    }
    free(buf);
    /* AsShotNeutral: Bayer means in the central area (RGGB). Subtract the pedestal:
     * otherwise the gains are diluted (signal 100/100/50 with black 64 gives
     * 164/164/114 -> 1.00/1.00/1.44 instead of 1.00/1.00/2.00). */
    double sr = 0, sg = 0, sb = 0; long nr = 0, ng = 0, nb = 0;
    for (int y = H / 4; y < 3 * H / 4; y++) {
        for (int x = W / 4; x < 3 * W / 4; x++) {
            double v = (double)raw[(size_t)y * W + x] - black;
            if (v < 0) v = 0;
            int er = !(y & 1) && !(x & 1), eb = (y & 1) && (x & 1);
            if (er) { sr += v; nr++; } else if (eb) { sb += v; nb++; } else { sg += v; ng++; }
        }
    }
    if (!nr || !ng || !nb) {
        fprintf(stderr, "DNG: image too small for neutral\n");
        free(raw);
        return 2;
    }
    double mr = sr / nr, mg = sg / ng, mb = sb / nb;
    if (mg < 1) mg = 1;
    double n0 = mg / (mr > 1 ? mr : 1), n2 = mg / (mb > 1 ? mb : 1);
    int32_t an[3] = { (int32_t)(n0 * 100000), 100000, (int32_t)(n2 * 100000) };
    int32_t aden[3] = { 100000, 100000, 100000 };
    /* ColorMatrix1/2 from the ODM (x10000) */
    static const int32_t cm1[9] = { 9848, -3684, -1011, -2682, 11295, 1152, 588, 403, 5348 };
    static const int32_t cm2[9] = { 19084, -13277, 1113, -2221, 11645, 2236, 1410, -884, 8508 };
    int32_t cden[9] = { 10000,10000,10000,10000,10000,10000,10000,10000,10000 };

    uint8_t ver[4] = {1,4,0,0}, ver2[4] = {1,1,0,0};
    uint8_t plane[3] = {0,1,2}, cfa[4] = {0,1,1,2};
    uint16_t pat[2] = {2,2};
    uint32_t crop[2] = {0,0}, csize[2] = {(uint32_t)W,(uint32_t)H};
    uint32_t area[4] = {0,0,(uint32_t)H,(uint32_t)W};
    add_short(254, 0); add_long(256, W); add_long(257, H); add_short(258, 16);
    add_short(259, 1); add_short(262, 32803); add_ascii(271, "OnePlus");
    add_ascii(272, "OnePlus 11 (IMX890)"); add_long(273, RAW_OFF); add_short(274, 1);
    add_short(277, 1); add_long(278, H); add_long(279, (uint32_t)W * H * 2);
    add_short(284, 1); add(33421, 3, 2, pat, 4); add(33422, 1, 4, cfa, 4);
    add(50706, 1, 4, ver, 4); add(50707, 1, 4, ver2, 4);
    add_ascii(50708, "OnePlus 11 IMX890 salami");
    add(50710, 1, 3, plane, 3); add_short(50711, 1);
    add_long(50714, (uint32_t)black); add_long(50717, 1023);
    add(50719, 4, 2, crop, 8); add(50720, 4, 2, csize, 8);
    add_rationals(50721, cm1, cden, 9, 1); add_rationals(50722, cm2, cden, 9, 1);
    add_rationals(50728, an, aden, 3, 0);
    { int32_t z = 0, d = 1000; add_rationals(50730, &z, &d, 1, 1); }
    add_short(50778, 17); add_short(50779, 21);
    add(50829, 4, 4, area, 16);

    size_t ifd_size = 2 + (size_t)ne * 12 + 4;
    size_t head_end = 8 + ifd_size;
    uint32_t raw_off = RAW_OFF;
    if (head_end + pay_len > raw_off) raw_off = (uint32_t)((head_end + pay_len + 4095) & ~4095u);
    /* payload offsets are relative: convert them to absolute */
    for (int i = 0; i < ne; i++) {
        if (ents[i].ext) {
            uint32_t rel; memcpy(&rel, ents[i].val, 4);
            uint32_t abs = (uint32_t)head_end + rel;
            memcpy(ents[i].val, &abs, 4);
        }
    }
    /* update StripOffsets (tag 273) to the final offset */
    for (int i = 0; i < ne; i++) if (ents[i].tag == 273) memcpy(ents[i].val, &raw_off, 4);
    FILE *f = fopen(argv[2], "wb");
    if (!f) { perror("fopen"); return 1; }
    uint8_t hdr[8] = {'I','I',42,0,8,0,0,0};
    fwrite(hdr, 1, 8, f);
    uint8_t cnt[2] = { (uint8_t)(ne & 0xff), (uint8_t)(ne >> 8) };
    fwrite(cnt, 1, 2, f);
    for (int i = 0; i < ne; i++) {
        uint8_t e[12];
        memcpy(e, &ents[i].tag, 2); memcpy(e + 2, &ents[i].type, 2);
        memcpy(e + 4, &ents[i].count, 4); memcpy(e + 8, ents[i].val, 4);
        fwrite(e, 1, 12, f);
    }
    uint32_t next = 0; fwrite(&next, 1, 4, f);
    if (pay_len) fwrite(pay, 1, pay_len, f);
    long pos = ftell(f);
    while ((uint32_t)pos < raw_off) { fputc(0, f); pos++; }
    fwrite(raw, 1, (size_t)W * H * 2, f);
    fclose(f);
    fprintf(stderr, "DNG %dx%d black=%d AsShotNeutral=%.3f/1.000/%.3f\n", W, H, black, n0, n2);
    printf("%s\n", argv[2]);
    return 0;
}
