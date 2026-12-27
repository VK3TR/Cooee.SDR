# Malahit open firmware — target build (arm-none-eabi-gcc 13+).
#   make            -> build/malahit.elf / .bin / .hex
#   make test       -> host tests (DSP, decoders, drivers vs stock golden vectors)
#   make sim        -> build-sim/cooee-sim: the screen on the desktop (SDL2)
#   make flash-swd  -> ST-Link on J2 (OpenOCD)
#   make dfu        -> ask the running open firmware to restart into USB DFU
#   make flash-dfu  -> program over USB DFU (radio in DFU: `make dfu`, or hold the
#                      volume-encoder button while switching on, or JP1/JP3)
TARGET  = malahit
# make smoke needs python unicorn: use ~/venv if present, else python3
PYTHON ?= $(if $(wildcard $(HOME)/venv/bin/python),$(HOME)/venv/bin/python,python3)
BUILD   = build
CROSS   = arm-none-eabi-
CC      = $(CROSS)gcc
OBJCOPY = $(CROSS)objcopy
SIZE    = $(CROSS)size
TP      = third_party
FT8     = $(TP)/ft8_lib
C2      = $(TP)/codec2/src
C2_SRC  = $(addprefix $(C2)/,codec2.c sine.c quantise.c lpc.c lsp.c phase.c postfilter.c interp.c nlp.c codec2_fft.c \
          pack.c mbest.c codebook.c codebookd.c codebookge.c codebookjmv.c)

FPU    ?= fpv5-d16
MCU     = -mcpu=cortex-m7 -mthumb -mfpu=$(FPU) -mfloat-abi=hard
DEFS    = -DSTM32H743xx '-DGFX_DMA_SECTION=__attribute__((section(".d2_dma")))' '-DBULK_RAM_SECTION=__attribute__((section(".d2_ram")))' \
          '-DMIRROR_RAM_SECTION=__attribute__((section(".d3_ram")))' $(EXTRA_DEFS)
TUSB    = $(TP)/tinyusb/src
RTOS    = $(TP)/FreeRTOS-Kernel
GIT_REV := $(shell git describe --always --dirty 2>/dev/null || echo unknown)
DEFS   += -DFW_GIT_REV='"$(GIT_REV)"'
# rebuild main.o and usb_cdc.o (they print the label) whenever the revision changes
REV_STAMP := $(shell mkdir -p build && if [ "$$(cat build/.git_rev 2>/dev/null)" != "$(GIT_REV)" ]; then echo "$(GIT_REV)" > build/.git_rev; fi; echo build/.git_rev)
INC     = -Iapp -Ihal -Idrivers -Idsp -Idecoders -Iui -I$(FT8) -I$(TUSB) \
          -I$(TP)/CMSIS_5/CMSIS/Core/Include -I$(TP)/cmsis_device_h7/Include \
          -I$(RTOS)/include -I$(RTOS)/portable/GCC/ARM_CM4F
CFLAGS  = $(MCU) $(DEFS) $(INC) -std=gnu11 -O2 -g3 -Wall -Wextra -Wno-unused-parameter \
          -ffunction-sections -fdata-sections -fsingle-precision-constant -MMD -MP
LDFLAGS = $(MCU) -T linker/STM32H743VITx_FLASH.ld -Wl,--gc-sections -Wl,-Map=$(BUILD)/$(TARGET).map \
          -specs=nano.specs -u _printf_float -Wl,--print-memory-usage

SRC = $(wildcard app/*.c hal/*.c drivers/*.c decoders/*.c ui/*.c) dsp/rx_chain.c dsp/rds.c dsp/audio_out.c dsp/spec_fft.c dsp/cw_beep.c dsp/wide_iq.c \
      dsp/audio_proc.c dsp/ap_nr.c dsp/ap_neural.c dsp/ap_cnr.c dsp/noise_blanker.c dsp/sonde_iq.c dsp/rf_agc.c dsp/hop_meas.c \
      $(FT8)/ft8/constants.c $(FT8)/ft8/crc.c $(FT8)/ft8/decode.c $(FT8)/ft8/encode.c \
      $(FT8)/ft8/ldpc.c $(FT8)/ft8/message.c $(FT8)/ft8/text.c \
      $(FT8)/common/monitor.c $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c \
      $(C2_SRC) \
      $(TP)/cmsis_device_h7/Source/Templates/system_stm32h7xx.c \
      $(TUSB)/tusb.c $(TUSB)/common/tusb_fifo.c $(TUSB)/device/usbd.c $(TUSB)/class/cdc/cdc_device.c \
      $(TUSB)/portable/synopsys/dwc2/dcd_dwc2.c $(TUSB)/portable/synopsys/dwc2/dwc2_common.c \
      $(RTOS)/tasks.c $(RTOS)/list.c $(RTOS)/queue.c $(RTOS)/portable/GCC/ARM_CM4F/port.c
ASM = $(TP)/cmsis_device_h7/Source/Templates/gcc/startup_stm32h743xx.s
# The neural decoders CW-DEEP and RTTY-DEEP (decoders/deepcw_*, rttynn_*) are not built into the
# firmware: the NN=1 build that added them was retired on the FreeRTOS port (2026-12-27), when it
# reached the 1 MB the ROM DFU loader can write. Their code stays in the repo and host/ tests it;
# the firmware glue is under COOEE_NN (0 here).
DEFS   += -DCOOEE_NN=0
SRC := $(filter-out decoders/deepcw_% decoders/rttynn_%,$(SRC))
# HN=1 builds the neural noise reduction (NR type Neural: the Cooee NR voice and CW networks,
# int8; about 155 KB), on by default; without it the NR type stays Spectral
HN     ?= 1
DEFS   += -DCOOEE_HN=$(HN) -DCOOEE_CNR=$(HN)
ifeq ($(HN),0)
SRC := $(filter-out dsp/ap_cnr.c,$(SRC))
endif
# Codec 2 (M17 voice): the 3200 and 1600 decode path, codebooks in flash (__EMBEDDED__); it uses
# ft8_lib's kiss_fft (the same library). Its warnings are not ours.
$(BUILD)/$(C2)/%.o: CFLAGS += -D__EMBEDDED__ -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1 \
                              -I$(C2) -I$(FT8)/fft -w
$(BUILD)/decoders/m17_voice.o: CFLAGS += -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1 -I$(C2)
OBJ = $(addprefix $(BUILD)/,$(SRC:.c=.o)) $(addprefix $(BUILD)/,$(ASM:.s=.o))
# the FreeRTOS kernel for size: nothing in it is on a hot path (the context switch is assembly in port.c)
$(BUILD)/$(RTOS)/%.o: CFLAGS += -Os

all: $(BUILD)/$(TARGET).bin $(BUILD)/$(TARGET).hex

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/%.o: %.s
	@mkdir -p $(dir $@)
	$(CC) $(MCU) -c $< -o $@
$(BUILD)/app/main.o $(BUILD)/hal/usb_cdc.o: $(REV_STAMP)
# DeepCW: int8 weights (third_party/deepcw/model_en_narrow.bin, .incbin'd)
# RTTY-DEEP: int8 weights (models/rttynn.bin, .incbin'd), half-float input frames
$(BUILD)/decoders/rttynn_net.o $(BUILD)/decoders/rttynn_rx.o $(BUILD)/app/main.o: CFLAGS += -mfp16-format=ieee
$(BUILD)/decoders/rttynn_model.o: models/rttynn.bin
$(BUILD)/decoders/deepcw_model.o: third_party/deepcw/model_en_narrow.bin

$(BUILD)/$(TARGET).elf: $(OBJ) linker/STM32H743VITx_FLASH.ld
	$(CC) $(LDFLAGS) $(OBJ) -lm -o $@
	$(SIZE) $@
$(BUILD)/$(TARGET).bin: $(BUILD)/$(TARGET).elf
	$(OBJCOPY) -O binary $< $@
$(BUILD)/$(TARGET).hex: $(BUILD)/$(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

test:
	$(MAKE) -C host test

# boot the firmware in Unicorn and compare its hardware setup with stock 1.10d
# (single-precision FPU variant: the emulator core lacks double-precision VFP)
smoke:
	$(MAKE) BUILD=build-smoke FPU=fpv5-sp-d16 all
	$(PYTHON) tools/fw_smoke.py build-smoke/$(TARGET).elf build-smoke/$(TARGET).bin

# the screen on the desktop (SDL2): build-sim/cooee-sim
sim:
	$(MAKE) -C sim

filters:
	python3 tools/design_filters.py > dsp/filters_gen.h

flash-swd: $(BUILD)/$(TARGET).elf
	openocd -f interface/stlink.cfg -f target/stm32h7x.cfg -c "program $< verify reset exit"
# dfu-util reports a get_status error after "leave": the chip restarts at once. Judge by the download.
# Then set the clock: each flash costs the RTC about 0.19 s (8 flashes, 191-207 ms, 2026-12-27; not
# a reset or a DFU visit without a write, so the ROM loader's flash write), and repeated flashes add up.
# The new firmware's console port is looked for at run time (make settime again: DFU_TTY is read at
# start-up, when the radio was in DFU), up to 20 s; without it the flash still counts as done.
flash-dfu: $(BUILD)/$(TARGET).bin
	@dfu-util -a 0 -s 0x08000000:leave -D $< 2>&1 | tr '\r' '\n' | grep -v -E '^(Download|Erase)[[:space:]]*\[' | tee $(BUILD)/flash-dfu.log
	@grep -q "File downloaded successfully" $(BUILD)/flash-dfu.log && echo "flashed: the radio restarts into the new firmware"
	@for i in $$(seq 40); do ls /dev/serial/by-id/*Cooee_SDR*-if00 >/dev/null 2>&1 && break; sleep 0.5; done; \
	if ls /dev/serial/by-id/*Cooee_SDR*-if00 >/dev/null 2>&1; then sleep 2; $(MAKE) --no-print-directory settime; \
	else echo "console port not found: set the clock with make settime (a flash costs it about 0.2 s)"; fi
# the open firmware's console port; `dfu` makes it restart into the ROM bootloader
# (it ignores input for 250 ms after the port opens, so keep the port open around the command)
# (usb-Cooee_SDR_<serial>-if00; firmware before the rename: usb-Malahit_open_firmware_...)
DFU_TTY ?= $(firstword $(wildcard /dev/serial/by-id/*Cooee_SDR*-if00) $(wildcard /dev/serial/by-id/*Malahit_open_firmware*-if00) \
                       $(wildcard /dev/serial/by-id/*Cooee_SDR*) $(wildcard /dev/serial/by-id/*Malahit_open_firmware*))
dfu:
	@if dfu-util -l 2>/dev/null | grep -q 0483:df11; then echo "already in DFU"; exit 0; fi; \
	if [ -z "$(DFU_TTY)" ]; then echo "open-firmware serial port not found: hold the volume-encoder button while switching on"; exit 1; fi; \
	stty -F "$(DFU_TTY)" raw -echo 115200 && { sleep 0.5; printf 'dfu\r'; sleep 0.5; } > "$(DFU_TTY)"; \
	for i in $$(seq 20); do dfu-util -l 2>/dev/null | grep -q 0483:df11 && { echo "radio is in DFU (0483:df11)"; exit 0; }; sleep 0.5; done; \
	echo "no DFU device appeared"; exit 1
# Set the radio's clock and date from this PC (keep the PC NTP-synced). The time is taken
# after the port's 250 ms quiet window, just before the command is written.
settime:
	@if [ -z "$(DFU_TTY)" ]; then echo "open-firmware serial port not found"; exit 1; fi; \
	stty -F "$(DFU_TTY)" raw -echo 115200 && { sleep 0.5; \
	  t=$$(date -u +%s%3N); printf 'utc %s %s\r' $$(( t % 86400000 )) $$(( t / 86400000 )); sleep 0.3; } > "$(DFU_TTY)"; \
	echo "clock sent: $$(date -u +%H:%M:%S.%3N) UTC"
rtt:
	openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
	  -c "init; rtt setup 0x20000000 0x20000 \"SEGGER RTT\"; rtt start; rtt server start 9090 0"

clean:
	rm -rf $(BUILD) build-smoke build-sim
	$(MAKE) -C host clean
-include $(OBJ:.o=.d)
.PHONY: settime all smoke test sim filters flash-swd flash-dfu dfu rtt clean
