#!/bin/bash
# test-cam-known.sh: prueba de captura con el par ya validado boot-cphy.img + sus modulos.
# Flashea boot-b, captura una foto con salami-foto, la trae al host y restaura #106 al final.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BIN=$ROOT/proyecto-salami/bin
IMG=$ROOT/_artifacts/salami-images-2026-11-30
ART=$ROOT/_artifacts/salami-build/camtest-cphy
UI=$ROOT/proyecto-salami/interfaz/prototipo-2026-12-02
SSH="ssh -i /home/user/.ssh/id_ed25519 -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=8 -o BatchMode=yes root@PHONE_IP"
BMP=/tmp/salami-foto-known.bmp
PNG=/tmp/salami-foto-known.png
echo "== $(date -Is) prueba camara conocida"
RESTAURADO=0
trap '[ "$RESTAURADO" = 0 ] && { systemctl --user start salami-guard.service 2>/dev/null; } ' EXIT
[ -f "$ART/boot-cphy.img" ] || { echo "falta $ART/boot-cphy.img"; exit 1; }
systemctl --user stop salami-guard.service
echo "== flasheando boot-cphy"
SALIDA=$($BIN/salami-safe-test.sh "$ART/boot-cphy.img" 200 2>&1); RC=$?
printf "%s
" "$SALIDA" | tail -3
if [ $RC -ne 0 ]; then echo "fallo safe-test; no se captura"; systemctl --user start salami-guard.service; exit 1; fi
echo "== instalar salami-foto y raw10bmp si faltan"
cat "$UI/scripts/salami-foto" | $SSH "cat > /usr/local/bin/salami-foto; chmod 755 /usr/local/bin/salami-foto"
cat "$BIN/raw10bmp.c" | $SSH "cat > /tmp/raw10bmp.c; gcc -O2 -o /usr/local/bin/raw10bmp /tmp/raw10bmp.c -lm"
echo "== modulos conocidos"
$SSH "mkdir -p /lib/modules/\$(uname -r)/extra/cphy" 2>/dev/null
for f in videobuf2-common videobuf2-memops videobuf2-dma-sg videobuf2-v4l2 v4l2-cci qcom-camss imx890 s5k3p9; do cat "$ART/$f.ko" | $SSH "cat > /lib/modules/\$(uname -r)/extra/cphy/$f.ko"; done
echo "== captura"
$SSH "/usr/local/bin/salami-foto; ls -la /home/Pictures/ultima.bmp; cat /tmp/salami-foto.log | tail -3" 2>&1 | tail -6
$SSH "cat /home/Pictures/ultima.bmp" > "$BMP" 2>/dev/null; ls -la "$BMP"
if [ -s "$BMP" ]; then python3 - "$BMP" "$PNG" <<'PY'
import sys
from PIL import Image
im=Image.open(sys.argv[1]); im.thumbnail((1200,900)); im.save(sys.argv[2]); print("png", im.size)
PY
fi
echo "== restaurar #106"
"$BIN/salami-safe-test.sh" "$IMG/boot-flash1.img" 180 | tail -2
RESTAURADO=1
systemctl --user start salami-guard.service; sleep 2
systemctl --user is-active salami-guard.service
echo "== fin $(date -Is)"
