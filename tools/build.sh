#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# build.sh — entrada canonica para compilar y probar las herramientas C de camara.
# Uso: ./build.sh [all|check|test|install|clean]
#   all      compila las herramientas y la libreria comun camlib (por defecto)
#   check    compila y ejecuta las pruebas (test-herramientas.sh)
#   test     alias de check
#   install  instala binarios y scripts en PREFIX (por defecto /usr/local)
#   clean    borra binarios, objetos y la libreria generados
# Respeta las variables habituales de make: CC, CFLAGS, PREFIX y DESTDIR.
set -eu
DIR=$(CDPATH='' cd -- "$(dirname "$0")" && pwd)
OBJ=${1:-all}
case "$OBJ" in
    all|check|install|clean) ;;
    test) OBJ=check ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    *) echo "uso: $0 [all|check|test|install|clean]" >&2; exit 2 ;;
esac
cd "$DIR"
exec make "$OBJ"
