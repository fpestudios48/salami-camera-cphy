# Camera patch series (against Linux v7.3-rc5)

Apply in order from a clean mainline tree:

```sh
for p in patches/000[1-6]-*.patch; do patch -p1 < "$p"; done
```

- `0001` 3-phase CSIPHY driver with the C-PHY v2.1.2 path (vendor-derived tables).
- `0002` CSID gen3 C-PHY mode.
- `0003` generated C-PHY v2.1.2 register tables (new file, with SPDX header).
- `0004` IMX890 V4L2 sensor driver (new file).
- `0005` Kconfig entry for `VIDEO_IMX890`.
- `0006` Makefile entry for `VIDEO_IMX890`.
- `../dtb/camera-nodes-snippet.dts` is the device-specific DT snippet (CSIPHY2/CSID2/VFE2, CCI,
  regulators, sensor@10); it depends on the OnePlus 11 mainline device tree and is not a generic patch.

Numbering: the public import of 2026-12-17 skipped `0003`, although no `0003`
existed in this repository's history. On 2026-12-25 the patches were renumbered
contiguously so the apply loop is a plain glob. Content is unchanged except the
SPDX line in `0003` and the removal of Kconfig/Makefile entries for drivers not
shipped here (`imx581`, `imx709`, `s5k3p9`). Driver sources are no longer
duplicated at the repository root; the patches are the only source.

Verified 2026-12-25 on a pristine v7.3-rc5 tree (`git archive HEAD` of the local
`linux-rc5` mirror, commit `72d3fcf80`): all six patches apply with `patch -p1`
without fuzz, and the patched `camss-csid-gen3.c`, `camss-csiphy-3ph-1-0.c`,
`camss-csiphy-v212-cphy.h` and `imx890.c` are byte-identical to the root copies
retired in the same change. The modules were built and measured on the device
with `CONFIG_VIDEO_QCOM_CAMSS=m`, `CONFIG_VIDEO_IMX890=m`, `CONFIG_V4L2_CCI=m`
and videobuf2; this sweep did not rerun the kernel build. The front S5K3P9
driver is not part of this series. The daily-image merge and the exact
boot/module pair are outside this repository.
