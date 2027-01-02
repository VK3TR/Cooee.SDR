# Roadmap to full stock parity + new decoders

Legend: ✅ done & verified on host/emulator · 🔶 written, needs bench · ⬜ to do

## Release 1.0 (2026-12-31)
- ✅ The FreeRTOS port (`docs/FREERTOS-PORT.md`) became `main` (46e522d) and is tagged `v1.0`,
  the first numbered release. Its regression checklist against the single-loop firmware is
  `docs/FREERTOS-CHECKLIST.md`. Before the merge: a 7.5 h VHF/UHF soak and the HF soak on the
  radio, no resets; CI passed on the merged tree. The image in `firmware/` is built from the tag.
- Settings carry forward from older images, not back: an image from before 1.0 rejects the
  1.0 settings record (924 bytes) and starts with its defaults.
- Everything below that was on the freertos-port branch is in 1.0.

## Release 1.0.8 (2027-01-02)
- Tagged `v1.0.8`; the image in `firmware/` is built from the tag. Settings are as in 1.0.1.
- ✅ The spectrum's passband shading is brighter and has a 1 px line at each edge (ulcaf, issue
  #46), both made from the theme's band and marker colours, so the filter's width reads at a
  glance in every theme. Host-tested (`test_ui`); on the radio (Dark teal, 7074 kHz USB), and
  from a power-on.
- 8 h HF run on the radio (2027-01-01 11:32-19:32 UTC, 1.0.7 code, from a power-on): 22 steps
  through FT8, FT4, WSPR, WEFAX, CW, RTTY, NAVTEX, WWV, SSTV and NCDXF, and AM, SAM, LSB, USB
  and CW listening, 80-20 m and 774 kHz. No reset, fault, underrun or log drop; every decoder
  started (FT8 with 6.7 KB heap spare, after WEFAX and SSTV too); decode task stack 6832 of
  8192 bytes. Decodes: FT8 2295 (40 m 2023, 20 m 197, 80 m 75), FT4 55, WSPR 38 spots. AM/SAM
  on 774 kHz at -33 dBm: the overload back-off took the IF gain to 0 dB and gave it back within
  6 s on 40 m; SAM stayed locked. RTTY, NAVTEX, SSTV and the CW decoder had nothing to decode.
- 🔶 The CW decoder's letters go to the console without a line end, so they run into the next
  console line ("Dtasks: ..."). Seen in that run's log; the screen not checked.
- 🔶 The FT8 time sync corrected the RTC 5 times in that run (-838, +1344, -508, -86, +141 ms),
  the first 1 min after the clock was set from NTP. Decode DT stayed near 0 s; the radio's clock
  was not compared with UTC afterwards.

## Release 1.0.7 (2027-01-01)
- Tagged `v1.0.7`; the image in `firmware/` is built from the tag. Settings are as in 1.0.1.
- ✅ RDS view, from vladisslav2011's tests on European stations (issue #41):
  - RadioText still coming is shown dim, with '.' for the characters not yet received. On a
    poor or over-deviated signal the A/B flag could change before the last segment came, and
    the RT line stayed empty. A complete text is shown as before.
  - CR LF between lines ("Station\r\nFrequency\r\n...") is read as a line break (a space);
    the text went only to the first CR. A CR on its own still ends the text (EN 50067).
  - PI 0000 (misconfigured encoders) shows as 0000; the view said "searching" whenever such a
    station lost lock.
  - The constellation is redrawn every 50 ms, not 250 ms: it holds the last 64 symbols (54 ms),
    so most were never drawn. UI load with the view open on 105.1 MHz: 29.0 % at 50 ms, 29.8 %
    at 250 ms (the same within the noise).
  Host-tested (`test_rds`, `test_ui`); on the radio on a Melbourne station (a partial RadioText
  shown dim, then the complete text); CR LF and PI 0000 not yet seen on air.
  Started normally from a power-on with the battery disconnected.

## Release 1.0.6 (2027-01-01)
- Tagged `v1.0.6`; the image in `firmware/` is built from the tag. Settings are as in 1.0.1.
- ✅ S-meter peak hold (DL8LDN, issue #42), bar and dial; on the radio. Details under M3.
- ✅ ISM: inFactory and Acurite 606TX (DL8LDN, issue #42); on air with his sensors, host-tested
  here. Details under M5.

## Release 1.0.5 (2027-01-01)
- Tagged `v1.0.5`; the image in `firmware/` is built from the tag. Settings are as in 1.0.1.
- ✅ FT8 after AIS: the AIS chart's land bitmap (8.4 KB) was freed only at the next screen
  redraw, after the new decoder had asked for memory, and after a failed start the map's spot
  store (17 KB) opened low in the heap, so every retry failed too. With USB audio on, FT8 found
  324,140 B in one piece against its ~328 KB. The land now goes with the AIS table and the
  store is closed before a decoder starts. On the radio (AIS chart, then FT8, four times; from
  a power-on); the retry after a failed start is host-tested only.
- ✅ Log scale on the azimuth map (issue #43: spots near home could not be picked). A long
  press on the map switches linear <-> log: radius log10(1 + km / 100) / log10(1 + 20 015 / 100)
  (100 km at 0.13 R, 1000 km at 0.45, 10 000 km at 0.87), rings at 100, 1000 and 10 000 km,
  bearings as before. Its land: the coastline file (ui/coast.c, the whole Earth in slices of
  20 000 points from the main loop, wm_work; 17 ms on the host), else the 1 degree grid. A ring
  around the antipode but not home flips every row (even-odd would fill its outside); checked
  against a 0.1 degree raster of Natural Earth for Melbourne, England, New Zealand and Spain
  (antipode on land): 0.6-2.1 % of pixels differ, all along coasts. The header's SCOPE / MAP
  goes back to the scope (a long press did). Host-tested (test_coast, test_ui); on the radio
  (Melbourne, log view land from the coastline file).
- ✅ AIS chart: a long press switches log <-> linear (radius km / 100, a ring at 50 km), both
  to 100 km; the land drawn for each. SCOPE in the title line goes back (a long press did).
  Host-tested (test_ui); on the radio.
- 🔶 A tap again on the selected spot (azimuth map) or mark (AIS chart) selects the next one within
  reach (10 px, 14 px), in turn, so spots in one place can all be read. Host-tested; on the
  radio for ships on the AIS chart (FT8 spots on the azimuth map not yet tried).

## Release 1.0.4 (2027-01-01)
- Tagged `v1.0.4`; the image in `firmware/` is built from the tag. Settings are as in 1.0.1.
- ✅ AIS byte order fixed. Up to 1.0.3 the decoder reversed the bits of every payload byte a
  second time, so ships showed wrong MMSIs, types and positions (in the NMEA too), and names
  never came (types 5, 19 and 21 were dropped). The host test's transmitter had the same
  mistake, so the test passed. Found in an 8 h log on the owner's radio (2026-12-31): 11,791
  frames passed the CRC, and undone by hand they gave 48 real senders around Port Phillip, up to
  76 km. Host-tested (the corrected test fails on the old decoder). On the radio (2027-01-01, 6 min,
  gain 12): 189 sentences, 22 senders, names from types 5, 21 and 24, two-part type 5 sentences,
  up to 71 km; power-on and battery disconnect tested.

- ✅ AIS chart: CHART in the info strip (AIS) puts a round chart in place of the panorama,
  north up, centred on the home locator, log range scale (radius = log10(1 + km) / log10(101):
  10 km at 0.52, 1 km at 0.15 of the radius, 100 km and beyond on the rim), a ring at 10 km,
  N E S W. Marks: a vessel under way a triangle along its heading, one at rest a dot, a base
  station a square, an aid to navigation a diamond; class A in the spot colour, class B in the
  text colour, dim after 10 min unheard, gone after 30. A tap on a mark shows its data at the
  right (name, MMSI, class, ship type, distance and bearing, status, speed, course, heading,
  call sign, destination, size, draught, when heard). SCOPE, or a long press on the chart (up to
  1.0.4; since then it switches the scale), goes
  back. The senders' table (ui/ais_chart.c, 64 senders, ~7.7 KB of heap while AIS runs) replaces
  the 48-entry names table. Host-tested (host/test_ui.c, ui_ais_chart.ppm). On the radio
  (2027-01-01): 29 of 30 senders heard on the chart, after a power cycle as well.
- ✅ AIS chart land: a coastline file in flash bank 2 (0x08100000, 1 MB, blank from stock; DFU
  cannot write it). tools/coast.py builds it from Natural Earth 1:10m land (public domain):
  lines simplified to 200 m, points at 1/1000 degree as varint steps, 6501 rings, 330 002
  points, 842 909 bytes, CRC-32; and loads it ("coast load N": 4 KB blocks, each acknowledged;
  the USB task collects, the main loop erases a 128 KB sector when a block starts one and
  programs 256-bit words, hal/flash2.c; bank 1 is never addressed). ui/coast.c fills the chart's
  log projection by the edge-flag method (rings near the chart only; edges near home split so
  that they bend with the scale): 0.8 ms on the host for QF22lb. Without a file: "no land".
  Host-tested (host/test_coast.c: island, continent with lakes, far rings, file checks, a file
  from the Python tool; test_ui: land drawn, a bad CRC draws none). On the radio (2027-01-01): the
  843 KB file loaded in 89 s (0.43 s a 4 KB block) and checked; the chart's land matches the host
  render (99 % of pixels), shore base stations on the coast, ships in the bay; the file and the
  land still there after a power cycle. Natural Earth 1:10m is ~1 km out in places, which the log
  scale shows near the centre (one test locator's centre, on land, drawn in the water): accepted,
  a finer world coastline does not fit in 1 MB.
- 🔶 The firmware update page loads the coastline file (web/flash.html step 5): coast.bin from
  firmware/ on GitHub (published 2027-01-01, the file loaded on the owner's radio; the page checks
  its header and CRC-32), or a file
  chosen; it reads "coast" first and says when the radio already has that file, then sends it
  as tools/coast.py does. Host-tested (web/test_flash.js: the checks against a file made by
  tools/coast.py, the upload to a simulated console, the radio's error, older firmware); not
  yet tried in a browser on the radio.

## Release 1.0.3 (2026-12-31)
- Tagged `v1.0.3`; the image in `firmware/` is built from the tag.
- ✅ RDS view on WFM (see M4): the RDS data and a constellation in place of the panorama; a new
  frequency clears the last station's RDS data (the bug found in PR #33 by vladisslav2011). On
  the owner's radio (2026-12-31): 105.1 MHz PI, PS, PTY, RT and clock time, lock 99 %, BLER 0 %;
  a retune to 104.3 MHz cleared the old station's data at once; DSP load 28.2 %, no underruns;
  power-on and battery disconnect tested. The AF list is host-tested only: neither station
  sent AF codes while watched. Settings are as in 1.0.1.

## Release 1.0.2 (2026-12-31)
- Tagged `v1.0.2`; the image in `firmware/` is built from the tag.
- ✅ Touch off (volume-knob press) hibernates the touch controller (A5 = 03), as the screen-off
  does, so it stops scanning the panel: on a clone its drive showed as peaks on 160 m with a
  telescopic antenna (vladisslav2011, PR #32). Touch on wakes it with a reset (300 ms boot); a
  screen wake while touch is off leaves it asleep. Still not saved. The main loop keeps the
  chip's state in one place (ft6x36_keep). On the owner's radio (2026-12-31): touch off, screen
  off/on and touch on log and behave as intended; power-on and battery disconnect tested. The
  noise itself did not show there (1.850 MHz, a short vertical: scanning or hibernated, the
  same S-meter, IQ level and noise profile within about 1 dB).

## Release 1.0.1 (2026-12-31)
- Tagged `v1.0.1`; the image in `firmware/` is built from the tag.
- ✅ MENU > Radio > PGA boost (console `pgaboost on|off`): the codec's +20 dB I/Q boost
  (NAU88C22 R47/R48 bit 8), on from reset as stock leaves it; off takes 20 dB off the level at
  the ADC, and the S-meter, panorama and scan levels take it into account. Idea and first patch
  by vladisslav2011 (PR #31, tested on a clone). A new field at the end of the settings record
  (928 bytes): a 1.0 record loads with the boost on; 1.0 rejects the new record. On the radio
  (2026-12-31, IF gain 12): 774 kHz AM, boost off: IQ peak -9 -> -29 dBFS, S-meter -63 dBm both
  ways; a quiet 7.171 MHz: the noise floor -119 -> -116..-117 dBm with it off (the codec's own
  noise shows), so it stays on by default. The setting survives a power cycle and a battery
  disconnect.

## M1 — foundation (done)
- ✅ Stock facts recovered: Fs 160 kHz, SAI/DMA, clocks, codec init, MSI001 tuning,
  band lines, LF preselector, attenuator (`docs/stock-1.10d-verified-findings.md`)
- ✅ Drivers bit-exact to stock (host golden tests): msi001, frontend; codec sequence
  checked in the boot emulation
- ✅ Clock/SAI/DMA/MPU HAL; firmware boots to the main loop in Unicorn with stock
  register values (`make smoke`)
- ✅ RX chain 160 kHz IQ → 16 kHz, USB/LSB/CW/AM demod; sideband rejection tested
- ✅ FT8 / FT4 decoding end-to-end from simulated stock-format IQ
  (FT8 100 % to −17 dB, ~50 % at −18/−19 dB; FT4 100 % to −13 dB), DT ±0.04 s, SNR ±1 dB
- ✅ FT8-DT time sync: 1.35 s error → ±25 ms in 4 slots, clock never runs backwards
- ✅ Bench build: tunes 14.074 USB, speaker audio, FT8 log (bench 2026-12-11)

## M2 — bench bring-up (owner + assistant) → `docs/BENCH-BRINGUP.md`
- ✅ Flash backup over USB DFU (owner's radio, read twice, identical); restore not yet tested
- ✅ DFU entry as stock (volume-encoder button / PA1 at power-on → ROM bootloader), plus a
  `dfu` console command (`make dfu`); emulated boot checks all three paths
- ✅ USB serial log + console (TinyUSB CDC ACM on USB2_OTG_FS, stock pin/clock set-up);
  log buffered until a terminal opens the port
- ✅ First flash over DFU, USB port enumerates, DFU entry from the open firmware (`make dfu`, used for every flash since)
- ✅ First boot, I/Q level, SSB audio, FT8 decodes on 40 m and 20 m

## M3 — display & input
- ✅ ILI9488 driver: stock init sequence (golden test + emulated boot), SPI3 mode 3 @60 MHz,
  18 bpp, DMA1 S2 strips; frame-buffer-less gfx with anti-aliased DejaVu fonts
- ✅ Touch: FocalTech FT6236/FT6336U @0x38 identified from stock; init, rotation mapping,
  jitter filter as stock; bench: coordinates correct
- ✅ Backlight TIM4 CH3 (62.5 kHz as stock, 1 kHz since 2026-12-26, issue #18); MENU > Display
  brightness (one setting since 2026-12-28; dims to 40 % of it), dim/sleep timers
- ✅ Encoders + knob buttons (ADC ladder on PA1, bench-verified), encoder reverse from settings
- ✅ Knob detents (2026-12-29, issue #23; fix found by vladisslav2011): MENU > Input > Knob
  detents, Half cycle (2 edges per click, the default) or Full cycle (4). Every radio checked
  has half-cycle encoders (the owner's and the reporter's); with the old 4 each step took two
  clicks. The Touch category is now Input, with the knob reverse rows and Haptic moved there
  from System. On the owner's radio 2 edges per click gives a step per click (tried as the
  first version's Half step, before 2 became the default)
- ✅ Power button: short = display off/on, hold = save settings + power off as stock: MCU Standby,
  woken by the button (bench 2026-12-14; releasing PC6 alone left the CPU running on the battery)
- ✅ S-meter in dBm: gain-compensated passband level (stock's band-dependent LNA GR correction
  −24/−7/−4.5 dB applied), calibrated 2026-12-25 with a tinySA through fixed pads: linear S1 to
  S9+40 on 20 m, S9 the same on 80/40/20 m, 10 m 2 dB low; 🔶 not checked above 30 MHz
- ✅ Analogue S-meter dial (a tap on the S-meter swaps it with the bar; after PR2RG, issue #25):
  theme colours; a moving needle redraws only the pixels near it. On the radio 2026-12-29, also
  after a power-on with the battery disconnected. UI CPU on an NFM signal at -83 dBm, 40 s each:
  dial 19.5 %, bar 19.5 %; a 30 dB swing of the needle adds about 1 % for a second
- ✅ S-meter peak hold (by DL8LDN): the highest level stays for 1.2 s, then falls one bar
  segment every 60 ms (counted from the time, not the screen frames); the bar marks that
  segment, the dial a tick on the arc. Host-tested; on the radio by DL8LDN (issue #42) and by
  VK3TR (2027-01-01, bar and dial, from a power-on)

## M4 — receiver feature parity
- 🔶 VLF (2026-12-29, issue #26): the dial goes down to 10 kHz (was 50 kHz), by the knob,
  keypad, console `tune`/`mem` and the web memory editor. Below a 50 kHz dial the tuner LO
  stays at 38 kHz or more, the lowest the 50 kHz floor set, and goes above the dial if needed.
  Host-tested; not yet checked on the radio or on air below 50 kHz. The spectrum and
  waterfall are blank below 10 kHz in every view. The 480/960 kHz views no longer tune
  segments below a 38 kHz LO: below a ~430 kHz dial they wrapped to ~4.29 GHz and showed
  the wrong signals there
- 🔶 NFM voice compressor (2026-12-29, from GALENA SDR 0.5.4): DSP > AGC > Voice comp, Off
  (default) / Low / Mid / High, before the AGC; host test +1.4 / +2.2 / +3.3 dB mean voice level
  at the same peak. Not yet heard on air
- ✅ RDS view (WFM): the **RDS** switch on the info strip puts PI, PS, programme type (RDS names,
  not RBDS), TP/TA/music, RadioText, clock time, alternative frequencies (AF), the group types
  seen and a constellation of the RDS symbols (with lock, carrier offset, block error rate) in
  place of the panorama. A new frequency clears the last station's RDS data (found in PR #33 by
  vladisslav2011). Host-tested (`test_rds`, `test_rx_modes`, `test_ui`); on the radio in 1.0.3
  (two Melbourne stations); 🔶 the AF list not yet seen on air
- ✅ NFM, WFM mono/stereo + RDS (PS on the info strip), SAM/SAM-U/SAM-L, variable filters
  (FILTER screen + knobs), manual notch: host-tested (`host/test_rx_modes`), in the firmware;
  🔶 bench: WFM/NFM need an FM antenna (WFM stereo now reaches the speaker/headphones: L/R slot order unverified)
- ✅ AGC OFF/FAST/MEDIUM/SLOW/LONG, NB (IQ blanker), NR (spectral / CW LMS), squelch +
  adaptive SQL, EQ presets (WFM): host-tested (`host/test_audio_proc`), in the firmware.
  Value ranges and time constants are ours (stock's not recovered)
- ✅ Neural NR (2026-12-23): Cooee NR, our own voice network (`tools/nr_train`: 57 k
  parameters, trained on LibriSpeech and noise recorded on the radio), +6.85 dB SI-SDR;
  26.7 % of the CPU in slices over the audio interrupts
- ✅ Neural NR for CW (2026-12-25): Cooee NR c12, the same engine with bands made for CW. On
  112 on-air clips with real noise added, at level 5 it improves SI-SDR by 3-9 dB, and the
  CW decoder's character errors at 0 dB SNR (500 Hz) fall from 93 % to 60 %
- ✅ Back-ports from GALENA SDR (Selenium2106's fork, 2026-12-23): FT8 time sync steers on
  slots with 1-2 decodes (half the correction, locks after 2 agreeing slots), `__WFI()`
  idle sleep in the main loop (DSP load 29.5 → 27.7 %), RDS one-bit repair of C/D blocks
  with text confirmed twice, waterfall from the averaged level smoothed 1-2-1
- ✅ More from GALENA SDR (2026-12-23): DSP > Tone > Auto notch (NLMS, Light 1.7 % /
  Strong 6.2 % DSP load, 28-34 dB off a tone), MENU > Input > Touch filter (40/60/80 ms),
  RDS clock time (4A) sets an unset clock, or only the date when the RTC has none
  (bench: Triple M 105.1 Melbourne). FT8: a slot with one decode corrects only beyond
  300 ms. Map paths to the QTH are white
- ✅ SAM-U / SAM-L (2026-12-23): MODE > SAM tapped again steps the sideband; the PLL lock is
  logged (`sam:`); bench: 774 kHz locked in all three
- ✅ Noise blanker fill at the dial (2026-12-23): configs 3-6 interpolate with the dial's 12 kHz
  offset turned out (strong carrier: 0.3 → 37.6 dB with config 4), cubic configs 5-6 from GALENA
  SDR; DSP > AGC > Manual gain -60..+60 dB (was a fixed +20)
- ✅ FT8/FT4 heap (2026-12-23): the NR voice network and the 208-row waterfall had left
  264 KB of heap, short of FT8's 328 KB, so FT8/FT4 did not start (c44ed0e to ab0eb7c).
  The neural NR state is now on the heap only while NR N is on, and CPU-only scratch is in
  ITCM: heap 361 KB
- ✅ USB audio rings on the heap only while USB audio is on (DL8LDN): heap 377 KB, FT8
  starts with 32 KB to spare (2026-12-24)
- ✅ FT8 with USB audio on: the map's spot store (17 KB) was opened before the decoder and left
  FT8 3.5 KB short with the 22 KB USB audio rings (radio 2026-12-28: "start failed (heap)", no
  decodes, no message on screen). The store now opens after the decoder and takes what is left
  (1024 spots, or 512/256/128 when short). On the radio with USB audio on: FT8 decodes
  (2026-12-28). A decoder that cannot get its memory now says so on the decode lines
  ("FT8 cannot start: not enough memory", and that USB audio holds 22 KB when it is on)
- ✅ USB audio fill control (DL8LDN): no more short packets before each SAI block (were
  15-17/s I/Q, 59-71/s audio); 0 under / 0 over on the bench (2026-12-24)
- ✅ MENU > Radio / System: LNA/MIX GR, RF gain, preamp, ATT, antenna, F-correct, encoder reverse, Vbat
- ✅ Overload protection (ours): IF gain backs off while the codec clips (bench: local AM)
- ✅ Tuner DC offset (2026-12-29): the tuner now runs its continuous DC calibration (stock's
  tune-struct byte 11). Before, the offset was frozen at the boot calibration: away from the
  boot frequency and gain one I/Q channel could sit at the codec's rail and read exact zeros
  (bench: Q stuck at 1090 and 1300 MHz, IF gain 30-40, and at 145 MHz). Now I about -3000,
  Q +700..+1000 at 145-1300 MHz, gain 20-40 (radio, also after a power-off/on). It leaves a
  dip of about +-150 Hz at the LO. AM at 774 kHz and WFM listened to: no change heard
- ✅ Scope DC reject fills that dip (2026-12-29): a bin below the floor near the LO is lifted
  to it (at most 20 dB), judged from its own average so a signal in the dip still shows;
  host test: dip -8.1 dB raw, +0.3 dB filled, a tone in it lifted -0.1 dB. Radio: the WFM
  line is gone at 4x (40 kHz)
- ⬜ The 20/10/5 kHz views (the 32 kHz tap) have no DC reject: in WFM they show the dip as
  a thin dark line at the dial (before: the noise hump as a bright one). Cosmetic
- 🔶 ATT/preselector and the SW antenna relay (50 Ω / Hi-Z, Hi-Z only up to 50 MHz): driven as
  stock; they need the optional HF board, not fitted on the owner's radio. A tester with the
  board confirmed reception (issue #7); the attenuator, preselector and Hi-Z path are unchecked
- ✅ Stock's LO offset (tune struct +0x30) investigated: 0 at boot, no writer found, so stock
  tunes LO = dial. We keep a fixed 12 kHz shift (0 for WFM) to stay off the DC spike

## M5 — decoders
- ✅ FT8/FT4 on air (bench: 40 m and 20 m); RTC + DT time sync
- ✅ CW (auto speed, optional auto pitch), RTTY (45.45/50/75 Bd, all shifts, reverse; Auto finds tones,
  shift, baud, polarity and stop bits):
  host-tested; 🔶 on air
- ✅ WSPR-2 (wsprd port, 100 % to −29 dB on the host, 143 KB static RAM); decodes on air
- ✅ Balloon tracking: SONDE (Vaisala RS41, InterMet iMet-4 and Meteolabor SRS-C50 weather balloons, own 32 kHz I/Q tap) and HORUS (Horus Binary v1/v2 + UKHAS RTTY, horusdemodlib port), range/bearing/elevation from `qth`; 🔶 on air
- ✅ APRS (AFSK 1200, Mic-E/compressed/objects/messages) and SSTV (Robot/Martin/Scottie/PD,
  picture view) and AIS (both channels, NMEA out; byte order fixed after 1.0.3, see above):
  decode on air
- ✅ M17 phase 1 (receive): LSF callsigns/type/CAN, late join from the LICH, META text,
  SMS packets; host-tested (spec transmitter, AWGN, +-1 kHz, +-100 ppm). Not yet heard on air
- ✅ M17 phase 2: Codec 2 voice (3200 and 1600) on the speaker, in its own task with a
  21 KB stack from the heap while M17 runs; the FM buzz muted during a stream. Host-tested
  (bit-exact plumbing, Codec 2 encoder test speech); not yet heard on air. Image +19 KB
- ✅ M17 moved from DECODE to the MODE screen (NFM + the M17 receiver; the settings record is
  unchanged: another mode leaves M17, an older record with M17 loads in NFM)
- ✅ ISM 433.92 MHz OOK (DL8LDN, issue #16): Nexus, Prologue, Acurite 606/609, inFactory, Oregon v2.1, WH2,
  EV1527, and an analysis of unknown pulse trains; ±10 kHz from the 32 kHz I/Q, ±20 (default)
  or ±40 kHz from the 160 kHz I/Q. Nexus decodes on air (2026-12-24); inFactory and Acurite 606TX
  (DL8LDN, issue #42) on air with his sensors; the others host-tested
- ✅ POCSAG (512/1200/2400), WEFAX (120/576, picture view, BoM VMC/VMW in BAND memory page 4),
  Meshtastic LongFast receive (LoRa through the ~145 kHz I/Q band, ~2.5 dB penalty in
  simulation): decode on air (2026-12-16)
- ✅ NAVTEX (SITOR-B): host-tested, in the firmware; 🔶 on air
- ✅ NCDXF/IARU beacons (2026-12-26): the 18-beacon schedule from the clock, the four dashes
  of each 10 s slot measured (weakest heard, SNR), km/bearing; all beacons marked on the maps,
  paths and lines only for those heard.
  Host-tested; on air the schedule runs. 🔶 First beacons heard 2027-01-01 at sunrise on 20 m:
  OH2B and ZL6B, 2 of 4 dashes at +4 dB, one slot each (marginal); nothing in the other 20 min.
- ✅ WWV/WWVH time code (2026-12-26): 100 Hz BCD from the 32 kHz I/Q, two agreeing frames set
  the clock (step or slew) and the RTC, less the radio path. Host-tested to ~12 dB CNR in
  ±300 Hz; on air it locks to the seconds, 🔶 no frame decoded yet. WWVH 10 MHz at night
  (2027-01-01, 02:17-02:42 local): -90 dBm, SNR 17 dB, SAM locked 71 % of the time, fading; no frame.
- ✅ FT8/FT4 sensitivity: fine demodulation from stored baseband, a-priori (CQ, MYCALL via
  console `mycall`), signal subtraction, 2 passes. Host: 50 % point FT8 −18 → −20 dB, FT4
  −13 → −16 dB; crowded band +30 % (FT8) / +80 % (FT4); 0 false decodes in 2000 noise slots.
  🔶 decode time on the radio (estimate 1.1–2.0 s per crowded FT8 slot; 1.5 s budget set)
- ✅ Decoder UI: DECODE screen (one button per decoder, SONDE > for the types and HORUS), Min SNR, tap clears

## M6 — USB, storage, system
- ✅ USB: console + TS-480 CAT (replies as stock) + UAC1 audio (16 kHz audio, 160 kHz I/Q;
  MENU > System or one-shot `usbaudio`), bench: both streams record cleanly. Stock's audio-OUT
  stream and RNDIS/ECM are not offered
- ✅ Screen mirror: third CDC port + `web/index.html` (Web Serial) shows the screen on a PC
  and sends touch, knob turns and knob presses back. RLE RGB565 of every strip drawn, the
  waterfall scrolled on the PC (one new row per update, ~5 kB per spectrum update), whole
  screen resent for the PC only on connect or after a loss. `host/test_mirror` +
  `web/test_proto.js` check the decoded copy equals the panel. Bench 2026-12-14: port
  enumerates as if04, a 6 s capture decodes to the full screen (1119 frames, 0 errors);
  touches, long presses and knob turns sent to the radio work (bench 2026-12-27)
- ✅ Screen page audio: Listen plays the UAC1 audio input (voice processing off; from a file
  page, the default input), Mute radio speaker ('M' frame, PE1 off while the page is
  connected). Bench 2026-12-14: audio heard, mute on/off/close-unmutes in the log
- 🔶 Screen page FreeDV: RADE v1 and v2 decoded on the PC from the USB audio (rade_c +
  Opus/FARGAN as `web/rade.wasm`, 22 MB, loaded only when chosen; `tools/rade_web/build.sh`).
  `web/test_freedv.js` checks the resampler and, given the wasm and a recording, the decode.
  Off-air v1 recording: 96 % in sync, all 4 ends of over, 8x real time (Node, one core);
  headless Chrome with the recording as its microphone: sync in 5 s, speech played. Not yet on
  air from the radio; callsign (end-of-over text) not decoded. The wasm is committed and Pages
  serves it beside the page
- ✅ FRAM settings + 64 BAND memories (4 pages of 16; older records load unchanged) (bench: save/load across reboot)
- ✅ RTC on LSE (bench: keeps time across reboots); battery % (divider 1:2, confirmed by the schematic)
- ✅ Clock after a loss of supply (battery out, 2026-12-28): the RTC came back "set" but wrong and
  FT8 decoded nothing, silently. A power-on/brown-out reset that is not a Standby exit now marks
  the RTC's time doubtful: boot log and decode lines ask for a sync; any sync clears it.
  Host-tested (test_clock_trust); 🔶 on the radio: a battery-out start
- ✅ RTC drift learnt against the TCXO (2 h windows, RTC_CALR trim kept in the settings, 2026-12-26);
  main() zeroes D2/D3 SRAM statics at boot as it does AXI SRAM. 🔶 drift trim on the radio over hours
- ✅ Crash/hang recovery: fault capture to backup registers, IWDG ~8 s, reset cause in the log

## M7 — UI
- ✅ Volume knob button: press = touch panel off/on (screen on, TOUCH OFF chip, not saved),
  hold = output speaker → both → headphones (SPK+HP / HP chip); replaces press = output,
  hold = save now. Host-tested (test_ui); not yet on the radio
- ✅ Own layout (2026-12-22, replaces the stock-style screens): navigation rail (BAND,
  MODE, FILTER, DSP, DECODE, MENU), knob rail, header with frequency, S-meter + SNR and
  chips; BAND with amateur/broadcast tabs and 64 memories, MODE with the tuning step,
  FILTER passband screen, two-pane DSP and MENU lists, decoder screen, keypad, clock,
  locator, HW status, credits (`host/test_ui` renders every screen to `host/ui_*.ppm`)
- ✅ Spot map views: world map with zoom, azimuth map with spot selection; on the radio
- ✅ Tap to tune snaps onto the signal (carrier, CW tone at the pitch, SSB voice edge), on air
  2026-12-26; station names from the EiBi schedule over the spectrum, the tuned one in the
  strip, Heard/All filter with hysteresis and steady placement, Station knob (station to station),
  on air 2026-12-26 (the knob host-tested)
- ✅ Narrow spectrum widths 20 / 10 / 5 kHz from the 32 kHz I/Q tap (shared with its decoders),
  15.6 / 15.6 / 7.8 Hz bins, the scale bottom lowered 7 / 10 dB so the noise floor stays put;
  snap works in ~105 Hz groups then the fine peak or edge; on air 2026-12-26 (+3 % DSP load)
- ✅ FT8/FT4 and WSPR share their largest DTCM buffers (a linker overlay, cleared
  at each decoder start): DTCM 23 KB freer (129.7 KB -> 106.4 KB used); host-tested
- ✅ Colour themes from DL8LDN (issue #16): MENU > Display > Theme, Dark teal
  (as before), Blue, Amber, Light, Red night; hold MENU for the next. They replace Inverted
- ✅ From DL8LDN (issue #16): the decoders' standard frequencies (band plan) and the 64 BAND
  memories read, edited and written back from the browser page (mirror version 3, frames
  G/Q/Z/g and J/K/k; band plan FRAM record at 0x4400, labelled lists, format 2, his format 1
  still read); MENU > Decoders > Map centre (Pacific, Europe, Americas, Oceania). Host-tested;
  the page's blob code checked byte for byte against the C export
- ✅ Display noise (issue #18): backlight PWM 62.5 kHz -> 1 kHz and solid at 100 % (its lines
  and spurs at LF and 160 m gone, bench); screen off with the power button: panel asleep, no
  drawing, touch chip hibernated (the power button wakes it); console `emi` for the bench.
  GALENA's slower display SPI ("EMI bus") measured: no difference, not taken
- ✅ MENU / DSP lists page when they hold more than 8 rows (More / Back, the knob turns the page);
  Spectrum's Stations and Station knob had been off the screen
- ✅ MENU > Spectrum > Waterfall gamma (0.5-2.0, a lookup table; idea from GALENA SDR) and the
  browser page's Sync time (mirror frame 'U'; from GALENA's web console)
- ✅ MENU > Spectrum > Auto level (DL8LDN, issue #24; on by default): the noise floor 6 dB above
  the bottom, the strong signals under the top (35-70 dB), waterfall colours from the noise;
  Range / Waterfall gain / gamma show "Auto" and changing one turns it off; after a band, zoom
  or gain change the floor is taken at once for 15 rows (no band of bright rows)
- ✅ Auto level and Sharp (issue #29, ulcaf). A fast spin of the knob moved more
  than 50 kHz between main-loop passes, so the floor was retaken again and again and jumped; now
  a retune settles once, when the dial rests (3 rows) off the span the scale was set on. The
  trace's top followed the 4th strongest column, so an AM carrier (1-3 columns) ran off the top:
  now the strongest, with a span of 35-100 dB (was 70); the colours keep the 4th strongest.
  MENU > Spectrum > Sharp (off by default; the record's last padding byte, still 924 bytes): no
  1-2-1 softening of the waterfall, a 1 px trace, darker auto colours (dark 5 dB, noise level 24,
  span 14-24 dB, ulcaf's values). Host-tested (test_ui, test_settings). On the radio (power-on and
  battery tested): a fast knob spin 144-168 MHz kept the floor, then one re-level at rest; a -61 dBm
  MW carrier under the top; Sharp toggles; FT8 starts (6,820 bytes of heap spare)
- ✅ Spectrum shading shows what the demodulator takes (issue #28, oh6ux): WFM had
  shaded +-its FILTER setting, which its discriminator ignores; it now shades the whole +-80 kHz.
  NFM shades its channel as the DSP clamps it (2.5-8 kHz), SAM-U/SAM-L one sideband, and the
  audio scope the audio (NFM to its 3 kHz low-pass, WFM to ~7 kHz). The edges come from
  rx_band(), which shares the filter design's clamps (test_rx_modes: 693 cases agree). On the
  radio: WFM shaded edge to edge, NFM and LSB as before; SAM-U/L and the audio scope host-tested.
  Then (issue #30, oh6ux): SAM -> SAM-U -> SAM-L switched the audio but kept the first shading,
  because the retune that redraws it did not look at the SAM sideband; now one rule
  (settings_demod_changed) starts both. On the radio (power-on tested): SAM, SAM-U, SAM-L, SAM by the MODE tile on
  774 kHz: both sides, upper, lower, both.
- ✅ Number rows in MENU / DSP: a second tap on a selected row opens the keypad (OK, +/-; Freq
  correction typed in ppm); a fast knob turn moves 10 or 100 steps on wide rows (Freq correction
  was 0.01 ppm a click; issue #22)
- ✅ Freq correction shown in ppm (stored as before, Hz at 100 MHz = 0.01 ppm); measured on
  the bench (issue #22): it moves the tuner and scales with frequency, within 1 Hz from 5 to
  506 MHz; calibration in the wiki
- ✅ CI: the image size against the 1 MB ROM DFU limit in each run's summary, a warning past
  950 KB (895 KB on 2026-12-26)
- ✅ Station schedule packed smaller (2026-12-29): each entry a 32-bit word that
  points into programme (1,511) and time (1,770) tables, frequencies in their own table, the names
  in one block of text; labels that start their name share its text. B26: 125 KB → 73 KB, the
  image 52 KB smaller. Host test: every entry decodes to what the packer read (a checksum)
- ✅ Fonts packed smaller (2026-12-29): each glyph keeps only its ink box
  (tools/fontpack.py): the glyph data of both font sets 131 KB → 66 KB, the image 65 KB smaller
  (827 KB). Lossless: every glyph reads back as drawn (a checksum), and all 108 test screens are
  the same to the pixel
- ✅ CI: the `NN=1` build had passed 1 MB since the station-name schedule (613089e); `NN=1`
  now leaves the schedule out too (1036 KB)
- ✅ Power-off sends AR (.-.-.) at 20 wpm, 700 Hz, on the speaker (volume floor 40), raised-cosine
  keying (dsp/cw_beep.c, host/test_cw_beep); console `ar` plays it, on the radio 2026-12-26
- ✅ Neural decoders out of the default build (`make NN=1` adds them); image 535 KB
- ✅ `NN=1` retired: with the FreeRTOS port it reached 1 MB. The neural decoders
  stay host-tested; CI no longer builds an NN image
- ✅ Signal monitor (DECODE > MONITOR, ui/sigmon.c): the signals the spectrum
  shows in any width, with bandwidth, level over the floor, time on, last heard and
  LIVE/BURST/HEARD; a tap tunes (mode-aware, as tap to tune), a hold pins; sort, threshold
  10/15/20 dB, runs on in the background with a MON chip; console `mon`. Its table was 1.5 KB in
  D2 SRAM; with the scan (below) it is 256 rows on the heap while the monitor is on. An idea from a user's video of
  a scanner for Cooee; written from screenshots, none of its code. Host-tested
  (test_sigmon: no false signal in 300 s of noise, carrier within 2 Hz at 421 Hz a column,
  steady/burst states, a 2.4 kHz voice as one entry, retune and zoom, eviction; test_ui).
  On air for 6 hours on MW to 10 m at x1 (console only): no resets or underruns, ui task
  24.4 % with it off, 24.7 % on. That run showed AM sidebands split off as rows about 4 kHz
  from their carriers; in AM and SAM a signal within 4.5 kHz of a LIVE carrier and 6 dB under
  it now joins the carrier (host-tested, not yet on air). Taps and pins on the screen not yet
  tried on the radio.
- ⏳ Monitor scan (MONITOR > SCAN, app/main.c scan_*): sweeps FROM..TO, up to
  30 MHz wide, 120 kHz a step (the wide view's ISR sweep, 8 steps a batch, the front end's
  filters set per batch), every other sweep shifted 60 kHz past the LO's dead zone; each step's
  columns go to the monitor, whose times stretch with the sweep (sigmon_set_look) and whose
  floor is each step's own. 256 rows (8 KB heap while the monitor is on; its D2 table is gone,
  760 B freed). Tap a row: the dial goes there, the scan goes on (muted); LISTEN (audio; the table held, its
  times moved on by the pause afterwards: sigmon_shift), RESUME, END;
  console `scan A B`. The decoders are off while the monitor is on. Host-tested (test_sigmon:
  a 4-6 MHz scan of 48 carriers on step edges and LOs, one entry each, all LIVE, on-time,
  states at 4 s sweeps; test_ui; test_console). On the radio (2026-12-30): 1-31 MHz, 250 steps,
  a sweep of 4.87-5.01 s (~20 ms a step), 110 signals after 8 sweeps; 144-148 MHz 0.65 s; MW
  scanned. Known limit: a sharp
  step in the noise floor inside one 120 kHz step gives that step false rows (one floor a
  step).
- ⏳ FT8 after the monitor, a scan or the wide view: newlib-nano's malloc never
  grows the free chunk at the top of the heap, so after a feature had grown the heap and freed it,
  FT8's ~328 KB did not fit (on the radio: 81,784 bytes free on top + 259,956 unclaimed, "FT8 start
  failed (heap)"). start_decoder now gives the top chunk back first (heap_trim); console `heap`
  lists the blocks. On the radio: the same sequence from a fresh heap, FT8 started and decoded.
- ⏳ Monitor: frequency from the FFT bins, and a mode for each row. A column is the
  strongest of ~5 bins, and a parabola through the columns put carriers 100-200 Hz off (VK3TR:
  a 1026 kHz MW carrier read off frequency); spec_fft_peak_pos gives each column's peak bin,
  refined between bins (worst 1.9 Hz against 124 Hz from the columns, test_display). The
  monitor then tells AM (steady carrier, sidebands both sides), CAR, CW (narrow, keyed), USB/LSB
  (no carrier, 1.2-4.5 kHz, the half next to the carrier stronger), NFM and WFM, shows it, and
  a tap on a row switches to that mode. Any carrier marked AM takes its sidebands, in any mode.
  Host-tested (test_sigmon on synthetic signals, 9 seeds; test_ui); not yet on the radio. Data
  modes are not told apart.
  On the radio (2026-12-30): MW scan 531-1701 kHz, 1026.00 AM and most strong stations on their
  channel. Then fixed: weak MW stations that fade showed as CW (no CW on 520-1710 kHz: a narrow
  carrier is AM on the 9/10 kHz raster, else CAR), and a one-sided sideband kept its own row
  (1030.0 by 1026.00; a sideband now joins any carrier marked AM). Then, MW only: sidebands
  joined out to 10 kHz (the near edge; never a peak on a 9/10 kHz channel), and in a scan from a
  carrier in the neighbouring step; no SSB/NFM there (a channel inside: AM, else ?). On the radio:
  a 531-1701 kHz scan (threshold 10 dB, 30 s) went from 196 rows (73 AM, 26 CAR, 73
  SSB/USB/LSB/NFM, 24 ?) to 158 (97 AM, 23 CAR, 38 ?, none of the others); 40 m unchanged.
  Then the shortwave broadcast bands the same way, on their 5 kHz channels (49-11 m, 41 m from
  7300 kHz; not the shared tropical bands or 75 m); wider than 7 kHz with no carrier (DRM) is ?.
  On the radio (2026-12-30): an 11880 kHz view had shown stations' carriers as CW and CAR and weak
  stations as SSB, LSB and NFM; a 25 m scan then gave 27 AM, 10 ?, 2 CAR and none of the others,
  and 40 m still SSB, LSB and CW.
  Then VHF (2026-12-31, a VHF/UHF antenna): on the FM broadcast band (87.5-108 MHz) a station came
  in pieces (its ragged spectrum, and a scan's 120 kHz steps), each a row of its own: 101.9 MHz as
  four "?" rows 30-50 kHz wide. Now a piece joins a station's row when its power centres within
  100 kHz of it; the row centres where its pieces' power does (two sums per row, 8 bytes), on the
  50 kHz raster once 60 kHz wide; no NFM/SSB/CW there (10 kHz or wider is WFM). On the airband
  (117.975-137 MHz, AM only) voices showed as NFM, CW or ? (131999.0 NFM 14k, 122878.92 CW): now
  AM below 16 kHz but a steady narrow carrier (CAR). On the radio (power-on and battery tested): an 87.5-108
  MHz scan went from 113 rows (93 ?, 7 NFM, 6 CW, 4 CAR, 2 AM, 1 LSB; threshold 20 dB) to 99
  (96 WFM, 3 ?; threshold 10 dB), the strong stations on their channels (90.7, 91.5, 92.3, 93.1);
  an airband scan gave 122 rows, 84 AM and 38 CAR. Host-tested on a model FM spectrum (30 seeds,
  two stations 200 kHz apart stay two). Not changed: weak rows about 200 kHz from strong stations
  (some distant stations, some likely the strong one's far modulation), and the radio's own
  carriers 320 kHz apart, which SPUR hides. Next, if wanted: scan memories or a range with dwell and hang times
- ⏳ Monitor: SPUR hides the radio's own signals. Into a 50 ohm load a 1-30 MHz
  scan showed 47 rows (2026-12-30): carriers on multiples of 80 kHz (14720 kHz +41 dB), a comb of
  about 32.8 kHz around 22.72 MHz, and noise humps at 4.5, 13.7 and 22.9 MHz. SPUR takes the rows
  shown (not the pinned) as spurs: peak and half width, a match within 1.5 kHz (at least 2
  columns) of the width; held, it forgets them. Up to 60, in a record of their own in the band
  plan's FRAM area (0x4680-0x47FF, app/spurs.c); the band plan's blank check stops at 0x4680, and
  with no band plan stored the defaults are written first, so older firmware still finds the area
  ours. Console `mon spur`, `mon unspur`, `mon spurs`. Host-tested (test_sigmon, test_spurs,
  test_ui, test_console). On the radio into the load (2026-12-30): a 1-30 MHz scan, 47 rows,
  SPUR: 47 spurs saved; the next 45 s showed 4 weak ones (the 4.5 MHz hump's flanks, 7223 kHz,
  20000 kHz), SPUR again: 52; after a reset all 52 loaded and a new scan showed 1 row (20480 kHz,
  added: 53). The band plan record at 0x4400 intact beside it. SPUR held not tried on the radio.
- ✅ Tuning step 500 Hz (MODE now has two rows of five steps)
- ✅ Tuning steps 12.5 kHz and 25 kHz (two rows on MODE); spectrum trace as a green
  line; Panorama share works over its whole range (waterfall history 208 rows)
