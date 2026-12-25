#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""eeprom-otp.py — lee el volcado OTP del IMX890 (16 KB) y extrae sus tablas.

Estructura observada (2026-12-04): metadatos ASCII (oppo, 3.0.0, fecha, serial,
version 2.0 + numeros), 5 rejillas LSC de 17x13 en 8.8 (442 u16, duplicadas) y
5 rejillas de color shading 4x4 (48 u16, 3 canales). Las tablas pequenas van
intercaladas entre las grandes, asi que NO se emparejan por indice: se exportan
como listas independientes.

Uso: eeprom-otp.py eeprom.bin out.json [out-lsc.txt]
"""
import json, sys
import numpy as np

def main():
    if len(sys.argv) < 3:
        print(__doc__); return 2
    d = open(sys.argv[1], 'rb').read()
    u = np.frombuffer(d[:len(d)//2*2], dtype='<u2')
    runs = []
    i = 0
    while i < len(u):
        if 0x80 <= u[i] <= 0x500:
            j = i
            while j < len(u) and 0x80 <= u[j] <= 0x500:
                j += 1
            if j - i >= 40:
                runs.append((i, j))
            i = j
        else:
            i += 1
    lsc_tablas = []
    cs_tablas = []
    for a, b in runs:
        if b - a == 442:
            g = (u[a:a+221].astype(np.float64) / 256.0).reshape(17, 13)
            lsc_tablas.append({
                'offset_bytes': int(a*2),
                'grid': [[round(float(x), 4) for x in row] for row in g],
                'min': round(float(g.min()), 4),
                'max': round(float(g.max()), 4),
            })
        elif b - a == 48:
            t = u[a:b].astype(np.float64) / 256.0
            cs_tablas.append({
                'offset_bytes': int(a*2),
                'grid': [[[round(float(t[y*12 + x*3 + c]), 4) for c in range(3)]
                          for x in range(4)] for y in range(4)],
            })
    # metadatos ASCII
    import re
    meta = {}
    for m in re.finditer(rb'[ -~]{4,}', d):
        s = m.group().decode('ascii', 'ignore')
        if s in ('oppo',) or re.fullmatch(r'[0-9]\.[0-9]\.[0-9]', s) or re.fullmatch(r'[0-9]{13}', s) \
           or s.startswith('F949'):
            meta.setdefault(m.start(), s)
    out = {
        'fuente': sys.argv[1],
        'bytes': len(d),
        'lsc_tablas': lsc_tablas,
        'color_shading_tablas': cs_tablas,
        'metadatos': {hex(k): v for k, v in meta.items()},
    }
    with open(sys.argv[2], 'w') as f:
        json.dump(out, f, indent=1)
    print('LSC:', len(lsc_tablas), 'color shading:', len(cs_tablas), 'meta:', meta)
    if len(sys.argv) > 3 and lsc_tablas:
        g = np.array(lsc_tablas[0]['grid'])
        with open(sys.argv[3], 'w') as f:
            f.write(f'{g.shape[1]} {g.shape[0]}\n')
            for y in range(g.shape[0]):
                for x in range(g.shape[1]):
                    f.write(f'{g[y,x]:.4f} {g[y,x]:.4f} {g[y,x]:.4f}\n')
        print('LSC ->', sys.argv[3])
    return 0

if __name__ == '__main__':
    sys.exit(main())
