// SPDX-License-Identifier: AGPL-3.0-or-later
/* eepromdump: dump a 16-bit-addressed i2c EEPROM (GT24P128, camera).
 * Usage: eepromdump /dev/i2c-0 0x50 out.bin [size] [chunk]
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s /dev/i2c-N addr out.bin [size] [chunk]\n", argv[0]); return 2; }
    const char *dev = argv[1];
    int addr = (int)strtol(argv[2], NULL, 0);
    const char *out = argv[3];
    size_t size = argc > 4 ? (size_t)strtoul(argv[4], NULL, 0) : 16384;
    int chunk = argc > 5 ? atoi(argv[5]) : 8;
    /* rb[64] is fixed and the EEPROM uses 16-bit addressing: chunk>64 overflows
     * the stack on read; chunk<=0 overflows buf in memset/memcpy and off never advances. */
    if (chunk < 1 || chunk > 64) {
        fprintf(stderr, "chunk out of range (1..64)\n"); return 2;
    }
    if (size > 65536) {
        fprintf(stderr, "size > 64 KiB (16-bit address)\n"); return 2;
    }
    int fd = open(dev, O_RDWR);
    if (fd < 0) { perror(dev); return 1; }
    if (ioctl(fd, I2C_SLAVE, addr) < 0) { perror("I2C_SLAVE"); return 1; }
    uint8_t *buf = malloc(size);
    if (!buf) return 1;
    size_t off = 0; int fails = 0;
    while (off < size) {
        uint8_t ab[2] = { (uint8_t)(off >> 8), (uint8_t)(off & 0xff) };
        uint8_t rb[64];
        struct i2c_msg msgs[2] = {
            { .addr = addr, .flags = 0, .len = 2, .buf = ab },
            { .addr = addr, .flags = I2C_M_RD, .len = (uint16_t)chunk, .buf = rb },
        };
        struct i2c_rdwr_ioctl_data d = { .msgs = msgs, .nmsgs = 2 };
        if (ioctl(fd, I2C_RDWR, &d) < 0) { fails++; memset(buf + off, 0xff, chunk); }
        else memcpy(buf + off, rb, chunk);
        off += chunk;
        if ((off % 1024) == 0) fprintf(stderr, "\r%zu/%zu", off, size);
    }
    fprintf(stderr, "\n");
    FILE *f = fopen(out, "wb");
    if (!f) { perror(out); return 1; }
    fwrite(buf, 1, size, f);
    fclose(f);
    printf("%s: %zu bytes, %d failures\n", out, size, fails);
    return 0;
}
