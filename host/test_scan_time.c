/* test_scan_time.c: the monitor scan's sweep timer (app/scan_time.h) */
#include <stdio.h>
#include "scan_time.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    scan_time_t t;
    scan_time_reset(&t);

    /* the first sweep end only starts the timing: the scan began part way through a sweep */
    CHECK(!scan_time_sweep_end(&t, 1000));
    CHECK(t.ms == 0 && t.sweeps == 1);
    CHECK(scan_time_sweep_end(&t, 3340));
    CHECK(t.ms == 2340 && t.sweeps == 2);

    /* a LISTEN of 5 s in the next sweep: that sweep is not timed, the last time stays */
    scan_time_pause(&t);
    CHECK(t.ms == 2340);
    CHECK(!scan_time_sweep_end(&t, 3340 + 2340 + 5000));
    CHECK(t.ms == 2340);                     /* not 7340: the pause is not a sweep's time */
    CHECK(scan_time_sweep_end(&t, 3340 + 2340 + 5000 + 2350));
    CHECK(t.ms == 2350 && t.sweeps == 4);

    /* a new scan starts with no time */
    scan_time_reset(&t);
    CHECK(t.ms == 0 && t.sweeps == 0 && t.t0 == 0);

    if (fails) { printf("test_scan_time: %d FAILED\n", fails); return 1; }
    printf("test_scan_time: all passed\n");
    return 0;
}
