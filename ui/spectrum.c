/* spectrum.c — see spectrum.h */
#include "spectrum.h"
#include "mirror.h"
#include <string.h>
#include <math.h>

void spec_init(spec_t *s)
{
    memset(s, 0, sizeof *s);
    for (int i = 0; i < SPEC_W; ++i) s->avg_db[i] = -140.0f;
    s->ref_db = -20.0f; s->range_db = 90.0f; s->marker_x = -1; s->avg_k = 0.35f;
    s->band_x0 = s->band_x1 = -1;
    s->guide_x[0] = s->guide_x[1] = -1;
    spec_set_wf_gamma(s, 1.0f);
}

static uint8_t level(const spec_t *s, float db)
{
    float v = (db - (s->ref_db - s->range_db)) / s->range_db;
    if (v < 0) v = 0; else if (v > 1) v = 1;
    return (uint8_t)(v * 255.0f);
}

/* Automatic scale: the noise floor (40th percentile of the columns with data) sits AU_BELOW
 * above the bottom, the strongest column AU_ABOVE under the top: an AM carrier is one to three
 * columns wide, and with the 4th strongest (as before) it ran off the top (issue #29). The
 * waterfall colours still take the 4th strongest, so that a single birdie does not dim them.
 * A floor jump (band, attenuator) is taken at once; the span opens fast and closes slowly. */
#define AU_LO     (-200)
#define AU_BINS   256                 /* 1 dB each */
#define AU_NODATA (-139.5f)           /* above SPEC_NO_DATA_DB (dsp/spec_fft.h) */
#define AU_BELOW  6.0f
#define AU_ABOVE  4.0f
#define AU_MIN    35.0f
#define AU_MAX    100.0f                /* 1 dB a pixel on a 100 px trace; a -10 dBm carrier over a -120 dBm floor still clips */
#define AU_JUMP   12.0f
#define AU_SETTLE 15                  /* rows after spec_auto_settle() that take the floor at once */
#define AU_STILL  3                   /* rows the dial rests before a move off the span settles the scale */
/* waterfall colours in automatic mode (instead of "Waterfall gain" and "gamma"): 0 from
 * AU_DARK under the floor, AU_NOISE_LV at the top of the noise, 255 at the strong signals.
 * Sharp: darker noise and a narrower span, nearer the stock look (ulcaf's values, issue #29) */
#define AU_DARK     3.0f
#define AU_NOISE_LV 40.0f
#define AU_COL_MIN  25.0f             /* noise only: the colours still span this much */
#define AU_COL_MAX  50.0f             /* stronger signals saturate, the weak keep their colour */
#define AU_SH_DARK     5.0f
#define AU_SH_NOISE_LV 24.0f
#define AU_SH_COL_MIN  14.0f
#define AU_SH_COL_MAX  24.0f
#define AU_GAMMA    0.7f

static int au_nth(const uint16_t *h, int nth)        /* the bin of the nth smallest, from 0 */
{
    int b = 0, sum = 0;
    for (; b < AU_BINS - 1; ++b) if ((sum += h[b]) > nth) break;
    return b;
}

static void auto_scale(spec_t *s, const float *col_db)
{
    uint16_t all[AU_BINS] = { 0 }, part[AU_BINS] = { 0 };
    int n_all = 0, n_part = 0;
    for (int i = 0; i < SPEC_W; ++i) {
        if (col_db[i] <= AU_NODATA) continue;
        int b = (int)(s->avg_db[i] - (float)AU_LO);
        b = b < 0 ? 0 : b >= AU_BINS ? AU_BINS - 1 : b;
        all[b]++; n_all++;
        if (s->au_c1 <= s->au_c0 || (i >= s->au_c0 && i <= s->au_c1)) { part[b]++; n_part++; }
    }
    if (s->au_pend && ++s->au_still >= AU_STILL) spec_auto_settle(s);   /* the dial rests, off the old span */
    if (n_all < 8 || n_part < 8) return;
    const float nf = (float)(AU_LO + au_nth(part, n_part * 2 / 5)) + 0.5f;
    const float head = (float)(AU_LO + au_nth(all, n_all - 4)) + 0.5f - nf;
    const float peak = (float)(AU_LO + au_nth(all, n_all - 1)) + 0.5f - nf;
    float spread = 2.0f * (nf - 0.5f - (float)(AU_LO + au_nth(part, n_part / 10)));
    if (spread < 2.0f) spread = 2.0f; else if (spread > 8.0f) spread = 8.0f;
    if (!s->au_valid || s->au_settle || fabsf(nf - s->au_floor) > AU_JUMP) {
        if (s->au_settle) s->au_settle--;
        s->au_floor = nf; s->au_head = head; s->au_peak = peak; s->au_spread = spread; s->au_valid = true;
    } else {
        s->au_floor += 0.1f * (nf - s->au_floor);
        s->au_spread += 0.1f * (spread - s->au_spread);
        s->au_head += (head > s->au_head ? 0.3f : 0.03f) * (head - s->au_head);
        s->au_peak += (peak > s->au_peak ? 0.3f : 0.03f) * (peak - s->au_peak);
    }
    float range = AU_BELOW + s->au_peak + AU_ABOVE;
    if (range < AU_MIN) range = AU_MIN; else if (range > AU_MAX) range = AU_MAX;
    s->range_db = range; s->ref_db = s->au_floor - AU_BELOW + range;
}

static uint8_t auto_level(const spec_t *s, float db)
{
    const float dark = s->sharp ? AU_SH_DARK : AU_DARK, nlv = s->sharp ? AU_SH_NOISE_LV : AU_NOISE_LV;
    const float cmin = s->sharp ? AU_SH_COL_MIN : AU_COL_MIN, cmax = s->sharp ? AU_SH_COL_MAX : AU_COL_MAX;
    const float lo = s->au_floor - dark, nt = s->au_floor + s->au_spread;
    float head = s->au_head;
    if (head < cmin) head = cmin; else if (head > cmax) head = cmax;
    if (db <= lo) return 0;
    if (db <= nt) return (uint8_t)(nlv * (db - lo) / (nt - lo));
    float v = (db - nt) / (s->au_floor + head - nt);
    if (v > 1) v = 1;
    return (uint8_t)(nlv + (255.0f - nlv) * powf(v, AU_GAMMA));
}

void spec_auto_settle(spec_t *s) { s->au_settle = AU_SETTLE; s->au_pend = false; s->au_hz = s->au_now_hz; }

/* A move within the span shows the same band: its floor stays. While the knob turns fast each step can be
 * over 50 kHz, and a settle on every one (as before, issue #29) made the floor jump about; so wait until
 * the dial rests, then settle once if it has left the span the scale was set on (a keypad, memory or
 * band jump, or a long spin). */
void spec_auto_tuned(spec_t *s, uint32_t hz, uint32_t span_hz)
{
    if (!s->au_hz) s->au_hz = hz;
    s->au_now_hz = hz; s->au_still = 0;
    if ((hz > s->au_hz ? hz - s->au_hz : s->au_hz - hz) > span_hz) s->au_pend = true;
}

void spec_push(spec_t *s, const float *col_db)
{
    s->wf_head = (s->wf_head + WF_ROWS - 1) % WF_ROWS;    /* newest row on top */
    s->wf_seq++;
    for (int i = 0; i < SPEC_W; ++i) s->avg_db[i] += s->avg_k * (col_db[i] - s->avg_db[i]);
    if (s->auto_on) auto_scale(s, col_db);
    else s->au_valid = false;
    /* waterfall: the time-averaged level (FFT ave sets how much), softened 1-2-1 across the frequency. The raw FFT of
     * noise swings by several dB from bin to bin and frame to frame, and drawn as it is the picture looks like
     * sandpaper. (From GALENA SDR by Selenium2106.) */
    for (int i = 0; i < SPEC_W; ++i) {
        const float l = s->avg_db[i > 0 ? i - 1 : i], c = s->avg_db[i], r = s->avg_db[i < SPEC_W - 1 ? i + 1 : i];
        const float db = s->sharp ? c : 0.25f * l + 0.5f * c + 0.25f * r;   /* sharp: each column as it is */
        s->wf[s->wf_head][i] = s->auto_on && s->au_valid ? auto_level(s, db) : s->wf_lut[level(s, db + s->wf_gain_db)];
    }
}

void spec_set_wf_gamma(spec_t *s, float gamma)
{
    for (int v = 0; v < 256; ++v)
        s->wf_lut[v] = (uint8_t)lroundf(255.0f * powf((float)v / 255.0f, gamma));
}

static int s_pal_id;
/* Waterfall palettes (VISUAL > FFT color), weakest to strongest, as colour stops
 * spaced evenly and interpolated linearly:
 *   0 Inferno, 1 Turbo, 3 Magma: every 16th entry of matplotlib's 256-entry maps
 *   2 Rainbow: black -> blue -> cyan -> yellow -> red -> white (the first palette)
 *   4 Okabe-Ito: the colour-blind-safe set (Okabe & Ito 2008), ordered dark to light
 *     from black: blue, sky blue, bluish green, yellow, orange, vermillion */
static const uint8_t PAL_RAINBOW[][3] = { {0,0,0}, {0,0,200}, {0,200,220}, {240,230,0}, {240,30,0}, {255,255,255} };
static const uint8_t PAL_TURBO[][3]   = { {48,18,59}, {64,64,162}, {70,107,227}, {66,148,255}, {40,188,235}, {24,221,194}, {50,242,152}, {109,254,98}, {164,252,60}, {205,236,52}, {238,207,58}, {253,172,52}, {251,126,33}, {235,80,14}, {208,47,5}, {169,22,1}, {122,4,3} };
static const uint8_t PAL_INFERNO[][3] = { {0,0,4}, {11,7,36}, {33,12,74}, {61,9,101}, {87,16,110}, {113,25,110}, {138,34,106}, {163,44,97}, {188,55,84}, {210,70,68}, {228,90,49}, {241,115,29}, {249,142,9}, {252,172,17}, {249,203,53}, {242,234,105}, {252,255,164} };
static const uint8_t PAL_MAGMA[][3]   = { {0,0,4}, {10,8,34}, {29,17,71}, {54,16,107}, {81,18,124}, {106,28,129}, {131,38,129}, {156,46,127}, {183,55,121}, {208,65,111}, {231,82,99}, {245,107,92}, {252,137,97}, {254,167,114}, {254,196,136}, {253,226,163}, {252,253,191} };
static const uint8_t PAL_OKABE[][3]   = { {0,0,0}, {0,114,178}, {86,180,233}, {0,158,115}, {240,228,66}, {230,159,0}, {213,94,0} };
#define PAL(p) { p, (int)(sizeof p / sizeof p[0]) }
/* the Red night and Amber themes' waterfalls (DL8LDN, issue #16): one hue, dark to light */
static const uint8_t PAL_RED[][3]     = { {24,0,0}, {90,0,0}, {160,8,8}, {225,40,30}, {255,110,90}, {255,215,205} };
static const uint8_t PAL_AMBER[][3]   = { {30,14,0}, {96,52,0}, {170,98,0}, {230,150,0}, {255,200,50}, {255,240,190} };
#define SPEC_NPAL_ALL 7
static const struct { const uint8_t (*k)[3]; int n; } PALS[SPEC_NPAL_ALL] = {
    PAL(PAL_INFERNO), PAL(PAL_TURBO), PAL(PAL_RAINBOW), PAL(PAL_MAGMA), PAL(PAL_OKABE),
    [SPEC_PAL_RED] = PAL(PAL_RED), [SPEC_PAL_AMBER] = PAL(PAL_AMBER),
};

/* the scope's colours (ui/theme.h; these are Dark teal's, the colours before the themes) */
static gfx_color_t s_c_pass = RGB(23, 73, 74), s_c_pass_edge = RGB(34, 126, 118);   /* from the band and marker (spec_set_theme) */
static gfx_color_t s_c_bg = RGB(12, 18, 26), s_c_grid = RGB(24, 33, 43), s_c_band = RGB(16, 38, 44),
                   s_c_trace = RGB(64, 224, 96), s_c_marker = RGB(53, 214, 192),
                   s_c_lab = RGB(242, 179, 61), s_c_lab_dim = RGB(150, 160, 172);
static int s_force_pal = -1;
static gfx_color_t mix(uint32_t a, uint32_t b, int f)          /* a towards b by f/256 */
{
    const int ar = a >> 16 & 255, ag = a >> 8 & 255, ab = a & 255;
    return RGB(ar + ((int)(b >> 16 & 255) - ar) * f / 256, ag + ((int)(b >> 8 & 255) - ag) * f / 256, ab + ((int)(b & 255) - ab) * f / 256);
}

void spec_set_theme(uint32_t bg, uint32_t grid, uint32_t band, uint32_t trace, uint32_t marker,
                    uint32_t lab, uint32_t lab_dim, int force_pal)
{
    s_c_bg = bg; s_c_grid = grid; s_c_band = band; s_c_trace = trace; s_c_marker = marker;
    s_c_lab = lab; s_c_lab_dim = lab_dim;
    /* the passband: lifted towards the marker, and its edges more, so the filter's width reads at a glance
     * in every theme (ulcaf, issue #46: Dark teal's band was close to the ground and the grid) */
    s_c_pass = mix(band, marker, 52); s_c_pass_edge = mix(band, marker, 128);
    s_force_pal = force_pal >= 0 && force_pal < SPEC_NPAL_ALL ? force_pal : -1;
}

gfx_color_t spec_palette(uint8_t v)
{
    int id = s_pal_id >= 0 && s_pal_id < SPEC_NPAL_ALL ? s_pal_id : 0;
    const uint8_t (*K)[3] = PALS[id].k;
    int segs = PALS[id].n - 1;
    int pos = v * segs * 256 / 255;                  /* 8.8 fixed point along the stops */
    int seg = pos >> 8, f = pos & 255;
    if (seg >= segs) { seg = segs - 1; f = 255; }
    const uint8_t *a = K[seg], *b = K[seg + 1];
    return RGB(a[0] + (b[0] - a[0]) * f / 255, a[1] + (b[1] - a[1]) * f / 255, a[2] + (b[2] - a[2]) * f / 255);
}

/* The trace: one solid green line, 2 px thick. Each column draws from its own level to
 * its left neighbour's, so steep slopes stay joined (no fill under it). */
typedef struct {
    const spec_t *s; int h; uint8_t top[SPEC_W], lo[SPEC_W], hi[SPEC_W];
    const gfx_font_t *f;                                  /* the labels' glyphs (font_tiny of the set) */
    const gfx_glyph_t *g[SPEC_NLAB][SPEC_LAB_LEN];        /* each label character's glyph, NULL none */
} trace_ctx;

static const gfx_glyph_t *glyph(const gfx_font_t *f, char c)
{
    for (int i = 0; f->chars[i]; ++i) if (f->chars[i] == c) return &f->glyphs[i];
    return NULL;
}

/* the labels crossing this row, over what is drawn: the glyphs' 4-bit alpha blended in */
static void row_labels(const trace_ctx *t, int row, uint8_t *p0, int w)
{
    const gfx_font_t *f = t->f;
    for (int i = 0; i < t->s->n_lab; ++i) {
        const int gy = row - t->s->lab[i].row * f->h;
        if (gy < 0 || gy >= f->h) continue;
        const gfx_color_t c = t->s->lab[i].bright ? s_c_lab : s_c_lab_dim;
        const int cr = c >> 16 & 255, cg = c >> 8 & 255, cb = c & 255;
        if (gy >= f->h - 2 && t->s->lab[i].col >= 0 && t->s->lab[i].col < w) {   /* the tick: 3 px wide, 2 rows */
            for (int x = t->s->lab[i].col - 1; x <= t->s->lab[i].col + 1; ++x)
                if (x >= 0 && x < w && (x == t->s->lab[i].col || gy == f->h - 2)) gfx_put(p0 + 3 * x, c);
        }
        for (int k = 0; k < SPEC_LAB_LEN && t->s->lab[i].t[k]; ++k) {
            const gfx_glyph_t *g = t->g[i][k];
            if (!g) continue;
            for (int gx = 0; gx < f->w; ++gx) {
                const int x = t->s->lab[i].x + k * f->w + gx;
                if (x < 0 || x >= w) continue;
                const int a = gfx_glyph_alpha(f, g, gx, gy);
                if (!a) continue;
                uint8_t *q = p0 + 3 * x;
#ifdef LCD_SWAP_RB
                const int r0 = q[2], b0 = q[0];
#else
                const int r0 = q[0], b0 = q[2];
#endif
                const int g0 = q[1];
                gfx_put(q, RGB(r0 + (cr - r0) * a / 15, g0 + (cg - g0) * a / 15, b0 + (cb - b0) * a / 15));
            }
        }
    }
}

/* the draw contexts (1.9 KB, written in full before each use) in AXI SRAM on the radio:
 * DTCM is nearly full */
#if defined(__arm__)
#define SPEC_RAM __attribute__((section(".axisram")))
#else
#define SPEC_RAM
#endif

static void row_trace(int row, uint8_t *p, int w, void *vctx)
{
    trace_ctx *t = vctx;
    const int from_bottom = t->h - 1 - row;
    const int grid = (row % (t->h / 4) == 0);
    for (int x = 0; x < w; ++x, p += 3) {
        gfx_color_t c = s_c_bg;                                    /* the theme's (ui/theme.h) */
        if (grid || x % 76 == 0) c = s_c_grid;
        if (x >= t->s->band_x0 && x <= t->s->band_x1) c = x == t->s->band_x0 || x == t->s->band_x1 ? s_c_pass_edge : s_c_pass;
        if ((row & 4) == 0) {                                      /* dashed, under the trace: the tones stay visible */
            if (x == t->s->guide_x[0]) c = SPEC_GUIDE_MARK;
            else if (x == t->s->guide_x[1]) c = SPEC_GUIDE_SPACE;
        }
        if (from_bottom >= t->lo[x] && from_bottom <= t->hi[x]) c = s_c_trace;
        if (x == t->s->marker_x) c = s_c_marker;
        gfx_put(p, c);
    }
    if (t->s->n_lab) row_labels(t, row, p - 3 * w, w);
}

typedef struct { const spec_t *s; uint8_t pal[256][3]; } wf_ctx;

static void row_wf(int row, uint8_t *p, int w, void *vctx)
{
    wf_ctx *c = vctx;
    const uint8_t *src = c->s->wf[(c->s->wf_head + row) % WF_ROWS];
    for (int x = 0; x < w; ++x, p += 3) {
        const uint8_t *q = c->pal[src[x]];
        p[0] = q[0]; p[1] = q[1]; p[2] = q[2];
    }
}

void spec_draw(spec_t *s, int x, int y, int h_spec, int h_wf) { spec_draw_at(s, x, y, h_spec, y + h_spec, h_wf); }

void spec_draw_at(spec_t *s, int x, int y, int h_spec, int y_wf, int h_wf)
{
    SPEC_RAM static trace_ctx t;
    t.s = s; t.h = h_spec;
    if (h_spec > 0) {                                         /* no spectrum when the decoder text is enlarged */
    for (int i = 0; i < SPEC_W; ++i) t.top[i] = (uint8_t)(level(s, s->avg_db[i]) * (h_spec - 1) / 255);
    for (int i = 0; i < SPEC_W; ++i) {
        int a = t.top[i], b = i ? t.top[i - 1] : a;
        int lo = a < b ? a : b, hi = a < b ? b : a;
        if (hi == lo && !s->sharp) lo = lo > 0 ? lo - 1 : 0;   /* flat: 2 px thick (sharp: 1 px) */
        t.lo[i] = (uint8_t)lo; t.hi[i] = (uint8_t)hi;
    }
    t.f = gfx_font(&font_tiny);
    for (int i = 0; i < s->n_lab && i < SPEC_NLAB; ++i)
        for (int k = 0; k < SPEC_LAB_LEN; ++k) t.g[i][k] = s->lab[i].t[k] ? glyph(t.f, s->lab[i].t[k]) : NULL;
    gfx_rows(x, y, SPEC_W, h_spec, row_trace, &t);
    }
    SPEC_RAM static wf_ctx w; static int pal_ready;     /* pal_ready (zeroed .bss): w.pal is filled before first use */
    w.s = s;
    const int pid = s_force_pal >= 0 ? s_force_pal : s->pal_id;   /* a theme may choose the palette */
    if (!pal_ready || s_pal_id != pid) {
        s_pal_id = pid;
        for (int i = 0; i < 256; ++i) gfx_put(w.pal[i], spec_palette((uint8_t)i));
        pal_ready = 1;
    }
    const int hw = h_wf < WF_ROWS ? h_wf : WF_ROWS;
    if (!mirror_active()) { gfx_rows(x, y_wf, SPEC_W, hw, row_wf, &w); return; }
    /* Screen mirror: the PC scrolls its copy and gets only the new rows, not the
     * whole waterfall (USB full speed cannot carry 10 of those a second). */
    static uint32_t m_seq; static int m_pal;
    const uint32_t k = s->wf_seq - m_seq;
    const bool keep = mirror_region_valid(x, y_wf, SPEC_W, hw) && m_pal == pid;
    mirror_pause(true);
    gfx_rows(x, y_wf, SPEC_W, hw, row_wf, &w);
    mirror_pause(false);
    if (!keep || k >= (uint32_t)hw) mirror_rows(x, y_wf, SPEC_W, hw, row_wf, &w);
    else if (k) { mirror_scroll(x, y_wf, SPEC_W, hw, (int)k); mirror_rows(x, y_wf, SPEC_W, (int)k, row_wf, &w); }
    m_seq = s->wf_seq; m_pal = pid;
    mirror_region_set(x, y_wf, SPEC_W, hw);
}
