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
 * Land on a chart: each ring whose box comes near the chart is projected with the chart's own
 * mapping (azimuthal about home, north up; radius R log10(1 + km / scale) / log10(1 + edge / scale),
 * or R km / edge with scale 0; not clamped at the edge) and filled by the edge-flag method: every edge toggles one bit on each pixel row it crosses,
 * at the first pixel right of it (clamped to the row's ends), and a running XOR along each row
 * gives even-odd inside. A ring that surrounds the chart (home on a continent) toggles at both
 * clamped ends and fills the rows between; one wholly to a side cancels out. Edges near home are
 * split (pieces under ~5 % of their distance) so that straight lines on the ground bend as the
 * log scale bends them. The whole Earth (edge 20 015 km, the antipode on the rim): a ring around
 * the antipode but not around home is drawn around the centre; even-odd would fill its outside,
 * so such a ring (its edges wind around the centre, and home is not inside it) flips every row.
 * coast_begin / coast_step do it in slices (the whole world: all 330 000 points).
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

/* a chart: d pixels square, its centre at (c, c) in pixel coordinates (pixel i spans i .. i + 1),
 * radius r pixels at edge_km; scale_km > 0: log scale (above), 0: linear. Land: bit i of row j at
 * bits[j * stride + i / 8] (bit i % 8), stride >= (d + 8) / 8. */
typedef struct {
    double   lat, lon;                   /* home, degrees */
    int      d, stride;
    float    c, r, edge_km, scale_km;
    uint8_t *bits;
} coast_view_t;

/* the state of a render in slices (coast_begin, then coast_step until it returns true) */
typedef struct {
    coast_view_t v;
    const uint8_t *f, *end, *p;          /* the file; p: the next point of the ring in hand */
    double upd, coslat, rlat, rlon;      /* units per degree; the box that matters */
    float  sp0, cp0, lscale;
    uint32_t ring, rings, left;          /* the ring in hand, all rings, its points still to read */
    int32_t ulon, ulat;
    float  px, py, pkm;
    double plat, plon;
    int    wind, used;
    bool   inside, done;
} coast_job_t;

/* `f` must have passed coast_check; false if the view cannot be drawn (stride too small) */
bool coast_begin(coast_job_t *j, const uint8_t *f, const coast_view_t *v);
/* at most about `budget` points; true when the land is finished in v.bits */
bool coast_step(coast_job_t *j, uint32_t budget);
/* all at once; returns the rings used */
int coast_render(const uint8_t *f, const coast_view_t *v);

#endif
