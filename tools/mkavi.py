#!/usr/bin/env python3
"""mkavi.py — empaqueta varios JPEG en un AVI MJPEG (sin dependencias externas)."""
import struct, sys

def chunk(tag, data):
    return tag + struct.pack("<I", len(data)) + data + (b"\x00" if len(data) % 2 else b"")

def main():
    if len(sys.argv) < 4:
        print("uso: mkavi.py salida.avi fps a.jpg [b.jpg ...]"); return 2
    out, fps, jpgs = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    frames = [open(p, "rb").read() for p in jpgs]
    # dimensiones del primer JPEG
    d = frames[0]; i = 2
    while i < len(d):
        if d[i] != 0xFF: i += 1; continue
        m = d[i+1]; ln = struct.unpack(">H", d[i+2:i+4])[0]
        if m in (0xC0, 0xC1, 0xC2):
            h, w = struct.unpack(">HH", d[i+5:i+9]); break
        i += 2 + ln
    else:
        print("JPEG sin SOF"); return 1
    maxframe = max(len(f) for f in frames)
    avih = struct.pack("<IIIIIIIIII4I", 1000000 // fps, maxframe * fps, 0, 0x10,
                       len(frames), 0, 1, maxframe, w, h, 0, 0, 0, 0)
    strh = struct.pack("<4s4sIHHIIIIIIII4h", b"vids", b"MJPG", 0, 0, 0, 0, 1, fps,
                       0, len(frames), maxframe, 0xFFFFFFFF, 0, 0, 0, w, h)
    bi_compression = struct.unpack("<I", b"MJPG")[0]
    strf = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, bi_compression, w*h*3, 0, 0, 0, 0)
    strl = b"strl" + chunk(b"strh", strh) + chunk(b"strf", strf)
    hdrl = b"hdrl" + chunk(b"avih", avih) + b"LIST" + struct.pack("<I", len(strl)) + strl
    movi_data = b""; idx = b""; off = 4  # offset respecto al inicio de la lista movi (tras "movi")
    for f in frames:
        c = chunk(b"00dc", f)
        idx += b"00dc" + struct.pack("<III", 0x10, off, len(f))
        movi_data += c; off += len(c)
    idx1 = chunk(b"idx1", idx)
    movi = b"movi" + movi_data
    body = b"AVI " + b"LIST" + struct.pack("<I", len(hdrl)) + hdrl + b"LIST" + struct.pack("<I", len(movi)) + movi + idx1
    data = b"RIFF" + struct.pack("<I", len(body)) + body
    open(out, "wb").write(data)
    print(f"avi {out} {len(frames)} frames {w}x{h} @{fps}fps")

if __name__ == "__main__":
    sys.exit(main())
