# FreeRTOS port: regression checklist

The port is ready to share when it does everything `main` does, at least as well. This list covers
every feature in the README. (The port became `main` on 2026-12-31 and was released as 1.0; "main"
below means the single-loop firmware at 3e8c479.) `docs/FREERTOS-PORT.md` has the design and the measurements so far.

## How to use it

- Run each check on the port. Where a row says **compare**, run it on `main` (3e8c479) too, in the
  same conditions, and note both results.
- **Who:** *Claude* means it can be done over the console and the screen mirror, with no hands on the
  radio. *You* means it needs the radio in hand, an antenna change, a signal on the air or a program
  on the PC.
- **Status:** *done* (measured on the port: see the section of `FREERTOS-PORT.md` named), *noise*
  (it ran, but no real signal was received), or *to do*.
- After each session, send `status` and keep the `last reset:` line. Anything but `power on /
  brown-out` (or the expected `HANG` after a hang test) is a failure.
- Watch the 5 s log for `rings: samples lost` and the `stat: SAI` underrun count. Both must stay at 0
  once a decoder has run for 1 s.

## 1. Start-up, power and recovery

| Check | How | Pass when | Who | Status |
|---|---|---|---|---|
| Power on | Power button | Starts, screen and touch work; `last reset: power on / brown-out` | You | done (every phase) |
| Battery disconnect | Disconnect, reconnect, power on | Starts; clock still set | You | done (every phase) |
| Power off | Hold the power button 1.5 s | AR on the speaker, then off; settings kept | You | done (2026-12-28) |
| Display off and on | Short press of the power button | Panel sleeps and wakes; receiver keeps running | You | to do |
| Start with a decoder saved | Pick FT8, power off, power on | Starts with FT8 running (the phase 3 boot loop was this case) | You | to do |
| Start after a flash | `make flash-dfu` | Starts; clock sent | Claude | done (many) |
| UI hang | `hangtest 1` | Resets in about 3 s; `last reset: HANG, task ui no check-in for ... ms, at PC ...`; starts with the decoder off | Claude | done: 3105 ms (1j) |
| Hang with interrupts off | `hangtest 2` | `last reset: watchdog (hang)`, no task record | Claude | done (1c) |
| Stream task hang | `hangtest 3` | `last reset: HANG, task strm ...` | Claude | done (1f) |
| Low battery | Run until the battery is low | Same warning and shut-down as `main` (**compare**) | You | to do |

## 2. Receiver

| Check | How | Pass when | Who | Status |
|---|---|---|---|---|
| AM, SAM, SAM-U, SAM-L | A broadcast station | Audio as on `main` | You (listen) | to do |
| USB, LSB, CW | An amateur band | Audio as on `main`; CW pitch right | You (listen) | to do |
| NFM | A local repeater | Audio; squelch opens and closes | You (VHF antenna) | to do |
| WFM stereo and RDS | An FM broadcast station | Stereo; station name on screen; with the clock unset, the RDS time sets it | You (VHF antenna) | to do |
| Filters | FILTER screen: knobs, a tap on the axis, presets | Passband drawn and heard as set | You | to do |
| AGC modes | Off, fast, medium, slow, long | Each behaves as on `main` | You | to do |
| Noise blanker | NB on with impulse noise | Pulses removed | You | to do |
| Spectral NR | DSP > NR | Noise lower, audio clean | You | to do |
| Neural NR, voice and CW | DSP > NR neural (about 27 % of the CPU in the SAI interrupt) | No underruns, no lost samples, the screen stays smooth (**worst case**: with FT8, then with MESH) | Claude + You (listen) | to do |
| Squelch, adaptive squelch | NFM and SSB | Opens and closes as on `main` | You | to do |
| EQ presets, notch, auto notch | A carrier in the passband | Notch removes it | You | to do |
| Gain controls | `gain`, `att`, `preamp`, `lna`, `mixer` | Values applied (`status` `set:` line), S-meter follows | Claude | to do |
| LNA/MIX1 GR Auto | Tune 3.6 MHz, then 7.1 MHz | On at 3.6, off at 7.1 | Claude | to do |
| Overload back-off | A strong local AM station, IF gain 40+ | `overload: IF gain ... back-off` in the log, and it recovers (**compare**) | You (antenna) | to do |
| Frequency correction | Tune a known carrier (WWV, a broadcast station) | Same error as `main` with the same ppm setting | You | to do |
| S-meter and SNR | A steady signal | Same dBm as `main` within 1 dB (**compare**) | Claude | to do |

## 3. Display and controls

| Check | How | Pass when | Who | Status |
|---|---|---|---|---|
| Knobs | Tune and volume, fast and slow | Every step counted; no lag (**compare** by feel) | You | to do |
| Knobs during an FT8 decode | Turn the tuning knob at :14 s and :29 s | Display follows at once (on `main` it froze about 1.5 s) | You | to do |
| Touch | Tap buttons, chips, the keypad | Every tap lands | You | to do |
| Keypad | Tap the frequency, enter one | Tunes exactly there (no snap) | You | to do |
| Tap to tune | Tap near a signal | Lands on the signal | You | to do |
| Station names | MENU > Spectrum > Stations, on a broadcast band | Names under the spectrum | You | to do |
| Panorama views | x1, x2, x4, 20/10/5 kHz, wide 480 and 960 kHz, audio scope | Each draws; waterfall moves at the same speed as `main` | Claude | done (1k) |
| Auto level, DC reject, waterfall settings | MENU > Spectrum | Same picture as `main` | You | to do |
| Fonts | MENU > Display > Font | Both fonts draw | You | to do |
| Haptics | MENU > System: click, flash, both | Click heard, flash seen, on every tap | You | to do |
| Backlight dim and sleep | Short timers in the menu | Dims and sleeps on time; a touch or knob wakes it | You | to do |
| Every screen | BAND (all pages), MODE, FILTER, DSP, DECODE, MENU (every category) | Each opens and draws; settings change | You | to do |
| Touch calibration | The calibration screen | Completes; taps land afterwards | You | to do |

## 4. Decoders

Pass for each: results on screen and in the log as on `main`; 0 samples lost; 0 underruns; no reset.

| Decoder | Signal | Antenna | Status |
|---|---|---|---|
| FT8 | 14.074 MHz | HF | done: decodes, times, no freeze (1d, 1k) |
| FT4 | 14.080 MHz | HF | decodes every slot on 40 m, quiet band (1l); a busy band to do |
| WSPR | 14.0956 MHz, a 2 min slot with spots | HF | noise (no loss, 1h); 1 spot on 40 m with the panorama on (1l) |
| CW | A CW contest or beacon | HF | noise (text via the ring, 1h) |
| RTTY | A RTTY contest, or DWD Pinneberg | HF | noise (no loss, 1h) |
| NAVTEX | 518 kHz at night | HF | noise (no loss, 1h) |
| NCDXF | 14.100 MHz, clock set | HF | noise (no loss, 1h); a beacon heard to do |
| WWV | 10 or 15 MHz | HF | partial: seconds and bits (1f); a full time decode to do |
| WEFAX | VMC/VMW schedule, a full chart | HF | noise (rows drawn, 1h); a chart to do |
| SSTV | 14.230 MHz, or the ISS | HF / VHF | noise (no loss, 1h); a picture to do |
| SONDE RS41 | A launch (400-406 MHz) | UHF | to do: a decode, the QR code |
| SONDE iMet-4, SRS-C50 | A launch | UHF | to do (if one flies) |
| HORUS | A flight | UHF | to do (if one flies) |
| APRS | 145.175 MHz | VHF | none heard (1f) |
| AIS | 162 MHz | VHF | done: 143 messages (1f) |
| POCSAG | 148.3375 MHz | VHF | done: 19 messages (1f) |
| MESH | 919.875 MHz | UHF | none heard (1f) |
| M17 | A local M17 repeater or a test signal | UHF | noise only |
| ISM | 433.92 MHz sensors | UHF | done: 14 readings (1f) |

Also:

| Check | How | Pass when | Who | Status |
|---|---|---|---|---|
| Decoder changes | 42 quick changes; 18 in a narrow view | No reset | Claude | done (1h, 1k) |
| Change during a WSPR decode | `dec off` mid-decode | Stops at once (2 ms measured), then changes | Claude | done (1l) |
| Map and azimuth views | A decoder with positions (APRS, AIS, a sonde) | Map draws; long press toggles the audio scope | You | to do |

## 5. USB

| Check | How | Pass when | Who | Status |
|---|---|---|---|---|
| Console | Commands, the log | Replies; log complete | Claude | done |
| CAT (TS-480) | Hamlib `rigctl -m 2028`, or WSJT-X / flrig | Frequency and mode read and set, as on `main` (**compare**) | You | to do |
| USB audio | `usbaudio`, then record both streams on the PC | 16 kHz audio and 160 kHz I/Q with no gaps; no underruns | You | to do |
| Screen mirror | The browser page: clicks, drags, the mouse wheel, the arrow keys | Each acts as on the radio | Claude + You | done (shots, taps); keys and wheel to do |
| Sync time | The page's button | Clock set; `status` agrees with the PC | You | to do |
| Decoder frequencies | Load from radio, edit, save | Saved to FRAM; kept after a power cycle | You | to do |
| BAND memories | Load, edit, save; `mem N ...` | Saved; kept after a power cycle | You / Claude | to do |
| Listen, Mute radio speaker | The page's buttons | Audio on the PC; speaker muted and back | You | to do |
| Firmware update | `make dfu`, then `make flash-dfu` | Enters DFU, flashes, starts | Claude | done (many) |

## 6. Storage and clock

| Check | How | Pass when | Who | Status |
|---|---|---|---|---|
| Settings save | Change a setting, wait 5 s, power cycle | Kept | You | to do |
| Clock across power off | Power off 1 min, power on | `status` RTC - clock within 50 ms of the PC | You + Claude | to do |
| RTC drift learning | Several hours on with the clock set | `RTC trim` learned and saved, as on `main` | Claude | to do |
| Crash record | A forced fault (no console command yet) | Fault address recorded, radio restarts | — | to do: needs a test command |

## 7. Long run

| Check | How | Pass when | Who | Status |
|---|---|---|---|---|
| FT8 soak | 8 h or more on FT8 with the mirror open part of the time | No reset; heap in use back to the same figure after `dec off`; stack peaks below their sizes | Claude | to do |
| VHF soak | 8 h on AIS or MESH | Same | Claude | to do |

## 8. Optional

| Check | How | Pass when | Who | Status |
|---|---|---|---|---|
| Current draw | A meter in the battery lead, or a bench supply; same frequency, backlight, volume, decoder off; `main` then the port | Port the same or lower (**compare**) | You | to do |
