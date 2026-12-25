#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""chromatix30.py — parser del arbol QTI Chromatix V3.0.1 (AF/AEC del ODM).

Formato observado en libafCustomParamMain.bin / libaecCustomParam_Cam0.bin:
- cabecera "QTI Chromatix Header" + "Parameter Parser V3.0.1"
- tabla de nodos de 56 bytes: 16 de cabecera (tag=0xffffffff, offset, size, id)
  + nombre ASCII de 40 bytes
- tras la tabla viene la seccion de datos; los campos offset/size apuntan a
  ella (la interpretacion exacta del payload aun se esta verificando)

Uso: chromatix30.py entrada.bin salida.json [base_datos]
"""
import json, struct, sys

def printable(b):
    return len(b) >= 2 and all(32 <= c < 127 for c in b)

def main():
    if len(sys.argv) < 3:
        print(__doc__); return 2
    d = open(sys.argv[1], 'rb').read(); n = len(d)
    start = None
    for i in range(0, n - 4, 4):
        if struct.unpack_from('<I', d, i)[0] == 0xffffffff:
            nm = d[i+16:i+56].split(b'\x00', 1)[0]
            if printable(nm): start = i; break
    if start is None:
        print('sin tabla de nodos'); return 1
    recs = []
    off = start
    while off + 56 <= n:
        tag, a, b, c = struct.unpack_from('<4I', d, off)
        nm = d[off+16:off+56].split(b'\x00', 1)[0]
        if tag != 0xffffffff or not printable(nm): break
        recs.append({'rec': off, 'off': a, 'size': b, 'id': c,
                     'name': nm.decode('ascii', 'ignore')})
        off += 56
    table_end = off
    # seccion de datos: registros raiz de 56 B con tag (no 0xffffffff) + nombre
    roots = []
    off = table_end
    while off + 56 <= n:
        tag, f1, f2, f3 = struct.unpack_from('<4I', d, off)
        nm = d[off+16:off+48].split(b'\x00', 1)[0]
        if not printable(nm):
            break
        e1, e2 = struct.unpack_from('<2I', d, off+48)
        roots.append({'rec': off, 'tag': tag, 'f1': f1, 'f2': f2, 'f3': f3,
                      'name': nm.decode('ascii', 'ignore'), 'e1': e1, 'e2': e2})
        off += 56
    # seccion de datos real: tras los registros raiz; offset/size de los nodos
    # apuntan aqui (los valores suelen ser floats little-endian)
    data0 = off
    for r in recs:
        a, b = r['off'], r['size']
        if a + b <= n - data0:
            p = d[data0 + a:data0 + a + b]
            if b % 4 == 0 and b > 0:
                r['payload_floats'] = [round(x, 6) for x in struct.unpack('<%df' % (b // 4), p)]
            else:
                r['payload_hex'] = p.hex()
    out = {'fuente': sys.argv[1], 'bytes': n, 'inicio_tabla': start,
           'fin_tabla': table_end, 'inicio_datos': data0,
           'nodos': recs, 'raices': roots}
    with open(sys.argv[2], 'w') as f:
        json.dump(out, f, indent=1)
    print(f'nodos {len(recs)} tabla {hex(start)}..{hex(table_end)} datos {n-table_end} B')
    return 0

if __name__ == '__main__':
    sys.exit(main())
