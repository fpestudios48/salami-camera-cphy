#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""rotate24.py: rotate a 24-bit BMP with no dependencies. Usage: rotate24.py in.bmp out.bmp -90"""
import struct, sys

def main():
    if len(sys.argv) != 4:
        print("usage: rotate24.py in.bmp out.bmp <90|-90|180>"); return 2
    src, dst, ang = sys.argv[1], sys.argv[2], int(sys.argv[3])
    data = bytearray(open(src, "rb").read())
    if data[:2] != b"BM": print("not a BMP"); return 1
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp != 24 or w <= 0 or h <= 0: print("only positive 24-bit BMP"); return 1
    row = ((w * 3 + 3) // 4) * 4
    top = []
    for y in range(h):
        start = off + (h - 1 - y) * row
        line = data[start:start + w * 3]
        top.append(bytes(line))
    if ang == 90:
        nw, nh = h, w
        out = [[None] * nw for _ in range(nh)]
        for y in range(h):
            for x in range(w):
                dx, dy = h - 1 - y, x
                out[dy][dx] = top[y][x*3:x*3+3]
    elif ang == -90:
        nw, nh = h, w
        out = [[None] * nw for _ in range(nh)]
        for y in range(h):
            for x in range(w):
                dx, dy = y, w - 1 - x
                out[dy][dx] = top[y][x*3:x*3+3]
    elif ang == 180:
        nw, nh = w, h
        out = [[None] * nw for _ in range(nh)]
        for y in range(h):
            for x in range(w):
                out[h - 1 - y][w - 1 - x] = top[y][x*3:x*3+3]
    else:
        print("unsupported angle"); return 1
    nrow = ((nw * 3 + 3) // 4) * 4
    body = bytearray(nrow * nh)
    for y in range(nh):
        dstrow = nh - 1 - y
        base = dstrow * nrow
        for x in range(nw):
            body[base + x*3:base + x*3 + 3] = out[y][x]
    hdr = bytearray(data[:off])
    struct.pack_into("<I", hdr, 2, off + len(body))
    struct.pack_into("<i", hdr, 18, nw)
    struct.pack_into("<i", hdr, 22, nh)
    struct.pack_into("<I", hdr, 34, len(body))
    open(dst, "wb").write(hdr + body)
    print(f"bmp {nw}x{nh} {dst}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
