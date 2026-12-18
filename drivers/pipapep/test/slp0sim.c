// SPDX-License-Identifier: MIT
/*
 * slp0sim.c — хост-тест модуля сну M0 (pepslp0.h, pipapep 3.0.0.32, NOTES §10.32). Не входить у збірку драйвера.
 * Запуск: cc -std=gnu99 -Wall -fsanitize=address,undefined -o slp0sim pipapep/test/slp0sim.c && ./slp0sim
 *
 * Частина 1 «вимкнено = 0 змін»: для SleepM0 відсутній / 0 / 2 / 0xFFFFFFFF жоден виклик не змінює ЖОДНОГО байта стану
 *   (крім Raw/On у Slp0Init), Slp0FlushOk = 0 (дампу немає). Вхідні масиви ядра лише читаються (const) і не змінюються.
 * Частина 2 «увімкнено»: причини REGISTER, переповнення, гістограма 0x25/0x26 і час, Veto, epoch, 0x27/0x28, F/D-стани.
 */
#include <stdio.h>
#include <string.h>
#include "../pepslp0.h"

static int gChecks, gFail;
#define CHECK(cond, ...) do { gChecks++; if (!(cond)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static SLP0 S, Z;

static void Drive(SLP0 *s, const slp_u *st, slp_u n)
{
    static const slp_wc id[] = { '\\', '_', 'S', 'B', '.', 'U', 'C', 'P', '0' };
    slp_u i;
    for (i = 0; i < 50; i++) Slp0Reg(s, i % 5, id, 9, 2, 3, i % 5 == 0 ? i : SLP0_NO_SLOT);
    Slp0Reg(s, 1, 0, 100, 0, 0, SLP0_NO_SLOT);
    for (i = 0; i < 20; i++) {
        Slp0LpiPre(s, n, st, 1000 + i * 10, 0);
        Slp0LpiCpl(s, n, st, 1005 + i * 10);
        Slp0LpiPre(s, 0, 0, 1, 0);
        Slp0LpiCpl(s, 0, 0, 1);
        Slp0LpiPre(s, 2, 0, 1, (slp_l)0xC0000184);
        Slp0Epoch(s, i & 1 ? 0 : 1, 5000 + i * 100);
        Slp0Sys(s, i & 1 ? 0 : 1, 9000 + i * 100);
        Slp0DevIdle(s, i % 20, i % 3);
        Slp0DevD(s, i % 20, 4);
    }
}

int main(void)
{
    static const slp_u raws[] = { 0xFFFFFFFFu, 0u, 2u, 3u, 0x101u, 0x80000001u };
    slp_u st[3] = { 0, 2, 17 }, stc[3];
    slp_u i;

    /* ---- 1. вимкнено: 0 змін ---- */
    for (i = 0; i < sizeof(raws) / sizeof(raws[0]); i++) {
        memset(&S, 0, sizeof(S));
        Slp0Init(&S, raws[i]);
        CHECK(S.On == 0 && S.Raw == raws[i], "raw 0x%lx must be off", (unsigned long)raws[i]);
        memcpy(stc, st, sizeof(st));
        Drive(&S, st, 3);
        CHECK(memcmp(st, stc, sizeof(st)) == 0, "kernel array changed");
        memset(&Z, 0, sizeof(Z));
        Z.Raw = raws[i];
        CHECK(memcmp(&S, &Z, sizeof(S)) == 0, "raw 0x%lx: state changed while off", (unsigned long)raws[i]);
        CHECK(!Slp0FlushOk(&S), "raw 0x%lx: flush allowed while off", (unsigned long)raws[i]);
    }
    /* стан після нулів (до PepReadParameters / ключ не відкрився) — теж вимкнено */
    memset(&S, 0, sizeof(S));
    Drive(&S, st, 3);
    memset(&Z, 0, sizeof(Z));
    CHECK(memcmp(&S, &Z, sizeof(S)) == 0 && !Slp0FlushOk(&S), "zero state must stay inert");

    /* ---- 2. увімкнено ---- */
    memset(&S, 0, sizeof(S));
    Slp0Init(&S, 1);
    CHECK(S.On == 1, "SleepM0=1 must enable");
    memcpy(stc, st, sizeof(st));
    Drive(&S, st, 3);
    CHECK(memcmp(st, stc, sizeof(st)) == 0, "kernel array changed (on)");
    CHECK(S.RegN == 51, "RegN %ld", (long)S.RegN);
    CHECK(S.Reg[0].Ready && S.Reg[0].Why == 0 && S.Reg[0].Slot == 0 && S.Reg[0].Comp == 2 && S.Reg[0].FStates0 == 3,
          "reg0");
    CHECK(S.Reg[1].Why == 1 && S.Reg[1].Slot == SLP0_NO_SLOT && S.Reg[4].Why == 4 && S.Reg[39].Ready, "reg reasons");
    CHECK(S.Reg[0].Id[0] == '\\' && S.Reg[0].Id[8] == '0' && S.Reg[0].Id[9] == 0, "reg id");
    CHECK(Slp0WhyChar(0) == 'A' && Slp0WhyChar(1) == '1' && Slp0WhyChar(4) == '4' && Slp0WhyChar(9) == '?', "why char");
    CHECK(S.LpiPre[0] == 20 && S.LpiPre[2] == 20 && S.LpiCpl[0] == 20 && S.LpiCpl[2] == 20, "lpi hist");
    CHECK(S.LpiAcc[0] == 100 && S.LpiAcc[2] == 100, "lpi acc %lld", (long long)S.LpiAcc[0]);
    CHECK(S.LpiBad == 20 + 20 + 20, "lpi bad %ld", (long)S.LpiBad);   /* 17 у Pre і Cpl + NULL-масив */
    CHECK(S.LpiPreN0 == 20 && S.LpiCplN0 == 20 && S.LpiCntLast == 2, "lpi n0/last");
    CHECK(S.Veto == 20, "veto counts our non-success status: %ld", (long)S.Veto);
    CHECK(S.EpochOn == 10 && S.EpochOff == 10 && S.EpochAcc == 1000 && S.EpochIn == 0, "epoch %lld", (long long)S.EpochAcc);
    CHECK(S.SysEnter == 10 && S.SysResume == 10 && S.SysAcc == 1000 && S.SysIn == 0, "sys");
    {
        slp_l sum = 0;
        for (i = 0; i < SLP0_DEV_N; i++) sum += S.DevF0[i] + S.DevFx[i];
        CHECK(S.DevF0[0] == 1 && S.DevFx[1] == 1 && S.DevD[5] == 4 && sum == 16, "dev (slots >= 16 ignored), sum %ld", (long)sum);
    }
    CHECK(Slp0FlushOk(&S), "flush after resume");
    Slp0Epoch(&S, 1, 1);
    CHECK(!Slp0FlushOk(&S), "no flush inside epoch");
    Slp0Epoch(&S, 0, 0);                                  /* час назад — не додаємо */
    CHECK(S.EpochAcc == 1000 && Slp0FlushOk(&S), "epoch exit");
    Slp0Sys(&S, 1, 1);
    CHECK(!Slp0FlushOk(&S), "no flush inside system state");
    Slp0Epoch(&S, 0, 50);                                 /* вихід з epoch без входу */
    CHECK(S.EpochAcc == 1000, "epoch exit without enter");

    printf("slp0sim: %d перевірок, %d збоїв\n", gChecks, gFail);
    return gFail != 0;
}
