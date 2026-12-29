# How the Radxa's own Wi-Fi chip became an Avatar receiver

The Radxa Cubie A7Z has a Quectel FCU760K module, which contains an **AIC8800D80**. It is an ordinary USB Wi-Fi chip. This page describes how to get raw radio samples out of it without a gap, how to send packets at exact times, and what goes wrong on the way.

How sure we are: **[M]** measured on one board. **[C]** read from firmware code. **[G]** a guess. Everything was done on 26 and 27 December 2026 with one Radxa (1 GB), one VTX, on a desk. All addresses belong to the firmware file with the SHA-256 in `chip/firmware.sha256` (`fm.bin` = `fmacfw_8800d80_u02.bin` from [radxa-pkg/aic8800](https://github.com/radxa-pkg/aic8800), commit d0b8883). With another version they will be wrong.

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
- [M] **Spikes:** at 20 MS/s the recorder keeps every fourth value. One of three possible starting moments (the 240 MHz counter modulo 3) gives full-scale spikes in about 75 % of the recordings, the others never. Which one changes with every chip reset. `chip7.c` remembers the bad places and avoids them. The place read from the counter is wrong once in about 500 starts, though, and then the whole burst is lost: 10 to 60 pictures. So the program also looks at samples 800 to 1400 of every recording and starts again at once if it finds spikes; the burst comes later. (The processor sees that half only while it is handed over, `0x261`; what the recorder writes meanwhile is lost.) Before: 8 to 10 lost bursts in 40 s. After: about one in 35 s in a short test; those that remain mostly have spikes that begin in the middle. Removing the spikes in software does not help, the samples between them are wrong too.
- [M] **Two sampling moments:** in about half of the bursts some samples are taken 6.25 ns late, in the pattern `frac(84 n / 125 + p) < w`. That costs up to 7 dB of signal quality. The video leaves about 1 MHz of the 20 MHz empty, and the fault moves copies of the video into that gap, so `p` and `w` can be read off without knowing the data. `rx/retime8.h` moves the samples back. Corrected blocks read 0.7 dB worse than clean ones.

## 3. Calling the VTX
The VTX sends only while it hears goggles. As in [AVATAR-OPENRF](https://github.com/Fire18Parrot/AVATAR-OPENRF), the call is a Wi-Fi packet (17,813 bytes, 40 MHz, MCS 7, short guard) whose waveform contains the goggles' beacon.

- [M] Packet descriptor magic `cafebabe`, rate table `badcab1e`, start with the address in `0x403281a8` and `0x1000` in `0x40328180`.
- [M] The scrambler must start from a known seed: `0x40330854` = `0x8f`.
- [M] Period: 7163.055 us = 1,719,133 cycles.
- [M] The chip's channel-busy check and random waiting delay the packet by up to 2 ms. `chip7.c` and `board/start7.py` turn both off, so **this receiver does not listen before it sends.** Know what that means where you live.
- [M] The recorder pauses for about 1 ms while the chip sends, so it is restarted after each beacon: 7 halves (5.7 ms), with the VTX's burst always in the same place.
- [M] **Transmit power:** the power word in the packet's rate table is in dBm. The menu offers 1, 2, 3, 6, 13, 25 and 32 mW (0 to 15 dBm) at the antenna socket, set to 6 mW. 15 dBm is what the chip maker's own table allows for this kind of packet. 15 dBm was used in one test (up to about 10 m were tried), 14 dBm not yet; neither was measured. The VTX reports its own receive gain, and that falls by 12 steps when we go from 0 to 11 dBm, so the power really arrives. On the desk its signal quality did not change. What it does for range is not measured.

## 4. Gain
- [M] The automatic gain jumps within a burst and spoils it. `chip7.c` writes one entry of the firmware's 5 GHz gain table into all places, so that the gain is fixed.
- [M] The wanted entry travels in the header of every beacon (`entry | shift << 8 | 0x10000`) and is applied while the recorder stands still. A separate message for it hung the chip.
- [M] The receiver takes the median level of 12 bursts and keeps it at 16 to 42 of 127 (the numbers that follow are from an earlier version with 9 to 28). Over 50 s: 24,852 good blocks with automatic gain, 18,854 with a fixed one (one run each).

## 5. Decoding on eight small cores
139.6 bursts a second with 4 blocks each make 558 blocks a second. All eight cores can decode; the two fast ones do most of it.

| | one A76 core | one A55 core |
|---|---|---|
| decoder of the phone app, both receive paths | 30.8 ms | 94 ms |
| first version for this board, at full clock | 3.9 ms | 12.9 ms |
| the same at 1.2 GHz | 6.0 ms | 18.7 ms |
| 0.1.1, at 1.2 GHz | 2.6 ms | 8.8 ms |
| 0.2.0 (whole-block equaliser), 16QAM | 2.8 ms | 8.9 ms |
| 0.2.0, 64QAM | 3.4 ms | 11.0 ms |

What helped: no NaN checks in complex products (`-ffast-math`), one receive path, a shorter resampling filter, folding the prefix search, remembering the row, and a simple equaliser first with the thorough one only after a failure. 

The second round, on a recording of 60 bursts, with identical output data [M]:
- **Aim the window.** The burst hardly moves, so the last good block tells where the next one's 12 symbols are. Before, the window started about four symbols early and mostly missed the last one. Now 225 of 240 blocks have all 12 (before: 28), and error correction needs 1.1 rounds instead of 1.9.
- **Resample with 8-bit dot products** (`sdot`), the frequency shift inside the taps, four groups at once: 5.8 to 1.6 ms on an A55. The rounding error is at -35 dB.
- Radix-4 FFT with real and imaginary parts apart, one table for the carrier error; an equaliser on the full carrier grid; a closed formula for QPSK soft bits.
- With noise added until most blocks fail, the new version reads as many blocks as the old one or slightly more (199 against 197, 152 against 149, 78 against 76 of 240).

The third round (0.2.0) was about weak signals and higher rates [M]:
- **One equaliser for the whole block.** The channel is estimated from the pilots of all 12 symbols together. The phase step per symbol, the drift of the clock and the strength of each symbol are measured first; the VTX's strength can jump by 4 dB within a burst.
- **The VTX's amplifier bends the signal.** The inverse, `x (1 + a|x|^2 + b|x|^4)`, is applied before demodulation.
- Better factors in the error correction, and a second try at the measured start of the burst, which can lie up to 6500 samples early.
- Needed signal to noise ratio in 20 MHz for nearly all blocks, from recordings with noise added: **QPSK 2.5 dB, 16QAM 8.5 dB, 64QAM 16 dB.** In the same test the earlier version (first try only) read no QPSK block at 5 dB.
- No false data: nothing accepted in 114,000 blocks of noise. Of deliberately damaged bursts 421 blocks were accepted, and every one was identical to the undamaged data.

**Rate control.** The receiver asks the VTX for QPSK, 16QAM or 64QAM (steps 2, 3 and 4) by the signal quality of the pilots, and steps down at once on heavy losses, or after 5 s of small ones. In a 48-minute run it went to 64QAM too early: 1.5 % of the blocks were lost there and 4 % of the pictures were missing. With higher limits, 20 minutes at 16QAM: 0.5 % of the pictures missing, no step changes. With a better antenna (reading 19.3) it chose 64QAM by itself, and 508 s at 64QAM gave 557.8 of 558 blocks per second, 0.2 % of the pictures missing and 23 Mbit/s of video. 64QAM ran live at 550 to 560 of 558 blocks per second (26 Mbit/s of video) at close range.

**Hiccups (0.3.0).** One or two bursts (4 to 10 blocks) are lost every now and then even with a strong signal; we do not know why. Until 0.3.0 the rate control took each of these for a bad link and stepped down: 69 times in 30 minutes, 210 seconds of them below 64QAM. Now, when the signal is well above the limit, blocks must still be missing 60 ms later. Old and new rule by turns on the same desk [M]:

| rule | signal | blocks lost per 1000 | steps down | time in 64QAM | pictures per 5 s |
|---|---|---|---|---|---|
| old | 18.8 | 2.2 | 27 | 34 of 213 s | 497.3 |
| new | 18.8 | 3.2 | 3 | 209 of 214 s | 497.5 |
| old | 19.5 | 0.4 | 2 | 211 of 214 s | 499.4 |
| new | 19.5 | 0.3 | 0 | 213 of 213 s | 499.4 |

**Step 5 (0.3.0) is readable but slower.** It is 64QAM with the rate 2/3 code (WiMAX 2/3A; the tables come from MH1412's AR8030 work). The radio carries a third more, yet the video gets smaller: 18 to 19 Mbit/s, against 23 in step 4 (30 s runs) [M]. The reason is in the VTX: its own table (firmware 39.44.18, 720p100, 20 MHz) sets the encoder to 1.8, 4, 8, 16, 24 and 20 Mbit/s for steps 0 to 5, and has no step 6. In six minutes at step 5, 61 seconds had losses. So automatic stops at step 4, and the menu does not offer step 5. The "10, 20, 30 Mbps" in the menu are round numbers for the radio; the video gets up to 8, 16 and 24.

**40 MHz: tried, no video.** The same table allows 35.8 Mbit/s in a 40 MHz channel [M]. What we found:
- The VTX changes its bandwidth when the beacon asks for it, but only at the next call after a pause [M].
- Its signal is then the 20 MHz one at twice the speed, and our decoder locks on it [M].
- The chip can deliver it: 40 MS/s with 5 bits per value, packed in time. The USB link still loses 6 to 7 % [M].
- After it has locked at 40 MHz the VTX no longer hears our beacons, sends only its slow answers and lets go after 2.0 s [M]. The beacon's time, rhythm, clock and frequency are not the reason. Perhaps it expects the beacon at twice the speed too [guess].

So 24 Mbit/s of video is the end for a 20 MHz channel. That limit is the VTX's, not the board's.

**Who decodes what.** Blocks of a burst arrive 1.2 ms apart. If every core takes the next block, the last one often lands on a slow core. Now the fast cores always take the oldest block, and a slow one helps only when three are waiting or one has waited for 4 ms: 6 ms less delay, and the board runs 2 to 3 K cooler.

- The crystal sits elsewhere after each power-up (20.8 kHz, then 47.5 kHz), so the search for the carrier must be wide until the first good block. A lock on the wrong step looks healthy (sync, good error values) and yields nothing. [M]

## 6. Picture
- [M] Hardware H.265 through Allwinner's `libvdecoder`: 2 ms per picture, 13 of 13 compared pictures identical to FFmpeg's.
- [M] **Library fault:** `libfbm` reserves 64 bytes for picture metadata, `libawh265` clears `0x6118` bytes there. That gives random wrong slices and crashes. `view/view.c` defines `cdc_malloc` itself and enlarges exactly that request; it must be linked with `-rdynamic`.
- [M] **A cut slice hangs the video engine** for every later program too, and so does a missing reference. So only complete slices go in, decoding starts only at a key picture, and a key picture with lost rows is left out together with what follows, up to the next one (about 0.2 s). If it hangs: `rmmod sunxi_ve; modprobe sunxi-ve`.
- [M] **A cut parameter set hangs it as well.** Our repair stage took every block under 6720 bytes for the last one of a picture, but with QPSK a full block has 2240. Parameter sets that crossed a block boundary were cut in two, and the next key picture crashed the engine about once a minute. After the fix: none in a 4-minute run (22,998 of 23,000 pictures decoded, 0 damaged), but **two in a 43-minute run** (248,507 of 248,511 decoded, 43 damaged). The cause was the next point.
- [M] **Two half slices joined together hang it too.** The VTX numbers its blocks with 8 bits only, so the count goes round about every half second. After a reception gap of more than half a round, our sorting took the new blocks for old ones and dropped them until the number happened to fit again: block 51 was then joined to block 52 of the *next* round. The same 2.5 MB of video brought the same error and then the hang every time it was played to the engine. Now a gap of more than 30 bursts (0.2 s) or 0.4 s starts afresh with the next key picture. The recording that contained the crash, with 100 extra gaps: 20 wrong slices and a hang before, none in 8,664 pictures after.
- If it hangs all the same, `view` ends after 1.2 s, `rx` reloads the driver and starts it again.
- [M] The engine's driver does not give memory back when a program is killed with `kill -9` (17 MB each time).
- [M] This VTX sends a key picture (NAL type 19) about every 17 pictures.
- [M] **The engine waits for the start of the next picture** before it gives one out. An access unit delimiter (`00000001 460150`) sent right after each picture, and asking again for up to 9 ms, brought its delay from 18.4 to 3.0 ms.
- [M] The VTX sends 100 pictures a second, the screen shows 60. `view` takes the newest picture 4.5 ms before each refresh.
- [M] From the radio burst to the end of the plane change: **20 ms** (0.1.1: 51 to 57, the first version 60 to 107); the display's own delay, and the VTX's, are not included.
- [M] The same video goes out over the USB network: `http://10.55.0.1:8080/live.ts` (MPEG-TS) and `/live.h265`. 1192 pictures in 11.9 s, and the picture on the board's own screen is not disturbed.

## 7. What brings the board down
- A chip program that sends samples nobody reads floods the vendor's driver, and the board hangs. Open `/dev/aicraw` first. `chip7.c` goes quiet 1 s after the last beacon from the host.
- The vendor's driver crashes when a normal Wi-Fi packet arrives while the interface is being set up. The patch throws received packets away (`wifirx=1` brings them back).
- After a crash the board may come up in FEL mode (it does not find the SD card) and needs its plug pulled.
- Twice the board died about 6 s after a fast chip reset at full clock. With slow steps and a 1.2 GHz limit (`board/stepstart.sh`) it went through 3 of 3 times. Cause open: supply or driver.

## 8. Heat
With a small heat sink and no fan, at a 1.2 GHz limit [M]:

| version 0.1.1, after | blocks per second (of 558) | processor load | temperature |
|---|---|---|---|
| 10 s | 552 | 56 % | 50 °C |
| 2 min | 547 | 55 % | 60 °C |
| 4 min | 550 | 56 % | 63-65 °C |

It was still warming very slowly at the end. A later run of 43 minutes on the open desk ended at 69 °C, with five-minute averages of 546 to 553 blocks per second (514 in the one in which the VTX was switched off and on). The first decoder, for comparison:

| after | blocks per second (of 558) | temperature |
|---|---|---|
| the start | 525-548 | 56-65 °C |
| 100 s | 402 | 74 °C |
| 3 min | 323 | 77 °C |

Version 0.2.0 ran 48 minutes on the open desk without a restart, at 60 °C or less. The board has a small fan now, and we did not note whether it was already fitted for that run, so do not compare this with the table above.

The kernel slows the processor down from 60 °C on. Moving that point to 80 °C gained about a minute, with the chip at 91 to 94 °C: not worth it. The answer was the lighter decoder. In a closed case it will still need the fan.

## 9. Binding on the board
The link packets and the binding packets are calculated on the board: one takes 2 ms on a fast core and 6.7 ms on a slow one, and one is needed every 7.16 ms, so that thread stays on the fast cores.

A VTX that already knows the ID does not restart in the middle of the sequence. When the board went back to searching without a pause, it could not read a single block for 21 s, although strong signals kept arriving. With 3 s of silence first, the VTX answers at once. Our guess at the reason: the VTX holds on to the old link as long as it hears any call. With that pause the sequence ended after 16.5 s, and the normal picture was back about 5 s later. Reading the answer took under two seconds each time.

With the VTX's bind button pressed, the VTX reports bind mode, restarts in the middle as expected, and the sequence took 9.0 s.

## 10. When the VTX goes away
[M] Tested once, by switching the VTX off and on during a run. There were 20 s without a readable block, including the VTX's own start. The receiver pauses its calls and begins again every 4 s. About 3 s after the VTX's signal was back, video ran at the full rate again.

## 11. Analog video
The same samples, another program: `analog/achip.c` records without end and sends nothing. `analog/dec.h` turns them into pictures.

- [M] Analog video is FM. On our transmitter the sync tip lies at -3.0 MHz and blanking at -1.2 MHz. No de-emphasis was needed. After the FM demodulator, a loop follows the line frequency, and the NTSC colour carrier is locked line by line. Each field becomes one 720x480 picture, 60 a second.
- [M] Load: about 67 % of one A76 core at 1.2 GHz.
- [M] **Tuning:** the driver's channel list has too few channels. A list with 39 entries crashed the board while the driver was loading. So there is a second copy of the driver with one free entry, set when it is loaded (`avmhz`). That needs a chip reset, about 9 s per change.
- [M] A strong transmitter also shows on channels nearby: 5658 MHz was visible on 5695 and 5732. It fits the recorder keeping every fourth sample of 80 MS/s without a filter. The transmitter was right next to the antenna, though, so leakage is possible as well.
- [M] **Delay:** the viewer asks for each picture and gets only the newest. From the radio to the player it was 12 to 46 ms on a PC and about 30 ms in the Android emulator. The camera, the display and a real phone are not included.
- [M] Recording: the hardware encoder manages about 200 pictures/s at this size, so 60 cost little.
- Not tested: PAL, weak signals, range, recordings longer than 40 s.

## 12. Open
Binding on channels other than 5839, their range, binding other VTXs, range, 40 MHz, the cause of the short hiccups, the HDMI connector (so far USB-C), real flight controller OSD on this board, wired buttons, output power measured with an instrument, bursts with spikes that begin in the middle (rare).
