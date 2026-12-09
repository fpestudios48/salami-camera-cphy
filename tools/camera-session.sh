#!/bin/bash
# camera-session.sh: camera session harness (INTERNAL).
#
# Host-side flasher from the private development tree: it expects
# proyecto-salami/ and _artifacts/ next to this repository plus the taller
# salami-safe-test.sh. It is not a standalone tool for third parties.
# Set SALAMI_SSH_HOST (phone address) and optionally SALAMI_SSH_KEY.
# Uso: camera-session.sh [--seconds N]   (por defecto espera ENTER)
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BIN=$ROOT/proyecto-salami/bin
IMG=$ROOT/_artifacts/salami-images-2026-11-30
ART=$ROOT/_artifacts/salami-build/camtest-cphy
UI=$ROOT/proyecto-salami/interfaz/prototipo-2026-12-02
SSH="ssh -i ${SALAMI_SSH_KEY:-$HOME/.ssh/id_ed25519} -p ${SALAMI_SSH_PORT:-2222} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=8 -o BatchMode=yes root@${SALAMI_SSH_HOST:?define SALAMI_SSH_HOST with the phone address}"
SEGUNDOS=""
while [ $# -gt 0 ]; do case "$1" in --seconds) SEGUNDOS=$2; shift 2;; *) echo "uso: $0 [--seconds N]"; exit 2;; esac; done
RESTAURADO=0
cleanup() {
  if [ "$RESTAURADO" = 0 ]; then
    echo "== restaurando #106";
    "$BIN/salami-safe-test.sh" "$IMG/boot-flash1.img" 180 | tail -2
    systemctl --user start salami-guard.service 2>/dev/null
  fi
}
trap cleanup EXIT INT TERM

echo "== $(date -Is) sesion de camara"
systemctl --user stop salami-guard.service
SALIDA=$($BIN/salami-safe-test.sh "$ART/boot-cphy.img" 200 2>&1); RC=$?
printf "%s\n" "$SALIDA" | tail -2
[ $RC -eq 0 ] || { echo "no arranco la candidata"; exit 1; }

$SSH "mkdir -p /lib/modules/\$(uname -r)/extra/cphy" 2>/dev/null
for f in videobuf2-common videobuf2-memops videobuf2-dma-sg videobuf2-v4l2 v4l2-cci s5k3p9 imx890 qcom-camss; do cat "$ART/$f.ko" | $SSH "cat > /lib/modules/\$(uname -r)/extra/cphy/$f.ko"; done
cat "$UI/scripts/salami-foto" | $SSH "cat > /usr/local/bin/salami-foto; chmod 755 /usr/local/bin/salami-foto"

echo "== abriendo UI de camara"
$SSH 'export XDG_RUNTIME_DIR=/run/user/0 WAYLAND_DISPLAY=wayland-1 SWAYSOCK=$(ls /run/user/0/sway-ipc.* | head -1); killall salami-ui 2>/dev/null; sleep 1; setsid /usr/local/bin/salami-ui camara >/tmp/ui-camara-sesion.log 2>&1 </dev/null &'
echo "Camara lista. Toma fotos con el obturador de la pantalla."
if [ -n "$SEGUNDOS" ]; then
    sleep "$SEGUNDOS"
else
    printf "Pulsa ENTER para volver a #106... "; read -r _ || true
fi
echo "== capturando una ultima foto de referencia"
$SSH "/usr/local/bin/salami-foto >/dev/null 2>&1 || true; ls -la \$HOME/Pictures/ultima.bmp 2>/dev/null || true" 2>&1 | tail -2
"$BIN/salami-safe-test.sh" "$IMG/boot-flash1.img" 180 | tail -2
RESTAURADO=1
systemctl --user start salami-guard.service; sleep 2; systemctl --user is-active salami-guard.service
echo "== fin $(date -Is)"
