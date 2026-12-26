/* spec_snap.c — see spec_snap.h */
#include "spec_snap.h"

/* the 25th percentile of db[a..b]: a few strong signals in the window do not move it */
static float floor_db(const float *db, int a, int b)
{
    float v[2 * SNAP_FLOOR_W + 1];
    int m = 0;
    for (int i = a; i <= b && m < (int)(sizeof v / sizeof v[0]); ++i) {   /* insertion sort, <= 97 values */
        float x = db[i];
        int j = m++;
        while (j > 0 && v[j - 1] > x) { v[j] = v[j - 1]; --j; }
        v[j] = x;
    }
    return m ? v[m / 4] : 0.0f;
}

float spec_snap(const float *db, int n, float col, snap_kind_t kind)
{
    if (!db || n < 8) return -1.0f;
    int c = (int)(col + 0.5f);
    if (c < 0) c = 0;
    if (c > n - 1) c = n - 1;
    int fa = c - SNAP_FLOOR_W, fb = c + SNAP_FLOOR_W;
    if (fa < 0) fa = 0;
    if (fb > n - 1) fb = n - 1;
    const float fl = floor_db(db, fa, fb);

    /* the local maximum nearest the tap that stands clear of the floor (the signal under
     * the finger, not a stronger one a few columns away) */
    int best = -1;
    for (int d = 0; d <= SNAP_SEARCH && best < 0; ++d)
        for (int s = -1; s <= 1; s += 2) {
            int i = c + s * d;
            if (i < 1 || i > n - 2 || db[i] - fl < SNAP_MIN_DB) continue;
            if (db[i] < db[i - 1] || db[i] < db[i + 1]) continue;
            if (best < 0 || db[i] > db[best]) best = i;
            if (d == 0) break;
        }
    if (best < 0) return -1.0f;

    if (kind == SNAP_USB || kind == SNAP_LSB) {
        const int step = kind == SNAP_USB ? -1 : 1;
        const float edge = fl + SNAP_EDGE_DB;
        int k = best;
        for (int g = 0; g < 2 * SNAP_FLOOR_W; ++g) {
            int nx = k + step;
            if (nx < 0 || nx > n - 1 || db[nx] < edge) break;
            k = nx;
        }
        return (float)k + 0.5f * (float)step;        /* the edge is between the last column in and the first out */
    }
    float y0 = db[best - 1], y1 = db[best], y2 = db[best + 1];
    float den = y0 - 2.0f * y1 + y2, d = 0.0f;
    if (den < -1e-6f) {
        d = 0.5f * (y0 - y2) / den;
        if (d > 0.5f) d = 0.5f;
        if (d < -0.5f) d = -0.5f;
    }
    return (float)best + d;
}
