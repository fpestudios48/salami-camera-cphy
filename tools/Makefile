# SPDX-License-Identifier: AGPL-3.0-or-later
# Construye las herramientas C del paquete de camara.
# camlib.c es la libreria comun; build.sh es la entrada unica de build.
# El kernel y los modulos se compilan aparte (ver README). Los scripts de
# captura salami-* viven en salami-shell; aqui solo queda capturar-hdr-raws.
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /usr/local
AR ?= ar

BINS = raw10bmp raw10jpg raw10pipe raw10preview raw10avg bmp-sanear \
       raw10dng afavg afscan exposcan expostab hdrraw lscgen cfatest hdrfuse \
       eepromdump raw10color camquality bmp-thumb
SCRIPTS = capturar-hdr-raws
LIB = libcam.a

all: $(BINS)

camlib.o: camlib.c camlib.h raw10.h
	$(CC) $(CFLAGS) -c -o $@ camlib.c
$(LIB): camlib.o
	$(AR) rcs $@ camlib.o

raw10bmp: raw10bmp.c raw10.h camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB) -lm
raw10jpg: raw10jpg.c raw10.h camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB) -ljpeg -lm
raw10pipe: raw10pipe.c raw10.h camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB) -lm
raw10preview: raw10preview.c raw10.h camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB) -ljpeg -lm
raw10avg: raw10avg.c raw10.h
	$(CC) $(CFLAGS) -o $@ $<
raw10dng: raw10dng.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
bmp-sanear: bmp-sanear.c camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB)
afavg: afavg.c
	$(CC) $(CFLAGS) -o $@ $< -lm
afscan: afscan.c
	$(CC) $(CFLAGS) -o $@ $< -lm
exposcan: exposcan.c
	$(CC) $(CFLAGS) -o $@ $<
expostab: expostab.c
	$(CC) $(CFLAGS) -o $@ $<
hdrraw: hdrraw.c raw10.h camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB) -lm
lscgen: lscgen.c raw10.h
	$(CC) $(CFLAGS) -o $@ $< -lm
cfatest: cfatest.c raw10.h camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB) -lm
hdrfuse: hdrfuse.c camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB) -lm
eepromdump: eepromdump.c
	$(CC) $(CFLAGS) -o $@ $<
raw10color: raw10color.c raw10.h camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB) -lm
camquality: camquality.c camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB)
bmp-thumb: bmp-thumb.c camlib.h $(LIB)
	$(CC) $(CFLAGS) -o $@ $< $(LIB)

check: all
	./test-herramientas.sh

test: check

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BINS) $(DESTDIR)$(PREFIX)/bin/
	install -m 755 $(SCRIPTS) $(DESTDIR)$(PREFIX)/bin/
	install -m 755 rotate24.py $(DESTDIR)$(PREFIX)/bin/rotate24
	install -m 755 mkavi.py $(DESTDIR)$(PREFIX)/bin/

clean:
	rm -f $(BINS) $(LIB) camlib.o

.PHONY: all check test install clean
