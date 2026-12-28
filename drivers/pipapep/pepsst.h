// SPDX-License-Identifier: MIT
/*
 * pepsst.h -- чиста логіка модулів сну M1 «SlpStats» і M2 «SlpQuiet» pipapep 3.0.0.34 (NOTES.md §10.34;
 * plans/sleep-m1-20261217.md; plans/sleep-drips-20261215.md §4).
 *
 * Без залежностей від ядра і WDK (як pepslp0.h): лише поля структур, які передали. Звернення до заліза -- ЛИШЕ через
 * колбек читання SST_RD, і лише за зміщеннями з білого списку SstWlOk (перевіряється тут, до колбека). Запису немає взагалі:
 * у цьому файлі немає типу/колбека запису.
 *
 * M1 SlpStats (Parameters\SlpStats = 1): rpmh sleep stats AOP (лише читання):
 *   база     0x0C3F0000, розмір 0x400   -- Linux sm8250.dtsi:5081-5083  sram@c3f0000 { compatible = "qcom,rpmh-stats";
 *                                          reg = <0 0x0c3f0000 0 0x400>; }
 *   записи   +0x48, 3 шт. по 0x20       -- Linux drivers/soc/qcom/qcom_stats.c:255-261 (rpmh_data: stats_offset 0x48,
 *                                          num_records 3, appended_stats_avail false) і :62-68 (struct sleep_stats:
 *                                          u32 stat_type, u32 count, u64 last_entered_at, u64 last_exited_at, u64 accumulated)
 *   імена    "aosd", "cxsd", "ddr"      -- qcom_stats.c:155-158 (тип = 4 ASCII-байти, little-endian)
 *   +0x04    offset_addr rpm-stats      -- Android pipa DT (Mu-Silicium pipa.dts:31618-31622): qcom,rpm-stats
 *                                          reg = <0xc300000 0x1000 0xc3f0004 0x04>, num-records 3
 *   +0x1C    offset_addr ddr-stats      -- pipa.dts:31625-31628: qcom,ddr-stats reg = <0xc300000 0x1000 0xc3f001c 0x04>
 *   Узгодженість двох джерел: 0x0C300000 + [+0x04] має = 0x0C3F0048, тобто [+0x04] == 0x000F0048 (Sst_Agree = 1).
 *   За зміщеннями +0x04/+0x1C НЕ ходимо (msgram 0x0C300000 не відображаємо) -- лише журнал.
 *   Час у записах -- тіки arch timer 19,2 МГц (qcom_stats.c:83 arch_timer_read_counter).
 *
 * M2 SlpQuiet (Parameters\SlpQuiet = 1): у low-power epoch (0x18 TRUE) і лише коли жоден модуль керування не активний
 *   (SlqBusy == 0) -- тік pipapep 30 с замість 1 с і без PepFlush (жодного періодичного запису в реєстр).
 *
 * Обидва вимикачі: лише значення 1 вмикає; відсутній / 0 / інше => модуль вимкнено, і в pipapep.c жоден новий рядок, крім
 * читання двох значень у PepReadParameters, не виконується (кожен виклик під «if (gSlg.On»). INF їх не ставить.
 */
#ifndef PEPSST_H
#define PEPSST_H

#define SST_PHYS        0x0C3F0000u      /* sm8250.dtsi:5083 */
#define SST_MAP_BYTES   0x400u           /* sm8250.dtsi:5083 (розмір reg) */
#define SST_REC_OFF     0x48u            /* qcom_stats.c:256 */
#define SST_REC_N       3u               /* qcom_stats.c:257 */
#define SST_REC_BYTES   0x20u            /* sizeof(struct sleep_stats), qcom_stats.c:62-68 */
#define SST_REC_END     (SST_REC_OFF + SST_REC_N * SST_REC_BYTES)   /* 0xA8 */
#define SST_OFF_RPM     0x04u            /* pipa.dts:31620 */
#define SST_OFF_DDR     0x1Cu            /* pipa.dts:31627 */
#define SST_MSGRAM      0x0C300000u      /* pipa.dts:31620 phys_addr_base (НЕ відображається) */
#define SST_AGREE_VAL   (SST_PHYS + SST_REC_OFF - SST_MSGRAM)       /* 0x000F0048 */
#define SST_HZ          19200000u        /* arch timer SM8250 */

#define SLQ_TICK_MS     30000u           /* M2: тік у стандбаї */

/* SstWhat: що читати на цьому тіку */
#define SST_A_NONE      0u
#define SST_A_BASE      1u               /* перший знімок буту (після затримки) */
#define SST_A_IN        2u               /* перший тік після 0x18 TRUE */
#define SST_A_OUT       3u               /* перший тік після 0x18 FALSE */
#define SST_A_LAST      4u               /* періодично поза epoch */

/* біти SlqBusy (M2: будь-який => звичайний тік 1 с і флаш) */
#define SLQ_B_E2        0x0001u
#define SLQ_B_FAILSAFE  0x0002u          /* fail-safe ще переписує безпечні індекси (gRestoreRetry) */
#define SLQ_B_EPSS      0x0004u
#define SLQ_B_TSCAP     0x0008u
#define SLQ_B_RPMH      0x0010u
#define SLQ_B_ADSP      0x0020u
#define SLQ_B_BCMWR     0x0040u
#define SLQ_B_SE6KEEP   0x0080u
#define SLQ_B_HWWAIT    0x0100u
#define SLQ_B_EARLYFL   0x0200u
#define SLQ_B_SE6DUR    0x0400u
#define SLQ_B_SYS       0x1000u
#define SLQ_B_CLEAN     0x2000u
#define SLQ_B_NOEPOCH   0x4000u
#define SLQ_B_FLUSHNOW  0x8000u          /* подія чекає флашу (gFlushNow) */

typedef unsigned int       sst_u;
typedef unsigned long long sst_q;
typedef long               sst_l;        /* у драйвері = LONG (Interlocked) */

#ifndef SST_XCHG
#define SST_XCHG(p, v)     ((*(p)) = (v))
#define SST_INC(p)         (++(*(p)))
#endif

typedef int (*SST_RD)(void *Ctx, sst_u Off, sst_u *Val);

typedef struct _SST_REC {                /* = struct sleep_stats (qcom_stats.c:62-68) */
    sst_u Type;
    sst_u Count;
    sst_q LastEn;
    sst_q LastEx;
    sst_q Acc;
} SST_REC;

typedef struct _SST_SNAP {               /* REG_BINARY Sst_Base/Sst_In/Sst_Out/Sst_Last: 128 байт */
    sst_u   Ok;                          /* 1 -- усі читання вдалися */
    sst_u   Valid;                       /* 1 -- три типи друковані ASCII (aosd/cxsd/ddr) */
    sst_u   Off04;                       /* [+0x04] */
    sst_u   Off1C;                       /* [+0x1C] */
    sst_q   Qpc;                         /* KeQueryPerformanceCounter у мить знімка */
    sst_q   QpcHz;
    SST_REC Rec[SST_REC_N];
} SST_SNAP;

typedef struct _SST_DELTA {              /* REG_BINARY Sst_D (останній epoch) і Sst_Sum (сума за всі epoch) */
    sst_u Count[SST_REC_N];
    sst_u Bad;                           /* кількість записів, де лічильник/час пішов назад */
    sst_q Acc[SST_REC_N];                /* тіки 19,2 МГц */
} SST_DELTA;

/* Спільний стан для сповіщень ядра (0x18, 0x27, 0x28): лише Interlocked, без MMIO і реєстру. */
typedef struct _SLG {
    sst_u          On;                   /* SstOn || SlqOn; лише PepReadParameters */
    sst_u          SstOn, SlqOn;
    sst_u          SstRaw, SlqRaw;       /* як прочитано (0xFFFFFFFF -- немає) */
    volatile sst_l Epoch, EpochN, Sys, SysN;
    volatile sst_l WantIn, WantOut;
} SLG;

static void SlgInit(SLG *G, sst_u SstRaw, sst_u SlqRaw)
{
    G->SstRaw = SstRaw;
    G->SlqRaw = SlqRaw;
    G->SstOn = (SstRaw == 1u) ? 1u : 0u;
    G->SlqOn = (SlqRaw == 1u) ? 1u : 0u;
    G->On = (G->SstOn || G->SlqOn) ? 1u : 0u;
}

/* 0x18 LOW_POWER_EPOCH: Raw -- перший байт Data. */
static void SlgEpoch(SLG *G, sst_u Raw)
{
    if (!G->On) return;
    SST_INC(&G->EpochN);
    if (Raw != 0) {
        SST_XCHG(&G->Epoch, 1);
        SST_XCHG(&G->WantIn, 1);
    } else {
        SST_XCHG(&G->Epoch, 0);
        SST_XCHG(&G->WantOut, 1);
    }
}

/* 0x27 (Enter != 0) / 0x28 (Enter == 0) */
static void SlgSys(SLG *G, sst_u Enter)
{
    if (!G->On) return;
    SST_INC(&G->SysN);
    SST_XCHG(&G->Sys, Enter ? 1 : 0);
}

/* Білий список зміщень (від SST_PHYS): +0x04, +0x1C і [+0x48, +0xA8), вирівняні на 4. Усе інше -- ні. */
static int SstWlOk(sst_u Off)
{
    if ((Off & 3u) != 0) return 0;
    if (Off == SST_OFF_RPM || Off == SST_OFF_DDR) return 1;
    return (Off >= SST_REC_OFF && Off < SST_REC_END) ? 1 : 0;
}

static int SstRd32(SST_RD Rd, void *Ctx, sst_u Off, sst_u *Val)
{
    *Val = 0;
    if (Rd == 0 || !SstWlOk(Off) || Off >= SST_MAP_BYTES) return 0;
    return Rd(Ctx, Off, Val);
}

static int SstPrint(sst_u T)
{
    sst_u i, c, z = 0;
    for (i = 0; i < 4; i++) {
        c = (T >> (8 * i)) & 0xFFu;
        if (c == 0 || c == ' ') { z = 1; continue; }        /* хвіст "ddr\0" / "ddr " */
        if (z || c < 0x21 || c > 0x7E) return 0;            /* символ після нуля / недрукований */
    }
    return (T & 0xFFu) != 0;
}

/* Знімок: 2 + 24 читання по 32 біти, лише через SstRd32 (білий список). Повертає S->Ok. */
static sst_u SstRead(SST_SNAP *S, SST_RD Rd, void *Ctx, sst_q Qpc, sst_q QpcHz)
{
    sst_u i, k, w[SST_REC_BYTES / 4], ok = 1, valid = 1;

    S->Qpc = Qpc;
    S->QpcHz = QpcHz;
    if (!SstRd32(Rd, Ctx, SST_OFF_RPM, &S->Off04)) ok = 0;
    if (!SstRd32(Rd, Ctx, SST_OFF_DDR, &S->Off1C)) ok = 0;
    for (i = 0; i < SST_REC_N; i++) {
        for (k = 0; k < SST_REC_BYTES / 4; k++) {
            if (!SstRd32(Rd, Ctx, SST_REC_OFF + i * SST_REC_BYTES + 4u * k, &w[k])) ok = 0;
        }
        S->Rec[i].Type = w[0];
        S->Rec[i].Count = w[1];
        S->Rec[i].LastEn = ((sst_q)w[3] << 32) | w[2];
        S->Rec[i].LastEx = ((sst_q)w[5] << 32) | w[4];
        S->Rec[i].Acc = ((sst_q)w[7] << 32) | w[6];
        if (!SstPrint(w[0])) valid = 0;
    }
    S->Ok = ok;
    S->Valid = ok ? valid : 0;
    return ok;
}

/* Out - In по кожному запису; результат додається в Sum (якщо Sum != 0). */
static void SstDelta(const SST_SNAP *In, const SST_SNAP *Out, SST_DELTA *D, SST_DELTA *Sum)
{
    sst_u i;

    D->Bad = 0;
    for (i = 0; i < SST_REC_N; i++) {
        D->Count[i] = Out->Rec[i].Count - In->Rec[i].Count;          /* u32 з переповненням */
        if (Out->Rec[i].Acc >= In->Rec[i].Acc && Out->Rec[i].Type == In->Rec[i].Type) {
            D->Acc[i] = Out->Rec[i].Acc - In->Rec[i].Acc;
        } else {
            D->Acc[i] = 0;
            D->Bad++;
        }
        if (Sum != 0) {
            Sum->Count[i] += D->Count[i];
            Sum->Acc[i] += D->Acc[i];
        }
    }
    if (Sum != 0) Sum->Bad += D->Bad;
}

/* Рішення тіку M1 (лише читання; викликач уже перевірив kill/clean/NoMmio/Sys). */
static sst_u SstWhat(sst_u BaseDone, sst_u DelayOk, sst_u Epoch, sst_u WantIn, sst_u WantOut, sst_u TicksSinceLast,
                     sst_u LastEvery)
{
    if (!BaseDone) return DelayOk ? SST_A_BASE : SST_A_NONE;
    if (WantOut && !Epoch) return SST_A_OUT;                        /* спершу закрити попередній epoch */
    if (WantIn && Epoch) return SST_A_IN;
    if (!Epoch && LastEvery != 0 && TicksSinceLast >= LastEvery) return SST_A_LAST;
    return SST_A_NONE;
}

/* 3.0.0.35: Sst_Pend знімається ЛИШЕ після першої вдалої пари IN/OUT (тобто читання в epoch теж пройшло без краху).
 * Act -- дія цього тіку, InOk -- знімок IN цього epoch вдався, OutOk -- знімок OUT щойно вдався. Інакше маркер лишається. */
static int SstPendClearOk(sst_u PendNow, sst_u Act, sst_u InOk, sst_u OutOk)
{
    return (PendNow && Act == SST_A_OUT && InOk && OutOk) ? 1 : 0;
}

/* M2: тиха сторінка лише коли модуль увімкнено, epoch і жодного «зайнятого» біта. Повертає період наступного тіку, мс. */
static sst_u SlqPeriod(sst_u SlqOn, sst_u Busy, sst_u NormalMs)
{
    return (SlqOn && Busy == 0) ? SLQ_TICK_MS : NormalMs;
}

#endif /* PEPSST_H */
