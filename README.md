# SALAMI camera C-PHY for mainline Qualcomm CAMSS

Experimental camera support for the OnePlus 11 (salami, SM8550): Sony IMX890 on a 3-phase
C-PHY link plus the Samsung S5K3P9 front sensor, on Linux v7.3-rc5.

## Status

- RAW10 4096x3072 photo, 2048x1536 MJPEG video and front camera validated.
- Contrast autofocus: afscan/afavg sweeps, unstable scenes retried; the VCM leaves standby after STREAMON.
- HDR: three exposures per stream merged by hdrraw (auto black level, confidence weights, log-domain levels, edge-preserving denoise) or hdrfuse.
- Persistent preview and full-RAW snapshots from the running V4L2 stream.
- One capture entry point: `salami-foto [foto|hdr]`; `capturar-hdr-raws` keeps the RAW ladder.
- Daily kernel recipe: exact #106 DTB + camera overlay; battery, audio and ADSP stay enabled.
- IMX890 power rails: the node needs I2C 0x10 and all six `cam_*` supplies; with fewer, rails stay dummy and the C-PHY link never locks ([docs/imx890-power-rails.md](docs/imx890-power-rails.md)).
- Known limits: colour/white balance uncalibrated; binned mode only (no 8192x6144); validated on the boot_b #106 kernel/module pair.

## Contents

- `patches/`: six patches against v7.3-rc5 (CAMSS C-PHY, CSID gen3, C-PHY tables, IMX890,
  Kconfig/Makefile); apply in numeric order, see patches/README.md.
- `dtb/`: device-tree snippet for the camera nodes.
- `tools/`: preview, photo/video, RAW converters (raw10pipe), HDR and autofocus tools, tests.
- `docs/`: capture evidence, limits, the daily-kernel notes and the IMX890 power-rail note with its evidence (2026-12-08).

## Build

Apply patches/ to v7.3-rc5, enable CONFIG_VIDEO_QCOM_CAMSS=m, CONFIG_VIDEO_IMX890=m,
CONFIG_VIDEO_S5K3P9=m, CONFIG_V4L2_CCI=m and videobuf2; then follow docs/DAILY-KERNEL-2026-12-03.md.
Userspace: `cd tools && make && sudo make install` (libjpeg; binaries are not versioned). GPL-2.0-only; only `boot_b` is touched; see `LICENSE`.

Optional Python helpers: `numpy` for `awb-scan.py`, `ccm-scan.py`, `eeprom-otp.py`, `raw10dng.py`
and `eval-camara.py`; Pillow for `eval-camara.py`. `make check` needs a C compiler. The
`camera-session.sh` and `test-cam-known.sh` harnesses are internal host flashers and need the
private development tree next to this repository.
