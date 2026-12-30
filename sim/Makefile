# Desktop simulator of the Cooee SDR screen (SDL2). From the top: make sim
#   ../build-sim/cooee-sim      run it (see cooee_sim.c for the keys)
# Needs a host C compiler and SDL2 (Debian/Ubuntu: libsdl2-dev; macOS: brew install sdl2).
CC      ?= cc
OUT     = ../build-sim
SDL_CF  := $(shell sdl2-config --cflags)
SDL_LD  := $(shell sdl2-config --libs)
# as the default firmware build (Makefile: NN=0, HN=1)
CFLAGS  = -O2 -g -ffunction-sections -fdata-sections -std=gnu11 -Wall -Wextra -Wno-unused-parameter -DCOOEE_NN=0 -DCOOEE_HN=1 -DCOOEE_CNR=1 -I. -I../app -I../ui -I../dsp -I../drivers -I../decoders -I../third_party/ft8_lib
UI_SRC  = ../ui/ui.c ../ui/wspr_map.c ../ui/world_map_gen.c ../decoders/geo.c ../ui/spec_snap.c ../ui/stations.c \
          ../ui/stations_gen.c ../decoders/ncdxf.c ../ui/qrcode.c ../ui/gfx.c ../ui/fonts_gen.c ../ui/fonts_cooee_gen.c \
          ../ui/spectrum.c ../ui/mirror.c ../drivers/ili9488.c ../app/settings.c ../app/band_plan.c ../ui/sigmon.c \
          ../app/spurs.c
FT8     = ../third_party/ft8_lib
DSP_SRC = ../dsp/rx_chain.c ../dsp/rds.c ../dsp/audio_proc.c ../dsp/ap_nr.c ../dsp/ap_neural.c ../dsp/ap_cnr.c \
          ../dsp/noise_blanker.c ../dsp/rf_agc.c ../dsp/sonde_iq.c ../dsp/wide_iq.c ../dsp/spec_fft.c
# every decoder of the firmware (the FreeRTOS port has no CW-DEEP or RTTY-DEEP), and ft8_lib
DEC_SRC = $(filter-out ../decoders/deepcw_% ../decoders/rttynn_% ../decoders/geo.c ../decoders/ncdxf.c,$(wildcard ../decoders/*.c)) \
          $(FT8)/ft8/constants.c $(FT8)/ft8/crc.c $(FT8)/ft8/decode.c $(FT8)/ft8/encode.c $(FT8)/ft8/ldpc.c \
          $(FT8)/ft8/message.c $(FT8)/ft8/text.c $(FT8)/common/monitor.c $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c
# Codec 2 (M17 voice), as the firmware builds it: the 3200 and 1600 decode only. codec2.c refers to
# the modes left out, so the link drops what nothing uses. Its warnings are not ours.
C2      = ../third_party/codec2/src
C2_SRC  = $(addprefix $(C2)/,codec2.c sine.c quantise.c lpc.c lsp.c phase.c postfilter.c interp.c nlp.c codec2_fft.c \
          pack.c mbest.c codebook.c codebookd.c codebookge.c codebookjmv.c)
C2_DEFS = -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1
ifeq ($(shell uname),Darwin)
GC_LD   = -Wl,-dead_strip
else
GC_LD   = -Wl,--gc-sections
endif
SIM_SRC = cooee_sim.c sim_radio.c sim_band.c sim_iqfile.c sim_rx.c sim_dec.c sim_kiwi.c sim_mon.c sim_rsp.c sim_rsp_api.c
# an SDRplay RSP2 (--rsp) where the SDRplay API's headers are installed; the library loads at run
# time (dlopen), so the simulator starts without it. RSP=0 builds without it.
RSP_H  := $(firstword $(wildcard /usr/local/include/sdrplay_api.h /usr/include/sdrplay_api.h))
ifneq ($(and $(RSP_H),$(filter-out 0,$(RSP))$(if $(RSP),,1)),)
RSP_CF  = -DSIM_RSP_API=1 -I$(dir $(RSP_H))
RSP_LD  = -ldl
endif
SRC     = $(SIM_SRC) $(UI_SRC) $(DSP_SRC) $(DEC_SRC) $(C2_SRC)
OBJ     = $(patsubst %.c,$(OUT)/obj/%.o,$(subst ../,,$(SRC)))

$(OUT)/cooee-sim: $(OBJ)
	$(CC) $(OBJ) $(SDL_LD) $(GC_LD) -lm -lpthread $(RSP_LD) -o $@
$(OUT)/obj/%.o: %.c $(wildcard *.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SDL_CF) -MMD -MP -c $< -o $@
$(OUT)/obj/%.o: ../%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@
$(OUT)/obj/third_party/codec2/%.o: CFLAGS += -D__EMBEDDED__ $(C2_DEFS) -I$(C2) -I$(FT8)/fft -w
$(OUT)/obj/decoders/m17_voice.o: CFLAGS += $(C2_DEFS) -I$(C2)
$(OUT)/obj/sim_rsp_api.o: CFLAGS += $(RSP_CF)
-include $(OBJ:.o=.d)
$(OUT):
	mkdir -p $@
# no window: the real mouse path through SDL's event scaling, at --scale 2; then the monitor, its
# scan and SPUR (the spur record at 0x4680 = 18048 in the FRAM file), and touch off
check: $(OUT)/cooee-sim
	SDL_VIDEODRIVER=dummy $(OUT)/cooee-sim --scale 2 --fram $(OUT)/check_fram.bin --script check_mouse.txt
	rm -f $(OUT)/check_fram.bin
	SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy $(OUT)/cooee-sim --mute --fram $(OUT)/check_fram.bin --script check_monitor.txt
	@od -A n -c -j 18048 -N 4 $(OUT)/check_fram.bin | tr -d ' \n' | grep -q SPR1 && echo "SPUR: the spur record is in the FRAM file"
	rm -f $(OUT)/check_fram.bin
clean:
	rm -rf $(OUT)
.PHONY: clean check
