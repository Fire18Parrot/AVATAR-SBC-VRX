# Build it

For people who are comfortable with a Linux board that sometimes crashes. These steps describe how our board was set up. **Nobody has followed them from a blank card yet**, so please open an issue where they fail.

## You need
- Radxa Cubie A7Z (ours has 1 GB) with the FCU760K Wi-Fi module and an antenna on it, a heat sink and, really, a fan
- Radxa's Debian 13 image; ours was r9, with kernel 6.6.98-8-aw2511 and its headers (`linux-headers-radxa-a733`)
- a Linux PC with the Android NDK 28.2.13676358 (compiler for the receiver), `g++` and, only to change the chip program, `arm-none-eabi-gcc`
- your own Avatar VTX

The addresses in the chip belong to one firmware version. Compare first, or the chip will crash:
```
sha256sum /usr/lib/firmware/aic8800_fw/USB/aic8800D80/fmacfw_8800d80_u02.bin   # must match fm.bin in chip/firmware.sha256
```

## 1. On the PC
```
NDK=/path/to/android-ndk rx/build.sh
NDK=/path/to/android-ndk analog/build.sh
```

## 2. Copy to the board
Everything runs as root from `/root`.

| From | To |
|---|---|
| `board/*`, `chip/chip.py`, `chip/chip7.bin`, `driver/*`, `rx/rx`, `rx/tables.bin` | `/root/` |
| `view/`, with `shared.h` one level above it | `/root/hw/`, `/root/shared.h` |
| `analog/ana`, `analog/achip.bin`, `analog/chan.sh`, `analog/driver.sh`, `analog/vcodec.c` | `/root/analog/` |
| `view/fonts`, `view/osd` | `/root/vrx/fonts`, `/root/vrx/osd` |

Also `mkdir -p /root/vrx/rec`.

## 3. The driver, on the board
```
mkdir -p /root/aic && cp -r /usr/src/aic8800-usb*/USB/driver_fw/drivers/aic8800 /root/aic/
/root/patch_driver.sh                              # changes the copy, not the installed driver
make -C /lib/modules/$(uname -r)/build M=/root/wifireset
/root/analog/driver.sh                             # a second copy for analog mode, tunable to any 5 GHz frequency
printf 'blacklist aic8800_fdrv\nblacklist aic8800_fdrv_usb\nblacklist aic_btusb\nblacklist aic_btusb_usb\n' > /etc/modprobe.d/avatar-raw.conf
```
After a restart the board has no Wi-Fi: use USB networking or a serial console. Deleting `avatar-raw.conf` and restarting brings Wi-Fi back.

## 4. The screen program, on the board
```
apt install gcc pkg-config libcedarc-dev libdrm-dev libcairo2-dev libfreetype-dev
/root/hw/build.sh
cd /root/analog && gcc -O2 -w vcodec.c -o vcodec -lvencoder -lvdecoder -lMemAdapter -lVE -lvideoengine -lpthread -ldl   # recording in analog mode
```
The code compiles on our board, but there with the cairo, freetype and drm headers unpacked into a folder. This form with installed packages is untested. `-rdynamic` must stay: the program corrects a fault in Allwinner's library through it (see [RESEARCH.md](RESEARCH.md), section 6).

## 5. Start
Goggles off. VTX on, with antenna and fan. Display on the USB-C port that carries DisplayPort.
```
/root/vrx.sh          # logs: /dev/shm/step.log, rx.log, view.log
```
Without buttons, the menu can be operated with `echo -n KEY > /dev/shm/avkeys`: `u d l r` directions, `o` press, `b` back, `R` record.

Start with the board: copy `image/avatar-vrx.service` to `/etc/systemd/system/`, then `systemctl mask kmsconvt@tty1; systemctl enable avatar-vrx`. How to make a whole SD card image: [image/README.md](../image/README.md).

## 6. Bind the VTX
Menu, Transmission, "Bind an air unit". When the menu asks for it, press the bind button on the VTX.

![Binding](img/ui-bind.webp)

The board makes up its own goggles ID at the first start and keeps it, together with the VTX's, in `/root/vrx/link`. Keep that file to yourself. To take over the place of goggles that are bound already, write both IDs into it instead, 8 hex digits each: `GOGGLES VTX`. The Android app of [AVATAR-OPENRF](https://github.com/Fire18Parrot/AVATAR-OPENRF) shows them. Then keep those goggles off while the board runs.

**Tested so far:** with one VTX, once with its bind button (9 seconds) and several times without. That VTX had been bound to the same ID before; a VTX that has never seen the board has not been tried. Expect to have to bind your goggles again afterwards.

## 7. Record (DVR)
- **Start and stop:** quick bar, "Record", or the record button (pin 12, not tried with a real button), or `echo -n R > /dev/shm/avkeys`.
- **Automatically:** switch on "Record on signal" in the camera settings.
- **Watch:** menu, Album.
- **Copy to a PC:** the files are in `/root/vrx/rec`, one `.mkv` per recording, named by date and time. The board's clock can be wrong without a network.

The video is stored exactly as the VTX sent it (H.265, 720p), without converting it, so menu, overlay and OSD are not in it. Old recordings are not deleted automatically: watch the free space on the card.

In analog mode the hardware encoder makes H.265 480p at 60 pictures/s and about 8 Mbit/s. Both kinds of recordings play in both modes.

## 8. Analog video
Menu, Settings, "Video system": Analog. The receiver restarts, which takes 6 to 16 seconds. Band and channel are then under Transmission; a change takes about 9 seconds, because the radio chip has to be reset for it. In this mode the board only receives. NTSC is tested, PAL is not.

## 9. Watch on a phone or PC
- **Phone:** `vrxview.apk` from the [release](https://github.com/Fire18Parrot/AVATAR-SBC-VRX/releases), or build it with `ANDROID_SDK=/path/to/sdk android/build.sh`. Plug the board's USB-C power port into the phone. The phone powers the board then, and not every phone gives enough. Tested on one phone.
- **PC:** `python3 tools/preview.py` (needs mpv).

Both show the whole display with menu and OSD, and can work the menu.

## When it goes wrong
- **The board disappears:** pull its plug for a few seconds.
- **The picture stops for a moment and comes back:** the video engine crashed and was restarted automatically. If it stays away: `rmmod sunxi_ve; modprobe sunxi-ve`, then start again.
- **Few good blocks after some minutes:** heat. Look at `/sys/class/thermal/thermal_zone0/temp`.
