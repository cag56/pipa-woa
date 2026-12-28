/* test_pipa_vsync_host.c - disp_pipa_vsync.h: the timer's schedule */
#include <stdio.h>
#include <stdint.h>
#include "disp_pipa_vsync.h"

static int g_Bad, g_Checks;
#define CHECK(c) do { g_Checks++; if (!(c)) { g_Bad++; printf("FAIL %s:%d  %s\n", __func__, __LINE__, #c); } } while (0)

static uint32_t rnd(uint32_t *s) { *s = *s * 1664525u + 1013904223u; return *s >> 8; }

static void test_no_drift(void)
{
    PIPA_VS v;
    uint64_t now = 5000000u, start, d;
    uint32_t seed = 7, i, ticks = 0;

    /* every expiry is late by 0 to 1.6 ms, as the base's timer is: 1200 ticks still take 1200 periods */
    pipa_vs_init(&v, 120);
    CHECK(v.period == 83334u);
    d = pipa_vs_next(&v, now, 1);
    CHECK(d == 83334u);
    start = now + d;
    now = start;
    for (i = 0; i < 1200; i++) {
        now += rnd(&seed) % 16000u;                 /* fired late */
        d = pipa_vs_next(&v, now, 0);
        CHECK(d >= PIPA_VS_MIN_AHEAD && d <= 83334u);
        now += d;
        ticks++;
    }
    CHECK(v.skipped == 0 && ticks == 1200);
    CHECK(now - start == 1200u * 83334u);           /* exactly: no lateness was added up */
    /* the base's way for comparison: delay = period after each late expiry = slower than the panel */
    CHECK(v.deadline == now);

    pipa_vs_init(&v, 60);                           /* Windows was told 60: every second frame of the panel */
    CHECK(v.period == 166668u && pipa_vs_next(&v, 100u, 0) == 166668u && v.deadline == 166768u);
    pipa_vs_init(&v, 90);                           /* anything else is the panel's own rate */
    CHECK(v.period == 83334u);
}

static void test_skip_and_restart(void)
{
    PIPA_VS v;
    uint64_t d;

    pipa_vs_init(&v, 120);
    (void)pipa_vs_next(&v, 1000000u, 1);          /* deadline 1083334 */
    /* fired 1.5 periods late: the tick of 1166668 is in the past, the next one is too near (0.4 ms), so one more */
    d = pipa_vs_next(&v, 1083334u + 125001u + 37900u, 0);
    CHECK(v.deadline == 1083334u + 3u * 83334u && v.skipped == 2 && d == v.deadline - (1083334u + 125001u + 37900u));
    CHECK(d >= PIPA_VS_MIN_AHEAD && d < 83334u + PIPA_VS_MIN_AHEAD);
    /* exactly 1 ms ahead is far enough */
    pipa_vs_init(&v, 120);
    (void)pipa_vs_next(&v, 1000000u, 1);
    d = pipa_vs_next(&v, 1083334u + 83334u - 10000u, 0);
    CHECK(d == 10000u && v.skipped == 0);
    d = pipa_vs_next(&v, v.deadline + 83334u - 9999u, 0);
    CHECK(d == 9999u + 83334u && v.skipped == 1);
    /* more than three periods late (the machine slept): begin again, nothing is caught up */
    pipa_vs_init(&v, 120);
    (void)pipa_vs_next(&v, 1000000u, 1);
    d = pipa_vs_next(&v, 1083334u + 3u * 83334u + 1u, 0);
    CHECK(d == 83334u && v.skipped == 0 && v.deadline == 1083334u + 3u * 83334u + 1u + 83334u);
    pipa_vs_init(&v, 120);
    (void)pipa_vs_next(&v, 1000000u, 1);
    d = pipa_vs_next(&v, 1083334u + 3u * 83334u, 0);       /* exactly three: still the old schedule */
    CHECK(v.deadline == 1083334u + 4u * 83334u && v.skipped == 3 && d == 83334u);
    /* snap begins again whatever was */
    d = pipa_vs_next(&v, 77u, 1);
    CHECK(d == 83334u && v.deadline == 77u + 83334u);
    /* never 0, never more than two periods */
    pipa_vs_init(&v, 120);
    CHECK(pipa_vs_next(&v, 0u, 0) == 83334u);
}

int main(void)
{
    test_no_drift();
    test_skip_and_restart();
    printf("%s test_pipa_vsync_host: %d checks, %d failed\n", g_Bad ? "[FAIL]" : "[PASS]", g_Checks, g_Bad);
    return g_Bad != 0;
}
