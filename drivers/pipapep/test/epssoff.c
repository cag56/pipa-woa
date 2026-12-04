// SPDX-License-Identifier: MIT
/*
 * epssoff.c — build WITHOUT -DEPS_WR_ALLOWED (like the driver): EpssMode=2 with the correct EpssKey acts as 1 (log only), no
 * RW-RW mapping, no +0x320 write or Epss_Pend; likewise live 1 -> 2 + key. Stubs are in epssglue.c / tscapglue.c. — epssglue.c / tscapglue.c.
 * Run: epssmut.py. Not part of the driver build..
 */
#define EPSSGLUE_LIB
#include "epssglue.c"

int main(void)
{
    ULONG k, i;

    CHECK(EPS_WR_ALLOWED == 0, "default EPS_WR_ALLOWED must be 0");
    for (k = 0; k < 2; k++) {                        /* 0: mode 2 from boot; 1: boot with 1, then 2 + key live */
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
    printf("epssoff: %d checks, %d failures\n", gChecks, gFail);
    return gFail != 0;
}
