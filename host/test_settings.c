/* settings: defaults, sanitize, FRAM round trip, blank/foreign/corrupt areas. */
#include "settings.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static uint8_t fram[32768];
static bool rd(uint16_t a, void *d, uint32_t n) { if (a + n > sizeof fram) return false; memcpy(d, fram + a, n); return true; }
static bool wr(uint16_t a, const void *s, uint32_t n) { if (a + n > sizeof fram) return false; memcpy(fram + a, s, n); return true; }
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)
/* the 10-step table (ui/ui.c ui_steps; host/test_ui.c checks the screen's buttons) */
static uint32_t ui_steps_hz(int i)
{
    static const uint32_t T[10] = { 10, 100, 500, 1000, 5000, 9000, 10000, 12500, 25000, 100000 };
    return i >= 0 && i < 10 ? T[i] : 0;
}

int main(void)
{
    settings_t s, t;
    printf("settings_t = %u bytes (area %u)\n", (unsigned)sizeof s, SET_FRAM_SIZE);
    {   /* M17 = mode NFM + decoder M17 (the MODE tile): leaving and arriving */
        settings_t a, p; settings_defaults(&a);
        a.mode = DM_NFM; a.decoder = DEC_M17; p = a;
        a.mode = DM_USB; settings_m17_rule(&a, &p);
        CHECK(a.mode == DM_USB && a.decoder == DEC_OFF, "a mode change leaves M17 (%d %d)", a.mode, a.decoder);
        settings_defaults(&a); a.mode = DM_USB; a.decoder = DEC_FT8; p = a;
        a.decoder = DEC_M17; settings_m17_rule(&a, &p);
        CHECK(a.mode == DM_NFM && a.decoder == DEC_M17, "M17 chosen another way brings NFM (%d %d)", a.mode, a.decoder);
        settings_defaults(&a); a.mode = DM_LSB; a.decoder = DEC_M17; settings_m17_rule(&a, NULL);
        CHECK(a.mode == DM_NFM && a.decoder == DEC_M17, "an older record with M17 in LSB loads as M17 (%d %d)", a.mode, a.decoder);
        settings_defaults(&a); a.mode = DM_NFM; a.decoder = DEC_M17; p = a; settings_m17_rule(&a, &p);
        CHECK(a.mode == DM_NFM && a.decoder == DEC_M17, "M17 stays M17");
        settings_defaults(&a); a.mode = DM_USB; a.decoder = DEC_FT8; p = a; a.mode = DM_LSB; settings_m17_rule(&a, &p);
        CHECK(a.mode == DM_LSB && a.decoder == DEC_FT8, "other decoders are left alone");
    }
    {   /* the demodulator changed (issue #30): SAM -> SAM-U -> SAM-L must retune, so the shading follows */
        settings_t a, p; settings_defaults(&a);
        a.mode = DM_SAM; a.sam_sb = 0; p = a;
        CHECK(!settings_demod_changed(&a, &p), "nothing changed: no retune");
        a.sam_sb = 1; CHECK(settings_demod_changed(&a, &p), "SAM -> SAM-U: retune (the shading)");
        p = a; a.sam_sb = 2; CHECK(settings_demod_changed(&a, &p), "SAM-U -> SAM-L: retune (the shading)");
        p = a; a.mode = DM_AM; CHECK(settings_demod_changed(&a, &p), "a mode change");
        p = a; a.bw_hi[DM_AM] += 500; CHECK(settings_demod_changed(&a, &p), "a filter edge");
        p = a; a.freq_hz += 1000; CHECK(!settings_demod_changed(&a, &p), "a retune of the dial alone is not a demodulator change");
        CHECK(settings_demod_changed(&a, NULL), "nothing applied yet: set it");
    }
    {   /* one Brightness: the dimmed level follows it */
        settings_t a; settings_defaults(&a);
        CHECK(settings_dim_level(&a) == 20, "default 50 %% dims to 20 %% (%d)", settings_dim_level(&a));
        a.bright_max = 100; CHECK(settings_dim_level(&a) == 40, "100 %% dims to 40 %%");
        a.bright_max = 1;   CHECK(settings_dim_level(&a) == 1, "1 %% dims to 1 %% (never off)");
        a.bright_max = 80; a.bright_min = 5; CHECK(settings_dim_level(&a) == 32, "the old minimum is not used (%d)", settings_dim_level(&a));
    }
    memset(fram, 0xff, sizeof fram);
    CHECK(settings_load(&s, rd) == SET_BLANK, "blank FF");
    memset(fram, 0x00, sizeof fram);
    CHECK(settings_load(&s, rd) == SET_BLANK, "blank 00");
    CHECK(s.freq_hz == 774000u && s.mode == DM_AM, "defaults");
    {   /* older step tables move to the same step in the 10-step table (500 Hz at index 2) */
        settings_t o; settings_defaults(&o);
        CHECK(o.step_tab == 2 && ui_steps_hz(o.step_i) == 1000, "defaults: 10-step table, 1 kHz");
        static const struct { uint8_t tab, i; uint32_t hz; } M[] = {
            { 0, 0, 10 }, { 0, 1, 100 }, { 0, 2, 1000 }, { 0, 3, 5000 }, { 0, 4, 9000 }, { 0, 5, 10000 }, { 0, 6, 100000 },
            { 1, 0, 10 }, { 1, 1, 100 }, { 1, 2, 1000 }, { 1, 3, 5000 }, { 1, 4, 9000 }, { 1, 5, 10000 },
            { 1, 6, 12500 }, { 1, 7, 25000 }, { 1, 8, 100000 },
        };
        for (unsigned k = 0; k < sizeof M / sizeof M[0]; ++k) {
            o.step_tab = M[k].tab; o.step_i = M[k].i; settings_sanitize(&o);
            CHECK(o.step_tab == 2 && ui_steps_hz(o.step_i) == M[k].hz, "table %d index %d -> %lu Hz, want %lu",
                  M[k].tab, M[k].i, (unsigned long)ui_steps_hz(o.step_i), (unsigned long)M[k].hz);
        }
        o.step_i = 2; settings_sanitize(&o); settings_sanitize(&o);
        CHECK(o.step_i == 2 && ui_steps_hz(2) == 500, "500 Hz stays through sanitize (%d)", o.step_i);
        o.step_i = 200; settings_sanitize(&o);
        CHECK(o.step_i == 9, "an index past the table is clamped (%d)", o.step_i);
    }
    {   /* the themes replace Inverted: an old record with invert 1 starts in Dark teal, not inverted */
        typedef struct { uint32_t magic, version, len, crc; } hdr_t;
        settings_t o; settings_defaults(&o);
        CHECK(o.theme == 0 && o.invert == 0, "defaults: Dark teal, not inverted");
        o.invert = 1; o.theme = 3;
        const uint32_t old_len = (uint32_t)offsetof(settings_t, theme);   /* a record from before the themes */
        memset(fram, 0xA5, sizeof fram);
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &o, old_len);
        hdr_t h = { SET_MAGIC, SET_VERSION, old_len, settings_crc32(&o, old_len) };
        memcpy(fram + SET_FRAM_ADDR, &h, sizeof h);
        settings_t l;
        CHECK(settings_load(&l, rd) == SET_LOADED && l.theme == 0 && l.invert == 0,
              "pre-theme record with invert 1: theme %d, invert %d (want 0, 0)", l.theme, l.invert);
        l.theme = 4; CHECK(settings_save(&l, wr, rd), "save Red night");
        settings_t m; CHECK(settings_load(&m, rd) == SET_LOADED && m.theme == 4, "theme round trip (%d)", m.theme);
        m.theme = SET_NTHEMES; settings_sanitize(&m); CHECK(m.theme == 0, "a theme past the list: Dark teal (%d)", m.theme);
        m.theme = 255; settings_sanitize(&m); CHECK(m.theme == 0, "theme 255: Dark teal (%d)", m.theme);
        memset(fram, 0x00, sizeof fram);                 /* the checks below start from a blank FRAM */
    }
    {   /* PGA boost (PR #31): a 1.0 record (924 bytes) loads every field where it was, and the boost
         * stays on as it was; the setting goes after them all, so no older field moves */
        typedef struct { uint32_t magic, version, len, crc; } hdr_t;
        settings_t o; settings_defaults(&o);
        CHECK(o.pga_boost_off == 0, "defaults: PGA boost on");
        const uint32_t old_len = (uint32_t)offsetof(settings_t, pga_boost_off);
        CHECK(old_len == 924, "PGA boost after the 1.0 record's 924 bytes (%u)", (unsigned)old_len);
        o.spec_sharp = 1; o.enc_full = 1; o.fcorr_hz = 1234; o.agc_mode = AGC_SLOW; o.pga_boost_off = 1;
        memset(fram, 0xA5, sizeof fram);
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &o, old_len);
        hdr_t h = { SET_MAGIC, SET_VERSION, old_len, settings_crc32(&o, old_len) };
        memcpy(fram + SET_FRAM_ADDR, &h, sizeof h);
        settings_t l;
        CHECK(settings_load(&l, rd) == SET_LOADED && l.pga_boost_off == 0 && l.spec_sharp == 1 && l.enc_full == 1 &&
              l.fcorr_hz == 1234 && l.agc_mode == AGC_SLOW,
              "1.0 record: boost on (%d), Sharp %d, detents %d, F corr %ld, AGC %d kept",
              l.pga_boost_off, l.spec_sharp, l.enc_full, (long)l.fcorr_hz, l.agc_mode);
        l.pga_boost_off = 1; CHECK(settings_save(&l, wr, rd), "save PGA boost off");
        settings_t m; CHECK(settings_load(&m, rd) == SET_LOADED && m.pga_boost_off == 1, "PGA boost off round trip (%d)", m.pga_boost_off);
        m.pga_boost_off = 6; settings_sanitize(&m); CHECK(m.pga_boost_off == 0, "sanitize: PGA boost 0 or 1 (6 -> %d)", m.pga_boost_off);
        m.pga_boost_off = 1; settings_sanitize(&m); CHECK(m.pga_boost_off == 1, "sanitize: PGA boost off stays");
        memset(fram, 0x00, sizeof fram);
    }
    settings_t d; settings_defaults(&d); t = d; settings_sanitize(&t);
    CHECK(memcmp(&d, &t, sizeof d) == 0, "defaults survive sanitize");
    CHECK(d.wtf_auto_off == 0, "auto level on by default");
    CHECK(d.smeter_dial == 0, "S-meter: the bar by default (older records hold 0)");
    CHECK(d.voice_comp == 0, "voice compressor: off by default (older records hold 0)");
    CHECK(d.enc_full == 0, "knob detents: Half cycle by default (older records hold 0)");
    CHECK(d.spec_sharp == 0, "Sharp spectrum: off by default (older records hold 0)");
    CHECK(sizeof(settings_t) == 928, "pga_boost_off starts a new word: the record is 928 bytes (%u)", (unsigned)sizeof(settings_t));

    s.freq_hz = 14074000u; s.mode = DM_USB; settings_mem(&s, 3)->used = 1; settings_mem(&s, 3)->freq_hz = 7074000u;
    strcpy(s.mycall, "VK3TR");
    CHECK(settings_save(&s, wr, rd), "save");
    CHECK(settings_load(&t, rd) == SET_LOADED && memcmp(&s, &t, sizeof s) == 0, "round trip");
    for (unsigned a = 0; a < SET_FRAM_ADDR; ++a) CHECK(fram[a] == 0, "wrote below the area at %u", a);

    fram[SET_FRAM_ADDR + 40] ^= 1;
    CHECK(settings_load(&t, rd) == SET_BAD_CRC && t.freq_hz == 774000u, "corrupt -> defaults");

    memset(fram, 0xff, sizeof fram); fram[SET_FRAM_ADDR + 700] = 0x12;     /* stock data there? */
    CHECK(settings_load(&t, rd) == SET_FOREIGN, "foreign data detected");

    s.mode = 99; s.volume = 200; s.zoom = 3; s.bw_lo[DM_USB] = 3000; s.bw_hi[DM_USB] = 100;
    settings_sanitize(&s);
    CHECK(s.mode == DM_AM && s.volume == 63 && s.zoom == 1 && s.bw_hi[DM_USB] > s.bw_lo[DM_USB], "sanitize");
    {   /* the dial range: 10 kHz - 2 GHz (issue #26: was 50 kHz), dial and memory cells */
        settings_t v = s;
        v.freq_hz = 17200u; settings_mem(&v, 5)->used = 1; settings_mem(&v, 5)->freq_hz = 17200u; settings_mem(&v, 5)->mode = DM_CW;
        settings_sanitize(&v);
        CHECK(v.freq_hz == 17200u && settings_mem(&v, 5)->freq_hz == 17200u, "sanitize keeps 17.2 kHz (%lu)", (unsigned long)v.freq_hz);
        v.freq_hz = 9999u; settings_mem(&v, 5)->freq_hz = 0; settings_sanitize(&v);
        CHECK(v.freq_hz == 10000u && settings_mem(&v, 5)->freq_hz == 10000u, "sanitize: up to 10 kHz (%lu)", (unsigned long)v.freq_hz);
        v.freq_hz = 17200u; settings_mem(&v, 5)->freq_hz = 17200u;
        CHECK(settings_save(&v, wr, rd), "save 17.2 kHz");
        settings_t w; CHECK(settings_load(&w, rd) == SET_LOADED && w.freq_hz == 17200u && settings_mem(&w, 5)->freq_hz == 17200u,
                            "17.2 kHz round trip (%lu)", (unsigned long)w.freq_hz);
        /* the tuner LO: dial - 12 kHz down to a 38 kHz LO; below, the LO above the dial, >= 38 kHz,
         * and never closer than the shift to the dial (no uint32_t wrap at a 10 kHz dial) */
        CHECK(tuner_lo_hz(14074000u, 12000u) == 14062000u, "LO: dial - 12 kHz");
        CHECK(tuner_lo_hz(50000u, 12000u) == 38000u, "LO at a 50 kHz dial: 38 kHz, as before");
        CHECK(tuner_lo_hz(49999u, 12000u) == 61999u, "LO at 49.999 kHz: above the dial");
        CHECK(tuner_lo_hz(17200u, 12000u) == 38000u, "LO at 17.2 kHz: 38 kHz (%lu)", (unsigned long)tuner_lo_hz(17200u, 12000u));
        CHECK(tuner_lo_hz(10000u, 12000u) == 38000u, "LO at 10 kHz: 38 kHz, no wrap");
        CHECK(tuner_lo_hz(100000000u, 0) == 100000000u && tuner_lo_hz(20000u, 0) == 38000u, "LO with no shift (WFM)");
        /* wide-view segments: home + offset, but not below 38 kHz (it wrapped to ~4.29 GHz) */
        CHECK(tuner_seg_lo_hz(14062000u, -420000) == 13642000u && tuner_seg_lo_hz(14062000u, 420000) == 14482000u, "segment LO: home + offset");
        CHECK(tuner_seg_lo_hz(38000u, -180000) == 38000u && tuner_seg_lo_hz(38000u, -60000) == 38000u, "segment LO below 38 kHz: 38 kHz, no wrap");
        CHECK(tuner_seg_lo_hz(418000u, -420000) == 38000u && tuner_seg_lo_hz(458000u, -420000) == 38000u &&
              tuner_seg_lo_hz(500000u, -420000) == 80000u, "segment LO near the edge");
        for (uint32_t f = SET_FREQ_MIN_HZ; f < 200000u; f += 100u) {
            uint32_t lo = tuner_lo_hz(f, 12000u), d = lo > f ? lo - f : f - lo;
            if (lo < SET_LO_MIN_HZ || d < 12000u || d > 40000u) { CHECK(0, "LO at %lu Hz: %lu", (unsigned long)f, (unsigned long)lo); break; }
        }
    }
    s.wtf_auto_off = 3; settings_sanitize(&s); CHECK(s.wtf_auto_off == 1, "sanitize: auto level off stays 1");
    s.wtf_auto_off = 0;
    s.smeter_dial = 3; settings_sanitize(&s); CHECK(s.smeter_dial == 1, "sanitize: S-meter style stays 0 or 1");
    s.smeter_dial = 0;
    s.voice_comp = 2; settings_sanitize(&s); CHECK(s.voice_comp == 2, "sanitize: voice comp 2 stays");
    s.voice_comp = 9; settings_sanitize(&s); CHECK(s.voice_comp == 0, "sanitize: voice comp out of range is off");
    s.voice_comp = 0;
    s.enc_full = 1; settings_sanitize(&s); CHECK(s.enc_full == 1, "sanitize: Full cycle stays");
    s.enc_full = 7; settings_sanitize(&s); CHECK(s.enc_full == 0, "sanitize: knob detents out of range is Half cycle");
    s.enc_full = 0;
    s.spec_sharp = 1; settings_sanitize(&s); CHECK(s.spec_sharp == 1, "sanitize: Sharp stays on");
    s.spec_sharp = 5; settings_sanitize(&s); CHECK(s.spec_sharp == 1, "sanitize: Sharp is 0 or 1 (5 -> %d)", s.spec_sharp);
    s.spec_sharp = 0;
    for (int z = 0; z < 3; ++z) {                     /* the narrow widths are kept */
        static const uint8_t ZN[3] = { ZOOM_N20, ZOOM_N10, ZOOM_N5 };
        s.zoom = ZN[z]; settings_sanitize(&s);
        CHECK(s.zoom == ZN[z], "sanitize keeps zoom %u", ZN[z]);
    }
    s.zoom = 21; settings_sanitize(&s); CHECK(s.zoom == 1, "sanitize: zoom 21 -> 1");
    CHECK(settings_crc32("123456789", 9) == 0xCBF43926u, "crc32 check value");

    /* BAND memory pages 3 and 4: NAVTEX and BoM radiofax by default, USB */
    {
        settings_t m; settings_defaults(&m);
        CHECK(settings_mem(&m, 31)->used == 0 && settings_mem(&m, 32)->used && settings_mem(&m, 33)->freq_hz == 517000u && settings_mem(&m, 41)->freq_hz == 22375000u &&
              !settings_mem(&m, 42)->used, "page 3: NAVTEX");
        CHECK(settings_mem(&m, 48)->freq_hz == 2626100u && settings_mem(&m, 52)->freq_hz == 20467100u && settings_mem(&m, 53)->freq_hz == 5753100u &&
              settings_mem(&m, 57)->freq_hz == 18058100u && settings_mem(&m, 57)->mode == DM_USB && !settings_mem(&m, 58)->used, "page 4: VMC then VMW");
        CHECK(settings_mem_page(&m, 59, DEC_NAVTEX) == 5 && settings_mem(&m, 63)->freq_hz == 6313000u, "a page fill stops at the last cell");
        CHECK(settings_mem_page(&m, 0, DEC_FT8) == 0 && !settings_mem(&m, 0)->used, "no list: nothing written");
    }

    /* AM presets: broadcast by default, the AM tile swaps them and keeps each one's edges */
    settings_t a; settings_defaults(&a);
    CHECK(a.am_bc == 1 && a.bw_lo[DM_AM] == AM_BC_LO && a.bw_hi[DM_AM] == AM_BC_HI &&
          a.am_alt_lo == AM_HAM_LO && a.am_alt_hi == AM_HAM_HI, "AM defaults: broadcast 0..6000, amateur 100..3000 stored");
    settings_am_toggle(&a);
    CHECK(a.am_bc == 0 && a.bw_lo[DM_AM] == AM_HAM_LO && a.bw_hi[DM_AM] == AM_HAM_HI, "AM toggle -> amateur");
    a.bw_hi[DM_AM] = 2500;                                    /* FLT edit in the amateur preset */
    settings_am_toggle(&a);
    CHECK(a.am_bc == 1 && a.bw_hi[DM_AM] == AM_BC_HI && a.am_alt_hi == 2500, "AM toggle back keeps both presets' edges");

    /* AM memory recall picks the preset by width and leaves the other alone */
    {
        settings_t r; settings_defaults(&r);
        settings_am_toggle(&r);                               /* amateur active */
        settings_am_recall(&r, 0, 5000);
        CHECK(r.am_bc == 1 && r.bw_hi[DM_AM] == 5000 && r.am_alt_lo == AM_HAM_LO && r.am_alt_hi == AM_HAM_HI,
              "wide AM memory -> broadcast preset, amateur kept");
        settings_am_recall(&r, 200, 2500);
        CHECK(r.am_bc == 0 && r.bw_hi[DM_AM] == 2500 && r.am_alt_hi == 5000, "narrow AM memory -> amateur preset");
    }

    /* the bench record: presets present but both 0..4500 (a recalled old memory), M11 0..4500 */
    {
        typedef struct { uint32_t magic, version, len, crc; } hdr_t;
        settings_t o; settings_defaults(&o);
        o.am_bc = 1; o.bw_lo[DM_AM] = 0; o.bw_hi[DM_AM] = 4500; o.am_alt_lo = 0; o.am_alt_hi = 4500;
        *settings_mem(&o, 10) = (mem_cell_t){ .freq_hz = 774000u, .mode = DM_AM, .used = 1, .bw_lo = 0, .bw_hi = 4500 };
        uint32_t old_len = (uint32_t)offsetof(settings_t, am_fixed);
        memset(fram, 0xA5, sizeof fram);
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &o, old_len);
        hdr_t h = { SET_MAGIC, SET_VERSION, old_len, settings_crc32(&o, old_len) };
        memcpy(fram + SET_FRAM_ADDR, &h, sizeof h);
        settings_t l;
        CHECK(settings_load(&l, rd) == SET_LOADED, "bench record loads");
        CHECK(l.am_bc == 1 && l.bw_lo[DM_AM] == AM_BC_LO && l.bw_hi[DM_AM] == AM_BC_HI &&
              l.am_alt_lo == AM_HAM_LO && l.am_alt_hi == AM_HAM_HI && l.am_fixed == 1, "both AM presets repaired");
        CHECK(settings_mem(&l, 10)->bw_lo == 0 && settings_mem(&l, 10)->bw_hi == AM_BC_HI && settings_mem(&l, 33)->bw_hi == 2800, "AM memory 0..4500 -> 0..6000, others kept");
        /* once repaired and saved, a deliberate 0..4500 stays */
        l.bw_hi[DM_AM] = 4500; settings_mem(&l, 10)->bw_hi = 4500;
        hdr_t h2 = { SET_MAGIC, SET_VERSION, sizeof l, settings_crc32(&l, sizeof l) };
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &l, sizeof l); memcpy(fram + SET_FRAM_ADDR, &h2, sizeof h2);
        settings_t l2;
        CHECK(settings_load(&l2, rd) == SET_LOADED && l2.bw_hi[DM_AM] == 4500 && settings_mem(&l2, 10)->bw_hi == 4500, "repair runs once");
    }

    /* a record saved before the AM presets: shorter, AM at the old default 0..4500 */
    {
        typedef struct { uint32_t magic, version, len, crc; } hdr_t;
        settings_t o; settings_defaults(&o);
        o.bw_lo[DM_AM] = 0; o.bw_hi[DM_AM] = 4500; o.freq_hz = 774000u;
        uint32_t old_len = (uint32_t)offsetof(settings_t, am_bc);
        memset(fram, 0xA5, sizeof fram);                      /* garbage past the old record */
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &o, old_len);
        hdr_t h = { SET_MAGIC, SET_VERSION, old_len, settings_crc32(&o, old_len) };
        memcpy(fram + SET_FRAM_ADDR, &h, sizeof h);
        CHECK(settings_load(&t, rd) == SET_LOADED, "old record loads");
        CHECK(t.am_bc == 1 && t.bw_hi[DM_AM] == AM_BC_HI && t.am_alt_lo == AM_HAM_LO && t.am_alt_hi == AM_HAM_HI,
              "old record: AM presets from defaults, 0..4500 widened to 6000 (got bc %u, %d..%d, alt %d..%d)",
              t.am_bc, t.bw_lo[DM_AM], t.bw_hi[DM_AM], t.am_alt_lo, t.am_alt_hi);
        o.bw_hi[DM_AM] = 3800;                                /* the owner's own width stays */
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &o, old_len);
        h.crc = settings_crc32(&o, old_len); memcpy(fram + SET_FRAM_ADDR, &h, sizeof h);
        CHECK(settings_load(&t, rd) == SET_LOADED && t.bw_hi[DM_AM] == 3800, "old record: a chosen AM width is kept");
    }
    /* a record saved before 64 memories (50 cells): its cells load, the 14 new ones are empty */
    {
        typedef struct { uint32_t magic, version, len, crc; } hdr_t;
        settings_t o; settings_defaults(&o);
        for (unsigned i = 50; i < SET_NMEM; ++i) memset(settings_mem(&o, i), 0, sizeof(mem_cell_t));
        *settings_mem(&o, 49) = (mem_cell_t){ .freq_hz = 18058100u, .mode = DM_USB, .used = 1, .bw_lo = 100, .bw_hi = 2800 };
        o.am_fixed = 1; o.font = 1;
        uint32_t old_len = (uint32_t)offsetof(settings_t, mem_b);
        CHECK(old_len >= offsetof(settings_t, font) + 1, "mem_b after every older field");
        memset(fram, 0xA5, sizeof fram);
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &o, old_len);
        hdr_t h = { SET_MAGIC, SET_VERSION, old_len, settings_crc32(&o, old_len) };
        memcpy(fram + SET_FRAM_ADDR, &h, sizeof h);
        CHECK(settings_load(&t, rd) == SET_LOADED, "50-memory record loads");
        int used_b = 0; for (unsigned i = 50; i < SET_NMEM; ++i) used_b += settings_mem(&t, i)->used;
        CHECK(settings_mem(&t, 49)->used && settings_mem(&t, 49)->freq_hz == 18058100u && t.font == 1 && used_b == 0,
              "50-memory record: M50 and later fields kept, M51..M64 empty (%d used)", used_b);
        settings_mem(&t, 63)->used = 1; settings_mem(&t, 63)->freq_hz = 145000000u;
        CHECK(settings_save(&t, wr, rd), "save with 64 memories");
        settings_t u; CHECK(settings_load(&u, rd) == SET_LOADED && settings_mem(&u, 63)->used && settings_mem(&u, 63)->freq_hz == 145000000u,
                            "M64 round trip");
        CHECK(settings_mem(&u, 64) == NULL, "no cell 65");
    }
    {   /* Manual gain: a record saved before it, whole length with zero padding where man_gain sits,
         * loads the old fixed +20 dB, not 0 dB; one saved with -45 dB keeps it */
        typedef struct { uint32_t magic, version, len, crc; } hdr_t;
        settings_t o; settings_defaults(&o);
        o.man_gain = 0; o.man_gain_ok = 0; o.touch_filter = 2;
        memset(fram, 0xA5, sizeof fram);
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &o, sizeof o);
        hdr_t h = { SET_MAGIC, SET_VERSION, (uint32_t)sizeof o, settings_crc32(&o, sizeof o) };
        memcpy(fram + SET_FRAM_ADDR, &h, sizeof h);
        CHECK(settings_load(&t, rd) == SET_LOADED && t.man_gain == 20 && t.man_gain_ok == 1 && t.touch_filter == 2,
              "record from before Manual gain: +20 dB (%d), later fields kept", t.man_gain);
        t.man_gain = -45;
        CHECK(settings_save(&t, wr, rd), "save with Manual gain");
        settings_t u; CHECK(settings_load(&u, rd) == SET_LOADED && u.man_gain == -45, "Manual gain -45 dB round trip (%d)", u.man_gain);
        u.man_gain = -100; settings_sanitize(&u); CHECK(u.man_gain == 20, "Manual gain out of range -> +20 (%d)", u.man_gain);
    }
    {   /* ISM channel: a record from before it (zeros where ism_bw sits) loads +-20 kHz; +-40 kHz and
         * +-10 kHz saved stay */
        typedef struct { uint32_t magic, version, len, crc; } hdr_t;
        settings_t o; settings_defaults(&o);
        CHECK(o.ism_bw == 1 && o.ism_bw_ok == 1, "ISM channel default +-20 kHz");
        o.ism_bw = 0; o.ism_bw_ok = 0;
        memset(fram, 0xA5, sizeof fram);
        memcpy(fram + SET_FRAM_ADDR + sizeof(hdr_t), &o, sizeof o);
        hdr_t h = { SET_MAGIC, SET_VERSION, (uint32_t)sizeof o, settings_crc32(&o, sizeof o) };
        memcpy(fram + SET_FRAM_ADDR, &h, sizeof h);
        CHECK(settings_load(&t, rd) == SET_LOADED && t.ism_bw == 1 && t.ism_bw_ok == 1, "record from before the ISM channel: +-20 kHz (%d)", t.ism_bw);
        for (int v = 0; v <= 2; v += 2) {
            t.ism_bw = (uint8_t)v;
            CHECK(settings_save(&t, wr, rd), "save with ISM channel");
            settings_t u; CHECK(settings_load(&u, rd) == SET_LOADED && u.ism_bw == v, "ISM channel %d round trip (%d)", v, u.ism_bw);
        }
        t.ism_bw = 7; settings_sanitize(&t); CHECK(t.ism_bw == 1, "ISM channel out of range -> +-20 kHz (%d)", t.ism_bw);
    }
    {   /* touch calibration: a record from before it (zeros in its place) means no correction */
        settings_t o; settings_defaults(&o);
        CHECK(o.tc_kx == 4096 && o.tc_ky == 4096 && o.tc_ox == 0 && o.tc_oy == 0, "touch: defaults no correction");
        o.tc_kx = o.tc_ky = o.tc_ox = o.tc_oy = 0; settings_sanitize(&o);
        CHECK(o.tc_kx == 4096 && o.tc_ky == 4096 && o.tc_ox == 0 && o.tc_oy == 0, "touch: zeros (an older record) -> no correction");
        o.tc_kx = -4300; o.tc_ox = 495; o.tc_ky = 9000; o.tc_oy = 12; settings_sanitize(&o);
        CHECK(o.tc_kx == -4300 && o.tc_ox == 495 && o.tc_ky == 4096 && o.tc_oy == 0, "touch: a mirrored axis kept, a scale of 2.2 refused");
    }
    {   /* the map centre: 0..3, anything else back to the Pacific */
        settings_t o; settings_defaults(&o);
        CHECK(o.map_centre == 0, "map centre defaults to the Pacific");
        o.map_centre = 3; settings_sanitize(&o); CHECK(o.map_centre == 3, "map centre 3 kept");
        o.map_centre = 9; settings_sanitize(&o); CHECK(o.map_centre == 0, "map centre 9 -> 0");
    }
    {   /* waterfall gamma: 10 (linear) by default; 0 (an older record) -> 10; 5..20 */
        settings_t o; settings_defaults(&o);
        CHECK(o.wtf_gamma == 10, "waterfall gamma defaults to 1.0");
        o.wtf_gamma = 0; settings_sanitize(&o); CHECK(o.wtf_gamma == 10, "gamma 0 (older record) -> 10");
        o.wtf_gamma = 3; settings_sanitize(&o); CHECK(o.wtf_gamma == 5, "gamma 3 -> 5");
        o.wtf_gamma = 99; settings_sanitize(&o); CHECK(o.wtf_gamma == 20, "gamma 99 -> 20");
    }
    {   /* the memories as a blob for the browser page */
        static settings_t a, b; static uint8_t bl[SET_MEM_BLOB_LEN], bad[SET_MEM_BLOB_LEN];
        settings_defaults(&a); settings_defaults(&b);
        int n = settings_mem_export(&a, bl);
        CHECK(n == SET_MEM_BLOB_LEN, "memory blob length %d", n);
        mem_cell_t *c = settings_mem(&b, 3); c->used = 1; c->freq_hz = 7123456u; c->mode = DM_LSB; c->bw_lo = 300; c->bw_hi = 2700;
        c = settings_mem(&b, 60); c->used = 1; c->freq_hz = 145500000u; c->mode = DM_NFM; c->bw_lo = 0; c->bw_hi = 5000;
        CHECK(settings_mem_import(&b, bl, n), "own blob imports");
        CHECK(!settings_mem(&b, 3)->used && !settings_mem(&b, 60)->used, "import replaces all cells");
        settings_mem(&a, 5)->used = 1; settings_mem(&a, 5)->freq_hz = 14230000u; settings_mem(&a, 5)->mode = DM_USB;
        settings_mem(&a, 5)->bw_lo = 200; settings_mem(&a, 5)->bw_hi = 2800;
        settings_mem(&a, 63)->used = 1; settings_mem(&a, 63)->freq_hz = 774000u; settings_mem(&a, 63)->mode = DM_AM;
        settings_mem(&a, 63)->bw_lo = -100; settings_mem(&a, 63)->bw_hi = 4500;
        n = settings_mem_export(&a, bl);
        CHECK(settings_mem_import(&b, bl, n), "edited blob imports");
        CHECK(settings_mem(&b, 5)->used && settings_mem(&b, 5)->freq_hz == 14230000u && settings_mem(&b, 5)->mode == DM_USB &&
              settings_mem(&b, 5)->bw_lo == 200 && settings_mem(&b, 5)->bw_hi == 2800, "cell 5 arrives");
        CHECK(settings_mem(&b, 63)->used && settings_mem(&b, 63)->bw_lo == -100 && settings_mem(&b, 63)->freq_hz == 774000u, "cell 63 arrives (past the first 50)");
        static settings_t keep; keep = b;
        memcpy(bad, bl, sizeof bad); bad[2 + 10 * 5 + 4] = 9;                       /* a mode that does not exist */
        CHECK(!settings_mem_import(&b, bad, n) && !memcmp(&keep, &b, sizeof b), "bad mode refused, nothing changed");
        memcpy(bad, bl, sizeof bad); bad[2 + 10 * 5 + 0] = 0; bad[2 + 10 * 5 + 1] = 0; bad[2 + 10 * 5 + 2] = 0; bad[2 + 10 * 5 + 3] = 0;
        CHECK(!settings_mem_import(&b, bad, n), "0 Hz refused");
        memcpy(bad, bl, sizeof bad); bad[2 + 10 * 5 + 6] = 0xE8; bad[2 + 10 * 5 + 7] = 0x03; bad[2 + 10 * 5 + 8] = 0xE8; bad[2 + 10 * 5 + 9] = 0x03;   /* lo 1000 = hi 1000 */
        CHECK(!settings_mem_import(&b, bad, n), "empty passband refused");
        CHECK(!settings_mem_import(&b, bl, n - 1) && !memcmp(&keep, &b, sizeof b), "short blob refused");
        memcpy(bad, bl, sizeof bad); bad[0] = 2;
        CHECK(!settings_mem_import(&b, bad, n), "unknown format refused");
    }
    printf(fails ? "settings: FAILED\n" : "settings: OK\n");
    return fails;
}
