/* fk_kernel.c - see fk.h.  Compiled with the same headers and flags as the driver, linked in place of ntoskrnl.lib and hal.lib. */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <dispmprt.h>
#include <d3dkmddi.h>
#include <intrin.h>
#include <stdarg.h>
#include "fk.h"

/* ---- the process that carries all this ---- */
__declspec(dllimport) PVOID __stdcall VirtualAlloc(PVOID, SIZE_T, ULONG, ULONG);
__declspec(dllimport) int __stdcall VirtualFree(PVOID, SIZE_T, ULONG);
__declspec(dllimport) int __stdcall VirtualProtect(PVOID, SIZE_T, ULONG, PULONG);
__declspec(dllimport) PVOID __stdcall GetStdHandle(ULONG);
__declspec(dllimport) int __stdcall WriteFile(PVOID, const VOID *, ULONG, PULONG, PVOID);
__declspec(dllimport) DECLSPEC_NORETURN VOID __stdcall ExitProcess(ULONG);
__declspec(dllimport) PVOID __stdcall ConvertThreadToFiber(PVOID);
__declspec(dllimport) PVOID __stdcall CreateFiberEx(SIZE_T, SIZE_T, ULONG, VOID (__stdcall *)(PVOID), PVOID);
__declspec(dllimport) VOID __stdcall SwitchToFiber(PVOID);
__declspec(dllimport) PVOID __stdcall GetModuleHandleA(PCSTR);
__declspec(dllimport) PVOID __stdcall AddVectoredExceptionHandler(ULONG, LONG (__stdcall *)(PEXCEPTION_POINTERS));
__declspec(dllimport) PVOID __stdcall CreateThread(PVOID, SIZE_T, ULONG (__stdcall *)(PVOID), PVOID, ULONG, PULONG);
__declspec(dllimport) PVOID __stdcall OpenThread(ULONG, int, ULONG);
__declspec(dllimport) ULONG __stdcall GetCurrentThreadId(VOID);
__declspec(dllimport) ULONG __stdcall SuspendThread(PVOID);
__declspec(dllimport) int __stdcall GetThreadContext(PVOID, PCONTEXT);
__declspec(dllimport) VOID __stdcall Sleep(ULONG);
#define FK_RESERVE 0x2000u
#define FK_COMMIT 0x1000u
#define FK_DECOMMIT 0x4000u

BOOLEAN g_FkQuiet, g_FkSyncFails;
VOID (*g_FkReadHook)(ULONGLONG); VOID (*g_FkStallHook)(VOID);
static ULONGLONG g_Now = 200ull * 10000000ull;
static KIRQL g_Irql;

/* the driver's own log (LogPrint of log.c formats through here): the last lines are shown when a test fails, all with -v */
int __cdecl _vsnprintf(PCHAR, SIZE_T, PCSTR, va_list);
static CHAR g_Log[128][400]; static ULONG g_Logs; BOOLEAN g_FkVerbose;
int __cdecl FkVsnprintf(PCHAR to, SIZE_T n, PCSTR fmt, va_list a)
{
    int r = _vsnprintf(to, n, fmt, a); PCHAR t = g_Log[g_Logs++ % 128]; ULONG i;
    if (n != 0) to[n - 1] = 0;
    for (i = 0; i < 398 && to[i] != 0 && to[i] != 10 && to[i] != 13; i++) t[i] = to[i];
    t[i] = 10; t[i + 1] = 0;
    if (g_FkVerbose) FkPrint("  | %s", t);
    return r;
}
static VOID ShowLog(VOID) { ULONG i; if (!g_FkVerbose) for (i = g_Logs > 60 ? g_Logs - 60 : 0; i < g_Logs; i++) FkPrint("  | %s", g_Log[i % 128]); }
BOOLEAN FkLogHas(PCSTR text)
{
    ULONG i, k, j;
    for (i = 0; i < 128 && i < g_Logs; i++) for (k = 0; g_Log[i][k] != 0; k++) { for (j = 0; text[j] != 0 && g_Log[i][k + j] == text[j]; j++) ; if (text[j] == 0) return TRUE; }
    return FALSE;
}
VOID FkPrint(PCSTR fmt, ...)
{
    CHAR t[900]; va_list a; ULONG n = 0;
    va_start(a, fmt); (VOID)RtlStringCbVPrintfA(t, sizeof(t), fmt, a); va_end(a);
    while (t[n] != 0) n++;
    (VOID)WriteFile(GetStdHandle((ULONG)-11), t, n, &n, NULL);
}
VOID FkFail(PCSTR file, int line, PCSTR fmt, ...)
{
    CHAR t[700]; va_list a;
    va_start(a, fmt); (VOID)RtlStringCbVPrintfA(t, sizeof(t), fmt, a); va_end(a);
    ShowLog();
    FkPrint("FAULT %s:%d (thread %s, IRQL %u, %llu us): %s\n", file, line, FkMe(), g_Irql, g_Now / 10u, t);
    ExitProcess(1);
}
/* the callers, by the chain of frame pointers; run_wd.py puts the names from the map to the numbers after "at" */
static VOID Callers(PCONTEXT c)
{
#if defined(_M_AMD64)                   /* x64 has no chain of frame pointers at /O2: the place itself and what looks like code on the stack */
    ULONGLONG base = (ULONGLONG)GetModuleHandleA(NULL); ULONG i, n = 0;
    FkPrint("  at %llx\n", c->Rip - base);
    for (i = 0; i < 400 && n < 14; i++) { ULONGLONG v = ((ULONGLONG *)c->Rsp)[i]; if (v > base + 0x1000 && v < base + 0x4000000) { FkPrint("  at %llx\n", v - base); n++; } }
#else
    ULONGLONG base = (ULONGLONG)GetModuleHandleA(NULL), fp = c->Fp; ULONG i;
    FkPrint("  at %llx\n  at %llx\n", c->Pc - base, c->Lr - base);
    for (i = 0; i < 14 && (fp & 15) == 0 && fp >= c->Sp && fp < c->Sp + 0x80000; i++) { ULONGLONG next = ((ULONGLONG *)fp)[0]; FkPrint("  at %llx\n", ((ULONGLONG *)fp)[1] - base); if (next <= fp) break; fp = next; }
#endif
}
static ULONG g_MainId;
static ULONG __stdcall Watchdog(PVOID p)        /* real time: nothing here takes 25 s */
{
    static CONTEXT c; PVOID t = OpenThread(0x1A, 0, g_MainId); UNREFERENCED_PARAMETER(p);
    Sleep(25000); (VOID)SuspendThread(t); c.ContextFlags = CONTEXT_FULL; (VOID)GetThreadContext(t, &c);
    ShowLog(); FkPrint("FAULT no end after 25 s (thread %s, IRQL %u, %llu us of its own time)\n", FkMe(), g_Irql, g_Now / 10u); Callers(&c); ExitProcess(4);
}
static LONG __stdcall Crash(PEXCEPTION_POINTERS p)
{
    PUCHAR base = (PUCHAR)GetModuleHandleA(NULL);
    ULONG code = p->ExceptionRecord->ExceptionCode;
    if (code != 0xC0000005u && code != 0xC000001Du && code != 0xC0000094u && code != 0x80000003u && code != 0xC00000FDu) return 0;
    ShowLog();
    FkPrint("CRASH %08x at RVA 0x%llx (caller 0x%llx), access %llu of %p, thread %s, IRQL %u\n", code,
            (ULONGLONG)((PUCHAR)p->ExceptionRecord->ExceptionAddress - base), 
#if defined(_M_AMD64)
            0ull,
#else
            (ULONGLONG)((PUCHAR)p->ContextRecord->Lr - base),
#endif

            p->ExceptionRecord->NumberParameters ? (ULONGLONG)p->ExceptionRecord->ExceptionInformation[0] : 0ull,
            p->ExceptionRecord->NumberParameters > 1 ? (PVOID)p->ExceptionRecord->ExceptionInformation[1] : NULL, FkMe(), g_Irql);
    Callers(p->ContextRecord);
    ExitProcess(3);
}

/* ---- memory: every block on pages of its own, never used twice, so that a late access crashes ---- */
#define ARENA_PA 0x100000000ull
#define ARENA_SIZE 0x40000000ull
static PUCHAR g_Arena; static ULONGLONG g_ArenaUsed = 0x10000;
typedef struct { PVOID Va; ULONGLONG Size; PCSTR What; } BLOCK;
static BLOCK g_Block[60000]; static ULONG g_Blocks;
ULONG g_FkContiguous;

static PVOID Take(SIZE_T bytes, PCSTR what)
{
    ULONGLONG n = (bytes + 0xFFFull) & ~0xFFFull, at = g_ArenaUsed; ULONG i;
    if (n == 0) n = 0x1000;
    if (at + n + 0x1000 > ARENA_SIZE) FAIL("the arena is full");
    if (VirtualAlloc(g_Arena + at, n, FK_COMMIT, PAGE_READWRITE) == NULL) FAIL("no memory");
    g_ArenaUsed += n + 0x1000;
    for (i = 0; i < g_Blocks && g_Block[i].Va != NULL; i++) ;
    if (i == RTL_NUMBER_OF(g_Block)) FAIL("too many blocks");
    if (i == g_Blocks) g_Blocks++;
    g_Block[i].Va = g_Arena + at; g_Block[i].Size = n; g_Block[i].What = what;
    return g_Arena + at;
}
static VOID Give(PVOID va, PCSTR what)
{
    ULONG i;
    for (i = 0; i < g_Blocks; i++) if (g_Block[i].Va == va && va != NULL) {
        if (g_Block[i].What != what) FAIL("%s given back as %s", g_Block[i].What, what);
        (VOID)VirtualFree(va, g_Block[i].Size, FK_DECOMMIT); g_Block[i].Va = NULL; return;
    }
    FAIL("%p is no block of %s (given back twice?)", va, what);
}
static const CHAR kPool[] = "pool", kContig[] = "contiguous", kMdlPages[] = "MDL pages", kUser[] = "user";
PVOID FkPaToVa(ULONGLONG pa) { return pa >= ARENA_PA && pa < ARENA_PA + ARENA_SIZE ? g_Arena + (pa - ARENA_PA) : NULL; }
static ULONGLONG VaToPa(PVOID va)
{
    PUCHAR p = (PUCHAR)va;
    return p >= g_Arena && p < g_Arena + ARENA_SIZE ? ARENA_PA + (ULONGLONG)(p - g_Arena) : 0;
}
PVOID ExAllocatePool2(POOL_FLAGS f, SIZE_T n, ULONG tag) { UNREFERENCED_PARAMETER(f); UNREFERENCED_PARAMETER(tag); return Take(n, kPool); }
PVOID ExAllocatePoolWithTag(POOL_TYPE t, SIZE_T n, ULONG tag) { UNREFERENCED_PARAMETER(t); UNREFERENCED_PARAMETER(tag); return Take(n, kPool); }
VOID ExFreePoolWithTag(PVOID p, ULONG tag) { UNREFERENCED_PARAMETER(tag); Give(p, kPool); }
#undef ExFreePool
VOID ExFreePool(PVOID p) { Give(p, kPool); }
PVOID MmAllocateContiguousMemorySpecifyCache(SIZE_T n, PHYSICAL_ADDRESS lo, PHYSICAL_ADDRESS hi, PHYSICAL_ADDRESS b, MEMORY_CACHING_TYPE c)
{
    UNREFERENCED_PARAMETER(lo); UNREFERENCED_PARAMETER(hi); UNREFERENCED_PARAMETER(b); UNREFERENCED_PARAMETER(c);
    g_FkContiguous++; return Take(n, kContig);
}
VOID MmFreeContiguousMemorySpecifyCache(PVOID p, SIZE_T n, MEMORY_CACHING_TYPE c) { UNREFERENCED_PARAMETER(n); UNREFERENCED_PARAMETER(c); g_FkContiguous--; Give(p, kContig); }
PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID va) { PHYSICAL_ADDRESS p; p.QuadPart = (LONGLONG)VaToPa(va); return p; }
PPHYSICAL_MEMORY_RANGE MmGetPhysicalMemoryRanges(VOID)
{
    PPHYSICAL_MEMORY_RANGE r = (PPHYSICAL_MEMORY_RANGE)Take(4 * sizeof(*r), kPool);
    r[0].BaseAddress.QuadPart = 0x80C00000ll; r[0].NumberOfBytes.QuadPart = 0x05000000ll;
    r[1].BaseAddress.QuadPart = 0xA0000000ll; r[1].NumberOfBytes.QuadPart = 0x100000000ll;
    return r;
}
static ULONGLONG g_Probe = 0x7FFFFFFF0000ull;
const ULONG64 MmUserProbeAddress = 0x7FFFFFFF0000ull;
VOID ProbeForRead(volatile VOID *a, SIZE_T n, ULONG al) { UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(n); UNREFERENCED_PARAMETER(al); }
VOID ProbeForWrite(volatile VOID *a, SIZE_T n, ULONG al) { UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(n); UNREFERENCED_PARAMETER(al); }

/* MDLs.  Pages of an MDL that lie side by side are mapped where they are; else a copy could not follow writes, so that is a STOP. */
PVOID g_FkLastMapped; ULONG g_FkMapCount, g_FkUnmapCount;
SIZE_T MmSizeOfMdl(PVOID base, SIZE_T n) { return sizeof(MDL) + ADDRESS_AND_SIZE_TO_SPAN_PAGES(base, n) * sizeof(PFN_NUMBER); }
PMDL IoAllocateMdl(PVOID va, ULONG n, BOOLEAN sec, BOOLEAN q, PIRP irp)
{
    PMDL m = (PMDL)Take(MmSizeOfMdl(va, n), kPool);
    UNREFERENCED_PARAMETER(sec); UNREFERENCED_PARAMETER(q); UNREFERENCED_PARAMETER(irp);
    MmInitializeMdl(m, va, n); return m;
}
VOID IoFreeMdl(PMDL m) { Give(m, kPool); }
PMDL MmAllocatePagesForMdlEx(PHYSICAL_ADDRESS lo, PHYSICAL_ADDRESS hi, PHYSICAL_ADDRESS skip, SIZE_T n, MEMORY_CACHING_TYPE c, ULONG fl)
{
    PUCHAR p = (PUCHAR)Take(n, kMdlPages); PMDL m = IoAllocateMdl(NULL, (ULONG)n, FALSE, FALSE, NULL); SIZE_T i;
    UNREFERENCED_PARAMETER(lo); UNREFERENCED_PARAMETER(hi); UNREFERENCED_PARAMETER(skip); UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(fl);
    for (i = 0; i < (n + 0xFFF) >> 12; i++) MmGetMdlPfnArray(m)[i] = (PFN_NUMBER)((VaToPa(p) >> 12) + i);
    m->MdlFlags |= MDL_PAGES_LOCKED; return m;
}
VOID MmFreePagesFromMdl(PMDL m) { Give(FkPaToVa((ULONGLONG)MmGetMdlPfnArray(m)[0] << 12), kMdlPages); }
VOID MmBuildMdlForNonPagedPool(PMDL m)
{
    ULONG i, n = ADDRESS_AND_SIZE_TO_SPAN_PAGES(MmGetMdlVirtualAddress(m), MmGetMdlByteCount(m));
    for (i = 0; i < n; i++) MmGetMdlPfnArray(m)[i] = (PFN_NUMBER)((VaToPa(m->StartVa) >> 12) + i);
    m->MappedSystemVa = MmGetMdlVirtualAddress(m); m->MdlFlags |= MDL_SOURCE_IS_NONPAGED_POOL;
}
VOID IoBuildPartialMdl(PMDL s, PMDL t, PVOID va, ULONG n)
{
    ULONG first = (ULONG)(((PUCHAR)va - (PUCHAR)s->StartVa) >> 12), i;
    MmInitializeMdl(t, va, n);
    for (i = 0; i < ADDRESS_AND_SIZE_TO_SPAN_PAGES(va, n); i++) MmGetMdlPfnArray(t)[i] = MmGetMdlPfnArray(s)[first + i];
    t->MdlFlags |= MDL_PARTIAL | MDL_PAGES_LOCKED;
}
#undef MmMapLockedPagesSpecifyCache
PVOID MmMapLockedPagesSpecifyCache(PMDL m, KPROCESSOR_MODE mode, MEMORY_CACHING_TYPE c, PVOID want, ULONG bug, ULONG prio)
{
    PFN_NUMBER *p = MmGetMdlPfnArray(m); ULONG i, n = ADDRESS_AND_SIZE_TO_SPAN_PAGES((PUCHAR)m->StartVa + m->ByteOffset, m->ByteCount); PUCHAR va;
    UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(want); UNREFERENCED_PARAMETER(bug); UNREFERENCED_PARAMETER(prio);
    for (i = 1; i < n; i++) if (p[i] != p[0] + i) FAIL("this MDL needs pages that do not lie side by side");
    va = (PUCHAR)FkPaToVa((ULONGLONG)p[0] << 12);
    if (va == NULL) FAIL("a mapping of page 0x%llx, which is no memory of Windows", (ULONGLONG)p[0]);
    va += m->ByteOffset; g_FkMapCount++; g_FkLastMapped = va;
    if (mode == KernelMode) { m->MappedSystemVa = va; m->MdlFlags |= MDL_MAPPED_TO_SYSTEM_VA; }
    return va;
}
VOID MmUnmapLockedPages(PVOID va, PMDL m)
{
    if (va == NULL) FAIL("unmap of nothing");
    g_FkUnmapCount++; if (g_FkLastMapped == va) g_FkLastMapped = NULL;
    m->MdlFlags &= (CSHORT)~MDL_MAPPED_TO_SYSTEM_VA;
}

/* ---- registers ---- */
typedef struct { PUCHAR Va; ULONGLONG Pa; SIZE_T Size; BOOLEAN Live, Memory; ULONG Protect; } IOMAP;
static IOMAP g_Io[400]; static ULONG g_Ios;
PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, SIZE_T n, ULONG protect)
{
    IOMAP *m = &g_Io[g_Ios++]; PVOID mem = HmMemory((ULONGLONG)pa.QuadPart, n);
    if (g_Ios > RTL_NUMBER_OF(g_Io)) FAIL("too many mappings");
    if (mem == NULL && !HmKnown((ULONGLONG)pa.QuadPart, n)) FAIL("0x%llx bytes at 0x%llx are mapped, which is no hardware this driver may touch", (ULONGLONG)n, (ULONGLONG)pa.QuadPart);
    m->Pa = (ULONGLONG)pa.QuadPart; m->Size = n; m->Live = TRUE; m->Protect = protect; m->Memory = mem != NULL;
    m->Va = mem != NULL ? (PUCHAR)mem : (PUCHAR)VirtualAlloc(NULL, (n + 0xFFFF) & ~0xFFFFull, FK_RESERVE, PAGE_NOACCESS);
    if (m->Va == NULL) FAIL("no address space");
    return m->Va;
}
VOID MmUnmapIoSpace(PVOID va, SIZE_T n)
{
    ULONG i;
    for (i = 0; i < g_Ios; i++) if (g_Io[i].Live && g_Io[i].Va == va) {
        if (g_Io[i].Size != n) FAIL("unmapped 0x%llx bytes at 0x%llx, mapped were 0x%llx", (ULONGLONG)n, g_Io[i].Pa, (ULONGLONG)g_Io[i].Size);
        g_Io[i].Live = FALSE; return;
    }
    FAIL("unmap of %p, which is not mapped", va);
}
static IOMAP *Find(const volatile VOID *va, PCSTR what)
{
    ULONG i; IOMAP *old = NULL;
    for (i = 0; i < g_Ios; i++) if ((PUCHAR)va >= g_Io[i].Va && (PUCHAR)va < g_Io[i].Va + g_Io[i].Size) { if (g_Io[i].Live) return &g_Io[i]; old = &g_Io[i]; }
    if (old != NULL) FAIL("%s of register 0x%llx after it was unmapped", what, old->Pa + (ULONGLONG)((PUCHAR)va - old->Va));
    FAIL("%s of register at %p: nothing is mapped there", what, va);
}
static VOID Advance(ULONGLONG t);
ULONGLONG FkRead(const volatile VOID *va, ULONG bytes)
{
    IOMAP *m = Find(va, "read"); ULONGLONG pa = m->Pa + (ULONGLONG)((PUCHAR)va - m->Va);
    if (g_FkReadHook != NULL) { g_FkReadHook(pa); m = Find(va, "read"); }
    Advance(1);
    if (m->Memory) return bytes == 4 ? *(volatile ULONG *)va : bytes == 8 ? *(volatile ULONGLONG *)va : bytes == 2 ? *(volatile USHORT *)va : *(volatile UCHAR *)va;
    return HmRead(pa, bytes);
}
VOID FkWrite(volatile VOID *va, ULONGLONG v, ULONG bytes)
{
    IOMAP *m = Find(va, "write"); ULONGLONG pa = m->Pa + (ULONGLONG)((PUCHAR)va - m->Va);
    if ((m->Protect & PAGE_READONLY) != 0) FAIL("write of 0x%llx to 0x%llx, mapped for reading", v, pa);
    Advance(1);
    HmWrite(pa, v, bytes);
}

/* ---- time, DPCs, timers ---- */
struct FKTIMER { DISPATCHER_HEADER H; /* a thread can wait for it too */ PEXT_CALLBACK Cb; PVOID Ctx; ULONGLONG Due, Period; BOOLEAN Set, There; };
static struct FKTIMER g_Timer[64];
static PRKDPC g_Dpc[64]; static ULONG g_Dpcs; static BOOLEAN g_InDpc;
static ULONGLONG g_Progress; ULONG g_FkLate;
ULONGLONG FkNow(VOID) { return g_Now; }

static VOID RunDue(VOID)
{
    KIRQL old = g_Irql; ULONG i, again = 0;
    if (g_Irql >= DISPATCH_LEVEL || g_InDpc) return;
    g_InDpc = TRUE; g_Irql = DISPATCH_LEVEL;
    do {
        while (g_Dpcs != 0) {
            PRKDPC d = g_Dpc[0]; PVOID a1 = d->SystemArgument1, a2 = d->SystemArgument2;
            for (i = 1; i < g_Dpcs; i++) g_Dpc[i - 1] = g_Dpc[i];
            g_Dpcs--; d->DpcData = NULL; g_Progress++;
            d->DeferredRoutine((PKDPC)d, d->DeferredContext, a1, a2);
            if (g_Irql != DISPATCH_LEVEL) FAIL("a DPC came back at IRQL %u", g_Irql);
        }
        for (i = 0; i < RTL_NUMBER_OF(g_Timer); i++) if (g_Timer[i].There && g_Timer[i].Set && g_Timer[i].Due <= g_Now) {
            if (g_Timer[i].Period != 0) g_Timer[i].Due += g_Timer[i].Period; else g_Timer[i].Set = FALSE;
            g_Progress++;
            g_Timer[i].H.SignalState = 1; if (g_Timer[i].Cb != NULL) g_Timer[i].Cb((PEX_TIMER)&g_Timer[i], g_Timer[i].Ctx);
            if (g_Irql != DISPATCH_LEVEL) FAIL("a timer came back at IRQL %u", g_Irql);
        }
    } while (g_Dpcs != 0 && ++again < 1000);
    g_Irql = old; g_InDpc = FALSE;
}
static VOID Advance(ULONGLONG t) { g_Now += t; HmTick(); RunDue(); }
VOID FkPause(VOID) { static ULONG n; Advance(1); if ((++n & 63u) == 0 && g_Irql == PASSIVE_LEVEL && !g_InDpc) FkYield(); }
PEX_TIMER ExAllocateTimer(PEXT_CALLBACK cb, PVOID ctx, ULONG attr)
{
    ULONG i; UNREFERENCED_PARAMETER(attr);
    for (i = 0; i < RTL_NUMBER_OF(g_Timer); i++) if (!g_Timer[i].There) {
        g_Timer[i].There = TRUE; g_Timer[i].Set = FALSE; g_Timer[i].H.Type = SynchronizationEvent; g_Timer[i].H.SignalState = 0; g_Timer[i].Cb = cb; g_Timer[i].Ctx = ctx; return (PEX_TIMER)&g_Timer[i];
    }
    FAIL("no timer left");
}
ULONG FkTimersLeft(VOID) { ULONG i, n = 0; for (i = 0; i < RTL_NUMBER_OF(g_Timer); i++) n += g_Timer[i].There && g_Timer[i].Cb != NULL; return n; }
ULONG FkTimers(ULONGLONG period) { ULONG i, n = 0; for (i = 0; i < RTL_NUMBER_OF(g_Timer); i++) n += g_Timer[i].There && g_Timer[i].Set && g_Timer[i].Period == period; return n; }
static struct FKTIMER *Tm(PEX_TIMER t) { struct FKTIMER *x = (struct FKTIMER *)t; if (x < g_Timer || x >= g_Timer + RTL_NUMBER_OF(g_Timer) || !x->There) FAIL("no timer: %p", t); return x; }
BOOLEAN ExSetTimer(PEX_TIMER t, LONGLONG due, LONGLONG period, PEXT_SET_PARAMETERS p)
{
    struct FKTIMER *x = Tm(t); BOOLEAN was = x->Set; UNREFERENCED_PARAMETER(p);
    x->Due = due < 0 ? g_Now + (ULONGLONG)-due : (ULONGLONG)due; x->Period = (ULONGLONG)period; if (period == 0) x->Due += g_FkLate; x->Set = TRUE; x->H.SignalState = 0; return was;
}
BOOLEAN ExCancelTimer(PEX_TIMER t, PEXT_CANCEL_PARAMETERS p) { struct FKTIMER *x = Tm(t); BOOLEAN was = x->Set; UNREFERENCED_PARAMETER(p); x->Set = FALSE; return was; }
BOOLEAN ExDeleteTimer(PEX_TIMER t, BOOLEAN c, BOOLEAN w, PEXT_DELETE_PARAMETERS p)
{
    struct FKTIMER *x = Tm(t); BOOLEAN was = x->Set; UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(w); UNREFERENCED_PARAMETER(p);
    x->Set = x->There = FALSE; return was;
}
VOID KeInitializeDpc(PRKDPC d, PKDEFERRED_ROUTINE r, PVOID c) { RtlZeroMemory(d, sizeof(*d)); d->DeferredRoutine = r; d->DeferredContext = c; }
BOOLEAN KeInsertQueueDpc(PRKDPC d, PVOID a1, PVOID a2)
{
    if (d->DpcData != NULL) return FALSE;
    if (d->DeferredRoutine == NULL || g_Dpcs == RTL_NUMBER_OF(g_Dpc)) FAIL("a DPC that was never initialised, or too many");
    d->SystemArgument1 = a1; d->SystemArgument2 = a2; d->DpcData = d; g_Dpc[g_Dpcs++] = d; return TRUE;
}
BOOLEAN KeRemoveQueueDpc(PRKDPC d)
{
    ULONG i, k;
    for (i = 0; i < g_Dpcs; i++) if (g_Dpc[i] == d) { for (k = i + 1; k < g_Dpcs; k++) g_Dpc[k - 1] = g_Dpc[k]; g_Dpcs--; d->DpcData = NULL; return TRUE; }
    return FALSE;
}
VOID KeFlushQueuedDpcs(VOID) { if (g_Irql != PASSIVE_LEVEL) FAIL("KeFlushQueuedDpcs"); RunDue(); }

/* ---- threads ---- */
typedef struct {
    DISPATCHER_HEADER Header;                           /* first: a thread can be waited for */
    PVOID Fiber; PKSTART_ROUTINE Start; PVOID Ctx; CHAR Name[24];
    BOOLEAN There, Done; ULONGLONG Idle, Deadline; PEPROCESS Process; LONG Refs;
} THREAD;
static THREAD g_Thread[64]; static THREAD *g_Me = &g_Thread[0];
static ULONG g_QpcCalls;
PCSTR FkMe(VOID) { return g_Me->Name; }

static VOID Go(THREAD *t) { if (t != g_Me) { KIRQL i = g_Irql; g_Me = t; SwitchToFiber(t->Fiber); g_Irql = i; } }
static THREAD *Next(VOID)
{
    ULONG i, me = (ULONG)(g_Me - g_Thread);
    for (i = 1; i <= RTL_NUMBER_OF(g_Thread); i++) { THREAD *t = &g_Thread[(me + i) % RTL_NUMBER_OF(g_Thread)]; if (t->There && !t->Done) return t; }
    FAIL("no thread left");
}
/* Everybody waits and nothing has happened since: the clock goes to the next moment when something can. */
static VOID Jump(VOID)
{
    ULONGLONG to = ~0ull; ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(g_Thread); i++) if (g_Thread[i].There && !g_Thread[i].Done) { if (g_Thread[i].Idle != g_Progress) return; if (g_Thread[i].Deadline < to) to = g_Thread[i].Deadline; }
    for (i = 0; i < RTL_NUMBER_OF(g_Timer); i++) if (g_Timer[i].There && g_Timer[i].Set && g_Timer[i].Due < to) to = g_Timer[i].Due;
    if (to == ~0ull) FAIL("everybody waits for ever");
    if (to > g_Now + 10000) to = g_Now + 10000;         /* at most 1 ms at once: the hardware also has things to do */
    g_Progress++; Advance(to > g_Now ? to - g_Now : 0);
}
static VOID Idle(ULONGLONG deadline)
{
    if (g_Irql >= DISPATCH_LEVEL) FAIL("a wait at IRQL %u", g_Irql);
    g_Me->Idle = g_Progress; g_Me->Deadline = deadline; Jump(); Go(Next());
}
VOID FkYield(VOID) { g_Me->Idle = ~0ull; g_Progress++; Go(Next()); }
static VOID __stdcall Body(PVOID p) { THREAD *t = (THREAD *)p; g_Irql = PASSIVE_LEVEL; t->Start(t->Ctx); PsTerminateSystemThread(STATUS_SUCCESS); }
static THREAD *Make(PCSTR name, PKSTART_ROUTINE start, PVOID ctx)
{
    ULONG i;
    for (i = 1; i < RTL_NUMBER_OF(g_Thread); i++) if (!g_Thread[i].There) {
        THREAD *t = &g_Thread[i];
        RtlZeroMemory(t, sizeof(*t)); t->There = TRUE; t->Start = start; t->Ctx = ctx; t->Header.Type = 6; t->Idle = ~0ull; t->Refs = 1;
        (VOID)RtlStringCbCopyA(t->Name, sizeof(t->Name), name); t->Process = g_Me->Process;
        t->Fiber = CreateFiberEx(0x100000, 0x100000, 0, Body, t);
        if (t->Fiber == NULL) FAIL("no fiber");
        g_Progress++; return t;
    }
    FAIL("too many threads");
}
PVOID FkThread(PCSTR name, FK_THREAD *start, PVOID ctx) { return Make(name, (PKSTART_ROUTINE)start, ctx); }
BOOLEAN FkThreadDone(PVOID t) { return ((THREAD *)t)->Done; }
BOOLEAN FkThreadBlocked(PVOID t) { return ((THREAD *)t)->Idle == g_Progress || ((THREAD *)t)->Done; }
NTSTATUS PsCreateSystemThread(PHANDLE h, ULONG a, POBJECT_ATTRIBUTES oa, HANDLE p, PCLIENT_ID c, PKSTART_ROUTINE start, PVOID ctx)
{
    CHAR name[24]; static ULONG n; UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(oa); UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(c);
    (VOID)RtlStringCbPrintfA(name, sizeof(name), "driver-%u", ++n);
    *h = (HANDLE)Make(name, start, ctx); return STATUS_SUCCESS;
}
NTSTATUS PsTerminateSystemThread(NTSTATUS st)
{
    UNREFERENCED_PARAMETER(st);
    if (g_Irql != PASSIVE_LEVEL) FAIL("a thread ends at IRQL %u", g_Irql);
    g_Me->Done = TRUE; g_Me->Header.SignalState = 1; g_Progress++;
    Go(Next()); FAIL("a dead thread runs");
}
static PVOID g_ThreadTypeObject = &g_ThreadTypeObject, *g_ThreadTypePointer = &g_ThreadTypeObject;
POBJECT_TYPE *PsThreadType = (POBJECT_TYPE *)&g_ThreadTypeObject, *ExEventObjectType = (POBJECT_TYPE *)&g_ThreadTypeObject;
NTSTATUS ObReferenceObjectByHandle(HANDLE h, ACCESS_MASK a, POBJECT_TYPE t, KPROCESSOR_MODE m, PVOID *o, POBJECT_HANDLE_INFORMATION i)
{
    UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(t); UNREFERENCED_PARAMETER(m); UNREFERENCED_PARAMETER(i);
    if ((THREAD *)h < g_Thread || (THREAD *)h >= g_Thread + RTL_NUMBER_OF(g_Thread)) return STATUS_INVALID_HANDLE;
    *o = h; return STATUS_SUCCESS;
}
static VOID ObjCount(PVOID o, LONG d);
LONG_PTR ObfReferenceObject(PVOID o) { ObjCount(o, 1); return 2; }
LONG_PTR ObfDereferenceObject(PVOID o) { ObjCount(o, -1); return 1; }
PKTHREAD KeGetCurrentThread(VOID) { return (PKTHREAD)g_Me; }
static ULONG64 g_SystemProcess[64];
PEPROCESS IoGetCurrentProcess(VOID) { return g_Me->Process; }
HANDLE PsGetCurrentProcessId(VOID) { return (HANDLE)(ULONG_PTR)(g_Me->Process == (PEPROCESS)g_SystemProcess ? 4 : 1000); }
HANDLE PsGetCurrentThreadId(VOID) { return (HANDLE)(ULONG_PTR)(4 * (g_Me - g_Thread) + 100); }
NTSTATUS PsGetProcessExitStatus(PEPROCESS p) { UNREFERENCED_PARAMETER(p); return STATUS_PENDING; }
VOID KeStackAttachProcess(PRKPROCESS p, PRKAPC_STATE s) { UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(s); }
VOID KeUnstackDetachProcess(PRKAPC_STATE s) { UNREFERENCED_PARAMETER(s); }
KPRIORITY KeSetPriorityThread(PKTHREAD t, KPRIORITY p) { UNREFERENCED_PARAMETER(t); UNREFERENCED_PARAMETER(p); return 8; }
KAFFINITY KeSetSystemAffinityThreadEx(KAFFINITY a) { UNREFERENCED_PARAMETER(a); return 0; }
ULONG KeQueryActiveProcessorCountEx(USHORT g) { UNREFERENCED_PARAMETER(g); return 8; }
NTSTATUS SeLocateProcessImageName(PEPROCESS p, PUNICODE_STRING *n) { UNREFERENCED_PARAMETER(p); *n = NULL; return STATUS_NOT_FOUND; }

/* ---- waiting ---- */
VOID KeInitializeEvent(PRKEVENT e, EVENT_TYPE t, BOOLEAN s) { RtlZeroMemory(e, sizeof(*e)); e->Header.Type = (UCHAR)t; e->Header.SignalState = s; }
LONG KeSetEvent(PRKEVENT e, KPRIORITY p, BOOLEAN w)
{
    LONG was = e->Header.SignalState; UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(w);
    if (g_Irql > DISPATCH_LEVEL) FAIL("KeSetEvent at IRQL %u", g_Irql);
    e->Header.SignalState = 1; g_Progress++; return was;
}
VOID KeClearEvent(PRKEVENT e) { e->Header.SignalState = 0; }
LONG KeResetEvent(PRKEVENT e) { LONG was = e->Header.SignalState; e->Header.SignalState = 0; return was; }
LONG KeReadStateEvent(PRKEVENT e) { return e->Header.SignalState; }
VOID KeInitializeMutex(PRKMUTEX m, ULONG l) { UNREFERENCED_PARAMETER(l); RtlZeroMemory(m, sizeof(*m)); m->Header.Type = 2; m->Header.SignalState = 1; }
LONG KeReleaseMutex(PRKMUTEX m, BOOLEAN w)
{
    LONG was = m->Header.SignalState; UNREFERENCED_PARAMETER(w);
    if (m->OwnerThread != (PKTHREAD)g_Me) FAIL("a mutex given back by a thread that does not have it");
    if (g_Irql > DISPATCH_LEVEL) FAIL("KeReleaseMutex at IRQL %u", g_Irql);
    if (++m->Header.SignalState == 1) { m->OwnerThread = NULL; g_Progress++; }
    return was;
}
static BOOLEAN Ready(PVOID o)
{
    DISPATCHER_HEADER *h = (DISPATCHER_HEADER *)o;
    return h->Type == 2 ? h->SignalState > 0 || ((PRKMUTEX)o)->OwnerThread == (PKTHREAD)g_Me : h->SignalState > 0;
}
static VOID TakeIt(PVOID o)
{
    DISPATCHER_HEADER *h = (DISPATCHER_HEADER *)o;
    if (h->Type == 2) { h->SignalState--; ((PRKMUTEX)o)->OwnerThread = (PKTHREAD)g_Me; } else if (h->Type == SynchronizationEvent) h->SignalState = 0;
}
NTSTATUS KeWaitForMultipleObjects(ULONG n, PVOID o[], WAIT_TYPE type, KWAIT_REASON r, KPROCESSOR_MODE m, BOOLEAN al, PLARGE_INTEGER to, PKWAIT_BLOCK b)
{
    ULONGLONG until = to == NULL ? ~0ull : to->QuadPart <= 0 ? g_Now + (ULONGLONG)-to->QuadPart : (ULONGLONG)to->QuadPart; ULONG i;
    UNREFERENCED_PARAMETER(r); UNREFERENCED_PARAMETER(m); UNREFERENCED_PARAMETER(al); UNREFERENCED_PARAMETER(b);
    if (type != WaitAny && n > 1) FAIL("WaitAll");
    if (g_Irql > DISPATCH_LEVEL || (g_Irql == DISPATCH_LEVEL && (to == NULL || to->QuadPart != 0))) FAIL("a wait at IRQL %u", g_Irql);
    for (;;) {
        for (i = 0; i < n; i++) if (Ready(o[i])) { TakeIt(o[i]); return STATUS_WAIT_0 + (NTSTATUS)i; }
        if (g_Now >= until) return STATUS_TIMEOUT;
        Idle(until);
    }
}
VOID (*g_FkWaitHook)(VOID);
NTSTATUS KeWaitForSingleObject(PVOID o, KWAIT_REASON r, KPROCESSOR_MODE m, BOOLEAN al, PLARGE_INTEGER to) { if (g_FkWaitHook != NULL) g_FkWaitHook(); return KeWaitForMultipleObjects(1, &o, WaitAny, r, m, al, to, NULL); }
NTSTATUS KeDelayExecutionThread(KPROCESSOR_MODE m, BOOLEAN al, PLARGE_INTEGER t)
{
    ULONGLONG until = t->QuadPart <= 0 ? g_Now + (ULONGLONG)-t->QuadPart : (ULONGLONG)t->QuadPart;
    UNREFERENCED_PARAMETER(m); UNREFERENCED_PARAMETER(al);
    do { Idle(until); } while (g_Now < until);
    return STATUS_SUCCESS;
}
VOID FkSleep(ULONG ms) { LARGE_INTEGER t; t.QuadPart = -10000ll * ms; (VOID)KeDelayExecutionThread(KernelMode, FALSE, &t); }
VOID KeStallExecutionProcessor(ULONG us) { Advance(10ull * us); if (g_FkStallHook != NULL && g_Irql == PASSIVE_LEVEL && !g_InDpc) g_FkStallHook(); }
LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER f)
{
    LARGE_INTEGER n;
    if (f != NULL) f->QuadPart = 10000000;
    Advance(1);
    if ((++g_QpcCalls & 255u) == 0 && g_Irql == PASSIVE_LEVEL) FkYield();   /* somebody may turn in a circle until another thread is done */
    n.QuadPart = (LONGLONG)g_Now; return n;
}
ULONG64 KeQueryInterruptTimePrecise(PULONG64 q) { *q = g_Now; return g_Now; }

/* ---- IRQL and spin locks: one processor, so a lock that is taken is a lock for ever ---- */
KIRQL KeGetCurrentIrql(VOID) { return g_Irql; }
KIRQL KfRaiseIrql(KIRQL n) { KIRQL o = g_Irql; if (n < o) FAIL("KeRaiseIrql from %u to %u", o, n); g_Irql = n; return o; }
VOID KfLowerIrql(KIRQL n) { if (n > g_Irql) FAIL("KeLowerIrql from %u to %u", g_Irql, n); g_Irql = n; RunDue(); }
#if defined(_M_AMD64)                   /* WD_ARCH=x64: what the x64 headers do with processor registers or other exports (fk_x64.h) */
int _fltused = 1;
ULONG64 FkCr8Read(VOID); VOID FkCr8Write(ULONG64 v);
ULONG64 FkCr8Read(VOID) { return g_Irql; }
VOID FkCr8Write(ULONG64 v) { if ((KIRQL)v < g_Irql) KfLowerIrql((KIRQL)v); else g_Irql = (KIRQL)v; }
#undef KeLowerIrql
VOID KeLowerIrql(KIRQL n) { KfLowerIrql(n); }
#endif
VOID KeInitializeSpinLock(PKSPIN_LOCK l) { *l = 0; }
static VOID SpinTake(PKSPIN_LOCK l) { if (g_Irql != DISPATCH_LEVEL) FAIL("a spin lock at IRQL %u", g_Irql); if (*l != 0) FAIL("a spin lock that is already taken: the processor would hang"); *l = 1; }
static VOID SpinGive(PKSPIN_LOCK l) { if (*l == 0) FAIL("a spin lock given back twice"); *l = 0; }
KIRQL KeAcquireSpinLockRaiseToDpc(PKSPIN_LOCK l) { KIRQL o = g_Irql; if (o > DISPATCH_LEVEL) FAIL("a spin lock at IRQL %u", o); g_Irql = DISPATCH_LEVEL; SpinTake(l); return o; }
VOID KeReleaseSpinLock(PKSPIN_LOCK l, KIRQL o) { SpinGive(l); KfLowerIrql(o); }
VOID KeAcquireSpinLockAtDpcLevel(PKSPIN_LOCK l) { SpinTake(l); }
VOID KeReleaseSpinLockFromDpcLevel(PKSPIN_LOCK l) { SpinGive(l); }
VOID KeAcquireInStackQueuedSpinLock(PKSPIN_LOCK l, PKLOCK_QUEUE_HANDLE h) { h->OldIrql = KeAcquireSpinLockRaiseToDpc(l); h->LockQueue.Lock = l; }
VOID KeReleaseInStackQueuedSpinLock(PKLOCK_QUEUE_HANDLE h) { KeReleaseSpinLock(h->LockQueue.Lock, h->OldIrql); }

/* ---- rundown: Count = 2 x users, bit 0 = no more ---- */
VOID ExInitializeRundownProtection(PEX_RUNDOWN_REF r) { r->Count = 0; }
VOID ExReInitializeRundownProtection(PEX_RUNDOWN_REF r) { if (r->Count != 1) FAIL("rundown started again while it is in use"); r->Count = 0; }
BOOLEAN ExAcquireRundownProtection(PEX_RUNDOWN_REF r) { if (r->Count & 1) return FALSE; r->Count += 2; return TRUE; }
VOID ExReleaseRundownProtection(PEX_RUNDOWN_REF r) { if (r->Count < 2) FAIL("rundown given back twice"); r->Count -= 2; g_Progress++; }
VOID ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF r) { r->Count |= 1; while (r->Count > 1) Idle(~0ull); }

/* ---- registry and files ---- */
typedef struct { WCHAR Path[180], Name[40]; ULONG Type, Bytes; UCHAR Data[400]; BOOLEAN There; } VALUE;
static VALUE g_Value[200]; static WCHAR g_Key[24][180];
typedef struct { WCHAR Path[180]; PUCHAR Data; ULONG Bytes; BOOLEAN There; } AFILE;
static AFILE g_File[12];
typedef struct { ULONG Kind; WCHAR Path[180]; AFILE *File; } HAND;
static HAND g_Hand[64];
static WCHAR Low(WCHAR c) { return c >= L'A' && c <= L'Z' ? (WCHAR)(c + 32) : c; }
static BOOLEAN Same(PCWSTR a, PCWSTR b) { while (*a && Low(*a) == Low(*b)) a++, b++; return *a == *b; }
static VOID Copy(PWSTR to, SIZE_T bytes, PCWSTR s) { if (!NT_SUCCESS(RtlStringCbCopyW(to, bytes, s))) FAIL("a name is too long"); }
static VALUE *Val(PCWSTR p, PCWSTR n, BOOLEAN make)
{
    ULONG i; VALUE *f = NULL;
    for (i = 0; i < RTL_NUMBER_OF(g_Value); i++) { if (!g_Value[i].There) { if (f == NULL) f = &g_Value[i]; } else if (Same(g_Value[i].Path, p) && Same(g_Value[i].Name, n)) return &g_Value[i]; }
    if (!make) return NULL;
    if (f == NULL) FAIL("the registry is full");
    f->There = TRUE; Copy(f->Path, sizeof(f->Path), p); Copy(f->Name, sizeof(f->Name), n); return f;
}
static BOOLEAN KeyThere(PCWSTR p) { ULONG i; for (i = 0; i < RTL_NUMBER_OF(g_Key); i++) if (g_Key[i][0] && Same(g_Key[i], p)) return TRUE; return FALSE; }
VOID FkRegKey(PCWSTR p) { ULONG i; if (KeyThere(p)) return; for (i = 0; i < RTL_NUMBER_OF(g_Key); i++) if (!g_Key[i][0]) { Copy(g_Key[i], sizeof(g_Key[i]), p); return; } FAIL("too many keys"); }
static VOID Put(PCWSTR p, PCWSTR n, ULONG type, const VOID *d, ULONG b) { VALUE *v = Val(p, n, TRUE); if (b > sizeof(v->Data)) FAIL("a long value"); v->Type = type; v->Bytes = b; RtlCopyMemory(v->Data, d, b); }
VOID FkRegSet(PCWSTR p, PCWSTR n, ULONG v) { FkRegKey(p); Put(p, n, REG_DWORD, &v, 4); }
VOID FkRegText(PCWSTR p, PCWSTR n, PCWSTR t) { ULONG b = 0; while (t[b]) b++; FkRegKey(p); Put(p, n, REG_SZ, t, 2 * (b + 1)); }
ULONG FkRegGet(PCWSTR p, PCWSTR n, ULONG d) { VALUE *v = Val(p, n, FALSE); return v != NULL && v->Type == REG_DWORD ? *(PULONG)v->Data : d; }
VOID FkFilePut(PCWSTR p, const VOID *d, ULONG b)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(g_File); i++) if (!g_File[i].There) {
        g_File[i].There = TRUE; Copy(g_File[i].Path, sizeof(g_File[i].Path), p); g_File[i].Data = (PUCHAR)VirtualAlloc(NULL, 0x800000, FK_RESERVE | FK_COMMIT, PAGE_READWRITE);
        g_File[i].Bytes = b; if (b) RtlCopyMemory(g_File[i].Data, d, b); return;
    }
    FAIL("too many files");
}
static HANDLE Open(ULONG kind, PCWSTR p, AFILE *f)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(g_Hand); i++) if (g_Hand[i].Kind == 0) { g_Hand[i].Kind = kind; g_Hand[i].File = f; Copy(g_Hand[i].Path, sizeof(g_Hand[i].Path), p); return (HANDLE)&g_Hand[i]; }
    FAIL("too many handles");
}
static HAND *Hd(HANDLE h, ULONG kind) { HAND *x = (HAND *)h; if (x < g_Hand || x >= g_Hand + RTL_NUMBER_OF(g_Hand) || x->Kind != kind) FAIL("a wrong handle %p", h); return x; }
static VOID Passive(PCSTR what) { if (g_Irql != PASSIVE_LEVEL) FAIL("%s at IRQL %u", what, g_Irql); }
static VOID Text(POBJECT_ATTRIBUTES oa, PWSTR out, SIZE_T bytes) { if (oa->ObjectName->Length + sizeof(WCHAR) > bytes) FAIL("a long name"); RtlCopyMemory(out, oa->ObjectName->Buffer, oa->ObjectName->Length); out[oa->ObjectName->Length / 2] = 0; }
NTSTATUS ZwOpenKey(PHANDLE h, ACCESS_MASK a, POBJECT_ATTRIBUTES oa) { WCHAR p[180]; UNREFERENCED_PARAMETER(a); Passive("ZwOpenKey"); Text(oa, p, sizeof(p)); if (!KeyThere(p)) return STATUS_OBJECT_NAME_NOT_FOUND; *h = Open(1, p, NULL); return STATUS_SUCCESS; }
NTSTATUS ZwCreateKey(PHANDLE h, ACCESS_MASK a, POBJECT_ATTRIBUTES oa, ULONG t, PUNICODE_STRING c, ULONG o, PULONG how)
{
    WCHAR p[180]; BOOLEAN was; UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(t); UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(o);
    Passive("ZwCreateKey"); Text(oa, p, sizeof(p)); was = KeyThere(p); FkRegKey(p);
    if (how != NULL) *how = was ? REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY;
    *h = Open(1, p, NULL); return STATUS_SUCCESS;
}
NTSTATUS ZwQueryValueKey(HANDLE h, PUNICODE_STRING n, KEY_VALUE_INFORMATION_CLASS c, PVOID info, ULONG room, PULONG len)
{
    VALUE *v = Val(Hd(h, 1)->Path, n->Buffer, FALSE); PKEY_VALUE_PARTIAL_INFORMATION p = (PKEY_VALUE_PARTIAL_INFORMATION)info; ULONG head = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data);
    Passive("ZwQueryValueKey"); if (c != KeyValuePartialInformation) FAIL("another class of registry data");
    if (v == NULL) return STATUS_OBJECT_NAME_NOT_FOUND;
    *len = head + v->Bytes; if (room < head) return STATUS_BUFFER_TOO_SMALL;
    p->TitleIndex = 0; p->Type = v->Type; p->DataLength = v->Bytes; if (room < *len) return STATUS_BUFFER_OVERFLOW;
    RtlCopyMemory(p->Data, v->Data, v->Bytes); return STATUS_SUCCESS;
}
PCWSTR g_FkRegStuck;
ULONG g_FkStageFails;
NTSTATUS ZwSetValueKey(HANDLE h, PUNICODE_STRING n, ULONG t, ULONG type, PVOID d, ULONG b) { UNREFERENCED_PARAMETER(t); Passive("ZwSetValueKey"); if (g_FkRegStuck != NULL && wcscmp(g_FkRegStuck, n->Buffer) == 0) return STATUS_ACCESS_DENIED; if (g_FkStageFails != 0 && wcscmp(n->Buffer, L"Stage") == 0 && b == 4 && *(ULONG *)d == g_FkStageFails) return STATUS_UNSUCCESSFUL; Put(Hd(h, 1)->Path, n->Buffer, type, d, b); return STATUS_SUCCESS; }
NTSTATUS ZwFlushKey(HANDLE h) { Passive("ZwFlushKey"); (VOID)Hd(h, 1); return STATUS_SUCCESS; }
NTSTATUS ZwClose(HANDLE h) { Passive("ZwClose"); if ((HAND *)h >= g_Hand && (HAND *)h < g_Hand + RTL_NUMBER_OF(g_Hand)) { if (((HAND *)h)->Kind == 0) FAIL("closed twice"); ((HAND *)h)->Kind = 0; } return STATUS_SUCCESS; }
NTSTATUS ZwCreateFile(PHANDLE h, ACCESS_MASK a, POBJECT_ATTRIBUTES oa, PIO_STATUS_BLOCK io, PLARGE_INTEGER s, ULONG at, ULONG sh, ULONG disp, ULONG op, PVOID ea, ULONG el)
{
    WCHAR p[180]; ULONG i;
    UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(s); UNREFERENCED_PARAMETER(at); UNREFERENCED_PARAMETER(sh); UNREFERENCED_PARAMETER(op); UNREFERENCED_PARAMETER(ea); UNREFERENCED_PARAMETER(el);
    Passive("ZwCreateFile"); Text(oa, p, sizeof(p));
    for (i = 0; i < RTL_NUMBER_OF(g_File); i++) if (g_File[i].There && Same(g_File[i].Path, p)) { *h = Open(2, p, &g_File[i]); return io->Status = STATUS_SUCCESS; }
    if (disp == FILE_OPEN || disp == FILE_OVERWRITE) return io->Status = STATUS_OBJECT_NAME_NOT_FOUND;
    FkFilePut(p, NULL, 0); return ZwCreateFile(h, a, oa, io, s, at, sh, disp, op, ea, el);
}
NTSTATUS ZwReadFile(HANDLE h, HANDLE e, PIO_APC_ROUTINE r, PVOID c, PIO_STATUS_BLOCK io, PVOID to, ULONG n, PLARGE_INTEGER at, PULONG k)
{
    AFILE *f = Hd(h, 2)->File; ULONG from = at != NULL ? (ULONG)at->QuadPart : 0;
    UNREFERENCED_PARAMETER(e); UNREFERENCED_PARAMETER(r); UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(k); Passive("ZwReadFile");
    io->Information = 0; if (from >= f->Bytes) return io->Status = STATUS_END_OF_FILE;
    if (n > f->Bytes - from) n = f->Bytes - from;
    RtlCopyMemory(to, f->Data + from, n); io->Information = n; return io->Status = STATUS_SUCCESS;
}
NTSTATUS ZwWriteFile(HANDLE h, HANDLE e, PIO_APC_ROUTINE r, PVOID c, PIO_STATUS_BLOCK io, PVOID d, ULONG n, PLARGE_INTEGER at, PULONG k)
{
    AFILE *f = Hd(h, 2)->File; ULONG to = at != NULL ? (ULONG)at->QuadPart : f->Bytes;
    UNREFERENCED_PARAMETER(e); UNREFERENCED_PARAMETER(r); UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(k); Passive("ZwWriteFile");
    if (to + n > 0x800000) FAIL("a file over 8 MB");
    RtlCopyMemory(f->Data + to, d, n); if (f->Bytes < to + n) f->Bytes = to + n;
    io->Information = n; return io->Status = STATUS_SUCCESS;
}
NTSTATUS ZwFlushBuffersFile(HANDLE h, PIO_STATUS_BLOCK io) { (VOID)Hd(h, 2); return io->Status = STATUS_SUCCESS; }
NTSTATUS ZwSetInformationFile(HANDLE h, PIO_STATUS_BLOCK io, PVOID i, ULONG n, FILE_INFORMATION_CLASS c) { (VOID)Hd(h, 2); UNREFERENCED_PARAMETER(i); UNREFERENCED_PARAMETER(n); UNREFERENCED_PARAMETER(c); return io->Status = STATUS_SUCCESS; }

/* ---- things that are not there ---- */
/* named callback objects: gone with the last reference, unless they are permanent; those stay until the power off */
static struct { WCHAR Name[100]; LONG Refs; BOOLEAN There, Permanent; } g_Obj[8];
static VOID ObjCount(PVOID o, LONG d)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(g_Obj); i++) if (o == (PVOID)&g_Obj[i]) {
        if (!g_Obj[i].There || g_Obj[i].Refs <= 0) FAIL("a reference of object %ws that is not held", g_Obj[i].Name);
        g_Obj[i].Refs += d; if (g_Obj[i].Refs == 0 && !g_Obj[i].Permanent) g_Obj[i].There = FALSE;
    }
}
NTSTATUS ExCreateCallback(PCALLBACK_OBJECT *o, POBJECT_ATTRIBUTES oa, BOOLEAN create, BOOLEAN many)
{
    WCHAR p[100]; ULONG i;
    UNREFERENCED_PARAMETER(many); Passive("ExCreateCallback"); Text(oa, p, sizeof(p)); *o = NULL;
    for (i = 0; i < RTL_NUMBER_OF(g_Obj); i++) if (g_Obj[i].There && Same(g_Obj[i].Name, p)) { g_Obj[i].Refs++; *o = (PCALLBACK_OBJECT)&g_Obj[i]; return STATUS_SUCCESS; }
    if (!create) return STATUS_OBJECT_NAME_NOT_FOUND;
    for (i = 0; i < RTL_NUMBER_OF(g_Obj); i++) if (!g_Obj[i].There) {
        Copy(g_Obj[i].Name, sizeof(g_Obj[i].Name), p); g_Obj[i].There = TRUE; g_Obj[i].Refs = 1; g_Obj[i].Permanent = (oa->Attributes & OBJ_PERMANENT) != 0; *o = (PCALLBACK_OBJECT)&g_Obj[i]; return STATUS_SUCCESS;
    }
    FAIL("too many objects");
}
PVOID ExRegisterCallback(PCALLBACK_OBJECT o, PCALLBACK_FUNCTION f, PVOID c) { UNREFERENCED_PARAMETER(f); UNREFERENCED_PARAMETER(c); return (PVOID)o; }
VOID ExUnregisterCallback(PVOID r) { UNREFERENCED_PARAMETER(r); }
VOID ExNotifyCallback(PVOID o, PVOID a, PVOID b) { UNREFERENCED_PARAMETER(o); UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(b); }
static PPOWER_SETTING_CALLBACK g_Power; static PVOID g_PowerCtx; static GUID g_PowerGuid;
NTSTATUS PoRegisterPowerSettingCallback(PDEVICE_OBJECT d, LPCGUID g, PPOWER_SETTING_CALLBACK c, PVOID x, PVOID *h) { UNREFERENCED_PARAMETER(d); g_Power = c; g_PowerCtx = x; g_PowerGuid = *g; if (h) *h = (PVOID)1; return STATUS_SUCCESS; }
VOID FkConsole(ULONG state)
{
    if (g_Power == NULL || g_PowerGuid.Data1 != 0x6FE69556) FAIL("nobody asked for the state of the console display");
    (VOID)g_Power(&g_PowerGuid, &state, sizeof(state), g_PowerCtx);
}
NTSTATUS PoUnregisterPowerSettingCallback(PVOID h) { UNREFERENCED_PARAMETER(h); return STATUS_SUCCESS; }
NTSTATUS RtlGetVersion(PRTL_OSVERSIONINFOW v) { v->dwMajorVersion = 10; v->dwMinorVersion = 0; v->dwBuildNumber = 26300; return STATUS_SUCCESS; }
NTSTATUS ZwOpenEvent(PHANDLE h, ACCESS_MASK a, POBJECT_ATTRIBUTES oa) { UNREFERENCED_PARAMETER(h); UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(oa); return STATUS_OBJECT_NAME_NOT_FOUND; }
NTSTATUS ZwCreateSection(PHANDLE h, ACCESS_MASK a, POBJECT_ATTRIBUTES oa, PLARGE_INTEGER s, ULONG p, ULONG at, HANDLE f) { UNREFERENCED_PARAMETER(h); UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(oa); UNREFERENCED_PARAMETER(s); UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(at); UNREFERENCED_PARAMETER(f); return STATUS_INSUFFICIENT_RESOURCES; }
NTSTATUS MmMapViewInSystemSpace(PVOID s, PVOID *b, PSIZE_T n) { UNREFERENCED_PARAMETER(s); UNREFERENCED_PARAMETER(b); UNREFERENCED_PARAMETER(n); return STATUS_INSUFFICIENT_RESOURCES; }
NTSTATUS MmUnmapViewInSystemSpace(PVOID b) { UNREFERENCED_PARAMETER(b); return STATUS_SUCCESS; }
NTSTATUS ZwAllocateVirtualMemory(HANDLE p, PVOID *b, ULONG_PTR z, PSIZE_T n, ULONG t, ULONG pr) { UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(z); UNREFERENCED_PARAMETER(t); UNREFERENCED_PARAMETER(pr); *b = Take(*n, kUser); return STATUS_SUCCESS; }
NTSTATUS IoGetDeviceObjectPointer(PUNICODE_STRING n, ACCESS_MASK a, PFILE_OBJECT *f, PDEVICE_OBJECT *d) { UNREFERENCED_PARAMETER(n); UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(f); UNREFERENCED_PARAMETER(d); return STATUS_OBJECT_NAME_NOT_FOUND; }
PIRP IoBuildDeviceIoControlRequest(ULONG c, PDEVICE_OBJECT d, PVOID i, ULONG in, PVOID o, ULONG on, BOOLEAN x, PKEVENT e, PIO_STATUS_BLOCK io) { UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(d); UNREFERENCED_PARAMETER(i); UNREFERENCED_PARAMETER(in); UNREFERENCED_PARAMETER(o); UNREFERENCED_PARAMETER(on); UNREFERENCED_PARAMETER(x); UNREFERENCED_PARAMETER(e); UNREFERENCED_PARAMETER(io); return NULL; }
NTSTATUS IofCallDriver(PDEVICE_OBJECT d, PIRP i) { UNREFERENCED_PARAMETER(d); UNREFERENCED_PARAMETER(i); FAIL("a call of another driver"); }
NTSTATUS ZwLoadDriver(PUNICODE_STRING n) { UNREFERENCED_PARAMETER(n); FAIL("ZwLoadDriver"); }
NTSTATUS ZwUnloadDriver(PUNICODE_STRING n) { UNREFERENCED_PARAMETER(n); FAIL("ZwUnloadDriver"); }

/* the two sections with the data of the driver (fk_shim.h), as they were before its first instruction */
static struct { PUCHAR At, Copy; ULONG Bytes; } g_Sect[2];
VOID FkFresh(VOID)
{
    PUCHAR base = (PUCHAR)GetModuleHandleA(NULL), nt = base + *(ULONG *)(base + 0x3C), s = nt + 24 + *(USHORT *)(nt + 20); ULONG i, k, n = *(USHORT *)(nt + 6);
    if (g_Sect[0].At != NULL) { for (k = 0; k < 2; k++) RtlCopyMemory(g_Sect[k].At, g_Sect[k].Copy, g_Sect[k].Bytes); return; }
    for (i = 0; i < n; i++, s += 40) for (k = 0; k < 2; k++) if (memcmp(s, k ? ".drvb\0\0" : ".drvd\0\0", 8) == 0) {
        g_Sect[k].At = base + *(ULONG *)(s + 12); g_Sect[k].Bytes = *(ULONG *)(s + 8); g_Sect[k].Copy = (PUCHAR)VirtualAlloc(NULL, g_Sect[k].Bytes, FK_RESERVE | 0x1000u, PAGE_READWRITE);
        if (g_Sect[k].Copy == NULL) FAIL("no memory"); RtlCopyMemory(g_Sect[k].Copy, g_Sect[k].At, g_Sect[k].Bytes);
    }
    if (g_Sect[0].Bytes < 1000 || g_Sect[1].Bytes < 10000) FAIL("the data of the driver is not in its sections: %u and %u bytes", g_Sect[0].Bytes, g_Sect[1].Bytes);
}
VOID FkBoot(VOID)
{
    g_Arena = (PUCHAR)VirtualAlloc(NULL, ARENA_SIZE, FK_RESERVE, PAGE_NOACCESS);
    if (g_Arena == NULL) ExitProcess(2);
    g_Me->There = TRUE; g_Me->Idle = ~0ull; g_Me->Process = (PEPROCESS)g_SystemProcess; (VOID)RtlStringCbCopyA(g_Me->Name, sizeof(g_Me->Name), "test");
    g_Me->Fiber = ConvertThreadToFiber(NULL);
    (VOID)AddVectoredExceptionHandler(1, Crash); g_MainId = GetCurrentThreadId(); (VOID)CreateThread(NULL, 0, Watchdog, NULL, 0, NULL);
    FkFresh(); HmBoot(); UNREFERENCED_PARAMETER(g_Probe); UNREFERENCED_PARAMETER(g_ThreadTypePointer);
}

/* the load of the processors, for the frequency thread (it is off; a mutant switches it on): all eight are busy */
NTSTATUS NTAPI ZwQuerySystemInformation(ULONG what, PVOID out, ULONG room, PULONG got)
{
    ULONG i;
    if (what != 8 || room < 8 * 48) FAIL("system information %u, %u bytes", what, room);
    RtlZeroMemory(out, room); for (i = 0; i < 8; i++) ((LONGLONG *)((PUCHAR)out + 48 * i))[2] = (LONGLONG)g_Now;     /* UserTime */
    if (got) *got = room; return STATUS_SUCCESS;
}
