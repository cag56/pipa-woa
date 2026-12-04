// SPDX-License-Identifier: MIT
/*
 * thrsim.c — host simulation of the pipapep 3.0.0.18 limiter steps.
 * Tests THE SAME code as the driver (../pepthr.h). Not part of the driver build.
 *
 *   cc -std=c99 -O2 -Wall -Wextra -Wconversion -Werror -o /tmp/thrsim pipapep/test/thrsim.c && /tmp/thrsim
 *
 * Exit code 0 — all checks passed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../pepthr.h"

static int gFail = 0, gChecks = 0;
#define CHECK(cond, ...) do { gChecks++; if (!(cond)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

/* expected LUT (L), like gExpL0..2 in pipapep.c */
static const unsigned char kL0[17] = { 15, 21, 27, 32, 36, 41, 46, 51, 56, 61, 65, 70, 74, 79, 84, 89, 94 };
static const unsigned char kL1[18] = { 37, 43, 49, 55, 61, 67, 72, 77, 82, 87, 92, 97, 102, 107, 112, 117, 122, 126 };
static const unsigned char kL2[21] = { 44, 50, 56, 62, 68, 73, 79, 85, 91, 97, 103, 108, 113, 118, 123, 128, 133, 138, 143,
                                       148, 166 };
static const unsigned char *const kL[3] = { kL0, kL1, kL2 };

static unsigned int Mhz(unsigned int d, unsigned int i)
{
    if (d == 0 && i == 0) return 300;
    return (unsigned int)kL[d][i] * 192u / 10u;
}

static PEPTHR_CFG Cfg(void)
{
    PEPTHR_CFG c;
    c.Soft = 850; c.Mid = 880; c.High = 920; c.Hard = 950; c.Hyst = 40;
    c.HoldS = 5; c.UpS = 3;
    c.MaxIdx[0] = 16; c.MaxIdx[1] = 17; c.MaxIdx[2] = 20;     /* PepMaxIdx hex:10,11,14 */
    c.Floor[0] = 10; c.Floor[1] = 7; c.Floor[2] = 6;          /* PepThrFloor hex:0a,07,06 */
    return c;
}

/* "hardware": full load => LastIdx = min(MaxIdx, Cap), like PepApplyDomain with want = MaxIdx */
static void Apply(const PEPTHR_CFG *c, const PEPTHR_ST *s, int *last)
{
    unsigned int d;
    for (d = 0; d < 3; d++) {
        unsigned int v = c->MaxIdx[d];
        if (s->Cap[d] != PEPTHR_NOCAP && s->Cap[d] < v) v = s->Cap[d];
        last[d] = (int)v;
    }
}

static int CapOf(const PEPTHR_ST *s, unsigned int d) { return s->Cap[d] == PEPTHR_NOCAP ? 255 : s->Cap[d]; }

static void TestBand(void)
{
    CHECK(PepThrBand(-400) == 0 && PepThrBand(599) == 0, "band <60");
    CHECK(PepThrBand(600) == 1 && PepThrBand(699) == 1, "band 60-70");
    CHECK(PepThrBand(700) == 2 && PepThrBand(749) == 2, "band 70-75");
    CHECK(PepThrBand(750) == 3 && PepThrBand(799) == 3, "band 75-80");
    CHECK(PepThrBand(800) == 4 && PepThrBand(849) == 4, "band 80-85");
    CHECK(PepThrBand(850) == 5 && PepThrBand(899) == 5, "band 85-90");
    CHECK(PepThrBand(900) == 6 && PepThrBand(949) == 6, "band 90-95");
    CHECK(PepThrBand(950) == 7 && PepThrBand(1500) == 7, "band >=95");
}

/* step bands, hold, lower bound, ramp-up */
static void TestSteps(void)
{
    PEPTHR_CFG c = Cfg();
    PEPTHR_ST s;
    int last[3];
    unsigned int t = 100, r, k;

    PepThrInit(&s);
    Apply(&c, &s, last);
    /* <= Soft: nothing */
    for (k = 0; k < 10; k++) {
        r = PepThrStep(&c, &s, 850, t++, last);
        CHECK(r == PEPTHR_R_NONE && s.Cap[0] == PEPTHR_NOCAP && s.Cap[1] == PEPTHR_NOCAP && s.Cap[2] == PEPTHR_NOCAP,
              "T=85.0 must not cap");
    }
    /* 85 < T <= 88: gold/prime -1 from LastIdx, silver not */
    r = PepThrStep(&c, &s, 860, t++, last);
    CHECK(r == PEPTHR_R_DN1, "dn1 reason %u", r);
    CHECK(s.Cap[0] == PEPTHR_NOCAP && s.Cap[1] == 16 && s.Cap[2] == 19, "dn1 caps %d %d %d", CapOf(&s, 0), CapOf(&s, 1),
          CapOf(&s, 2));
    Apply(&c, &s, last);
    for (k = 0; k < 30; k++) { (void)PepThrStep(&c, &s, 870, t++, last); Apply(&c, &s, last); }
    CHECK(s.Cap[0] == PEPTHR_NOCAP && s.Cap[1] == 7 && s.Cap[2] == 6, "dn1 floor %d %d %d", CapOf(&s, 0), CapOf(&s, 1),
          CapOf(&s, 2));
    /* 88 < T <= 92: silver -1 */
    r = PepThrStep(&c, &s, 900, t++, last);
    CHECK(r == PEPTHR_R_DN2 && s.Cap[0] == 15 && s.Cap[1] == 7 && s.Cap[2] == 6, "dn2 %u %d %d %d", r, CapOf(&s, 0),
          CapOf(&s, 1), CapOf(&s, 2));
    /* 92 < T <= 95: silver another -1, down to floor 10 */
    for (k = 0; k < 20; k++) (void)PepThrStep(&c, &s, 940, t++, last);
    CHECK(s.Cap[0] == 10 && s.Cap[1] == 7 && s.Cap[2] == 6 && s.Latch == 0, "dn3 floor %d %d %d", CapOf(&s, 0),
          CapOf(&s, 1), CapOf(&s, 2));
    /* hold 81..85 — unchanged for any length of time */
    for (k = 0; k < 200; k++) {
        r = PepThrStep(&c, &s, (k & 1) ? 811 : 850, t++, last);
        CHECK(r == PEPTHR_R_NONE, "hold must not change (k=%u r=%u)", k, r);
    }
    CHECK(s.Cap[0] == 10 && s.Cap[1] == 7 && s.Cap[2] == 6, "hold caps");
    /* <= 81: first +1 at once (HoldS since the last T > Soft elapsed long ago), then once per 3 s */
    {
        unsigned int ups = 0, t0 = t, lastUp = 0;
        for (k = 0; k < 120; k++) {
            r = PepThrStep(&c, &s, 810, t, last);
            if (r == PEPTHR_R_UP) {
                if (ups > 0) CHECK(t - lastUp == 3, "up period %u", t - lastUp);
                lastUp = t;
                ups++;
            }
            t++;
        }
        CHECK(s.Cap[0] == PEPTHR_NOCAP && s.Cap[1] == PEPTHR_NOCAP && s.Cap[2] == PEPTHR_NOCAP, "uncapped after cool");
        /* prime 6 -> 20 (NOCAP at 20): 14 steps */
        CHECK(ups == 14, "ups=%u (t0=%u)", ups, t0);
    }
}

/* HoldS: ramp-up not earlier than 5 s after the last T > Soft */
static void TestHold(void)
{
    PEPTHR_CFG c = Cfg();
    PEPTHR_ST s;
    int last[3] = { 16, 17, 20 };
    unsigned int t = 1000, r, k, firstUp = 0;

    PepThrInit(&s);
    (void)PepThrStep(&c, &s, 870, t, last);                  /* t=1000: last T > Soft */
    for (k = 1; k <= 10; k++) {
        r = PepThrStep(&c, &s, 800, t + k, last);
        if (r == PEPTHR_R_UP && firstUp == 0) firstUp = k;
    }
    CHECK(firstUp == 5, "first up after %u s (want 5)", firstUp);
}

/* Hard: everything to 0, hold until <= 81, then Floor and +1/3 s */
static void TestHard(void)
{
    PEPTHR_CFG c = Cfg();
    PEPTHR_ST s;
    int last[3] = { 16, 17, 20 };
    unsigned int t = 5000, r, k;

    PepThrInit(&s);
    r = PepThrStep(&c, &s, 951, t++, last);
    CHECK(r == PEPTHR_R_HARD && s.Latch == 1 && s.Cap[0] == 0 && s.Cap[1] == 0 && s.Cap[2] == 0, "hard enter");
    r = PepThrStep(&c, &s, 960, t++, last);
    CHECK(r == PEPTHR_R_NONE, "hard repeat => no event");
    for (k = 0; k < 30; k++) {
        r = PepThrStep(&c, &s, (k & 1) ? 900 : 811, t++, last);
        CHECK(r == PEPTHR_R_NONE && s.Latch == 1 && s.Cap[1] == 0, "latched until <= 81");
    }
    r = PepThrStep(&c, &s, 810, t, last);
    CHECK(r == PEPTHR_R_HEXIT && s.Latch == 0 && s.Cap[0] == 10 && s.Cap[1] == 7 && s.Cap[2] == 6, "hard exit -> floor");
    r = PepThrStep(&c, &s, 800, t + 1, last);
    CHECK(r == PEPTHR_R_NONE, "no up 1 s after hard exit");
    r = PepThrStep(&c, &s, 800, t + 3, last);
    CHECK(r == PEPTHR_R_UP && s.Cap[1] == 8, "up 3 s after hard exit (cap1=%d)", CapOf(&s, 1));
    /* hot again from the Floor ceiling: soft steps do not go below Floor */
    for (k = 0; k < 10; k++) (void)PepThrStep(&c, &s, 930, t + 4 + k, last);
    CHECK(s.Cap[0] == 10 && s.Cap[1] == 7 && s.Cap[2] == 6, "soft steps stop at floor");
}

/* first step — from LastIdx; LastIdx below Floor => ceiling = Floor (no frequency increase) */
static void TestFirstStep(void)
{
    PEPTHR_CFG c = Cfg();
    PEPTHR_ST s;
    int last[3] = { 3, 12, 4 };
    PepThrInit(&s);
    (void)PepThrStep(&c, &s, 900, 10, last);                  /* band 2: -1/-2/-2 */
    CHECK(s.Cap[0] == 10 && s.Cap[1] == 10 && s.Cap[2] == 6, "first step from LastIdx %d %d %d", CapOf(&s, 0),
          CapOf(&s, 1), CapOf(&s, 2));
    last[0] = -1; last[1] = -1; last[2] = -1;                  /* not written yet => from MaxIdx */
    PepThrInit(&s);
    (void)PepThrStep(&c, &s, 860, 10, last);
    CHECK(s.Cap[1] == 16 && s.Cap[2] == 19, "first step from MaxIdx");
}

/* Floor >= MaxIdx (small cap) => no ceiling after Hard; tick overflow */
static void TestEdges(void)
{
    PEPTHR_CFG c = Cfg();
    PEPTHR_ST s;
    int last[3] = { 16, 17, 20 };
    unsigned int r;

    c.MaxIdx[1] = 5; c.Floor[1] = 5;                           /* driver: Floor = min(Floor, MaxIdx) */
    PepThrInit(&s);
    (void)PepThrStep(&c, &s, 960, 0xFFFFFFF0u, last);
    r = PepThrStep(&c, &s, 800, 0xFFFFFFF1u, last);
    CHECK(r == PEPTHR_R_HEXIT && s.Cap[1] == PEPTHR_NOCAP && s.Cap[2] == 6, "floor>=max => nocap");
    /* overflow: 0xFFFFFFF1 -> 0x2 = 17 s; HoldS since 0xFFFFFFF0 long ago, UpS since 0xFFFFFFF1 */
    r = PepThrStep(&c, &s, 800, 0xFFFFFFF2u, last);
    CHECK(r == PEPTHR_R_NONE, "wrap: no up after 1 s");
    r = PepThrStep(&c, &s, 800, 0x2u, last);
    CHECK(r == PEPTHR_R_UP, "wrap: up after 17 s");
}

/* ping-pong at the edges: 84<->86 and 80<->86 every second => only downwards (Rev = 0) */
static void TestPingPong(void)
{
    PEPTHR_CFG c = Cfg();
    PEPTHR_ST s;
    int last[3];
    unsigned int t = 1, k, ups = 0;

    PepThrInit(&s);
    Apply(&c, &s, last);
    for (k = 0; k < 300; k++) {
        if (PepThrStep(&c, &s, (k & 1) ? 860 : 840, t++, last) == PEPTHR_R_UP) ups++;
        Apply(&c, &s, last);
    }
    CHECK(ups == 0 && s.Rev == 0, "84<->86: ups=%u rev=%u", ups, s.Rev);
    PepThrInit(&s);
    for (k = 0; k < 300; k++) {
        if (PepThrStep(&c, &s, (k & 1) ? 860 : 800, t++, last) == PEPTHR_R_UP) ups++;
        Apply(&c, &s, last);
    }
    CHECK(ups == 0 && s.Rev == 0, "80<->86: ups=%u rev=%u", ups, s.Rev);
}

/* series from the plan: 85,86,...,95,...,80 — steps <= 3 indices per tick, except Hard */
static void TestPlanSeries(void)
{
    PEPTHR_CFG c = Cfg();
    PEPTHR_ST s;
    int last[3], series[64], n = 0, i;
    unsigned int t = 1, d;

    for (i = 850; i <= 950; i += 10) series[n++] = i;
    for (i = 950; i >= 800; i -= 10) series[n++] = i;
    PepThrInit(&s);
    Apply(&c, &s, last);
    for (i = 0; i < n; i++) {
        unsigned char before[3];
        unsigned int r;
        memcpy(before, s.Cap, 3);
        r = PepThrStep(&c, &s, series[i], t++, last);
        Apply(&c, &s, last);
        for (d = 0; d < 3; d++) {
            int b = before[d] == PEPTHR_NOCAP ? (int)c.MaxIdx[d] : before[d];
            int a = s.Cap[d] == PEPTHR_NOCAP ? (int)c.MaxIdx[d] : s.Cap[d];
            CHECK(r == PEPTHR_R_HARD || r == PEPTHR_R_HEXIT || abs(a - b) <= 3, "step %d->%d at T=%d", b, a, series[i]);
        }
        CHECK(s.Latch == 0, "T=%d must not latch (Hard is > 95.0)", series[i]);
    }
}

/* crude thermal object: T' = T + (Tamb + R*P - T)/tau, P ~ f^3; full load without a ceiling => ~100 °C */
static void TestPlant(double tau, double tmaxSs, int print)
{
    PEPTHR_CFG c = Cfg();
    PEPTHR_ST s;
    int last[3];
    unsigned int t, d, capS = 0, steps = 0, maxStep = 0;
    double T = 450.0, Tmax = 0, pmax = 0, sumMhz[3] = { 0, 0, 0 };
    const double w[3] = { 4.0 * 0.4, 3.0 * 1.0, 1.0 * 1.6 };   /* cores * relative core power */
    unsigned int hist[3][32];
    memset(hist, 0, sizeof(hist));

    for (d = 0; d < 3; d++) { double f = Mhz(d, c.MaxIdx[d]) / 1000.0; pmax += w[d] * f * f * f; }
    PepThrInit(&s);
    Apply(&c, &s, last);
    for (t = 1; t <= 1200; t++) {                              /* 20 min P1 */
        double p = 0;
        unsigned char before[3];
        memcpy(before, s.Cap, 3);
        for (d = 0; d < 3; d++) { double f = Mhz(d, (unsigned int)last[d]) / 1000.0; p += w[d] * f * f * f; }
        T += (450.0 + (tmaxSs - 450.0) * p / pmax - T) / tau;
        if (T > Tmax) Tmax = T;
        if (PepThrStep(&c, &s, (int)T, t, last) != PEPTHR_R_NONE) steps++;
        for (d = 0; d < 3; d++) {
            int b = before[d] == PEPTHR_NOCAP ? (int)c.MaxIdx[d] : before[d];
            int a = s.Cap[d] == PEPTHR_NOCAP ? (int)c.MaxIdx[d] : s.Cap[d];
            if ((unsigned int)abs(a - b) > maxStep) maxStep = (unsigned int)abs(a - b);
        }
        Apply(&c, &s, last);
        if (s.Cap[0] != PEPTHR_NOCAP || s.Cap[1] != PEPTHR_NOCAP || s.Cap[2] != PEPTHR_NOCAP) capS++;
        if (t > 600) for (d = 0; d < 3; d++) { hist[d][last[d]]++; sumMhz[d] += Mhz(d, (unsigned int)last[d]); }
    }
    if (print) {
        printf("plant tau=%.0f Tss(max)=%.1f: Tmax=%.1f events=%u capS=%u rev=%u rev/capS=%.3f maxStep=%u "
               "avg MHz last 10 min: %.0f/%.0f/%.0f latch=%u\n", tau, tmaxSs / 10, Tmax / 10, steps, capS, s.Rev,
               capS ? (double)s.Rev / capS : 0.0, maxStep, sumMhz[0] / 600, sumMhz[1] / 600, sumMhz[2] / 600, s.Latch);
    }
    CHECK(Tmax <= 905.0 || tmaxSs > 1200.0, "plant tau=%.0f: Tmax %.1f > 90.5", tau, Tmax / 10);
    CHECK(Tmax <= 1000.0, "plant tau=%.0f: Tmax %.1f > 100 (Hard must react)", tau, Tmax / 10);
    CHECK(tmaxSs > 1200.0 || capS == 0 || (double)s.Rev / capS <= 0.1, "plant tau=%.0f: rev/capS %.3f > 0.1", tau, (double)s.Rev / capS);
    CHECK(tmaxSs > 1200.0 || maxStep <= 3, "plant: max soft step %u", maxStep);
    if (tmaxSs <= 1200.0) {
        CHECK(sumMhz[1] / 600 >= Mhz(1, 7) - 1 && sumMhz[2] / 600 >= Mhz(2, 6) - 1, "plant: avg gold/prime below floor");
    }
}

int main(void)
{
    TestBand();
    TestSteps();
    TestHold();
    TestHard();
    TestFirstStep();
    TestEdges();
    TestPingPong();
    TestPlanSeries();
    TestPlant(20.0, 1000.0, 1);
    TestPlant(60.0, 1000.0, 1);
    TestPlant(10.0, 950.0, 1);
    TestPlant(30.0, 1100.0, 1);
    TestPlant(20.0, 4000.0, 1);                                /* floor does not hold (Tss(floor) > 95) => Hard, print only */
    printf("%d checks, %d failed\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
