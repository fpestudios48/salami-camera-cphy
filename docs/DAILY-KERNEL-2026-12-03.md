# Daily-use kernel image with camera (2026-12-03)

> Historical recipe, kept for reference. The artifacts it names
> (`boot-106cam-merged4.img`, `106-labeled.dts`, `cam-overlay4.dtbo`,
> `106-cam-merged4.dtb`, `config-build.txt`) are not part of this repository, and
> the capture userland (`salami-foto`) now lives in `salami-shell`. Current state
> and limits: top-level `README.md` (2026-12-25).

Recipe that puts battery, audio and camera in the same kernel:

1. Extract the exact DTB from `boot-flash1.img` (Android header, kernel at
   offset `0x1000`, DTB at the end of the blob).
2. Decompile it (`dtc -I dtb -O dts`) and add labels to the base nodes the
   snippet refers to.
3. Build the camera snippet (`dtb/camera-nodes-snippet.dts` from the
   publishable package) as an overlay.
4. `fdtoverlay -i base.dtb -o merged.dtb overlay.dtbo`.
5. Build the Image with the #106 config plus `CONFIG_VIDEO_QCOM_CAMSS=m`
   (see `config-build.txt`) and package it with the merged DTB.

Validated result: boots with battery at 100 %, `SM8550-HDK` audio, ADSP/CDSP,
`/dev/media0`, `/dev/video6` and a correct RAW capture with `salami-foto`
(4096x3072, BMP 2,359,350 B).

Artifacts: `boot-106cam-merged4.img`, `106-labeled.dts`,
`cam-overlay4.dtbo`, `106-cam-merged4.dtb`, logs and capture.
