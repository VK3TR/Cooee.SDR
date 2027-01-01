/* wspr_map.c — see wspr_map.h */
#include "wspr_map.h"
#include "world_map.h"
#include "gfx.h"
#include "geo.h"
#include "coast.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define DEG (M_PI / 180.0)

typedef struct {
    char    call[13], loc[7];
    float   lat, lon, snr;
    int64_t t_ms;
} spot_t;

/* D3 SRAM on the target: DTCM is full and the decoders' heap is the rest of AXI SRAM.
 * NOLOAD, so everything is set before use. The map is rendered in strips of STRIP rows
 * (every layer clipped to the strip), so it needs no whole-screen buffer. */
#define MAP_RAM __attribute__((section(".d3_ram")))
#define STRIP 16
MAP_RAM static uint8_t s_fb[STRIP + 1][WM_W];       /* + 1: the row below the strip, for the borders */
/* The store: up to WM_MAX_SPOTS packed records, a heap block while open (wm_open), 17 KB;
 * with less heap free half as many, down to WM_MIN_SPOTS (FT8 takes 320 of the 355 KB heap,
 * and USB audio 22 KB more: the decoder comes first, the store takes what is left). call: up to 12 characters, 6 bits each (0 end,
 * 1-10 digits, 11-36 letters, 37 '/', 38 other); loc: the locator's indexes in 25 bits
 * and the SNR + 64 in the top 7; t: UTC seconds. All bytes: no padding. */
typedef struct { uint8_t call[9], loc[4], t[4]; } rec_t;
static rec_t *s_rec;
MAP_RAM static spot_t s_vis[WM_MAP_SPOTS];      /* the newest spots, unpacked, newest first (wm_draw) */
static int s_nshow;
static int s_y0, s_rows;                        /* the strip being rendered: map rows */
static uint8_t *row(int y) { return y >= s_y0 && y < s_y0 + s_rows ? s_fb[y - s_y0] : NULL; }
static int  s_n, s_cap;                         /* spots kept, and room for (0: closed) */
static bool s_home_ok, s_zoom;
static float s_home_lat, s_home_lon;
static const wm_mark_t *s_marks;
static int s_nmarks;
static char s_home_loc[10], s_mycall[12];
static float s_zlon0, s_zlat_top;               /* zoomed view: its west edge and top (20 x 10 deg) */
static char s_field[5];                         /* the square at its centre ("QF22") */

static uint32_t PAL[WMC_N] = {                   /* Dark teal, the colours before the themes; wm_set_palette */
    [WMC_SEA] = 0x0d1724, [WMC_LAND] = 0x4a8a80,
    [WMC_PATH] = 0xffffff, [WMC_SPOT] = 0x35d6c0, [WMC_HOME] = 0xf2b33d, [WMC_TEXT] = 0xe8eef4,
    [WMC_EDGE] = 0x0a0e13, [WMC_STRIP] = 0x0a0e13, [WMC_DIM] = 0xe8eef4, [WMC_SEL] = 0xf2b33d,
    [WMC_RING] = 0x6b7a8a,                        /* azimuth: range rings, bearing lines, rim */
    /* world map: the countries (muted, so paths, spots and home stand out) and their borders */
    [WMC_C1] = 0x3f706a, [WMC_C2] = 0x5b7449, [WMC_C3] = 0x7b6b49, [WMC_C4] = 0x6b5772,
    [WMC_C5] = 0x4d6785, [WMC_C6] = 0x7b5b51, [WMC_C7] = 0x5f7b73, [WMC_BORDER] = 0x0a1018,
    [WMC_MARK] = 0x8f9aa6,                        /* fixed marks (beacons not heard): grey */
};
static bool is_land(uint8_t c) { return c == WMC_LAND || (c >= WMC_C1 && c <= WMC_C7); }
static bool s_az;                               /* azimuth view */
static char s_az_sel[13];                       /* its selected call, "" none */
uint32_t wm_color(int idx) { return idx >= 0 && idx < WMC_N ? PAL[idx] : 0; }
void wm_set_palette(const uint32_t *pal) { for (int i = 0; i < WMC_N; ++i) PAL[i] = pal[i]; }
bool wm_zoomed(void) { return s_zoom; }
const char *wm_field(void) { return s_zoom ? s_field : ""; }
int  wm_spots(void) { return s_n; }
void wm_clear(void) { s_n = 0; }
bool wm_open(void)
{
    for (int c = WM_MAX_SPOTS; !s_rec && c >= WM_MIN_SPOTS; c /= 2)
        if ((s_rec = malloc((size_t)c * sizeof *s_rec)) != NULL) { s_cap = c; s_n = 0; }
    return s_rec != NULL;
}
void wm_close(void) { free(s_rec); s_rec = NULL; s_n = 0; s_cap = 0; s_nshow = 0; }
int  wm_capacity(void) { return s_cap; }
bool wm_is_open(void) { return s_rec != NULL; }
int  wm_shown(void) { return s_nshow; }

/* ------------------------------------------------------------------ spots */
static bool valid_loc(const char *s)
{
    size_t n = strlen(s);
    if (n != 4 && n != 6) return false;
    for (int i = 0; i < 2; ++i) if (s[i] < 'A' || s[i] > 'R') return false;
    for (int i = 2; i < 4; ++i) if (s[i] < '0' || s[i] > '9') return false;
    for (size_t i = 4; i < n; ++i) if ((s[i] | 0x20) < 'a' || (s[i] | 0x20) > 'x') return false;
    return true;
}

#define MAX_TOK 6
static int split(const char *text, char tok[MAX_TOK][16])
{
    int nt = 0;
    for (const char *p = text; *p && nt < MAX_TOK;) {
        while (*p == ' ') ++p;
        if (!*p) break;
        int k = 0;
        while (*p && *p != ' ') { if (k < 15) tok[nt][k++] = *p; ++p; }
        tok[nt++][k] = 0;
    }
    return nt;
}

/* a call sign token: <hashed> brackets removed; "<...>" (unknown hash) and words
 * without both a letter and a digit (CQ, DX, QRZ, POTA) are not calls */
static bool call_of(const char *c, char out[12])
{
    size_t cl = strlen(c);
    if (c[0] == '<' && cl >= 2 && c[cl - 1] == '>') { c++; cl -= 2; }
    if (cl < 3 || cl >= 12 || !strncmp(c, "...", 3)) return false;
    bool letter = false, digit = false;
    for (size_t i = 0; i < cl; ++i) {
        if (c[i] >= '0' && c[i] <= '9') digit = true;
        else if (c[i] >= 'A' && c[i] <= 'Z') letter = true;
        else if (c[i] != '/') return false;
    }
    if (!letter || !digit) return false;
    memcpy(out, c, cl); out[cl] = 0;
    return true;
}

static bool add_spot(const char *call, const char *loc, float snr_db, int64_t t_ms);

bool wm_add_wspr(const char *text, float snr_db, int64_t t_ms)
{
    char tok[MAX_TOK][16], call[12];
    int nt = split(text, tok);
    if (nt < 2 || !call_of(tok[0], call)) return false;
    return add_spot(call, nt == 3 && valid_loc(tok[1]) ? tok[1] : NULL, snr_db, t_ms);
}

/* FT8/FT4: "CQ K1ABC FN42", "CQ DX K1ABC FN42", "K1ABC W9XYZ EN52", "K1ABC W9XYZ R EN52":
 * the locator is the last word (RR73 is a sign-off, not a square) and the call before
 * it sent it. Without a locator ("K1ABC W9XYZ -11") the second call is the sender: a
 * call already on the map is kept fresh. */
bool wm_add_ft8(const char *text, float snr_db, int64_t t_ms)
{
    char tok[MAX_TOK][16], call[12];
    int nt = split(text, tok);
    if (nt < 2) return false;
    const char *last = tok[nt - 1];
    if (nt >= 3 && strlen(last) == 4 && valid_loc(last) && strcmp(last, "RR73")) {
        int k = nt - 2;
        if (k > 0 && !strcmp(tok[k], "R")) --k;
        return call_of(tok[k], call) && add_spot(call, last, snr_db, t_ms);
    }
    return call_of(tok[1], call) && add_spot(call, NULL, snr_db, t_ms);
}

/* ---- packed records */
static void pack_call(const char *c, uint8_t out[9])
{
    memset(out, 0, 9);
    for (int i = 0; i < 12 && c[i]; ++i) {
        int ch = (unsigned char)c[i], v = ch >= '0' && ch <= '9' ? 1 + ch - '0' : ch >= 'A' && ch <= 'Z' ? 11 + ch - 'A' : ch == '/' ? 37 : 38;
        int bit = i * 6;
        out[bit >> 3] |= (uint8_t)(v << (bit & 7));
        if ((bit & 7) > 2) out[(bit >> 3) + 1] |= (uint8_t)(v >> (8 - (bit & 7)));
    }
}
static void unpack_call(const uint8_t in[9], char *c)   /* 13 bytes */
{
    int i = 0;
    for (; i < 12; ++i) {
        int bit = i * 6, v = in[bit >> 3] >> (bit & 7);
        if ((bit & 7) > 2) v |= in[(bit >> 3) + 1] << (8 - (bit & 7));
        v &= 63;
        if (!v) break;
        c[i] = (char)(v <= 10 ? '0' + v - 1 : v <= 36 ? 'A' + v - 11 : v == 37 ? '/' : '?');
    }
    c[i] = 0;
}
static uint32_t pack_loc(const char *l)                  /* a valid 4- or 6-character locator */
{
    uint32_t f = (uint32_t)((l[0] & ~0x20) - 'A') * 18u + (uint32_t)((l[1] & ~0x20) - 'A');
    uint32_t q = (uint32_t)(l[2] - '0') * 10u + (uint32_t)(l[3] - '0');
    uint32_t s = l[4] && l[5] ? (uint32_t)((l[4] | 0x20) - 'a') * 24u + (uint32_t)((l[5] | 0x20) - 'a') : 576u;
    return (f * 100u + q) * 577u + s;
}
static void unpack_loc(uint32_t v, char *l)              /* 7 bytes */
{
    uint32_t s = v % 577u, q = v / 577u % 100u, f = v / 577u / 100u;
    l[0] = (char)('A' + f / 18u); l[1] = (char)('A' + f % 18u); l[2] = (char)('0' + q / 10u); l[3] = (char)('0' + q % 10u);
    if (s < 576u) { l[4] = (char)('a' + s / 24u); l[5] = (char)('a' + s % 24u); l[6] = 0; } else l[4] = 0;
}
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint32_t rec_t_s(int i) { return rd32(s_rec[i].t); }
static void unpack(const rec_t *r, spot_t *s)
{
    uint32_t lv = rd32(r->loc);
    unpack_call(r->call, s->call);
    unpack_loc(lv & 0x1FFFFFFu, s->loc);
    double la = 0, lo = 0;
    geo_locator_to_latlon(s->loc, &la, &lo);
    s->lat = (float)la; s->lon = (float)lo;
    s->snr = (float)((int)(lv >> 25) - 64);
    s->t_ms = (int64_t)rd32(r->t) * 1000;
}

static bool add_spot(const char *call, const char *loc, float snr_db, int64_t t_ms)
{
    if (!s_rec) return false;                           /* not open: no store */
    if (loc && !valid_loc(loc)) loc = NULL;
    uint8_t pc[9]; pack_call(call, pc);
    int i = 0;
    bool added = false;
    while (i < s_n && memcmp(s_rec[i].call, pc, 9)) ++i;
    if (i == s_n) {
        if (!loc) return false;                         /* a call not yet placed, no locator */
        if (s_n < s_cap) i = s_n++;
        else { i = 0; for (int k = 1; k < s_n; ++k) if (rec_t_s(k) < rec_t_s(i)) i = k; }   /* the oldest goes */
        memset(&s_rec[i], 0, sizeof s_rec[i]);
        memcpy(s_rec[i].call, pc, 9);
        added = true;
    }
    rec_t *r = &s_rec[i];
    uint32_t lv = rd32(r->loc) & 0x1FFFFFFu;
    bool moved = false;
    if (loc && (added || pack_loc(loc) != lv)) { lv = pack_loc(loc); moved = true; }
    int sn = (int)lroundf(snr_db) + 64;
    sn = sn < 0 ? 0 : sn > 127 ? 127 : sn;
    wr32(r->loc, lv | (uint32_t)sn << 25);
    wr32(r->t, (uint32_t)(t_ms / 1000));
    return added || moved;
}

bool wm_expire(int64_t now_ms)
{
    int k = 0;
    for (int i = 0; i < s_n; ++i) if (now_ms - (int64_t)rec_t_s(i) * 1000 <= WM_KEEP_MS) s_rec[k++] = s_rec[i];
    bool changed = k != s_n;
    s_n = k;
    return changed;
}

bool wm_set_home(const char *locator, const char *mycall)
{
    if (!mycall) mycall = "";
    bool call_changed = strncmp(mycall, s_mycall, sizeof s_mycall - 1) != 0;
    snprintf(s_mycall, sizeof s_mycall, "%s", mycall);
    if (!locator) locator = "";
    if (!strcmp(locator, s_home_loc)) return call_changed;
    snprintf(s_home_loc, sizeof s_home_loc, "%s", locator);
    double la, lo;
    s_home_ok = locator[0] && geo_locator_to_latlon(locator, &la, &lo);
    if (s_home_ok) { s_home_lat = (float)la; s_home_lon = (float)lo; }
    return true;
}

/* ------------------------------------------------------------------ projection */
typedef struct { int w, h; float lon0, lon_span, lat_top, lat_span; bool world; } view_t;
#define ZOOM_LON 20.0f                          /* the zoomed view: one field's size */
#define ZOOM_LAT 10.0f

static float s_lon0;                            /* the world view's west edge: its middle is 180 degrees east of it */
void wm_set_centre(int i)
{
    static const float MID[4] = { 180.0f, 15.0f, -80.0f, 150.0f };     /* Pacific, Europe, Americas, Oceania */
    s_lon0 = MID[i < 0 || i > 3 ? 0 : i] - 180.0f;
}

static view_t view(int w, int h)
{
    view_t v = { w, h - WM_STRIP_H, s_lon0, 360, WM_LAT_TOP, WM_LAT_TOP - WM_LAT_BOT, !s_zoom };
    if (s_zoom) { v.lon0 = s_zlon0; v.lon_span = ZOOM_LON; v.lat_top = s_zlat_top; v.lat_span = ZOOM_LAT; }
    return v;
}

static void proj(const view_t *v, float lat, float lon, float *x, float *y)
{
    float dl = lon - v->lon0;
    if (v->world) { dl = fmodf(dl, 360.0f); if (dl < 0) dl += 360.0f; }
    else { while (dl < -180.0f) dl += 360.0f; while (dl >= 180.0f) dl -= 360.0f; }
    *x = dl * (float)v->w / v->lon_span;
    *y = (v->lat_top - lat) * (float)v->h / v->lat_span;
}

bool wm_project(double lat, double lon, int w, int h, int *x, int *y)
{
    view_t v = view(w, h);
    float fx, fy;
    proj(&v, (float)lat, (float)lon, &fx, &fy);
    *x = (int)floorf(fx); *y = (int)floorf(fy);
    return *x >= 0 && *x < v.w && *y >= 0 && *y < v.h;
}

/* ------------------------------------------------------------------ drawing */
static void px(const view_t *v, int x, int y, uint8_t c)
{
    if (x < 0 || x >= v->w || y < 0 || y >= v->h) return;
    uint8_t *r = row(y);
    if (r) r[x] = c;
}

/* the strip's rows and the one below it (borders look one row down) */
static uint8_t *lrow(int y) { return y >= s_y0 && y <= s_y0 + s_rows ? s_fb[y - s_y0] : NULL; }

static void fill_x(const view_t *v, int y, float xa, float xb, uint8_t c)
{
    int x0 = (int)ceilf(xa - 0.5f), x1 = (int)ceilf(xb - 0.5f);
    if (x0 < 0) x0 = 0;
    if (x1 > v->w) x1 = v->w;
    uint8_t *r = lrow(y);
    for (int x = x0; r && x < x1; ++x) r[x] = c;
}

/* a land span in native longitude (-180..180), also one turn east and west (the zoomed
 * view can lie across 180 deg) */
static void fill_span(const view_t *v, int y, float a, float b, uint8_t c)
{
    const float k = (float)v->w / v->lon_span;
    for (int t = -1; t <= 1; ++t) fill_x(v, y, (a - v->lon0 + 360.0f * t) * k, (b - v->lon0 + 360.0f * t) * k, c);   /* also one turn either way */
}

/* the countries, each in its colour, for the strip's rows and the one below; then a
 * border pixel wherever the colour changes to the right or below (coasts too) */
static void draw_land(const view_t *v)
{
    MAP_RAM static float xs[256];
    for (int y = s_y0; y <= s_y0 + s_rows && y < v->h; ++y) {
        if (y > s_y0 + s_rows - 1) memset(lrow(y), WMC_SEA, (size_t)v->w);   /* the extra row */
        const float lat = v->lat_top - ((float)y + 0.5f) * v->lat_span / (float)v->h;
        const float L = lat * 100.0f;
        for (int r = 0; r < wm_nrings;) {
            int nc = 0, pid = wm_rings[r].poly;
            for (; r < wm_nrings && wm_rings[r].poly == pid; ++r) {
                if (L < wm_rings[r].lat_min || L > wm_rings[r].lat_max) continue;
                const int16_t (*p)[2] = &wm_pts[wm_rings[r].start];
                const int n = wm_rings[r].n;
                for (int i = 0, j = n - 1; i < n; j = i++) {
                    float la = p[i][1], lb = p[j][1];
                    if ((la > L) == (lb > L)) continue;
                    if (nc < (int)(sizeof xs / sizeof xs[0]))
                        xs[nc++] = (p[i][0] + (L - la) * (float)(p[j][0] - p[i][0]) / (lb - la)) / 100.0f;
                }
            }
            for (int i = 1; i < nc; ++i) {                  /* insertion sort, nc is small */
                float t = xs[i]; int j = i - 1;
                while (j >= 0 && xs[j] > t) { xs[j + 1] = xs[j]; --j; }
                xs[j + 1] = t;
            }
            const uint8_t c = (uint8_t)(WMC_C1 + wm_poly_col[pid] - 1);
            for (int i = 0; i + 1 < nc; i += 2) fill_span(v, y, xs[i], xs[i + 1], c);
        }
    }
    for (int y = s_y0; y < s_y0 + s_rows && y < v->h; ++y) {
        uint8_t *r = lrow(y), *b = y + 1 < v->h ? lrow(y + 1) : NULL;
        for (int x = 0; x < v->w; ++x) {
            const uint8_t c = r[x], e = x + 1 < v->w ? r[x + 1] : c, s = b ? b[x] : c;
            if ((c != e || c != s) && (is_land(c) || is_land(e) || is_land(s))) r[x] = WMC_BORDER;
        }
    }
}

/* font_tiny into the buffer: ink above alpha 6; the rows with ink are found once */
static int s_ink0 = -1, s_ink1, s_ink_set = -1;
static const gfx_glyph_t *glyph(const gfx_font_t *f, char c)
{
    const char *p = strchr(f->chars, c);
    if (!p || !c) p = f->chars;
    return &f->glyphs[p - f->chars];
}
static int ink(const gfx_font_t *f, const gfx_glyph_t *g, int row, int col)
{
    return gfx_glyph_alpha(f, g, col, row) >= 6;
}
static void find_ink(void)
{
    const gfx_font_t *f = gfx_font(&font_tiny);
    s_ink0 = f->h; s_ink1 = 0; s_ink_set = gfx_font_get();
    for (const char *c = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/"; *c; ++c) {
        const gfx_glyph_t *g = glyph(f, *c);
        for (int r = 0; r < f->h; ++r) for (int k = 0; k < f->w; ++k)
            if (ink(f, g, r, k)) { if (r < s_ink0) s_ink0 = r; if (r > s_ink1) s_ink1 = r; }
    }
}
#define TEXT_H (s_ink1 - s_ink0 + 1)

/* text with its ink's top-left at (x, y); edge: a 1 px dark outline first */
static int text(const view_t *v, int x, int y, const char *s, uint8_t c, bool edge)
{
    const gfx_font_t *f = gfx_font(&font_tiny);
    if (s_ink0 < 0 || s_ink_set != gfx_font_get()) find_ink();
    for (int pass = edge ? 0 : 1; pass < 2; ++pass) {
        int cx = x;
        for (const char *q = s; *q; ++q, cx += f->w) {
            const gfx_glyph_t *g = glyph(f, *q);
            for (int r = s_ink0; r <= s_ink1; ++r) for (int k = 0; k < f->w; ++k) {
                if (!ink(f, g, r, k)) continue;
                int X = cx + k, Y = y + r - s_ink0;
                if (pass == 1) { px(v, X, Y, c); continue; }
                for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) px(v, X + dx, Y + dy, WMC_EDGE);
            }
        }
    }
    return (int)strlen(s) * f->w;
}

static void line(const view_t *v, int x0, int y0, int x1, int y1, uint8_t c)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int guard = 0; guard < 4 * (WM_W + WM_MAX_H); ++guard) {
        px(v, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

/* great circle from home to (lat, lon), 128 pieces; a piece across the map's edge
 * (the 0 deg meridian at world scale) is not drawn */
static void path(const view_t *v, float lat, float lon)
{
    float a[3] = { cosf(s_home_lat * (float)DEG) * cosf(s_home_lon * (float)DEG),
                   cosf(s_home_lat * (float)DEG) * sinf(s_home_lon * (float)DEG), sinf(s_home_lat * (float)DEG) };
    float b[3] = { cosf(lat * (float)DEG) * cosf(lon * (float)DEG), cosf(lat * (float)DEG) * sinf(lon * (float)DEG), sinf(lat * (float)DEG) };
    float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    if (dot > 1) dot = 1; else if (dot < -1) dot = -1;
    float d = acosf(dot), sd = sinf(d);
    if (sd < 1e-3f) return;                              /* same square, or antipodal */
    float px0 = 0, py0 = 0;
    const int N = 128;
    for (int i = 0; i <= N; ++i) {
        float f = (float)i / N, ka = sinf((1 - f) * d) / sd, kb = sinf(f * d) / sd;
        float p0 = ka * a[0] + kb * b[0], p1 = ka * a[1] + kb * b[1], p2 = ka * a[2] + kb * b[2];
        float la = asinf(p2 > 1 ? 1 : p2 < -1 ? -1 : p2) / (float)DEG, lo = atan2f(p1, p0) / (float)DEG, x, y;
        proj(v, la, lo, &x, &y);
        const float top = (float)s_y0 - 1, bot = (float)(s_y0 + s_rows);   /* this strip */
        if (i && fabsf(x - px0) < v->w / 2 && !((x < 0 && px0 < 0) || (x >= v->w && px0 >= v->w) || (y < top && py0 < top) || (y > bot && py0 > bot)))
            line(v, (int)floorf(px0), (int)floorf(py0), (int)floorf(x), (int)floorf(y), WMC_PATH);
        px0 = x; py0 = y;
    }
}

static void marker(const view_t *v, float x, float y, int r, uint8_t c)
{
    int cx = (int)floorf(x), cy = (int)floorf(y);
    for (int dy = -r - 1; dy <= r + 1; ++dy) for (int dx = -r - 1; dx <= r + 1; ++dx)
        px(v, cx + dx, cy + dy, (dx < -r || dx > r || dy < -r || dy > r) ? WMC_EDGE : c);
}

/* zoomed: call signs beside their dots, moved down past labels already placed */
typedef struct { int x0, y0, x1, y1; } box_t;
static void label(const view_t *v, float x, float y, const char *s, uint8_t c, box_t *used, int *nu)
{
    int w = (int)strlen(s) * font_tiny.w, h = TEXT_H;
    int lx = (int)x + 5, ly = (int)y - h / 2;
    if (lx + w > v->w) lx = (int)x - 5 - w;
    for (int tries = 0; tries < 6; ++tries) {
        bool hit = false;
        for (int k = 0; k < *nu; ++k)
            if (lx < used[k].x1 && lx + w > used[k].x0 && ly < used[k].y1 && ly + h + 2 > used[k].y0) { ly = used[k].y1 + 1; hit = true; }
        if (!hit) break;
    }
    text(v, lx, ly, s, c, true);
    if (*nu < WM_MAP_SPOTS + 1) used[(*nu)++] = (box_t){ lx, ly, lx + w, ly + h + 1 };
}

static void draw_strip(int w, int h)
{
    view_t sv = { w, h, 0, 360, 0, 1, true };
    for (int y = h - WM_STRIP_H; y < h; ++y) { uint8_t *r = row(y); if (r) memset(r, WMC_STRIP, (size_t)w); }
    char b[80];
    if (s_zoom) {
        const view_t v = view(w, h);
        int n = 0;
        for (int k = 0; k < s_nshow; ++k) {
            float x, y; proj(&v, s_vis[k].lat, s_vis[k].lon, &x, &y);
            n += x >= 0 && x < v.w && y >= 0 && y < v.h;
        }
        snprintf(b, sizeof b, "%s: %d spot%s  drag: move  tap: world  hold: spectrum", s_field, n, n == 1 ? "" : "s");
    } else if (s_n > s_nshow)
        snprintf(b, sizeof b, "Spots, last hour: %d, newest %d shown   tap: zoom", s_n, s_nshow);
    else
        snprintf(b, sizeof b, "Spots, last hour: %d%s   tap: zoom   hold: spectrum", s_n, s_home_ok ? "" : " (set Grid for paths)");
    text(&sv, 4, h - WM_STRIP_H + (WM_STRIP_H - TEXT_H) / 2, b, WMC_DIM, false);
}

/* one strip (rows s_y0 .. s_y0 + s_rows - 1 of the w x h map) into s_fb */
static void render(int w, int h)
{
    if (s_ink0 < 0) find_ink();
    view_t v = view(w, h);
    for (int y = s_y0; y < s_y0 + s_rows && y < v.h; ++y) memset(row(y), WMC_SEA, (size_t)w);
    draw_land(&v);
    if (s_home_ok) for (int k = 0; k < s_nshow; ++k) path(&v, s_vis[k].lat, s_vis[k].lon);
    const int r = v.world ? 1 : 2;
    MAP_RAM static box_t used[WM_MAP_SPOTS + 1];
    int nu = 0;
    float x, y;
    if (s_home_ok) {
        proj(&v, s_home_lat, s_home_lon, &x, &y);
        marker(&v, x, y, r + 1, WMC_HOME);
        if (!v.world) label(&v, x, y, s_mycall[0] ? s_mycall : "home", WMC_TEXT, used, &nu);
    }
    for (int k = 0; k < s_nmarks; ++k) {                       /* fixed marks under the spots */
        proj(&v, s_marks[k].lat, s_marks[k].lon, &x, &y);
        marker(&v, x, y, r, WMC_MARK);
    }
    for (int k = 0; k < s_nshow; ++k) {
        const spot_t *s = &s_vis[k];
        proj(&v, s->lat, s->lon, &x, &y);
        marker(&v, x, y, r, WMC_SPOT);
    }
    if (!v.world) {
        for (int k = 0; k < s_nshow; ++k) {                    /* newest first: their labels win */
            const spot_t *s = &s_vis[k];
            proj(&v, s->lat, s->lon, &x, &y);
            if (x >= 0 && x < v.w && y >= 0 && y < v.h) label(&v, x, y, s->call, WMC_TEXT, used, &nu);
        }
        for (int k = 0; k < s_nmarks; ++k) {                   /* then the marks not heard */
            bool spot = false;
            for (int j = 0; j < s_nshow && !spot; ++j) spot = !strcmp(s_vis[j].call, s_marks[k].call);
            proj(&v, s_marks[k].lat, s_marks[k].lon, &x, &y);
            if (!spot && x >= 0 && x < v.w && y >= 0 && y < v.h) label(&v, x, y, s_marks[k].call, WMC_MARK, used, &nu);
        }
    }
    draw_strip(w, h);
}

void wm_world(void) { s_zoom = false; }

bool wm_set_marks(const wm_mark_t *m, int n)
{
    if (!m) n = 0;
    if (m == s_marks && n == s_nmarks) return false;
    s_marks = m; s_nmarks = n;
    return true;
}

/* ------------------------------------------------------------------ azimuth view */
#define AZ_RING_KM 5000.0f
#define EARTH_KM   6371.0f
MAP_RAM static uint8_t s_land[180][45];         /* 1 deg land bits: row 0 = 89..90 N, bit = lon -180 + col */
static bool s_land_ok;

static void build_land(void)
{
    MAP_RAM static float xs[256];
    memset(s_land, 0, sizeof s_land);
    for (int row = 0; row < 180; ++row) {
        const float L = (89.5f - row) * 100.0f;
        for (int r = 0; r < wm_nrings;) {
            int nc = 0, pid = wm_rings[r].poly;
            for (; r < wm_nrings && wm_rings[r].poly == pid; ++r) {
                const int16_t (*p)[2] = &wm_pts[wm_rings[r].start];
                const int n = wm_rings[r].n;
                for (int i = 0, j = n - 1; i < n; j = i++) {
                    float la = p[i][1], lb = p[j][1];
                    if ((la > L) == (lb > L)) continue;
                    if (nc < (int)(sizeof xs / sizeof xs[0]))
                        xs[nc++] = (p[i][0] + (L - la) * (float)(p[j][0] - p[i][0]) / (lb - la)) / 100.0f;
                }
            }
            for (int i = 1; i < nc; ++i) { float t = xs[i]; int j = i - 1; while (j >= 0 && xs[j] > t) { xs[j + 1] = xs[j]; --j; } xs[j + 1] = t; }
            for (int i = 0; i + 1 < nc; i += 2)
                for (int c = (int)ceilf(xs[i] + 179.5f); c < 360 && c - 179.5f < xs[i + 1]; ++c)   /* cell centres inside */
                    if (c >= 0) s_land[row][c >> 3] |= (uint8_t)(1u << (c & 7));
        }
    }
    s_land_ok = true;
}
static bool land_at(float lat, float lon)
{
    int row = (int)(90.0f - lat), col = (int)floorf(lon + 180.0f);
    row = row < 0 ? 0 : row > 179 ? 179 : row;
    col = ((col % 360) + 360) % 360;
    return (s_land[row][col >> 3] >> (col & 7)) & 1;
}

typedef struct { int w, h; float cx, cy, R; } az_t;

/* The log scale (a long press switches): radius R log10(1 + km / AZL_SCALE_KM) / log10(1 + 20 015 /
 * AZL_SCALE_KM): 100 km at 0.13 R, 1000 km at 0.45, 5000 km at 0.74, 10 000 km at 0.87. Bearings
 * are as on the linear map, so a path is still a straight line from home. Its land comes from the
 * coastline file when there is one (ui/coast.c, in slices: wm_work), else from the 1 degree grid. */
#define AZL_SCALE_KM 100.0f
#define AZ_EDGE_KM   ((float)M_PI * EARTH_KM)       /* the antipode, on the rim */
#define AZ_JOB_PTS   20000u                           /* coastline points a slice: the world in ~17 */
static bool s_az_log;
static const uint8_t *s_coast_f;                      /* a checked coastline file, or NULL */
typedef struct { float lat, lon; int w, h; bool log; const uint8_t *coast; bool ok; } disc_key_t;
static coast_job_t s_job;
static bool s_job_on;
static disc_key_t s_job_for;
static float az_rad(const az_t *a, float c)           /* angular distance (rad) -> pixels from the centre */
{
    if (!s_az_log) return a->R * c / (float)M_PI;
    return a->R * log10f(1.0f + c * EARTH_KM / AZL_SCALE_KM) / log10f(1.0f + AZ_EDGE_KM / AZL_SCALE_KM);
}
static float az_ang(const az_t *a, float r)           /* pixels from the centre -> angular distance */
{
    const float t = r / a->R;
    if (!s_az_log) return t * (float)M_PI;
    return AZL_SCALE_KM * (powf(10.0f, t * log10f(1.0f + AZ_EDGE_KM / AZL_SCALE_KM)) - 1.0f) / EARTH_KM;
}
static float az_km_px(const az_t *a, float km) { return az_rad(a, km / EARTH_KM); }

/* The disc's land, one bit a pixel of its bounding square, for the home and size it
 * was made for: the per-pixel inverse projection (~180 ms on the radio) runs once, a
 * redraw only reads bits. D2 SRAM (D3 is full). */
#define AZ_DMAX WM_AZ_MAX
__attribute__((section(".d2_ram"))) static uint8_t s_disc[AZ_DMAX * ((AZ_DMAX + 7) / 8)];
static disc_key_t s_disc_for;
static disc_key_t disc_key(int w, int h)
{
    disc_key_t k = { s_home_lat, s_home_lon, w, h, s_az_log, s_az_log ? s_coast_f : NULL, true };
    return k;
}
static bool disc_same(const disc_key_t *a, const disc_key_t *b)
{
    return a->ok && b->ok && a->lat == b->lat && a->lon == b->lon && a->w == b->w && a->h == b->h && a->log == b->log && a->coast == b->coast;
}
static az_t az_view(int w, int h)
{
    az_t a = { w, h, 0, 0, 0 };                          /* no strip: the panel beside it says */
    a.cx = w * 0.5f; a.cy = a.h * 0.5f;
    a.R = (a.h < w ? a.h : w) * 0.5f - 2.0f;
    return a;
}
/* (lat, lon) -> screen; false if it is the antipode (no direction) */
static bool az_proj(const az_t *a, float lat, float lon, float *x, float *y)
{
    const float p0 = s_home_lat * (float)DEG, p = lat * (float)DEG, dl = (lon - s_home_lon) * (float)DEG;
    float cc = sinf(p0) * sinf(p) + cosf(p0) * cosf(p) * cosf(dl);
    cc = cc > 1 ? 1 : cc < -1 ? -1 : cc;
    const float c = acosf(cc);
    const float th = atan2f(sinf(dl) * cosf(p), cosf(p0) * sinf(p) - sinf(p0) * cosf(p) * cosf(dl));
    const float r = az_rad(a, c);
    *x = a->cx + r * sinf(th); *y = a->cy - r * cosf(th);
    return c < (float)M_PI - 1e-4f;
}
bool wm_az_project(double lat, double lon, int w, int h, int *x, int *y)
{
    az_t a = az_view(w, h);
    float fx, fy;
    if (!s_home_ok || !az_proj(&a, (float)lat, (float)lon, &fx, &fy)) return false;
    *x = (int)floorf(fx); *y = (int)floorf(fy);
    return true;
}
void wm_set_azimuth(bool on) { s_az = on; if (!on) s_az_sel[0] = 0; }
void wm_set_az_log(bool on) { s_az_log = on; }
bool wm_az_log(void) { return s_az_log; }
bool wm_set_coast(const uint8_t *f) { const bool ch = f != s_coast_f; s_coast_f = f; return ch; }
bool wm_az_busy(void) { return s_job_on; }
bool wm_work(void)
{
    if (!s_job_on || !coast_step(&s_job, AZ_JOB_PTS)) return false;
    s_job_on = false;
    s_disc_for = s_job_for;
    return true;
}
bool wm_azimuth(void) { return s_az; }
const char *wm_selected(void) { return s_az ? s_az_sel : ""; }
bool wm_home_ok(void) { return s_home_ok; }
static const spot_t *az_selected(void);
bool wm_sel_info(wm_sel_t *o)
{
    const spot_t *s = s_az && s_home_ok ? az_selected() : NULL;
    if (!s) return false;
    geo_look_t g = geo_look(s_home_lat, s_home_lon, 0, s->lat, s->lon, 0);
    snprintf(o->call, sizeof o->call, "%s", s->call); snprintf(o->loc, sizeof o->loc, "%s", s->loc);
    o->snr = s->snr; o->km = (float)g.dist_km; o->bearing = (float)g.bearing_deg; o->t_ms = s->t_ms;
    return true;
}
static const spot_t *az_selected(void)
{
    if (!s_az_sel[0]) return NULL;
    for (int k = 0; k < s_nshow; ++k) if (!strcmp(s_vis[k].call, s_az_sel)) return &s_vis[k];
    return NULL;
}

static void build_disc(const az_t *a, int w, int h)
{
    if (!s_land_ok) build_land();
    const int x0 = (int)floorf(a->cx - a->R), y0 = (int)floorf(a->cy - a->R), stride = (AZ_DMAX + 7) / 8;
    const float sp0 = sinf(s_home_lat * (float)DEG), cp0 = cosf(s_home_lat * (float)DEG);
    memset(s_disc, 0, sizeof s_disc);
    for (int j = 0; j < AZ_DMAX && y0 + j < a->h; ++j) {
        const float dy = (float)(y0 + j) + 0.5f - a->cy;
        for (int i = 0; i < AZ_DMAX && x0 + i < w; ++i) {
            const float dx = (float)(x0 + i) + 0.5f - a->cx, r = sqrtf(dx * dx + dy * dy);
            if (r > a->R) continue;
            bool land;
            if (r > 0.01f) {
                const float cang = az_ang(a, r), sc = sinf(cang), cc = cosf(cang);
                const float st = dx / r, ct = -dy / r;                        /* bearing: north up */
                float z = sp0 * cc + cp0 * sc * ct;
                z = z > 1 ? 1 : z < -1 ? -1 : z;
                land = land_at(asinf(z) / (float)DEG, s_home_lon + atan2f(st * sc * cp0, cc - sp0 * z) / (float)DEG);
            } else land = land_at(s_home_lat, s_home_lon);
            if (land) s_disc[j * stride + (i >> 3)] |= (uint8_t)(1u << (i & 7));
        }
    }
    s_disc_for = disc_key(w, h);
}
/* the log map's land from the coastline file, in slices (wm_work); the map has no land until it ends */
static void start_job(const az_t *a, int w, int h)
{
    const int x0 = (int)floorf(a->cx - a->R), y0 = (int)floorf(a->cy - a->R);
    (void)y0;
    const coast_view_t v = { s_home_lat, s_home_lon, AZ_DMAX, (AZ_DMAX + 7) / 8, a->cx - (float)x0, a->R, AZ_EDGE_KM, AZL_SCALE_KM, s_disc };
    s_disc_for.ok = false;                                           /* the bits are being made again */
    s_job_for = disc_key(w, h);
    s_job_on = coast_begin(&s_job, s_coast_f, &v);
}

static void render_az(int w, int h)
{
    if (s_ink0 < 0) find_ink();
    const az_t a = az_view(w, h);
    view_t v = { w, a.h, 0, 360, 0, 1, true };            /* bounds for px() / text() */
    for (int y = s_y0; y < s_y0 + s_rows && y < a.h; ++y) memset(row(y), WMC_STRIP, (size_t)w);
    if (!s_home_ok) {
        if (a.h / 2 >= s_y0 && a.h / 2 < s_y0 + s_rows + TEXT_H) {
            text(&v, 8, a.h / 2 - TEXT_H - 2, "Set My locator", WMC_DIM, false);
            text(&v, 8, a.h / 2 + 2, "(MENU > Decoders)", WMC_DIM, false);
        }
        return;
    }
    const disc_key_t want = disc_key(w, h);
    if (!disc_same(&s_disc_for, &want)) {
        if (want.coast) { if (!s_job_on || !disc_same(&s_job_for, &want)) start_job(&a, w, h); }
        else { s_job_on = false; build_disc(&a, w, h); }
    }
    const bool land_ok = disc_same(&s_disc_for, &want);
    const int x0 = (int)floorf(a.cx - a.R), y0 = (int)floorf(a.cy - a.R), stride = (AZ_DMAX + 7) / 8;
    /* range rings: every 5000 km, or at 100, 1000 and 10 000 km on the log scale */
    float ring_r[8]; int ring_km[8], nring = 0;
    if (s_az_log) { for (int km = 100; km <= 10000; km *= 10) { ring_km[nring] = km; ring_r[nring++] = az_km_px(&a, (float)km); } }
    else for (int k = 1; az_km_px(&a, k * AZ_RING_KM) < a.R - 0.5f && nring < 8; ++k) { ring_km[nring] = k * (int)AZ_RING_KM; ring_r[nring++] = az_km_px(&a, k * AZ_RING_KM); }
    float ring2[8][2];                                               /* (r - 0.5)^2, (r + 0.5)^2 per ring */
    for (int k = 0; k < nring; ++k) { ring2[k][0] = (ring_r[k] - 0.5f) * (ring_r[k] - 0.5f); ring2[k][1] = (ring_r[k] + 0.5f) * (ring_r[k] + 0.5f); }
    const float rim0 = (a.R - 0.5f) * (a.R - 0.5f), rim1 = (a.R + 0.5f) * (a.R + 0.5f);
    static const float SPOKE[6][2] = { {0, 1}, {0.5f, 0.8660254f}, {0.8660254f, 0.5f}, {1, 0}, {0.8660254f, -0.5f}, {0.5f, -0.8660254f} };
    for (int y = s_y0; y < s_y0 + s_rows && y < a.h; ++y) {
        uint8_t *rp = row(y);
        const float dy = (float)y + 0.5f - a.cy;
        for (int x = 0; x < w; ++x) {
            const float dx = (float)x + 0.5f - a.cx, r2 = dx * dx + dy * dy;
            if (r2 > rim1) continue;
            if (r2 > rim0) { rp[x] = WMC_RING; continue; }                  /* the rim: the antipode */
            const int i = x - x0, j = y - y0;
            uint8_t c = land_ok && i >= 0 && j >= 0 && i < AZ_DMAX && j < AZ_DMAX && (s_disc[j * stride + (i >> 3)] >> (i & 7) & 1) ? WMC_LAND : WMC_SEA;
            for (int k = 0; k < nring; ++k)                                  /* range rings */
                if (r2 > ring2[k][0] && r2 < ring2[k][1]) { c = WMC_RING; break; }
            for (int k = 0; k < 6; ++k)                                       /* bearing lines */
                if (fabsf(dx * SPOKE[k][1] + dy * SPOKE[k][0]) < 0.5f) c = WMC_RING;
            rp[x] = c;
        }
    }
    /* compass points and ring distances */
    text(&v, (int)a.cx + 3, (int)(a.cy - a.R) + 2, "N", WMC_TEXT, false);
    text(&v, (int)(a.cx + a.R) - 9, (int)a.cy + 2, "E", WMC_TEXT, false);
    text(&v, (int)a.cx + 3, (int)(a.cy + a.R) - TEXT_H - 2, "S", WMC_TEXT, false);
    text(&v, (int)(a.cx - a.R) + 3, (int)a.cy + 2, "W", WMC_TEXT, false);
    for (int k = 0; k < nring; ++k) {
        if (ring_r[k] >= a.R - 4) continue;
        char b[16];
        if (ring_km[k] >= 1000) snprintf(b, sizeof b, "%dk", ring_km[k] / 1000); else snprintf(b, sizeof b, "%d", ring_km[k]);
        text(&v, (int)(a.cx + ring_r[k] * 0.7071f) + 2, (int)(a.cy - ring_r[k] * 0.7071f) + 1, b, WMC_TEXT, false);
    }
    text(&v, 2, 2, s_az_log ? "log" : "lin", WMC_DIM, false);                 /* the scale (a long press switches) */
    if (!land_ok) text(&v, 2, a.h - TEXT_H - 2, "land...", WMC_DIM, false);
    /* paths: straight from home; then the dots, the newest on top; the selection last */
    float x, y;
    for (int k = s_nshow - 1; k >= 0; --k) {
        const spot_t *s = &s_vis[k];
        if (az_proj(&a, s->lat, s->lon, &x, &y)) line(&v, (int)a.cx, (int)a.cy, (int)floorf(x), (int)floorf(y), WMC_PATH);
    }
    for (int k = 0; k < s_nmarks; ++k)                         /* fixed marks, no path */
        if (az_proj(&a, s_marks[k].lat, s_marks[k].lon, &x, &y)) marker(&v, x, y, 1, WMC_MARK);
    for (int k = s_nshow - 1; k >= 0; --k) {
        const spot_t *s = &s_vis[k];
        az_proj(&a, s->lat, s->lon, &x, &y);
        marker(&v, x, y, 1, WMC_SPOT);
    }
    marker(&v, a.cx, a.cy, 2, WMC_HOME);
    const spot_t *sel = az_selected();
    if (sel) {
        az_proj(&a, sel->lat, sel->lon, &x, &y);
        line(&v, (int)a.cx, (int)a.cy, (int)floorf(x), (int)floorf(y), WMC_SEL);
        marker(&v, x, y, 2, WMC_SEL);
        MAP_RAM static box_t used1[1];
        int nu = 0;
        label(&v, x, y, sel->call, WMC_TEXT, used1, &nu);
    }
}

/* s_field: the 4-character square at the zoomed view's centre */
static void zoom_field(void)
{
    float lon = s_zlon0 + ZOOM_LON / 2, lat = s_zlat_top - ZOOM_LAT / 2;
    if (lon >= 180.0f) lon -= 360.0f;
    int fi = (int)floorf((lon + 180.0f) / 20.0f), fj = (int)floorf((lat + 90.0f) / 10.0f);
    fi = fi < 0 ? 0 : fi > 17 ? 17 : fi; fj = fj < 0 ? 0 : fj > 17 ? 17 : fj;
    int si = (int)floorf((lon + 180.0f - 20.0f * fi) / 2.0f), sj = (int)floorf(lat + 90.0f - 10.0f * fj);
    si = si < 0 ? 0 : si > 9 ? 9 : si; sj = sj < 0 ? 0 : sj > 9 ? 9 : sj;
    s_field[0] = (char)('A' + fi); s_field[1] = (char)('A' + fj); s_field[2] = (char)('0' + si); s_field[3] = (char)('0' + sj); s_field[4] = 0;
}

void wm_tap(int x, int y, int w, int h)
{
    if (s_az) {                                       /* the nearest drawn spot within 10 px; a tap again on */
        az_t a = az_view(w, h);                       /* the selection: the next one within reach, in turn */
        int best = -1, cur = -1; float bd = 100.0f;
        for (int k = 0; s_home_ok && k < s_nshow; ++k) {
            float sx, sy;
            if (!az_proj(&a, s_vis[k].lat, s_vis[k].lon, &sx, &sy)) continue;
            const float d = (sx - x) * (sx - x) + (sy - y) * (sy - y);
            if (d < 100.0f && s_az_sel[0] && !strcmp(s_vis[k].call, s_az_sel)) cur = k;
            if (d < bd) { bd = d; best = k; }
        }
        if (cur >= 0) {                               /* the next spot within reach after the selection (newest first), wrapping */
            for (int n = 1; n < s_nshow; ++n) {
                const int k = (cur + n) % s_nshow;
                float sx, sy;
                if (az_proj(&a, s_vis[k].lat, s_vis[k].lon, &sx, &sy) && (sx - x) * (sx - x) + (sy - y) * (sy - y) < 100.0f) { best = k; break; }
            }
        }
        if (best >= 0) snprintf(s_az_sel, sizeof s_az_sel, "%s", s_vis[best].call); else s_az_sel[0] = 0;
        return;
    }
    view_t v = view(w, h);
    if (s_zoom) { s_zoom = false; return; }
    if (x < 0 || x >= v.w || y < 0 || y >= v.h) return;
    float lon = v.lon0 + (float)x * 360.0f / v.w, lat = v.lat_top - ((float)y + 0.5f) * v.lat_span / v.h;
    while (lon >= 180.0f) lon -= 360.0f;
    while (lon < -180.0f) lon += 360.0f;
    int fi = (int)floorf((lon + 180.0f) / 20.0f), fj = (int)floorf((lat + 90.0f) / 10.0f);
    fi = fi < 0 ? 0 : fi > 17 ? 17 : fi;
    fj = fj < 0 ? 0 : fj > 17 ? 17 : fj;
    s_zlon0 = -180.0f + 20.0f * fi; s_zlat_top = -80.0f + 10.0f * fj;    /* the tapped field fills it */
    s_zoom = true;
    zoom_field();
}

/* the zoomed view follows a drag of (dx, dy) px: west-east wraps, north-south stops at the poles */
void wm_drag(int dx, int dy, int w, int h)
{
    if (!s_zoom || s_az) return;
    const view_t v = view(w, h);
    s_zlon0 -= (float)dx * ZOOM_LON / (float)v.w;
    s_zlat_top += (float)dy * ZOOM_LAT / (float)v.h;
    while (s_zlon0 < -180.0f) s_zlon0 += 360.0f;
    while (s_zlon0 >= 180.0f) s_zlon0 -= 360.0f;
    if (s_zlat_top > 90.0f) s_zlat_top = 90.0f;
    if (s_zlat_top < -90.0f + ZOOM_LAT) s_zlat_top = -90.0f + ZOOM_LAT;
    zoom_field();
}

typedef struct { uint8_t lut[WMC_N][3]; } blit_t;
static void row_map(int r, uint8_t *p, int w, void *vctx)
{
    blit_t *b = vctx;
    for (int x = 0; x < w; ++x, p += 3) memcpy(p, b->lut[s_fb[r][x]], 3);
}

/* s_vis = the WM_MAP_SPOTS newest spots, newest first (insertion into a short list of
 * indexes, then unpacked) */
static void pick_shown(void)
{
    static int16_t idx[WM_MAP_SPOTS];
    int n = 0;
    for (int i = 0; s_rec && i < s_n; ++i) {
        uint32_t t = rec_t_s(i);
        int k = n < WM_MAP_SPOTS ? n++ : WM_MAP_SPOTS;
        if (k == WM_MAP_SPOTS && t <= rec_t_s(idx[k - 1])) continue;   /* older than all shown */
        if (k == WM_MAP_SPOTS) --k;                       /* the oldest shown drops out */
        while (k > 0 && rec_t_s(idx[k - 1]) < t) { idx[k] = idx[k - 1]; --k; }
        idx[k] = (int16_t)i;
    }
    for (int k = 0; k < n; ++k) unpack(&s_rec[idx[k]], &s_vis[k]);
    s_nshow = n;
}

void wm_draw(int x, int y, int w, int h)
{
    if (w > WM_W) w = WM_W;
    if (h > (s_az ? WM_AZ_MAX : WM_MAX_H)) h = s_az ? WM_AZ_MAX : WM_MAX_H;
    MAP_RAM static blit_t b;
    for (int i = 0; i < WMC_N; ++i) gfx_put(b.lut[i], PAL[i]);
    pick_shown();
    for (s_y0 = 0; s_y0 < h; s_y0 += STRIP) {
        s_rows = h - s_y0 < STRIP ? h - s_y0 : STRIP;
        if (s_az) render_az(w, h); else render(w, h);
        gfx_rows(x, y + s_y0, w, s_rows, row_map, &b);
    }
}
