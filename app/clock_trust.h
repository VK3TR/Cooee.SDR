/* clock_trust.h: is the RTC's time good at boot? Portable (host-tested in host/test_clock_trust.c).
 *
 * The RTC runs on its own backup supply. With the battery taken out (radio, 2026-12-28) it came
 * back still "set" (INITS) but with the wrong time, and FT8 decoded nothing until the clock was
 * synced, with no word on screen. Such a start is a power-on/brown-out reset that is not a Standby
 * exit: the power button's off is Standby, and its next start also reports power-on/brown-out
 * (docs/FREERTOS-CHECKLIST.md), so the reset flag alone does not tell. */
#ifndef CLOCK_TRUST_H
#define CLOCK_TRUST_H
#include <stdbool.h>

typedef enum {
    CLOCK_UNSET,                 /* the RTC holds no time */
    CLOCK_RTC,                   /* from the RTC: kept running through Standby */
    CLOCK_RTC_DOUBT,             /* from the RTC after the supply was lost: may be off until synced */
} clock_trust_t;

static inline clock_trust_t clock_trust_at_boot(bool rtc_set, bool power_reset, bool from_standby)
{
    if (!rtc_set) return CLOCK_UNSET;
    return power_reset && !from_standby ? CLOCK_RTC_DOUBT : CLOCK_RTC;
}
#endif
