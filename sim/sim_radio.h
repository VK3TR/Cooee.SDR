/* sim_radio.h: the radio side of the desktop simulator (portable, no SDL).
 *
 * The firmware's UI edits a settings_t, and app/main.c turns the settings into what
 * the UI shows: the spectrum's centre and scale, the dial marker and the passband
 * (retune()), the panorama's scale settings (apply_settings(), spec_scale()), the
 * decoder preset. These functions do the same for the simulator (the receiver
 * itself is sim_rx.c). */
#ifndef SIM_RADIO_H
#define SIM_RADIO_H
#include <stdint.h>
#include <stdbool.h>
#include "settings.h"
#include "spectrum.h"
#include "ui.h"

/* the dial sits this far above the tuner LO (app/main.c IF_SHIFT_HZ; WFM and MESH: 0) */
#define SIM_IF_SHIFT_HZ 12000u

/* the receiver mode for the settings (app/main.c rx_mode_for) */
#include "rx_chain.h"
rx_mode_t sim_rx_mode(const settings_t *s);

/* DECODE > MONITOR holds its rows (set by sim_mon.c): no decoder then, the spectrum shows the RF */
void sim_radio_set_monitor(bool on);
bool sim_radio_monitor(void);

/* the decoder in use (none in the wide views or while the monitor is on, as dec_run()) and whether the
 * spectrum shows the audio (FT8, FT4, WSPR by default; the AUDIO / RF button swaps) */
int  sim_dec_run(const settings_t *s);
bool sim_audio_scope(const settings_t *s);

/* the tuner's LO for the settings: the dial minus the IF shift (as retune()) */
uint32_t sim_default_lo(const settings_t *s);

/* the spectrum geometry and status fields for the settings with the tuner at lo (as retune()) */
void sim_view(const settings_t *s, uint32_t lo, ui_status_t *st, spec_t *sp);

/* the panorama settings that apply_settings() copies into the spectrum: average,
 * scale, auto level, palette, waterfall gain and gamma */
void sim_spec_settings(const settings_t *s, spec_t *sp);

/* a decoder was picked: move to its frequency and mode in this band (decoder_preset()) */
void sim_decoder_preset(settings_t *s);

/* SNR as app/main.c snr_from_columns(): the strongest column in the passband over the
 * panorama's median; 0 with no dial on screen (the audio scope) */
float sim_snr_db(const spec_t *sp, const float *cols);

#endif
