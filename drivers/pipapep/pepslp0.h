// SPDX-License-Identifier: MIT
/*
 * pepslp0.h — чиста логіка модуля сну M0 «SlpHist» pipapep 3.0.0.32 (NOTES.md §10.32; plans/sleep-drips-20261215.md §4).
 *
 * ЛИШЕ ЧИТАННЯ/ЛІЧИЛЬНИКИ. Жодного MMIO, RPMh, TCS, PMIC, SPMI, реєстру чи алокацій: кожна функція змінює лише поля
 * структури SLP0, яку їй передали. Нічого не повертає в ядро (статуси/відповіді PEP формує pipapep.c як у 3.0.0.31).
 *
 * Вимикач: Services\pipapep\Parameters\SleepM0 (REG_DWORD). Лише значення 1 вмикає; відсутній / 0 / інше / не DWORD =>
 *   S->On = 0 => жоден виклик нижче нічого не робить (у pipapep.c кожен виклик ще й під «if (gSlp0.On)»). INF його не ставить.
 *
 * Без залежностей від ядра і WDK (як pepthr.h / pepepss.h). Включають pipapep.c (атомарні операції Interlocked*) і
 * test/slp0sim.c (хост, звичайні операції). Перед включенням можна задати SLP0_INC/SLP0_XCHG/SLP0_XCHG64/SLP0_ADD64.
 *
 * Що збирає (дамп у Device Parameters PIPA0002 як Pep_Slp_* — лише поза low-power epoch і поза системним станом, тобто
 * після resume, див. Slp0FlushOk):
 *   Reg   — кожен PEP_DPM_REGISTER_DEVICE (до SLP0_MAX_REG): код причини, ID, кількість компонентів, F-станів компонента 0, слот;
 *   Lpi   — 0x25 PRE_EXECUTE / 0x26 COMPLETE: гістограма за індексом координованого стану (_LPI SYSM), час між ними;
 *           Veto = скільки разів pipapep повернув у 0x25 статус != SUCCESS (у M0 завжди 0: вето не ставимо);
 *   Epoch — 0x18 LOW_POWER_EPOCH (вхід/вихід, сумарний час у 100 нс);
 *   Sys   — 0x27 ENTER_SYSTEM_STATE / 0x28 RESUME (кількість, сумарний час);
 *   Dev   — для прийнятих пристроїв (слот gDev): переходи F0 / F>0, останній F-стан, останній D-стан.
 */
#ifndef PEPSLP0_H
#define PEPSLP0_H

#define SLP0_MAX_REG   40               /* у p30: N03_Register = 0x21 = 33 */
#define SLP0_ID_CCH    60               /* = PEP_ID_CCH */
#define SLP0_LPI_N     16               /* індекси координованих станів 0..15 */
#define SLP0_DEV_N     16               /* = PEP_MAX_DEV */
#define SLP0_NO_SLOT   0xFFFFu

/* код причини в Reg (у реєстрі — перший символ рядка) */
#define SLP0_R_ACC     0u               /* 'A' прийнято */
#define SLP0_R_LIST    1u               /* не в білому списку (не UCP0, не CPU, не UAR7) */
#define SLP0_R_CPU     2u               /* CPU, але PepMode без E1 (PepCpuWanted = FALSE) */
#define SLP0_R_SLOT    3u               /* немає вільного слоту gDev */
#define SLP0_R_UART    4u               /* \_SB.UAR7, Se6Enable=0 / Prepare не прийнято */

typedef long          slp_l;            /* у драйвері = LONG */
typedef long long     slp_q;            /* у драйвері = LONG64 */
typedef unsigned long slp_u;            /* у драйвері = ULONG */
typedef unsigned short slp_wc;          /* WCHAR (UTF-16) */

#ifndef SLP0_INC
#define SLP0_INC(p)        (++(*(p)))           /* як InterlockedIncrement: НОВЕ значення */
#define SLP0_XCHG(p, v)    ((*(p)) = (v))
#define SLP0_XCHG64(p, v)  ((*(p)) = (v))
#define SLP0_ADD64(p, v)   ((*(p)) += (v))
#endif

typedef struct _SLP0_REG {
    volatile slp_l Ready;               /* 1 — запис завершено (Flush читає лише Ready) */
    slp_u          Why;
    slp_u          Comp;                /* ComponentCount (0 — Register == NULL) */
    slp_u          FStates0;            /* Components[0]->IdleStateCount (0 — немає) */
    slp_u          Slot;                /* індекс gDev або SLP0_NO_SLOT */
    slp_wc         Id[SLP0_ID_CCH + 1];
} SLP0_REG;

typedef struct _SLP0 {
    slp_u          On;                  /* лише DriverEntry (Slp0Init); далі не змінюється */
    slp_u          Raw;                 /* SleepM0 як прочитано (0xFFFFFFFF — немає / не DWORD) */
    volatile slp_l Dirty;
    volatile slp_l RegN;                /* усі виклики REGISTER (може бути > SLP0_MAX_REG) */
    SLP0_REG       Reg[SLP0_MAX_REG];
    volatile slp_l LpiPre[SLP0_LPI_N], LpiCpl[SLP0_LPI_N];
    volatile slp_q LpiT0[SLP0_LPI_N], LpiAcc[SLP0_LPI_N];
    volatile slp_l LpiPreN0, LpiCplN0;  /* виклики з CoordinatedStateCount == 0 */
    volatile slp_l LpiBad;              /* індекс >= SLP0_LPI_N або NULL-масив при Count > 0 */
    volatile slp_l LpiCntLast;          /* останній CoordinatedStateCount у 0x25 */
    volatile slp_l Veto;                /* 0x25: наш Status != SUCCESS */
    volatile slp_l EpochOn, EpochOff, EpochIn, EpochRaw;
    volatile slp_q EpochT0, EpochAcc;
    volatile slp_l SysEnter, SysResume, SysIn;
    volatile slp_q SysT0, SysAcc;
    volatile slp_l DevF0[SLP0_DEV_N], DevFx[SLP0_DEV_N], DevFLast[SLP0_DEV_N], DevD[SLP0_DEV_N];
} SLP0;

/* DriverEntry: Raw — значення SleepM0 (0xFFFFFFFF — немає). Лише 1 вмикає. */
static void Slp0Init(SLP0 *S, slp_u Raw)
{
    S->Raw = Raw;
    S->On = (Raw == 1u) ? 1u : 0u;
}

/* REGISTER_DEVICE. Id/IdLen — UTF-16 без 0 (IdLen у символах; NULL => порожньо). */
static void Slp0Reg(SLP0 *S, slp_u Why, const slp_wc *Id, slp_u IdLen, slp_u Comp, slp_u FStates0, slp_u Slot)
{
    slp_l n;
    slp_u i;
    SLP0_REG *e;

    if (!S->On) return;
    n = SLP0_INC(&S->RegN) - 1;                  /* драйвер: InterlockedIncrement => власний слот без замка */
    SLP0_XCHG(&S->Dirty, 1);
    if (n < 0 || n >= SLP0_MAX_REG) return;
    e = &S->Reg[n];
    e->Why = Why;
    e->Comp = Comp;
    e->FStates0 = FStates0;
    e->Slot = Slot;
    if (Id == 0) IdLen = 0;
    if (IdLen > SLP0_ID_CCH) IdLen = SLP0_ID_CCH;
    for (i = 0; i < IdLen; i++) e->Id[i] = Id[i];
    e->Id[IdLen] = 0;
    SLP0_XCHG(&e->Ready, 1);                     /* Interlocked = повний бар'єр після полів */
}

/* 0x25 PRE_EXECUTE (може бути HIGH_LEVEL: лише Interlocked). States може бути NULL лише при Count == 0. */
static void Slp0LpiPre(SLP0 *S, slp_u Count, const slp_u *States, slp_q Now, slp_l OurStatus)
{
    slp_u i, k;

    if (!S->On) return;
    if (OurStatus != 0) SLP0_INC(&S->Veto);
    SLP0_XCHG(&S->LpiCntLast, (slp_l)Count);
    if (Count == 0) { SLP0_INC(&S->LpiPreN0); return; }
    if (States == 0) { SLP0_INC(&S->LpiBad); return; }
    if (Count > SLP0_LPI_N) Count = SLP0_LPI_N;
    for (i = 0; i < Count; i++) {
        k = States[i];
        if (k >= SLP0_LPI_N) { SLP0_INC(&S->LpiBad); continue; }
        SLP0_INC(&S->LpiPre[k]);
        SLP0_XCHG64(&S->LpiT0[k], Now);
    }
}

/* 0x26 COMPLETE: час від останнього PRE цього індексу. */
static void Slp0LpiCpl(SLP0 *S, slp_u Count, const slp_u *States, slp_q Now)
{
    slp_u i, k;
    slp_q t0;

    if (!S->On) return;
    if (Count == 0) { SLP0_INC(&S->LpiCplN0); return; }
    if (States == 0) { SLP0_INC(&S->LpiBad); return; }
    if (Count > SLP0_LPI_N) Count = SLP0_LPI_N;
    for (i = 0; i < Count; i++) {
        k = States[i];
        if (k >= SLP0_LPI_N) { SLP0_INC(&S->LpiBad); continue; }
        SLP0_INC(&S->LpiCpl[k]);
        t0 = S->LpiT0[k];                        /* вирівняне 64-біт читання (ARM64 — атомарне) */
        if (t0 != 0 && Now > t0) SLP0_ADD64(&S->LpiAcc[k], Now - t0);
    }
}

/* 0x18 LOW_POWER_EPOCH: Raw — перший байт Data (BOOLEAN LowPowerEpoch). */
static void Slp0Epoch(SLP0 *S, slp_u Raw, slp_q Now)
{
    slp_q t0;

    if (!S->On) return;
    SLP0_XCHG(&S->EpochRaw, (slp_l)Raw);
    SLP0_XCHG(&S->Dirty, 1);
    if (Raw != 0) {
        SLP0_INC(&S->EpochOn);
        SLP0_XCHG64(&S->EpochT0, Now);
        SLP0_XCHG(&S->EpochIn, 1);
    } else {
        SLP0_INC(&S->EpochOff);
        t0 = S->EpochT0;
        if (S->EpochIn && t0 != 0 && Now > t0) SLP0_ADD64(&S->EpochAcc, Now - t0);
        SLP0_XCHG(&S->EpochIn, 0);
    }
}

/* 0x27 (Enter != 0) / 0x28 (Enter == 0). */
static void Slp0Sys(SLP0 *S, slp_u Enter, slp_q Now)
{
    slp_q t0;

    if (!S->On) return;
    SLP0_XCHG(&S->Dirty, 1);
    if (Enter) {
        SLP0_INC(&S->SysEnter);
        SLP0_XCHG64(&S->SysT0, Now);
        SLP0_XCHG(&S->SysIn, 1);
    } else {
        SLP0_INC(&S->SysResume);
        t0 = S->SysT0;
        if (S->SysIn && t0 != 0 && Now > t0) SLP0_ADD64(&S->SysAcc, Now - t0);
        SLP0_XCHG(&S->SysIn, 0);
    }
}

/* NOTIFY_COMPONENT_IDLE_STATE прийнятого пристрою (слот gDev). */
static void Slp0DevIdle(SLP0 *S, slp_u Slot, slp_u FState)
{
    if (!S->On || Slot >= SLP0_DEV_N) return;
    if (FState == 0) SLP0_INC(&S->DevF0[Slot]); else SLP0_INC(&S->DevFx[Slot]);
    SLP0_XCHG(&S->DevFLast[Slot], (slp_l)FState);
}

/* DEVICE_POWER_STATE прийнятого пристрою. */
static void Slp0DevD(SLP0 *S, slp_u Slot, slp_u DState)
{
    if (!S->On || Slot >= SLP0_DEV_N) return;
    SLP0_XCHG(&S->DevD[Slot], (slp_l)DState);
}

/* Дамп у реєстр дозволено: модуль увімкнено і ми НЕ в low-power epoch / системному стані (тобто після resume). */
static int Slp0FlushOk(const SLP0 *S)
{
    return S->On && S->EpochIn == 0 && S->SysIn == 0;
}

/* Символ коду причини для REG_SZ: 'A', '1'..'4', '?' */
static slp_wc Slp0WhyChar(slp_u Why)
{
    return (Why == SLP0_R_ACC) ? (slp_wc)'A' : (Why <= SLP0_R_UART) ? (slp_wc)('0' + Why) : (slp_wc)'?';
}

#endif /* PEPSLP0_H */
