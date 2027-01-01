/* ui.h — the stock-style user interface (stock manual §4-§5).
 *
 * Layout (480 x 320, as the stock screen photos in the manual):
 *   y   0..21  indicator boxes: SQL NB NR AGC ANT PRE <mode> AGC nn VOL nn FLT lo-hi battery
 *              (tap the battery: the FLT box shows its voltage for 2 s)
 *   y  22..67  S-meter + SNR (left; tap = HARD menu), step + frequency (right; tap = keypad),
 *              audio-output icon, settings-saved dot
 *   y  70..263 main: info strip (zoom, decoder, clock), spectrum, frequency scale,
 *              waterfall, decoder text; or a menu (title + tiles); or the keypad.
 *              Spectrum / waterfall: tap = tune there, onto the signal under the finger if there is
 *              one (ui/spec_snap.c; else the nearest kHz); station names from the schedule over
 *              the spectrum (ui/stations.c); hold 0.8 s on the left half =
 *              one width narrower, on the right half = wider (40/80/160/480/960 kHz, no wrap);
 *              two fingers, one on each half = 160 kHz
 *   y 266..319 buttons HARD AUDIO VISUAL NR MODE BAND
 *
 * The UI edits a settings_t in place; the application compares it with what it
 * last applied (radio layer) and reprograms the hardware. Actions that are not
 * settings (save memory, reset, set clock) come back as ui_action_t. Portable:
 * drawing via gfx, no hardware access. */
#ifndef UI_H
#define UI_H
#include <stdint.h>
#include <stdbool.h>
#include "settings.h"
#include "spectrum.h"
#include "sigmon.h"                         /* sigmon_spur_t (MONITOR > SPUR) */
#include "rds.h"                            /* rds_t (the RDS view) */

typedef struct {                   /* live values the UI shows (owned by the application) */
    float    smeter_dbm;           /* calibrated signal level */
    float    snr_db;
    int64_t  utc_ms;
    bool     clock_set;            /* utc_ms is the real time (RTC, a time signal, make settime), not since boot */
    int      sync_state;           /* 0 unsynced, 1 acquiring, 2 locked */
    int      batt_pct;             /* -1 unknown */
    uint32_t batt_mv;              /* averaged battery voltage, 0 unknown (shown when tapped) */
    bool     charging;
    float    agc_gain_db;
    bool     stereo;               /* WFM pilot locked */
    bool     squelch_open;
    bool     dirty_settings;       /* changed since the last save (orange dot) */
    uint32_t saved_flash_ms;       /* green dot until this time */
    bool     decoder_busy;         /* activity indicator */
    char     dec_info[16];         /* after the decoder's name (RTTY: "45/170 rev", "search"), "" if none */
    uint32_t centre_hz;            /* frequency at the spectrum's centre column (x1: the LO, x2/x4: the dial) */
    float    hz_per_col;           /* spectrum scale at the current zoom */
    bool     audio_scope;          /* FT8/FT4: the spectrum is the audio, 0 Hz at column 0 (centre_hz = mid-span) */
    const char *decoder_name;      /* label on the MODE-menu decoder tile */
    uint32_t now_ms;
    uint32_t scan_sweep_ms;        /* MONITOR > SCAN: the last sweep's time (0: none yet) */
    char     rds_ps[9];            /* WFM: RDS station name, "" if none */
    char     rds_rt[65];           /* WFM: RDS RadioText */
} ui_status_t;

/* HARD > HW Status: the application fills these while ui_hw_shown(), then calls
 * ui_hw_updated(). Each line is a 9-character label, then its value (up to 16). */
#define UI_HW_ROWS  9
#define UI_HW_CHARS 25
typedef struct { char line[2][UI_HW_ROWS][UI_HW_CHARS + 1]; } ui_hw_t;   /* [0] hardware, [1] usage */
void ui_hw_attach(const ui_hw_t *hw);      /* app-owned, kept */

/* DECODE > MONITOR (ui/sigmon.c): the application gives it every panorama frame of the RF
 * (not the audio scope), in dBm, as the spectrum shows it; it does nothing while the monitor
 * is off. The console reads it (ui_mon: NULL while off) and starts, stops or clears it. */
struct sigmon;
/* a panorama frame for the signal monitor; pos (or NULL): each column's peak bin (spec_fft_peak_pos) */
void ui_mon_frame(const float *db, const int8_t *pos, int n, double centre_hz, double hz_per_col, double lo_hz, uint32_t now_ms);
const struct sigmon *ui_mon(void);
uint32_t ui_mon_now(uint32_t now_ms);   /* the time to read the table at: held during a scan's LISTEN */
enum { UI_MON_ON = 1, UI_MON_OFF, UI_MON_CLEAR, UI_MON_SPUR, UI_MON_UNSPUR };
bool ui_mon_cmd(int op);                 /* true: the spur list changed (save it: ui_spurs) */
/* MONITOR > SPUR: the radio's own signals, not listed (ui/sigmon.h); the application loads and
 * saves them (app/spurs.h) */
void ui_spurs_set(const sigmon_spur_t *s, int n);
int  ui_spurs(const sigmon_spur_t **s);
/* the monitor's rows: the application gives them (heap, only while ui_mon_on(): the decoders
 * are off then) and takes them back; returns the rows it had (NULL: none) */
bool ui_mon_on(void);
void *ui_mon_attach(void *rows, int cap);
/* MONITOR > SCAN: the state and range the screen asks for; the application sweeps and gives
 * each sweep's time (ui_mon_look) and each step's columns (ui_mon_frame) */
enum { UI_SCAN_OFF = 0, UI_SCAN_RUN, UI_SCAN_LISTEN };
int  ui_scan(uint32_t *from_hz, uint32_t *to_hz);
void ui_scan_cmd(int state, uint32_t from_hz, uint32_t to_hz);   /* console; from, to 0: as set */
void ui_mon_look(uint32_t look_ms);
bool ui_hw_shown(void);
void ui_hw_updated(void);

typedef enum {
    UIA_NONE = 0,
    UIA_SAVE_MEM,                  /* arg = cell */
    UIA_RECALL_MEM,                /* arg = cell */
    UIA_RESET_SETTINGS,
    UIA_SET_CLOCK,                 /* arg = seconds of day (UTC) */
    UIA_SET_GRID,                  /* the UI wrote settings.qth (HARD > Set Grid) */
    UIA_CLEAR_DECODES,
    UIA_SAVE_NOW,
    UIA_TOUCH_CAL,                 /* MENU > Input > Touch calibration done: save the settings */
    UIA_SAVE_SPURS,                /* MONITOR > SPUR: the spur list changed (ui_spurs): save it */
} ui_action_kind_t;
typedef struct { ui_action_kind_t kind; int32_t arg; } ui_action_t;

typedef enum { UIB_NONE = 0, UIB_SHORT, UIB_LONG } ui_btn_t;

void ui_init(settings_t *s, ui_status_t *st, spec_t *spec);
/* events; each may return an action for the application */
ui_action_t ui_touch(int x, int y, bool down);         /* call every poll (down/up), long press inside */
/* the second finger of a two-finger touch (screen coordinates, after ui_touch_map), or none:
 * call before ui_touch on every poll */
void        ui_touch_second(bool present, int x, int y);
/* Touch calibration: the panel's raw position to the screen (settings tc_*), clamped to
 * 480 x 320. Not while ui_touch_raw(): the calibration screen takes raw positions. */
void        ui_touch_map(int *x, int *y);
bool        ui_touch_raw(void);
ui_action_t ui_encoders(int tune_detents, int vol_detents);
ui_action_t ui_wheel_at(int x, int y, int detents);     /* browser wheel: steps the frequency digit there, else tunes */
ui_action_t ui_knob_button(int knob, ui_btn_t ev);      /* knob 1 = tuning, 2 = volume, 3 = both (long = reset) */
bool        ui_batt_volts_shown(void);                  /* battery voltage on show (tapped < 2 s ago) */
void        ui_tick(void);                              /* long-press timing; uses st->now_ms */
/* drawing: call often; redraws only what changed */
void ui_draw(void);
void ui_full_redraw(void);
void ui_splash_show(void);                              /* "Cooee SDR / by VK3TR" until ui_splash_end() */
void ui_splash_end(void);
void ui_spectrum_updated(void);                         /* new spectrum row pushed */
void ui_decode_line(const char *line);
/* the same, but first removes a line that contains key (one line per sender, the latest last) */
void ui_decode_line_replace(const char *key, const char *line);
bool ui_decoder_enlarged(void);                         /* the decoder text enlarged (a tap on it) */
const char *ui_decode_at(int i);                       /* decoder line i (0 = oldest), NULL past the last */
void ui_decode_text(const char *text);                  /* CW/RTTY: append to the last line, wrap, \n = new line */
void ui_clear_decodes(void);
/* the spot store (17 KB of heap) for WSPR, FT8 and FT4: on when one of them starts, off
 * before another decoder takes the heap */
void ui_spot_store(bool on);
void ui_wspr_spot(const char *text, float snr_db, int64_t t_ms);   /* a WSPR decode for the map */
void ui_ft8_spot(const char *text, float snr_db, int64_t t_ms);    /* an FT8/FT4 message for the map */
/* SSTV picture (RGB565, owned by the application; NULL detaches). Shown instead of
 * the panorama while the decoder is SSTV; tap it for the full-size view. */
#define UI_SSTV_W 320
#define UI_SSTV_H 256
void ui_sstv_attach(const uint16_t *img);
void ui_sstv_rows(int r0, int r1);                      /* rows [r0, r1) changed */
void ui_sstv_text(int line, const char *t);            /* text panel line 0..8 (0 = title) */
/* Balloon position (radiosondes and HORUS): while one of those is the decoder and it
 * has a fix, a QR code of "geo:lat,lon" (5 decimals) shows instead of the panorama,
 * the decoder's lines beside it; redrawn when the text changes. Cleared by
 * ui_geo_clear() and by a change of decoder. */
void ui_geo_set(double lat, double lon);
/* the coastline file (ui/coast.h) for the AIS chart's land, or NULL (none, or being loaded); it is
 * checked (CRC) the first time the chart needs it */
void ui_coast_attach(const uint8_t *file);
void ui_geo_clear(void);
/* step table shared with the application */
#define UI_NSTEPS 10
extern const uint32_t ui_steps[UI_NSTEPS];
const char *ui_mode_name(int dm);
const char *ui_sam_name(int sb);              /* 0 SAM, 1 SAM-U, 2 SAM-L */
/* hit regions for tests */
/* Touch off (a volume-knob press toggles it): the caller drops the panel's touches; the
 * web page's still arrive. */
bool ui_touch_off(void);
/* The touch chip should be awake: the screen on and touch not off. Otherwise the caller
 * hibernates it (ft6x36_keep), so it stops scanning the panel (PR #32). */
bool ui_touch_chip_on(bool screen_off);
/* WFM: the receiver's RDS decoder, for the RDS view (read only, kept); NULL: no RDS switch */
void ui_rds_attach(const rds_t *r);
bool ui_in_menu(void);
uint32_t ui_ais_selected(void);               /* the AIS chart's selected MMSI, 0 none (for tests) */
/* a tap hit a button since the last call (for the HARD > Haptic feedback) */
bool ui_take_haptic(void);
#endif
