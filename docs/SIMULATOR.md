# Desktop simulator

`make sim` builds `build-sim/cooee-sim`: the radio's screen, menus, settings and receiver
as a desktop program. It runs the firmware's own code:

- the UI (`ui/`, the ILI9488 driver, the settings and the band plan), so a screen looks
  and behaves as on the radio;
- the receive DSP (`dsp/`): the noise blanker, every demodulator, the notch, WFM stereo
  and RDS, the NR, AGC, EQ and squelch, the panorama FFT and the 32 kHz tap for the
  narrow views. The S-meter, the SNR and the overload back-off work as on the radio.

The I/Q comes from a synthetic band, or from a recording. The audio plays on the
computer's speakers.

## What it is for

- Trying the screens and menus without a radio.
- Checking a UI change before flashing.
- Screenshots for the documentation (`--script`, below).

## The synthetic band

Each signal is a real waveform at a fixed frequency, so you can tune to it, change the
mode and the filter, and hear it:

| Where | What |
|---|---|
| Medium wave (9 kHz steps), the short-wave broadcast bands (5 kHz) | AM stations: music, or talk |
| 87.7-108 MHz | WFM stations: music with a stereo pilot (no RDS) |
| The HF amateur bands | CW (Morse "CQ CQ DE SIMxx K", 14-28 WPM) in the first 60 kHz; SSB voices above it (LSB below 10 MHz) |
| The FT8 and FT4 frequencies | 8-FSK and 4-FSK signals in their slots |
| 146-148 MHz, 438-440 MHz | NFM voices on 25 kHz channels |
| Everywhere | a few steady carriers, and noise that rises toward the low bands |

The voices are synthetic: a pitch and its harmonics, shaped by two moving formants, in
syllables. They sound like speech but have no words. The FT8 and FT4 signals have random
symbols, not messages. Strong stations can overload the receiver, and the overload
back-off then lowers the IF gain, as on the radio.

## A recording

```bash
build-sim/cooee-sim --iq recording.wav --iq-hz 14074000
```

A two-channel WAV (I left, Q right), 16-bit or 32-bit float, at any sample rate. The
simulator resamples it to 160 kHz and loops it. The centre frequency comes from
`--iq-hz`, or from the file name (SDR# style `..._14074000Hz_...`, or `..._14.074MHz...`,
`..._7074kHz...`). The recording cannot be retuned: its centre stays the LO, and the dial
moves inside the recorded band (at most +-80 kHz). `--iq-gain DB` scales it.

## What it does not do

- The decoders do not run. With a decoder on, the text area says so.
- The synthetic band is not a real band: there is no propagation and no fading, and
  nothing in it is sent by anyone.
- Radio timing, RF behaviour and the hardware are not simulated. Test those on a radio.

## Build

You need a C compiler, GNU make and SDL2:

- Debian or Ubuntu: `sudo apt install libsdl2-dev`
- macOS: `brew install sdl2`

```bash
make sim
build-sim/cooee-sim             # window at 2x; --scale 3 for a larger one; --mute for no sound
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

In `make test`:

- `host/test_sim_radio.c`: the simulator gives the UI the same spectrum geometry as the
  firmware (`app/main.c` `retune()`), also with a recording's fixed LO.
- `host/test_sim_rx.c`: the receiver on the synthetic band and on a recording. The
  S-meter and the panorama read a carrier's level within 3 dB, USB gives the expected
  note, a CW note follows the Morse keying, an AM station gives its music notes, an SSB
  voice stays in its passband, the WFM pilot locks and its music comes through, an NFM
  voice stays in the audio band, and a 48 kHz recording plays at the right pitch.

`make -C sim check` (needs SDL2, no window) clicks MENU, then Display, through real mouse
events at `--scale 2`, and checks that each one lands where it was aimed.
