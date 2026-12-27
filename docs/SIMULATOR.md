# Desktop simulator

`make sim` builds `build-sim/cooee-sim`: the radio's screen, menus and settings as a
desktop program. It runs the firmware's own UI code (`ui/`, the ILI9488 driver, the
settings and the band plan), so a screen looks and behaves as on the radio.

## What it is for

- Trying the screens and menus without a radio.
- Checking a UI change before flashing.
- Screenshots for the documentation (`--script`, below).

## What it does not do

- There is no receiver. The panorama shows a synthetic band: noise, broadcast stations,
  amateur CW and SSB, and FT8/FT4 tones in their slots. The signals stay at fixed
  frequencies, so tuning and zooming work as on the radio. The S-meter and SNR follow
  the synthetic signals.
- There is no audio, and the decoders do not run. With a decoder on, the text area says
  so.
- Radio timing, RF behaviour and the hardware are not simulated. Test those on a radio.

## Build

You need a C compiler, GNU make and SDL2:

- Debian or Ubuntu: `sudo apt install libsdl2-dev`
- macOS: `brew install sdl2`

```bash
make sim
build-sim/cooee-sim             # window at 2x; --scale 3 for a larger one
```

## Controls

| Radio | Simulator |
|---|---|
| Touch | Click or drag with the left mouse button |
| Two fingers (one on each half of the spectrum: 160 kHz) | Hold Ctrl while you click: a second finger at the mirrored position |
| Tuning knob | Mouse wheel, or the Left and Right keys. Over a frequency digit, the wheel steps that digit |
| Volume knob | Shift + mouse wheel, or the Down and Up keys |
| Tuning knob press | Enter (hold 1 s for a long press) |
| Volume knob press | Space (hold 1 s for a long press) |
| Both knobs held (reset the settings) | Ctrl + Backspace |
| | F12: a screenshot (BMP) in the current folder; Ctrl + Q: quit |

These are the same keys as the browser mirror page (`web/index.html`).

## Settings

The settings are kept in `~/.config/cooee-sim/fram.bin`, a file that stands in for the
radio's FRAM. They save 4 s after a change, as on the radio, and when you quit. Use
`--fram FILE` for another file. Delete the file to start from the defaults.

## Scripts

`--script FILE` runs one command a line, then quits. The window can be hidden with
`SDL_VIDEODRIVER=dummy`. `#` starts a comment. Coordinates are screen pixels (480 x 320).

| Command | Does |
|---|---|
| `wait MS` | waits |
| `tap X Y` | a 100 ms touch |
| `hold X Y MS` | a touch held for MS |
| `drag X0 Y0 X1 Y1 MS` | a touch moved from one point to another in MS |
| `wheel X Y N` | N wheel detents at X, Y |
| `knobs T V` | turns the tuning knob T and the volume knob V detents |
| `press 1\|2\|3 short\|long` | a knob press (3: both knobs) |
| `mouse WX WY down\|move\|up` | a real mouse event, in window pixels (screen pixels times `--scale`) |
| `expect X Y RRGGBB` | the screen pixel must have this colour, else the simulator exits with status 1 |
| `shot FILE.bmp` | saves the screen |
| `quit` | quits |

Example: open the BAND screen and save it.

```
wait 2300          # the splash lasts 2 s
tap 24 30          # BAND
wait 300
shot band.bmp
```

```bash
SDL_VIDEODRIVER=dummy build-sim/cooee-sim --fram /tmp/sim.bin --script band.txt
```

## Tests

`host/test_sim_radio.c` (in `make test`) checks that the simulator gives the UI the same
spectrum geometry as the firmware (`app/main.c` `retune()`), and that the synthetic band
stays put when the view moves.

`make -C sim check` (needs SDL2, no window) clicks MENU, then Display, through real mouse
events at `--scale 2`, and checks that each one lands where it was aimed.
