# Camera patch series (against Linux v7.3-rc5)

Apply in order from a clean mainline tree:

```sh
for p in 0001-*.patch 0002-*.patch 0004-*.patch 0005-*.patch 0006-*.patch 0007-*.patch; do
    patch -p1 < patches/$p
done
```

- `0001` 3-phase CSIPHY driver with the C-PHY v2.1.2 path (vendor-derived tables).
- `0002` CSID gen3 C-PHY mode.
- `0004` generated C-PHY v2.1.2 register tables (new file).
- `0005` IMX890 V4L2 sensor driver (new file).
- `0006`/`0007` Kconfig/Makefile entries for the sensor.
- `../dtb/camera-nodes-snippet.dts` is the device-specific DT snippet (CSIPHY2/CSID2/VFE2, CCI,
  regulators, sensor@1a); it depends on the OnePlus 11 mainline device tree and is not a generic patch.

Tested: `patch -p1 --dry-run` clean on the upstream v7.3-rc5 files, and the resulting modules build
with `CONFIG_VIDEO_QCOM_CAMSS=m`, `CONFIG_VIDEO_IMX890=m`, `CONFIG_VIDEO_S5K3P9=m`,
`CONFIG_V4L2_CCI=m` and videobuf2 modules. The validated runtime pair is `boot-cphy.img` plus these
modules; merging the camera configuration into the daily image is still pending.
