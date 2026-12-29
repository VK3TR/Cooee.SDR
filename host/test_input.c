/* Encoder decode (stock table) and button debounce/long-press. */
#include "encoder.h"
#include <stdio.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL " __VA_ARGS__); printf("\n"); fails++; } } while (0)
static int pos;                                           /* the simulated knob: index into CW (state CW[pos]) */
static void turn_n(encoder_t *e, int detents, int per)  /* per: edges per click (2 half cycle, 4 full cycle) */
{
    static const uint8_t CW[4] = { 0, 2, 3, 1 };            /* B (PC1/PC3) leads: positive in the stock table */
    for (int k = 0; k < (detents > 0 ? detents : -detents) * per; ++k) {
        pos = (pos + (detents > 0 ? 1 : 3)) % 4;
        enc_edge(e, CW[pos]);
    }
}
int main(void)
{
    encoder_t e;
    /* every case starts with the knob at state 0, as enc_init is told */
    CHECK(ENC_COUNTS_PER_DETENT == 2, "default: half a cycle per click (every radio checked, issue #23)");
    /* half cycle, the default (MENU > Input > Knob detents 0): a step per click, both ways */
    pos = 0; enc_init(&e, 0, false);
    CHECK(e.per_detent == 2, "enc_init: 2 counts per click (%d)", (int)e.per_detent);
    turn_n(&e, 1, 2); int c1 = enc_take_detents(&e);
    turn_n(&e, 5, 2); int c5 = enc_take_detents(&e);
    turn_n(&e, -3, 2); int c3 = enc_take_detents(&e);
    CHECK(c1 == 1 && c5 == 5 && c3 == -3, "half cycle: a step per click (%d %d %d)", c1, c5, c3);
    pos = 0; enc_init(&e, 0, true); turn_n(&e, 4, 2);
    CHECK(enc_take_detents(&e) == -4, "half cycle with reverse");
    /* full cycle (Knob detents 1): 4 edges a click */
    pos = 0; enc_init(&e, 0, false); enc_set_per_detent(&e, 4);
    turn_n(&e, 3, 4);  int d1 = enc_take_detents(&e);
    turn_n(&e, -5, 4); int d2 = enc_take_detents(&e);
    CHECK(d1 == 3 && d2 == -5, "full cycle: direction/detents %d %d", d1, d2);
    pos = 0; enc_init(&e, 0, true); enc_set_per_detent(&e, 4); turn_n(&e, 2, 4);
    CHECK(enc_take_detents(&e) == -2, "full cycle with reverse");
    /* a half-cycle encoder with the 4-count setting: two clicks per step (the old firmware) */
    pos = 0; enc_init(&e, 0, false); enc_set_per_detent(&e, 4); turn_n(&e, 1, 2);
    int hs0 = enc_take_detents(&e); turn_n(&e, 1, 2); int hs1 = enc_take_detents(&e);
    CHECK(hs0 == 0 && hs1 == 1, "half-cycle encoder at 4 counts: two clicks per step (%d %d)", hs0, hs1);
    /* contact bounce: A toggles back and forth -> must net to zero */
    enc_init(&e, 0, false);
    for (int i = 0; i < 7; ++i) { enc_edge(&e, 1); enc_edge(&e, 0); }
    CHECK(enc_take_detents(&e) == 0 && e.residue == 0, "bounce not cancelled (residue %d)", (int)e.residue);
    /* a part click stays as residue and completes later (full cycle: 2 of 4 edges, then 2) */
    enc_init(&e, 0, false); enc_set_per_detent(&e, 4);
    enc_edge(&e, 2); enc_edge(&e, 3);
    int h = enc_take_detents(&e);
    enc_edge(&e, 1); enc_edge(&e, 0);
    int h2 = enc_take_detents(&e);
    CHECK(h == 0 && h2 == 1, "part-click handling %d %d", h, h2);
    /* switching drops a part click; a bad count gives the default */
    pos = 0; enc_init(&e, 0, false); turn_n(&e, 1, 1);
    enc_set_per_detent(&e, 4); CHECK(e.residue == 0 && e.per_detent == 4, "switching drops the part click");
    enc_set_per_detent(&e, 7); CHECK(e.per_detent == ENC_COUNTS_PER_DETENT, "bad count: the default");

    button_t b = {0}; int ev_short = 0, ev_long = 0;
    uint32_t t = 0;
    /* 10 ms of bounce, 200 ms press, release */
    for (; t < 10; ++t) { btn_event_t v = btn_update(&b, t & 1, t); ev_short += v == BTN_SHORT; }
    for (; t < 210; ++t) { btn_event_t v = btn_update(&b, 1, t); ev_short += v == BTN_SHORT; ev_long += v == BTN_LONG; }
    for (; t < 300; ++t) { btn_event_t v = btn_update(&b, 0, t); ev_short += v == BTN_SHORT; ev_long += v == BTN_LONG; }
    CHECK(ev_short == 1 && ev_long == 0, "short press: %d short %d long", ev_short, ev_long);
    ev_short = ev_long = 0;
    for (; t < 1600; ++t) { btn_event_t v = btn_update(&b, 1, t); ev_short += v == BTN_SHORT; ev_long += v == BTN_LONG; }
    for (; t < 1700; ++t) { btn_event_t v = btn_update(&b, 0, t); ev_short += v == BTN_SHORT; ev_long += v == BTN_LONG; }
    CHECK(ev_short == 0 && ev_long == 1, "long press: %d short %d long", ev_short, ev_long);
    /* glitch shorter than debounce ignored */
    ev_short = 0;
    for (; t < 1720; ++t) { btn_event_t v = btn_update(&b, t < 1705, t); ev_short += v == BTN_SHORT; }
    CHECK(ev_short == 0, "5 ms glitch produced a press");
    /* knob ladder thresholds (stock 0x08009748) */
    {
        const struct { uint16_t v; int code; } K[] = {
            { 65535, 0 }, { 50000, 0 }, { 41001, 0 }, { 41000, 1 }, { 37000, 1 }, { 36999, 0 },
            { 23001, 0 }, { 23000, 2 }, { 20000, 2 }, { 19999, 0 }, { 19001, 0 }, { 19000, 3 },
            { 10000, 3 }, { 9999, 0 }, { 0, 0 },
        };
        for (unsigned i = 0; i < sizeof K / sizeof K[0]; ++i)
            CHECK(knob_code(K[i].v) == K[i].code, "knob_code(%u) = %d, want %d", K[i].v, knob_code(K[i].v), K[i].code);
    }
    printf(fails ? "FAILED\n" : "PASSED (encoder + button)\n");
    return fails;
}
