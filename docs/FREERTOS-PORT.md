# FreeRTOS port: survey and plan

Branch `freertos-port` (local only, from `main` 3e8c479). Goal: the same function as the
bare-metal firmware or better, measured, before the branch is shared.

## 1. What the firmware does now (survey, 2026-12-27)

### Execution contexts

| Context | Priority (NVIC, 0 = highest) | Work |
|---|---|---|
| `OTG_FS_IRQHandler` | 2 | TinyUSB interrupt; re-arms the isochronous I/Q and audio IN packets (`usb_cdc.c:153`) |
| `SysTick_Handler` | 2 | `board_millis()` 1 kHz; pends the USB pump |
| `DMA2_Stream5_IRQHandler` (SAI RX) | 3 | the whole receive chain per block: I/Q → `rx_chain` → audio out, decoder audio ring, 32 kHz and 160 kHz I/Q taps, spectrum snapshot (`app_sai_block`, `main.c:230`); about 30 % of the CPU, up to about 2 ms at a time |
| `EXTI0..3` (encoders) | 4 | knob counts |
| `SWPMI1` (USB pump, software IRQ) | 15 | `tud_task()`, CDC console, CAT, screen-mirror transfers |
| main loop (`main.c:2588`) | thread | everything else, cooperatively, then `__WFI()` |

The time-critical work already runs in interrupts. The main loop holds everything that
can wait:
- feeding the decoder rings into 20+ decoders, and the neural-network work (`deepcw_work`, `rttynn_work`);
- FT8/FT4 and WSPR decodes;
- the spectrum FFT (every 100 ms) and the wide sweep state machine;
- the 250 ms status pass (S-meter, overload back-off and RF AGC);
- battery, console and CAT requests, knobs, buttons, the power button and touch (every 20 ms);
- haptics, backlight, settings auto-save, the band-plan transfer, the screen mirror and `ui_draw()`;
- the 5 s log report.

### What the single loop costs today

- **FT8/FT4 decode blocks the loop for about 1.5 s every 15 s**: 1467–1520 ms in the bench logs.
  - During a decode nothing else in the loop runs: the screen, spectrum and waterfall, knobs, touch, the
    power button, console commands and the overload back-off.
  - Audio keeps going because it runs in the interrupt.
- **WSPR decode: about 1.3–1.4 s**, with a `wdg_kick()` before it (`main.c:2685`).
- The bench routines (`hop`, `iqshape`, `nrbench`, `nnbench`, `main.c:976-1189`) busy-wait while
  kicking the watchdog.
- The watchdog is kicked from one place in the loop, so it shows only that the loop is moving. It does not
  show which part hung, and the 2026-12-26 hang on 774 kHz left no trace.

### Resources

| Resource | Used | Free | Note |
|---|---|---|---|
| Flash image | 900,596 B | 99 KB below the 1 MB limit, 50 KB below the CI warning at 950 KB | |
| DTCM 128 KB | `.data` 1 KB + `.bss` 109 KB + stack 16 KB | about 2 KB | the measured peak stack is 5.3 KB of the 16 KB |
| ITCM 64 KB | `.itcm_bss` 50.5 KB | about 12 KB | the CPU can use it for data; DMA cannot reach it |
| AXI 512 KB | `.axisram` 152 KB | heap about 357 KB | FT8 needs about 328 KB of contiguous heap |
| D2 288 KB | 283 KB | about 5 KB | DMA buffers |
| D3 64 KB | 62.4 KB | about 1.6 KB | the mirror ring |

- Heap: newlib `malloc` over `_sbrk` in AXI (`hal/syscalls.c`). `main.c` makes 41 `malloc`/`free` calls,
  and the decoders allocate when they start.
- The log ring (`ui/console.c`) assumes one writer and one reader (SPSC) on a single core.
- Smoke test (`tools/fw_smoke.py`): Unicorn boots the image and stops at the first
  `usb_take_request` or `ftx_rx_decode_pending` call in the main loop. All the hardware set-up is
  done before that point.
- The CooeeHF tree (read only) has FreeRTOS-Kernel V11.1.0, MIT licence, so it is compatible with GPL v3.
  That set-up can serve as a model.

## 1a. Baseline measurements (phase 0, `main` code as 0d37fec, 2026-12-27)

On the radio, 20 m, a quiet band.

**Main-loop latency.** `tools/latprobe.py` sends `flashinfo`, a read-only command the main
loop answers, every 200 ms and times the reply over USB.

| Decoder | Probes | Median | p99 | Max | Stalls |
|---|---|---|---|---|---|
| off (20 s) | 93 | 2 ms | 4 ms | 4 ms | none |
| FT8 (95 s, 6 slots) | 439 | 2 ms | 584 ms | 941 ms | 6 over 200 ms, one per slot |
| WSPR (250 s, 1 slot) | 1196 | 2 ms | 5 ms | **4169 ms** | 1 |

- FT8 decode times: 493–972 ms with 0–1 decodes per slot. Earlier bench logs with more traffic show
  1467–1520 ms.
- WSPR decode: 4161 ms with no decodes. That is half of the watchdog's 8 s and longer than the
  1.3–1.4 s in older logs.
- The loop stall equals the decode time. During it the screen, knobs, touch, console and the
  overload back-off all wait.

**Other figures (from `status` and the build).**
- DSP load: 29.1 % (USB, interrupt only).
- Peak stack (one 18,456 B stack, main loop plus interrupts): 4,652 B with no decoder; **10,036 B** after
  FT8 and WSPR ran.
- Heap: 428 B in use and 368,332 B free with no decoder. With FT8 running, 345,488 B in use and
  23,272 B free (19,548 B never claimed). With WSPR, 104,024 B in use.
- `_heap_start` 0x24025f88; image 900,596 B.

**Largest stack frames** (`-fstack-usage`, linked functions only):
- `ftxbb_subtract` 5,512 B; `bp_decode` 4,488 B; `wspr_decode_iq` 4,272 B; `ftxd_decode` 3,816 B; `iq_shape` 3,112 B.
- `app_sai_block` 2,600 B: the interrupt path alone needs about 4–5 KB.
- `ldpc_decode` (115 KB) is compiled but not linked; ft8_lib uses `bp_decode`.

**What this means for the design.**
- In FreeRTOS the interrupts run on MSP and the tasks on their own stacks, so the 10 KB peak splits up.
  - MSP: about 5 KB.
  - `decode`: about 7–8 KB.
  - `ui`: about 4 KB.
- That is about 17 KB of the 18 KB of DTCM now given to the stack. It fits, but only just.
- The AXI heap has only 23 KB spare while FT8 runs, so the `decode` stack must **not** go in AXI
  (that would cut into the FT8 block). If DTCM is too tight, use the free 12 KB of ITCM: decoders
  do not use DMA.

## 1b. Phase 1 results (kernel only, 2026-12-27)

The whole main loop runs as one task, `main`, at priority 1. On the radio:

| Check | `main` | Phase 1 |
|---|---|---|
| `make test`, `make smoke`, `make NN=1` | pass | pass (smoke stops at `vTaskStartScheduler`) |
| Image | 900,596 B | 904,572 B (+3,976 B); NN=1 1,045,112 B |
| `_heap_start` | 0x24025f88 | same |
| DSP load | 29.1 % | 28.9 % |
| Loop reply, decoder off | median 2 ms, max 4 ms | median 0-1 ms, max 6 ms |
| FT8 | stall = decode time (493-972 ms) | stall = decode time (434-1164 ms, a different band minute) |
| WSPR | 4161 ms | 2084 ms (a different slot; decode time depends on the band) |
| Stack peak | 10,036 of 18,456 B, one stack | interrupts 3,612 of 6,144 B; main task 10,128 of 17,456 B |

- Screen, touch, knobs and the browser mirror were checked.
- Power cycles, including one with the battery disconnected, were done by the maintainer: no hangs.
  `status` reported "last reset: power on / brown-out".
- The first build gave the task 11,312 B, leaving only 1.2 KB spare under FT8. The 4 KB decoder-feed
  buffer and the 2 KB I/Q buffer of the main loop moved from DTCM to ITCM (CPU only; DMA cannot reach
  DTCM, so they never were DMA buffers). That added 6 KB to the stack area. ITCM is now 57,840 of 64 KB.
- V11.1.0 quirk: `configKERNEL_PROVIDED_STATIC_MEMORY` also needs the timer task settings, so
  `hal/rtos.c` provides the idle task's memory itself. The kernel is not modified.

## 1c. Phase 2 results (watchdog supervisor, 2026-12-27)

- The `wdog` task (highest priority, 1 KB stack in ITCM) kicks the IWDG every 250 ms, but only
  while every registered task has checked in (`wdg_kick()`) within its limit. The main task's limit is
  8 s, as the old watchdog, because it still runs the FT8 and WSPR decodes.
- A missed check-in is recorded in RTC BKP2-6: the task name, the time since its last check-in, and the
  PC and LR from the task's saved context. Then the radio resets. The next boot shows the record and
  starts in safe boot (decoder off), as after any hang.
- `hangtest 1`: `last reset: HANG, task main no check-in for 8141 ms, at PC 08015014 LR 08015007`.
  `addr2line` resolves that to the hang loop (`main.c:2283`).
- `hangtest 2` (interrupts off): `last reset: watchdog (hang)`. The IWDG resets alone. No record means
  the hang was in an interrupt or with interrupts off.
- FT8 for 95 s and a WSPR slot: no false resets. Main task stack peak 10,160 of 17,296 B.
- Image 905,916 B. Power cycles by the maintainer: no hangs; "last reset: power on / brown-out".
- The bench routines sleep 1 ms (`rtos_sleep_ms`) between check-ins instead of spinning.

## 1d. Phase 3 results (the decode task, 2026-12-27)

**What changed**
- FT8/FT4 and WSPR slot decodes run in the `decode` task, priority 1, below the main loop (2).
- Results go to the main loop through a queue of 8. The main loop logs and draws them, and finishes the
  slot (time sync, RTC).
- `dec_quiesce()` runs before any decoder start, stop or change. FT8/FT4 stop at their next budget
  check (`dec_clock()` jumps ahead). WSPR cannot be cut short and runs out.
- The main loop sleeps with `vTaskDelay(1)` instead of `__WFI()`, so lower tasks can run. While a
  decode runs it sleeps 5 ms per pass. The idle task does the `__WFI()`.
- **The display driver sleeps on the DMA transfer-complete interrupt** (priority 6) instead of spinning.
  A full panorama frame is about 18 ms of SPI time, 10 times a second. That time now goes to other tasks.
  This took the main loop from about 44 % to 28 % of the CPU at the same 1 ms pass rate.
- While a decode runs (about 1 s in 15) the panorama pauses. At 5 fps the FT8 decodes of crowded
  slots stopped after one pass (1,591 and 1,627 ms with 3-4 decodes); with the pause all 12 slots
  measured did both passes.
- Stacks, from `-fcallgraph-info=su` worst paths plus radio peaks:

  | Stack | Size | Worst path (static) | Radio peak |
  |---|---|---|---|
  | interrupts | 7,168 B | 6.4 KB with neural NR and full nesting | 3,516 B |
  | main | 9,944 B | 6,336 B | 3,888 B |
  | decode | 8,192 B | 6,600 B | 6,832 B |
  | wdog | 1,024 B in ITCM | 168 B | |

  The interrupt stack grew from 6 KB: phases 1-2 could overflow with neural NR on and nested USB
  interrupts, a case my radio tests (NR off) never reached. The 3.2 KB click table, the queue and the
  wdog stack moved to ITCM to pay for it. In NN=1 the decode stack is in ITCM.
- Per-task CPU in the 5 s log (`tasks:`), from trace hooks and DWT. The cycle counter stops in WFI, so
  "idle" is only the interrupt time that lands in it.
- newlib reentrancy is on (`configUSE_NEWLIB_REENTRANT`). The heap has 232 B less free.
- The FreeRTOS kernel is compiled with `-Os`. Mutexes are off (unused).

**Measured on the radio (20 m, 2026-12-27)**

| Check | Phase 1 (= main) | Phase 3 |
|---|---|---|
| Main loop reply during FT8 | max 906-1164 ms (a stall each slot) | **max 34-48 ms** |
| Main loop reply during WSPR | max 1978-4169 ms | **max 40 ms** |
| FT8 decodes per slot | 0-4 | 0-6, both passes (12 of 12 slots) |
| FT8 decode time | 434-1164 ms | 938-1514 ms (budget 1500) |
| WSPR decode time | 2084-4161 ms | 2402-3116 ms |
| Image | 904,572 B | 909,460 B |
| `_heap_start` | 0x24025f88 | same |

**Bugs found and fixed while testing**
- **Boot loop:** at start-up `apply_settings` starts the saved decoder, which called `dec_quiesce()`
  before the queue existed. The kernel check reset the radio at every boot with a decoder saved.
  `make smoke` caught it; `dec_quiesce()` now returns before the scheduler starts.
- The FT8 job code was 0, the same as "idle". Each slot was decoded twice (the second time empty), and
  `dec_quiesce()` would not have waited for an FT8 decode before freeing its buffers. Fixed with
  separate job codes.

**Decoder change during a decode** (`dec ft4`/`dec ft8`/`dec off` sent mid-decode): FT8/FT4 stopped in
18, 151 and 259 ms. WSPR ran out in 1,939 ms while the main loop checked in. Decoding carried on
normally, with no faults.

**Open points**
- **NN=1 retired** (maintainer's decision, 2026-12-27). It was 32 B under 1 MB: before the port it had
  about 7 KB spare, and the kernel plus tasks cost about the same. The neural decoders stay in the repo,
  host-tested; their firmware glue is under `COOEE_NN` (0). The NN-only trims (no kernel checks, no
  stack overflow check) are gone with it. The kernel stays `-Os`.
- **The clock lost about 0.2 s at each reflash** (resolved 2026-12-27; not the port). Measured with
  `status`'s new `RTC - clock` and `utc` from an NTP-synced PC: a DFU flash costs the RTC 191-207 ms
  (8 flashes), the same after 60 s more in DFU. A watchdog reset (-6 ms), a DFU visit without a write
  (-11 ms) and 5 min of running (+6 ms) cost nothing, so it is the ROM loader's flash write. The boot
  read is right. About 15 flashes took the clock 3.3 s off and FT8 decoded nothing. `make flash-dfu`
  now runs `make settime` afterwards (-24 ms after a flash). Why the write stops the RTC is not known.
- A decoder change during a WSPR decode freezes the screen until the decode ends (up to about 3 s).
  WSPR has no abort hook (its Fano budget could serve as one).

## 1e. Phase 4 measurements (ring overruns, 2026-12-28)

**What changed**
- Every 5 s the log reports the samples a decoder never saw because the main loop fell behind a
  ring: `rings: samples lost in 5 s: decoder audio N, 32 kHz I/Q N (AIS B N), 160 kHz I/Q N`. The
  line appears only when something was lost. The I/Q rings already counted their overruns, but
  nothing read them; the decoder audio ring (2 s) dropped silently.
- A decoder change is not counted for 1 s. In that time the decoder is made, the mode changes and
  the new screen is drawn, and the 160 kHz ring (102 ms) overflows once (12,000-14,000 samples
  before the clear; 2,048 after it).

**Measured on the radio** (3 min per decoder, VHF/UHF antenna, screen mirror running throughout)

| Decoder | Traffic | Lost after the first second | Main loop CPU |
|---|---|---|---|
| ISM 433.92 MHz | Nexus sensor readings | 0 | 34 % |
| POCSAG 148.3375 MHz | 12 messages | 0 | 35 % |
| APRS 145.175 MHz | none heard | 0 | 36 % |
| AIS 162 MHz | 111 messages | 0 | 39 % |
| Mesh 919.875 MHz | none heard | 6,144 once (38 ms), then 0 for 170 s | 50 % |
| RS41, M17 (HF antenna, noise) | | 0 | 28-29 % |

Ring depths: decoder audio 2 s, 32 kHz I/Q 256 ms, 160 kHz I/Q 102 ms. The main loop's worst reply
in phase 3 was 34-48 ms. The one loss was probably the screen mirror: it waits up to 50 ms a frame
for USB room inside the main loop (907 ms of waiting in that 5 s window). Moving the streaming
decoders to their own task followed (1f).

## 1f. Phase 4 results (the stream task, 2026-12-28)

**What changed**
- The **stream task** ("strm", priority 3, above the main loop at 2) drains the 32 kHz and 160 kHz I/Q
  rings into RS41, iMet, C50, POCSAG, M17, ISM, AIS, WWV and MESH every 4 ms. A slow pass of the main
  loop (a redraw, the screen mirror waiting for USB, a long console reply) no longer holds them up.
- The decoders on the 2 s audio ring (CW, RTTY, NAVTEX, SSTV, WEFAX, APRS, Horus, NCDXF, the FT8/WSPR
  slot buffers) stayed in the main loop in phase 4: their ring is 20 times deeper. Phase 5b moved them
  too (1h).
- **Shared state.** A recursive mutex guards the I/Q decoders and their rings. The stream task holds it
  while it drains; the main loop takes it wherever it makes, frees, resets or retunes them
  (`start_decoder`, `retune`, `siq_open`/`siq_stop`, the WWV clock step, the 5 s stats). Priority
  inheritance lifts the main loop while the stream task waits. `start_decoder` takes it after
  `dec_quiesce()`, so a WSPR decode running out never holds up the stream task.
- **Results.** The decoders' callbacks run in the stream task. They copy the result into a ring
  (`app/msg_ring.c`, 4 KB of heap only while an I/Q decoder runs; one producer, one consumer) and the
  main loop runs the same `on_*` handlers on the copy. The screen, the map, the clock and the log stay
  the main loop's. MESH's payload pointer is carried as bytes after the packet. A full ring drops the
  result and the 5 s log says so. `host/test_msg_ring` tests the ring, with a two-thread run under the
  thread sanitizer (2 million messages: none damaged or out of order).
- The stream task's stack is 3 KB in ITCM. Static analysis gives 1,232 B (ISM), but 1,728 B was
  measured (interrupt frames land on a task's stack; calls through pointers): 2 KB was too tight. The
  32 kHz read buffer went from 512 to 256 samples to pay for it in ITCM. DTCM grew 544 B (the task's
  control block, the mutex), which comes off the main task's stack: 9,352 B (peak 3,596 B; static worst
  6,336 B, the `iqshape` bench).
- Per-task CPU in the 5 s log now has a slot for each task (`main, deco, strm, wdog, idle, other`).
- `hangtest 3` stops the stream task's check-ins: `last reset: HANG, task strm no check-in for 3050 ms,
  at PC 0805efa2` (`vTaskDelay`, where the test parks it).

**Measured on the radio** (3 min per decoder, VHF/UHF antenna, screen mirror running)

| Decoder | Traffic | Lost | Results dropped | main / strm CPU |
|---|---|---|---|---|
| ISM | 14 sensor readings | 0 | 0 | 23 % / 2.6 % |
| POCSAG | 19 messages | 0 | 0 | 24 % / 2.4 % |
| APRS | none heard | 0 | 0 | 27 % / 0.2 % |
| AIS | 143 messages | 0 | 0 | 24 % / 7.3 % |
| MESH | none heard | 0 (6,144 once in phase 4a) | 0 | 20 % / 22.1 % (was 50 % in main) |

Main loop reply during MESH: max 7 ms; during AIS: max 12 ms (latency probe, 60 s each). The MESH
buffer did not need doubling. Image 913,596 B; `_heap_start` unchanged.
WWV (HF antenna, 10 MHz): seconds locked and bits on the screen through the results ring; no full
time decode (the station heard was probably Brazil's, not WWV). Power cycles, with a battery
disconnect: starts every time.


## 1g. Phase 5a results (the USB task, 2026-12-28)

**What changed**
- The USB stack (TinyUSB `tud_task`, the console, CAT and the screen mirror's sends) runs in a
  **usb task** (priority 4, above the stream task). The priority-15 software interrupt that ran it now
  only wakes the task; the task also wakes every 10 ms. Before the scheduler starts, the interrupt still
  runs the pump itself, as before (smoke and the start-up path are unchanged).
- The screen mirror waited for USB room by spinning (up to 50 ms a frame). It now sleeps a tick at a
  time, so the lower tasks run while it waits.
- DTCM is full, so the task's 1.5 KB stack and its control block are in AXI SRAM: `_heap_start`
  moved 1,904 B (0x24025f88 to 0x240266f8). FT8's spare heap during a decode goes from about 23 KB to
  about 21 KB.
- `status` shows the usb task's stack; the 5 s log shows its CPU.

**Measured on the radio** (HF antenna, FT8 on 14.074 MHz)
- usb task: 0.3 % CPU, stack 808 of 1,536 B at most.
- Console and screen mirror work. Main loop reply during FT8 with the mirror running (150 s):
  median 2 ms, p99 9 ms, max 41 ms, none over 200 ms.
- The same test on `main` (3e8c479), flashed for the comparison: p99 1,338 ms, max 1,646 ms, 9 probes
  over 1 s (the FT8 decodes stop the main loop there). Decode counts were alike (2-12 a slot on
  `main`, 6-13 on the port), but the slots were different, so this does not compare sensitivity.
- Image 913,876 B.


## 1h. Phase 5b results (the audio decoders in the stream task, 2026-12-28)

**What changed**
- The stream task also drains the 2 s decoder audio ring, into CW, RTTY, NAVTEX, NCDXF, WEFAX, SSTV,
  Horus and APRS, and into the FT8/FT4 and WSPR slot buffers (the decode task still decodes them). The
  main loop no longer feeds any decoder.
- The stream task feeds the decoder in `s_strm_dec`, which `start_decoder` sets under the lock. It does
  not use the settings, which change as soon as the user picks a decoder, before the old one stops.
- **Results.** The text decoders, NCDXF, Horus and APRS send their results through the results ring,
  like the I/Q decoders; the ring now runs with every decoder but FT8/FT4/WSPR (those use the decode
  task's queue). SSTV and WEFAX write the picture themselves and send only "these rows changed", the
  status lines and the log lines through the ring. A row the screen draws while the decoder fills it can
  show torn for one frame.
- The main loop takes the lock to read the RTTY, SSTV and Horus status, and `retune` resets SSTV, APRS
  and Horus under it.
- Stack: WEFAX kept a 2.5 KB line on the stack; it is now in the decoder's own (heap) struct. The audio
  read buffer went from 1,024 samples (4 KB) to 256 in ITCM; the drain catches up in up to 8 chunks a
  pass. ITCM has 3.8 KB free now.
- With no decoder and no I/Q ring running, the stream task wakes every 50 ms, not every 4 ms.

**Measured on the radio** (HF antenna, 45 s per decoder)
- No samples lost and no audio underruns with CW, RTTY, NAVTEX, NCDXF, WEFAX, SSTV and WSPR.
- FT8: 3-7 decodes a slot, about 1.5 s each. CPU: main loop 21.6 % (was 24.5 %), stream task 2.2 %
  (was 0.1 %). NAVTEX: stream task 1.3 %; NCDXF and WSPR 0.6 %.
- WEFAX (7.5331 MHz, no chart on the air): rows drawn on the screen and the status line updated through
  the ring. CW (7.030 MHz): text on the screen through the ring.
- Main loop reply: WEFAX p99 6 ms, max 10 ms; SSTV p99 6 ms, max 8 ms (60 s each).
- 42 decoder changes 0.4 s apart: no reset. Stream task stack 1,324 of 3,072 B at most.
- Image 914,980 B; `_heap_start` unchanged.


## 1i. Phase 5c: tickless idle measured, not done (2026-12-28)

A diagnostic build (not committed) counted the wake-ups from `__WFI` and timed the kernel tick:

| State | Core asleep | Wake-ups from `__WFI` | Kernel tick runs | Tick cost |
|---|---|---|---|---|
| no decoder | 54 % | 750 a second | 781 a second | 330 cycles avg, 815 max: 0.054 % CPU |
| FT8 (between decodes) | 50 % | 690 a second | 781 a second | 0.056 % CPU |
| MESH | 36 % | 540 a second | 797 a second | 0.049 % CPU |

The kernel tick runs fewer than 1,000 times a second because its priority-15 interrupt catches up on
several milliseconds when the audio interrupt held it off.

Tickless idle would save at most the tick's 0.05 %. It would remove no wake-ups: SysTick has to wake
the core every millisecond anyway, for `board_millis`, the UTC clock and USB. A real power saving
would need Stop mode, which cannot run while the I/Q stream runs. So, as the plan says for phase 5
("only if a measurement shows a gain"), tickless idle is left out.

What came of it: the DWT cycle counter stops while the core sleeps, so the `tasks:` line added up to
only about 50 %. It now ends with `asleep N%`, the rest of the window. Its `idle` figure is the idle
task awake, which means the interrupts that land while the idle task is current.


## 1j. The main task is now "ui" (2026-12-28)

After phase 5 the main loop does only the UI work (knobs, touch, the screen, the console, settings and
the decoders' results), so its task is now named `ui`: in the `tasks:` CPU line, the `status` stack
line, a hang record (`task ui no check-in`) and `hangtest 1`. The measurements above were taken
before the rename and say `main`.


## 1k. Phase 6 results (the panorama FFTs in their own task, 2026-12-28)

**What changed**
- A **pan task** (priority 1, below the ui task) does the panorama's FFTs: the I/Q band (x1, x2, x4),
  the 20/10/5 kHz views from the 32 kHz tap, the audio scope, and the wide sweeps (480 and 960 kHz).
- The ui task posts one job at a time, about 10 a second, with the settings the FFT needs. It then
  scales the columns (gain to dBm, the audio scope's floor), pushes the waterfall row and takes the
  SNR, because `s_spec` and the gains are its own. A frame whose view changed while the FFT ran is
  dropped. The panorama still pauses while an FT8/WSPR decode runs.
- A mutex guards the FFT code's statics, the snapshot flags and the wide view's blocks. The pan task
  holds it while it computes; the `iqshape` and `hoptest` benches, `wide_mem` and a DC relearn take it
  in the ui task. The narrow views also take the I/Q lock, after it, because `start_decoder` frees the
  32 kHz tap.
- Stack: 2.5 KB in ITCM (536 B by analysis, 1,308 B measured at most). The task's control block and
  the mutex are in ITCM too. DTCM grew 48 B, which came off the ui task's stack (9,232 B; peak
  5,052 B, during `iqshape`). `_heap_start` unchanged.
- The `status` stack report is now two lines (`rtt_printf` formats into 160 bytes).

**Measured on the radio** (HF antenna)
- Every view draws: x1, x2, x4, 20 and 5 kHz, wide 480 and 960 kHz, and the audio scope with FT8.
- The FFTs cost 2-4 % of the CPU (pan 2.0 % at x1, 3.8 % with the FT8 audio scope). The ui task
  went from about 21.7 % to 19.5-20 % with FT8; the total awake time is the same.
- FT8: decodes in 1.0-1.5 s; main loop reply p99 8 ms, max 39 ms (150 s).
- `iqshape` (it holds the lock for about 3 s): runs normally, and the pan task waits.
- 18 decoder changes 0.4 s apart in the 5 kHz view (the tap opened and freed): no reset.
- Image 915,652 B.


## 2. Design

### Principles

1. **Leave the interrupt-level DSP alone.** SAI DMA (3), OTG_FS (2) and the encoders (4) stay
   *above* the kernel. `configMAX_SYSCALL_INTERRUPT_PRIORITY` = 5, so the kernel never masks them
   and they never call FreeRTOS APIs. Audio timing does not change.
2. **One heap.** FreeRTOS uses `heap_3` (newlib `malloc`). `__malloc_lock` and `__malloc_unlock`
   suspend the scheduler. There is no second heap, so the 328 KB FT8 block is still possible.
3. **Static task stacks** (`configSUPPORT_STATIC_ALLOCATION`), placed on purpose:
   - DTCM for the tasks and the interrupt stack: the current 18 KB stack is divided up, with no new DTCM;
   - ITCM (12 KB free) as the fallback for `decode`. AXI is not used, because it would cut into the FT8 heap.
   - Size each stack from `-fstack-usage` plus a watermark, and check it with
     `configCHECK_FOR_STACK_OVERFLOW` 2.
4. **Port:** `portable/GCC/ARM_CM4F`. The H743 core is Cortex-M7 r1p1, so the CM7 r0p1 errata port
   is not needed. Single-precision FPU, with lazy stacking (FPCCR LSPEN, as now).
5. **Ticks:** 1 kHz.
   - `board_millis()` keeps counting in `SysTick_Handler`, which then calls
     `xPortSysTickHandler()` once the scheduler runs. `board_delay_ms()` and the boot code before the
     scheduler work as now.
   - SysTick and PendSV go to priority 15. The USB pump (15) only re-pends.
6. **The watchdog becomes a supervisor.** A high-priority task kicks the IWDG only when every
   registered task has checked in within its own deadline. The UI task gets 1 s. A long decode
   checks in from inside its loop.
   - The task that missed is written to a RTC backup register before the reset, and `status` shows
     it. This is the "where did it hang" record that is missing now.

### Tasks

| Task | Priority | Stack (first guess, then measure) | Work |
|---|---|---|---|
| `wdog` | 6 | 512 B, DTCM | supervisor (above) |
| `ui` | 4 | about 6 KB, DTCM | knobs, buttons, touch, the power button, console and CAT requests, `apply_settings`, the spectrum FFT and push, the status pass and overload/RF AGC, backlight and haptics, the mirror, `ui_draw`. Wakes every 20 ms or on a notification |
| `stream` | 3 | about 2 KB, DTCM | drains the decoder audio ring, the 32 kHz and 160 kHz I/Q rings into the streaming decoders; `rtty_work`, `ncdxf_work`, `wwv_work`, `rtc_drift_work`. The SAI interrupt wakes it through a priority-5 software interrupt |
| `decode` | 2 | about 8 KB, DTCM or ITCM (not AXI: see 1a) | FT8/FT4 and WSPR slot decodes, CW-DEEP and RTTY-DEEP inference. A decode takes about 1.5 s and no longer stops the screen |
| `log` | 1 | about 1 KB | the 5 s report |
| idle | 0 | minimal | `__WFI` (`configUSE_TICKLESS_IDLE` 0 at first) |

The USB pump stayed a priority-15 software interrupt until phase 5a, which moved `tud_task` into a
task (1g).

### Shared state: the main risk

Today `s_set`, `s_st`, `s_spec`, the decoder objects and the UI lists are touched only from the main
loop and from interrupts. Once they are split across tasks:
- **Settings:** only `ui` writes `s_set`. Other tasks read a copy taken under a short critical section, or
  read single fields that are atomic.
- **Decoder results** (`on_decode`, `on_wspr`, the RTTY/CW text, the SSTV and WEFAX rows) go to the UI
  through a queue or a ring, never by calling `ui_*` from the decode task.
- **Decoder start and stop** (`start_decoder` and `*_stop` free memory that another task may be
  using): `ui` sends a request, and the owning task stops and frees at a safe point.
- **The log:** a mutex around `rtt_printf`, or one ring per task, because the SPSC ring would
  otherwise get several writers.
- **`gfx` and the LCD bus:** only `ui` draws.

## 3. Phases

Each phase ends with these checks:
- `make`, `make test`, `make smoke` and `make NN=1` pass;
- image size and `_heap_start` compared with `main`;
- a check on the radio, then a power-on and a battery-disconnect test.

No phase is called good without them.

| Phase | Change | Done when |
|---|---|---|
| 0. Baseline | On `main`: record the FT8 and WSPR decode times; the UI stall during a decode (knob to screen, with the mirror); the DSP load; the peak stack; image and heap; console latency. Add `-fstack-usage` for the stack sizes | a table to compare against |
| 1. Kernel only | Vendor FreeRTOS-Kernel V11.1.0 (only the files used) into `third_party/` with `VERSIONS.txt`; `FreeRTOSConfig.h`; SysTick sharing; malloc locks; the whole current loop runs as one task; smoke stops at `vTaskStartScheduler` | the radio behaves exactly as `main`; flash grows by less than 12 KB; no DTCM growth; FT8 heap unchanged |
| 2. Supervisor | `wdog` task with check-ins; the hang record in a backup register and in `status`; the bench busy-waits become `vTaskDelay` | a forced hang (console test command) resets the radio and names the task |
| 3. Decode task | FT8/FT4/WSPR decodes and the NN inference move to `decode`; the results queue | during an FT8 decode the knobs, touch and waterfall keep working (mirror timing); decode counts on recorded slots are the same as `main` |
| 4. Stream task | the ring drains move to `stream`, woken from the SAI interrupt; ring overruns logged | no new overruns in RS41, AIS, mesh or POCSAG on the bench; CPU load the same or lower |
| 5. Out of the main loop | 5a `tud_task` as a task (1g); 5b the audio decoders in the stream task (1h); 5c tickless idle, measured and left out (1i) | the main loop only does the UI; no new losses; CPU the same or lower |
| 6. Panorama task | the panorama FFTs in a `pan` task (1k) | every view draws; no slower input; CPU the same or lower |

Phases 1 and 2 are not visible to the user. Phase 3 is the first real improvement: the
screen no longer freezes for 1.5 s every 15 s while FT8 runs.

## 4. Open questions

- **Stack placement.** DTCM has about 2 KB free, so the `ui` stack must come out of the current
  16 KB. If the measured `ui` and interrupt peak is over about 12 KB, use AXI (cached, slightly
  slower) or the 12 KB of free ITCM. ITCM is only safe if no DMA buffer is ever on that stack.
- **`board_delay_ms` after the scheduler starts.** Calls in drivers (codec, touch reset,
  `power_off_ar`) must become `vTaskDelay` there, or stay as short busy-waits.
- **Smoke test.** Unicorn cannot run the PendSV and SVC context switch reliably. Plan: the smoke checks
  stop at `vTaskStartScheduler`, which still covers all of the hardware set-up.
