# Changelog

All notable changes to this project are documented here.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- `raw10color --csombra N` (with `-C`): shadow chroma smoothing on the
  (R-G, B-G) chroma planes, mask-weighted by green with bi-linear tile
  blending (`--csombra-umbral A,B`, default 20,120). On the 2026-12-27
  window raw the dark-frame chroma noise drops from hf (R-G,B-G) 1.79/0.91
  to 1.07/0.58 with tile 16 and threshold 10,60, while global L, R/G and
  B/G stay unchanged. Across 7 paired scenes the shadow (L<80) chroma HF
  drops 7..50 % (pasillo 1.94->1.80, papel 1.67->0.83). Off by default;
  `--csombra-umbral` defaults to 20,120 and needs `-C` to do anything.
- `raw10color --hdesat K`: highlight desaturation towards luma above channel
  maximum K (0..1, off by default). Clipped highlights under a warm AWB gain
  no longer come out pink (measured on the 2026-12-27 window photo: bright
  R/G 1.08 -> 1.00, B/G 0.98 -> 0.99).
- `raw10color -D 2` Malvar-He-Cutler demosaic, now the full-resolution default.

## [2.29.0] - 2026-12-25

### Changed

- Licence split: `tools/` and the documentation are now AGPL-3.0-or-later;
  kernel patches, `dtb/`, `sm8550-oneplus-salami.dts` and the DTS snapshots in
  `docs/evidence/` stay GPL-2.0-only (see `LICENSE`, `LICENSE-GPL-2.0`, `NOTICE`).
- All userland tool sources carry an explicit
  `SPDX-License-Identifier: AGPL-3.0-or-later` header.
- Git history restarted on 2026-12-25 with a fresh root commit; old revisions
  remain GPL-2.0-only.

## [2.28.0] - 2026-12-25

### Added

- `tools/raw10color.c`, `tools/camquality.c` and `tools/bmp-thumb.c`: colour
  pipeline (AWB, LSC, CCM, gamma, S-curve), RAW10 quality/capture statistics
  (`p99.9`/`p50`/`fp50`) and BMP thumbnails for the gallery, imported from the
  workshop with `SPDX-License-Identifier: GPL-2.0-only` headers.
- Makefile rules, install entries and `make check` smoke tests for the three
  tools (BMP output, camquality tokens, thumbnail size).
- `README.md`/`MANIFEST.md` document the full userland set the `salami-shell`
  scripts call, including the still-external `salami-vcm`, `salami-mic-prep`
  and `salamid`.

### Changed

- `SHA256SUMS` regenerated after the additions.

## [2.27.0] - 2026-12-25

### Changed

- Scope split with `salami-shell`: the capture userland (`salami-cam-preview`,
  `salami-camara-prep`, `salami-foco`, `salami-foto`, `salami-fotos-list`,
  `salami-snapshot`, `salami-video`, `salami-awb-calibrar`) lives in
  `salami-shell`. The eight copies in `tools/` were removed after comparison:
  five were identical to `salami-shell` and `salami-cam-preview`,
  `salami-snapshot` and `salami-video` were older than the shell versions.
  `tools/` keeps the C/Python tools and `capturar-hdr-raws`.
- Patch series renumbered contiguously to `0001`-`0006`; the public import had a
  gap at `0003` that never existed in history. `0003` now emits the SPDX header,
  and `0005`/`0006` drop Kconfig/Makefile entries for `imx581`, `imx709` and
  `s5k3p9`, whose drivers are not part of the series.
- `README.md`, `MANIFEST.md`, `patches/README.md` and the daily-kernel note now
  state the measured 2026-12-25 status (`cam-mobile` sees imx890/s5k3p9 and
  captures 2 frames at 4600x3456 on kernel #321; limits listed there).
- `tools/Makefile` builds and installs `eepromdump` and installs only
  `capturar-hdr-raws`; `tools/test-herramientas.sh` checks the package boundary
  and that every C source is covered by the Makefile.
- `SHA256SUMS` regenerated over all tracked files and removed from `.gitignore`.

### Removed

- Root copies of the driver sources (`camss-csid-gen3.c`, `camss-csid-gen3.h`,
  `camss-csiphy-3ph-1-0.c`, `camss-csiphy-v212-cphy.h`, `imx890.c`).
  `camss-csid-gen3.h` was unmodified upstream and the others duplicated the
  patch output; `patches/` is now the single source.

## [2.26.2] - 2026-12-17

### Changed

- Follow the unprivileged session user on the phone: the AWB profile lives at
  `/home/salami/.config/salami/awb.conf` (C tools and calibration script);
  capture scripts are synced with `salami-shell` and use the `salamid`
  helper for camera module loading and for stopping the stack.

## [2.26.1] - 2026-12-09

### Fixed

- `raw10jpg` reads `/root/.config/salami/awb.conf` (calibrated `kr`/`kg`/`kb`) and subtracts
  the sensor black pedestal (64) when a profile exists. The still path ignored the profile, so
  calibrating against a white wall did not change the saved photo. Without a profile the
  previous behaviour is unchanged. Measured on a white sheet: G/R 1.077 before, 0.991 with the
  profile applied.

### Added

## [2.26.0] - 2026-12-09

### Added

- `docs/imx890-power-rails.md`: measured note on the IMX890 power rails (I2C address 0x10,
  the six `cam_*` supplies, the C-PHY lock), with the device-tree and dmesg evidence under
  `docs/evidence/`.

### Fixed

- `sm8550-oneplus-salami.dts`: the IMX890 node moved from `sensor@1a` with
  `avdd/dvdd/dovdd` to `sensor@10` with the six `cam_*` supplies the driver requests; the
  three PM8010 LDOs used by the module are now declared, so no supply falls back to a dummy
  regulator.
- `patches/README.md`: the device-tree snippet description names `sensor@10`.

## [2.25.0] - 2026-12-05

### Added

- `raw10jpg`: optional rotation argument (`0|90|-90|180`, default `0`) applied to the
  binned RGB before JPEG encoding, so portrait video frames (or rotated stills) can be
  encoded directly. The Bayer demosaic is unaffected: the rotation happens after the
  2x2 binning, and the default output is byte-identical to the previous version.

## [0.2.0] - 2026-12-04

### Added

- `raw10pipe`: BLC, white balance, CCM, gamma, full-resolution demosaic, auto-exposure, DNG
  tone curve, sigma denoise and lens-shading-correction support (`lscgen`).
- HDR tooling: `hdrfuse` (Mertens exposure fusion), `hdrraw` (radiance-domain merge with
  automatic black level, confidence weights, log-domain levels, edge-preserving denoise,
  invalid-pixel repair, `--loglin`), `exposcan`/`expostab` exposure ladders and the
  `salami-foto hdr` mode.
- `capturar-hdr-raws`: saves the AF and exposure RAW ladder plus a reference fusion, so the
  merge can be tuned on the host without recapturing.
- `salami-foto`: single capture entry point with `foto` and `hdr` modes (the old `salami-foto3`
  and `salami-hdr` remain as wrappers), a camera lock and an AF fallback.
- Contrast autofocus: `afscan` (normalised centre-ROI metric), `afavg` (frame-averaged metric
  with stability and peak-prominence checks, parabolic refinement and last-position fallback)
  and the `salami-foco` helper; measured AF curve.
- `eepromdump`: 16-bit address EEPROM reader used to dump the IMX890 module OTP (16 KB, 0 errors).
- `cfatest`: four Bayer patterns plus white-balance test.
- Persistent 1024x768 preview; shared RAW10 helpers and a tools Makefile.
- Daily-kernel recipe with the merged DTB plus camera overlay.

### Changed

- Licensing: canonical GPL-2.0 text and SPDX headers in the C sources, headers, DTS and patch.
- Binaries are no longer tracked: the tools are built with `make` and ignored by `tools/.gitignore`.
- The capture scripts use `SALAMI_TOOLS_DIR` (default `/usr/local/bin`) and `$HOME` for RAW data.
- Capture evidence updated with focused HDR and autofocus results.

### Fixed

- HDR pedestal: the IMX890 delivers a 10-bit pedestal around 64 and the merge subtracted 4, so
  the output was flat grey; the black level is now detected per RAW (`--black auto`).
- HDR speckles: invalid pixels are filled from valid neighbours or use the fallback value.
- Lens movement during the AF sweep: the VCM is taken out of standby after STREAMON
  (register `0x02 = 0x00`), which makes the focus curve usable.
- `afavg`/`exposcan` queued buffers back to the driver before reading them, so DMA could
  overwrite a frame during processing; the first frames after STREAMON are discarded now.
- `make install` installed a non-existent `rotate24`; the Python helper is installed as `rotate24`.

## [0.1.0] - 2026-12-03

### Added

- Initial public release: CAMSS C-PHY / CSID gen3 / IMX890 patch series against v7.3-rc5,
  the camera DTS snippet, driver sources and capture evidence.

[0.2.0]: https://github.com/fpestudios48/salami-camera-cphy/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/fpestudios48/salami-camera-cphy/releases/tag/v0.1.0
