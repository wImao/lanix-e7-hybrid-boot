# Arranque híbrido Linux/Android para Lanix Ilium Pad E7

Imagen de arranque **híbrida** para la **Lanix Ilium Pad E7** (Rockchip RK3126C, Android 8.1 Go) que funciona al estilo **Ventoy**: al encender, busca imágenes Linux **`.img`** en una **microSD FAT32** y, si encuentra una válida, arranca Linux desde ella. Si no hay microSD o no hay imagen válida, arranca **Android de fábrica** sin tocar nada.

Así puedes tener Debian en la microSD y volver a Android simplemente quitando la tarjeta o borrando la imagen, **sin reflashear**.

- **Licencia:** MIT (`LICENSE`)
- **Versión estable:** [v1.0](https://github.com/wImao/lanix-e7-hybrid-boot/releases/tag/v1.0)

## Cómo funciona

1. El `init` original de Android se conserva dentro del ramdisk como `/init.android`, y se sustituye por un script propio (`rd/init`) que corre con un BusyBox estático (`/sbin/busybox_hybrid`).
2. Espera hasta **~5 segundos** a que aparezca la microSD y busca un sistema de archivos **FAT32/vfat**.
3. En la microSD busca imágenes en la carpeta **`/linux/`**:
   - primero `/linux/debian.img`;
   - si no existe, la primera `*.img` en orden alfabético.
4. Soporta **imágenes ext4 crudas** (por ejemplo `fs.img`) e **imágenes de disco con tabla MBR** cuya partición empieza en el **LBA 2048** (como `debian_lanix_sd.img`).
5. Como respaldo, también acepta el modo antiguo: una partición ext4 en la microSD con etiqueta `DEBIAN_ROOT` y el marcador `/etc/lanix-debian`.
6. Si Linux arranca, la microSD FAT32 queda montada dentro de Linux en `/mnt/sd`.
7. Si no hay nada arrancable, limpia todos los montajes temporales y **entrega el control al `init` de Android**, que arranca normal.
8. En **modo cargador** (`androidboot.mode=charger`) no espera nada y pasa directo al cargador de Android.
9. Guarda el registro de arranque `lanix_boot.log` tanto en la **microSD** como en el **almacenamiento interno** (el anterior queda como `lanix_boot.prev.log`).

## Contenido del repositorio

```
build.py     arma boot_hybrid_lanix.img a partir del boot.img de fábrica
rd/init      script de arranque híbrido (reemplaza a /init)
```

> Los archivos de fábrica (`boot.img`, kernel, ramdisk original) **no se incluyen** en este repositorio. La imagen ya compilada y probada está en [Releases](https://github.com/wImao/lanix-e7-hybrid-boot/releases/tag/v1.0).

## Instalación

1. **Respalda primero tu partición `boot` original.**
   - Con TWRP ([lanix-e7-twrp](https://github.com/wImao/lanix-e7-twrp)): en la terminal de TWRP
     ```sh
     dd if=/dev/block/rknand_boot of=/external_sd/boot_original.img
     ```
     (o usa *Backup* → partición `Boot`).
   - Con RKDevTool en la PC (modo Loader): lee la partición `boot` y guárdala como `boot_original.img`.
   - Copia el respaldo a tu PC.

2. **Descarga `boot_hybrid_lanix.img`** desde [Releases v1.0](https://github.com/wImao/lanix-e7-hybrid-boot/releases/tag/v1.0) y verifica su SHA-256:
   ```
   eb56c8bdf6125d8127e181d0cad19de6bb96a864bac4164ae23734c5cfede9eb  boot_hybrid_lanix.img
   ```

3. **Flashea `boot_hybrid_lanix.img` en la partición `boot`:**
   - Con TWRP: *Install* → *Install Image* → elige `boot_hybrid_lanix.img` → partición **Boot**. O en la terminal de TWRP:
     ```sh
     dd if=/external_sd/boot_hybrid_lanix.img of=/dev/block/rknand_boot
     ```
   - Con RKDevTool: carga la imagen en la fila **boot** (la partición `boot` empieza en el offset `0x00020000`) y pulsa *Run*.

4. **Prepara la microSD:** formatéala en **FAT32**, crea la carpeta `linux` y copia ahí la imagen Linux, por ejemplo `debian_lanix_sd.img` del repo [lanix-e7-debian (SD)](https://github.com/wImao/lanix-e7-debian):
   ```
   microSD (FAT32)/
   └── linux/
       └── debian.img      (o debian_lanix_sd.img)
   ```
   Inserta la microSD y enciende la tablet: tras unos segundos arrancará Linux. Si quitas la tarjeta (o la carpeta `linux`), arrancará Android.

5. **Volver al `boot` original:** flashea tu respaldo `boot_original.img` en la partición `boot` con TWRP o RKDevTool, igual que en el paso 3.

## Compilar

`build.py` necesita, extraídos de **tu propio** `boot.img` de fábrica (no incluidos aquí):

```
stock/ramdisk.cpio   ramdisk de fábrica desempaquetado (formato cpio newc)
stock/kernel.bin     kernel de fábrica
stock/second.bin     recurso Rockchip (DTB + logos)
../boot.img          boot.img de fábrica (para la cabecera)
rd/sbin/busybox_hybrid   BusyBox estático ARM
```

Luego:

```sh
python3 build.py
```

## ⚠️ Advertencias y errores conocidos / por corregir

- **Respalda siempre tu `boot` original antes de flashear.**
- **Aún no hay menú táctil de selección al arrancar:** el arranque es automático después de la ventana de ~5 s (Linux si hay imagen válida, Android si no).
- **La microSD debe estar en FAT32:** el kernel de fábrica 4.4.103 no soporta **exFAT**.
- **La imagen debe ir dentro de la carpeta `linux/`** de la microSD; si la copias en la raíz, no se detecta.
- Si la batería o el puerto microUSB de la tablet fallan durante un flasheo, puede ser necesario recuperar la tablet por modo **Loader/Maskrom** con RKDevTool.
- Si Linux no arranca, revisa `lanix_boot.log` en la raíz de la microSD o en el almacenamiento interno.

## Proyectos relacionados

- [lanix-e7-debian](https://github.com/wImao/lanix-e7-debian) — Debian 12 para Lanix Ilium Pad E7 (SD)
- [lanix-e7-twrp](https://github.com/wImao/lanix-e7-twrp) — TWRP 8.1 para Lanix Ilium Pad E7
- [lanix-shell](https://github.com/wImao/lanix-shell) — launcher táctil para Debian en la Lanix E7
