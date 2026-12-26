/* test_band_plan.c — decoder presets: this band, nearest band, 20 m, stay. */
#include "band_plan.h"
#include "settings.h"
#include <stdio.h>
#include <string.h>

static uint8_t s_fram[0x8000];
static bool fr(uint16_t a, void *d, uint32_t n) { memcpy(d, s_fram + a, n); return true; }
static bool fw(uint16_t a, const void *s, uint32_t n) { memcpy(s_fram + a, s, n); return true; }

static int fails;
static void chk(const char *what, int dec, uint32_t cur, uint8_t mode0, uint32_t want_hz, int want_mode)
{
    uint32_t hz; uint8_t mode = mode0;
    band_plan_preset(dec, cur, &hz, &mode);
    int ok = hz == want_hz && mode == want_mode;
    printf("  %s  %-34s %10lu -> %10lu mode %d%s\n", ok ? "ok  " : "FAIL", what, (unsigned long)cur,
           (unsigned long)hz, mode, ok ? "" : " (unexpected)");
    if (!ok) fails++;
}

int main(void)
{
    /* 1. the decoder's frequency in the current band */
    chk("FT8 on 40 m",               DEC_FT8,  7083000u,   DM_AM,  7074000u,   DM_USB);
    chk("FT8 on 6 m",                DEC_FT8,  50150000u,  DM_USB, 50313000u,  DM_USB);
    chk("WSPR on 20 m",              DEC_WSPR, 14200000u,  DM_LSB, 14095600u,  DM_USB);
    chk("CW on 30 m",                DEC_CW,   10130000u,  DM_USB, 10116000u,  DM_CW);
    chk("RTTY on 15 m",              DEC_RTTY, 21300000u,  DM_USB, 21085000u,  DM_LSB);
    chk("SSTV on 2 m (ISS)",         DEC_SSTV, 146500000u, DM_USB, 145800000u, DM_NFM);
    /* 2. nearest band */
    chk("FT8 from 7.4 MHz (SW BC)",  DEC_FT8,  7400000u,   DM_AM,  7074000u,   DM_USB);
    chk("FT8 from 100 MHz (FM BC)",  DEC_FT8,  100000000u, DM_WFM, 144174000u, DM_USB);
    chk("FT8 from 600 kHz (MW BC)",  DEC_FT8,  600000u,    DM_AM,  1840000u,   DM_USB);
    chk("CW from 13.9 MHz",          DEC_CW,   13900000u,  DM_AM,  14060000u,  DM_CW);
    /* 3. 20 m when neither the current nor the nearest band has one */
    chk("SSTV on 6 m -> 20 m",       DEC_SSTV, 50150000u,  DM_USB, 14230000u,  DM_USB);
    chk("RTTY on 2 m -> 20 m",       DEC_RTTY, 145000000u, DM_NFM, 14085000u,  DM_LSB);
    chk("FT4 on 160 m -> 20 m",      DEC_FT4,  1850000u,   DM_LSB, 14080000u,  DM_USB);
    chk("WSPR on 60 m (AU: no slot)", DEC_WSPR, 5360000u,   DM_USB, 14095600u,  DM_USB);
    /* single-channel services */
    chk("APRS from HF",              DEC_APRS, 7074000u,   DM_USB, 145175000u, DM_NFM);
    chk("AIS",                       DEC_AIS,  145175000u, DM_NFM, 162000000u, DM_NFM);
    chk("MESH",                      DEC_MESH, 14074000u,  DM_USB, 919875000u, DM_NFM);
    chk("ISM -> 433.920 AM",         DEC_ISM,  7074000u,   DM_USB, 433920000u, DM_AM);
    chk("HORUS",                     DEC_HORUS, 403000000u, DM_NFM, 434198500u, DM_USB);
    /* stay */
    chk("SONDE in 400-406 stays",    DEC_SONDE, 403250000u, DM_USB, 403250000u, DM_NFM);
    chk("SONDE from HF -> 401.5",    DEC_SONDE, 14074000u,  DM_USB, 401500000u, DM_NFM);
    chk("SONDE from 70 cm -> 401.5", DEC_SONDE, 434198500u, DM_USB, 401500000u, DM_NFM);
    chk("POCSAG -> 148.3375",        DEC_POCSAG, 145175000u, DM_AM, 148337500u, DM_NFM);
    chk("POCSAG from HF -> 148.3375", DEC_POCSAG, 7074000u,  DM_USB, 148337500u, DM_NFM);
    chk("OFF stays, mode kept",      DEC_OFF,  7074000u,   DM_USB, 7074000u,   DM_USB);
    /* NAVTEX / WEFAX: the nearest listed frequency, USB */
    chk("NAVTEX from MW 774 kHz",    DEC_NAVTEX, 774000u,  DM_AM,  517000u,    DM_USB);
    chk("NAVTEX from 40 m",          DEC_NAVTEX, 7074000u, DM_USB, 6313000u,   DM_USB);
    chk("NAVTEX on 4209.5 stays",    DEC_NAVTEX, 4208500u, DM_USB, 4208500u,   DM_USB);
    chk("WEFAX from 40 m -> VMW 7535", DEC_WEFAX, 7074000u, DM_USB, 7533100u,  DM_USB);
    chk("WEFAX from 20 m -> VMC 13920", DEC_WEFAX, 14074000u, DM_LSB, 13918100u, DM_USB);
    chk("WEFAX from MW -> VMC 2628", DEC_WEFAX, 774000u,   DM_AM,  2626100u,   DM_USB);

    /* band change (BAND memory recall) with a decoder on: snap within the band only */
    struct { const char *what; int dec; uint32_t hz; uint8_t mode0; bool snap; uint32_t want_hz; int want_mode; } S[] = {
        { "FT8, 20 m memory 14.200 LSB",  DEC_FT8,    14200000u, DM_LSB, true,  14074000u,  DM_USB },
        { "FT4, 40 m memory 7.150",       DEC_FT4,     7150000u, DM_LSB, true,   7047500u,  DM_USB },
        { "WSPR, 30 m memory",            DEC_WSPR,   10120000u, DM_CW,  true,  10138700u,  DM_USB },
        { "CW, 80 m memory 3.700",        DEC_CW,      3700000u, DM_LSB, true,   3560000u,  DM_CW  },
        { "RTTY, 60 m (no RTTY freq)",    DEC_RTTY,    5357000u, DM_USB, false,  5357000u,  DM_USB },
        { "FT8, MW broadcast memory",     DEC_FT8,      774000u, DM_AM,  false,   774000u,  DM_AM  },
        { "FT8, 7.4 MHz SW broadcast",    DEC_FT8,     7400000u, DM_AM,  false,  7400000u,  DM_AM  },
        { "SSTV, 2 m memory -> ISS",      DEC_SSTV,  146500000u, DM_NFM, true, 145800000u,  DM_NFM },
        { "APRS, 2 m memory -> 145.175",  DEC_APRS,  147000000u, DM_NFM, true, 145175000u,  DM_NFM },
        { "APRS, 70 cm memory stays",     DEC_APRS,  439000000u, DM_NFM, false, 439000000u, DM_NFM },
        { "HORUS, 70 cm memory",          DEC_HORUS, 439000000u, DM_NFM, true, 434198500u,  DM_USB },
        { "SONDE, 403 MHz never snaps",   DEC_SONDE, 403250000u, DM_NFM, false, 403250000u, DM_NFM },
        { "AIS, outside amateur bands",   DEC_AIS,   156800000u, DM_NFM, false, 156800000u, DM_NFM },
        { "decoder off",                  DEC_OFF,    14200000u, DM_LSB, false, 14200000u,  DM_LSB },
        { "WEFAX, memory on 11030 (assigned)", DEC_WEFAX, 11030000u, DM_AM, true, 11028100u, DM_USB },
        { "WEFAX, 7.4 MHz memory: too far", DEC_WEFAX,  7400000u, DM_AM,  false,  7400000u,  DM_AM  },
        { "NAVTEX, memory on 518 kHz",    DEC_NAVTEX,   518000u, DM_AM,  true,    517000u,  DM_USB },
    };
    for (unsigned i = 0; i < sizeof S / sizeof S[0]; ++i) {
        uint32_t hz; uint8_t mode = S[i].mode0;
        bool sn = band_plan_snap(S[i].dec, S[i].hz, &hz, &mode);
        int ok = sn == S[i].snap && hz == S[i].want_hz && mode == S[i].want_mode;
        printf("  %s  snap: %-30s %10lu -> %10lu mode %d%s\n", ok ? "ok  " : "FAIL", S[i].what, (unsigned long)S[i].hz,
               (unsigned long)hz, mode, ok ? "" : " (unexpected)");
        if (!ok) fails++;
    }

    int n;
    const uint32_t *l = band_plan_list(DEC_WEFAX, &n);
    if (n != 10 || l[0] != 2626100u || l[5] != 5753100u) { printf("  FAIL WEFAX list\n"); fails++; }
    l = band_plan_list(DEC_NAVTEX, &n);
    if (n != 10 || l[1] != 517000u) { printf("  FAIL NAVTEX list\n"); fails++; }
    if (band_plan_list(DEC_FT8, &n) || n) { printf("  FAIL FT8 has no list\n"); fails++; }

    const band_t *b = band_of(14074000u);
    if (!b || b->lo_hz != 14000000u) { printf("  FAIL band_of 20 m\n"); fails++; }
    if (band_of(100000000u)) { printf("  FAIL band_of FM broadcast\n"); fails++; }
    /* the editable lists: export / import round trip, validation, the FRAM record */
    {
        static uint8_t blob[BP_BLOB_MAX], bad[BP_BLOB_MAX];
        int bn = band_plan_export(blob);
        if (bn < 100 || bn > BP_BLOB_MAX) { printf("  FAIL blob size %d\n", bn); fails++; }
        if (!band_plan_import(blob, bn)) { printf("  FAIL own blob refused\n"); fails++; }
        int bn2 = band_plan_export(bad);
        if (bn2 != bn || memcmp(bad, blob, (size_t)bn)) { printf("  FAIL round trip differs\n"); fails++; }
        memcpy(bad, blob, (size_t)bn); bad[0] = 3;
        if (band_plan_import(bad, bn)) { printf("  FAIL unknown format accepted\n"); fails++; }
        if (band_plan_import(blob, bn - 1)) { printf("  FAIL short blob accepted\n"); fails++; }
        /* format 2: u8 2, u8 lists; per list u8 decoder, u8 kind, u8 n, entries. FT8 is the first list */
        if (blob[0] != 2 || blob[1] != 15 || blob[2] != DEC_FT8 || blob[3] != 0) { printf("  FAIL format 2 header\n"); fails++; }
        memcpy(bad, blob, (size_t)bn); bad[5 + 4] = 99;                              /* FT8 first mode: not a mode */
        if (band_plan_import(bad, bn)) { printf("  FAIL bad mode accepted\n"); fails++; }
        memcpy(bad, blob, (size_t)bn); bad[5] = bad[6] = bad[7] = bad[8] = 0;        /* FT8 first entry 0 Hz */
        if (band_plan_import(bad, bn)) { printf("  FAIL 0 Hz accepted\n"); fails++; }
        memcpy(bad, blob, (size_t)bn); bad[3] = 1;                                   /* FT8 as a Hz-only list */
        if (band_plan_import(bad, bn)) { printf("  FAIL wrong kind accepted\n"); fails++; }
        /* edits, labelled: APRS moved, FT8 emptied, NAVTEX and the rest left out, a list from a
         * later firmware (decoder 200) skipped */
        static uint8_t ed[BP_BLOB_MAX]; int w = 0;
        const uint32_t f = 144825000u;
        ed[w++] = 2; ed[w++] = 4;
        ed[w++] = DEC_APRS; ed[w++] = 0; ed[w++] = 1;
        ed[w++] = (uint8_t)f; ed[w++] = (uint8_t)(f >> 8); ed[w++] = (uint8_t)(f >> 16); ed[w++] = (uint8_t)(f >> 24); ed[w++] = DM_NFM;
        ed[w++] = 200; ed[w++] = 1; ed[w++] = 2;                                     /* unknown: 2 x u32, skipped */
        for (int k = 0; k < 8; ++k) ed[w++] = 0x11;
        ed[w++] = DEC_FT8; ed[w++] = 0; ed[w++] = 0;                                 /* FT8: none */
        ed[w++] = 201; ed[w++] = 0; ed[w++] = 0;                                     /* unknown, empty */
        int nnx; band_plan_list(DEC_NAVTEX, &nnx);
        if (!band_plan_import(ed, w)) { printf("  FAIL edited blob refused\n"); fails++; }
        int nnx2; const uint32_t *nx = band_plan_list(DEC_NAVTEX, &nnx2);
        if (nnx2 != nnx || nx[0] != 489000u) { printf("  FAIL a list left out changed (NAVTEX %d)\n", nnx2); fails++; }
        {   /* the same list twice: refused, nothing changes */
            static uint8_t two[64]; int t = 0;
            two[t++] = 2; two[t++] = 2;
            for (int k = 0; k < 2; ++k) { two[t++] = DEC_ISM; two[t++] = 0; two[t++] = 1; two[t++] = 0x40; two[t++] = 0x4b; two[t++] = 0x4c; two[t++] = 0; two[t++] = DM_AM; }
            if (band_plan_import(two, t)) { printf("  FAIL a list twice accepted\n"); fails++; }
        }
        {   /* format 1 (DL8LDN's first, positional), as an older page or record sends it: the
             * current lists, NAVTEX's first entry changed */
            static uint8_t f1[BP_BLOB_MAX]; int t = 0, r = 2;
            f1[t++] = 1;
            for (int k = 0; k < 15; ++k) {
                const int kind = blob[r + 1], n = blob[r + 2], sz = n * (kind ? 4 : 5);
                f1[t++] = (uint8_t)n; memcpy(f1 + t, blob + r + 3, (size_t)sz);
                if (k == 13) { f1[t] = 0x58; f1[t + 1] = 0x7c; f1[t + 2] = 0x07; f1[t + 3] = 0; }   /* 490.584 kHz */
                t += sz; r += 3 + sz;
            }
            if (!band_plan_import(f1, t)) { printf("  FAIL format 1 refused\n"); fails++; }
            const uint32_t *x = band_plan_list(DEC_NAVTEX, &nnx2);
            if (x[0] != 490584u) { printf("  FAIL format 1 NAVTEX (%lu)\n", (unsigned long)x[0]); fails++; }
            band_plan_reset();
            if (!band_plan_import(ed, w)) { printf("  FAIL edited blob refused again\n"); fails++; }
        }
        uint32_t hz; uint8_t md = DM_USB;
        band_plan_preset(DEC_APRS, 7074000u, &hz, &md);
        if (hz != 144825000u) { printf("  FAIL APRS edit not used (%lu)\n", (unsigned long)hz); fails++; }
        if (band_plan_preset(DEC_FT8, 7083000u, &hz, &md) || hz != 7083000u) { printf("  FAIL empty FT8 list should stay\n"); fails++; }
        /* FRAM: blank -> save -> load back; a damaged record */
        memset(s_fram, 0xff, sizeof s_fram);
        if (band_plan_load(fr) != SET_BLANK) { printf("  FAIL blank FRAM\n"); fails++; }
        if (!band_plan_save(fw)) { printf("  FAIL save\n"); fails++; }
        band_plan_reset();
        band_plan_preset(DEC_APRS, 7074000u, &hz, &md);
        if (hz != 145175000u) { printf("  FAIL reset\n"); fails++; }
        if (band_plan_load(fr) != SET_LOADED) { printf("  FAIL load\n"); fails++; }
        band_plan_preset(DEC_APRS, 7074000u, &hz, &md);
        if (hz != 144825000u) { printf("  FAIL load did not bring the edit back\n"); fails++; }
        s_fram[BP_FRAM_ADDR + 20] ^= 0x55;
        if (band_plan_load(fr) != SET_BAD_CRC) { printf("  FAIL damaged record\n"); fails++; }
        memset(s_fram, 0xff, sizeof s_fram); s_fram[BP_FRAM_ADDR + 100] = 1;
        if (band_plan_load(fr) != SET_FOREIGN) { printf("  FAIL foreign data\n"); fails++; }
        band_plan_reset();
    }
    printf(fails ? "band_plan: FAILED\n" : "band_plan: all passed\n");
    return fails != 0;
}
