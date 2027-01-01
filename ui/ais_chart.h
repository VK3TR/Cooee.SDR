/* ais_chart.h: the AIS ships heard, for the chart view (ui.c) and the decode lines (app/main.c).
 *
 * A table of up to AC_MAX senders (ships, base stations, aids to navigation), keyed by MMSI:
 * the last position and movement, the static data (name, call sign, destination, size) from
 * types 5, 19, 21 and 24, and when each was last heard. One heap block while AIS runs
 * (ac_open / ac_close); when full, the sender heard longest ago gives way.
 *
 * The chart's range scale is logarithmic: radius = log10(1 + km) / log10(1 + AC_EDGE_KM) of the
 * edge, so 10 km is at 0.52 and 1 km at 0.15 of the radius; a sender in port (under 1 km)
 * still stands apart from the centre. Farther than AC_EDGE_KM: on the edge. A long press on the
 * chart switches to a linear scale (radius = km / AC_EDGE_KM, a ring at AC_RING_LIN_KM) and back.
 *
 * Portable C11 (no HAL), host-tested in host/test_ui.c. GPLv3 (Cooee SDR).
 */
#ifndef AIS_CHART_H
#define AIS_CHART_H

#include "ais_rx.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AC_MAX       64                   /* senders kept (~7.7 KB of heap) */
#define AC_EDGE_KM   100.0f               /* the chart's edge */
#define AC_RING_KM   10.0f                /* its one inner ring */
#define AC_STALE_MS  (10u * 60u * 1000u)  /* dim after 10 min unheard (class A at anchor: every 3 min) */
#define AC_HIDE_MS   (30u * 60u * 1000u)  /* off the chart after 30 min */

enum { AC_UNKNOWN, AC_CLASS_A, AC_CLASS_B, AC_BASE, AC_ATON, AC_SAR };

typedef struct {
    uint32_t mmsi;
    uint32_t t_ms, t_pos_ms;              /* when last heard, and its last position (the caller's ms clock) */
    float    lat, lon;                    /* degrees, valid when have_pos */
    float    sog_kn, cog;                 /* -1 = not known */
    float    snr_db;                      /* of the last message */
    float    draught_m;                   /* 0 = not known */
    int16_t  heading;                     /* 0..359, -1 = not known */
    int8_t   nav_status;                  /* 0..15, -1 = not known */
    uint8_t  have_pos, kind, ship_type, type;   /* kind AC_*; type: the last message type */
    char     channel;                     /* 'A' / 'B' of the last message */
    uint16_t msgs;                        /* messages heard (stops at 65535) */
    uint16_t len_m;                       /* bow + stern, 0 = not known */
    uint8_t  beam_m;                      /* port + starboard */
    char     name[35], callsign[8], dest[21];
} ac_ship_t;

bool ac_open(void);                       /* the table from the heap (kept if open); false: no memory */
void ac_close(void);
bool ac_is_open(void);
/* a decoded message into the table: the sender's entry (NULL if the table is not open) */
const ac_ship_t *ac_update(const ais_msg_t *m, uint32_t now_ms);
const ac_ship_t *ac_find(uint32_t mmsi);
int  ac_count(void);
const ac_ship_t *ac_at(int i);            /* 0 .. ac_count() - 1 */
uint32_t ac_gen(void);                    /* changes with every update and on open / close */

/* the chart's land bitmap, n bytes (heap, only while the table is open; ac_close frees it):
 * *fresh when it was just allocated (its bits are not drawn yet) */
uint8_t *ac_land_bits(size_t n, bool *fresh);
float ac_range(float km);                 /* 0 (centre) .. 1 (edge) on the chart's scale */
void  ac_set_log(bool on);                /* the scale: log (the default) or linear, both to AC_EDGE_KM */
bool  ac_log(void);
#define AC_RING_LIN_KM 50.0f              /* the inner ring on the linear scale */
/* the sender's distance and bearing from home; false without a position */
bool ac_look(const ac_ship_t *s, double home_lat, double home_lon, float *km, float *bearing);

const char *ac_kind_name(int kind);       /* "Class A", "Base station", ... */
const char *ac_nav_name(int nav_status);  /* "Under way", "At anchor", ... ("" if not known) */
const char *ac_type_name(int ship_type);  /* "Cargo", "Tanker", ... ("" if not known) */

#endif
