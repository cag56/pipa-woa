// SPDX-License-Identifier: MIT
/*
 * pepslp0.h - the pure logic of the sleep module M0 "SlpHist" of pipapep 3.0.0.32.
 *
 * READS AND COUNTERS ONLY. No MMIO, RPMh, TCS, PMIC, SPMI, registry or allocation: every function changes only the fields
 * of the SLP0 structure it was given. Nothing goes back to the kernel (statuses and answers of the PEP are made by pipapep.c as in 3.0.0.31).
 *
 * Switch: Services\pipapep\Parameters\SleepM0 (REG_DWORD). Only the value 1 turns it on; absent / 0 / other / not a DWORD =>
 *   S->On = 0 => no call below does anything (and in pipapep.c every call is under "if (gSlp0.On)"). The INF does not set it.
 *
 * No dependency on the kernel or the WDK (like pepthr.h / pepepss.h). Included by pipapep.c (atomic Interlocked* operations) and
 * test/slp0sim.c (host, ordinary operations). SLP0_INC/SLP0_XCHG/SLP0_XCHG64/SLP0_ADD64 may be defined before the include.
 *
 * What it collects (dumped to Device Parameters of PIPA0002 as Pep_Slp_* -- only outside a low-power epoch and outside a system state, that is
 * after resume, see Slp0FlushOk):
 *   Reg   -- every PEP_DPM_REGISTER_DEVICE (up to SLP0_MAX_REG): reason code, ID, number of components, F-states of component 0, slot;
 *   Lpi   -- 0x25 PRE_EXECUTE / 0x26 COMPLETE: histogram by index of the coordinated state (_LPI SYSM), time between them;
 *           Veto = how often pipapep returned a status != SUCCESS in 0x25 (always 0 in M0: we set no veto);
 *   Epoch -- 0x18 LOW_POWER_EPOCH (entry/exit, total time in 100 ns);
 *   Sys   -- 0x27 ENTER_SYSTEM_STATE / 0x28 RESUME (number, total time);
 *   Dev   -- for accepted devices (slot gDev): transitions F0 / F>0, last F-state, last D-state.
 */
#ifndef PEPSLP0_H
#define PEPSLP0_H

#define SLP0_MAX_REG   40               /* in p30: N03_Register = 0x21 = 33 */
#define SLP0_ID_CCH    60               /* = PEP_ID_CCH */
#define SLP0_LPI_N     16               /* indexes of coordinated states 0..15 */
#define SLP0_DEV_N     16               /* = PEP_MAX_DEV */
#define SLP0_NO_SLOT   0xFFFFu

/* reason code in Reg (in the registry: the first character of the string) */
#define SLP0_R_ACC     0u               /* 'A' accepted */
#define SLP0_R_LIST    1u               /* not in the whitelist (not UCP0, not a CPU, not UAR7) */
#define SLP0_R_CPU     2u               /* a CPU, but PepMode without E1 (PepCpuWanted = FALSE) */
#define SLP0_R_SLOT    3u               /* no free slot in gDev */
#define SLP0_R_UART    4u               /* \_SB.UAR7, Se6Enable=0 / Prepare not accepted */

typedef long          slp_l;            /* LONG in the driver */
typedef long long     slp_q;            /* LONG64 in the driver */
typedef unsigned long slp_u;            /* ULONG in the driver */
typedef unsigned short slp_wc;          /* WCHAR (UTF-16) */

#ifndef SLP0_INC
#define SLP0_INC(p)        (++(*(p)))           /* like InterlockedIncrement: the NEW value */
#define SLP0_XCHG(p, v)    ((*(p)) = (v))
#define SLP0_XCHG64(p, v)  ((*(p)) = (v))
#define SLP0_ADD64(p, v)   ((*(p)) += (v))
#endif

typedef struct _SLP0_REG {
    volatile slp_l Ready;               /* 1 - the record is complete (Flush reads only Ready ones) */
    slp_u          Why;
    slp_u          Comp;                /* ComponentCount (0 — Register == NULL) */
    slp_u          FStates0;            /* Components[0]->IdleStateCount (0 - none) */
    slp_u          Slot;                /* index in gDev or SLP0_NO_SLOT */
    slp_wc         Id[SLP0_ID_CCH + 1];
} SLP0_REG;

typedef struct _SLP0 {
    slp_u          On;                  /* DriverEntry only (Slp0Init); does not change afterwards */
    slp_u          Raw;                 /* SleepM0 as read (0xFFFFFFFF - absent / not a DWORD) */
    volatile slp_l Dirty;
    volatile slp_l RegN;                /* all REGISTER calls (may be > SLP0_MAX_REG) */
    SLP0_REG       Reg[SLP0_MAX_REG];
    volatile slp_l LpiPre[SLP0_LPI_N], LpiCpl[SLP0_LPI_N];
    volatile slp_q LpiT0[SLP0_LPI_N], LpiAcc[SLP0_LPI_N];
    volatile slp_l LpiPreN0, LpiCplN0;  /* calls with CoordinatedStateCount == 0 */
    volatile slp_l LpiBad;              /* index >= SLP0_LPI_N or a NULL array with Count > 0 */
    volatile slp_l LpiCntLast;          /* last CoordinatedStateCount in 0x25 */
    volatile slp_l Veto;                /* 0x25: our Status != SUCCESS */
    volatile slp_l EpochOn, EpochOff, EpochIn, EpochRaw;
    volatile slp_q EpochT0, EpochAcc;
    volatile slp_l SysEnter, SysResume, SysIn;
    volatile slp_q SysT0, SysAcc;
    volatile slp_l DevF0[SLP0_DEV_N], DevFx[SLP0_DEV_N], DevFLast[SLP0_DEV_N], DevD[SLP0_DEV_N];
} SLP0;

/* DriverEntry: Raw - the value of SleepM0 (0xFFFFFFFF - absent). Only 1 turns it on. */
static void Slp0Init(SLP0 *S, slp_u Raw)
{
    S->Raw = Raw;
    S->On = (Raw == 1u) ? 1u : 0u;
}

/* REGISTER_DEVICE. Id/IdLen - UTF-16 without the 0 (IdLen in characters; NULL => empty). */
static void Slp0Reg(SLP0 *S, slp_u Why, const slp_wc *Id, slp_u IdLen, slp_u Comp, slp_u FStates0, slp_u Slot)
{
    slp_l n;
    slp_u i;
    SLP0_REG *e;

    if (!S->On) return;
    n = SLP0_INC(&S->RegN) - 1;                  /* driver: InterlockedIncrement => an own slot without a lock */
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
    SLP0_XCHG(&e->Ready, 1);                     /* Interlocked = a full barrier after the fields */
}

/* 0x25 PRE_EXECUTE (may be HIGH_LEVEL: only Interlocked). States may be NULL only with Count == 0. */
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

/* 0x26 COMPLETE: time since the last PRE of this index. */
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
        t0 = S->LpiT0[k];                        /* aligned 64-bit read (atomic on ARM64) */
        if (t0 != 0 && Now > t0) SLP0_ADD64(&S->LpiAcc[k], Now - t0);
    }
}

/* 0x18 LOW_POWER_EPOCH: Raw - the first byte of Data (BOOLEAN LowPowerEpoch). */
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

/* NOTIFY_COMPONENT_IDLE_STATE of an accepted device (slot gDev). */
static void Slp0DevIdle(SLP0 *S, slp_u Slot, slp_u FState)
{
    if (!S->On || Slot >= SLP0_DEV_N) return;
    if (FState == 0) SLP0_INC(&S->DevF0[Slot]); else SLP0_INC(&S->DevFx[Slot]);
    SLP0_XCHG(&S->DevFLast[Slot], (slp_l)FState);
}

/* DEVICE_POWER_STATE of an accepted device. */
static void Slp0DevD(SLP0 *S, slp_u Slot, slp_u DState)
{
    if (!S->On || Slot >= SLP0_DEV_N) return;
    SLP0_XCHG(&S->DevD[Slot], (slp_l)DState);
}

/* A dump to the registry is allowed: the module is on and we are NOT in a low-power epoch / system state (that is after resume). */
static int Slp0FlushOk(const SLP0 *S)
{
    return S->On && S->EpochIn == 0 && S->SysIn == 0;
}

/* Character of the reason code for REG_SZ: 'A', '1'..'4', '?' */
static slp_wc Slp0WhyChar(slp_u Why)
{
    return (Why == SLP0_R_ACC) ? (slp_wc)'A' : (Why <= SLP0_R_UART) ? (slp_wc)('0' + Why) : (slp_wc)'?';
}

#endif /* PEPSLP0_H */
