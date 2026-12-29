# Image for the SD card

`make.sh` puts the receiver into Radxa's original image, on any Linux PC, without root, in under a minute. It checks that the image is the right one and compares every file afterwards.

```
image/make.sh radxa-a733_trixie_cli_r9.output_512.img.xz FILES.tar OUT.img
```
- The original: [Radxa's release r9](https://github.com/radxa-build/radxa-a733/releases/tag/rsdk-r9)
- `FILES.tar`: the receiver's files, made with `collect.sh` on a board where it runs. `make.sh` refuses the file if IDs, keys or recordings are in it.

**The finished image has not been started from a card yet.** Tested: the boot loader is identical to the original; the image's system went through its first start isolated on our board (accounts, SSH, services), without access to radio and display. The same receiver files and services run on ours, started automatically.

## What the image does differently
- The receiver starts by itself. Without a bound VTX it shows the menu and sends nothing. **With a bound VTX it calls it every time the board gets power.** If you gave the board the ID of your real goggles, keep those off.
- No Wi-Fi and no Bluetooth: the chip is the receiver's radio. The board is reached over its USB-C power port: it is `10.55.0.1`, user `radxa`, password `radxa` as in the original image. Change it with `passwd`.
- The files on the card are shared on the USB cable's network, without a password (`avatar-files.service`, `avatar-files.conf`). `systemctl disable --now avatar-files` switches that off.
- A boot screen (`boot/`, a Plymouth theme). It is added to the end of the start file `/boot/initrd.img-*`; the original part stays as it is. The kernel option `plymouth.ignore-serial-consoles` is needed because the serial console would switch it off.
- Analog mode is in the image too (Settings, Video system). It starts in Avatar mode.
- SSH stays on. (The original switches it off at the first start when a display is connected.) The second account `rock` is not made.
- Every board makes its own goggles ID and, as with the original, its own SSH keys at the first start.
- No text console on the display. `systemctl disable --now avatar-vrx` stops the receiver.
