/* cooee_sim.c: the Cooee SDR screen on the desktop (SDL2).
 *
 * Runs the firmware's own UI code (ui/, the ILI9488 driver, the settings and the band
 * plan) in a window, its receive DSP (sim_rx.c) and its decoders (sim_dec.c) on a synthetic
 * band (sim_band.c), an I/Q recording (sim_iqfile.c), a KiwiSDR (sim_kiwi.c) or an SDRplay RSP2 on
 * USB (sim_rsp.c), with the audio
 * on the computer's speakers. The mouse is the touch screen, the wheel and the keys are the
 * knobs, as on the browser mirror page. The settings are kept in a file that stands in for
 * the FRAM.
 *
 *   build-sim/cooee-sim [--scale N] [--fram FILE] [--mute] [--iq FILE.wav [--iq-hz HZ] [--iq-gain DB]]
 *                       [--kiwi HOST[:PORT] [--kiwi-pass PW] [--kiwi-gain DB]]
 *                       [--rsp [--rsp-serial S] [--rsp-ant A|B|HIZ]]
 *                       [--shot FILE.bmp --after MS] [--script FILE]
 *
 * --script runs one command a line, then quits (for screenshots and tests; # starts a comment):
 *   wait MS | tap X Y | hold X Y MS | drag X0 Y0 X1 Y1 MS | wheel X Y DETENTS
 *   knobs TUNE VOL | press 1|2|3 short|long | shot FILE.bmp | quit
 *   mouse WX WY down|move|up   (a real SDL mouse event, in window pixels: tests the mouse path)
 *   expect X Y RRGGBB          (the screen pixel must have this colour, else exit 1)
 *
 * Mouse: click or drag = touch; Ctrl+drag adds a second finger (mirrored across the
 * screen) for the two-finger gestures. Wheel = tuning (over a frequency digit it steps
 * that digit), Shift+wheel = volume. Keys: Left/Right tuning, Down/Up volume, Enter and
 * Space the knob presses (hold 1 s for a long press), Ctrl+Backspace both knobs held
 * (reset), F12 a screenshot, Ctrl+Q quit. */
#include <SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "ili9488.h"
#include "gfx.h"
#include "ui.h"
#include "band_plan.h"
#include "sim_radio.h"
#include "sim_rx.h"
#include "sim_iqfile.h"
#include "sim_kiwi.h"
#include "sim_dec.h"
#include "sim_mon.h"
#include "spurs.h"
#include "utc_clock.h"

#define SPLASH_MS     2000u            /* app/main.c */
#define SAVE_DELAY_MS 4000u            /* app/main.c: the settings save 4 s after the last change */
#define LONG_MS       1000u            /* a knob press held this long is a long press (web/index.html) */
#define FRAM_SIZE     32768u           /* FM25W256 */

/* ---- the panel: the driver's bus calls land in a frame buffer ---- */
static uint8_t fb[LCD_H][LCD_W][3];
static int cx0, cx1, cy0, cy1, px, py, sub;
static uint8_t cur[3];
static bool fb_dirty = true, inverted;
void lcd_bus_reset_pin(bool h) { (void)h; }
void lcd_bus_delay_ms(uint32_t ms) { (void)ms; }
void lcd_bus_cmd(uint8_t c, const uint8_t *d, size_t n)
{
    if (c == 0x2A && n >= 4) { cx0 = d[0] << 8 | d[1]; cx1 = d[2] << 8 | d[3]; }
    if (c == 0x2B && n >= 4) { cy0 = d[0] << 8 | d[1]; cy1 = d[2] << 8 | d[3]; }
    if (c == 0x2C) { px = cx0; py = cy0; sub = 0; }
    if (c == 0x21 || c == 0x20) { inverted = c == 0x21; fb_dirty = true; }   /* INVON / INVOFF */
}
void lcd_bus_pixels_begin(void) {}
void lcd_bus_pixels(const uint8_t *rgb, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        cur[sub++] = rgb[i];
        if (sub == 3) {
            sub = 0;
            if (py <= cy1 && px < LCD_W && py < LCD_H) memcpy(fb[py][px], cur, 3);
            if (++px > cx1) { px = cx0; py++; }
        }
    }
    fb_dirty = true;
}
void lcd_bus_pixels_end(void) {}

/* ---- the FRAM: a file ---- */
static uint8_t s_fram[FRAM_SIZE];
static char s_fram_path[512];
static bool fram_rd(uint16_t a, void *dst, uint32_t n)
{
    if ((uint32_t)a + n > FRAM_SIZE) return false;
    memcpy(dst, s_fram + a, n); return true;
}
static bool fram_wr(uint16_t a, const void *src, uint32_t n)
{
    if ((uint32_t)a + n > FRAM_SIZE) return false;
    memcpy(s_fram + a, src, n);
    FILE *f = fopen(s_fram_path, "wb");
    if (!f) { fprintf(stderr, "cooee-sim: cannot write %s: %s\n", s_fram_path, strerror(errno)); return false; }
    const bool ok = fwrite(s_fram, 1, FRAM_SIZE, f) == FRAM_SIZE;
    return fclose(f) == 0 && ok;
}
static void fram_open(const char *path)
{
    if (path) snprintf(s_fram_path, sizeof s_fram_path, "%s", path);
    else {
        const char *home = getenv("HOME");
        char dir[400];
        snprintf(dir, sizeof dir, "%s/.config/cooee-sim", home ? home : ".");
        mkdir(dir, 0755);                            /* the parent ~/.config normally exists */
        snprintf(s_fram_path, sizeof s_fram_path, "%s/fram.bin", dir);
    }
    memset(s_fram, 0xff, sizeof s_fram);             /* a blank part */
    FILE *f = fopen(s_fram_path, "rb");
    if (f) { if (fread(s_fram, 1, FRAM_SIZE, f) != FRAM_SIZE) memset(s_fram, 0xff, sizeof s_fram); fclose(f); }
}

/* ---- the radio ---- */
static settings_t S, S_hw, S_saved;
static ui_status_t ST;
static spec_t SP;
static ui_hw_t HW;
static uint32_t s_changed_at;
static bool s_hw_valid;
static bool s_plan_stored, s_plan_save_ok, s_spur_save_ok;   /* the band plan's FRAM area (as app/main.c) */

static int64_t utc_ms(void)
{
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void save_settings(const char *why)
{
    if (settings_save(&S, fram_wr, fram_rd)) { S_saved = S; ST.saved_flash_ms = ST.now_ms + 1000u; printf("settings saved (%s)\n", why); }
    else printf("settings: not saved (%s)\n", why);
}

/* MONITOR > SPUR: the list to the FRAM file (as app/main.c spurs_store): with no band plan record
 * yet the defaults go first, so the area is ours to firmware without spurs too */
static void spurs_store(void)
{
    const sigmon_spur_t *sp;
    const int n = ui_spurs(&sp);
    if (!s_spur_save_ok) { printf("spurs: %d, not saved (FRAM area not ours)\n", n); return; }
    if (!s_plan_stored && s_plan_save_ok && band_plan_save(fram_wr)) s_plan_stored = true;
    printf("spurs: %d, %s\n", n, spurs_save(fram_wr, sp, n) ? "saved" : "not saved (FRAM file error)");
}

/* what apply_settings() does with a changed setting, for the parts the screen shows; force: the
 * monitor came on or went off (the view and the decoder follow it) */
static bool s_force_apply;
static void apply_settings(void)
{
    settings_sanitize(&S);
    if (s_hw_valid && !s_force_apply && !memcmp(&S, &S_hw, sizeof S)) return;
    s_force_apply = false;
#define CH(f) (!s_hw_valid || memcmp(&S.f, &S_hw.f, sizeof S.f))
    if (s_hw_valid && CH(decoder)) { sim_decoder_preset(&S); S.scope_flip = 0; }
    const uint32_t df = S.freq_hz > S_hw.freq_hz ? S.freq_hz - S_hw.freq_hz : S_hw.freq_hz - S.freq_hz;
    if (s_hw_valid && (CH(zoom) || CH(decoder) || CH(mode) || CH(rf_gain) || CH(att_db) || CH(preamp) || df > 50000u))
        spec_auto_settle(&SP);
#undef CH
    sim_rx_apply(&S, s_hw_valid ? &S_hw : NULL);         /* first: it may retune a Kiwi */
    sim_view(&S, sim_rx_lo(&S), &ST, &SP);
    sim_spec_settings(&S, &SP);
    sim_dec_apply(&S, sim_rx_lo(&S));
    if (s_hw_valid && memcmp(&S, &S_saved, sizeof S)) s_changed_at = ST.now_ms ? ST.now_ms : 1;
    S_hw = S; s_hw_valid = true;
}

static void do_action(ui_action_t a)
{
    switch (a.kind) {
    case UIA_SAVE_MEM: {
        mem_cell_t *c = settings_mem(&S, (unsigned)a.arg);
        c->used = 1; c->freq_hz = S.freq_hz; c->mode = S.mode;
        c->bw_lo = S.bw_lo[S.mode]; c->bw_hi = S.bw_hi[S.mode];
        break; }
    case UIA_RECALL_MEM: {
        const mem_cell_t *c = settings_mem_c(&S, (unsigned)a.arg);
        S.freq_hz = c->freq_hz; S.mode = c->mode;
        if (c->mode == DM_AM) settings_am_recall(&S, c->bw_lo, c->bw_hi);
        else { S.bw_lo[c->mode] = c->bw_lo; S.bw_hi[c->mode] = c->bw_hi; }
        uint32_t hz; uint8_t mode = S.mode;
        if (S.decoder != DEC_OFF && band_plan_snap(S.decoder, c->freq_hz, &hz, &mode)) { S.freq_hz = hz; S.mode = mode; }
        break; }
    case UIA_RESET_SETTINGS: settings_defaults(&S); ui_full_redraw(); break;
    case UIA_SET_CLOCK: printf("Set Clock: the simulator shows the computer's clock\n"); break;
    case UIA_SAVE_NOW: save_settings("volume knob held"); break;
    case UIA_TOUCH_CAL: save_settings("touch calibration"); break;
    case UIA_SAVE_SPURS: spurs_store(); break;
    default: break;
    }
}

static sim_kiwi_t *s_kiwi;
static sim_rsp_t *s_rsp;
static const char *s_source = "synthetic band";
static void hw_fill(void)
{
    static const char *const L0[UI_HW_ROWS] = { "Device   desktop simulator", "Receiver firmware DSP", "", "Decoders as the radio",
                                                "Settings file (FRAM)", "", "", "", "" };
    memset(&HW, 0, sizeof HW);
    for (int i = 0; i < UI_HW_ROWS; ++i) snprintf(HW.line[0][i], sizeof HW.line[0][i], "%s", L0[i]);
    snprintf(HW.line[0][2], sizeof HW.line[0][2], "Antenna  %s", s_source);
    if (s_kiwi) { char st[64]; sim_kiwi_state(s_kiwi, st, sizeof st); snprintf(HW.line[0][5], sizeof HW.line[0][5], "Kiwi %.20s", st); }
    if (s_rsp) {
        char st[64]; uint32_t un, dr, ov; sim_rsp_state(s_rsp, st, sizeof st); sim_rsp_counts(s_rsp, &un, &dr, &ov);
        char l6[64]; snprintf(l6, sizeof l6, "RSP2 gaps %lu, ovld %lu", (unsigned long)un, (unsigned long)ov);
        char *c = strchr(st, ','); if (c) *c = 0;       /* the rate, or the state */
        snprintf(HW.line[0][5], sizeof HW.line[0][5], "RSP2 %.20s", st);
        snprintf(HW.line[0][6], sizeof HW.line[0][6], "%.25s", l6);
    }
    snprintf(HW.line[1][0], sizeof HW.line[1][0], "Uptime   %lu s", (unsigned long)(ST.now_ms / 1000u));
}

/* ---- the window ---- */
typedef struct { bool down; uint32_t at; bool fired; int knob; } press_t;
static void press_down(press_t *p, uint32_t now) { if (!p->down) { p->down = true; p->at = now; p->fired = false; } }
static void press_up(press_t *p)
{
    if (!p->down) return;
    p->down = false;
    if (!p->fired) do_action(ui_knob_button(p->knob, UIB_SHORT));
}
static void press_tick(press_t *p, uint32_t now)
{
    if (p->down && !p->fired && now - p->at >= LONG_MS) { p->fired = true; do_action(ui_knob_button(p->knob, UIB_LONG)); }
}

static void save_bmp(const char *path)
{
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(fb, LCD_W, LCD_H, 24, LCD_W * 3, SDL_PIXELFORMAT_RGB24);
    if (s && SDL_SaveBMP(s, path) == 0) printf("screenshot: %s\n", path);
    else fprintf(stderr, "cooee-sim: screenshot failed: %s\n", SDL_GetError());
    SDL_FreeSurface(s);
}

static void usage(void)
{
    fprintf(stderr, "usage: cooee-sim [--scale N] [--fram FILE] [--mute] [--iq FILE.wav [--iq-hz HZ] [--iq-gain DB]]\n"
                    "                 [--kiwi HOST[:PORT] [--kiwi-pass PW] [--kiwi-gain DB]]\n"
                    "                 [--rsp [--rsp-serial S] [--rsp-ant A|B|HIZ]]\n"
                    "                 [--shot FILE.bmp --after MS] [--script FILE]\n");
    exit(2);
}

/* ---- --script: one command at a time; a touch lasts over several 20 ms polls ---- */
static FILE *s_script;
static SDL_Window *s_win;
static uint32_t s_busy_until;                        /* the current command runs until then */
static struct { bool on; int x0, y0, x1, y1; uint32_t t0, ms; } s_stroke;   /* a scripted finger */
static bool script_step(uint32_t now, bool *quit)
{
    if (!s_script || now < s_busy_until) return false;
    char line[256];
    while (fgets(line, sizeof line, s_script)) {
        char cmd[16] = "", arg[200] = ""; int a = 0, b = 0, c = 0, d = 0, e = 0;
        char *hash = strchr(line, '#'); if (hash) *hash = 0;
        if (sscanf(line, "%15s", cmd) != 1) continue;
        if (!strcmp(cmd, "wait") && sscanf(line, "%*s %d", &a) == 1) s_busy_until = now + (uint32_t)a;
        else if (!strcmp(cmd, "tap") && sscanf(line, "%*s %d %d", &a, &b) == 2) {
            s_stroke = (typeof(s_stroke)){ true, a, b, a, b, now, 100 }; s_busy_until = now + 160;
        } else if (!strcmp(cmd, "hold") && sscanf(line, "%*s %d %d %d", &a, &b, &c) == 3) {
            s_stroke = (typeof(s_stroke)){ true, a, b, a, b, now, (uint32_t)c }; s_busy_until = now + (uint32_t)c + 60;
        } else if (!strcmp(cmd, "drag") && sscanf(line, "%*s %d %d %d %d %d", &a, &b, &c, &d, &e) == 5) {
            s_stroke = (typeof(s_stroke)){ true, a, b, c, d, now, (uint32_t)e }; s_busy_until = now + (uint32_t)e + 60;
        } else if (!strcmp(cmd, "wheel") && sscanf(line, "%*s %d %d %d", &a, &b, &c) == 3) do_action(ui_wheel_at(a, b, c));
        else if (!strcmp(cmd, "knobs") && sscanf(line, "%*s %d %d", &a, &b) == 2) do_action(ui_encoders(a, b));
        else if (!strcmp(cmd, "press") && sscanf(line, "%*s %d %199s", &a, arg) == 2)
            do_action(ui_knob_button(a, !strcmp(arg, "long") ? UIB_LONG : UIB_SHORT));
        else if (!strcmp(cmd, "shot") && sscanf(line, "%*s %199s", arg) == 1) { ui_draw(); save_bmp(arg); }
        else if (!strcmp(cmd, "mouse") && sscanf(line, "%*s %d %d %199s", &a, &b, arg) == 3) {
            SDL_Event ev; memset(&ev, 0, sizeof ev);
            const bool mv = !strcmp(arg, "move");
            ev.type = mv ? SDL_MOUSEMOTION : !strcmp(arg, "down") ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
            if (mv) { ev.motion.windowID = SDL_GetWindowID(s_win); ev.motion.x = a; ev.motion.y = b; }
            else { ev.button.windowID = SDL_GetWindowID(s_win); ev.button.button = SDL_BUTTON_LEFT; ev.button.x = a; ev.button.y = b;
                   ev.button.state = ev.type == SDL_MOUSEBUTTONDOWN ? SDL_PRESSED : SDL_RELEASED; ev.button.clicks = 1; }
            SDL_PushEvent(&ev);
            s_busy_until = now + 60;                 /* a few touch polls before the next command */
        }
        else if (!strcmp(cmd, "expect") && sscanf(line, "%*s %d %d %x", &a, &b, (unsigned *)&c) == 3 && a >= 0 && a < LCD_W && b >= 0 && b < LCD_H) {
            ui_draw();
            const unsigned got = (unsigned)fb[b][a][0] << 16 | (unsigned)fb[b][a][1] << 8 | fb[b][a][2];
            if (got != (unsigned)c) { fprintf(stderr, "cooee-sim: expect %d,%d: %06x, not %06x\n", a, b, got, (unsigned)c); exit(1); }
            printf("expect %d,%d: ok\n", a, b);
        }
        else if (!strcmp(cmd, "quit")) { *quit = true; }
        else { fprintf(stderr, "cooee-sim: script: cannot read \"%s\"\n", cmd); exit(2); }
        return true;                                 /* one command per pass, so the UI sees each */
    }
    *quit = true;                                    /* the end of the script */
    return false;
}
/* the scripted finger's position now, and whether it is down */
static bool script_touch(uint32_t now, int *x, int *y)
{
    if (!s_stroke.on) return false;
    const uint32_t dt = now - s_stroke.t0;
    if (dt >= s_stroke.ms) { s_stroke.on = false; *x = s_stroke.x1; *y = s_stroke.y1; return false; }
    *x = s_stroke.x0 + (int)((int64_t)(s_stroke.x1 - s_stroke.x0) * dt / s_stroke.ms);
    *y = s_stroke.y0 + (int)((int64_t)(s_stroke.y1 - s_stroke.y0) * dt / s_stroke.ms);
    return true;
}

int main(int argc, char **argv)
{
    int scale = 2; const char *fram = NULL, *shot = NULL, *iq = NULL; long after = -1; bool mute = false;
    uint32_t iq_hz = 0; float iq_gain_db = 0;
    const char *kiwi = NULL, *kiwi_pass = ""; int kiwi_gain = -1;
    bool rsp = false; const char *rsp_serial = NULL; sim_rsp_ant_t rsp_ant = SIM_RSP_ANT_A;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--fram") && i + 1 < argc) fram = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--after") && i + 1 < argc) after = atol(argv[++i]);
        else if (!strcmp(argv[i], "--mute")) mute = true;
        else if (!strcmp(argv[i], "--iq") && i + 1 < argc) iq = argv[++i];
        else if (!strcmp(argv[i], "--iq-hz") && i + 1 < argc) iq_hz = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--iq-gain") && i + 1 < argc) iq_gain_db = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--kiwi") && i + 1 < argc) kiwi = argv[++i];
        else if (!strcmp(argv[i], "--kiwi-pass") && i + 1 < argc) kiwi_pass = argv[++i];
        else if (!strcmp(argv[i], "--kiwi-gain") && i + 1 < argc) kiwi_gain = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--rsp")) rsp = true;
        else if (!strcmp(argv[i], "--rsp-serial") && i + 1 < argc) { rsp = true; rsp_serial = argv[++i]; }
        else if (!strcmp(argv[i], "--rsp-ant") && i + 1 < argc) {
            rsp = true;
            if (!sim_rsp_parse_ant(argv[++i], &rsp_ant)) { fprintf(stderr, "cooee-sim: --rsp-ant %s: give A, B or HIZ\n", argv[i]); return 2; }
        }
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) {
            if (!(s_script = fopen(argv[++i], "r"))) { fprintf(stderr, "cooee-sim: %s: %s\n", argv[i], strerror(errno)); return 2; }
        }
        else usage();
    }
    if (scale < 1 || scale > 6 || (shot && after < 0) || (iq && kiwi) || (rsp && (iq || kiwi))) usage();

    sim_rx_init();
    utc_init(utc_ms());                                  /* the radio's clock, from the computer's */
    if (kiwi) {
        char host[256], err[300]; int port;
        if (!sim_kiwi_parse(kiwi, host, sizeof host, &port)) { fprintf(stderr, "cooee-sim: --kiwi %s: give HOST or HOST:PORT\n", kiwi); return 2; }
        printf("KiwiSDR: connecting to %s port %d\n", host, port);
        if (!(s_kiwi = sim_kiwi_open(host, port, kiwi_pass, kiwi_gain, err, sizeof err))) { fprintf(stderr, "cooee-sim: %s\n", err); return 2; }
        sim_rx_use_kiwi(s_kiwi, powf(10.0f, iq_gain_db / 20.0f));
        s_source = "KiwiSDR";
    }
    if (rsp) {
        char err[300];
        if (!(s_rsp = sim_rsp_open(rsp_serial, rsp_ant, 7074000u, err, sizeof err))) { fprintf(stderr, "cooee-sim: --rsp: %s\n", err); return 2; }
        sim_rx_use_rsp(s_rsp, powf(10.0f, iq_gain_db / 20.0f));
        s_source = rsp_ant == SIM_RSP_ANT_B ? "RSP2, B" : rsp_ant == SIM_RSP_ANT_HIZ ? "RSP2, Hi-Z" : "RSP2, A";
    }
    if (iq) {
        char err[300];
        sim_iqfile_t *f = sim_iqfile_open(iq, err, sizeof err);
        if (!f) { fprintf(stderr, "cooee-sim: %s\n", err); return 2; }
        if (!iq_hz) iq_hz = sim_iqfile_name_hz(iq);
        if (!iq_hz) { fprintf(stderr, "cooee-sim: give the recording's centre frequency with --iq-hz (none in its name)\n"); return 2; }
        sim_rx_use_file(f, iq_hz, powf(10.0f, iq_gain_db / 20.0f));
        s_source = "recording";
        printf("recording: %s, %u Hz, %.1f s, centre %u Hz\n", iq, sim_iqfile_rate(f), sim_iqfile_seconds(f), iq_hz);
    }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) { fprintf(stderr, "cooee-sim: SDL: %s\n", SDL_GetError()); return 1; }
    /* the audio: 16 kHz stereo float, as the receive chain gives it (SDL converts for the device) */
    SDL_AudioDeviceID audio = 0;
    if (!mute && SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        SDL_AudioSpec want = { .freq = 16000, .format = AUDIO_F32SYS, .channels = 2, .samples = 512 }, have;
        audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (audio) SDL_PauseAudioDevice(audio, 0);
        else fprintf(stderr, "cooee-sim: no audio (%s); running silent\n", SDL_GetError());
    }
    SDL_Window *win = s_win = SDL_CreateWindow("Cooee SDR simulator", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       LCD_W * scale, LCD_H * scale, SDL_WINDOW_RESIZABLE);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, 0) : NULL;
    SDL_Texture *tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, LCD_W, LCD_H) : NULL;
    if (!tex) { fprintf(stderr, "cooee-sim: SDL: %s\n", SDL_GetError()); return 1; }
    SDL_RenderSetLogicalSize(ren, LCD_W, LCD_H);

    fram_open(fram);
    const set_load_t ld = settings_load(&S, fram_rd);
    if (iq) S.freq_hz = iq_hz + 3000u;                  /* start inside the recording */
    if (s_kiwi && (S.freq_hz > 30000000u || zoom_wide(S.zoom))) {   /* a Kiwi covers 0-30 MHz, one channel */
        S.freq_hz = 7074000u; S.mode = DM_USB; S.zoom = 1;
    }
    printf("settings: %s (%s)\n", ld == SET_LOADED ? "loaded" : "defaults", s_fram_path);
    {   /* the band plan, then the monitor's spurs inside its area (as app/main.c at boot) */
        const set_load_t pl = band_plan_load(fram_rd);
        s_plan_save_ok = pl == SET_LOADED || pl == SET_BLANK || pl == SET_BAD_CRC;
        s_plan_stored = pl == SET_LOADED;
        if (pl == SET_BAD_CRC) band_plan_reset();
        static sigmon_spur_t sp[SIGMON_SPUR_CAP];
        int nsp = 0;
        const set_load_t sl = s_plan_save_ok ? spurs_load(fram_rd, sp, &nsp) : SET_FOREIGN;
        s_spur_save_ok = sl == SET_LOADED || sl == SET_BLANK || sl == SET_BAD_CRC;
        ui_spurs_set(sp, nsp);
        printf("band plan: %s; monitor spurs: %d\n", pl == SET_LOADED ? "from the FRAM file" : "defaults", nsp);
    }
    S_saved = S;

    const uint32_t t0 = SDL_GetTicks();
    ST.now_ms = 1; ST.batt_pct = 80; ST.batt_mv = 4000; ST.clock_set = true; ST.agc_gain_db = 20;
    spec_init(&SP);
    ili9488_init();
    sim_dec_init(&ST, &SP);
    sim_mon_init(&ST);
    sim_rx_set_voice(sim_dec_m17_voice);
    sim_ui_lock();                                       /* the decoder thread's first UI call waits for ui_init() */
    apply_settings();
    if (S.invert) ili9488_invert(true);
    ui_init(&S, &ST, &SP);
    ui_hw_attach(&HW);
    ui_splash_show();
    sim_ui_unlock();
    bool splash = true;

    press_t knob1 = { .knob = 1 }, knob2 = { .knob = 2 };
    bool mouse_down = false, quit = false;
    int mx = 0, my = 0;
    uint32_t last_spec = 0, last_status = 0, last_touch = 0, wf_skip = 0;
    /* the radio's own clock: I/Q frames made so far, from the UTC second of day at the start */
    const double t_start = (double)(utc_ms() % 86400000) / 1000.0;
    uint64_t frames_done = 0;
    bool hw_shown = false; uint32_t hw_at = 0;
    uint32_t tick_acc = 0;                               /* frames toward the next 1 ms of the radio's clock */
    char kiwi_said[96] = "", rsp_said[96] = "";
    while (!quit) {
        sim_ui_lock();                                   /* the decoders wait while the loop uses the UI */
        const uint32_t now = SDL_GetTicks() - t0 + 1;
        ST.now_ms = now;
        int tune = 0, vol = 0;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: quit = true; break;
            case SDL_MOUSEBUTTONDOWN: if (e.button.button == SDL_BUTTON_LEFT) { mouse_down = true; mx = e.button.x; my = e.button.y; } break;
            case SDL_MOUSEBUTTONUP:   if (e.button.button == SDL_BUTTON_LEFT) { mouse_down = false; mx = e.button.x; my = e.button.y; } break;
            case SDL_MOUSEMOTION: mx = e.motion.x; my = e.motion.y; break;
            case SDL_MOUSEWHEEL: {
                const int d = e.wheel.y * (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1);
                if (!d) break;
                if (SDL_GetModState() & KMOD_SHIFT) vol += d;
                else do_action(ui_wheel_at(mx, my, d));      /* the pointer's last screen position */
                break; }
            case SDL_KEYDOWN: {
                const SDL_Keycode k = e.key.keysym.sym; const bool ctrl = e.key.keysym.mod & KMOD_CTRL;
                if (k == SDLK_q && ctrl) quit = true;
                else if (k == SDLK_LEFT) tune--;
                else if (k == SDLK_RIGHT) tune++;
                else if (k == SDLK_DOWN) vol--;
                else if (k == SDLK_UP) vol++;
                else if ((k == SDLK_RETURN || k == SDLK_KP_ENTER) && !e.key.repeat) press_down(&knob1, now);
                else if (k == SDLK_SPACE && !e.key.repeat) press_down(&knob2, now);
                else if (k == SDLK_BACKSPACE && ctrl && !e.key.repeat) do_action(ui_knob_button(3, UIB_LONG));
                else if (k == SDLK_F12 && !e.key.repeat) {
                    char p[64]; snprintf(p, sizeof p, "cooee-sim-%lld.bmp", (long long)(utc_ms() / 1000)); save_bmp(p);
                }
                break; }
            case SDL_KEYUP:
                if (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER) press_up(&knob1);
                else if (e.key.keysym.sym == SDLK_SPACE) press_up(&knob2);
                break;
            default: break;
            }
        }
        press_tick(&knob1, now); press_tick(&knob2, now);
        script_step(now, &quit);
        if (tune || vol) do_action(ui_encoders(tune, vol));

        /* touch, every 20 ms as on the radio; the mouse is exact (like the browser page: no calibration) */
        if (now - last_touch >= 20) {
            static bool was_down;
            last_touch = now;
            /* SDL already gives mouse events in screen pixels (SDL_RenderSetLogicalSize scales them);
             * converting them again halved every position at --scale 2 */
            int x = mx, y = my;
            static bool s_was_scripted;
            const bool scripted = script_touch(now, &x, &y);
            if (scripted || s_was_scripted) mouse_down = scripted;   /* the script's finger, while it lasts */
            s_was_scripted = scripted;
            x = x < 0 ? 0 : x >= LCD_W ? LCD_W - 1 : x; y = y < 0 ? 0 : y >= LCD_H ? LCD_H - 1 : y;
            if (ui_touch_off()) mouse_down = false;      /* touch off (a volume-knob press): the panel's touches are dropped */
            if (mouse_down || was_down) {
                const bool two = mouse_down && (SDL_GetModState() & KMOD_CTRL);
                ui_touch_second(two, LCD_W - 1 - x, y);
                do_action(ui_touch(x, y, mouse_down));
            }
            was_down = mouse_down;
        }

        {   /* DECODE > MONITOR on or off, SCAN (app/main.c monitor_sync) */
            const bool was = sim_mon_rows();
            sim_mon_sync();
            if (sim_mon_rows() != was) s_force_apply = true;
            sim_rx_mute(sim_mon_scanning());
        }
        apply_settings();
        if (s_changed_at && now - s_changed_at >= SAVE_DELAY_MS) { s_changed_at = 0; if (memcmp(&S, &S_saved, sizeof S)) save_settings("auto"); }
        ST.dirty_settings = memcmp(&S, &S_saved, sizeof S) != 0;
        if (splash && now >= SPLASH_MS) { splash = false; ui_splash_end(); }

        /* the receiver: blocks of I/Q through the DSP, paced by the audio device (about 150 ms queued),
         * or by the wall clock when there is no audio */
        for (int k = 0; k < 40; ++k) {
            if (audio ? SDL_GetQueuedAudioSize(audio) >= 16000u * 8u * 15u / 100u
                      : frames_done >= (uint64_t)(now - 1) * 160u) break;
            if (s_rsp && sim_rsp_waiting(s_rsp, SIM_RX_FRAMES)) break;   /* an RSP2: a block when it has sent one */
            static float l[SIM_RX_AUDIO_MAX], r[SIM_RX_AUDIO_MAX], lr[2 * SIM_RX_AUDIO_MAX];
            const size_t n = sim_rx_block(&S, t_start + (double)frames_done / 160000.0, l, r);
            frames_done += SIM_RX_FRAMES;
            /* the radio's clock runs with the samples (on the radio both come from the TCXO) */
            for (tick_acc += SIM_RX_FRAMES; tick_acc >= 160u; tick_acc -= 160u) utc_tick_1khz();
            size_t nd; const float *da = sim_rx_dec_audio(&nd);
            sim_dec_feed(da, nd, sim_rx_iq(), SIM_RX_FRAMES, utc_now_ms());
            sim_mon_scan_work(&S, SDL_GetTicks() - t0 + 1, t_start + (double)frames_done / 160000.0);   /* the scan's steps due */
            if (audio) {
                for (size_t i = 0; i < n; ++i) { lr[2 * i] = l[i]; lr[2 * i + 1] = r[i]; }
                SDL_QueueAudio(audio, lr, (Uint32)(n * 2 * sizeof lr[0]));
            }
        }

        /* the panorama, about 10 a second ("WTF delay" skips waterfall rows) */
        if (now - last_spec >= 100 && !sim_mon_scanning()) {    /* a scan sweeping: no spectrum */
            static float cols[SPEC_W];
            static int8_t pos[SPEC_W];
            last_spec = now;
            const bool have_pos = sim_rx_columns(&S, &SP, &ST, t_start + (double)frames_done / 160000.0, cols, pos);
            if (!sim_audio_scope(&S))                    /* DECODE > MONITOR; the bins' peaks where the I/Q band was the source */
                ui_mon_frame(cols, have_pos ? pos : NULL, SPEC_W, ST.centre_hz, ST.hz_per_col, sim_rx_lo(&S), now);
            if (wf_skip++ >= S.wtf_delay) { spec_push(&SP, cols); wf_skip = 0; ui_spectrum_updated(); }
            if (!zoom_wide(S.zoom)) ST.snr_db = sim_snr_db(&SP, cols);   /* wide: held, as on the radio */
            sim_spec_settings(&S, &SP);
        }
        if (now - last_status >= 250) {
            last_status = now;
            ST.utc_ms = utc_now_ms();
            sim_rx_status(&S, &ST);
            if (s_kiwi) {                                /* say what the Kiwi does when it changes (not the buffer level) */
                char st[96]; sim_kiwi_state(s_kiwi, st, sizeof st);
                char *c = strchr(st, ','); if (c) *c = 0;
                if (strcmp(st, kiwi_said)) {
                    snprintf(kiwi_said, sizeof kiwi_said, "%s", st);
                    printf("KiwiSDR: %s\n", st);
                    if (!sim_kiwi_ok(s_kiwi)) { char l[64]; snprintf(l, sizeof l, "KiwiSDR: %.50s", st); ui_decode_line(l); }
                }
            }
            if (s_rsp && !sim_rsp_ok(s_rsp)) {           /* say when the RSP2 stops (overloads: HW Status and at the end) */
                char st[96]; sim_rsp_state(s_rsp, st, sizeof st);
                if (strcmp(st, rsp_said)) {
                    snprintf(rsp_said, sizeof rsp_said, "%s", st);
                    printf("RSP2: %s\n", st);
                    char l[64]; snprintf(l, sizeof l, "RSP2: %.50s", st); ui_decode_line(l);
                }
            }
        }
        {   /* HARD > HW Status */
            const bool sh = ui_hw_shown();
            if (sh && (!hw_shown || now - hw_at >= 1000u)) { hw_at = now; hw_fill(); ui_hw_updated(); }
            hw_shown = sh;
        }
        ui_draw();

        if (fb_dirty) {
            fb_dirty = false;
            if (inverted) {
                static uint8_t inv[LCD_H][LCD_W][3];
                const uint8_t *s = &fb[0][0][0]; uint8_t *d = &inv[0][0][0];
                for (size_t i = 0; i < sizeof fb; ++i) d[i] = (uint8_t)~s[i];
                SDL_UpdateTexture(tex, NULL, inv, LCD_W * 3);
            } else SDL_UpdateTexture(tex, NULL, fb, LCD_W * 3);
        }
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        if (shot && (long)now >= after) { save_bmp(shot); quit = true; }
        sim_ui_unlock();
        SDL_Delay(10);
    }
    sim_dec_stop();
    sim_kiwi_close(s_kiwi);
    if (s_rsp) {
        uint32_t un, dr, ov; sim_rsp_counts(s_rsp, &un, &dr, &ov);
        char st[96]; sim_rsp_state(s_rsp, st, sizeof st);
        printf("RSP2: %s; %lu gaps, %lu frames dropped for lag, %lu overloads\n", st, (unsigned long)un, (unsigned long)dr, (unsigned long)ov);
        sim_rsp_close(s_rsp);
    }
    if (memcmp(&S, &S_saved, sizeof S)) save_settings("quit");
    if (audio) SDL_CloseAudioDevice(audio);
    SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); SDL_Quit();
    return 0;
}
