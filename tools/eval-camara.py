#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""eval-camara.py — development benchmark on saved RAW10 files.

Runs several variants (raw10bmp and raw10pipe) on the same RAW files and
produces comparable metrics: luminance, clipping, corner/centre ratio
(vignetting) and neutrality of the bright areas (R/G and B/G, ideal 1.0).

Usage: eval-camara.py output.csv raw1.raw [raw2.raw ...]
"""
import atexit, csv, os, shutil, subprocess, sys, tempfile
import numpy as np
from PIL import Image

BMP = os.environ.get('RAW10BMP', '/tmp/raw10bmp')
PIPE = os.environ.get('RAW10PIPE', '/tmp/raw10pipe')
LSC = os.environ.get('LSC', 'lsc-13x17.txt')
# Each variant leaves a 4096x3072 BMP (37.7 MB); in /tmp (tmpfs) five variants
# per RAW filled ~188 MB per image. A temporary directory is used and removed
# on exit.
WORK = tempfile.mkdtemp(prefix='eval-camara-')
atexit.register(shutil.rmtree, WORK, True)

VARIANTS = [
    ('bmp',        [BMP, '{raw}', '{out}', '4096', '3072', '2']),
    ('pipe',       [PIPE, '{raw}', '{out}', '4096', '3072', '--black', '64', '--awb', '--ae', '--denoise', '10']),
    ('pipe+lsc',   [PIPE, '{raw}', '{out}', '4096', '3072', '--black', '64', '--lsc', LSC, '--awb', '--ae', '--denoise', '10']),
    ('pipe+wp',    [PIPE, '{raw}', '{out}', '4096', '3072', '--black', '64', '--ae', '--denoise', '10', '--wb-white']),
    ('pipe+lsc+wp',[PIPE, '{raw}', '{out}', '4096', '3072', '--black', '64', '--lsc', LSC, '--ae', '--denoise', '10', '--wb-white']),
]

def metricas(path):
    im = Image.open(path).convert('RGB')
    a = np.asarray(im, dtype=np.float32)
    h, w, _ = a.shape
    lum = a.mean(2)
    centro = a[h//2-100:h//2+100, w//2-100:w//2+100].mean()
    esquina = a[:150, :150].mean()
    # bright, low-saturation areas: white/neutral candidates
    mx = a.max(2); mn = a.min(2)
    neutro = (mx > 200) & ((mx - mn) < 0.15 * mx)
    if neutro.sum() < 50:
        neutro = lum >= np.percentile(lum, 99)
    ref = a[neutro].mean(0)
    return {
        'L': round(float(lum.mean()), 1),
        'clip%': round(float((a.max(2) >= 250).mean() * 100), 2),
        'centro': round(float(centro), 1),
        'esquina': round(float(esquina), 1),
        'esq/centro': round(float(esquina / max(centro, 1)), 3),
        'R/G': round(float(ref[0] / max(ref[1], 1)), 3),
        'B/G': round(float(ref[2] / max(ref[1], 1)), 3),
    }

def main():
    if len(sys.argv) < 3:
        print(__doc__); return 2
    out_csv = sys.argv[1]; raws = sys.argv[2:]
    filas = []
    for raw in raws:
        nombre = os.path.basename(raw)
        for var, cmd in VARIANTS:
            out = os.path.join(WORK, f'eval-{nombre}-{var.replace("+","_")}.bmp')
            args = [a.format(raw=raw, out=out) for a in cmd]
            r = subprocess.run(args, capture_output=True)
            if r.returncode != 0 or not os.path.exists(out):
                print('failed', nombre, var, r.stderr.decode()[:120])
                continue
            m = metricas(out)
            m.update({'raw': nombre, 'variante': var})
            filas.append(m)
            print(nombre, var, m)
    campos = ['raw', 'variante', 'L', 'clip%', 'centro', 'esquina', 'esq/centro', 'R/G', 'B/G']
    with open(out_csv, 'w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=campos); w.writeheader()
        for m in filas: w.writerow({k: m.get(k, '') for k in campos})
    print('CSV:', out_csv)
    return 0

if __name__ == '__main__':
    sys.exit(main())
