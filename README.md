# Arranque híbrido Linux/Android para Lanix Ilium Pad E7 (v2.5)

> ⚠️ **Requisito previo y descargo de responsabilidad**
>
> - **Bootloader desbloqueado:** para flashear imágenes de arranque (`boot`) o recuperación (`recovery`) necesitas tener el **bootloader desbloqueado** (o acceso de flasheo en modo Loader/Maskrom) y un respaldo previo de tus particiones originales.
> - **Descargo de responsabilidad:** este proyecto se entrega tal cual, con fines experimentales y educativos. **No nos hacemos responsables** de *hardbricks*, tarjetas microSD muertas, corrupción de archivos, particiones perdidas, pérdida de datos, dispositivos explosivos, guerras termonucleares ni de que te quedes sin alarma para ir al trabajo. Si decides usarlo, lo haces **bajo tu propio riesgo**.

Imagen de arranque **híbrida con menú táctil estilo GRUB** para la **Lanix Ilium Pad E7** (Rockchip RK3126C, Android 8.1 Go, pantalla LVDS 1024×600, táctil `gslX680-d708`).

Al encender la tablet, muestra un menú táctil nativo (`/bin/bootmenu`, escrito en C puro sobre **DRM/KMS `/dev/dri/card0`**, con respaldo `/dev/fb0`) con una cuenta regresiva de **5 segundos** para elegir entre **Linux** o **Android**, sin reflashear.

- **Licencia:** MIT (`LICENSE`)
- **Versión estable actual:** [v2.5](https://github.com/wImao/lanix-e7-hybrid-boot/releases/tag/v2.5) (anteriores: [v2.1](https://github.com/wImao/lanix-e7-hybrid-boot/releases/tag/v2.1) *(pre-release: menú DRM, sin táctil)* y [v1.0](https://github.com/wImao/lanix-e7-hybrid-boot/releases/tag/v1.0))

## Capturas del menú táctil (1024×600)

| Menú v2.5 con brillo, batería y carga | Submenú de energía ⏻ |
|---|---|
| ![Menú v2.5 cargando](screenshots/v25_menu_charging.png) | ![Submenú de energía](screenshots/04_power_submenu.png) |

| Linux detectado (v2.1) | Sin imagen Linux (v2.1) | Aviso al tocar Linux sin SO |
|---|---|---|
| ![Menú con Linux detectado](screenshots/01_menu_linux_found.png) | ![Menú sin Linux](screenshots/02_menu_no_linux.png) | ![Error sin sistema operativo](screenshots/03_error_no_os_poweroff.png) |

## Novedades en v2.5

- **Táctil `gslX680-d708` funcionando (multi-slot):** el driver de esta tablet asigna los dedos empezando en el **slot 1** (slots `1..5`), y las versiones anteriores solo escuchaban el slot 0, por lo que los toques se descartaban. Ahora el decodificador acepta **todos los slots `0..15`** (protocolo MT tipo A/B y single-touch). Además, `bootmenu` solo escribe `blank=0` (nunca `blank=1`, que suspende el `gslX680`) y espera a que el táctil termine de registrarse. Abajo se muestra `Touch: gslX680-d708 ... ev=N` como contador de eventos recibidos. **Verificado en la tablet.**
- **Botón ⏻ con submenú de energía:** **RECOVERY (TWRP)**, **MODO LOADER** (RKDevTool / flasheo USB), **REINICIAR**, **APAGAR** y **VOLVER**.
- **Navegación con botones físicos:** **Vol+** / **Vol−** mueven el foco entre opciones (y pausan la cuenta regresiva) y **Power** activa la opción enfocada, como respaldo si el táctil fallara.
- **Batería con porcentaje y degradado RGB:** el ícono junto a ⏻ muestra el porcentaje y un color interpolado en continuo de **verde (100 %)** → **naranja (50 %)** → **rojo (0 %)**.
- **Indicador de carga en vivo:** revisa cada segundo el estado de `power_supply`; al conectar el cargador, la batería muestra un **rayito dorado**, borde **cian** y el porcentaje en cian, manteniendo el degradado.
- **Control de brillo persistente `[-] BRILLO XX% [+]`:** ajusta el brillo real del panel (`16..128`, donde `128` = 100 %), pausa la cuenta regresiva al tocarlo y guarda el valor en `boot_brightness.conf` (almacenamiento interno `/sdcard/linux/`, con respaldo en `/linux/` de la microSD) para conservarlo en cada reinicio. Sin valor guardado se usa un brillo moderado (`64`).
- **Ahorro de energía extremo en el menú y en el modo cargador:** mientras se muestra el menú, y también en la pantalla de carga con la tablet apagada (`androidboot.mode=charger`), se aplica `powersave` (216–408 MHz), se apagan `cpu1..cpu3` y se ponen GPU y DDR en `powersave`. Justo antes de arrancar Linux o Android se restauran los 4 núcleos y el gobernador normal (`interactive`).
- **Carga USB activa:** el PMIC `rk816` carga la batería por hardware; el ahorro de energía no toca nodos de carga, batería ni USB, así que la tablet sigue cargando igual que de fábrica.
- **`lanix_boot.log` atómico:** el registro se escribe a un archivo `.tmp`, se hace `sync` y luego se renombra, para que no vuelva a quedar en 0 bytes en `f2fs`. **Verificado en la tablet.**

## Novedades en v2.1

- **Backend DRM/KMS nativo (`/dev/dri/card0`):** en la Rockchip RK3126C (`CONFIG_DRM_ROCKCHIP=y`), el panel LVDS 1024×600 requiere scanout por DRM/KMS (igual que TWRP v4). `bootmenu` usa `/dev/dri/card0` con doble búfer `dumb` XRGB8888 y `DRM_IOCTL_MODE_SETCRTC` como backend principal, con respaldo automático a `/dev/fb0`.
- **Liberación limpia de DRM master al salir:** ejecuta `DRM_IOCTL_DROP_MASTER`, libera los búferes `dumb` y cierra `/dev/dri/card0` antes de entregar el control a Android (`hwcomposer`) o Linux (Xorg `modesetting`).
- **Diagnóstico integrado en `lanix_boot.log`:** `rd/init` captura la salida de diagnóstico de `/bin/bootmenu` (display DRM/fb0, resolución, dispositivo táctil y código de salida) directamente en `lanix_boot.log`.

## Novedades introducidas en v2.0

- **Menú táctil nativo estilo GRUB (`/bin/bootmenu`):** compilado estáticamente en C99 para ARMv7 sin dependencias externas; dibuja directo en el framebuffer (doble búfer en RAM) y lee el táctil `gslX680` desde `/dev/input/event*` (ignorando acelerómetros `sc7a20`/`gsensor`).
- **Prioridad 1 — Almacenamiento interno (`userdata` / `f2fs`):** busca primero la imagen Linux en `/sdcard/linux/` (ruta real `/data/media/0/linux/` en `/dev/block/rknand_userdata`, con respaldo en `/data/linux/`).
- **Prioridad 2 — microSD FAT32 (respaldo):** si no hay imagen en almacenamiento interno, busca en `/linux/` de la microSD FAT32 (o en una partición legacy `DEBIAN_ROOT`).
- **Cuenta regresiva útil de 5 segundos:**
  - Si **no tocas la pantalla** en 5 s: arranca **Linux** automáticamente si se detectó una imagen `.img`; si no hay imagen, cae de forma limpia a **Android de fábrica**.
  - Si tocas **ANDROID**: desmonta `userdata` y microSD limpiamente y arranca **Android de fábrica** de inmediato.
  - Si tocas **LINUX** y hay imagen válida: arranca **Linux**.
  - Si tocas **LINUX** y **no se encuentra imagen** (o falla el montaje): muestra la pantalla de aviso **«NO SE ENCONTRO SISTEMA OPERATIVO»** con cuenta regresiva de **3 segundos** y botón manual **APAGAR AHORA**, sincroniza logs y apaga limpiamente la tablet.
- **Desmontaje limpio de `userdata`:** antes de entregar el control a `/init.android`, desmonta `/mnt_data` (`f2fs`) y `/mnt_sd` y hace `sync` para que Android monte `userdata` sin errores de partición ocupada o sucia.
- **Guardia de seguridad:** si por cualquier motivo la pantalla no pudiera abrirse, `bootmenu` sale de inmediato con código `10` para que la tablet nunca se quede trabada.

## Cómo funciona

1. El `init` original de Android se conserva dentro del ramdisk como `/init.android`, y se sustituye por `rd/init` con BusyBox estático (`/sbin/busybox_hybrid`) y el menú táctil (`/bin/bootmenu`).
2. En **modo cargador** (`androidboot.mode=charger`) no muestra el menú ni espera: aplica el ahorro de energía extremo y pasa directo al cargador de Android.
3. Busca imágenes Linux (`debian.img` primero; si no existe, la primera `*.img` en orden alfabético) en este orden:
   - **1. Almacenamiento interno (`userdata`, `f2fs`):** `/sdcard/linux/` en Android (`/data/media/0/linux/` en `/dev/block/rknand_userdata`), y como comprobación secundaria `/data/linux/`.
   - **2. microSD FAT32:** carpeta `/linux/` en la microSD.
   - **3. Respaldo legacy:** partición ext4 en microSD con etiqueta `DEBIAN_ROOT` y marcador `/etc/lanix-debian`.
4. Soporta **imágenes ext4 crudas** (por ejemplo `fs.img`) e **imágenes de disco con tabla MBR** cuya partición empieza en el **LBA 2048** (como `debian_lanix_sd.img`).
5. Aplica el ahorro de energía extremo y muestra el menú táctil `/bin/bootmenu` (5 segundos):
   - Código `10` (timeout): arranca Linux si se detectó, o cae a Android.
   - Código `11` (toque en **LINUX**): arranca Linux; si no existe o falla, muestra `--error-no-os` (3 s + botón **APAGAR AHORA**) y apaga limpiamente.
   - Código `20` (toque en **ANDROID**): desmonta todo limpiamente y arranca Android de fábrica.
   - Código `30`: **APAGAR** desde el submenú ⏻.
   - Código `41`: reinicia a **RECOVERY (TWRP)**.
   - Código `42`: reinicia a **MODO LOADER**.
   - Código `43`: **REINICIAR** normal.
6. Antes de entregar el control a Linux o Android, restaura los 4 núcleos y el gobernador normal.
7. Al arrancar Linux:
   - Si la imagen vive en almacenamiento interno, `userdata` queda montado dentro de Linux en `/mnt/userdata` (para mantener viva la imagen `loop`).
   - Si la imagen vive en microSD, `userdata` se desmonta limpiamente y la microSD queda montada en `/mnt/sd`.
8. Guarda el registro `lanix_boot.log` de forma atómica en el **almacenamiento interno** (`/sdcard/lanix_boot.log`) y, si hay microSD FAT32, también en la raíz de la microSD (el anterior queda como `lanix_boot.prev.log`).

## Contenido del repositorio

```
build.py                 arma boot_hybrid_lanix_v2.5.img a partir del boot.img de fábrica
rd/init                  script de arranque híbrido v2.5 (reemplaza a /init)
bootmenu/bootmenu.c      menú táctil nativo en C99 (DRM/KMS /dev/dri/card0 + /dev/fb0 + evdev)
bootmenu/Makefile        compilación ARMv7 estática, pruebas unitarias y capturas PNG
screenshots/             capturas 1024x600 renderizadas por bootmenu
```

> Los archivos de fábrica (`boot.img`, kernel, ramdisk original) **no se incluyen** en este repositorio. La imagen ya compilada y verificada está en [Releases v2.5](https://github.com/wImao/lanix-e7-hybrid-boot/releases/tag/v2.5).

## Instalación

1. **Respalda primero tu partición `boot` original.**
   - Con TWRP ([lanix-e7-twrp](https://github.com/wImao/lanix-e7-twrp)): en la terminal de TWRP
     ```sh
     dd if=/dev/block/rknand_boot of=/external_sd/boot_original.img
     ```
     (o usa *Backup* → partición `Boot`).
   - Con RKDevTool en la PC (modo Loader): lee la partición `boot` y guárdala como `boot_original.img`.
   - Copia el respaldo a tu PC.

2. **Descarga `boot_hybrid_lanix_v2.5.img`** desde [Releases v2.5](https://github.com/wImao/lanix-e7-hybrid-boot/releases/tag/v2.5) y verifica su SHA-256:
   ```
   10e91b65298df55f435dfe9109ebe423d11f9dcd171529eeb7ea05bcf3c5483c  boot_hybrid_lanix_v2.5.img
   ```

3. **Flashea `boot_hybrid_lanix_v2.5.img` en la partición `boot`:**
   - Con TWRP: *Install* → *Install Image* → elige `boot_hybrid_lanix_v2.5.img` → partición **Boot**. O en la terminal de TWRP:
     ```sh
     dd if=/external_sd/boot_hybrid_lanix_v2.5.img of=/dev/block/rknand_boot
     ```
   - Con RKDevTool: carga la imagen en la fila **boot** (la partición `boot` empieza en el offset `0x00020000`) y pulsa *Run*.

4. **Coloca tu imagen Linux (`.img`):**
   - **Opción recomendada — Almacenamiento interno (Prioridad 1):** desde Android o TWRP, crea la carpeta `linux` en el almacenamiento interno (`/sdcard/linux/`, que corresponde a `/storage/emulated/0/linux/` en Android y `/data/media/0/linux/` en `userdata`) y copia ahí tu imagen:
     ```
     Almacenamiento interno (/sdcard/)/
     └── linux/
         └── debian.img      (o cualquier *.img)
     ```
   - **Opción de respaldo — microSD FAT32 (Prioridad 2):** si no hay imagen en interno, puedes dejarla en la microSD FAT32 dentro de `/linux/`:
     ```
     microSD (FAT32)/
     └── linux/
         └── debian.img      (o debian_lanix_sd.img)
     ```

5. **Volver al `boot` original:** flashea tu respaldo `boot_original.img` en la partición `boot` con TWRP o RKDevTool, igual que en el paso 3.

## Compilar desde fuente

1. Compila `bootmenu` (requiere `arm-linux-gnueabihf-gcc`):
   ```sh
   make -C bootmenu all test screenshots
   ```

2. Extrae de **tu propio** `boot.img` de fábrica (no incluidos aquí):
   ```
   stock/ramdisk.cpio       ramdisk de fábrica desempaquetado (formato cpio newc)
   stock/kernel.bin         kernel de fábrica
   stock/second.bin         recurso Rockchip (DTB + logos)
   ../boot.img              boot.img de fábrica (para la cabecera)
   rd/sbin/busybox_hybrid   BusyBox estático ARM
   ```

3. Arma la imagen híbrida:
   ```sh
   python3 build.py
   ```
   `build.py` usa rutas relativas a `/workspace/lanix-rockchip/hybrid-boot`; ajústalas a tu carpeta de trabajo.

## ⚠️ Advertencias y errores conocidos / por corregir

- **No uses Linux por largos periodos de tiempo desde la microSD:** las escrituras constantes del sistema operativo (logs, caché, paquetes) y los apagones bruscos de la tablet acortan muy rápido la vida útil de la microSD y pueden corromper su tabla de archivos (dejándola ilegible en Windows hasta reformatearla en TWRP o dañándola de forma permanente). Usa la microSD solo para pruebas iniciales o recuperación, y para uso regular mueve la imagen `.img` al almacenamiento interno (`/sdcard/linux/` con `lanix-e7-hybrid-boot` v2.1+).
- **Respalda siempre tu `boot` original antes de flashear.**
- **Espacio en almacenamiento interno:** la partición `userdata` (`f2fs`) es compartida con Android; deja al menos ~500 MB libres para que Android y los registros funcionen sin problemas.
- **Si usas microSD, debe estar en FAT32:** el kernel de fábrica 4.4.103 no soporta **exFAT**.
- **La imagen debe ir dentro de `/sdcard/linux/` (interno) o `/linux/` (microSD):** si la copias en la raíz, no se detecta.
- **Pantalla / táctil:** el menú táctil fue diseñado para la pantalla LVDS 1024×600 y el controlador táctil `gslX680-d708` de la Lanix E7; si el táctil no respondiera, puedes usar **Vol+/Vol−/Power** o dejar que la cuenta regresiva de 5 segundos arranque el sistema por defecto.
- **Modo cargador:** el ahorro de energía en la pantalla de carga apagada (`charger`) no se ha medido todavía con un consumo detallado; la carga sigue funcionando por hardware.
- Si la batería o el puerto microUSB de la tablet fallan durante un flasheo, puede ser necesario recuperar la tablet por modo **Loader/Maskrom** con RKDevTool.
- Si Linux no arranca, revisa `lanix_boot.log` en `/sdcard/lanix_boot.log` (almacenamiento interno) o en la raíz de la microSD.

## Proyectos relacionados

- [lanix-e7-debian](https://github.com/wImao/lanix-e7-debian) — Debian 12 para Lanix Ilium Pad E7 (SD)
- [lanix-e7-twrp](https://github.com/wImao/lanix-e7-twrp) — TWRP 8.1 para Lanix Ilium Pad E7
- [lanix-shell](https://github.com/wImao/lanix-shell) — launcher táctil para Debian en la Lanix E7
