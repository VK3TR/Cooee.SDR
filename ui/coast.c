/* coast.c: the coastline file and the AIS chart's land (see coast.h). GPLv3 (Cooee SDR). */
#include "coast.h"
#include "geo.h"
#include <math.h>
#include <string.h>

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int16_t rd16(const uint8_t *p) { return (int16_t)(p[0] | p[1] << 8); }

uint32_t coast_crc32(const uint8_t *p, size_t n, uint32_t crc)
{
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

bool coast_header(const uint8_t *f, uint32_t max, coast_info_t *in)
{
    if (!f || max < COAST_HDR || memcmp(f, "COOEECST", 8) || rd32(f + 8) != COAST_VERSION) return false;
    const uint32_t len = rd32(f + 12), rings = rd32(f + 20), pts = rd32(f + 24), units = rd32(f + 28);
    if (len > max || len < COAST_HDR || rings > (len - COAST_HDR) / COAST_IDX || units < 100u || units > 1000000u) return false;
    if (in) {
        in->len = len; in->rings = rings; in->points = pts; in->units = units;
        memcpy(in->source, f + 32, 32); in->source[32] = 0;
    }
    return true;
}

bool coast_check(const uint8_t *f, uint32_t max, coast_info_t *in)
{
    coast_info_t t;
    if (!coast_header(f, max, &t)) return false;
    if (coast_crc32(f + COAST_HDR, t.len - COAST_HDR, 0) != rd32(f + 16)) return false;
    for (uint32_t i = 0; i < t.rings; ++i) {                          /* every ring's points inside the file */
        const uint8_t *e = f + COAST_HDR + i * COAST_IDX;
        const uint32_t off = rd32(e + 8), n = rd32(e + 12);
        if (off < COAST_HDR + t.rings * COAST_IDX || off >= t.len || n < 1u || n > t.len) return false;
    }
    if (in) *in = t;
    return true;
}

/* ---- rendering */

#define KM_DEG   111.195                 /* km a degree of great circle: 6371 km x pi / 180 */
#define EARTH_KM 6371.0f
#define DEG      (M_PI / 180.0)

static void toggle(const coast_view_t *v, float x0, float y0, float x1, float y1)
{
    if (y0 == y1) return;
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    int j0 = (int)ceilf(y0 - 0.5f), j1 = (int)ceilf(y1 - 0.5f);          /* rows whose centre is in [y0, y1) */
    if (j0 < 0) j0 = 0;
    if (j1 > v->d) j1 = v->d;
    const float s = (x1 - x0) / (y1 - y0);
    for (int j = j0; j < j1; ++j) {
        const float x = x0 + ((float)j + 0.5f - y0) * s;
        int c = (int)ceilf(x - 0.5f);                                        /* the first pixel centre right of it */
        c = c < 0 ? 0 : c > v->d ? v->d : c;
        v->bits[j * v->stride + (c >> 3)] ^= (uint8_t)(1u << (c & 7));
    }
}
/* an edge on the chart: its flags, and how it winds around the centre (crossings of the ray up from it) */
static void edge(coast_job_t *j, float ax, float ay, float bx, float by)
{
    toggle(&j->v, ax, ay, bx, by);
    const float c = j->v.c;
    if ((ax < c) != (bx < c) && ay + (c - ax) * (by - ay) / (bx - ax) < c) j->wind += bx > ax ? 1 : -1;
}
static double wrap180(double a) { while (a >= 180.0) a -= 360.0; while (a < -180.0) a += 360.0; return a; }
/* the ring's edge crosses the meridian north of home: home's inside-ness flips */
static void meridian(coast_job_t *j, double lat0, double lon0, double lat1, double lon1)
{
    const double a0 = wrap180(lon0 - j->v.lon), a1 = wrap180(lon1 - j->v.lon);
    if ((a0 < 0.0) == (a1 < 0.0) || fabs(a1 - a0) > 180.0) return;
    if (lat0 + (0.0 - a0) * (lat1 - lat0) / (a1 - a0) > j->v.lat) j->inside = !j->inside;
}

/* a point (degrees) to chart pixels; *km its distance */
static void proj(const coast_job_t *j, double lat, double lon, float *x, float *y, float *km)
{
    const double dlon = wrap180(lon - j->v.lon);
    float e, n, dist;
    if (fabs(lat - j->v.lat) < 8.0 && fabs(dlon) < 10.0) {               /* near: flat, as ships' great circles to < 0.1 % */
        e = (float)(dlon * j->coslat * KM_DEG); n = (float)((lat - j->v.lat) * KM_DEG);
        dist = sqrtf(e * e + n * n);
    } else {                                                              /* azimuthal about home (single precision: ~1 m) */
        const float p = (float)(lat * DEG), dl = (float)(dlon * DEG);
        const float sp = sinf(p), cp = cosf(p), sd = sinf(dl), cd = cosf(dl);
        e = cp * sd; n = j->cp0 * sp - j->sp0 * cp * cd;
        const float h = sqrtf(e * e + n * n);
        dist = atan2f(h, j->sp0 * sp + j->cp0 * cp * cd) * EARTH_KM;
        if (h > 1e-7f) { e *= dist / h; n *= dist / h; } else { e = dist; n = 0.0f; }   /* the antipode: no direction */
    }
    *km = dist;
    if (dist < 1e-6f) { *x = *y = j->v.c; return; }
    const float rr = j->v.scale_km > 0.0f ? j->v.r * log10f(1.0f + dist / j->v.scale_km) * j->lscale : j->v.r * dist / j->v.edge_km;
    *x = j->v.c + e * rr / dist; *y = j->v.c - n * rr / dist;
}

static const uint8_t *varint(const uint8_t *p, const uint8_t *end, int32_t *v)
{
    uint32_t u = 0; int sh = 0;
    while (p < end && sh < 35) {
        const uint8_t b = *p++;
        u |= (uint32_t)(b & 0x7f) << sh; sh += 7;
        if (!(b & 0x80)) { *v = (int32_t)(u >> 1) ^ -(int32_t)(u & 1u); return p; }
    }
    return NULL;
}

bool coast_begin(coast_job_t *j, const uint8_t *f, const coast_view_t *v)
{
    coast_info_t in;
    memset(j, 0, sizeof *j);
    j->done = true;
    if (!coast_header(f, 0xFFFFFFFFu, &in) || v->d <= 0 || v->stride < (v->d + 8) / 8 || !(v->edge_km > 0.0f)) return false;
    j->v = *v; j->f = f; j->end = f + in.len; j->upd = (double)in.units; j->rings = in.rings;
    j->coslat = cos(v->lat * DEG); j->sp0 = (float)sin(v->lat * DEG); j->cp0 = (float)j->coslat;
    j->lscale = v->scale_km > 0.0f ? 1.0f / log10f(1.0f + v->edge_km / v->scale_km) : 0.0f;
    /* the rings that can matter: their box meets the chart's (the corners: edge x 1.5) */
    j->rlat = v->edge_km * 1.5 / KM_DEG + 0.02;
    j->rlon = j->rlat / (j->coslat > 0.05 ? j->coslat : 0.05);
    memset(v->bits, 0, (size_t)v->d * (size_t)v->stride);
    j->done = false;
    return true;
}

bool coast_step(coast_job_t *j, uint32_t budget)
{
    if (j->done) return true;
    const coast_view_t *v = &j->v;
    for (uint32_t spent = 0; spent < budget;) {
        if (!j->left) {
            if (j->p) {                                                   /* a ring finished */
                if (j->wind && !j->inside)                                /* around the antipode, not home: its outside */
                    for (int r = 0; r < v->d; ++r) v->bits[r * v->stride] ^= 1u;
                j->used++; j->p = NULL;
            }
            if (j->ring >= j->rings) break;
            const uint8_t *e = j->f + COAST_HDR + j->ring++ * COAST_IDX;
            const double la0 = rd16(e) / 100.0, la1 = rd16(e + 2) / 100.0, lo0 = rd16(e + 4) / 100.0, lo1 = rd16(e + 6) / 100.0;
            if (la1 < v->lat - j->rlat || la0 > v->lat + j->rlat) continue;
            if (j->rlon < 180.0) {
                double h = v->lon;                                        /* the box's longitudes near home's */
                if (lo1 < h - j->rlon - 180.0) h -= 360.0; else if (lo0 > h + j->rlon + 180.0) h += 360.0;
                if (lo1 < h - j->rlon || lo0 > h + j->rlon) continue;
            }
            const uint32_t n = rd32(e + 12);
            const uint8_t *p = j->f + rd32(e + 8);
            if (p + 8 > j->end || n < 2u) continue;
            j->ulon = (int32_t)rd32(p); j->ulat = (int32_t)rd32(p + 4);
            j->p = p + 8; j->left = n - 1u; j->wind = 0; j->inside = false;
            j->plat = j->ulat / j->upd; j->plon = j->ulon / j->upd;
            proj(j, j->plat, j->plon, &j->px, &j->py, &j->pkm);
            spent++;
            continue;
        }
        int32_t dl, da;
        const uint8_t *p = varint(j->p, j->end, &dl);
        if (p) p = varint(p, j->end, &da);
        if (!p) { j->left = 0; continue; }                                /* cut short: the ring ends here */
        j->p = p; j->left--; spent++;
        j->ulon += dl; j->ulat += da;
        const double lat = j->ulat / j->upd, lon = j->ulon / j->upd;
        float x, y, km;
        proj(j, lat, lon, &x, &y, &km);
        meridian(j, j->plat, j->plon, lat, lon);
        const float near = j->pkm < km ? j->pkm : km, anti = (float)M_PI * EARTH_KM - (j->pkm > km ? j->pkm : km);
        if (near < v->edge_km * 3.0f) {                                   /* split: straight on the ground, bent on the chart */
            const float cl = cosf((float)((lat + j->plat) * 0.5 * DEG));
            const float dx = (float)(wrap180(lon - j->plon) * KM_DEG) * cl, dy = (float)((lat - j->plat) * KM_DEG);
            const float ref = near < anti ? near : anti, seg = sqrtf(dx * dx + dy * dy), piece = ref * 0.05f > 0.05f ? ref * 0.05f : 0.05f;
            int parts = (int)ceilf(seg / piece);
            if (parts > 256) parts = 256;
            float ax = j->px, ay = j->py;
            for (int q = 1; q < parts; ++q) {
                const double t = (double)q / parts;
                float bx, by, bk;
                proj(j, j->plat + (lat - j->plat) * t, j->plon + wrap180(lon - j->plon) * t, &bx, &by, &bk);
                edge(j, ax, ay, bx, by);
                ax = bx; ay = by;
            }
            edge(j, ax, ay, x, y);
        } else edge(j, j->px, j->py, x, y);
        j->px = x; j->py = y; j->pkm = km; j->plat = lat; j->plon = lon;
    }
    if (j->left || j->p || j->ring < j->rings) return false;
    for (int r = 0; r < v->d; ++r) {                                      /* flags -> inside: a running XOR along the row */
        uint8_t *row = v->bits + r * v->stride, acc = 0;
        for (int c = 0; c < v->d; ++c) {
            acc ^= (uint8_t)((row[c >> 3] >> (c & 7)) & 1u);
            if (acc) row[c >> 3] |= (uint8_t)(1u << (c & 7)); else row[c >> 3] &= (uint8_t)~(1u << (c & 7));
        }
        row[v->d >> 3] &= (uint8_t)~(1u << (v->d & 7));                  /* the beyond-the-row flag */
    }
    j->done = true;
    return true;
}

int coast_render(const uint8_t *f, const coast_view_t *v)
{
    coast_job_t j;
    if (!coast_begin(&j, f, v)) return 0;
    coast_step(&j, 0xFFFFFFFFu);
    return j.used;
}
