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

/* The tables (tools/eibi_pack.py has the layout): about 70 KB for 8,400 entries. Entries are
 * numbered 0 .. stn_count - 1, by frequency and start time. */
extern const int stn_count, stn_nfq;
extern const uint32_t stn_fq_hz[], stn_ent[], stn_prog[], stn_time[], stn_check;
extern const uint16_t stn_fq_first[], stn_name_off[], stn_short_off[], stn_lang_off[], stn_itu_off[], stn_target_off[];
extern const uint8_t stn_short_len[];
extern const char stn_text[], stn_text_lang[], stn_text_itu[], stn_text_target[];
extern const uint16_t stn_dates[][2];
extern const char stn_season[];
extern const int32_t stn_ends_day;

/* entry i: its frequency (Hz), its name, its label for the spectrum (*s, not NUL-terminated:
 * the length is returned, <= 14), language, ITU country and target area */
uint32_t stn_hz(int i);
static inline uint32_t stn_prog_of(int i) { return stn_prog[stn_ent[i] & 0x7ffu]; }
static inline const char *stn_name(int i) { return stn_text + stn_name_off[stn_prog_of(i) & 0x3ffu]; }
static inline int stn_label(int i, const char **s)
{
    const unsigned n = stn_prog_of(i) & 0x3ffu;
    *s = stn_text + stn_short_off[n];
    return stn_short_len[n];
}
static inline const char *stn_language(int i) { return stn_text_lang + stn_lang_off[stn_prog_of(i) >> 10 & 0xffu]; }
static inline const char *stn_country(int i) { return stn_text_itu + stn_itu_off[stn_prog_of(i) >> 18 & 0x7fu]; }
static inline const char *stn_to(int i) { return stn_text_target + stn_target_off[stn_prog_of(i) >> 25]; }

/* on the air at UTC utc_ms (scheduled: time of day, day of the week, dates) */
bool stn_on_air(int i, int64_t utc_ms);
/* the same for a time word (stn_time's layout) and a date range (0 none, else stn_dates[dr - 1]) */
bool stn_slot_on_air(uint32_t tm, unsigned dr, int64_t utc_ms);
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
