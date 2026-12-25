#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""ccm-scan.py — busca matrices CCM 3x3 (filas que suman 1) en un .bin Chromatix.

Uso: ccm-scan.py tuned.bin salida.json
"""
import json, sys
import numpy as np

def main():
    if len(sys.argv) < 3:
        print(__doc__); return 2
    d = open(sys.argv[1], 'rb').read()
    f = np.frombuffer(d[:len(d)//4*4], dtype='<f4')
    mats = []
    for i in range(len(f) - 9):
        v = f[i:i+9]
        if not np.all(np.isfinite(v)) or np.any(np.abs(v) > 3.5):
            continue
        M = v.reshape(3, 3)
        if np.all(np.abs(M.sum(1) - 1) < 0.12) and np.all(np.diag(M) > 0.4) and np.sum(M < 0) >= 2:
            if not mats or i*4 - mats[-1]['offset'] >= 16:
                mats.append({'offset': i*4,
                             'm': [[round(float(x), 5) for x in row] for row in M]})
    json.dump(mats, open(sys.argv[2], 'w'), indent=1)
    print(f'matrices CCM: {len(mats)} -> {sys.argv[2]}')
    for k, e in enumerate(mats):
        print(k, hex(e['offset']), e['m'])
    return 0

if __name__ == '__main__':
    sys.exit(main())
