/* stations.h — who is scheduled on a frequency now: the EiBi shortwave schedule
 * (www.eibispace.de/dx), packed into ui/stations_gen.c by tools/eibi_pack.py.
 *
 * A schedule is a published plan, not what is on the air: stations change, close and move,
 * and the list is for one season (it says when that ends). So the radio shows a name as a
 * hint: over the spectrum at each scheduled frequency (MENU > Spectrum > Stations), and for
 * the frequency tuned in the info strip; with "Names + knob" each click of the tuning knob
 * goes to the next scheduled station up or down.
 * Portable C99, no allocation, no platform headers: host-tested in host/test_ui.c. */
#ifndef STATIONS_H
#define STATIONS_H
#include <stdbool.h>
#include <stdint.h>

typedef struct { uint32_t w0, w1, w2; } stn_entry_t;    /* the packing: tools/eibi_pack.py */
extern const stn_entry_t stn_entries[];
extern const int stn_count;
extern const char *const stn_names[], *const stn_short[], *const stn_lang[], *const stn_itu[], *const stn_target[];
extern const uint16_t stn_dates[][2];
extern const char stn_season[];
extern const int32_t stn_ends_day;

static inline uint32_t stn_hz(const stn_entry_t *e) { return (e->w0 & 0x7ffffu) * 100u; }
static inline const char *stn_name(const stn_entry_t *e) { return stn_names[e->w0 >> 19 & 0x3ffu]; }
static inline const char *stn_label(const stn_entry_t *e) { return stn_short[e->w0 >> 19 & 0x3ffu]; }   /* <= 14 chars */
static inline const char *stn_language(const stn_entry_t *e) { return stn_lang[e->w2 & 0x1ffu]; }
static inline const char *stn_country(const stn_entry_t *e) { return stn_itu[e->w2 >> 9 & 0x7fu]; }
static inline const char *stn_to(const stn_entry_t *e) { return stn_target[e->w2 >> 16 & 0x7fu]; }

/* on the air at UTC utc_ms (scheduled: time of day, day of the week, dates) */
bool stn_on_air(const stn_entry_t *e, int64_t utc_ms);
/* the first entry at or above hz (stn_count if none) */
int  stn_lower_bound(uint32_t hz);
/* entries on the air in [lo_hz, hi_hz], up to max into out[] (indexes); the count */
int  stn_find(uint32_t lo_hz, uint32_t hi_hz, int64_t utc_ms, int *out, int max);
/* the next frequency with a station on the air above (dir > 0) or below (dir < 0) hz, more
 * than 500 Hz away; 0 if none */
uint32_t stn_next(uint32_t hz, int dir, int64_t utc_ms);
/* the season is over (utc past its end) */
bool stn_old(int64_t utc_ms);
#endif
