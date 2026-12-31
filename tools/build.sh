#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# build.sh — canonical entry point to build and test the camera C tools.
# Usage: ./build.sh [all|check|test|install|clean]
#   all      build the tools and the common camlib library (default)
#   check    build and run the tests (test-herramientas.sh)
#   test     alias for check
#   install  install binaries and scripts under PREFIX (default /usr/local)
#   clean    remove generated binaries, objects and library
# Respects the usual make variables: CC, CFLAGS, PREFIX and DESTDIR.
set -eu
DIR=$(CDPATH='' cd -- "$(dirname "$0")" && pwd)
OBJ=${1:-all}
case "$OBJ" in
    all|check|install|clean) ;;
    test) OBJ=check ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    *) echo "usage: $0 [all|check|test|install|clean]" >&2; exit 2 ;;
esac
cd "$DIR"
exec make "$OBJ"
