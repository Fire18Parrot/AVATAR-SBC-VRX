# How the Radxa's own Wi-Fi chip became an Avatar receiver

The Radxa Cubie A7Z has a Quectel FCU760K module, which contains an **AIC8800D80**. It is an ordinary USB Wi-Fi chip. This page describes how to get raw radio samples out of it without a gap, how to send packets at exact times, and what goes wrong on the way.

How sure we are: **[M]** measured on one board. **[C]** read from firmware code. **[G]** a guess. Everything was done on 26 December 2026 with one Radxa (1 GB), one VTX, on a desk. All addresses belong to the firmware file with the SHA-256 in `chip/firmware.sha256` (`fm.bin` = `fmacfw_8800d80_u02.bin` from [radxa-pkg/aic8800](https://github.com/radxa-pkg/aic8800), commit d0b8883). With another version they will be wrong.

## 1. The chip
- [C] The processor inside is an ARM Cortex-M with FPU, little endian. The firmware is loaded at `0x120000`, vector table first. (Some notes on the internet say RISC-V. That is wrong for this chip.)
- [M] Messages from the driver give access to the chip's memory. Block write (`0x40b`), read (`0x400`) and block read (`0x423`) work. Single write (`0x402`) only echoes its arguments, which makes it a perfect place for own code: its handler's address lies at `0x159d40`.
- [M] Own code runs at `0x19f800`. A round trip takes 0.13 ms. See `chip/chip.py`.
- Clocks: `0x4032011c` counts at 240 MHz in step with the samples. The microsecond clock at `0x40501010` moves only every 15 us, so it is useless for exact timing. [M]
- Two watchdogs, `0x40103000` (16 s) and `0x40104000` (about 20 min). Whoever replaces the main loop must feed both, or the chip resets and the USB device vanishes after 16 s. [M]
- Free memory while the Wi-Fi part is quiet: `0x1a8000` to `0x1b8000` for buffers. [M]

## 2. Raw samples
The chip has a recorder meant for factory tests. The normal firmware contains it too.

| Register | Meaning |
|---|---|
| `0x40342000` | source of the samples: `00f10010` after the ADC, `11f10010` after DC removal, `22f10010` before the digital gain, `33f10010` after the notch filter, `44f10010` receiver data |
| `0x40342004` | `0x301` = 80 MS/s, `0x341` = 40, `0x361` = 20; +8 stops; `0x701` hangs the chip |
| `0x40342228` | bit 31 busy, low bits = last word written |
| `0x4034202c` | low bits select ADC (2) or DAC (1) |
| `0x40330800` | bits 0-3 channel width (0 = 20 MHz, 1 = 40, 2 = 80) |

- [M] The samples go round in a ring from `0x100000` to `0x11ffff`: 32768 words, I in bits 20-31, Q in bits 4-15, 12 bits each, signed.
- [M] **Use an early source.** The receiver's own data (`44f10010`) is altered by the Wi-Fi receiver: 0 of 14 video blocks readable. From the ADC side: 29 of 49 at the first try.
- [M] **Gapless:** in `0x40342004`, bit `0x100` gives the lower half of the ring to the recorder and `0x200` the upper half. With `0x261` the processor may read the lower half while the upper one records, with `0x161` the other way round. Reading a half that is being recorded can bring the whole board down.
- [M] **Out over USB:** 16 bits per sample are packed in 535 us per half of 819 us and sent with the chip's own USB controller (DWC2 at `0x40200000`, descriptor DMA). 20 MS/s x 16 bits = 40 MB/s; the link carries 44.9.
- [M] **Spikes:** at 20 MS/s the recorder keeps every fourth value. One of three possible starting moments (the 240 MHz counter modulo 3) gives full-scale spikes in about 75 % of the recordings, the others never. Which one changes with every chip reset. `chip4.c` looks for spikes, remembers the bad place and starts again.

## 3. Calling the VTX
The VTX sends only while it hears goggles. As in [AVATAR-OPENRF](https://github.com/Fire18Parrot/AVATAR-OPENRF), the call is a Wi-Fi packet (17,813 bytes, 40 MHz, MCS 7, short guard) whose waveform contains the goggles' beacon.

- [M] Packet descriptor magic `cafebabe`, rate table `badcab1e`, start with the address in `0x403281a8` and `0x1000` in `0x40328180`.
- [M] The scrambler must start from a known seed: `0x40330854` = `0x8f`.
- [M] Period: 7163.055 us = 1,719,133 cycles.
- [M] The chip's channel-busy check and random waiting delay the packet by up to 2 ms. `chip4.c` and `board/start4.py` turn both off, so **this receiver does not listen before it sends.** Know what that means where you live.
- [M] The recorder pauses for about 1 ms while the chip sends, so it is restarted after each beacon: 7 halves (5.7 ms), with the VTX's burst always in the same place.

## 4. Gain
- [M] The automatic gain jumps within a burst and spoils it. `chip4.c` writes one entry of the firmware's 5 GHz gain table into all places, so that the gain is fixed.
- [M] The wanted entry travels in the header of every beacon (`entry | shift << 8 | 0x10000`) and is applied while the recorder stands still. A separate message for it hung the chip.
- [M] The receiver takes the median level of 12 bursts and keeps it at 9 to 28 of 127. Over 50 s: 24,852 good blocks with automatic gain, 18,854 with a fixed one (one run each).

## 5. Decoding on eight small cores
139.6 bursts a second with 4 blocks each make 558 blocks a second. All eight cores decode.

| | one A76 core | one A55 core |
|---|---|---|
| decoder of the phone app, both receive paths | 30.8 ms | 94 ms |
| now, at full clock | 3.9 ms | 12.9 ms |

What helped: no NaN checks in complex products (`-ffast-math`), one receive path, a shorter resampling filter, folding the prefix search, remembering the row, and a simple equaliser first with the thorough one only after a failure. At a fixed 1.2 GHz an A55 needs 31 ms per block with one thread per core: 51 % of it is the equaliser, 19 % the resampler, 13 % the FFT, 8 % error correction.

- The crystal sits elsewhere after each power-up (20.8 kHz, then 47.5 kHz), so the search for the carrier must be wide until the first good block. A lock on the wrong step looks healthy (sync, good error values) and yields nothing. [M]

## 6. Picture
- [M] Hardware H.265 through Allwinner's `libvdecoder`: 2 ms per picture, 13 of 13 compared pictures identical to FFmpeg's.
- [M] **Library fault:** `libfbm` reserves 64 bytes for picture metadata, `libawh265` clears `0x6118` bytes there. That gives random wrong slices and crashes. `view/view.c` defines `cdc_malloc` itself and enlarges exactly that request; it must be linked with `-rdynamic`.
- [M] **A cut slice hangs the video engine** for every later program too, and so does a missing reference. So only complete slices go in, and decoding starts only at a key picture. If it hangs: `rmmod sunxi_ve; modprobe sunxi-ve`.
- [M] The engine's driver does not give memory back when a program is killed with `kill -9` (17 MB each time).
- [M] This VTX sends a key picture (NAL type 19) about every 17 pictures.
- [M] From the radio burst to the end of the plane change: about 60 ms at best, 70 to 107 in later runs; the display's own delay is not included.

## 7. What brings the board down
- A chip program that sends samples nobody reads floods the vendor's driver, and the board hangs. Open `/dev/aicraw` first. `chip4.c` goes quiet 1 s after the last beacon from the host.
- The vendor's driver crashes when a normal Wi-Fi packet arrives while the interface is being set up. The patch throws received packets away (`wifirx=1` brings them back).
- After a crash the board may come up in FEL mode (it does not find the SD card) and needs its plug pulled.
- Twice the board died about 6 s after a fast chip reset at full clock. With slow steps and a 1.2 GHz limit (`board/stepstart.sh`) it went through 3 of 3 times. Cause open: supply or driver.

## 8. Heat
With a small heat sink and no fan, at a 1.2 GHz limit [M]:

| after | blocks per second (of 558) | temperature |
|---|---|---|
| the start | 525-548 | 56-65 °C |
| 100 s | 402 | 74 °C |
| 3 min | 323 | 77 °C |

The kernel slows the processor down from 60 °C on. Moving that point to 80 °C gained about a minute, with the chip at 91 to 94 °C: not worth it. The answer is a fan and a lighter decoder.

## 9. Binding on the board
The link packets and the binding packets are calculated on the board: one takes 2 ms on a fast core and 6.7 ms on a slow one, and one is needed every 7.16 ms, so that thread stays on the fast cores.

A VTX that already knows the ID does not restart in the middle of the sequence. When the board went back to searching without a pause, it could not read a single block for 21 s, although strong signals kept arriving. With 3 s of silence first, the VTX answers at once. Our guess at the reason: the VTX holds on to the old link as long as it hears any call. With that pause the sequence ended after 16.5 s, and the normal picture was back about 5 s later. Reading the answer took under two seconds each time.

With the VTX's bind button pressed, the VTX reports bind mode, restarts in the middle as expected, and the sequence took 9.0 s.

## 10. Open
Endurance, recovery after a hang, other channels, binding other VTXs, range, the HDMI connector (so far USB-C), real flight controller OSD on this board, wired buttons, output power.
