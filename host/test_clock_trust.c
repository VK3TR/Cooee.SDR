/* test_clock_trust.c: app/clock_trust.h, the RTC's time at boot */
#include <stdio.h>
#include "clock_trust.h"

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)

int main(void)
{
    CHECK(clock_trust_at_boot(false, true, false) == CLOCK_UNSET, "RTC not set: unset");
    CHECK(clock_trust_at_boot(false, false, true) == CLOCK_UNSET, "RTC not set, from Standby: unset");
    CHECK(clock_trust_at_boot(true, true, true) == CLOCK_RTC, "power button after a power-off (Standby exit): trusted");
    CHECK(clock_trust_at_boot(true, false, false) == CLOCK_RTC, "software reset (DFU flash, watchdog): trusted");
    CHECK(clock_trust_at_boot(true, true, false) == CLOCK_RTC_DOUBT, "supply lost (battery out): may be off");
    printf(fails ? "clock_trust: %d FAILED\n" : "clock_trust: OK\n", fails);
    return fails != 0;
}
