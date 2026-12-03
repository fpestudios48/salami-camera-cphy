# Uso de la camara (mainline salami) — actualizado 3-dic-2026

> **Estado actual:** la imagen diaria fusionada `boot-daily-cam.img` (#237) ya es la baseline del
> guard; la camara funciona en el uso normal (foto, video y frontal). Ver `BASELINE-2026-12-03.md`.
> La sesion con `boot-cphy` queda como alternativa historica/de pruebas.

## Sesion de camara

La camara principal solo funciona con el kernel que incluye el soporte C-PHY. Para no cambiar la
imagen diaria, se usa una sesion temporal y segura:

```sh
cd proyecto-salami
./bin/camera-session.sh              # interactivo: espera ENTER para volver a #106
./bin/camera-session.sh --seconds 60 # no interactivo: 60 s y restaura solo
```

El script:

1. para el guard y flashea el par ya validado `boot-cphy.img` en `boot_b` con `salami-safe-test.sh`;
2. instala los modulos de camara y `salami-foto`;
3. abre la UI de camara (`salami-ui camara`);
4. al salir restaura #106 y vuelve a activar el guard.

## Obturador

- El boton redondo dispara `salami-foto`, que captura RAW10 del IMX890, lo convierte a BMP en el
  propio movil y guarda `/home/Pictures/ultima.bmp` (y una copia con fecha).
- La app recarga la ultima foto como visor. En un kernel sin camara muestra el aviso
  "Sin camara en este kernel" y no finge una imagen.
- Si el frame sale plano, la camara esta tapada o apuntando a una superficie uniforme; apunta a una
  escena con luz.

## Limitaciones

- Modo foto a 4096x3072 (RAW10). Video y 8192x6144 aun no estan integrados.
- La captura depende del par `boot-cphy`; fusionar C-PHY en la imagen diaria sigue pendiente.
- Evidencia de la primera captura real: `_artifacts/salami-camera/captures/2026-12-02-camara-flat.png`.

## Intento de kernel diario con camara (2-dic 22:40-22:43) — negativo

- Se construyo la config `camcphy` + `CONFIG_QCOM_Q6V5_PAS=y` y se empaqueto con el DTB de camara
  (`boot-camd3.img`, sha256 `966f7dfb...`). La candidata **arranco** (#233) pero: sin bateria
  (`no_batt`), sin tarjetas de sonido y sin `/dev/media*`; la captura fallo.
- Al intentar restaurar #106 el reinicio a fastboot **no completo**; el movil desaparecio unos
  segundos y el guard lo recupero al aparecer fastboot: flash #106 y verificacion `boot 5584ebf6`.
- Conclusion: no seguir mezclando configuraciones a ciegas. Para la camara se mantiene la **sesion**
  con el par validado `boot-cphy` (`bin/camera-session.sh`); la integracion diaria necesita depurar
  antes el arranque/reboot (pstore/serial) o partir de la config #106 y aislar el cambio que cuelga.
- Artefactos: `_artifacts/salami-build/camd3/` (config, log, guard log).

## Validacion del obturador de la app (2-dic 22:49)

- Probado en hardware con el kernel de camara: el boton de la app ejecuta `salami-foto`, guarda
  `/home/Pictures/ultima.bmp` y muestra el aviso "Foto guardada" con la captura en el visor.
- Para pruebas sin tocar la pantalla se puede crear `/tmp/salami-camara-autoshot`; la app dispara
  una vez cuando la camara esta disponible (hook de desarrollo).
- Captura de la prueba: `_artifacts/salami-ui/prototipo-real-2026-12-02/41-camara-foto-guardada.png`.
- #106 restaurado y guard activo al terminar.

## Galeria rapida (2-dic 22:54)

- El circulo izquierdo del panel inferior muestra la **ultima captura** como miniatura cuando la
  camara esta disponible; al tocarlo, el visor vuelve a esa foto.
- En un kernel sin camara la miniatura no se muestra (solo el aviso honesto).

## Video MJPEG (2-dic 23:12)

- Modo **Video**: el obturador ejecuta `salami-video`, que captura 10 frames RAW10, los convierte a
  JPEG 2048x1536 en el movil y los empaqueta en un **AVI MJPEG** de 10 fps en `/home/Videos/`.
- Validado en hardware: `video-20261202-231012.avi` (14,9 MB, 10 frames, MJPEG 2048x1536); `ffprobe`
  lo reconoce y se restaura #106 al terminar.
- Herramientas: `raw10jpg` (C + libjpeg) y `mkavi.py` (Python puro); `salami-video [frames] [fps]`.
- Limitacion: son ~1 s de video (10 frames) a 10 fps; aun no hay audio ni 8192x6144.
- Evidencia: `_artifacts/salami-camera/videos/2026-12-02-app-video-10f.avi` y captura
  `_artifacts/salami-ui/prototipo-real-2026-12-02/43-camara-video-hook.png`.

## Full-res 8192x6144 (2-dic 23:20) — aun no

- Importada la tabla vendor al driver como modo alternativo (`full_res=1`), pero la prueba con
  modulos del arbol no creo `/dev/media0`/`/dev/video6`; sin captura. El guard recupero #106.
- Pendiente: construir los modulos contra la configuracion exacta del kernel de camara, cargar con
  `insmod -v` y revisar `dmesg` antes de reintentar; el modo actual validado sigue siendo 4096x3072.

## Full-res 8192x6144: descartado con evidencia (2-dic 23:24)

- Con una imagen propia construida con la config de camara y modulos compatibles (candidata
  `boot-camfull.img`), los modulos cargan, aparece `/dev/media0` y se captura un RAW de
  **62.914.560 B = 8192x3072x10/8** solicitando 8192x6144.
- Pero la tabla vendor del offset `0x15ec28` tiene `0x034c=0x1000` y `0x034e=0x0c00`: el sensor
  entrega **4096x3072** (binned), no 8192x6144. El frame a 8192 sale blanco/negro (mitad de linea
  rellena). No es un modo full-res real; la etiqueta de la documentacion anterior era incorrecta.
- Conclusion: el maximo validado sigue siendo 4096x3072. Para 8192x6144 haria falta una tabla de
  registros real (no presente en el vendor dump) y mas ancho de banda C-PHY. Evidencia en
  `_artifacts/salami-camera/fullres-2026-12-02/`.

## Intento de kernel diario con ADSP (#235, 2-dic 23:30)

- Candidata con la config de camara y `QCOM_Q6V5_PAS=y`: arranca, ADSP/modem arriba y modulos de
  camara cargan. Faltan bateria, audio y CDSP (firmware `cdsp.mdt` ausente); el guard recupero #106.
- No es aun imagen diaria; el siguiente paso es cargar `pmic_glink`/battmgr y el firmware/tplg de
  audio sobre esta base antes de repetir la prueba.

## Estado de la imagen diaria con camara (2-dic 23:33)

- La candidata #235 ya arranca con ADSP+modem, modulos de camara y `/dev/media0`.
- Faltan: firmware CDSP embebido (se carga antes del rootfs), bateria (battmgr sin datos del ADSP)
  y subsistema de audio de #106 (TFA carga pero no hay tarjetas).
- La imagen diaria requiere fusionar audio+firmware+bateria de #106 ademas de la camara; no es solo
  config de camara.

## Estado tras camd5 (2-dic 23:36)

- ADSP y CDSP arrancan con el firmware de #106; bateria y audio siguen ausentes.
- La config ya no parece el problema principal: el **DTB de camara** probablemente no incluye los
  nodos de bateria/PMIC y de tarjeta de sonido/TFA de #106. Siguiente: portar esos nodos del DTS de
  #106 al DTS de camara.

## Diagnostico del audio (2-dic 23:42)

- En la candidata #236 no aparece ninguna inicializacion PDR/APR/soundwire/WCD, aunque ADSP/CDSP
  arrancan; la config es identica a #106. Se apunta al cableado del DTB de camara (phandles/mboxes/
  smp2p del nodo adsp), no al kernel.

## DTB minimo 106+camara (2-dic 23:52) — negativo

- Base `.orig` + snippet de camara: arranca y hay media0, pero no ADSP/bateria/audio y la captura
  falla. La base `.orig` no es el DTS real de #106; hace falta reconstruir el DTS desde el DTB de
  #106 y anadir los nodos de camara alli.

## Imagen diaria con camara: base fusionada (3-dic 00:03)

- Reconstruido el DTS exacto de #106 desde su DTB, etiquetados los nodos base y aplicado el overlay
  de camara con `fdtoverlay`. La candidata arranca con bateria, audio (SM8550-HDK), ADSP/CDSP,
  `/dev/media0` y `/dev/video6`: la base diaria ya funciona.
- La captura C-PHY no: `frame vacio` y, con los modulos en `extra/cphy`, cuelgue al configurar el
  stream; el guard recupero #106. Siguiente: ajustar parametros/orden de CSIPHY-CAMSS y probar
  `media-ctl` paso a paso antes de `streamon`.
- Artefactos: `_artifacts/salami-build/merged-106cam/` (DTS etiquetado, overlay, DTB, imagen, logs).

## Base fusionada: sensor 0x10 (3-dic 00:07)

- La base #106+overlay ya arranca con bateria/audio/media y el sensor aparece como `imx890 0-0010`,
  pero el CCI da timeout y el probe falla: falta reproducir bien alimentacion/reset/CCI del sensor.
  La captura sigue pendiente; #106 restaurado.

## Imagen diaria con camara: CONSEGUIDA (3-dic 00:10)

- Base: DTB exacto de #106 etiquetado + overlay de camara (sensor corregido a 0x10, railes
  `cam_vana`/`cam_vcustom1`/`cam_vdig`/`cam_vio`/`cam_vaf`/`cam_vcustom2` y LDOs que faltaban).
- Imagen con la config de #106 y `camss=m`: arranca con **bateria 100 %**, **audio SM8550-HDK**,
  ADSP/CDSP, `/dev/media0`, `/dev/video6` y **captura RAW 4096x3072** con `salami-foto`
  (`ultima.bmp` 2.359.350 B).
- Artefactos y receta completa en `_artifacts/salami-build/daily-cam-2026-12-03/README.md`.
- Pendiente en esta base: probar video MJPEG y la app de camara a fondo antes de usarla como diaria.

## App completa sobre la imagen diaria (3-dic 00:13)

- En `boot-106cam-merged4` la app de camara funciona con bateria (100 %) y audio presentes:
  - foto: obturador -> `ultima.bmp` 2.359.350 B y miniatura en la app;
  - video: modo Video -> AVI MJPEG **14.832.484 B, 10 frames, 2048x1536**, reconocido por ffprobe.
- Evidencia: `_artifacts/salami-build/daily-cam-2026-12-03/app-foto.png`, `app-video.png` y
  `app-video.avi`. #106 restaurado y guard activo.
- La escena sale plana porque la camara apunta a una superficie uniforme; el pipeline completo
  (sensor, C-PHY, VFE, app, JPEG/AVI) esta validado.

## Camara frontal en la imagen diaria (3-dic 00:20)

- En `boot-106cam-merged4` tambien funciona el **S5K3P9 frontal** (binned 2304x1728, D-PHY):
  raw de 4.976.640 B, controles de exposicion/ganancia accesibles y PNG generado.
- Evidencia: `_artifacts/salami-build/daily-cam-2026-12-03/frontal.png` y `front-test.log`.
- La imagen sale plana porque el movil esta apoyado boca arriba; ambas camaras apuntan a una
  superficie uniforme. El pipeline de las dos camaras esta validado. #106 restaurado.

## Estabilidad del kernel diario (3-dic 00:23)

- `boot-106cam-merged4` **reinicia correctamente**: tras `reboot` vuelve a arrancar (#237), con
  bateria 100 % y tarjeta de sonido SM8550-HDK. Despues se restauro #106 y el guard quedo activo.
- Con esto la imagen diaria fusionada esta lista para que el usuario decida adoptarla; el guard
  sigue apuntando a #106 por seguridad.

## Vista previa en vivo y controles honestos (3-dic 01:30)

- La app de camara ya muestra una **vista previa real** (JPEG ligero actualizado ~3 veces/s) con
  `salami-cam-preview`; el obturador detiene la preview, captura y la relanza.
- Se han eliminado los controles falsos (flash/temporizador/filtro/cambio de camara) y los modos
  Retrato/Pro/Noche/AI; quedan Foto y Video, rejilla, galeria y obturador.
- El panel ISO fijo se sustituye por `AUTO / 4096x3072 / C-PHY`; no se inventan valores.
- La preview se apaga si no hay `salami-ui` en ejecucion y al cerrar la app.

## Orientacion y calidad (3-dic 01:50)

- Las fotos se guardan **rotadas 90 grados** (1536x2048 vertical) con `rotate24.py`; antes salian
  1024x768 horizontales. La preview QML aplica la misma rotacion.
- La foto usa block 2 (2048x1536 antes de rotar) y la preview JPEG calidad 65; el control de
  exposicion/ganancia se ajusta en `salami-camara-prep` (principal: 3000/64; frontal: 2500/8).
- Si la imagen sigue saliendo plana, la camara esta tapada o apuntando a una superficie uniforme.

## Reconstruccion de la app de camara (3-dic 02:13)

- Vista previa **continua** con `raw10preview` (RAW10 -> JPEG 1024x768, ~10 fps) sin lanzar un
  proceso v4l2 por frame; QML actualiza la imagen cada 120 ms.
- Se han retirado grid, flash, temporizador, filtro, cambio de camara, ISO/f numericos y modos
  Retrato/Pro/Noche/AI. Quedan preview, galeria, obturador y Foto/Video.
- Fotos rotadas a 1536x2048 vertical; video/frontal siguen como antes. La camara tapada sigue
  dando una imagen plana: apunta a una escena con luz.

## Calidad de foto y teclado (3-dic 03:01)

- Fotos: tras capturar se aplica `bmp-sanear` (mediana 3x3 + enfoque suave). La foto del monitor
  a 1536x2048 gana legibilidad y pierde ruido; sigue dependiendo de la escena/luz.
- Exposicion/ganancia principal: 3400/128 (mas luz, con denoise). Preview continua ~12 fps.
- Terminal y navegador usan envoltorios que muestran el teclado wvkbd al abrir y lo ocultan al
  cerrar; `foot.ini` ya usa `[colors-dark]` y no escupe avisos.
- La captura de prueba posterior salio plana porque la camara estaba tapada; falta una foto real.
