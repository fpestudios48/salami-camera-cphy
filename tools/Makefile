# SPDX-License-Identifier: AGPL-3.0-or-later
# Construye las herramientas C del paquete de camara.
# El kernel y los modulos se compilan aparte (ver README). Los scripts de
# captura salami-* viven en salami-shell; aqui solo queda capturar-hdr-raws.
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /usr/local

BINS = raw10bmp raw10jpg raw10pipe raw10preview raw10avg bmp-sanear \
       raw10dng afavg afscan exposcan expostab hdrraw lscgen cfatest hdrfuse \
       eepromdump raw10color camquality bmp-thumb
SCRIPTS = capturar-hdr-raws

all: $(BINS)

raw10bmp: raw10bmp.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
raw10jpg: raw10jpg.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -ljpeg -lm
raw10pipe: raw10pipe.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
raw10preview: raw10preview.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -ljpeg -lm
raw10avg: raw10avg.c
	$(CC) $(CFLAGS) -o $@ $<
raw10dng: raw10dng.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
bmp-sanear: bmp-sanear.c
	$(CC) $(CFLAGS) -o $@ $<
afavg: afavg.c
	$(CC) $(CFLAGS) -o $@ $< -lm
afscan: afscan.c
	$(CC) $(CFLAGS) -o $@ $< -lm
exposcan: exposcan.c
	$(CC) $(CFLAGS) -o $@ $<
expostab: expostab.c
	$(CC) $(CFLAGS) -o $@ $<
hdrraw: hdrraw.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
lscgen: lscgen.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
cfatest: cfatest.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
hdrfuse: hdrfuse.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
eepromdump: eepromdump.c
	$(CC) $(CFLAGS) -o $@ $<
raw10color: raw10color.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
camquality: camquality.c
	$(CC) $(CFLAGS) -o $@ $<
bmp-thumb: bmp-thumb.c
	$(CC) $(CFLAGS) -o $@ $<

check: all
	./test-herramientas.sh

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BINS) $(DESTDIR)$(PREFIX)/bin/
	install -m 755 $(SCRIPTS) $(DESTDIR)$(PREFIX)/bin/
	install -m 755 rotate24.py $(DESTDIR)$(PREFIX)/bin/rotate24
	install -m 755 mkavi.py $(DESTDIR)$(PREFIX)/bin/

clean:
	rm -f $(BINS)

.PHONY: all install clean
