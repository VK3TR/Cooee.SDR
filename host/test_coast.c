/* test_coast.c — host test of ui/coast.c (the coastline file, the AIS chart's land).
 * Files are built here in the format of tools/coast.py (ui/coast.h) from made-up rings: an
 * island east of home, a continent with a lake around home and another lake across the chart's
 * edge, a ring far away; the land bits are checked where each must and must not be. Then the file
 * checks: a good file, a flipped byte, a bad magic, a length past the room. Also a file made by
 * tools/coast.py itself (a square, as bytes below) to hold the two to one format.
 * usage: test_coast   |   test_coast FILE LAT LON out.ppm [EDGE_KM SCALE_KM]   (a real file: the land drawn;
 * scale 0 linear; the whole Earth: edge 20015) */
#include "coast.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

#define D 256
#define STRIDE ((D + 8) / 8)
#define R (D / 2.0f - 1.0f)
static uint8_t bits[D * STRIDE];
static int land(int x, int y) { return bits[y * STRIDE + (x >> 3)] >> (x & 7) & 1; }

/* the land of a chart D square around (lat, lon): the AIS chart's geometry (centre 128.5) */
static int render(const uint8_t *f, double lat, double lon, float edge_km, float scale_km)
{
    const coast_view_t v = { lat, lon, D, STRIDE, D / 2 + 0.5f, R, edge_km, scale_km, bits };
    return coast_render(f, &v);
}

/* ---- a file in tools/coast.py's format */
static uint8_t file[1 << 16];
static uint32_t flen;
typedef struct { int n; double p[64][2]; } ring_t;       /* lon, lat, closed by the encoder */

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t *p, int v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void varint(uint8_t **o, int32_t v)
{
    uint32_t u = v >= 0 ? (uint32_t)v << 1 : ((uint32_t)(-v) << 1) - 1u;
    do { uint8_t b = u & 0x7f; u >>= 7; *(*o)++ = (uint8_t)(b | (u ? 0x80 : 0)); } while (u);
}
static void build(const ring_t *rs, int nr)
{
    memset(file, 0, sizeof file);
    uint8_t *o = file + COAST_HDR + COAST_IDX * nr;
    uint32_t pts = 0;
    for (int i = 0; i < nr; ++i) {
        const ring_t *r = &rs[i];
        int32_t q[65][2] = {{0}}; int n = 0;
        for (int k = 0; k <= r->n; ++k) { q[n][0] = (int32_t)lround(r->p[k % r->n][0] * 1000); q[n][1] = (int32_t)lround(r->p[k % r->n][1] * 1000); n++; }
        int32_t la0 = q[0][1], la1 = q[0][1], lo0 = q[0][0], lo1 = q[0][0];
        for (int k = 1; k < n; ++k) {
            if (q[k][1] < la0) { la0 = q[k][1]; }
            if (q[k][1] > la1) { la1 = q[k][1]; }
            if (q[k][0] < lo0) { lo0 = q[k][0]; }
            if (q[k][0] > lo1) { lo1 = q[k][0]; }
        }
        uint8_t *e = file + COAST_HDR + COAST_IDX * i;
        put16(e, (int)floor(la0 / 10.0)); put16(e + 2, (int)ceil(la1 / 10.0)); put16(e + 4, (int)floor(lo0 / 10.0)); put16(e + 6, (int)ceil(lo1 / 10.0));
        put32(e + 8, (uint32_t)(o - file)); put32(e + 12, (uint32_t)n);
        put32(o, (uint32_t)q[0][0]); put32(o + 4, (uint32_t)q[0][1]); o += 8;
        for (int k = 1; k < n; ++k) { varint(&o, q[k][0] - q[k - 1][0]); varint(&o, q[k][1] - q[k - 1][1]); }
        pts += (uint32_t)n;
    }
    flen = (uint32_t)(o - file);
    memcpy(file, "COOEECST", 8); put32(file + 8, 1); put32(file + 12, flen);
    put32(file + 20, (uint32_t)nr); put32(file + 24, pts); put32(file + 28, 1000);
    memcpy(file + 32, "test", 4);
    put32(file + 16, coast_crc32(file + COAST_HDR, flen - COAST_HDR, 0));
}
/* a square ring half `h_km` across around (lat, lon), points every ~2 km on its sides */
static ring_t square(double lat, double lon, double h_km)
{
    ring_t r = { 0, {{0}} };
    const double dla = h_km / 111.195, dlo = h_km / (111.195 * cos(lat * M_PI / 180.0));
    const double c[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    for (int s = 0; s < 4; ++s)
        for (int k = 0; k < 8; ++k) {
            const double t = k / 8.0;
            r.p[r.n][0] = lon + dlo * (c[s][0] + (c[(s + 1) % 4][0] - c[s][0]) * t);
            r.p[r.n][1] = lat + dla * (c[s][1] + (c[(s + 1) % 4][1] - c[s][1]) * t);
            r.n++;
        }
    return r;
}
/* the pixel of a place east / north of home (the chart's mapping) */
static void at(double e_km, double n_km, int *x, int *y)
{
    const double d = sqrt(e_km * e_km + n_km * n_km), rp = d > 0 ? R * log10(1 + d) / log10(101.0) / d : 0;
    *x = (int)floor(D / 2 + 0.5 + e_km * rp); *y = (int)floor(D / 2 + 0.5 - n_km * rp);
}

/* made by: python3 tools/coast.py build square.shp square.bin "py" (a square 0.2 degree at 145E 38S) */
static const uint8_t PY_FILE[] = {
#include "coast_py_fixture.inc"
};

static int ppm_out(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return 1;
    fprintf(f, "P6\n%d %d\n255\n", D, D);
    for (int y = 0; y < D; ++y)
        for (int x = 0; x < D; ++x) {
            const double dx = x + 0.5 - (D / 2 + 0.5), dy = y + 0.5 - (D / 2 + 0.5);
            uint8_t c[3] = { 10, 14, 19 };
            if (dx * dx + dy * dy <= R * R) { if (land(x, y)) { c[0] = 74; c[1] = 138; c[2] = 128; } else { c[0] = 13; c[1] = 23; c[2] = 36; } }
            fwrite(c, 1, 3, f);
        }
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 5 || argc == 7) {                               /* a real file: draw the land (edge km, scale km) */
        FILE *f = fopen(argv[1], "rb");
        if (!f) { perror(argv[1]); return 1; }
        static uint8_t big[1 << 20];
        const size_t n = fread(big, 1, sizeof big, f); fclose(f);
        coast_info_t in;
        if (!coast_check(big, (uint32_t)n, &in)) { printf("%s: does not check\n", argv[1]); return 1; }
        const int used = render(big, atof(argv[2]), atof(argv[3]), argc == 7 ? (float)atof(argv[5]) : 100.0f, argc == 7 ? (float)atof(argv[6]) : 1.0f);
        printf("%s: %u rings, %u points (%s); %d rings near\n", argv[1], in.rings, in.points, in.source, used);
        return ppm_out(argv[4]);
    }
    const double hl = -37.9375, ho = 144.9583;                    /* QF22lb */
    int x, y;

    /* an island 20 km across, 30 km east */
    ring_t rs[4];
    rs[0] = square(hl, ho + 30.0 / (111.195 * cos(hl * M_PI / 180.0)), 10.0);
    build(rs, 1);
    coast_info_t in;
    CHECK(coast_check(file, sizeof file, &in) && in.rings == 1 && in.units == 1000, "a good file checks");
    int used = render(file, hl, ho, 100.0f, 1.0f);
    CHECK(used == 1, "the island's ring is used (%d)", used);
    at(30, 0, &x, &y);  CHECK(land(x, y), "island: land at its middle, 30 km east (%d, %d)", x, y);
    at(30, 7, &x, &y);  CHECK(land(x, y), "island: land 7 km north of its middle");
    at(30, 13, &x, &y); CHECK(!land(x, y), "island: sea 13 km north of its middle");
    at(-30, 0, &x, &y); CHECK(!land(x, y), "island: sea 30 km west of home");
    at(0, 0, &x, &y);   CHECK(!land(x, y), "island: sea at home");
    at(45, 0, &x, &y);  CHECK(!land(x, y), "island: sea 45 km east (5 km past it)");

    /* home on a continent 1000 km across, in a lake 4 km across; a ring in Europe; an island across the rim */
    rs[0] = square(hl, ho, 500.0);
    rs[1] = square(hl, ho, 2.0);
    rs[2] = square(48.0, 2.0, 50.0);
    rs[3] = square(hl + 100.0 / 111.195, ho, 10.0);
    build(rs, 4);
    used = render(file, hl, ho, 100.0f, 1.0f);
    CHECK(used == 3, "the continent, the lake and the ring across the rim used, not Europe (%d)", used);
    at(0, 0, &x, &y);    CHECK(!land(x, y), "lake: water at home");
    at(1.2, 0, &x, &y);  CHECK(!land(x, y), "lake: water 1.2 km east");
    at(3, 0, &x, &y);    CHECK(land(x, y), "lake: land 3 km east (past the shore at 2 km)");
    at(0, -60, &x, &y);  CHECK(land(x, y), "continent: land 60 km south");
    at(-90, 0, &x, &y);  CHECK(land(x, y), "continent: land 90 km west");
    at(0, 96, &x, &y);   CHECK(!land(x, y), "a ring inside the continent across the rim (90-110 km north) is a lake: water at 96 km");
    at(0, 85, &x, &y);   CHECK(land(x, y), "continent: land 85 km north, south of that island");
    int n_land = 0;
    for (int j = 0; j < D; ++j) for (int i = 0; i < D; ++i) n_land += land(i, j);
    CHECK(n_land > D * D * 3 / 4, "continent: most of the square is land (%d of %d)", n_land, D * D);
    /* the lake's shore: 2 km on the log scale, about 0.24 of the radius */
    at(2.0, 0, &x, &y);
    CHECK(x > D / 2 + 25 && x < D / 2 + 37, "lake: the east shore at ~%.0f px from the centre (%d)", R * log10(3.0) / log10(101.0), x - D / 2);

    /* the linear scale: the island 30 km east (20 km across) at 0.3 of the radius */
    rs[0] = square(hl, ho + 30.0 / (111.195 * cos(hl * M_PI / 180.0)), 10.0);
    build(rs, 1);
    render(file, hl, ho, 100.0f, 0.0f);
    CHECK(land(D / 2 + (int)(R * 0.30f), D / 2) && land(D / 2 + (int)(R * 0.22f), D / 2) && !land(D / 2 + (int)(R * 0.42f), D / 2) &&
          !land(D / 2 + (int)(R * 0.15f), D / 2), "linear: the island from 0.2 to 0.4 of the radius");

    /* the whole Earth (edge 20 015 km, log scale 100 km): home at 0N 10W. A ring 2000 km across around
     * the antipode (0N 170E) is drawn around the centre; its inside is the rim, not the middle. */
    {
        const double ah = 0.0, ao = -10.0;
        rs[0] = square(0.0, 170.0, 1000.0);
        build(rs, 1);
        render(file, ah, ao, 20015.0f, 0.0f);                       /* linear: the ring's inside from 0.95 R out */
        CHECK(!land(D / 2, D / 2) && !land(D / 2 + (int)(R * 0.5f), D / 2) && !land(D / 2 + (int)(R * 0.9f), D / 2),
              "antipode: the middle and 0.9 R are sea");
        CHECK(land(D / 2 + (int)(R * 0.97f), D / 2) && land(D / 2, D / 2 - (int)(R * 0.97f)) && land(D / 2 - (int)(R * 0.97f) - 1, D / 2),
              "antipode: land all round at 0.97 R");
        /* a continent 6000 km across around home: land in the middle, sea far out */
        rs[0] = square(ah, ao, 3000.0);
        build(rs, 1);
        render(file, ah, ao, 20015.0f, 100.0f);
        const float r2000 = R * log10f(1 + 2000.0f / 100) / log10f(1 + 20015.0f / 100), r5000 = R * log10f(1 + 5000.0f / 100) / log10f(1 + 20015.0f / 100);
        CHECK(land(D / 2, D / 2) && land(D / 2 + (int)r2000, D / 2) && !land(D / 2 + (int)r5000, D / 2) && !land(D / 2 + (int)(R * 0.97f), D / 2),
              "world, log: a continent around home is land to its shore (3000 km), sea beyond");
        /* in slices: the same bits */
        static uint8_t once[D * STRIDE];
        rs[1] = square(0.0, 170.0, 1000.0);
        rs[2] = square(40.0, 100.0, 800.0);
        build(rs, 3);
        render(file, ah, ao, 20015.0f, 100.0f);
        memcpy(once, bits, sizeof once);
        const coast_view_t v = { ah, ao, D, STRIDE, D / 2 + 0.5f, R, 20015.0f, 100.0f, bits };
        coast_job_t j;
        int steps = 0;
        CHECK(coast_begin(&j, file, &v), "slices: begin");
        while (!coast_step(&j, 7) && steps < 1000) steps++;
        CHECK(steps > 5 && !memcmp(once, bits, sizeof once) && j.used == 3, "slices of 7 points: the same land as at once (%d slices)", steps);
    }

    /* file checks */
    build(rs, 1);
    CHECK(coast_check(file, flen, NULL), "check with the room exactly the length");
    CHECK(!coast_check(file, flen - 1, NULL), "a file longer than its room fails");
    file[flen - 1] ^= 0x40;
    CHECK(!coast_check(file, sizeof file, NULL), "a flipped byte fails the CRC");
    file[flen - 1] ^= 0x40;
    file[0] = 'X';
    CHECK(!coast_check(file, sizeof file, NULL) && !coast_header(file, sizeof file, NULL), "a bad magic fails");
    static uint8_t blank[4096];
    memset(blank, 0xFF, sizeof blank);
    CHECK(!coast_check(blank, sizeof blank, NULL), "an erased bank (all 0xFF) is no file");

    /* the Python tool's own output: same format */
    CHECK(coast_check(PY_FILE, sizeof PY_FILE, &in) && in.rings == 1 && !strcmp(in.source, "py"),
          "a file from tools/coast.py checks (%u rings, '%s')", in.rings, in.source);
    used = render(PY_FILE, -38.0, 145.0, 100.0f, 1.0f);
    at(0, 0, &x, &y); CHECK(used == 1 && land(x, y), "tools/coast.py square: land at its middle");
    at(0, 20, &x, &y); CHECK(!land(x, y), "tools/coast.py square: sea 20 km north (its edge at ~11 km)");

    printf("coast: %s\n", fails ? "FAILED" : "OK");
    return fails != 0;
}
