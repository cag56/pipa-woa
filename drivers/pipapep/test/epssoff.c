// SPDX-License-Identifier: MIT
/*
 * epssoff.c — збірка БЕЗ -DEPS_WR_ALLOWED (як драйвер): EpssMode=2 з правильним EpssKey діє як 1 (лише лог), жодного
 * RW-відображення, запису +0x320 чи Epss_Pend; і наживо 1 -> 2 + ключ теж. Заглушки — epssglue.c / tscapglue.c.
 * Запуск: epssmut.py. Не входить у збірку драйвера.
 */
#define EPSSGLUE_LIB
#include "epssglue.c"

int main(void)
{
    ULONG k, i;

    CHECK(EPS_WR_ALLOWED == 0, "default EPS_WR_ALLOWED must be 0");
    for (k = 0; k < 2; k++) {                        /* 0: режим 2 з буту; 1: бут з 1, потім 2 + ключ наживо */
        Clear();
        SetU("EpssMode", k ? 1 : 2);
        if (!k) SetU("EpssKey", EPS_KEY);
        EBoot(0);
        for (i = 0; i < 600; i++) {
            if (k && i == 20) { SetU("EpssMode", 2); SetU("EpssKey", EPS_KEY); }
            ETick(600, 600, 600);
        }
        CHECK(gEpsMode == 1 && gEpsWhy == EPS_W_LOG && gEpsTickN == 600, "case %u: mode %u why %u", (unsigned)k, (unsigned)gEpsMode, (unsigned)gEpsWhy);
        CHECK(gWrN == 0 && gRwMaps == 0 && gEpsWrN == 0 && Hw(0) == 13 && Hw(1) == 0 && Hw(2) == 0, "case %u: no writes", (unsigned)k);
        CHECK(gEpsTgt[1] == 9 && gEpsWouldS == 600, "case %u: shadow target only", (unsigned)k);
        EpsShutdown();
        CHECK(GetU("Epss_Pend") == -1 && gPutN == 0 && gFailSafe == 0, "case %u: no Epss_Pend write", (unsigned)k);
    }
    printf("epssoff: %d перевірок, %d збоїв\n", gChecks, gFail);
    return gFail != 0;
}
