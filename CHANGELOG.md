# Changelog

All notable changes to this project are documented here.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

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
