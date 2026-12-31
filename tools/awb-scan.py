#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""awb-scan.py — find AWB gain tables by CCT range in a Chromatix .bin.

Pattern observed in com.qti.tuned.qtech_imx890.bin: rows of 4 floats
[gain_R, gain_B, CCT_min, CCT_max] (G=1 implicit), grouped in blocks of
4 consecutive rows (16 bytes apart).

Usage: awb-scan.py tuned.bin output.json
"""
import json, sys
import numpy as np

def main():
    if len(sys.argv) < 3:
        print(__doc__); return 2
    d = open(sys.argv[1], 'rb').read()
    f = np.frombuffer(d[:len(d)//4*4], dtype='<f4')
    def valid(r):
        a, b, c1, c2 = r
        return (0.7 <= a <= 2.8) and (0.4 <= b <= 1.6) and (1000 <= c1 <= 16000) and (c1 < c2 <= 16000)
    rows = []
    for i in range(len(f) - 4):
        r = f[i:i+4]
        if valid(r):
            rows.append((i*4, [round(float(x), 4) for x in r]))
    # group rows 16 bytes apart
    grupos = []
    for off, r in rows:
        if grupos and off - grupos[-1][-1][0] == 16:
            grupos[-1].append((off, r))
        else:
            grupos.append([(off, r)])
    out = [{'offset': g[0][0], 'filas': [r for _, r in g]} for g in grupos if len(g) >= 2]
    json.dump(out, open(sys.argv[2], 'w'), indent=1)
    print(f'{len(out)} AWB tables -> {sys.argv[2]}')
    for t in out:
        print(hex(t['offset']), t['filas'])
    return 0

if __name__ == '__main__':
    sys.exit(main())
