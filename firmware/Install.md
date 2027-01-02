# Installing the Cooee SDR firmware

These instructions install a ready-built firmware image on the Malahit receiver
(STM32H743). You do not need a compiler.

## Get the image

- **Recommended:** download the files from the latest release on the repository's
  GitHub **Releases** page. CI builds each release from a version tag, after the host
  tests and the emulator smoke test pass.
- **Alternative:** the repository's `firmware/` directory has the **1.0.8** image, built from
  the tag `v1.0.8` with `arm-none-eabi-gcc` 14.2.1. New in 1.0.8: a brighter passband shading
  with edge lines. New in 1.0.7: the RDS view shows RadioText
  still coming in, CR LF line breaks and PI 0000. New in 1.0.6: S-meter peak hold, and the
  ISM decoder reads inFactory and Acurite 606TX sensors. New in 1.0.5: a long press switches the
  azimuth map and the AIS chart between linear and log scales, and FT8 starts after AIS again.
  New in 1.0.4: AIS decodes correctly again,
  and the AIS chart, with land from a coastline file (the update page's step 5 loads it). New
  in 1.0.3: the RDS view on WFM. New in
  1.0.2: touch off puts the touch panel's controller to sleep. New in 1.0.1: MENU > Radio > PGA boost.
  Release 1.0 was the first on FreeRTOS. New in it since
  the previous image there (0d37fec): the signal monitor with its scan and spur list, colour
  themes, the analogue S-meter, the NFM voice compressor, tuning down to 10 kHz, the 500 Hz
  tuning step, the knob detent setting, Sharp spectrum, and many fixes. Later images in this
  directory can be newer than the latest release.

> **Settings after an update** carry over from the older image. They do not carry back: if
> you install an older image again (1.0, or one from before it), it starts with its default
> settings.

> **Boot loop in images `6698478` to `2748282` (issue #21).** Those images start once
> after flashing, then loop at the splash screen from every power-on. `a8b2de1` and
> later images fix it. To recover a radio that loops:
>
> 1. If the radio does not respond to the power button, it must lose all power before
>    it can start in DFU mode. Do one of these:
>    - **Let the battery go flat.** Unplug the USB cable and leave the radio until the
>      screen goes dark. This needs no tools, but it can take some hours. Then hold the
>      volume knob button while you connect the USB cable, because the radio can start
>      as soon as it gets power.
>    - **Disconnect the battery** and unplug the USB cable, then wait about 10 seconds.
>      This is faster, but it requires you to open the case and de-solder the battery
>      wire. A switch in the battery wire makes this easier.
> 2. Hold the volume knob button while you switch the radio on. The radio starts in DFU
>    mode. The screen stays dark; this is correct.
> 3. Flash `cooee-sdr-v1.0.8.bin` (or any later image) as described below.

In the commands below, replace `<version>` with the version in the file names, for
example `v1.0.8`.

| File | Use |
|---|---|
| `cooee-sdr-<version>.bin` | Raw image for address `0x08000000`. Use it with `dfu-util` (USB). |
| `cooee-sdr-<version>.hex` | Intel HEX of the same image, with its addresses. Use it with STM32CubeProgrammer or an ST-Link. |
| `cooee-sdr-<version>.elf` | Releases only. With debug symbols, for an ST-Link debugger. You do not need it to install. |
| `SHA256SUMS` | Checksums of the `.bin` and `.hex` images. |
| `coast.bin` | `firmware/` only, optional: the AIS chart's land (Natural Earth 1:10m land 5.1.1, public domain). Step 5 of the update page loads it. |

The image is approximately 840 KB. It uses only the first sectors of flash bank 1,
from `0x08000000`. Flash outside those sectors is not erased. The radio shows the
version in its boot log and in the console command `ver`.

Check the files before you start. In the directory that has the files, run:

```bash
sha256sum -c SHA256SUMS
```

On Windows, use `certutil -hashfile cooee-sdr-<version>.bin SHA256` and compare the
result with `SHA256SUMS`.

## What you need

- A USB data cable. Some cables can only charge.
- **Linux or macOS:** `dfu-util` 0.9 or newer (`apt install dfu-util` or
  `brew install dfu-util`).
- **Windows:** STM32CubeProgrammer from ST, which includes the DFU driver. You can
  also use `dfu-util` after you install the WinUSB driver with Zadig.
- Optional: an ST-Link on connector **J2 (SWD)** with OpenOCD 0.12 or newer.

On Linux, if `dfu-util` says "Cannot open DFU device", run it with `sudo`, or add a
udev rule for `0483:df11`.

## Install from the browser (no tools to install)

Open **https://vk3tr.github.io/Cooee.SDR/flash.html** in Chrome or Edge on a desktop
computer (Windows, Linux, macOS or ChromeOS). It installs the latest image. It uses Web
Serial and WebUSB, which Firefox and Safari do not have. The same page is `web/flash.html`
in the repository: to use it offline, double-click it, drag it onto the browser, or use
Ctrl+O. (Offline, it cannot download the image: choose a `.bin` file on your computer.)

The page:

1. Downloads the latest `cooee-sdr-*.bin` from this directory on GitHub and checks it
   against `SHA256SUMS`. You can also choose a `.bin` file on your computer.
2. Connects to the radio's **Cooee SDR log and console** port and restarts it into DFU
   mode. If the radio has the original firmware, use the knob method in step 1 below.
3. Connects to the bootloader. Choose **STM32 BOOTLOADER** in the browser's list.
4. Can make a backup of all 2 MB of flash first. It reads the flash two times, compares
   the reads, and saves the file. Do this the first time (see step 2 below).
5. Erases only the sectors the image needs, writes the image, reads it back to verify it,
   and starts the new firmware. It does not write the radio's own data at `0x080E0000`.

On Windows, the bootloader needs the WinUSB driver one time (Zadig, as for `dfu-util`).
On Linux, the browser needs permission for `0483:df11`: the page shows a udev rule.

The steps below do the same with `dfu-util` or STM32CubeProgrammer.

## 1. Put the radio in DFU mode

1. Switch the radio off.
2. Hold down the **volume-knob button**.
3. Connect the USB cable to the computer.
4. Push the power button.
5. Release the volume knob.

The screen stays dark. This is correct. To make sure that the computer sees the
radio, run:

```bash
dfu-util -l
```

The result must include `0483:df11` and `@Internal Flash  /0x08000000/16*128Kg`. If
it does not, do the steps again.

The power button does not end DFU mode. To leave DFU mode without changes, see
"Leave DFU mode" at the end of this file.

## 2. Back up the original firmware (do not skip)

Do this step before you write anything to the radio. The backup is the only way to
go back to the original firmware. The vendor recovery file does not have the data
that is specific to your radio (at `0x080E0000`). Your own copy has it.

### With USB (DFU)

With the radio in DFU mode, read all 2 MB of flash two times, and compare the two
files:

```bash
dfu-util -a 0 -s 0x08000000:2097152 -U stock_full_2MB.bin
dfu-util -a 0 -s 0x08000000:2097152 -U check.bin
cmp stock_full_2MB.bin check.bin && echo "backup OK"
```

Each read takes approximately one minute. Both files must be exactly 2 097 152 bytes,
and `cmp` must not show differences. If they are different, do the reads again.

On Windows with STM32CubeProgrammer: select **USB**, click **Connect**, then use
**Read** with address `0x08000000` and size `0x200000`. Save the result as a `.bin`
file. Read a second time and compare the two files (for example with
`fc /b stock_full_2MB.bin check.bin`).

### With an ST-Link (optional)

```bash
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
  -c "init; reset halt; flash read_bank 0 stock_bank0.bin; flash read_bank 1 stock_bank1.bin; exit"
```

If the read fails with a protection error, the chip has read-out protection. Stop.
Do not remove the protection: that erases the chip.

### Keep the backup safe

- Keep two copies, on different disks.
- Do not put the backup in this repository or share it. It is vendor firmware and it
  has data that is specific to your radio.
- Write down the SHA-256 of the backup: `sha256sum stock_full_2MB.bin`.

### Settings and memories

The original firmware keeps its settings and memory channels in the FRAM chip, not in
the flash. The flash backup does not include them, but the Cooee SDR firmware does not
change them. It keeps its own records at FRAM addresses `0x4000` to `0x47FF` (settings,
band plan and the monitor's spur list), which the original firmware does not use. It writes there only if that area is blank or already holds
Cooee SDR settings. If you go back to the original firmware, your original settings
are still there.

## 3. Install the firmware

### With USB (DFU)

With the radio in DFU mode:

```bash
dfu-util -a 0 -s 0x08000000:leave -D cooee-sdr-<version>.bin
```

Look for `File downloaded successfully`. After that line, `dfu-util` can show a
`get_status` error. This is normal: the radio restarts immediately and stops
answering. The radio then starts the new firmware.

If you have the repository and the image in `build/`, `make flash-dfu` does the same
step.

On Windows with STM32CubeProgrammer: select **USB**, click **Connect**, open
**Erasing & programming**, select `cooee-sdr-<version>.hex`, set **Verify programming**,
and click **Start Programming**. Then disconnect and switch the radio off and on.

### With an ST-Link (optional)

```bash
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
  -c "program cooee-sdr-<version>.hex verify reset exit"
```

## 4. Make sure that it works

After approximately 1.3 s, the screen shows the frequency `14.074.000`, the mode
`USB`, a spectrum and a waterfall.

The radio also connects to the computer as USB device `1209:0001`, "Cooee SDR", with a
serial console. On Linux, open it with:

```bash
picocom /dev/serial/by-id/usb-Cooee_SDR_*-if00
```

Type `ver`. The result must include the version of the image that you installed. Type `help` to see all commands.

If the screen stays dark, or the radio does not start, go to step 1 and put the radio
in DFU mode again. The DFU bootloader is in the chip ROM, so a bad flash cannot
remove it. If the knob method does not work, switch the radio off, fit jumpers
**JP1 and JP3** (BOOT0), and switch it on: the radio starts in DFU mode. Remove the
jumpers when you are done.

## 5. Install a later version

When the Cooee SDR firmware runs, you do not need the knob. On the serial console,
type `dfu`, and the radio restarts into DFU mode. From the repository, `make dfu`
sends this command for you. Then do step 3 with the new image.

## 6. Go back to the original firmware

Put the radio in DFU mode (step 1), then write your full backup:

```bash
dfu-util -a 0 -s 0x08000000:leave -D stock_full_2MB.bin
```

This writes all 2 MB, so it takes longer than step 3. With an ST-Link backup:

```bash
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
  -c "program stock_bank0.bin 0x08000000 verify; program stock_bank1.bin 0x08100000 verify; reset; exit"
```

## Leave DFU mode

To leave DFU mode without writing anything:

```bash
dfu-util -a 0 -s 0x08000000:1024:leave -U leave.bin
```

A `get_status` error at the end is normal. The radio restarts after approximately
15 s. Delete `leave.bin` afterwards.

## More information (in the repository)

- `docs/BENCH-BRINGUP.md`: the full bench procedure, controls, console commands and
  decoders.
- `README.md`: features, known limitations, and how to build from source.
