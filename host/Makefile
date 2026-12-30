# Host-side tests: build the firmware DSP/decoder sources natively and run them.
FT8 = ../third_party/ft8_lib
CC ?= cc
CFLAGS = -O2 -g -std=gnu11 -DCOOEE_NN=1 -DCOOEE_HN=1 -Wall -Wextra -Wno-unused-parameter -I../dsp -I../decoders -I$(FT8)
FT8_SRC = $(FT8)/ft8/constants.c $(FT8)/ft8/crc.c $(FT8)/ft8/decode.c $(FT8)/ft8/encode.c \
          $(FT8)/ft8/ldpc.c $(FT8)/ft8/message.c $(FT8)/ft8/text.c \
          $(FT8)/common/monitor.c $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c
# Codec 2 (M17 voice): the firmware's subset and flags; its warnings are not ours (-w)
C2 = ../third_party/codec2/src
C2_SRC = $(addprefix $(C2)/,codec2.c sine.c quantise.c lpc.c lsp.c phase.c postfilter.c interp.c nlp.c codec2_fft.c \
         pack.c mbest.c codebook.c codebookd.c codebookge.c codebookjmv.c)
C2_FLAGS = -D__EMBEDDED__ -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1 -I$(C2) -I$(FT8)/fft
libc2_host.a: $(C2_SRC) $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c
	rm -rf c2_obj && mkdir -p c2_obj
	for f in $^; do $(CC) -O2 -g -std=gnu11 -w -ffunction-sections -fdata-sections $(C2_FLAGS) -c $$f -o c2_obj/$$(basename $${f%.c}).o || exit 1; done
	rm -f $@ && ar rcs $@ c2_obj/*.o
FTX_SRC = ../decoders/ftx_rx.c ../decoders/ftx_dec.c ../decoders/ftx_bb.c
FW_SRC  = ../dsp/rx_chain.c ../dsp/rds.c $(FTX_SRC)

all: test

test_input: test_input.c ../drivers/encoder.c
	$(CC) $(CFLAGS) -I../drivers $^ -o $@

test_display: test_display.c ../drivers/ili9488.c ../drivers/ft6x36.c ../ui/gfx.c ../ui/fonts_gen.c ../ui/fonts_cooee_gen.c ../ui/spectrum.c ../ui/mirror.c ../ui/screen_bench.c ../dsp/spec_fft.c
	$(CC) $(CFLAGS) -I../drivers -I../ui -I../app $^ $(FT8)/fft/kiss_fft.c -lm -o $@

test_console: test_console.c ../ui/console.c
	$(CC) $(CFLAGS) -I../ui -I../app $^ -o $@

WM_SRC = ../ui/wspr_map.c ../ui/world_map_gen.c ../decoders/geo.c ../ui/spec_snap.c ../ui/stations.c ../ui/stations_gen.c ../decoders/ncdxf.c
test_ui: test_ui.c ../ui/ui.c ../ui/sigmon.c $(WM_SRC) ../ui/qrcode.c ../ui/gfx.c ../ui/fonts_gen.c ../ui/fonts_cooee_gen.c ../ui/spectrum.c ../ui/mirror.c ../drivers/ili9488.c ../app/settings.c ../app/band_plan.c
	$(CC) $(CFLAGS) -I../drivers -I../ui -I../app $^ -lm -Wl,--wrap=malloc -o $@  # a short heap, on demand

test_sim_radio: test_sim_radio.c ../sim/sim_radio.c ../sim/sim_radio.h ../dsp/rx_chain.c ../dsp/rds.c ../ui/spectrum.c ../ui/mirror.c ../app/settings.c ../app/band_plan.c ../ui/gfx.c ../drivers/ili9488.c ../ui/fonts_gen.c ../ui/fonts_cooee_gen.c
	$(CC) $(CFLAGS) -I../sim -I../drivers -I../ui -I../app $(filter %.c,$^) -lm -o $@

SIM_DSP = ../dsp/rx_chain.c ../dsp/rds.c ../dsp/audio_proc.c ../dsp/ap_nr.c ../dsp/ap_neural.c ../dsp/ap_cnr.c ../dsp/noise_blanker.c ../dsp/rf_agc.c \
          ../dsp/sonde_iq.c ../dsp/wide_iq.c ../dsp/spec_fft.c $(FT8_SRC)
# the simulator's receiver and band (the band's FT8/WSPR messages use the firmware's encoders)
SIM_RX  = ../sim/sim_rx.c ../sim/sim_band.c ../sim/sim_iqfile.c ../sim/sim_kiwi.c ../sim/sim_rsp.c ../sim/sim_radio.c ../decoders/wspr_msg.c \
          ../ui/spectrum.c ../ui/mirror.c ../app/settings.c ../app/band_plan.c ../ui/gfx.c ../drivers/ili9488.c ../ui/fonts_gen.c \
          ../ui/fonts_cooee_gen.c $(SIM_DSP) $(wildcard ../sim/*.h)
SIM_CF  = -I../sim -I../drivers -I../ui -I../app -I$(FT8)
test_sim_rx: test_sim_rx.c $(SIM_RX)
	$(CC) $(CFLAGS) $(SIM_CF) $(filter %.c,$^) -lm -lpthread -o $@
# every decoder of the default build (not the -DEEP ones), as the simulator links them
SIM_DEC = $(filter-out ../decoders/deepcw_% ../decoders/rttynn_% ../decoders/wspr_msg.c,$(wildcard ../decoders/*.c))
test_sim_dec: test_sim_dec.c ../sim/sim_dec.c $(SIM_RX) $(SIM_DEC) libc2_host.a
	$(CC) $(CFLAGS) $(SIM_CF) $(C2_FLAGS) -ffunction-sections -fdata-sections $(filter %.c,$^) libc2_host.a -lm -lpthread -Wl,--gc-sections -o $@  # M17 voice: Codec 2
# the simulator's monitor and scan, through the firmware's UI and monitor
test_sim_mon: test_sim_mon.c ../sim/sim_mon.c ../ui/ui.c ../ui/sigmon.c $(WM_SRC) ../ui/qrcode.c $(SIM_RX)
	$(CC) $(CFLAGS) $(SIM_CF) $(filter %.c,$^) -lm -lpthread -o $@
# the simulator's SDRplay RSP2 source, with a stand-in for the SDRplay API (not needed here)
test_sim_rsp: test_sim_rsp.c ../sim/sim_mon.c ../ui/ui.c ../ui/sigmon.c $(WM_SRC) ../ui/qrcode.c $(SIM_RX)
	$(CC) $(CFLAGS) $(SIM_CF) $(filter %.c,$^) -lm -lpthread -o $@
test_sim_kiwi: test_sim_kiwi.c ../sim/sim_kiwi.c ../sim/sim_kiwi.h
	$(CC) $(CFLAGS) -I../sim $(filter %.c,$^) -lm -lpthread -o $@

test_mirror: test_mirror.c ../ui/mirror.c ../ui/ui.c ../ui/sigmon.c $(WM_SRC) ../ui/qrcode.c ../ui/gfx.c ../ui/fonts_gen.c ../ui/fonts_cooee_gen.c ../ui/spectrum.c ../drivers/ili9488.c ../app/settings.c ../app/band_plan.c
	$(CC) $(CFLAGS) -I../drivers -I../ui -I../app $^ -lm -o $@

test_cat: test_cat.c ../app/cat.c
	$(CC) $(CFLAGS) -I../app $^ -o $@

test_band_plan: test_band_plan.c ../app/band_plan.c ../app/band_plan.h ../app/settings.c
	$(CC) $(CFLAGS) -I../app test_band_plan.c ../app/band_plan.c ../app/settings.c -lm -o $@

test_battery: test_battery.c ../app/battery.c ../app/battery.h
	$(CC) $(CFLAGS) -I../app test_battery.c ../app/battery.c -o $@

test_settings: test_settings.c ../app/settings.c ../app/band_plan.c
	$(CC) $(CFLAGS) -I../app $^ -lm -o $@

test_frontend: test_frontend.c ../drivers/frontend.c
	$(CC) $(CFLAGS) -I../drivers $^ -o $@

test_msi001: test_msi001.c ../drivers/msi001.c
	$(CC) $(CFLAGS) -I../drivers $^ -o $@

test_rds: test_rds.c ../dsp/rds.c
	$(CC) $(CFLAGS) $^ -lm -o $@

test_timesync: test_timesync.c ../decoders/utc_clock.c ../decoders/ft8_timesync.c
	$(CC) $(CFLAGS) $^ -lm -o $@
# ap_nr.c is #included by the test (gain hook for shadow filtering)
HN_SRC  = ../dsp/ap_neural.c ../dsp/ap_cnr.c
AP_SRC  = ../dsp/audio_proc.c ../dsp/noise_blanker.c $(HN_SRC) $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c
test_hop_meas: test_hop_meas.c ../dsp/hop_meas.c ../dsp/hop_meas.h
	$(CC) $(CFLAGS) test_hop_meas.c ../dsp/hop_meas.c -lm -o $@

test_rf_agc: test_rf_agc.c ../dsp/rf_agc.c ../dsp/rf_agc.h
	$(CC) $(CFLAGS) test_rf_agc.c ../dsp/rf_agc.c -lm -o $@
# the Cooee NR network against its PyTorch golden vector (tools/nr_train/export_c.py)
test_cnr: test_cnr.c cnr_golden.h ../dsp/ap_cnr.c ../dsp/ap_cnr.h ../dsp/ap_cnr_cfg.h ../dsp/ap_cnr_q8.h
	$(CC) $(CFLAGS) test_cnr.c ../dsp/ap_cnr.c $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c -lm -o $@
test_audio_proc: test_audio_proc.c $(AP_SRC) ../dsp/ap_nr.c ../dsp/audio_proc.h ../dsp/noise_blanker.h
	$(CC) $(CFLAGS) test_audio_proc.c $(AP_SRC) -lm -o $@
test_ftx_chain: test_ftx_chain.c $(FW_SRC)
	$(CC) $(CFLAGS) $^ $(FT8_SRC) -lm -o $@
test_ftx_hold: test_ftx_hold.c $(FTX_SRC)
	$(CC) $(CFLAGS) $^ $(FT8_SRC) -lm -o $@
test_ftx_sens: test_ftx_sens.c ftx_rx_v0.c $(FTX_SRC)
	$(CC) $(CFLAGS) -DFTX_RX_PROFILE $^ $(FT8_SRC) -lm -o $@
WSPR_SRC = ../decoders/wspr_rx.c ../decoders/wspr_dec.c ../decoders/wspr_msg.c ../decoders/wspr_fano.c
test_qrcode: test_qrcode.c ../ui/qrcode.c ../ui/qrcode.h
	$(CC) $(CFLAGS) test_qrcode.c ../ui/qrcode.c -o $@

test_geo: test_geo.c ../decoders/geo.c ../decoders/geo.h
	$(CC) $(CFLAGS) test_geo.c ../decoders/geo.c -lm -o $@

test_wspr: test_wspr.c $(WSPR_SRC) ../decoders/wspr_rx.h ../decoders/wspr_dec.h ../decoders/wspr_msg.h ../decoders/wspr_fano.h
	$(CC) $(CFLAGS) test_wspr.c $(WSPR_SRC) -lm -o $@
test_rx_modes: test_rx_modes.c ../dsp/rx_chain.c ../dsp/rds.c
	$(CC) $(CFLAGS) $^ -lm -o $@
test_cw_rx: test_cw_rx.c ../decoders/cw_rx.c
	$(CC) $(CFLAGS) $^ -lm -o $@
test_rtty_rx: test_rtty_rx.c ../decoders/rtty_rx.c
	$(CC) $(CFLAGS) $^ -lm -o $@
test_rtty_auto: test_rtty_auto.c ../decoders/rtty_auto.c ../decoders/rtty_auto.h ../decoders/rtty_rx.c ../decoders/rtty_rx.h
	$(CC) $(CFLAGS) test_rtty_auto.c ../decoders/rtty_auto.c ../decoders/rtty_rx.c $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c -lm -o $@
test_cw_beep: test_cw_beep.c ../dsp/cw_beep.c ../dsp/cw_beep.h
	$(CC) $(CFLAGS) -I../dsp test_cw_beep.c ../dsp/cw_beep.c -lm -o $@

test_spec_narrow: test_spec_narrow.c ../dsp/spec_fft.c ../dsp/sonde_iq.c ../dsp/spec_fft.h
	$(CC) $(CFLAGS) -I../dsp test_spec_narrow.c ../dsp/spec_fft.c ../dsp/sonde_iq.c $(FT8)/fft/kiss_fft.c -lm -o $@

test_sigmon: test_sigmon.c ../ui/sigmon.c ../ui/sigmon.h
	$(CC) $(CFLAGS) -I../ui test_sigmon.c ../ui/sigmon.c -lm -o $@
test_stations: test_stations.c ../ui/stations.c ../ui/stations_gen.c ../ui/stations.h
	$(CC) $(CFLAGS) -I../ui test_stations.c ../ui/stations.c ../ui/stations_gen.c -o $@

test_dec_scratch: test_dec_scratch.c ../decoders/dec_scratch.c ../decoders/dec_scratch.h $(FTX_SRC) $(WSPR_SRC)
	$(CC) $(CFLAGS) test_dec_scratch.c ../decoders/dec_scratch.c $(FTX_SRC) $(WSPR_SRC) $(FT8_SRC) -lm -o $@
test_clock_trust: test_clock_trust.c ../app/clock_trust.h
	$(CC) $(CFLAGS) -I../app test_clock_trust.c -o $@
test_rtc_calc: test_rtc_calc.c ../hal/rtc_calc.h
	$(CC) $(CFLAGS) -I../hal test_rtc_calc.c -o $@
test_task_name: test_task_name.c ../hal/task_name.h
	$(CC) $(CFLAGS) -I../hal test_task_name.c -o $@
test_spurs: test_spurs.c ../app/spurs.c ../app/spurs.h ../app/band_plan.c ../app/settings.c ../ui/sigmon.h
	$(CC) $(CFLAGS) -I../app -I../ui test_spurs.c ../app/spurs.c ../app/band_plan.c ../app/settings.c -lm -o $@
test_scan_time: test_scan_time.c ../app/scan_time.h
	$(CC) $(CFLAGS) -I../app test_scan_time.c -o $@

test_cdc_tx: test_cdc_tx.c ../hal/cdc_tx_guard.h ../third_party/tinyusb/src/common/tusb_fifo.c
	$(CC) $(CFLAGS) -I../hal -Itusb_host -I../third_party/tinyusb/src test_cdc_tx.c ../third_party/tinyusb/src/common/tusb_fifo.c -o $@

test_msg_ring: test_msg_ring.c ../app/msg_ring.c ../app/msg_ring.h
	$(CC) $(CFLAGS) -I../app test_msg_ring.c ../app/msg_ring.c -pthread -o $@

test_msg_ring_tsan: test_msg_ring.c ../app/msg_ring.c ../app/msg_ring.h
	$(CC) $(CFLAGS) -fsanitize=thread -I../app test_msg_ring.c ../app/msg_ring.c -pthread -o $@

test_rtc_drift: test_rtc_drift.c ../app/rtc_drift.c ../app/rtc_drift.h
	$(CC) $(CFLAGS) -I../app test_rtc_drift.c ../app/rtc_drift.c -lm -o $@

test_wwv: test_wwv.c ../decoders/wwv_rx.c ../decoders/wwv_rx.h
	$(CC) $(CFLAGS) test_wwv.c ../decoders/wwv_rx.c -lm -o $@

test_ncdxf: test_ncdxf.c ../decoders/ncdxf.c ../decoders/ncdxf.h
	$(CC) $(CFLAGS) test_ncdxf.c ../decoders/ncdxf.c -lm -o $@

test_navtex: test_navtex.c ../decoders/navtex_rx.c ../decoders/navtex_rx.h
	$(CC) $(CFLAGS) test_navtex.c ../decoders/navtex_rx.c -lm -o $@
test_wefax: test_wefax.c ../decoders/wefax_rx.c ../decoders/wefax_rx.h
	$(CC) $(CFLAGS) test_wefax.c ../decoders/wefax_rx.c -lm -o $@
RS41_SRC = ../dsp/sonde_iq.c ../decoders/rs41_rx.c
test_rs41: test_rs41.c $(RS41_SRC) ../dsp/sonde_iq.h ../decoders/rs41_rx.h
	$(CC) $(CFLAGS) test_rs41.c $(RS41_SRC) -lm -o $@
# the RS41 chain under ASan/UBSan (quick case set, no sweep)
rs41_san: test_rs41.c $(RS41_SRC)
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wall -Wextra \
	  -I../dsp -I../decoders test_rs41.c $(RS41_SRC) -lm -o test_rs41_san
	./test_rs41_san quick
POCSAG_SRC = ../dsp/sonde_iq.c ../decoders/pocsag_rx.c
test_sonde_afsk: test_sonde_afsk.c ../dsp/sonde_iq.c ../decoders/afsk_uart.c ../decoders/imet_rx.c ../decoders/c50_rx.c ../decoders/afsk_uart.h ../decoders/imet_rx.h ../decoders/c50_rx.h
	$(CC) $(CFLAGS) test_sonde_afsk.c ../dsp/sonde_iq.c ../decoders/afsk_uart.c ../decoders/imet_rx.c ../decoders/c50_rx.c -lm -o $@

test_ism: test_ism.c ../decoders/ism_rx.c ../decoders/ism_rx.h
	$(CC) $(CFLAGS) test_ism.c ../decoders/ism_rx.c -lm -o $@
test_ism_san: test_ism.c ../decoders/ism_rx.c ../decoders/ism_rx.h
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wall -Wextra \
	  -Wno-unused-parameter -I../decoders test_ism.c ../decoders/ism_rx.c -lm -o $@
test_m17_voice: test_m17_voice.c ../decoders/m17_voice.c ../decoders/m17_voice.h libc2_host.a
	$(CC) $(CFLAGS) -I$(C2) test_m17_voice.c ../decoders/m17_voice.c libc2_host.a -lm -Wl,--gc-sections -Wl,--wrap=codec2_decode -o $@  # Codec 2 refers to modes not built

test_m17: test_m17.c ../dsp/sonde_iq.c ../decoders/m17_rx.c ../dsp/sonde_iq.h ../decoders/m17_rx.h
	$(CC) $(CFLAGS) test_m17.c ../dsp/sonde_iq.c ../decoders/m17_rx.c -lm -o $@
test_pocsag: test_pocsag.c $(POCSAG_SRC) ../dsp/sonde_iq.h ../decoders/pocsag_rx.h
	$(CC) $(CFLAGS) test_pocsag.c $(POCSAG_SRC) -lm -o $@
# the POCSAG chain under ASan/UBSan (quick set)
pocsag_san: test_pocsag.c $(POCSAG_SRC)
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wall -Wextra \
	  -I../dsp -I../decoders test_pocsag.c $(POCSAG_SRC) -lm -o test_pocsag_san
	./test_pocsag_san quick
# Cortex-M7 instruction count of pocsag_rx_process() in Unicorn (optional, like horus_m7)
pocsag_m7: test_pocsag
	mkdir -p pocsag_m7/out
	./test_pocsag dump pocsag_m7/out/iq.s16
	$(M7CC) -I../decoders -T m7bench/bench.ld pocsag_m7/bench.c ../decoders/pocsag_rx.c --specs=nosys.specs -lm -o pocsag_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss pocsag_m7/out/bench.elf pocsag_m7/out/bench.bin
	$(PYTHON) pocsag_m7/count.py pocsag_m7/out/bench.elf pocsag_m7/out/bench.bin pocsag_m7/out/iq.s16
# Cortex-M7 instruction count of m17_rx_process() (as pocsag_m7)
m17_m7: test_m17
	mkdir -p m17_m7/out
	./test_m17 dumpiq m17_m7/out/iq.s16
	$(M7CC) -I../decoders -T m7bench/bench.ld m17_m7/bench.c ../decoders/m17_rx.c --specs=nosys.specs -lm -o m17_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss m17_m7/out/bench.elf m17_m7/out/bench.bin
	$(PYTHON) m17_m7/count.py m17_m7/out/bench.elf m17_m7/out/bench.bin m17_m7/out/iq.s16
DEEPCW_SRC = ../decoders/deepcw_rx.c ../decoders/deepcw_net.c ../decoders/deepcw_model.c
DEEPCW_DEF = '-DDEEPCW_MODEL_FILE="../third_party/deepcw/model_en_narrow.bin"'
test_deepcw: test_deepcw.c $(DEEPCW_SRC) ../decoders/deepcw_rx.h ../decoders/deepcw_net.h ../third_party/deepcw/model_en_narrow.bin
	$(CC) $(CFLAGS) $(DEEPCW_DEF) test_deepcw.c $(DEEPCW_SRC) -lm -o $@
RTTYNN_SRC = ../decoders/rttynn_rx.c ../decoders/rttynn_net.c ../decoders/rttynn_model.c
RTTYNN_DEF = '-DRTTYNN_MODEL_FILE="../models/rttynn.bin"'
test_rttynn: test_rttynn.c $(RTTYNN_SRC) ../decoders/rttynn_net.h ../decoders/rttynn_rx.h ../models/rttynn.bin
	$(CC) $(CFLAGS) $(RTTYNN_DEF) test_rttynn.c $(RTTYNN_SRC) -lm -o $@
# Cortex-M7 instruction count of rttynn_net runs (4..8 s windows) and its front end, in Unicorn
rttynn_m7: rttynn_golden.bin
	mkdir -p rttynn_m7/out
	$(M7CC) -mfp16-format=ieee -I../decoders $(RTTYNN_DEF) -T m7bench/bench.ld rttynn_m7/bench.c ../decoders/rttynn_net.c ../decoders/rttynn_model.c --specs=nosys.specs -lm -o rttynn_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss rttynn_m7/out/bench.elf rttynn_m7/out/bench.bin
	$(PYTHON) rttynn_m7/count.py rttynn_m7/out/bench.elf rttynn_m7/out/bench.bin rttynn_golden.bin
# Cortex-M7 instruction count of deepcw_net runs (2..10 s windows) in Unicorn (optional, like m17_m7)
deepcw_m7: deepcw_golden.bin
	mkdir -p deepcw_m7/out
	$(M7CC) -I../decoders $(DEEPCW_DEF) -T m7bench/bench.ld deepcw_m7/bench.c ../decoders/deepcw_net.c ../decoders/deepcw_model.c --specs=nosys.specs -lm -o deepcw_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss deepcw_m7/out/bench.elf deepcw_m7/out/bench.bin
	$(PYTHON) deepcw_m7/count.py deepcw_m7/out/bench.elf deepcw_m7/out/bench.bin deepcw_golden.bin
# Cortex-M7 instruction count of the neural NR (dsp/ap_neural.c) in Unicorn (optional)
hn_m7:
	mkdir -p hn_m7/out
	$(M7CC) -I../dsp -I$(FT8) -T m7bench/bench.ld hn_m7/bench.c $(HN_SRC) $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c --specs=nosys.specs -lm -o hn_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss hn_m7/out/bench.elf hn_m7/out/bench.bin
	$(PYTHON) hn_m7/count.py hn_m7/out/bench.elf hn_m7/out/bench.bin 0
	$(PYTHON) hn_m7/count.py hn_m7/out/bench.elf hn_m7/out/bench.bin 1
AIS_SRC = ../dsp/sonde_iq.c ../decoders/ais_rx.c
test_ais: test_ais.c $(AIS_SRC) ../dsp/sonde_iq.h ../decoders/ais_rx.h
	$(CC) $(CFLAGS) test_ais.c $(AIS_SRC) -lm -o $@
# the AIS chain under ASan/UBSan (quick run)
test_ais_san: test_ais.c $(AIS_SRC)
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wall -Wextra \
	  -Wno-unused-parameter -I../dsp -I../decoders test_ais.c $(AIS_SRC) -lm -o $@
# Cortex-M7 instruction count of ais_rx_process() in Unicorn (optional, like horus_m7)
ais_m7: test_ais
	mkdir -p ais_m7/out
	./test_ais dump ais_m7/out/iq.s16
	$(M7CC) -I../decoders -T m7bench/bench.ld ais_m7/bench.c ../decoders/ais_rx.c --specs=nosys.specs -lm -o ais_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss ais_m7/out/bench.elf ais_m7/out/bench.bin
	$(PYTHON) ais_m7/count.py ais_m7/out/bench.elf ais_m7/out/bench.bin ais_m7/out/iq.s16
HORUS_SRC = ../decoders/horus_rx.c ../decoders/horus_fsk.c ../decoders/horus_l2.c $(FT8)/fft/kiss_fft.c $(FT8)/fft/kiss_fftr.c
HORUS_H   = ../decoders/horus_rx.h ../decoders/horus_fsk.h ../decoders/horus_l2.h ../decoders/horus_golay_tab.h
test_horus: test_horus.c $(HORUS_SRC) $(HORUS_H)
	$(CC) $(CFLAGS) test_horus.c $(HORUS_SRC) -lm -o $@
# Horus decoder under ASan/UBSan (quick run: no sensitivity sweep, 60 s of noise)
test_horus_asan: test_horus.c $(HORUS_SRC) $(HORUS_H)
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wall -Wextra \
	  -Wno-unused-parameter -I../decoders -I$(FT8) test_horus.c $(HORUS_SRC) -lm -o $@
SSTV_SRC = ../decoders/sstv_rx.c ../dsp/rx_chain.c ../dsp/rds.c
test_sstv: test_sstv.c $(SSTV_SRC) ../decoders/sstv_rx.h
	$(CC) $(CFLAGS) test_sstv.c $(SSTV_SRC) -lm -o $@
# SSTV decoder under ASan/UBSan (quick case set)
test_sstv_asan: test_sstv.c $(SSTV_SRC) ../decoders/sstv_rx.h
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wall -Wextra \
	  -Wno-unused-parameter -I../dsp -I../decoders test_sstv.c $(SSTV_SRC) -lm -o $@
# APRS (AFSK 1200 / AX.25) decoder: end-to-end through rx_chain NFM. test_aprs_asan = quick run under ASan/UBSan.
APRS_SRC = ../decoders/aprs_rx.c ../decoders/aprs_parse.c
test_aprs: test_aprs.c $(APRS_SRC) ../decoders/aprs_rx.h ../dsp/rx_chain.c ../dsp/rds.c
	$(CC) $(CFLAGS) test_aprs.c $(APRS_SRC) ../dsp/rx_chain.c ../dsp/rds.c -lm -o $@
test_aprs_asan: test_aprs.c $(APRS_SRC) ../decoders/aprs_rx.h ../dsp/rx_chain.c ../dsp/rds.c
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
	  -I../dsp -I../decoders test_aprs.c $(APRS_SRC) ../dsp/rx_chain.c ../dsp/rds.c -lm -o $@
	./test_aprs_asan quick
# Cortex-M7 instruction count of aprs_rx_push() in Unicorn (optional, like horus_m7)
aprs_m7: test_aprs
	mkdir -p aprs_m7/out
	./test_aprs dump aprs_m7/out/audio.f32
	arm-none-eabi-gcc -mcpu=cortex-m7 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard -O2 -std=gnu11 -fsingle-precision-constant \
	  -ffunction-sections -nostartfiles -specs=nano.specs -I../decoders -T m7bench/bench.ld aprs_m7/bench.c $(APRS_SRC) \
	  --specs=nosys.specs -lm -o aprs_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss aprs_m7/out/bench.elf aprs_m7/out/bench.bin
	$(PYTHON) aprs_m7/count.py aprs_m7/out/bench.elf aprs_m7/out/bench.bin aprs_m7/out/audio.f32
.PHONY: test_aprs_asan aprs_m7
# Meshtastic / LoRa receiver (wide_iq tap + PHY + Meshtastic layer); test_mesh_asan
# runs the quick case set under ASan/UBSan
MESH_SRC = ../dsp/wide_iq.c ../decoders/lora_rx.c ../decoders/mesh_rx.c $(FT8)/fft/kiss_fft.c
MESH_H   = ../dsp/wide_iq.h ../decoders/lora_rx.h ../decoders/mesh_rx.h
test_mesh: test_mesh.c $(MESH_SRC) $(MESH_H)
	$(CC) $(CFLAGS) test_mesh.c $(MESH_SRC) -lm -o $@
test_mesh_asan: test_mesh.c $(MESH_SRC) $(MESH_H)
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wall -Wextra \
	  -Wno-unused-parameter -I../dsp -I../decoders -I$(FT8) test_mesh.c $(MESH_SRC) -lm -o $@
test: test_clock_trust test_cnr test_hop_meas test_rf_agc test_band_plan test_battery test_geo test_qrcode test_ui test_sim_radio test_sim_rx test_sim_dec test_sim_kiwi test_sim_mon test_sim_rsp test_mirror test_cat test_settings test_console test_input test_display test_frontend test_msi001 test_ftx_chain test_ftx_hold test_timesync test_rds test_audio_proc test_cw_rx test_rtty_rx test_rtty_auto test_navtex test_ncdxf test_wwv test_rtc_drift test_rtc_calc test_dec_scratch test_task_name test_cdc_tx test_scan_time test_spurs test_msg_ring test_msg_ring_tsan test_stations test_sigmon test_spec_narrow test_cw_beep test_wefax test_horus test_horus_asan test_rx_modes test_wspr test_ftx_sens test_rs41 test_pocsag test_ism test_ism_san test_m17 test_m17_voice test_sonde_afsk test_deepcw test_rttynn test_sstv test_sstv_asan test_aprs test_ais test_ais_san test_mesh test_mesh_asan
	./test_band_plan
	./test_battery
	./test_cat
	./test_ui
	./test_sim_radio
	./test_sim_rx
	./test_sim_dec
	./test_sim_kiwi
	./test_sim_mon
	./test_sim_rsp
	./test_mirror
	node ../web/test_proto.js mirror_stream.bin mirror_expect.rgb565
	node ../web/test_flash.js
	node ../web/test_freedv.js
	./test_settings
	./test_console
	./test_input
	./test_display
	./test_hop_meas
	./test_rf_agc
	./test_frontend
	./test_msi001
	./test_timesync
	./test_rds
	./test_audio_proc
	./test_cnr
	./test_rx_modes
	./test_ftx_chain 2>/dev/null | grep -vE 'Block size|Subblock|N_FFT'
	./test_ftx_hold
	./test_cw_rx
	./test_rtty_rx
	./test_rtty_auto
	./test_navtex
	./test_ncdxf
	./test_wwv
	./test_rtc_drift
	./test_rtc_calc
	./test_clock_trust
	./test_dec_scratch
	./test_task_name
	./test_cdc_tx
	./test_scan_time
	./test_spurs
	./test_msg_ring
	./test_msg_ring_tsan
	./test_stations
	./test_sigmon
	./test_spec_narrow
	./test_cw_beep
	./test_wefax
	./test_horus
	./test_horus_asan quick
	./test_wspr
	./test_geo
	./test_qrcode
	./test_rs41
	./test_pocsag
	./test_ism
	./test_ism_san
	./test_m17 quick
	./test_m17_voice
	./test_sonde_afsk quick
	./test_deepcw quick
	./test_rttynn
	./test_sstv
	./test_sstv_asan quick
	./test_aprs quick
	./test_ais
	./test_ais_san quick
	./test_mesh
	./test_mesh_asan quick
	./test_ftx_sens 2>/dev/null | grep -vE 'Block size|Subblock|N_FFT'
# Cortex-M7 instruction count of the WSPR decode on the test's slots (optional:
# needs arm-none-eabi-gcc and python unicorn, like `make smoke`).
PYTHON ?= $(if $(wildcard $(HOME)/venv/bin/python),$(HOME)/venv/bin/python,python3)
M7CC = arm-none-eabi-gcc -mcpu=cortex-m7 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard -O2 -std=gnu11 \
       -fsingle-precision-constant -ffunction-sections -nostartfiles -specs=nano.specs
wspr_m7: test_wspr
	mkdir -p wspr_m7/out
	rm -f wspr_m7/out/slot*.iq
	WSPR_DUMP_DIR=wspr_m7/out WSPR_BUSY_ONLY=1 ./test_wspr > /dev/null
	$(M7CC) -I../decoders -T wspr_m7/bench.ld wspr_m7/bench.c $(WSPR_SRC:../decoders/wspr_rx.c=) -lm -o wspr_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary wspr_m7/out/bench.elf wspr_m7/out/bench.bin
	$(PYTHON) wspr_m7/count.py wspr_m7/out/bench.elf wspr_m7/out/bench.bin wspr_m7/out/slot*.iq
# Cortex-M7 instruction count of horus_rx_push() in Unicorn (optional, like wspr_m7)
horus_m7: test_horus
	mkdir -p horus_m7/out
	./test_horus dump horus_m7/out/audio.f32
	$(M7CC) -I../decoders -I$(FT8) -T m7bench/bench.ld horus_m7/bench.c $(HORUS_SRC) --specs=nosys.specs -lm -o horus_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss horus_m7/out/bench.elf horus_m7/out/bench.bin
	$(PYTHON) horus_m7/count.py horus_m7/out/bench.elf horus_m7/out/bench.bin horus_m7/out/audio.f32
# Cortex-M7 instruction count of sstv_rx_push() in Unicorn (optional, like horus_m7)
sstv_m7: test_sstv
	mkdir -p sstv_m7/out
	./test_sstv dump sstv_m7/out/audio.f32
	$(M7CC) -I../decoders -T m7bench/bench.ld sstv_m7/bench.c ../decoders/sstv_rx.c --specs=nosys.specs -lm -o sstv_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss sstv_m7/out/bench.elf sstv_m7/out/bench.bin
	$(PYTHON) sstv_m7/count.py sstv_m7/out/bench.elf sstv_m7/out/bench.bin sstv_m7/out/audio.f32
# Cortex-M7 instruction count of mesh_rx_process() on LongFast and LongSlow IQ
# (optional, like horus_m7)
mesh_m7: test_mesh
	mkdir -p mesh_m7/out
	./test_mesh dump mesh_m7/out/lf.s16 0
	./test_mesh dump mesh_m7/out/ls.s16 1
	$(M7CC) -I../decoders -I$(FT8) -T m7bench/bench.ld mesh_m7/bench.c ../decoders/lora_rx.c ../decoders/mesh_rx.c \
	  $(FT8)/fft/kiss_fft.c --specs=nosys.specs -lm -o mesh_m7/out/bench.elf
	arm-none-eabi-objcopy -O binary -R .bss mesh_m7/out/bench.elf mesh_m7/out/bench.bin
	$(PYTHON) mesh_m7/count.py mesh_m7/out/bench.elf mesh_m7/out/bench.bin mesh_m7/out/lf.s16 0
	$(PYTHON) mesh_m7/count.py mesh_m7/out/bench.elf mesh_m7/out/bench.bin mesh_m7/out/ls.s16 1
SOAK_SRC = ../dsp/rx_chain.c ../dsp/rds.c ../dsp/noise_blanker.c ../dsp/audio_proc.c ../dsp/ap_nr.c $(HN_SRC) ../dsp/audio_out.c \
           $(FTX_SRC) ../decoders/cw_rx.c ../decoders/rtty_rx.c $(WSPR_SRC)
# whole DSP + decoder path under ASan/UBSan on clipped IQ with mode/config churn (~10 s)
soak: test_soak.c $(SOAK_SRC)
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 -I../dsp -I../decoders \
	  -I../third_party/ft8_lib test_soak.c $(SOAK_SRC) $(FT8_SRC) -lm -o test_soak
	./test_soak 2>/dev/null | grep -vE 'Block size|Subblock|N_FFT'
# Cortex-M7 instruction counts of a decode (new vs old receiver) in Unicorn;
# needs arm-none-eabi-gcc and python unicorn. Not part of `make test`. Single-
# precision FPU (Unicorn has no FP64 VFP): the few double operations are
# counted as soft-float, slightly more than on the real fpv5-d16.
M7FLAGS = -mcpu=cortex-m7 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard -O2 -std=gnu11 -fsingle-precision-constant \
          -ffunction-sections -fdata-sections -I../decoders -I$(FT8)
m7bench/bench.elf: m7bench/bench.c m7bench/bench.ld ftx_rx_v0.c $(FTX_SRC)
	arm-none-eabi-gcc $(M7FLAGS) m7bench/bench.c ftx_rx_v0.c $(FTX_SRC) $(FT8_SRC) -T m7bench/bench.ld \
	  -nostartfiles --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections -lm -o $@
	arm-none-eabi-objcopy -O binary -R .bss $@ m7bench/bench.bin
m7bench: m7bench/bench.elf test_ftx_sens
	./test_ftx_sens dump m7bench/ft8_crowd.f32 ft8 crowd > /dev/null
	./test_ftx_sens dump m7bench/ft4_crowd.f32 ft4 crowd > /dev/null
	$(PYTHON) m7bench/m7bench.py m7bench/bench.elf m7bench/bench.bin m7bench/ft8_crowd.f32 ft8
	$(PYTHON) m7bench/m7bench.py m7bench/bench.elf m7bench/bench.bin m7bench/ft4_crowd.f32 ft4
clean:
	rm -f m7bench/bench.elf m7bench/bench.bin m7bench/*.f32 test_ftx_sens
	rm -f test_hop_meas test_rf_agc test_geo test_soak test_ui ui_*.ppm test_sim_radio test_sim_rx test_sim_dec test_sim_kiwi test_sim_mon test_sim_rsp test_mirror mirror_stream.bin mirror_expect.rgb565 test_cat test_settings test_console test_input test_display bench_screen.ppm test_frontend test_ftx_chain test_ftx_hold test_timesync test_rds test_msi001 test_audio_proc test_cnr test_cw_rx test_rtty_rx test_rtty_auto test_navtex test_ncdxf test_wwv test_rtc_drift test_rtc_calc test_dec_scratch test_stations test_spec_narrow test_cw_beep test_wefax test_horus test_horus_asan test_rx_modes test_wspr test_rs41 test_rs41_san test_m17_voice libc2_host.a test_sonde_afsk test_deepcw test_rttynn test_sstv test_sstv_asan test_ais test_ais_san test_mesh test_mesh_asan
	rm -rf c2_obj wspr_m7/out horus_m7/out sstv_m7/out pocsag_m7/out ais_m7/out mesh_m7/out
.PHONY: all test clean wspr_m7 horus_m7 sstv_m7 soak m7bench rs41_san pocsag_san pocsag_m7 ais_m7 mesh_m7 deepcw_m7 rttynn_m7 hn_m7
