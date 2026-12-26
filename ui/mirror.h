/* mirror.h — the screen on a PC: a copy of every pixel drawn, and touch/knob input
 * back, over the third USB serial port ("Cooee SDR screen"). The browser page is
 * web/index.html (Web Serial). Portable: no hardware access; the USB side and the
 * main loop call in here, and gfx.c hands over each strip it sends to the panel.
 *
 * Threads: mirror_open/close/in/out run in the USB pump interrupt; everything else
 * in the main loop. The byte ring between them is single-producer/single-consumer.
 *
 * Wire format, both directions: frames of  C5 5D type len(u16 LE) payload[len].
 * Radio -> PC (all numbers little-endian):
 *   'H' hello   u8 version, u16 width, u16 height, firmware revision text
 *   'R' pixels  u16 x, y, w, h, then RLE of RGB565 pixels, row-major over the
 *               rectangle (runs may cross rows):
 *                 t < 0x80: t+1 literal pixels follow (2 bytes each)
 *                 t >= 0x80: the next pixel repeated t-0x7e times (2..129)
 *   'S' scroll  u16 x, y, w, h, dy: move rows [y, y+h-dy) of the rectangle down by
 *               dy; the top dy rows follow in an 'R' frame
 *   'g' plan     (version 3) the decoder frequency lists, the reply to G, Q and Z:
 *               u8 status (0 ok, 1 the radio refused the lists sent), then the blob
 *               (app/band_plan.c)
 *   'k' memories (version 3) the BAND memories, the reply to J and K: u8 status (0 ok, 1 refused), then
 *               the blob (app/settings.c settings_mem_export)
 * PC -> radio:
 *   'H' hello   (no payload) restart the stream: hello, then the whole screen
 *   'T' touch   u16 x, y, u8 down (1 pressed / 0 released)
 *   'E' knobs   i8 tuning detents, i8 volume detents
 *   'B' button  u8 knob (1 tuning, 2 volume, 3 both), u8 long (0 short, 1 long)
 *   'M' mute    u8 1: radio speaker off while the page is open (the PC listens to
 *               the USB audio stream), 0: on. Ends when the port closes or reopens.
 *   'G' get     (no payload, version 3) ask for the decoder frequency lists ('g')
 *   'Q' put     (version 3) the blob: replace the lists (kept in the FRAM); answered by 'g'
 *   'J' get     (no payload, version 3) ask for the BAND memories ('k')
 *   'K' put     (version 3) the memories blob: replace all 64 cells; answered by 'k'
 *   'Z' reset   (no payload, version 3) back to the built-in lists; answered by 'g'
 *   'W' wheel   u16 x, y, i8 detents (version 2): the mouse wheel at a screen
 *               point. Over a frequency digit it steps that digit; elsewhere it
 *               turns the tuning knob. Pages seeing version 1 send 'E' instead.
 *   'U' clock   i64 UTC, ms since 1970-01-01 (version 3): set the radio's clock and
 *               RTC from the PC. Firmware before it ignores the frame. */
#ifndef MIRROR_H
#define MIRROR_H
#include <stdint.h>
#include <stdbool.h>
#include "gfx.h"

#define MIRROR_VERSION 3
#define MIRROR_PLAN_MAX 704            /* the longest blob: the BAND memories (app/settings.h SET_MEM_BLOB_LEN) */
#ifndef BULK_RAM_SECTION
#define BULK_RAM_SECTION                /* target: D2 SRAM */
#endif
#ifndef MIRROR_RAM_SECTION
#define MIRROR_RAM_SECTION              /* target: D3 SRAM (DTCM is nearly full) */
#endif

typedef struct {
    uint32_t (*millis)(void);   /* for the wait when the ring is full */
    void     (*idle)(void);     /* called while waiting (host tests drain here); may be NULL */
    const char *rev;            /* firmware revision for the hello */
} mirror_port_t;

void mirror_init(uint8_t *ring, uint32_t size_pow2, const mirror_port_t *port);

/* USB pump interrupt */
void     mirror_open(void);                          /* the PC opened the port (DTR) */
void     mirror_close(void);
void     mirror_in(const uint8_t *p, uint32_t n);    /* bytes from the PC */
uint32_t mirror_out(uint8_t *dst, uint32_t max);     /* bytes for the PC */

/* main loop */
bool mirror_active(void);
/* true: the PC needs the whole screen again; the caller redraws it with
 * gfx_mirror_only(true) so the panel itself does not flash */
bool mirror_poll(void);
/* browser touch: true while a browser touch is in progress or has just ended
 * (that poll reports the release); each press and release is seen by one poll */
bool mirror_touch(int *x, int *y, bool *down);
void mirror_knobs(int *tune, int *vol);              /* detents since the last call */
bool mirror_button(int *knob, bool *long_press);     /* one queued knob-button event */
bool mirror_wheel(int *x, int *y, int *detents);     /* one queued wheel event ('W') */
bool mirror_speaker_muted(void);                     /* the page asked for the radio's speaker off */
/* band plan and memory requests from the page: 0 none, 1 plan read, 2 plan write (*blob, *n), 3 plan reset,
 * 4 memories read, 5 memories write (*blob, *n); one at a time */
bool mirror_plan_pending(void);                      /* a request waits (take it with mirror_plan_request) */
bool mirror_take_clock(int64_t *utc_ms);             /* the PC sent its clock ('U'): true once, with the time */
int  mirror_plan_request(uint8_t *blob, int *n);
void mirror_plan_reply(bool ok, const uint8_t *blob, int n);     /* the 'g' frame */
void mirror_mem_reply(bool ok, const uint8_t *blob, int n);      /* the 'k' frame */

/* drawing (gfx.c and the waterfall) */
void mirror_strip(int x, int y, int w, int h, const uint8_t *rgb);  /* RGB888 as drawn */
void mirror_rows(int x, int y, int w, int h, gfx_row_fn fn, void *ctx); /* to the PC only */
void mirror_scroll(int x, int y, int w, int h, int dy);
void mirror_pause(bool on);                          /* gfx strips not copied while on */
/* The waterfall keeps the PC's copy of its rectangle and scrolls it. The copy is
 * valid if nothing else has been sent over that rectangle and nothing was lost
 * since mirror_region_set() with the same rectangle. */
bool mirror_region_valid(int x, int y, int w, int h);
void mirror_region_set(int x, int y, int w, int h);

/* statistics for the console */
void mirror_stats(uint32_t *bytes, uint32_t *resyncs, uint32_t *wait_ms);
#endif
