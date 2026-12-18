// SPDX-License-Identifier: MIT
/*
 * pepthr.h — чиста логіка ступінчастого теплового обмежувача pipapep 3.0.0.18 (NOTES.md §10.18).
 *
 * Без залежностей від ядра і WDK: лише int / unsigned int / unsigned char. Той самий файл включають pipapep.c
 * (драйвер, виклик з PASSIVE-таймера раз на тік) і test/thrsim.c (симуляція на хості, gcc/clang). Жодного стану поза
 * PEPTHR_ST, жодних глобальних змінних.
 *
 * Модель (PepThrMode=1), T — максимум датчиків рішення, °C*10, тік = 1 с:
 *   T > Hard            => стеля 0 усім доменам одразу, Latch=1; вихід з Latch лише при T <= Soft-Hyst => стеля Floor;
 *   High < T <= Hard    => gold/prime -3, silver -1 (за тік);
 *   Mid  < T <= High    => gold/prime -2, silver -1;
 *   Soft < T <= Mid     => gold/prime -1, silver без змін;
 *   Soft-Hyst < T <= Soft => утримання;
 *   T <= Soft-Hyst      => +1 кожні UpS с, але не раніше ніж через HoldS с після останнього тіку з T > Soft (LastDn);
 *                          стеля >= MaxIdx => без стелі (PEPTHR_NOCAP).
 *   М'які кроки не опускають нижче Floor; перший крок з «без стелі» рахується від поточного LastIdx (не від MaxIdx).
 */
#ifndef PEPTHR_H
#define PEPTHR_H

#define PEPTHR_DOMS    3
#define PEPTHR_NOCAP   0xFFu
#define PEPTHR_BANDS   8

/* причини подій (кільце Pep_ThrRing, поле reason) */
#define PEPTHR_R_NONE  0u
#define PEPTHR_R_DN1   1u      /* Soft < T <= Mid */
#define PEPTHR_R_DN2   2u      /* Mid < T <= High */
#define PEPTHR_R_DN3   3u      /* High < T <= Hard */
#define PEPTHR_R_HARD  4u      /* T > Hard: усі стелі 0 */
#define PEPTHR_R_HEXIT 5u      /* вихід з Hard: стеля = Floor */
#define PEPTHR_R_UP    6u      /* +1 */
#define PEPTHR_R_LEG   8u      /* PepThrMode=0: зміна старого стану 0/1/2 (лише драйвер) */

typedef struct _PEPTHR_CFG {
    int           Soft, Mid, High, Hard, Hyst;   /* °C*10; Soft <= Mid <= High <= Hard, Hyst > 0 */
    unsigned int  HoldS, UpS;                    /* с (тіків) */
    unsigned char Floor[PEPTHR_DOMS];            /* уже min(Floor, MaxIdx) */
    unsigned char MaxIdx[PEPTHR_DOMS];           /* стеля PepMaxIdx домену (<= Rows-1) */
} PEPTHR_CFG;

typedef struct _PEPTHR_ST {
    unsigned char Cap[PEPTHR_DOMS];              /* індекс LUT або PEPTHR_NOCAP */
    unsigned char Latch;                         /* 1 — Hard */
    unsigned int  LastDn, LastUp;                /* тік останнього T > Soft (тиск униз) / останнього кроку вгору */
    int           Dir;                           /* напрямок останньої зміни: -1, +1, 0 — не було */
    unsigned int  Rev;                           /* розворотів напрямку */
} PEPTHR_ST;

/* кроки вниз за тік: [смуга 0..2][silver, gold, prime] */
static const unsigned char gPepThrDn[3][PEPTHR_DOMS] = { { 0, 1, 1 }, { 1, 2, 2 }, { 1, 3, 3 } };

static void PepThrInit(PEPTHR_ST *s)
{
    unsigned int d;
    for (d = 0; d < PEPTHR_DOMS; d++) s->Cap[d] = (unsigned char)PEPTHR_NOCAP;
    s->Latch = 0;
    s->LastDn = 0;
    s->LastUp = 0;
    s->Dir = 0;
    s->Rev = 0;
}

/* Смуга температури для Pep_ThrTBand: <60, 60-70, 70-75, 75-80, 80-85, 85-90, 90-95, >=95 °C. */
static unsigned int PepThrBand(int t)
{
    static const int lim[PEPTHR_BANDS - 1] = { 600, 700, 750, 800, 850, 900, 950 };
    unsigned int b = 0;
    while (b < PEPTHR_BANDS - 1 && t >= lim[b]) b++;
    return b;
}

/* Один тік. last[d] — останній записаний індекс домену (-1 — не писали). Повертає причину (PEPTHR_R_*), якщо
 * змінилась хоч одна стеля або Latch, інакше PEPTHR_R_NONE. Tick — монотонний лічильник секунд (переповнення
 * безпечне: лише різниці unsigned). */
static unsigned int PepThrStep(const PEPTHR_CFG *c, PEPTHR_ST *s, int t, unsigned int tick, const int *last)
{
    unsigned char nc[PEPTHR_DOMS];
    unsigned int d, reason = PEPTHR_R_NONE, changed = 0;
    int dir = 0;
    unsigned char latch0 = s->Latch;

    for (d = 0; d < PEPTHR_DOMS; d++) nc[d] = s->Cap[d];

    if (t > c->Hard) {
        for (d = 0; d < PEPTHR_DOMS; d++) nc[d] = 0;
        s->Latch = 1;
        s->LastDn = tick;
        reason = PEPTHR_R_HARD;
        dir = -1;
    } else if (s->Latch != 0) {
        if (t <= c->Soft - c->Hyst) {
            s->Latch = 0;
            for (d = 0; d < PEPTHR_DOMS; d++) {
                nc[d] = (unsigned char)((c->Floor[d] >= c->MaxIdx[d]) ? PEPTHR_NOCAP : c->Floor[d]);
            }
            s->LastUp = tick;
            reason = PEPTHR_R_HEXIT;
            dir = 1;
        }
        /* інакше: тримаємо 0 до T <= Soft-Hyst */
    } else if (t > c->Soft) {
        unsigned int band = (t > c->High) ? 2u : (t > c->Mid) ? 1u : 0u;
        for (d = 0; d < PEPTHR_DOMS; d++) {
            unsigned int step = gPepThrDn[band][d];
            unsigned int mx = c->MaxIdx[d], fl = c->Floor[d], base, v;
            if (step == 0) continue;
            if (fl > mx) fl = mx;
            if (s->Cap[d] == PEPTHR_NOCAP) {
                base = (last[d] < 0 || (unsigned int)last[d] > mx) ? mx : (unsigned int)last[d];
            } else {
                base = s->Cap[d];
                if (base > mx) base = mx;
            }
            v = (base >= fl + step) ? base - step : fl;
            /* існуючу стелю тут лише опускаємо; з «без стелі» ставимо max(LastIdx-step, Floor) */
            if (s->Cap[d] == PEPTHR_NOCAP || v < s->Cap[d]) nc[d] = (unsigned char)v;
        }
        s->LastDn = tick;                        /* «тиск униз»: HoldS рахується від останнього тіку з T > Soft */
        reason = PEPTHR_R_DN1 + band;
        dir = -1;
    } else if (t > c->Soft - c->Hyst) {
        /* утримання */
    } else {
        unsigned int any = 0;
        for (d = 0; d < PEPTHR_DOMS; d++) any |= (s->Cap[d] != PEPTHR_NOCAP) ? 1u : 0u;
        if (any != 0 && tick - s->LastDn >= c->HoldS && tick - s->LastUp >= c->UpS) {
            for (d = 0; d < PEPTHR_DOMS; d++) {
                unsigned int v;
                if (s->Cap[d] == PEPTHR_NOCAP) continue;
                v = (unsigned int)s->Cap[d] + 1u;
                nc[d] = (unsigned char)((v >= c->MaxIdx[d]) ? PEPTHR_NOCAP : v);
            }
            s->LastUp = tick;
            reason = PEPTHR_R_UP;
            dir = 1;
        }
    }

    for (d = 0; d < PEPTHR_DOMS; d++) {
        if (nc[d] != s->Cap[d]) changed = 1;
        s->Cap[d] = nc[d];
    }
    if (changed == 0 && s->Latch == latch0) return PEPTHR_R_NONE;
    if (changed != 0) {
        if (s->Dir != 0 && s->Dir != dir) s->Rev++;
        s->Dir = dir;
    }
    return reason;
}

#endif /* PEPTHR_H */
