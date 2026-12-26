/* spec_snap.h — a tap on the spectrum lands on the signal, not where the finger was.
 *
 * The finger is a few columns off at best, and one column is 105 Hz at 40 kHz span and
 * 421 Hz at 160 kHz. spec_snap() looks a few columns either side of the tap for a signal
 * standing clear of the local noise floor and returns where to tune:
 *   SNAP_PEAK : the strongest point (an AM or FM carrier, a CW tone), to a fraction of a
 *               column by fitting a parabola through the peak and its neighbours;
 *   SNAP_USB  : the low edge of the signal (an SSB voice has no carrier; its peak is in the
 *               middle of the voice, and tuning there leaves half of it outside the filter);
 *   SNAP_LSB  : the high edge.
 * The floor is a low percentile of the columns around the tap, so a strong neighbour does
 * not lift it. Nothing clear of the floor under the finger: returns -1 and the caller
 * tunes where the finger was, as before.
 * Pure C99, no allocation, no platform headers. */
#ifndef SPEC_SNAP_H
#define SPEC_SNAP_H

typedef enum { SNAP_PEAK = 0, SNAP_USB, SNAP_LSB } snap_kind_t;

#define SNAP_SEARCH   6        /* columns either side of the tap */
#define SNAP_FLOOR_W  48       /* columns either side for the noise floor */
#define SNAP_MIN_DB   8.0f     /* a signal stands this far above the floor */
#define SNAP_EDGE_DB  5.0f     /* SSB: the signal ends where it drops to floor + this */

/* db[0..n-1]: the averaged spectrum, one value per column. col: the tapped column.
 * Returns the column (with a fraction) to tune to, or -1 when there is no signal there. */
float spec_snap(const float *db, int n, float col, snap_kind_t kind);
#endif
