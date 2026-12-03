# SALAMI camera C-PHY for mainline Qualcomm CAMSS

Experimental camera support for the OnePlus 11 (salami, SM8550): Sony IMX890 on a 3-phase C-PHY
link plus the Samsung S5K3P9 front sensor, on Linux v7.3-rc5.

## Status

- RAW10 4096x3072 photo, 10-frame 2048x1536 MJPEG video and front camera validated.
- Daily kernel recipe: exact #106 DTB + camera overlay; battery, audio and ADSP stay enabled.
- Persistent JPEG preview and full-RAW snapshots from the running V4L2 stream.
- Known limits: colour/white balance is not calibrated; the sensor mode table is binned, so
  8192x6144 is not available; autofocus is not implemented.

## Contents

- `patches/`: six patches against v7.3-rc5 for CAMSS C-PHY, CSID gen3 and IMX890.
- `dtb/`: camera overlay and daily-kernel DTB recipe.
- `tools/`: preview, photo/video, converters (`raw10pipe`: BLC/WB/CCM/gamma), denoise and tests.
- `docs/`: capture evidence, limits and the daily-kernel notes.

## Build

Apply `patches/` to v7.3-rc5, enable `CONFIG_VIDEO_QCOM_CAMSS=m`, `CONFIG_VIDEO_IMX890=m`,
`CONFIG_VIDEO_S5K3P9=m`, `CONFIG_V4L2_CCI=m` and videobuf2, then follow
`docs/DAILY-KERNEL-2026-12-03.md`. Only `boot_b` is touched on the test device.

Userspace tools: `cd tools && make && sudo make install` (needs libjpeg; builds the RAW converters
and installs the capture helpers in `/usr/local/bin`).

Kernel code and patches: GPL-2.0-only; the full license text is in `LICENSE`.
