# SALAMI camera C-PHY for mainline Qualcomm CAMSS

Camera support for the OnePlus 11 (salami, SM8550) on Linux v7.3-rc5: a 3-phase
C-PHY path for CAMSS CSIPHY/CSID and the Sony IMX890 driver, as six patches plus the
DT snippet and host RAW10/AF/HDR tools. Capture userland lives in `salami-shell`.

## State (2026-12-25)

- `patches/0001`-`0006` apply with `patch -p1` to pristine v7.3-rc5; no gap.
- One phone, one IMX890 module. Kernel #321: `cam-mobile --list` sees imx890 and
  s5k3p9; libcamera capture rc=0, 2 frames at 4600x3456, no hang. RAW10 frames
  were measured at 4096x3072 under #259 (`docs/imx890-power-rails.md`).
- The capture scripts (`salami-*`) live in `salami-shell`; they call the C tools in
  `tools/` (`raw10color`, `camquality`, `bmp-thumb`, `raw10pipe`, `raw10jpg`, ...).
- Limits: colour uncalibrated; binned only (no 8192x6144); no flash/aux; imx890
  needs a reboot after a failed stream; S5K3P9 front driver not in the series (raw
  attempt 2026-12-16: no frames); boot/module pair and daily-image merge not archived.

## Contents

- `patches/`: six patches; order and notes in `patches/README.md`.
- `dtb/camera-nodes-snippet.dts`, `sm8550-oneplus-salami.dts`: DT reference.
- `tools/`: `raw10*.c`, `raw10color`, `camquality`, `bmp-thumb`, `camlib.c`/`camlib.h` (common helpers),
  AF/HDR/DNG helpers, `build.sh`, `rotate24.py`, `mkavi.py`, `capturar-hdr-raws`, `test-herramientas.sh`; `salami-*` scripts in `salami-shell`.
- `docs/`: evidence, IMX890 power-rail note, historical daily-kernel recipe.
- `SHA256SUMS`: hashes of all tracked files; `sha256sum -c SHA256SUMS`.

Build: `tools/build.sh` is the canonical entry (it runs `make`; `check`/`test` run the tests,
`install` installs binaries plus `rotate24`, `mkavi.py` and `capturar-hdr-raws`, `clean` removes
generated files; needs C compiler, Linux headers, libjpeg, python3, numpy/Pillow optional). Mixed licence: userland `tools/` and docs AGPL-3.0-or-later; kernel patches and DTS GPL-2.0-only (see NOTICE). Only `boot_b` is touched.
