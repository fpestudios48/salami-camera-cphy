#!/usr/bin/env python3
"""eeprom-otp.py — lee el volcado OTP del IMX890 (16 KB) y extrae las rejillas LSC.

Estructura observada: 5 registros de calibracion; cada uno tiene una tabla de
442 u16 (rejilla 17x13 en 8.8, duplicada) seguida de una tabla de 48 u16.
La rejilla se convierte a flotante (valor/256, 1.0 en el centro) y se exporta
tambien al formato de raw10pipe (cols rows + trios R,G,B).

Uso: eeprom-otp.py eeprom.bin out.json [out-lsc.txt]
"""
import json, struct, sys
import numpy as np

def main():
    if len(sys.argv) < 3:
        print(__doc__); return 2
    d = open(sys.argv[1], 'rb').read()
    u = np.frombuffer(d[:len(d)//2*2], dtype='<u2')
    # localizar secuencias de valores 0x80..0x500 de longitud >=100
    runs = []
    i = 0
    while i < len(u):
        if 0x80 <= u[i] <= 0x500:
            j = i
            while j < len(u) and 0x80 <= u[j] <= 0x500:
                j += 1
            if j - i >= 100:
                runs.append((i, j))
            i = j
        else:
            i += 1
    big = [r for r in runs if r[1]-r[0] == 442]
    small = [r for r in runs if r[1]-r[0] == 48]
    registros = []
    for k, (a, b) in enumerate(big):
        v = u[a:a+221].astype(np.float64) / 256.0
        grid = v.reshape(17, 13)
        # tabla pequeña siguiente, si existe
        sig = small[k] if k < len(small) else None
        reg = {
            'indice': k,
            'offset_bytes': int(a*2),
            'lsc': [[round(float(x), 4) for x in row] for row in grid],
            'lsc_min': round(float(grid.min()), 4),
            'lsc_max': round(float(grid.max()), 4),
        }
        if sig:
            t = u[sig[0]:sig[1]].astype(np.float64) / 256.0
            reg['color_shading_4x4'] = [[[round(float(t[y*4*3 + x*3 + c]), 4)
                                          for c in range(3)] for x in range(4)]
                                        for y in range(4)]
            reg['tabla48_offset'] = int(sig[0]*2)
        registros.append(reg)
    out = {
        'fuente': sys.argv[1],
        'bytes': len(d),
        'registros': registros,
    }
    with open(sys.argv[2], 'w') as f:
        json.dump(out, f, indent=1)
    print('registros LSC:', len(registros))
    if len(sys.argv) > 3 and registros:
        g = np.array(registros[0]['lsc'])
        with open(sys.argv[3], 'w') as f:
            f.write(f'{g.shape[1]} {g.shape[0]}\n')
            for y in range(g.shape[0]):
                for x in range(g.shape[1]):
                    f.write(f'{g[y,x]:.4f} {g[y,x]:.4f} {g[y,x]:.4f}\n')
        print('LSC ->', sys.argv[3])
    return 0

if __name__ == '__main__':
    sys.exit(main())
