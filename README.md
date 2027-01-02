# Cooee SDR: Open firmware for the Malahit DSP1

Open replacement firmware for the **Malahit-DSP1** software-defined receiver.

The Malahit-DSP1 receiver and its original firmware were created by Georgy, RX9CIM
([malahiteam.com](https://malahiteam.com)). This project would not be possible without
his excellent design. Cooee SDR is an independent project by VK3TR: it is not
affiliated with or endorsed by him.

The goal is to be feature complete relative to the stock firmware, with a touch
interface of its own, and to add new digital-mode decoders. All of the code is new: the DSP chain, the user interface and the decoders.
The codec start-up settings, which make the codec the receiver's I/Q converter, were
taken from the original firmware.

This firmware is free to use under the provisions of the GPL 3.0 license.

**User guide:** the [wiki](https://github.com/VK3TR/Cooee.SDR/wiki) explains how to
install the firmware, use the radio and each decoder, and connect it to a computer,
with screenshots.

## Status

**Release 1.0.8** (2027-01-02): the spectrum's **passband shading** is brighter, with a line
at each edge, in the theme's own colours, so the filter's width is easy to see (issue #46,
from ulcaf). Settings are as in 1.0.1.

**Release 1.0.7** (2027-01-01): the **RDS view** shows RadioText while it is still coming in,
dim with a dot for each character not yet received, so a weak station's text can be read.
CR LF inside the text is shown as a space, not the end of the text, and PI 0000 is shown.
The constellation redraws every 50 ms (issue #41, from vladisslav2011's tests). Settings are
as in 1.0.1.

**Release 1.0.6** (2027-01-01): **S-meter peak hold** (by DL8LDN): the highest level stays
for 1.2 s, then falls one segment every 60 ms, marked on the bar and on the dial. The **ISM**
decoder reads two more 433.92 MHz sensors, inFactory and Acurite 606TX (by DL8LDN, tested on
air with his sensors). Settings are as in 1.0.1.

**Release 1.0.5** (2027-01-01): a long press on the **azimuth map** switches it between the
linear view and a log scale (issue #43), so spots near home spread out and can be picked. The
log view draws the whole world's land from the coastline file. A long press on the **AIS chart**
switches log and linear, both to 100 km. A second tap on a selected spot or ship selects the
next one close by. FT8 starts again after AIS with the chart shown (in 1.0.4 it could say "not
enough memory"). Settings are as in 1.0.1.

**Release 1.0.4** (2027-01-01): **AIS** decodes correctly again. Up to 1.0.3 the ships shown
were wrong and names never came. **CHART** on the AIS info line shows the ships on a round
chart around your locator (log scale to 100 km); tap a ship for its data. The chart draws land
from a coastline file (Natural Earth 1:10m, the whole world), loaded once into flash bank 2
with the firmware update page (step 5) or `tools/coast.py`. Settings are as in 1.0.1.

**Release 1.0.3** (2026-12-31): on WFM, the **RDS** switch on the info line shows all the
RDS data (PI, PS, programme type, RadioText, clock time, alternative frequencies, the group
types) and a constellation of the RDS symbols. A new frequency now clears the last station's
RDS name and text (found by vladisslav2011, PR #33). Settings are as in 1.0.1.

**Release 1.0.2** (2026-12-31): touch off (a volume-knob press) now puts the touch panel's
controller to sleep, as the screen-off does, so it stops scanning the panel (from
vladisslav2011, PR #32). Settings are as in 1.0.1.

**Release 1.0.1** (2026-12-31) adds MENU > Radio > **PGA boost**: the codec's +20 dB boost
on the I/Q input can now be turned off, for strong signals that overload the receiver
(from vladisslav2011, PR #31). Its settings record is 928 bytes; 1.0 does not read it.

**Release 1.0** (2026-12-31) is the first numbered release. It runs on FreeRTOS: the
receiver runs in the audio interrupt, above everything else, and the screen, the decoders,
the panorama and USB each have a task of their own, so a long FT8 decode or a busy screen
no longer holds up the audio. The port was measured against the
earlier single-loop firmware (`docs/FREERTOS-PORT.md`, `docs/FREERTOS-CHECKLIST.md`) and
is what `main` builds from 1.0 on. New in 1.0 since the last image in `firmware/` (0d37fec):
the signal monitor with its scan and spur list, colour themes, the analogue S-meter, the
NFM voice compressor, tuning down to 10 kHz, the 500 Hz tuning step, the knob detent setting,
Sharp spectrum, and many fixes (see `docs/ROADMAP.md`).

The firmware runs on the owner's Malahit DSP1 radio. "On the bench" below means verified
on that radio. "Host-tested" means verified on a PC with synthetic signals, but not yet
on air. `docs/ROADMAP.md` has the full status.

## Features

### Receiver
- Tunes from 10 kHz to 2 GHz. Below about 100 kHz the tuner's sensitivity falls, and it varies
  from radio to radio. Signals in VLF, such as SAQ Grimeton on 17.2 kHz, need a good antenna.
  The spectrum and waterfall are blank below 10 kHz.
- 160 kHz I/Q sample rate, as stock, which gives a 160 kHz span and WFM stereo.
- Modes: AM, SAM (synchronous AM: both sidebands, or one with SAM-U / SAM-L), LSB, USB,
  CW, NFM, WFM mono/stereo with RDS (station name on screen; the RDS clock time sets an
  unset clock; the **RDS** switch on the info line shows all the RDS data and a
  constellation of the RDS symbols), and M17 digital voice (NFM with the M17 receiver: MODE > M17; another
  mode leaves it).
- Variable filters. The FILTER screen draws the passband: the knobs set the low and high
  edges (50 Hz a step), a tap on the axis moves the nearer edge, and presets set a
  common width.
- AGC (off, fast, medium, slow, long), noise blanker on the I/Q, noise reduction
  (spectral, or neural: the Cooee NR voice and CW networks), squelch and adaptive
  squelch, EQ presets, manual notch and auto notch.
- Voice compressor for NFM (DSP > AGC > Voice comp: Off, Low, Mid, High; Off by default).
  The AGC holds the voice's peaks, so a walkie-talkie voice can sound quiet on a strong
  signal. The compressor lowers the loud syllables before the AGC, so the average voice
  level rises: +1.4, +2.2 and +3.3 dB at the same peak in a host test with synthetic speech.
  Higher settings distort a little more. From GALENA SDR. Host-tested.
- Gain controls: RF/IF gain, LNA and mixer gain reduction, preamplifier, attenuator,
  frequency correction (ppm; see the wiki for how to calibrate it), and **PGA boost**
  (MENU > Radio, console `pgaboost on|off`): the codec's +20 dB boost on the I/Q input,
  on by default as in stock. Off lowers the level at the ADC by 20 dB, so strong signals
  overload it later; the S-meter and the panorama allow for it. From vladisslav2011 (PR #31). LNA/MIX1 GR has an **Auto** setting: on from 1.8 to 4.5 MHz
  (160 and 80 m). Without the optional HF board's band filters, strong medium-wave
  stations mix in the tuner at night into false AM "stations" on 80 m; the gain
  reduction removes them. On the bench.
- Overload protection: if the codec clips on strong signals (for example a local AM
  broadcast station), the IF gain backs off by itself and recovers when the signal
  allows. On the bench.

### Display and controls
- Screen layout of its own: buttons for the screens on the left (BAND, MODE, FILTER,
  DSP, DECODE, MENU), what each knob and its push do now on the right (with the UTC
  clock, battery and a noise-reduction box: a tap steps NR OFF, NR, NR N), and between them the frequency (orange, the step
  digit underlined), an S-meter to S9+60 with SNR, chips for the mode, filter, AGC and
  whatever else is on, the spectrum (a green line) with frequency scale, the waterfall and
  the decoder lines. The spectrum shades the band the demodulator takes: the filter in SSB,
  CW and AM, the channel in NFM, and in WFM the whole 160 kHz, because its discriminator has
  no channel filter; a brighter line marks each edge. Text is white for legibility.
- S-meter in dBm with S units (IARU HF scale, S9 = −73 dBm) and SNR, calibrated against a
  signal generator (tinySA) on 80, 40, 20 and 10 m; the panorama's dBm scale and the
  squelch threshold use the same calibration.
  A tap on the S-meter swaps the bar for an analogue dial with a needle (S1 to S9+60, the
  arc in the theme's S-meter colour to S9 and amber above) and back; the choice is kept.
  On the dial, the S reading and dBm stay where the bar has them, and the dial (a half
  ellipse with a needle and hub, symmetrical about the middle) is under them, down into the
  right of the chip row: chips that would reach under it are not shown while it is on. The
  dial shows no SNR. Dial after a patch by PR2RG.
- S-meter peak hold (by DL8LDN): the highest level stays for 1.2 s, then falls one bar
  segment (114 dB / 22) every 60 ms. The bar marks that segment in a bright colour, the
  dial a short tick on the arc above the needle.
- MENU and DSP: categories on the left, their settings on the right. A tap on a switch or
  a choice changes it; a tap on a number selects it for the volume knob, and a second tap
  opens the keypad to type the value. On wide settings such as Freq correction a fast knob
  turn moves 10 or 100 steps a click. A category with more than 8 settings has pages
  (**More** / **Back**).
- Screens: BAND (amateur and broadcast bands, and 64 memories on 4 pages of 16; pages
  3 and 4 preset for NAVTEX and radiofax), MODE with the tuning step (10 Hz to 100 kHz,
  including 500 Hz, 9, 12.5 and 25 kHz), FILTER, DSP and MENU (categories on the left, their
  settings on the right), DECODE, a keypad for direct frequency (and menu value) entry, Set clock (arrows to set UTC), My locator (arrows to set your
  6-character Maidenhead locator), HW status (the hardware, with DSP load, memory,
  battery and uptime, updated every second) and Credits. MENU > Radio > RF gain one
  step past 59 is **AGC**: the tuner's IF gain then follows the signals, high on a
  quiet band and down at once when a strong signal would clip (console `gain 60`).
- MENU > Spectrum > Auto level (on by default, by DL8LDN) sets the scale and the waterfall
  colours from the noise floor and the signals, and follows band, zoom and gain changes.
  The strongest signal stays under the top of the trace, with a span of up to 100 dB. While
  you turn the tuning knob the floor stays; once the dial rests off the span it was set on (a
  keypad, memory or band jump), the floor follows at once.
  Off, Range, Waterfall gain and Waterfall gamma (0.5–2.0) set them by hand; changing one of
  them turns Auto level off.
- MENU > Spectrum > Sharp (off by default; after ulcaf, issue #29): a look nearer the stock
  firmware's. The trace is 1 px instead of 2, the waterfall is not softened across the
  frequency, and with Auto level the noise is darker and signals reach full colour sooner.
  Averaging and Sharp work on different axes: Averaging smooths over time (it costs lag:
  fades and keyed signals smear down the waterfall), and Sharp turns off the smoothing across
  frequency (that costs width: a carrier spreads over 3 columns). With high Averaging, Sharp
  keeps close signals apart; with low Averaging, Sharp off hides the grain.
- MENU > Spectrum > DC reject (on by default) levels the scope at the tuner's frequency
  (the LO): it fills the narrow dip (about +-150 Hz) that the tuner's DC calibration leaves
  there, and removes a noise hump; a signal there still shows. In the 1x to 4x views; the
  20, 10 and 5 kHz views show the dip as a thin dark line in WFM (the LO is at the dial
  there). The scope only: the audio is unaffected.
- MENU > Display > Theme (by DL8LDN): Dark teal (the Cooee colours, the default), Blue
  (black with blue accents and a yellow frequency), Amber, Light (for daylight) and Red night
  (red only, for night vision). A theme sets the colours of the screen, the scope and the spot
  map. Amber and Red night also give the waterfall their own colours. It replaces Inverted.
- MENU > Display > Font: Default (DejaVu Sans Mono) or Cooee (Cooee Mono Regular and
  Bold, Cooee Display Black on the splash; fonts by VK3TR, in tools/fonts). Both use
  the same character cells, so the layout does not change.
- FT8, FT4 and WSPR start on the audio scope: the scope and waterfall show the
  receiver's audio from 0 to 3 kHz (6.25 Hz per pixel, one FT8 tone spacing), as
  WSJT-X's wide graph does, with the receiver's audio band shaded (its noise floor, measured inside
  the filter, sits near the bottom, so a narrow CW filter stays on scale). Two more views, chosen on
  the info line (or a long press on the scope):
  - **MAP:** a world map (centred on the Pacific; MENU > Decoders > Map centre moves the middle to
    Europe, the Americas or Oceania; by DL8LDN), the countries in seven colours with
    their borders, your locator as a square, and each station heard with a locator in
    the last hour as a dot with its great-circle path to you. Tap to zoom to the
    2-character Maidenhead field there (20 × 10°) with the stations' call signs; drag to
    move the zoomed view (the strip names the square at its centre); tap again for the
    world.
  - **AZIMUTH:** an azimuthal equidistant map around your locator, north up, with
    rings every 5000 km and straight beam lines, so each station is at its true
    bearing and distance. Tap a station: a panel shows its call, locator, SNR,
    distance, bearing and when it was heard; tap it again for the next station in the
    same place. Hold the map for a log scale (100 km at 13 % of the radius, 1000 km at
    45 %, rings at 100, 1000 and 10,000 km), so nearby stations stand apart; hold again for
    the linear map. On the log map the land comes from the coastline file when it is
    loaded (see below).
  Up to 1024 spots are kept for the last hour and the newest 64 drawn. Countries: Natural
  Earth 1:110m admin-0 (public domain). On the radio: 20 m FT8 stations placed, zoom, azimuth
  and spot selection work.
- Touch: tap the frequency for the keypad, the S-meter to swap bar and dial, a chip to open
  or switch it; tap the spectrum or waterfall to tune there, and
  hold it for 0.8 s to change its width: on the left half one step narrower, on the
  right half one step wider (5 / 10 / 20 / 40 / 80 / 160 / 480 / 960 kHz); two fingers,
  one on each half, go back to 160 kHz. The 20, 10 and 5 kHz views come from the 32 kHz
  I/Q around the dial with finer FFT bins (15.6 Hz, 15.6 Hz, 7.8 Hz; 53, 26 and 13 Hz a
  column): CW keying, an SSB voice's shape and carriers a few Hz apart show; decoders keep
  running; the waterfall scrolls at ~15 rows/s (5 kHz: ~8). The 480 and 960 kHz views
  sweep the tuner across 4 or 8 segments: the audio is muted, decoders pause and the S-meter holds. Hold DSP (0.8 s) to switch noise
  reduction, hold MENU to step to the next colour theme. Hold both knob buttons to reset
  the settings.
- Volume knob button: a press switches the touch panel off (the screen stays on, a
  **TOUCH OFF** chip shows; the panel's controller is put to sleep and stops scanning, as
  with the screen off: on a clone its scanning was heard on 160 m) and the next press
  switches it on again; every power-on starts
  with touch on, and the web page's clicks still work. Hold it for 1 s to step the audio
  output: speaker, both, headphones (a **SPK+HP** or **HP** chip shows when not the
  speaker). Settings save themselves a few seconds after a change. With a decoder on, the band buttons go to its usual frequency in the
  band.
- Tap to tune lands on the signal: when there is a signal within 6 columns of the finger
  (about 630 Hz in the 20 / 10 / 5 kHz views), the dial goes to it. AM and SAM tune to the carrier (nearest kHz), NFM to its centre,
  CW so that the tone is at the filter's pitch, USB and LSB to the voice's edge (nearest
  50 Hz). With no signal there, the dial goes to the nearest kHz to the finger. WFM is not
  moved.
- Station names (MENU > Spectrum > Stations), from the EiBi shortwave schedule: under
  30 MHz, names of stations scheduled now show over the spectrum, with a tick at each
  one's frequency. **Heard** (the default) shows only those with a signal at their
  frequency (in amber); **All** also shows the scheduled ones with no signal (in grey);
  **Off**. A name goes amber at 8 dB over the noise beside it and stays until the signal
  is under 5 dB for 3 s; names keep their place while the levels change. The name of
  the station you are tuned to shows in the strip above the spectrum. **Station knob**
  makes each click of the tuning knob go to the next station: with Heard, the next heard
  one on the screen, then the next on the schedule. The names need the clock. A schedule is a plan, not what is on the air. The list is
  for one season (B26, to 28 March 2027); after that, the strip shows "(old list)".
- MENU > Input: a touch filter against false touches (40, 60 or 80 ms), touch
  calibration, haptic feedback (an audio click, a screen flash, or both, for each tap),
  reverse for each knob, and **Knob detents**: Half cycle (the default) or Full cycle. If
  each click of a knob makes two steps, choose **Full cycle**. The setting applies to both
  knobs. Before this setting each step took two clicks on the radios checked (issue #23).
- Backlight brightness (MENU > Display > Brightness), dimming and sleep timers: after
  **Dim after** the backlight goes down to 40 % of the brightness. The backlight dims at 1 kHz (stock:
  62.5 kHz, which put lines and spurs into the receiver on LF and 160 m); at brightness 100
  it is on steadily, the quietest setting. Battery percentage; tap the battery to see the
  voltage for 2 s.
- Power button: a short press turns the display off and on. Off, the panel sleeps and the
  touch chip hibernates, so the display adds no noise; the radio keeps receiving, the
  knobs still work, and a touch does not wake it (the power button does). Hold the button
  to save the settings and power off. The speaker then sends AR (·−·−·, end of message) in Morse at
  20 wpm, 700 Hz, before the radio goes off: at the volume set, but never below 40 (about
  −17 dB), so you hear it at volume 0 too. Console `ar` plays it without powering off.

### Decoders
Select a decoder with **DECODE** on the left: it opens a screen with one button per
decoder (and **Off**); tap one to choose it. Decoded text and
positions appear on the screen and in the USB log.

| Decoder | What it receives | Status |
|---|---|---|
| FT8 / FT4 | Weak-signal digital modes, with a-priori decoding of your call (`mycall`), signal subtraction and DT time sync (it steers from as little as one decode a slot; one decode corrects only beyond 0.3 s, or 0.5 s once locked; two decodes more than 0.2 s apart do not correct it) | Decodes on air (40 m, 20 m) |
| WSPR | WSPR-2 beacons (port of wsprd) | Decodes on air; host-tested to −29 dB |
| CW | Morse, with automatic speed and optional automatic pitch | Host-tested |
| RTTY | Baudot RTTY: 45.45/50/75 Bd, all common shifts, normal or reversed. Auto (the default) finds the tones anywhere in the passband, the shift, the baud (34–100), the polarity and the stop bits from the signal; the main screen shows what it found ("RTTY 45/170 rev") | Host-tested: locks in 4–8 s on 45.45–100 Bd, 85–850 Hz, down to 3 dB SNR in 300 Hz; ignores noise and a strong carrier |
| SONDE | Radiosondes on weather balloons; choose the type (or HORUS) on the SONDE screen. With a position fix, a QR code of it (`geo:lat,lon`, for a phone's map) shows in place of the spectrum and waterfall, and follows each new fix. Vaisala RS41 (400–406 MHz): serial, position, altitude, climb rate, burst-kill state. InterMet iMet-4 (AFSK 1200 Bd): position, altitude, climb, temperature, humidity, pressure. Meteolabor SRS-C50 (AFSK 2400 Bd): serial, position, altitude, climb, temperature, humidity | Host-tested |
| HORUS | Amateur high-altitude balloons: Horus Binary v1/v2 (4FSK) and UKHAS RTTY. On the SONDE screen; position QR code as SONDE | Host-tested |
| APRS | AFSK 1200 packet (145.175 MHz in Australia): positions (plain, compressed, Mic-E), objects, messages, status | Decodes on air |
| AIS | Ship positions and names on both marine AIS channels (161.975 and 162.025 MHz) at once; NMEA `!AIVDM` in the log. CHART shows the ships on a round chart around your locator (log scale, 100 km at the edge, a ring at 10 km), with land once a coastline file is loaded (see below); tap a ship for its data, again for the next ship there; hold the chart for a linear scale (a ring at 50 km) and back | Decodes on air (up to v1.0.3 the ships shown were wrong and names never came); the chart and its land on the radio (land ~1 km accurate) |
| POCSAG | Pagers at 512, 1200 and 2400 Bd (found automatically): numeric, alphanumeric and tone-only | Decodes on air |
| SSTV | Slow-scan TV pictures: Robot 36/72, Martin, Scottie, PD 50–290 (ISS); picture on screen, tap for full size | Decodes on air |
| MESH | Meshtastic LoRa, receive only: LongFast (919.875 MHz AU), default channel key; text, positions, node names, telemetry | Decodes on air |
| NAVTEX | Marine safety messages (SITOR-B, 100 Bd FSK): NAVTEX on 490/518/4209.5 kHz and the HF MSI broadcasts. USB with the dial 1 kHz below the published frequency; finds the tone polarity and bit order itself, AFC ±150 Hz | Host-tested to 2 dB SNR (500 Hz); not yet heard on air (Australia has no NAVTEX station) |
| WEFAX | HF weather fax (120 lpm, IOC 576), e.g. the Bureau of Meteorology's VMC and VMW. USB with the dial 1.9 kHz below the published frequency; start/stop tones and phasing found automatically; the chart scrolls in the picture view, tap for full size | Decodes on air |
| M17 | M17 digital voice/data (4FSK 4800 Bd), receive only: the voice on the speaker (Codec 2 3200 and 1600; the FM buzz is muted while a stream is in, and FM speech on the channel plays as usual between streams), callsigns, type and CAN of each stream (also when joined mid-stream), its META text, length; SMS packets. Encrypted voice is not played. Chosen on the MODE screen (M17), not in DECODE | Host-tested to 6 dB CNR, voice host-tested; not yet heard on air |
| NCDXF | The NCDXF/IARU beacons: 18 beacons take turns on 14.100, 18.110, 21.150, 24.930 and 28.200 MHz, each for 10 s every 3 minutes. Each sends its call, then four dashes at 100 W, 10 W, 1 W and 0.1 W. Each beacon heard gives a line: the beacon, where it is, the weakest dash heard, the SNR, and the distance and bearing from your locator. The maps mark all 18 beacons in grey; heard ones are drawn as spots with their paths. CW, with the dial 650 Hz below the beacon; needs the clock right to about a second | Host-tested; on air, the schedule runs (no beacon heard yet) |
| WWV | The WWV/WWVH time code (2.5, 5, 10, 15, 20 and 25 MHz, AM): the 100 Hz BCD code, one bit a second. Two frames that agree give the time, date and DUT1, and set the clock: it steps when 1 s or more out (or not set), else slews; the RTC is written too. The radio path to the nearer station (from your locator) is taken off | Host-tested to about 12 dB CNR in ±300 Hz; on air, it locks to the seconds; no frame decoded yet |
| ISM | 433.92 MHz OOK sensors and remotes (by DL8LDN): Nexus, Prologue, Acurite 606 and 609, inFactory, Oregon Scientific v2.1 and Fine Offset WH2 temperature/humidity sensors, EV1527/PT2262 remotes; any other pulse train gets a one-line analysis (pulse widths, PPM or PWM, the first bits). Tunes 433.920 MHz AM; MENU > Decoders > ISM channel ±10, ±20 (default) or ±40 kHz | Nexus, inFactory and Acurite 606 decode on air; the others host-tested |

For the balloon, APRS, AIS and MESH decoders, set your Maidenhead locator with
MENU > Decoders > My locator or the `qth` console command. The screen then shows the distance and
bearing from you.
Choosing a decoder sets its mode and tunes to its usual frequency (`app/band_plan.c`):
in the band you are on, else the nearest amateur band, else 20 m. APRS, AIS, MESH and
HORUS go to their channel, POCSAG to 148.3375 MHz, SONDE to 401.5 MHz (or stays
if already in 400–406 MHz). NAVTEX, WEFAX and WWV go to the nearest frequency in their
list. NCDXF goes to the beacon frequency in the amateur band you are on, else the nearest.

### Signal monitor
**DECODE > MONITOR** lists the signals that the spectrum shows. Use it to see what is on a
band, and what comes and goes, while you listen. It works in every spectrum width, from 5 kHz
to WIDE x8 (960 kHz). With **SCAN** it sweeps a range of up to 30 MHz instead (see below).
Opening the screen starts nothing: tap **SCAN** to sweep the range, or **START** to watch the
spectrum as shown. While the monitor is on, the decoders are off: the title shows, for example, "FT8 paused".
They start again when you stop the monitor.

- Each row shows the frequency, the mode the signal looks like, the bandwidth, the best level
  over the noise floor (dB), the time on, when it was last heard, and a state:
  - **LIVE**: heard in the last 1.5 s, in at least half of the recent frames (a steady signal).
  - **BURST**: heard in the last 10 s, but not steady (a signal that comes and goes, or one
    that just stopped).
  - **HEARD**: heard earlier.
- A signal must be at least the threshold over the noise floor, and be seen in 3 frames within
  2 s, before it is listed. A noise peak seldom comes back at the same place.
- The frequency of a carrier comes from the FFT bins (78 Hz apart), refined between them, so it
  is shown to 10 Hz: 1026.00 kHz. Other signals are shown to 100 Hz. On the x1, x2 and x4 widths
  and in a scan; not in WIDE.
- The mode is worked out from the signal's own spectrum over several looks:
  - **AM**: a carrier that stays put (within 25 Hz) with sidebands on both sides. On the
    broadcast bands (below), also a narrow carrier on a channel: a station whose audio is too
    weak to show.
  - **CAR**: a steady narrow carrier that is always on (a beacon, an AM station with no audio).
  - **CW**: a steady narrow carrier that comes and goes. Not on the broadcast bands: a fading
    station there is AM or CAR.
  - **USB** / **LSB**: no steady carrier, 1.2-4.5 kHz wide, stronger in its lower (USB) or upper
    (LSB) half. Speech is strongest at 300-800 Hz, next to the missing carrier. **SSB**: the
    halves are level.
  - **NFM**: no steady carrier, 6-15 kHz wide. **WFM**: 60 kHz or wider.
  - On the FM broadcast band (87.5-108 MHz) a station is one row. Its spectrum is ragged and
    about 200 kHz wide, and a scan sees it in 120 kHz steps, so it comes in pieces: a piece
    whose power centres within 100 kHz of a station's row joins it. The row is centred where
    its pieces' power centres, on the 50 kHz channel raster once it is 60 kHz wide, so a tap
    tunes the station in WFM. There is no NFM, SSB or CW there: 10 kHz or wider is **WFM**, a
    steady narrow carrier **CAR**.
  - On the airband (117.975-137 MHz), AM only, everything narrower than 16 kHz is **AM**, also
    a voice's bursts that a scan sees only a few times, except a steady narrow carrier (**CAR**).
    16 kHz or wider (VDL Mode 2 data) is **?**.
  - **?**: not seen enough yet, in WIDE, or none of these.
  - On the broadcast bands there is no SSB, NFM or CW: a narrow carrier is AM on a channel and
    CAR off it, and a signal without a steady carrier is AM if a channel lies inside it, else
    **?**. On shortwave a signal wider than 7 kHz with no carrier (probably DRM) is **?**. The
    bands: MW, 520-1710 kHz (9 and 10 kHz channels), and the shortwave bands 49, 41 (7300-7450
    kHz), 31, 25, 22, 19, 16, 15, 13 and 11 m (5 kHz channels). The tropical bands (120, 90 and
    60 m) and 75 m are left out, because SSB stations share them, and so is 7200-7300 kHz, an
    amateur band in Region 2 and in Australia. Data modes such as FT8 and RTTY are not told
    apart; they may show as USB, LSB or SSB.
- In AM and SAM, and for any carrier marked AM, a weaker signal within 4.5 kHz, at least 6 dB
  under it, is taken as that station's sidebands and gets no row of its own. On the MW band the
  reach is 10 kHz, because many stations send audio that wide, but a carrier on a 9 or 10 kHz
  channel is never taken: that is the next station.
- The bandwidth is measured at the spectrum's resolution (421 Hz a column at the x1 width).
  "<" means narrower than that: a carrier shows as "<1.3k" at x1.
- The frequencies are absolute, so the list stays when you tune or change the width.
  The table holds 256 signals. When it is full, a new signal replaces the one heard longest ago
  that is not LIVE or pinned.
- Tap a row to tune to it in its mode: AM, USB, LSB, CW, NFM or WFM (SSB: LSB below 10 MHz,
  USB above; CAR and ? keep your mode). Then, as a tap on the spectrum does: CW puts the tone at
  the filter's pitch; USB and LSB put the edge of the voice at the filter's low edge; AM goes to the carrier,
  to the nearest kHz. The screen stays open, so you can try one row after another.
- Hold a row to pin it. Pinned rows come first, are never replaced, and CLEAR keeps them.
- Turn the tuning knob for the next page (7 rows a page). **SORT** orders by frequency, level,
  time on or last heard. **THR** sets the threshold: 10, 15 or 20 dB.
- **Back** leaves the monitor running. The main screen then shows a **MON** chip with the
  number of LIVE signals. Tap the chip to open the monitor again. **STOP** ends it.
- **SPUR** hides the radio's own signals. The radio makes some signals itself (spurs); into a
  50 ohm load an HF scan showed about 40, many on multiples of 80 kHz. To hide them: put a 50 ohm
  load on the antenna socket, scan the range you use, wait for the rows to settle (at least 3
  sweeps), then tap SPUR. Every row shown, except the pinned ones, becomes a spur and leaves the
  table. The monitor then lists no signal within 1.5 kHz of a spur's width again. SPUR is lit
  while spurs are kept. Hold SPUR to forget them all. The list (up to 60 spurs) is saved at once
  and kept after a power-off. A real station on a spur's frequency is hidden too.
- The table is not saved: it starts empty after a power-off. The console command `mon` lists it,
  and `mon on`, `mon off` and `mon clear` work as the buttons. `mon spur` and `mon unspur` work
  as SPUR and SPUR held; `mon spurs` lists the spurs.

**Scan.** The line under the title sets the range: tap the first or the second frequency, type
it on the keypad and press MHz or kHz. The range can be up to 30 MHz wide. The first range is
your dial frequency minus 1 MHz to plus 1 MHz.

- **SCAN** starts the sweep. The radio steps through the range 120 kHz at a time and gives the
  monitor each step. The audio is muted, the S-meter holds and the spectrum stands still. If the
  spectrum was WIDE, it goes to x1 (the WIDE views mute the audio, so LISTEN would be silent).
- Every other sweep is shifted by 60 kHz, so a signal at one step's centre (the tuner's own
  frequency, which the monitor ignores) is seen in the next sweep.
- The title shows the sweep time. Measured on the radio: 4.9-5.0 s for 30 MHz (1-31 MHz,
  250 steps) and 0.65 s for 4 MHz (144-148 MHz), about 20 ms a step. A signal must be seen in
  3 sweeps before it is listed (about 15 s on a 30 MHz scan), and the LIVE and BURST times grow
  with the sweep (LIVE: at least 2.5 sweeps).
- Tap a row to tune the dial to it. The scan goes on.
- **LISTEN** stops the sweep at the dial and turns the audio on. The table is held as it was:
  no rows are added, and the states and Seen times stand still (the title says "table held").
  **RESUME** mutes the audio and sweeps again, carrying on as if it had not stopped. **END** stops the scan;
  the table stays.
- The band filters and the preselector follow the steps, so a range across 12 MHz or 27 MHz
  works.
- Console: `scan 4000 6000` (kHz) starts a scan; `scan listen`, `scan resume`, `scan off`;
  `scan` alone gives its state.

BAND memory pages 3 and 4 hold the NAVTEX and radiofax frequencies (defaults, and the
`mem` console command): page 3 is NAVTEX 490, 518 and 4209.5 kHz, then HF MSI 4210,
6314, 8416.5, 12579, 16806.5, 19680.5 and 22376 kHz. Page 4 is VMC Charleville 2628,
5100, 11030, 13920 and 20469 kHz, then VMW Wiluna 5755, 7535, 10555, 15615 and
18060 kHz. The memories hold the USB dial frequency, so they read 1 kHz (NAVTEX) or
1.9 kHz (WEFAX) below the published frequency. The radiofax frequencies are from NOAA's
worldwide radiofax schedule (Australian entries dated 2020): check them against the
Bureau of Meteorology's current schedule.

### USB
- **Console:** the serial port shows a log, and you can type commands such as
  `status`, `tune`, `mode`, `dec`, `mem`, `mon`, `scan`, `heap`, `mycall`, `qth`, `save` and `dfu`. Type `help` for
  the full list.
- **CAT control:** a second serial port emulates a Kenwood TS-480 and replies as stock
  does. It works with logging and digital-mode programs.
- **USB audio (UAC1):** two streams, 16 kHz receiver audio and 160 kHz stereo I/Q, for
  SDR programs on the PC. Turn it on in MENU > System, or for one boot with the
  `usbaudio` command.
- **Screen on a PC:** a third serial port shows the radio's screen in a web browser,
  where you can also operate the radio. See [Screen on a PC](#screen-on-a-pc) below.
- **Firmware update:** `make dfu` puts the running radio into the ROM DFU bootloader,
  and `make flash-dfu` writes the new firmware. No buttons needed. Without a toolchain or
  `dfu-util`, the browser page https://vk3tr.github.io/Cooee.SDR/flash.html does the same
  in Chrome or Edge (see `firmware/Install.md`).

### Screen on a PC
The radio sends a live copy of its screen over USB to `web/index.html`, a single-file page that runs
in **Chrome or Edge** on a desktop computer (it uses Web Serial; Firefox and Safari do not
have it). Nothing needs to be installed. The radio's own screen keeps working as usual,
and the mirror costs nothing while no page is connected.

1. Connect the radio with USB.
2. Open https://vk3tr.github.io/Cooee.SDR/ in Chrome or Edge. To use it offline, open
   `web/index.html` instead: double-click it, drag it onto the browser, or use Ctrl+O. It
   is one self-contained file, so you can copy it anywhere; no server is needed.
3. Press **Connect** and choose the radio's **screen** port. The radio has three ports
   with the same name: on Linux the screen port is the one ending in `-if04`
   (`/dev/serial/by-id/usb-Cooee_SDR_<serial>-if04`, usually `ttyACM2`). On Windows it is
   usually the highest of the three COM numbers. If you choose the wrong port, the page
   says so. If the browser remembers the port, the page reconnects to it by itself next time.

Controls:
- Click or drag on the screen copy to touch the screen.
- Mouse wheel: tuning knob. Over a digit of the frequency, the wheel steps that digit
  (for example the 1 kHz digit by 1 kHz a notch). Shift + mouse wheel: volume knob.
- Keys: left/right arrows turn the tuning knob, down/up arrows the volume knob. Enter
  presses the tuning knob and Space the volume knob; hold either for 1 s for a long press.
- The buttons under the screen do the same, and **Reset settings** is the same as holding
  both knobs (it asks first). **Screenshot** saves the screen as a PNG.
- **Sync time** sets the radio's clock and RTC to the computer's time (UTC); needs mirror
  version 3.

Band plan (the page's **Band plan** box, by DL8LDN; needs mirror version 3):
- **Load from radio** reads the standard frequencies the decoders go to when you pick one
  (FT8, FT4, WSPR, CW, RTTY, SSTV, APRS, AIS, MESH, HORUS, SONDE, POCSAG, ISM, and the NAVTEX
  and WEFAX lists). Edit them (kHz and mode; up to 12 entries per list, 10 for NAVTEX/WEFAX,
  one for the single-channel services) and press **Send to radio**: the radio checks the lists,
  uses them at once and keeps them in the FRAM (own record at 0x4400, next to the settings).
  **Reset radio to defaults** brings the built-in lists back; **Save file / Open file** keep
  them on the computer as JSON. The amateur band limits are not editable, nor are the NCDXF
  beacon and WWV frequencies (the beacon schedule and the standard carriers). The lists travel
  labelled by decoder, so lists kept by this firmware stay readable when a later one adds a
  decoder.

Memories (the page's **Memories** box, by DL8LDN; needs mirror version 3):
- **Load from radio** reads the 64 BAND memories (4 pages of 16). Edit the frequency (kHz; empty
  = an empty cell), mode and passband (Hz) of any cell, empty or sort a page, and press
  **Send to radio**: the radio checks all 64 cells, takes them at once and saves them with the
  settings (a few seconds later). **Save file / Open file** keep them on the computer as JSON.

Audio:
- **Listen** plays the radio's audio on the computer. Turn on **USB audio** in the radio's
  MENU > System first (it takes effect at the next power-on), and allow the microphone when
  Chrome asks: that is how a page gets any audio input. The audio is taken before the
  radio's volume control, so use the page's volume slider. Expect a short delay behind
  the screen.
- On Linux the radio's input is named after its USB ID: "pid.codes Test PID" (GNOME:
  "Analog Input - pid.codes Test PID"). A page opened from a file is not told the input
  names, so it plays the computer's **default** input: make the radio the default input
  in the sound settings. Opened from `localhost`, the page finds the radio by name and
  lists the inputs to choose from.
- **FreeDV** (RADE v1 or RADE v2) decodes FreeDV digital voice on the computer from the
  radio's audio and plays the voice in place of the radio's audio. Tune the radio in USB,
  noise reduction off. The status shows sync, SNR and the frequency offset; for RADE v2 it
  says which way to tune when the signal is more than 31 Hz off. The decoder is the file
  `rade.wasm` in `web/` (about 22 MB, built by `tools/rade_web/build.sh` from rade_c and Opus;
  their licences in `web/rade-LICENSES.txt`); the
  page loads it only when you choose a FreeDV mode. A page opened from a file cannot load
  it by itself: press **Choose rade.wasm…** once and the browser keeps it. Tested with
  recordings (off air and generated) in Chrome and Node, faster than 8x real time on one
  core; not yet on air from the radio.
- **Mute radio speaker** switches the radio's own speaker off while the page is
  connected. It comes back on when the page disconnects or closes.

On Linux, Chrome needs permission to open the port: if it cannot, add yourself to the
`dialout` group and log in again. With USB audio on, the screen port moves to `-if07`.
On the bench: the screen copy arrives complete and without errors, touches, long presses
and knob turns from the page work, Sync time sets the clock, Listen plays the radio's
audio, and the speaker mute works.

### Storage and reliability
- Settings and 64 memory channels are kept in the FRAM. They save 4 s after a change
  and at power-off. The decoders' standard frequencies, when edited from the browser page,
  have their own record (0x4400, next to the settings at 0x4000), and so does the monitor's
  spur list (0x4680, MONITOR > SPUR). The firmware uses its own area of the FRAM
  (0x4000-0x47FF) and never overwrites data that is not its own.
- The real-time clock runs on the 32 kHz crystal and keeps the time across reboots.
  Set it once with `make settime`, the browser page's **Sync time**, MENU > System > Set
  clock, or the WWV decoder; an RDS station's clock time sets it if it is not set.
  A firmware update over USB DFU sets the clock back by about 0.2 s; `make flash-dfu` sets
  it from the PC afterwards. `status` shows the RTC against the running clock.
- After the battery has been taken out, the real-time clock can come back with the wrong
  time (seen on one radio; FT8 then decoded nothing). The radio cannot tell how far off it
  is, so it says so: the boot log reads "it may be off", and FT8, FT4, WSPR and NCDXF show
  "Clock may be off (power was lost): sync it" on the decode lines. Sync time, `make
  settime`, Set clock, WWV or a locked FT8 time sync clears it. Switching off with the power
  button does not cause it.
- The radio learns how fast the real-time clock's crystal runs. While the radio is on,
  it compares the clock with the TCXO for 2 hours. If the clock is more than 0.7 ppm
  out, the radio trims it (RTC calibration, steps of 0.95 ppm) and keeps the trim in
  the settings. The `status` console command shows the trim. A watch crystal can be
  30 ppm out, which is 2.6 s a day.
- Crash recovery: on a fault, the firmware records where it happened and restarts. A
  watchdog restarts the radio after about 8 s if it hangs. After a crash or hang, the
  next boot starts with the decoder off, and the console shows the reset cause.
- Clock start-up has timeouts. If the TCXO does not start, the CPU runs from its
  internal oscillator instead of hanging. The tuner shares the TCXO, so nothing is
  received, but the display, USB console and DFU still work. The boot log and `status`
  show the `oscillator:` line.

## Known limitations
- The S-meter reads about 2 dB low on 10 m, and was calibrated on 80 to 10 m only.
- The attenuator, LF preselector and SW antenna select need the optional HF board
  (manual §6.4/§6.6), which the owner's radio does not have. The firmware drives the
  board like stock: its power (PD9), the shift register, and the SW antenna relay
  (50 Ohm / Hi-Z, Hi-Z only at or below 50 MHz). A tester with the board confirmed
  reception (issue #7); the attenuator, preselector and Hi-Z path are not checked yet.
- WFM stereo output to the headphones is new and not yet checked by ear (left and right
  could be swapped).
- Stock's USB audio output (PC to radio) and USB network functions are not provided.
- The screen on a PC needs Chrome or Edge (Web Serial). Colours are sent at 16 bits per
  pixel, so the copy can differ very slightly from the radio's 18-bit panel.
- The USB ID `1209:0001` is a test ID.
- Settings carry forward from older images, but not back: an older image does not read a
  newer settings record (924 bytes in 1.0, 928 in 1.0.1) and starts with its defaults.

## Build and flash

To install without building, download the image from the latest GitHub Release (or use
the one in `firmware/`) and follow `firmware/Install.md`. CI builds and tests every
push; pushing a `v*` tag publishes a Release with the images.

You need `arm-none-eabi-gcc` 13 or newer (CI and the images in `firmware/` use 14.2),
GNU make, `dfu-util` 0.9 or newer, and a C compiler
for the host tests.

```bash
make              # firmware: build/malahit.{elf,bin,hex}
make test         # host tests: drivers vs stock golden vectors, DSP, every decoder
make smoke        # boot the firmware in Unicorn and compare its hardware set-up with stock
make dfu          # ask the running open firmware to enter DFU
make flash-dfu    # write build/malahit.bin over USB DFU, then set the clock (make settime)
make settime      # set the radio's clock and date from the PC
```

**Coastline for the AIS chart (optional):** the chart draws land from a file in flash bank
2, which DFU cannot write, so the firmware writes it. The firmware update page
(`web/flash.html`, step 5) loads it from Chrome or Edge: it downloads `coast.bin` from
`firmware/` (Natural Earth 1:10m land 5.1.1, built by `tools/coast.py`), or takes a file you
choose. From the command line,
download Natural Earth 1:10m land
([ne_10m_land.zip](https://naciscdn.org/naturalearth/10m/physical/ne_10m_land.zip), public
domain, 3 MB), then, with no other program on the radio's serial port:

```bash
python3 tools/coast.py build ne_10m_land.zip coast.bin   # the whole world, ~0.85 MB
python3 tools/coast.py load coast.bin                     # ~1.5 min; needs pyserial
```

The file stays through firmware updates. Console `coast` reports it, `coast erase` removes it.

**First flash from stock:** switch the radio off. Hold the volume-knob button, connect
USB, press the power button, then release the knob. Then run `make flash-dfu`.
**Back up your stock flash first:** `docs/BENCH-BRINGUP.md` gives the steps. If the
firmware ever fails to start, DFU is still available with the volume-knob button, or
with jumpers JP1 and JP3 (BOOT0) fitted.

## Repository layout

```
app/        main loop and FreeRTOS tasks, radio control, settings (FRAM), CAT, USB descriptors
hal/        STM32 clocks, GPIO, SAI/DMA, MPU, USB (TinyUSB CDC + UAC1), DFU, FRAM, RTC,
            fault capture and watchdog
drivers/    portable chip drivers: MSI001, NAU88C22, front end, ILI9488, FT6x36, encoders
dsp/        portable DSP: RX chain (all modes), RDS, AGC/NR/EQ/squelch, noise blanker,
            spectrum FFT, 32 kHz and 160 kHz I/Q taps for the decoders
ui/         graphics, fonts, spectrum/waterfall, screens and menus, console,
            screen mirror for the PC
decoders/   FT8/FT4, WSPR, CW, RTTY, NAVTEX, WEFAX, RS41, iMet-4, SRS-C50, Horus, APRS, AIS, POCSAG, SSTV, M17,
            ISM (433.92 MHz OOK), LoRa/Meshtastic, NCDXF beacons, WWV/WWVH, time sync, geometry
host/       PC tests (make test)
web/        browser pages: screen mirror (index.html) and firmware update (flash.html), with their tests
tools/      filter design, font generation, Unicorn boot test
third_party/  pinned copies: FreeRTOS-Kernel, ft8_lib, TinyUSB, CMSIS, codec2 (see third_party/VERSIONS.txt)
docs/       verified stock findings, roadmap, bench bring-up guide
```

## Documentation
- [Wiki](https://github.com/VK3TR/Cooee.SDR/wiki): the user guide (installing, using
  the radio, decoders, USB connections, building).
- `docs/BENCH-BRINGUP.md`: back up, flash, controls, console commands, decoders.
- `docs/ROADMAP.md`: feature status.
- `docs/FREERTOS-PORT.md` and `docs/FREERTOS-CHECKLIST.md`: the FreeRTOS design, its
  measurements, and the regression checklist against the earlier firmware.
- `docs/stock-1.10d-verified-findings.md`: hardware facts recovered from the stock
  firmware. Where older documents disagree with it, this document is correct.

## Licence

GPL v3 (see `LICENSE`).

## Credits

- **Malahit-DSP1:** receiver and original firmware by Georgy, RX9CIM
  ([malahiteam.com](https://malahiteam.com)). This project would not be possible without
  his excellent design. The codec start-up settings come from his firmware.
- **Open-source code:**
  - ft8_lib (MIT), with KISS FFT (BSD)
  - TinyUSB (MIT)
  - CMSIS and the STM32H7 device headers (Apache-2.0)
  - wsprd, from WSJT-X (GPL v3): ported into the WSPR decoder
  - horusdemodlib (LGPL-2.1, used under GPL v3): ported into the Horus decoder
  - Codec 2 (LGPL-2.1, used under GPL v3, by David Rowe VK5DGR and contributors): its
    decoder, unmodified, plays M17 voice (third_party/codec2)
  - DeepCW (MIT): neural Morse model weights, repacked (third_party/deepcw)
  - HamNoise (MIT): third_party/hamnoise (not built); its v3 was a teacher in training the
    Cooee NR voice network
  - LibriSpeech (CC BY 4.0, V. Panayotov et al.): the speech the Cooee NR voice network
    was trained on (`tools/nr_train`)
  - GALENA SDR (GPL v3, by Selenium2106, a fork of Cooee SDR): the FT8 time sync on slots
    with 1-2 decodes, the idle sleep in the main loop, the RDS one-bit repair, the smoothed
    waterfall, the auto notch, the touch filter, the RDS clock time and the cubic noise-blanker fill are
    ported from it; the waterfall gamma and the browser page's Sync time follow its ideas
  - DL8LDN's patches (GPL v3, issue #16): the ISM decoder (protocol layouts after rtl_433,
    GPL-2.0-or-later), USB audio buffers on the heap only while USB audio is on, the USB audio
    fill control, the audio scope's noise floor inside the filter, the colour themes, and the
    `__ror` fix for older toolchains; Auto level for the spectrum and waterfall (issue #24)
  - ulcaf (issue #29): the Sharp look's values, and the reports that led to the auto level's
    headroom and its steady floor while tuning
  - The EiBi shortwave schedule (by Eike Bierwirth, www.eibispace.de: free to use, copy and
    distribute, also in other software): packed into `ui/stations_gen.c` by `tools/eibi_pack.py`
  - DeepSDR 101 open firmware (by gmtii): the ideas for tap-to-snap, the NCDXF beacon mode,
    the time-signal decoder and the station names. No code from it is used
  - DejaVu fonts (Bitstream Vera licence, `ui/FONTS-LICENSE.txt`)
  - Natural Earth map data (public domain): the 1:110m countries in the firmware, and 1:10m land
    for the AIS chart's coastline file (`tools/coast.py`)

Versions and sources: `third_party/VERSIONS.txt`.
