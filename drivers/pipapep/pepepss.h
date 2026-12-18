// SPDX-License-Identifier: MIT
/*
 * pepepss.h — чиста логіка модуля 3 «EPSS напряму» pipapep 3.0.0.27 (NOTES.md §10.27).
 *
 * Без залежностей від ядра і WDK, як peptscap.h (його й використовує: датчики, рівні 75/80 °C, readback). Включають
 * pipapep_epss.h (драйвер, PASSIVE-таймер 1 с) і test/epsssim.c, test/epssglue.c (хост).
 *
 * Навіщо: без E2 (PPM-перф вимкнено бітом PepMode або ядро його не дало) UEFI лишає домени на рядках 13/0/0 =
 * 1516,8 / 710,4 / 844,8 МГц — та сама біда, що в nabu (CPU7 на 825 МГц, NabuPrimeCore) і alioth (aliothcpufreq).
 * Режим 2 у такому буті ставить ФІКСОВАНИЙ рядок LUT на домен (EpssIdx) з тими самими стелями 75/80 °C, що й TSENS-кап.
 * З E2 модуль не пише НІКОЛИ (два власники +0x320 — заборонено): лише режим 1 (лог).
 *
 * Режим 1 (лише лог, без нового MMIO): секунди за смугами температури домену і з них — секунди, коли LMh тримав L нижче
 * запитаного (поріг LMh на pipa невідомий), сторонні зміни +0x320 без нашого запису, «тіньова» ціль режиму 2.
 */
#ifndef PEPEPSS_H
#define PEPEPSS_H

#include "peptscap.h"

#define EPS_DOMS      3
#define EPS_NONE      0xFFu              /* «немає» (індекс / стеля) */
#define EPS_BANDS     8                  /* <60, 60-69, 70-74, 75-79, 80-84, 85-89, >=90 °C, немає */
#define EPS_KEY       0x32535045u        /* EpssKey: «EPS2» little-endian, подвійний ключ режиму 2 */
#ifndef EPS_WR_ALLOWED
#define EPS_WR_ALLOWED 0                 /* 0: режиму 2 у збірці немає, EpssMode=2 діє як 1 (лише лог); 1 — хост-тести або
                                          * окрема збірка після дизайн-рецензії і «так» власника */
#endif

/* Стелі EpssIdx: = gMaxIdxDef (перший бут E2): 1804,8 / 1862,4 / 1977,6 МГц. Вище — лише окрема збірка. */
static const unsigned char gEpsHardMax[EPS_DOMS] = { 16, 11, 10 };
/* Типова ціль режиму 2 = TsCapIdx1: 1516,8 / 1670,4 / 1747,2 МГц (silver = рядок UEFI). */
static const unsigned char gEpsIdxDef[EPS_DOMS] = { 13, 9, 8 };

/* біти EPS_RAW.Have і EPS_CFG.Rej */
#define EPS_P_MODE    0x01u
#define EPS_P_KEY     0x02u
#define EPS_P_IDX     0x04u

typedef struct _EPS_RAW {
    unsigned int  Have;
    unsigned int  Mode, Key;
    unsigned char Idx[EPS_DOMS];
} EPS_RAW;

typedef struct _EPS_CFG {
    unsigned int  Mode;                  /* 0 вимкнено, 1 лог, 2 запис (лише з EPS_WR_ALLOWED 1 і ключем) */
    unsigned char Idx[EPS_DOMS];         /* ціль режиму 2 */
    unsigned int  Rej;
} EPS_CFG;

/* 1 => 1; 2 => 2 лише з EPS_WR_ALLOWED і EpssKey == EPS_KEY, інакше 1; решта (і немає) => 0. */
static unsigned int EpsMode(const EPS_RAW *r)
{
    if ((r->Have & EPS_P_MODE) == 0) return 0;
    if (r->Mode == 1) return 1;
#if EPS_WR_ALLOWED
    if (r->Mode == 2) return ((r->Have & EPS_P_KEY) != 0 && r->Key == EPS_KEY) ? 2u : 1u;
#else
    if (r->Mode == 2) return 1;
#endif
    return 0;
}

/* rows[d] — рядків очікуваної LUT (17/18/21). Будь-який байт EpssIdx поза межами => усі три типові. */
static void EpsParse(const EPS_RAW *r, const unsigned int *rows, EPS_CFG *c)
{
    unsigned int d, ok = ((r->Have & EPS_P_IDX) != 0) ? 1u : 0u;

    c->Rej = 0;
    c->Mode = EpsMode(r);
    if ((r->Have & EPS_P_MODE) != 0 && r->Mode > 2) c->Rej |= EPS_P_MODE;
    if ((r->Have & EPS_P_MODE) != 0 && r->Mode == 2 && c->Mode != 2) c->Rej |= EPS_P_KEY;
    for (d = 0; d < EPS_DOMS && ok != 0; d++) {
        if (r->Idx[d] >= rows[d] || r->Idx[d] > gEpsHardMax[d]) {
            ok = 0;
            c->Rej |= EPS_P_IDX;
        }
    }
    for (d = 0; d < EPS_DOMS; d++) {
        c->Idx[d] = (ok != 0) ? r->Idx[d] : gEpsIdxDef[d];
        if (c->Idx[d] >= rows[d]) c->Idx[d] = (unsigned char)(rows[d] - 1);   /* rows із таблиці, не 0 */
    }
}

/* ---------------- ворота ---------------- */

#define EPS_W_ON      0u                 /* запис дозволено */
#define EPS_W_OFF     1u                 /* EpssMode 0 */
#define EPS_W_LOG     2u                 /* режим 1 (або 2 без ключа / у збірці без EPS_WR_ALLOWED) */
#define EPS_W_KILL    3u                 /* Epss_AutoKill != 0 */
#define EPS_W_E2      4u                 /* E2 запитано в цьому буті або діє: власник +0x320 — E2 */
#define EPS_W_FS      5u                 /* PepFailSafe уже спрацював */
#define EPS_W_HW      6u                 /* немає R1+R2, LUT не збіглася, домен вимкнено або немає відображення */
#define EPS_W_TS      7u                 /* температур цього тіку немає (PepTsSample не вдався) */
#define EPS_W_PEND    8u                 /* Epss_Pend ще не на диску (або спроби вичерпано) */
#define EPS_W_SHUT    9u                 /* вимкнення почалось */
#define EPS_W_HOT     10u                /* засувка: T >= PepTempSoft */
#define EPS_W_MAP     11u                /* засувка: RW-відображення не вдалося */
#define EPS_W_WAIT    12u                /* раніше EPS_WAIT_MS від DriverEntry */
#define EPS_W_RB      13u                /* засувка: readback +0x320 не збігся EPS_RB_RUN разів поспіль */
#define EPS_W_TSBAD   14u                /* засувка: TSENS не читається TSENS_BAD_RUN тіків поспіль після запису */
#define EPS_W_ONE     15u                /* інший модуль цього буту активний (RpmhMode != 0): один ризиковий модуль на бут */

/* latch — причина засувки (HOT/MAP/RB/TSBAD) або 0. Порядок: вимкнено, kill, лише лог, засувка, FS, E2, залізо, час, TSENS. */
static unsigned int EpsGate(unsigned int mode, unsigned int kill, unsigned int latch, unsigned int fs, unsigned int e2,
                            unsigned int hwOk, unsigned int early, unsigned int tsOk)
{
    if (mode == 0) return EPS_W_OFF;
    if (kill != 0) return EPS_W_KILL;
    if (mode != 2) return EPS_W_LOG;
    if (latch != 0) return latch;
    if (fs != 0) return EPS_W_FS;
    if (e2 != 0) return EPS_W_E2;
    if (hwOk == 0) return EPS_W_HW;
    if (early != 0) return EPS_W_WAIT;
    if (tsOk == 0) return EPS_W_TS;
    return EPS_W_ON;
}

/* Режим на льоту — лише вниз до ребуту. */
static unsigned int EpsModeDown(unsigned int cur, unsigned int live)
{
    return (live < cur) ? live : cur;
}

/* ---------------- ціль і стелі ---------------- */

/* Ціль домену: min(EpssIdx, PepMaxIdx, жорстка стеля, рядків-1, стеля TSENS (рівень/Fault, TscDomCap)). */
static unsigned int EpsTarget(const EPS_CFG *c, unsigned int d, unsigned int maxIdx, unsigned int rows, unsigned int tscCap)
{
    unsigned int t = c->Idx[d];

    if (rows == 0) return EPS_NONE;
    if (maxIdx < t) t = maxIdx;
    if (gEpsHardMax[d] < t) t = gEpsHardMax[d];
    if (rows - 1 < t) t = rows - 1;
    if (tscCap < t) t = tscCap;
    return t;
}

/* Гаряче: будь-який домен або загальна T (з GPU) >= hot. TSC_NONE не рахується. */
static unsigned int EpsHot(const int *t, int tAll, int hot)
{
    unsigned int d;

    if (tAll != TSC_NONE && tAll >= hot) return 1;
    for (d = 0; d < EPS_DOMS; d++) {
        if (t[d] != TSC_NONE && t[d] >= hot) return 1;
    }
    return 0;
}

/* ---------------- спостереження (режим 1) ---------------- */

static unsigned int EpsBand(int t)
{
    if (t == TSC_NONE) return EPS_BANDS - 1;
    if (t < 600) return 0;
    if (t < 700) return 1;
    if (t < 750) return 2;
    if (t < 800) return 3;
    if (t < 850) return 4;
    if (t < 900) return 5;
    return 6;
}

/* LMh тримає домен нижче запитаного: запит — дійсний рядок із src != 0, L після LMh (+0x20) менше за L рядка. */
static unsigned int EpsLmh(unsigned int req, unsigned int rows, unsigned int srcReq, unsigned int lReq, unsigned int l)
{
    return (req < rows && srcReq != 0 && l < lReq) ? 1u : 0u;
}

/* Сторонній запис: ми не писали і E2 не діє, а +0x320 не дорівнює рядку UEFI. */
static unsigned int EpsForeign(unsigned int ours, unsigned int e2on, unsigned int perf, unsigned int safe)
{
    return (ours == 0 && e2on == 0 && perf != safe) ? 1u : 0u;
}

#endif /* PEPEPSS_H */
