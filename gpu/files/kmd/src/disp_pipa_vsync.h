/* disp_pipa_vsync.h - pipa: when the software vsync fires (Parameters\VsyncSchedule = 1).
 * Pure C: tests/test_pipa_vsync_host.c compiles the same code.  Nothing here reads or writes hardware.
 *
 * The timer.  The base re-arms a one-shot timer by one period after each expiry, so every late expiry is added to the
 * next one and the window manager is paced slower than the panel (nishant713/woa-pipa-v2 f87cfbd, patch 0011, names
 * about 10 ms instead of 8.33).  Here the deadlines are absolute: lateness does not add up, ticks that were missed are
 * skipped and not bunched.  The period is the one measured on our tablet in START FLIP1 (24.12.2026): 119.999 Hz.
 * From branch pipa-f3-nocopy without its interrupt line, storm counter and the pull towards a line of the panel (its
 * VsyncSchedule = 2): that one reads a register of the display from the timer routine. */
#pragma once
#include <stdint.h>

#define PIPA_VS_PERIOD_120      83334ull            /* 100 ns: 1 / 119.999 Hz */
#define PIPA_VS_MIN_AHEAD       10000ull            /* a deadline nearer than 1 ms is the next frame's */
#define PIPA_VS_LOST            3u                  /* later than that many periods: begin again */

typedef struct PIPA_VS {
    uint64_t period;                                /* of what Windows is told: one or two frames of the panel */
    uint64_t deadline;                              /* 0: not begun */
    uint32_t skipped;
} PIPA_VS;

/* hz: what Windows was told, 120 or 60 (the panel itself always runs at 120) */
static inline void pipa_vs_init(PIPA_VS *v, uint32_t hz)
{
    v->period = hz == 60u ? 2u * PIPA_VS_PERIOD_120 : PIPA_VS_PERIOD_120;
    v->deadline = 0u;
    v->skipped = 0u;
}

/* How long until the next tick, in 100 ns, never 0.  now: any clock that does not go back.  snap: begin again. */
static inline uint64_t pipa_vs_next(PIPA_VS *v, uint64_t now, int snap)
{
    if (snap || v->deadline == 0u || now > v->deadline + PIPA_VS_LOST * v->period) {
        v->deadline = now + v->period;
        return v->period;
    }
    v->deadline += v->period;
    while (v->deadline < now + PIPA_VS_MIN_AHEAD) {
        v->deadline += v->period;
        v->skipped++;
    }
    return v->deadline - now;
}
