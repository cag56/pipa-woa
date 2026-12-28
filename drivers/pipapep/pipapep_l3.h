// SPDX-License-Identifier: MIT
/*
 * pipapep_l3.h -- 3.0.0.46, frequency of the L3 cache, ONLY reads. Included ONCE in pipapep.c after
 * pipapep_sst.h. The EPSS L3 block 0x18590000, 4 KB, is the page next to the three CPU domains 0x18591000..0x18593000 that pipapep already reads.
 *
 *   Services\pipapep\Parameters (only in DriverEntry; the INF sets none of them):
 *     L3Read      exactly 1 -- read once a second (tick). Absent or anything else => the page is not mapped, no L3_* log.
 *     L3_AutoKill (written by the driver) not 0 => no reads until a person sets 0.
 *     L3_Pend     1 (with ZwFlushKey) BEFORE the mapping; 0 -- after two good passes. A start with L3_Pend != 0 => L3_AutoKill 1 (the previous one crashed on a read).
 *   There is no write in the module: the mapping is only PAGE_READONLY (no RW fallback as in PepMap), the pointer is const, the offsets have a whitelist (test/l3sim.c).
 *   +0x000 bit 0 enabled, +0x100 + 4n table (source 31:30, L 7:0), +0x320 requested row -- as in osm-l3.c for sm8250.
 *   +0x020 bits 7:0 -- L now: so it is in the CPU domains, for the L3 it is an ASSUMPTION. L3_CurS makes sense only if L3_Odd is small against L3_N; else trust L3_Req.
 */
#ifndef PIPAPEP_L3_H
#define PIPAPEP_L3_H

#define L3_PHYS          0x18590000ULL
#define L3_MAP_BYTES     0x1000UL
#define L3_LUT_MAX       40UL            /* LUT_MAX_ENTRIES in osm-l3.c */
#define L3_DELAY_MS      60000UL         /* not earlier than this, from DriverEntry (and not before PepDelayS) */

#define L3_W_WAIT        1UL
#define L3_W_OK          2UL
#define L3_W_PEND        3UL             /* L3_Pend was not written: no read, again at the next tick */
#define L3_W_STOP        10UL            /* from this one on -- no reads until a restart */
#define L3_W_KILL        10UL
#define L3_W_MAP         11UL
#define L3_W_OFF         12UL            /* +0x000 bit 0 = 0 */
#define L3_W_TABLE       13UL            /* the table has fewer than two rows or no end */
#define L3_W_ERR         14UL            /* an exception while reading => AutoKill */

static ULONG gL3On = 0, gL3Why = L3_W_WAIT, gL3KillPar = 0, gL3PendPrev = 0, gL3Pend = 0, gL3Seh = 0;
static ULONG gL3N = 0, gL3Rows = 0, gL3En = 0, gL3Cur = 0, gL3Req = 0, gL3CurMax = 0, gL3Odd = 0;
static ULONG gL3Lut[L3_LUT_MAX], gL3CurS[L3_LUT_MAX], gL3ReqS[L3_LUT_MAX];
static const volatile ULONG *gL3Map = NULL;    /* no unmap needed: the driver is never unloaded (PepPinDriver), only the tick reads */

static VOID L3ReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nOn, L"L3Read");
    DECLARE_CONST_UNICODE_STRING(nKill, L"L3_AutoKill");
    DECLARE_CONST_UNICODE_STRING(nPend, L"L3_Pend");
    ULONG v = 0;

    if (!NT_SUCCESS(WdfRegistryQueryULong(Key, &nOn, &v)) || v != 1) return;
    gL3On = 1;
    v = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v))) gL3KillPar = v;
    v = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nPend, &v))) gL3PendPrev = v;
}

static BOOLEAN L3Put(_In_ PCWSTR Name, _In_ ULONG Val)
{
    return (BOOLEAN)NT_SUCCESS(PepParamPut(Name, REG_DWORD, &Val, sizeof(Val)));
}

/* The only hardware access of the module. __try -- only a translation fault; a bus error on ARM64 is a blue screen, against it only L3_Pend. */
static ULONG L3Rd(_In_ ULONG Off)
{
    ULONG v = 0;

    if (gL3Map == NULL || gL3Seh != 0 || (Off & 3UL) != 0 ||
        !(Off == 0x000UL || Off == 0x020UL || Off == 0x320UL || (Off >= 0x100UL && Off < 0x100UL + 4 * L3_LUT_MAX))) return 0;
    __try {
        v = READ_REGISTER_ULONG((volatile ULONG *)&gL3Map[Off / 4]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gL3Seh = (ULONG)GetExceptionCode();
    }
    return v;
}

static ULONG L3RowL(_In_ ULONG Raw) { return ((Raw >> 30) != 0) ? (Raw & 0xFFUL) : EPSS_SRC0_L; }     /* a row without a source is 300 MHz */

/* First pass: enabled? table up to the first repeated frequency (as Linux). Returns the reason. */
static ULONG L3Table(VOID)
{
    ULONG i;

    gL3En = L3Rd(0x000UL);
    if ((gL3En & 1UL) == 0) return L3_W_OFF;
    for (i = 0; i < L3_LUT_MAX; i++) {
        gL3Lut[i] = L3Rd(0x100UL + 4 * i);
        if (i > 0 && L3RowL(gL3Lut[i]) == L3RowL(gL3Lut[i - 1])) break;
    }
    if (i < 2 || i == L3_LUT_MAX) return L3_W_TABLE;
    gL3Rows = i;
    return L3_W_OK;
}

/* PepEvtTimer (PASSIVE), after SstTick */
static VOID L3Tick(VOID)
{
    PHYSICAL_ADDRESS pa;
    ULONG i;

    if (gL3On == 0) return;
    if (gL3KillPar != 0 || gL3PendPrev != 0 || gL3Seh != 0) {
        if (gL3PendPrev != 0 || gL3Seh != 0) {               /* AutoKill is on the disk => only then the marker is removed; if not => again */
            gL3KillPar = 1;
            if (L3Put(L"L3_AutoKill", 1) && L3Put(L"L3_Pend", 0)) gL3PendPrev = gL3Pend = 0;
        }
        if (gL3PendPrev == 0 && gL3Pend == 0) gL3Seh = 0;
        if (gL3Why != L3_W_ERR) gL3Why = L3_W_KILL;
        return;
    }
    if (gL3Pend != 0 && (gL3N >= 2 || gL3Why >= L3_W_STOP) && L3Put(L"L3_Pend", 0)) gL3Pend = 0;
    if (gL3Why >= L3_W_STOP) return;
    if (gClean != 0 || gNoMmio != 0) return;                 /* sleep, shutdown: no read */
    if (gL3Map == NULL) {
        if ((LONG64)KeQueryInterruptTime() - gDrvStart < (LONG64)L3_DELAY_MS * 10000) return;
        if (!L3Put(L"L3_Pend", 1)) {                         /* no read without the marker on the disk */
            gL3Why = L3_W_PEND;
            return;
        }
        gL3Pend = 1;
        pa.QuadPart = (LONGLONG)L3_PHYS;
        gL3Map = (const volatile ULONG *)MmMapIoSpaceEx(pa, L3_MAP_BYTES, PAGE_READONLY | PAGE_NOCACHE);
        gL3Why = (gL3Map == NULL) ? L3_W_MAP : L3Table();
        if (gL3Seh != 0) gL3Why = L3_W_ERR;
        return;                                              /* +0x320 and +0x020 -- from the next tick on */
    }
    gL3Req = L3Rd(0x320UL);
    gL3Cur = L3Rd(0x020UL);
    if (gL3Seh != 0) {
        gL3Why = L3_W_ERR;
        return;
    }
    gL3N++;
    if (gL3Req < gL3Rows) gL3ReqS[gL3Req]++;
    if ((gL3Cur & 0xFFUL) > gL3CurMax) gL3CurMax = gL3Cur & 0xFFUL;
    for (i = 0; i < gL3Rows; i++) {
        if (L3RowL(gL3Lut[i]) == (gL3Cur & 0xFFUL)) break;
    }
    if (i < gL3Rows) gL3CurS[i]++;
    else gL3Odd++;
}

/* PepFlushLocked (PASSIVE) */
static VOID L3Flush(_In_ WDFKEY Key)
{
    if (gL3On == 0) return;
    PutU(Key, L"L3_Why", gL3Why);
    PutU(Key, L"L3_N", gL3N);                                /* seconds with a read; the difference of two snapshots = a measurement */
    if (gL3Rows == 0) {
        PutU(Key, L"L3_En", gL3En);
        return;
    }
    PutU(Key, L"L3_Cur", gL3Cur);                            /* +0x020 as it is; MHz = bits 7:0 x 19.2 */
    PutU(Key, L"L3_Req", gL3Req);                            /* +0x320: row of the table */
    PutU(Key, L"L3_CurMax", gL3CurMax);
    PutU(Key, L"L3_Odd", gL3Odd);                            /* seconds in which +0x020 matched no row */
    PutB(Key, L"L3_Lut", gL3Lut, gL3Rows * sizeof(ULONG));
    PutB(Key, L"L3_CurS", gL3CurS, gL3Rows * sizeof(ULONG)); /* seconds per row by +0x020 */
    PutB(Key, L"L3_ReqS", gL3ReqS, gL3Rows * sizeof(ULONG)); /* seconds per row by +0x320 */
}

#endif /* PIPAPEP_L3_H */
