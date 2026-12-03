# Imagen diaria con camara (3-dic-2026)

Recipe que reune bateria + audio + camara en el mismo kernel:

1. Extraer el DTB exacto de `boot-flash1.img` (header Android, kernel en offset 0x1000, DTB al final del blob).
2. Decompilarlo (`dtc -I dtb -O dts`) y anadir etiquetas a los nodos base que referencia el snippet.
3. Compilar el snippet de camara (`dtb/camera-nodes-snippet.dts` del paquete publicable) como overlay.
4. `fdtoverlay -i base.dtb -o merged.dtb overlay.dtbo`.
5. Compilar Image con la config de #106 + `CONFIG_VIDEO_QCOM_CAMSS=m` (ver `config-build.txt`) y empaquetar con el DTB fusionado.

Resultado validado: arranca con bateria 100 %, audio `SM8550-HDK`, ADSP/CDSP, `/dev/media0`, `/dev/video6` y captura RAW correcta con `salami-foto` (4096x3072, BMP 2.359.350 B).

Artefactos: `boot-106cam-merged4.img`, `106-labeled.dts`, `cam-overlay4.dtbo`, `106-cam-merged4.dtb`, logs y captura.
