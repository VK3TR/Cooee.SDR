# Desktop simulator

`make sim` builds `build-sim/cooee-sim`: the radio's screen, menus, settings, receiver
and decoders as a desktop program. It runs the firmware's own code:

- the UI (`ui/`, the ILI9488 driver, the settings and the band plan), so a screen looks
  and behaves as on the radio;
- the receive DSP (`dsp/`): the noise blanker, every demodulator, the notch, WFM stereo
  and RDS, the NR, AGC, EQ and squelch, the panorama FFT and the 32 kHz tap for the
  narrow views. The S-meter, the SNR and the overload back-off work as on the radio;
- the decoders (`decoders/`): the firmware's, from CW to WWV (the FreeRTOS port has no CW-DEEP
  or RTTY-DEEP). The decoders run on their own thread, so a decode does not stop the
  screen or the sound. Their console lines (as the radio sends to RTT) go to the
  terminal.
- the signal monitor (`ui/sigmon.c`): DECODE > MONITOR lists the signals of the spectrum, and
  its SCAN sweeps a range in 120 kHz steps of 20 ms each (about what a step takes on the radio)
  with no spectrum and no sound, LISTEN and RESUME as on the radio. SPUR keeps the rows shown
  as spurs in the settings file, in the band plan's area as on the radio (`sim/sim_mon.c`).

The I/Q comes from a synthetic band, a recording, a KiwiSDR or an SDRplay RSP2. The audio plays on the
computer's speakers. The radio's clock starts from the computer's clock and then runs
with the samples, as on the radio; the FT8 time sync can correct it.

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
| The CW calling frequencies (the CW preset) | a CW station 650 Hz above the dial |
| The FT8 and FT4 frequencies | 4 to 16 stations in each slot, sending real messages: CQ, answer, report, R-report, RR73, 73 |
| The WSPR frequencies | up to 8 WSPR signals in each 2-minute slot, -142 to -115 dBm (some below the decoder's limit) |
| The RTTY frequencies (the RTTY preset) | RTTY, 45.45 Bd, 170 Hz shift: "RYRYRY CQ CQ CQ DE ..."; one station on the preset's tones, others near it |
| 146-148 MHz, 438-440 MHz | NFM voices on 25 kHz channels |
| Everywhere | a few steady carriers, and noise that rises toward the low bands |

The voices are synthetic: a pitch and its harmonics, shaped by two moving formants, in
syllables. They sound like speech but have no words. The FT8, FT4 and WSPR messages are
made with the firmware's own encoders (`third_party/ft8_lib`, `decoders/wspr_msg.c`), so
the decoders read them back. The stations in them are made up: their calls start with
"0" (such as 0K3ABC), which the ITU gives to no country, and their locators are random.
Strong stations can overload the receiver, and the overload back-off then lowers the IF
gain, as on the radio.

## A recording

```bash
build-sim/cooee-sim --iq recording.wav --iq-hz 14074000
```

A two-channel WAV (I left, Q right), 16-bit or 32-bit float, at any sample rate. The
simulator resamples it to 160 kHz and loops it. The centre frequency comes from
`--iq-hz`, or from the file name (SDR# style `..._14074000Hz_...`, or `..._14.074MHz...`,
`..._7074kHz...`). The recording cannot be retuned: its centre stays the LO, and the dial
moves inside the recorded band (at most +-80 kHz). `--iq-gain DB` scales it.

## A KiwiSDR

```bash
build-sim/cooee-sim --kiwi kiwi.example.net:8073
```

The simulator connects to the KiwiSDR as its web page does, and uses the Kiwi's I/Q
stream as its tuner. The receiver, the panorama and the decoders run on it, so you can
listen, and decode FT8, WSPR, CW, RTTY, NAVTEX, WEFAX, SSTV and the others, on a real
band.

- `--kiwi HOST[:PORT]`: the port is 8073 if you leave it out. A URL
  (`http://host:port/`) works too. Plain `ws://` only: a Kiwi behind HTTPS does not.
- `--kiwi-pass PW`: for a Kiwi that needs a password.
- `--kiwi-gain DB`: the Kiwi's manual gain. Without it the Kiwi's AGC runs.
- `--iq-gain DB` scales the stream before the receiver.

What to expect:

- A Kiwi covers 0-30 MHz. Its I/Q stream is about 12 kHz wide (±5.9 kHz). The
  simulator keeps the passband inside it and retunes the Kiwi only when the passband
  would leave it. After a retune the stream needs about 0.5 s to catch up.
- The panorama shows the Kiwi's 12 kHz. The rest of the view is empty. The narrow views
  (20, 10 and 5 kHz) use the stream best.
- The S-meter shows the Kiwi's own S-meter (dBm). The panorama's levels depend on the
  Kiwi's gain, so they are not calibrated.
- The stream arrives about 0.5-1 s late (the network and the 0.4 s buffer). FT8 decodes
  then show a DT of about +1 s until the time sync corrects the radio's clock (the clock
  on the screen moves too).
- The Kiwi's user list shows the simulator as `cooee-sim`. Nothing about you is sent.
- A public Kiwi limits how long you stay and how many listen. If it ends the session, or
  all its channels are busy, the text area and the terminal say so.

## An SDRplay RSP2

```bash
build-sim/cooee-sim --rsp
```

An SDRplay RSP2 on USB becomes the simulator's tuner. Its I/Q goes to the firmware's DSP at
160 kHz, the radio's own rate: the RSP2 runs at 2.56 MS/s, and the SDRplay API decimates by
16. The simulator tunes it where the radio tunes its own tuner, 12 kHz from the dial at x1.
For each scan step and wide-view segment it retunes it, as the radio does. So the receiver,
every view, the decoders, the monitor and its scan all run on a real antenna, from 10 kHz to
2 GHz.

- You need the SDRplay API, version 3, from SDRplay's web site: its library, its headers and
  its service (`sdrplay_apiService`). `make sim` builds the RSP2 code only when it finds the
  headers (`/usr/local/include/sdrplay_api.h`). The library loads when the simulator starts
  with `--rsp`, so a simulator built here also runs without it. `make sim RSP=0` leaves the
  RSP2 out. The API is SDRplay's own software: none of it is in this repository.
- `--rsp-ant A|B|HIZ`: antenna A (the default), B, or the Hi-Z port (for HF below 30 MHz).
- `--rsp-serial S`: an RSP2 with this serial number, when more than one is connected. Only
  the RSP2 is supported. Other RSP models are refused, because their gain tables differ.
- `--iq-gain DB` scales the stream before the receiver.
- Close other programs that use the RSP2 first (SDRuno, SDR++, SDR Connect and others).

What to expect:

- RF GAIN works as on the radio. The firmware's IF gain (and its RF AGC and overload
  back-off) sets the RSP2's IF gain reduction to 59 − gain dB. The API allows 20–59 dB, so
  the RSP2 gives at most 39 dB of IF gain. The LNA, mixer and attenuator settings select
  the nearest RSP2 LNA state.
- The S-meter and the panorama keep the radio's calibration, so on the RSP2 they read only
  roughly right.
- A retune takes about 40 ms (measured: the API's "retuned" flag, on a Linux PC). A
  monitor scan step takes about 55-60 ms, so 17 steps take 0.9-1.0 s. The wide view redraws
  one segment each frame (10 a second): 0.4 s for the 480 kHz view, 0.8 s for 960 kHz.
  While the tuner is away the sound and the decoders get silence, and the S-meter holds.
- The RSP2 sets the receiver's pace. A gap in its stream gives a short silence. The
  terminal prints the gaps, the frames dropped for lag and the overloads when you quit.
  HARD > HW Status shows the RSP2's state, its retune time and the counts.
- Tested with an RSP2 (API 3.07) on a VHF/UHF antenna, from the simulator: WFM at
  101.9 MHz in stereo with RDS, the wide view, and a monitor scan of 100.9-102.9 MHz, with
  no gaps in 30 s of FM. A 60 s FT8 run on 40 m gave 7 decodes on that antenna.

## What it does not do

- The synthetic band is not a real band: there is no propagation and no fading, and
  nothing in it is sent by anyone. Only FT8, FT4, WSPR, RTTY and CW carry messages; the
  other decoders need a recording or a Kiwi. M17 voice (Codec 2) plays only from a
  recording or a Kiwi: the band has no M17 station.
- A scan reaches the whole range only on the synthetic band. A recording or a Kiwi covers
  just its own band: the scan's other steps are empty.
- There is no RTC, so the clock is set again from the computer each time it starts.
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
| Volume knob press | Space (hold 1 s for a long press). A short press turns touch off and on, as on the radio: while it is off, clicks are ignored |
| Both knobs held (reset the settings) | Ctrl + Backspace |
| | F12: a screenshot (BMP) in the current folder; Ctrl + Q: quit |

These are the same keys as the browser mirror page (`web/index.html`).

## Settings

The settings are kept in `~/.config/cooee-sim/fram.bin`, a file that stands in for the
radio's FRAM. They save 4 s after a change, as on the radio, and when you quit. Use
`--fram FILE` for another file. Delete the file to start from the defaults. The band plan
(0x4400) and the monitor's spurs (0x4680) are kept in the same file, at the radio's
addresses.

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
  firmware (`app/main.c` `retune()`), also with a recording's fixed LO: the shading is the
  band the demodulator takes (WFM the whole 160 kHz, NFM its channel as the DSP clamps it,
  SAM-U one sideband), the LO stays at 38 kHz or more down to a 10 kHz dial, and while the
  monitor is on no decoder runs and FT8's audio scope gives way to the RF.
- `host/test_sim_rx.c`: the receiver on the synthetic band and on a recording. The
  S-meter and the panorama read a carrier's level within 3 dB, USB gives the expected
  note, a CW note follows the Morse keying, an AM station gives its music notes, an SSB
  voice stays in its passband, the WFM pilot locks and its music comes through, an NFM
  voice stays in the audio band, and a 48 kHz recording plays at the right pitch. At a
  17.2 kHz dial the columns below the 10 kHz floor are blank, and the I/Q band views give
  the monitor each column's peak bin.
- `host/test_sim_dec.c`: the decoders on the synthetic band, on simulated time. Every
  FT8 message of two slots on 20 m is read back and nothing else; the WSPR signals above
  -26 dB SNR in one slot on 30 m are read back (17 of 17 FT8 and 6 of 6 WSPR when this
  was written); the RTTY and CW decoders copy their stations' calls.
- `host/test_sim_rsp.c`: the RSP2 source, with a stand-in for the SDRplay API that
  sends a carrier and acts on each retune one block later, as the API does. It checks the
  buffer, I and Q the right way round, retunes (one in flight at a time), hops, the
  tuner's return after a hop, the 0.2 s retune timeout, lag and gaps, the gain mapping and
  an unplugged device. On top of it, it checks the receiver, the panorama, the wide view,
  a monitor scan that lists the carrier, and the S-meter holding while the tuner is away.
- `host/test_sim_kiwi.c`: the KiwiSDR client against a stand-in Kiwi on 127.0.0.1. It
  checks the login, the IQ request and a retune, the S-meter, and a tone 1 kHz above the
  Kiwi's centre that must come out 1 kHz above the LO (I and Q the right way round).

- `host/test_sim_mon.c`: the monitor and its scan on the synthetic band, through the
  firmware's UI and monitor. The monitor gets its rows and stops the decoder; a 3-step
  sweep takes 60 ms; on a 600 kHz scan every carrier above -105 dBm that is not a stronger
  station's sideband is listed within 200 Hz (7 of 7 when this was written); a 2 s LISTEN
  does not count in the sweep time; with the monitor off, FT8 runs again.

`make -C sim check` (needs SDL2, no window) clicks MENU, then Display, through real mouse
events at `--scale 2`, and checks that each one lands where it was aimed. It then opens
DECODE > MONITOR, starts a scan, presses SPUR and checks that the spur record is in the
settings file, and checks that a volume-knob press turns touch off and on.
