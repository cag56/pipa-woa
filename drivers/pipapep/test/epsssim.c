// SPDX-License-Identifier: MIT
/*
 * epsssim.c — хост-тест чистої логіки модуля «EPSS напряму» (../pepepss.h + ../peptscap.h), 3.0.0.27, NOTES §10.27.
 * Збирає epssmut.py з -DEPS_WR_ALLOWED=1 (режим 2 у логіці); epssoff.c — без нього, як драйвер. Не входить у драйвер.
 */
#include <stdio.h>
#include <string.h>
#include "../pepepss.h"

static int gFail = 0, gChecks = 0;
#define CHECK(cond, ...) do { gChecks++; if (!(cond)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

static const unsigned int kRows[3] = { 17, 18, 21 };

static EPS_CFG Parse(unsigned int have, unsigned int mode, unsigned int key, unsigned char i0, unsigned char i1, unsigned char i2)
{
    EPS_RAW r;
    EPS_CFG c;
    memset(&r, 0, sizeof(r));
    r.Have = have; r.Mode = mode; r.Key = key; r.Idx[0] = i0; r.Idx[1] = i1; r.Idx[2] = i2;
    EpsParse(&r, kRows, &c);
    return c;
}

static TSC_CFG TscDef(void)
{
    TSC_RAW r;
    TSC_CFG c;
    memset(&r, 0, sizeof(r));
    TscParse(&r, kRows, &c);
    return c;
}

int main(void)
{
    EPS_CFG c;
    TSC_CFG tc = TscDef();
    TSC_DOM s;
    unsigned int d, i, t;
    int temps[3];

    /* ---- режим ---- */
    c = Parse(0, 0, 0, 0, 0, 0); CHECK(c.Mode == 0 && c.Rej == 0, "absent => 0");
    c = Parse(EPS_P_MODE, 0, 0, 0, 0, 0); CHECK(c.Mode == 0 && c.Rej == 0, "0 => 0");
    c = Parse(EPS_P_MODE, 1, 0, 0, 0, 0); CHECK(c.Mode == 1 && c.Rej == 0, "1 => 1");
    c = Parse(EPS_P_MODE, 2, 0, 0, 0, 0); CHECK(c.Mode == 1 && c.Rej == EPS_P_KEY, "2 without key => 1 (%u %x)", c.Mode, c.Rej);
    c = Parse(EPS_P_MODE, 2, EPS_KEY, 0, 0, 0); CHECK(c.Mode == 1 && c.Rej == EPS_P_KEY, "key value without Have bit => 1");
    c = Parse(EPS_P_MODE | EPS_P_KEY, 2, EPS_KEY + 1, 0, 0, 0); CHECK(c.Mode == 1 && c.Rej == EPS_P_KEY, "wrong key => 1");
    c = Parse(EPS_P_MODE | EPS_P_KEY, 2, EPS_KEY, 0, 0, 0); CHECK(c.Mode == 2 && c.Rej == 0, "key => 2 (%u)", c.Mode);
    c = Parse(EPS_P_MODE | EPS_P_KEY, 3, EPS_KEY, 0, 0, 0); CHECK(c.Mode == 0 && c.Rej == EPS_P_MODE, "3 => 0");
    c = Parse(EPS_P_MODE | EPS_P_KEY, 0xFFFFFFFFu, EPS_KEY, 0, 0, 0); CHECK(c.Mode == 0 && (c.Rej & EPS_P_MODE), "-1 => 0");
    CHECK(EPS_KEY == 0x32535045u, "key constant");

    /* ---- EpssIdx ---- */
    c = Parse(0, 0, 0, 0, 0, 0); CHECK(c.Idx[0] == 13 && c.Idx[1] == 9 && c.Idx[2] == 8, "defaults 13/9/8");
    c = Parse(EPS_P_IDX, 0, 0, 16, 11, 10); CHECK(c.Idx[0] == 16 && c.Idx[1] == 11 && c.Idx[2] == 10 && c.Rej == 0, "hard max ok");
    c = Parse(EPS_P_IDX, 0, 0, 0, 0, 0); CHECK(c.Idx[0] == 0 && c.Idx[1] == 0 && c.Idx[2] == 0 && c.Rej == 0, "zeros ok");
    c = Parse(EPS_P_IDX, 0, 0, 17, 11, 10); CHECK(c.Idx[0] == 13 && c.Idx[1] == 9 && c.Rej == EPS_P_IDX, "silver 17 > hard max");
    c = Parse(EPS_P_IDX, 0, 0, 16, 12, 10); CHECK(c.Idx[1] == 9 && c.Idx[0] == 13 && c.Rej == EPS_P_IDX, "gold 12 > hard max");
    c = Parse(EPS_P_IDX, 0, 0, 16, 11, 11); CHECK(c.Idx[2] == 8 && c.Idx[0] == 13 && c.Rej == EPS_P_IDX, "prime 11 > hard max");
    c = Parse(EPS_P_IDX, 0, 0, 0xFF, 0, 0); CHECK(c.Idx[0] == 13 && c.Rej == EPS_P_IDX, "0xFF");
    {   /* межа рядків: таблиця з 10 рядками => 10 відкинуто, 9 прийнято, типові обрізано до rows-1 */
        unsigned int small[3] = { 10, 10, 10 };
        EPS_RAW r; memset(&r, 0, sizeof(r));
        r.Have = EPS_P_IDX; r.Idx[0] = 9; r.Idx[1] = 9; r.Idx[2] = 9;
        EpsParse(&r, small, &c); CHECK(c.Rej == 0 && c.Idx[0] == 9 && c.Idx[1] == 9 && c.Idx[2] == 9, "rows-1 accepted");
        r.Idx[1] = 10;
        EpsParse(&r, small, &c); CHECK(c.Rej == EPS_P_IDX && c.Idx[0] == 9 && c.Idx[1] == 9 && c.Idx[2] == 8, "rows rejected, default clipped %u %u %u", c.Idx[0], c.Idx[1], c.Idx[2]);
    }

    /* ---- ворота: кожна умова і порядок ---- */
    CHECK(EpsGate(0, 1, EPS_W_HOT, 1, 1, 0, 1, 0) == EPS_W_OFF, "off first");
    CHECK(EpsGate(2, 1, EPS_W_HOT, 1, 1, 0, 1, 0) == EPS_W_KILL, "kill");
    CHECK(EpsGate(1, 0, EPS_W_HOT, 1, 1, 0, 1, 0) == EPS_W_LOG, "log");
    CHECK(EpsGate(2, 0, EPS_W_HOT, 1, 1, 0, 1, 0) == EPS_W_HOT, "latch");
    CHECK(EpsGate(2, 0, 0, 1, 1, 0, 1, 0) == EPS_W_FS, "fs");
    CHECK(EpsGate(2, 0, 0, 0, 1, 0, 1, 0) == EPS_W_E2, "e2");
    CHECK(EpsGate(2, 0, 0, 0, 0, 0, 1, 0) == EPS_W_HW, "hw");
    CHECK(EpsGate(2, 0, 0, 0, 0, 1, 1, 0) == EPS_W_WAIT, "wait");
    CHECK(EpsGate(2, 0, 0, 0, 0, 1, 0, 0) == EPS_W_TS, "ts");
    CHECK(EpsGate(2, 0, 0, 0, 0, 1, 0, 1) == EPS_W_ON, "on");
    CHECK(EpsGate(3, 0, 0, 0, 0, 1, 0, 1) == EPS_W_LOG, "mode 3 never writes");
    CHECK(EpsModeDown(2, 1) == 1 && EpsModeDown(1, 2) == 1 && EpsModeDown(2, 0) == 0 && EpsModeDown(0, 2) == 0, "mode down only");

    /* ---- ціль ---- */
    c = Parse(EPS_P_IDX, 0, 0, 16, 11, 10);
    CHECK(EpsTarget(&c, 0, 16, 17, TSC_NOCAP) == 16, "no caps");
    CHECK(EpsTarget(&c, 0, 12, 17, TSC_NOCAP) == 12, "PepMaxIdx");
    CHECK(EpsTarget(&c, 1, 17, 18, TSC_NOCAP) == 11 && EpsTarget(&c, 2, 20, 21, TSC_NOCAP) == 10, "cfg");
    CHECK(EpsTarget(&c, 2, 20, 21, 6) == 6, "tsens cap");
    CHECK(EpsTarget(&c, 0, 16, 5, TSC_NOCAP) == 4, "rows-1");
    CHECK(EpsTarget(&c, 0, 16, 0, TSC_NOCAP) == EPS_NONE, "rows 0");
    c.Idx[2] = 20;                                              /* навіть якщо Idx обійшов EpsParse — жорстка стеля */
    CHECK(EpsTarget(&c, 2, 20, 21, TSC_NOCAP) == 10, "hard max inside target");

    /* ---- гаряче ---- */
    temps[0] = 849; temps[1] = TSC_NONE; temps[2] = 600;
    CHECK(EpsHot(temps, 849, 850) == 0, "849 not hot");
    CHECK(EpsHot(temps, 850, 850) == 1, "tAll 850 hot");
    CHECK(EpsHot(temps, TSC_NONE, 850) == 0, "none ignored");
    temps[2] = 850; CHECK(EpsHot(temps, TSC_NONE, 850) == 1, "prime 850 hot");
    temps[2] = 600; temps[1] = 900; CHECK(EpsHot(temps, 0, 850) == 1, "gold hot");
    temps[0] = temps[1] = temps[2] = TSC_NONE; CHECK(EpsHot(temps, TSC_NONE, 850) == 0, "all none");

    /* ---- смуги, LMh, сторонній запис ---- */
    CHECK(EpsBand(599) == 0 && EpsBand(600) == 1 && EpsBand(699) == 1 && EpsBand(700) == 2 && EpsBand(749) == 2, "bands lo");
    CHECK(EpsBand(750) == 3 && EpsBand(799) == 3 && EpsBand(800) == 4 && EpsBand(849) == 4 && EpsBand(850) == 5, "bands mid");
    CHECK(EpsBand(899) == 5 && EpsBand(900) == 6 && EpsBand(1250) == 6 && EpsBand(-200) == 0 && EpsBand(TSC_NONE) == 7, "bands hi");
    CHECK(EpsLmh(5, 17, 1, 61, 60) == 1 && EpsLmh(5, 17, 1, 61, 61) == 0 && EpsLmh(5, 17, 1, 61, 62) == 0, "lmh L");
    CHECK(EpsLmh(17, 17, 1, 61, 0) == 0 && EpsLmh(16, 17, 1, 94, 93) == 1, "lmh rows");
    CHECK(EpsLmh(0, 17, 0, 15, 14) == 0, "lmh src0");
    CHECK(EpsForeign(0, 0, 13, 13) == 0 && EpsForeign(0, 0, 14, 13) == 1, "foreign");
    CHECK(EpsForeign(1, 0, 14, 13) == 0 && EpsForeign(0, 1, 14, 13) == 0, "foreign: ours/E2");

    /* ---- разом із peptscap.h: ціль за рівнями 75/80 °C (стелі TsCapIdx1/2) ---- */
    c = Parse(EPS_P_IDX, 0, 0, 16, 11, 10);
    for (d = 0; d < 3; d++) {
        unsigned int safe = (d == 0) ? 13 : 0, want1[3] = { 13, 9, 8 }, want2[3] = { 10, 7, 6 };
        TscDomInit(&s);
        (void)TscDomStep(&tc, &s, 600, 0);
        t = EpsTarget(&c, d, kRows[d] - 1, kRows[d], TscDomCap(&tc, &s, d, safe, kRows[d]));
        CHECK(t == c.Idx[d], "dom %u cool %u", d, t);
        (void)TscDomStep(&tc, &s, 750, 0);
        t = EpsTarget(&c, d, kRows[d] - 1, kRows[d], TscDomCap(&tc, &s, d, safe, kRows[d]));
        CHECK(t == want1[d], "dom %u 75 C => %u (%u)", d, want1[d], t);
        (void)TscDomStep(&tc, &s, 800, 0);
        t = EpsTarget(&c, d, kRows[d] - 1, kRows[d], TscDomCap(&tc, &s, d, safe, kRows[d]));
        CHECK(t == want2[d], "dom %u 80 C => %u (%u)", d, want2[d], t);
        for (i = 0; i < 10; i++) (void)TscDomStep(&tc, &s, 750, 0);
        CHECK(s.Lvl == 1, "dom %u 80->1 after 10 s at 75.0", d);
        for (i = 0; i < 10; i++) (void)TscDomStep(&tc, &s, 700, 0);
        t = EpsTarget(&c, d, kRows[d] - 1, kRows[d], TscDomCap(&tc, &s, d, safe, kRows[d]));
        CHECK(s.Lvl == 0 && t == c.Idx[d], "dom %u back to cfg %u", d, t);
        (void)TscDomStep(&tc, &s, TSC_NONE, 1);
        (void)TscDomStep(&tc, &s, TSC_NONE, 1);
        t = EpsTarget(&c, d, kRows[d] - 1, kRows[d], TscDomCap(&tc, &s, d, safe, kRows[d]));
        CHECK(s.Fault == 1 && t == safe, "dom %u fault => <= UEFI row (%u)", d, t);
    }
    /* типова ціль ніколи не вища за рівень 1 TSENS-капу => сам по собі рівень 1 її не знижує */
    c = Parse(0, 0, 0, 0, 0, 0);
    for (d = 0; d < 3; d++) CHECK(c.Idx[d] == tc.Idx1[d], "default = TsCapIdx1 dom %u", d);

    printf("epsssim: %d перевірок, %d збоїв\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
