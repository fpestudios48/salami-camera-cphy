#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# test-herramientas.sh — minimal reproducible tests for the C tools.
#
# Generates a synthetic RAW10 (64x48) and checks that raw10dng writes a DNG with
# the expected tags and that raw10bmp/raw10pipe write valid BMPs.
#
# Usage: ./test-herramientas.sh [work-directory]
set -eu
DIR=$(CDPATH='' cd -- "$(dirname "$0")" && pwd)
if [ "$#" -ge 1 ]; then
    TMP=$1
    mkdir -p "$TMP"
    CLEANUP=0
else
    TMP=$(mktemp -d)
    CLEANUP=1
fi
trap 'if [ "$CLEANUP" = 1 ]; then rm -rf "$TMP"; fi' EXIT
W=64; H=48
CC=${CC:-cc}
for t in raw10dng raw10bmp raw10pipe raw10color camquality bmp-thumb; do
    $CC -O2 -I "$DIR" -o "$TMP/$t" "$DIR/$t.c" "$DIR/camlib.c" -lm
done
RAW="$TMP/test.raw"
python3 - "$RAW" "$W" "$H" <<'PY'
import struct, sys
raw, W, H = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
vals = [((x*7 + y*3) % 1024) for y in range(H) for x in range(W)]
out = bytearray()
for i in range(0, len(vals), 4):
    v = vals[i:i+4] + [0]*(4-len(vals[i:i+4]))
    out += bytes([(v[0]>>2)&0xff, (v[1]>>2)&0xff, (v[2]>>2)&0xff, (v[3]>>2)&0xff,
                  ((v[0]&3)<<6)|((v[1]&3)<<4)|((v[2]&3)<<2)|(v[3]&3)])
open(raw, 'wb').write(out)
PY

echo "== raw10dng"
"$TMP/raw10dng" "$RAW" "$TMP/out.dng" $W $H 64 >/dev/null
[ -s "$TMP/out.dng" ]
head -c 4 "$TMP/out.dng" | grep -q 'II\*' || { echo "DNG without TIFF header"; exit 1; }
if command -v tiffinfo >/dev/null; then
    tiffinfo "$TMP/out.dng" 2>/dev/null | grep -q "Image Width: $W" || { echo "DNG without width"; exit 1; }
    tiffinfo "$TMP/out.dng" 2>/dev/null | grep -q 'DNGVersion' || { echo "DNG without DNGVersion"; exit 1; }
fi
echo "  ok"

echo "== raw10bmp"
"$TMP/raw10bmp" "$RAW" "$TMP/out.bmp" $W $H 2 2>/dev/null
[ "$(head -c 2 "$TMP/out.bmp")" = "BM" ] || { echo "invalid BMP"; exit 1; }
echo "  ok"

echo "== raw10pipe"
"$TMP/raw10pipe" "$RAW" "$TMP/pipe.bmp" $W $H --black 64 --awb --ae --denoise 2 2>/dev/null
[ "$(head -c 2 "$TMP/pipe.bmp")" = "BM" ] || { echo "invalid pipe BMP"; exit 1; }
echo "  ok"

echo "== raw10pipe + synthetic profile (LSC/CS/CCM/tone)"
cat > "$TMP/lsc.txt" <<EOF
2 2
1.0 1.0 1.0 1.2 1.2 1.2
1.1 1.1 1.1 1.3 1.3 1.3
EOF
cat > "$TMP/cs.txt" <<EOF
2 2
1.0 1.0 1.0 1.0 1.0 1.0
1.0 1.0 1.0 1.0 1.0 1.0
EOF
cat > "$TMP/tone.txt" <<EOF
0.0, 0.0, 0.5, 0.45, 1.0, 1.0,
EOF
"$TMP/raw10pipe" "$RAW" "$TMP/pipe2.bmp" $W $H --black 64 --awb --ae --denoise 2 \
    --lsc "$TMP/lsc.txt" --cs "$TMP/cs.txt" --tone "$TMP/tone.txt" \
    --ccm 1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0 2>/dev/null
[ "$(head -c 2 "$TMP/pipe2.bmp")" = "BM" ] || { echo "invalid pipe2 BMP"; exit 1; }
echo "  ok"

echo "== raw10color"
"$TMP/raw10color" "$RAW" "$TMP/color.bmp" $W $H 2 -q 2>/dev/null
[ "$(head -c 2 "$TMP/color.bmp")" = "BM" ] || { echo "invalid raw10color BMP"; exit 1; }
echo "  ok"

echo "== raw10color --gris-mundo --tinte"
"$TMP/raw10color" "$RAW" "$TMP/color2.bmp" $W $H 2 --gris-mundo --tinte 1.5,0.9 2>"$TMP/color2.log"
[ "$(head -c 2 "$TMP/color2.bmp")" = "BM" ] || { echo "invalid raw10color --gris-mundo BMP"; exit 1; }
grep -q 'gray-world' "$TMP/color2.log" || { echo "raw10color without --gris-mundo AWB"; exit 1; }
grep -q 'tint=1.50,0.90' "$TMP/color2.log" || { echo "raw10color without tint"; exit 1; }
echo "  ok"

echo "== raw10color --hdesat"
"$TMP/raw10color" "$RAW" "$TMP/color3.bmp" $W $H 2 --hdesat 0.8 2>"$TMP/color3.log"
[ "$(head -c 2 "$TMP/color3.bmp")" = "BM" ] || { echo "invalid raw10color --hdesat BMP"; exit 1; }
echo "  ok"

echo "== raw10color --csombra"
"$TMP/raw10color" "$RAW" "$TMP/color4.bmp" $W $H 2 -C --csombra 4 --csombra-umbral 10,60 2>"$TMP/color4.log"
[ "$(head -c 2 "$TMP/color4.bmp")" = "BM" ] || { echo "invalid raw10color --csombra BMP"; exit 1; }
grep -q 'csombra: shadow chroma' "$TMP/color4.log" || { echo "raw10color without --csombra"; exit 1; }
echo "  ok"

echo "== camquality"
dd if=/dev/zero of="$TMP/full.raw" bs=1024 count=15360 2>/dev/null
"$TMP/camquality" -f "$TMP/full.raw" > "$TMP/camquality.out" 2>/dev/null
grep -q 'hash=.*p999=.*p50=.*fp50=' "$TMP/camquality.out" || { echo "camquality without expected tokens"; exit 1; }
echo "  ok"

echo "== bmp-thumb"
"$TMP/bmp-thumb" "$TMP/out.bmp" "$TMP/thumb.bmp" 2
[ "$(head -c 2 "$TMP/thumb.bmp")" = "BM" ] || { echo "invalid bmp-thumb BMP"; exit 1; }
[ "$(wc -c < "$TMP/thumb.bmp")" -lt "$(wc -c < "$TMP/out.bmp")" ] || { echo "bmp-thumb does not shrink"; exit 1; }
echo "  ok"

echo "== error cases"
: > "$TMP/empty.raw"
if "$TMP/raw10dng" "$TMP/empty.raw" "$TMP/no.dng" $W $H 64 >/dev/null 2>&1; then
    echo "raw10dng accepted an empty RAW"; exit 1
fi
if "$TMP/raw10bmp" "$TMP/no-existe.raw" "$TMP/no.bmp" $W $H 2 >/dev/null 2>&1; then
    echo "raw10bmp accepted a nonexistent file"; exit 1
fi
echo "  ok"

echo "== package scope"
for s in "$DIR"/salami-*; do
    [ -e "$s" ] || continue
    echo "duplicate capture script: $(basename "$s") (lives in salami-shell)"; exit 1
done
[ -x "$DIR/capturar-hdr-raws" ] || { echo "missing capturar-hdr-raws"; exit 1; }
sh -n "$DIR/capturar-hdr-raws" || { echo "capturar-hdr-raws fails sh -n"; exit 1; }
echo "  ok"

echo "== Makefile coverage"
for src in "$DIR"/*.c; do
    base=$(basename "$src")
    grep -qF "$base" "$DIR/Makefile" || { echo "Makefile does not build $base"; exit 1; }
done
echo "  ok"

echo "ALL OK"
