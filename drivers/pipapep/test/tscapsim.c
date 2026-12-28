// SPDX-License-Identifier: MIT
/*
 * tscapsim.c — host tests of the "TSENS cap" module of pipapep 3.0.0.26. Tests THE SAME code as the driver
 * (../peptscap.h). Not part of the driver build. Mutants — tscapmut.py.
 *
 *   cc -std=c99 -O2 -Wall -Wextra -Wconversion -Werror -DTSC_CAP_ALLOWED=1 -o /tmp/tscapsim pipapep/test/tscapsim.c && /tmp/tscapsim
 *
 * Exit code 0 — all checks passed.
 */
#include <stdio.h>
#include <string.h>
#include "../peptscap.h"

static int gFail = 0, gChecks = 0;
#define CHECK(cond, ...) do { gChecks++; if (!(cond)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

static const unsigned int kRows[3] = { 17, 18, 21 };
static const unsigned int kSafe[3] = { 13, 0, 0 };                 /* hardware 3.0.0.15: UEFI 13/0/0 */

static TSC_CFG Def(void)
{
    TSC_RAW r;
    TSC_CFG c;
    memset(&r, 0, sizeof(r));
    r.Have = TSC_P_MODE | TSC_P_KEY;
    r.Mode = 2;
    r.Key = TSC_KEY;
    TscParse(&r, kRows, &c);
    return c;
}

static unsigned int Raw(int deciC) { return ((unsigned int)deciC & 0xFFFu) | TSC_ST_VALID; }

/* "die": all 14 sensors are valid and change slightly every tick */
static void Die(unsigned int *raw, int s, int g, int p, unsigned int tick)
{
    unsigned int n;
    for (n = 0; n < TSC_SENS; n++) {
        int b = gTscDomOf[n] == 0 ? s : gTscDomOf[n] == 1 ? g : gTscDomOf[n] == 2 ? p : 400;
        raw[n] = Raw(b - (int)((tick + n) & 1u));
    }
}

static void TestParse(void)
{
    TSC_RAW r;
    TSC_CFG c;
    unsigned int v;

    memset(&r, 0, sizeof(r));
    TscParse(&r, kRows, &c);
    CHECK(c.Mode == 0, "absent mode => 0");
    CHECK(c.T1 == 750 && c.T2 == 800 && c.Hyst == 50 && c.MinS == 10 && c.StuckS == 60 && c.Rej == 0, "defaults");
    CHECK(c.Idx1[0] == 13 && c.Idx1[1] == 9 && c.Idx1[2] == 8 && c.Idx2[0] == 10 && c.Idx2[1] == 7 && c.Idx2[2] == 6, "idx");

    r.Have = TSC_P_MODE;
    r.Mode = 1; CHECK(TscMode(&r) == 1, "mode 1");
    r.Mode = 2; CHECK(TscMode(&r) == 1, "mode 2 without key => 1");
    r.Have |= TSC_P_KEY; r.Key = TSC_KEY ^ 1u; CHECK(TscMode(&r) == 1, "mode 2 bad key => 1");
    r.Key = 0; CHECK(TscMode(&r) == 1, "mode 2 key 0 => 1");
    TscParse(&r, kRows, &c); CHECK((c.Rej & TSC_P_KEY) != 0, "key rejected flagged");
    r.Key = TSC_KEY; CHECK(TscMode(&r) == 2, "mode 2 + key");
    r.Mode = 1; CHECK(TscMode(&r) == 1, "key alone does not raise mode 1");
    r.Mode = 0; CHECK(TscMode(&r) == 0, "key alone does not enable");
    for (v = 3; v < 40; v++) { r.Mode = v; CHECK(TscMode(&r) == 0, "garbage mode %u", v); }
    r.Mode = 0xFFFFFFFFu; CHECK(TscMode(&r) == 0, "garbage mode -1");
    TscParse(&r, kRows, &c); CHECK((c.Rej & TSC_P_MODE) != 0, "mode garbage flagged");

    /* limits 60..90 °C and order */
    memset(&r, 0, sizeof(r));
    r.Have = TSC_P_T1 | TSC_P_T2;
    r.T1 = 600; r.T2 = 900; TscParse(&r, kRows, &c); CHECK(c.T1 == 600 && c.T2 == 900 && c.Rej == 0, "edge ok");
    r.T1 = 599; r.T2 = 900; TscParse(&r, kRows, &c); CHECK(c.T1 == 750 && c.T2 == 900 && c.Rej == TSC_P_T1, "T1 low");
    r.T1 = 700; r.T2 = 901; TscParse(&r, kRows, &c); CHECK(c.T1 == 700 && c.T2 == 800 && c.Rej == TSC_P_T2, "T2 high");
    r.T1 = 75; r.T2 = 80; TscParse(&r, kRows, &c); CHECK(c.T1 == 750 && c.T2 == 800, "whole degrees rejected");
    r.T1 = 800; r.T2 = 750; TscParse(&r, kRows, &c); CHECK(c.T1 == 750 && c.T2 == 800 && (c.Rej & TSC_P_ORDER), "swapped");
    r.T1 = 790; r.T2 = 800; TscParse(&r, kRows, &c); CHECK(c.T1 == 750 && (c.Rej & TSC_P_ORDER), "gap < 2 C");
    r.T1 = 780; r.T2 = 800; TscParse(&r, kRows, &c); CHECK(c.T1 == 780 && c.Rej == 0, "gap 2 C ok");
    r.T1 = 0xFFFFFFFFu; r.T2 = 0x80000000u; TscParse(&r, kRows, &c); CHECK(c.T1 == 750 && c.T2 == 800, "negative garbage");

    memset(&r, 0, sizeof(r));
    r.Have = TSC_P_HYST | TSC_P_MINS | TSC_P_STUCK;
    r.Hyst = 0; r.MinS = 0; r.StuckS = 0; TscParse(&r, kRows, &c);
    CHECK(c.Hyst == 50 && c.MinS == 10 && c.StuckS == 60 && c.Rej == (TSC_P_HYST | TSC_P_MINS | TSC_P_STUCK), "zeros");
    r.Hyst = 151; r.MinS = 301; r.StuckS = 601; TscParse(&r, kRows, &c);
    CHECK(c.Hyst == 50 && c.MinS == 10 && c.StuckS == 60, "too big");
    r.Hyst = 20; r.MinS = 5; r.StuckS = 30; TscParse(&r, kRows, &c);
    CHECK(c.Hyst == 20 && c.MinS == 5 && c.StuckS == 30 && c.Rej == 0, "low edges");

    memset(&r, 0, sizeof(r));
    r.Have = TSC_P_IDX1 | TSC_P_IDX2;
    r.Idx1[0] = 16; r.Idx1[1] = 17; r.Idx1[2] = 20; TscParse(&r, kRows, &c);
    CHECK(c.Idx1[2] == 20 && c.Idx2[0] == 0 && c.Rej == 0, "idx edges");
    r.Idx1[0] = 17; TscParse(&r, kRows, &c);
    CHECK(c.Idx1[0] == 13 && c.Idx1[1] == 9 && c.Idx1[2] == 8 && (c.Rej & TSC_P_IDX1), "idx1 row out of LUT => defaults");
    r.Idx1[0] = 5; r.Idx1[1] = 5; r.Idx1[2] = 5; r.Idx2[0] = 6; r.Idx2[1] = 5; r.Idx2[2] = 4; TscParse(&r, kRows, &c);
    CHECK(c.Idx2[0] == 5 && c.Idx2[1] == 5 && c.Idx2[2] == 4 && (c.Rej & TSC_P_ORDER), "idx2 clamped to idx1");
    r.Idx2[0] = 255; TscParse(&r, kRows, &c); CHECK((c.Rej & TSC_P_IDX2) && c.Idx2[0] <= c.Idx1[0], "idx2 garbage");
    r.Have = 0; r.Idx1[0] = 1; TscParse(&r, kRows, &c); CHECK(c.Idx1[0] == 13, "absent idx ignored");
}

static void TestDecode(void)
{
    CHECK(TscDecode(Raw(750)) == 750, "75.0");
    CHECK(TscDecode(Raw(-100)) == -100, "-10.0");
    CHECK(TscDecode(750) == TSC_NONE, "valid=0");
    CHECK(TscDecode(0) == TSC_NONE && TscDecode(0xFFFFFFFFu & ~TSC_ST_VALID) == TSC_NONE, "zeros / no valid");
    CHECK(TscDecode(Raw(1250)) == 1250 && TscDecode(Raw(1251)) == TSC_NONE, "upper bound");
    CHECK(TscDecode(Raw(-200)) == -200 && TscDecode(Raw(-201)) == TSC_NONE, "lower bound");
    CHECK(TscDecode(0xFFFFFFFFu) == -1, "all ones decodes to -0.1 (caught as frozen)");
}

/* levels, hysteresis, minimum time */
static void TestLevels(void)
{
    TSC_CFG c = Def();
    TSC_DOM s;
    unsigned int k;

    TscDomInit(&s);
    for (k = 0; k < 50; k++) CHECK(TscDomStep(&c, &s, 749, 0) == 0 && s.Lvl == 0, "74.9 no cap");
    CHECK(TscDomCap(&c, &s, 1, 0, 18) == TSC_NOCAP, "level 0 nocap");
    CHECK(TscDomStep(&c, &s, 750, 0) == 1 && s.Lvl == 1, "75.0 => 1 at once");
    CHECK(TscDomCap(&c, &s, 0, 13, 17) == 13 && TscDomCap(&c, &s, 1, 0, 18) == 9 && TscDomCap(&c, &s, 2, 0, 21) == 8, "cap1");
    (void)TscDomStep(&c, &s, 799, 0); CHECK(s.Lvl == 1, "79.9 stays 1");
    CHECK(TscDomStep(&c, &s, 800, 0) == 1 && s.Lvl == 2, "80.0 => 2");
    CHECK(TscDomCap(&c, &s, 0, 13, 17) == 10 && TscDomCap(&c, &s, 1, 0, 18) == 7 && TscDomCap(&c, &s, 2, 0, 21) == 6, "cap2");
    for (k = 0; k < 100; k++) (void)TscDomStep(&c, &s, 751, 0);
    CHECK(s.Lvl == 2, "75.1 > T2-Hyst holds 2");
    for (k = 0; k < 9; k++) { (void)TscDomStep(&c, &s, 750, 0); CHECK(s.Lvl == 2, "min time"); }
    (void)TscDomStep(&c, &s, 751, 0);                              /* series broken */
    for (k = 0; k < 9; k++) { (void)TscDomStep(&c, &s, 750, 0); CHECK(s.Lvl == 2, "min time restarted"); }
    CHECK(TscDomStep(&c, &s, 750, 0) == 1 && s.Lvl == 1, "2 -> 1 after MinS");
    for (k = 0; k < 100; k++) (void)TscDomStep(&c, &s, 701, 0);
    CHECK(s.Lvl == 1, "70.1 holds 1");
    for (k = 0; k < 9; k++) { (void)TscDomStep(&c, &s, 700, 0); CHECK(s.Lvl == 1, "min time 1"); }
    CHECK(TscDomStep(&c, &s, 700, 0) == 1 && s.Lvl == 0, "1 -> 0");
    /* straight from 0 to 2; cooling down only one step at a time */
    (void)TscDomStep(&c, &s, 900, 0); CHECK(s.Lvl == 2, "0 -> 2 at once");
    for (k = 0; k < 10; k++) (void)TscDomStep(&c, &s, 300, 0);
    CHECK(s.Lvl == 1, "one level per MinS");
    for (k = 0; k < 9; k++) (void)TscDomStep(&c, &s, 300, 0);
    CHECK(s.Lvl == 1, "second level needs its own MinS");
    (void)TscDomStep(&c, &s, 300, 0); CHECK(s.Lvl == 0, "released");
    /* ping-pong 74/76 and 79/81 every second: the level does not drop */
    for (k = 0; k < 400; k++) { unsigned int p = s.Lvl; (void)TscDomStep(&c, &s, (k & 1) ? 810 : 740, 0); CHECK(s.Lvl >= p, "pingpong"); }
    CHECK(s.Lvl == 2, "pingpong at 2");
}

/* holes in readings */
static void TestHoles(void)
{
    TSC_CFG c = Def();
    TSC_DOM s;
    unsigned int k, cap;

    TscDomInit(&s);
    (void)TscDomStep(&c, &s, 600, 0);
    (void)TscDomStep(&c, &s, TSC_NONE, 1); CHECK(s.Fault == 0 && s.Lvl == 0, "one hole tolerated");
    (void)TscDomStep(&c, &s, 600, 0);
    (void)TscDomStep(&c, &s, TSC_NONE, 1); CHECK(s.Fault == 0, "holes must be consecutive");
    CHECK(TscDomStep(&c, &s, TSC_NONE, 1) == 1 && s.Fault == 1, "two => fault");
    CHECK(TscDomCap(&c, &s, 0, 13, 17) == 13 && TscDomCap(&c, &s, 1, 0, 18) == 0, "fault => safe index");
    CHECK(TscDomCap(&c, &s, 1, 99, 18) == 0 && TscDomCap(&c, &s, 1, 18, 18) == 0, "safe outside LUT => 0");
    for (k = 0; k < 9; k++) { (void)TscDomStep(&c, &s, 400, 0); CHECK(s.Fault == 1, "fault held MinS"); }
    (void)TscDomStep(&c, &s, TSC_NONE, 1);
    for (k = 0; k < 9; k++) { (void)TscDomStep(&c, &s, 400, 0); CHECK(s.Fault == 1, "good run restarted by a hole"); }
    (void)TscDomStep(&c, &s, 400, 0); CHECK(s.Fault == 0 && s.Lvl == 2, "leaves fault through level 2");

    /* hole during cap: does not release, does not raise; safe index 13 > Idx2=10 silver => stays 10 */
    TscDomInit(&s);
    (void)TscDomStep(&c, &s, 820, 0);
    for (k = 0; k < 9; k++) (void)TscDomStep(&c, &s, 500, 0);
    (void)TscDomStep(&c, &s, 500, 1); CHECK(s.Lvl == 2, "bad tick blocks release");
    for (k = 0; k < 9; k++) (void)TscDomStep(&c, &s, 500, 0);
    CHECK(s.Lvl == 2, "bad tick restarts cool run");
    cap = TscDomCap(&c, &s, 0, kSafe[0], kRows[0]);
    for (k = 0; k < 500; k++) {
        (void)TscDomStep(&c, &s, TSC_NONE, 1);
        CHECK(TscDomCap(&c, &s, 0, kSafe[0], kRows[0]) <= cap, "fault must not raise the cap");
    }
    CHECK(TscDomCap(&c, &s, 0, kSafe[0], kRows[0]) == 10, "silver keeps 10, not 13");
    /* bad tick, but a valid sensor is hot: boost at once */
    TscDomInit(&s);
    (void)TscDomStep(&c, &s, 850, 1); CHECK(s.Lvl == 2 && s.Fault == 0, "escalate on a bad tick");
}

static void TestSensors(void)
{
    TSC_CFG c = Def();
    TSC_SENSOR sn[TSC_SENS];
    TSC_SAMPLE o;
    unsigned int raw[TSC_SENS], k, n;

    TscSensInit(sn);
    for (k = 0; k < 200; k++) {                                    /* quiet idle with noise 0.1 — no false "stuck" */
        Die(raw, 360, 365, 370, k);
        TscSensStep(&c, sn, raw, &o);
        CHECK(o.BadMask == 0 && o.Frozen == 0 && !o.Bad[0] && !o.Bad[1] && !o.Bad[2], "idle ok");
    }
    CHECK(o.T[0] == 360 && o.T[1] == 365 && o.T[2] == 369, "per-domain max %d %d %d", o.T[0], o.T[1], o.T[2]);
    /* domains: only the domain's own sensor; GPU/aoss are not counted */
    for (n = 0; n < TSC_SENS; n++) {
        unsigned int d;
        Die(raw, 360, 365, 370, 1000 + n);
        raw[n] = Raw(900);
        TscSensStep(&c, sn, raw, &o);
        for (d = 0; d < 3; d++) CHECK((o.T[d] == 900) == (gTscDomOf[n] == d), "sensor %u domain %u", n, d);
    }
    /* invalid / out of range */
    Die(raw, 360, 365, 370, 2000); raw[10] = 900; TscSensStep(&c, sn, raw, &o);
    CHECK(o.BadMask == (1u << 10) && o.Bad[2] && !o.Bad[0] && !o.Bad[1] && o.T[2] != TSC_NONE, "invalid 10 => only prime bad");
    Die(raw, 360, 365, 370, 2001); raw[3] = Raw(1300); TscSensStep(&c, sn, raw, &o);
    CHECK(o.BadMask == (1u << 3) && o.Bad[0] && !o.Bad[1] && o.T[0] == 360, "out of range ignored in max, domain bad");
    Die(raw, 360, 365, 370, 2002); raw[0] = 0; raw[15] = 0; TscSensStep(&c, sn, raw, &o);
    CHECK(o.BadMask == 0, "aoss/gpu holes are not ours");
    memset(raw, 0, sizeof(raw)); TscSensStep(&c, sn, raw, &o);
    CHECK(o.Bad[0] && o.Bad[1] && o.Bad[2] && o.T[0] == TSC_NONE && o.BadMask == 0x7FFEu, "all holes");

    /* stuck: #7 stays at 45.0, the rest heat up */
    TscSensInit(sn);
    for (k = 0; k < 200; k++) {
        int t = 400 + (int)k * 3;
        Die(raw, t, t, t, k);
        raw[7] = Raw(450);
        TscSensStep(&c, sn, raw, &o);
        if (k < 60) CHECK(o.StuckMask == 0, "not stuck before StuckS (k=%u)", k);
        else CHECK(o.StuckMask == (1u << 7) && o.Bad[1] && !o.Bad[0] && !o.Bad[2], "7 stuck k=%u mask %x", k, o.StuckMask);
    }
    Die(raw, 990, 990, 990, 1); TscSensStep(&c, sn, raw, &o);
    CHECK(o.StuckMask == 0 && !o.Bad[1], "sensor revived");
    /* a hole in the middle of sticking does not reset the history */
    TscSensInit(sn);
    for (k = 0; k < 80; k++) {
        Die(raw, 400 + (int)k * 3, 400, 400, k);
        raw[7] = (k % 10 == 5) ? 0u : Raw(450);
        TscSensStep(&c, sn, raw, &o);
    }
    CHECK((o.StuckMask & (1u << 7)) != 0, "holes do not heal a stuck sensor");
    /* stays exactly, but the rest barely move too => not "stuck" */
    TscSensInit(sn);
    for (k = 0; k < 300; k++) { Die(raw, 400, 400, 400, k); raw[7] = Raw(400); TscSensStep(&c, sn, raw, &o); }
    CHECK(o.StuckMask == 0 && o.Frozen == 0, "quiet die is not stuck");
    /* a stuck hot sensor does not weaken the maximum */
    TscSensInit(sn);
    for (k = 0; k < 100; k++) { Die(raw, 400, 400 + (int)k, 400, k); raw[8] = Raw(850); TscSensStep(&c, sn, raw, &o); }
    CHECK(o.T[1] == 850 && (o.StuckMask & (1u << 8)), "stuck hot sensor still counts");
    /* the whole controller froze */
    TscSensInit(sn);
    Die(raw, 500, 600, 700, 0);
    for (k = 0; k <= 60; k++) { TscSensStep(&c, sn, raw, &o); CHECK(o.Frozen == (k >= 60 ? 1u : 0u), "frozen k=%u", k); }
    CHECK(o.Bad[0] && o.Bad[1] && o.Bad[2], "frozen => all domains bad");
    for (n = 0; n < TSC_SENS; n++) raw[n] = 0xFFFFFFFFu;           /* the bus returns ones */
    for (k = 0; k <= 61; k++) TscSensStep(&c, sn, raw, &o);
    CHECK(o.Frozen == 1, "all ones => frozen");
}

/* two domains are independent: gold hot, silver cold, prime without a sensor */
static void TestDomains(void)
{
    TSC_CFG c = Def();
    TSC_SENSOR sn[TSC_SENS];
    TSC_SAMPLE o;
    TSC_DOM s[3];
    unsigned int raw[TSC_SENS], k, d;

    TscSensInit(sn);
    for (d = 0; d < 3; d++) TscDomInit(&s[d]);
    for (k = 0; k < 30; k++) {
        Die(raw, 600, 820, 600, k);
        raw[14] = 0;
        TscSensStep(&c, sn, raw, &o);
        for (d = 0; d < 3; d++) (void)TscDomStep(&c, &s[d], o.T[d], o.Bad[d]);
    }
    CHECK(s[0].Lvl == 0 && s[0].Fault == 0, "silver untouched");
    CHECK(s[1].Lvl == 2 && s[1].Fault == 0, "gold level 2");
    CHECK(s[2].Lvl == 0 && s[2].Fault == 1, "prime fault");
    CHECK(TscDomCap(&c, &s[0], 0, 13, 17) == TSC_NOCAP && TscDomCap(&c, &s[1], 1, 0, 18) == 7 &&
          TscDomCap(&c, &s[2], 2, 0, 21) == 0, "caps");
    /* silver 76 => 1, gold cools down and is released, prime recovered through level 2 */
    for (k = 0; k < 45; k++) {
        Die(raw, 761, 500, 500, 100 + k);
        TscSensStep(&c, sn, raw, &o);
        for (d = 0; d < 3; d++) (void)TscDomStep(&c, &s[d], o.T[d], o.Bad[d]);
        if (k == 9) CHECK(s[2].Fault == 0 && s[2].Lvl == 2 && s[1].Lvl == 1, "k=9");
    }
    CHECK(s[0].Lvl == 1 && s[1].Lvl == 0 && s[2].Lvl == 0 && s[2].Fault == 0, "independent release %u %u %u", s[0].Lvl,
          s[1].Lvl, s[2].Lvl);
}

static void TestGate(void)
{
    unsigned int m, kl, e2, fs, tp;
    for (m = 0; m <= 2; m++) for (kl = 0; kl < 2; kl++) for (e2 = 0; e2 < 2; e2++) for (fs = 0; fs < 2; fs++)
        for (tp = 0; tp < 2; tp++) {
            unsigned int w = TscGate(m, kl, e2, fs, tp);
            CHECK((w == TSC_W_ON) == (m == 2 && !kl && e2 && !fs && !tp), "gate %u%u%u%u%u => %u", m, kl, e2, fs, tp, w);
        }
    CHECK(TscGate(0, 1, 0, 0, 0) == TSC_W_OFF && TscGate(2, 1, 0, 1, 1) == TSC_W_KILL && TscGate(1, 0, 1, 0, 0) == TSC_W_LOG,
          "why order");
    CHECK(TscGate(2, 0, 0, 1, 0) == TSC_W_FS && TscGate(2, 0, 0, 0, 1) == TSC_W_E2 && TscGate(2, 0, 1, 0, 1) == TSC_W_TRY,
          "why order 2");
    CHECK(TscModeDown(2, 0) == 0 && TscModeDown(2, 1) == 1 && TscModeDown(1, 2) == 1 && TscModeDown(0, 2) == 0, "mode only down");
}

static void TestReadback(void)
{
    unsigned int run = 0;
    CHECK(TscRbVerdict(7, 7, 7, 0) == TSC_RB_OK && TscRbVerdict(7, 8, 7, 0) == TSC_RB_BAD, "verdict");
    CHECK(TscRbVerdict(7, 8, 8, 0) == TSC_RB_SKIP && TscRbVerdict(7, 8, 7, 1) == TSC_RB_SKIP, "race => skip");
    CHECK(TscRbVerdict(-1, 0xFFFFFFFFu, -1, 0) == TSC_RB_SKIP, "never written => skip");
    CHECK(TscRbStep(&run, TSC_RB_BAD) == 0 && TscRbStep(&run, TSC_RB_BAD) == 0, "two are not enough");
    CHECK(TscRbStep(&run, TSC_RB_SKIP) == 0 && run == 2, "skip keeps the run");
    CHECK(TscRbStep(&run, TSC_RB_BAD) == 1, "third => fail-safe");
    CHECK(TscRbStep(&run, TSC_RB_SKIP) == 0, "skip never fires");
    CHECK(TscRbStep(&run, TSC_RB_OK) == 0 && run == 0, "ok resets");
}

/* model of PepApplyDomain/PepDomCap: cap only limits from above, after release the request returns to the kernel's want */
static unsigned int Apply(unsigned int want, unsigned int maxIdx, unsigned int oldCap, unsigned int tsc)
{
    unsigned int cap = maxIdx;
    if (oldCap < cap) cap = oldCap;
    if (tsc < cap) cap = tsc;
    return want > cap ? cap : want;
}

static void TestRollbackAndFuzz(void)
{
    TSC_CFG c = Def();
    TSC_SENSOR sn[TSC_SENS];
    TSC_SAMPLE o;
    TSC_DOM s[3];
    unsigned int raw[TSC_SENS], k, d, n, rng = 12345, prev[3], w;
    const unsigned int maxIdx[3] = { 16, 17, 20 };

    TscSensInit(sn);
    for (d = 0; d < 3; d++) { TscDomInit(&s[d]); prev[d] = TSC_NOCAP; }
    for (k = 0; k < 40; k++) {                                     /* hot 10 s, then cold: up to cap 17 -> 7 -> 17 */
        Die(raw, 500, k < 10 ? 850 : 500, 500, k);
        TscSensStep(&c, sn, raw, &o);
        (void)TscDomStep(&c, &s[1], o.T[1], o.Bad[1]);
        w = Apply(17, 17, TSC_NOCAP, TscDomCap(&c, &s[1], 1, 0, 18));
        if (k < 10) CHECK(w == 7, "capped request %u", w);
        if (k == 25) CHECK(w == 9, "level 1 request %u", w);
        if (k == 39) CHECK(w == 17, "request restored %u", w);
    }
    CHECK(Apply(3, 17, TSC_NOCAP, 7) == 3, "cap never raises a lower request");
    CHECK(Apply(17, 17, 2, 7) == 2 && Apply(17, 5, TSC_NOCAP, 7) == 5, "never loosens other caps");

    /* phases: invariants. (1) ceiling rises only on a valid tick; (2) T >= T2 of a valid sensor => ceiling <= Idx2 */
    TscSensInit(sn);
    for (d = 0; d < 3; d++) TscDomInit(&s[d]);
    for (k = 0; k < 200000; k++) {
        for (n = 0; n < TSC_SENS; n++) {
            rng = rng * 1103515245u + 12345u;
            if (((rng >> 16) & 63u) == 0) raw[n] = rng;            /* garbage */
            else raw[n] = Raw((int)(500 + ((k / 64u) % 8u) * 50u + ((rng >> 20) & 15u)));
        }
        TscSensStep(&c, sn, raw, &o);
        for (d = 0; d < 3; d++) {
            unsigned int cap;
            (void)TscDomStep(&c, &s[d], o.T[d], o.Bad[d]);
            cap = TscDomCap(&c, &s[d], d, kSafe[d], kRows[d]);
            CHECK(!(cap > prev[d] && o.Bad[d] != 0) , "cap rose on a bad tick k=%u d=%u", k, d);
            CHECK(!(o.T[d] >= c.T2 && cap > c.Idx2[d]), "hot but cap %u k=%u d=%u", cap, k, d);
            CHECK(cap == TSC_NOCAP || cap <= maxIdx[d], "cap inside LUT");
            prev[d] = cap;
        }
    }
}

/* expected L table (gExpL0..2) against Linux cpufreq sysfs frequencies on this tablet: formula src/L*19.2 MHz */
static void TestLut(void)
{
    static const unsigned char l0[17] = { 15, 21, 27, 32, 36, 41, 46, 51, 56, 61, 65, 70, 74, 79, 84, 89, 94 };
    static const unsigned char l1[18] = { 37, 43, 49, 55, 61, 67, 72, 77, 82, 87, 92, 97, 102, 107, 112, 117, 122, 126 };
    static const unsigned char l2[21] = { 44, 50, 56, 62, 68, 73, 79, 85, 91, 97, 103, 108, 113, 118, 123, 128, 133, 138, 143,
                                          148, 166 };
    static const unsigned int f0[17] = { 300000, 403200, 518400, 614400, 691200, 787200, 883200, 979200, 1075200, 1171200,
        1248000, 1344000, 1420800, 1516800, 1612800, 1708800, 1804800 };
    static const unsigned int f1[18] = { 710400, 825600, 940800, 1056000, 1171200, 1286400, 1382400, 1478400, 1574400,
        1670400, 1766400, 1862400, 1958400, 2054400, 2150400, 2246400, 2342400, 2419200 };
    static const unsigned int f2[21] = { 844800, 960000, 1075200, 1190400, 1305600, 1401600, 1516800, 1632000, 1747200,
        1862400, 1977600, 2073600, 2169600, 2265600, 2361600, 2457600, 2553600, 2649600, 2745600, 2841600, 3187200 };
    unsigned int i;
    for (i = 0; i < 17; i++) CHECK((i == 0 ? 300000u : l0[i] * 19200u) == f0[i], "silver %u", i);
    for (i = 0; i < 18; i++) CHECK(l1[i] * 19200u == f1[i], "gold %u", i);
    for (i = 0; i < 21; i++) CHECK(l2[i] * 19200u == f2[i], "prime %u", i);
}

int main(void)
{
    TestParse();
    TestDecode();
    TestLevels();
    TestHoles();
    TestSensors();
    TestDomains();
    TestGate();
    TestReadback();
    TestRollbackAndFuzz();
    TestLut();
    printf("%d checks, %d failed\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
