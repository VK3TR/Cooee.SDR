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

typedef struct {
    double hlat, hlon, coslat, upd;      /* home; units per degree */
    float  c, r, lscale;                 /* centre pixel (d/2 + 0.5), radius, 1 / log10(1 + edge) */
    int    d, stride;
    uint8_t *bits;
} rctx_t;

static void toggle(const rctx_t *k, float x0, float y0, float x1, float y1)
{
    if (y0 == y1) return;
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    int j0 = (int)ceilf(y0 - 0.5f), j1 = (int)ceilf(y1 - 0.5f);          /* rows whose centre is in [y0, y1) */
    if (j0 < 0) j0 = 0;
    if (j1 > k->d) j1 = k->d;
    const float s = (x1 - x0) / (y1 - y0);
    for (int j = j0; j < j1; ++j) {
        const float x = x0 + ((float)j + 0.5f - y0) * s;
        int c = (int)ceilf(x - 0.5f);                                        /* the first pixel centre right of it */
        c = c < 0 ? 0 : c > k->d ? k->d : c;
        k->bits[j * k->stride + (c >> 3)] ^= (uint8_t)(1u << (c & 7));
    }
}

/* a point (degrees) to chart pixels; *km its distance */
static void proj(const rctx_t *k, double lat, double lon, float *x, float *y, float *km)
{
    double e, n;
    double dlon = lon - k->hlon;
    if (dlon > 180.0) dlon -= 360.0;
    if (dlon < -180.0) dlon += 360.0;
    if (fabs(lat - k->hlat) < 8.0 && fabs(dlon) < 10.0) {               /* near: flat, as ships' great circles to < 0.1 % */
        e = dlon * k->coslat * 111.195; n = (lat - k->hlat) * 111.195;
    } else {
        geo_look_t g = geo_look(k->hlat, k->hlon, 0.0, lat, lon, 0.0);
        const double b = g.bearing_deg * (M_PI / 180.0);
        e = g.dist_km * sin(b); n = g.dist_km * cos(b);
    }
    const double dist = sqrt(e * e + n * n);
    *km = (float)dist;
    if (dist < 1e-6) { *x = *y = k->c; return; }
    const double rp = k->r * log10(1.0 + dist) * k->lscale / dist;
    *x = k->c + (float)(e * rp); *y = k->c - (float)(n * rp);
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

int coast_render(const uint8_t *f, double hlat, double hlon, int d, float r, float edge_km, uint8_t *bits, int stride)
{
    coast_info_t in;
    if (!coast_header(f, 0xFFFFFFFFu, &in) || stride < (d + 8) / 8) return 0;
    memset(bits, 0, (size_t)d * (size_t)stride);
    rctx_t k = { hlat, hlon, cos(hlat * M_PI / 180.0), (double)in.units, d / 2 + 0.5f, r, 1.0f / log10f(1.0f + edge_km), d, stride, bits };
    /* the rings that can matter: their box meets the chart's (the corners: edge x 1.5) */
    const double reach = edge_km * 1.5 / 111.195 + 0.02, rlat = reach, rlon = reach / (k.coslat > 0.05 ? k.coslat : 0.05);
    const uint8_t *end = f + in.len;
    int used = 0;
    for (uint32_t i = 0; i < in.rings; ++i) {
        const uint8_t *e = f + COAST_HDR + i * COAST_IDX;
        const double la0 = rd16(e) / 100.0, la1 = rd16(e + 2) / 100.0, lo0 = rd16(e + 4) / 100.0, lo1 = rd16(e + 6) / 100.0;
        if (la1 < hlat - rlat || la0 > hlat + rlat) continue;
        double h = hlon;                                                  /* the box's longitudes near home's */
        if (lo1 < h - rlon - 180.0) h -= 360.0; else if (lo0 > h + rlon + 180.0) h += 360.0;
        if (lo1 < h - rlon || lo0 > h + rlon) continue;
        const uint32_t n = rd32(e + 12);
        const uint8_t *p = f + rd32(e + 8);
        if (p + 8 > end) continue;
        int32_t ulon = (int32_t)rd32(p), ulat = (int32_t)rd32(p + 4);
        p += 8;
        double plat = ulat / k.upd, plon = ulon / k.upd;
        float px, py, pkm;
        proj(&k, plat, plon, &px, &py, &pkm);
        for (uint32_t m = 1; m < n; ++m) {
            int32_t dl, da;
            if (!(p = varint(p, end, &dl)) || !(p = varint(p, end, &da))) break;
            ulon += dl; ulat += da;
            const double lat = ulat / k.upd, lon = ulon / k.upd;
            float x, y, km;
            proj(&k, lat, lon, &x, &y, &km);
            const float near = pkm < km ? pkm : km;
            if (near < edge_km * 3.0f) {                                  /* split: straight on the ground, bent on the chart */
                const float dx = (float)((lon - plon) * k.coslat * 111.195), dy = (float)((lat - plat) * 111.195);
                const float seg = sqrtf(dx * dx + dy * dy), piece = near * 0.05f > 0.05f ? near * 0.05f : 0.05f;
                int parts = (int)ceilf(seg / piece);
                if (parts > 256) parts = 256;
                float ax = px, ay = py;
                for (int q = 1; q < parts; ++q) {
                    const double t = (double)q / parts;
                    float bx, by, bk;
                    proj(&k, plat + (lat - plat) * t, plon + (lon - plon) * t, &bx, &by, &bk);
                    toggle(&k, ax, ay, bx, by);
                    ax = bx; ay = by;
                }
                toggle(&k, ax, ay, x, y);
            } else toggle(&k, px, py, x, y);
            px = x; py = y; pkm = km; plat = lat; plon = lon;
        }
        used++;
    }
    for (int j = 0; j < d; ++j) {                                          /* flags -> inside: a running XOR along the row */
        uint8_t *row = bits + j * stride, acc = 0;
        for (int c = 0; c < d; ++c) {
            acc ^= (uint8_t)((row[c >> 3] >> (c & 7)) & 1u);
            if (acc) row[c >> 3] |= (uint8_t)(1u << (c & 7)); else row[c >> 3] &= (uint8_t)~(1u << (c & 7));
        }
        row[d >> 3] &= (uint8_t)~(1u << (d & 7));                          /* the beyond-the-row flag */
    }
    return used;
}
