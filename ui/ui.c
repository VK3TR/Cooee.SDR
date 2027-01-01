/* ui.c — see ui.h. The Cooee look: a navigation rail on the left, the two knobs'
 * current jobs on a strip at the right (beside the knobs), the frequency and an
 * S-meter on top, the panorama or a screen between the rails. */
#include "ui.h"
#include "gfx.h"
#include "qrcode.h"
#include "wspr_map.h"
#include "band_plan.h"
#include "spec_snap.h"
#include "sigmon.h"
#include "stations.h"
#include "ncdxf.h"
#include "geo.h"
#include "ais_chart.h"
#include "coast.h"
#include "theme.h"
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- colours */
/* The active theme's (ui/theme.h; MENU > Display > Theme, after DL8LDN). Dark teal, the first,
 * is the Cooee look: teal accents, orange frequency, amber warnings. */
static const theme_t *T = &THEMES[0];
#define BG       ((gfx_color_t)T->bg)       /* ground */
#define SURF     ((gfx_color_t)T->surf)     /* rails, buttons */
#define RAISE    ((gfx_color_t)T->raise)    /* selected row */
#define LINE     ((gfx_color_t)T->line)     /* outlines */
#define LINE2    ((gfx_color_t)T->line2)    /* dividers */
#define FG       ((gfx_color_t)T->fg)
#define DIM      ((gfx_color_t)T->dim)
#define ACC      ((gfx_color_t)T->acc)      /* the accent: active, selected, tuning */
#define ACC_BG   ((gfx_color_t)T->acc_bg)
#define ACC_DK   ((gfx_color_t)T->acc_dk)   /* text on the accent */
#define FREQ_C   ((gfx_color_t)T->freq)     /* the frequency's MHz and kHz digits */
#define AMBER    ((gfx_color_t)T->amber)    /* warnings, over S9, the high filter edge */
#define AMB_BG   ((gfx_color_t)T->amb_bg)
#define PANEL    ((gfx_color_t)T->panel)
#define PASS_C   ((gfx_color_t)T->pass)     /* the filter picture's passband */
#define SMETER_C ((gfx_color_t)T->smeter)   /* the S-meter below S9 */

/* ---------------------------------------------------------------- layout */
#define NAV_W     48                         /* left rail: x 0..47 */
#define RAIL_X    428                        /* right rail: x 428..479 */
#define RAIL_W    52
#define CX        48                         /* content: x 48..427 */
#define CW        380
#define CX1       (CX + CW)
#define CONT_Y    64                         /* content: y 64..319 */
#define CONT_H    256
#define FQ_X      56                         /* frequency: MHz.kHz in font_big, .Hz in font_med */
#define FQ_Y      2
#define FQ_SY     (FQ_Y + 15)                /* the Hz group, bottom-aligned with the big digits */
#define FQ_UL     (FQ_Y + 41)                /* tuning-step underline */
#define SM_X      266                        /* S-meter: x 266..423, y 2..45 */
#define SM_W      154
#define SM_SEGS   22
#define CHIP_Y    46
#define CHIP_H    16
#define CHIP_X1   (SM_X + SM_W - 76)         /* chips end here: the SNR is at the right */
#define CHIP_X1_DIAL (SM_X - 4)              /* ... with the S-meter dial, which reaches into the chip row */
#define INFO_H    16
#define SCALE_H   16
#define DEC_LINES 3                          /* decoder lines under the waterfall */
#define DEC_LH    15
#define DEC_BIG_WF ((CONT_H - INFO_H) / 5)   /* decoder text enlarged: the waterfall keeps the top 20 % */
#define DEC_BIG   ((CONT_H - INFO_H - DEC_BIG_WF) / DEC_LH)   /* and the text the rest: 12 lines */
#define DEC_MAX   DEC_BIG                    /* lines kept */
#define DEC_W     53                         /* characters per decode line (font_tiny) */

const uint32_t ui_steps[UI_NSTEPS] = { 10, 100, 500, 1000, 5000, 9000, 10000, 12500, 25000, 100000 };

static const char *const MODE_NAMES[DM_COUNT] = { "AM", "LSB", "USB", "NFM", "WFM", "CW", "SAM" };
const char *ui_mode_name(int dm) { return dm >= 0 && dm < DM_COUNT ? MODE_NAMES[dm] : "?"; }

/* ---------------------------------------------------------------- state */
typedef enum { V_MAIN = 0, V_SETUP, V_DSP, V_MODE, V_BAND, V_CLOCK, V_KEYPAD, V_SSTV, V_DECODER, V_SONDE, V_GRID, V_HW, V_FILTER, V_TCAL, V_MONITOR } view_t;

static settings_t  *S;
static const char *ui_am_name(void) { return S->am_bc ? "AM BC" : "AM"; }   /* the two AM presets */
const char *ui_sam_name(int sb) { return sb == 1 ? "SAM-U" : sb == 2 ? "SAM-L" : "SAM"; }
static const char *mode_name_now(int m) { return m == DM_AM ? ui_am_name() : m == DM_SAM ? ui_sam_name(S->sam_sb) : ui_mode_name(m); }
/* M17 is a tile on the MODE screen: NFM with the M17 receiver (settings_m17_rule) */
static bool m17_on(void) { return S->mode == DM_NFM && S->decoder == DEC_M17; }
static const char *mode_text(void) { return m17_on() ? "M17" : mode_name_now(S->mode); }
static ui_status_t *ST;
static spec_t      *SP;
static view_t s_view;
static int    s_sel = -1;                    /* selected row of a list, or field */
static int    s_cat[2];                      /* category shown in MENU [0] and DSP [1] */
static int    s_band_tab, s_band_page;       /* BAND: 0 amateur, 1 broadcast, 2 memories (page) */
static char   s_dec[DEC_MAX][56];
static int    s_ndec;
static bool   s_dec_dirty = true, s_full = true, s_content_dirty = true, s_spec_dirty;
static char   s_keys[16];                    /* keypad entry */
static int    s_clock[3];                    /* CLOCK screen: h, m, s */
static int    s_clock_f;                     /* CLOCK screen: the field the knobs set */
static int    s_grid[6];                     /* GRID screen: locator characters as indexes (A-R A-R 0-9 0-9 a-x a-x) */
static int    s_grid_f;                      /* GRID screen: the field the knobs set */
static bool   s_haptic;                      /* a tap hit a button (ui_take_haptic) */
/* Touch off (volume-knob press): the panel's touches are ignored and its chip hibernated (no
 * scanning noise, PR #32), the screen stays on (a pocket or a bag). Not saved: every power-on
 * starts with touch on. */
static bool   s_touch_off;

/* touch / long press */
static bool     s_down;
static int      s_dx, s_dy;
static uint32_t s_down_ms;
static bool     s_long_done;
static bool     s_map_drag;                  /* the finger is moving the zoomed spot map */
static int      s_mx, s_my;                  /* where the drag was at the last move */
#define DRAG_PX       8                      /* a move this far is a drag, not a tap */
#define LONG_MS       800u                   /* long press: rail buttons, memories */
#define LONG_SPEC_MS  800u                   /* long press on the spectrum / waterfall: zoom */
#define BATT_SHOW_MS  2000u                  /* battery tapped: voltage shown this long */
static uint32_t s_batt_until;                /* show the voltage until this time (0 = no) */

/* draw cache: last text drawn per element */
enum { E_NAV, E_FREQ, E_CHIPS, E_SLAB, E_SMETER, E_INFO, E_CLOCK, E_BAT, E_KNOB1, E_KNOB2, E_OUT, E_DOT, E_SNR, E_COUNT };
static char s_cache[E_COUNT][96];

static bool changed(int e, const char *now)
{
    if (!s_full && strncmp(s_cache[e], now, sizeof s_cache[e] - 1) == 0) return false;
    snprintf(s_cache[e], sizeof s_cache[e], "%s", now);
    return true;
}

/* ---------------------------------------------------------------- primitives */
static int tiny_w(const char *t) { return gfx_text_width(&font_tiny, t); }
static int small_w(const char *t) { return gfx_text_width(&font_small, t); }
static bool in(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
/* the rail's noise-reduction box: off -> NR (spectral) -> NR N (neural, when built) -> off */
static void nr_step(void)
{
    if (!S->nr_on) { S->nr_on = 1; S->nr_type = NR_TYPE_SPECTRAL; }
    else if (S->nr_type == NR_TYPE_SPECTRAL && COOEE_HN) S->nr_type = NR_TYPE_NEURAL;
    else S->nr_on = 0;
}

/* a button: fill, outline, text centred (font f) */
static void button(int x, int y, int w, int h, const gfx_font_t *f, const char *t, bool on)
{
    gfx_color_t bg = on ? ACC_BG : SURF;
    gfx_fill(x, y, w, h, bg);
    gfx_rect(x, y, w, h, on ? ACC : LINE);
    gfx_text(x + (w - gfx_text_width(f, t)) / 2, y + (h - f->h) / 2, f, t, on ? ACC : FG, bg);
}

static void tri(int cx, int y, int h, bool up, gfx_color_t c)   /* filled triangle, apex up or down */
{
    for (int r = 0; r < h; ++r) {
        int w = 1 + 2 * (up ? r : h - 1 - r);
        gfx_fill(cx - w / 2, y + r, w, 1, c);
    }
}

/* 16 x 16 icons, '#' = ink, drawn as horizontal runs */
static void icon(int x, int y, const char *const rows[16], gfx_color_t c)
{
    for (int r = 0; r < 16; ++r)
        for (int i = 0; i < 16;) {
            if (rows[r][i] != '#') { ++i; continue; }
            int j = i; while (j < 16 && rows[r][j] == '#') ++j;
            gfx_fill(x + i, y + r, j - i, 1, c);
            i = j;
        }
}

/* ---------------------------------------------------------------- settings rows */
typedef enum { T_TOGGLE, T_INT, T_ENUM, T_ACTION } tkind_t;
typedef struct {
    const char *label;
    tkind_t kind;
    uint8_t  sz;                 /* 1 u8, 2 s8, 3 u16, 4 s32 */
    size_t   off;                /* offset in settings_t */
    int32_t  mn, mx, step;
    const char *const *names;    /* T_ENUM labels */
    const char *unit;
    int      act;                /* T_ACTION: what it opens */
} row_t;

#define F(field)  offsetof(settings_t, field)
static const char *const ANT[]   = { "50 Ohm", "Hi-Z" };
static const char *const VBAT[]  = { "Standard", "Low" };
static const char *const AGCN[]  = { "Off", "Fast", "Medium", "Slow", "Long" };
static const char *const VCN[]   = { "Off", "Low", "Mid", "High" };
static const char *const EQN[]   = { "Off", "Soft", "Live", "Club", "Rock", "Bass", "Jazz", "Pop", "Voice" };
static const char *const FONTN[] = { "Default", "Cooee" };   /* settings font, GFX_FONT_* */
static const char *const COLN[]  = { "Inferno", "Turbo", "Rainbow", "Magma", "Okabe-Ito" };
static const char *const NBC[]   = { "1", "2", "3", "4", "5 cubic", "6 cubic" };
static const char *const NRT[]   = { "Spectral", "Neural" };
static const char *const OUTN_LONG[] = { "Headphones", "Speaker", "Both" };   /* OUT_HP, OUT_SPK, OUT_BOTH */
static const char *const BAUDN[] = { "45.45", "50", "75", "Auto" };
static const char *const SHIFTN[] = { "85", "170", "425", "450", "850", "Auto" };
static const char *const REVN[]  = { "Off", "On", "Auto" };  /* also LNA/MIX1 GR */
static const char *const ISMBW[] = { "+-10 kHz", "+-20 kHz", "+-40 kHz" };
static const char *const MAPCN[] = { "Pacific", "Europe", "Americas", "Oceania" };
static const char *const DCN[]   = { "On", "Off" };
static const char *const HAPN[]  = { "Off", "Audio", "Flash", "Both" };
static const char *const ANFN[]  = { "Off", "Light", "Strong" };
static const char *const TFN[]   = { "Off", "Low", "Mid", "High" };       /* 40 / 60 / 80 ms */
static const char *const STNN[]  = { "Heard", "Off", "All" };   /* STN_HEARD, STN_OFF, STN_ALL */

#define ACT_CLOCK 1000
#define ACT_GRID  1001
#define ACT_HW    1002
#define ACT_TCAL  1003
#define ROW(l, k, sz, f, mn, mx, st, nm, u, a) { l, k, sz, F(f), mn, mx, st, nm, u, a }
#define TOG(l, f) { l, T_TOGGLE, 1, F(f), 0, 1, 1, NULL, NULL, 0 }
#define ACTN(l, a) { l, T_ACTION, 0, 0, 0, 0, 0, NULL, NULL, a }

/* MENU */
static const row_t R_RADIO[] = {
    ROW("Antenna", T_ENUM, 1, ant_hiz, 0, 1, 1, ANT, NULL, 0),
    TOG("Preamp", preamp),
    ROW("Attenuator", T_INT, 1, att_db, 0, 30, 1, NULL, "dB", 0),
    ROW("RF gain", T_INT, 1, rf_gain, 0, 60, 1, NULL, "dB", 0),          /* 60 = AGC */
    ROW("LNA gain red.", T_ENUM, 1, lna_gr, 0, 2, 1, REVN, NULL, 0),    /* Auto: on 1.8-4.5 MHz */
    TOG("Mixer gain red.", mix_gr),
    ROW("Freq correction", T_INT, 4, fcorr_hz, -20000, 20000, 1, NULL, "ppm", 0),
    ROW("PGA boost", T_ENUM, 1, pga_boost_off, 0, 1, 1, DCN, NULL, 0),  /* pga_boost_off 0 = on (+20 dB at the codec) */
};
static const row_t R_DISPLAY[] = {
    ROW("Brightness", T_INT, 1, bright_max, 1, 100, 1, NULL, "%", 0),   /* dims to 40 % of it (settings_dim_level) */
    ROW("Dim after", T_INT, 1, reduce_time, 0, 240, 5, NULL, "s", 0),
    ROW("Sleep after", T_INT, 1, sleep_time, 0, 240, 5, NULL, "s", 0),
    TOG("LCD sleep", lcd_sleep),
    ROW("Font", T_ENUM, 1, font, 0, GFX_FONT_COUNT - 1, 1, FONTN, NULL, 0),
    ROW("Theme", T_ENUM, 1, theme, 0, UI_NTHEMES - 1, 1, THEMEN, NULL, 0),   /* ui/theme.h */
};
static const char *const ENCN[]  = { "Half cycle", "Full cycle" };   /* enc_full: 2 or 4 edges per click (issue #23) */
static const row_t R_INPUT[] = {
    ROW("Touch filter", T_ENUM, 1, touch_filter, 0, 3, 1, TFN, NULL, 0),   /* ghost touches: a touch counts after 40/60/80 ms */
    ACTN("Touch calibration", ACT_TCAL),
    ROW("Haptic", T_ENUM, 1, haptic, 0, HAPTIC_COUNT - 1, 1, HAPN, NULL, 0),
    TOG("Knob 1 reverse", enc1_rev),
    TOG("Knob 2 reverse", enc2_rev),
    ROW("Knob detents", T_ENUM, 1, enc_full, 0, 1, 1, ENCN, NULL, 0),
};
static const row_t R_SPECTRUM[] = {
    ROW("Averaging", T_INT, 1, fft_ave, 0, 10, 1, NULL, "", 0),
    ROW("Range", T_INT, 1, fft_scale, 20, 120, 5, NULL, "dB", 0),
    ROW("Auto level", T_ENUM, 1, wtf_auto_off, 0, 1, 1, DCN, NULL, 0),  /* wtf_auto_off 0 = on */
    ROW("Colours", T_ENUM, 1, fft_color, 0, SPEC_NPAL - 1, 1, COLN, NULL, 0),
    ROW("Panorama share", T_INT, 1, pan_percent, 10, 90, 5, NULL, "%", 0),
    ROW("Waterfall delay", T_INT, 1, wtf_delay, 0, 10, 1, NULL, "", 0),
    ROW("Waterfall gain", T_INT, 1, wtf_gain, 0, 100, 5, NULL, "", 0),
    ROW("Waterfall gamma", T_INT, 1, wtf_gamma, 5, 20, 1, NULL, "", 0),   /* x10: 1.0 = linear */
    ROW("DC reject", T_ENUM, 1, dc_show, 0, 1, 1, DCN, NULL, 0),   /* dc_show 0 = on */
    ROW("Stations", T_ENUM, 1, stn_mode, 0, 2, 1, STNN, NULL, 0),  /* the EiBi schedule */
    TOG("Station knob", stn_jump),                                 /* the tuning knob: station to station */
    TOG("Sharp", spec_sharp),                                      /* 1 px trace, no softening, harder colours */
};
static const row_t R_DECODERS[] = {
    ROW("Min SNR", T_INT, 2, min_snr, -30, 30, 1, NULL, "dB", 0),
    ROW("RTTY baud", T_ENUM, 1, rtty_baud_i, 0, 3, 1, BAUDN, NULL, 0),
    ROW("RTTY shift", T_ENUM, 1, rtty_shift_i, 0, 5, 1, SHIFTN, NULL, 0),
    ROW("RTTY reverse", T_ENUM, 1, rtty_rev, 0, 2, 1, REVN, NULL, 0),
    ROW("ISM channel", T_ENUM, 1, ism_bw, 0, 2, 1, ISMBW, NULL, 0),
    ACTN("My locator", ACT_GRID),
    ROW("Map centre", T_ENUM, 1, map_centre, 0, 3, 1, MAPCN, NULL, 0),     /* the world spot map */
};
static const row_t R_SYSTEM[] = {
    ACTN("Set clock", ACT_CLOCK),
    ROW("Battery", T_ENUM, 1, vbat_low, 0, 1, 1, VBAT, NULL, 0),
    ROW("Audio output", T_ENUM, 1, out, 0, 2, 1, OUTN_LONG, NULL, 0),
    TOG("USB audio", usb_audio),
    ACTN("HW status", ACT_HW),
};
/* DSP */
static const row_t R_AGC[] = {
    ROW("AGC", T_ENUM, 1, agc_mode, 0, AGC_COUNT - 1, 1, AGCN, NULL, 0),
    ROW("AGC limit", T_INT, 1, agc_lim, 10, 100, 1, NULL, "%", 0),
    ROW("AGC max gain", T_INT, 1, agc_gain, 0, 100, 1, NULL, "dB", 0),
    ROW("Manual gain", T_INT, 2, man_gain, -60, 60, 1, NULL, "dB", 0),   /* the audio gain with AGC off */
    ROW("Voice comp", T_ENUM, 1, voice_comp, 0, 3, 1, VCN, NULL, 0),     /* NFM: louder walkie-talkie voices */
};
static const row_t R_NOISE[] = {
    TOG("Noise reduction", nr_on),
    ROW("NR type", T_ENUM, 1, nr_type, 0, COOEE_HN ? NR_TYPE_COUNT - 1 : 0, 1, NRT, NULL, 0),
    ROW("NR level", T_INT, 1, nr_thresh, 1, 10, 1, NULL, "", 0),
    TOG("Noise blanker", nb_on),
    ROW("NB threshold", T_INT, 1, nb_thresh, 1, 50, 1, NULL, "", 0),
    ROW("NB config", T_ENUM, 1, nb_config, 0, 5, 1, NBC, NULL, 0),
};
static const row_t R_SQUELCH[] = {
    TOG("Squelch", sql_on),
    ROW("Threshold", T_INT, 1, sql_thresh, 0, 100, 1, NULL, "", 0),
    TOG("Adaptive", asql_on),
};
static const row_t R_TONE[] = {
    TOG("Notch", notch_on),
    ROW("Notch freq", T_INT, 3, notch_hz, 100, 4000, 10, NULL, "Hz", 0),
    ROW("EQ", T_ENUM, 1, eq_type, 0, 8, 1, EQN, NULL, 0),
    TOG("WFM stereo", wfm_stereo),
    ROW("Auto notch", T_ENUM, 1, anf_mode, 0, 2, 1, ANFN, NULL, 0),        /* steady tones, heterodynes; not CW or WFM */
};

typedef struct { const char *name; const row_t *rows; int n; } cat_t;
#define CAT(nm, r) { nm, r, (int)(sizeof r / sizeof r[0]) }
static const cat_t C_SETUP[] = { CAT("Radio", R_RADIO), CAT("Display", R_DISPLAY), CAT("Spectrum", R_SPECTRUM),
                                 CAT("Decoders", R_DECODERS), CAT("System", R_SYSTEM), CAT("Input", R_INPUT), { "Credits", NULL, 0 } };
static const cat_t C_DSP[] = { CAT("AGC", R_AGC), CAT("Noise", R_NOISE), CAT("Squelch", R_SQUELCH), CAT("Tone", R_TONE) };
#define NCAT_SETUP ((int)(sizeof C_SETUP / sizeof C_SETUP[0]))
#define NCAT_DSP   ((int)(sizeof C_DSP / sizeof C_DSP[0]))
enum { CAT_RADIO, CAT_DISPLAY, CAT_SPECTRUM, CAT_DECODERS, CAT_SYSTEM, CAT_CREDITS };

/* list screens: categories at the left, rows (or the credits) at the right */
#define CAT_X    52
#define CAT_W    90
#define CAT_Y0   (CONT_Y + 4)
#define CAT_DY   32
#define CAT_H    30
#define LST_X    148
#define LST_W    276
#define LST_Y0   (CONT_Y + 2)
#define LST_DY   31

/* MENU > Credits: text in place of the rows (font_tiny, 38 characters a line; '#' a
 * heading in font_small, "" a gap). Longer than the pane: the tuning knob scrolls it
 * a line a detent, with a bar at the right. */
static const char *const CREDITS[] = {
    "#COOEE SDR",
    "Open firmware for the Malahit-DSP1",
    "by VK3TR. An independent project:",
    "not affiliated with or endorsed by",
    "the Malahit's designer.",
    "GPL v3 - github.com/VK3TR/Cooee.SDR",
    "",
    "#MALAHIT-DSP1",
    "Receiver and original firmware by",
    "Georgy, RX9CIM. This project would",
    "not be possible without his",
    "excellent design.",
    "malahiteam.com",
    "",
    "#OPEN-SOURCE CODE",
    "ft8_lib (MIT)",
    "KISS FFT (BSD), in ft8_lib",
    "TinyUSB (MIT)",
    "CMSIS, STM32H7 headers (Apache-2.0)",
    "wsprd, from WSJT-X (GPL v3)",
    "horusdemodlib (LGPL-2.1)",
    "DeepCW model (MIT)",
    "GALENA SDR, Selenium2106 (GPL v3)",
    "DejaVu fonts (Bitstream Vera)",
    "Natural Earth map (public domain)",
};
#define N_CREDITS ((int)(sizeof CREDITS / sizeof CREDITS[0]))
#define CRED_Y0   (CONT_Y + 2)
#define CRED_Y1   (CONT_Y + CONT_H - 2)
static int s_cred_top;                            /* first line shown */
static int cred_h(int i) { return CREDITS[i][0] == '#' ? font_small.h : !CREDITS[i][0] ? 4 : font_tiny.h; }
static int cred_max_top(void)                     /* the last top line that still fills the pane */
{
    int h = 0, i = N_CREDITS;
    while (i > 0 && h + cred_h(i - 1) <= CRED_Y1 - CRED_Y0) h += cred_h(--i);
    return i;
}
static void draw_credits(void)
{
    gfx_fill(LST_X, CONT_Y, LST_W, CONT_H, BG);
    int y = CRED_Y0, i = s_cred_top;
    for (; i < N_CREDITS && y + cred_h(i) <= CRED_Y1; y += cred_h(i++)) {
        const char *t = CREDITS[i];
        if (t[0] == '#') gfx_text(LST_X + 4, y, &font_small, t + 1, ACC, BG);
        else if (t[0]) gfx_text(LST_X + 4, y, &font_tiny, t, FG, BG);
    }
    int mt = cred_max_top();
    if (mt > 0) {                                     /* scroll bar */
        const int bx = LST_X + LST_W - 3, bh = CRED_Y1 - CRED_Y0;
        int th = bh * (N_CREDITS - mt) / N_CREDITS, ty = CRED_Y0 + (bh - th) * s_cred_top / mt;
        gfx_fill(bx, CRED_Y0, 3, bh, LINE2);
        gfx_fill(bx, ty, 3, th, ACC);
    }
}

static bool list_view(void) { return s_view == V_SETUP || s_view == V_DSP; }
static const cat_t *cats(int *n)
{
    if (s_view == V_DSP) { *n = NCAT_DSP; return C_DSP; }
    *n = NCAT_SETUP; return C_SETUP;
}
static int *cat_i(void) { return &s_cat[s_view == V_DSP]; }
static const cat_t *cur_cat(void) { int n; const cat_t *c = cats(&n); return &c[*cat_i() < n ? *cat_i() : 0]; }

static int32_t tget(const row_t *t)
{
    const uint8_t *p = (const uint8_t *)S + t->off;
    switch (t->sz) {
    case 1: return *p;
    case 2: return *(const int8_t *)p;
    case 3: { uint16_t v; memcpy(&v, p, 2); return v; }
    case 4: { int32_t v; memcpy(&v, p, 4); return v; }
    }
    return 0;
}
static void tset(const row_t *t, int32_t v)
{
    if (v < t->mn) v = t->mn;
    if (v > t->mx) v = t->mx;
    uint8_t *p = (uint8_t *)S + t->off;
    switch (t->sz) {
    case 1: *p = (uint8_t)v; break;
    case 2: *(int8_t *)p = (int8_t)v; break;
    case 3: { uint16_t u = (uint16_t)v; memcpy(p, &u, 2); break; }
    case 4: memcpy(p, &v, 4); break;
    }
    /* Range, Waterfall gain and gamma show "Auto" while Auto level is on: changing one
     * (knob or keypad) turns Auto level off, so the change shows */
    if (t->off == F(fft_scale) || t->off == F(wtf_gain) || t->off == F(wtf_gamma)) S->wtf_auto_off = 1;
}

static void row_value(const row_t *t, char *b, size_t n)
{
    int32_t v = t->kind == T_ACTION ? 0 : tget(t);
    switch (t->kind) {
    case T_TOGGLE: snprintf(b, n, "%s", v ? "On" : "Off"); break;
    case T_ENUM: snprintf(b, n, "%s", t->names[v]); break;
    case T_INT:
        if (t->unit && t->unit[0]) snprintf(b, n, "%ld %s", (long)v, t->unit); else snprintf(b, n, "%ld", (long)v);
        if ((t->off == F(reduce_time) || t->off == F(sleep_time)) && v == 0) snprintf(b, n, "Off");
        if (t->off == F(rf_gain) && v >= 60) snprintf(b, n, "AGC");
        if ((t->off == F(fft_scale) || t->off == F(wtf_gain) || t->off == F(wtf_gamma)) && !S->wtf_auto_off)
            snprintf(b, n, "Auto");
        if (t->off == F(wtf_gamma) && S->wtf_auto_off) snprintf(b, n, "%ld.%ld", (long)v / 10, (long)v % 10);
        if (t->off == F(fcorr_hz))       /* stored as Hz at 100 MHz = 0.01 ppm: shown as ppm */
            snprintf(b, n, "%s%ld.%02ld ppm", v < 0 ? "-" : "", (long)(v < 0 ? -v : v) / 100, (long)(v < 0 ? -v : v) % 100);
        break;
    case T_ACTION:
        if (t->act == ACT_GRID) snprintf(b, n, "%s >", S->qth[0] ? S->qth : "not set");
        else snprintf(b, n, ">");
        break;
    }
}

/* ---------------------------------------------------------------- list screens (MENU, DSP)
 * Categories in a column on the left, the category's settings as rows on the right. A
 * tap on a switch or a choice changes it; a tap on a number selects the row for the
 * volume knob. The tuning knob moves the selection. */

static void draw_cat(int i)
{
    int n; const cat_t *c = cats(&n);
    if (i < 0 || i >= n) return;
    bool on = i == *cat_i();
    int y = CAT_Y0 + i * CAT_DY;
    gfx_fill(CAT_X, y, CAT_W, CAT_H, on ? ACC_BG : BG);
    gfx_text(CAT_X + 6, y + (CAT_H - font_small.h) / 2, &font_small, c[i].name, on ? ACC : FG, on ? ACC_BG : BG);
}

/* A category with more rows than fit (LST_NVIS) pages: the first page shows LST_NVIS - 1 rows and a
 * "More" row, a later page a "Back" row first, then its rows (and "More" again if still more).
 * s_lst_top is the first row of the page shown. The tuning knob's selection turns the page too. */
#define LST_NVIS ((CONT_Y + CONT_H - LST_Y0) / LST_DY)
static int s_lst_top;
typedef struct { int top, first_slot, n; bool up, down; } lpage_t;
static lpage_t lst_page_at(int top, int n)       /* the page starting at row top */
{
    lpage_t p = { top, 0, 0, false, false };
    if (n <= LST_NVIS) { p.top = 0; p.n = n; return p; }
    p.up = top > 0; p.first_slot = p.up ? 1 : 0;
    int cap = LST_NVIS - p.first_slot;
    if (n - top > cap) { p.down = true; cap--; }
    p.n = n - top < cap ? n - top : cap;
    return p;
}
static int lst_top_for(int i, int n)              /* the first row of the page holding row i */
{
    int top = 0;
    for (;;) {
        lpage_t p = lst_page_at(top, n);
        if (i < p.top + p.n || !p.down) return p.top;
        top = p.top + p.n;
    }
}
static int lst_prev_top(int top, int n)           /* the page before the one at top */
{
    int t = 0, prev = 0;
    while (t < top) { prev = t; lpage_t p = lst_page_at(t, n); if (!p.down) break; t = p.top + p.n; }
    return prev;
}
static void draw_pager(int slot, bool down)       /* the "More" (next page) or "Back" row */
{
    int y = LST_Y0 + slot * LST_DY;
    gfx_fill(LST_X, y, LST_W, LST_DY - 1, BG);
    gfx_fill(LST_X, y + LST_DY - 1, LST_W, 1, LINE2);
    gfx_text(LST_X + 6, y + (LST_DY - 1 - font_small.h) / 2, &font_small, down ? "More" : "Back", ACC, BG);
    const int cx = LST_X + LST_W - 16, cy = y + (LST_DY - 1) / 2;   /* a triangle: down or up */
    for (int k = 0; k < 6; ++k) {
        int w = down ? 12 - 2 * k : 2 + 2 * k;
        gfx_fill(cx - w / 2, cy - 3 + k, w, 1, ACC);
    }
}

static void draw_row(int i)
{
    const cat_t *c = cur_cat();
    if (i < 0 || i >= c->n) return;
    const row_t *t = &c->rows[i];
    lpage_t pg = lst_page_at(s_lst_top, c->n);
    if (i < pg.top || i >= pg.top + pg.n) return;               /* not on this page */
    int y = LST_Y0 + (pg.first_slot + i - pg.top) * LST_DY;
    bool sel = i == s_sel;
    gfx_color_t bg = sel ? RAISE : BG;
    gfx_fill(LST_X, y, LST_W, LST_DY - 1, bg);
    gfx_fill(LST_X, y + LST_DY - 1, LST_W, 1, LINE2);
    gfx_text(LST_X + 6, y + (LST_DY - 1 - font_small.h) / 2, &font_small, t->label, FG, bg);
    int rx = LST_X + LST_W - 6;
    if (t->kind == T_TOGGLE) {                                    /* a switch */
        bool on = tget(t) != 0;
        int sx = rx - 30, sy = y + 8;
        gfx_fill(sx, sy, 30, 14, on ? ACC : LINE);
        gfx_fill(on ? sx + 18 : sx + 2, sy + 2, 10, 10, on ? ACC_DK : DIM);
        return;
    }
    char v[24]; row_value(t, v, sizeof v);
    gfx_color_t vc = sel ? ACC : FG;
    gfx_text(rx - small_w(v), y + (LST_DY - 1 - font_small.h) / 2, &font_small, v, vc, bg);
}

static void draw_list(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    gfx_fill(LST_X - 4, CONT_Y + 4, 1, CONT_H - 8, LINE2);
    int n; cats(&n);
    for (int i = 0; i < n; ++i) draw_cat(i);
    const cat_t *c = cur_cat();
    if (!c->rows) { draw_credits(); return; }         /* Credits */
    if (s_lst_top >= c->n) s_lst_top = 0;
    lpage_t pg = lst_page_at(s_lst_top, c->n);
    s_lst_top = pg.top;
    if (pg.up) draw_pager(0, false);
    for (int i = pg.top; i < pg.top + pg.n; ++i) draw_row(i);
    if (pg.down) draw_pager(pg.first_slot + pg.n, true);
}

static void list_select(int i)                   /* move the selection, redraw both rows */
{
    const cat_t *c = cur_cat();
    int top = lst_top_for(i, c->n);
    if (top != s_lst_top) { s_lst_top = top; s_sel = i; draw_list(); return; }   /* another page */
    int old = s_sel; s_sel = i;
    if (old != i) draw_row(old);
    draw_row(i);
}

static void go(view_t v);
static void kp_open(const row_t *t);
static void tcal_start(void);                      /* touch calibration (before ui_touch) */
static void draw_tcal(void);
static bool s_tc_full;
static ui_action_t tap_list(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    int n; cats(&n);
    if (x >= CAT_X && x < CAT_X + CAT_W) {
        int i = (y - CAT_Y0) / CAT_DY;
        if (y < CAT_Y0 || i >= n || (y - CAT_Y0) % CAT_DY >= CAT_H) return a;
        s_haptic = true;
        if (i != *cat_i()) { *cat_i() = i; s_sel = -1; s_cred_top = 0; s_lst_top = 0; s_content_dirty = true; }
        return a;
    }
    if (x < LST_X || x >= LST_X + LST_W || y < LST_Y0) return a;
    const cat_t *c = cur_cat();
    lpage_t pg = lst_page_at(s_lst_top, c->n);
    int slot = (y - LST_Y0) / LST_DY;
    if (slot >= LST_NVIS) return a;
    if (pg.up && slot == 0) {                                     /* Back: the page before */
        s_haptic = true; s_sel = -1; s_lst_top = lst_prev_top(pg.top, c->n); draw_list(); return a;
    }
    if (pg.down && slot == pg.first_slot + pg.n) {                /* More: the next page */
        s_haptic = true; s_sel = -1; s_lst_top = pg.top + pg.n; draw_list(); return a;
    }
    int i = pg.top + slot - pg.first_slot;
    if (slot < pg.first_slot || i >= pg.top + pg.n) return a;
    s_haptic = true;
    const row_t *t = &c->rows[i];
    switch (t->kind) {
    case T_TOGGLE: tset(t, !tget(t)); break;
    case T_ENUM: tset(t, tget(t) >= t->mx ? t->mn : tget(t) + 1); break;   /* steps, wraps */
    case T_ACTION:
        if (t->act == ACT_TCAL) { tcal_start(); return a; }
        go(t->act == ACT_CLOCK ? V_CLOCK : t->act == ACT_GRID ? V_GRID : V_HW);
        return a;
    case T_INT:
        if (i == s_sel) { kp_open(t); return a; }     /* a second tap: type the value */
        break;
    default: break;
    }
    list_select(i);
    return a;
}

/* ---------------------------------------------------------------- decoders */
static const char *const DECN[DEC_COUNT] = { "Off", "CW", "RTTY", "FT8", "FT4", "WSPR", "SONDE", "HORUS",
                                              "APRS", "AIS", "POCSAG", "SSTV", "MESH", "NAVTEX", "WEFAX", "M17", "ISM",
                                              "NCDXF", "WWV" };
static const char *const SONDEN[SONDE_COUNT] = { "RS41", "iMet-4", "C50" };
static const char *dec_label(int i)              /* a decoder button: CW shows its variant */
{
    if (i == DEC_CW && S->cw_deep) return "CW-DEEP";
    if (i == DEC_RTTY && S->rtty_deep) return "RTTY-DEEP";
    return DECN[i];
}
static const char *dec_name(void)                /* the decoder as shown: SONDE shows its type */
{
    if (S->decoder == DEC_SONDE && S->sonde_type < SONDE_COUNT) return SONDEN[S->sonde_type];
    return dec_label(S->decoder);
}

/* ---------------------------------------------------------------- grids of buttons
 * MODE, BAND, DECODE and the keypad: four columns between the rails. */
#define GB_W   89
#define GB_DX  95
#define GB_X(c) (52 + (c) * GB_DX)

/* ---------------------------------------------------------------- MODE
 * The seven modes and M17 (a tap chooses and goes back to the main screen; AM in AM
 * swaps its presets), then the tuning step (a tap chooses, stays): two rows of five.
 * M17 is NFM with the M17 receiver (its voice on the speaker): the settings keep it
 * as mode NFM and decoder M17, so the record does not change; another mode leaves it. */
#define MD_Y0   (CONT_Y + 22)
#define MD_H    46
#define MD_DY   52
#define ST_Y    (CONT_Y + 150)
#define ST_W    70
#define ST_DX   75
#define ST_H    36
#define ST_DY   42
#define ST_COLS 5
#define ST_X(i) (52 + ((i) % ST_COLS) * ST_DX)
#define ST_YI(i) (ST_Y + ((i) / ST_COLS) * ST_DY)
#define MT_M17 0xFF                               /* the M17 tile */
#define MD_TILES (DM_COUNT + 1)
static const uint8_t MODE_ORDER[MD_TILES] = { DM_USB, DM_LSB, DM_AM, DM_SAM, DM_CW, DM_NFM, DM_WFM, MT_M17 };
static bool mode_tile_on(int m) { return m == MT_M17 ? m17_on() : S->mode == m && !(m == DM_NFM && m17_on()); }
static const char *const STEPN[UI_NSTEPS] = { "10", "100", "500", "1k", "5k", "9k", "10k", "12.5k", "25k", "100k" };
static void mode_rect(int i, int *x, int *y) { *x = GB_X(i % 4); *y = MD_Y0 + (i / 4) * MD_DY; }
static void draw_mode(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    gfx_text(52, CONT_Y + 4, &font_tiny, "MODE", FG, BG);
    for (int i = 0; i < MD_TILES; ++i) {
        int x, y; mode_rect(i, &x, &y);
        int m = MODE_ORDER[i];
        button(x, y, GB_W, MD_H, &font_small, m == MT_M17 ? "M17" : mode_name_now(m), mode_tile_on(m));
    }
    gfx_text(52, ST_Y - 18, &font_tiny, "TUNING STEP (Hz)", FG, BG);
    for (int i = 0; i < UI_NSTEPS; ++i) button(ST_X(i), ST_YI(i), ST_W, ST_H, &font_small, STEPN[i], S->step_i == i);
}
static void to_main(void);
static ui_action_t tap_mode(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    for (int i = 0; i < MD_TILES; ++i) {
        int bx, by; mode_rect(i, &bx, &by);
        if (!in(x, y, bx, by, GB_W, MD_H)) continue;
        s_haptic = true;
        int m = MODE_ORDER[i];
        if (m == MT_M17) { S->mode = DM_NFM; S->decoder = DEC_M17; to_main(); return a; }
        if (S->decoder == DEC_M17) S->decoder = DEC_OFF;               /* another mode leaves M17 */
        if (m == DM_AM && S->mode == DM_AM) settings_am_toggle(S);   /* AM <-> AM BC */
        if (m == DM_SAM && S->mode == DM_SAM) S->sam_sb = (uint8_t)((S->sam_sb + 1) % 3);   /* SAM -> SAM-U -> SAM-L */
        S->mode = (uint8_t)m;
        to_main();
        return a;
    }
    for (int i = 0; i < UI_NSTEPS; ++i) {
        if (!in(x, y, ST_X(i), ST_YI(i), ST_W, ST_H)) continue;
        s_haptic = true;
        S->step_i = (uint8_t)i;
        s_content_dirty = true;
        return a;
    }
    return a;
}

/* ---------------------------------------------------------------- BAND
 * Tabs: AMATEUR and BROADCAST (a tap tunes to the band and goes back to the main
 * screen), MEMORIES (a tap recalls, a long press stores; the tuning knob pages). */
typedef struct { const char *name, *range; uint32_t hz, lo, hi; uint8_t mode; } bandbtn_t;
static const bandbtn_t B_HAM[] = {
    { "160 m", "1.800-1.875",   1840000u,    1800000u,    1875000u, DM_LSB },
    { "80 m",  "3.500-3.800",   3600000u,    3500000u,    3800000u, DM_LSB },
    { "60 m",  "5.351-5.367",   5357000u,    5351500u,    5366500u, DM_USB },
    { "40 m",  "7.000-7.300",   7100000u,    7000000u,    7300000u, DM_LSB },
    { "30 m",  "10.10-10.15",  10120000u,   10100000u,   10150000u, DM_USB },
    { "20 m",  "14.00-14.35",  14200000u,   14000000u,   14350000u, DM_USB },
    { "17 m",  "18.07-18.17",  18130000u,   18068000u,   18168000u, DM_USB },
    { "15 m",  "21.00-21.45",  21250000u,   21000000u,   21450000u, DM_USB },
    { "12 m",  "24.89-24.99",  24940000u,   24890000u,   24990000u, DM_USB },
    { "10 m",  "28.0-29.7",    28500000u,   28000000u,   29700000u, DM_USB },
    { "6 m",   "50-54",        50150000u,   50000000u,   54000000u, DM_USB },
    { "2 m",   "144-148",     146500000u,  144000000u,  148000000u, DM_NFM },
    { "70 cm", "420-450",     439000000u,  420000000u,  450000000u, DM_NFM },
    { "23 cm", "1240-1300",  1296200000u, 1240000000u, 1300000000u, DM_USB },
};
static const bandbtn_t B_BC[] = {
    { "MW",    "0.53-1.70",      774000u,     530000u,    1700000u, DM_AM },
    { "120 m", "2.30-2.50",     2400000u,    2300000u,    2500000u, DM_AM },
    { "90 m",  "3.20-3.40",     3300000u,    3200000u,    3400000u, DM_AM },
    { "75 m",  "3.90-4.00",     3950000u,    3900000u,    4000000u, DM_AM },
    { "60 m",  "4.75-5.06",     4900000u,    4750000u,    5060000u, DM_AM },
    { "49 m",  "5.90-6.20",     6000000u,    5900000u,    6200000u, DM_AM },
    { "41 m",  "7.20-7.45",     7300000u,    7200000u,    7450000u, DM_AM },
    { "31 m",  "9.40-9.90",     9600000u,    9400000u,    9900000u, DM_AM },
    { "25 m",  "11.6-12.1",    11800000u,   11600000u,   12100000u, DM_AM },
    { "22 m",  "13.57-13.87",  13700000u,   13570000u,   13870000u, DM_AM },
    { "19 m",  "15.1-15.8",    15400000u,   15100000u,   15800000u, DM_AM },
    { "16 m",  "17.48-17.9",   17700000u,   17480000u,   17900000u, DM_AM },
    { "13 m",  "21.45-21.85",  21600000u,   21450000u,   21850000u, DM_AM },
    { "11 m",  "25.67-26.1",   25800000u,   25670000u,   26100000u, DM_AM },
    { "FM",    "87.5-108",     98100000u,   87500000u,  108000000u, DM_WFM },
    { "Air",   "118-137",     128000000u,  118000000u,  137000000u, DM_AM },
};
#define N_HAM ((int)(sizeof B_HAM / sizeof B_HAM[0]))
#define N_BC  ((int)(sizeof B_BC / sizeof B_BC[0]))
#define MEM_PER_PAGE 16
#define MEM_PAGES ((SET_NMEM + MEM_PER_PAGE - 1) / MEM_PER_PAGE)
#define TAB_Y   (CONT_Y + 4)
#define TAB_H   22
#define TAB_W   122
#define BB_Y0   (CONT_Y + 34)
#define BB_H    44
#define BB_DY   50
static void band_rect(int i, int *x, int *y) { *x = GB_X(i % 4); *y = BB_Y0 + (i / 4) * BB_DY; }
static int band_cells(void) { return s_band_tab == 0 ? N_HAM : s_band_tab == 1 ? N_BC : MEM_PER_PAGE; }

static void draw_band_cell(int i)
{
    int x, y; band_rect(i, &x, &y);
    if (s_band_tab < 2) {
        const bandbtn_t *b = s_band_tab ? &B_BC[i] : &B_HAM[i];
        bool on = S->freq_hz >= b->lo && S->freq_hz <= b->hi;
        gfx_color_t bg = on ? ACC_BG : SURF;
        gfx_fill(x, y, GB_W, BB_H, bg); gfx_rect(x, y, GB_W, BB_H, on ? ACC : LINE);
        gfx_text(x + 6, y + 4, &font_small, b->name, on ? ACC : FG, bg);
        gfx_text(x + 6, y + 25, &font_tiny, b->range, FG, bg);
        return;
    }
    int cell = s_band_page * MEM_PER_PAGE + i;
    if (cell >= (int)SET_NMEM) { gfx_fill(x, y, GB_W, BB_H, BG); return; }
    const mem_cell_t *m = settings_mem(S, (unsigned)cell);
    bool on = m->used && m->freq_hz == S->freq_hz;
    gfx_color_t bg = on ? ACC_BG : SURF;
    gfx_fill(x, y, GB_W, BB_H, bg); gfx_rect(x, y, GB_W, BB_H, on ? ACC : LINE);
    char l[16], v[24];
    snprintf(l, sizeof l, "M%d", cell + 1);
    gfx_text(x + 6, y + 4, &font_tiny, l, on ? ACC : FG, bg);
    if (m->used) {
        const char *mn = ui_mode_name(m->mode);
        gfx_text(x + GB_W - 6 - tiny_w(mn), y + 4, &font_tiny, mn, FG, bg);
        snprintf(v, sizeof v, "%lu.%03lu", (unsigned long)(m->freq_hz / 1000000u), (unsigned long)(m->freq_hz / 1000u % 1000u));
    } else snprintf(v, sizeof v, "---");
    gfx_text(x + 6, y + 21, &font_small, v, m->used ? FG : FG, bg);
}

static void draw_band(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    gfx_fill(52, TAB_Y, 3 * TAB_W + 6, TAB_H, SURF);
    for (int t = 0; t < 3; ++t) {
        char l[24];
        if (t < 2) snprintf(l, sizeof l, "%s", t ? "BROADCAST" : "AMATEUR");
        else snprintf(l, sizeof l, "MEMORIES %d/%d", s_band_page + 1, (int)MEM_PAGES);
        bool on = t == s_band_tab;
        int x = 52 + t * (TAB_W + 3);
        gfx_fill(x + 2, TAB_Y + 2, TAB_W - 4, TAB_H - 4, on ? LINE : SURF);
        gfx_text(x + (TAB_W - tiny_w(l)) / 2, TAB_Y + (TAB_H - font_tiny.h) / 2, &font_tiny, l, on ? FG : FG, on ? LINE : SURF);
    }
    for (int i = 0; i < band_cells(); ++i) draw_band_cell(i);
}

static int hit_band(int x, int y)
{
    for (int i = 0; i < band_cells(); ++i) { int bx, by; band_rect(i, &bx, &by); if (in(x, y, bx, by, GB_W, BB_H)) return i; }
    return -1;
}

static ui_action_t tap_band(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (y >= TAB_Y && y < TAB_Y + TAB_H && x >= 52 && x < 52 + 3 * (TAB_W + 3)) {
        int t = (x - 52) / (TAB_W + 3);
        s_haptic = true;
        if (t == 2 && s_band_tab == 2) s_band_page = (s_band_page + 1) % (int)MEM_PAGES;   /* MEMORIES again: next page */
        s_band_tab = t; s_content_dirty = true;
        return a;
    }
    int i = hit_band(x, y);
    if (i < 0) return a;
    s_haptic = true;
    if (s_band_tab < 2) {
        const bandbtn_t *b = s_band_tab ? &B_BC[i] : &B_HAM[i];
        if (b->mode == DM_AM && S->mode != DM_AM && !S->am_bc && s_band_tab == 1) settings_am_toggle(S);   /* broadcast: AM BC */
        S->freq_hz = b->hz; S->mode = b->mode;
        uint32_t hz; uint8_t md = S->mode;                       /* a decoder on: its standard frequency in the band */
        if (S->decoder != DEC_OFF && band_plan_snap(S->decoder, b->hz, &hz, &md)) { S->freq_hz = hz; S->mode = md; }
        to_main();
        return a;
    }
    int cell = s_band_page * MEM_PER_PAGE + i;
    if (cell < (int)SET_NMEM && settings_mem(S, (unsigned)cell)->used) { a.kind = UIA_RECALL_MEM; a.arg = cell; to_main(); }
    return a;
}

/* the signal monitor's scan range (MONITOR screen below; FROM and TO are set on the keypad) */
static uint8_t s_scan;                           /* UI_SCAN_OFF / RUN / LISTEN */
static uint32_t s_scan_from, s_scan_to;          /* Hz; 0: not set yet (the dial -+1 MHz) */
#define SCAN_MAX_HZ 30000000u                    /* the widest range (VK3TR) */
enum { MS_FROM, MS_TO, MS_SCAN, MS_END, MS_N };
static const int MS_X[MS_N] = { 52, 166, 300, 366 }, MS_W[MS_N] = { 92, 92, 62, 56 };
static void scan_range_fix(int moved)            /* FROM < TO, at most SCAN_MAX_HZ apart; `moved` (MS_FROM/TO) stays */
{
    uint32_t a = s_scan_from, b = s_scan_to;
    if (moved == MS_FROM) {
        if (b <= a) b = a + 2000000u;
        if (b - a > SCAN_MAX_HZ) b = a + SCAN_MAX_HZ;
        if (b > SET_FREQ_MAX_HZ) b = SET_FREQ_MAX_HZ;
    } else {
        if (a >= b) a = b > SET_FREQ_MIN_HZ + 2000000u ? b - 2000000u : SET_FREQ_MIN_HZ;
        if (b - a > SCAN_MAX_HZ) a = b - SCAN_MAX_HZ;
    }
    s_scan_from = a; s_scan_to = b;
}

/* ---------------------------------------------------------------- keypad */
static const char *const KEYS[16] = { "1", "2", "3", "MHz", "4", "5", "6", "kHz", "7", "8", "9", "CLR", ".", "0", "<", "X" };
/* A second tap on a selected number row in MENU or DSP opens the keypad for that row's
 * value: MHz becomes OK, kHz the sign. s_kp_row is the row (NULL: a frequency), and the
 * list to go back to is remembered. Rows shown with decimals (Freq correction in ppm,
 * Waterfall gamma) take them; the value is clamped to the row's range. */
static const row_t *s_kp_row;
static int s_kp_scan;                          /* the keypad is for the monitor's scan FROM (1) or TO (2); 0: not */
static view_t s_kp_view;
static int    s_kp_sel, s_kp_top;
static int32_t kp_scale(const row_t *t)        /* stored units per shown unit */
{
    if (t->off == F(fcorr_hz)) return 100;
    if (t->off == F(wtf_gamma)) return 10;
    return 1;
}
static const char *key_label(int i)
{
    if (s_kp_row && i == 3) return "OK";
    if (s_kp_row && i == 7) return "+/-";
    return KEYS[i];
}
#define KP_Y0  (CONT_Y + 26)
#define KP_H   46
#define KP_DY  52
static void key_rect(int i, int *x, int *y) { *x = GB_X(i % 4); *y = KP_Y0 + (i / 4) * KP_DY; }
static void draw_keys_line(void)
{
    char t[64];
    if (s_kp_row) snprintf(t, sizeof t, "%s: %s_ %s", s_kp_row->label, s_keys, s_kp_row->unit ? s_kp_row->unit : "");
    else if (s_kp_scan) snprintf(t, sizeof t, "Scan %s: %s_", s_kp_scan == 1 ? "from" : "to", s_keys);
    else snprintf(t, sizeof t, "Frequency: %s_", s_keys);
    gfx_fill(CX, CONT_Y + 2, CW, font_small.h + 2, BG);
    gfx_text(52, CONT_Y + 3, &font_small, t, FG, BG);
}
static void draw_keypad(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    draw_keys_line();
    for (int i = 0; i < 16; ++i) {
        int x, y; key_rect(i, &x, &y);
        gfx_fill(x, y, GB_W, KP_H, SURF); gfx_rect(x, y, GB_W, KP_H, LINE);
        gfx_text(x + (GB_W - gfx_text_width(&font_med, key_label(i))) / 2, y + (KP_H - font_med.h) / 2, &font_med, key_label(i),
                 (i % 4 == 3) ? ACC : FG, SURF);
    }
}

/* ---------------------------------------------------------------- decoder choice
 * DECODE: one button per decoder, a tap selects and goes back to the main screen;
 * the volume knob steps through. SONDE opens the radiosonde screen (V_SONDE), MONITOR the
 * signal monitor (V_MONITOR, in the last place: not a decoder, the knob skips it). The CW
 * and RTTY buttons toggle (only with COOEE_NN, the retired NN=1 build): a tap on CW while CW is
 * the decoder swaps CW and CW-DEEP (the DeepCW neural decoder), on RTTY while RTTY is
 * the decoder RTTY and RTTY-DEEP (our neural RTTY model); otherwise they select it as
 * it was last. */
#define DB_Y0  (CONT_Y + 22)
#define DB_H   40
#define DB_DY  46                                 /* five rows of four */
static void dec_rect(int i, int *x, int *y) { *x = GB_X(i % 4); *y = DB_Y0 + (i / 4) * DB_DY; }
/* the buttons in screen order (HORUS is on the SONDE screen; M17 is on the MODE screen) */
static const uint8_t DEC_SLOT[] = { DEC_OFF, DEC_CW, DEC_RTTY, DEC_FT8, DEC_FT4, DEC_WSPR, DEC_SONDE, DEC_APRS,
                                    DEC_AIS, DEC_POCSAG, DEC_SSTV, DEC_MESH, DEC_NAVTEX, DEC_WEFAX, DEC_ISM,
                                    DEC_NCDXF, DEC_WWV };
#define NSLOT ((int)(sizeof DEC_SLOT / sizeof DEC_SLOT[0]))
static int slot_of(int dec)                      /* HORUS: the SONDE button; M17: none (-1) */
{
    if (dec == DEC_HORUS) dec = DEC_SONDE;
    for (int i = 0; i < NSLOT; ++i) if (DEC_SLOT[i] == dec) return i;
    return -1;
}
static void draw_decbtn(int slot)
{
    int x, y; dec_rect(slot, &x, &y);
    int d = DEC_SLOT[slot];
    button(x, y, GB_W, DB_H, &font_small, d == DEC_SONDE ? "SONDE >" : dec_label(d), slot_of(S->decoder) == slot);
}
#define MON_SLOT 19                               /* MONITOR: bottom right */
static bool s_mon_on;
static void draw_decoders(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    gfx_text(52, CONT_Y + 4, &font_tiny, "DECODER", FG, BG);
    for (int i = 0; i < NSLOT; ++i) draw_decbtn(i);
    int x, y; dec_rect(MON_SLOT, &x, &y);
    button(x, y, GB_W, DB_H, &font_small, "MONITOR >", s_mon_on);
}

/* SONDE screen: the radiosonde types and HORUS (amateur balloons), one button each in
 * a row, a line about each below; Back returns to the decoder screen. A tap selects
 * (SONDE with that type, or HORUS) and goes back to the main screen. */
#define SB_HORUS   SONDE_COUNT
#define SONDE_BACK (SONDE_COUNT + 1)
#define SN_W  70
#define SN_DX 76
static void sonde_rect(int i, int *x, int *y) { *x = 52 + i * SN_DX; *y = CONT_Y + 22; }
static bool sonde_on(int i)
{
    if (i == SB_HORUS) return S->decoder == DEC_HORUS;
    return i < SONDE_COUNT && S->decoder == DEC_SONDE && S->sonde_type == i;
}
static void draw_sondebtn(int i)
{
    int x, y; sonde_rect(i, &x, &y);
    button(x, y, SN_W, DB_H, &font_small, i == SONDE_BACK ? "Back" : i == SB_HORUS ? "HORUS" : SONDEN[i], sonde_on(i));
}
static void draw_sondes(void)
{
    static const char *const D[SONDE_COUNT + 1] = {
        "RS41    Vaisala, GFSK 4800 Bd, 400-406 MHz",
        "iMet-4  InterMet, AFSK 1200 Bd, 400-406 MHz",
        "C50     Meteolabor SRS-C50, AFSK 2400 Bd",
        "HORUS   amateur balloons: v1/v2, RTTY (USB)",
    };
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    gfx_text(52, CONT_Y + 4, &font_tiny, "RADIOSONDE", FG, BG);
    for (int i = 0; i <= SONDE_BACK; ++i) draw_sondebtn(i);
    for (int i = 0; i <= SONDE_COUNT; ++i) gfx_text(52, CONT_Y + 84 + i * 20, &font_tiny, D[i], FG, BG);
    gfx_text(52, CONT_Y + 84 + (SONDE_COUNT + 1) * 20 + 8, &font_tiny, "With a fix: a QR code of the position.", FG, BG);
}

/* MONITOR screen (DECODE > MONITOR >): the signals the panorama has shown (ui/sigmon.c), in
 * whatever view it is in (x1 to WIDE x8; not while the audio scope shows), each with its
 * bandwidth, its best level over the noise floor, how long it has been on, when it was last
 * heard, and LIVE / BURST / HEARD. Opening the screen starts nothing: SCAN starts a sweep of
 * the range, START the monitor of the spectrum as shown (VK3TR: wait for the user). Back leaves
 * it running (the main screen's MON chip: live signals, a tap opens this screen); STOP ends it.
 * While it runs the decoders are off (the choice is kept): the application takes its 256
 * rows (8 KB) from the heap, where FT8 needs nearly all of it.
 * A tap on a row tunes there in the mode the signal looks like (sigmon_class: AM, USB, LSB,
 * CW, NFM, WFM; where in the signal by the mode, as a tap on the spectrum does), a long press pins it (kept, listed first, not cleared). Tuning knob: pages. SORT:
 * frequency, level, time on, last heard. THR: the threshold over the floor, 10/15/20 dB.
 * CLEAR: all but the pinned. The table is redrawn twice a second. Not saved: it starts empty
 * after a power-off.
 * SCAN: the application sweeps FROM..TO (at most 30 MHz wide; a tap on either opens the
 * keypad) 120 kHz at a time and gives the monitor each step; the audio is muted and the
 * spectrum stands still. A tap on a row tunes the dial there and the scan goes on; LISTEN
 * stops the sweep at the dial, with audio, and holds the table as it was; RESUME
 * sweeps again; END stops the scan. A scan starts with the spectrum at x1 if it was WIDE
 * (LISTEN would otherwise be silent: the wide views mute the audio).
 * SPUR: the rows shown (not the pinned) are the radio's own signals: remembered (sigmon spurs,
 * at most SIGMON_SPUR_CAP, saved in the FRAM by the application: app/spurs.h) and taken off the
 * table; the monitor lists nothing there again. Meant with a 50 ohm load on the antenna socket
 * and a scan of the range. SPUR held: forget them all. The button is lit while spurs are kept. */
__attribute__((section(".d2_ram"))) static sigmon_t s_mon;   /* D2: DTCM is full (CPU only, so D2 is fine); the rows
                                                              * are on the heap while it runs (ui_mon_attach) */
static const uint8_t MON_THR[] = { 10, 15, 20 };
static const char *const MON_SORTN[SM_SORTS] = { "BY kHz", "BY dB", "BY ON", "BY LAST" };
static uint8_t s_mon_sort, s_mon_thr, s_mon_page;
static int s_mon_sel = -1;                       /* the entry last tuned to */
__attribute__((section(".d2_ram"))) static uint8_t s_mon_ix[SIGMON_CAP];   /* the rows as last drawn (taps use these) */
static int s_mon_n;
static uint32_t s_mon_drawn;
#define MON_SY     (CONT_Y + 18)                 /* the scan line: FROM, TO, SCAN, END */
#define MON_SH     26
#define MON_ROWS   7
#define MON_HDR_Y  (CONT_Y + 50)
#define MON_Y0     (CONT_Y + 68)
#define MON_DY     21
#define MON_BY     (MON_Y0 + MON_ROWS * MON_DY + 4)   /* buttons: 283 .. 319 */
#define MON_BH     36
enum { MB_SORT, MB_THR, MB_CLEAR, MB_SPUR, MB_STOP, MB_BACK, MB_N };
static const int MB_X[MB_N] = { 52, 123, 188, 251, 310, 373 }, MB_W[MB_N] = { 66, 60, 58, 54, 58, 52 };   /* to x 425 */
static sigmon_spur_t s_spur[SIGMON_SPUR_CAP];    /* the radio's own signals (SPUR); DTCM, 480 bytes */
static int s_nspur;
static void scan_range_default(void)             /* the dial -+1 MHz, inside the dial's range */
{
    if (s_scan_to) return;
    s_scan_from = S->freq_hz > SET_FREQ_MIN_HZ + 1000000u ? S->freq_hz - 1000000u : SET_FREQ_MIN_HZ;
    s_scan_to = s_scan_from + 2000000u;
}
static void mon_start(void)
{
    if (s_mon_on) return;
    sigmon_set_look(&s_mon, 0);
    sigmon_init(&s_mon, MON_THR[s_mon_thr]);     /* the rows (if still attached) are kept, cleared */
    s_mon_on = true; s_mon_sel = -1; s_mon_page = 0;
    scan_range_default();
}
static void mon_stop(void) { s_mon_on = false; s_mon_n = 0; s_scan = UI_SCAN_OFF; sigmon_set_look(&s_mon, 0); }
/* LISTEN holds the table (VK3TR): no frames go in, and it is read at the time LISTEN was pressed
 * (mon_now), so the states and Seen stand still; leaving LISTEN moves its times on by the pause,
 * and the scan carries on as if it had not stopped. The sweep time is kept meanwhile. */
static uint32_t s_scan_hold;                     /* when LISTEN was pressed */
static uint32_t mon_now(void) { return s_scan == UI_SCAN_LISTEN ? s_scan_hold : ST->now_ms; }
static void scan_set(int st)
{
    if (st != UI_SCAN_OFF) {
        mon_start();
        if (s_scan == UI_SCAN_OFF && zoom_wide(S->zoom)) S->zoom = 1;
    }
    if (st == UI_SCAN_LISTEN && s_scan != UI_SCAN_LISTEN) s_scan_hold = ST->now_ms;
    if (st != UI_SCAN_LISTEN && s_scan == UI_SCAN_LISTEN) sigmon_shift(&s_mon, ST->now_ms - s_scan_hold);
    s_scan = (uint8_t)st;
    if (st == UI_SCAN_OFF) sigmon_set_look(&s_mon, 0);
}
static void mhz_text(char *t, int n, uint32_t hz) { snprintf(t, (size_t)n, "%.3f", hz / 1e6); }
static void draw_scan_line(void)
{
    char t[16];
    gfx_fill(CX, MON_SY, CW, MON_SH, BG);
    mhz_text(t, sizeof t, s_scan_from); button(MS_X[MS_FROM], MON_SY, MS_W[MS_FROM], MON_SH, &font_small, t, false);
    gfx_text(MS_X[MS_FROM] + MS_W[MS_FROM] + 8, MON_SY + (MON_SH - font_small.h) / 2, &font_small, "-", DIM, BG);
    mhz_text(t, sizeof t, s_scan_to); button(MS_X[MS_TO], MON_SY, MS_W[MS_TO], MON_SH, &font_small, t, false);
    gfx_text(MS_X[MS_TO] + MS_W[MS_TO] + 4, MON_SY + (MON_SH - font_tiny.h) / 2, &font_tiny, "MHz", DIM, BG);
    button(MS_X[MS_SCAN], MON_SY, MS_W[MS_SCAN], MON_SH, &font_small,
           s_scan == UI_SCAN_RUN ? "LISTEN" : s_scan == UI_SCAN_LISTEN ? "RESUME" : "SCAN", s_scan == UI_SCAN_RUN);
    if (s_scan != UI_SCAN_OFF) button(MS_X[MS_END], MON_SY, MS_W[MS_END], MON_SH, &font_small, "END", false);
}
static void draw_mon_btn(int i)
{
    char t[12];
    switch (i) {
    case MB_SORT:  snprintf(t, sizeof t, "%s", MON_SORTN[s_mon_sort]); break;
    case MB_THR:   snprintf(t, sizeof t, "THR %d", MON_THR[s_mon_thr]); break;
    case MB_CLEAR: snprintf(t, sizeof t, "CLEAR"); break;
    case MB_SPUR:  snprintf(t, sizeof t, "SPUR"); break;
    case MB_STOP:  snprintf(t, sizeof t, s_mon_on ? "STOP" : "START"); break;
    default:       snprintf(t, sizeof t, "Back"); break;
    }
    button(MB_X[i], MON_BY, MB_W[i], MON_BH, &font_small, t, (i == MB_STOP && !s_mon_on) || (i == MB_SPUR && s_nspur > 0));
}
static void draw_mon_table(void)
{
    const uint32_t now = mon_now();
    char t[72];
    int live = 0;
    s_mon_n = s_mon_on ? sigmon_list(&s_mon, (sigmon_sort_t)s_mon_sort, now, s_mon_ix, SIGMON_CAP) : 0;
    if (s_mon_on) sigmon_count(&s_mon, now, &live);
    const int pages = s_mon_n ? (s_mon_n + MON_ROWS - 1) / MON_ROWS : 1;
    if (s_mon_page >= pages) s_mon_page = (uint8_t)(pages - 1);
    if (!s_mon_on) snprintf(t, sizeof t, "MONITOR  off: tap SCAN or START");
    else if (s_mon_on && !s_mon.cap) snprintf(t, sizeof t, "MONITOR  no memory for the table");
    else if (s_scan == UI_SCAN_RUN && ST->scan_sweep_ms)
        snprintf(t, sizeof t, "SCAN  %d signals, %d live   sweep %.1f s", s_mon_n, live, ST->scan_sweep_ms / 1000.0);
    else if (s_scan == UI_SCAN_RUN) snprintf(t, sizeof t, "SCAN  %d signals, %d live   first sweep", s_mon_n, live);
    else if (s_scan != UI_SCAN_LISTEN && (!s_mon.last_ms || now - s_mon.last_ms > 2000u))
        snprintf(t, sizeof t, "MONITOR  %d signals  paused%s", s_mon_n, ST->audio_scope ? " (audio scope)" : "");
    else if (s_scan == UI_SCAN_LISTEN) snprintf(t, sizeof t, "LISTEN  %d signals, %d live   table held", s_mon_n, live);
    else snprintf(t, sizeof t, "MONITOR  %d signals, %d live   floor %.0f dBm", s_mon_n, live, (double)s_mon.floor_db);
    char pg[24]; snprintf(pg, sizeof pg, "%d/%d", s_mon_page + 1, pages);
    const int tw = tiny_w(t), pw = tiny_w(pg);                  /* drawn over, not cleared first: no flicker */
    gfx_text(52, CONT_Y + 4, &font_tiny, t, FG, BG);
    gfx_fill(52 + tw, CONT_Y + 4, CX1 - 4 - pw - 52 - tw, font_tiny.h, BG);
    gfx_text(CX1 - 4 - pw, CONT_Y + 4, &font_tiny, pg, DIM, BG);
    for (int r = 0; r < MON_ROWS; ++r) {
        const int k = s_mon_page * MON_ROWS + r, y = MON_Y0 + r * MON_DY;
        if (k >= s_mon_n) {
            gfx_fill(CX, y, CW, MON_DY, BG);
            if (k == 0) gfx_text(52, y + 1, &font_small, s_mon_on ? "  (no signals yet)" : "", DIM, BG);
            continue;
        }
        const int i = s_mon_ix[k];
        sigmon_line(&s_mon, i, now, t, sizeof t);
        const sigmon_state_t st = sigmon_state(&s_mon, i, now);
        gfx_color_t fg = st == SM_LIVE ? FG : st == SM_BURST ? AMBER : DIM, bg = BG;
        if (i == s_mon_sel) { fg = ACC; bg = ACC_BG; }
        gfx_fill(CX, y, 4, MON_DY, bg);
        gfx_text(52, y + 1, &font_small, t, fg, bg);             /* the line is always SIGMON_LINE wide */
        gfx_fill(52 + SIGMON_LINE * font_small.w, y, CX1 - 52 - SIGMON_LINE * font_small.w, MON_DY, bg);
        gfx_fill(52, y + 1 + font_small.h, SIGMON_LINE * font_small.w, MON_DY - 1 - font_small.h, bg);
        gfx_fill(52, y, SIGMON_LINE * font_small.w, 1, bg);
    }
    s_mon_drawn = now;
}
static void draw_monitor(void)
{
    char h[64];
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    draw_scan_line();
    sigmon_header(h, sizeof h);
    gfx_text(52, MON_HDR_Y, &font_small, h, DIM, BG);
    gfx_fill(52, MON_HDR_Y + font_small.h + 1, SIGMON_LINE * font_small.w, 1, LINE);
    draw_mon_table();
    for (int i = 0; i < MB_N; ++i) draw_mon_btn(i);
}
/* tune to an entry: first the mode it looks like (sigmon_class; SSB: LSB below 10 MHz, USB above,
 * as the bands use it; CAR and ? keep the mode), then where in it by the mode (as tune_tap): CW the
 * tone at the filter's centre pitch; USB/LSB the voice's edge at the filter's low edge (the edges
 * are within half a column); NFM the peak, nearest 250 Hz; WFM the middle, AM/SAM the carrier,
 * nearest kHz */
static void mon_tune(int i)
{
    const sigmon_ent_t *e = &s_mon.e[i];
    switch (sigmon_class(&s_mon, i)) {
    case SC_AM:  if (S->mode != DM_SAM) S->mode = DM_AM; break;   /* SAM is AM too: kept */
    case SC_USB: S->mode = DM_USB; break;
    case SC_LSB: S->mode = DM_LSB; break;
    case SC_SSB: S->mode = e->hz < 10000000u ? DM_LSB : DM_USB; break;
    case SC_CW:  S->mode = DM_CW; break;
    case SC_NFM: S->mode = DM_NFM; break;
    case SC_WFM: S->mode = DM_WFM; break;
    default: break;
    }
    const int m = S->mode;
    const double half = 0.5 * s_mon.hpc, low = S->bw_lo[m] > 300 ? S->bw_lo[m] : 300;
    double f = e->hz, grid = 1000;
    switch (m) {
    case DM_CW:  f -= 0.5 * (S->bw_lo[m] + S->bw_hi[m]); grid = 10; break;
    case DM_USB: f = e->lo_hz + half - low; grid = 50; break;
    case DM_LSB: f = e->hi_hz - half + low; grid = 50; break;
    case DM_NFM: grid = 250; break;
    case DM_WFM: f = 0.5 * ((double)e->lo_hz + e->hi_hz); break;
    default: break;
    }
    if (f >= SET_FREQ_MIN_HZ && f <= SET_FREQ_MAX_HZ) S->freq_hz = (uint32_t)(f / grid + 0.5) * (uint32_t)grid;
}
static int mon_row_at(int x, int y)              /* the entry at a point of the table, -1 none */
{
    if (x < CX || x >= CX1 || y < MON_Y0 || y >= MON_Y0 + MON_ROWS * MON_DY) return -1;
    const int k = s_mon_page * MON_ROWS + (y - MON_Y0) / MON_DY;
    return k < s_mon_n ? s_mon_ix[k] : -1;
}
/* SPUR: the rows shown become spurs, off the table; true when the list changed (to be saved) */
static bool mon_spur_mark(void)
{
    if (!s_mon_on || !sigmon_spurs_add(&s_mon, mon_now(), s_spur, &s_nspur, SIGMON_SPUR_CAP)) return false;
    sigmon_set_spurs(&s_mon, s_spur, s_nspur);
    sigmon_clear(&s_mon); s_mon_sel = -1; s_mon_page = 0;
    return true;
}
static bool mon_spur_forget(void)
{
    if (!s_nspur) return false;
    s_nspur = 0;
    sigmon_set_spurs(&s_mon, s_spur, 0);
    return true;
}
static ui_action_t tap_monitor(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    const int i = mon_row_at(x, y);
    if (i >= 0) { s_haptic = true; mon_tune(i); s_mon_sel = i; draw_mon_table(); return a; }
    for (int b = 0; b < MS_N; ++b) {
        if (!in(x, y, MS_X[b], MON_SY, MS_W[b], MON_SH)) continue;
        if (b == MS_END && s_scan == UI_SCAN_OFF) return a;
        s_haptic = true;
        switch (b) {
        case MS_FROM: case MS_TO:
            s_kp_scan = b == MS_FROM ? 1 : 2; s_view = V_KEYPAD; s_keys[0] = 0; s_content_dirty = true; return a;
        case MS_SCAN: scan_set(s_scan == UI_SCAN_RUN ? UI_SCAN_LISTEN : UI_SCAN_RUN); break;
        default:      scan_set(UI_SCAN_OFF); break;
        }
        draw_monitor();
        return a;
    }
    for (int b = 0; b < MB_N; ++b) {
        if (!in(x, y, MB_X[b], MON_BY, MB_W[b], MON_BH)) continue;
        s_haptic = true;
        switch (b) {
        case MB_SORT:  s_mon_sort = (uint8_t)((s_mon_sort + 1) % SM_SORTS); s_mon_page = 0; break;
        case MB_THR:   s_mon_thr = (uint8_t)((s_mon_thr + 1) % sizeof MON_THR); s_mon.thr_db = MON_THR[s_mon_thr]; break;
        case MB_CLEAR: sigmon_clear(&s_mon); s_mon_sel = -1; s_mon_page = 0; break;
        case MB_SPUR:  if (mon_spur_mark()) a.kind = UIA_SAVE_SPURS; break;
        case MB_STOP:  if (s_mon_on) mon_stop(); else mon_start(); draw_monitor(); return a;
        default:       to_main(); return a;
        }
        draw_mon_btn(b);
        draw_mon_table();
        return a;
    }
    return a;
}

void ui_mon_frame(const float *db, const int8_t *pos, int n, double centre_hz, double hz_per_col, double lo_hz, uint32_t now_ms)
{
    if (!s_mon_on || s_scan == UI_SCAN_LISTEN) return;           /* LISTEN: the table is held */
    sigmon_set_am(&s_mon, S->mode == DM_AM || S->mode == DM_SAM);   /* AM sidebands join their carrier */
    sigmon_push(&s_mon, db, pos, n, centre_hz, hz_per_col, lo_hz, now_ms);
}
const sigmon_t *ui_mon(void) { return s_mon_on ? &s_mon : NULL; }
uint32_t ui_mon_now(uint32_t now_ms) { return s_scan == UI_SCAN_LISTEN ? s_scan_hold : now_ms; }
bool ui_mon_on(void) { return s_mon_on; }
void *ui_mon_attach(void *e, int cap)
{
    void *const was = s_mon.e;
    sigmon_attach(&s_mon, (sigmon_ent_t *)e, cap);
    s_mon_n = 0; s_mon_sel = -1;
    if (s_view == V_MONITOR) s_content_dirty = true;
    return was;
}
void ui_mon_look(uint32_t look_ms) { if (s_scan == UI_SCAN_RUN) sigmon_set_look(&s_mon, look_ms); }
bool ui_mon_cmd(int op)
{
    bool spurs = false;
    if (op == UI_MON_ON) mon_start();
    else if (op == UI_MON_OFF) mon_stop();
    else if (op == UI_MON_CLEAR && s_mon_on) { sigmon_clear(&s_mon); s_mon_sel = -1; }
    else if (op == UI_MON_SPUR) spurs = mon_spur_mark();
    else if (op == UI_MON_UNSPUR) spurs = mon_spur_forget();
    if (s_view == V_MONITOR || s_view == V_DECODER) s_content_dirty = true;
    return spurs;
}
void ui_spurs_set(const sigmon_spur_t *s, int n)
{
    s_nspur = n < 0 ? 0 : n > SIGMON_SPUR_CAP ? SIGMON_SPUR_CAP : n;
    if (s_nspur) memcpy(s_spur, s, (size_t)s_nspur * sizeof s_spur[0]);
    sigmon_set_spurs(&s_mon, s_spur, s_nspur);
}
int ui_spurs(const sigmon_spur_t **s) { if (s) *s = s_spur; return s_nspur; }
int ui_scan(uint32_t *from_hz, uint32_t *to_hz)
{
    if (from_hz) *from_hz = s_scan_from;
    if (to_hz) *to_hz = s_scan_to;
    return s_mon_on ? s_scan : UI_SCAN_OFF;
}
void ui_scan_cmd(int st, uint32_t from_hz, uint32_t to_hz)
{
    if (from_hz && to_hz) { s_scan_from = from_hz; s_scan_to = to_hz; scan_range_fix(MS_FROM); }
    else if (st != UI_SCAN_OFF) scan_range_default();
    scan_set(st);
    if (s_view == V_MONITOR || s_view == V_DECODER) s_content_dirty = true;
}

/* ---------------------------------------------------------------- CLOCK and GRID screens
 * MENU > System > Set clock: hours, minutes, seconds (UTC); MENU > Decoders > My
 * locator: the six characters of a Maidenhead locator (field A-R, square 0-9,
 * subsquare a-x). Each field has an up arrow above and a down arrow below; tap a field
 * (or an arrow) to give it to the knobs (tuning: the field, volume: its value). Set
 * writes and returns to MENU; Back returns without a change. */
#define FLD_UP_Y  (CONT_Y + 28)
#define FLD_AR_H  40
#define FLD_V_Y   (FLD_UP_Y + FLD_AR_H + 4)
#define FLD_V_H   56
#define FLD_DN_Y  (FLD_V_Y + FLD_V_H + 4)
#define FB_BX     344                        /* Set / Back */
#define FB_BW     76
#define FB_SET_Y  FLD_UP_Y
#define FB_BACK_Y (FLD_DN_Y - 4)
#define FB_BH     44
#define CLK_X(f)  (60 + (f) * 96)
#define CLK_W     80
static const int CLK_MAX[3] = { 24, 60, 60 };
#define GRD_X(f)  (56 + (f) * 44 + ((f) / 2) * 8)
#define GRD_W     40
static const int  GRD_N[6]  = { 18, 18, 10, 10, 24, 24 };
static const char GRD_C0[6] = { 'A', 'A', '0', '0', 'a', 'a' };

static void field_box(int x, int w, bool sel, const char *t)
{
    gfx_fill(x, FLD_UP_Y, w, FLD_AR_H, SURF); gfx_rect(x, FLD_UP_Y, w, FLD_AR_H, LINE);
    int th = w < 60 ? 12 : 20;
    tri(x + w / 2, FLD_UP_Y + (FLD_AR_H - th) / 2, th, true, FG);
    gfx_fill(x, FLD_DN_Y, w, FLD_AR_H, SURF); gfx_rect(x, FLD_DN_Y, w, FLD_AR_H, LINE);
    tri(x + w / 2, FLD_DN_Y + (FLD_AR_H - th) / 2, th, false, FG);
    gfx_fill(x, FLD_V_Y, w, FLD_V_H, sel ? ACC_BG : BG);
    gfx_rect(x, FLD_V_Y, w, FLD_V_H, sel ? ACC : LINE);
    gfx_text(x + (w - gfx_text_width(&font_big, t)) / 2, FLD_V_Y + (FLD_V_H - font_big.h) / 2, &font_big, t, sel ? ACC : FG, sel ? ACC_BG : BG);
}
static void set_back_buttons(const char *title)
{
    gfx_text(52, CONT_Y + 6, &font_small, title, FG, BG);
    button(FB_BX, FB_SET_Y, FB_BW, FB_BH, &font_med, "Set", false);
    button(FB_BX, FB_BACK_Y, FB_BW, FB_BH, &font_med, "Back", false);
}
/* which arrow / value of a field column: +1 up, -1 down, 0 value, 2 none */
static int field_hit(int y)
{
    if (y >= FLD_UP_Y && y < FLD_UP_Y + FLD_AR_H) return 1;
    if (y >= FLD_DN_Y && y < FLD_DN_Y + FLD_AR_H) return -1;
    if (y >= FLD_V_Y && y < FLD_V_Y + FLD_V_H) return 0;
    return 2;
}

static void draw_clock_field(int f)
{
    char t[12]; snprintf(t, sizeof t, "%02d", s_clock[f]);
    field_box(CLK_X(f), CLK_W, f == s_clock_f, t);
}
static void draw_clock(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    set_back_buttons("Set clock (UTC)");
    for (int f = 0; f < 3; ++f) draw_clock_field(f);
    for (int f = 0; f < 2; ++f) {                        /* the colons */
        int cx = CLK_X(f) + CLK_W + 8;
        gfx_fill(cx - 2, FLD_V_Y + 18, 5, 5, FG); gfx_fill(cx - 2, FLD_V_Y + 34, 5, 5, FG);
    }
}
static void clock_step(int f, int d) { s_clock[f] = ((s_clock[f] + d) % CLK_MAX[f] + CLK_MAX[f]) % CLK_MAX[f]; }
static ui_action_t tap_clock(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (x >= FB_BX && x < FB_BX + FB_BW) {
        if (y >= FB_SET_Y && y < FB_SET_Y + FB_BH) {
            a.kind = UIA_SET_CLOCK; a.arg = s_clock[0] * 3600 + s_clock[1] * 60 + s_clock[2];
        } else if (!(y >= FB_BACK_Y && y < FB_BACK_Y + FB_BH)) return a;
        s_haptic = true;
        s_view = V_SETUP; s_sel = -1; s_content_dirty = true;
        return a;
    }
    for (int f = 0; f < 3; ++f) {
        if (x < CLK_X(f) || x >= CLK_X(f) + CLK_W) continue;
        int d = field_hit(y);
        if (d == 2) return a;
        s_haptic = true;
        int old = s_clock_f; s_clock_f = f;
        if (d) clock_step(f, d);
        if (old != f) draw_clock_field(old);
        draw_clock_field(f);
        return a;
    }
    return a;
}

static void grid_from_qth(void)
{
    static const int DEF[6] = { 0, 0, 0, 0, 0, 0 };                 /* AA00aa when unset */
    memcpy(s_grid, DEF, sizeof s_grid);
    const char *q = S->qth;
    int up[6];
    for (int f = 0; f < 6; ++f) {
        int c = (unsigned char)q[f];
        if (f < 4 && !c) return;                                  /* fewer than 4: unset */
        if (f >= 4 && !c) { up[4] = up[5] = 11; break; }          /* 4 only: the square's centre, ll */
        if (f >= 4 || f < 2) c = (c >= 'a' && c <= 'z') ? c - 'a' : (c >= 'A' && c <= 'Z') ? c - 'A' : -1;
        else c = (c >= '0' && c <= '9') ? c - '0' : -1;
        if (c < 0 || c >= GRD_N[f]) return;
        up[f] = c;
    }
    memcpy(s_grid, up, sizeof s_grid);
}
static void grid_text(char *t)                                     /* 7 bytes */
{
    for (int f = 0; f < 6; ++f) t[f] = (char)(GRD_C0[f] + s_grid[f]);
    t[6] = 0;
}
static void draw_grid_centre(void)
{
    double lon = s_grid[0] * 20.0 - 180.0 + s_grid[2] * 2.0 + s_grid[4] * (5.0 / 60.0) + 2.5 / 60.0;
    double lat = s_grid[1] * 10.0 - 90.0 + s_grid[3] * 1.0 + s_grid[5] * (2.5 / 60.0) + 1.25 / 60.0;
    char t[48];
    snprintf(t, sizeof t, "centre %.3f %c  %.3f %c", lat < 0 ? -lat : lat, lat < 0 ? 'S' : 'N', lon < 0 ? -lon : lon, lon < 0 ? 'W' : 'E');
    int y = FLD_DN_Y + FLD_AR_H + 8;
    gfx_fill(CX, y, FB_BX - 4 - CX, font_tiny.h, BG);
    gfx_text(GRD_X(0), y, &font_tiny, t, FG, BG);
}
static void draw_grid_field(int f)
{
    char t[2] = { (char)(GRD_C0[f] + s_grid[f]), 0 };
    field_box(GRD_X(f), GRD_W, f == s_grid_f, t);
}
static void draw_grid(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    set_back_buttons("My locator (Maidenhead)");
    for (int f = 0; f < 6; ++f) draw_grid_field(f);
    draw_grid_centre();
}
static void grid_step(int f, int d) { s_grid[f] = ((s_grid[f] + d) % GRD_N[f] + GRD_N[f]) % GRD_N[f]; }
static ui_action_t tap_grid(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (x >= FB_BX && x < FB_BX + FB_BW) {
        if (y >= FB_SET_Y && y < FB_SET_Y + FB_BH) {
            char t[7]; grid_text(t);
            bool keep = strlen(S->qth) == 8;                       /* PF95hb12: keep its last pair */
            for (int i = 0; i < 6 && keep; ++i) keep = (S->qth[i] | 0x20) == (t[i] | 0x20);
            if (!keep) { memset(S->qth, 0, sizeof S->qth); memcpy(S->qth, t, 6); }
            a.kind = UIA_SET_GRID;
        } else if (!(y >= FB_BACK_Y && y < FB_BACK_Y + FB_BH)) return a;
        s_haptic = true;
        s_view = V_SETUP; s_sel = -1; s_content_dirty = true;
        return a;
    }
    for (int f = 0; f < 6; ++f) {
        if (x < GRD_X(f) || x >= GRD_X(f) + GRD_W) continue;
        int d = field_hit(y);
        if (d == 2) return a;
        s_haptic = true;
        int old = s_grid_f; s_grid_f = f;
        if (d) { grid_step(f, d); draw_grid_centre(); }
        if (old != f) draw_grid_field(old);
        draw_grid_field(f);
        return a;
    }
    return a;
}

/* ---------------------------------------------------------------- FILTER
 * The current mode's audio passband as a band on a frequency axis (low edge teal,
 * high edge amber), the two edges and the width, and presets. The tuning knob moves
 * the low edge and the volume knob the high edge (50 Hz a detent, 500 in WFM); a tap
 * on the axis moves the nearer edge there. */
#define FG_X   52                                /* the passband picture */
#define FG_Y   (CONT_Y + 4)
#define FG_W   372
#define FG_H   92
#define FC_Y   (CONT_Y + 118)                    /* edge / width cards */
#define FC_W   120
#define FC_DX  126
#define FC_H   42
#define FP_Y   (CONT_Y + 186)                    /* presets */
#define FP_W   70
#define FP_DX  75
#define FP_H   36
#define NPRE   5
static int s_fb_shown[2] = { -1, -1 };          /* the edges on screen, to redraw on a change */

static int16_t *fb_edge(int f) { return f ? &S->bw_hi[S->mode] : &S->bw_lo[S->mode]; }
static int fl_span(void)                          /* the axis: 0 .. span Hz */
{
    if (S->mode == DM_WFM) return 16000;
    int hi = S->bw_hi[S->mode], s = 4000;
    while (s < hi * 5 / 4 && s < 8000) s += 1000;
    return s;
}
static bool fl_ssb(void) { return S->mode == DM_USB || S->mode == DM_LSB; }
static int preset_hi(int i)
{
    static const int SSB[NPRE] = { 1800, 2400, 2700, 3000, 4000 }, CWP[NPRE] = { 200, 300, 500, 800, 1200 },
                     AMH[NPRE] = { 3000, 4000, 5000, 6000, 8000 }, WFM[NPRE] = { 6000, 8000, 10000, 12000, 15000 };
    return fl_ssb() ? SSB[i] : S->mode == DM_CW ? CWP[i] : S->mode == DM_WFM ? WFM[i] : AMH[i];
}
static void preset_apply(int i, int *lo, int *hi)
{
    int w = preset_hi(i);
    *lo = S->bw_lo[S->mode]; *hi = S->bw_hi[S->mode];
    if (fl_ssb()) { *lo = 100; *hi = 100 + w; }
    else if (S->mode == DM_CW) { int c = (*lo + *hi) / 2; *lo = c - w / 2; *hi = c + w / 2; if (*lo < 0) { *hi -= *lo; *lo = 0; } }
    else *hi = w;
}
static void preset_label(int i, char *b, size_t n)
{
    int w = preset_hi(i);
    if (w % 1000 == 0) snprintf(b, n, "%dk", w / 1000);
    else if (w >= 1000) snprintf(b, n, "%d.%dk", w / 1000, w % 1000 / 100);
    else snprintf(b, n, "%d", w);
}
static int fl_x(int hz) { int s = fl_span(); if (hz > s) hz = s; return FG_X + 6 + (int)((long)hz * (FG_W - 12) / s); }

static void draw_filter_dyn(void)
{
    int lo = *fb_edge(0), hi = *fb_edge(1);
    s_fb_shown[0] = lo; s_fb_shown[1] = hi;
    /* the picture */
    gfx_fill(FG_X, FG_Y, FG_W, FG_H, PANEL);
    int s = fl_span(), xl = fl_x(lo), xh = fl_x(hi), base = FG_Y + FG_H - 1;
    for (int k = 1; k < 4; ++k) gfx_fill(FG_X + 6 + k * (FG_W - 12) / 4, FG_Y, 1, FG_H - 1, LINE2);
    gfx_fill(xl, FG_Y + 8, xh - xl + 1, FG_H - 9, PASS_C);
    gfx_fill(xl - 1, FG_Y, 2, FG_H, ACC); gfx_fill(xl - 6, FG_Y + FG_H / 2 - 10, 12, 20, ACC);
    gfx_fill(xh - 1, FG_Y, 2, FG_H, AMBER); gfx_fill(xh - 6, FG_Y + FG_H / 2 - 10, 12, 20, AMBER);
    gfx_fill(FG_X, base, FG_W, 1, LINE);
    gfx_fill(CX, FG_Y + FG_H, CW, font_tiny.h + 2, BG);
    for (int k = 0; k <= 4; ++k) {
        char t[12]; int hz = s * k / 4;
        if (hz % 1000 == 0) snprintf(t, sizeof t, "%dk", hz / 1000); else snprintf(t, sizeof t, "%d.%dk", hz / 1000, hz % 1000 / 100);
        int x = FG_X + 6 + k * (FG_W - 12) / 4 - tiny_w(t) / 2;
        if (x < FG_X) x = FG_X;
        if (x + tiny_w(t) > FG_X + FG_W) x = FG_X + FG_W - tiny_w(t);
        gfx_text(x, FG_Y + FG_H + 1, &font_tiny, t, FG, BG);
    }
    /* the cards */
    static const char *const L[3] = { "LOW EDGE", "HIGH EDGE", "WIDTH" };
    const gfx_color_t C[3] = { ACC, AMBER, FG };
    char v[3][16];
    snprintf(v[0], sizeof v[0], "%d Hz", lo); snprintf(v[1], sizeof v[1], "%d Hz", hi);
    int w = hi - lo;
    if (w >= 1000) snprintf(v[2], sizeof v[2], "%d.%d kHz", w / 1000, w % 1000 / 100); else snprintf(v[2], sizeof v[2], "%d Hz", w);
    for (int k = 0; k < 3; ++k) {
        int x = 52 + k * FC_DX;
        gfx_fill(x, FC_Y, FC_W, FC_H, SURF); gfx_rect(x, FC_Y, FC_W, FC_H, k < 2 ? C[k] : LINE);
        gfx_text(x + 6, FC_Y + 4, &font_tiny, L[k], FG, SURF);
        gfx_text(x + 6, FC_Y + 20, &font_small, v[k], C[k], SURF);
    }
    /* the presets */
    for (int i = 0; i < NPRE; ++i) {
        int plo, phi; preset_apply(i, &plo, &phi);
        char t[16]; preset_label(i, t, sizeof t);
        button(52 + i * FP_DX, FP_Y, FP_W, FP_H, &font_small, t, plo == lo && phi == hi);
    }
}
static void draw_filter(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    char m[24]; snprintf(m, sizeof m, "PRESETS (%s)", mode_text());
    gfx_text(52, FP_Y - 16, &font_tiny, m, FG, BG);
    draw_filter_dyn();
}
static void filter_changed(void)                 /* from the knobs: redraw if an edge moved */
{
    if (*fb_edge(0) != s_fb_shown[0] || *fb_edge(1) != s_fb_shown[1]) draw_filter_dyn();
}
static ui_action_t tap_filter(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (in(x, y, FG_X, FG_Y, FG_W, FG_H + font_tiny.h)) {         /* the axis: the nearer edge moves there */
        s_haptic = true;
        int s = fl_span(), hz = (int)((long)(x - FG_X - 6) * s / (FG_W - 12));
        hz = (hz + 25) / 50 * 50;
        if (hz < 0) hz = 0;
        int16_t *lo = fb_edge(0), *hi = fb_edge(1);
        if (abs(hz - *lo) <= abs(hz - *hi)) *lo = (int16_t)hz; else *hi = (int16_t)hz;
        settings_sanitize(S);
        filter_changed();
        return a;
    }
    for (int i = 0; i < NPRE; ++i) {
        if (!in(x, y, 52 + i * FP_DX, FP_Y, FP_W, FP_H)) continue;
        s_haptic = true;
        int lo, hi; preset_apply(i, &lo, &hi);
        S->bw_lo[S->mode] = (int16_t)lo; S->bw_hi[S->mode] = (int16_t)hi;
        settings_sanitize(S);
        draw_filter_dyn();
        return a;
    }
    return a;
}

/* ---------------------------------------------------------------- HW STATUS */
static const ui_hw_t *s_hw;
static bool s_hw_dirty;
void ui_hw_attach(const ui_hw_t *hw) { s_hw = hw; }
bool ui_hw_shown(void) { return s_view == V_HW; }
void ui_hw_updated(void) { s_hw_dirty = true; }
#define HW_Y0  (CONT_Y + 28)
#define HW_DY  24
static void draw_hw_lines(void)
{
    s_hw_dirty = false;
    if (!s_hw) return;
    for (int c = 0; c < 2; ++c)
        for (int r = 0; r < UI_HW_ROWS; ++r) {
            const char *t = s_hw->line[c][r];
            int x = c ? 240 : 52, y = HW_Y0 + r * HW_DY, n = (int)strnlen(t, UI_HW_CHARS);
            char lab[10]; int nl = n < 9 ? n : 9;
            memcpy(lab, t, (size_t)nl); lab[nl] = 0;
            gfx_text_field(x, y, &font_tiny, lab, 9, FG, BG);
            gfx_text_field(x + 9 * font_tiny.w, y, &font_tiny, n > 9 ? t + 9 : "", UI_HW_CHARS - 9, FG, BG);
        }
}
static void draw_hw(void)
{
    gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
    gfx_text(52, CONT_Y + 6, &font_small, "HW status", FG, BG);
    gfx_text(CX1 - 4 - tiny_w("tap: back"), CONT_Y + 8, &font_tiny, "tap: back", FG, BG);
    gfx_fill(234, HW_Y0, 1, UI_HW_ROWS * HW_DY - 8, LINE2);
    draw_hw_lines();
}

/* ---------------------------------------------------------------- SSTV picture
 * The application owns the picture (RGB565, UI_SSTV_W x UI_SSTV_H, heap) and
 * tells the UI which rows changed. Main view: the picture scaled 5/8 (200 x 160)
 * left of a text panel; tap it for the full-size picture (V_SSTV), tap again to
 * return. */
#define SSTV_TW   200
#define SSTV_TX   CX
#define SSTV_PX   (CX + SSTV_TW + 6)              /* text panel */
#define SSTV_LINES 9
static const uint16_t *s_img;
static int  s_img_r0 = 0, s_img_r1 = 0;      /* dirty source rows [r0, r1) */
static bool s_img_full_dirty;
static char s_sstv_txt[SSTV_LINES][32];
static bool s_sstv_txt_dirty;
static bool s_need_full;                     /* leaving the full-screen picture: redraw all */

static bool sstv_layout(void) { return s_img && (S->decoder == DEC_SSTV || S->decoder == DEC_WEFAX); }

void ui_sstv_attach(const uint16_t *img)
{
    s_img = img; s_img_r0 = 0; s_img_r1 = UI_SSTV_H;
    memset(s_sstv_txt, 0, sizeof s_sstv_txt);
    if (!img && s_view == V_SSTV) { s_view = V_MAIN; s_need_full = true; }
    s_content_dirty = true;
}

void ui_sstv_rows(int r0, int r1)
{
    if (r0 < 0) r0 = 0;
    if (r1 > UI_SSTV_H) r1 = UI_SSTV_H;
    if (r0 >= r1) return;
    if (s_img_r0 >= s_img_r1) { s_img_r0 = r0; s_img_r1 = r1; return; }
    if (r0 < s_img_r0) s_img_r0 = r0;
    if (r1 > s_img_r1) s_img_r1 = r1;
}

void ui_sstv_text(int line, const char *t)
{
    if (line < 0 || line >= SSTV_LINES) return;
    if (strncmp(s_sstv_txt[line], t, sizeof s_sstv_txt[0] - 1)) {
        snprintf(s_sstv_txt[line], sizeof s_sstv_txt[0], "%s", t);
        s_sstv_txt_dirty = true;
    }
}

typedef struct { int d0, num, den; } img_ctx;  /* window row r = dest row d0 + r -> src row (d0 + r) * num / den */

static void row_img(int row, uint8_t *p, int w, void *vctx)
{
    const img_ctx *c = vctx;
    int sy = (c->d0 + row) * c->num / c->den;
    if (sy >= UI_SSTV_H) sy = UI_SSTV_H - 1;
    const uint16_t *src = s_img + (size_t)sy * UI_SSTV_W;
    for (int x = 0; x < w; ++x) {
        int sx = x * c->num / c->den;
        uint16_t v = src[sx < UI_SSTV_W ? sx : UI_SSTV_W - 1];
        gfx_put(p + x * 3, RGB((v >> 8) & 0xf8, (v >> 3) & 0xfc, (v << 3) & 0xf8));
    }
}

/* Draw source rows [r0, r1) of the picture scaled by den/num (num/den source px per
 * screen px), the picture's top-left at (x, y). */
static void draw_img_rows(int x, int y, int num, int den, int r0, int r1)
{
    int dh = UI_SSTV_H * den / num, dw = UI_SSTV_W * den / num;
    int d0 = r0 * den / num, d1 = (r1 * den + num - 1) / num;
    if (d1 > dh) d1 = dh;
    if (d0 >= d1 || !s_img) return;
    img_ctx c = { d0, num, den };
    gfx_rows(x, y + d0, dw, d1 - d0, row_img, &c);
}

static void draw_sstv_panel(bool all)
{
    if (!all && !s_sstv_txt_dirty) return;
    s_sstv_txt_dirty = false;
    int y0 = CONT_Y + INFO_H;
    for (int i = 0; i < SSTV_LINES; ++i)
        gfx_text_field(SSTV_PX, y0 + 2 + i * 17, &font_tiny, s_sstv_txt[i], (CX1 - SSTV_PX) / font_tiny.w,
                       i == 0 ? ACC : FG, BG);
}

static void draw_sstv_main(bool all)
{
    int y0 = CONT_Y + INFO_H;
    if (all) { s_img_r0 = 0; s_img_r1 = UI_SSTV_H; }
    if (s_img_r0 < s_img_r1) {
        draw_img_rows(SSTV_TX, y0, 8, 5, s_img_r0, s_img_r1);
        s_img_r0 = s_img_r1 = 0;
    }
    draw_sstv_panel(all);
}

#define SSTV_FX ((480 - UI_SSTV_W) / 2)
#define SSTV_FY (320 - UI_SSTV_H - 4)
static void draw_sstv_full(void)
{
    if (s_img_full_dirty) {
        s_img_full_dirty = false;
        gfx_fill(0, 0, 480, 320, BG);
        gfx_text(SSTV_FX, 6, &font_small, s_sstv_txt[0], ACC, BG);
        gfx_text(480 - SSTV_FX - gfx_text_width(&font_small, "tap: back"), 6, &font_small, "tap: back", FG, BG);
        s_img_r0 = 0; s_img_r1 = UI_SSTV_H;
    }
    if (s_img_r0 < s_img_r1) { draw_img_rows(SSTV_FX, SSTV_FY, 1, 1, s_img_r0, s_img_r1); s_img_r0 = s_img_r1 = 0; }
}

/* ---------------------------------------------------------------- balloon QR code
 * A radiosonde or HORUS decoder with a fix: a QR code of "geo:lat,lon" at the left of
 * the panorama's place (white, 4-module quiet zone, as large as fits), the decoder's
 * lines at its right, wrapped, and the URI under them. Each module is drawn light or
 * dark in place, so a new position redraws without a flash. */
static bool    s_geo_ok, s_geo_dirty, s_geo_on;     /* have one / QR changed / layout shown */
static uint8_t s_geo_dec;                           /* the decoder it came from */
static char    s_geo_txt[32];
static uint8_t s_qr[QR_MAX_SIZE * QR_MAX_SIZE];
static int     s_qr_n;

static bool geo_layout(void)
{
    return s_geo_ok && s_qr_n && s_geo_dec == S->decoder && (S->decoder == DEC_SONDE || S->decoder == DEC_HORUS);
}

void ui_geo_set(double lat, double lon)
{
    if (!(lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0)) return;
    if (lat == 0.0 && lon == 0.0) return;              /* payloads send 0,0 before GPS lock */
    char t[32];
    snprintf(t, sizeof t, "geo:%.5f,%.5f", lat, lon);
    if (s_geo_ok && s_geo_dec == S->decoder && !strcmp(t, s_geo_txt)) return;
    int n = 0;
    if (!qr_encode(t, s_qr, &n)) return;
    if (n != s_qr_n) s_content_dirty = true;            /* another size: clear the area */
    s_qr_n = n;
    snprintf(s_geo_txt, sizeof s_geo_txt, "%s", t);
    s_geo_ok = true; s_geo_dec = S->decoder; s_geo_dirty = true; s_dec_dirty = true;
}

void ui_geo_clear(void)
{
    if (s_geo_ok) s_content_dirty = true;
    s_geo_ok = false; s_geo_txt[0] = 0;
}

static int geo_scale(int *x0, int *y0)                  /* module size; the symbol's top-left */
{
    int h = CONT_H - INFO_H - 4, q = s_qr_n + 8, sc = h / q;
    if (sc > 6) sc = 6;
    *x0 = CX + 4 + 4 * sc;
    *y0 = CONT_Y + INFO_H + 2 + (h - q * sc) / 2 + 4 * sc;
    return sc;
}

static void draw_geo_qr(bool all)
{
    int x0, y0, sc = geo_scale(&x0, &y0);
    if (all) gfx_fill(x0 - 4 * sc, y0 - 4 * sc, (s_qr_n + 8) * sc, (s_qr_n + 8) * sc, RGB(255, 255, 255));
    for (int r = 0; r < s_qr_n; ++r)
        for (int c = 0; c < s_qr_n; ++c)
            gfx_fill(x0 + c * sc, y0 + r * sc, sc, sc, s_qr[r * s_qr_n + c] ? RGB(0, 0, 0) : RGB(255, 255, 255));
}

static void draw_geo_panel(void)
{
    int x0, y0, sc = geo_scale(&x0, &y0);
    int px = x0 + (s_qr_n + 4) * sc + 8, w = (CX1 - px) / font_tiny.w, y = CONT_Y + INFO_H + 4, row = 0;
    const int rows = 11;                                /* 3 lines, wrapped, + the URI */
    const int first = s_ndec > DEC_LINES ? s_ndec - DEC_LINES : 0;   /* the last three lines */
    for (int i = 0; i < DEC_LINES && row < rows - 1; ++i) {
        const char *l = first + i < s_ndec ? s_dec[first + i] : "";
        int len = (int)strlen(l);
        for (int k = 0; (k == 0 || k < len) && row < rows - 1; ++row) {
            int take = len - k;
            if (take > w) {                                 /* wrap at the last space that fits */
                take = w;
                for (int j = w; j > w / 2; --j) if (l[k + j] == ' ') { take = j; break; }
            }
            char part[64];
            snprintf(part, sizeof part, "%.*s", take < 63 ? take : 63, l + k);
            gfx_text_field(px, y + row * 18, &font_tiny, part, w, i == 0 ? ACC : FG, BG);
            k += take;
            while (k < len && l[k] == ' ') ++k;
        }
    }
    for (; row < rows - 1; ++row) gfx_text_field(px, y + row * 18, &font_tiny, "", w, FG, BG);
    gfx_text_field(px, y + row * 18 + 6, &font_tiny, s_geo_txt, w, ACC, BG);
}

/* ---------------------------------------------------------------- spot map
 * WSPR, FT8 and FT4 start on the audio scope (the application shows the audio there);
 * the info strip names the two other views, "MAP / AZIMUTH", and a tap on one shows it
 * in the place of the scope, waterfall and decode lines (ui/wspr_map.c): MAP a world
 * map (a tap zooms in and out), AZIMUTH an azimuthal map around the home locator (a
 * tap selects a spot, a tap again the next spot there). A long press on the scope shows MAP,
 * on the world map the scope; on AZIMUTH it switches the linear and log scales (the header's
 * switch goes back). A new decoder starts on the scope with no spots. */
static bool s_map_on, s_map_dirty;
enum { MV_SCOPE, MV_MAP, MV_AZ, MV_N };
static int  s_map_view;                          /* MV_*: what WSPR / FT8 / FT4 show */
static const char *const MV_NAME[MV_N] = { "SCOPE", "MAP", "AZIMUTH" };
static void set_map_view(int m) { s_map_view = m; wm_set_azimuth(m == MV_AZ); }
static int  s_mv_x[MV_N], s_mv_w[MV_N];          /* the info strip's switches, w 0 = not shown */
static uint8_t s_map_dec;
static bool map_decoder(void) { return S->decoder == DEC_WSPR || S->decoder == DEC_FT8 || S->decoder == DEC_FT4 || S->decoder == DEC_NCDXF; }
static void map_sync(void)
{
    if (map_decoder() && !wm_is_open()) wm_open();       /* the spot store: a heap block while a spot decoder runs */
    if (S->decoder == s_map_dec) return;
    s_map_dec = S->decoder; set_map_view(MV_SCOPE);
    wm_clear(); wm_world();
}
static bool map_layout(void) { map_sync(); return map_decoder() && s_map_view != MV_SCOPE; }
#define MAP_Y (CONT_Y + INFO_H)
#define MAP_H (CONT_H - INFO_H)
/* AZIMUTH: the map large (as in the mockup), with a title line above it in place of the
 * header and a panel at its right (draw_az_*) */
#define AZ_Y   34
#define AZ_X   (CX + 4)
#define AZ_S   WM_AZ_MAX                                /* 284 square: y 34 .. 317 */
#define AZP_X  (AZ_X + AZ_S + 6)
#define AZP_W  (CX1 - 4 - AZP_X)
static bool az_layout(void) { return s_view == V_MAIN && map_layout() && s_map_view == MV_AZ; }
static void draw_az_panel(bool all);

void ui_spot_store(bool on)
{
    if (on) wm_open(); else wm_close();
    s_map_dirty = true;
}

void ui_wspr_spot(const char *text, float snr_db, int64_t t_ms)
{
    map_sync();
    if (wm_add_wspr(text, snr_db, t_ms)) s_map_dirty = true;
}

void ui_ft8_spot(const char *text, float snr_db, int64_t t_ms)
{
    map_sync();
    if (wm_add_ft8(text, snr_db, t_ms)) s_map_dirty = true;
}

/* NCDXF: all 18 beacons as grey marks on the maps; those heard are spots, with paths */
static const wm_mark_t *ncdxf_marks(void)
{
    static wm_mark_t m[NCDXF_N];
    static bool done;
    if (!done) {
        for (int i = 0; i < NCDXF_N; ++i) {
            double la = 0, lo = 0;
            geo_locator_to_latlon(ncdxf_beacons[i].grid, &la, &lo);
            m[i] = (wm_mark_t){ (float)la, (float)lo, ncdxf_beacons[i].call };
        }
        done = true;
    }
    return m;
}

static const uint8_t *coast_file(void);
static void draw_map(bool all)
{
    if (wm_set_home(S->qth, S->mycall)) s_map_dirty = true;
    if (az_layout() && wm_az_log() && wm_set_coast(coast_file())) s_map_dirty = true;   /* the log map's land */
    if (wm_work()) s_map_dirty = true;                                                    /* a slice of it; redraw when done */
    const bool nc = S->decoder == DEC_NCDXF;
    if (wm_set_marks(nc ? ncdxf_marks() : NULL, nc ? NCDXF_N : 0)) s_map_dirty = true;
    static uint32_t last_expire;
    if (ST->now_ms - last_expire >= 10000u) {
        last_expire = ST->now_ms;
        if (ST->utc_ms > 0 && wm_expire(ST->utc_ms)) s_map_dirty = true;
    }
    if (all || s_map_dirty) {
        if (az_layout()) wm_draw(AZ_X, AZ_Y, AZ_S, AZ_S); else wm_draw(CX, MAP_Y, CW, MAP_H);
        s_map_dirty = false;
    }
}

/* ---------------------------------------------------------------- main view
 * Info strip (zoom and span, decoder, stereo / RDS, MAP), spectrum, frequency scale
 * with the amateur bands marked under it, waterfall, decoder lines. */

/* the decoder text enlarged (a tap on it): the waterfall on the top 20 %, no spectrum and no
 * scale, the text below; another tap puts the normal layout back */
static bool s_dec_big;
static bool dec_big(void) { return s_dec_big && S->decoder != DEC_OFF; }

/* *y_scale is -1 when there is no scale (decoder text enlarged) */
static int spec_heights(int *hs, int *hw, int *y_spec, int *y_scale, int *y_wf, int *y_dec)
{
    if (dec_big()) {
        *hs = 0; *hw = DEC_BIG_WF;
        *y_spec = *y_wf = CONT_Y + INFO_H;
        *y_scale = -1;
        *y_dec = *y_wf + *hw;
        return CONT_H - INFO_H - DEC_BIG_WF;
    }
    int dec = S->decoder != DEC_OFF ? DEC_LINES * DEC_LH : 0;
    int avail = CONT_H - INFO_H - SCALE_H - dec;
    *hs = avail * S->pan_percent / 100;
    *hw = avail - *hs;
    _Static_assert(CONT_H - INFO_H - SCALE_H - (CONT_H - INFO_H - SCALE_H) * 10 / 100 <= WF_ROWS,
                   "WF_ROWS holds the waterfall at the smallest Panorama share");
    if (*hw > WF_ROWS) { *hs += *hw - WF_ROWS; *hw = WF_ROWS; }
    *y_spec = CONT_Y + INFO_H;
    *y_scale = *y_spec + *hs;
    *y_wf = *y_scale + SCALE_H;
    *y_dec = *y_wf + *hw;
    return dec;
}

static void draw_scale(int y)
{
    gfx_fill(CX, y, CW, SCALE_H, BG);
    if (ST->hz_per_col <= 0) return;
    double span = ST->hz_per_col * (double)SPEC_W;
    double f0 = ST->centre_hz - (SPEC_W / 2) * (double)ST->hz_per_col;
    if (!ST->audio_scope)                                  /* amateur bands: a teal line under the scale */
        for (int x = 0; x < SPEC_W;) {
            bool hb = band_of((uint32_t)(f0 + x * (double)ST->hz_per_col)) != NULL;
            int x1 = x; while (x1 < SPEC_W && (band_of((uint32_t)(f0 + x1 * (double)ST->hz_per_col)) != NULL) == hb) x1 += 2;
            if (x1 > SPEC_W) x1 = SPEC_W;
            if (hb) gfx_fill(CX + x, y + SCALE_H - 3, x1 - x, 2, ACC);
            x = x1;
        }
    /* a label about every 95 px, at round frequencies */
    double stepf = span / 4.0;
    static const double nice[] = { 1e3, 2e3, 5e3, 1e4, 2e4, 25e3, 5e4, 1e5, 2e5 };   /* 2e5: the 960 kHz wide view */
    double st = nice[0];
    for (unsigned i = 0; i < sizeof nice / sizeof nice[0]; ++i) if (nice[i] <= stepf) st = nice[i];
    if (ST->audio_scope) st = 500.0;                      /* audio: Hz, a label every 500 */
    double first = ((long long)(f0 / st) + 1) * st;
    for (double f = first; f < f0 + span; f += st) {
        int x = CX + (int)((f - f0) / ST->hz_per_col);
        char b[16];
        if (ST->audio_scope) snprintf(b, sizeof b, "%.0f", f);
        else snprintf(b, sizeof b, "%.3f", f / 1e6);
        gfx_fill(x, y, 1, 3, DIM);
        int w = tiny_w(b);
        bool clash = false;                                   /* an RTTY guide letter has the place */
        for (int k = 0; k < 2; ++k) if (SP->guide_x[k] >= 0 && abs(CX + SP->guide_x[k] - x) < w / 2 + 6) clash = true;
        if (!clash && x - w / 2 >= CX && x + w / 2 < CX1) gfx_text(x - w / 2, y, &font_tiny, b, FG, BG);
    }
    /* RTTY tuning guides: M and S under the dashed lines, in their colours */
    for (int k = 0; k < 2; ++k) {
        const int g = SP->guide_x[k];
        if (g < 0) continue;
        const char *l = k ? "S" : "M";
        const gfx_color_t c = k ? SPEC_GUIDE_SPACE : SPEC_GUIDE_MARK;
        const int w = tiny_w(l), x = CX + g;
        gfx_fill(x, y, 1, 3, c);
        int tx = x - w / 2;
        if (tx < CX) tx = CX;
        if (tx + w >= CX1) tx = CX1 - w - 1;
        gfx_fill(tx - 1, y + 3, w + 2, SCALE_H - 3, BG);
        gfx_text(tx, y + 3, &font_tiny, l, c, BG);
    }
}

static void draw_decodes(int y)                          /* the newest lines, the oldest at the top */
{
    const int n = dec_big() ? DEC_BIG : DEC_LINES, first = s_ndec > n ? s_ndec - n : 0;
    for (int i = 0; i < n; ++i)
        gfx_text_field(CX + 3, y + i * DEC_LH, &font_tiny, first + i < s_ndec ? s_dec[first + i] : "", DEC_W, FG, BG);
}

/* the two other views, "MAP / AZIMUTH", each a switch, at the right; top at y */
static int view_switch_w(void)
{
    int w = 0;
    for (int m = 0; m < MV_N; ++m) if (m != s_map_view) w += tiny_w(MV_NAME[m]) + 8;
    return w + tiny_w(" / ");
}
static void draw_view_switch(int y)
{
    int w = view_switch_w();
    int bx = CX1 - 2 - w;
    for (int m = 0; m < MV_N; ++m) {
        s_mv_w[m] = 0;
        if (m == s_map_view) continue;
        if (bx > CX1 - 2 - w) { gfx_text(bx, y, &font_tiny, " / ", FG, BG); bx += tiny_w(" / "); }
        int tw = tiny_w(MV_NAME[m]) + 8;
        gfx_fill(bx, y, tw, INFO_H - 1, ACC_BG);
        gfx_text(bx + 4, y, &font_tiny, MV_NAME[m], ACC, ACC_BG);
        s_mv_x[m] = bx; s_mv_w[m] = tw;
        bx += tw;
    }
}
static bool mv_tap(int x)                                /* a tap on a view switch */
{
    for (int m = 0; m < MV_N; ++m)
        if (s_mv_w[m] && x >= s_mv_x[m] - 3 && x < s_mv_x[m] + s_mv_w[m] + 3) {
            set_map_view(m); s_content_dirty = true; s_haptic = true;
            return true;
        }
    return false;
}

/* RDS / SCOPE (WFM): a switch at the right of the info strip, left of AUDIO / RF, puts the
 * station's RDS data and a constellation of its symbols in place of the panorama (draw_rds_view);
 * the audio goes on. Not saved. From an idea in vladisslav2011's PR #33 (PI and RadioText). */
static const rds_t *s_rds;                       /* the receiver's decoder (ui_rds_attach): read, never written */
static bool s_rds_view, s_rds_shown;
static int  s_rs_x, s_rs_w;
void ui_rds_attach(const rds_t *r) { s_rds = r; }
static bool rds_avail(void) { return s_rds && s_view == V_MAIN && S->mode == DM_WFM && !map_decoder() && !sstv_layout() && !geo_layout(); }
static bool rds_layout(void) { return s_rds_view && rds_avail(); }
static const char *rds_sw_name(void) { return rds_layout() ? "SCOPE" : "RDS"; }
static void draw_rds_switch(int y, int right)
{
    const char *t = rds_sw_name();
    int tw = tiny_w(t) + 8;
    s_rs_x = right - tw; s_rs_w = tw;
    gfx_fill(s_rs_x, y, tw, INFO_H - 1, ACC_BG);
    gfx_text(s_rs_x + 4, y, &font_tiny, t, ACC, ACC_BG);
}
static bool rds_sw_tap(int x)
{
    if (!s_rs_w || !rds_avail() || x < s_rs_x - 3 || x >= s_rs_x + s_rs_w + 3) return false;
    s_rds_view = !s_rds_view; s_content_dirty = true; s_haptic = true;
    return true;
}

/* CHART / SCOPE (AIS): a switch at the right of the info strip, left of AUDIO / RF, shows the
 * senders heard (ui/ais_chart.c) on a round chart around the home locator, log range scale to
 * 100 km, with a ring at 10 km, in the place of the panorama and the decode lines; a tap on a
 * mark shows that sender's data at the right, a tap again the next mark there. A long press on
 * the chart switches to a linear scale (ring at 50 km) and back. SCOPE in the title line goes
 * back. Not saved. */
static bool s_ac_view;
static uint32_t s_ac_sel;                        /* MMSI of the selected sender, 0 = none */
static int  s_acs_x, s_acs_w;                    /* the info strip's CHART switch */
static int  s_ach_x, s_ach_w;                    /* the title line's SCOPE switch */
static bool ac_avail(void) { return s_view == V_MAIN && S->decoder == DEC_AIS && ac_is_open(); }
static void ac_land_free(void);
static bool ais_layout(void)
{
    if (!ac_is_open()) { s_ac_view = false; ac_land_free(); }   /* AIS stopped: the next start shows the panorama */
    return s_ac_view && ac_avail();
}
static void draw_ais_view(bool all);
static void draw_chart_switch(int y, int right)
{
    int tw = tiny_w("CHART") + 8;
    s_acs_x = right - tw; s_acs_w = tw;
    gfx_fill(s_acs_x, y, tw, INFO_H - 1, ACC_BG);
    gfx_text(s_acs_x + 4, y, &font_tiny, "CHART", ACC, ACC_BG);
}
static bool chart_sw_tap(int x)
{
    if (!s_acs_w || !ac_avail() || x < s_acs_x - 3 || x >= s_acs_x + s_acs_w + 3) return false;
    s_ac_view = true; s_content_dirty = true; s_haptic = true;
    return true;
}

/* AUDIO / RF: a switch at the right of the info strip (left of MAP / AZIMUTH) to the other
 * scope; it names the one a tap shows. Only where the scope is on screen. */
static int s_sc_x, s_sc_w;
static const char *scope_sw_name(void) { return ST->audio_scope ? "RF" : "AUDIO"; }
static bool scope_sw_shown(void)
{
    return s_view == V_MAIN && !map_layout() && !sstv_layout() && !geo_layout() && !az_layout() && !rds_layout() && !ais_layout();
}
static void draw_scope_switch(int y)
{
    const char *t = scope_sw_name();
    int tw = tiny_w(t) + 8, right = map_decoder() ? CX1 - 2 - view_switch_w() - 8 : CX1 - 2;
    s_sc_x = right - tw; s_sc_w = tw;
    gfx_fill(s_sc_x, y, tw, INFO_H - 1, ACC_BG);
    gfx_text(s_sc_x + 4, y, &font_tiny, t, ACC, ACC_BG);
}
static bool scope_sw_tap(int x)
{
    if (!s_sc_w || !scope_sw_shown() || x < s_sc_x - 3 || x >= s_sc_x + s_sc_w + 3) return false;
    S->scope_flip ^= 1; s_content_dirty = true; s_haptic = true;
    return true;
}

/* ---------------------------------------------------------------- station names (ui/stations.c)
 * Shortwave only (under 30 MHz), not on WFM or the audio scope, and only with the clock set:
 * the schedule goes by UTC. */
static bool stn_shown(void)
{
    return S->stn_mode != STN_OFF && ST->clock_set && ST->utc_ms > 0 && S->freq_hz < 30000000u && S->mode != DM_WFM && !ST->audio_scope;
}

/* the station scheduled where the dial listens: AM and SAM the carrier at the dial, the
 * others within the passband (DRM, a broadcaster's USB); NULL none */
static int stn_tuned(void)
{
    if (!stn_shown()) return -1;
    uint32_t lo = S->freq_hz - 600, hi = S->freq_hz + 600;
    if (S->mode == DM_USB) { lo = S->freq_hz - 600; hi = S->freq_hz + 3000; }
    if (S->mode == DM_LSB) { lo = S->freq_hz - 3000; hi = S->freq_hz + 600; }
    int ix[4], n = stn_find(lo, hi, ST->utc_ms, ix, 4), best = -1;
    uint32_t bd = UINT32_MAX;
    for (int i = 0; i < n; ++i) {
        uint32_t f = stn_hz(ix[i]), d = f > S->freq_hz ? f - S->freq_hz : S->freq_hz - f;
        if (d < bd) { bd = d; best = ix[i]; }
    }
    return best;
}

/* The names over the spectrum: each frequency with a station on the air now (by the
 * schedule), its short name. "Heard" (a signal there) goes on at 8 dB over the quieter
 * side 15 columns out and off below 5 dB, and is held 3 s after: so the colours do not
 * flicker. Placed heard first, then by frequency, each in the row it had before if that
 * is clear, else the highest of three rows where it does not touch another name: so the
 * names stay put while the levels move. Stations: Heard shows only those heard. */
#if defined(__arm__)
#define STN_RAM __attribute__((section(".axisram")))
#else
#define STN_RAM
#endif
enum { STN_NC = 48 };
typedef struct { uint32_t hz, heard_ms; int16_t col; uint8_t heard, row; float lift; const char *name; int len; } stn_lab_t;
STN_RAM static stn_lab_t s_lc[STN_NC];                  /* the last frame's, for the hysteresis and rows */
static int s_nlc;

static void stn_labels(void)
{
    SP->n_lab = 0;
    if (!stn_shown() || ST->hz_per_col <= 0 || ST->hz_per_col > 500) { s_nlc = 0; return; }
    const float half = ST->hz_per_col * (SPEC_W / 2);
    const uint32_t lo = ST->centre_hz > half ? (uint32_t)(ST->centre_hz - half) : 0, hi = (uint32_t)(ST->centre_hz + half);
    int ix[STN_NC], n = stn_find(lo, hi, ST->utc_ms, ix, STN_NC);
    stn_lab_t c[STN_NC];
    int m = 0;
    for (int i = 0; i < n; ++i) {
        const int e = ix[i];
        const uint32_t hz = stn_hz(e);
        if (m && c[m - 1].hz == hz) continue;                  /* one name a frequency */
        int col = (int)lrintf(((float)hz - ST->centre_hz) / ST->hz_per_col) + SPEC_W / 2;
        if (col < 0 || col >= SPEC_W) continue;
        float pk = SP->avg_db[col];
        for (int k = col - 2; k <= col + 2; ++k) if (k >= 0 && k < SPEC_W && SP->avg_db[k] > pk) pk = SP->avg_db[k];
        int a = col - 15 < 0 ? 0 : col - 15, b = col + 15 >= SPEC_W ? SPEC_W - 1 : col + 15;
        const float fl = SP->avg_db[a] < SP->avg_db[b] ? SP->avg_db[a] : SP->avg_db[b];   /* the quieter side, 15 columns out */
        stn_lab_t *l = &c[m++];
        *l = (stn_lab_t){ hz, 0, (int16_t)col, 0, 0xff, pk - fl, NULL, 0 };
        l->len = stn_label(e, &l->name);
        const stn_lab_t *p = NULL;
        for (int k = 0; k < s_nlc && !p; ++k) if (s_lc[k].hz == l->hz) p = &s_lc[k];
        if (p) { l->row = p->row; l->heard_ms = p->heard_ms; }
        const bool was = p && p->heard;                       /* on at 8 dB, off below 5 dB, held 3 s */
        if (l->lift >= 8.0f || (was && l->lift >= 5.0f)) l->heard_ms = ST->now_ms;
        l->heard = l->lift >= 8.0f || (was && ST->now_ms - l->heard_ms < 3000u);
    }
    int ord[STN_NC], no = 0;
    for (int pass = 1; pass >= 0; --pass)                     /* heard first, each by frequency */
        for (int i = 0; i < m; ++i) if (c[i].heard == pass && (pass || S->stn_mode == STN_ALL)) ord[no++] = i;
    int x1[3][SPEC_NLAB], x2[3][SPEC_NLAB], nr[3] = { 0, 0, 0 };
    bool placed[STN_NC] = { false };
    /* two passes: names that had a row try that row first; then the rest (new ones, and
     * those whose row is now taken) the highest row that is clear */
    for (int pass = 0; pass < 2; ++pass)
        for (int q = 0; q < no && SP->n_lab < SPEC_NLAB; ++q) {
            stn_lab_t *l = &c[ord[q]];
            if (placed[q] || (pass == 0 && l->row >= 3)) continue;
            char t[SPEC_LAB_LEN + 1];
            snprintf(t, sizeof t, "%.*s", l->len, l->name);
            for (int k = (int)strlen(t) - 1; k > 0 && t[k] == ' '; --k) t[k] = 0;
            const int w = (int)strlen(t) * 7;
            int x = l->col - w / 2;
            if (x < 0) x = 0;
            if (x + w > SPEC_W) x = SPEC_W - w;
            for (int r = pass ? 0 : l->row; r < (pass ? 3 : l->row + 1); ++r) {
                bool clear = true;
                for (int j = 0; j < nr[r] && clear; ++j) if (x < x2[r][j] + 6 && x + w + 6 > x1[r][j]) clear = false;
                if (!clear) continue;
                x1[r][nr[r]] = x; x2[r][nr[r]] = x + w; ++nr[r];
                l->row = (uint8_t)r; placed[q] = true;
                SP->lab[SP->n_lab].x = (int16_t)x; SP->lab[SP->n_lab].col = l->col; SP->lab[SP->n_lab].row = (uint8_t)r;
                SP->lab[SP->n_lab].bright = l->heard;
                memcpy(SP->lab[SP->n_lab].t, t, sizeof t);
                SP->n_lab++;
                break;
            }
        }
    for (int q = 0; q < no; ++q) if (!placed[q]) c[ord[q]].row = 0xff;   /* a row is kept only while shown */
    for (int i = 0; i < m; ++i) {                             /* (filtered out: not in ord) */
        bool in = false;
        for (int q = 0; q < no && !in; ++q) in = ord[q] == i;
        if (!in) c[i].row = 0xff;
    }
    memcpy(s_lc, c, (size_t)m * sizeof c[0]); s_nlc = m;
}

/* Station knob: the next station up (dir > 0) or down. With Stations: Heard, the next heard
 * one on the screen first; past those (or with All), the next on the schedule. */
static uint32_t stn_jump_to(uint32_t hz, int dir)
{
    if (S->stn_mode == STN_HEARD) {
        uint32_t best = 0;
        for (int k = 0; k < s_nlc; ++k) {
            if (!s_lc[k].heard) continue;
            const uint32_t f = s_lc[k].hz;
            if (dir > 0 ? f > hz + 500 && (!best || f < best) : f + 500 < hz && f > best) best = f;
        }
        if (best) return best;
    }
    return stn_next(hz, dir, ST->utc_ms);
}

static void draw_info(void)
{
    char b[96];
    char dec[40] = "";
    if (S->decoder != DEC_OFF && (zoom_wide(S->zoom) || s_mon_on)) snprintf(dec, sizeof dec, "%s paused", dec_name());   /* wide spectrum, monitor */
    else if (S->decoder != DEC_OFF) snprintf(dec, sizeof dec, "%s%s%s%s", dec_name(), ST->dec_info[0] ? " " : "", ST->dec_info,
                                        ST->decoder_busy ? " *" : "");
    float span = ST->hz_per_col * SPEC_W;
    char z[24];
    if (s_mon_on && s_scan == UI_SCAN_RUN) snprintf(z, sizeof z, "scanning, muted");
    else if (ST->audio_scope) snprintf(z, sizeof z, "audio %.1f kHz", span / 1000.0f);
    else if (zoom_wide(S->zoom)) snprintf(z, sizeof z, "wide %.0f kHz, muted", span / 1000.0f);
    else if (zoom_narrow(S->zoom)) snprintf(z, sizeof z, "%d kHz", S->zoom);
    else snprintf(z, sizeof z, "x%d %.0f kHz", S->zoom, span / 1000.0f);
    bool md = map_decoder();
    bool ss = scope_sw_shown();
    bool rs = rds_avail();
    bool cs = ac_avail();
    const int se = stn_tuned();
    char sn[40] = "";
    if (se >= 0) snprintf(sn, sizeof sn, "%s%s", stn_name(se), stn_old(ST->utc_ms) ? " (old list)" : "");
    snprintf(b, sizeof b, "%s|%s|%d|%.8s|%d%d%d%d%d%d|%.30s", z, dec, S->mode == DM_WFM && ST->stereo, S->mode == DM_WFM ? ST->rds_ps : "", md, s_map_view, ss, rs, rds_layout(), cs, sn);
    if (!changed(E_INFO, b)) return;
    gfx_fill(CX, CONT_Y, CW, INFO_H, BG);
    gfx_text(CX + 4, CONT_Y + 1, &font_tiny, z, FG, BG);
    int x = CX + 4 + tiny_w(z) + 10;
    if (dec[0]) { gfx_text(x, CONT_Y + 1, &font_tiny, dec, ST->decoder_busy ? FG : ACC, BG); x += tiny_w(dec) + 10; }
    if (S->mode == DM_WFM && ST->stereo) { gfx_text(x, CONT_Y + 1, &font_tiny, "STEREO", ACC, BG); x += tiny_w("STEREO") + 10; }
    if (S->mode == DM_WFM && ST->rds_ps[0]) gfx_text(x, CONT_Y + 1, &font_tiny, ST->rds_ps, AMBER, BG);
    if (sn[0]) {                                         /* the schedule's name, as far as there is room */
        int right = CX1 - 4 - (md ? view_switch_w() + 8 : 0) - (ss ? tiny_w(scope_sw_name()) + 16 : 0) - (rs ? tiny_w(rds_sw_name()) + 16 : 0) - (cs ? tiny_w("CHART") + 16 : 0);
        int room = (right - x) / 7;
        if (room > 3) gfx_text_field(x, CONT_Y + 1, &font_tiny, sn, (int)strlen(sn) < room ? (int)strlen(sn) : room, AMBER, BG);
    }
    if (md) draw_view_switch(CONT_Y + 1);                /* the map / scope switch */
    s_sc_w = 0;
    if (ss) draw_scope_switch(CONT_Y + 1);
    s_rs_w = 0;
    if (rs) draw_rds_switch(CONT_Y + 1, ss ? s_sc_x - 8 : CX1 - 2);
    s_acs_w = 0;
    if (cs) draw_chart_switch(CONT_Y + 1, rs ? s_rs_x - 8 : ss ? s_sc_x - 8 : CX1 - 2);
}

/* the RDS view: a constellation at the left (the last RDS_CST symbols after the carrier loop: a
 * locked station gives two tight clusters on the I axis), the link figures under it, and the
 * decoded data at the right. Text is redrawn when it changes, the constellation 4 times a second. */
#define RV_S    141                                     /* constellation box, odd: a centre pixel */
#define RV_X    (CX + 6)
#define RV_Y    (MAP_Y + 4)
#define RV_TX   (RV_X + RV_S + 12)                      /* text panel */
#define RV_CELLS ((CX1 - 4 - RV_TX) / 7)                /* font_tiny is 7 px wide: 31 cells */
#define RV_LH   15
typedef struct { int8_t i[RDS_CST], q[RDS_CST]; uint8_t bg[3], ax[3], pt[3]; } rv_cst_t;
static void rv_cst_row(int row, uint8_t *p, int w, void *ctx)
{
    const rv_cst_t *c = ctx;
    const int mid = RV_S / 2;
    const bool edge = row == 0 || row == RV_S - 1;
    for (int x = 0; x < w; ++x) {
        const uint8_t *k = edge || x == 0 || x == w - 1 || row == mid || x == mid ? c->ax : c->bg;
        p[3 * x] = k[0]; p[3 * x + 1] = k[1]; p[3 * x + 2] = k[2];
    }
    for (int n = 0; n < RDS_CST; ++n) {                 /* 2 x 2 dots; RDS_CST_SCALE (48) at 35 px from the centre */
        int px = mid + c->i[n] * 35 / 48, py = mid - c->q[n] * 35 / 48;
        if (px < 1) px = 1;
        if (px > RV_S - 3) px = RV_S - 3;
        if (py < 1) py = 1;
        if (py > RV_S - 3) py = RV_S - 3;
        if (row != py && row != py + 1) continue;
        for (int d = 0; d < 2; ++d) { uint8_t *q = p + 3 * (px + d); q[0] = c->pt[0]; q[1] = c->pt[1]; q[2] = c->pt[2]; }
    }
}
static void draw_rds_cst(void)
{
    rv_cst_t c;
    memcpy(c.i, s_rds->cst_i, sizeof c.i); memcpy(c.q, s_rds->cst_q, sizeof c.q);   /* the ISR writes on: a torn point at worst */
    gfx_put(c.bg, BG); gfx_put(c.ax, DIM); gfx_put(c.pt, rds_synced(s_rds) ? ACC : DIM);
    gfx_rows(RV_X, RV_Y, RV_S, RV_S, rv_cst_row, &c);
}
/* MJD to the calendar date (EN 50067 Annex G) */
static void rv_mjd(int32_t mjd, int *y, int *m, int *d)
{
    int yp = (int)((mjd - 15078.2) / 365.25);
    int mp = (int)((mjd - 14956.1 - (int)(yp * 365.25)) / 30.6001);
    *d = (int)(mjd - 14956 - (int)(yp * 365.25) - (int)(mp * 30.6001));
    int k = mp == 14 || mp == 15;
    *y = yp + k + 1900; *m = mp - 1 - k * 12;
}
/* text into lines of `cells` characters, broken at spaces where it can be; the first line after
 * `lead`, the others after as many spaces; returns the lines used (at most n) */
static int rv_wrap(char (*out)[40], int n, const char *lead, const char *t, int cells)
{
    const int pre = (int)strlen(lead), room = cells - pre;
    int used = 0;
    while (*t == ' ') ++t;
    while (*t && used < n) {
        int len = (int)strlen(t), cut = len <= room ? len : room;
        if (len > room) { int sp = cut; while (sp > room / 2 && t[sp] != ' ') --sp; if (t[sp] == ' ') cut = sp; }
        snprintf(out[used], 40, "%-*s%.*s", pre, used ? "" : lead, cut, t);
        ++used; t += cut;
        while (*t == ' ') ++t;
    }
    return used;
}
static void draw_rds_view(bool all)
{
    static uint32_t cst_at;
    enum { NL = 13, NS = 5 };
    static char shown[NL + NS][40];
    static gfx_color_t shown_c[NL + NS];             /* a line's colour too: a partial RT turns from dim to FG as it completes */
    if (all) { gfx_fill(CX, MAP_Y, CW, MAP_H, BG); memset(shown, 0xff, sizeof shown); cst_at = ST->now_ms - 1000u; }
    /* the constellation every 50 ms: it holds the last 64 symbols (54 ms at 1187.5 bit/s), and at
     * 250 ms four fifths of them were never drawn (vladisslav2011, issue #41) */
    if (ST->now_ms - cst_at >= 50u) { cst_at = ST->now_ms; draw_rds_cst(); }

    const rds_t *r = s_rds;
    const bool sync = rds_synced(r) != 0;
    char ln[NL + NS][40]; gfx_color_t col[NL + NS];
    memset(ln, 0, sizeof ln);
    for (int k = 0; k < NL + NS; ++k) col[k] = FG;
    int k = 0;
    if (r->pi_ok || sync) snprintf(ln[k], 40, "PI  %04X%s", (unsigned)r->pi, sync ? "" : "  (lost)");   /* PI 0000 is a code too */
    else snprintf(ln[k], 40, "PI  ----  searching");
    col[k++] = sync ? FG : DIM;
    char ps[9]; memcpy(ps, r->ps, 8); ps[8] = 0;
    snprintf(ln[k], 40, "PS  %s", ps); col[k++] = AMBER;
    snprintf(ln[k++], 40, "PTY %u %s", (unsigned)r->pty, rds_pty_name(r->pty));
    snprintf(ln[k++], 40, "    %s%s%s", r->tp ? "TP " : "", r->ta ? "TA " : "", r->groups ? (r->ms ? "music" : "speech") : "");
    /* RT: the text being received while it is incomplete, dim with '.' for what has not come (issue #41:
     * on a poor signal the A/B flag can change before the last segment, and a complete text never came);
     * else the last complete text */
    char rt[65];
    const bool part = rds_rt_partial(r, rt) != 0;
    if (!part) { memcpy(rt, r->rt, 64); rt[64] = 0; }
    int nrt = rv_wrap(&ln[k], 3, "RT  ", rt[0] ? rt : "-", RV_CELLS);
    if (part) for (int i = 0; i < 3; ++i) col[k + i] = DIM;
    k += 3; (void)nrt;
    if (r->ct_valid) {
        int y, m, d; rv_mjd(r->ct_mjd, &y, &m, &d);
        int off = r->ct_off, ao = off < 0 ? -off : off;
        if (y >= 1900 && y <= 2999 && m >= 1 && m <= 12 && d >= 1 && d <= 31)
            snprintf(ln[k++], 40, "CT  %04u-%02u-%02u %02u:%02u UTC", (unsigned)y % 10000u, (unsigned)m % 100u, (unsigned)d % 100u,
                     (unsigned)r->ct_h % 100u, (unsigned)r->ct_m % 100u);
        else snprintf(ln[k++], 40, "CT  -");
        snprintf(ln[k++], 40, "    local %c%02d:%02d", off < 0 ? '-' : '+', ao / 2, ao % 2 ? 30 : 0);
    } else { snprintf(ln[k++], 40, "CT  -"); k++; }
    {   /* AF: MHz, 2 lines at most */
        char t[RDS_AF_MAX * 6 + 1] = "";
        int n = r->af_n > RDS_AF_MAX ? RDS_AF_MAX : r->af_n;
        for (int i = 0; i < n; ++i) {
            uint32_t f = rds_af_khz(r->af[i]);
            snprintf(t + strlen(t), sizeof t - strlen(t), "%s%u.%u", i ? " " : "", (unsigned)(f / 1000u), (unsigned)(f % 1000u / 100u));
        }
        rv_wrap(&ln[k], 2, "AF  ", n ? t : "-", RV_CELLS);
        k += 2;
    }
    {   /* group types seen */
        char t[32 * 4 + 1] = "";
        for (int g = 0; g < 32; ++g)
            if (r->grp_seen >> g & 1u) snprintf(t + strlen(t), sizeof t - strlen(t), "%s%d%c", t[0] ? " " : "", g / 2, g & 1 ? 'B' : 'A');
        rv_wrap(&ln[k], 2, "GRP ", t[0] ? t : "-", RV_CELLS);
        k += 2;
    }
    /* under the constellation: the link */
    const float hz = r->cfreq * 1187.5f / (2.0f * 3.14159265f);   /* rad a bit at 1187.5 bit/s */
    const int bad = __builtin_popcount(r->bad_hist);
    snprintf(ln[NL + 0], 40, "lock %3d %%", (int)lrintf(r->quality * 100.0f));
    snprintf(ln[NL + 1], 40, "offset %+.1f Hz", (double)hz);
    snprintf(ln[NL + 2], 40, "BLER %3d %%", bad * 100 / 32);
    snprintf(ln[NL + 3], 40, "groups %lu", (unsigned long)r->groups);
    snprintf(ln[NL + 4], 40, "repaired %lu", (unsigned long)r->blocks_fixed);
    for (int i = 0; i < NL + NS; ++i) {
        if (!all && !strcmp(ln[i], shown[i]) && (i >= NL || col[i] == shown_c[i])) continue;
        memcpy(shown[i], ln[i], 40);
        if (i < NL) shown_c[i] = col[i];
        if (i < NL) gfx_text_field(RV_TX, MAP_Y + 4 + i * RV_LH, &font_tiny, ln[i], RV_CELLS, col[i], BG);
        else gfx_text_field(RV_X, RV_Y + RV_S + 4 + (i - NL) * RV_LH, &font_tiny, ln[i], (RV_S + 8) / 7, DIM, BG);
    }
}

static void draw_main_content(bool all)
{
    bool gl = geo_layout();
    if (gl != s_geo_on) { s_geo_on = gl; all = true; }   /* QR <-> panorama: redraw the area */
    bool ml = map_layout();
    if (ml != s_map_on) { s_map_on = ml; all = true; }   /* spot map <-> panorama */
    bool rl = rds_layout();
    if (rl != s_rds_shown) { s_rds_shown = rl; all = true; }   /* RDS view <-> panorama */
    if (ais_layout()) {                                 /* AIS chart: the chart and its panel, no info strip */
        if (all) gfx_fill(CX, AZ_Y - 1, CW, 320 - AZ_Y + 1, BG);
        draw_ais_view(all);
        s_spec_dirty = false; s_dec_dirty = false;
        return;
    }
    if (az_layout()) {                                  /* AZIMUTH: the map and its panel, no info strip */
        if (all) gfx_fill(CX, AZ_Y - 1, CW, 320 - AZ_Y + 1, BG);
        draw_map(all);
        draw_az_panel(all);
        s_spec_dirty = false; s_dec_dirty = false;
        return;
    }
    int hs, hw, ys, ysc, yw, yd;
    int dec = spec_heights(&hs, &hw, &ys, &ysc, &yw, &yd);
    if (all) {
        gfx_fill(CX, CONT_Y, CW, CONT_H, BG);
        s_cache[E_INFO][0] = 0;
        if (ysc >= 0) draw_scale(ysc);
        s_dec_dirty = true;
        s_spec_dirty = true;
    }
    /* the scale follows tuning and zoom (centre and Hz per column), not only full redraws */
    static uint32_t sc_centre; static float sc_hpc;
    static bool sc_audio; static int sc_g0 = -1, sc_g1 = -1;
    if (!all && ysc >= 0 && (ST->centre_hz != sc_centre || ST->hz_per_col != sc_hpc || ST->audio_scope != sc_audio ||
                             SP->guide_x[0] != sc_g0 || SP->guide_x[1] != sc_g1) && !sstv_layout() && !gl && !ml && !rl) draw_scale(ysc);
    sc_centre = ST->centre_hz; sc_hpc = ST->hz_per_col; sc_audio = ST->audio_scope; sc_g0 = SP->guide_x[0]; sc_g1 = SP->guide_x[1];
    draw_info();
    if (rl) {                                         /* RDS: its data and constellation instead of the panorama */
        draw_rds_view(all);
        s_spec_dirty = false; s_dec_dirty = false;
        return;
    }
    if (ml) {                                         /* the spot map instead of panorama + lines */
        draw_map(all);
        s_spec_dirty = false; s_dec_dirty = false;
        return;
    }
    if (sstv_layout()) {                              /* SSTV: picture + text instead of the panorama */
        if (all) gfx_fill(CX, CONT_Y + INFO_H, CW, CONT_H - INFO_H, BG);
        draw_sstv_main(all);
        s_spec_dirty = false; s_dec_dirty = false;
        return;
    }
    if (gl) {                                         /* balloon with a fix: QR code + text */
        if (all) gfx_fill(CX, CONT_Y + INFO_H, CW, CONT_H - INFO_H, BG);
        if (all || s_geo_dirty) { draw_geo_qr(all); s_geo_dirty = false; s_dec_dirty = true; }
        if (s_dec_dirty) { draw_geo_panel(); s_dec_dirty = false; }
        s_spec_dirty = false;
        return;
    }
    if (s_spec_dirty) { stn_labels(); spec_draw_at(SP, CX, ys, hs, yw, hw); s_spec_dirty = false; }
    if (dec && s_dec_dirty) { draw_decodes(yd); s_dec_dirty = false; }
}

/* ---------------------------------------------------------------- header
 * Frequency (MHz.kHz large, Hz smaller, the tuning step's digit underlined; tap =
 * keypad), S-meter (tap = MENU > Radio), and chips under the frequency: mode, filter,
 * AGC, then only what is on (NB SQL NOTCH PRE HI-Z ATT; NR is on the rail). A tap on a chip: mode ->
 * MODE, filter -> FILTER, AGC -> next AGC mode, the others switch it off. */
static void freq_text(uint32_t f, char *big, char *sml)   /* 16 bytes each */
{
    if (f >= 1000000000u) {
        snprintf(big, 16, "%u.%03u", (unsigned)(f / 1000000u), (unsigned)(f / 1000u % 1000u));
        snprintf(sml, 16, ".%02u", (unsigned)(f / 10u % 100u));
    } else {
        snprintf(big, 16, "%u.%03u", (unsigned)(f / 1000000u), (unsigned)(f / 1000u % 1000u));
        snprintf(sml, 16, ".%03u", (unsigned)(f % 1000u));
    }
}
/* the digit of place value p (Hz): its x and width, false if none */
static bool freq_digit_pos(uint32_t p, int *x, int *w)
{
    char big[16], sml[16]; freq_text(S->freq_hz, big, sml);
    uint32_t v = S->freq_hz >= 1000000000u ? 10u : 1u;
    int nb = (int)strlen(big), ns = (int)strlen(sml), sx = FQ_X + nb * font_big.w;
    for (int i = ns - 1; i >= 0; --i) {
        if (sml[i] == '.') continue;
        if (v == p) { *x = sx + i * font_med.w; *w = font_med.w; return true; }
        v *= 10u;
    }
    for (int i = nb - 1; i >= 0; --i) {
        if (big[i] == '.') continue;
        if (v == p) { *x = FQ_X + i * font_big.w; *w = font_big.w; return true; }
        v *= 10u;
    }
    return false;
}
static uint32_t step_place(void)
{
    uint32_t st = ui_steps[S->step_i], p = 1u;       /* the digit it moves most: 500 -> 100; 5k, 9k -> 1k; 12.5k, 25k -> 10k */
    while (p * 10u <= st) p *= 10u;
    return p;
}

static void draw_freq(void)
{
    char big[16], sml[16], b[48];
    freq_text(S->freq_hz, big, sml);
    snprintf(b, sizeof b, "%s%s|%d", big, sml, S->step_i);
    if (!changed(E_FREQ, b)) return;
    gfx_fill(CX, 0, SM_X - 4 - CX, CHIP_Y - 1, BG);
    gfx_text(FQ_X, FQ_Y, &font_big, big, FREQ_C, BG);
    gfx_text(FQ_X + (int)strlen(big) * font_big.w, FQ_SY, &font_med, sml, FG, BG);
    int ux, uw;
    if (freq_digit_pos(step_place(), &ux, &uw)) gfx_fill(ux + 1, FQ_UL, uw - 2, 2, ACC);
}

/* NR has no chip: the rail's NR box shows and steps it. TOUCH OFF and the output (when not
 * the speaker) come early, so that they always find room. */
enum { CH_MODE, CH_FLT, CH_AGC, CH_TOUCH, CH_OUT, CH_NB, CH_SQL, CH_NOTCH, CH_PRE, CH_ANT, CH_ATT, CH_MON, CH_N };
static int s_chip_x[CH_N], s_chip_w[CH_N];        /* hit boxes, w 0 = not shown */

static void draw_chips(void)
{
    static const char *const AGCS[] = { "AGC OFF", "AGC F", "AGC M", "AGC S", "AGC L" };
    char t[CH_N][16];
    bool show[CH_N];
    snprintf(t[CH_MODE], 16, "%s", mode_text());
    snprintf(t[CH_FLT], 16, "%d-%d", S->bw_lo[S->mode], S->bw_hi[S->mode]);
    snprintf(t[CH_AGC], 16, "%s", AGCS[S->agc_mode < AGC_COUNT ? S->agc_mode : 0]);
    snprintf(t[CH_NB], 16, "NB"); snprintf(t[CH_SQL], 16, "SQL");
    snprintf(t[CH_NOTCH], 16, "NOTCH"); snprintf(t[CH_PRE], 16, "PRE"); snprintf(t[CH_ANT], 16, "HI-Z");
    snprintf(t[CH_ATT], 16, "ATT %d", S->att_db);
    snprintf(t[CH_TOUCH], 16, "TOUCH OFF"); snprintf(t[CH_OUT], 16, "%s", S->out == OUT_HP ? "HP" : "SPK+HP");
    int mon_live = 0;
    if (s_mon_on) sigmon_count(&s_mon, mon_now(), &mon_live);
    snprintf(t[CH_MON], 16, "%s %d", s_scan == UI_SCAN_RUN ? "SCAN" : "MON", mon_live);
    show[CH_MODE] = show[CH_FLT] = show[CH_AGC] = true;
    show[CH_TOUCH] = s_touch_off; show[CH_OUT] = S->out != OUT_SPK;
    show[CH_NB] = S->nb_on; show[CH_SQL] = S->sql_on; show[CH_NOTCH] = S->notch_on;
    show[CH_PRE] = S->preamp; show[CH_ANT] = S->ant_hiz; show[CH_ATT] = S->att_db > 0;
    show[CH_MON] = s_mon_on;
    char key[96]; int k = 0;
    for (int i = 0; i < CH_N; ++i) if (show[i]) k += snprintf(key + k, sizeof key - (size_t)k, "%s,", t[i]);
    k += snprintf(key + k, sizeof key - (size_t)k, "%d,%d", S->sql_on && !ST->squelch_open, S->smeter_dial);
    const int x1 = S->smeter_dial ? CHIP_X1_DIAL : CHIP_X1;
    if (!changed(E_CHIPS, key)) return;
    gfx_fill(CX, CHIP_Y - 1, x1 - CX, CHIP_H + 2, BG);
    int x = FQ_X;
    for (int i = 0; i < CH_N; ++i) {
        s_chip_w[i] = 0;
        if (!show[i]) continue;
        int w = tiny_w(t[i]) + 8;
        if (x + w > x1) continue;                       /* no room (the SNR or the dial): not shown */
        gfx_color_t fg = FG, bg = BG, br = LINE;
        if (i == CH_MODE) { fg = ACC_DK; bg = ACC; br = ACC; }
        else if (i == CH_TOUCH) { fg = AMBER; br = AMBER; }
        else if (i >= CH_OUT) { fg = ACC; br = ACC; }
        if (i == CH_SQL && !ST->squelch_open) { fg = AMBER; br = AMBER; }   /* squelch closed */
        gfx_fill(x, CHIP_Y, w, CHIP_H, bg); gfx_rect(x, CHIP_Y, w, CHIP_H, br);
        gfx_text(x + 4, CHIP_Y + 1, &font_tiny, t[i], fg, bg);
        s_chip_x[i] = x; s_chip_w[i] = w;
        x += w + 4;
    }
}

static float sm_frac(float dbm)                  /* S-meter scale: S0 = -127 dBm .. S9+60 = -13 dBm */
{
    float v = (dbm + 127.0f) / (127.0f - 13.0f);
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

/* Peak hold: the highest level stays for 1.2 s, then falls one bar segment (114 dB / 22) every
 * 60 ms, as in DL8LDN's old S-meter peak hold. The bar marks the highest segment, the dial a
 * short tick on the arc above the needle. The steps are counted from the time, not the frames:
 * the screen updates about every 50 ms, and one step a frame fell at half the rate. */
#define SM_PEAK_HOLD_MS 1200u
#define SM_PEAK_STEP_MS 60u
#define SM_PEAK_DROP_DB ((127.0f - 13.0f) / (float)SM_SEGS)
static float s_pk_dbm = -127.0f;                /* the held level after s_pk_n steps */
static uint32_t s_pk_t, s_pk_n;                  /* when it was reached; steps fallen since */
static bool s_pk_ok;

static void smeter_peak(float dbm)
{
    if (dbm < -127.0f) dbm = -127.0f;
    if (dbm > -13.0f) dbm = -13.0f;
    if (!s_pk_ok || dbm >= s_pk_dbm) { s_pk_ok = true; s_pk_dbm = dbm; s_pk_t = (uint32_t)ST->now_ms; s_pk_n = 0; return; }
    const uint32_t held = (uint32_t)ST->now_ms - s_pk_t;
    if (held <= SM_PEAK_HOLD_MS) return;
    const uint32_t due = 1u + (held - SM_PEAK_HOLD_MS - 1u) / SM_PEAK_STEP_MS;   /* steps by now: the first as the hold ends */
    if (due > s_pk_n) {
        s_pk_dbm -= (float)(due - s_pk_n) * SM_PEAK_DROP_DB;
        s_pk_n = due;
        if (s_pk_dbm < dbm) s_pk_dbm = dbm;
    }
}

/* ---- analogue S-meter: a needle dial in the bar's place, swapped with it by a tap on the
 * S-meter (S->smeter_dial). After a patch by PR2RG (issue #25).
 * Layout (VK3TR's mock-up, 2026-12-29): the S reading and the dBm where the bar has them
 * (font_small, rows 2..19), and under them the dial, left-right symmetrical about the
 * S-meter's middle (x 346), in x 264..427, rows 20..61: it reaches into the chip row, whose
 * chips then end at x 262. The arc is half an ellipse (Rx 82 px, Ry 36 px, +-81 degrees),
 * its top at row 20 and its ends at the space's edges at row 50, around a pivot and hub at
 * row 56; fitted to the mock-up's arc (its edge drops 3.7 / 12 / 28 px at 40 / 60 / 80 px
 * from the middle, the ellipse 4.6 / 11.4 / 28), 2 px lower to stay clear of the readings.
 * The dial is computed pixel by pixel as the strip is sent, so it needs no picture in RAM
 * (RAM is nearly full). The arc, the ticks and the numbers do not change, so a moving needle
 * redraws only the pixels near its old and new places: the window is cut into bands of
 * DL_BAND rows, and each band is sent from the leftmost to the rightmost needle pixel in it.
 * Colours are the theme's, as the bar's. */
#define DL_X      (SM_X - 2)                     /* dial window: the S-meter's whole width, x 264..427, */
#define DL_W      (CX1 - DL_X)                   /* rows 20..61 (under the readings, to the chip row's foot) */
#define DL_Y      20
#define DL_H      (CHIP_Y + CHIP_H - DL_Y)
#define DL_PX     (DL_W / 2)                     /* pivot, in the window */
#define DL_PY     36                             /* (row 56) */
#define DL_RX     82.0f                          /* the arc's outer edge: an ellipse around the pivot */
#define DL_RY     36.0f
#define DL_A0     (-1.414f)                      /* the arc: -81 .. +81 degrees (of the ellipse's angle) */
#define DL_A1     (1.414f)
#define DL_F9     0.47f                          /* S0..S9 take this much of the arc, S9+60 the rest */
#define DL_N0     4.0f                           /* the needle runs from the hub ... */
#define DL_HUB    4.0f                           /* the hub's radius */
#define DL_HW     1.6f                           /* the needle's half width (1.2 px solid, a soft edge) */
#define DL_BAND   6                              /* rows per band of a needle-only redraw */
#define DL_NLB    8                              /* numbers: S1 3 5 7 9, then 20 40 60 dB over S9 */
#define DL_NT     8                              /* long ticks, at the numbers */
#define DL_NM     7                              /* short ticks: S2 S4 S6 S8, +10 +30 +50 */
#define DL_PK_LEN 9.0f                           /* peak marker: this long along the arc ... */
#define DL_PK_GAP 2.0f                           /* ... ending this far inside the outer edge */
#define DL_PK_HW  1.4f                           /* its half width */
static const float DL_TICK[DL_NT]  = { -121, -109, -97, -85, -73, -53, -33, -13 };
static const float DL_MINOR[DL_NM] = { -115, -103, -91, -79, -63, -43, -23 };
static const char *const DL_LBL[DL_NLB] = { "1", "3", "5", "7", "9", "20", "40", "60" };

typedef struct {
    int x0, y0;                                  /* the strip's first column and row, in the window
                                                  * (gfx_rows counts rows from the strip's top) */
    float sn, cn, len;                           /* needle direction (a unit vector) and length */
    bool pk_on;                                  /* peak-hold marker above the needle */
    float psn, pcn, plen;                        /* peak marker direction and length */
    float s9a, tick[DL_NT], minor[DL_NM];        /* angles, once per redraw and not per pixel */
    struct { float x, y, nx, ny; } tk[DL_NT + DL_NM];   /* ticks: the edge point and outward normal */
    gfx_color_t bg, fg, dim, lo, hi, pk_c;       /* the theme's, read once */
    struct { int x, y, w; const char *t; gfx_color_t c; } lb[DL_NLB];
    const gfx_font_t *f;
} dial_ctx;

/* The dial reads in S units like an old meter: S0..S9 (6 dB each) take the first 47 % of the
 * arc, the 60 dB over S9 the rest, so the needle moves by S and not by dBm. */
static float dl_angle(float dbm)
{
    if (dbm < -127.0f) dbm = -127.0f;
    if (dbm > -13.0f) dbm = -13.0f;
    const float pos = dbm <= -73.0f ? (dbm + 127.0f) / 54.0f * DL_F9 : DL_F9 + (dbm + 73.0f) / 60.0f * (1.0f - DL_F9);
    return DL_A0 + pos * (DL_A1 - DL_A0);
}

/* the outer edge at angle a, from the pivot (pixels) */
static void dl_edge(float a, float *ex, float *ey) { *ex = DL_RX * sinf(a); *ey = -DL_RY * cosf(a); }
/* ... and the outward normal there (a unit vector) */
static void dl_normal(float a, float *nx, float *ny)
{
    const float gx = sinf(a) / DL_RX, gy = -cosf(a) / DL_RY, l = sqrtf(gx * gx + gy * gy);
    *nx = gx / l; *ny = gy / l;
}

static gfx_color_t dl_mix(gfx_color_t a, gfx_color_t b, int k)       /* k 0..255 of b over a */
{
    int r = (int)((a >> 16) & 255) * (255 - k) + (int)((b >> 16) & 255) * k;
    int g = (int)((a >> 8) & 255) * (255 - k) + (int)((b >> 8) & 255) * k;
    int bl = (int)(a & 255) * (255 - k) + (int)(b & 255) * k;
    return RGB(r / 255, g / 255, bl / 255);
}

static void dial_row(int srow, uint8_t *p, int w, void *vctx)
{
    const dial_ctx *d = vctx;
    const int row = d->y0 + srow;
    const float ry = (float)(row - DL_PY), v = ry / DL_RY;
    for (int i = 0; i < w; ++i) {
        const int x = d->x0 + i;
        gfx_color_t c = d->bg;
        const float rx = (float)(x - DL_PX), u = rx / DL_RX, rn2 = u * u + v * v;
        if (rn2 <= 1.0f && ry <= 0.5f) {                                /* inside the outer edge */
            /* depth: the distance inside the edge, along its normal (the ellipse's F = u^2 + v^2:
             * (1 - F) / |grad F| near the edge) */
            const float gx = rx / (DL_RX * DL_RX), gy = ry / (DL_RY * DL_RY);
            const float dp = (1.0f - rn2) / (2.0f * sqrtf(gx * gx + gy * gy));
            if (dp < 10.0f) {
                const float a = atan2f(u, -v);
                if (a >= DL_A0 - 0.01f && a <= DL_A1 + 0.01f && dp >= 1.0f && dp < 4.0f)
                    c = a > d->s9a ? d->hi : d->lo;                                  /* the coloured arc */
                for (int k = 0; k < DL_NT + DL_NM; ++k) {                        /* ticks, across the arc */
                    const float qx = rx - d->tk[k].x, qy = ry - d->tk[k].y;
                    const float in = -(qx * d->tk[k].nx + qy * d->tk[k].ny), along = fabsf(qx * d->tk[k].ny - qy * d->tk[k].nx);
                    if (along < 0.7f && in >= 0.0f && in < (k < DL_NT ? 9.0f : 6.0f))
                        c = k < DL_NT ? (k > 4 ? d->hi : d->fg) : d->dim;
                }
            }
        }
        for (int k = 0; k < DL_NLB; ++k) {                                         /* the numbers */
            const int lx = x - d->lb[k].x, ly = row - d->lb[k].y;
            if (lx < 0 || ly < 0 || lx >= d->lb[k].w || ly >= d->f->h) continue;
            const char *q = strchr(d->f->chars, d->lb[k].t[lx / d->f->w]);
            if (!q) continue;
            const int al = gfx_glyph_alpha(d->f, &d->f->glyphs[q - d->f->chars], lx % d->f->w, ly);
            if (al) c = dl_mix(c, d->lb[k].c, al * 17);
        }
        const float t = rx * d->sn - ry * d->cn, pe = fabsf(rx * d->cn + ry * d->sn);   /* along, across */
        if (t >= DL_N0 && t <= d->len && pe < DL_HW)                              /* the needle */
            c = dl_mix(c, d->fg, pe < DL_HW - 1.0f ? 255 : (int)((DL_HW - pe) * 255.0f));
        if (d->pk_on) {                                                           /* peak-hold marker */
            const float pt = rx * d->psn - ry * d->pcn, ppe = fabsf(rx * d->pcn + ry * d->psn);
            if (pt >= d->plen - DL_PK_LEN && pt <= d->plen - DL_PK_GAP && ppe < DL_PK_HW)
                c = dl_mix(c, d->pk_c, ppe < DL_PK_HW - 0.8f ? 255 : (int)((DL_PK_HW - ppe) * (255.0f / 0.8f)));
        }
        const float hr = sqrtf(rx * rx + ry * ry);                                 /* the hub */
        if (hr < DL_HUB + 0.5f) c = dl_mix(c, d->fg, hr < DL_HUB - 0.5f ? 255 : (int)((DL_HUB + 0.5f - hr) * 255.0f));
        gfx_put(p + i * 3, c);
    }
}

/* The needle at angle a: its direction (a unit vector, cn up) and length. */
static void dl_needle(float a, float *sn, float *cn, float *len)
{
    float ex, ey; dl_edge(a, &ex, &ey);
    const float l = sqrtf(ex * ex + ey * ey);
    *sn = ex / l; *cn = -ey / l; *len = l - 2.0f;
}

/* The columns of the needle at angle a in rows y0..y1 (window), with its width and the hub:
 * false if none. */
static bool dl_span(float a, int y0, int y1, int *xa, int *xb)
{
    float sn, cn, len; dl_needle(a, &sn, &cn, &len);                   /* cn >= 0.07: it points up */
    /* rows to centre-line lengths, widened by the needle's half width: a flat needle's edge
     * reaches up to DL_HW rows above and below its centre line */
    float t0 = ((float)DL_PY - (float)y1 - 1.0f - DL_HW) / cn, t1 = ((float)DL_PY - (float)y0 + 1.0f + DL_HW) / cn;
    if (t0 < 0.0f) t0 = 0.0f;
    if (t1 > len) t1 = len;
    if (t0 > t1) return false;
    const float u = (float)DL_PX + t0 * sn, v = (float)DL_PX + t1 * sn;
    *xa = (int)floorf((u < v ? u : v) - DL_HW - 1.0f - (t0 < DL_HUB + 1.0f ? DL_HUB : 0.0f));
    *xb = (int)ceilf((u < v ? v : u) + DL_HW + 1.0f + (t0 < DL_HUB + 1.0f ? DL_HUB : 0.0f));
    return true;
}

/* The columns of a radial segment along angle a at distances ta..tb (along the needle direction),
 * half width hw, in rows y0..y1 (window): false if none. */
static bool dl_range_span(float a, float ta, float tb, float hw, int y0, int y1, int *xa, int *xb)
{
    float sn, cn, len; dl_needle(a, &sn, &cn, &len);
    if (tb > len) tb = len;
    float t0 = ((float)DL_PY - (float)y1 - 1.0f - hw) / cn, t1 = ((float)DL_PY - (float)y0 + 1.0f + hw) / cn;
    if (t0 < ta) t0 = ta;
    if (t1 > tb) t1 = tb;
    if (t0 > t1) return false;
    const float u = (float)DL_PX + t0 * sn, v = (float)DL_PX + t1 * sn;
    *xa = (int)floorf((u < v ? u : v) - hw - 1.0f);
    *xb = (int)ceilf((u < v ? v : u) + hw + 1.0f);
    return true;
}

/* the columns of the peak-hold marker at angle a in rows y0..y1 (window) */
static bool dl_mark_span(float a, int y0, int y1, int *xa, int *xb)
{
    float sn, cn, len; dl_needle(a, &sn, &cn, &len);
    return dl_range_span(a, len - DL_PK_LEN, len - DL_PK_GAP, DL_PK_HW, y0, y1, xa, xb);
}

/* the S reading (over S9 in amber) at the left and the dBm at the right, rows 2..19: the bar's
 * and the dial's */
static void sm_reading(const char *s, const char *over, const char *db)
{
    gfx_fill(SM_X - 2, 2, CX1 - SM_X + 2, font_small.h, BG);
    gfx_text(SM_X, 2, &font_small, s, FG, BG);
    if (over[0]) gfx_text(SM_X + small_w(s), 2, &font_small, over, AMBER, BG);
    gfx_text(SM_X + SM_W - small_w(db), 2, &font_small, db, FG, BG);
}

static float s_needle_dbm;                       /* the needle's own position (a little inertia) */
static float s_dial_drawn = 99.0f;               /* the needle angle on the screen; 99: none */
static float s_pk_drawn = 99.0f;                 /* the peak marker angle on the screen; 99: none */
static bool s_pk_drawn_on;
static uint32_t s_needle_ms;

static void draw_dial(bool full)
{
    float target = ST->smeter_dbm;
    if (target < -127.0f) target = -127.0f;
    if (target > -13.0f) target = -13.0f;
    /* inertia in time, not per frame: up fast (25 ms), down slower (120 ms); on a full redraw
     * (start, the swap from the bar) it starts where the signal is, with no run-up from S0 */
    const uint32_t dt = ST->now_ms - s_needle_ms; s_needle_ms = ST->now_ms;
    if (full || s_dial_drawn > 9.0f) s_needle_dbm = target;
    else {
        const float tau = target > s_needle_dbm ? 25.0f : 120.0f, k = (float)dt / ((float)dt + tau);
        s_needle_dbm += (target - s_needle_dbm) * k;
        if (fabsf(target - s_needle_dbm) < 0.4f) s_needle_dbm = target;
    }
    const float ang = dl_angle(s_needle_dbm);
    const bool pk_on = s_pk_dbm > target + 0.05f;
    const float pk_ang = dl_angle(s_pk_dbm);
    /* a move of under half a pixel at the tip is not drawn, unless the needle has come to rest
     * there: at rest it is always where a full redraw would put it */
    const bool whole = full || s_dial_drawn > 9.0f;
    const bool needle_moved = fabsf(ang - s_dial_drawn) >= 0.5f / DL_RX || (s_needle_dbm == target && ang != s_dial_drawn);
    const bool pk_moved = pk_on != s_pk_drawn_on || (pk_on && fabsf(pk_ang - s_pk_drawn) >= 0.5f / DL_RX);
    if (whole || needle_moved || pk_moved) {
        dial_ctx d;
        dl_needle(ang, &d.sn, &d.cn, &d.len);
        d.pk_on = pk_on;
        if (pk_on) dl_needle(pk_ang, &d.psn, &d.pcn, &d.plen);
        d.s9a = dl_angle(-73.0f);
        for (int k = 0; k < DL_NT; ++k) d.tick[k] = dl_angle(DL_TICK[k]);
        for (int k = 0; k < DL_NM; ++k) d.minor[k] = dl_angle(DL_MINOR[k]);
        d.bg = BG; d.fg = FG; d.dim = DIM; d.lo = SMETER_C; d.hi = AMBER;
        d.pk_c = (SMETER_C == FG) ? AMBER : FG;
        d.f = gfx_font(&font_tiny);
        for (int k = 0; k < DL_NT + DL_NM; ++k) {
            const float a = k < DL_NT ? d.tick[k] : d.minor[k - DL_NT];
            dl_edge(a, &d.tk[k].x, &d.tk[k].y); dl_normal(a, &d.tk[k].nx, &d.tk[k].ny);
        }
        for (int k = 0; k < DL_NLB; ++k) {                       /* 13 px inside the edge, on its normal */
            const float cx = d.tk[k].x - 13.0f * d.tk[k].nx, cy = d.tk[k].y - 13.0f * d.tk[k].ny;
            d.lb[k].t = DL_LBL[k]; d.lb[k].w = (int)strlen(DL_LBL[k]) * d.f->w;
            d.lb[k].x = DL_PX + (int)lroundf(cx) - d.lb[k].w / 2;
            d.lb[k].y = DL_PY + (int)lroundf(cy) - d.f->h / 2;
            d.lb[k].c = k > 4 ? d.hi : d.fg;
        }
        if (whole) {
            d.x0 = d.y0 = 0; gfx_rows(DL_X, DL_Y, DL_W, DL_H, dial_row, &d);
        } else
            for (int y0 = 0; y0 < DL_H; y0 += DL_BAND) {                    /* near the needle and the peak marker */
                const int y1 = y0 + DL_BAND - 1 < DL_H - 1 ? y0 + DL_BAND - 1 : DL_H - 1;
                int a0, b0, xa = 0, xb = -1;
                if (dl_span(s_dial_drawn, y0, y1, &a0, &b0)) { xa = a0; xb = b0; }
                if (dl_span(ang, y0, y1, &a0, &b0)) { if (xb < xa) { xa = a0; xb = b0; } else { if (a0 < xa) xa = a0; if (b0 > xb) xb = b0; } }
                if (s_pk_drawn_on && dl_mark_span(s_pk_drawn, y0, y1, &a0, &b0)) { if (xb < xa) { xa = a0; xb = b0; } else { if (a0 < xa) xa = a0; if (b0 > xb) xb = b0; } }
                if (pk_on && dl_mark_span(pk_ang, y0, y1, &a0, &b0)) { if (xb < xa) { xa = a0; xb = b0; } else { if (a0 < xa) xa = a0; if (b0 > xb) xb = b0; } }
                if (xb < xa) continue;
                if (xa < 0) xa = 0;
                if (xb > DL_W - 1) xb = DL_W - 1;
                if (xa > xb) continue;
                d.x0 = xa; d.y0 = y0;
                gfx_rows(DL_X + xa, DL_Y + y0, xb - xa + 1, y1 - y0 + 1, dial_row, &d);
            }
        s_dial_drawn = ang;
        s_pk_drawn_on = pk_on;
        s_pk_drawn = pk_on ? pk_ang : 99.0f;
    }
    /* the readings where the bar has them: the dial is all below row 20 */
    const float dbm = ST->smeter_dbm;
    char b[48], s[16], over[16] = "", db[16];
    if (dbm >= -76.0f) { snprintf(s, sizeof s, "S9"); int o = (int)floorf(dbm + 73.0f + 0.5f); if (o > 0) snprintf(over, sizeof over, "+%d", o); }
    else { int su = (int)floorf((dbm + 127.0f) / 6.0f + 0.5f); snprintf(s, sizeof s, "S%d", su < 0 ? 0 : su); }
    snprintf(db, sizeof db, "%d dBm", (int)(dbm < 0 ? dbm - 0.5f : dbm + 0.5f));
    snprintf(b, sizeof b, "%s%s|%s", s, over, db);
    if (changed(E_SLAB, b)) sm_reading(s, over, db);
}

/* S-meter: the bar or the dial (S->smeter_dial, a tap on it swaps them).
 * Bar: the S reading (over S9 in amber) and dBm on top, a bar of segments (teal to S9,
 * amber above), the scale under it; the SNR at the right of the chip row. The dial takes
 * the whole space, with its readings in the top corners; it shows no SNR. */
static bool s_sm_redo;                           /* the style was just swapped */
static void draw_smeter(void)
{
    char b[48];
    const bool redo = s_sm_redo;
    smeter_peak(ST->smeter_dbm);
    if (redo) {
        s_sm_redo = false;
        gfx_fill(SM_X - 2, 0, CX1 - SM_X + 2, CHIP_Y + CHIP_H, BG); /* the S-meter's space, to the chip row's foot */
        s_cache[E_SLAB][0] = s_cache[E_SMETER][0] = s_cache[E_SNR][0] = s_cache[E_CHIPS][0] = 0;
        s_dial_drawn = 99.0f;
        s_pk_drawn = 99.0f;
        s_pk_drawn_on = false;
    }
    if (S->smeter_dial) { draw_dial(s_full || redo); return; }
    if (s_full || redo) {
        gfx_fill(SM_X - 2, 0, CX1 - SM_X + 2, CHIP_Y - 1, BG);
        static const struct { const char *t; float dbm; } L[] = {
            { "1", -121 }, { "3", -109 }, { "5", -97 }, { "7", -85 }, { "9", -73 }, { "+20", -53 }, { "40", -33 }, { "60", -13 } };
        for (unsigned i = 0; i < sizeof L / sizeof L[0]; ++i) {
            int x = SM_X + (int)(sm_frac(L[i].dbm) * SM_W) - tiny_w(L[i].t) / 2;
            if (x + tiny_w(L[i].t) > SM_X + SM_W) x = SM_X + SM_W - tiny_w(L[i].t);
            gfx_text(x, 30, &font_tiny, L[i].t, L[i].dbm > -73 ? AMBER : FG, BG);
        }
    }
    float dbm = ST->smeter_dbm;
    char s[16], over[16] = "";
    /* the nearest S unit (6 dB each, S9 = -73 dBm): S9 covers -76 .. -70 dBm, as the dBm beside it rounds */
    if (dbm >= -76.0f) { snprintf(s, sizeof s, "S9"); int o = (int)floorf(dbm + 73.0f + 0.5f); if (o > 0) snprintf(over, sizeof over, "+%d", o); }
    else { int su = (int)floorf((dbm + 127.0f) / 6.0f + 0.5f); snprintf(s, sizeof s, "S%d", su < 0 ? 0 : su); }
    char db[16]; snprintf(db, sizeof db, "%d dBm", (int)(dbm < 0 ? dbm - 0.5f : dbm + 0.5f));
    snprintf(b, sizeof b, "%s%s|%s", s, over, db);
    if (changed(E_SLAB, b)) sm_reading(s, over, db);
    int lit = (int)(sm_frac(dbm) * SM_SEGS + 0.5f), s9 = (int)(sm_frac(-73) * SM_SEGS + 0.5f);
    int pk = (int)(sm_frac(s_pk_dbm) * SM_SEGS + 0.5f);
    if (pk < lit) pk = lit;
    snprintf(b, sizeof b, "%d.%d", lit, pk);
    if (changed(E_SMETER, b)) {
        int sw = SM_W / SM_SEGS;
        const gfx_color_t pkc = (SMETER_C == FG) ? AMBER : FG;
        for (int i = 0; i < SM_SEGS; ++i)
            gfx_fill(SM_X + i * sw, 22, sw - 1, 6,
                     i < lit ? (i < s9 ? SMETER_C : AMBER)
                             : (i == pk - 1 && pk > lit) ? pkc : LINE);
    }
    /* "SNR" and "dB" at fixed places, the number right-aligned between them (room for "-99") */
    snprintf(b, sizeof b, "%d", (int)(ST->snr_db + 0.5f));
    if (changed(E_SNR, b)) {
        const int x1 = SM_X + SM_W, xdb = x1 - tiny_w("dB"), xs = x1 - 72;
        gfx_fill(xs, CHIP_Y, x1 - xs + 2, CHIP_H, BG);
        gfx_text(xs, CHIP_Y + 1, &font_tiny, "SNR", FG, BG);
        gfx_text(xdb - tiny_w(" ") - tiny_w(b), CHIP_Y + 1, &font_tiny, b, FG, BG);
        gfx_text(xdb, CHIP_Y + 1, &font_tiny, "dB", FG, BG);
    }
}

/* ---------------------------------------------------------------- navigation rail */
static const char *const NAV_T[6] = { "BAND", "MODE", "FILTER", "DSP", "DECODE", "MENU" };
static const char *const ICONS[6][16] = {
    { "................", "...##########...", "..#..........#..", ".#...######...#.", "....#......#....", "......####......",
      ".......##.......", ".......##.......", "......#..#......", "......#..#......", ".....#....#.....", ".....#....#.....",
      "....#......#....", "....#......#....", "...#........#...", "................" },
    { "................", "................", "................", "..##........##..", ".#..#......#..#.", "#....#....#....#",
      "#....#....#....#", ".....#....#.....", "......#..#......", "......#..#......", ".......##.......", "................",
      "................", "................", "................", "................" },
    { "................", ".##############.", "..#..........#..", "...#........#...", "....#......#....", ".....#....#.....",
      "......#..#......", "......#..#......", "......#..#......", "......#..#......", "......#..#......", "......####......",
      "................", "................", "................", "................" },
    { "................", "...#....#....#..", "...#....#....#..", "...#...###...#..", "...#...###...#..", "...#...###...#..",
      "...#....#...###.", "...#....#...###.", "..###...#...###.", "..###...#....#..", "..###...#....#..", "...#....#....#..",
      "...#....#....#..", "...#....#....#..", "................", "................" },
    { "................", "................", ".##############.", ".##############.", "................", "................",
      ".##########.....", ".##########.....", "................", "................", ".############...", ".############...",
      "................", "................", "................", "................" },
    { "................", ".......##.......", "...#..####..#...", "..###.####.###..", "...##########...", "....###..###....",
      ".####......####.", ".###........###.", ".###........###.", ".####......####.", "....###..###....", "...##########...",
      "..###.####.###..", "...#..####..#...", ".......##.......", "................" },
};
static int nav_y(int i) { return i * 320 / 6; }
static int nav_active(void)
{
    switch (s_view) {
    case V_BAND: return 0;
    case V_MODE: return 1;
    case V_FILTER: return 2;
    case V_DSP: return 3;
    case V_DECODER: case V_SONDE: case V_MONITOR: return 4;
    case V_SETUP: case V_CLOCK: case V_GRID: case V_HW: return 5;
    default: return -1;
    }
}
static void draw_nav(void)
{
    char b[8]; snprintf(b, sizeof b, "%d", nav_active());
    if (!changed(E_NAV, b)) return;
    int act = nav_active();
    for (int i = 0; i < 6; ++i) {
        int y = nav_y(i), h = nav_y(i + 1) - y;
        bool on = i == act;
        gfx_color_t bg = on ? ACC_BG : SURF, fg = on ? ACC : FG;
        gfx_fill(0, y, NAV_W - 1, h, bg);
        icon((NAV_W - 1 - 16) / 2, y + 10, ICONS[i], fg);
        gfx_text((NAV_W - 1 - tiny_w(NAV_T[i])) / 2, y + 31, &font_tiny, NAV_T[i], fg, bg);
    }
    gfx_fill(NAV_W - 1, 0, 1, 320, LINE2);
}

/* ---------------------------------------------------------------- knob rail
 * Beside the two knobs: what each does now and what its push does. Above them the
 * UTC clock and the battery (tap: its voltage for 2 s); below, the audio output (tap
 * cycles) and the settings-saved dot. */
#define KB_X   (RAIL_X + 4)
#define KB_W   44
#define KB1_Y  70
#define KB2_Y  176
#define KB_H   44
bool ui_batt_volts_shown(void)
{
    if (s_batt_until && (int32_t)(s_batt_until - ST->now_ms) <= 0) s_batt_until = 0;
    return s_batt_until != 0;
}

static void knob_jobs(char *l1, char *v1, char *p1, char *l2, char *v2, char *p2)   /* 16 bytes each */
{
    uint32_t st = ui_steps[S->step_i];
    snprintf(l1, 16, "TUNE");
    if (st >= 1000 && st % 1000) snprintf(v1, 16, "%lu.%luk", (unsigned long)(st / 1000), (unsigned long)(st % 1000 / 100));
    else if (st >= 1000) snprintf(v1, 16, "%luk", (unsigned long)(st / 1000)); else snprintf(v1, 16, "%lu Hz", (unsigned long)st);
    snprintf(p1, 16, "step");
    if (S->stn_jump && stn_shown()) { snprintf(l1, 16, "JUMP"); snprintf(v1, 16, "station"); }
    snprintf(l2, 16, "VOL"); snprintf(v2, 16, "%d", S->volume); snprintf(p2, 16, "touch");   /* press: touch panel off / on; hold: output */
    int wstep = S->mode == DM_WFM ? 500 : 50;
    switch (s_view) {
    case V_FILTER:
        snprintf(l1, 16, "LOW"); snprintf(v1, 16, "+-%d", 50); snprintf(p1, 16, "done");
        snprintf(l2, 16, "HIGH"); snprintf(v2, 16, "+-%d", wstep); snprintf(p2, 16, "done");
        break;
    case V_SETUP: case V_DSP:
        snprintf(l1, 16, "SELECT"); snprintf(v1, 16, "row"); snprintf(p1, 16, "back");
        snprintf(l2, 16, s_sel >= 0 ? "ADJUST" : "VOL"); if (s_sel >= 0) snprintf(v2, 16, "value");
        snprintf(p2, 16, "back");
        if (!cur_cat()->n) { snprintf(l1, 16, "SCROLL"); snprintf(v1, 16, "text"); snprintf(l2, 16, "VOL"); snprintf(v2, 16, "%d", S->volume); }   /* Credits */
        break;
    case V_BAND:
        snprintf(l1, 16, "PAGE"); snprintf(v1, 16, "tab"); snprintf(p1, 16, "back"); snprintf(p2, 16, "back");
        break;
    case V_DECODER: case V_SONDE:
        snprintf(l2, 16, "SELECT"); snprintf(v2, 16, "decoder"); snprintf(p1, 16, "back"); snprintf(p2, 16, "back");
        break;
    case V_MONITOR:
        snprintf(l1, 16, "PAGE"); snprintf(v1, 16, "rows"); snprintf(p1, 16, "back"); snprintf(p2, 16, "back");
        break;
    case V_CLOCK: case V_GRID:
        snprintf(l1, 16, "FIELD"); snprintf(v1, 16, "<- ->"); snprintf(p1, 16, "back");
        snprintf(l2, 16, "VALUE"); snprintf(v2, 16, "+ -"); snprintf(p2, 16, "back");
        break;
    case V_MODE: case V_KEYPAD: case V_HW:
        snprintf(p1, 16, "back"); snprintf(p2, 16, "back");
        break;
    default: break;
    }
}

static void knob_box(int e, int y, const char *l, const char *v, const char *p, bool acc)
{
    char key[64]; snprintf(key, sizeof key, "%s|%s|%s", l, v, p);
    if (!changed(e, key)) return;
    gfx_color_t bg = acc ? ACC_BG : RAISE, vc = acc ? ACC : FG;
    gfx_fill(RAIL_X + 1, y - 2, RAIL_W - 1, KB_H + 22, SURF);
    gfx_fill(KB_X, y, KB_W, KB_H, bg);
    gfx_text(KB_X + (KB_W - tiny_w(l)) / 2, y + 5, &font_tiny, l, FG, bg);
    const gfx_font_t *f = small_w(v) <= KB_W - 2 ? &font_small : &font_tiny;
    gfx_text(KB_X + (KB_W - gfx_text_width(f, v)) / 2, y + 22, f, v, vc, bg);
    int pw = tiny_w(p) + 6, px = RAIL_X + 1 + (RAIL_W - 1 - pw) / 2;
    gfx_fill(px, y + KB_H + 8, 3, 3, DIM);                       /* a push: dot, then what it does */
    gfx_text(px + 6, y + KB_H + 3, &font_tiny, p, FG, SURF);
}

static void draw_rail(void)
{
    char b[32];
    if (s_full) { gfx_fill(RAIL_X, 0, 1, 320, LINE2); gfx_fill(RAIL_X + 1, 0, RAIL_W - 1, 320, SURF); }
    int64_t t = ST->utc_ms / 1000;
    snprintf(b, sizeof b, "%02d:%02d", (int)((t / 3600) % 24), (int)((t / 60) % 60));
    if (changed(E_CLOCK, b)) {
        gfx_fill(RAIL_X + 1, 2, RAIL_W - 1, 34, SURF);
        gfx_text(RAIL_X + 1 + (RAIL_W - 1 - small_w(b)) / 2, 4, &font_small, b, FG, SURF);
        gfx_text(RAIL_X + 1 + (RAIL_W - 1 - tiny_w("UTC")) / 2, 21, &font_tiny, "UTC", FG, SURF);
    }
    bool volts = ui_batt_volts_shown();
    unsigned long cv = (ST->batt_mv + 5u) / 10u;
    if (volts) { if (ST->batt_mv) snprintf(b, sizeof b, "%lu.%02luV", cv / 100u, cv % 100u); else snprintf(b, sizeof b, "-.--V"); }
    else if (ST->batt_pct >= 0) snprintf(b, sizeof b, "%d%%", ST->batt_pct > 100 ? 100 : ST->batt_pct);
    else snprintf(b, sizeof b, "--");
    char key[40]; snprintf(key, sizeof key, "%s%d%d", b, ST->charging, volts);
    if (changed(E_BAT, key)) {
        gfx_fill(RAIL_X + 1, 40, RAIL_W - 1, 16, SURF);
        int p = ST->batt_pct < 0 ? 0 : ST->batt_pct > 100 ? 100 : ST->batt_pct;
        gfx_color_t c = ST->charging ? ACC : p > 15 ? FG : AMBER;
        if (volts) gfx_text(RAIL_X + 1 + (RAIL_W - 1 - tiny_w(b)) / 2, 41, &font_tiny, b, FG, SURF);
        else {
            int x = RAIL_X + 4;
            gfx_rect(x, 43, 14, 9, DIM); gfx_fill(x + 14, 45, 2, 5, DIM);
            gfx_fill(x + 2, 45, 10 * p / 100, 5, c);
            gfx_text(x + 19, 41, &font_tiny, b, FG, SURF);
        }
    }
    char l1[16], v1[16], p1[16], l2[16], v2[16], p2[16];
    knob_jobs(l1, v1, p1, l2, v2, p2);
    knob_box(E_KNOB1, KB1_Y, l1, v1, p1, true);
    knob_box(E_KNOB2, KB2_Y, l2, v2, p2, s_view == V_FILTER || (list_view() && s_sel >= 0));
    /* the noise-reduction box: NR OFF / NR (spectral) / NR N (neural); a tap steps it */
    const char *o = !S->nr_on ? "NR OFF" : S->nr_type == NR_TYPE_NEURAL ? "NR N" : "NR";
    if (changed(E_OUT, o)) {
        gfx_fill(RAIL_X + 1, 270, RAIL_W - 1, 20, SURF);
        gfx_rect(KB_X, 272, KB_W, 16, S->nr_on ? ACC : LINE);
        gfx_text(KB_X + (KB_W - tiny_w(o)) / 2, 273, &font_tiny, o, S->nr_on ? ACC : DIM, SURF);
    }
    bool flash = (int32_t)(ST->saved_flash_ms - ST->now_ms) > 0;
    snprintf(b, sizeof b, "%d%d", ST->dirty_settings, flash);
    if (changed(E_DOT, b)) gfx_fill(RAIL_X + 1 + (RAIL_W - 1 - 8) / 2, 300, 8, 8, ST->dirty_settings ? AMBER : flash ? ACC : SURF);
}

/* ---------------------------------------------------------------- content */
static void draw_content(void)
{
    if (s_view == V_MAIN) { draw_main_content(s_content_dirty); s_content_dirty = false; return; }
    if (s_view == V_HW && s_hw_dirty && !s_content_dirty) { draw_hw_lines(); return; }
    if (s_view == V_FILTER && !s_content_dirty) { filter_changed(); return; }
    if (s_view == V_MONITOR && !s_content_dirty) { if (ST->now_ms - s_mon_drawn >= 500u) draw_mon_table(); return; }
    if (!s_content_dirty) return;
    s_content_dirty = false;
    switch (s_view) {
    case V_SETUP: case V_DSP: draw_list(); return;
    case V_MODE:    draw_mode(); return;
    case V_BAND:    draw_band(); return;
    case V_CLOCK:   draw_clock(); return;
    case V_GRID:    draw_grid(); return;
    case V_HW:      draw_hw(); return;
    case V_FILTER:  draw_filter(); return;
    case V_KEYPAD:  draw_keypad(); return;
    case V_DECODER: draw_decoders(); return;
    case V_SONDE:   draw_sondes(); return;
    case V_MONITOR: draw_monitor(); return;
    default: return;
    }
}

/* ---------------------------------------------------------------- splash
 * "Cooee SDR / by VK3TR", shown at boot and when the display comes back on.
 * While it is up, ui_draw() and ui_full_redraw() draw nothing; ui_splash_end()
 * redraws the whole screen. */
static bool s_splash;

void ui_splash_show(void)
{
    static const char t1[] = "Cooee SDR", t2[] = "by VK3TR";
    const int h = font_title.h + 8 + font_sub.h, y = (320 - h) / 2;
    s_splash = true;
    gfx_fill(0, 0, 480, 320, BG);
    gfx_text((480 - gfx_text_width(&font_title, t1)) / 2, y, &font_title, t1, FREQ_C, BG);   /* orange, as the frequency */
    gfx_text((480 - gfx_text_width(&font_sub, t2)) / 2, y + font_title.h + 8, &font_sub, t2, FG, BG);
}

void ui_splash_end(void)
{
    if (!s_splash) return;
    s_splash = false;
    ui_full_redraw();
}

/* ---------------------------------------------------------------- azimuth view
 * Title line: the decoder and the frequency (tap: keypad), SCOPE / MAP at the right.
 * Panel: the selected spot (call, locator, SNR, distance, bearing, when heard), then
 * the spot count and home. */
static void draw_az_head(void)
{
    char big[16], sml[16], b[64];
    freq_text(S->freq_hz, big, sml);
    snprintf(b, sizeof b, "AZ|%s|%s%s|%d", dec_name(), big, sml, s_map_view);
    if (!changed(E_FREQ, b)) return;
    gfx_fill(CX, 0, CW, AZ_Y - 1, BG);
    int x = CX + 8, y = (AZ_Y - 2 - font_med.h) / 2;
    gfx_text(x, y, &font_med, dec_name(), ACC, BG); x += gfx_text_width(&font_med, dec_name()) + 12;
    gfx_text(x, y, &font_med, big, FREQ_C, BG); x += gfx_text_width(&font_med, big);
    gfx_text(x, y, &font_med, sml, FG, BG);
    draw_view_switch((AZ_Y - 2 - (INFO_H - 1)) / 2);
    gfx_fill(CX, AZ_Y - 2, CW, 1, LINE2);
}

static int az_line(int y, const gfx_font_t *f, const char *t, gfx_color_t c, gfx_color_t bg)
{
    if (gfx_text_width(f, t) > AZP_W - 8) f = &font_tiny;      /* a long call: smaller */
    gfx_text(AZP_X + 4, y, f, t, c, bg);
    return y + f->h + 3;
}

static void draw_az_panel(bool all)
{
    wm_sel_t s; bool sel = wm_sel_info(&s);
    char key[96], b[32];
    snprintf(key, sizeof key, "%d|%d|%s|%.0f|%ld|%s|%d", wm_spots(), wm_shown(), sel ? s.call : "", sel ? (double)s.snr : 0.0,
             sel ? (long)(s.t_ms / 60000) : 0L, S->qth, wm_home_ok());   /* no %lld: newlib-nano lacks it */
    static char last[96];
    if (!all && !strcmp(key, last)) return;
    snprintf(last, sizeof last, "%s", key);
    gfx_fill(AZP_X, AZ_Y, AZP_W, AZ_S, BG);
    const int ch = 4 * (font_tiny.h + 3) + font_small.h * 2 + 2 * 3 + 10;   /* the SELECTED card */
    int y = AZ_Y + 2;
    gfx_fill(AZP_X, y, AZP_W, ch, SURF); gfx_rect(AZP_X, y, AZP_W, ch, LINE);
    int ty = az_line(y + 4, &font_tiny, "SELECTED", FG, SURF);
    if (sel) {
        ty = az_line(ty, &font_small, s.call, FG, SURF);
        snprintf(b, sizeof b, "%.4s %+.0f dB", s.loc, (double)s.snr); ty = az_line(ty, &font_tiny, b, FG, SURF);
        snprintf(b, sizeof b, "%.0f km", (double)s.km); ty = az_line(ty, &font_small, b, ACC, SURF);
        snprintf(b, sizeof b, "bearing %.0f", (double)s.bearing); ty = az_line(ty, &font_tiny, b, FG, SURF);
        int64_t d = s.t_ms % 86400000LL; if (d < 0) d += 86400000LL;
        snprintf(b, sizeof b, "heard %02d:%02d", (int)(d / 3600000), (int)(d / 60000 % 60));
        az_line(ty, &font_tiny, b, FG, SURF);
    } else {
        ty = az_line(ty + 2, &font_tiny, "Tap a spot", FG, SURF);
        az_line(ty, &font_tiny, "on the map.", FG, SURF);
    }
    y += ch + 8;
    snprintf(b, sizeof b, "%d station%s", wm_spots(), wm_spots() == 1 ? "" : "s"); y = az_line(y, &font_tiny, b, FG, BG);
    y = az_line(y, &font_tiny, "last hour", FG, BG);
    if (wm_spots() > wm_shown()) { snprintf(b, sizeof b, "newest %d shown", wm_shown()); y = az_line(y, &font_tiny, b, FG, BG); }
    y += 4;
    snprintf(b, sizeof b, "home %.6s", wm_home_ok() ? S->qth : "not set"); y = az_line(y, &font_tiny, b, wm_home_ok() ? FG : AMBER, BG);
    if (wm_az_log()) {
        y = az_line(y, &font_tiny, "log scale,", FG, BG);
        y = az_line(y, &font_tiny, "rings 100,", FG, BG);
        y = az_line(y, &font_tiny, "1k, 10k km", FG, BG);
    } else {
        y = az_line(y, &font_tiny, "rings every", FG, BG);
        y = az_line(y, &font_tiny, "5000 km", FG, BG);
    }
    az_line(y + 4, &font_tiny, wm_az_log() ? "hold: linear" : "hold: log", DIM, BG);   /* a long press on the map switches */
}

/* ---------------------------------------------------------------- AIS chart (CHART / SCOPE)
 * Title line as AZIMUTH's (decoder, frequency; SCOPE at the right). The chart: a circle AC_D
 * across, north up, centred on the home locator; log range (ac_range) to AC_EDGE_KM at the rim,
 * one ring at AC_RING_KM, dotted north-south and east-west lines, N E S W inside the rim. Marks:
 * a vessel under way (over 0.5 kn) a triangle along its heading (else its course), one at rest a
 * dot, a base station a square, an aid to navigation a diamond; class A in the map's spot colour,
 * class B in the text colour, unheard for AC_STALE_MS dim, after AC_HIDE_MS none. Farther than
 * the rim: on the rim. The panel at the right: the selected sender's data, then the counts. */
#define AC_D   256                                     /* y 49 .. 304 */
#define AC_X   (CX + 4)
#define AC_Y   (AZ_Y + (320 - AZ_Y - AC_D) / 2)
#define ACP_X  (AC_X + AC_D + 8)                       /* panel: x 316 .. 425 */
#define ACP_W  (CX1 - 2 - ACP_X)
#define AC_MK_MAX AC_MAX

typedef struct {
    float x, y;                      /* centre, chart pixels */
    float v[3][2];                   /* triangle vertices */
    uint8_t shape;                   /* 0 dot, 1 triangle, 2 square, 3 diamond */
    bool sel;
    gfx_color_t c;
} ac_mark_t;
typedef struct {
    float cx, cy, R, r_ring;
    const uint8_t *land;             /* AC_LAND_STRIDE bytes a row, or NULL */
    gfx_color_t bg, sea, land_c, ring, home, sel;
    int n; ac_mark_t m[AC_MK_MAX];   /* drawn in order: stale, fresh, the selection last */
} ac_draw_t;

static bool ac_home(double *lat, double *lon) { return S->qth[0] && geo_locator_to_latlon(S->qth, lat, lon); }

/* the land (ui/coast.c from the file in flash bank 2): one bit a pixel, made once for a home and
 * a file (~0.1 s), on the heap while AIS runs */
#define AC_LAND_STRIDE ((AC_D + 8) / 8)
static const uint8_t *s_coast;                   /* the file, or NULL */
static int8_t s_coast_ok = -1;                   /* it checks: -1 not yet looked */
static char s_land_for[8];                       /* the locator it was made for */
static bool s_land_log;                          /* and the scale */
void ui_coast_attach(const uint8_t *file) { s_coast = file; s_coast_ok = -1; s_land_for[0] = 0; wm_set_coast(NULL); }
static void ac_land_free(void) { s_land_for[0] = 0; }   /* the bitmap itself goes with the table (ac_close) */
static bool ac_coast(void)
{
    if (s_coast && s_coast_ok < 0) s_coast_ok = coast_check(s_coast, 0x100000u, NULL) ? 1 : 0;
    return s_coast && s_coast_ok == 1;
}
static const uint8_t *coast_file(void) { return ac_coast() ? s_coast : NULL; }
static const uint8_t *ac_land(double hl, double ho)
{
    if (!ac_coast()) return NULL;
    bool fresh;
    uint8_t *land = ac_land_bits((size_t)AC_D * AC_LAND_STRIDE, &fresh);
    if (!land) return NULL;
    if (!fresh && !strncmp(s_land_for, S->qth, sizeof s_land_for) && s_land_log == ac_log()) return land;
    const coast_view_t v = { hl, ho, AC_D, AC_LAND_STRIDE, AC_D / 2 + 0.5f, AC_D / 2.0f - 1.0f, AC_EDGE_KM, ac_log() ? 1.0f : 0.0f, land };
    coast_render(s_coast, &v);                   /* ac_range: log10(1 + km), or linear */
    snprintf(s_land_for, sizeof s_land_for, "%.7s", S->qth);
    s_land_log = ac_log();
    return land;
}

/* a sender's place on the chart (pixels from the chart's top-left); false if not shown */
static bool ac_xy(const ac_ship_t *sh, double hl, double ho, float *x, float *y)
{
    float km, br;
    if (!sh->have_pos || ST->now_ms - sh->t_pos_ms >= AC_HIDE_MS || !ac_look(sh, hl, ho, &km, &br)) return false;
    const float R = AC_D / 2.0f - 1.0f, r = R * ac_range(km), a = br * (float)(M_PI / 180.0);
    *x = AC_D / 2 + 0.5f + r * sinf(a); *y = AC_D / 2 + 0.5f - r * cosf(a);   /* the centre: pixel (AC_D / 2, AC_D / 2) */
    return true;
}

static float edge(const float *a, const float *b, float px, float py) { return (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0]); }

static void ac_row(int row, uint8_t *p, int w, void *ctx)
{
    const ac_draw_t *d = ctx;
    const float py = (float)row + 0.5f, dy = py - d->cy;
    const float rim0 = (d->R - 0.6f) * (d->R - 0.6f), rim1 = (d->R + 0.6f) * (d->R + 0.6f);
    const float rg0 = (d->r_ring - 0.6f) * (d->r_ring - 0.6f), rg1 = (d->r_ring + 0.6f) * (d->r_ring + 0.6f);
    int act[AC_MK_MAX], na = 0;                                           /* the marks on this row */
    for (int k = 0; k < d->n; ++k) if (fabsf(d->m[k].y - py) <= 9.0f) act[na++] = k;
    for (int x = 0; x < w; ++x) {
        const float px = (float)x + 0.5f, dx = px - d->cx, r2 = dx * dx + dy * dy;
        gfx_color_t c = d->bg;
        if (r2 <= rim1) {
            c = d->land && (d->land[row * AC_LAND_STRIDE + (x >> 3)] >> (x & 7) & 1) ? d->land_c : d->sea;
            if (r2 > rim0 || (r2 > rg0 && r2 < rg1)) c = d->ring;         /* rim, the 10 km ring */
            else if ((x == AC_D / 2 && (row & 2)) || (row == AC_D / 2 && (x & 2))) c = d->ring;   /* N-S, E-W, dotted */
            if (fabsf(dx) <= 3.0f && fabsf(dy) <= 3.0f && (fabsf(dx) < 1.0f || fabsf(dy) < 1.0f)) c = d->home;   /* home: a cross */
        }
        for (int i = 0; i < na; ++i) {
            const ac_mark_t *m = &d->m[act[i]];
            const float mx = px - m->x, my = py - m->y;
            if (fabsf(mx) > 9.0f) continue;
            bool in;
            switch (m->shape) {
            case 1: { float e0 = edge(m->v[0], m->v[1], px, py), e1 = edge(m->v[1], m->v[2], px, py), e2 = edge(m->v[2], m->v[0], px, py);
                      in = (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0); break; }
            case 2: in = fabsf(mx) <= 3.0f && fabsf(my) <= 3.0f; break;
            case 3: in = fabsf(mx) + fabsf(my) <= 4.5f; break;
            default: in = mx * mx + my * my <= 9.0f; break;
            }
            if (in) c = m->c;
            else if (m->sel) { const float q = mx * mx + my * my; if (q >= 6.5f * 6.5f && q <= 8.0f * 8.0f) c = d->sel; }
        }
        gfx_put(p + 3 * x, c);
    }
}

static void draw_ac_chart(void)
{
    ac_draw_t d;                                       /* ~2.9 KB on the UI task's stack (32 KB, ~4.3 KB used) */
    const uint32_t *mc = T->map;
    d.cx = d.cy = AC_D / 2 + 0.5f; d.R = AC_D / 2.0f - 1.0f; d.r_ring = d.R * ac_range(ac_log() ? AC_RING_KM : AC_RING_LIN_KM);
    d.bg = BG; d.sea = (gfx_color_t)mc[WMC_SEA]; d.ring = (gfx_color_t)mc[WMC_RING];
    d.home = (gfx_color_t)mc[WMC_HOME]; d.sel = (gfx_color_t)mc[WMC_SEL]; d.n = 0;
    d.land_c = (gfx_color_t)mc[WMC_LAND];
    double hl, ho;
    const bool home = ac_home(&hl, &ho);
    d.land = home ? ac_land(hl, ho) : NULL;
    for (int pass = 0; home && pass < 3; ++pass)                           /* stale, fresh, selected */
        for (int i = 0; i < ac_count(); ++i) {
            const ac_ship_t *sh = ac_at(i);
            const bool stale = ST->now_ms - sh->t_pos_ms >= AC_STALE_MS, sel = sh->mmsi == s_ac_sel;
            if (pass != (sel ? 2 : stale ? 0 : 1)) continue;
            ac_mark_t *m = &d.m[d.n];
            if (!ac_xy(sh, hl, ho, &m->x, &m->y)) continue;
            m->sel = sel;
            m->c = sel ? d.sel : stale ? d.ring : sh->kind == AC_CLASS_A ? (gfx_color_t)mc[WMC_SPOT]
                 : sh->kind == AC_CLASS_B ? (gfx_color_t)mc[WMC_TEXT] : (gfx_color_t)mc[WMC_MARK];
            const float dir = sh->heading >= 0 && sh->heading < 360 ? (float)sh->heading : sh->cog;
            if (sh->kind == AC_BASE) m->shape = 2;
            else if (sh->kind == AC_ATON) m->shape = 3;
            else if (sh->sog_kn >= 0.5f && dir >= 0.0f && dir < 360.0f) {
                m->shape = 1;
                const float a = dir * (float)(M_PI / 180.0), s_ = sinf(a), c_ = cosf(a);
                m->v[0][0] = m->x + 7.0f * s_;              m->v[0][1] = m->y - 7.0f * c_;              /* bow */
                m->v[1][0] = m->x - 4.0f * s_ + 4.0f * c_;  m->v[1][1] = m->y + 4.0f * c_ + 4.0f * s_;
                m->v[2][0] = m->x - 4.0f * s_ - 4.0f * c_;  m->v[2][1] = m->y + 4.0f * c_ - 4.0f * s_;
            } else m->shape = 0;
            d.n++;
        }
    gfx_rows(AC_X, AC_Y, AC_D, AC_D, ac_row, &d);
    const gfx_color_t tc = (gfx_color_t)mc[WMC_TEXT];
    const int th = font_tiny.h, cx = AC_X + AC_D / 2, cy = AC_Y + AC_D / 2;
    gfx_text(cx - tiny_w("N") / 2, AC_Y + 4, &font_tiny, "N", tc, d.sea);
    gfx_text(cx - tiny_w("S") / 2, AC_Y + AC_D - th - 4, &font_tiny, "S", tc, d.sea);
    gfx_text(AC_X + AC_D - tiny_w("E") - 5, cy - th / 2, &font_tiny, "E", tc, d.sea);
    gfx_text(AC_X + 5, cy - th / 2, &font_tiny, "W", tc, d.sea);
    const int rr = (int)(d.r_ring * 0.7071f);
    gfx_text(cx + rr + 3, cy - rr - th + 1, &font_tiny, ac_log() ? "10 km" : "50 km", DIM, d.sea);
    gfx_text(AC_X + AC_D - tiny_w("100 km"), AC_Y, &font_tiny, "100 km", DIM, BG);
    const char *sc = ac_log() ? "log" : "lin";                          /* the scale: a long press switches */
    gfx_fill(AC_X + AC_D - tiny_w("log") - 2, AC_Y + th, tiny_w("log") + 2, th, BG);
    gfx_text(AC_X + AC_D - tiny_w(sc), AC_Y + th, &font_tiny, sc, DIM, BG);
    if (!d.land) gfx_text(AC_X, AC_Y + AC_D - th, &font_tiny, "no land", DIM, BG);   /* no coastline file (console coast) */
    if (!home) {
        gfx_text(cx - tiny_w("Set My locator") / 2, cy - th - 8, &font_tiny, "Set My locator", AMBER, d.sea);
        gfx_text(cx - tiny_w("(MENU > Decoders)") / 2, cy + 8, &font_tiny, "(MENU > Decoders)", AMBER, d.sea);
    }
}

static void draw_ac_head(void)
{
    char big[16], sml[16], b[64];
    freq_text(S->freq_hz, big, sml);
    snprintf(b, sizeof b, "AC|%s|%s%s", dec_name(), big, sml);
    if (!changed(E_FREQ, b)) return;
    gfx_fill(CX, 0, CW, AZ_Y - 1, BG);
    int x = CX + 8, y = (AZ_Y - 2 - font_med.h) / 2;
    gfx_text(x, y, &font_med, dec_name(), ACC, BG); x += gfx_text_width(&font_med, dec_name()) + 12;
    gfx_text(x, y, &font_med, big, FREQ_C, BG); x += gfx_text_width(&font_med, big);
    gfx_text(x, y, &font_med, sml, FG, BG);
    const int tw = tiny_w("SCOPE") + 8, sy = (AZ_Y - 2 - (INFO_H - 1)) / 2;
    s_ach_x = CX1 - 2 - tw; s_ach_w = tw;
    gfx_fill(s_ach_x, sy, tw, INFO_H - 1, ACC_BG);
    gfx_text(s_ach_x + 4, sy, &font_tiny, "SCOPE", ACC, ACC_BG);
    gfx_fill(CX, AZ_Y - 2, CW, 1, LINE2);
}

/* the panel's lines: text, font, colour; a line too wide for the panel goes in font_tiny, cut */
#define ACP_NL 20
typedef struct { char t[ACP_NL][24]; const gfx_font_t *f[ACP_NL]; gfx_color_t c[ACP_NL]; int n; } ac_lines_t;
static void acl(ac_lines_t *L, const gfx_font_t *f, gfx_color_t c, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void acl(ac_lines_t *L, const gfx_font_t *f, gfx_color_t c, const char *fmt, ...)
{
    if (L->n >= ACP_NL) return;
    va_list ap; va_start(ap, fmt); vsnprintf(L->t[L->n], sizeof L->t[0], fmt, ap); va_end(ap);
    if (gfx_text_width(f, L->t[L->n]) > ACP_W) f = &font_tiny;
    const int cells = ACP_W / tiny_w("M");
    if (f == &font_tiny && (int)strlen(L->t[L->n]) > cells) L->t[L->n][cells] = 0;
    L->f[L->n] = f; L->c[L->n] = c; L->n++;
}
static void acl_wrap(ac_lines_t *L, gfx_color_t c, const char *s)       /* a long name over two lines, at a space */
{
    const int cells = ACP_W / tiny_w("M"), n = (int)strlen(s);
    if (gfx_text_width(&font_small, s) <= ACP_W || n <= cells) { acl(L, &font_small, c, "%s", s); return; }
    int cut = cells; while (cut > cells / 2 && s[cut] != ' ') --cut;
    if (s[cut] != ' ') cut = cells;
    acl(L, &font_tiny, c, "%.*s", cut, s);
    acl(L, &font_tiny, c, "%s", s + cut + (s[cut] == ' '));
}

static void draw_ac_panel(bool all)
{
    ac_lines_t L;                                      /* on the stack, as the chart's marks */
    static uint32_t last;                              /* a hash (FNV-1a) of what is on screen */
    memset(&L, 0, sizeof L);
    double hl = 0, ho = 0;
    const bool home = ac_home(&hl, &ho);
    const ac_ship_t *sh = s_ac_sel ? ac_find(s_ac_sel) : NULL;
    if (s_ac_sel && !sh) s_ac_sel = 0;                                     /* it gave way in the table */
    int shown = 0;
    for (int i = 0; i < ac_count(); ++i) { float x, y; if (home && ac_xy(ac_at(i), hl, ho, &x, &y)) shown++; }
    if (sh) {
        acl_wrap(&L, FG, sh->name[0] ? sh->name : "(no name yet)");
        acl(&L, &font_tiny, DIM, "MMSI %09lu", (unsigned long)sh->mmsi);
        acl(&L, &font_tiny, FG, "%s", ac_kind_name(sh->kind));
        if (ac_type_name(sh->ship_type)[0]) acl(&L, &font_tiny, FG, "%s", ac_type_name(sh->ship_type));
        float km, br;
        if (home && ac_look(sh, hl, ho, &km, &br)) acl(&L, &font_small, ACC, km < 10.0f ? "%.1f km %03.0f" : "%.0f km %03.0f", (double)km, (double)br);
        else if (!sh->have_pos) acl(&L, &font_tiny, DIM, "no position yet");
        if (ac_nav_name(sh->nav_status)[0]) acl(&L, &font_tiny, FG, "%s", ac_nav_name(sh->nav_status));
        if (sh->sog_kn >= 0.0f) acl(&L, &font_tiny, FG, "%.1f kn", (double)sh->sog_kn);
        if (sh->cog >= 0.0f || sh->heading >= 0) {
            char c1[12] = "", c2[12] = "";
            if (sh->cog >= 0.0f) snprintf(c1, sizeof c1, "COG %03.0f ", (double)sh->cog);
            if (sh->heading >= 0 && sh->heading < 360) snprintf(c2, sizeof c2, "HDG %03d", sh->heading);
            acl(&L, &font_tiny, FG, "%s%s", c1, c2);
        }
        if (sh->callsign[0]) acl(&L, &font_tiny, FG, "call %s", sh->callsign);
        if (sh->dest[0]) acl(&L, &font_tiny, FG, "> %s", sh->dest);
        if (sh->len_m) acl(&L, &font_tiny, FG, "%u x %u m", (unsigned)sh->len_m, (unsigned)sh->beam_m);
        if (sh->draught_m > 0.0f) acl(&L, &font_tiny, FG, "draught %.1f m", (double)sh->draught_m);
        const uint32_t age = (ST->now_ms - sh->t_ms) / 1000u;
        if (age < 120u) acl(&L, &font_tiny, DIM, "heard %lu s ago", (unsigned long)age);
        else acl(&L, &font_tiny, DIM, "heard %lu min ago", (unsigned long)(age / 60u));
        acl(&L, &font_tiny, DIM, "%u msgs, ch %c", (unsigned)sh->msgs, sh->channel ? sh->channel : '?');
    } else {
        acl(&L, &font_tiny, FG, "Tap a mark");
        acl(&L, &font_tiny, FG, "to see the");
        acl(&L, &font_tiny, FG, "sender's data.");
        acl(&L, &font_tiny, DIM, ac_log() ? "Hold: linear." : "Hold: log.");   /* a long press on the chart */
    }
    const int top = L.n;                                                  /* the counts: at the bottom */
    acl(&L, &font_tiny, FG, "%d heard", ac_count());
    acl(&L, &font_tiny, FG, "%d on the chart", shown);
    if (home) acl(&L, &font_tiny, DIM, "home %.6s", S->qth); else acl(&L, &font_tiny, AMBER, "home not set");
    uint32_t h = 2166136261u;
    for (int i = 0; i < L.n; ++i) for (const char *c = L.t[i]; ; ++c) { h = (h ^ (uint8_t)*c) * 16777619u; if (!*c) break; }
    if (!all && h == last) return;
    last = h;
    const int yb = 320 - 2 - (L.n - top) * (font_tiny.h + 1);
    int y = AZ_Y;                                      /* line by line, each cleared as it is drawn: no flicker */
    for (int i = 0; i < L.n; ++i) {
        if (i == top) { if (yb > y) gfx_fill(ACP_X, y, ACP_W + 2, yb - y, BG); y = yb; }
        const int h = L.f[i]->h + 1 + (i == 0 && y == AZ_Y ? 2 : 0);
        if (i < top && y + h > yb - 4) continue;                          /* no room: the last data lines go */
        gfx_fill(ACP_X, y, ACP_W + 2, h, BG);
        gfx_text(ACP_X, y + h - L.f[i]->h - 1, L.f[i], L.t[i], L.c[i], BG);
        y += h;
    }
    if (y < 320) gfx_fill(ACP_X, y, ACP_W + 2, 320 - y, BG);
}

/* the chart repainted on a new message (at most once a second), a new selection, and every
 * 10 s (marks go dim and go); the panel when its text changes (the age: each second) */
static void draw_ais_view(bool all)
{
    static uint32_t gen, sel, at;
    const bool news = ac_gen() != gen && ST->now_ms - at >= 1000u;
    if (all || news || sel != s_ac_sel || ST->now_ms - at >= 10000u) {
        draw_ac_chart();
        gen = ac_gen(); sel = s_ac_sel; at = ST->now_ms;
    }
    draw_ac_panel(all);
}

/* a tap on the chart: the nearest mark within 14 px, else none */
/* the nearest mark within 14 px; a tap again on the selection: the next mark within reach, in turn */
uint32_t ui_ais_selected(void) { return s_ac_sel; }
static void ac_tap(int x, int y)
{
    double hl, ho;
    uint32_t best = 0; float bd = 14.0f * 14.0f;
    int cur = -1;
    const bool home = ac_home(&hl, &ho);
    for (int i = 0; home && i < ac_count(); ++i) {
        float sx, sy;
        if (!ac_xy(ac_at(i), hl, ho, &sx, &sy)) continue;
        const float q = (sx - x) * (sx - x) + (sy - y) * (sy - y);
        if (q < 14.0f * 14.0f && s_ac_sel && ac_at(i)->mmsi == s_ac_sel) cur = i;
        if (q < bd) { bd = q; best = ac_at(i)->mmsi; }
    }
    for (int n = 1; cur >= 0 && n < ac_count(); ++n) {
        const int i = (cur + n) % ac_count();
        float sx, sy;
        if (ac_xy(ac_at(i), hl, ho, &sx, &sy) && (sx - x) * (sx - x) + (sy - y) * (sy - y) < 14.0f * 14.0f) { best = ac_at(i)->mmsi; break; }
    }
    s_ac_sel = best;
}

/* the theme in S->theme: the UI colours, the scope's and the map's, then everything redrawn */
static void theme_apply(void)
{
    T = &THEMES[S->theme < UI_NTHEMES ? S->theme : 0];
    spec_set_theme(T->sp_bg, T->sp_grid, T->sp_band, T->sp_trace, T->sp_marker, T->sp_lab, T->sp_lab_dim, T->wf_pal);
    wm_set_palette(T->map);
    s_need_full = true; s_map_dirty = true;
}

void ui_draw(void)
{
    if (s_splash) return;
    { static int last_mc = -1;                                                  /* MENU > Decoders > Map centre */
      if (S->map_centre != last_mc) { last_mc = S->map_centre; wm_set_centre(S->map_centre); s_map_dirty = true; } }
    if (S->font != gfx_font_get()) { gfx_font_set(S->font); s_need_full = true; s_map_dirty = true; }   /* MENU > Display > Font */
    if (T != &THEMES[S->theme < UI_NTHEMES ? S->theme : 0]) theme_apply();                 /* MENU > Display > Theme */
    if (s_view == V_SSTV) { draw_sstv_full(); return; }
    if (s_view == V_TCAL) { draw_tcal(); return; }
    if (s_need_full) { s_need_full = false; ui_full_redraw(); return; }
    static bool az_on, ac_on;
    bool az = az_layout() || ais_layout(), ac = ais_layout();
    if (az != az_on || ac != ac_on) { az_on = az; ac_on = ac; ui_full_redraw(); return; }   /* the azimuth view and the AIS chart have their own header */
    if (s_full && !az) gfx_fill(CX, CONT_Y - 1, CW, 1, LINE2);
    draw_nav();
    if (ac) draw_ac_head();
    else if (az) draw_az_head();
    else { draw_freq(); draw_smeter(); draw_chips(); }
    draw_content();
    draw_rail();
    s_full = false;
}

void ui_full_redraw(void)
{
    s_full = true; s_content_dirty = true;
    if (s_view == V_SSTV) s_img_full_dirty = true;   /* the full-size picture too */
    if (s_view == V_TCAL) s_tc_full = true;
    if (s_splash) return;                 /* ui_splash_end() redraws */
    gfx_fill(0, 0, 480, 320, BG);
    ui_draw();
}

void ui_init(settings_t *s, ui_status_t *st, spec_t *spec)
{
    S = s; ST = st; SP = spec;
    theme_apply();
    s_view = V_MAIN; s_sel = -1; s_ndec = 0;
    ui_full_redraw();
}

void ui_spectrum_updated(void) { s_spec_dirty = true; }
bool ui_in_menu(void) { return s_view != V_MAIN; }

void ui_decode_line(const char *line)
{
    if (s_ndec == DEC_MAX) { memmove(s_dec[0], s_dec[1], sizeof s_dec[0] * (DEC_MAX - 1)); s_ndec--; }
    snprintf(s_dec[s_ndec++], sizeof s_dec[0], "%s", line);
    s_dec_dirty = true;
}
bool ui_decoder_enlarged(void) { return dec_big(); }
const char *ui_decode_at(int i) { return i >= 0 && i < s_ndec ? s_dec[i] : NULL; }
void ui_decode_line_replace(const char *key, const char *line)
{
    for (int i = 0; i < s_ndec; ++i)
        if (strstr(s_dec[i], key)) {                     /* the sender's last line goes; the new one comes last */
            memmove(s_dec[i], s_dec[i + 1], sizeof s_dec[0] * (size_t)(s_ndec - 1 - i));
            s_ndec--;
            break;
        }
    ui_decode_line(line);
}
void ui_decode_text(const char *t)
{
    const size_t W = DEC_W;                              /* characters per decode line */
    if (s_ndec == 0) { s_ndec = 1; s_dec[0][0] = 0; }
    for (; *t; ++t) {
        char *l = s_dec[s_ndec - 1];
        size_t n = strlen(l);
        if (*t == '\n' || n >= W) {
            if (s_ndec == DEC_MAX) { memmove(s_dec[0], s_dec[1], sizeof s_dec[0] * (DEC_MAX - 1)); s_ndec--; }
            s_dec[s_ndec++][0] = 0;
            if (*t == '\n') continue;
            l = s_dec[s_ndec - 1]; n = 0;
        }
        if ((unsigned char)*t >= 32) { l[n] = *t; l[n + 1] = 0; }
    }
    s_dec_dirty = true;
}
void ui_clear_decodes(void) { s_ndec = 0; s_dec_dirty = true; }

/* ---------------------------------------------------------------- events */
static void go(view_t v)
{
    if (s_view == V_SSTV) { s_view = V_MAIN; s_need_full = true; }
    s_view = (s_view == v) ? V_MAIN : v;
    s_sel = -1; s_lst_top = 0;
    s_content_dirty = true;
    if (s_view == V_CLOCK) {
        int64_t t = ST->utc_ms / 1000;
        s_clock[0] = (int)((t / 3600) % 24); s_clock[1] = (int)((t / 60) % 60); s_clock[2] = (int)(t % 60);
        s_clock_f = 0;
    }
    if (s_view == V_GRID) { grid_from_qth(); s_grid_f = 0; }
    if (s_view == V_BAND) { s_band_tab = band_of(S->freq_hz) || S->freq_hz >= 144000000u ? 0 : 1; s_band_page = 0; }
    if (s_view == V_KEYPAD) { s_keys[0] = 0; s_kp_row = NULL; s_kp_scan = 0; }
}

static void kp_open(const row_t *t)              /* the keypad for a MENU/DSP number row */
{
    s_kp_view = s_view; s_kp_sel = s_sel; s_kp_top = s_lst_top;
    s_view = V_KEYPAD; s_kp_row = t; s_keys[0] = 0;
    s_content_dirty = true;
}
static void kp_close(void)                       /* back to the list, the row still selected */
{
    s_view = s_kp_view; s_sel = s_kp_sel; s_lst_top = s_kp_top; s_kp_row = NULL;
    s_content_dirty = true;
}

static void to_main(void)                        /* a mode, band, decoder or memory chosen: back to the main screen */
{
    s_view = V_MAIN; s_sel = -1; s_content_dirty = true;
}

static ui_action_t tap_keypad(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    for (int i = 0; i < 16; ++i) {
        int kx, ky; key_rect(i, &kx, &ky);
        if (!in(x, y, kx, ky, GB_W, KP_H)) continue;
        s_haptic = true;
        size_t n = strlen(s_keys);
        const char *k = KEYS[i];
        if (s_kp_row) {                                    /* a menu value */
            if (i == 15) { kp_close(); return a; }         /* X */
            if (i == 3) {                                  /* OK */
                if (n && strcmp(s_keys, "-") && strcmp(s_keys, ".") && strcmp(s_keys, "-.")) {
                    const double v = atof(s_keys) * kp_scale(s_kp_row);
                    tset(s_kp_row, (int32_t)lround(v < -2e9 ? -2e9 : v > 2e9 ? 2e9 : v));
                }
                kp_close();
                return a;
            }
            if (i == 7) {                                  /* the sign */
                if (s_keys[0] == '-') memmove(s_keys, s_keys + 1, n);
                else if (n < 11) { memmove(s_keys + 1, s_keys, n + 1); s_keys[0] = '-'; }
                draw_keys_line();
                return a;
            }
            if (i == 12 && (kp_scale(s_kp_row) == 1 || strchr(s_keys, '.'))) return a;   /* no (second) point */
        }
        if (s_kp_scan && (i == 15 || i == 3 || i == 7)) {    /* the scan's FROM or TO: X, MHz, kHz; back to MONITOR */
            const double v = atof(s_keys) * (i == 3 ? 1e6 : 1e3);
            if (i != 15 && n && v >= SET_FREQ_MIN_HZ && v <= SET_FREQ_MAX_HZ) {
                if (s_kp_scan == 1) s_scan_from = (uint32_t)(v + 0.5); else s_scan_to = (uint32_t)(v + 0.5);
                scan_range_fix(s_kp_scan == 1 ? MS_FROM : MS_TO);
            }
            s_kp_scan = 0; s_view = V_MONITOR; s_content_dirty = true;
            return a;
        }
        if (!strcmp(k, "X")) { go(V_KEYPAD); return a; }
        if (!strcmp(k, "CLR")) s_keys[0] = 0;
        else if (!strcmp(k, "<")) { if (n) s_keys[n - 1] = 0; }
        else if (!strcmp(k, "MHz") || !strcmp(k, "kHz")) {
            double v = atof(s_keys) * (k[0] == 'M' ? 1e6 : 1e3);
            if (v >= SET_FREQ_MIN_HZ && v <= SET_FREQ_MAX_HZ) S->freq_hz = (uint32_t)(v + 0.5);
            go(V_KEYPAD);
            return a;
        } else if (n < 12) { s_keys[n] = k[0]; s_keys[n + 1] = 0; }
        draw_keys_line();
        return a;
    }
    return a;
}

static ui_action_t tap_chip(int x)
{
    ui_action_t a = { UIA_NONE, 0 };
    for (int i = 0; i < CH_N; ++i) {
        if (!s_chip_w[i] || x < s_chip_x[i] || x >= s_chip_x[i] + s_chip_w[i]) continue;
        s_haptic = true;
        switch (i) {
        case CH_MODE: go(V_MODE); break;
        case CH_FLT:  go(V_FILTER); break;
        case CH_AGC:  S->agc_mode = (uint8_t)((S->agc_mode + 1) % AGC_COUNT); break;
        case CH_TOUCH: s_touch_off = false; break;                    /* from the web page: touch on */
        case CH_OUT:  S->out = OUT_SPK; break;
        case CH_NB:   S->nb_on = 0; break;
        case CH_SQL:  S->sql_on = 0; break;
        case CH_NOTCH: S->notch_on = 0; break;
        case CH_PRE:  S->preamp = 0; break;
        case CH_ANT:  S->ant_hiz = 0; break;
        case CH_ATT:  S->att_db = 0; break;
        case CH_MON:  s_view = V_MONITOR; s_sel = -1; s_content_dirty = true; break;
        default: break;
        }
        return a;
    }
    return a;
}

/* A tap on the spectrum (column col, 0..SPEC_W-1): tune to the signal under the finger
 * (ui/spec_snap.c), else to the spot, nearest kHz. Where on the signal depends on the mode:
 * AM/SAM the carrier, nearest kHz (broadcasters sit on whole kHz); NFM the carrier, nearest
 * 250 Hz (6.25 and 12.5 kHz channels fall on it); CW the tone at the filter's centre pitch;
 * USB/LSB the edge of the voice, put at the filter's low edge (most SSB transmitters cut
 * below 300 Hz). WFM: the spot, nearest kHz, as before (a WFM station is too wide to have a
 * peak). */
static void tune_tap(int col)
{
    const double hpc = ST->hz_per_col;
    const int m = S->mode;
    snap_kind_t k = m == DM_USB ? SNAP_USB : m == DM_LSB ? SNAP_LSB : SNAP_PEAK;
    float c = -1.0f;
    if (m != DM_WFM && hpc >= 80.0) c = spec_snap(SP->avg_db, SPEC_W, (float)col, k);
    else if (m != DM_WFM) {
        /* narrow views (53, 26, 13 Hz a column): look at the spectrum at about 105 Hz a column
         * (the peak of each group), as the snap's windows are tuned for, then find the peak
         * in the full detail within that group */
        const int g = (int)(105.0 / hpc + 0.5);
        float coarse[SPEC_W];
        const int nc = SPEC_W / g;
        for (int i = 0; i < nc; ++i) {
            float pk = SP->avg_db[i * g];
            for (int j = 1; j < g; ++j) if (SP->avg_db[i * g + j] > pk) pk = SP->avg_db[i * g + j];
            coarse[i] = pk;
        }
        const float cc = spec_snap(coarse, nc, (float)col / (float)g, k);
        if (cc >= 0) {
            if (k == SNAP_PEAK) {                          /* the strongest column of the group, then a parabola */
                const int i0 = (int)lrintf(cc);
                int b = i0 * g;
                for (int j = i0 * g; j < (i0 + 1) * g && j < SPEC_W; ++j) if (SP->avg_db[j] > SP->avg_db[b]) b = j;
                c = (float)b;
                if (b > 0 && b < SPEC_W - 1) {
                    const float y0 = SP->avg_db[b - 1], y1 = SP->avg_db[b], y2 = SP->avg_db[b + 1], d = y0 - 2 * y1 + y2;
                    if (d < 0) c += 0.5f * (y0 - y2) / d;
                }
            } else {
                /* an SSB edge: spec_snap gives it half a group outside the voice's first (USB)
                 * or last (LSB) group. Find it in the full detail: the first column, walking into
                 * the voice from the group outside, standing SNAP_EDGE_DB above that group's floor */
                const int gi = (int)lrintf(cc + (k == SNAP_USB ? 0.5f : -0.5f));   /* the voice's edge group */
                const int out0 = (k == SNAP_USB ? gi - 1 : gi + 1) * g;              /* the group outside */
                float fl = 0.0f; bool any = false;
                for (int j = out0; j < out0 + g; ++j) if (j >= 0 && j < SPEC_W && (!any || SP->avg_db[j] < fl)) { fl = SP->avg_db[j]; any = true; }
                c = cc * (float)g + 0.5f * (float)(g - 1);
                if (any) {
                    const int d = k == SNAP_USB ? 1 : -1;
                    for (int j = k == SNAP_USB ? out0 : out0 + g - 1, n = 0; n < 3 * g && j >= 0 && j < SPEC_W; j += d, ++n)
                        if (SP->avg_db[j] >= fl + SNAP_EDGE_DB) { c = (float)j - 0.5f * (float)d; break; }
                }
            }
        }
    }
    double f, grid;
    if (c < 0) { f = ST->centre_hz + (col - SPEC_W / 2) * hpc; grid = 1000; }
    else {
        f = ST->centre_hz + (c - SPEC_W / 2) * hpc;
        const double low = S->bw_lo[m] > 300 ? S->bw_lo[m] : 300;
        switch (m) {
        case DM_CW:  f -= 0.5 * (S->bw_lo[m] + S->bw_hi[m]); grid = 10; break;
        case DM_USB: f -= low; grid = 50; break;
        case DM_LSB: f += low; grid = 50; break;
        case DM_NFM: grid = 250; break;
        default:     grid = 1000; break;               /* AM, SAM */
        }
    }
    if (f >= SET_FREQ_MIN_HZ) S->freq_hz = (uint32_t)(f / grid + 0.5) * (uint32_t)grid;
}

static ui_action_t tap(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (s_view == V_SSTV) { s_view = V_MAIN; ui_full_redraw(); return a; }
    if (x < NAV_W) {                                     /* the navigation rail */
        static const view_t NV[6] = { V_BAND, V_MODE, V_FILTER, V_DSP, V_DECODER, V_SETUP };
        int i = 0; while (i < 5 && y >= nav_y(i + 1)) ++i;
        s_haptic = true;
        if (i == 4 && (s_view == V_SONDE || s_view == V_MONITOR)) { to_main(); return a; }
        if (i == 5 && (s_view == V_CLOCK || s_view == V_GRID || s_view == V_HW)) { to_main(); return a; }
        go(NV[i]);
        return a;
    }
    if (x >= RAIL_X) {                                   /* the knob rail */
        if (y >= 38 && y < 58) { s_batt_until = (ST->now_ms + BATT_SHOW_MS) | 1u; return a; }   /* battery: voltage */
        if (y >= 266 && y < 294) { s_haptic = true; nr_step(); return a; }   /* noise reduction */
        return a;
    }
    if (ais_layout()) {                                  /* AIS chart: title line, chart, panel */
        if (y < AZ_Y) {
            if (s_ach_w && x >= s_ach_x - 3) { s_ac_view = false; s_haptic = true; }   /* SCOPE */
            else if (x < ACP_X) { s_haptic = true; go(V_KEYPAD); }
            return a;
        }
        if (x >= AC_X && x < AC_X + AC_D && y >= AC_Y && y < AC_Y + AC_D) { ac_tap(x - AC_X, y - AC_Y); s_haptic = true; }
        return a;
    }
    if (az_layout()) {                                   /* AZIMUTH: title line, map, panel */
        if (y < AZ_Y) { if (!mv_tap(x) && x < AZP_X) { s_haptic = true; go(V_KEYPAD); } return a; }
        if (x >= AZ_X && x < AZ_X + AZ_S && y < AZ_Y + AZ_S) { wm_tap(x - AZ_X, y - AZ_Y, AZ_S, AZ_S); s_map_dirty = true; s_haptic = true; }
        return a;
    }
    if (y < CHIP_Y - 1) {                                /* frequency -> keypad, S-meter -> bar / dial */
        s_haptic = true;
        if (x < SM_X - 4) go(V_KEYPAD);
        else { S->smeter_dial ^= 1; s_sm_redo = true; }  /* MENU > Radio is on the rail */
        return a;
    }
    if (y < CONT_Y && S->smeter_dial && x >= SM_X - 2) {  /* the dial's part of the chip row: bar / dial */
        s_haptic = true; S->smeter_dial = 0; s_sm_redo = true;
        return a;
    }
    if (y < CONT_Y) return tap_chip(x);
    switch (s_view) {
    case V_MAIN: {
        if (y < CONT_Y + INFO_H && rds_sw_tap(x)) return a;                 /* RDS / SCOPE (WFM) */
        if (y < CONT_Y + INFO_H && chart_sw_tap(x)) return a;               /* CHART (AIS) */
        if (y < CONT_Y + INFO_H && scope_sw_tap(x)) return a;               /* AUDIO / RF */
        if (rds_layout()) return a;                                         /* the RDS view: nothing to tune */
        if (map_decoder() && y < CONT_Y + INFO_H && mv_tap(x)) return a;   /* SCOPE / MAP / AZIMUTH */
        if (sstv_layout()) {                           /* picture: full size */
            if (x < SSTV_PX) { s_view = V_SSTV; s_img_full_dirty = true; }
            return a;
        }
        if (map_layout()) {                            /* spot map: a tap zooms in or out */
            if (y >= MAP_Y && y < MAP_Y + MAP_H) { wm_tap(x - CX, y - MAP_Y, CW, MAP_H); s_map_dirty = true; s_haptic = true; }
            return a;
        }
        int hs, hw, ys, ysc, yw, yd;
        int dec = spec_heights(&hs, &hw, &ys, &ysc, &yw, &yd);
        if (dec && y >= yd) { s_dec_big = !dec_big(); s_content_dirty = true; s_haptic = true; }   /* enlarge / back */
        else if (y >= ys && y < yd && ST->hz_per_col > 0 && !ST->audio_scope) tune_tap(x - CX);
        return a; }
    case V_SETUP: case V_DSP: return tap_list(x, y);
    case V_MODE:   return tap_mode(x, y);
    case V_BAND:   return tap_band(x, y);
    case V_KEYPAD: return tap_keypad(x, y);
    case V_CLOCK:  return tap_clock(x, y);
    case V_GRID:   return tap_grid(x, y);
    case V_FILTER: return tap_filter(x, y);
    case V_HW:     s_haptic = true; s_view = V_SETUP; s_sel = -1; s_content_dirty = true; return a;
    case V_DECODER: {
        int mx, my; dec_rect(MON_SLOT, &mx, &my);
        if (in(x, y, mx, my, GB_W, DB_H)) {          /* opens the screen; SCAN or START starts it (VK3TR) */
            s_haptic = true; scan_range_default(); s_view = V_MONITOR; s_content_dirty = true; return a;
        }
        for (int k = 0; k < NSLOT; ++k) {
            int bx, by; dec_rect(k, &bx, &by);
            if (!in(x, y, bx, by, GB_W, DB_H)) continue;
            s_haptic = true;
            int i = DEC_SLOT[k];
            if (i == DEC_SONDE) { s_view = V_SONDE; s_content_dirty = true; break; }   /* choose the type first */
#if COOEE_NN
            if (i == DEC_CW && S->decoder == DEC_CW) S->cw_deep ^= 1;                    /* CW <-> CW-DEEP */
            if (i == DEC_RTTY && S->decoder == DEC_RTTY) S->rtty_deep ^= 1;              /* RTTY <-> RTTY-DEEP */
#endif
            S->decoder = (uint8_t)i;
            to_main();
            break;
        }
        return a; }
    case V_MONITOR: return tap_monitor(x, y);
    case V_SONDE:
        for (int i = 0; i <= SONDE_BACK; ++i) {
            int bx, by; sonde_rect(i, &bx, &by);
            if (!in(x, y, bx, by, SN_W, DB_H)) continue;
            s_haptic = true;
            if (i == SONDE_BACK) { s_view = V_DECODER; s_content_dirty = true; break; }
            if (i == SB_HORUS) S->decoder = DEC_HORUS;
            else { S->decoder = DEC_SONDE; S->sonde_type = (uint8_t)i; }
            to_main();
            break;
        }
        return a;
    default: return a;
    }
}

/* the spectrum widths, narrowest first: 40, 80, 160, 480, 960 kHz */
static const uint8_t k_zooms[] = { ZOOM_N5, ZOOM_N10, ZOOM_N20, 4, 2, 1, ZOOM_WIDE, ZOOM_WIDE2 };   /* 5 kHz .. 960 kHz */
#define NZOOM ((int)(sizeof k_zooms / sizeof k_zooms[0]))
static bool zoom_step(int d)                      /* one width wider (+1) or narrower (-1); false at the end */
{
    int i = 0;
    while (i < NZOOM - 1 && k_zooms[i] != S->zoom) ++i;
    int j = i + d;
    if (j < 0 || j >= NZOOM || k_zooms[i] != S->zoom) return false;
    S->zoom = k_zooms[j];
    return true;
}

static bool in_spectrum(int x, int y)            /* main view, spectrum + scale + waterfall */
{
    if (s_view != V_MAIN || x < CX || x >= CX1 || y < CONT_Y + INFO_H || sstv_layout() || geo_layout() || map_layout() || rds_layout() || ais_layout()) return false;
    int hs, hw, ys, ysc, yw, yd;
    spec_heights(&hs, &hw, &ys, &ysc, &yw, &yd);
    return y >= ys && y < yd;
}

static ui_action_t long_press(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (x < NAV_W) {
        if (y >= nav_y(5)) { S->theme = (uint8_t)((S->theme + 1) % UI_NTHEMES); s_haptic = true; }   /* MENU held: the next theme */
        else if (y >= nav_y(3) && y < nav_y(4)) { S->nr_on ^= 1; s_haptic = true; }   /* DSP held: noise reduction */
        return a;
    }
    if (s_view == V_MONITOR) {                                                /* a row held: pin / unpin */
        const int i = mon_row_at(x, y);
        if (i >= 0) { sigmon_pin(&s_mon, i, !(s_mon.e[i].flags & SIGMON_PIN)); s_haptic = true; draw_mon_table(); }
        else if (in(x, y, MB_X[MB_SPUR], MON_BY, MB_W[MB_SPUR], MON_BH)) {       /* SPUR held: forget them */
            s_haptic = true;
            if (mon_spur_forget()) { a.kind = UIA_SAVE_SPURS; draw_mon_btn(MB_SPUR); draw_mon_table(); }
        }
        return a;
    }
    if (s_view == V_BAND && s_band_tab == 2) {                               /* a memory held: store */
        int i = hit_band(x, y);
        int cell = s_band_page * MEM_PER_PAGE + i;
        if (i >= 0 && cell < (int)SET_NMEM) { a.kind = UIA_SAVE_MEM; a.arg = cell; s_content_dirty = true; s_haptic = true; }
        return a;
    }
    if (ais_layout()) {                                                         /* AIS chart: log <-> linear scale */
        if (y >= AZ_Y && x >= AC_X && x < AC_X + AC_D) { ac_set_log(!ac_log()); s_content_dirty = true; s_haptic = true; }
        return a;
    }
    if (az_layout()) {                                                          /* azimuth map: linear <-> log scale */
        if (y >= AZ_Y && x >= AZ_X && x < AZ_X + AZ_S) { wm_set_az_log(!wm_az_log()); s_map_dirty = true; s_content_dirty = true; s_haptic = true; }
        return a;
    }
    if (rds_layout() && y >= MAP_Y && y < MAP_Y + MAP_H) {                     /* RDS view -> the scope */
        s_rds_view = false; s_content_dirty = true; s_haptic = true;
        return a;
    }
    if (s_view == V_MAIN && map_layout() && y >= MAP_Y && y < MAP_Y + MAP_H) {   /* map -> audio scope */
        set_map_view(MV_SCOPE); s_content_dirty = true; s_haptic = true;
        return a;
    }
    if (s_view == V_MAIN && x >= CX && x < CX1 && !sstv_layout() && !geo_layout() && !map_layout() && !az_layout() && !rds_layout() && !ais_layout()) {
        int hs, hw, ys, ysc, yw, yd;
        if (spec_heights(&hs, &hw, &ys, &ysc, &yw, &yd) && y >= yd) {          /* decoder text held: clear it */
            ui_clear_decodes(); s_haptic = true; a.kind = UIA_CLEAR_DECODES;
            return a;
        }
    }
    if (map_decoder() && in_spectrum(x, y)) {                                  /* audio scope -> map */
        set_map_view(MV_MAP); s_content_dirty = true; s_haptic = true;
        return a;
    }
    if (in_spectrum(x, y)) {                         /* left half: one width narrower, right half: wider */
        if (zoom_step(x < (CX + CX1) / 2 ? -1 : 1)) { s_content_dirty = true; s_haptic = true; }
    }
    return a;
}

/* ---------------------------------------------------------------- touch calibration
 * MENU > Input > Touch calibration. The FT6336U comes calibrated from the factory, but
 * not every Malahit's panel matches the screen (a report 2026-12-23: the side tiles took a
 * tap only at their left edge, Squelch only at its top edge). Four crosses near the
 * corners, each tapped with a fingertip, give the raw position the panel reports there
 * (the mean of the press's samples); a least-squares fit per axis gives
 * screen = raw * k / 4096 + o (k < 0: the axis is mirrored). A fit with |k| outside
 * 0.7 .. 1.4 or a cross more than TC_TOL px from its line is refused (a cross missed),
 * and the crosses start again. Then a check screen marks where each touch lands, with
 * Done (saves), Retry and Reset (no correction). A knob turn or press cancels and keeps
 * the old values. */
#define TC_IN    40                                /* crosses: this far in from the edges */
#define TC_TOL   24
#define TC_BW    112
#define TC_BH    52
#define TC_BY    196
#define TC_BX(i) (52 + (i) * (TC_BW + 20))
static const int16_t TC_T[4][2] = { { TC_IN, TC_IN }, { 480 - TC_IN, TC_IN }, { 480 - TC_IN, 320 - TC_IN }, { TC_IN, 320 - TC_IN } };
static const char *const TC_BN[3] = { "Done", "Retry", "Reset" };
static int     s_tc_step;                          /* 0..3: the cross being taken, 4: the check screen */
static int32_t s_tc_sx, s_tc_sy, s_tc_n;           /* this press: its raw samples summed */
static int16_t s_tc_raw[4][2];
static int16_t s_tc_old[4];                        /* kx ox ky oy on entry, for a cancel */
static int     s_tc_mx = -1, s_tc_my, s_tc_px, s_tc_py;   /* check: the mark; where the press began */
static bool    s_tc_down, s_tc_bad, s_tc_dirty;

bool ui_touch_raw(void) { return s_view == V_TCAL && s_tc_step < 4; }

void ui_touch_map(int *x, int *y)
{
    int sx = (int)(((int32_t)*x * S->tc_kx + 2048) >> 12) + S->tc_ox;
    int sy = (int)(((int32_t)*y * S->tc_ky + 2048) >> 12) + S->tc_oy;
    *x = sx < 0 ? 0 : sx > 479 ? 479 : sx;
    *y = sy < 0 ? 0 : sy > 319 ? 319 : sy;
}

static bool tc_fit(int ax, int16_t *k, int16_t *o)
{
    float mr = 0, mt = 0, srt = 0, srr = 0;
    for (int i = 0; i < 4; ++i) { mr += s_tc_raw[i][ax]; mt += TC_T[i][ax]; }
    mr /= 4; mt /= 4;
    for (int i = 0; i < 4; ++i) { float dr = s_tc_raw[i][ax] - mr; srt += dr * (TC_T[i][ax] - mt); srr += dr * dr; }
    if (srr < 1.0f) return false;
    float a = srt / srr, b = mt - a * mr, fa = a < 0 ? -a : a;
    if (fa * 4096 < TC_K_MIN || fa * 4096 > TC_K_MAX || b < -TC_O_MAX || b > TC_O_MAX) return false;
    for (int i = 0; i < 4; ++i) {
        float e = a * s_tc_raw[i][ax] + b - TC_T[i][ax];
        if (e > TC_TOL || e < -TC_TOL) return false;
    }
    *k = (int16_t)(a * 4096 + (a < 0 ? -0.5f : 0.5f));
    *o = (int16_t)(b + (b < 0 ? -0.5f : 0.5f));
    return true;
}

static void tcal_start(void)
{
    s_tc_old[0] = S->tc_kx; s_tc_old[1] = S->tc_ox; s_tc_old[2] = S->tc_ky; s_tc_old[3] = S->tc_oy;
    s_tc_step = 0; s_tc_n = s_tc_sx = s_tc_sy = 0; s_tc_bad = false; s_tc_down = false; s_tc_mx = -1;
    s_view = V_TCAL; s_sel = -1;
    s_tc_full = true;
}

static void tcal_leave(bool keep)
{
    if (!keep) { S->tc_kx = s_tc_old[0]; S->tc_ox = s_tc_old[1]; S->tc_ky = s_tc_old[2]; S->tc_oy = s_tc_old[3]; }
    s_view = V_SETUP; s_sel = -1; s_content_dirty = true; s_need_full = true;
}

static void tc_cross(int x, int y, gfx_color_t c)
{
    gfx_fill(x - 16, y, 33, 1, c);
    gfx_fill(x, y - 16, 1, 33, c);
    gfx_rect(x - 5, y - 5, 11, 11, c);
}
static void tc_ctext(int y, const gfx_font_t *f, const char *t, gfx_color_t c)
{
    gfx_text((480 - gfx_text_width(f, t)) / 2, y, f, t, c, BG);
}
static void tc_scale(char *b, size_t n, const char *ax, int k, int o)
{
    int m = (k * 1000 + (k < 0 ? -2048 : 2048)) / 4096, am = m < 0 ? -m : m;
    snprintf(b, n, "%s %s%d.%03d %+d", ax, m < 0 ? "-" : "", am / 1000, am % 1000, o);
}

static void draw_tcal(void)
{
    if (!s_tc_full && !s_tc_dirty) return;
    char b[64];
    if (s_tc_full) gfx_fill(0, 0, 480, 320, BG);
    s_tc_full = s_tc_dirty = false;
    if (s_tc_step < 4) {
        for (int i = 0; i < 4; ++i) tc_cross(TC_T[i][0], TC_T[i][1], i == s_tc_step ? ACC : i < s_tc_step ? LINE2 : LINE);
        tc_ctext(96, &font_small, "Touch calibration", FG);
        snprintf(b, sizeof b, "Tap the centre of the bright cross (%d of 4)", s_tc_step + 1);
        tc_ctext(140, &font_tiny, b, FG);
        tc_ctext(160, &font_tiny, "with the pad of a fingertip, as you would a button", FG);
        if (s_tc_bad) tc_ctext(196, &font_tiny, "Those taps did not fit: once more, each cross", AMBER);
        tc_ctext(224, &font_tiny, "Turn or press a knob to cancel", FG);
        return;
    }
    tc_ctext(52, &font_small, "Touch check", FG);
    tc_ctext(92, &font_tiny, "Tap anywhere: the cross shows where the touch lands", FG);
    char bx[24], by[24];
    tc_scale(bx, sizeof bx, "x", S->tc_kx, S->tc_ox);
    tc_scale(by, sizeof by, "y", S->tc_ky, S->tc_oy);
    snprintf(b, sizeof b, "%s    %s", bx, by);
    tc_ctext(116, &font_tiny, b, FG);
    for (int i = 0; i < 3; ++i) button(TC_BX(i), TC_BY, TC_BW, TC_BH, &font_small, TC_BN[i], false);
    if (s_tc_mx >= 0) tc_cross(s_tc_mx, s_tc_my, AMBER);
}

static ui_action_t tcal_touch(int x, int y, bool down)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (s_tc_step < 4) {                                         /* raw positions */
        if (down) { s_tc_sx += x; s_tc_sy += y; s_tc_n++; return a; }
        if (!s_tc_n) return a;
        s_tc_raw[s_tc_step][0] = (int16_t)(s_tc_sx / s_tc_n);
        s_tc_raw[s_tc_step][1] = (int16_t)(s_tc_sy / s_tc_n);
        s_tc_n = s_tc_sx = s_tc_sy = 0;
        s_haptic = true;
        if (++s_tc_step == 4) {
            int16_t kx, ox, ky, oy;
            if (tc_fit(0, &kx, &ox) && tc_fit(1, &ky, &oy)) {
                S->tc_kx = kx; S->tc_ox = ox; S->tc_ky = ky; S->tc_oy = oy;
                s_tc_bad = false; s_tc_mx = -1;
            } else { s_tc_step = 0; s_tc_bad = true; }
        }
        s_tc_full = true;
        return a;
    }
    if (down) {                                                  /* the check screen: calibrated */
        if (!s_tc_down) { s_tc_down = true; s_tc_px = x; s_tc_py = y; }
        if (x != s_tc_mx || y != s_tc_my) {
            if (s_tc_mx >= 0) tc_cross(s_tc_mx, s_tc_my, BG);  /* the old mark off, then the screen over it */
            s_tc_mx = x; s_tc_my = y; s_tc_dirty = true;
        }
        return a;
    }
    if (!s_tc_down) return a;
    s_tc_down = false;
    for (int i = 0; i < 3; ++i) {
        if (!in(s_tc_px, s_tc_py, TC_BX(i), TC_BY, TC_BW, TC_BH)) continue;
        s_haptic = true;
        if (i == 0) { tcal_leave(true); a.kind = UIA_TOUCH_CAL; }
        else if (i == 1) { s_tc_step = 0; s_tc_bad = false; s_tc_full = true; }
        else { S->tc_kx = S->tc_ky = 4096; S->tc_ox = S->tc_oy = 0; s_tc_mx = -1; s_tc_full = true; }
        break;
    }
    return a;
}

static bool s_p2;                                 /* a second finger is down (ui_touch_second) */
static int s_p2x, s_p2y;
void ui_touch_second(bool present, int x, int y) { s_p2 = present; s_p2x = x; s_p2y = y; }

ui_action_t ui_touch(int x, int y, bool down)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (s_view == V_TCAL) return tcal_touch(x, y, down);
    const bool fresh = down && !s_down;
    if (fresh) {
        s_down = true; s_dx = x; s_dy = y; s_down_ms = ST->now_ms; s_long_done = false; s_map_drag = false;
    }
    /* two fingers on the spectrum, one in each half: back to 160 kHz; the gesture then does
     * nothing else (no tap, no long press) */
    if (down && s_p2 && !s_long_done && !map_decoder() && in_spectrum(x, y) && in_spectrum(s_p2x, s_p2y) &&
        (x < (CX + CX1) / 2) != (s_p2x < (CX + CX1) / 2)) {
        s_long_done = true;
        if (S->zoom != 1) { S->zoom = 1; s_content_dirty = true; }
        s_haptic = true;
        return a;
    }
    if (down && !fresh) {
        /* the zoomed spot map follows the finger; no tap or long press after a drag */
        if (s_view == V_MAIN && map_layout() && wm_zoomed() && s_dy >= MAP_Y && s_dy < MAP_Y + MAP_H) {
            if (!s_map_drag && (abs(x - s_dx) >= DRAG_PX || abs(y - s_dy) >= DRAG_PX)) { s_map_drag = true; s_long_done = true; s_mx = s_dx; s_my = s_dy; }
            if (s_map_drag && (x != s_mx || y != s_my)) { wm_drag(x - s_mx, y - s_my, CW, MAP_H); s_mx = x; s_my = y; s_map_dirty = true; }
        }
        if (!s_long_done && ST->now_ms - s_down_ms >= (in_spectrum(s_dx, s_dy) && !map_decoder() ? LONG_SPEC_MS : LONG_MS) && abs(x - s_dx) < 20 && abs(y - s_dy) < 20) {
            s_long_done = true;
            a = long_press(s_dx, s_dy);
        }
    } else if (!down && s_down) {
        s_down = false;
        if (!s_long_done) a = tap(s_dx, s_dy);
    }
    return a;
}

void ui_tick(void) {}

bool ui_take_haptic(void) { bool h = s_haptic; s_haptic = false; return h; }
bool ui_touch_off(void) { return s_touch_off; }
bool ui_touch_chip_on(bool screen_off) { return !screen_off && !s_touch_off; }

static void tune(int dt)
{
    int32_t mult = (dt > 2 || dt < -2) ? 10 : 1;             /* acceleration */
    int64_t st = ui_steps[S->step_i];
    int64_t f = (int64_t)S->freq_hz + (int64_t)dt * mult * st;
    f -= f % st;
    if (f < SET_FREQ_MIN_HZ) f = SET_FREQ_MIN_HZ;
    if (f > SET_FREQ_MAX_HZ) f = SET_FREQ_MAX_HZ;
    S->freq_hz = (uint32_t)f;
}
static void volume(int dv) { int v = S->volume + dv; S->volume = (uint8_t)(v < 0 ? 0 : v > 63 ? 63 : v); }

ui_action_t ui_encoders(int dt, int dv)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (s_view == V_TCAL) { if (dt || dv) tcal_leave(false); return a; }   /* a knob turn cancels */
    switch (s_view) {
    case V_KEYPAD: return a;
    case V_FILTER: {                                   /* tuning: the low edge, volume: the high edge */
        int m = S->mode, stepw = m == DM_WFM ? 500 : 50;
        S->bw_hi[m] = (int16_t)(S->bw_hi[m] + dv * stepw);
        S->bw_lo[m] = (int16_t)(S->bw_lo[m] + dt * 50);
        settings_sanitize(S);
        return a; }
    case V_SETUP: case V_DSP: {                        /* tuning: the row, volume: its value */
        const cat_t *c = cur_cat();
        if (!c->n) {                                   /* Credits: tuning scrolls, volume is the volume */
            if (dt) {
                int t = s_cred_top + dt, mt = cred_max_top();
                t = t < 0 ? 0 : t > mt ? mt : t;
                if (t != s_cred_top) { s_cred_top = t; draw_credits(); }
            }
            if (dv) volume(dv);
            return a;
        }
        if (dt) {
            int i = s_sel < 0 ? (dt > 0 ? 0 : c->n - 1) : s_sel + (dt > 0 ? 1 : -1);
            if (i < 0) i = 0;
            if (i >= c->n) i = c->n - 1;
            list_select(i);
        }
        if (dv) {
            if (s_sel < 0 || s_sel >= c->n) { volume(dv); return a; }
            const row_t *t = &c->rows[s_sel];
            if (t->kind == T_ACTION) return a;
            /* acceleration on rows with a wide range (Freq correction: 40,000 steps): a fast
             * turn moves 10 or 100 steps a click */
            int32_t mult = 1;
            if ((t->mx - t->mn) / t->step >= 1000) mult = (dv > 6 || dv < -6) ? 100 : (dv > 2 || dv < -2) ? 10 : 1;
            int32_t v = tget(t) + dv * t->step * mult;
            if (t->kind == T_ENUM) { int32_t span = t->mx - t->mn + 1; v = t->mn + ((v - t->mn) % span + span) % span; }
            tset(t, v);
            draw_row(s_sel);
        }
        return a; }
    case V_CLOCK: case V_GRID: {                       /* tuning: the field, volume: its value */
        bool clk = s_view == V_CLOCK;
        int *f = clk ? &s_clock_f : &s_grid_f, nf = clk ? 3 : 6;
        if (dt) {
            int old = *f; *f = ((*f + (dt > 0 ? 1 : -1)) % nf + nf) % nf;
            if (clk) { draw_clock_field(old); draw_clock_field(*f); } else { draw_grid_field(old); draw_grid_field(*f); }
        }
        if (dv) {
            if (clk) { clock_step(s_clock_f, dv > 0 ? 1 : -1); draw_clock_field(s_clock_f); }
            else { grid_step(s_grid_f, dv > 0 ? 1 : -1); draw_grid_field(s_grid_f); draw_grid_centre(); }
        }
        return a; }
    case V_DECODER:                                    /* volume steps through the buttons */
        if (dv) {
            int old = slot_of(S->decoder), now = ((old < 0 ? 0 : old) + NSLOT + (dv > 0 ? 1 : -1)) % NSLOT;
            S->decoder = DEC_SLOT[now];
            if (old >= 0) draw_decbtn(old);
            draw_decbtn(now);
        }
        if (dt) tune(dt);
        return a;
    case V_MONITOR:                                    /* tuning: pages, volume: volume */
        if (dt) {
            const int pages = s_mon_n ? (s_mon_n + MON_ROWS - 1) / MON_ROWS : 1;
            s_mon_page = (uint8_t)(((s_mon_page + (dt > 0 ? 1 : -1)) % pages + pages) % pages);
            draw_mon_table();
        }
        if (dv) volume(dv);
        return a;
    case V_SONDE:                                      /* step through the types and HORUS (selects it) */
        if (dv) {
            int old = S->decoder == DEC_HORUS ? SB_HORUS : S->decoder == DEC_SONDE ? S->sonde_type : -1;
            int now = old < 0 ? S->sonde_type : (old + SB_HORUS + 1 + (dv > 0 ? 1 : -1)) % (SB_HORUS + 1);
            if (now == SB_HORUS) S->decoder = DEC_HORUS;
            else { S->decoder = DEC_SONDE; S->sonde_type = (uint8_t)now; }
            if (old >= 0) draw_sondebtn(old);
            draw_sondebtn(now);
        }
        if (dt) tune(dt);
        return a;
    case V_BAND:                                       /* tuning: tabs, then the memory pages */
        if (dt) {
            int pos = s_band_tab < 2 ? s_band_tab : 2 + s_band_page, np = 2 + (int)MEM_PAGES;
            pos = ((pos + (dt > 0 ? 1 : -1)) % np + np) % np;
            s_band_tab = pos < 2 ? pos : 2; s_band_page = pos < 2 ? 0 : pos - 2;
            s_content_dirty = true;
        }
        if (dv) volume(dv);
        return a;
    default:
        if (dv) volume(dv);
        if (dt && S->stn_jump && stn_shown()) {           /* Station knob: the next station, each click */
            for (int k = 0; k < (dt > 0 ? dt : -dt); ++k) {
                uint32_t f = stn_jump_to(S->freq_hz, dt);
                if (!f) break;
                S->freq_hz = f;
            }
        } else if (dt) tune(dt);
        return a;
    }
}

/* The place value (Hz) of the frequency digit at screen (x, y), or 0 if none there. */
static uint32_t freq_digit_at(int x, int y)
{
    if (s_splash || s_view == V_SSTV || s_view == V_KEYPAD || s_view == V_TCAL) return 0;
    if (y < FQ_Y || y >= FQ_Y + font_big.h) return 0;
    for (uint32_t p = S->freq_hz >= 1000000000u ? 10u : 1u; p <= 1000000000u; p *= 10u) {
        int dx, dw;
        if (freq_digit_pos(p, &dx, &dw) && x >= dx && x < dx + dw) return p;
        if (p == 1000000000u) break;
    }
    return 0;
}

ui_action_t ui_wheel_at(int x, int y, int detents)
{
    uint32_t p = az_layout() || ais_layout() ? 0 : freq_digit_at(x, y);   /* the azimuth view, the AIS chart: no frequency digits there */
    if (!p) return ui_encoders(detents, 0);
    int64_t f = (int64_t)S->freq_hz + (int64_t)detents * p;
    if (f < SET_FREQ_MIN_HZ) f = SET_FREQ_MIN_HZ;
    if (f > SET_FREQ_MAX_HZ) f = SET_FREQ_MAX_HZ;
    S->freq_hz = (uint32_t)f;
    ui_action_t a = { UIA_NONE, 0 };
    return a;
}

ui_action_t ui_knob_button(int knob, ui_btn_t ev)
{
    ui_action_t a = { UIA_NONE, 0 };
    if (s_view == V_TCAL) { if (ev == UIB_SHORT) tcal_leave(false); return a; }   /* cancel */
    if (knob == 3 && ev == UIB_LONG && s_view == V_MAIN) { a.kind = UIA_RESET_SETTINGS; return a; }   /* manual §6.1 */
    if (s_view != V_MAIN) {                                            /* a knob press leaves a screen */
        if (ev == UIB_SHORT) to_main();
        return a;
    }
    if (knob == 1) {
        if (ev == UIB_SHORT) S->step_i = (uint8_t)((S->step_i + 1) % UI_NSTEPS);
        else if (ev == UIB_LONG) {                                     /* AM -> USB -> LSB -> AM (bench) */
            S->mode = S->mode == DM_AM ? DM_USB : S->mode == DM_USB ? DM_LSB : DM_AM;
        }
    } else if (knob == 2) {
        if (ev == UIB_SHORT) { s_touch_off = !s_touch_off; s_down = false; }   /* touch panel off / on, screen on; a held press ends */
        else if (ev == UIB_LONG) S->out = (uint8_t)((S->out + 1) % 3);   /* SPK -> BOTH -> HP -> SPK */
    }
    return a;
}
