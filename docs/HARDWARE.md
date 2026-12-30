# Buttons, fan and case

## Buttons
Each button goes between its pin and ground. No resistors. **Never use pins 1, 2, 4 and 17**: they carry power.

![Pins](img/pinout.svg)

| Button | Pin | Line |
|---|---|---|
| Up | 29 | PB2 |
| Down | 31 | PB3 |
| Left | 35 | PB6 |
| Right | 40 | PB7 |
| Press | 36 | PB4 |
| Back | 38 | PB8 |
| Record (optional) | 12 | PB5 |
| Ground | 30, 34 or 39 | |

The software has claimed these lines on the board, with pull-up. Real buttons are untested. Find pin 1 on Radxa's drawing before you solder.

## Or: the OSD joystick of a camera
The little joystick board that comes with FPV cameras such as the Caddx Ratel 2 can take the place of the buttons. It has two wires, and every direction connects them through a different resistance. The 40-pin header has no analogue input, so the board charges a small capacitor and measures how fast the joystick empties it.

You need one 1 kOhm resistor and one 100 nF ceramic capacitor (marked 104).

![Joystick wiring](img/joystick.svg)

1. Joystick wire OSD (green in Caddx's drawing) through the 1 kOhm resistor to **pin 7**.
2. The capacitor between the OSD wire and GND, on the joystick's side of the resistor.
3. Joystick wire GND (black) to **pin 9**, right next to pin 7.

Then teach it once, on the board: `/root/hw/joystick learn` asks for each direction. After that `vrx.sh` starts it by itself. Press = OK, press for 0.6 s = back. There is no record button; recording is in the menu's quick bar.

The pin, the timing and the menu keys were tested on the board with the chip's internal resistors. **No real joystick has been connected yet.** If "learn" says that two directions look the same, `joystick show` prints the times.

## Status LED
The board's green LED shows what the receiver is doing:

| LED | Meaning |
|---|---|
| fast flicker | starting |
| two short blinks, pause | no VTX bound yet |
| one short blink every 2 s | searching for the VTX |
| steady on | good video |
| on, with a short gap every second | weak signal: under 85 % of the radio blocks arrive |
| slow, even blinking | binding |
| three short blinks, pause | too hot: above 80 °C, until it is below 75 °C |
| heartbeat (two beats, pause) | the receiver is not running; this is Radxa's default |

Starting, searching, weak and steady were seen in operation; the other patterns were only played on the LED. It needs image 0.1.1 or newer.

## Fan
25 x 25 x 7 mm, 5 V, screw holes 20 mm apart (the usual spacing for this size; measure yours). The board has a 3-pin fan connector (0.8 mm pitch) that the system drives by temperature. Check the polarity first. Our board now has a small fan; we have not checked how it is connected or whether the system controls it.

## Case
![Closed](img/case-hero.webp)
![From below](img/case-ports.webp)

76 x 40.5 x 25.5 mm plus the hinge. It hangs on the front of the goggles; the holder clips over their fan cover. Room for the pin header, a 15 x 15 x 5 mm heat sink, a 25 mm fan right above it, an SMA socket, and openings for the microSD card and the connectors.

**Printed once**, and used closed with the fan running: 50 °C (one reading). The model has been checked for collisions with Radxa's 3D models of board V1.10 and V2.00. These sizes are estimates from photos: the SKY04O Pro's fan cover (31 x 34 x 11 mm), its distance to the front edge (12 mm) and the hinge. Print `holder_gauge.stl` first, it takes about 5 minutes and shows whether the holder fits.

| Part | Print time, about | |
|---|---|---|
| `holder_gauge.stl` | 5 min | test piece |
| `holder.stl` | 1 h | |
| `lid.stl` | 45 min | |
| `base.stl` | 2 h 30 | |

PETG or ASA. Screws: board 4x M2.5x5, fan 4x M2.5x10 with nuts, lid 2x M3x10, hinge M3x20 with nut.

Assembly: SMA lead, board, fan onto the lid, hook the lid in at the microSD end, two screws, hinge.

Other sizes: `pip install cadquery`, then in `case/`:
```
mkdir -p out ref
python case.py '{"cover_w":31,"cover_d":34,"cover_h":11,"front":12,"heatsink":5,"sink":15,"fan":25,"fan_h":7,"fan_holes":20}'
```
`check.py` tests for collisions. It needs Radxa's 3D files, which are not ours to share: convert them with `python board.py FILE.step v1` first.
