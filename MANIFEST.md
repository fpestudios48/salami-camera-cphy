# Package manifest

- `README.md`, `LICENSE` (AGPL-3.0-or-later for userland tools and docs), `LICENSE-GPL-2.0` (kernel patches and DTS), `NOTICE` (licence map)
- `patches/` - six GPL-2.0-only patches against Linux v7.3-rc5, renumbered 0001-0006 on
  2026-12-25 (no 0003 existed in the public history; see `patches/README.md`).
  They cover CAMSS CSIPHY 3ph C-PHY, CSID gen3, C-PHY v2.1.2 tables, the IMX890
  driver and its Kconfig/Makefile entries. Apply in order; `patch -p1` is clean
  on pristine v7.3-rc5. Driver sources are not duplicated at the root.
- `dtb/camera-nodes-snippet.dts` - device-specific DT reference (OnePlus 11 salami)
- `sm8550-oneplus-salami.dts` - snapshot of the port DTS with the camera nodes:
  IMX890 at I2C 0x10 and the six `cam_*` supplies.
- `docs/imx890-power-rails.md` - 2026-12-08 note: dummy regulators, missing
  supplies and the C-PHY lock; evidence under `docs/evidence/`.
- `docs/DAILY-KERNEL-2026-12-03.md` - historical daily-kernel recipe; the
  artifacts and `config-build.txt` it names are not part of this repository.
- `tools/` - AGPL-3.0-or-later C/Python sources and bench scripts. Common C helpers
  live in `camlib.c`/`camlib.h` (24-bit BMP I/O, AWB profile, tone curve, percentiles,
  clamps); `build.sh` is the canonical build entry (`all|check|test|install|clean` over
  `make`). The camera userland the `salami-shell` scripts call is here: `raw10*.c`
  (`raw10bmp`, `raw10jpg`, `raw10pipe`, `raw10preview`, `raw10avg`, `raw10dng`),
  `raw10color` (AWB, LSC, CCM, gamma, S-curve), `camquality` (p99.9/p50/fp50 stats and
  capture), `bmp-thumb` (gallery thumbnails), AF (`afavg`, `afscan`), HDR (`hdrraw`,
  `hdrfuse`, `exposcan`, `expostab`), `lscgen`, `cfatest`, `eepromdump`, `rotate24.py`,
  `mkavi.py`, `capturar-hdr-raws` and the optional Python helpers (`awb-scan.py`,
  `ccm-scan.py`, `chromatix30.py`, `eeprom-otp.py`, `eval-camara.py`, `raw10dng.py`).
  `tools/build.sh install` (or `make install`) installs the C binaries, `rotate24`,
  `mkavi.py` and `capturar-hdr-raws` under `PREFIX/bin`; binaries are not versioned.
  The `salami-*` capture scripts live in `salami-shell`.
- `SHA256SUMS` - hashes of every tracked file except itself; verify from the
  repository root with `sha256sum -c SHA256SUMS`.

Known limits (2026-12-25): one phone and one IMX890 module measured; colour
uncalibrated; binned mode only; the S5K3P9 front driver is not in the series; the
IMX890 needs a reboot after a failed stream; the validated boot/module pair and
the daily-image merge are not archived in this repository. Still outside this repo:
`salami-vcm` and `salami-mic-prep` (used by the snapshot/video scripts; sources in
the local workshop), plus the root helper `salamid`/`salami-ctl`.
