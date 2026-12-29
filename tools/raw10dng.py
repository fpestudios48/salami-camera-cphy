#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""raw10dng.py — convierte un RAW10 MIPI (4096x3072) a DNG con metadatos del modulo.

Usa las ColorMatrix DNG del ODM (iluminante A y D65), el negro/pedestal medido y un
AsShotNeutral calculado del propio RAW. Pensado para editar la foto en darktable/
RawTherapee en vez de quedarnos con nuestro revelado.

Uso: raw10dng.py in.raw out.dng [ancho] [alto] [negro]
"""
import struct, sys
import numpy as np

CM1 = [0.9848, -0.3684, -0.1011, -0.2682, 1.1295, 0.1152, 0.0588, 0.0403, 0.5348]
CM2 = [1.9084, -1.3277, 0.1113, -0.2221, 1.1645, 0.2236, 0.1410, -0.0884, 0.8508]
ILLUM_A = 17      # Standard Light A
ILLUM_D65 = 21

def unpack_raw10(data, W, H):
    n = (W * H) // 4
    b = np.frombuffer(data[:n * 5], dtype=np.uint8).reshape(-1, 5).astype(np.uint16)
    px = np.empty((n, 4), dtype=np.uint16)
    px[:, 0] = (b[:, 0] << 2) | ((b[:, 4] >> 6) & 3)
    px[:, 1] = (b[:, 1] << 2) | ((b[:, 4] >> 4) & 3)
    px[:, 2] = (b[:, 2] << 2) | ((b[:, 4] >> 2) & 3)
    px[:, 3] = (b[:, 3] << 2) | (b[:, 4] & 3)
    return px.reshape(H, W)

def as_shot_neutral(img, black=0):
    # medias por canal Bayer RGGB (fila 0: R G, fila 1: G B) en zona central.
    # Restar el pedestal: si no, las ganancias se diluyen (senal 100/100/50 con
    # negro 64 da 164/164/114 -> 1,00/1,00/1,44 en vez de 1,00/1,00/2,00).
    h, w = img.shape
    c = img[h//4:3*h//4, w//4:3*w//4].astype(np.float64)
    c = np.clip(c - black, 0, None)
    r = c[0::2, 0::2].mean(); g = c[0::2, 1::2].mean()
    b = c[1::2, 1::2].mean()
    if g <= 1: g = 1.0
    # valores de camara del neutro (proporcionales a 1/ganancia), normalizados a G
    n = np.array([1.0 / max(r, 1e-6), 1.0 / g, 1.0 / max(b, 1e-6)])
    n = n / n[1]
    return n

class Tiff:
    def __init__(self):
        self.data = bytearray()
        self.entries = []
    def add(self, tag, typ, count, value):
        self.entries.append((tag, typ, count, value))
    def _pack(self, typ, value):
        if typ == 1:  # BYTE
            if isinstance(value, (bytes, bytearray)):
                return bytes(value)
            if isinstance(value, (list, tuple)):
                return bytes(value)
            return bytes([value])
        if typ == 2:  # ASCII
            return value.encode('ascii') + b'\0'
        if typ == 3:  # SHORT
            vals = value if isinstance(value, (list, tuple)) else [value]
            return b''.join(struct.pack('<H', v) for v in vals)
        if typ == 4:  # LONG
            vals = value if isinstance(value, (list, tuple)) else [value]
            return b''.join(struct.pack('<I', v) for v in vals)
        if typ == 5:  # RATIONAL
            vals = value if isinstance(value, (list, tuple)) else [value]
            return b''.join(struct.pack('<II', v[0], v[1]) for v in vals)
        if typ == 10:  # SRATIONAL
            vals = value if isinstance(value, (list, tuple)) else [value]
            return b''.join(struct.pack('<ii', v[0], v[1]) for v in vals)
        raise ValueError(typ)
    def build(self, extra_data):
        # extra_data va tras el IFD; devuelve bytes del fichero
        entries = sorted(self.entries)
        ifd_off = 8
        base = ifd_off + 2 + len(entries) * 12 + 4
        data_off = base
        table = bytearray()
        payload = bytearray()
        for tag, typ, count, value in entries:
            raw = self._pack(typ, value)
            if typ == 2:          # ASCII: el count es la longitud con NUL
                count = len(raw)
            elif typ == 1 and isinstance(value, (list, tuple)):
                count = len(value)
            if len(raw) <= 4:
                field = raw + b'\0' * (4 - len(raw))
            else:
                field = struct.pack('<I', data_off + len(payload))
                payload += raw
                if len(payload) % 2: payload += b'\0'
            table += struct.pack('<HHI', tag, typ, count) + field
        hdr = b'II*\x00' + struct.pack('<I', ifd_off)
        out = bytearray(hdr)
        out += struct.pack('<H', len(entries)) + table + struct.pack('<I', 0)
        out += payload
        out += extra_data
        return bytes(out)

def main():
    if len(sys.argv) < 3:
        print(__doc__); return 2
    inp, outp = sys.argv[1], sys.argv[2]
    W = int(sys.argv[3]) if len(sys.argv) > 3 else 4096
    H = int(sys.argv[4]) if len(sys.argv) > 4 else 3072
    black = int(sys.argv[5]) if len(sys.argv) > 5 else 64
    if W < 4 or H < 4 or W > 16384 or H > 16384 or (W * H) % 4 != 0:
        print('raw10dng: dimensiones invalidas', file=sys.stderr)
        return 2
    data = open(inp, 'rb').read()
    need = (W * H // 4) * 5
    if len(data) < need:
        print('raw10dng: RAW corto', file=sys.stderr)
        return 2
    img = unpack_raw10(data, W, H)
    white = 1023
    n = as_shot_neutral(img, black)
    print(f'AsShotNeutral {n.round(3)}')
    raw16 = img.astype('<u2').tobytes()
    meta = Tiff()
    meta.add(254, 4, 1, 0)                 # NewSubfileType
    meta.add(256, 4, 1, W)                 # ImageWidth
    meta.add(257, 4, 1, H)                 # ImageLength
    meta.add(258, 3, 1, 16)                # BitsPerSample
    meta.add(259, 3, 1, 1)                 # Compression = none
    meta.add(262, 3, 1, 32803)             # Photometric = CFA
    meta.add(271, 2, 0, 'OnePlus')         # Make
    meta.add(272, 2, 0, 'OnePlus 11 (IMX890)')
    meta.add(273, 4, 1, 0)                 # StripOffsets (se rellena luego)
    meta.add(274, 3, 1, 1)                 # Orientation
    meta.add(277, 3, 1, 1)                 # SamplesPerPixel
    meta.add(278, 4, 1, H)                 # RowsPerStrip
    meta.add(279, 4, 1, len(raw16))        # StripByteCounts
    meta.add(284, 3, 1, 1)                 # PlanarConfiguration
    meta.add(33421, 3, 2, [2, 2])          # CFARepeatPatternDim
    meta.add(33422, 1, 4, [0, 1, 1, 2])    # CFAPattern RGGB
    meta.add(50706, 1, 4, [1, 4, 0, 0])    # DNGVersion
    meta.add(50707, 1, 4, [1, 1, 0, 0])    # DNGBackwardVersion
    meta.add(50708, 2, 0, 'OnePlus 11 IMX890 salami')
    meta.add(50710, 1, 3, [0, 1, 2])       # CFAPlaneColor R,G,B
    meta.add(50711, 3, 1, 1)               # CFALayout rectangular
    meta.add(50714, 4, 1, black)           # BlackLevel
    meta.add(50717, 4, 1, white)           # WhiteLevel
    meta.add(50719, 4, 2, [0, 0])          # DefaultCropOrigin
    meta.add(50720, 4, 2, [W, H])          # DefaultCropSize
    meta.add(50721, 10, 9, [(round(v*10000), 10000) for v in CM1])   # ColorMatrix1
    meta.add(50722, 10, 9, [(round(v*10000), 10000) for v in CM2])   # ColorMatrix2
    meta.add(50728, 5, 3, [(round(float(v)*100000), 100000) for v in n])  # AsShotNeutral
    meta.add(50730, 10, 1, [(0, 1000)])    # BaselineExposure 0
    meta.add(50778, 3, 1, ILLUM_A)         # CalibrationIlluminant1
    meta.add(50779, 3, 1, ILLUM_D65)       # CalibrationIlluminant2
    meta.add(50829, 4, 4, [0, 0, H, W])    # ActiveArea
    # construir con StripOffsets apuntando tras el IFD/payload de tags
    # hacemos una primera pasada para calcular el tamano de metadatos
    tmp = meta.build(b'')
    strip_off = len(tmp)
    meta.entries = [e if e[0] != 273 else (273, 4, 1, strip_off) for e in meta.entries]
    out = meta.build(raw16)
    open(outp, 'wb').write(out)
    print(f'DNG {W}x{H} -> {outp} ({len(out)} bytes), strip@{strip_off}')
    return 0

if __name__ == '__main__':
    sys.exit(main())
