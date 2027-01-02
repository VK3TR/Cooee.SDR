/* test_ui.c — the UI on a fake panel: renders every view to PPM
 * (host/ui_*.ppm) and checks the touch/knob grammar edits settings as intended. */
#include "ili9488.h"
#include "gfx.h"
#include "spectrum.h"
#include "ui.h"
#include "stations.h"
#include "sigmon.h"
#include "settings.h"
#include "wspr_map.h"
#include "ais_chart.h"
#include "geo.h"
#include "theme.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t fb[LCD_H][LCD_W][3];
static int cx0, cx1, cy0, cy1, px, py, sub;
static long g_dial_px, g_needle_px;
static uint8_t cur[3];
void lcd_bus_reset_pin(bool h) { (void)h; }
void lcd_bus_delay_ms(uint32_t ms) { (void)ms; }
void lcd_bus_cmd(uint8_t c, const uint8_t *d, size_t n)
{
    (void)n;
    if (c == 0x2A) { cx0 = d[0] << 8 | d[1]; cx1 = d[2] << 8 | d[3]; }
    if (c == 0x2B) { cy0 = d[0] << 8 | d[1]; cy1 = d[2] << 8 | d[3]; }
    if (c == 0x2C) { px = cx0; py = cy0; sub = 0; }
}
void lcd_bus_pixels_begin(void) {}
void lcd_bus_pixels(const uint8_t *rgb, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        cur[sub++] = rgb[i];
        if (sub == 3) {
            sub = 0;
            if (py > cy1 || px >= LCD_W || py >= LCD_H) { printf("FAIL: pixel outside window\n"); exit(1); }
            if (px >= 264 && px < 428 && py >= 20 && py < 62) { g_dial_px++; g_needle_px++; }   /* to the S-meter dial's window (x 264..427, rows 20..61) */
            memcpy(fb[py][px], cur, 3);
            if (++px > cx1) { px = cx0; py++; }
        }
    }
}
void lcd_bus_pixels_end(void) {}

static void ppm(const char *name)
{
    char p[64]; snprintf(p, sizeof p, "ui_%s.ppm", name);
    FILE *f = fopen(p, "wb"); fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H); fwrite(fb, 1, sizeof fb, f); fclose(f);
}

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)
static settings_t S; static ui_status_t ST; static spec_t SP;

static ui_action_t tapxy(int x, int y)
{
    ui_touch(x, y, true); ST.now_ms += 50; ui_touch(x, y, true); ST.now_ms += 50;
    ui_action_t a = ui_touch(x, y, false); ui_draw(); return a;
}
static ui_action_t holdxy_ms(int x, int y, int ms)
{
    ui_action_t a = { UIA_NONE, 0 }, b;
    for (int i = 0; i < ms / 50; ++i) { b = ui_touch(x, y, true); if (b.kind) a = b; ST.now_ms += 50; }
    b = ui_touch(x, y, false); if (b.kind) a = b;
    ui_draw(); return a;
}
static ui_action_t holdxy(int x, int y)
{
    ui_action_t a = { UIA_NONE, 0 }, b;
    for (int i = 0; i < 20; ++i) { b = ui_touch(x, y, true); if (b.kind) a = b; ST.now_ms += 50; }
    b = ui_touch(x, y, false); if (b.kind) a = b;
    ui_draw(); return a;
}


/* the map pixel at (lat, lon) has palette colour c, or most of the 8 around it do
 * (borders cross the land); WMC_LAND: any country colour */
static bool at_(double lat, double lon, int c, int x0, int y0, int w, int h)
{
    int x, y;
    if (!wm_project(lat, lon, w, h, &x, &y)) return false;
    uint32_t v = wm_color(c);
    int hits = 0;
    for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
        const uint8_t *p = fb[y0 + y + dy][x0 + x + dx];
        hits += p[0] == ((v >> 16) & 255) && p[1] == ((v >> 8) & 255) && p[2] == (v & 255);
        for (int k = WMC_C1; c == WMC_LAND && k <= WMC_C7; ++k) {
            uint32_t u = wm_color(k);
            hits += p[0] == ((u >> 16) & 255) && p[1] == ((u >> 8) & 255) && p[2] == (u & 255);
        }
    }
    return hits >= 5;
}

/* malloc with a short heap on demand: blocks over g_malloc_max fail (0: no limit) */
static size_t g_malloc_max;
void *__real_malloc(size_t n);
void *__wrap_malloc(size_t n) { return g_malloc_max && n > g_malloc_max ? NULL : __real_malloc(n); }

/* Both font sets keep only each glyph's ink box (tools/fontpack.py): read through
 * gfx_glyph_alpha, every whole cell is what the generator drew (its checksum over whole cells) */
extern const gfx_font_t font_tiny_cooee, font_small_cooee, font_med_cooee, font_big_cooee, font_title_cooee, font_sub_cooee;
extern const uint32_t font_tiny_check, font_small_check, font_med_check, font_big_check, font_title_check, font_sub_check,
    font_tiny_cooee_check, font_small_cooee_check, font_med_cooee_check, font_big_cooee_check, font_title_cooee_check,
    font_sub_cooee_check;
static void test_fonts(void)
{
    static const struct { const char *nm; const gfx_font_t *f; const uint32_t *check; } F[] = {
        { "tiny", &font_tiny, &font_tiny_check }, { "small", &font_small, &font_small_check },
        { "med", &font_med, &font_med_check }, { "big", &font_big, &font_big_check },
        { "title", &font_title, &font_title_check }, { "sub", &font_sub, &font_sub_check },
        { "tiny Cooee", &font_tiny_cooee, &font_tiny_cooee_check }, { "small Cooee", &font_small_cooee, &font_small_cooee_check },
        { "med Cooee", &font_med_cooee, &font_med_cooee_check }, { "big Cooee", &font_big_cooee, &font_big_cooee_check },
        { "title Cooee", &font_title_cooee, &font_title_cooee_check }, { "sub Cooee", &font_sub_cooee, &font_sub_cooee_check } };
    for (unsigned k = 0; k < sizeof F / sizeof F[0]; ++k) {
        const gfx_font_t *f = F[k].f;
        uint32_t h = 0x811c9dc5;
        int inside = 1;
        for (int g = 0; f->chars[g]; ++g) {
            const gfx_glyph_t *gl = &f->glyphs[g];
            inside &= gl->x + gl->w <= f->w && gl->y + gl->h <= f->h;
            for (int y = 0; y < f->h; ++y)
                for (int x = 0; x < f->w; ++x) h = (h ^ (uint32_t)gfx_glyph_alpha(f, gl, x, y)) * 0x01000193u;
        }
        CHECK(inside, "font %s: every ink box inside its cell", F[k].nm);
        CHECK(h == *F[k].check, "font %s: the glyphs read back as drawn (0x%08x, want 0x%08x)", F[k].nm, h, *F[k].check);
    }
}

int main(void)
{
    test_fonts();
    settings_defaults(&S);
    S.freq_hz = 7107300; S.mode = DM_LSB; S.decoder = DEC_FT8; S.nr_on = 1; S.agc_mode = AGC_MEDIUM;
    ST.smeter_dbm = -90; ST.snr_db = 12; ST.utc_ms = (4 * 3600 + 15 * 60 + 9) * 1000LL; ST.sync_state = 2;
    ST.batt_pct = 70; ST.agc_gain_db = 20; ST.centre_hz = 7095300; ST.hz_per_col = 160000.0f / SPEC_W / 2;
    ST.now_ms = 1000;
    spec_init(&SP);
    {   /* waterfall gamma: 1.0 linear; 0.5 brightens a weak level, 2.0 darkens it; ends fixed */
        CHECK(SP.wf_lut[0] == 0 && SP.wf_lut[64] == 64 && SP.wf_lut[255] == 255, "gamma 1.0 is linear");
        spec_set_wf_gamma(&SP, 0.5f);
        CHECK(SP.wf_lut[0] == 0 && SP.wf_lut[64] == 128 && SP.wf_lut[255] == 255, "gamma 0.5: 64 -> %d (128)", SP.wf_lut[64]);
        spec_set_wf_gamma(&SP, 2.0f);
        CHECK(SP.wf_lut[64] == 16 && SP.wf_lut[255] == 255, "gamma 2.0: 64 -> %d (16)", SP.wf_lut[64]);
        float flat[SPEC_W]; for (int i = 0; i < SPEC_W; ++i) flat[i] = SP.ref_db - SP.range_db * 0.75f;   /* level 0.25 */
        for (int k = 0; k < 40; ++k) spec_push(&SP, flat);
        CHECK(abs(SP.wf[SP.wf_head][100] - 16) <= 1, "gamma 2.0 applied to a waterfall row: %d (16)", SP.wf[SP.wf_head][100]);
        spec_set_wf_gamma(&SP, 1.0f);
    }
    {   /* automatic scale: noise floor 6 dB above the bottom, range from the signals, 35..100 dB */
        static spec_t A;
        float c[SPEC_W];
        spec_init(&A); A.auto_on = true; A.avg_k = 1.0f;
        for (int i = 0; i < SPEC_W; ++i) c[i] = -110.0f;
        spec_push(&A, c);
        CHECK(fabsf(A.range_db - 35) < 0.1f && fabsf(A.ref_db - A.range_db - (-115.5f)) < 0.1f, "auto, noise only: range %.1f, bottom %.1f", A.range_db, A.ref_db - A.range_db);
        for (int i = 100; i < 110; ++i) c[i] = -60.0f;
        for (int k = 0; k < 60; ++k) spec_push(&A, c);
        CHECK(fabsf(A.range_db - 60) < 1.0f, "auto, a signal 50 dB up: range %.1f (60)", A.range_db);
        for (int i = 100; i < 110; ++i) c[i] = -10.0f;
        for (int k = 0; k < 60; ++k) spec_push(&A, c);
        CHECK(fabsf(A.range_db - 100) < 0.1f, "auto, a very strong signal: range %.1f (100)", A.range_db);
        for (int i = 0; i < SPEC_W; ++i) c[i] = -80.0f;
        spec_push(&A, c);
        CHECK(fabsf(A.ref_db - A.range_db - (-85.5f)) < 0.1f, "auto, the floor jumps: bottom %.1f at once", A.ref_db - A.range_db);
        for (int i = 0; i < SPEC_W; ++i) c[i] = i < 200 ? -140.0f : -100.0f;    /* half without data */
        spec_push(&A, c);
        CHECK(fabsf(A.au_floor - (-99.5f)) < 0.1f, "auto, columns without data do not count: floor %.1f", A.au_floor);
        /* a floor move under AU_JUMP: followed slowly, but at once after spec_auto_settle (a band change) */
        for (int i = 0; i < SPEC_W; ++i) c[i] = -100.0f;
        for (int k = 0; k < 30; ++k) spec_push(&A, c);
        for (int i = 0; i < SPEC_W; ++i) c[i] = -92.0f;
        spec_push(&A, c);
        CHECK(A.au_floor < -97.0f, "auto, an 8 dB floor move: followed slowly (%.1f)", A.au_floor);
        for (int k = 0; k < 30; ++k) spec_push(&A, c);
        for (int i = 0; i < SPEC_W; ++i) c[i] = -100.0f;
        spec_auto_settle(&A); spec_push(&A, c);
        CHECK(fabsf(A.au_floor - (-99.5f)) < 0.1f, "auto, after a band change: the floor at once (%.1f)", A.au_floor);
        /* the knob (issue #29): steps of 60 kHz, one a row, over a span of 192 kHz: the floor is followed
         * slowly while it turns; once the dial rests off the old span, at once; a rest within it, never */
        {
            uint32_t hz = 7000000u;
            spec_auto_tuned(&A, hz, 192000u);
            for (int k = 0; k < 30; ++k) spec_push(&A, c);
            for (int i = 0; i < SPEC_W; ++i) c[i] = -92.0f;
            for (int k = 0; k < 8; ++k) { hz += 60000u; spec_auto_tuned(&A, hz, 192000u); spec_push(&A, c); }
            CHECK(A.au_floor < -94.0f, "auto, the knob turning: the floor followed slowly (%.1f)", A.au_floor);
            for (int i = 0; i < SPEC_W; ++i) c[i] = -100.0f;
            for (int k = 0; k < 4; ++k) spec_push(&A, c);
            CHECK(fabsf(A.au_floor - (-99.5f)) < 0.1f, "auto, the dial rests 480 kHz away: the floor at once (%.1f)", A.au_floor);
            for (int k = 0; k < 30; ++k) spec_push(&A, c);
            for (int i = 0; i < SPEC_W; ++i) c[i] = -92.0f;
            hz += 150000u; spec_auto_tuned(&A, hz, 192000u);
            for (int k = 0; k < 6; ++k) spec_push(&A, c);
            CHECK(A.au_floor < -94.0f, "auto, the dial rests 150 kHz away (in the span): followed slowly (%.1f)", A.au_floor);
            for (int i = 0; i < SPEC_W; ++i) c[i] = -100.0f;
            for (int k = 0; k < 40; ++k) spec_push(&A, c);
            hz = 14074000u; spec_auto_tuned(&A, hz, 192000u);    /* a keypad jump: settles after AU_STILL rows */
            for (int i = 0; i < SPEC_W; ++i) c[i] = -92.0f;
            for (int k = 0; k < 4; ++k) spec_push(&A, c);
            CHECK(fabsf(A.au_floor - (-91.5f)) < 0.1f, "auto, a keypad jump: the floor at once (%.1f)", A.au_floor);
        }
        /* an AM carrier two columns wide, 70 dB up (issue #29): under the top, with room; the colours
         * still span from the 4th strongest column, so the noise keeps its shade */
        spec_init(&A); A.auto_on = true; A.avg_k = 1.0f;
        for (int i = 0; i < SPEC_W; ++i) c[i] = -110.0f;
        c[150] = c[151] = -40.0f;
        for (int k = 0; k < 10; ++k) spec_push(&A, c);
        CHECK(A.ref_db >= -40.0f + 3.0f, "auto, a narrow carrier 70 dB up: the top %.1f dB over it (3 or more)", A.ref_db + 40.0f);
        CHECK(A.au_head < 5.0f, "auto, a narrow carrier: the colours' span stays (%.1f)", A.au_head);
        /* Sharp (issue #29): each waterfall column as it is (no 1-2-1), darker noise; a flat trace 1 px, not 2 */
        {
            static spec_t B;
            for (int sh = 0; sh < 2; ++sh) {
                spec_init(&B); B.auto_on = true; B.avg_k = 1.0f; B.sharp = sh;
                for (int i = 0; i < SPEC_W; ++i) c[i] = -110.0f;
                c[200] = -60.0f;
                for (int k = 0; k < 10; ++k) spec_push(&B, c);
                const uint8_t *wr = B.wf[B.wf_head];
                if (sh) CHECK(wr[199] == wr[50] && wr[201] == wr[50] && wr[200] == 255, "sharp: a one-column signal stays one column (%d %d %d, noise %d)", wr[199], wr[200], wr[201], wr[50]);
                else    CHECK(wr[199] > wr[50] + 20, "soft: a one-column signal spreads 1-2-1 (%d, noise %d)", wr[199], wr[50]);
                static uint8_t noise[2]; noise[sh] = wr[50];
                if (sh) CHECK(noise[1] < noise[0], "sharp: the noise darker (%d, soft %d)", noise[1], noise[0]);
                /* two flat traces at different heights: the rows of column 300 that differ are both traces */
                static uint8_t keep[100][3];
                B.auto_on = false; B.ref_db = -20.0f; B.range_db = 100.0f; B.marker_x = -1; B.band_x0 = B.band_x1 = -1;
                for (int i = 0; i < SPEC_W; ++i) B.avg_db[i] = -70.0f;
                spec_draw(&B, 0, 20, 100, 0);
                for (int r = 0; r < 100; ++r) memcpy(keep[r], fb[20 + r][300], 3);
                for (int i = 0; i < SPEC_W; ++i) B.avg_db[i] = -40.0f;
                spec_draw(&B, 0, 20, 100, 0);
                int n = 0;
                for (int r = 0; r < 100; ++r) n += memcmp(keep[r], fb[20 + r][300], 3) != 0;
                CHECK(n == (sh ? 2 : 4), "%s: a flat trace %d px thick (%d)", sh ? "sharp" : "soft", n / 2, sh ? 1 : 2);
                /* to look at: a noisy band with AM carriers and weaker signals, auto level (ui_spectrum_soft/sharp.ppm) */
                spec_init(&B); B.auto_on = true; B.sharp = sh; B.marker_x = -1; B.band_x0 = B.band_x1 = -1;
                srand(29);
                for (int r = 0; r < WF_ROWS + 20; ++r) {
                    for (int i = 0; i < SPEC_W; ++i) {
                        float v = -118.0f + 6.0f * (float)rand() / (float)RAND_MAX;
                        if (i % 45 == 10) v = -45.0f + 3.0f * (float)rand() / (float)RAND_MAX;          /* carriers */
                        if (i % 45 == 9 || i % 45 == 11) v = -70.0f + 6.0f * (float)rand() / (float)RAND_MAX;
                        if (i > 300 && i < 330 && (r / 9) % 2) v = -100.0f + 8.0f * (float)rand() / (float)RAND_MAX;   /* SSB */
                        if (i == 250 + (r / 4) % 3) v = -95.0f;                                          /* weak CW */
                        c[i] = v;
                    }
                    spec_push(&B, c);
                }
                memset(fb, 0, sizeof fb);
                spec_draw(&B, 0, 0, 120, 200);
                ppm(sh ? "spectrum_sharp" : "spectrum_soft");
            }
        }
        {   /* the passband (issue #46): lifted from the band colour towards the marker, its edges more; in
             * each theme's colours (Red night's red) */
            #define SETTH(k) spec_set_theme(THEMES[k].sp_bg, THEMES[k].sp_grid, THEMES[k].sp_band, THEMES[k].sp_trace, THEMES[k].sp_marker, \
                                            THEMES[k].sp_lab, THEMES[k].sp_lab_dim, THEMES[k].wf_pal)
            #define PXRGB(y, x) ((uint32_t)fb[y][x][0] << 16 | fb[y][x][1] << 8 | fb[y][x][2])
            #define LUMA32(c) ((77 * (int)((c) >> 16 & 255) + 150 * (int)((c) >> 8 & 255) + 29 * (int)((c) & 255)) >> 8)
            static spec_t P;
            spec_init(&P); P.marker_x = -1;
            for (int k = 0; k < UI_NTHEMES; k += 4) {
                SETTH(k);
                P.auto_on = false; P.ref_db = -20.0f; P.range_db = 100.0f; P.band_x0 = 100; P.band_x1 = 130;
                for (int i = 0; i < SPEC_W; ++i) P.avg_db[i] = -200.0f;
                spec_draw(&P, 0, 0, 60, 0);
                const uint32_t edge = PXRGB(10, 100), edge1 = PXRGB(10, 130), in = PXRGB(10, 115), out = PXRGB(10, 90);
                CHECK(edge == edge1 && edge != in && in != out && in != THEMES[k].sp_band && out == THEMES[k].sp_bg,
                      "%s passband: edges %06x, inside %06x (band %06x), outside %06x", THEMEN[k], (unsigned)edge, (unsigned)in, (unsigned)THEMES[k].sp_band, (unsigned)out);
                if (k == 4) CHECK((edge >> 16) > (edge >> 8 & 255) + 40 && (edge >> 16) > (edge & 255) + 40, "Red night: the edges red (%06x)", (unsigned)edge);
                else CHECK(LUMA32(in) > LUMA32(THEMES[k].sp_band) + 15, "Dark teal: the passband brighter than before (%06x, was %06x)", (unsigned)in, (unsigned)THEMES[k].sp_band);
            }
            SETTH(0);
        }
        /* colours: noise dark, a weak signal stands out, a strong one is at the top; gain and gamma unused */
        spec_init(&A); A.auto_on = true; A.avg_k = 1.0f; A.wf_gain_db = 20.0f; spec_set_wf_gamma(&A, 0.5f);
        for (int i = 0; i < SPEC_W; ++i) c[i] = -110.0f;
        for (int i = 100; i < 110; ++i) c[i] = -100.0f;
        for (int i = 200; i < 210; ++i) c[i] = -50.0f;
        spec_push(&A, c);
        const uint8_t *w = A.wf[A.wf_head];
        CHECK(w[50] < 40 && w[105] > 90 && w[105] < 200 && w[205] == 255, "auto colours: noise %d, weak %d, strong %d", w[50], w[105], w[205]);
    }
    float col[SPEC_W];
    for (int r = 0; r < 140; ++r) {
        for (int i = 0; i < SPEC_W; ++i) col[i] = -100 + 8 * sinf(i * 0.3f + r) + ((i % 97) == 0 ? 50 : 0) + (abs(i - 300) < 3 ? 40 : 0);
        spec_push(&SP, col);
    }
    SP.marker_x = 312; SP.band_x0 = 300; SP.band_x1 = 330;
    ui_init(&S, &ST, &SP);
    ui_decode_line("041500 -12 +0.1 1234 ~ CQ VK3TR QF22");
    ui_decode_line("041500  -3 -0.2  987 ~ JA1XYZ K1ABC FN42");
    ui_spectrum_updated(); ui_draw();
    ppm("main");

    /* the decoder text: a tap enlarges it (waterfall on the top 20 %, 12 lines), another tap
     * anywhere on it puts the normal layout back; held, it clears */
    {
        tapxy(200, 300);
        CHECK(ui_decoder_enlarged(), "a tap on the decoder text enlarges it");
        for (int i = 0; i < 9; ++i) { char l[48]; snprintf(l, sizeof l, "0415%02d  -%d +0.1 %4d ~ CQ DX%d", 15 + i, i, 1000 + 100 * i, i); ui_decode_line(l); }
        ui_spectrum_updated(); ui_draw(); ppm("dec_big");
        CHECK(fb[64 + 16 + 20][200][0] + fb[64 + 16 + 20][200][1] + fb[64 + 16 + 20][200][2] > 0, "waterfall at the top");
        tapxy(200, 140);                                  /* the text starts at y 128 now */
        CHECK(!ui_decoder_enlarged(), "a tap on the enlarged text puts the normal layout back");
        tapxy(200, 100);                                  /* the spectrum: tunes, does not enlarge */
        CHECK(!ui_decoder_enlarged(), "a tap on the spectrum does not enlarge the text");
        holdxy(200, 300);
        CHECK(!ui_decode_at(0), "the decoder text held: cleared");
        S.decoder = DEC_OFF; tapxy(200, 300);
        CHECK(!ui_decoder_enlarged(), "no decoder: nothing to enlarge");
        /* AUDIO / RF at the right of the info strip (no MAP / AZIMUTH without a map decoder) */
        ui_full_redraw(); ui_draw();
        tapxy(410, 72);
        CHECK(S.scope_flip == 1, "AUDIO / RF: a tap switches the scope");
        ui_draw(); tapxy(410, 72);
        CHECK(S.scope_flip == 0, "AUDIO / RF: a second tap switches back");
        {   /* RDS / SCOPE (WFM): a switch left of AUDIO opens the RDS view: the data at the right, a
             * constellation at the left; SCOPE, or a long press on the view, goes back (PR #33's idea) */
            static rds_t R; rds_init(&R);
            R.synced = 1; R.pi = 0x9201; memcpy(R.ps, "TRIPLE M", 8); R.pty = 10; R.tp = 1; R.ms = 1; R.groups = 18240; R.blocks_fixed = 12;
            snprintf(R.rt, sizeof R.rt, "%s", "Now playing: The Church - Under the Milky Way on Triple M Melb");
            R.ct_valid = 1; R.ct_mjd = 61405; R.ct_h = 17; R.ct_m = 30; R.ct_off = 22;     /* 2026-12-31 17:30 UTC, +11:00 */
            R.af[0] = 98; R.af[1] = 136; R.af[2] = 172; R.af_n = 3;                          /* 97.3 101.1 104.7 */
            R.grp_seen = 1u << 0 | 1u << 4 | 1u << 8 | 1u << 20 | 1u << 28;               /* 0A 2A 4A 10A 14A */
            R.quality = 0.91f; R.cfreq = 0.011f; R.bad_hist = 0x1;
            for (int k = 0; k < RDS_CST; ++k) { R.cst_i[k] = (int8_t)(k & 1 ? 48 + k % 5 : -48 - k % 4); R.cst_q[k] = (int8_t)(k % 7 - 3); }
            const uint32_t f0 = S.freq_hz; const uint8_t m0 = S.mode, d0 = S.decoder;
            S.freq_hz = 98100000u; S.mode = DM_WFM; S.decoder = DEC_OFF; ST.stereo = true; strcpy(ST.rds_ps, "TRIPLE M");
            ui_rds_attach(&R);
            ui_full_redraw(); ui_draw();
            const int cx = 48 + 6 + 70 + 35, cy = 64 + 16 + 4 + 70;                         /* a point at I = +48 */
            #define RVPX(x, y) ((uint32_t)fb[y][x][0] << 16 | fb[y][x][1] << 8 | fb[y][x][2])
            #define ACCPX(x, y) (RVPX(x, y) == (uint32_t)THEMES[S.theme].acc)
            CHECK(!ACCPX(cx, cy), "WFM: the panorama, no constellation yet");
            tapxy(360, 72); ST.now_ms += 300; ui_draw();
            CHECK(ACCPX(cx, cy) || ACCPX(cx + 1, cy), "RDS: a tap opens the view, its constellation drawn (a point at I +48)");
            int amb = 0;                                                                   /* PS in amber on the second text line */
            for (int x = 206; x < 300; ++x) for (int y = 99; y < 112; ++y) amb += RVPX(x, y) == (uint32_t)THEMES[S.theme].amber;
            CHECK(amb > 20, "RDS view: PS in amber (%d px)", amb);
            ppm("rds_view");
            tapxy(410, 72); ui_draw();
            CHECK(!ACCPX(cx, cy) && !ACCPX(cx + 1, cy), "SCOPE: back to the panorama");
            tapxy(360, 72); ST.now_ms += 300; ui_draw();
            holdxy(250, 200);
            CHECK(!ACCPX(cx, cy) && !ACCPX(cx + 1, cy), "a long press on the RDS view: back to the panorama");
            R.synced = 0; R.pi = 0; R.groups = 0; memset(R.ps, ' ', 8); R.rt[0] = 0; R.ct_valid = 0; R.af_n = 0; R.grp_seen = 0;
            tapxy(360, 72); ST.now_ms += 300; ui_draw();
            ppm("rds_view_searching");
            CHECK(!ACCPX(cx, cy) && !ACCPX(cx + 1, cy), "no RDS: the constellation's points dim, not in the accent");
            {   /* issue #41: PI 0000 shows as a code, not "searching"; an incomplete RT shows dim, a complete one in FG */
                #define RVINK(x0, x1, y0, y1) ({ int n_ = 0; for (int y_ = (y0); y_ < (y1); ++y_) for (int x_ = (x0); x_ < (x1); ++x_) n_ += RVPX(x_, y_) != (uint32_t)THEMES[S.theme].bg; n_; })
                const int pi_ink_search = RVINK(207 + 28, 207 + 56, 84, 98);        /* PI cells 4..7: "----" */
                R.pi_ok = 1; R.pi = 0x0000; ST.now_ms += 100; ui_draw();
                const int pi_ink_0000 = RVINK(207 + 28, 207 + 56, 84, 98);          /* "0000" */
                CHECK(pi_ink_0000 > 2 * pi_ink_search, "RDS view: PI 0000 received shows as 0000, not searching (%d vs %d px)", pi_ink_0000, pi_ink_search);
                memcpy(R.rt_buf, "Now playing: The Church      ", 29); R.rt_cps = 4; R.rt_mask = 0x7; R.rt_done = 0;
                ST.now_ms += 100; ui_draw();
                int fg = 0, dim = 0;
                for (int y = 144; y < 158; ++y) for (int x = 207 + 28; x < 207 + 28 + 84; ++x) {
                    fg += RVPX(x, y) == (uint32_t)THEMES[S.theme].fg; dim += RVPX(x, y) == (uint32_t)THEMES[S.theme].dim; }
                CHECK(dim > 20 && fg == 0, "RDS view: an incomplete RT in dim (%d dim, %d fg px)", dim, fg);
                ppm("rds_view_partial");
                R.rt_done = 1; snprintf(R.rt, sizeof R.rt, "%s", "Now playing:"); ST.now_ms += 100; ui_draw();
                fg = 0;
                for (int y = 144; y < 158; ++y) for (int x = 207 + 28; x < 207 + 28 + 84; ++x) fg += RVPX(x, y) == (uint32_t)THEMES[S.theme].fg;
                CHECK(fg > 20, "RDS view: the same words complete turn FG (%d px)", fg);
                R.pi_ok = 0; R.rt_mask = 0; R.rt_done = 0; R.rt_cps = 0; R.rt[0] = 0; memset(R.rt_buf, ' ', 64);
                #undef RVINK
            }
            tapxy(410, 72); ui_draw();
            S.mode = DM_USB; ui_full_redraw(); ui_draw();
            const uint8_t sf = S.scope_flip;
            tapxy(360, 72); ST.now_ms += 300; ui_draw();
            CHECK(!ACCPX(cx, cy) && S.scope_flip == sf, "USB: no RDS switch, a tap there changes nothing");
            S.freq_hz = f0; S.mode = m0; S.decoder = d0; ST.stereo = false; ST.rds_ps[0] = 0;
            ui_full_redraw(); ui_draw();
        }
        {   /* AIS chart (CHART / SCOPE): the senders table (log range scale, static data merged, the
             * oldest gives way), then the view: a switch in the info strip, marks on a round chart
             * around the home locator, a tap selects and the panel shows the data, SCOPE or a long
             * press goes back, dim when old, gone when older */
            CHECK(fabsf(ac_range(10.0f) - 0.5196f) < 0.001f && ac_range(100.0f) == 1.0f && ac_range(500.0f) == 1.0f && ac_range(0.0f) == 0.0f,
                  "AIS chart: log scale, 10 km at 0.52 of the radius (%.4f), 100 km and beyond on the rim", (double)ac_range(10.0f));
            CHECK(fabsf(ac_range(1.0f) - 0.1502f) < 0.001f, "AIS chart: 1 km at 0.15 of the radius (%.4f)", (double)ac_range(1.0f));
            ac_close();
            static ais_msg_t m;
            memset(&m, 0, sizeof m);
            m.type = 1; m.mmsi = 503000241; m.channel = 'B';
            CHECK(ac_update(&m, ST.now_ms) == NULL, "AIS chart: nothing stored while the table is closed");
            {   /* the land bitmap belongs to the table: made once, kept, gone with ac_close (before the next
                 * decoder takes its memory), none while closed, made fresh after a new open */
                bool f1 = false, f2 = true, f3 = true, f4 = false;
                CHECK(ac_open(), "AIS chart: open");
                uint8_t *a1 = ac_land_bits(8448, &f1), *a2 = ac_land_bits(8448, &f2);
                ac_close();
                uint8_t *a3 = ac_land_bits(8448, &f3);
                ac_open();
                uint8_t *a4 = ac_land_bits(8448, &f4);
                CHECK(a1 && f1 && a2 == a1 && !f2 && !a3 && !f3 && a4 && f4, "AIS chart: the land bitmap is freed with the table (%d %d %d %d)", f1, f2, a3 != NULL, f4);
                ac_close();
            }
            CHECK(ac_open() && ac_count() == 0, "AIS chart: the table opens empty");
            double hl, ho; geo_locator_to_latlon("QF22lb", &hl, &ho);
            m.have_pos = 1; m.lat = hl - 0.2; m.lon = ho + 0.1; m.sog_kn = 12.0f; m.cog = 90.0f; m.heading = 92; m.nav_status = 0; m.snr_db = 20.0f;
            ac_update(&m, ST.now_ms);
            static ais_msg_t st5;                                         /* the static report: no position */
            memset(&st5, 0, sizeof st5);
            st5.type = 5; st5.mmsi = 503000241; st5.channel = 'A'; st5.heading = -1; st5.sog_kn = st5.cog = -1.0f; st5.nav_status = -1;
            strcpy(st5.name, "SPIRIT OF THE BAY"); strcpy(st5.callsign, "VJT1234"); strcpy(st5.destination, "MELBOURNE");
            st5.ship_type = 70; st5.to_bow = 150; st5.to_stern = 50; st5.to_port = 16; st5.to_starboard = 16; st5.draught_m = 8.5f;
            const ac_ship_t *e = ac_update(&st5, ST.now_ms);
            CHECK(e && ac_count() == 1 && !strcmp(e->name, "SPIRIT OF THE BAY") && e->len_m == 200 && e->beam_m == 32 && e->kind == AC_CLASS_A &&
                  e->have_pos && fabsf(e->lat - (float)m.lat) < 1e-4f && e->sog_kn == 12.0f && e->msgs == 2 && !strcmp(ac_type_name(e->ship_type), "Cargo"),
                  "AIS chart: the static report merges into the sender, its position kept");
            static ais_msg_t b4;                                          /* a base station, 5 km north */
            memset(&b4, 0, sizeof b4);
            b4.type = 4; b4.mmsi = 5030280; b4.channel = 'A'; b4.have_pos = 1; b4.lat = hl + 0.045; b4.lon = ho; b4.heading = -1; b4.sog_kn = b4.cog = -1.0f; b4.nav_status = -1;
            ac_update(&b4, ST.now_ms);
            CHECK(ac_find(5030280) && ac_find(5030280)->kind == AC_BASE, "AIS chart: a type 4 is a base station");
            const uint32_t af0 = S.freq_hz; const uint8_t am0 = S.mode, ad0 = S.decoder;
            char aq0[sizeof S.qth]; memcpy(aq0, S.qth, sizeof aq0);
            S.decoder = DEC_AIS; S.mode = DM_NFM; S.freq_hz = 162000000u; strcpy(S.qth, "QF22lb");
            ui_full_redraw(); ui_draw();
            int rx[8], rw[8], nr = 0;                                     /* the info strip's switches: CHART is the leftmost */
            const uint32_t abg = THEMES[S.theme].acc_bg;
            for (int x = 48; x < 428 && nr < 8; ++x)
                if (RVPX(x, 66) == abg && RVPX(x - 1, 66) != abg) { rx[nr] = x; rw[nr] = 0; while (RVPX(x, 66) == abg) { ++x; ++rw[nr]; } ++nr; }
            CHECK(nr >= 2, "AIS: a CHART switch left of AUDIO / RF (%d switches)", nr);
            ppm("ais_switch");
            #define AISCX 52
            #define AISCY 49                                                /* ui.c AC_X, AC_Y: the chart 256 across */
            const uint32_t *mc = THEMES[S.theme].map;
            CHECK(RVPX(AISCX + 128, AISCY + 128) != mc[WMC_HOME], "AIS: the panorama first, no chart");
            if (nr >= 2) tapxy(rx[0] + rw[0] / 2, 70);
            ST.now_ms += 1100; ui_draw();
            CHECK(RVPX(AISCX + 128, AISCY + 128) == mc[WMC_HOME], "CHART: a tap shows the chart, home at its centre");
            {   /* land from a coastline file (ui/coast.c): a square 0.2 degree at 38S 145E made by tools/coast.py,
                 * ~7.8 km south-south-east of QF22lb; none without a file, and "no land" in the corner */
                static const uint8_t sq[] = {
                #include "coast_py_fixture.inc"
                };
                const double e = (145.0 - ho) * cos(hl * M_PI / 180.0) * 111.195, n = (-38.0 - hl) * 111.195, dd = sqrt(e * e + n * n);
                const double rp = 127.0 * log10(1.0 + dd) / log10(101.0) / dd;
                const int lx = AISCX + (int)floor(128.5 + e * rp), ly = AISCY + (int)floor(128.5 - n * rp);
                int dim = 0;
                for (int x = AISCX; x < AISCX + 50; ++x) for (int y = AISCY + 242; y < AISCY + 256; ++y) dim += RVPX(x, y) == (uint32_t)THEMES[S.theme].dim;
                CHECK(RVPX(lx, ly) == mc[WMC_SEA] && dim > 10, "CHART: no coastline file, no land and a note (%d px)", dim);
                ui_coast_attach(sq); ST.now_ms += 11000; ui_draw();
                CHECK(RVPX(lx, ly) == mc[WMC_LAND], "CHART: with a coastline file, land where it says (%d, %d)", lx, ly);
                CHECK(RVPX(AISCX + 128, AISCY + 20) == mc[WMC_SEA], "CHART: sea elsewhere (north)");
                ppm("ais_chart_land");
                static uint8_t bad[sizeof sq]; memcpy(bad, sq, sizeof sq); bad[sizeof sq - 1] ^= 1;
                ui_coast_attach(bad); ST.now_ms += 11000; ui_draw();
                CHECK(RVPX(lx, ly) == mc[WMC_SEA], "CHART: a coastline file that fails its CRC draws no land");
                ui_coast_attach(NULL); ST.now_ms += 11000; ui_draw();
            }
            geo_look_t g = geo_look(hl, ho, 0, m.lat, m.lon, 0);
            const float R = 127.0f, rr = R * ac_range((float)g.dist_km), ang = (float)(g.bearing_deg * M_PI / 180.0);
            const int sx = AISCX + (int)floorf(128.5f + rr * sinf(ang)), sy = AISCY + (int)floorf(128.5f - rr * cosf(ang));
            CHECK(RVPX(sx, sy) == mc[WMC_SPOT], "CHART: the class A vessel %.1f km at %.0f deg marked in the spot colour at (%d, %d)",
                  g.dist_km, g.bearing_deg, sx, sy);
            const float rb = R * ac_range(5.0f);
            CHECK(RVPX(AISCX + 128, AISCY + (int)floorf(128.5f - rb)) == mc[WMC_MARK], "CHART: the base station 5 km north, a grey square");
            int accp = 0;
            for (int x = 316; x < 426; ++x) for (int y = 34; y < 320; ++y) accp += RVPX(x, y) == (uint32_t)THEMES[S.theme].acc;
            CHECK(accp == 0, "CHART: nothing selected, no distance in the panel");
            tapxy(sx + 3, sy - 2); ST.now_ms += 100; ui_draw();
            CHECK(RVPX(sx, sy) == mc[WMC_SEL], "CHART: a tap near the mark selects it (selection colour)");
            accp = 0;
            for (int x = 316; x < 426; ++x) for (int y = 34; y < 320; ++y) accp += RVPX(x, y) == (uint32_t)THEMES[S.theme].acc;
            CHECK(accp > 30, "CHART: the panel shows the selected vessel's distance (%d px)", accp);
            ppm("ais_chart");
            tapxy(AISCX + 20, AISCY + 128); ST.now_ms += 100; ui_draw();      /* no mark there */
            CHECK(RVPX(sx, sy) == mc[WMC_SPOT], "CHART: a tap away from the marks clears the selection");
            ST.now_ms += AC_STALE_MS; ui_draw();
            CHECK(RVPX(sx, sy) == mc[WMC_RING], "CHART: unheard for 10 min, the mark dims");
            ST.now_ms += AC_HIDE_MS - AC_STALE_MS; ui_draw();
            CHECK(RVPX(sx, sy) == mc[WMC_SEA], "CHART: unheard for 30 min, the mark goes");
            m.heading = 180; ac_update(&m, ST.now_ms); ST.now_ms += 1100; ui_draw();
            CHECK(RVPX(sx, sy) == mc[WMC_SPOT], "CHART: heard again, marked again");
            tapxy(420, 14);                                               /* SCOPE in the title line */
            CHECK(RVPX(AISCX + 128, AISCY + 128) != mc[WMC_HOME], "CHART: SCOPE goes back to the panorama");
            tapxy(rx[0] + rw[0] / 2, 70); ST.now_ms += 1100; ui_draw();
            CHECK(RVPX(AISCX + 128, AISCY + 128) == mc[WMC_HOME], "CHART: shown again");
            {   /* two marks ~200 m apart: a tap selects the nearer, a tap again the other, again the first */
                static ais_msg_t m2;
                m2 = m; m2.mmsi = 503999999; m2.lat = m.lat + 0.002; ac_update(&m2, ST.now_ms); ST.now_ms += 1100; ui_draw();
                tapxy(sx, sy);
                const uint32_t s1 = ui_ais_selected();
                tapxy(sx, sy);
                const uint32_t s2 = ui_ais_selected();
                tapxy(sx, sy);
                CHECK(s1 && s2 && s1 != s2 && (s1 == m.mmsi || s1 == m2.mmsi) && (s2 == m.mmsi || s2 == m2.mmsi) && ui_ais_selected() == s1,
                      "CHART: taps again on close marks step through them (%u, %u, %u)", s1, s2, ui_ais_selected());
                tapxy(AISCX + 20, AISCY + 128);                           /* clear */
            }
            /* a long press: the linear scale (the chart stays), the vessel at km / 100 of the radius */
            holdxy(AISCX + 60, AISCY + 200);
            {
                const geo_look_t gl = geo_look(hl, ho, 0, m.lat, m.lon, 0);
                const float rl = 127.0f * (float)gl.dist_km / 100.0f, al = (float)(gl.bearing_deg * M_PI / 180.0);
                const int lx = AISCX + (int)floorf(128.5f + rl * sinf(al)), ly = AISCY + (int)floorf(128.5f - rl * cosf(al));
                CHECK(!ac_log() && RVPX(AISCX + 128, AISCY + 128) == mc[WMC_HOME] && RVPX(lx, ly) == mc[WMC_SPOT] && RVPX(sx, sy) != mc[WMC_SPOT],
                      "CHART: a long press switches to the linear scale, the vessel at %.1f km %.0f px out", gl.dist_km, rl);
                ppm("ais_chart_lin");
            }
            holdxy(AISCX + 60, AISCY + 200);
            CHECK(ac_log() && RVPX(sx, sy) == mc[WMC_SPOT], "CHART: a long press again: the log scale");
            tapxy(420, 14);                                               /* SCOPE in the title line */
            CHECK(RVPX(AISCX + 128, AISCY + 128) != mc[WMC_HOME], "CHART: SCOPE goes back");
            S.qth[0] = 0;
            tapxy(rx[0] + rw[0] / 2, 70); ST.now_ms += 1100; ui_draw();
            int amb = 0;
            for (int x = AISCX + 40; x < AISCX + 216; ++x) for (int y = AISCY + 100; y < AISCY + 156; ++y) amb += RVPX(x, y) == (uint32_t)THEMES[S.theme].amber;
            CHECK(amb > 20 && RVPX(sx, sy) == mc[WMC_SEA], "CHART: no locator, no marks and a note to set one (%d px)", amb);
            ppm("ais_chart_noqth");
            tapxy(420, 14);
            for (uint32_t k = 0; k < AC_MAX; ++k) { m.mmsi = 200000000u + k; ac_update(&m, ST.now_ms + 1000u + k); }
            CHECK(ac_count() == AC_MAX && !ac_find(503000241) && ac_find(5030280) == NULL && ac_find(200000000u + AC_MAX - 1),
                  "AIS chart: a full table gives the oldest senders' places to new ones");
            tapxy(rx[0] + rw[0] / 2, 70); ST.now_ms += 1100; ui_draw();
            CHECK(RVPX(AISCX + 128, AISCY + 128) == mc[WMC_HOME], "CHART: shown before AIS stops");
            ac_close(); ui_draw(); ac_open(); ui_draw();
            CHECK(RVPX(AISCX + 128, AISCY + 128) != mc[WMC_HOME], "CHART: AIS stopped and started again: the panorama first");
            S.decoder = DEC_OFF; ui_full_redraw(); ui_draw();
            int nr2 = 0;
            for (int x = 48; x < 428; ++x) if (RVPX(x, 66) == abg && RVPX(x - 1, 66) != abg) nr2++;
            CHECK(nr2 == nr - 1, "no AIS: no CHART switch (%d, was %d)", nr2, nr);
            ac_close();
            memcpy(S.qth, aq0, sizeof aq0);
            S.freq_hz = af0; S.mode = am0; S.decoder = ad0;
            ui_full_redraw(); ui_draw();
        }
        S.freq_hz = 7107300; S.decoder = DEC_FT8;
        ui_decode_line("041500 -12 +0.1 1234 ~ CQ VK3TR QF22");
        ui_decode_line("041500  -3 -0.2  987 ~ JA1XYZ K1ABC FN42");
        ui_full_redraw(); ui_draw();
    }

    /* RTTY on the audio scope: dashed guides on the mark (orange) and space (blue) columns,
     * an M and an S on the scale, and nothing once they are off */
    {
        uint8_t mk[3], spc[3]; gfx_put(mk, SPEC_GUIDE_MARK); gfx_put(spc, SPEC_GUIDE_SPACE);
        const bool audio0 = ST.audio_scope; const uint32_t c0 = ST.centre_hz; const float h0 = ST.hz_per_col;
        ST.audio_scope = true; ST.centre_hz = 1500; ST.hz_per_col = 3000.0f / SPEC_W;
        SP.guide_x[0] = 269; SP.guide_x[1] = 290;
        ui_full_redraw(); ui_spectrum_updated(); ui_draw();
        int nm = 0, ns = 0, other = 0, scale_m = 0, scale_s = 0;
        for (int y = 64; y < LCD_H; ++y) {
            if (!memcmp(fb[y][48 + 269], mk, 3)) nm++;
            if (!memcmp(fb[y][48 + 290], spc, 3)) ns++;
            if (!memcmp(fb[y][48 + 279], mk, 3) || !memcmp(fb[y][48 + 279], spc, 3)) other++;
            for (int x = 48 + 262; x < 48 + 276; ++x) { const uint8_t *p = fb[y][x]; if (x != 48 + 269 && p[0] > 120 && p[0] > p[2] + 60) scale_m++; }   /* the letters are anti-aliased */
            for (int x = 48 + 283; x < 48 + 297; ++x) { const uint8_t *p = fb[y][x]; if (x != 48 + 290 && p[2] > 120 && p[2] > p[0] + 60) scale_s++; }
        }
        CHECK(nm >= 20 && ns >= 20, "RTTY guides: dashed lines on the mark and space columns");
        CHECK(other == 0, "RTTY guides: nothing between them");
        CHECK(scale_m > 3 && scale_s > 3, "RTTY guides: M and S on the scale");
        ppm("rtty_guides");
        SP.guide_x[0] = SP.guide_x[1] = -1;
        ui_spectrum_updated(); ui_draw();
        nm = 0; for (int y = 64; y < LCD_H; ++y) for (int x = 48; x < 48 + SPEC_W; ++x) if (!memcmp(fb[y][x], mk, 3)) nm++;
        CHECK(nm == 0, "RTTY guides: gone when cleared (scale redrawn too)");
        ST.audio_scope = audio0; ST.centre_hz = c0; ST.hz_per_col = h0;
        ui_full_redraw(); ui_spectrum_updated(); ui_draw();
    }

    /* screen positions (ui/ui.c) */
    #define NAV(i)      tapxy(24, (i) * 320 / 6 + 26)            /* 0 BAND 1 MODE 2 FILTER 3 DSP 4 DECODE 5 MENU */
    #define NAVHOLD(i)  holdxy(24, (i) * 320 / 6 + 26)
    #define CAT(i)      tapxy(96, 68 + (i) * 32 + 15)            /* MENU / DSP category */
    #define ROWT(i)     tapxy(280, 66 + (i) * 31 + 15)           /* MENU / DSP row */
    #define GBX(c)      (52 + (c) * 95 + 44)                     /* four-column grids */
    #define MODEB(i)    tapxy(GBX((i) % 4), 86 + ((i) / 4) * 52 + 23)   /* USB LSB AM SAM / CW NFM WFM M17 */
    #define DECB(k)     tapxy(GBX((k) % 4), 86 + ((k) / 4) * 50 + 22)   /* decoder slots */
    #define SONDEB(i)   tapxy(52 + (i) * 76 + 35, 86 + 22)       /* RS41 iMet-4 C50 HORUS Back */
    #define BANDC(i)    (98 + ((i) / 4) * 50 + 22)
    #define KEY(i)      tapxy(GBX((i) % 4), 90 + ((i) / 4) * 52 + 23)
    enum { MENU_RADIO, MENU_DISPLAY, MENU_SPECTRUM, MENU_DECODERS, MENU_SYSTEM, MENU_INPUT, MENU_CREDITS };
    const int SET_X = 382, SET_Y = 114, BACK_Y = 214, F_UP = 112, F_VAL = 164, F_DN = 216;

    /* the rail opens and closes screens */
    NAV(5); CHECK(ui_in_menu(), "MENU opens"); ppm("menu");
    ROWT(1); CHECK(S.preamp == 1, "Preamp switch toggled");
    ROWT(2); ui_encoders(0, 7); CHECK(S.att_db == 7, "Attenuator 7 dB via the volume knob (%d)", S.att_db);
    ui_encoders(0, 40); CHECK(S.att_db == 30, "Attenuator clamps at 30");
    ui_encoders(1, 0); ui_encoders(0, 1); CHECK(S.rf_gain == 31, "tuning knob: next row (RF gain) (%d)", S.rf_gain);
    ui_encoders(0, -1);
    ppm("menu2");
    {   /* PGA boost (PR #31): the 8th Radio row, on one page with the others (8 fit, no More);
         * pga_boost_off 0 = On, the codec's reset state */
        CHECK(S.pga_boost_off == 0, "PGA boost on by default");
        ROWT(7); CHECK(S.pga_boost_off == 1, "row 7: PGA boost Off (%d)", S.pga_boost_off);
        ui_draw(); ppm("menu_pga");
        ROWT(7); CHECK(S.pga_boost_off == 0, "and back On (%d)", S.pga_boost_off);
    }
    {   /* Freq correction: knob acceleration, and a second tap opens the keypad (ppm) */
        int32_t f0 = S.fcorr_hz;
        ROWT(6); ui_encoders(0, 1); CHECK(S.fcorr_hz == f0 + 1, "Freq correction: a slow click is 0.01 ppm (%ld)", (long)S.fcorr_hz);
        ui_encoders(0, 3); CHECK(S.fcorr_hz == f0 + 31, "a fast turn: 10 steps a click (%ld)", (long)S.fcorr_hz);
        ui_encoders(0, -7); CHECK(S.fcorr_hz == f0 + 31 - 700, "a faster turn: 100 steps a click (%ld)", (long)S.fcorr_hz);
        ROWT(2); ui_encoders(0, -40); ui_encoders(0, 9); CHECK(S.att_db == 9, "narrow rows: no acceleration (%d)", S.att_db);
        ROWT(6); ROWT(6); CHECK(ui_in_menu(), "second tap on Freq correction: the keypad");
        ui_draw(); ppm("keypad_fcorr");
        KEY(0); KEY(8); KEY(12); KEY(4); KEY(7); KEY(3);           /* 1 7 . 4 +/- OK */
        CHECK(S.fcorr_hz == -1740, "keypad: -17.4 ppm stored as -1740 (%ld)", (long)S.fcorr_hz);
        CHECK(ui_in_menu(), "OK goes back to the menu");
        ui_encoders(0, 1); CHECK(S.fcorr_hz == -1739, "the row is still selected for the knob (%ld)", (long)S.fcorr_hz);
        ROWT(6); KEY(1); KEY(12); KEY(12); KEY(5); KEY(13); KEY(3);  /* 2 . . 5 0 OK: one point only */
        CHECK(S.fcorr_hz == 250, "keypad: 2.50 ppm (%ld)", (long)S.fcorr_hz);
        ROWT(6); KEY(0); KEY(13); KEY(13); KEY(13); KEY(3);         /* 1000 ppm: clamps */
        CHECK(S.fcorr_hz == 20000, "keypad: clamps at 200 ppm (%ld)", (long)S.fcorr_hz);
        ROWT(6); KEY(4); KEY(15); CHECK(S.fcorr_hz == 20000 && ui_in_menu(), "X: no change, back to the menu");
        ROWT(6); KEY(3); CHECK(S.fcorr_hz == 20000, "OK with nothing typed: no change");
        ROWT(2); ROWT(2); KEY(1); KEY(12); KEY(5); KEY(3);         /* Attenuator: 2 . 5 -> 25, no decimals */
        CHECK(S.att_db == 25, "Attenuator by keypad, the point ignored (%d)", S.att_db);
        S.fcorr_hz = f0; S.att_db = 7;
    }
    NAV(5); CHECK(!ui_in_menu(), "MENU closes");
    NAV(3); CHECK(ui_in_menu(), "DSP opens"); ppm("dsp");
    CAT(1); ppm("dsp_noise");
    { uint8_t nb = S.nb_on; ROWT(3); CHECK(S.nb_on == !nb, "Noise blanker switch"); ROWT(3); }
    {   /* NR type: a tap steps Spectral -> Neural -> Spectral; the volume knob too (wraps) */
        uint8_t t0 = S.nr_type;
        S.nr_type = NR_TYPE_SPECTRAL;
        ROWT(1); CHECK(S.nr_type == NR_TYPE_NEURAL, "NR type: tap -> Neural (%d)", S.nr_type);
        ppm("dsp_noise_neural");
        ROWT(1); CHECK(S.nr_type == NR_TYPE_SPECTRAL, "NR type: tap -> Spectral (%d)", S.nr_type);
        ui_encoders(0, 1); CHECK(S.nr_type == NR_TYPE_NEURAL, "NR type: knob -> Neural (%d)", S.nr_type);
        ui_encoders(0, 1); CHECK(S.nr_type == NR_TYPE_SPECTRAL, "NR type: knob wraps to Spectral (%d)", S.nr_type);
        S.nr_type = t0;
    }
    {   /* DSP > Tone > Auto notch (row 4): Off, Light, Strong, Off */
        CAT(3); uint8_t a0 = S.anf_mode;
        for (int i = 1; i <= 3; ++i) { ROWT(4); CHECK(S.anf_mode == (a0 + i) % 3, "Auto notch tap %d: %d", i, S.anf_mode); }
        ppm("dsp_tone");
        S.anf_mode = a0; CAT(1);
    }
    {   /* DSP > Noise > NB config (row 5): 1..4, 5 cubic, 6 cubic, back to 1 */
        uint8_t c0 = S.nb_config;
        for (int i = 1; i <= 6; ++i) { ROWT(5); CHECK(S.nb_config == (c0 + i) % 6, "NB config tap %d: %d", i, S.nb_config); }
        while (S.nb_config != 4) ROWT(5);                  /* "5 cubic" */
        ppm("dsp_noise_cubic");
        S.nb_config = c0;
    }
    {   /* DSP > AGC > Manual gain (row 3): default +20 dB; the volume knob down to -60 and no further */
        CAT(0);
        CHECK(S.man_gain == 20, "Manual gain default +20 dB (%d)", S.man_gain);
        ROWT(3); ui_encoders(0, -100); CHECK(S.man_gain == -60, "Manual gain stops at -60 dB (%d)", S.man_gain);
        ui_encoders(0, 80); CHECK(S.man_gain == 20, "Manual gain back to +20 dB (%d)", S.man_gain);
        /* Voice comp (row 4): Off by default; a tap steps Low, Mid, High, Off */
        CHECK(S.voice_comp == 0, "Voice comp: Off by default (%d)", S.voice_comp);
        for (int i = 1; i <= 4; ++i) { ROWT(4); CHECK(S.voice_comp == i % 4, "Voice comp tap %d: %d", i, S.voice_comp); }
        ROWT(4); ROWT(4); ppm("dsp_agc");                  /* shows "Mid" */
        CHECK(S.voice_comp == 2, "Voice comp: Mid for the picture (%d)", S.voice_comp);
        S.voice_comp = 0; ui_draw();
        CAT(1);
    }
    NAV(3);
    {   /* FILTER: the knobs move the edges 50 Hz; a tap on the axis moves the nearer edge; presets */
        int m = S.mode; int16_t lo0 = S.bw_lo[m], hi0 = S.bw_hi[m];
        NAV(2); CHECK(ui_in_menu(), "FILTER opens"); ppm("filter");
        ui_encoders(2, 0); CHECK(S.bw_lo[m] == lo0 + 100 && ui_in_menu(), "tuning knob: low edge (%d)", S.bw_lo[m]);
        ui_encoders(0, -3); CHECK(S.bw_hi[m] == hi0 - 150 && S.freq_hz == 7107300, "volume knob: high edge (%d), no retune", S.bw_hi[m]);
        ui_draw(); ppm("filter2");
        ui_encoders(-400, 0); CHECK(S.bw_lo[m] == 0, "low stops at 0 (%d)", S.bw_lo[m]);
        ui_encoders(0, -400); CHECK(S.bw_hi[m] > S.bw_lo[m], "high stays above low (%d %d)", S.bw_lo[m], S.bw_hi[m]);
        tapxy(52 + 3 * 75 + 35, 250 + 18);                       /* preset 4: 3.0k */
        CHECK(S.bw_lo[m] == 100 && S.bw_hi[m] == 3100, "SSB preset 3.0k: 100-3100 (%d %d)", S.bw_lo[m], S.bw_hi[m]);
        tapxy(58 + 360 * 2000 / 4000, 100);                       /* axis at 2000 Hz: the high edge (nearer) */
        CHECK(S.bw_hi[m] == 2000 && S.bw_lo[m] == 100, "axis tap moves the nearer edge (%d %d)", S.bw_lo[m], S.bw_hi[m]);
        S.bw_lo[m] = lo0; S.bw_hi[m] = hi0;
        NAV(2); CHECK(!ui_in_menu(), "FILTER closes");
    }
    NAV(5); CAT(MENU_SPECTRUM); ppm("menu_spectrum");
    {   /* Colours: a tap steps Inferno -> Turbo -> Rainbow -> Magma -> Okabe-Ito -> Inferno */
        uint8_t c0 = S.fft_color;
        for (int i = 1; i <= 5; ++i) { ROWT(3); CHECK(S.fft_color == (c0 + i) % 5, "Colours step %d: %d", i, S.fft_color); }
    }
    CAT(MENU_DISPLAY);
    {   /* Font: a tap toggles Default <-> Cooee; the main screen redraws in it */
        uint8_t f0 = S.font;
        ROWT(4); CHECK(S.font == GFX_FONT_COOEE && ui_in_menu(), "Font row: Cooee (%d)", S.font);
        ui_draw(); CHECK(gfx_font_get() == GFX_FONT_COOEE, "the Cooee glyphs in use");
        CHECK(gfx_font(&font_med) != &font_med && gfx_font(&font_med)->w == font_med.w && gfx_font(&font_med)->h == font_med.h,
              "Cooee font_med: other glyphs, same cell");
        ui_draw(); ppm("menu_cooee");
        NAV(5); ui_draw(); ui_draw(); ppm("main_cooee");
        NAV(5); ROWT(4); ui_draw();
        CHECK(S.font == GFX_FONT_DEFAULT && gfx_font_get() == GFX_FONT_DEFAULT && gfx_font(&font_med) == &font_med, "Font row again: Default");
        S.font = GFX_FONT_COOEE; ui_draw(); ui_splash_show(); ppm("splash_cooee"); ui_splash_end();
        S.font = f0; ui_draw(); ui_splash_show(); ppm("splash"); ui_splash_end(); ui_draw();
        CHECK(gfx_font_get() == f0, "font back to %d", f0);
    }
    {   /* MENU > Spectrum: 12 rows, more than the 8 that fit: page 1 = rows 0-6 + More, page 2 = Back + rows 7-11 */
        CAT(MENU_SPECTRUM); ppm("menu_spectrum_p1");
        const uint8_t j0 = S.stn_jump;
        ROWT(7); CHECK(S.stn_jump == j0, "slot 7 is More, not a setting");
        ppm("menu_spectrum_p2");
        ROWT(4); CHECK(S.stn_jump == !j0, "page 2, slot 4: Station knob toggles (%d)", S.stn_jump);
        ROWT(4); CHECK(S.stn_jump == j0, "and back");
        const uint8_t sh0 = S.spec_sharp;                /* issue #29 */
        ROWT(5); CHECK(S.spec_sharp == !sh0, "page 2, slot 5: Sharp toggles (%d)", S.spec_sharp);
        ROWT(5); CHECK(S.spec_sharp == sh0, "and back");
        const int g0 = S.wtf_gamma;
        S.wtf_auto_off = 0;
        ROWT(1); ui_encoders(0, 2); CHECK(S.wtf_gamma == g0 + 2, "page 2, slot 1: Waterfall gamma +2 by the knob (%d)", S.wtf_gamma);
        CHECK(S.wtf_auto_off == 1, "changing Waterfall gamma turns Auto level off (%d)", S.wtf_auto_off);
        ROWT(0);                                         /* Back: page 1 again */
        const uint8_t a0 = S.wtf_auto_off;
        ROWT(2); CHECK(S.wtf_auto_off == !a0, "row 2, under Range: Auto level toggles (%d)", S.wtf_auto_off);
        ROWT(2); CHECK(S.wtf_auto_off == a0, "and back");
        ROWT(6);                                         /* row 6: Waterfall gain */
        S.stn_jump = 0;
        ui_encoders(1, 0); ui_encoders(1, 0); ui_encoders(1, 0); ui_encoders(1, 0); ui_draw(); ppm("menu_spectrum_knob");
        ui_encoders(0, 1); CHECK(S.stn_jump == 1, "the knob to row 10 turns the page: Station knob set (%d)", S.stn_jump);
        S.wtf_gamma = (uint8_t)g0; S.stn_jump = j0;
        S.wtf_auto_off = 0; ROWT(0);                     /* Back: page 1; Auto level on */
        ROWT(1); ui_encoders(0, 1);                      /* row 1: Range */
        CHECK(S.wtf_auto_off == 1, "changing Range turns Auto level off too (%d)", S.wtf_auto_off);
        S.wtf_auto_off = 0; S.fft_scale = 60;
    }
    {   /* MENU > Input > Touch filter (row 0): Low (default), Mid, High, Off, Low */
        CAT(MENU_INPUT); CHECK(S.touch_filter == 1, "Touch filter default Low (%d)", S.touch_filter);
        for (int i = 1; i <= 4; ++i) { ROWT(0); CHECK(S.touch_filter == (1 + i) % 4, "Touch filter tap %d: %d", i, S.touch_filter); }
        ppm("menu_touch");
    }
    {   /* Touch calibration (MENU > Input, row 1): a panel that reads x 0.9 x + 30, y 1.1 y - 20 */
        #define RAWX(x) ((x) * 9 / 10 + 30)
        #define RAWY(y) ((y) * 11 / 10 - 20)
        static const int TX[4] = { 40, 440, 440, 40 }, TY[4] = { 40, 40, 280, 280 };
        #define TCB(i)  tapxy(52 + (i) * 132 + 56, 196 + 26)       /* Done Retry Reset */
        ROWT(1); CHECK(ui_touch_raw(), "Touch calibration opens: raw positions"); ppm("touch_cal");
        for (int i = 0; i < 4; ++i) tapxy(RAWX(TX[i]) + (i == 2 ? 80 : 0), RAWY(TY[i]));
        CHECK(ui_touch_raw() && S.tc_kx == 4096 && S.tc_ox == 0, "a cross missed: refused, the crosses again"); ppm("touch_cal_bad");
        for (int i = 0; i < 4; ++i) tapxy(RAWX(TX[i]), RAWY(TY[i]));
        CHECK(!ui_touch_raw(), "four crosses: the check screen (k %d %d, o %d %d)", S.tc_kx, S.tc_ky, S.tc_ox, S.tc_oy);
        int worst = 0;
        for (int y = 0; y < 320; y += 7) for (int x = 0; x < 480; x += 7) {
            int mx = RAWX(x), my = RAWY(y); ui_touch_map(&mx, &my);
            int e = abs(mx - x) > abs(my - y) ? abs(mx - x) : abs(my - y); if (e > worst) worst = e;
        }
        CHECK(worst <= 2, "the panel's positions mapped back to the screen: worst %d px", worst);
        { int mx = RAWX(30), my = RAWY(200); ui_touch_map(&mx, &my); CHECK(mx < 48, "a side tile at its centre (x 30): x %d", mx); }
        tapxy(300, 150); ppm("touch_check");
        TCB(1); CHECK(ui_touch_raw(), "Retry: the crosses again");
        ui_knob_button(1, UIB_SHORT); ui_draw();
        CHECK(!ui_touch_raw() && ui_in_menu() && S.tc_kx == 4096 && S.tc_ox == 0 && S.tc_ky == 4096 && S.tc_oy == 0,
              "a knob press cancels: the old values, back to MENU");
        ROWT(1);
        for (int i = 0; i < 4; ++i) tapxy(RAWX(TX[i]), RAWY(TY[i]));
        TCB(2); CHECK(S.tc_kx == 4096 && S.tc_oy == 0 && !ui_touch_raw(), "Reset: no correction, still checking");
        TCB(1); for (int i = 0; i < 4; ++i) tapxy(RAWX(TX[i]), RAWY(TY[i]));
        ui_action_t d = TCB(0);
        CHECK(d.kind == UIA_TOUCH_CAL && ui_in_menu() && !ui_touch_raw() && S.tc_kx > 4500 && S.tc_kx < 4600,
              "Done: saved (action %d), back to MENU, kx %d", d.kind, S.tc_kx);
        CAT(MENU_DISPLAY); ui_draw(); ppm("menu_display");
        {   /* one Brightness row first, then Dim after (the old min/max pair is gone) */
            const uint8_t b0 = S.bright_max, m0 = S.bright_min, r0 = S.reduce_time;
            ROWT(0); ui_encoders(0, 1);
            CHECK(S.bright_max == b0 + 1 && S.bright_min == m0, "row 0 = Brightness: %d -> %d", b0, S.bright_max);
            ROWT(1); ui_encoders(0, 1);
            CHECK(S.reduce_time == r0 + 5 && S.bright_max == b0 + 1, "row 1 = Dim after: %d -> %d", r0, S.reduce_time);
            S.bright_max = b0; S.reduce_time = r0; ui_draw();
        }
        S.tc_kx = S.tc_ky = 4096; S.tc_ox = S.tc_oy = 0;
    }
    CAT(MENU_DECODERS);
    {   /* RTTY baud, shift, reverse: a tap steps through, Auto last, wraps */
        S.rtty_baud_i = 0; S.rtty_shift_i = 0; S.rtty_rev = 0;
        for (int i = 1; i <= 4; ++i) { ROWT(1); CHECK(S.rtty_baud_i == i % 4, "RTTY baud tap %d: %d", i, S.rtty_baud_i); }
        for (int i = 1; i <= 6; ++i) { ROWT(2); CHECK(S.rtty_shift_i == i % 6, "RTTY shift tap %d: %d", i, S.rtty_shift_i); }
        for (int i = 1; i <= 3; ++i) { ROWT(3); CHECK(S.rtty_rev == i % 3, "RTTY reverse tap %d: %d", i, S.rtty_rev); }
        ui_encoders(0, -1); CHECK(S.rtty_rev == 2, "knob: reverse back to Auto (wraps) (%d)", S.rtty_rev);
        for (int i = 0; i < 3; ++i) ROWT(1);
        for (int i = 0; i < 5; ++i) ROWT(2);
        CHECK(S.rtty_baud_i == 3 && S.rtty_shift_i == 5, "all three on Auto"); ppm("menu_decoders");
        /* the main screen shows what was found after the decoder's name */
        uint8_t d0 = S.decoder; S.decoder = DEC_RTTY; snprintf(ST.dec_info, sizeof ST.dec_info, "45/170 rev");
        NAV(5); ui_draw(); ppm("main_rtty_info");
        S.decoder = d0; ST.dec_info[0] = 0;
    }
    NAV(1); CHECK(ui_in_menu(), "MODE opens"); ppm("mode");
    MODEB(6); CHECK(S.mode == DM_WFM && !ui_in_menu(), "MODE: WFM, back to the main screen");
    NAV(1); tapxy(52 + 2 * 75 + 24, 214 + 18);
    CHECK(S.step_i == 2 && ui_steps[S.step_i] == 500 && ui_in_menu(), "step 500 Hz, MODE stays (%d)", S.step_i);
    tapxy(52 + 3 * 75 + 24, 214 + 18); CHECK(ui_steps[S.step_i] == 1000, "step 1k (%d)", S.step_i);
    tapxy(52 + 4 * 75 + 24, 214 + 42 + 18); CHECK(ui_steps[S.step_i] == 100000, "100k: the last of the second row (%d)", S.step_i);
    tapxy(52 + 2 * 75 + 24, 214 + 18); ui_draw(); ppm("mode_step500");
    {   /* M17 on the MODE screen: NFM with the M17 receiver; another mode leaves it */
        const uint8_t d0 = S.decoder, m0 = S.mode;
        MODEB(7); CHECK(S.mode == DM_NFM && S.decoder == DEC_M17 && !ui_in_menu(), "MODE: M17 = NFM + the M17 receiver (%d %d)", S.mode, S.decoder);
        ui_draw(); ppm("main_m17");
        NAV(1); ui_draw(); ppm("mode_m17");
        #define PX(x, y) ((uint32_t)fb[y][x][0] << 16 | fb[y][x][1] << 8 | fb[y][x][2])
        int lit7 = 0, lit5 = 0;                                  /* the M17 tile lit, NFM not */
        for (int y = 86 + 52; y < 86 + 52 + 46; ++y) {
            for (int x = GBX(3) - 40; x < GBX(3) + 40; ++x) lit7 += PX(x, y) == THEMES[S.theme].acc_bg;
            for (int x = GBX(1) - 40; x < GBX(1) + 40; ++x) lit5 += PX(x, y) == THEMES[S.theme].acc_bg;
        }
        CHECK(lit7 > 1000 && lit5 < 100, "M17 tile lit (%d), NFM not (%d)", lit7, lit5);
        MODEB(5); CHECK(S.mode == DM_NFM && S.decoder == DEC_OFF, "NFM leaves M17: decoder off (%d)", S.decoder);
        NAV(1); MODEB(7); NAV(1); MODEB(0);
        CHECK(S.mode == DM_USB && S.decoder == DEC_OFF, "USB leaves M17 (%d %d)", S.mode, S.decoder);
        NAV(1); MODEB(7); NAV(4); ui_draw(); ppm("decoders_m17");   /* no decoder button lit for M17 */
        ui_encoders(0, 1); CHECK(S.decoder == DEC_CW, "volume knob from M17: CW (%d)", S.decoder);
        NAV(4); DECB(0); S.decoder = d0; S.mode = m0;
    }
    {   /* volume-knob button: short = touch panel off/on (screen stays on), long = output SPK -> BOTH -> HP */
        #define CHIPPX(c) ({ int n_ = 0; for (int y = 46; y < 62; ++y) for (int x = 52; x < 330; ++x) n_ += PX(x, y) == (c); n_; })
        const uint8_t o0 = S.out, q0 = S.sql_on; S.sql_on = 0; S.out = OUT_SPK;
        ui_full_redraw(); ui_draw();
        const int amb0 = CHIPPX(THEMES[S.theme].amber), acc0 = CHIPPX(THEMES[S.theme].acc);
        CHECK(!ui_touch_off() && !ui_in_menu(), "touch on at the start, main screen");
        CHECK(ui_touch_chip_on(false) && !ui_touch_chip_on(true), "touch chip awake with the screen on, hibernated with it off");
        ui_knob_button(2, UIB_SHORT); ui_draw();
        CHECK(ui_touch_off(), "short press: touch off");
        CHECK(!ui_touch_chip_on(false), "touch off: the chip hibernated, screen on or not (PR #32: it stops scanning)");
        CHECK(CHIPPX(THEMES[S.theme].amber) > amb0 + 50, "TOUCH OFF chip shown (amber %d, was %d)", CHIPPX(THEMES[S.theme].amber), amb0);
        ppm("main_touch_off");
        ui_knob_button(2, UIB_SHORT); ui_draw();
        CHECK(!ui_touch_off() && CHIPPX(THEMES[S.theme].amber) == amb0, "short press again: touch on, chip gone");
        CHECK(ui_touch_chip_on(false), "touch on again: the chip awake");
        static const uint8_t WANT[] = { OUT_BOTH, OUT_HP, OUT_SPK, OUT_BOTH };
        for (int k = 0; k < 4; ++k) {
            ui_action_t r = ui_knob_button(2, UIB_LONG);
            CHECK(S.out == WANT[k] && r.kind == UIA_NONE && !ui_touch_off(), "long press %d: output %d, want %d", k + 1, S.out, WANT[k]);
        }
        ui_draw(); CHECK(CHIPPX(THEMES[S.theme].acc) > acc0 + 50, "SPK+HP chip shown"); ppm("main_out_both");
        ui_knob_button(2, UIB_LONG); ui_knob_button(2, UIB_LONG); ui_draw();
        CHECK(S.out == OUT_SPK && CHIPPX(THEMES[S.theme].acc) == acc0, "back to the speaker: no output chip");
        /* the web page's taps still arrive while touch is off: a tap on TOUCH OFF turns it on */
        ui_knob_button(2, UIB_SHORT); ui_draw();
        int cx = -1;
        for (int x = 52; x < 330 && cx < 0; ++x) if (PX(x, 47) == THEMES[S.theme].amber) cx = x + 10;
        CHECK(cx > 0, "TOUCH OFF chip found");
        if (cx > 0) { tapxy(cx, 54); }
        CHECK(!ui_touch_off() && ui_touch_chip_on(false), "a tap on TOUCH OFF (web page): touch on, the chip awake");
        /* in a menu a press still only leaves it */
        NAV(1); ui_knob_button(2, UIB_SHORT); CHECK(!ui_in_menu() && !ui_touch_off(), "in MODE: a press leaves, touch stays on");
        S.out = o0; S.sql_on = q0; ui_full_redraw(); ui_draw();
    }
    {   /* on the main screen the tuning knob's button steps through all ten and wraps */
        ui_knob_button(1, UIB_SHORT); CHECK(!ui_in_menu(), "knob press leaves MODE");
        const uint8_t i0 = S.step_i;
        for (int k = 0; k < UI_NSTEPS; ++k) ui_knob_button(1, UIB_SHORT);
        CHECK(S.step_i == i0, "ten presses come back round (%d)", S.step_i);
    }
    #define DECSCR() NAV(4)
    DECSCR();
    CHECK(S.decoder == DEC_FT8 && ui_in_menu(), "DECODE opens the decoder choice, no change"); ppm("decoders");
    DECB(13); CHECK(S.decoder == DEC_WEFAX && !ui_in_menu(), "decoder button selects directly, back to the main screen (%d)", S.decoder);
    DECSCR();
    ui_encoders(0, 1); CHECK(S.decoder == DEC_ISM && ui_in_menu(), "volume knob steps to the next decoder, stays (M17 is on MODE)");
    DECB(0); CHECK(S.decoder == DEC_OFF && !ui_in_menu(), "Off");
    DECSCR();
    DECB(6); CHECK(S.decoder == DEC_OFF && ui_in_menu(), "SONDE opens the radiosonde screen, no change yet"); ppm("sondes");
    SONDEB(4); CHECK(ui_in_menu(), "Back: the decoder screen");
    DECB(6); SONDEB(1);
    CHECK(S.decoder == DEC_SONDE && S.sonde_type == SONDE_IMET4 && !ui_in_menu(), "iMet-4 chosen (%d %d)", S.decoder, S.sonde_type);
    ui_draw(); ppm("main_imet");
    DECSCR(); DECB(6);
    ui_encoders(0, 1); CHECK(S.decoder == DEC_SONDE && S.sonde_type == SONDE_C50, "knob steps to C50");
    SONDEB(0); CHECK(S.sonde_type == SONDE_RS41 && !ui_in_menu(), "RS41");
    DECSCR(); DECB(6); SONDEB(3); CHECK(S.decoder == DEC_HORUS && !ui_in_menu(), "HORUS on the SONDE screen (%d)", S.decoder);
    DECSCR(); ppm("decoders_horus");                             /* SONDE lit for HORUS */
    ui_encoders(0, 1); CHECK(S.decoder == DEC_APRS, "knob from SONDE/HORUS: APRS (%d)", S.decoder);
    ui_encoders(0, -1); CHECK(S.decoder == DEC_SONDE, "knob back: SONDE (%d)", S.decoder);
    DECB(6);
    ui_encoders(0, -1); CHECK(S.decoder == DEC_HORUS, "SONDE screen knob: RS41 -> HORUS (wraps) (%d)", S.decoder);
    ppm("sondes_horus");
    ui_encoders(0, 1); CHECK(S.decoder == DEC_SONDE && S.sonde_type == SONDE_RS41, "and on to RS41");
    SONDEB(0); CHECK(S.decoder == DEC_SONDE && S.sonde_type == SONDE_RS41, "RS41 again");
    {   /* DECODE > MONITOR: opens and starts the monitor, which lists the panorama's signals */
        #define MONROW(r) tapxy(200, 132 + (r) * 21 + 10)             /* 7 rows a page */
        static const int MBC[6] = { 85, 153, 217, 278, 339, 399 };     /* the buttons' centres (ui.c MB_X, MB_W) */
        #define MONB(i)   tapxy(MBC[i], 283 + 18)                       /* SORT THR CLEAR SPUR STOP Back */
        static const int SCX[4] = { 52, 166, 300, 366 };
        #define SCANB(i)  tapxy(SCX[i] + 20, 82 + 13)                 /* FROM TO SCAN/LISTEN/RESUME END */
        static sigmon_ent_t mon_rows[SIGMON_CAP];                     /* the application's heap block */
        const uint8_t dec0 = S.decoder, mode0 = S.mode; const uint32_t f0 = S.freq_hz;
        CHECK(ui_mon() == NULL, "the monitor is off at start");
        DECSCR(); DECB(19);
        CHECK(ui_in_menu() && ui_mon() == NULL && !ui_mon_on() && S.decoder == dec0, "MONITOR opens the screen and starts nothing");
        uint32_t ra0, rb0; ui_scan(&ra0, &rb0);
        CHECK(ra0 + 1000000u == S.freq_hz || ra0 == SET_FREQ_MIN_HZ, "the range shown: the dial -+1 MHz (%lu)", (unsigned long)ra0);
        ppm("monitor_off");
        MONB(4);
        CHECK(ui_mon_on() && ui_mon()->cap == 0, "START: on; no rows until the application gives them");
        CHECK(ui_mon_attach(mon_rows, SIGMON_CAP) == NULL && ui_mon()->cap == SIGMON_CAP, "256 rows attached");
        ppm("monitor_empty");
        /* frames: noise (+-3 dB around -120 dBm) and carriers; x1 view, 421 Hz a column, the LO at the centre */
        const double ctr = 7100000.0, hpc = 160000.0 / 380;
        float col[380]; uint32_t rs = 7;
        #define MONFEED(nf, ...) do { const double fs[] = { __VA_ARGS__ }; \
            for (int fr = 0; fr < (nf); ++fr) { \
                for (int c = 0; c < 380; ++c) { rs = rs * 1664525u + 1013904223u; col[c] = -120.0f + 6.0f * ((rs >> 8) / 16777216.0f - 0.5f); } \
                for (unsigned q = 0; q < sizeof fs / sizeof fs[0]; q += 2) { const int c = (int)((fs[q] - ctr) / hpc + 190); \
                    if (c > 0 && c < 379) { col[c] = (float)(-120.0 + fs[q + 1]); col[c - 1] = col[c + 1] = (float)(-120.0 + fs[q + 1] - 8.0); } } \
                ui_mon_frame(col, NULL, 380, ctr, hpc, ctr, ST.now_ms); ST.now_ms += 100; } } while (0)
        MONFEED(20, 7123400.0, 25.0, 7050000.0, 15.0);
        ui_draw();
        int live = 0, n = sigmon_count(ui_mon(), ST.now_ms, &live);
        CHECK(n == 2 && live == 2, "two carriers: %d shown, %d live", n, live);
        CHECK(S.mode != DM_AM && S.mode != DM_SAM && !ui_mon()->am, "not AM (mode %d): sidebands not merged", S.mode);
        ppm("monitor");
        S.mode = DM_CW; S.bw_lo[DM_CW] = 500; S.bw_hi[DM_CW] = 700;      /* the tone at 600 Hz */
        MONROW(0);                                                      /* by kHz: 7050.0 first */
        CHECK(abs((int)S.freq_hz - (7050000 + (int)(hpc / 2) - 600)) <= 120 && S.freq_hz % 10 == 0 && ui_in_menu(),
              "a tap on a row tunes (CW: the tone at the filter's centre) and stays: %lu", (unsigned long)S.freq_hz);
        S.mode = DM_AM;
        MONROW(1);
        CHECK(S.freq_hz == 7123000u || S.freq_hz == 7124000u, "AM: the carrier, nearest kHz (%lu)", (unsigned long)S.freq_hz);
        MONFEED(1, 7123400.0, 25.0, 7050000.0, 15.0);
        CHECK(ui_mon()->am, "AM: the monitor merges sidebands into their carrier");
        S.mode = DM_SAM; MONFEED(1, 7123400.0, 25.0, 7050000.0, 15.0); CHECK(ui_mon()->am, "SAM: sidebands merged too");
        S.mode = DM_AM;
        ppm("monitor_tuned");
        holdxy(200, 132 + 1 * 21 + 10);                                  /* pin 7123.4 */
        MONB(0);                                                        /* sort by level: pinned first anyway */
        uint8_t ix[SIGMON_CAP];
        n = sigmon_list(ui_mon(), SM_BY_FREQ, ST.now_ms, ix, SIGMON_CAP);
        CHECK(n == 2 && (ui_mon()->e[ix[0]].flags & SIGMON_PIN) && ui_mon()->e[ix[0]].hz > 7123000u, "a row held: pinned, listed first");
        MONB(1); CHECK(ui_mon()->thr_db == 15.0f, "THR: 15 dB (%.0f)", (double)ui_mon()->thr_db);
        MONB(1); MONB(1); CHECK(ui_mon()->thr_db == 10.0f, "THR: 20, back to 10");
        /* 11 more carriers: two pages; the tuning knob pages */
        MONFEED(10, 7030000.0, 20.0, 7035000.0, 20.0, 7040000.0, 20.0, 7045000.0, 20.0, 7055000.0, 20.0, 7060000.0, 20.0,
                7065000.0, 20.0, 7070000.0, 20.0, 7075000.0, 20.0, 7080000.0, 20.0, 7085000.0, 20.0);
        ui_draw();
        n = sigmon_count(ui_mon(), ST.now_ms, &live);
        CHECK(n == 13 && live == 11, "13 signals, 11 live (%d, %d)", n, live);
        ppm("monitor_full");
        ui_encoders(1, 0); ui_draw(); ppm("monitor_page2");
        const uint32_t fq = S.freq_hz;
        MONROW(6);
        CHECK(S.freq_hz == fq, "page 2 has 6 rows: an empty row does nothing");
        MONROW(0); CHECK(S.freq_hz != fq, "page 2, row 0 tunes");
        /* Back: still running, the MON chip on the main screen; a tap on it opens the screen */
        MONB(5); CHECK(!ui_in_menu() && ui_mon() != NULL, "Back: the main screen, the monitor runs on");
        ppm("main_mon");
        bool chip = false;
        for (int x = 340; x >= 48 && !chip; x -= 4) { tapxy(x, 52); chip = ui_in_menu(); }   /* MON: the last chip */
        CHECK(chip, "the MON chip opens a screen");
        MONB(2);
        CHECK(sigmon_count(ui_mon(), ST.now_ms, NULL) == 1, "CLEAR: only the pinned stays");
        MONB(4); CHECK(ui_mon() == NULL && ui_in_menu(), "STOP: off, the screen stays");
        ppm("monitor_stopped");
        MONB(4); CHECK(ui_mon() != NULL && sigmon_count(ui_mon(), ST.now_ms, NULL) == 0, "START: on again, empty");
        {   /* a row's mode: a USB voice at 7040.3-7042.9 kHz (strongest low) and an AM station on 7075 kHz
             * (carrier and sidebands, the carrier's bins' peak given): a tap switches to it */
            static int8_t pos[380];
            for (int fr = 0; fr < 40; ++fr) {
                for (int c = 0; c < 380; ++c) {
                    rs = rs * 1664525u + 1013904223u; col[c] = -120.0f + 6.0f * ((rs >> 8) / 16777216.0f - 0.5f);
                    rs = rs * 1664525u + 1013904223u; pos[c] = (int8_t)((int)(rs >> 25) - 64);
                    const double fm = ctr + (c - 190 + 0.5) * hpc;
                    rs = rs * 1664525u + 1013904223u; const float u = (rs >> 8) / 16777216.0f;
                    if (fm > 7040300.0 && fm < 7042900.0) col[c] = (float)(-102.0 - 9.0 * (fm - 7040300.0) / 2600.0 + 4.0 * u);
                    if (fabs(fm - 7075000.0) < 4500.0) col[c] = -106.0f + 4.0f * u;
                }
                const int cc = (int)((7075000.0 - ctr) / hpc + 190);
                col[cc] = -90.0f; pos[cc] = (int8_t)lround(((7075000.0 - ctr) / hpc + 190 - (cc + 0.5)) * 127.0);
                ui_mon_frame(col, pos, 380, ctr, hpc, ctr, ST.now_ms); ST.now_ms += 100;
            }
            ui_draw();                                                  /* the rows as drawn: sorted by level (SORT above) */
            n = sigmon_list(ui_mon(), SM_BY_LEVEL, ST.now_ms, ix, SIGMON_CAP);
            const int r_am = n == 2 && ui_mon()->e[ix[0]].hz > 7070000u ? 0 : 1;
            S.mode = DM_CW; MONROW(1 - r_am);
            CHECK(S.mode == DM_USB, "a USB voice's row: USB (%d)", S.mode);
            S.mode = DM_LSB; MONROW(r_am);
            CHECK(S.mode == DM_AM && S.freq_hz == 7075000u, "an AM station's row: AM, on the carrier (%d, %lu)", S.mode, (unsigned long)S.freq_hz);
            ui_draw(); ppm("monitor_modes");
            sigmon_clear((sigmon_t *)ui_mon());
        }
        {   /* SPUR: the rows shown (not the pinned) become spurs, off the table, saved by the application;
             * they make no row again; SPUR held forgets them */
            sigmon_clear((sigmon_t *)ui_mon());
            CHECK(ui_spurs(NULL) == 0, "no spurs at first (%d)", ui_spurs(NULL));
            MONFEED(20, 7031700.0, 21.0, 7088000.0, 20.0);
            ui_draw();
            CHECK(sigmon_count(ui_mon(), ST.now_ms, NULL) == 2, "two carriers to mark");
            ui_action_t sa = MONB(3);
            const sigmon_spur_t *sp;
            const int ns = ui_spurs(&sp);
            CHECK(sa.kind == UIA_SAVE_SPURS && ns == 2, "SPUR: 2 spurs, the application saves them (%d, action %d)", ns, sa.kind);
            CHECK(ns == 2 && labs((long)sp[0].hz - 7031700) < 500 && labs((long)sp[1].hz - 7088000) < 500, "SPUR: the carriers' frequencies");
            CHECK(sigmon_count(ui_mon(), ST.now_ms, NULL) == 0, "SPUR: off the table");
            MONFEED(20, 7031700.0, 21.0, 7088000.0, 20.0, 7066000.0, 18.0);
            ui_draw();
            n = sigmon_list(ui_mon(), SM_BY_FREQ, ST.now_ms, ix, SIGMON_CAP);
            CHECK(n == 1 && labs((long)ui_mon()->e[ix[0]].hz - 7066000) < 500, "spurs make no row again, a new carrier does (%d)", n);
            ppm("monitor_spur");
            sa = MONB(3);
            CHECK(sa.kind == UIA_SAVE_SPURS && ui_spurs(NULL) == 3, "SPUR again: the new one added (%d)", ui_spurs(NULL));
            CHECK(ui_mon_cmd(UI_MON_SPUR) == false, "console mon spur, nothing shown: no change");
            sa = holdxy(MBC[3], 283 + 18);
            CHECK(sa.kind == UIA_SAVE_SPURS && ui_spurs(NULL) == 0, "SPUR held: forgotten (%d)", ui_spurs(NULL));
            sa = holdxy(MBC[3], 283 + 18);
            CHECK(sa.kind == UIA_NONE, "SPUR held with none kept: nothing to save");
            MONFEED(20, 7031700.0, 21.0, 7088000.0, 20.0);
            ui_draw();
            CHECK(sigmon_count(ui_mon(), ST.now_ms, NULL) == 2, "forgotten: rows again (%d)", sigmon_count(ui_mon(), ST.now_ms, NULL));
            static const sigmon_spur_t boot[1] = { { 7031700u, 200u, 0 } };
            ui_spurs_set(boot, 1);                                      /* from the FRAM at boot */
            CHECK(ui_spurs(NULL) == 1 && ui_mon()->nspur == 1, "ui_spurs_set: the monitor uses them");
            CHECK(ui_mon_cmd(UI_MON_UNSPUR) == true && ui_spurs(NULL) == 0, "console mon unspur");
            sigmon_clear((sigmon_t *)ui_mon());
        }
        /* SCAN: FROM and TO on the keypad (MHz or kHz), at most 30 MHz apart */
        SCANB(0); CHECK(ui_in_menu(), "FROM: the keypad");
        KEY(4); KEY(3);                                                 /* 4 MHz */
        uint32_t fa, fb; ui_scan(&fa, &fb);
        CHECK(fa == 4000000u && fb > fa && fb - fa <= 30000000u, "FROM 4 MHz (%lu-%lu)", (unsigned long)fa, (unsigned long)fb);
        SCANB(1); KEY(6); KEY(13); KEY(13); KEY(13); KEY(7);           /* TO: 6000 kHz */
        ui_scan(&fa, &fb); CHECK(fa == 4000000u && fb == 6000000u, "TO 6000 kHz (%lu-%lu)", (unsigned long)fa, (unsigned long)fb);
        SCANB(1); KEY(5); KEY(13); KEY(3);                              /* TO 50 MHz: FROM follows to 20 MHz */
        ui_scan(&fa, &fb); CHECK(fa == 20000000u && fb == 50000000u, "TO 50 MHz: 30 MHz at most (%lu-%lu)", (unsigned long)fa, (unsigned long)fb);
        SCANB(0); KEY(4); KEY(3); SCANB(1); KEY(6); KEY(3);
        SCANB(1); KEY(15); ui_scan(&fa, &fb); CHECK(fa == 4000000u && fb == 6000000u, "X: no change");
        const uint8_t z0 = S.zoom; S.zoom = ZOOM_WIDE2;
        SCANB(2);
        CHECK(ui_scan(NULL, NULL) == UI_SCAN_RUN && S.zoom == 1, "SCAN: sweeping, the spectrum at x1 (it was WIDE)");
        /* the application's steps: 120 kHz of each, the rest blank; each sweep's time */
        for (int sw = 0; sw < 6; ++sw) {
            for (double lo = 4060000.0; lo < 6000000.0; lo += 120000.0) {
                for (int c = 0; c < 380; ++c) { rs = rs * 1664525u + 1013904223u; col[c] = -120.0f + 6.0f * ((rs >> 8) / 16777216.0f - 0.5f); }
                for (int c = 0; c < 380; ++c) if (fabs((c - 190 + 0.5) * hpc) > 60000.0) col[c] = -140.0f;
                const int c1 = (int)((5013000.0 - lo) / hpc + 190), c2 = (int)((4410000.0 - lo) / hpc + 190);
                if (c1 > 48 && c1 < 332) col[c1] = -95.0f;
                if (c2 > 48 && c2 < 332) col[c2] = -100.0f;
                ui_mon_frame(col, NULL, 380, lo, hpc, lo, ST.now_ms); ST.now_ms += 16;
            }
            ui_mon_look(17 * 16); ST.scan_sweep_ms = 17 * 16;
        }
        CHECK(ui_mon()->look_ms == 272, "the sweep time reaches the monitor (%lu)", (unsigned long)ui_mon()->look_ms);
        ui_draw(); ppm("monitor_scan");
        n = sigmon_list(ui_mon(), SM_BY_FREQ, ST.now_ms, ix, SIGMON_CAP);
        bool both = false;
        for (int k = 0; k + 1 < n; ++k) both |= labs((long)ui_mon()->e[ix[k]].hz - 4410000) < 500 && labs((long)ui_mon()->e[ix[k + 1]].hz - 5013000) < 500;
        CHECK(both, "the scan found 4410 and 5013 kHz");
        S.mode = DM_AM; MONROW(n - 1 < 6 ? n - 1 : 0);
        CHECK(ui_scan(NULL, NULL) == UI_SCAN_RUN && (S.freq_hz == 5013000u || S.freq_hz == 4410000u), "a row tunes; the scan goes on (%lu)", (unsigned long)S.freq_hz);
        {   /* LISTEN holds the table: no frames go in, states and Seen stand still; RESUME carries on */
            n = sigmon_list(ui_mon(), SM_BY_FREQ, ST.now_ms, ix, SIGMON_CAP);
            char before[64], held[64], after[64];
            sigmon_line(ui_mon(), ix[0], ST.now_ms, before, sizeof before);
            const uint32_t fr0 = ui_mon()->frames;
            SCANB(2); CHECK(ui_scan(NULL, NULL) == UI_SCAN_LISTEN && ui_mon()->look_ms == 272, "LISTEN: the sweep stops, its time kept");
            for (int k = 0; k < 150; ++k) { MONFEED(1, 7123400.0, 25.0); }       /* 15 s of the dial's spectrum */
            CHECK(ui_mon()->frames == fr0, "LISTEN: no frames go in (%lu -> %lu)", (unsigned long)fr0, (unsigned long)ui_mon()->frames);
            sigmon_line(ui_mon(), ix[0], ui_mon_now(ST.now_ms), held, sizeof held);
            CHECK(!strcmp(before, held), "LISTEN: the row as it was after 15 s (\"%s\" / \"%s\")", before, held);
            ui_draw(); ppm("monitor_listen");
            SCANB(2); CHECK(ui_scan(NULL, NULL) == UI_SCAN_RUN, "RESUME: sweeping again");
            sigmon_line(ui_mon(), ix[0], ST.now_ms, after, sizeof after);
            CHECK(!strcmp(before, after), "RESUME: no gap in the times (\"%s\")", after);
        }
        MONB(5); ui_draw(); ppm("main_scan");
        tapxy(120, 20); CHECK(ui_in_menu(), "main screen while scanning");   /* the frequency: the keypad */
        KEY(15); CHECK(!ui_in_menu(), "X: back to the main screen");
        chip = false;
        for (int x = 340; x >= 48 && !chip; x -= 4) { tapxy(x, 52); chip = ui_in_menu(); }
        CHECK(chip && ui_scan(NULL, NULL) == UI_SCAN_RUN, "the SCAN chip opens the monitor");
        SCANB(3); CHECK(ui_scan(NULL, NULL) == UI_SCAN_OFF && ui_mon() != NULL, "END: the scan stops, the monitor runs on");
        ui_scan_cmd(UI_SCAN_RUN, 3500000u, 4000000u);
        ui_scan(&fa, &fb); CHECK(ui_scan(NULL, NULL) == UI_SCAN_RUN && fa == 3500000u && fb == 4000000u, "console: scan 3500 4000");
        MONB(4); CHECK(ui_mon() == NULL && ui_scan(NULL, NULL) == UI_SCAN_OFF, "STOP: the monitor and the scan off");
        CHECK(ui_mon_attach(NULL, 0) == mon_rows, "the application takes the rows back");
        S.zoom = z0;
        ui_mon_cmd(UI_MON_OFF);
        MONB(5);
        S.decoder = dec0; S.mode = mode0; S.freq_hz = f0;
        #undef MONFEED
    }
    {   /* CW button: selects CW as it was; a tap while CW is the decoder swaps CW / CW-DEEP */
        S.cw_deep = 0;
        DECSCR(); DECB(1);
        CHECK(S.decoder == DEC_CW && !S.cw_deep, "CW selects classic CW (%d %d)", S.decoder, S.cw_deep);
        DECSCR(); DECB(1);
        CHECK(S.decoder == DEC_CW && S.cw_deep, "CW again: CW-DEEP");
        ui_draw(); ppm("main_cwdeep");
        DECSCR(); ppm("decoders_cwdeep"); DECB(2);
        CHECK(S.decoder == DEC_RTTY && S.cw_deep, "RTTY keeps the CW variant");
        DECSCR(); DECB(1);
        CHECK(S.decoder == DEC_CW && S.cw_deep, "CW from another decoder: CW-DEEP as last");
        DECSCR(); DECB(1);
        CHECK(S.decoder == DEC_CW && !S.cw_deep, "and back to CW");
        S.rtty_deep = 0;
        DECSCR(); DECB(2);
        CHECK(S.decoder == DEC_RTTY && !S.rtty_deep, "RTTY selects classic RTTY");
        DECSCR(); DECB(2);
        CHECK(S.decoder == DEC_RTTY && S.rtty_deep, "RTTY again: RTTY-DEEP");
        DECSCR(); ppm("decoders_rttydeep"); DECB(1);
        CHECK(S.decoder == DEC_CW && S.rtty_deep && !S.cw_deep, "CW keeps the RTTY variant");
        DECSCR(); DECB(2);
        CHECK(S.decoder == DEC_RTTY && S.rtty_deep, "RTTY from another decoder: RTTY-DEEP as last");
        DECSCR(); DECB(2);
        CHECK(S.decoder == DEC_RTTY && !S.rtty_deep, "and back to RTTY");
    }
    #undef DECSCR
    S.decoder = DEC_FT4;
    {   /* AM: first tap selects AM (broadcast preset), taps in AM swap the presets */
        NAV(1); MODEB(2); CHECK(S.mode == DM_AM && S.am_bc == 1 && S.bw_hi[DM_AM] == AM_BC_HI && !ui_in_menu(),
                                "AM: AM BC (0..6000), back to the main screen");
        NAV(1); MODEB(2); CHECK(S.mode == DM_AM && S.am_bc == 0 && S.bw_lo[DM_AM] == AM_HAM_LO && S.bw_hi[DM_AM] == AM_HAM_HI,
                                "AM again: amateur AM (100..3000)");
        NAV(1); MODEB(2); CHECK(S.am_bc == 1 && S.bw_hi[DM_AM] == AM_BC_HI, "AM again: back to AM BC");
        NAV(1); ppm("mode_ambc");
        ui_knob_button(2, UIB_SHORT); CHECK(!ui_in_menu(), "knob press leaves a screen");
        ui_full_redraw(); ppm("main_ambc");
        S.mode = DM_WFM;
    }
    {   /* SAM: the first tap selects SAM (both sidebands), taps in SAM step SAM-U, SAM-L, SAM */
        CHECK(S.sam_sb == 0, "SAM default: both sidebands (%d)", S.sam_sb);
        NAV(1); MODEB(3); CHECK(S.mode == DM_SAM && S.sam_sb == 0 && !ui_in_menu(), "SAM: both sidebands, back to the main screen");
        NAV(1); MODEB(3); CHECK(S.mode == DM_SAM && S.sam_sb == 1, "SAM again: SAM-U (%d)", S.sam_sb);
        NAV(1); ppm("mode_samu");
        ui_knob_button(2, UIB_SHORT); ui_full_redraw(); ppm("main_samu");
        NAV(1); MODEB(3); CHECK(S.sam_sb == 2, "SAM again: SAM-L (%d)", S.sam_sb);
        NAV(1); MODEB(3); CHECK(S.sam_sb == 0, "SAM again: both sidebands (%d)", S.sam_sb);
        NAV(1); MODEB(0); NAV(1); MODEB(3); CHECK(S.mode == DM_SAM && S.sam_sb == 0, "SAM from USB keeps the sideband (%d)", S.sam_sb);
        S.mode = DM_WFM;
    }
    NAV(0); CHECK(ui_in_menu(), "BAND opens"); ppm("band");
    tapxy(52 + 1 * 125 + 61, 79); ppm("band_bc");
    tapxy(GBX(0), BANDC(0)); CHECK(S.freq_hz == 774000u && S.mode == DM_AM && !ui_in_menu(), "broadcast MW: 774 kHz AM (%lu)", (unsigned long)S.freq_hz);
    NAV(0); CHECK(ui_in_menu(), "BAND opens on the broadcast tab"); tapxy(52 + 61, 79); tapxy(GBX(1), BANDC(5));
    CHECK(S.freq_hz == 14080000u && S.mode == DM_USB, "20 m with FT4 on: the FT4 frequency 14.080 USB (%lu)", (unsigned long)S.freq_hz);
    {   uint8_t d0 = S.decoder;
        S.decoder = DEC_WSPR; NAV(0); tapxy(GBX(3), BANDC(3));
        CHECK(S.freq_hz == 7038600u && S.mode == DM_USB, "40 m with WSPR on: 7.0386 USB (%lu)", (unsigned long)S.freq_hz);
        S.decoder = DEC_OFF; NAV(0); tapxy(GBX(1), BANDC(5));
        CHECK(S.freq_hz == 14200000u && S.mode == DM_USB, "20 m, no decoder: 14.200 USB (%lu)", (unsigned long)S.freq_hz);
        S.decoder = d0; }
    NAV(0); tapxy(52 + 2 * 125 + 61, 79); ppm("band_mem");
    ui_action_t a = holdxy(GBX(2), BANDC(2));
    CHECK(a.kind == UIA_SAVE_MEM && a.arg == 2, "long press saves M3 (%d %ld)", a.kind, (long)a.arg);
    for (int i = 0; i < 3; ++i) tapxy(52 + 2 * 125 + 61, 79);   /* MEMORIES again x3: page 4 */
    ppm("band_mem4");
    a = holdxy(GBX(3), BANDC(15));
    CHECK(a.kind == UIA_SAVE_MEM && a.arg == 63, "page 4, last cell: M64 (%d %ld)", a.kind, (long)a.arg);
    tapxy(52 + 2 * 125 + 61, 79);                                /* and on round to page 1 */
    a = holdxy(GBX(0), BANDC(0)); CHECK(a.kind == UIA_SAVE_MEM && a.arg == 0, "page 1 again: M1 (%ld)", (long)a.arg);
    ui_encoders(1, 0); ui_draw(); ppm("band_mem2");
    NAV(0);
    {   /* a tap on a stored memory recalls it and returns to the main screen */
        uint8_t u = settings_mem(&S, 2)->used; settings_mem(&S, 2)->used = 1;
        NAV(0); tapxy(52 + 2 * 125 + 61, 79);
        a = tapxy(GBX(2), BANDC(2));
        CHECK(a.kind == UIA_RECALL_MEM && a.arg == 2 && !ui_in_menu(), "tap recalls M3, back to the main screen");
        settings_mem(&S, 2)->used = u;
    }
    a = NAVHOLD(0); CHECK(a.kind == UIA_NONE, "long BAND does nothing");
    if (ui_in_menu()) NAV(0);
    {   /* a long press on MENU steps to the next theme (wraps), on DSP noise reduction; no screen opens */
        const uint8_t t0 = S.theme, n0 = S.nr_on; ui_take_haptic();
        NAVHOLD(5); CHECK(S.theme == (t0 + 1) % UI_NTHEMES && !ui_in_menu() && ui_take_haptic(), "long MENU: next theme (%d)", S.theme);
        for (int k = 1; k < UI_NTHEMES; ++k) NAVHOLD(5);
        CHECK(S.theme == t0 && !ui_in_menu(), "long MENU %d times: back to the first theme (%d)", UI_NTHEMES, S.theme);
        NAVHOLD(3); CHECK(S.nr_on == !n0 && !ui_in_menu(), "long DSP: NR (%d)", S.nr_on);
        NAVHOLD(3); CHECK(S.nr_on == n0, "long DSP again");
        NAV(5); CHECK(S.theme == t0 && ui_in_menu(), "a tap still opens MENU"); NAV(5);
    }
    {   /* each theme draws the whole screen in its own colours: its ground fills most of it, and
         * no pixel keeps Dark teal's ground or rails (a colour left hard-coded would) */
        const uint8_t t0 = S.theme;
        for (int k = 0; k < UI_NTHEMES; ++k) {
            S.theme = (uint8_t)k; ui_draw(); ui_draw();
            char nm[24]; snprintf(nm, sizeof nm, "theme%d", k); ppm(nm);
            long own = 0, old = 0;
            for (int y = 0; y < LCD_H; ++y)
                for (int x = 0; x < LCD_W; ++x) {
                    const uint32_t c = (uint32_t)fb[y][x][0] << 16 | fb[y][x][1] << 8 | fb[y][x][2];
                    if (c == THEMES[k].bg) own++;
                    if (k && (c == THEMES[0].bg || c == THEMES[0].surf)) old++;
                }
            CHECK(own > 20000, "%s: its ground on %ld pixels", THEMEN[k], own);
            CHECK(old == 0, "%s: %ld pixels in Dark teal's ground or rails", THEMEN[k], old);
        }
        NAV(5); CAT(MENU_DISPLAY); S.theme = 2; ui_draw(); ui_draw(); ppm("theme2_menu_display");
        NAV(5); S.theme = t0; ui_draw(); ui_draw();
    }
    /* MENU > System > Set clock: the CLOCK screen; arrows above / below each field */
    NAV(5); CAT(MENU_SYSTEM);
    ROWT(0); CHECK(ui_in_menu(), "Set clock opens the CLOCK screen"); ppm("clock");
    for (int i = 0; i < 3; ++i) tapxy(100, F_UP);                        /* hours up x3: 04 -> 07 */
    tapxy(196, F_DN);                                                     /* minutes down: 15 -> 14 */
    ui_encoders(0, 1);                                                    /* knob on minutes: back to 15 */
    for (int i = 0; i < 10; ++i) tapxy(292, F_DN);                        /* seconds down x10: 09 -> 59 (wraps) */
    ui_take_haptic();
    a = tapxy(SET_X, SET_Y);
    CHECK(a.kind == UIA_SET_CLOCK && a.arg == 7 * 3600 + 15 * 60 + 59, "clock set action (%ld)", (long)a.arg);
    CHECK(ui_in_menu() && ui_take_haptic(), "Set returns to MENU (a button: haptic)");
    ROWT(0); a = tapxy(SET_X, BACK_Y); CHECK(a.kind == UIA_NONE && ui_in_menu(), "Back");
    /* MENU > Input (issue #23): touch filter, calibration, Haptic, both knobs' reverse and
     * Knob detents, 6 rows: one page, no "More". System keeps 5 */
    CAT(MENU_INPUT); ui_draw(); ppm("menu_input");
    /* MENU > Input > Haptic (row 2): a tap steps Off -> Audio -> Flash -> Both -> Off */
    CHECK(S.haptic == HAPTIC_OFF, "Haptic default off");
    static const uint8_t HS[] = { HAPTIC_AUDIO, HAPTIC_FLASH, HAPTIC_BOTH, HAPTIC_OFF };
    for (int i = 0; i < 4; ++i) { ROWT(2); CHECK(S.haptic == HS[i], "Haptic step %d: %d", i, S.haptic); }
    {   /* the knobs' reverse (default on: the owner's radio) toggles from its new rows */
        const uint8_t r1 = S.enc1_rev, r2 = S.enc2_rev;
        ROWT(3); CHECK(S.enc1_rev == !r1 && S.enc2_rev == r2, "Input row 3: Knob 1 reverse"); ROWT(3);
        ROWT(4); CHECK(S.enc2_rev == !r2 && S.enc1_rev == r1, "Input row 4: Knob 2 reverse"); ROWT(4);
    }
    CHECK(S.enc_full == 0, "Knob detents: Half cycle by default");
    ROWT(5); CHECK(S.enc_full == 1, "Knob detents tap: Full cycle (%d)", S.enc_full);
    ui_draw(); ppm("menu_input_full");
    ROWT(5); CHECK(S.enc_full == 0, "Knob detents tap: Half cycle again (%d)", S.enc_full);
    CAT(MENU_SYSTEM);
    /* MENU > System > Audio output: a tap steps Headphones -> Speaker -> Both -> Headphones */
    {
        uint8_t o0 = S.out;
        for (int i = 1; i <= 3; ++i) { ROWT(2); CHECK(S.out == (o0 + i) % 3, "Audio output tap %d: %d", i, S.out); }
        while (S.out != OUT_BOTH) ROWT(2);
        ui_draw(); ppm("menu_system_out");
        while (S.out != o0) ROWT(2);
    }
    ui_take_haptic(); tapxy(280, 317);                                    /* below the last row */
    CHECK(!ui_take_haptic(), "no haptic for a tap on nothing");
    ROWT(1); CHECK(ui_take_haptic(), "haptic for a row");
    ROWT(1);                                                              /* Battery back */
    ppm("menu_system");
    /* MENU > Radio > LNA gain reduction: a tap steps Off -> On -> Auto -> Off */
    CAT(MENU_RADIO);
    {
        uint8_t l0 = S.lna_gr;
        for (int i = 1; i <= 3; ++i) { ROWT(4); CHECK(S.lna_gr == (l0 + i) % 3, "LNA GR tap %d: %d", i, S.lna_gr); }
        while (S.lna_gr != 2) ROWT(4);
        ppm("menu_lna_auto");
        while (S.lna_gr != l0) ROWT(4);
    }
    /* MENU > System > HW status: a screen the application fills; a tap goes back */
    CAT(MENU_SYSTEM);
    {
        static ui_hw_t hw;
        const char *const LV[2][UI_HW_ROWS] = {
            { "Firmware 63734ba", "MCU      STM32H743 rev V", "CPU      480 MHz", "Flash    2048 KB", "SRAM     1 MB",
              "Tuner    MSI001", "Codec    NAU88C22", "Display  ILI9488, FT6336U", "Ref osc  TCXO 22 MHz" },
            { "DSP load 29.5 %", "Heap     1 of 346 KB", "Stack    4.8 of 16.7 KB", "FW size  821 of 1024 KB", "I/Q      160 kHz, 78/s",
              "Audio    0 underruns", "Battery  4.10 V, 92 %", "USB      audio on", "Uptime   1h 02m 03s" } };
        for (int c = 0; c < 2; ++c) for (int r = 0; r < UI_HW_ROWS; ++r) snprintf(hw.line[c][r], sizeof hw.line[c][r], "%s", LV[c][r]);
        ui_hw_attach(&hw);
        CHECK(!ui_hw_shown(), "HW status not on show in MENU");
        ROWT(4);
        CHECK(ui_hw_shown() && ui_in_menu(), "HW status row (System row 4) opens its screen");
        ui_hw_updated(); ui_draw();
        ppm("hw_status");
        snprintf(hw.line[1][0], sizeof hw.line[1][0], "DSP load 31.0 %%"); ui_hw_updated(); ui_draw();
        tapxy(240, 180);
        CHECK(!ui_hw_shown() && ui_in_menu(), "a tap goes back to MENU");
        ui_hw_attach(NULL);
    }
    /* MENU > Decoders > My locator: the GRID screen; six characters with arrows above / below */
    CAT(MENU_DECODERS);
    {
        #define GX(f) (56 + (f) * 44 + ((f) / 2) * 8 + 20)
        #define GRIDSCR() ROWT(5)                                        /* My locator: after ISM channel */
        char keep[sizeof S.qth]; memcpy(keep, S.qth, sizeof keep);
        snprintf(S.qth, sizeof S.qth, "QF22");
        GRIDSCR(); CHECK(ui_in_menu(), "My locator opens the GRID screen");
        for (int i = 0; i < 10; ++i) tapxy(GX(5), F_DN);                 /* QF22ll: l -> b */
        tapxy(GX(0), F_UP); tapxy(GX(0), F_UP);                          /* Q -> R -> A (wraps) */
        tapxy(GX(0), F_VAL); ui_encoders(0, -1); ui_encoders(0, -1);     /* knob on it: A -> R -> Q */
        ppm("grid");
        ui_take_haptic();
        ui_action_t g = tapxy(SET_X, SET_Y);
        CHECK(g.kind == UIA_SET_GRID && !strcmp(S.qth, "QF22lb"), "grid set QF22lb (%d '%s')", g.kind, S.qth);
        CHECK(ui_in_menu() && ui_take_haptic(), "Set returns to MENU");
        snprintf(S.qth, sizeof S.qth, "QF22lb12");                       /* 8 characters, same six: kept */
        GRIDSCR(); g = tapxy(SET_X, SET_Y);
        CHECK(g.kind == UIA_SET_GRID && !strcmp(S.qth, "QF22lb12"), "8-character locator kept ('%s')", S.qth);
        GRIDSCR(); tapxy(GX(2), F_UP); tapxy(GX(4), F_DN); g = tapxy(SET_X, SET_Y);
        CHECK(!strcmp(S.qth, "QF32kb"), "square and subsquare step ('%s')", S.qth);
        GRIDSCR(); tapxy(GX(3), F_UP); g = tapxy(SET_X, BACK_Y);
        CHECK(g.kind == UIA_NONE && ui_in_menu() && !strcmp(S.qth, "QF32kb"), "Back leaves the grid ('%s')", S.qth);
        S.qth[0] = 0;
        GRIDSCR(); tapxy(GX(1), F_DN); g = tapxy(SET_X, SET_Y);
        CHECK(!strcmp(S.qth, "AR00aa"), "unset starts at AA00aa ('%s')", S.qth);
        memcpy(S.qth, keep, sizeof keep);
        #undef GX
        #undef GRIDSCR
    }
    {   /* MENU > Credits: text, no rows; taps and the knobs change nothing but the volume */
        CAT(MENU_CREDITS); ppm("credits");
        settings_t before = S;
        ROWT(0); ROWT(3); ui_encoders(2, 0);
        CHECK(!memcmp(&before, &S, sizeof S) && ui_in_menu(), "Credits: taps and the tuning knob change nothing");
        ppm("credits_scroll2");
        static uint8_t top[LCD_H][LCD_W][3]; ui_encoders(-50, 0); memcpy(top, fb, sizeof fb);
        ui_encoders(50, 0); ppm("credits_end");
        int diff = 0; for (int y = 66; y < 318; ++y) for (int x = 148; x < 424; ++x) diff += memcmp(top[y][x], fb[y][x], 3) != 0;
        CHECK(diff > 500, "the tuning knob scrolls the credits (%d px changed)", diff);
        ui_encoders(1, 0); memcpy(top, fb, sizeof fb); ui_encoders(1, 0); diff = 0;
        for (int y = 0; y < LCD_H; ++y) for (int x = 0; x < LCD_W; ++x) diff += memcmp(top[y][x], fb[y][x], 3) != 0;
        CHECK(diff == 0, "scrolling stops at the end (%d)", diff);
        ui_encoders(0, 1); CHECK(S.volume == before.volume + 1, "Credits: the volume knob is the volume");
        S.volume = before.volume; CAT(MENU_RADIO);
    }
    ui_knob_button(1, UIB_SHORT); CHECK(!ui_in_menu(), "knob press: main screen");

    /* frequency keypad: 14.074 MHz */
    tapxy(120, 20); CHECK(ui_in_menu(), "keypad opens"); ppm("keypad");
    int seq[] = { 0, 4, 12, 13, 8, 4, 3 };               /* "1","4",".","0","7","4","MHz" */
    for (unsigned i = 0; i < sizeof seq / sizeof seq[0]; ++i) KEY(seq[i]);
    CHECK(S.freq_hz == 14074000u, "keypad 14.074 MHz (%lu)", (unsigned long)S.freq_hz);
    CHECK(!ui_in_menu(), "keypad closes");
    {   /* VLF by keypad (issue #26): 17.2 kHz (SAQ Grimeton) is taken, 9 kHz is not */
        int saq[] = { 0, 8, 12, 1, 7 };                  /* "1","7",".","2","kHz" */
        tapxy(120, 20); for (unsigned i = 0; i < sizeof saq / sizeof saq[0]; ++i) KEY(saq[i]);
        CHECK(S.freq_hz == 17200u, "keypad 17.2 kHz (%lu)", (unsigned long)S.freq_hz);
        int nine[] = { 10, 7 };                          /* "9","kHz" */
        tapxy(120, 20); for (unsigned i = 0; i < sizeof nine / sizeof nine[0]; ++i) KEY(nine[i]);
        CHECK(S.freq_hz == 17200u, "keypad 9 kHz: below the floor, ignored (%lu)", (unsigned long)S.freq_hz);
        ui_draw(); ppm("vlf_17k2");
        S.freq_hz = 14074000u;
    }

    /* encoders on the main screen */
    uint32_t f0 = S.freq_hz; S.step_i = 1;
    ui_encoders(3, 0); CHECK(S.freq_hz == f0 + 3000u, "tune 3 detents x10 accel at 100 Hz (%lu)", (unsigned long)S.freq_hz);
    ui_encoders(0, -5); CHECK(S.volume == 0x30 - 5, "volume");
    {   /* browser wheel over a frequency digit: "14.077" in font_big (20 px) from x 56, ".000" in font_med (12 px) */
        uint32_t keep = S.freq_hz;
        S.freq_hz = 14077000u;
        ui_wheel_at(166, 20, 2);  CHECK(S.freq_hz == 14079000u, "wheel on the kHz digit (%lu)", (unsigned long)S.freq_hz);
        ui_wheel_at(218, 30, -3); CHECK(S.freq_hz == 14078997u, "wheel on the Hz digit, borrows (%lu)", (unsigned long)S.freq_hz);
        ui_wheel_at(66, 30, -1);  CHECK(S.freq_hz == 4078997u, "wheel on the 10 MHz digit (%lu)", (unsigned long)S.freq_hz);
        S.freq_hz = 14077000u; S.step_i = 1;
        ui_wheel_at(106, 20, 1);  CHECK(S.freq_hz == 14077100u, "wheel on the dot tunes at the step (%lu)", (unsigned long)S.freq_hz);
        ui_wheel_at(200, 200, 1); CHECK(S.freq_hz == 14077200u, "wheel off the digits tunes (%lu)", (unsigned long)S.freq_hz);
        S.freq_hz = 1234567890u;                        /* "1234.567" + ".89": 10 Hz last digit */
        ui_wheel_at(56 + 8 * 20 + 12 + 18, 30, 1); CHECK(S.freq_hz == 1234567900u, "wheel on the last digit above 1 GHz steps 10 Hz (%lu)", (unsigned long)S.freq_hz);
        S.freq_hz = 60000u;                             /* "0.060": the 10 kHz digit at x 116..135 */
        ui_wheel_at(126, 30, -1); CHECK(S.freq_hz == 50000u, "wheel goes below 60 kHz (%lu)", (unsigned long)S.freq_hz);
        ui_wheel_at(126, 30, -5); CHECK(S.freq_hz == 10000u, "wheel clamps at 10 kHz, not 50 (issue #26) (%lu)", (unsigned long)S.freq_hz);
        S.freq_hz = 17200u; S.step_i = 3;               /* 1 kHz steps */
        ui_wheel_at(200, 200, -9); CHECK(S.freq_hz == 10000u, "tuning steps clamp at 10 kHz (%lu)", (unsigned long)S.freq_hz);
        S.freq_hz = keep;
    }
    /* header: a tap on the S-meter swaps the bar and the dial (after PR2RG, issue #25; MENU > Radio
     * is on the rail), the mode chip opens MODE, the filter chip FILTER */
    {
        #define SPX(x, y) ((uint32_t)fb[y][x][0] << 16 | fb[y][x][1] << 8 | fb[y][x][2])
        #define NEAR(x, y, c) (abs(fb[y][x][0] - (int)((c) >> 16 & 255)) + abs(fb[y][x][1] - (int)((c) >> 8 & 255)) + abs(fb[y][x][2] - (int)((c) & 255)) < 90)
        /* the SNR's place on the chip row (x 344..427) and the dial's window (x 264..427, y 0..44) */
        #define COUNT(x0, x1, y0, y1, cond) ({ int n_ = 0; for (int y_ = (y0); y_ <= (y1); ++y_) for (int x_ = (x0); x_ <= (x1); ++x_) { const int x = x_, y = y_; n_ += (cond); } n_; })
        const theme_t *th = &THEMES[S.theme];
        settings_t d0; settings_defaults(&d0);
        CHECK(d0.smeter_dial == 0 && S.smeter_dial == 0, "S-meter: the bar by default (older records hold 0)");
        ST.smeter_dbm = -60; ST.snr_db = 12; ui_full_redraw(); ui_draw();
        const int snr_bar = COUNT(344, 427, 46, 61, SPX(x, y) != th->bg);
        CHECK(snr_bar > 20, "bar: the SNR is shown (%d pixels)", snr_bar);
        tapxy(340, 20); CHECK(S.smeter_dial == 1 && !ui_in_menu(), "S-meter tap: the dial (%d)", S.smeter_dial);
        ppm("smeter_dial");
        /* the readings where the bar has them (S from x 266, dBm to x 420, y 2..19); the
         * chip row's SNR place stays empty, also when the SNR changes or after a full redraw */
        #define CORNERS() (COUNT(264, 311, 2, 19, SPX(x, y) != th->bg) + COUNT(346, 427, 2, 19, SPX(x, y) != th->bg))
        static uint8_t cor_snap[20][164][3];
        for (int y = 0; y < 20; ++y) memcpy(cor_snap[y], fb[y][264], sizeof cor_snap[y]);
        CHECK(COUNT(264, 311, 2, 19, SPX(x, y) != th->bg) > 20 && COUNT(346, 427, 2, 19, SPX(x, y) != th->bg) > 30,
              "dial: S reading and dBm where the bar has them (%d pixels)", CORNERS());
        CHECK(COUNT(264, 427, 0, 19, SPX(x, y) == th->smeter || SPX(x, y) == th->amber) <= COUNT(264, 427, 2, 19, SPX(x, y) == th->amber),
              "dial: the arc stays under the readings (rows 0..19 hold only the amber over-S9 text)");
        /* the dial reaches into the chip row where the SNR was: a change of SNR changes nothing */
        static uint8_t snr_snap[16][84][3];
        for (int y = 0; y < 16; ++y) memcpy(snr_snap[y], fb[46 + y][344], sizeof snr_snap[y]);
        ST.snr_db = 20; ST.now_ms += 50; ui_draw(); ui_full_redraw(); ui_draw();
        int snr_same = 1;
        for (int y = 0; y < 16; ++y) snr_same &= memcmp(snr_snap[y], fb[46 + y][344], sizeof snr_snap[y]) == 0;
        CHECK(snr_same, "dial: no SNR (a change of it, and a full redraw, change nothing there)");
        CHECK(CORNERS() > 50, "dial: the readings back after a full redraw (%d)", CORNERS());
        ST.smeter_dbm = -100; ST.now_ms += 50; ui_draw();
        int same = 1;
        for (int y = 0; y < 20; ++y) same &= memcmp(cor_snap[y], fb[y][264], sizeof cor_snap[y]) == 0;
        CHECK(!same, "dial: the readings follow the signal");
        ST.smeter_dbm = -60; ST.now_ms += 50; ui_draw();
        /* the theme's colours: the arc in the bar's colour to S9 and amber above */
        for (int t = 0; t < UI_NTHEMES; ++t) {
            const uint8_t keep_t = S.theme; S.theme = (uint8_t)t; ST.now_ms += 50; ui_draw();
            const theme_t *tt = &THEMES[t];
            const int lo = COUNT(264, 427, 0, 44, SPX(x, y) == tt->smeter), hi = COUNT(264, 427, 0, 44, SPX(x, y) == tt->amber);
            const int bg = COUNT(264, 427, 0, 3, SPX(x, y) == tt->bg);
            CHECK(lo > 40 && hi > 40 && bg > 300, "dial in theme %d: arc %d below S9, %d above, ground %d", t, lo, hi, bg);
            if (t == 3) ppm("smeter_dial_light");
            S.theme = keep_t;
        }
        ST.now_ms += 50; ui_draw();
        /* the needle at S6 (-90 dBm): S0..S9 take 47 % of the arc (-81..+81 deg of an ellipse with
         * Rx 82, Ry 36); pivot (346, 56) */
        ST.smeter_dbm = -90;
        for (int k = 0; k < 40; ++k) { ST.now_ms += 50; ui_draw(); }
        {
            /* the needle's pixels: those that change when it moves away (S9+50); their middle
             * on row 40 is where the ellipse puts it */
            const int y = 40; const float an = -1.414f + (37.0f / 54.0f * 0.47f) * 2.828f;
            const int xe = 346 + (int)lroundf((56 - y) * (82.0f * sinf(an)) / (36.0f * cosf(an)));
            static uint8_t at[164][3];
            memcpy(at, fb[y][264], sizeof at);
            ST.smeter_dbm = -23; for (int k = 0; k < 40; ++k) { ST.now_ms += 50; ui_draw(); }
            int n = 0, sx = 0;
            for (int x = xe - 12; x <= xe + 12; ++x) if (memcmp(at[x - 264], fb[y][x], 3)) { n++; sx += x; }
            const float mid = n ? (float)sx / (float)n : 0.0f;
            CHECK(n >= 3 && n <= 16 && fabsf(mid - (float)xe) <= 1.5f, "the dial needle at S6 is at x %d (%d pixels, middle %.1f)", xe, n, (double)mid);
            ST.smeter_dbm = -90; for (int k = 0; k < 40; ++k) { ST.now_ms += 50; ui_draw(); }
        }
        ppm("smeter_dial_90");
        /* needle-only redraws: from S9+40 down to S2 and back up, then settled: the window is the
         * same as a full redraw (the old needle fully wiped), and a small move sends few pixels */
        static uint8_t snap[42][164][3];
        const float path[] = { -33, -115, -90, -88 };
        long moved_px = 0; int moved_frames = 0;
        for (unsigned i = 0; i < sizeof path / sizeof path[0]; ++i) {
            ST.smeter_dbm = path[i];
            if (i == 3) g_needle_px = 0;
            for (int k = 0; k < 60; ++k) {
                const long before = g_needle_px; ST.now_ms += 50; ui_draw();
                if (i == 3 && g_needle_px > before) moved_frames++;
            }
            if (i == 3) moved_px = g_needle_px;
        }
        for (int y = 0; y < 42; ++y) memcpy(snap[y], fb[20 + y][264], sizeof snap[y]);
        g_dial_px = 0; ui_full_redraw(); ui_draw();
        const long full_px = g_dial_px;
        int diff = 0;
        for (int y = 0; y < 42; ++y) diff += memcmp(snap[y], fb[20 + y][264], sizeof snap[y]) != 0;
        CHECK(diff == 0, "dial: needle-only redraws leave the same picture as a full one (%d rows differ)", diff);
        /* a full redraw: the screen's ground fill and the whole dial window (164 x 42, rows 20..61) */
        printf("dial: a full redraw sends %ld pixels; -90 to -88 dBm: %ld pixels in %d frames\n", full_px, moved_px, moved_frames);
        CHECK(full_px == 2 * 164 * 42, "dial: a full redraw sends the ground and the window once (%ld)", full_px);
        CHECK(moved_frames > 0 && moved_px / moved_frames < 164 * 42 / 5, "dial: a small move sends under a fifth of the window a frame (%ld in %d)", moved_px, moved_frames);
        /* held still: nothing sent */
        g_dial_px = 0; for (int k = 0; k < 10; ++k) { ST.now_ms += 50; ui_draw(); }
        CHECK(g_dial_px == 0, "dial: a steady signal sends nothing (%ld)", g_dial_px);
        /* chips: with the dial they end at x 262 (it reaches into the chip row); with the bar they
         * go on to x 343. Many chips on to fill the row: x 264..343 of the chip row is the same as
         * with few chips under the dial, and differs under the bar. */
        {
            #define CHIPROW(buf) for (int y = 0; y < 16; ++y) memcpy(buf[y], fb[46 + y][264], sizeof buf[y])
            #define SAMEROW(buf) ({ int s_ = 1; for (int y = 0; y < 16; ++y) s_ &= memcmp(buf[y], fb[46 + y][264], sizeof buf[y]) == 0; s_; })
            static uint8_t few[16][80][3];
            const uint8_t k_nb = S.nb_on, k_pre = S.preamp, k_att = S.att_db, k_notch = S.notch_on;
            S.nb_on = 0; S.preamp = 0; S.att_db = 0; S.notch_on = 0; ST.now_ms += 50; ui_draw(); CHIPROW(few);
            S.nb_on = 1; S.preamp = 1; S.att_db = 7; S.notch_on = 1; ST.now_ms += 50; ui_draw();
            CHECK(SAMEROW(few), "dial: chips end before the dial (x 264..343 as with few chips)");
            ppm("smeter_dial_chips");
            /* a tap on the dial's part of the chip row swaps to the bar; the chips come back */
            tapxy(400, 55); CHECK(S.smeter_dial == 0 && !ui_in_menu(), "a tap on the dial in the chip row: the bar (%d)", S.smeter_dial);
            S.nb_on = 0; S.preamp = 0; S.att_db = 0; S.notch_on = 0; ST.now_ms += 50; ui_draw(); CHIPROW(few);
            S.nb_on = 1; S.preamp = 1; S.att_db = 7; S.notch_on = 1; ST.now_ms += 50; ui_draw();
            CHECK(!SAMEROW(few), "bar: the chips go on past x 262 again");
            S.nb_on = k_nb; S.preamp = k_pre; S.att_db = k_att; S.notch_on = k_notch; ST.now_ms += 50; ui_draw();
            tapxy(340, 20); CHECK(S.smeter_dial == 1, "S-meter tap: the dial again (%d)", S.smeter_dial);
        }
        tapxy(340, 20); CHECK(S.smeter_dial == 0 && !ui_in_menu(), "S-meter tap again: the bar (%d)", S.smeter_dial);
        CHECK(COUNT(344, 427, 46, 61, SPX(x, y) != th->bg) > 20, "bar again: the SNR is back");
        ppm("smeter_bar");
        /* peak hold: the highest level stays 1.2 s, then falls a segment (114 dB / 22) every 60 ms;
         * the bar marks that segment, the dial a short tick on the arc */
        {
            const uint32_t pkc = th->smeter == th->fg ? th->amber : th->fg;
            ST.smeter_dbm = -60; ST.snr_db = 12;
            for (int k = 0; k < 12; ++k) { ST.now_ms += 50; ui_draw(); }
            ST.smeter_dbm = -100; ST.now_ms += 50; ui_draw();                  /* lit 5, peak 13: marker at segment 12 */
            int n = COUNT(266, 419, 22, 27, SPX(x, y) == pkc);
            CHECK(n == 36, "bar peak hold: the marker sits at the held peak (-60 dBm; %d pixels)", n);
            ppm("smeter_bar_peak");
            for (int k = 0; k < 19; ++k) { ST.now_ms += 50; ui_draw(); }      /* 1.0 s after the drop */
            n = COUNT(266, 419, 22, 27, SPX(x, y) == pkc);
            CHECK(n == 36, "bar peak hold: still held after 1.0 s (%d pixels)", n);
            for (int k = 0; k < 5; ++k) { ST.now_ms += 50; ui_draw(); }       /* 1.25 s: one step down */
            n = COUNT(266, 419, 22, 27, SPX(x, y) == pkc);
            CHECK(n == 36 && SPX(266 + 11 * 7 + 3, 24) == pkc && SPX(266 + 12 * 7 + 3, 24) != pkc,
                  "bar peak hold: after 1.2 s it falls one segment (%d pixels)", n);
            for (int k = 0; k < 30; ++k) { ST.now_ms += 50; ui_draw(); }      /* back at the signal */
            n = COUNT(266, 419, 22, 27, SPX(x, y) == pkc);
            CHECK(n == 0, "bar peak hold: no marker once the peak has fallen to the signal (%d pixels)", n);
            /* the fall follows the time, not the frames: 0.6 s after the hold, 10 steps of 5.2 dB
             * (-60 to -111.8 dBm: segment 2); one step a 50 ms frame gave 6 (-91.1: segment 6) */
            ST.smeter_dbm = -60;
            for (int k = 0; k < 12; ++k) { ST.now_ms += 50; ui_draw(); }
            ST.smeter_dbm = -125;
            for (int k = 0; k < 36; ++k) { ST.now_ms += 50; ui_draw(); }      /* 1.8 s after the peak */
            CHECK(SPX(266 + 2 * 7 + 3, 24) == pkc && SPX(266 + 6 * 7 + 3, 24) != pkc,
                  "bar peak hold: falls 60 ms a step whatever the frame rate");
            for (int k = 0; k < 30; ++k) { ST.now_ms += 50; ui_draw(); }

            ST.smeter_dbm = -90; ST.now_ms += 50; ui_draw();
            tapxy(340, 20); CHECK(S.smeter_dial == 1, "peak hold: the dial again (%d)", S.smeter_dial);
            ST.smeter_dbm = -47;
            for (int k = 0; k < 20; ++k) { ST.now_ms += 50; ui_draw(); }      /* needle and peak at -47 dBm */
            ST.smeter_dbm = -110; ST.now_ms += 50; ui_draw();
            /* the middle of the marker at -47 dBm, from the dial's geometry */
            const float pos = 0.47f + (-47.0f + 73.0f) / 60.0f * (1.0f - 0.47f);
            const float a = -1.414f + pos * 2.828f, ex = 82.0f * sinf(a), ey = -36.0f * cosf(a);
            const float l = sqrtf(ex * ex + ey * ey), sn = ex / l, cn = -ey / l, t = l - 2.0f - 5.5f;
            const int mx = 346 + (int)lroundf(t * sn), my = 56 + (int)lroundf(-t * cn);
            CHECK(SPX(mx, my) == pkc, "dial peak hold: the marker at the held peak (-47 dBm, %d,%d)", mx, my);
            ppm("smeter_dial_peak");
            for (int k = 0; k < 19; ++k) { ST.now_ms += 50; ui_draw(); }      /* 1.0 s after the drop */
            CHECK(SPX(mx, my) == pkc, "dial peak hold: still held after 1.0 s");
            static uint8_t psnap[42][164][3];
            for (int y = 0; y < 42; ++y) memcpy(psnap[y], fb[20 + y][264], sizeof psnap[y]);
            ui_full_redraw(); ui_draw();
            int pdiff = 0;
            for (int y = 0; y < 42; ++y) pdiff += memcmp(psnap[y], fb[20 + y][264], sizeof psnap[y]) != 0;
            CHECK(pdiff == 0, "dial peak hold: partial redraws with the marker match a full one (%d rows differ)", pdiff);
            for (int k = 0; k < 60; ++k) { ST.now_ms += 50; ui_draw(); }      /* fallen to the signal */
            CHECK(SPX(mx, my) != pkc, "dial peak hold: the marker is gone once the peak has fallen");
            tapxy(340, 20); CHECK(S.smeter_dial == 0, "peak hold: back to the bar (%d)", S.smeter_dial);
            ST.smeter_dbm = -90; ST.now_ms += 50; ui_draw();
        }
        ST.smeter_dbm = -90; ST.snr_db = 12;
    }
    NAV(5); CHECK(ui_in_menu(), "MENU on the rail"); NAV(5);
    tapxy(60, 54); CHECK(ui_in_menu(), "mode chip opens MODE"); ppm("mode_from_chip"); NAV(1);
    {   /* spectrum / waterfall: tap tunes to the nearest kHz; a 0.8 s hold on the left half
         * makes the view one width narrower, on the right half wider, stopping at 40 and 960
         * kHz; two fingers, one on each half, go to 160 kHz (no decoder: with FT8, FT4 or WSPR
         * a hold shows the spot map) */
        uint8_t dec0 = S.decoder; S.decoder = DEC_OFF; ui_draw();
        for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -140.0f;   /* no signal: the tap is not snapped (ui/spec_snap.c) */
        S.freq_hz = 14074000u; ST.centre_hz = 14074000u; ST.hz_per_col = 160000.0f / SPEC_W / 2;  /* 210.5 Hz */
        const int MID = 48 + SPEC_W / 2, YS = 120;
        uint8_t z0 = S.zoom;
        tapxy(MID + 10, YS);                               /* +2105 Hz -> 14.076 MHz */
        CHECK(S.freq_hz == 14076000u && S.zoom == z0, "spectrum tap tunes to the nearest kHz (%lu)", (unsigned long)S.freq_hz);
        tapxy(MID - 4, YS);                                /* -842 Hz -> 14.073 MHz */
        CHECK(S.freq_hz == 14073000u, "spectrum tap rounds to the nearest kHz (%lu)", (unsigned long)S.freq_hz);
        S.zoom = 1; uint32_t f1 = S.freq_hz;
        holdxy_ms(MID + 60, YS, 500);                      /* 0.5 s: not long yet -> a tap on release (+12.6 kHz) */
        CHECK(S.zoom == 1 && S.freq_hz == 14087000u, "0.5 s on the spectrum is a tap (zoom %d, %lu)", S.zoom, (unsigned long)S.freq_hz);
        S.freq_hz = f1;
        const int L = MID - 60, R = MID + 60;
        holdxy_ms(L, YS, 900);
        CHECK(S.zoom == 2 && S.freq_hz == f1, "0.8 s hold on the left: 80 kHz, no retune (zoom %d, %lu)", S.zoom, (unsigned long)S.freq_hz);
        holdxy_ms(L, YS, 900); CHECK(S.zoom == 4, "left again: 40 kHz");
        holdxy_ms(L, YS, 900); CHECK(S.zoom == ZOOM_N20 && S.freq_hz == f1, "left: 20 kHz, no retune (zoom %d)", S.zoom);
        {   /* the scale at 20 and 5 kHz (main.c sets the centre and Hz per column) */
            const uint32_t c0 = ST.centre_hz; const float h0 = ST.hz_per_col;
            ST.centre_hz = S.freq_hz; ST.hz_per_col = 20000.0f / SPEC_W; ui_full_redraw(); ui_draw(); ppm("zoom_20k");
            ST.hz_per_col = 5000.0f / SPEC_W; ui_full_redraw(); ui_draw(); ppm("zoom_5k");
            ST.centre_hz = c0; ST.hz_per_col = h0; ui_full_redraw(); ui_draw();
        }
        holdxy_ms(L, YS, 900); CHECK(S.zoom == ZOOM_N10, "left: 10 kHz");
        holdxy_ms(L, YS, 900); CHECK(S.zoom == ZOOM_N5, "left: 5 kHz");
        holdxy_ms(L, YS, 900); CHECK(S.zoom == ZOOM_N5 && S.freq_hz == f1, "left at 5 kHz: stays, no retune (zoom %d)", S.zoom);
        holdxy_ms(R, YS, 900); CHECK(S.zoom == ZOOM_N10, "right: 10 kHz");
        holdxy_ms(R, YS, 900); CHECK(S.zoom == ZOOM_N20, "right: 20 kHz");
        holdxy_ms(R, YS, 900); CHECK(S.zoom == 4, "right: 40 kHz");
        holdxy_ms(R, YS, 900); CHECK(S.zoom == 2, "right: 80 kHz");
        holdxy_ms(R, YS, 900); CHECK(S.zoom == 1, "right: 160 kHz");
        holdxy_ms(MID, YS, 900); CHECK(S.zoom == ZOOM_WIDE, "the middle column counts as right: 480 kHz");
        holdxy_ms(R, YS, 900); CHECK(S.zoom == ZOOM_WIDE2, "right: 960 kHz");
        holdxy_ms(R, YS, 900); CHECK(S.zoom == ZOOM_WIDE2 && S.freq_hz == f1, "right at 960 kHz: stays, no retune (zoom %d)", S.zoom);
        holdxy_ms(L, YS, 900); CHECK(S.zoom == ZOOM_WIDE, "left: 480 kHz");
        /* two fingers: the first lands, the second follows 100 ms later; 160 kHz at once,
         * and no tap or long press when they lift */
        S.zoom = ZOOM_WIDE2;
        ui_touch(L, YS, true); ST.now_ms += 100;
        ui_touch_second(true, R, YS + 30); ui_touch(L, YS, true);
        CHECK(S.zoom == 1, "two fingers, left and right: 160 kHz (zoom %d)", S.zoom);
        for (int i = 0; i < 20; ++i) { ST.now_ms += 50; ui_touch(L, YS, true); }
        ui_touch_second(false, 0, 0); ui_touch(L, YS, false); ui_draw();
        CHECK(S.zoom == 1 && S.freq_hz == f1, "held on and lifted: still 160 kHz, no retune (zoom %d, %lu)", S.zoom, (unsigned long)S.freq_hz);
        S.zoom = 4;
        ui_touch(R, YS, true); ui_touch_second(true, L, YS); ui_touch(R, YS, true);
        ui_touch_second(false, 0, 0); ui_touch(R, YS, false); ui_draw();
        CHECK(S.zoom == 1 && S.freq_hz == f1, "two fingers from 40 kHz: 160 kHz (zoom %d)", S.zoom);
        S.zoom = 4;
        ui_touch(L, YS, true); ui_touch_second(true, L - 30, YS); ui_touch(L, YS, true);
        for (int i = 0; i < 20; ++i) { ST.now_ms += 50; ui_touch(L, YS, true); }
        ui_touch_second(false, 0, 0); ui_touch(L, YS, false); ui_draw();
        CHECK(S.zoom == ZOOM_N20, "two fingers both on the left: no reset, the hold steps narrower once (zoom %d)", S.zoom);
        S.zoom = ZOOM_N5;
        ui_touch(R, YS, true); ui_touch_second(true, L, YS); ui_touch(R, YS, true);
        ui_touch_second(false, 0, 0); ui_touch(R, YS, false); ui_draw();
        CHECK(S.zoom == 1, "two fingers from 5 kHz: 160 kHz (zoom %d)", S.zoom);
        S.zoom = 1;
        S.decoder = dec0; ui_full_redraw(); ui_draw();
    }
    {   /* a tap lands on the signal under the finger (ui/spec_snap.c). 105 Hz a column (40 kHz
         * span); noise at -120 dB with a little ripple, signals drawn as peaks or plateaus. */
        uint8_t dec0 = S.decoder, m0 = S.mode; S.decoder = DEC_OFF; ui_draw();
        const int MID = 48 + SPEC_W / 2, YS = 120;
        const double HPC = 40000.0 / SPEC_W;
        ST.centre_hz = 9580000u; ST.hz_per_col = (float)HPC;
        #define NOISE() for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -120.0f + (float)((i * 7919) % 5) * 0.4f
        /* AM carrier at column MID+20.3 -> 9580000 + 20.3 * 105.26 = 9582137 Hz; a tap 3 columns off */
        NOISE();
        for (int i = 0; i < SPEC_W; ++i) { double d = i - (SPEC_W / 2 + 20.3); SP.avg_db[i] += (float)(40.0 * exp(-d * d / 0.8)); }
        S.mode = DM_AM; tapxy(MID + 23, YS);
        CHECK(S.freq_hz == 9582000u, "AM: a tap 3 columns off lands on the carrier, nearest kHz (%lu)", (unsigned long)S.freq_hz);
        /* nothing there: the old behaviour, nearest kHz to the finger */
        NOISE(); tapxy(MID - 30, YS);
        CHECK(S.freq_hz == (uint32_t)((9580000 - 30 * HPC) / 1000 + 0.5) * 1000u, "no signal: nearest kHz to the finger (%lu)", (unsigned long)S.freq_hz);
        /* CW tone at column MID+5.0 (9580526 Hz): the dial goes one pitch below it, nearest 10 Hz */
        NOISE(); SP.avg_db[SPEC_W / 2 + 5] = -95; SP.avg_db[SPEC_W / 2 + 4] = SP.avg_db[SPEC_W / 2 + 6] = -105;
        S.mode = DM_CW; tapxy(MID + 7, YS);
        int pitch = (S.bw_lo[DM_CW] + S.bw_hi[DM_CW]) / 2;
        uint32_t want = (uint32_t)((9580000 + 5 * HPC - pitch) / 10 + 0.5) * 10u;
        CHECK(S.freq_hz == want, "CW: the tone lands on the filter's pitch (%lu, want %lu)", (unsigned long)S.freq_hz, (unsigned long)want);
        /* two tones: the one nearer the finger, not the stronger one */
        SP.avg_db[SPEC_W / 2 + 1] = -80; SP.avg_db[SPEC_W / 2] = SP.avg_db[SPEC_W / 2 + 2] = -110;
        tapxy(MID + 6, YS);
        CHECK(S.freq_hz == want, "CW: the nearer tone, not the stronger (%lu)", (unsigned long)S.freq_hz);
        /* USB voice from column MID+10 to MID+33 (2.4 kHz): the dial goes below the low edge */
        NOISE(); for (int i = SPEC_W / 2 + 10; i <= SPEC_W / 2 + 33; ++i) SP.avg_db[i] = -100 + (i % 3 ? 0 : 3);
        S.mode = DM_USB; tapxy(MID + 20, YS);
        int low = S.bw_lo[DM_USB] > 300 ? S.bw_lo[DM_USB] : 300;
        want = (uint32_t)((9580000 + 9.5 * HPC - low) / 50 + 0.5) * 50u;
        CHECK(S.freq_hz == want, "USB: lands on the voice's low edge (%lu, want %lu)", (unsigned long)S.freq_hz, (unsigned long)want);
        S.mode = DM_LSB; tapxy(MID + 20, YS);
        low = S.bw_lo[DM_LSB] > 300 ? S.bw_lo[DM_LSB] : 300;
        want = (uint32_t)((9580000 + 33.5 * HPC + low) / 50 + 0.5) * 50u;
        CHECK(S.freq_hz == want, "LSB: lands on the voice's high edge (%lu, want %lu)", (unsigned long)S.freq_hz, (unsigned long)want);
        /* a strong signal next to the tap does not lift the floor enough to hide a weak one */
        NOISE(); for (int i = SPEC_W / 2 - 40; i < SPEC_W / 2 - 15; ++i) SP.avg_db[i] = -60;
        SP.avg_db[SPEC_W / 2 + 2] = -108; S.mode = DM_AM; tapxy(MID + 4, YS);
        CHECK(S.freq_hz == (uint32_t)((9580000 + 2 * HPC) / 1000 + 0.5) * 1000u, "weak carrier beside a strong one (%lu)", (unsigned long)S.freq_hz);
        /* narrow views: the snap looks at ~105 Hz groups, then the fine peak. 5 kHz (13.2 Hz a
         * column): a CW tone at column MID+40.3, tapped 25 columns (330 Hz) off */
        const double H5 = 5000.0 / SPEC_W;
        ST.hz_per_col = (float)H5;
        NOISE();
        for (int i = 0; i < SPEC_W; ++i) { double d = i - (SPEC_W / 2 + 40.3); SP.avg_db[i] += (float)(30.0 * exp(-d * d / 2.0)); }
        S.mode = DM_CW; tapxy(MID + 65, YS);
        want = (uint32_t)((9580000 + 40.3 * H5 - pitch) / 10 + 0.5) * 10u;
        CHECK(abs((int)S.freq_hz - (int)want) <= 10, "5 kHz: CW lands on the tone to 10 Hz (%lu, want %lu)", (unsigned long)S.freq_hz, (unsigned long)want);
        NOISE(); tapxy(MID - 30, YS);
        CHECK(S.freq_hz == (uint32_t)((9580000 - 30 * H5) / 10 + 0.5) * 10u || S.freq_hz == (uint32_t)((9580000 - 30 * H5) / 1000 + 0.5) * 1000u,
              "5 kHz: no signal, the finger (%lu)", (unsigned long)S.freq_hz);
        /* 10 kHz (26.3 Hz a column): USB voice from column MID+20 to MID+111 (2.4 kHz) */
        const double H10 = 10000.0 / SPEC_W;
        ST.hz_per_col = (float)H10;
        NOISE(); for (int i = SPEC_W / 2 + 20; i <= SPEC_W / 2 + 111; ++i) SP.avg_db[i] = -100 + (i % 3 ? 0 : 3);
        S.mode = DM_USB; tapxy(MID + 60, YS);
        low = S.bw_lo[DM_USB] > 300 ? S.bw_lo[DM_USB] : 300;
        const double edge = 9580000 + 20 * H10 - low;
        CHECK(fabs((double)S.freq_hz - edge) <= 60, "10 kHz: USB lands on the voice's low edge (%lu, want ~%.0f)", (unsigned long)S.freq_hz, edge);
        S.mode = DM_LSB; tapxy(MID + 60, YS);
        low = S.bw_lo[DM_LSB] > 300 ? S.bw_lo[DM_LSB] : 300;
        const double edge2 = 9580000 + 112 * H10 + low;
        CHECK(fabs((double)S.freq_hz - edge2) <= 60, "10 kHz: LSB lands on the voice's high edge (%lu, want ~%.0f)", (unsigned long)S.freq_hz, edge2);
        ST.hz_per_col = (float)HPC;
        #undef NOISE
        for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -140.0f;
        S.mode = m0; S.decoder = dec0; ui_full_redraw(); ui_draw();
    }
    {   /* station names from the schedule (ui/stations.c) over the 160 kHz spectrum at 31 m, a
         * Monday evening (2026-12-28 19:30 UTC); the tuned one in the info strip; the knob */
        const settings_t s0 = S; const int64_t u0 = ST.utc_ms; const uint32_t c0 = ST.centre_hz; const float h0 = ST.hz_per_col;
        const int64_t t = (20815LL * 1440 + 19 * 60 + 30) * 60000;
        S.decoder = DEC_OFF; S.mode = DM_AM; S.zoom = 1; S.freq_hz = 9580000u; S.stn_mode = STN_ALL; S.stn_jump = 0;
        ST.utc_ms = t; ST.clock_set = true; ST.centre_hz = 9580000u; ST.hz_per_col = 160000.0f / SPEC_W;
        for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -120.0f;
        int ix[16]; int n = stn_find(9500000, 9660000, t, ix, 16);
        CHECK(n > 0, "the schedule has stations at 31 m then (%d)", n);
        const uint32_t f1 = n ? stn_hz(ix[0]) : 0;
        const int col = n ? (int)lrintf(((float)f1 - 9580000.0f) / ST.hz_per_col) + SPEC_W / 2 : 0;
        #define SIG(db) do { if (n) SP.avg_db[col] = (db); } while (0)
        #define REDRAW() do { ui_full_redraw(); ui_draw(); } while (0)
        SIG(-70.0f);                                          /* a signal on the first one */
        REDRAW(); ppm("stations");
        CHECK(SP.n_lab > 1, "All: the names over the spectrum (%d)", SP.n_lab);
        int bad = 0, lit = 0;
        for (int i = 0; i < SP.n_lab; ++i) {
            int w = (int)strlen(SP.lab[i].t) * 7;
            if (SP.lab[i].x < 0 || SP.lab[i].x + w > SPEC_W || SP.lab[i].row > 2) ++bad;
            for (int j = 0; j < i; ++j)
                if (SP.lab[j].row == SP.lab[i].row && SP.lab[i].x < SP.lab[j].x + (int)strlen(SP.lab[j].t) * 7 && SP.lab[j].x < SP.lab[i].x + w) ++bad;
            if (SP.lab[i].bright) { ++lit; CHECK(i == 0, "the station with a signal is placed first"); }
        }
        CHECK(bad == 0, "names on the screen and apart (%d bad)", bad);
        CHECK(lit == 1, "only the station with a signal is bright (%d)", lit);
        /* steady: the levels move a little, the names stay where they were */
        int16_t x0[SPEC_NLAB]; uint8_t r0[SPEC_NLAB]; const int nl0 = SP.n_lab;
        for (int i = 0; i < nl0; ++i) { x0[i] = SP.lab[i].x; r0[i] = SP.lab[i].row; }
        int moved = 0;
        for (int f = 0; f < 20; ++f) {
            for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -120.0f + (float)(((i + f) * 7919) % 7) * 0.8f;
            SIG(-70.0f - (float)(f % 5));
            REDRAW();
            if (SP.n_lab != nl0) { ++moved; continue; }
            for (int i = 0; i < nl0; ++i) moved += SP.lab[i].x != x0[i] || SP.lab[i].row != r0[i];
        }
        CHECK(moved == 0, "the names stay put while the levels move (%d moves)", moved);
        /* Heard: only the one with a signal; it stays bright down to 5 dB, held 3 s below that */
        S.stn_mode = STN_HEARD; for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -120.0f;
        SIG(-70.0f); REDRAW();
        CHECK(SP.n_lab == 1 && SP.lab[0].bright, "Heard: only the station with a signal (%d)", SP.n_lab);
        SIG(-114.0f); ST.now_ms += 100; REDRAW();
        CHECK(SP.n_lab == 1, "Heard: 6 dB over the noise keeps it (%d)", SP.n_lab);
        SIG(-120.0f); ST.now_ms += 2000; REDRAW();
        CHECK(SP.n_lab == 1, "Heard: gone 2 s, still shown (%d)", SP.n_lab);
        ST.now_ms += 1500; REDRAW();
        CHECK(SP.n_lab == 0, "Heard: gone 3.5 s, not shown (%d)", SP.n_lab);
        SIG(-114.0f); ST.now_ms += 100; REDRAW();
        CHECK(SP.n_lab == 0, "Heard: 6 dB does not bring it back (8 dB does) (%d)", SP.n_lab);
        SIG(-110.0f); ST.now_ms += 100; REDRAW();
        CHECK(SP.n_lab == 1, "Heard: 10 dB brings it back (%d)", SP.n_lab);
        {   /* a name that appears does not push one already there out of its row (bench
             * 2026-12-26: two names near 15.33 MHz swapped rows) */
            uint32_t f2 = 0;                                   /* the next one up whose name would overlap */
            const char *lb; const int w1 = stn_label(ix[0], &lb) * 7;
            for (int i = 1; i < n && !f2; ++i) {
                const uint32_t f = stn_hz(ix[i]);
                const int w2 = stn_label(ix[i], &lb) * 7;
                if (f != f1 && (f - f1) / ST.hz_per_col < (w1 + w2) / 2 + 6) f2 = f;
            }
            CHECK(f2 != 0, "two stations whose names overlap, for the test");
            if (f2) {
                const int col2 = (int)lrintf(((float)f2 - 9580000.0f) / ST.hz_per_col) + SPEC_W / 2;
                for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -120.0f;
                ST.now_ms += 5000; REDRAW();                   /* nothing heard: the rows forgotten */
                SP.avg_db[col2] = -70.0f; ST.now_ms += 100; REDRAW();
                CHECK(SP.n_lab == 1 && SP.lab[0].row == 0, "the first heard on the top row (%d)", SP.n_lab);
                SIG(-70.0f); ST.now_ms += 100; REDRAW();       /* then the lower one, placed before it by frequency */
                int r2 = -1, r1 = -1;
                for (int i = 0; i < SP.n_lab; ++i) {
                    const int cc = SP.lab[i].col;
                    if (cc == col2) r2 = SP.lab[i].row; else if (cc == col) r1 = SP.lab[i].row;
                }
                CHECK(r2 == 0 && r1 == 1, "the new name goes under the old one (rows %d, %d)", r2, r1);
            }
        }
        S.stn_mode = STN_OFF; REDRAW();
        CHECK(SP.n_lab == 0, "Stations Off: no names");
        S.stn_mode = STN_ALL; ST.clock_set = false; REDRAW();
        CHECK(SP.n_lab == 0, "clock not set: no names");
        ST.clock_set = true; S.freq_hz = 100000000u; ST.centre_hz = 100000000u; REDRAW();
        CHECK(SP.n_lab == 0, "above 30 MHz: no names");
        /* Station knob, All: each click goes to the next station on the schedule */
        S.freq_hz = 9580000u; ST.centre_hz = 9580000u; S.stn_jump = 1; REDRAW(); ppm("stations_jump");
        uint32_t up = stn_next(9580000u, 1, t), up2 = up ? stn_next(up, 1, t) : 0, dn = stn_next(9580000u, -1, t);
        ui_encoders(1, 0); CHECK(up && S.freq_hz == up, "knob: one click up to %lu (%lu)", (unsigned long)up, (unsigned long)S.freq_hz);
        ST.centre_hz = S.freq_hz; REDRAW(); ppm("stations_tuned");
        S.freq_hz = 9580000u; ST.centre_hz = 9580000u; REDRAW();
        ui_encoders(2, 0); CHECK(S.freq_hz == up2, "knob: two clicks, two stations (%lu)", (unsigned long)S.freq_hz);
        S.freq_hz = 9580000u; ui_encoders(-1, 0); CHECK(dn && S.freq_hz == dn, "knob: down to %lu (%lu)", (unsigned long)dn, (unsigned long)S.freq_hz);
        /* Station knob, Heard: the heard station on the screen first */
        S.stn_mode = STN_HEARD; S.freq_hz = 9580000u; ST.centre_hz = 9580000u;
        for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -120.0f;
        SIG(-70.0f); REDRAW();
        const uint32_t from = f1 > 20000 ? f1 - 20000 : 0;
        S.freq_hz = from; ui_encoders(1, 0);
        CHECK(S.freq_hz == f1, "Heard knob: up to the heard station %lu (%lu)", (unsigned long)f1, (unsigned long)S.freq_hz);
        S.freq_hz = 9580000u; S.stn_jump = 0; ui_encoders(1, 0);
        CHECK(S.freq_hz == 9580000u + ui_steps[S.step_i], "knob off: tunes by the step (%lu)", (unsigned long)S.freq_hz);
        #undef SIG
        #undef REDRAW
        S = s0; ST.utc_ms = u0; ST.clock_set = false; ST.centre_hz = c0; ST.hz_per_col = h0;
        for (int i = 0; i < SPEC_W; ++i) SP.avg_db[i] = -140.0f;
        ui_full_redraw(); ui_draw();
    }
    {   /* the frequency scale under the spectrum follows the tuning (it only moved on full redraws) */
        static uint8_t before[LCD_H][LCD_W][3];
        ui_draw(); memcpy(before, fb, sizeof fb);
        ST.centre_hz += 7000; ui_draw();
        int diff = 0;
        for (int y = 0; y < LCD_H; ++y) for (int x = 0; x < LCD_W; ++x) diff += memcmp(before[y][x], fb[y][x], 3) != 0;
        CHECK(diff > 50, "scale redrawn after a retune (%d pixels changed)", diff);
        memcpy(before, fb, sizeof fb); ui_draw(); diff = 0;
        for (int y = 0; y < LCD_H; ++y) for (int x = 0; x < LCD_W; ++x) diff += memcmp(before[y][x], fb[y][x], 3) != 0;
        CHECK(diff == 0, "no redraw without a change (%d)", diff);
        ST.centre_hz -= 7000; ui_draw();
    }
    {   /* battery: tap shows the voltage for 2 s */
        ST.batt_mv = 4123; ST.batt_pct = 90;
        settings_t before = S;
        tapxy(454, 48); ppm("batt_volts");
        CHECK(ui_batt_volts_shown(), "battery tap shows the voltage");
        CHECK(memcmp(&before, &S, sizeof S) == 0, "battery tap changes no setting");
        ST.now_ms += 1500; ui_draw(); CHECK(ui_batt_volts_shown(), "voltage still shown at 1.5 s");
        ST.now_ms += 600; ui_draw(); CHECK(!ui_batt_volts_shown(), "voltage gone after 2 s");
    }
    {   /* the box on the rail steps the noise reduction: off -> NR -> NR N -> off; the output stays */
        uint8_t n0 = S.nr_on, t0 = S.nr_type, o0 = S.out;
        S.nr_on = 0;
        tapxy(454, 280); CHECK(S.nr_on && S.nr_type == NR_TYPE_SPECTRAL, "NR box: off -> NR");
        tapxy(454, 280); CHECK(S.nr_on && S.nr_type == NR_TYPE_NEURAL, "NR box: NR -> NR N"); ppm("main_nr_n");
        tapxy(454, 280); CHECK(!S.nr_on, "NR box: NR N -> off"); ppm("main_nr_off");
        CHECK(S.out == o0, "the NR box leaves the output alone");
        S.nr_on = n0; S.nr_type = t0;
    }
    ui_action_t r = ui_knob_button(3, UIB_LONG); CHECK(r.kind == UIA_RESET_SETTINGS, "both knobs long = reset");
    ui_full_redraw(); ppm("main2");

    /* SSTV: picture thumbnail + text panel, tap -> full size, tap -> back */
    {
        static uint16_t img[UI_SSTV_W * UI_SSTV_H];
        for (int y = 0; y < UI_SSTV_H; ++y)
            for (int x = 0; x < UI_SSTV_W; ++x) {
                int bar = x / 40, r = (bar & 1) ? 255 : 0, g = (bar & 2) ? 255 : 0, b = (bar & 4) ? 255 : 0;
                if (y > 192) r = g = b = x * 255 / UI_SSTV_W;
                img[y * UI_SSTV_W + x] = (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
            }
        S.decoder = DEC_SSTV;
        ui_sstv_attach(img);
        ui_sstv_text(0, "SSTV PD 120");
        ui_sstv_text(2, "line 300 of 496");
        ui_sstv_text(3, "offset +12 Hz  sync 92%");
        ui_full_redraw(); ppm("sstv");
        tapxy(100, 150); CHECK(ui_in_menu(), "SSTV picture tap: full size"); ppm("sstv_full");
        tapxy(100, 150); CHECK(!ui_in_menu(), "SSTV full-size tap: back");
        ui_sstv_attach(NULL); S.decoder = DEC_OFF;
    }
    /* WEFAX uses the same picture view (grey chart) */
    {
        static uint16_t img[UI_SSTV_W * UI_SSTV_H];
        for (int y = 0; y < UI_SSTV_H; ++y)
            for (int x = 0; x < UI_SSTV_W; ++x) {
                int g = (abs(x - y) < 2 || x % 64 == 0 || y % 64 == 0) ? 0 : 255;
                img[y * UI_SSTV_W + x] = (uint16_t)(((g & 0xf8) << 8) | ((g & 0xfc) << 3) | (g >> 3));
            }
        S.decoder = DEC_WEFAX;
        ui_sstv_attach(img);
        ui_sstv_text(0, "WEFAX chart (start tone)");
        ui_sstv_text(1, "receiving, line 640");
        ui_full_redraw(); ppm("wefax");
        tapxy(100, 150); CHECK(ui_in_menu(), "WEFAX picture tap: full size");
        tapxy(100, 150); CHECK(!ui_in_menu(), "WEFAX full-size tap: back");
        ui_sstv_attach(NULL); S.decoder = DEC_OFF;
    }
    /* a balloon decoder with a fix: a QR code instead of the panorama */
    {
        #define LUM(x, y) ((fb[y][x][0] + fb[y][x][1] + fb[y][x][2]) / 3)
        /* version 2 (25 modules) at 6 px; the symbol at (76, 125), the quiet zone from (52, 101) */
        const int QX = 76, QY = 125;
        S.decoder = DEC_SONDE; S.sonde_type = SONDE_RS41;
        /* one line per sender (ISM): its last line goes, the new one comes last; others stay */
        ui_clear_decodes();
        ui_decode_line_replace("Nexus-TH id 229 ch1 ", "2345 Nexus-TH id 229 ch1 16.5 C 14 %");
        ui_decode_line("2345 OOK 27p mark 469-531 us gap 969-2000 us PPM 26b:E580A680");
        ui_decode_line_replace("WH2 id 123 ", "2346 WH2 id 123 19.4 C 53 %");
        ui_decode_line_replace("Nexus-TH id 22 ch1 ", "2346 Nexus-TH id 22 ch1 10.0 C 50 %");   /* a different sensor */
        CHECK(ui_decode_at(3) && strstr(ui_decode_at(3), "id 22 ch1") && !ui_decode_at(4), "a new sensor adds a line");
        ui_decode_line_replace("WH2 id 123 ", "2347 WH2 id 123 19.6 C 52 %");
        CHECK(!strncmp(ui_decode_at(0), "2345 Nexus-TH id 229", 20) && !strncmp(ui_decode_at(1), "2345 OOK", 8) &&
              !strcmp(ui_decode_at(2), "2346 Nexus-TH id 22 ch1 10.0 C 50 %") && !strcmp(ui_decode_at(3), "2347 WH2 id 123 19.6 C 52 %") && !ui_decode_at(4),
              "the sensor's line replaced and moved last (%s | %s | %s | %s)", ui_decode_at(0), ui_decode_at(1), ui_decode_at(2), ui_decode_at(3));
        /* 12 lines kept (the enlarged decoder text), the oldest scroll off */
        ui_clear_decodes();
        for (int i = 0; i < 14; ++i) { char l[16]; snprintf(l, sizeof l, "line %d", i); ui_decode_line(l); }
        CHECK(ui_decode_at(0) && !strcmp(ui_decode_at(0), "line 2") && ui_decode_at(11) && !strcmp(ui_decode_at(11), "line 13") && !ui_decode_at(12),
              "12 lines kept (%s .. %s)", ui_decode_at(0) ? ui_decode_at(0) : "-", ui_decode_at(11) ? ui_decode_at(11) : "-");
        ui_clear_decodes();
        ui_decode_line("RS41 S1234567 #4321");
        ui_decode_line("-37.81234 144.96321 12345m +5.1m/s");
        ui_decode_line("23.4km 271deg el 12.3  +1.2k");
        ui_full_redraw();
        CHECK(LUM(54, 110) < 200, "no fix yet: the panorama");
        ui_geo_set(-37.81234, 144.96321); ui_draw(); ppm("sonde_qr");
        CHECK(LUM(54, 110) > 200 && LUM(54, 290) > 200, "quiet zone white");
        CHECK(LUM(QX + 3, QY + 3) < 50 && LUM(QX + 45, QY + 45) > 200 && LUM(QX + 15, QY + 15) < 50, "top-left finder");
        static uint8_t before[LCD_H][LCD_W][3];
        memcpy(before, fb, sizeof fb);
        ui_geo_set(-37.81234, 144.96321); ui_draw();
        CHECK(!memcmp(before, fb, sizeof fb), "same position: nothing redrawn");
        ui_geo_set(-37.81300, 144.96400); ui_draw();
        int diff = 0;
        for (int y = 0; y < LCD_H; ++y) for (int x = 48; x < 280; ++x) diff += memcmp(before[y][x], fb[y][x], 3) != 0;
        CHECK(diff > 100, "new position: the QR code changes (%d px)", diff);
        CHECK(LUM(54, 110) > 200, "still the QR layout");
        ui_geo_set(0, 0); ui_draw();
        CHECK(LUM(QX + 3, QY + 3) < 50, "0,0 ignored");
        S.decoder = DEC_HORUS; ui_draw();
        CHECK(LUM(54, 110) < 200, "another decoder: the panorama again");
        ui_geo_set(-34.72076, 138.69279); ui_draw(); ppm("horus_qr");
        CHECK(LUM(54, 110) > 200, "HORUS with a fix: QR");
        ui_geo_clear(); ui_draw();
        CHECK(LUM(54, 110) < 200, "cleared: the panorama");
        S.decoder = DEC_OFF; ui_clear_decodes(); ui_full_redraw();
        #undef LUM
    }
    {   /* NCDXF: heard beacons go on the map with a path from home (as main.c's on_ncdxf sends
         * them: "CALL GRID4 snr"); the map is the long press on the spectrum, as for WSPR */
        #define ISC(x, y, c) (fb[y][x][0] == ((wm_color(c) >> 16) & 255) && fb[y][x][1] == ((wm_color(c) >> 8) & 255) && fb[y][x][2] == (wm_color(c) & 255))
        const int MX0 = 48, MY = 64 + 16, MW = 380, MH = 240;
        snprintf(S.qth, sizeof S.qth, "QF22"); snprintf(S.mycall, sizeof S.mycall, "VK3ABC");
        S.decoder = DEC_NCDXF; S.freq_hz = 14099350; S.mode = DM_CW;
        ui_full_redraw(); ui_draw();
        const int n0 = wm_spots();
        holdxy_ms(240, MY + 30, 1000);                    /* the map, nothing heard yet */
        int marks = 0, paths0 = 0;
        for (int y = MY; y < MY + MH - 14; ++y) for (int x = MX0; x < MX0 + MW; ++x) { marks += ISC(x, y, WMC_MARK); paths0 += ISC(x, y, WMC_PATH); }
        CHECK(marks >= 18 * 4, "NCDXF: the 18 beacons marked before any is heard (%d px)", marks);
        CHECK(paths0 == 0 || n0 > 0, "NCDXF: no paths to beacons not heard (%d px)", paths0);
        ppm("ncdxf_map_none");
        holdxy_ms(240, MY + 30, 1000);                    /* back to the spectrum */
        ui_wspr_spot("4U1UN FN30 12", 12, ST.utc_ms);
        ui_wspr_spot("JA2IGY PM84 20", 20, ST.utc_ms);
        ui_wspr_spot("ZS6DN KG33 6", 6, ST.utc_ms);
        CHECK(wm_spots() == n0 + 3, "NCDXF: 3 beacons placed (%d)", wm_spots() - n0);
        holdxy_ms(240, MY + 30, 1000); ppm("ncdxf_map");
        int hx, hy; wm_project(-37.5, 145.0, MW, MH, &hx, &hy); hx += MX0; hy += MY;
        CHECK(ISC(hx, hy, WMC_HOME), "NCDXF: a long press on the spectrum shows the map");
        int paths = 0;
        for (int y = MY; y < MY + MH - 14; ++y) for (int x = MX0; x < MX0 + MW; ++x) paths += ISC(x, y, WMC_PATH);
        CHECK(paths > 300, "NCDXF: paths from home to the beacons (%d px)", paths);
        int marks1 = 0;
        for (int y = MY; y < MY + MH - 14; ++y) for (int x = MX0; x < MX0 + MW; ++x) marks1 += ISC(x, y, WMC_MARK);
        CHECK(marks1 > 0 && marks1 < marks, "NCDXF: the heard beacons drawn over their marks (%d of %d px grey)", marks1, marks);
        tapxy(400, 72);                                   /* AZIMUTH: marks there too, paths to the heard */
        CHECK(wm_azimuth(), "NCDXF: the azimuth view");
        int amarks = 0;
        for (int y = 64; y < 320; ++y) for (int x = MX0; x < MX0 + MW; ++x) amarks += ISC(x, y, WMC_MARK);
        CHECK(amarks >= 15 * 4, "NCDXF azimuth: the beacons not heard marked (%d px)", amarks);
        ppm("ncdxf_azimuth");
        tapxy(340, 14);                                   /* SCOPE in the title line: the spectrum */
        S.decoder = DEC_OFF; ui_clear_decodes(); ui_full_redraw(); ui_draw();
        #undef ISC
    }
    {   /* WSPR/FT8/FT4: the audio scope first; MAP on the info strip (or a long press on the
         * scope) shows a Pacific-centred world map of the spots, a tap on it zooms in and
         * out, SCOPE (or a long press) goes back */
        #define IS(x, y, c) (fb[y][x][0] == ((wm_color(c) >> 16) & 255) && fb[y][x][1] == ((wm_color(c) >> 8) & 255) && fb[y][x][2] == (wm_color(c) & 255))
        const int MX0 = 48, MY = 64 + 16, MW = 380, MH = 240;      /* the map's place */
        #define AT(lat, lon, c) at_(lat, lon, c, MX0, MY, MW, MH)
        snprintf(S.qth, sizeof S.qth, "QF22"); snprintf(S.mycall, sizeof S.mycall, "VK3ABC");
        S.decoder = DEC_WSPR; S.freq_hz = 14095600; S.mode = DM_USB;
        int64_t t = ST.utc_ms;
        ui_wspr_spot("K1ABC FN42 37", -20, t);
        ui_wspr_spot("JA1XYZ PM95 23", -18, t);
        ui_wspr_spot("G4ABC IO91 30", -25, t);
        ui_wspr_spot("<PJ4/K1ABC> FK52UD 37", -22, t);
        ui_wspr_spot("PJ4/K9ZZZ 37", -22, t);           /* type 2, never seen with a locator: not placed */
        ui_wspr_spot("ZL2AAA RE78 30", -10, t);
        ui_wspr_spot("VK2XYZ QF56 30", -5, t);
        ui_full_redraw(); ui_draw();
        int hx, hy; wm_project(-37.5, 145.0, MW, MH, &hx, &hy); hx += MX0; hy += MY;   /* QF22's centre */
        CHECK(!IS(hx, hy, WMC_HOME), "WSPR starts on the scope, not the map");
        holdxy_ms(240, MY + 30, 1000); ppm("wspr_map");
        CHECK(IS(hx, hy, WMC_HOME), "a long press on the scope shows the map");
        for (int k = 1; k < UI_NTHEMES; ++k) {                       /* the map in each theme's palette */
            S.theme = (uint8_t)k; ui_draw(); ui_draw();
            char nm[24]; snprintf(nm, sizeof nm, "theme%d_map", k); ppm(nm);
            CHECK(wm_color(WMC_HOME) == THEMES[k].map[WMC_HOME] && IS(hx, hy, WMC_HOME), "%s: home in its colour", THEMEN[k]);
            CHECK(AT(-15, -125, WMC_SEA), "%s: the sea in its colour", THEMEN[k]);
        }
        S.theme = 0; ui_draw(); ui_draw();
        CHECK(wm_spots() == 6, "6 spots placed (%d)", wm_spots());
        CHECK(AT(-15, -125, WMC_SEA), "Pacific (-15, -125) is sea");
        CHECK(AT(-27, 125, WMC_LAND) || AT(-23, 138, WMC_LAND), "Australia is land");
        CHECK(AT(27, 3, WMC_LAND), "Sahara (27, 3) is land");
        {   /* MENU > Decoders > Map centre: the world view's middle */
            static const double MID[4] = { 180.0, 15.0, -80.0, 150.0 };
            static const double LAT[4] = { -10.0, 50.0, 40.0, -25.0 };
            for (int c = 1; c < 4; ++c) {
                int x, y;
                S.map_centre = (uint8_t)c; ui_draw();
                if (c == 1) ppm("wspr_map_europe"); else if (c == 2) ppm("wspr_map_americas"); else ppm("wspr_map_oceania");
                wm_project(LAT[c], MID[c], MW, MH, &x, &y);
                CHECK(abs(x - MW / 2) <= 2, "centre %d: the middle is at x %d of %d", c, x, MW);
                CHECK(AT(27, 3, WMC_LAND), "centre %d: the Sahara is still land", c);
                if (c == 2) {                    /* a tap on New York zooms to field FN, though the view starts at 260 W */
                    int nx, ny; wm_project(40.7, -74.0, MW, MH, &nx, &ny);
                    tapxy(nx + MX0, ny + MY);
                    CHECK(wm_zoomed() && wm_field()[0] == 'F' && wm_field()[1] == 'N', "centre 2: a tap on New York zooms to FN (%s)", wm_field());
                    wm_world(); ui_draw();
                }
            }
            S.map_centre = 0; ui_draw();
            int x, y; wm_project(-10.0, 180.0, MW, MH, &x, &y);
            CHECK(abs(x - MW / 2) <= 2, "Pacific again by default (x %d)", x);
        }
        {   /* countries in several colours with borders; no grid lines or labels */
            int used[WMC_N] = { 0 }, grid = 0;
            for (int y = MY; y < MY + MH - 14; ++y) for (int x = MX0; x < MX0 + MW; ++x)
                for (int k = 0; k < WMC_N; ++k) if (IS(x, y, k)) { used[k]++; break; }
            int ncol = 0; for (int k = WMC_C1; k <= WMC_C7; ++k) ncol += used[k] > 50;
            CHECK(ncol >= 6, "countries in %d colours", ncol);
            CHECK(used[WMC_BORDER] > 1500, "borders and coasts drawn (%d px)", used[WMC_BORDER]);
            CHECK(used[WMC_LAND] == 0, "no plain land colour on the world map");
            for (int y = MY; y < MY + MH - 14; ++y) grid += fb[y][MX0 + 253][0] == 0x22 && fb[y][MX0 + 253][1] == 0x2c;   /* the old 120 W grid line */
            CHECK(grid == 0, "no grid line (%d px)", grid);
            CHECK(AT(-15, -120, WMC_SEA), "the Pacific on the old 120 W grid line is sea");
        }
        int paths = 0, widest = 0;
        for (int y = MY; y < MY + MH - 14; ++y) {
            int n = 0;
            for (int x = MX0; x < MX0 + MW; ++x) n += IS(x, y, WMC_PATH);
            paths += n; if (n > widest) widest = n;
        }
        CHECK(paths > 250 && widest < 100, "great-circle paths drawn (%d px), none across the map (widest row %d)", paths, widest);
        uint32_t f0 = S.freq_hz;
        tapxy(hx + 6, hy - 2); ppm("wspr_zoom");
        CHECK(S.freq_hz == f0, "a tap on the map does not tune");
        CHECK(wm_zoomed() && !strncmp(wm_field(), "QF", 2), "a tap on QF zooms to it (%s)", wm_field());
        wm_project(-37.5, 145.0, MW, MH, &hx, &hy); hx += MX0; hy += MY;
        CHECK(IS(hx, hy, WMC_HOME), "home in the zoomed field");
        CHECK(!strcmp(wm_field(), "QF55"), "the strip names the centre square (%s)", wm_field());
        {   /* a drag moves the zoomed view with the finger, no tap: home 38 px right is 2 deg further east of the centre */
            const int x0 = 150, y0 = MY + 80;
            ui_touch(x0, y0, true); ui_touch(x0 + 12, y0, true); ui_touch(x0 + 25, y0 + 1, true); ui_touch(x0 + 38, y0, true); ui_touch(x0 + 38, y0, false);
            ui_draw(); ppm("wspr_zoom_drag");
            CHECK(wm_zoomed(), "a drag does not go back to the world");
            int dx, dy; wm_project(-37.5, 145.0, MW, MH, &dx, &dy);
            CHECK(abs(dx + MX0 - (hx + 38)) <= 1 && IS(dx + MX0, dy + MY, WMC_HOME), "home moved with the finger (%d -> %d)", hx - MX0, dx);
            CHECK(!strcmp(wm_field(), "QF45"), "the centre square follows (%s)", wm_field());
            for (int i = 0; i < 12; ++i) wm_drag(-380, 300, MW, MH);   /* finger left and down: east past 180, north to the pole */
            CHECK(wm_zoomed() && strlen(wm_field()) == 4 && wm_field()[1] == 'R', "wraps east, stops at the north pole (%s)", wm_field());
            ui_draw(); ppm("wspr_zoom_far");
            for (int i = 0; i < 30; ++i) wm_drag(0, -300, MW, MH);
            CHECK(wm_field()[1] == 'A', "stops at the south pole (%s)", wm_field());
            wm_world(); ui_draw();                               /* the world, then QF again */
            wm_project(-37.5, 145.0, MW, MH, &hx, &hy); tapxy(hx + MX0 + 6, hy + MY - 2);
            wm_project(-37.5, 145.0, MW, MH, &hx, &hy); hx += MX0; hy += MY;
            CHECK(wm_zoomed() && !strcmp(wm_field(), "QF55"), "a tap on QF again: the field (%s)", wm_field());
        }
        tapxy(200, MY + 100);
        CHECK(!wm_zoomed(), "a second tap: the world again");
        wm_project(-37.5, 145.0, MW, MH, &hx, &hy); hx += MX0; hy += MY;
        tapxy(320, 72); CHECK(!IS(hx, hy, WMC_HOME), "SCOPE on the info strip: the scope again");
        tapxy(330, 72); CHECK(IS(hx, hy, WMC_HOME), "MAP on the info strip: the map");
        {   /* AZIMUTH: an azimuthal equidistant map around home (QF22), large: a title line
             * (decoder, orange frequency, SCOPE / MAP) above a 284 px map, a panel at its right */
            const int AX0 = 52, AY = 34, AS = 284;                   /* the map's place */
            tapxy(400, 72); ppm("wspr_azimuth");
            CHECK(wm_azimuth(), "AZIMUTH on the info strip: the azimuth view");
            const int ACX = AX0 + AS / 2, ACY = AY + AS / 2;
            CHECK(IS(ACX, ACY, WMC_HOME), "home in the centre");
            int ax, ay;
            CHECK(wm_az_project(-25, 133, AS, AS, &ax, &ay) && IS(AX0 + ax, AY + ay, WMC_LAND), "central Australia is land");
            CHECK(wm_az_project(-40, -150, AS, AS, &ax, &ay) && IS(AX0 + ax, AY + ay, WMC_SEA), "the South Pacific is sea");
            CHECK(wm_az_project(42.5, -71.0, AS, AS, &ax, &ay) && ax > AS / 2, "Boston (beam ~70 deg, long path side) is right of centre");
            /* the disc fills the map: its rim 2 px inside the square */
            CHECK(IS(ACX, AY + 2, WMC_RING) && IS(ACX, AY + AS - 3, WMC_RING), "the disc is %d px across", AS - 4);
            /* the antipode is the rim: K1ABC FN42 (17,000 km) near it, JA1XYZ PM95 (8,000 km) about mid-way */
            int jx, jy; wm_az_project(35.5, 139.0, AS, AS, &jx, &jy);
            float rj = hypotf(jx + 0.5f - AS / 2.0f, jy + 0.5f - AS / 2.0f), R = AS / 2.0f - 2;
            CHECK(fabsf(rj / R - 8100.0f / 20015.0f) < 0.05f, "Tokyo at its distance (r %.0f of %.0f)", rj, R);
            CHECK(IS(AX0 + jx, AY + jy, WMC_SPOT), "JA1XYZ's dot");
            int paths = 0;
            for (int y = AY; y < AY + AS; ++y) for (int x = AX0; x < AX0 + AS; ++x) paths += IS(x, y, WMC_PATH);
            CHECK(paths > 150, "straight paths from home (%d px)", paths);
            /* the title line: the frequency's MHz and kHz digits orange */
            int orange = 0;
            for (int y = 0; y < AY; ++y) for (int x = 48; x < 330; ++x) orange += fb[y][x][0] > 240 && fb[y][x][1] > 140 && fb[y][x][1] < 160 && fb[y][x][2] < 60;
            CHECK(orange > 40, "the title's frequency is orange (%d px)", orange);
            uint32_t f0 = S.freq_hz;
            tapxy(AX0 + jx + 2, AY + jy - 1);
            CHECK(!strcmp(wm_selected(), "JA1XYZ") && S.freq_hz == f0, "a tap selects JA1XYZ ('%s'), no retune", wm_selected());
            ui_draw(); ppm("wspr_azimuth_sel");
            CHECK(IS(AX0 + jx, AY + jy, WMC_SEL), "the selected spot marked");
            wm_sel_t si;
            CHECK(wm_sel_info(&si) && !strcmp(si.call, "JA1XYZ") && fabsf(si.km - 8100) < 300 && si.bearing > 340, "its panel: %s %.0f km %.0f deg", si.call, si.km, si.bearing);
            tapxy(AX0 + 6, AY + 6);
            CHECK(!wm_selected()[0], "a tap away from the spots clears it");
            {   /* a second spot in JA1XYZ's square: taps again step through the two */
                ui_wspr_spot("JA2ABC PM95 17", 17, ST.utc_ms); ui_draw();
                char s1[13], s2[13];
                tapxy(AX0 + jx, AY + jy); snprintf(s1, sizeof s1, "%s", wm_selected());
                tapxy(AX0 + jx, AY + jy); snprintf(s2, sizeof s2, "%s", wm_selected());
                tapxy(AX0 + jx, AY + jy);
                CHECK(s1[0] && s2[0] && strcmp(s1, s2) && !strcmp(wm_selected(), s1) && (!strcmp(s1, "JA2ABC") || !strcmp(s2, "JA2ABC")),
                      "a tap again steps through the spots there (%s, %s, %s)", s1, s2, wm_selected());
                tapxy(AX0 + 6, AY + 6);
            }
            {   /* a long press: the log scale (100 km at 0.13 R); Tokyo at log10(1 + 8100 / 100) / log10(1 + 20015 / 100);
                 * land from a coastline file (a square at 38S 145E, 55 km south of QF22's centre); again: linear */
                static const uint8_t sq[] = {
                #include "coast_py_fixture.inc"
                };
                CHECK(!wm_az_log(), "linear first");
                holdxy(AX0 + 60, AY + 200);
                CHECK(wm_az_log() && wm_azimuth(), "AZIMUTH: a long press switches to the log scale, the map stays");
                int lx, ly; wm_az_project(35.5, 139.0, AS, AS, &lx, &ly);
                const float rl = hypotf(lx + 0.5f - AS / 2.0f, ly + 0.5f - AS / 2.0f), want = R * log10f(1 + 8100.0f / 100) / log10f(1 + 20015.0f / 100);
                CHECK(fabsf(rl - want) < 4 && IS(AX0 + lx, AY + ly, WMC_SPOT), "log: Tokyo at r %.0f (%.0f)", rl, want);
                const geo_look_t gq = geo_look(-37.5, 145.0, 0, -38.0, 145.0, 0);
                const float rq = R * log10f(1 + (float)gq.dist_km / 100) / log10f(1 + 20015.0f / 100);
                const int qx = AX0 + (int)floorf(AS / 2.0f + rq * sinf((float)(gq.bearing_deg * M_PI / 180))), qy = AY + (int)floorf(AS / 2.0f - rq * cosf((float)(gq.bearing_deg * M_PI / 180)));
                int cax, cay; wm_az_project(-25, 133, AS, AS, &cax, &cay);
                const bool grid_land = IS(AX0 + cax, AY + cay, WMC_LAND);    /* no coastline file: the 1 degree grid (central Australia) */
                ui_coast_attach(sq);
                for (int i = 0; i < 4; ++i) ui_draw();          /* the check, the land in slices, then the map */
                ppm("wspr_azimuth_log");
                CHECK(grid_land && IS(qx, qy, WMC_LAND) && IS(AX0 + cax, AY + cay, WMC_SEA) && !wm_az_busy(),
                      "log: land from the coastline file (its square; central Australia, land on the grid, not in it)");
                holdxy(AX0 + 60, AY + 200);
                CHECK(!wm_az_log() && wm_azimuth(), "a long press again: linear");
                ui_coast_attach(NULL); ui_draw();
                wm_az_project(35.5, 139.0, AS, AS, &lx, &ly);
                CHECK(fabsf(hypotf(lx + 0.5f - AS / 2.0f, ly + 0.5f - AS / 2.0f) / R - 8100.0f / 20015.0f) < 0.05f, "linear: Tokyo back at its distance");
            }
            tapxy(410, 14); CHECK(!wm_azimuth() && IS(hx, hy, WMC_HOME), "MAP from the azimuth view's title line (%d)", wm_azimuth());
            tapxy(400, 72); CHECK(wm_azimuth(), "AZIMUTH again");
            tapxy(120, 14); CHECK(ui_in_menu(), "the title's frequency: the keypad");
            { int k[] = { 0, 4, 12, 13, 10, 5, 6, 3 }; for (unsigned i = 0; i < sizeof k / sizeof k[0]; ++i) KEY(k[i]); }   /* 14.0956 MHz */
            CHECK(!ui_in_menu() && S.freq_hz == f0 && wm_azimuth(), "keypad: back to the azimuth view (%lu)", (unsigned long)S.freq_hz);
            char keep[sizeof S.qth]; memcpy(keep, S.qth, sizeof keep);
            S.qth[0] = 0; ui_full_redraw(); ppm("wspr_azimuth_nohome");
            CHECK(!IS(ACX, ACY, WMC_HOME), "no locator: no azimuth map");
            memcpy(S.qth, keep, sizeof keep); ui_full_redraw();
            tapxy(340, 14); CHECK(!wm_azimuth(), "SCOPE from the azimuth view's title line");
            tapxy(330, 72);
        }
        holdxy_ms(205, MY + 133, 1000);
        CHECK(!IS(hx, hy, WMC_HOME), "a long press on the world map: the scope again");
        /* FT8: a new decoder starts on the scope with no spots; messages with a locator place
         * their sender, RR73 is not a square */
        S.decoder = DEC_FT8; ui_draw();
        CHECK(wm_spots() == 0, "FT8: the WSPR spots are gone (%d)", wm_spots());
        ui_ft8_spot("CQ K1ABC FN42", -12, t);
        ui_ft8_spot("K1ABC W9XYZ EN52", -15, t);
        ui_ft8_spot("W9XYZ K1ABC RR73", -10, t);
        ui_ft8_spot("CQ DX JA1XYZ PM95", -8, t);
        ui_ft8_spot("K1ABC <...> R EN52", -8, t);
        ui_ft8_spot("VK2XYZ G4ABC -05", -8, t);     /* G4ABC has no locator yet: not placed */
        CHECK(wm_spots() == 3, "FT8: K1ABC, W9XYZ, JA1XYZ placed (%d)", wm_spots());
        holdxy_ms(240, MY + 30, 1000); ppm("ft8_map");
        CHECK(IS(hx, hy, WMC_HOME), "FT8: a long press on the scope shows the map");
        /* many spots: the newest 64 drawn, 1024 kept (the oldest goes) */
        S.qth[0] = 0; ui_draw();                           /* no home: no paths over the dots */
        char m[40], call[12];
        #define CALL(i) snprintf(call, sizeof call, "W%d%c%c%c", (i) % 10, 'A' + (i) / 10 % 26, 'A' + (i) / 260 % 26, 'A' + (i) / 6760 % 26)
        ui_clear_decodes(); wm_clear();
        for (int i = 0; i < 70; ++i) {                     /* 70 fields, one spot each, newer and newer */
            CALL(i);
            snprintf(m, sizeof m, "CQ %s %c%c55", call, 'A' + i % 18, 'D' + i / 18 * 3);
            ui_ft8_spot(m, -10, t + i * 1000);
        }
        CHECK(wm_spots() == 70, "70 spots kept (%d)", wm_spots());
        ui_full_redraw(); ppm("ft8_map_70");
        CHECK(wm_shown() == WM_MAP_SPOTS, "the newest %d drawn (%d)", WM_MAP_SPOTS, wm_shown());
        #define SQLAT(i) (-90 + ('D' + (i) / 18 * 3 - 'A') * 10 + 5.5)
        #define SQLON(i) (-180 + ((i) % 18) * 20 + 11.0)
        int old_drawn = 0, new_drawn = 0;
        for (int i = 0; i < 6; ++i) old_drawn += at_(SQLAT(i), SQLON(i), WMC_SPOT, MX0, MY, MW, MH);
        for (int i = 64; i < 70; ++i) new_drawn += at_(SQLAT(i), SQLON(i), WMC_SPOT, MX0, MY, MW, MH);
        CHECK(old_drawn == 0 && new_drawn == 6, "the 6 oldest not drawn (%d), the 6 newest drawn (%d)", old_drawn, new_drawn);
        for (int i = 70; i < 1100; ++i) {                  /* 1100 calls: the store keeps 1024 */
            CALL(i);
            snprintf(m, sizeof m, "CQ %s %c%c55", call, 'A' + i % 18, 'D' + i % 4 * 3);
            ui_ft8_spot(m, -10, t + i * 1000);
        }
        CHECK(wm_spots() == WM_MAX_SPOTS, "1100 calls: %d kept (%d)", WM_MAX_SPOTS, wm_spots());
        CALL(1099); snprintf(m, sizeof m, "CQ %s RR73", call);
        CALL(0); snprintf(m, sizeof m, "%s W9XYZ -05", call);   /* the oldest call is gone: not refreshed */
        ui_ft8_spot(m, -10, t + 2000000);
        CHECK(wm_spots() == WM_MAX_SPOTS, "a dropped call is not placed again without a locator");
        ui_full_redraw(); CHECK(wm_shown() == WM_MAP_SPOTS, "still %d drawn", WM_MAP_SPOTS);
        ui_spot_store(false); CHECK(!wm_is_open() && wm_spots() == 0, "store closed: no spots");
        ui_spot_store(true); CHECK(wm_is_open(), "store open again");
        CHECK(wm_capacity() == WM_MAX_SPOTS, "room for %d (%d)", WM_MAX_SPOTS, wm_capacity());
        /* a short heap (FT8 with USB audio on leaves about 15 KB): fewer spots, not none */
        ui_spot_store(false); g_malloc_max = 15000; ui_spot_store(true);
        CHECK(wm_is_open() && wm_capacity() == WM_MAX_SPOTS / 2, "15 KB free: room for %d (%d)", WM_MAX_SPOTS / 2, wm_capacity());
        for (int i = 0; i < 600; ++i) { CALL(i); snprintf(m, sizeof m, "CQ %s %c%c55", call, 'A' + i % 18, 'D' + i % 4 * 3); ui_ft8_spot(m, -10, t + 3000000 + i * 1000); }
        CHECK(wm_spots() == WM_MAX_SPOTS / 2, "600 calls in the half store: %d kept (%d)", WM_MAX_SPOTS / 2, wm_spots());
        ui_spot_store(false); g_malloc_max = 2200; ui_spot_store(true);
        CHECK(wm_is_open() && wm_capacity() == WM_MIN_SPOTS, "2.2 KB free: the smallest store, %d (%d)", WM_MIN_SPOTS, wm_capacity());
        ui_spot_store(false); g_malloc_max = 100; ui_spot_store(true);
        CHECK(!wm_is_open() && wm_capacity() == 0, "no room: no store (the decoder still runs)");
        g_malloc_max = 0; ui_spot_store(true);
        #undef CALL
        #undef SQLAT
        #undef SQLON
        S.decoder = DEC_OFF; ui_full_redraw();
        #undef IS
        #undef AT
    }
    printf(fails ? "ui: FAILED\n" : "ui: OK (host/ui_*.ppm)\n");
    return fails;
}
