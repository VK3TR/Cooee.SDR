/* ais_chart.c: the AIS senders heard (see ais_chart.h). GPLv3 (Cooee SDR). */
#include "ais_chart.h"
#include "geo.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ac_ship_t *s_ship;                 /* AC_MAX entries, heap */
static int s_n;
static uint32_t s_gen;

bool ac_open(void)
{
    if (!s_ship) { s_ship = calloc(AC_MAX, sizeof *s_ship); s_n = 0; s_gen++; }
    return s_ship != NULL;
}
/* the chart's land bitmap (ui.c draws it): owned here so that it goes with the table when AIS stops,
 * before the next decoder takes its memory (FT8 needs ~328 KB in one piece; a land block left low
 * in the heap by a chart drawn before the switch left it 4 KB short, radio 2027-01-01) */
static uint8_t *s_land;
static size_t s_land_n;
uint8_t *ac_land_bits(size_t n, bool *fresh)
{
    *fresh = false;
    if (!s_ship || !n) return NULL;                    /* only while the table is open */
    if (s_land && s_land_n == n) return s_land;
    free(s_land);
    s_land = malloc(n); s_land_n = s_land ? n : 0;
    *fresh = s_land != NULL;
    return s_land;
}
void ac_close(void) { free(s_ship); s_ship = NULL; s_n = 0; s_gen++; free(s_land); s_land = NULL; s_land_n = 0; }
bool ac_is_open(void) { return s_ship != NULL; }
int  ac_count(void) { return s_n; }
const ac_ship_t *ac_at(int i) { return s_ship && i >= 0 && i < s_n ? &s_ship[i] : NULL; }
uint32_t ac_gen(void) { return s_gen; }

const ac_ship_t *ac_find(uint32_t mmsi)
{
    for (int i = 0; i < s_n; ++i) if (s_ship[i].mmsi == mmsi) return &s_ship[i];
    return NULL;
}

/* the kind a message type shows (ITU-R M.1371: 1-3 and 27 class A, 18/19/24 class B) */
static int kind_of(int type)
{
    switch (type) {
    case 1: case 2: case 3: case 5: case 27: return AC_CLASS_A;
    case 18: case 19: case 24: return AC_CLASS_B;
    case 4: case 11: return AC_BASE;
    case 21: return AC_ATON;
    case 9: return AC_SAR;
    default: return AC_UNKNOWN;
    }
}

static void copy_text(char *d, size_t n, const char *s) { if (s[0]) snprintf(d, n, "%s", s); }

const ac_ship_t *ac_update(const ais_msg_t *m, uint32_t now_ms)
{
    if (!s_ship || !m->mmsi) return NULL;
    ac_ship_t *e = (ac_ship_t *)ac_find(m->mmsi);
    if (!e) {
        if (s_n < AC_MAX) e = &s_ship[s_n++];
        else {                                            /* full: the one heard longest ago goes */
            e = &s_ship[0];
            for (int i = 1; i < s_n; ++i) if ((int32_t)(s_ship[i].t_ms - e->t_ms) < 0) e = &s_ship[i];
        }
        memset(e, 0, sizeof *e);
        e->mmsi = m->mmsi; e->sog_kn = e->cog = -1.0f; e->heading = -1; e->nav_status = -1;
    }
    e->t_ms = now_ms; e->type = m->type; e->channel = m->channel; e->snr_db = m->snr_db;
    if (e->msgs < 65535u) e->msgs++;
    const int k = kind_of(m->type);
    if (k != AC_UNKNOWN && (m->have_pos || e->kind == AC_UNKNOWN)) e->kind = (uint8_t)k;   /* position reports decide */
    if (m->have_pos) {
        e->have_pos = 1; e->lat = (float)m->lat; e->lon = (float)m->lon; e->t_pos_ms = now_ms;
        e->sog_kn = m->sog_kn; e->cog = m->cog; e->heading = m->heading;
        if (m->nav_status >= 0) e->nav_status = m->nav_status;
    }
    copy_text(e->name, sizeof e->name, m->name);
    copy_text(e->callsign, sizeof e->callsign, m->callsign);
    copy_text(e->dest, sizeof e->dest, m->destination);
    if (m->ship_type) e->ship_type = m->ship_type;
    if (m->to_bow + m->to_stern) e->len_m = (uint16_t)(m->to_bow + m->to_stern);
    if (m->to_port + m->to_starboard) e->beam_m = (uint8_t)(m->to_port + m->to_starboard);
    if (m->draught_m > 0.0f) e->draught_m = m->draught_m;
    s_gen++;
    return e;
}

static bool s_lin;                          /* the linear scale (0: log, the default) */
void ac_set_log(bool on) { s_lin = !on; }
bool ac_log(void) { return !s_lin; }

float ac_range(float km)
{
    if (!(km > 0.0f)) return 0.0f;
    const float r = s_lin ? km / AC_EDGE_KM : log10f(1.0f + km) / log10f(1.0f + AC_EDGE_KM);
    return r > 1.0f ? 1.0f : r;
}

bool ac_look(const ac_ship_t *s, double home_lat, double home_lon, float *km, float *bearing)
{
    if (!s || !s->have_pos) return false;
    geo_look_t g = geo_look(home_lat, home_lon, 0.0, s->lat, s->lon, 0.0);
    *km = (float)g.dist_km; *bearing = (float)g.bearing_deg;
    return true;
}

const char *ac_kind_name(int kind)
{
    static const char *const N[] = { "AIS", "Class A", "Class B", "Base station", "Aid to nav.", "SAR aircraft" };
    return kind >= 0 && kind <= AC_SAR ? N[kind] : N[0];
}

const char *ac_nav_name(int nav)
{
    static const char *const N[16] = {
        "Under way", "At anchor", "Not under command", "Restricted", "Constrained", "Moored", "Aground",
        "Fishing", "Sailing", "", "", "", "", "", "AIS-SART", "" };
    return nav >= 0 && nav < 16 ? N[nav] : "";
}

const char *ac_type_name(int t)          /* ITU-R M.1371 table 53, by decade and the 30s / 50s */
{
    static const char *const T3[10] = { "Fishing", "Towing", "Towing", "Dredging", "Diving", "Military", "Sailing", "Pleasure", "", "" };
    static const char *const T5[10] = { "Pilot", "SAR", "Tug", "Port tender", "Anti-pollution", "Law enforcement", "", "", "Medical", "" };
    if (t >= 20 && t <= 29) return "Wing in ground";
    if (t >= 30 && t <= 39) return T3[t - 30];
    if (t >= 40 && t <= 49) return "High speed craft";
    if (t >= 50 && t <= 59) return T5[t - 50];
    if (t >= 60 && t <= 69) return "Passenger";
    if (t >= 70 && t <= 79) return "Cargo";
    if (t >= 80 && t <= 89) return "Tanker";
    if (t >= 90 && t <= 99) return "Other";
    return "";
}
