# Desktop simulator of the Cooee SDR screen (SDL2). From the top: make sim
#   ../build-sim/cooee-sim      run it (see cooee_sim.c for the keys)
# Needs a host C compiler and SDL2 (Debian/Ubuntu: libsdl2-dev; macOS: brew install sdl2).
CC      ?= cc
OUT     = ../build-sim
SDL_CF  := $(shell sdl2-config --cflags)
SDL_LD  := $(shell sdl2-config --libs)
# as the default firmware build (Makefile: NN=0, HN=1)
CFLAGS  = -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter -DCOOEE_NN=0 -DCOOEE_HN=1 -DCOOEE_CNR=1 -I. -I../app -I../ui -I../dsp -I../drivers -I../decoders -I../third_party/ft8_lib
UI_SRC  = ../ui/ui.c ../ui/wspr_map.c ../ui/world_map_gen.c ../decoders/geo.c ../ui/spec_snap.c ../ui/stations.c \
          ../ui/stations_gen.c ../decoders/ncdxf.c ../ui/qrcode.c ../ui/gfx.c ../ui/fonts_gen.c ../ui/fonts_cooee_gen.c \
          ../ui/spectrum.c ../ui/mirror.c ../drivers/ili9488.c ../app/settings.c ../app/band_plan.c
FT8     = ../third_party/ft8_lib
DSP_SRC = ../dsp/rx_chain.c ../dsp/rds.c ../dsp/audio_proc.c ../dsp/ap_nr.c ../dsp/ap_neural.c ../dsp/ap_cnr.c \
          ../dsp/noise_blanker.c ../dsp/rf_agc.c ../dsp/sonde_iq.c ../dsp/wide_iq.c ../dsp/spec_fft.c
# every decoder of the firmware (the FreeRTOS port has no CW-DEEP or RTTY-DEEP), and ft8_lib
DEC_SRC = $(filter-out ../decoders/deepcw_% ../decoders/rttynn_% ../decoders/geo.c ../decoders/ncdxf.c,$(wildcard ../decoders/*.c)) \
          $(FT8)/ft8/constants.c $(FT8)/ft8/crc.c $(FT8)/ft8/decode.c $(FT8)/ft8/encode.c $(FT8)/ft8/ldpc.c \
          $(FT8)/ft8/message.c $(FT8)/ft8/text.c $(FT8)/common/monitor.c $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c
SIM_SRC = cooee_sim.c sim_radio.c sim_band.c sim_iqfile.c sim_rx.c sim_dec.c sim_kiwi.c
SRC     = $(SIM_SRC) $(UI_SRC) $(DSP_SRC) $(DEC_SRC)
OBJ     = $(patsubst %.c,$(OUT)/obj/%.o,$(subst ../,,$(SRC)))

$(OUT)/cooee-sim: $(OBJ)
	$(CC) $(OBJ) $(SDL_LD) -lm -lpthread -o $@
$(OUT)/obj/%.o: %.c $(wildcard *.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SDL_CF) -MMD -MP -c $< -o $@
$(OUT)/obj/%.o: ../%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@
-include $(OBJ:.o=.d)
$(OUT):
	mkdir -p $@
# no window: the real mouse path through SDL's event scaling, at --scale 2
check: $(OUT)/cooee-sim
	SDL_VIDEODRIVER=dummy $(OUT)/cooee-sim --scale 2 --fram $(OUT)/check_fram.bin --script check_mouse.txt
	rm -f $(OUT)/check_fram.bin
clean:
	rm -rf $(OUT)
.PHONY: clean check
