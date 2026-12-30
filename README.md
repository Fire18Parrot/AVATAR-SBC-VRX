# AVATAR-SBC-VRX

**A Radxa Cubie A7Z as a stand-alone receiver for Walksnail Avatar and analog video.** The Wi-Fi chip on the board does the radio. No USB adapter, no phone, no PC. The picture comes out of USB-C with a menu, an overlay and the flight controller's OSD on top.

[Website](https://fire18parrot.github.io/AVATAR-SBC-VRX/) | [SD card image (test version)](https://github.com/Fire18Parrot/AVATAR-SBC-VRX/releases/tag/v0.5.0-test6) | [How the radio works](docs/RESEARCH.md) | [Build it](docs/BUILD.md) | [Buttons, fan and case](docs/HARDWARE.md) | Sister project: [AVATAR-OPENRF](https://github.com/Fire18Parrot/AVATAR-OPENRF) for Android and Linux PCs

![The menu over a painted landscape](docs/img/ui-status.webp)

*The menu as the program draws it. The landscape is painted and the values are examples.*

## Where it stands
An early version, tested with one board and one VTX. Avatar mode has been flown: the link held well for most of the flight, until conditions where the real goggles struggle too. VTX and receiver also ran for 8 hours without a problem. **Use it at your own risk.** There is an [SD card image to try](https://github.com/Fire18Parrot/AVATAR-SBC-VRX/releases/tag/v0.5.0-test6); it has not been started from a flashed card yet.

| Works | Not yet |
|---|---|
| Calling the VTX and receiving, on 5735, 5770, 5805 and 5839 MHz, and as extras 5695, 5700, 5745 and 5878 MHz (Transmission, Channel; check which of them you may use where you live; no picture for about 30 s while it changes) | Tested on the desk with one VTX. Binding on another channel than 5839 is not tested |
| Binding, with the VTX's bind button; can be started from the menu | Tested with one VTX only |
| About 100 pictures/s decoded in hardware, 1280x720 | 50 °C in the closed case with the fan running (one reading); without a fan in the case not tested |
| Output over USB-C (DisplayPort), 1080p60 | The micro HDMI connector is untested |
| About 20 ms from the radio burst to the display output | The display's own delay is not measured |
| Picture comes back by itself after the VTX was off (tested once) | |
| Up to 8, 16 or 24 Mbit/s of video ("10, 20, 30 Mbps" in the menu), chosen by signal quality or by hand | The highest needs a strong signal. The VTX gives no more in a 20 MHz channel; [40 MHz does not work yet](docs/RESEARCH.md) |
| Transmit power in the menu, 1 to 32 mW, and the VTX's own power and standby. What is allowed depends on where you live | Not measured with an instrument. Used once at the highest step, with the VTX set to 500 mW: up to about 10 m were tried |
| The video over the USB network too: `http://10.55.0.1:8080` | |
| The whole display on a PC, with menu and OSD, also without a monitor on the board: `python3 tools/preview.py` (needs mpv; arrows, Enter and Backspace work the menu) | |
| The files on the card over the USB cable: `smb://10.55.0.1` in the file manager (Windows: `\\10.55.0.1`). `avatar` has the recordings, `card` is the whole card, read only. No password, only on the cable | Windows and Mac are untested. Newer Windows versions may refuse a share without a password |
| Analog video, 40 channels (Settings, Video system: Analog; band and channel under Transmission) | NTSC in colour, tested on the desk with two transmitters (5658 and 5917 MHz). PAL is written, not tested. No range test yet. A strong transmitter nearby also shows on other channels |
| Recording and album in analog mode (H.265 480p, 60 pictures/s, 8 Mbit/s, by the hardware encoder). Avatar and analog recordings play in both modes | Tested with NTSC and recordings under a minute |
| Phone viewer over the USB cable (`android/`), with menu and OSD | Works on one phone (Xiaomi, Android 14) |
| Boot screen until the menu is there | Seen on a simulated monitor only |
| Menu, overlay, OSD test picture, recording and playback | OSD from a real flight controller is untested here |
| The board's LED shows [what the receiver is doing](docs/HARDWARE.md#status-led) | |
| Software for seven buttons, or a camera's OSD joystick | Nobody has pressed a real button yet |
| | The case has been printed and used with the board and fan inside; some sizes for the goggles are estimates |
| | Range and output power are not measured |

## This transmits
The VTX sends video only while it hears goggles, so the board imitates them. It sends about 140 short 40 MHz wide packets a second around 5830 MHz and **does not check first whether the channel is free**. Check what is allowed where you live. Use it only with your own VTX, with its antenna on and a fan running, and with your goggles off.

In analog mode it only receives.

It also replaces the driver and runs its own code inside the Wi-Fi chip. The board crashed several times during development. Normal Wi-Fi does not work meanwhile.

## What is in here
| Folder | |
|---|---|
| `chip/` | the program that runs inside the AIC8800D80: gapless samples, exactly timed calls, gain and power from the host |
| `driver/` | changes to the chip's Linux driver: `/dev/aicmem`, `/dev/aicraw` |
| `rx/` | the receiver: decoder, repair of lost blocks, automatic gain and rate, recordings, network video |
| `view/` | hardware H.265, display output, menu, overlay, OSD, buttons |
| `board/` | start scripts |
| `analog/` | analog mode: chip program that only receives, decoder, recording |
| `android/` | phone viewer |
| `tools/` | preview on a PC |
| `boot/` | boot screen |
| `image/` | builder for the SD card image, autostart |
| `case/` | printable case that hangs on the front of the goggles (made for the Skyzone SKY04O Pro) |

![The case opened](docs/img/case-open.webp)

## Thank you, MH1412
The video decoder builds on [MH1412's Artosyn reverse engineering](https://github.com/mh1412/Artosyn-Reverse-Engineering).[^1]

[^1]: The decoder tables and the pilot, scrambler and bit-order constants come from or build on that work and are used with the author's permission. That repository has no general licence. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Licence
Our code: GPL-2.0, see [LICENSE](LICENSE). Exceptions are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The Wi-Fi chip's firmware and Allwinner's video libraries are **not** in this repository; they come with Radxa's system, and so they are in the SD card image. Not connected with Caddx, Walksnail, Artosyn, Radxa, Quectel, AICSemi or Skyzone. Written with Claude (Anthropic).
