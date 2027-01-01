/* coast.h: the coastline file in flash bank 2, and the land it puts on the AIS chart.
 *
 * The file is made by tools/coast.py from Natural Earth 1:10m land (public domain) and sent to
 * the radio over USB (console "coast load", app/coast_load.c). Bank 2 (0x08100000, 1 MB) is
 * free: the ROM DFU loader cannot write it, so the firmware does. Little-endian:
 *
 *   0   char magic[8] "COOEECST"
 *   8   u32 version (1)
 *   12  u32 length of the whole file
 *   16  u32 CRC-32 (IEEE, as zlib) of bytes 64 .. length - 1
 *   20  u32 rings, 24 u32 points, 28 u32 units per degree (10000: ~11 m)
 *   32  char source[32], NUL-padded (e.g. "Natural Earth 1:10m land 5.1.1")
 *   64  ring index, 16 bytes a ring: i16 lat_min, lat_max, lon_min, lon_max (1/100 degree,
 *       rounded outwards), u32 offset of its points in the file, u32 its point count
 *   ..  points, per ring: i32 lon, i32 lat (units), then for each further point the steps
 *       d_lon, d_lat as zigzag LEB128 varints. Rings close (the last point is the first).
 *
 * Land on the chart: each ring whose box comes near the chart is projected with the chart's
 * own mapping (north up, radius R log10(1 + km) / log10(1 + edge_km), not clamped at the edge)
 * and filled by the edge-flag method: every edge toggles one bit on each pixel row it crosses,
 * at the first pixel right of it (clamped to the row's ends), and a running XOR along each row
 * gives even-odd inside. A ring that surrounds the chart (home on a continent) toggles at both
 * clamped ends and fills the rows between; one wholly to a side cancels out. Edges near home are
 * split (pieces under ~5 % of their distance) so that straight lines on the ground bend as the
 * log scale bends them. ~50-100 ms on the radio for the Australian mainland (one pass).
 *
 * Portable C11, host-tested in host/test_coast.c. GPLv3 (Cooee SDR).
 */
#ifndef COAST_H
#define COAST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define COAST_HDR     64u
#define COAST_IDX     16u
#define COAST_VERSION 1u

typedef struct {
    uint32_t len, rings, points, units;
    char     source[33];
} coast_info_t;

uint32_t coast_crc32(const uint8_t *p, size_t n, uint32_t crc);   /* crc 0 to start */
/* the header sane and the CRC right; `max` is the room the file may use */
bool coast_check(const uint8_t *f, uint32_t max, coast_info_t *info);
/* only the header (no CRC pass): for a status line */
bool coast_header(const uint8_t *f, uint32_t max, coast_info_t *info);

/* land bits for a chart d pixels square (centre pixel d/2, d/2), radius r pixels at edge_km:
 * bit c of row y at bits[y * stride + c / 8] (c / 8 bit c % 8), stride >= (d + 8) / 8.
 * `f` must have passed coast_check. Returns the rings used. */
int coast_render(const uint8_t *f, double home_lat, double home_lon, int d, float r, float edge_km,
                 uint8_t *bits, int stride);

#endif
