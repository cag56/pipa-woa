// SPDX-License-Identifier: MIT
/*
 * tscapoff.c — збірка БЕЗ -DTSC_CAP_ALLOWED (як драйвер): TsCapMode=2 з правильним TsCapKey діє як 1 (лише лог), стеля завжди
 * PEP_NO_CAP, TsCap_Pend не пишеться. Заглушки — tscapglue.c. Запуск: tscapmut.py. Не входить у збірку драйвера.
 */
#define main tsc_main
#include "tscapglue.c"
#undef main

int main(void)
{
    ULONG d, k, i, two = 2;

    CHECK(TSC_CAP_ALLOWED == 0, "default TSC_CAP_ALLOWED must be 0");
    for (k = 0; k < 2; k++) {                        /* 0: режим 2 з буту; 1: бут з 1, потім 2 + ключ наживо */
        gKvN = 0;
        SetU("TsCapMode", k ? 1 : 2);
        if (!k) SetU("TsCapKey", TSC_KEY);
        Boot(1);
        for (i = 0; i < 600; i++) {
            if (k && i == 20) { Set("TsCapMode", REG_DWORD, &two, 4); SetU("TsCapKey", TSC_KEY); }
            Tick(900, 900, 900);
            for (d = 0; d < 3; d++) if (gTsCapIdx[d] != PEP_NO_CAP) { CHECK(0, "cap published, case %u", (unsigned)k); i = 600; break; }
        }
        CHECK(gTscMode == 1 && gTscWhy == TSC_W_LOG && gTscTickN == 600 * (k + 1), "case %u: mode %u why %u", (unsigned)k, (unsigned)gTscMode, (unsigned)gTscWhy);
        for (d = 0; d < 3; d++) CHECK(gTscCap[d] != PEP_NO_CAP && Hw(d) == gDom[d].MaxIdx, "case %u dom %u: shadow only", (unsigned)k, (unsigned)d);
        TscShutdown();
        CHECK(GetU("TsCap_Pend") == -1 && gPend1N == 0 && gPutN == 0 && gFailSafe == 0, "case %u: no TsCap_Pend write", (unsigned)k);
    }
    printf("%u checks, %d failed\n", (unsigned)gChecks, gFail);
    return gFail != 0;
}
