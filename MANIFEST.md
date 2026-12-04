# Package manifest

- `README.md`, `LICENSE` (GPL-2.0-only for kernel files)
- `patches/` - six patches against Linux v7.3-rc5 (CAMSS CSIPHY 3ph C-PHY, CSID gen3,
  C-PHY v2.1.2 tables, IMX890 driver, Kconfig/Makefile); dry-run clean.
- `dtb/camera-nodes-snippet.dts` - device-specific DT reference (OnePlus 11 salami)
- `docs/` - example frame, capture logs, limits and the daily-kernel recipe
- `tools/` - userspace sources and scripts; binaries are built with `make` and not versioned
- raw driver files are kept at the package root for reference; apply `patches/` for a clean tree.

Known limitation: merging the camera configuration into the daily image still hangs one boot;
the validated runtime pair is `boot-cphy.img` plus the module set.
