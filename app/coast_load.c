/* coast_load.c — see coast_load.h. GPLv3 (Cooee SDR). */
#include "coast_load.h"
#include "coast.h"
#include "hal.h"
#include "rtt.h"
#include "ui.h"
#include <stdlib.h>
#include <string.h>

#define SECTOR 0x20000u
enum { CL_IDLE, CL_RX, CL_ERASE };

static volatile uint8_t s_state;
static uint8_t *s_blk;                    /* COAST_BLOCK bytes, heap, while loading */
static volatile uint32_t s_fill;          /* written by the USB task while !s_ready */
static volatile bool s_ready;             /* a block for the main loop */
static uint32_t s_total, s_off, s_last_ms;
static int s_erase_next;
static int8_t s_ok = -1;                  /* the file checks: -1 not yet looked */

static void done(void)
{
    s_state = CL_IDLE;                                /* first: the USB task stops filling */
    __DMB();
    s_ready = false; s_fill = 0;
    free(s_blk); s_blk = NULL;
}

const uint8_t *coast_file(void)
{
    if (s_state != CL_IDLE) return NULL;
    if (s_ok < 0) s_ok = coast_check(flash2_base(), flash2_size(), NULL) ? 1 : 0;
    return s_ok ? flash2_base() : NULL;
}

static void status(void)
{
    coast_info_t in;
    if (coast_file() && coast_header(flash2_base(), flash2_size(), &in))
        rtt_printf("coast: %lu bytes in flash bank 2, %lu rings, %lu points (%s)\n", (unsigned long)in.len,
                   (unsigned long)in.rings, (unsigned long)in.points, in.source);
    else rtt_printf("coast: no coastline file in flash bank 2 (tools/coast.py makes and loads one)\n");
}

void coast_cmd(int32_t arg)
{
    if (s_state != CL_IDLE) { rtt_printf("coast: error: busy\n> "); return; }
    if (arg == 0) { status(); rtt_printf("> "); return; }
    if (arg == 1) {
        s_ok = -1; ui_coast_attach(NULL);
        s_state = CL_ERASE; s_erase_next = 0;
        rtt_printf("coast: erasing flash bank 2 (8 sectors, ~1 s each)\n");
        return;
    }
    if (arg < (int32_t)COAST_HDR || (uint32_t)arg > flash2_size()) { rtt_printf("coast: error: length %ld\n> ", (long)arg); return; }
    s_blk = malloc(COAST_BLOCK);
    if (!s_blk) { rtt_printf("coast: error: no heap for a block\n> "); return; }
    s_ok = -1; ui_coast_attach(NULL);
    s_total = (uint32_t)arg; s_off = 0; s_fill = 0; s_ready = false; s_last_ms = board_millis();
    __DMB();
    s_state = CL_RX;
    rtt_printf("coast: send %lu bytes, %u at a time\n", (unsigned long)s_total, COAST_BLOCK);
}

void coast_work(uint32_t now_ms)
{
    if (s_state == CL_ERASE) {                        /* one sector a pass: the main loop goes on */
        const int r = flash2_erase_sector(s_erase_next);
        if (r) { rtt_printf("coast: error: erase of sector %d (%d)\n> ", 8 + s_erase_next, r); done(); return; }
        if (++s_erase_next >= (int)(flash2_size() / SECTOR)) { rtt_printf("coast: bank 2 erased\n> "); done(); }
        return;
    }
    if (s_state != CL_RX) return;
    if (!s_ready) {
        if (now_ms - s_last_ms > 15000u) { rtt_printf("coast: error: timed out at %lu of %lu bytes\n> ", (unsigned long)s_off, (unsigned long)s_total); done(); }
        return;
    }
    __DMB();
    const uint32_t n = s_fill, w = (n + 31u) & ~31u;  /* the last block padded to a flash word */
    memset(s_blk + n, 0xFF, w - n);
    int r = 0;
    if (s_off % SECTOR == 0) r = flash2_erase_sector((int)(s_off / SECTOR));
    if (!r) r = flash2_write(s_off, s_blk, w);
    if (!r && memcmp(flash2_base() + s_off, s_blk, n)) r = -5;
    if (r) { rtt_printf("coast: error: writing at %lu (%d)\n> ", (unsigned long)s_off, r); done(); return; }
    s_off += n;
    s_last_ms = now_ms;
    if (s_off < s_total) {
        s_fill = 0;
        __DMB();
        s_ready = false;
        rtt_printf("coast: ok %lu\n", (unsigned long)s_off);
        return;
    }
    done();
    s_ok = -1;
    coast_info_t in;
    if (coast_check(flash2_base(), flash2_size(), &in)) {
        s_ok = 1;
        rtt_printf("coast: loaded, %lu rings, %lu points (%s)\n> ", (unsigned long)in.rings, (unsigned long)in.points, in.source);
        ui_coast_attach(flash2_base());
    } else { s_ok = 0; rtt_printf("coast: error: the file does not check (CRC or header)\n> "); }
}

bool coast_rx_active(void) { return s_state == CL_RX; }

uint32_t coast_rx_room(void)
{
    if (s_state != CL_RX || s_ready) return 0;
    const uint32_t left = s_total - s_off - s_fill, space = COAST_BLOCK - s_fill;
    return left < space ? left : space;
}

void coast_rx_put(const uint8_t *b, uint32_t n)
{
    const uint32_t room = coast_rx_room();
    if (n > room) n = room;
    memcpy(s_blk + s_fill, b, n);
    s_fill += n;
    if (s_fill == COAST_BLOCK || s_off + s_fill == s_total) { __DMB(); s_ready = true; }
}
