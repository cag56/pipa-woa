// SPDX-License-Identifier: MIT
/*
 * sstsim.c -- host test of the pure logic M1/M2 (pepsst.h), pipapep 3.0.0.34.
 * cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -o sstsim pipapep/test/sstsim.c && ./sstsim
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../pepsst.h"

static int gFail = 0, gN = 0;
#define CHECK(c) do { gN++; if (!(c)) { gFail++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

/* a fake window of 0x400 B + a log of the accesses */
static unsigned char gMem[SST_MAP_BYTES];
static unsigned gAcc[SST_MAP_BYTES / 4], gAccN = 0, gFailOff = 0xFFFFFFFFu;

static int FakeRd(void *Ctx, sst_u Off, sst_u *Val)
{
    (void)Ctx;
    if (Off >= SST_MAP_BYTES || (Off & 3u)) { gFail++; printf("FAIL: the callback got the offset 0x%x\n", Off); return 0; }
    gAcc[Off / 4]++;
    gAccN++;
    if (Off == gFailOff) return 0;
    memcpy(Val, gMem + Off, 4);
    return 1;
}

static void put32(unsigned off, unsigned v) { memcpy(gMem + off, &v, 4); }
static void put64(unsigned off, unsigned long long v) { memcpy(gMem + off, &v, 8); }

static void fill(unsigned base_cnt, unsigned long long base_acc)
{
    static const char *nm[3] = { "aosd", "cxsd", "ddr" };
    unsigned i, t;
    memset(gMem, 0xA5, sizeof(gMem));                       /* junk outside the whitelist */
    put32(SST_OFF_RPM, SST_AGREE_VAL);
    put32(SST_OFF_DDR, 0x000F00C0u);
    for (i = 0; i < 3; i++) {
        unsigned o = SST_REC_OFF + i * SST_REC_BYTES;
        t = 0;
        memcpy(&t, nm[i], strlen(nm[i]));
        put32(o + 0, t);
        put32(o + 4, base_cnt + i);
        put64(o + 8, 1000ull + i);
        put64(o + 16, 2000ull + i);
        put64(o + 24, base_acc + 100ull * i);
    }
}

int main(void)
{
    SLG g, z;
    SST_SNAP s, a, b;
    SST_DELTA d, sum;
    unsigned off, n, i;
    sst_u raws[] = { 0u, 2u, 0xFFFFFFFFu, 0x100u, 1u };

    /* 1. switches: only 1 turns on; off => notifications change nothing */
    for (i = 0; i < 4; i++) {
        memset(&g, 0, sizeof(g));
        SlgInit(&g, raws[i], raws[i]);
        CHECK(g.On == 0 && g.SstOn == 0 && g.SlqOn == 0);
        z = g;
        SlgEpoch(&g, 1); SlgEpoch(&g, 0); SlgSys(&g, 1); SlgSys(&g, 0);
        CHECK(memcmp(&g, &z, sizeof(g)) == 0);
    }
    memset(&g, 0, sizeof(g)); SlgInit(&g, 1, 0); CHECK(g.On && g.SstOn && !g.SlqOn);
    memset(&g, 0, sizeof(g)); SlgInit(&g, 0, 1); CHECK(g.On && !g.SstOn && g.SlqOn);
    memset(&g, 0, sizeof(g)); SlgInit(&g, 1, 1); CHECK(g.On && g.SstOn && g.SlqOn);

    /* 2. epoch / sys flags */
    SlgEpoch(&g, 1);
    CHECK(g.Epoch == 1 && g.WantIn == 1 && g.WantOut == 0 && g.EpochN == 1);
    SlgEpoch(&g, 0);
    CHECK(g.Epoch == 0 && g.WantOut == 1 && g.EpochN == 2);
    SlgSys(&g, 1); CHECK(g.Sys == 1 && g.SysN == 1);
    SlgSys(&g, 0); CHECK(g.Sys == 0 && g.SysN == 2);

    /* 3. whitelist: exactly 26 offsets */
    for (off = 0, n = 0; off < 0x2000; off++) {
        int w = SstWlOk(off);
        int exp = ((off & 3u) == 0) && (off == 4 || off == 0x1C || (off >= 0x48 && off < 0xA8));
        CHECK(w == exp);
        n += (unsigned)w;
    }
    CHECK(n == 26);
    CHECK(SST_REC_END == 0xA8u && SST_AGREE_VAL == 0x000F0048u && SST_PHYS == 0x0C3F0000u && SST_MAP_BYTES == 0x400u);
    CHECK(sizeof(SST_SNAP) == 128 && sizeof(SST_DELTA) == 40 && sizeof(SST_REC) == 32);

    /* 4. snapshot: every offset of the whitelist exactly once, nothing else */
    fill(10, 5000);
    memset(gAcc, 0, sizeof(gAcc)); gAccN = 0; gFailOff = 0xFFFFFFFFu;
    CHECK(SstRead(&a, FakeRd, 0, 777, SST_HZ) == 1);
    CHECK(gAccN == 26);
    for (off = 0; off < SST_MAP_BYTES; off += 4) CHECK(gAcc[off / 4] == (SstWlOk(off) ? 1u : 0u));
    CHECK(a.Ok == 1 && a.Valid == 1 && a.Off04 == SST_AGREE_VAL && a.Off1C == 0x000F00C0u && a.Qpc == 777 && a.QpcHz == SST_HZ);
    CHECK(memcmp(&a.Rec[0].Type, "aosd", 4) == 0 && memcmp(&a.Rec[2].Type, "ddr", 3) == 0);
    CHECK(a.Rec[1].Count == 11 && a.Rec[2].LastEn == 1002 && a.Rec[2].LastEx == 2002 && a.Rec[2].Acc == 5200);

    /* 5. a failed read => Ok 0, Valid 0 */
    gFailOff = SST_REC_OFF + 0x24;
    CHECK(SstRead(&s, FakeRd, 0, 1, 1) == 0 && s.Ok == 0 && s.Valid == 0);
    gFailOff = 0xFFFFFFFFu;
    CHECK(SstRead(&s, 0, 0, 1, 1) == 0 && s.Ok == 0);         /* without a callback -- nothing */

    /* 6. a type that is not printable => Valid 0, Ok 1 */
    put32(SST_REC_OFF + SST_REC_BYTES, 0x00000000u);
    CHECK(SstRead(&s, FakeRd, 0, 1, 1) == 1 && s.Valid == 0);
    put32(SST_REC_OFF + SST_REC_BYTES, 0x64780063u);           /* "c\0xd" -- a character after the zero */
    CHECK(SstRead(&s, FakeRd, 0, 1, 1) == 1 && s.Valid == 0);
    put32(SST_REC_OFF + SST_REC_BYTES, 0x20726464u);           /* "ddr " -- fine */
    CHECK(SstRead(&s, FakeRd, 0, 1, 1) == 1 && s.Valid == 1);

    /* 7. delta: overflow of u32, backwards => Bad, sum */
    fill(0xFFFFFFFEu, 5000);
    CHECK(SstRead(&a, FakeRd, 0, 1, 1));
    fill(3, 9000);
    CHECK(SstRead(&b, FakeRd, 0, 2, 1));
    memset(&sum, 0, sizeof(sum));
    SstDelta(&a, &b, &d, &sum);
    CHECK(d.Count[0] == 5 && d.Count[1] == 5 && d.Acc[0] == 4000 && d.Bad == 0);
    SstDelta(&b, &a, &d, &sum);                                 /* time goes back */
    CHECK(d.Bad == 3 && d.Acc[1] == 0 && sum.Bad == 3 && sum.Acc[0] == 4000);
    SstDelta(&a, &b, &d, 0);
    CHECK(d.Bad == 0);

    /* 8. decision of the tick */
    CHECK(SstWhat(0, 0, 0, 1, 1, 999, 60) == SST_A_NONE);
    CHECK(SstWhat(0, 1, 1, 0, 0, 0, 60) == SST_A_BASE);
    CHECK(SstWhat(1, 1, 1, 1, 0, 0, 60) == SST_A_IN);
    CHECK(SstWhat(1, 1, 0, 1, 0, 0, 60) == SST_A_NONE);       /* WantIn outside an epoch -- waits */
    CHECK(SstWhat(1, 1, 0, 0, 1, 0, 60) == SST_A_OUT);
    CHECK(SstWhat(1, 1, 0, 1, 1, 0, 60) == SST_A_OUT);         /* a short epoch: close it first */
    CHECK(SstWhat(1, 1, 1, 0, 1, 0, 60) == SST_A_NONE);       /* WantOut inside an epoch -- waits */
    CHECK(SstWhat(1, 1, 0, 0, 0, 60, 60) == SST_A_LAST);
    CHECK(SstWhat(1, 1, 0, 0, 0, 59, 60) == SST_A_NONE);
    CHECK(SstWhat(1, 1, 1, 0, 0, 999, 60) == SST_A_NONE);     /* no periodic ones inside an epoch */
    CHECK(SstWhat(1, 1, 0, 0, 0, 999, 0) == SST_A_NONE);

    /* 8b. 3.0.0.35: Sst_Pend is removed only after the first good pair IN/OUT */
    {
        sst_u act, pend, inok, inok_cur, okv, k, t, cleared_at;
        /* truth table: only Pend && OUT && InOk && OutOk */
        for (k = 0; k < 64; k++) {
            sst_u p = k & 1, a = (k >> 1) & 7, ii = (k >> 4) & 1, oo = (k >> 5) & 1;
            CHECK(SstPendClearOk(p, a, ii, oo) == (p && a == SST_A_OUT && ii && oo));
        }
        /* model of the ticks: base -> periodic -> IN (with/without a failure) -> OUT (with/without a failure) */
        for (k = 0; k < 4; k++) {                               /* bit0: IN fails, bit1: OUT fails */
            pend = 0; inok = 0; cleared_at = 0;
            memset(&g, 0, sizeof(g));
            SlgInit(&g, 1, 0);
            for (t = 1; t <= 400; t++) {
                sst_u based = (t > 1);
                if (t == 100) SlgEpoch(&g, 1);
                if (t == 200) SlgEpoch(&g, 0);
                if (t == 250) SlgEpoch(&g, 1);
                if (t == 300) SlgEpoch(&g, 0);
                act = SstWhat(based, 1, (sst_u)g.Epoch, (sst_u)g.WantIn, (sst_u)g.WantOut, 60, 60);
                okv = 1;
                if (act == SST_A_BASE) { pend = 1; continue; }
                if (act == SST_A_IN) { g.WantIn = 0; inok_cur = (t < 250 && (k & 1)) ? 0 : 1; inok = inok_cur; }
                if (act == SST_A_OUT) {
                    g.WantOut = 0;
                    okv = (t < 250 && (k & 2)) ? 0 : 1;
                    if (SstPendClearOk(pend, act, inok, okv)) { pend = 0; cleared_at = t; }
                    inok = 0;
                }
                if (t < 200) CHECK(pend == 1);                  /* the base and periodic snapshots do NOT remove the marker */
            }
            if (k == 0) CHECK(cleared_at == 200);               /* the first pair succeeded */
            else CHECK(cleared_at == 300);                      /* the first pair failed => only the second removes it */
            CHECK(pend == 0);
        }
    }

    /* 9. M2 */
    CHECK(SlqPeriod(1, 0, 1000) == SLQ_TICK_MS);
    CHECK(SlqPeriod(0, 0, 1000) == 1000);
    for (i = 0; i < 16; i++) CHECK(SlqPeriod(1, 1u << i, 1000) == 1000);

    printf("sstsim: %d checks, %d failures\n", gN, gFail);
    return gFail ? 1 : 0;
}
