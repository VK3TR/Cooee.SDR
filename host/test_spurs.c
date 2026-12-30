/* test_spurs: the monitor's spur list in the FRAM (app/spurs.c): round trip, blank, foreign and
 * damaged areas, no byte written outside 0x4680-0x47FF, and the band plan's area still reads as
 * blank (so it may be written) with a spur record beside it. */
#include "spurs.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static uint8_t s_fram[0x8000];
static bool fr(uint16_t a, void *d, uint32_t n) { if ((uint32_t)a + n > sizeof s_fram) return false; memcpy(d, s_fram + a, n); return true; }
static bool fw(uint16_t a, const void *s, uint32_t n) { if ((uint32_t)a + n > sizeof s_fram) return false; memcpy(s_fram + a, s, n); return true; }

int main(void)
{
    static sigmon_spur_t s[SIGMON_SPUR_CAP], r[SIGMON_SPUR_CAP];
    int n = -1;
    memset(s_fram, 0xff, sizeof s_fram);
    CHECK(spurs_load(fr, r, &n) == SET_BLANK && n == 0, "blank FRAM: none stored (%d)", n);

    for (int k = 0; k < SIGMON_SPUR_CAP; ++k) s[k] = (sigmon_spur_t){ 1440000u + 80000u * (uint32_t)k, (uint16_t)(100 + k), 0 };
    s[3].hz = 146000000u; s[4].half_hz = 9000;         /* VHF; a wide hump */
    static uint8_t before[sizeof s_fram];
    memcpy(before, s_fram, sizeof s_fram);
    CHECK(spurs_save(fw, s, SIGMON_SPUR_CAP), "save %d", SIGMON_SPUR_CAP);
    for (uint32_t a = 0; a < sizeof s_fram; ++a)
        if (s_fram[a] != before[a] && (a < SPUR_FRAM_ADDR || a >= SPUR_FRAM_ADDR + SPUR_FRAM_SIZE)) { CHECK(0, "wrote 0x%04x, outside the spur area", (unsigned)a); break; }
    CHECK(spurs_load(fr, r, &n) == SET_LOADED && n == SIGMON_SPUR_CAP, "load: %d", n);
    CHECK(!memcmp(r, s, sizeof s), "round trip");

    /* the band plan's area, nothing stored there yet, a spur record beside it: still blank */
    CHECK(band_plan_load(fr) == SET_BLANK, "band plan blank beside the spurs (else its save is refused)");
    CHECK(band_plan_save(fw) && band_plan_load(fr) == SET_LOADED, "band plan saved beside the spurs");
    CHECK(spurs_load(fr, r, &n) == SET_LOADED && n == SIGMON_SPUR_CAP, "spurs still there after the band plan (%d)", n);

    CHECK(spurs_save(fw, s, 0) && spurs_load(fr, r, &n) == SET_LOADED && n == 0, "an empty list (%d)", n);
    CHECK(spurs_save(fw, s, 5) && spurs_load(fr, r, &n) == SET_LOADED && n == 5, "5 spurs (%d)", n);

    s_fram[SPUR_FRAM_ADDR + 20] ^= 0x55;
    CHECK(spurs_load(fr, r, &n) == SET_BAD_CRC && n == 0, "damaged: none (%d)", n);
    memset(s_fram, 0xff, sizeof s_fram); s_fram[SPUR_FRAM_ADDR + 300] = 1;
    CHECK(spurs_load(fr, r, &n) == SET_FOREIGN, "something else in the area: not ours");

    if (!fails) printf("test_spurs: OK\n");
    return fails ? 1 : 0;
}
