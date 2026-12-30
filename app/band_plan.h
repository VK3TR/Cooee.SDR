/* band_plan.h — where each decoder listens: amateur bands (Australia, WIA) and the
 * well-known activity frequencies per decoder, used when a decoder is picked.
 *
 * Rule (band_plan_preset):
 *   - single-channel services (APRS, AIS, MESH, HORUS, POCSAG 148.3375): their channel;
 *     SONDE: stay inside 400-406 MHz, else 401.5 MHz;
 *   - services with a list of their own frequencies (NAVTEX, WEFAX: USB; NCDXF beacons:
 *     CW; WWV: AM): the listed frequency nearest the current one (by ratio);
 *   - HF/VHF modes with a frequency table (FT8, FT4, WSPR, CW, RTTY, SSTV):
 *       1. the decoder's frequency in the band the radio is in;
 *       2. else its frequency in the nearest amateur band;
 *       3. else its 20 m frequency;
 *       4. else stay on the current frequency;
 * The mode is set in every case (the decoder's mode, or the entry's).
 * Portable (no platform headers): host-tested in host/test_band_plan.c. */
#ifndef BAND_PLAN_H
#define BAND_PLAN_H
#include <stdbool.h>
#include <stdint.h>
#include "settings.h"

typedef struct { const char *name; uint32_t lo_hz, hi_hz; } band_t;

/* Amateur band containing hz, or NULL. */
const band_t *band_of(uint32_t hz);
/* Nearest amateur band (by frequency ratio; the band itself when inside). */
const band_t *band_nearest(uint32_t hz);

/* Where to go when decoder `dec` (DEC_*) is picked while tuned to cur_hz.
 * *hz / *mode are always written (*hz = cur_hz when staying, *mode unchanged when the
 * decoder has no preferred mode). Returns true if the frequency changes. */
bool band_plan_preset(int dec, uint32_t cur_hz, uint32_t *hz, uint8_t *mode);

/* After a band change (a BAND memory recall) with decoder `dec` active: if new_hz is
 * in an amateur band where the decoder has a standard frequency, *hz / *mode = the
 * closest one and true; else false and *hz = new_hz, *mode unchanged. Services
 * outside the amateur bands (SONDE, AIS, MESH, POCSAG) never snap; NAVTEX, WEFAX and WWV
 * snap to a listed frequency within 5 kHz, NCDXF to its beacon frequency in the band. */
bool band_plan_snap(int dec, uint32_t new_hz, uint32_t *hz, uint8_t *mode);

/* NAVTEX / WEFAX / NCDXF / WWV: the dial frequencies of the decoder's list, in list order;
 * NULL and *n = 0 for the others. */
const uint32_t *band_plan_list(int dec, int *n);

/* The decoder frequency lists can be read, edited and written back from the browser page
 * (ui/mirror.c frames G/Q/Z) and live in the FRAM at BP_FRAM_ADDR. */
#ifndef BULK_RAM_SECTION
#define BULK_RAM_SECTION                     /* target: D2 SRAM (DTCM is nearly full) */
#endif
#define BP_CAP        12                     /* entries per frequency list */
#define BP_LCAP       10                     /* NAVTEX / WEFAX list entries */
#define BP_BLOB_MAX   576                    /* format 2 at the most: 2 + 15 x 3 + 6 x 12 x 5 + 7 x 5 + 2 x 10 x 4 = 522 */
#define BP_FRAM_ADDR  0x4400u                /* the settings record is at 0x4000, 1 KB */
#define BP_FRAM_SIZE  0x0400u
#define BP_SPUR_OFF   0x0280u                /* the area from here on holds the monitor's spur list (app/spurs.h) */
int  band_plan_export(uint8_t *out);         /* the blob, at most BP_BLOB_MAX bytes; returns its length */
bool band_plan_import(const uint8_t *blob, int len);   /* validate, then replace all lists; false: unchanged */
void band_plan_reset(void);                  /* the built-in defaults */
set_load_t band_plan_load(set_read_fn rd);   /* from the FRAM (defaults unless SET_LOADED) */
bool band_plan_save(set_write_fn wr);

#endif
