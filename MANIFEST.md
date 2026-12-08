# Package manifest

- `README.md`, `LICENSE` (GPL-2.0-only for the repository)
- `patches/` - six patches against Linux v7.3-rc5 (CAMSS CSIPHY 3ph C-PHY, CSID gen3,
  C-PHY v2.1.2 tables, IMX890 driver, Kconfig/Makefile); dry-run clean.
- `dtb/camera-nodes-snippet.dts` - device-specific DT reference (OnePlus 11 salami)
- `sm8550-oneplus-salami.dts` - snapshot of the port DTS with the camera nodes: IMX890 at
  I2C 0x10 and the six `cam_*` supplies.
- `docs/imx890-power-rails.md` - 2026-12-08 note: dummy regulators, missing supplies and the
  C-PHY lock; evidence under `docs/evidence/`.
- `docs/` - example frame, capture logs, limits, the daily-kernel recipe and the power-rail note
- `tools/` - userspace sources and scripts; binaries are built with `make` and not versioned
- raw driver files are kept at the repository root for reference; apply `patches/` for a clean tree.

Known limitation: merging the camera configuration into the daily image still hangs one boot;
the validated runtime pair is `boot-cphy.img` plus the module set.
