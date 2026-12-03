# Construye las herramientas de usuario del paquete de camara.
# El kernel y los modulos se compilan aparte (ver README).
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /usr/local

BINS = raw10bmp raw10jpg raw10pipe raw10preview raw10avg bmp-sanear
SCRIPTS = salami-foco salami-foto salami-snapshot salami-cam-preview salami-video salami-fotos-list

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
bmp-sanear: bmp-sanear.c
	$(CC) $(CFLAGS) -o $@ $<

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BINS) $(DESTDIR)$(PREFIX)/bin/
	install -m 755 $(SCRIPTS) $(DESTDIR)$(PREFIX)/bin/
	install -m 755 rotate24 $(DESTDIR)$(PREFIX)/bin/
	install -m 755 mkavi.py $(DESTDIR)$(PREFIX)/bin/

clean:
	rm -f $(BINS)

.PHONY: all install clean
