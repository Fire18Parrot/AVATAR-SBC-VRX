# Third-party parts

## OSD font

`view/osd/BTFL_000.bmp`, the Betaflight OSD font of the HDZero goggles, from
[hdzero-goggle](https://github.com/hd-zero/hdzero-goggle) (`mkapp/app/resource/OSD/FC/BTFL_000.bmp`), unmodified, by
way of [kepyur](https://github.com/gilankpam/kepyur).

```
MIT License

Copyright (c) 2022 The HDZero Goggle Project

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Artosyn-Reverse-Engineering (MH1412)

`rx/tables.bin`, and the pilot, scrambler and bit-order constants and the rate-2/3 table in `rx/decoder.h`, come from or build on
[Artosyn-Reverse-Engineering](https://github.com/mh1412/Artosyn-Reverse-Engineering) by MH1412 (revision fdc98c3),
used with the author's permission. That repository has no general licence, and its own notice says that the AR8030 tables
were supplied by independent research without a separate redistribution licence.

## LDPC graph

The rate-1/2 WiMAX parity graph (in `rx/tables.bin`) is from `wimax_ldpc_lib` by William Myers, copyright 2018, MIT License,
by way of the repository above.

## Fonts

`view/fonts`: Exo 2 (italic) and Source Sans 3, SIL Open Font License 1.1. The licence texts are next to them.

## Changes to the AIC8800 driver

`driver/patch_driver.sh`, `patch_usb.py`, `aicmem.c` and `analog/driver.sh` change the Linux driver from
[radxa-pkg/aic8800](https://github.com/radxa-pkg/aic8800). The driver itself is not included; it comes with Radxa's system.

## The SD card image

The image in the releases is Radxa's Debian image [rsdk-r9](https://github.com/radxa-build/radxa-a733/releases/tag/rsdk-r9) with this
receiver added. Its parts keep their own licences (`/usr/share/doc` in the image); sources are at [Debian](https://sources.debian.org) and
[radxa-pkg](https://github.com/radxa-pkg). It contains the AIC8800D80 firmware and Allwinner's `libcedarc` unchanged, as Radxa ships them. We
found no separate licence for `libcedarc`. Rights holders who object: please open an issue, and we will take it down. The driver
`aic8800_fdrv.ko` in it is radxa-pkg/aic8800 changed by `driver/patch_driver.sh`, GPL-2.0; the copy in `/root/analog` is changed by `analog/driver.sh` as well.

## Not included in this repository

The firmware of the AIC8800D80, Allwinner's video libraries (`libcedarc`) and Radxa's 3D models. The pictures of the case show
a simplified rendering of the board made with Radxa's published model.
