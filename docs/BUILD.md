# Build it

For people who are comfortable with a Linux board that sometimes crashes. These steps describe how our board was set up. **Nobody has followed them from a blank card yet**, so please open an issue where they fail.

## You need
- Radxa Cubie A7Z (ours has 1 GB) with the FCU760K Wi-Fi module and an antenna on it, a heat sink and, really, a fan
- Radxa's Debian 13 image; ours was r9, with kernel 6.6.98-8-aw2511 and its headers (`linux-headers-radxa-a733`)
- a Linux PC with the Android NDK 28.2.13676358 (compiler for the receiver), `g++` and, only to change the chip program, `arm-none-eabi-gcc`
- your own Avatar VTX, and the IDs of your goggles and VTX (8 hex digits each; the Android app of [AVATAR-OPENRF](https://github.com/Fire18Parrot/AVATAR-OPENRF) shows them)

The addresses in the chip belong to one firmware version. Compare first, or the chip will crash:
```
sha256sum /usr/lib/firmware/aic8800_fw/USB/aic8800D80/fmacfw_8800d80_u02.bin   # must match fm.bin in chip/firmware.sha256
```

## 1. On the PC
```
NDK=/path/to/android-ndk rx/build.sh
rx/make_beacons.sh GOGGLES_ID VTX_ID link.pkt      # keep link.pkt to yourself: it contains your IDs
```

## 2. Copy to the board
Everything runs as root from `/root`.

| From | To |
|---|---|
| `board/*`, `chip/chip.py`, `chip/chip4.bin`, `driver/*`, `rx/rx`, `rx/tables.bin`, `link.pkt` | `/root/` |
| `view/`, with `shared.h` one level above it | `/root/hw/`, `/root/shared.h` |
| `view/fonts`, `view/osd` | `/root/vrx/fonts`, `/root/vrx/osd` |

Also `mkdir -p /root/vrx/rec`.

## 3. The driver, on the board
```
mkdir -p /root/aic && cp -r /usr/src/aic8800-usb*/USB/driver_fw/drivers/aic8800 /root/aic/
/root/patch_driver.sh                              # changes the copy, not the installed driver
make -C /lib/modules/$(uname -r)/build M=/root/wifireset
printf 'blacklist aic8800_fdrv\nblacklist aic8800_fdrv_usb\nblacklist aic_btusb\nblacklist aic_btusb_usb\n' > /etc/modprobe.d/avatar-raw.conf
```
After a restart the board has no Wi-Fi: use USB networking or a serial console. Deleting `avatar-raw.conf` and restarting brings Wi-Fi back.

## 4. The screen program, on the board
```
apt install gcc pkg-config libcedarc-dev libdrm-dev libcairo2-dev libfreetype-dev
/root/hw/build.sh
```
The code compiles on our board, but there with the cairo, freetype and drm headers unpacked into a folder. This form with installed packages is untested. `-rdynamic` must stay: the program corrects a fault in Allwinner's library through it (see [RESEARCH.md](RESEARCH.md), section 6).

## 5. Start
Goggles off. VTX on, with antenna and fan. Display on the USB-C port that carries DisplayPort.
```
/root/vrx.sh          # logs: /dev/shm/step.log, rx.log, view.log
```
Without buttons, the menu can be operated with `echo -n KEY > /dev/shm/avkeys`: `u d l r` directions, `o` press, `b` back, `R` record.

## When it goes wrong
- **The board disappears:** pull its plug for a few seconds.
- **The video engine hangs:** `rmmod sunxi_ve; modprobe sunxi-ve`.
- **Few good blocks after some minutes:** heat. Look at `/sys/class/thermal/thermal_zone0/temp`.
