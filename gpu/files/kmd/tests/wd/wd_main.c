/* wd_main.c - tests of the whole driver: its real sources from DriverEntry on, over a small kernel (fk_kernel.c), a small dxgkrnl (fk_dxgk.c)
 * and an Adreno 650 of registers (fk_hw.c).  One case is one process:  wd.exe CASE [N [M]]
 * Exit code 0 pass, 1 a check failed, 3 the driver crashed, 10 this case has no step N. */
#include "adreno740.h"
#include "pipa_policy.h"
#include "msm_validate.h"
#include "eng_blt_fast.h"
#ifdef WD_BASE          /* a driver from before the lines, for "same": only the case trace is run */
#define HwPipaStepDown() FALSE
#define HwPipaLevelStep(l) FALSE
#endif
#define SERVICE L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Adreno650"
#define PARAMS SERVICE L"\\Parameters"
__declspec(dllimport) PSTR __stdcall GetCommandLineA(VOID);
__declspec(dllimport) DECLSPEC_NORETURN VOID __stdcall ExitProcess(ULONG);
NTSTATUS DriverEntry(PDRIVER_OBJECT, PUNICODE_STRING);
VOID FkDispHz(PLONG Target, PUINT Panel); VOID FkCopyRow(PUCHAR Dst, const UCHAR *Src, SIZE_T Bytes);

static DRIVER_OBJECT g_Driver; static PVOID g_Ctx; static ULONG g_N, g_M;
static ULONG Param(PCWSTR name) { return FkRegGet(PARAMS, name, 0xDEADu); }
static NTSTATUS Load(VOID)
{
    static UNICODE_STRING path = RTL_CONSTANT_STRING(SERVICE);
    FkRegText(SERVICE, L"ImagePath", L"\\SystemRoot\\System32\\drivers\\Adreno650.sys"); FkRegSet(SERVICE, L"Start", 3);
    FkRegKey(L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion");
    if (Param(L"Armed") == 0xDEADu) FkRegSet(PARAMS, L"Armed", PIPA_ARMED);
    if (Param(L"Aperture") == 0xDEADu) FkRegSet(PARAMS, L"Aperture", PIPA_APERTURE_OK);
    FkFirmware();
    g_FkPost.Width = 1800; g_FkPost.Height = 2880; g_FkPost.Pitch = 7200; g_FkPost.ColorFormat = D3DDDIFMT_A8R8G8B8; g_FkPost.PhysicAddress.QuadPart = 0x9C000000ll;
    return DriverEntry(&g_Driver, &path);
}
static NTSTATUS StartDevice(VOID)
{
    DXGK_START_INFO info; ULONG sources = 9, children = 9; NTSTATUS st;
    RtlZeroMemory(&info, sizeof(info));
    st = g_FkDdi.DxgkDdiStartDevice(g_Ctx, &info, &g_FkDxgk, &sources, &children);
    if (NT_SUCCESS(st) != (sources == 2 && children == 2) || (!NT_SUCCESS(st) && (sources || children))) FAIL("status %08x with %u sources, %u children", st, sources, children);
    return st;
}
static VOID Add(VOID) { CHECK(Load() == STATUS_SUCCESS && g_FkInits == 1); CHECK(g_FkDdi.DxgkDdiAddDevice((PDEVICE_OBJECT)&g_Driver, &g_Ctx) == STATUS_SUCCESS); CHECK(g_FkWriteCount == 0 && g_FkSmcCount == 0); }
static VOID Up(VOID)
{
    Add(); CHECK(StartDevice() == STATUS_SUCCESS);
    CHECK(HwReady() && !HwWedged() && !g_HmSecure && Param(L"DeadWhy") == 0);
    CHECK(FkRegGet(SERVICE, L"Start", 9) == 4 && Param(L"Armed") == 0 && Param(L"Aperture") == 0);
}
static ULONG Submit(VOID)
{
    static const ULONGLONG iova[1] = { 0x100000000ull }; static const ULONG dw[1] = { 16 }; ULONG f = 0; NTSTATUS st = HwSubmitPrio(0, iova, dw, 1, &f);
    if (st != STATUS_SUCCESS || f == 0) FAIL("submit: %08x, fence %u", st, f);
    return f;
}
/* Nothing goes to the hardware from here on, whatever is asked of the driver */
static ULONG g_W, g_S;
static VOID Mark(VOID) { g_W = g_FkWriteCount; g_S = g_FkSmcCount; }
static VOID Quiet(PCSTR when)
{
    if (g_FkWriteCount != g_W) FAIL("%s: %u writes, the first 0x%llx to 0x%llx by %s", when, g_FkWriteCount - g_W, g_FkWrites[g_W].Value, g_FkWrites[g_W].Pa, g_FkWrites[g_W].Thread);
    if (g_FkSmcCount != g_S) FAIL("%s: call %llx to TrustZone", when, g_FkSmc[g_S].Regs[0]);
    if (HwReady()) FAIL("%s: the GPU is ready again", when);
}
static PVOID g_Dev;                     /* a device of a program, with an address space of its own: that outlives the stop, the one of the driver does not */
static VOID EscapeSubmit(ULONG handle, ULONG works)        /* works 1: it has to; 0: it must not; 2: either; 3: it has to, it writes to the memory, and nobody waits for it */
{
    static DECLSPEC_ALIGN(8) struct topazgpu_escape e; struct drm_msm_gem_submit *s = (struct drm_msm_gem_submit *)e.data; struct drm_msm_gem_submit_bo bo = { works == 3 ? MSM_SUBMIT_BO_WRITE : MSM_SUBMIT_BO_READ, handle, 0 };
    struct drm_msm_gem_submit_cmd cmd; NTSTATUS st;
    RtlZeroMemory(&e, sizeof(e)); RtlZeroMemory(&cmd, sizeof(cmd)); cmd.type = MSM_SUBMIT_CMD_BUF; cmd.size = 64;
    e.magic = TOPAZGPU_ESC_MAGIC; e.nr = DRM_COMMAND_BASE + DRM_MSM_GEM_SUBMIT; e.size = sizeof(*s);
    s->flags = MSM_PIPE_3D0; s->nr_bos = s->nr_cmds = 1; s->bos = (ULONG_PTR)&bo; s->cmds = (ULONG_PTR)&cmd; s->fence_fd = -1;
    st = MsmEscape(&e, g_Dev);
    if (works == 2) return;
    if ((NT_SUCCESS(st) && e.ret == 0) != (works != 0)) FAIL("submit through the escape on a %s GPU: %08x, %d, fence %u", works ? "healthy" : "dead", st, e.ret, s->fence);
    if (works == 3) { CHECK(s->fence != 0 && (g_HmCpHangs == FALSE || !HwIsFenceDonePublic(s->fence))); return; }
    if (works) CHECK(s->fence != 0 && HwWaitFenceEx(s->fence, 1000, TRUE));
}
static VOID Poke(ULONG handle)          /* everything that could bring the GPU back */
{
    static const ULONGLONG iova[1] = { 0x100000000ull }; static const ULONG dw[1] = { 16 }; ULONG f = 0, last = HwLastSubmittedFence(); DXGKARG_RESETENGINE re; DXGKARG_QUERYENGINESTATUS es; ULONGLONG t; ULONG i;
    RtlZeroMemory(&re, sizeof(re)); RtlZeroMemory(&es, sizeof(es));
    Mark();
    CHECK(!HwRecover()); Quiet("HwRecover again");
    (VOID)g_FkDdi.DxgkDdiRestartFromTimeout(g_Ctx); Quiet("RestartFromTimeout");
    (VOID)g_FkDdi.DxgkDdiResetFromTimeout(g_Ctx); Quiet("ResetFromTimeout");
    (VOID)g_FkDdi.DxgkDdiRestartFromTimeout(g_Ctx); Quiet("RestartFromTimeout after the reset");
    (VOID)g_FkDdi.DxgkDdiResetEngine(g_Ctx, &re); Quiet("ResetEngine");
    HwPipaKill(PipaDeadHot); Quiet("HwPipaKill");
    CHECK(!HwStart()); Quiet("HwStart");
    if (NT_SUCCESS(HwSubmitPrio(0, iova, dw, 1, &f))) FAIL("a dead GPU took a submit"); Quiet("submit");
    if (handle != 0) { EscapeSubmit(handle, FALSE); Quiet("submit through the escape"); }
    t = FkNow(); CHECK(!HwWaitFenceEx(last + 1, 5000, TRUE)); if (FkNow() - t > 100000) FAIL("a wait on the dead GPU took %llu ms", (FkNow() - t) / 10000); Quiet("wait");
    CHECK(HwReadTsens() == 0); Quiet("HwReadTsens");
    (VOID)g_FkDdi.DxgkDdiQueryEngineStatus(g_Ctx, &es); CHECK(es.EngineStatus.Responsive == 0);
    for (i = 0; i < 4; i++) { (VOID)HwSetPowerFState(i); FkSleep(20); } Quiet("F states");
    FkSleep(5000); Quiet("5 s later");
    CHECK(HwWedged());
}

/* ---- the cases ---- */
static const ULONG kProtect[40] = {     /* a650_protect_regs of Linux 6.12, and before its last entry one more: 0x1C800, 0x1FFF closed */
#define RO(b, n) (((ULONG)(n) << 18) | (b))
#define NO(b, n) (1u << 31 | ((ULONG)(n) << 18) | (b))
    RO(0x00000, 0x04ff), RO(0x00501, 0x0005), RO(0x0050b, 0x02f4), NO(0x0050e, 0), NO(0x00510, 0), NO(0x00534, 0), NO(0x00800, 0x82), NO(0x008a0, 8), NO(0x008ab, 0x24), RO(0x008de, 0xae),
    NO(0x00900, 0x4d), NO(0x0098d, 0x272), NO(0x00e00, 1), NO(0x00e03, 0xc), NO(0x03c00, 0xc3), RO(0x03cc4, 0x1fff), NO(0x08630, 0x1cf), NO(0x08e00, 0), NO(0x08e08, 0), NO(0x08e50, 0x1f),
    NO(0x08e80, 0x27f), NO(0x09624, 0x1db), NO(0x09e60, 0x11), NO(0x09e78, 0x187), NO(0x0a630, 0x1cf), NO(0x0ae02, 0), NO(0x0ae50, 0x32f), NO(0x0b604, 0), NO(0x0b608, 7), NO(0x0be02, 1),
    NO(0x0be20, 0x17df), NO(0x0f000, 0xbff), RO(0x0fc00, 0x1fff), NO(0x18400, 0x1fff), NO(0x1a800, 0x1fff), NO(0x1c800, 0x1fff), NO(0x1f400, 0x443), RO(0x1f844, 0x7b), NO(0x1f887, 0x1b), NO(0x1f8c0, 0) };
static VOID CaseProtect(VOID)
{
    ULONG i, first = ~0u, run = ~0u;
    Up();
    if (HmPeek(0x3D00000 + 0x84F * 4) != 0xB) FAIL("CP_PROTECT_CNTL is 0x%X", HmPeek(0x3D00000 + 0x84F * 4));
    for (i = 0; i < 48; i++) {
        ULONG is = HmPeek(0x3D00000 + (0x850 + i) * 4), want = i < 39 ? kProtect[i] : i == 47 ? kProtect[39] : 0;
        if (is != want) FAIL("CP_PROTECT slot %u is 0x%08X, not 0x%08X", i, is, want);
    }
    for (i = 0; i < g_FkWriteCount; i++) { if (first == ~0u && g_FkWrites[i].Pa == 0x3D00000 + 0x84F * 4) first = i; if (run == ~0u && g_FkWrites[i].Pa == 0x3D00000 + 0x808 * 4 && g_FkWrites[i].Value == 1) run = i; }
    CHECK(first < run && run != ~0u);
    for (i = run; i < g_FkWriteCount; i++) if (g_FkWrites[i].Pa >= 0x3D00000 + 0x84F * 4 && g_FkWrites[i].Pa < 0x3D00000 + 0x880 * 4) FAIL("CP_PROTECT is written while the CP runs");
}
static VOID CaseStart(VOID)             /* fk_hw.c stops at once at a write of 0xF000-0xFBFF or of an interrupt mask that is not 0, by MMIO and by the ring */
{
    ULONG i, f = 0;
    Up(); CHECK(g_HmWrites38 >= 1 && HmPeek(0x3D00000 + 0x38 * 4) == 0);
    for (i = 0; i < 700; i++) f = Submit();            /* the ring turns round */
    CHECK(HwWaitFenceEx(f, 1000, TRUE)); CHECK(HwIsFenceDonePublic(f));
    FkSleep(3000); CHECK(HwReady() && Param(L"DeadWhy") == 0 && Param(L"TempNow") == 410);
    CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); CHECK(!HwReady());
    Mark(); CHECK(!HwStart()); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("a second start");
    CHECK(g_FkDdi.DxgkDdiRemoveDevice(g_Ctx) == STATUS_SUCCESS); g_FkDdi.DxgkDdiUnload(); Quiet("unload");
    CHECK(g_FkContiguous == 0);
    FkPrint("  %u writes, %u calls to TrustZone, %u messages to the GMU, %u fences\n", g_FkWriteCount, g_FkSmcCount, g_FkHfiCount, g_HmFences);
}
static VOID CaseGate(VOID)
{
    if (g_N >= 3) ExitProcess(10);
    if (g_N == 0) FkRegSet(PARAMS, L"Armed", 0);
    if (g_N == 1) FkRegKey(SERVICE L"\\GpuStartedThisBoot");
    if (g_N == 2) FkRegSet(PARAMS, L"Aperture", 0);
    if (g_N < 2) { CHECK(Load() != STATUS_SUCCESS && g_FkInits == 0); } else { Add(); CHECK(StartDevice() != STATUS_SUCCESS && Param(L"DeadWhy") == PipaDeadNotAllowed); }
    CHECK(g_FkWriteCount == 0 && g_FkSmcCount == 0 && FkRegGet(SERVICE, L"Start", 9) == 4);
}
static VOID Program(VOID)
{
    DXGKARG_CREATEPROCESS cp; DXGKARG_CREATEDEVICE cd;
    Up(); RtlZeroMemory(&cp, sizeof(cp)); CHECK(g_FkDdi.DxgkDdiCreateProcess(g_Ctx, &cp) == STATUS_SUCCESS); RtlZeroMemory(&cd, sizeof(cd)); cd.hKmdProcess = cp.hKmdProcess; CHECK(g_FkDdi.DxgkDdiCreateDevice(g_Ctx, &cd) == STATUS_SUCCESS); g_Dev = cd.hDevice;
}
static VOID CaseHang(VOID)
{
    A740_BO *bo; ULONG f; ULONGLONG t;
    Program(); bo = MsmBoCreate(0x10000); CHECK(bo != NULL); f = Submit(); CHECK(HwWaitFenceEx(f, 1000, TRUE)); EscapeSubmit(bo->Handle, TRUE);
    g_HmCpHangs = TRUE; f = Submit(); t = FkNow();
    CHECK(!HwWaitFenceEx(f, 100, TRUE)); if (FkNow() - t > 50000000) FAIL("the wait took %llu ms", (FkNow() - t) / 10000);
    CHECK(!HwReady() && HwWedged()); CHECK(Param(L"DeadWhy") == PipaDeadHang && Param(L"GpuState") == PipaGpuDead);
    if (g_M == 1) g_HmCpHangs = FALSE;                  /* the CP would work again: still no */
    Poke(bo->Handle);
    CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); Quiet("StopDevice"); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("StartDevice again");
}
static VOID CaseReset(VOID)             /* TDR of a GPU that is alive for all that the driver knows */
{
    Up(); g_HmCpHangs = TRUE; (VOID)Submit();
    if (g_N >= 3) ExitProcess(10);
    if (g_N == 0) (VOID)g_FkDdi.DxgkDdiResetFromTimeout(g_Ctx);
    if (g_N == 1) HwPipaKill(PipaDeadHot);
    if (g_N == 2) { HmPoke(0x3DA8058, 0x402); FkSleep(3000); }           /* a fault of the GPU's bank, seen by the watch */
    CHECK(!HwReady() && HwWedged() && Param(L"DeadWhy") == (g_N == 1 ? PipaDeadHot : PipaDeadHang)); g_HmCpHangs = FALSE; Poke(0);
}
static VOID CaseFirst(VOID)             /* HwRecover before the first start: then there is none */
{
    if (g_N >= 3) ExitProcess(10);
    Add(); MsmEnsureStarted(); Mark();
    if (g_N == 0) CHECK(!HwRecover());
    if (g_N == 1) (VOID)g_FkDdi.DxgkDdiRestartFromTimeout(g_Ctx);
    if (g_N == 2) HwPipaKill(PipaDeadHang);
    Quiet("before the first start"); CHECK(Param(L"DeadWhy") == PipaDeadHang);
    CHECK(StartDevice() != STATUS_SUCCESS); Quiet("the first start after HwRecover"); Poke(0);
}
/* stop while a thread reads: at its N-th read of a register thread K stops the GPU, as far as it gets; M bit 0: StopDevice instead of a kill,
 * bit 1: the reader is held up for 3 s, so that every waiting time of the stop runs out */
static PVOID g_Reader, g_Killer; static ULONG g_Reads, g_Fence; static BOOLEAN g_ReadsTemp, g_Warm, g_Level, g_In; static ULONG g_Submits, g_WritesAtEnd;
static BOOLEAN g_Heals; static ULONGLONG g_KillAt, g_WaitAt;
static VOID Killer(PVOID c) { UNREFERENCED_PARAMETER(c); g_KillAt = FkNow(); if (g_Heals) HmCpGoes(); if (g_M & 1) (VOID)g_FkDdi.DxgkDdiStopDevice(g_Ctx); else HwPipaKill(PipaDeadHot); g_WritesAtEnd = g_FkWriteCount; }
static VOID Hook(ULONGLONG pa)
{
    UNREFERENCED_PARAMETER(pa);
    if (KeGetCurrentThread() != (PKTHREAD)g_Reader || g_Killer != NULL || !g_In || ++g_Reads != g_N) return;
    g_Killer = FkThread("stopper", Killer, NULL);
    do FkYield(); while (!FkThreadBlocked(g_Killer));
    if ((g_M & 2) && KeGetCurrentIrql() < DISPATCH_LEVEL) FkSleep(3000);
}
static VOID WaitHook(VOID) { Hook(0); }
static VOID StallHook(VOID) { Hook(0); if (KeGetCurrentThread() == (PKTHREAD)g_Reader && g_Killer != NULL) FkYield(); }
static VOID Reader(PVOID c)
{
    UNREFERENCED_PARAMETER(c); g_In = TRUE; g_WaitAt = FkNow();
    if (g_Submits) EscapeSubmit(g_Submits, 2); else if (g_Level) (VOID)HwPipaLevelStep(g_M & 4 ? 1 : 5); else if (g_Warm) (VOID)HwPipaStepDown(); else if (g_ReadsTemp) (VOID)HwReadTsens(); else (VOID)HwWaitFenceEx(g_Fence, g_M & 4 ? 50 : 500, TRUE);
    g_In = FALSE;
}
static VOID Race(VOID)
{
    ULONG i;
    if (g_Submits == 0) Up();
    if (g_Submits) ; else if (g_Warm) { g_HmGmuFrom = 5; g_HmGmuDelayUs = 300; } else if (!g_ReadsTemp) { g_HmCpHangs = TRUE; g_Fence = Submit(); } else g_HmTemp[0] &= ~(1u << 21);
    if (g_Warm) { g_FkWaitHook = WaitHook; g_FkStallHook = StallHook; } else if (g_Submits) g_FkWaitHook = WaitHook; else g_FkReadHook = Hook;
    g_Reader = FkThread("reader", Reader, NULL);
    for (i = 0; i < 600 && !(FkThreadDone(g_Reader) && (g_Killer == NULL || FkThreadDone(g_Killer))); i++) FkSleep(100);
    if (g_Killer == NULL) ExitProcess(10);
    if (i == 600) FAIL("reader %s, stopper %s after a minute", FkThreadDone(g_Reader) ? "done" : "hangs", FkThreadDone(g_Killer) ? "done" : "hangs");
    if (g_FkWriteCount != g_WritesAtEnd) FAIL("%u writes after the stop was over, the first 0x%llx to 0x%llx by %s", g_FkWriteCount - g_WritesAtEnd, g_FkWrites[g_WritesAtEnd].Value, g_FkWrites[g_WritesAtEnd].Pa, g_FkWrites[g_WritesAtEnd].Thread);
    CHECK(!HwReady()); Mark(); FkSleep(3000); Quiet("after the race"); CHECK(!HwStart()); Quiet("HwStart after the race");
}
static VOID CaseRaceFence(VOID) { Race(); }
static VOID CaseRaceTemp(VOID) { g_ReadsTemp = TRUE; Race(); }
static VOID CaseRaceSubmit(VOID) { Program(); g_Submits = MsmBoCreate(0x10000)->Handle; Race(); }     /* the stop comes at the N-th wait of a program's submit */

static ULONG g_Other; static ULONGLONG g_OtherPa; static ULONG g_Seen[2];
static VOID OnlyTemp(ULONGLONG pa) { if (pa == 0xC263000 + 0xDC) g_Seen[0]++; else if (pa == 0xC265000 + 0xC0) g_Seen[1]++; else if (g_Other++ == 0) g_OtherPa = pa; }
static VOID CaseSensor(VOID)            /* before the start both sensors are looked at; hot or blind: no other register, no call, no start */
{
    static const struct { ULONG T[2], Why; } k[] = {
        { { 1u << 21 | 850, 1u << 21 | 400 }, PipaDeadHot }, { { 1u << 21 | 400, 1u << 21 | 850 }, PipaDeadHot }, { { 1u << 21 | 1100, 1u << 21 | 1100 }, PipaDeadHot },
        { { 400, 1u << 21 | 400 }, PipaDeadBlind }, { { 1u << 21 | 400, 400 }, PipaDeadBlind }, { { 0, 0 }, PipaDeadBlind }, { { 1u << 21 | 1600, 1u << 21 | 400 }, PipaDeadBlind },
        { { 1u << 21 | 849, 1u << 21 | 849 }, 0 }, { { 1u << 21 | 250, 1u << 21 | 300 }, 0 } };
    if (g_N >= RTL_NUMBER_OF(k)) ExitProcess(10);
    g_HmTemp[0] = k[g_N].T[0]; g_HmTemp[1] = k[g_N].T[1]; Add();
    if (k[g_N].Why == 0) { CHECK(StartDevice() == STATUS_SUCCESS && HwReady()); return; }
    g_FkReadHook = OnlyTemp; CHECK(StartDevice() != STATUS_SUCCESS);
    if (g_Other != 0) FAIL("register 0x%llx was read", g_OtherPa);
    CHECK(g_Seen[0] != 0); CHECK(g_FkWriteCount == 0 && g_FkSmcCount == 0); CHECK(!HwReady());
    if (Param(L"DeadWhy") != k[g_N].Why) FAIL("DeadWhy is %u, not %u", Param(L"DeadWhy"), k[g_N].Why);
}
static VOID CaseOnes(VOID)              /* 0: both sensors read as all ones (nobody answers) before the start; 1: from some time on while the GPU runs */
{
    if (g_N >= 2) ExitProcess(10);
    if (g_N == 0) {
        g_HmTemp[0] = g_HmTemp[1] = ~0u; Add(); if (NT_SUCCESS(StartDevice())) FAIL("the GPU starts with sensors that read 0xFFFFFFFF, TempNow %d", (int)Param(L"TempNow"));
        CHECK(g_FkWriteCount == 0 && g_FkSmcCount == 0 && !HwReady() && Param(L"DeadWhy") == PipaDeadBlind); return;
    }
    Up(); FkSleep(3000); g_HmTemp[0] = g_HmTemp[1] = ~0u; FkSleep(6000); if (HwReady()) FAIL("6 s with sensors that read 0xFFFFFFFF and the GPU still runs, TempNow %d", (int)Param(L"TempNow"));
}
static VOID CaseWatch(VOID)             /* while the GPU runs: hot, or three looks without a value stop it for good; less than that does not */
{
    static const struct { ULONG T[2], Ms, Why; } k[] = { { { 1u << 21 | 850, 1u << 21 | 400 }, 1500, PipaDeadHot }, { { 1u << 21 | 400, 1u << 21 | 850 }, 1500, PipaDeadHot }, { { 400, 1u << 21 | 400 }, 3500, PipaDeadBlind },
        { { 1u << 21 | 400, 400 }, 3500, PipaDeadBlind }, { { 1u << 21 | 849, 1u << 21 | 849 }, 20000, 0 }, { { 400, 400 }, 1900, 0 } };
    if (g_N >= RTL_NUMBER_OF(k)) ExitProcess(10);
    Up(); FkSleep(2500); g_HmTemp[0] = k[g_N].T[0]; g_HmTemp[1] = k[g_N].T[1]; FkSleep(k[g_N].Ms);
    if (HwReady() != (k[g_N].Why == 0) || Param(L"DeadWhy") != k[g_N].Why) FAIL("HwReady %u, DeadWhy %u, not %u", HwReady(), Param(L"DeadWhy"), k[g_N].Why);
    g_HmTemp[0] = g_HmTemp[1] = 1u << 21 | 300; FkSleep(3000); CHECK(HwReady() == (k[g_N].Why == 0)); if (k[g_N].Why) { Mark(); Poke(0); }
}
static VOID CaseAgain(VOID)             /* "GPU off until the power off": refused for heat (N = 0) or blindness (1), then cool, and Windows starts the device again */
{
    NTSTATUS st; ULONG w;
    if (g_N >= 2) ExitProcess(10);
    g_HmTemp[0] = g_N ? 400 : 1u << 21 | 850; Add(); CHECK(StartDevice() != STATUS_SUCCESS); CHECK(g_FkWriteCount == 0 && g_FkSmcCount == 0);
    CHECK(Param(L"DeadWhy") == (g_N ? PipaDeadBlind : PipaDeadHot) && Param(L"GpuState") == PipaGpuDead);
    g_HmTemp[0] = g_HmTemp[1] = 1u << 21 | 300; st = StartDevice(); w = g_FkWriteCount; FkSleep(3000);
    if (NT_SUCCESS(st) || w) FAIL("the second StartDevice gives %08x after %u register writes and %u calls; HwReady %u, in the registry GpuState %u DeadWhy %u ShowOk %u Stage 0x%x", st, w, g_FkSmcCount, HwReady(), Param(L"GpuState"), Param(L"DeadWhy"), Param(L"ShowOk"), Param(L"Stage"));
}
static VOID CaseReload(VOID)            /* the driver goes, permission is given again and it is loaded again, all without a power off: no GPU, and the record of before stays */
{
    ULONG why;
    if (g_N >= 6) ExitProcess(10);
    if (g_N <= 1) { g_HmTemp[0] = g_N ? 400 : 1u << 21 | 850; Add(); CHECK(StartDevice() != STATUS_SUCCESS); why = g_N ? PipaDeadBlind : PipaDeadHot; }
    else if (g_N == 2) { Up(); HwPipaKill(PipaDeadHang); (VOID)g_FkDdi.DxgkDdiStopDevice(g_Ctx); why = PipaDeadHang; }
    else if (g_N == 3) { Up(); (VOID)g_FkDdi.DxgkDdiStopDevice(g_Ctx); why = 0; }                       /* a good start used up the one of this power on */
    else if (g_N == 4) { Add(); MsmEnsureStarted(); CHECK(!HwRecover()); why = PipaDeadHang; }          /* dead before the first start */
    else { FkRegSet(PARAMS, L"Aperture", 0); Add(); CHECK(StartDevice() != STATUS_SUCCESS); why = PipaDeadNotAllowed; }
    (VOID)g_FkDdi.DxgkDdiRemoveDevice(g_Ctx); g_FkDdi.DxgkDdiUnload(); FkFresh(); g_HmTemp[0] = 1u << 21 | 400;
    FkRegSet(PARAMS, L"Armed", PIPA_ARMED); FkRegSet(PARAMS, L"Aperture", PIPA_APERTURE_OK); Mark();
    if (Load() == STATUS_SUCCESS) FAIL("the driver loads again, LoadStatus %u", Param(L"LoadStatus")); Quiet("the second load");
    if (Param(L"LoadStatus") != (why ? PipaLoadDead : PipaLoadSecond) || Param(L"DeadWhy") != why || (why && Param(L"GpuState") != PipaGpuDead)) FAIL("LoadStatus %u, DeadWhy %u (it was %u), GpuState %u", Param(L"LoadStatus"), Param(L"DeadWhy"), why, Param(L"GpuState"));
    CHECK(FkRegGet(SERVICE, L"Start", 9) == 4);
}
static const struct { ULONGLONG From, To; PCSTR Name; } kStuck[] = { { 0x100000, 0x180000, "GCC" }, { 0x3D90000, 0x3D99000, "GPUCC" }, { 0x3D6A000, 0x3D90000, "GMU" }, { 0x3DA0000, 0x3DC0000, "SMMU" }, { 0x3DE0000, 0x3DF0000, "RSCC" }, { 0x3D00000, 0x3D40000, "GPU" },
    { 0x3D00000 + 0x84F * 4, 0x3D00000 + 0x84F * 4 + 4, "CP_PROTECT_CNTL" }, { 0x3DA8000, 0x3DA8004, "SMMU bank 0 control" } };
static VOID Stuck(VOID) { if (g_N >= 2 * RTL_NUMBER_OF(kStuck)) ExitProcess(10); g_HmStuckFrom = kStuck[g_N / 2].From; g_HmStuckTo = kStuck[g_N / 2].To; g_HmStuckValue = g_N & 1 ? ~0u : 0; }
static VOID CaseStuck(VOID)             /* a block that answers with 0 (N even) or all ones (odd) to every read: no GPU start */
{
    Stuck(); if (g_N == 8) { Up(); CHECK(Param(L"RscSeq0") == 0); return; }     /* RSCC, 0: on purpose only written down */
    Add(); if (NT_SUCCESS(StartDevice())) FAIL("the GPU starts although every register of %s reads 0x%x (secure %u, calls %u)", kStuck[g_N / 2].Name, g_HmStuckValue, g_HmSecure, g_FkSmcCount);
    CHECK(!HwReady() && Param(L"GpuState") == PipaGpuDead && Param(L"DeadWhy") != 0);
    if ((g_N == 9 || g_N == 10 || g_N == 12 || g_N == 13) && Param(L"DeadWhy") != PipaDeadPower) FAIL("DeadWhy %u", Param(L"DeadWhy"));
    if (g_N >= 14 && Param(L"DeadWhy") != PipaDeadRoute) FAIL("DeadWhy %u", Param(L"DeadWhy"));
    if (g_N >= 9 && g_FkSmcCount > 2) FAIL("%u calls to TrustZone: the zap was loaded into a GPU that does not answer", g_FkSmcCount);
    FkSleep(2000); Mark(); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("a second try");
}
static VOID CaseNoted(VOID)             /* one register of the GMU's clock or RSC reads something else: what stops, and what is only written down */
{
    static const struct { ULONG Pa, Value, Stop; PCWSTR Mark; } k[] = {
        { 0x3D8EC20, 0, 0, NULL }, { 0x3D8EC20, ~0u, 0, NULL }, { 0x3DE0404, 1, 0, NULL }, { 0x3DE0404, ~0u, 0, NULL },       /* the answer of the RSC; its "busy" */
        { 0x3DE0600, 0, 0, L"RscSeq0" }, { 0x3DE0600, 0x12345678, 0, L"RscSeq0" }, { 0x3DE0600, ~0u, 1, L"RscSeq0" },
        { 0x3D91124, 0, 0, L"GmuClkCfg" }, { 0x3D91124, 0x101, 0, L"GmuClkCfg" }, { 0x3D91124, ~0u, 1, NULL }, { 0x3D91120, 1, 1, NULL } };
    if (g_N > RTL_NUMBER_OF(k)) ExitProcess(10);
    if (g_N == RTL_NUMBER_OF(k)) {      /* all as it should be */
        Up(); if (Param(L"RscSeq0") != 0xEAAAE5A0 || (Param(L"GmuClkCfg") & 0x71F) != 0x602) FAIL("RscSeq0 %x GmuClkCfg %x", Param(L"RscSeq0"), Param(L"GmuClkCfg"));
        CHECK(HmPeek(0x3D6A000 + 0x143C4) == 1 && HmPeek(0x3D6A000 + 0x143C0) == 1 && HmPeek(0x3D6A000 + 0x14730) == 1); return;
    }
    g_HmStuckFrom = k[g_N].Pa; g_HmStuckTo = g_HmStuckFrom + 4; g_HmStuckValue = k[g_N].Value;
    if (!k[g_N].Stop) Up();
    else {
        Add(); if (NT_SUCCESS(StartDevice())) FAIL("the GPU starts with 0x%x at 0x%x", k[g_N].Value, k[g_N].Pa);
        if (HwReady() || Param(L"DeadWhy") != PipaDeadPower || g_FkSmcCount > 2) FAIL("DeadWhy %u, %u calls", Param(L"DeadWhy"), g_FkSmcCount);
        Mark(); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("a second try");
    }
    if (k[g_N].Mark != NULL && Param(k[g_N].Mark) != k[g_N].Value) FAIL("the mark is 0x%x", Param(k[g_N].Mark));
}
static VOID CaseTrust(VOID)             /* the zap: always, and nothing goes on without it */
{
    static const ULONG id[5] = { 0x42000601, 0x42000C1B, 0x42000201, 0x42000202, 0x42000205 }; ULONG i;
    if (g_N >= 8) ExitProcess(10);
    if (g_N <= 1) {                     /* 1: 0xF400 reads 0 from the beginning although the GPU is in secure mode */
        if (g_N) { g_HmStuckFrom = 0x3D00000 + 0xF400 * 4; g_HmStuckTo = g_HmStuckFrom + 4; g_HmStuckValue = 0; }
        Up(); CHECK(!g_HmSecure); if (g_FkSmcCount != 5) FAIL("%u calls to TrustZone", g_FkSmcCount); for (i = 0; i < 5; i++) CHECK((ULONG)g_FkSmc[i].Regs[0] == id[i]); return;
    }
    if (g_N <= 6) g_HmSmcNo = g_N - 1;   /* TrustZone says no to call 1..5 */
    if (g_N == 7) { g_HmStuckFrom = 0x3D00000 + 0xF400 * 4; g_HmStuckTo = g_HmStuckFrom + 4; g_HmStuckValue = 1; }          /* it stays in secure mode */
    Add(); if (NT_SUCCESS(StartDevice())) FAIL("the GPU starts, %u calls, secure %u", g_FkSmcCount, g_HmSecure);
    if (g_FkSmcCount != (g_N <= 6 ? g_HmSmcNo : 5)) FAIL("%u calls to TrustZone", g_FkSmcCount);
    if (Param(L"DeadWhy") != (g_N <= 6 ? PipaDeadSmc : PipaDeadTrust)) FAIL("DeadWhy %u", Param(L"DeadWhy"));
    CHECK(!HwReady()); Mark(); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("a second try");
}
static VOID CaseStuckRun(VOID)          /* the same from 3 s after the start on, with work for the GPU: it is stopped */
{
    ULONGLONG a, b; ULONG i, f; static const ULONGLONG iova[1] = { 0x100000000ull }; static const ULONG dw[1] = { 16 };
    static const ULONG k[] = { 6, 7, 10, 11, 12, 13, 14, 15 };  /* what the watch looks at: SMMU and GPU, and two registers of them alone */
    if (g_N >= RTL_NUMBER_OF(k)) ExitProcess(10); g_N = k[g_N];
    Up(); FkSleep(3000); Stuck(); a = g_HmStuckFrom; b = g_HmStuckTo;
    for (i = 0; i < 60 && HwReady(); i++) { (VOID)HwSubmitPrio(0, iova, dw, 1, &f); FkSleep(100); }
    if (HwReady() || Param(L"DeadWhy") == 0) FAIL("6 s with %s reading 0x%x (0x%llx-0x%llx) and the GPU counts as well", kStuck[g_N / 2].Name, g_HmStuckValue, a, b);
}
static VOID CaseVotes(VOID)
{
    ULONG i, n = 0; DXGKARG_SETSTABLEPOWERSTATE sp;
    Up(); RtlZeroMemory(&sp, sizeof(sp));
    for (i = 0; i < g_FkHfiCount; i++) if (g_FkHfi[i].Id == 30) { n++; CHECK(g_FkHfi[i].Words == 3 && g_FkHfi[i].Word[0] == 1 && g_FkHfi[i].Word[1] == 1 && g_FkHfi[i].Word[2] == 0); }
    CHECK(n == 1);
    for (i = 0; i < 200; i++) { (VOID)HwSetPowerFState(i % 5); (VOID)Submit(); FkSleep(i % 40); }
    (VOID)g_FkDdi.DxgkDdiSetStablePowerState(g_Ctx, &sp);
    for (i = 0; i < g_FkHfiCount; i++) if (g_FkHfi[i].Id == 30) CHECK(g_FkHfi[i].Word[1] == 1 && g_FkHfi[i].Word[2] == 0);     /* fk_hw.c stops at another one at once */
    CHECK(g_FkHfi[0].Id == 4 && g_FkHfi[0].Word[7] == 305000);      /* the only line above 0 that may be voted for is 305 MHz */
    CHECK(HwReady());
}
static VOID CaseRate(VOID)              /* N = 0: 60 Hz of the registry; 1: no value, so 120 */
{
    static UCHAR edid[256]; DXGK_DEVICE_DESCRIPTOR d; DXGKARG_RECOMMENDMONITORMODES rm; DXGKARG_ENUMVIDPNCOFUNCMODALITY em; DXGKARG_COMMITVIDPN cv; ULONG hz, i, n, clock, total; LONG t; UINT p;
    if (g_N >= 2) ExitProcess(10);
    hz = g_N ? 120 : 60; if (g_N == 0) FkRegSet(PARAMS, L"RefreshHz", 60);
    Up(); CHECK(Param(L"RefreshNow") == hz); FkDispHz(&t, &p); CHECK((ULONG)t == hz && p == hz);
    RtlZeroMemory(&rm, sizeof(rm)); rm.pMonitorSourceModeSetInterface = &g_FkMonitor; CHECK(g_FkDdi.DxgkDdiRecommendMonitorModes(g_Ctx, &rm) == STATUS_SUCCESS); CHECK(g_FkRateCount == 1);
    RtlZeroMemory(&em, sizeof(em)); em.hConstrainingVidPn = (D3DKMDT_HVIDPN)1; em.EnumPivotType = D3DKMDT_EPT_NOPIVOT; g_FkPinnedHz = 0; CHECK(g_FkDdi.DxgkDdiEnumVidPnCofuncModality(g_Ctx, &em) == STATUS_SUCCESS); CHECK(g_FkRateCount == 2);
    for (i = 0; i < g_FkRateCount; i++) if (g_FkRates[i] != hz) FAIL("mode %u is %u Hz", i, g_FkRates[i]);
    RtlZeroMemory(&d, sizeof(d)); d.DescriptorLength = sizeof(edid); d.DescriptorBuffer = edid; CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiQueryDeviceDescriptor(g_Ctx, 0, &d)));
    clock = (edid[54] | edid[55] << 8) * 10; total = ((edid[56] | (edid[58] >> 4) << 8) + (edid[57] | (edid[58] & 15) << 8)) * ((edid[59] | (edid[61] >> 4) << 8) + (edid[60] | (edid[61] & 15) << 8));
    if (clock * 1000ull / total + 1 < hz || clock * 1000ull / total > hz + 1) FAIL("the EDID says %u kHz for %u points: %llu Hz", clock, total, clock * 1000ull / total);
    RtlZeroMemory(&cv, sizeof(cv)); cv.hFunctionalVidPn = (D3DKMDT_HVIDPN)1;
    for (i = 0; i < 3; i++) {           /* Windows commits: the mode of this start; nothing pinned; a rate that was never offered */
        g_FkPinnedHz = i == 0 ? hz : i == 1 ? 0 : 180 - hz;
        (VOID)g_FkDdi.DxgkDdiCommitVidPn(g_Ctx, &cv); FkDispHz(&t, &p); if ((ULONG)t != hz || p != hz) FAIL("commit %u: %d Hz for the clock, %u Hz for the panel", i, t, p);
        CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiControlInterrupt(g_Ctx, DXGK_INTERRUPT_CRTC_VSYNC, TRUE))); FkSleep(200); n = g_FkVsyncs; FkSleep(2000); n = g_FkVsyncs - n;
        if (n < 2 * hz - 3 || n > 2 * hz + 3) FAIL("commit %u: %u vertical blanks in 2 s", i, n);
    }
}
static VOID CasePageTable(VOID)         /* the primary of Windows: its pages are taken away without hAllocation, then come others */
{
    static ULONGLONG pt[512]; static DXGK_PTE pte[4]; static struct topazgpu_alloc desc; DXGKARG_CREATEALLOCATION ca; DXGK_ALLOCATIONINFO ai; DXGKARG_CREATEPROCESS cp; DXGKARG_BUILDPAGINGBUFFER bp; PUCHAR page[2]; A740_ALLOCATION *al; ULONG i, round; LONG before; PVOID va;
    if (g_N >= 3) ExitProcess(10);
    Up(); RtlZeroMemory(&cp, sizeof(cp)); CHECK(g_FkDdi.DxgkDdiCreateProcess(g_Ctx, &cp) == STATUS_SUCCESS);
    desc.magic = TOPAZGPU_ALLOC_MAGIC; desc.kind = g_N == 2 ? D3DKMDT_STANDARDALLOCATION_GDISURFACE : D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE; desc.width = 64; desc.height = 64; desc.pitch = 256; desc.format = 21; desc.size = 0x4000; desc.flags = g_N == 2 ? 0 : TOPAZGPU_ALLOC_F_PRIMARY;
    RtlZeroMemory(&ca, sizeof(ca)); RtlZeroMemory(&ai, sizeof(ai)); ca.NumAllocations = 1; ca.pAllocationInfo = &ai; ca.pPrivateDriverData = &desc; ca.PrivateDriverDataSize = sizeof(desc); CHECK(g_FkDdi.DxgkDdiCreateAllocation(g_Ctx, &ca) == STATUS_SUCCESS);
    al = (A740_ALLOCATION *)ai.hAllocation; CHECK(al != NULL && al->Bo == NULL && al->PtVa == NULL); before = (LONG)(g_FkMapCount - g_FkUnmapCount);
    for (round = 0; round < 3; round++) {
        PHYSICAL_ADDRESS zero = { 0 }, high; high.QuadPart = -1;
        page[round & 1] = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(0x4000, zero, high, zero, MmCached); RtlFillMemory(page[round & 1], 0x4000, 0x11 * (round + 1));
        RtlZeroMemory(&bp, sizeof(bp)); bp.Operation = DXGK_OPERATION_UPDATE_PAGE_TABLE; bp.UpdatePageTable.PageTableAddress.CpuVirtual = pt; bp.UpdatePageTable.pPageTableEntries = pte; bp.UpdatePageTable.NumPageTableEntries = 4;
        bp.UpdatePageTable.hProcess = cp.hKmdProcess; bp.UpdatePageTable.UpdateMode = DXGK_PAGETABLEUPDATE_CPU_VIRTUAL; bp.UpdatePageTable.FirstPteVirtualAddress = 0x40000000; bp.UpdatePageTable.hAllocation = al;
        RtlZeroMemory(pte, sizeof(pte)); for (i = 0; i < 4; i++) { pte[i].Valid = 1; pte[i].PageAddress = (ULONGLONG)(MmGetPhysicalAddress(page[round & 1]).QuadPart >> 12) + i; }
        CHECK(g_FkDdi.DxgkDdiBuildPagingBuffer(g_Ctx, &bp) == STATUS_SUCCESS);
        va = al->PtVa; if (va == NULL || *(volatile UCHAR *)va != 0x11 * (round + 1)) FAIL("round %u: the driver sees the old pages", round);
        CHECK((PUCHAR)AllocPixels(al) == (PUCHAR)va); CHECK((LONG)(g_FkMapCount - g_FkUnmapCount) == before + 1);
        if (g_N == 1 && round == 0) { page[1] = page[0]; continue; }                    /* N1: other pages without an invalidation in between */
        RtlZeroMemory(pte, sizeof(pte)); bp.UpdatePageTable.hAllocation = NULL;         /* N2 */
        CHECK(g_FkDdi.DxgkDdiBuildPagingBuffer(g_Ctx, &bp) == STATUS_SUCCESS);
        if (al->PtVa != NULL || AllocPixels(al) != NULL || (LONG)(g_FkMapCount - g_FkUnmapCount) != before) FAIL("round %u: the pages are gone and the driver keeps its mapping", round);
        for (i = 0; i < 4; i++) CHECK((pt[i] & 1) == 0);
        MmFreeContiguousMemorySpecifyCache(page[round & 1], 0x4000, MmCached);         /* a late access crashes from here on */
        FkSleep(100);
    }
}

/* ---- the line of the GPU clock: Parameters\MaxGpuLevel and SpeedBin ----  the numbers are written out here again on purpose, not taken from pipa_policy.h */
#define NONE 0xDEADu
static const struct { ULONG Khz, Word; } kLine[8] = { { 0, 0 }, { 305000, 0x00400202 }, { 400000, 0x00800203 }, { 441600, 0x00900304 }, { 490000, 0x00C00305 }, { 525000, 0x00E00406 }, { 587000, 0x01000507 }, { 670000, 0x01400608 } };
static ULONG Votes(VOID) { ULONG i, n = 0; for (i = 0; i < g_FkHfiCount; i++) n += g_FkHfi[i].Id == 30; return n; }
static VOID Choose(ULONG level, ULONG bin, ULONG top) { if (level != NONE) FkRegSet(PARAMS, L"MaxGpuLevel", level); if (bin != NONE) FkRegSet(PARAMS, L"SpeedBin", bin); g_HmLineTop = top; }
static ULONG Begin(ULONG max)          /* the line a start has to begin on with this ceiling: never above 5 */
{
    ULONG s = Param(L"StartGpuLevel"); if (s == NONE || s == ~0u) return max > 5 ? 1 : max;
    return s >= 1 && s <= 5 && s <= max ? s : 1;
}
static VOID CheckLine(ULONG l)          /* what the GMU was told and asked at the start with the ceiling l */
{
    ULONG b = Begin(l);
    static const ULONG id[5] = { 4, 3, 14, 10, 30 }, words[5] = { 58, 159, 1, 0, 3 }; const ULONG *w = g_FkHfi[0].Word; ULONG i;
    CHECK(g_FkHfiCount == 5); for (i = 0; i < 5; i++) if (g_FkHfi[i].Id != id[i] || g_FkHfi[i].Words != words[i]) FAIL("message %u is number %u with %u words", i, g_FkHfi[i].Id, g_FkHfi[i].Words);
    if (w[0] != l + 1 || w[1] != 2) FAIL("the table has %u lines of the GPU, not %u, and %u of the GMU", w[0], l + 1, w[1]);
    for (i = 0; i < 16; i++) {
        ULONG vote = i == 0 || i > l ? 0 : kLine[i].Word, acd = i > l ? 0 : ~0u, khz = i > l ? 0 : kLine[i].Khz;
        if (w[2 + 3 * i] != vote || w[3 + 3 * i] != acd || w[4 + 3 * i] != khz) FAIL("row %u of the table: 0x%08x 0x%08x %u kHz, not 0x%08x 0x%08x %u", i, w[2 + 3 * i], w[3 + 3 * i], w[4 + 3 * i], vote, acd, khz);
    }
    CHECK(w[50] == 0 && w[51] == 0 && w[52] == 0x00400202 && w[53] == 200000 && w[54] == 0 && w[55] == 0 && w[56] == 0 && w[57] == 0);
    w = g_FkHfi[4].Word; if (w[0] != 1 || w[1] != b || w[2] != 0) FAIL("the vote of the start is (%u, %u, %u), not (1, %u, 0)", w[0], w[1], w[2], b);
    if (Param(L"LevelMax") != l || Param(L"LevelNow") != b || Param(L"FreqKHz") != kLine[b].Khz || Param(L"VoteGx") != kLine[l].Word) FAIL("the marks: LevelMax %u LevelNow %u FreqKHz %u VoteGx 0x%x", Param(L"LevelMax"), Param(L"LevelNow"), Param(L"FreqKHz"), Param(L"VoteGx"));
}
static VOID CheckPll(ULONG l)           /* L and ALPHA are read where a Lucid PLL has them, not the 0x805 of USER_CTL_U */
{
    static const struct { ULONG L; PCSTR Text; } k[8] = { { 0, "" }, { 15, "PLL0 mode=0xd9000005 L=0x0000000f alpha=0x0000e2aa" }, { 20, "L=0x00000014 alpha=0x0000d555" }, { 23, "L=0x00000017 alpha=0x00000000" }, { 25, "L=0x00000019 alpha=0x00008555" },
        { 27, "PLL0 mode=0xd9000005 L=0x0000001b alpha=0x00005800" }, { 30, "L=0x0000001e alpha=0x000092aa" }, { 34, "L=0x00000022 alpha=0x0000e555" } };
    if (Param(L"Pll0L") != k[l].L || Param(L"Pll1L") != 0 || !FkLogHas(k[l].Text) || !FkLogHas("PLL1 mode=0x00000000 L=0x00000000 alpha=0x00000000")) FAIL("line %u: Pll0L 0x%x, Pll1L 0x%x, or the text of the log", l, Param(L"Pll0L"), Param(L"Pll1L"));
}
static VOID CaseLines(VOID)
{
    static const struct { ULONG Level, Bin, Line; } k[] = { { NONE, NONE, 1 }, { NONE, 2, 1 }, { 1, NONE, 1 }, { 1, 2, 1 }, { 2, NONE, 2 }, { 3, NONE, 3 }, { 4, NONE, 4 }, { 5, NONE, 5 }, { 5, 2, 5 }, { 5, 0, 5 }, { 5, 3, 5 }, { 5, 9, 5 },
        { 0, 2, 1 }, { 8, 2, 1 }, { 9, 1, 1 }, { ~0u, 2, 1 }, { 0x80000005, 2, 1 }, { 525000, 2, 1 }, { 6, NONE, 1 }, { 7, NONE, 1 }, { 6, 0, 1 }, { 7, 0, 1 }, { 6, 3, 1 }, { 7, 3, 1 }, { 6, 4, 1 }, { 7, 7, 1 }, { 6, ~0u, 1 }, { 7, 0x102, 1 },
        { 6, 1, 6 }, { 6, 2, 6 }, { 7, 1, 7 }, { 7, 2, 7 } };
    ULONG i, f = 0, l;
    if (g_N >= RTL_NUMBER_OF(k) + 2) ExitProcess(10);
    if (g_N < RTL_NUMBER_OF(k)) { l = k[g_N].Line; Choose(k[g_N].Level, k[g_N].Bin, l); }
    else { l = 1; if (g_N == RTL_NUMBER_OF(k)) FkRegText(PARAMS, L"MaxGpuLevel", L"5"); else { FkRegSet(PARAMS, L"MaxGpuLevel", 7); FkRegText(PARAMS, L"SpeedBin", L"2"); } }     /* text instead of a number */
    Up(); CheckLine(l); CheckPll(Begin(l));
    FkRegSet(PARAMS, L"MaxGpuLevel", 7); FkRegSet(PARAMS, L"SpeedBin", 2);                         /* read once: a later change does nothing */
    for (i = 0; i < 50; i++) { f = Submit(); FkSleep(i); } CHECK(HwWaitFenceEx(f, 1000, TRUE));
    g_HmTemp[0] = 1u << 21 | 799; FkSleep(20000); CHECK(HwReady() && g_FkHfiCount == 5 && g_HmLine == Begin(l) && Param(L"LevelMax") == l && Param(L"FreqKHz") == kLine[Begin(l)].Khz);
    CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); CHECK(g_FkHfiCount == 5);
}
static VOID CaseWords(VOID)             /* a cmd-db with another level: no vote above what this tablet is known for; what lies above the chosen line does not matter */
{
    static const struct { ULONG Level, Rail, Index, Was, Is; BOOLEAN Starts; } k[] = { { 5, 2, 6, 224, 225, FALSE }, { 4, 2, 6, 224, 225, TRUE }, { NONE, 2, 6, 224, 225, TRUE }, { 5, 1, 4, 224, 208, FALSE }, { 3, 1, 4, 224, 208, TRUE }, { 5, 2, 3, 128, 130, FALSE },
        { NONE, 2, 3, 128, 130, TRUE }, { NONE, 2, 2, 64, 65, FALSE }, { 5, 0, 2, 64, 65, FALSE }, { 5, 2, 7, 256, 257, TRUE } };
    PUSHORT rail; if (g_N >= RTL_NUMBER_OF(k)) ExitProcess(10);
    rail = (PUSHORT)((PUCHAR)HmMemory(0x80860000, 1) + 144 + 0x1000 + 32 * k[g_N].Rail); CHECK(rail[k[g_N].Index] == k[g_N].Was); rail[k[g_N].Index] = (USHORT)k[g_N].Is;
    Choose(k[g_N].Level, 2, k[g_N].Level == NONE ? 1 : k[g_N].Level);
    if (k[g_N].Starts) { Up(); CheckLine(g_HmLineTop); return; }
    Add(); if (NT_SUCCESS(StartDevice())) FAIL("the GPU starts with a voltage word that is not of this tablet");
    CHECK(g_FkHfiCount == 0 && !HwReady() && Param(L"DeadWhy") == PipaDeadPower); Mark(); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("a second try");
}

/* ---- the step to 305 MHz at 80.0 C ----  a program submits all the time; the hook lets it work also while the driver stalls for the answer of the GMU */
static BOOLEAN g_Work; static PVOID g_Worker; static ULONG g_Worked, g_Held, g_RingAt;
static BOOLEAN g_MayStop;             /* the case stops the GPU while the program works: its submits may fail then, and it ends */
static VOID Worker(PVOID c) { UNREFERENCED_PARAMETER(c); while (g_Work) { static const ULONGLONG iova[1] = { 0x100000000ull }; static const ULONG dw[1] = { 16 }; ULONG f; if (g_MayStop && (!HwReady() || HwSubmitPrio(0, iova, dw, 1, &f) != STATUS_SUCCESS)) { CHECK(HwWedged() || !HwReady()); return; } f = Submit(); CHECK(HwWaitFenceEx(f, 3000, TRUE)); g_Worked++; FkSleep(2); } }
static ULONG RingWrites(VOID) { static ULONG i, n; for (; i < g_FkWriteCount; i++) n += g_FkWrites[i].Pa == 0x3D00000 + 0x807 * 4; return n; }
static VOID StepStall(VOID)
{
    if (!g_HmGmuBusy) { g_RingAt = ~0u; return; }
    if (g_RingAt == ~0u) g_RingAt = RingWrites();
    FkYield(); if (g_HmGmuBusy && RingWrites() != g_RingAt) FAIL("work goes to the ring while the GMU changes the line"); g_Held++;
}
static VOID WorkStart(VOID) { g_RingAt = ~0u; g_FkStallHook = StepStall; g_Work = TRUE; g_Worker = FkThread("program", Worker, NULL); FkSleep(2000); CHECK(g_Worked > 100); }
static VOID WorkGoesOn(VOID) { ULONG n = g_Worked; FkSleep(1000); if (g_Worked < n + 50) FAIL("the program got %u answers in a second", g_Worked - n); }
static VOID WorkEnd(VOID) { ULONG i; g_Work = FALSE; for (i = 0; i < 50 && !FkThreadDone(g_Worker); i++) FkSleep(100); CHECK(FkThreadDone(g_Worker)); }
#define T(x) (1u << 21 | (x))
static VOID CheckStep(ULONG level, BOOLEAN answered)
{
    const FK_HFI *m = &g_FkHfi[5];
    if (g_FkHfiCount != 6) FAIL("%u messages to the GMU after the start, not 1", g_FkHfiCount - 5);
    if (m->Id != 30 || m->Word[0] != 1 || m->Word[1] != 1 || m->Word[2] != 0) FAIL("the step is message %u (%u, %u, %u)", m->Id, m->Word[0], m->Word[1], m->Word[2]);
    if (!HwReady() || Param(L"DeadWhy") != 0 || Param(L"LevelMax") != level || Param(L"LevelNow") != (answered ? 1u : 0u) || Param(L"LevelProof") != (answered ? 2u : 0u)) FAIL("HwReady %u DeadWhy %u LevelMax %u LevelNow %u", HwReady(), Param(L"DeadWhy"), Param(L"LevelMax"), Param(L"LevelNow"));
    if (Param(L"FreqKHz") != (answered ? 305000u : 0u)) FAIL("the vote was %s, FreqKHz says %u", answered ? "answered" : "not answered", Param(L"FreqKHz"));
}
static VOID CaseWarm(VOID)
{
    static const struct { ULONG Level, T[2]; BOOLEAN Step; } k[] = { { 5, { T(800), T(400) }, TRUE }, { 5, { T(400), T(800) }, TRUE }, { 5, { T(849), T(849) }, TRUE }, { 2, { T(800), T(400) }, TRUE }, { 7, { T(800), T(400) }, TRUE },
        { 5, { T(799), T(799) }, FALSE }, { 1, { T(849), T(849) }, FALSE }, { NONE, { T(849), T(849) }, FALSE } };
    ULONG level, i;
    if (g_N >= RTL_NUMBER_OF(k) + 3) ExitProcess(10);
    if (g_N >= RTL_NUMBER_OF(k)) {
        Choose(5, 2, 5); Up(); WorkStart(); WorkEnd(); i = g_N - RTL_NUMBER_OF(k);
        if (i == 0) { g_HmTemp[0] = T(850); FkSleep(1500); CHECK(!HwReady() && Param(L"DeadWhy") == PipaDeadHot && g_FkHfiCount == 5); Mark(); Poke(0); CHECK(g_FkHfiCount == 5); }        /* at once 85.0: the stop, no step */
        if (i == 1) { g_HmTemp[0] = T(849); g_HmTemp[1] = 849; FkSleep(1900); CHECK(HwReady() && g_FkHfiCount == 5); g_HmTemp[1] = T(400); FkSleep(1100); CheckStep(5, TRUE); }                 /* one sensor blind: no step on half a look; then it */
        if (i == 2) { g_HmTemp[0] = T(800); FkSleep(1500); CheckStep(5, TRUE); g_HmTemp[1] = T(850); FkSleep(1500); CHECK(!HwReady() && Param(L"DeadWhy") == PipaDeadHot && g_FkHfiCount == 6); Mark(); Poke(0); CHECK(g_FkHfiCount == 6); }  /* the step did not help */
        return;
    }
    level = k[g_N].Level == NONE ? 1 : k[g_N].Level; if (level > 5) FkRegSet(PARAMS, L"StartGpuLevel", 5); Choose(k[g_N].Level, 2, level); Up(); CheckLine(level); WorkStart();
    g_HmGmuFrom = 5; g_HmGmuDelayUs = 3000; g_HmTemp[0] = k[g_N].T[0]; g_HmTemp[1] = k[g_N].T[1];
    if (!k[g_N].Step) { FkSleep(10000); CHECK(g_FkHfiCount == 5 && HwReady() && Param(L"LevelNow") == level && Param(L"FreqKHz") == kLine[level].Khz); WorkGoesOn(); WorkEnd(); return; }
    FkSleep(1200); CheckStep(level, TRUE); CHECK(FkLogHas("vote answered")); if (g_Held < 50) FAIL("the program had %u turns while the GMU was busy", g_Held);
    WorkGoesOn(); FkSleep(5000); CheckStep(level, TRUE);           /* still 80.0: once is enough */
    g_HmTemp[0] = g_HmTemp[1] = T(300); FkSleep(20000); CheckStep(level, TRUE); CHECK(g_HmLine == 1);            /* cool again: not up */
    g_HmTemp[0] = T(849); FkSleep(5000); CheckStep(level, TRUE); WorkGoesOn(); WorkEnd();
    CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); CHECK(g_FkHfiCount == 6);
}
static VOID CaseGmu(VOID)               /* the GMU at the step: silent, late, or with something else in the queue of answers; and the same at the vote of the start */
{
    static const struct { ULONG Act, DelayUs; BOOLEAN Ok; } k[] = { { GmuSilent, 0, FALSE }, { GmuGood, 500000, TRUE }, { GmuForeign, 0, TRUE }, { GmuForeign, 2000, TRUE }, { GmuForeignLong, 0, TRUE }, { GmuFlood, 0, TRUE }, { GmuStale, 0, TRUE },
        { GmuForeignOnly, 0, FALSE }, { GmuError, 0, FALSE }, { GmuErrorAck, 0, FALSE }, { GmuNo, 0, FALSE }, { GmuShort, 0, FALSE } };
    static const struct { ULONG Act; BOOLEAN Ok; } s[] = { { GmuGood, TRUE }, { GmuStale, TRUE }, { GmuSilent, FALSE }, { GmuForeign, FALSE }, { GmuForeignLong, FALSE }, { GmuForeignOnly, FALSE }, { GmuError, FALSE }, { GmuErrorAck, FALSE }, { GmuNo, FALSE }, { GmuShort, FALSE } };
    ULONGLONG t; ULONG i, n;
    if (g_N >= RTL_NUMBER_OF(k) + RTL_NUMBER_OF(s)) ExitProcess(10);
    if (g_N >= RTL_NUMBER_OF(k)) {      /* M 0: 525 MHz; 1: no MaxGpuLevel.  The start is as strict as it was */
        i = g_N - RTL_NUMBER_OF(k); Choose(g_M ? NONE : 5, 2, g_M ? 1 : 5); g_HmGmu = s[i].Act; g_HmGmuFrom = 4;
        if (s[i].Ok) { Up(); CheckLine(g_HmLineTop); return; }
        Add(); if (NT_SUCCESS(StartDevice())) FAIL("the GPU starts although its vote was not answered as it should be");
        CHECK(!HwReady() && Param(L"DeadWhy") == PipaDeadPower && Votes() == 1); Mark(); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("a second try"); return;
    }
    if (g_M) { FkRegSet(PARAMS, L"StartGpuLevel", 5); Choose(7, 2, 7); } else Choose(5, 2, 5);
    Up(); WorkStart(); g_HmGmu = k[g_N].Act; g_HmGmuDelayUs = k[g_N].DelayUs; g_HmGmuFrom = 5; n = g_FkWriteCount; g_HmTemp[0] = T(800);
    t = FkNow(); while (Param(L"LevelNow") == 5 && FkNow() - t < 40000000) FkSleep(10); t = FkNow() - t;
    CheckStep(g_HmLineTop, k[g_N].Ok); if (!FkLogHas(k[g_N].Ok ? "vote answered" : "vote FAILED")) FAIL("the log does not say how the step went");
    if (t > 22000000) FAIL("the step came to an end %llu ms after the heat", t / 10000);       /* a look a second, then at most about 1 s for the answer */
    for (i = 0; n < g_FkWriteCount; n++) i += g_FkWrites[n].Pa >= 0x3D6A000 && g_FkWrites[n].Pa < 0x3D9A000; if (i != 1) FAIL("%u writes to the GMU for one step", i);
    WorkGoesOn(); FkSleep(10000); CheckStep(g_HmLineTop, k[g_N].Ok);                                /* not tried again */
    WorkEnd(); g_HmTemp[1] = T(850); FkSleep(2000); CHECK(!HwReady() && Param(L"DeadWhy") == PipaDeadHot && g_FkHfiCount == 6); Mark(); Poke(0); CHECK(g_FkHfiCount == 6);     /* and 85.0 C stops as ever */
}
/* the step and a stop at the same time: the stop comes at the N-th wait or stall of the step */
static VOID CaseRaceWarm(VOID) { g_Warm = TRUE; Choose(5, 2, 5); Race(); }

/* ---- the screen: what the watch says about it ---- */
static VOID Screen(ULONG state, ULONG off, PCSTR when)
{
    ULONG beat = Param(L"ShowBeat"), offBeat = Param(L"ShowOffBeat");
    if (Param(L"ShowState") != state || Param(L"ShowOff") != off || Param(L"ShowOk") != (state == 1)) FAIL("%s: ShowState %u ShowOff %u ShowOk %u ShowLit %u, not %u %u %u", when, Param(L"ShowState"), Param(L"ShowOff"), Param(L"ShowOk"), Param(L"ShowLit"), state, off, state == 1);
    FkSleep(5000); beat = Param(L"ShowBeat") - beat; offBeat = Param(L"ShowOffBeat") - offBeat;
    if (beat < 4 || beat > 6 || (off ? offBeat != beat : offBeat != 0)) FAIL("%s: in 5 s ShowBeat went on by %u, ShowOffBeat by %u", when, beat, offBeat);
}
static VOID Paint(ULONG points) { PULONG fb = (PULONG)HmMemory(0x9C000000, 1); ULONG x, y; RtlZeroMemory(fb, 7200 * 2880); for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) if (points != 0) { fb[y * 45 * 1800 + x * 28] = 0x00FFFFFF; points--; } }
static VOID Visible(BOOLEAN on) { DXGKARG_SETVIDPNSOURCEVISIBILITY v; RtlZeroMemory(&v, sizeof(v)); v.Visible = on; CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiSetVidPnSourceVisibility(g_Ctx, &v))); }
static VOID Power(ULONG uid, DEVICE_POWER_STATE s) { CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiSetPowerState(g_Ctx, uid, s, PowerActionNone))); }
static VOID Off(ULONG way) { if (way == 0) Power(0, PowerDeviceD3); if (way == 1) Power(DISPLAY_ADAPTER_HW_ID, PowerDeviceD3); if (way == 2) FkConsole(0); if (way == 3) Visible(FALSE); }
static VOID On(ULONG way) { if (way == 0) Power(0, PowerDeviceD0); if (way == 1) Power(DISPLAY_ADAPTER_HW_ID, PowerDeviceD0); if (way == 2) FkConsole(1); if (way == 3) Visible(TRUE); }
static VOID CaseScreen(VOID)            /* M: how Windows switches it off: 0 the panel, 1 the whole adapter, 2 the console display, 3 the source is hidden */
{
    DXGKARG_COMMITVIDPN cv; ULONG i, hfi, smc, w; if (g_N >= 9) ExitProcess(10);
    Choose(5, 2, 5); Up(); RtlZeroMemory(&cv, sizeof(cv)); cv.hFunctionalVidPn = (D3DKMDT_HVIDPN)1; g_FkPinnedHz = 120; (VOID)g_FkDdi.DxgkDdiCommitVidPn(g_Ctx, &cv); Visible(TRUE);
    Paint(4096); FkSleep(2500); Screen(1, 0, "at the start"); CHECK(Param(L"ShowOffs") == 0 && FkTimers(10000) == 1 && FkTimers(500000) == 0); hfi = g_FkHfiCount; smc = g_FkSmcCount; w = g_FkWriteCount;
    if (g_N == 0) {                     /* nobody asked for it: black is black, from less than 1 % of the points on */
        Paint(0); FkSleep(1500); Screen(0, 0, "black"); Paint(40); FkSleep(1500); Screen(0, 0, "40 points"); Paint(41); FkSleep(1500); Screen(1, 0, "41 points"); CHECK(HwReady()); return;
    }
    Off(g_M); FkSleep(1500); Paint(0); FkSleep(1100); Screen(2, 1, "off"); CHECK(Param(L"ShowOffs") == 1 && FkTimers(10000) == 0 && FkTimers(500000) == 1);
    if (g_FkWriteCount != w) FAIL("the screen goes off and the GPU gets %u writes, the first 0x%llx to 0x%llx", g_FkWriteCount - w, g_FkWrites[w].Value, g_FkWrites[w].Pa); CHECK(g_FkHfiCount == hfi && g_FkSmcCount == smc);
    if (g_N == 1) {                     /* off and on, the picture comes; three times */
        for (i = 1; ; i++) {
            On(g_M); Paint(4096); FkSleep(1500); Screen(1, 0, "on again"); CHECK(FkTimers(10000) == 1 && FkTimers(500000) == 0 && Param(L"ShowOffs") == i);
            if (i == 3) break;
            Off(g_M); FkSleep(1500); Paint(0); FkSleep(1100); if (Param(L"ShowOffBeat") > 3) FAIL("a new time off begins with %u s", Param(L"ShowOffBeat")); Screen(2, 1, "off again");
        }
        CHECK(HwWaitFenceEx(Submit(), 1000, TRUE));
    }
    if (g_N == 2) { On(g_M); Paint(0); FkSleep(1500); Screen(0, 0, "on again without a picture"); CHECK(HwReady()); }
    if (g_N == 3) {                     /* Windows never brings it back: for the driver that is "on purpose" without end; ShowOffBeat is what the guard of the kit has to limit */
        i = Param(L"ShowOffBeat"); FkSleep(600000); Screen(2, 1, "ten minutes later"); if (Param(L"ShowOffBeat") < i + 595) FAIL("ShowOffBeat says %u s after ten minutes", Param(L"ShowOffBeat") - i); CHECK(HwReady() && Param(L"ShowOffs") == 1);
    }
    if (g_N == 4) { HwPipaKill(PipaDeadHang); Paint(4096); FkSleep(1500); if (Param(L"ShowState") != 0 || Param(L"ShowOk") != 0 || Param(L"GpuState") != PipaGpuDead) FAIL("a dead GPU, the screen is off: ShowState %u ShowOk %u GpuState %u", Param(L"ShowState"), Param(L"ShowOk"), Param(L"GpuState"));
        CHECK(FkTimers(10000) == 0 && FkTimers(500000) == 0); On(g_M); FkSleep(1500); CHECK(Param(L"ShowState") == 0 && Param(L"ShowOff") == 0 && FkTimers(10000) == 0 && FkTimers(500000) == 0); Mark(); Poke(0); }     /* on again: no poll for a stopped GPU */
    if (g_N == 5) { g_HmTemp[1] = T(850); FkSleep(1500); CHECK(!HwReady() && Param(L"DeadWhy") == PipaDeadHot && Param(L"ShowState") == 0); Mark(); Poke(0); }                /* the heat is looked at also in the dark */
    if (g_N == 6) { g_HmTemp[1] = T(800); FkSleep(1500); CheckStep(5, TRUE); Screen(2, 1, "warm in the dark"); CHECK(HwWaitFenceEx(Submit(), 1000, TRUE)); }
    if (g_N == 7) { HmPoke(0x3DA8058, 0x402); FkSleep(1500); CHECK(!HwReady() && Param(L"DeadWhy") == PipaDeadHang && Param(L"ShowState") == 0); }
    if (g_N == 8) {                     /* standby as Windows does it: the source is hidden, the panel off, the panel on, and the source is not shown again */
        Visible(FALSE); Power(0, PowerDeviceD3); Power(0, PowerDeviceD0); FkConsole(1); FkSleep(30000); Screen(2, 1, "on, but the source stays hidden"); Visible(TRUE); Paint(4096); FkSleep(1500); Screen(1, 0, "the source is shown");
    }
}
/* Parameters\VsyncSchedule: with a timer that is always 1.6 ms late, 1 still gives the panel's 119.999 a second; the base (0, missing, any other number) falls behind */
/* ---- another line while the GPU runs: Parameters\LevelAsk ----  the numbers of the answers are written out here on purpose */
#define ASK(n, l) (0x4C560000u | (n) << 8 | (l))
static VOID Ask(ULONG word) { FkRegSet(PARAMS, L"LevelAsk", word); }
static VOID UpAt(ULONG max, ULONG start) { FkRegSet(PARAMS, L"StartGpuLevel", start); Choose(max, 2, max); Up(); Paint(4096); WorkStart(); CHECK(g_FkHfiCount == 5 && g_HmLine == start); }
static ULONG g_GmuW;
static ULONG GmuWrites(VOID) { ULONG i, n = 0; for (i = 0; i < g_FkWriteCount; i++) n += g_FkWrites[i].Pa >= 0x3D6A000 && g_FkWrites[i].Pa < 0x3D9A000; return n; }
static VOID Path(PCSTR lines, PCSTR when)       /* the votes after the start, one figure each; nothing else goes to the GMU */
{
    ULONG i, n = (ULONG)strlen(lines);
    for (i = 5; i < g_FkHfiCount; i++) { const FK_HFI *m = &g_FkHfi[i]; if (i - 5 >= n || m->Id != 30 || m->Words != 3 || m->Word[0] != 1 || m->Word[1] != (ULONG)(lines[i - 5] - '0') || m->Word[2] != 0) FAIL("%s: message %u of the way is %u (%u, %u, %u), the way should be %s", when, i - 5, m->Id, m->Word[0], m->Word[1], m->Word[2], lines); }
    if (g_FkHfiCount != 5 + n) FAIL("%s: %u votes, the way should be %s", when, g_FkHfiCount - 5, lines);
}
static VOID Says(PCWSTR name, ULONG n, ULONG code, PCSTR when) { if (Param(name) != (n << 8 | code)) FAIL("%s: the driver says 0x%x, not 0x%x", when, Param(name), n << 8 | code); }
static VOID On1(ULONG level, PCSTR when) { if (!HwReady() || Param(L"DeadWhy") != 0 || Param(L"LevelNow") != level || Param(L"FreqKHz") != kLine[level].Khz || g_HmLine != level) FAIL("%s: HwReady %u DeadWhy %u LevelNow %u FreqKHz %u, the GMU is on %u, not on %u", when, HwReady(), Param(L"DeadWhy"), Param(L"LevelNow"), Param(L"FreqKHz"), g_HmLine, level); }
static VOID Goes(ULONG word, ULONG ms) { Ask(word); FkSleep(ms); if (Param(L"LevelAsk") != 0) FAIL("LevelAsk is still 0x%x", Param(L"LevelAsk")); }
static VOID CaseLevel(VOID)
{
    static const struct { ULONG Max, Start, Line; } k[] = { { 7, NONE, 1 }, { 6, NONE, 1 }, { 5, NONE, 5 }, { 7, 1, 1 }, { 7, 5, 5 }, { 7, 7, 1 }, { 7, 6, 1 }, { 6, 6, 1 }, { 7, 3, 3 }, { 5, 6, 1 }, { 5, 0, 1 }, { 7, 8, 1 }, { 7, 0x80000001, 1 }, { 1, 5, 1 } };
    ULONG i, s, n; if (g_N >= RTL_NUMBER_OF(k) + 7) ExitProcess(10);
    if (g_N < RTL_NUMBER_OF(k)) {               /* where the start begins; the table always has the lines up to the ceiling */
        if (k[g_N].Start != NONE) FkRegSet(PARAMS, L"StartGpuLevel", k[g_N].Start);
        Choose(k[g_N].Max, 2, k[g_N].Max); Up(); CHECK(g_FkHfiCount == 5 && g_FkHfi[0].Word[0] == k[g_N].Max + 1 && g_FkHfi[4].Word[1] == k[g_N].Line && Param(L"LevelMax") == k[g_N].Max);
        for (i = 1; i <= k[g_N].Max; i++) CHECK(g_FkHfi[0].Word[2 + 3 * i] == kLine[i].Word && g_FkHfi[0].Word[4 + 3 * i] == kLine[i].Khz);
        On1(k[g_N].Line, "after the start"); FkSleep(20000); Path("", "nobody asked"); return;
    }
    i = g_N - RTL_NUMBER_OF(k);
    if (i <= 1) {                               /* the whole way, one line a look; PLL0 at once and at twice the clock */
        g_HmPllTimes = i + 1; UpAt(7, 1); s = g_FkSmcCount; g_GmuW = GmuWrites();
        Goes(ASK(1, 5), 1100); n = g_FkHfiCount; CHECK(n == 6 || n == 7); Says(L"LevelAnswer", 1, 1, "on the way"); FkSleep(1000); if (g_FkHfiCount != n + 1) FAIL("%u steps in a second", g_FkHfiCount - n);
        FkSleep(4500); Path("2345", "525"); On1(5, "525"); Says(L"LevelAnswer", 1, 2, "525"); CHECK(Param(L"Pll0L") == (i ? 54u : 27u) && Param(L"LevelSteps") == 4); WorkGoesOn(); FkSleep(20000); Path("2345", "it stays");
        Goes(ASK(2, 6), 1100); Says(L"LevelAnswer", 2, 1, "587, before the last look"); FkSleep(1100); Path("23456", "587"); On1(6, "587"); Says(L"LevelAnswer", 2, 2, "587");
        Goes(ASK(9, 7), 3000); Path("234567", "670"); On1(7, "670"); Says(L"LevelAnswer", 9, 2, "670"); WorkGoesOn(); FkSleep(20000);
        Goes(ASK(10, 1), 1500); Path("2345671", "down"); On1(1, "down"); Says(L"LevelAnswer", 10, 2, "down"); CHECK(Param(L"LevelRefused") == 0);
        if (GmuWrites() - g_GmuW != 7) FAIL("%u writes to the GMU for 7 votes", GmuWrites() - g_GmuW); CHECK(g_FkSmcCount == s);
        Goes(ASK(255, 5), 6500); Path("23456712345", "up again"); On1(5, "up again"); WorkGoesOn(); WorkEnd(); CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); Path("23456712345", "the stop");
    }
    if (i == 2) { UpAt(7, 1); Goes(ASK(1, 5), 1500); n = g_FkHfiCount; Goes(ASK(2, 5), 1100); Says(L"LevelRefused", 2, 20, "one is on its way"); FkSleep(4000); Path("2345", "the first goes on"); Says(L"LevelAnswer", 1, 2, "the first"); WorkEnd(); }
    if (i == 3) { UpAt(7, 1); Goes(ASK(1, 5), 1500); Goes(ASK(2, 1), 1100); n = g_FkHfiCount; On1(1, "down on the way"); Says(L"LevelAnswer", 2, 2, "down on the way"); CHECK(n > 6 && n < 9 && g_FkHfi[n - 1].Word[1] == 1); FkSleep(10000); CHECK(g_FkHfiCount == n); WorkEnd(); }
    if (i == 4) { UpAt(7, 5); Goes(ASK(1, 1), 1500); Path("1", "down from the start"); On1(1, "down from the start"); Goes(ASK(2, 1), 1500); Path("1", "there already"); Says(L"LevelAnswer", 2, 2, "there already"); WorkEnd(); }
    if (i == 5) { UpAt(7, 3); Goes(ASK(1, 5), 4500); Path("45", "from line 3"); On1(5, "from line 3"); WorkEnd(); }
    if (i == 6) {                               /* 80.0 on 670 MHz, long after the command: one step down, and up again only by a new one */
        UpAt(7, 1); Goes(ASK(1, 5), 6500); Goes(ASK(2, 6), 3000); Goes(ASK(3, 7), 3000); On1(7, "670"); g_HmTemp[0] = T(800); FkSleep(1500); Path("2345671", "80 degrees"); On1(1, "80 degrees"); Says(L"LevelAnswer", 3, 2, "the command was done");
        g_HmTemp[0] = T(400); FkSleep(20000); Path("2345671", "cool again"); Goes(ASK(4, 5), 6500); Path("23456712345", "a new command"); On1(5, "a new command"); WorkEnd();
    }
}
static VOID CaseLevelStart(VOID)        /* every pair of MaxGpuLevel and StartGpuLevel, with the fuse of this tablet: no start above line 5 */
{
    static const ULONG v[] = { NONE, 0, 1, 2, 3, 4, 5, 6, 7, 8, 0x80000005, 525000, 0x4C560105, ~0u }; const ULONG n = RTL_NUMBER_OF(v) + 1; ULONG m, max;
    if (g_N >= n * n) ExitProcess(10);
    m = g_N / n; max = m < n - 1 && v[m] >= 1 && v[m] <= 7 ? v[m] : 1;      /* the last of each: text instead of a number */
    if (m == n - 1) FkRegText(PARAMS, L"MaxGpuLevel", L"7");
    if (g_N % n == n - 1) FkRegText(PARAMS, L"StartGpuLevel", L"7"); else if (v[g_N % n] != NONE) FkRegSet(PARAMS, L"StartGpuLevel", v[g_N % n]);
    Choose(m < n - 1 ? v[m] : NONE, 2, max); Up(); CheckLine(max); CHECK(g_HmLine <= 5 && g_HmLine == Begin(max)); FkSleep(3000); Path("", "nobody asked");
}
static VOID CaseLevelNo(VOID)           /* every refusal: nothing goes to the GMU, and what is allowed goes on afterwards */
{
    static const struct { ULONG Word, Code; } g[] = { { 5, 10 }, { 7, 10 }, { 0xFFFFFFFF, 10 }, { 0x4C560005, 10 }, { 0x4C570105, 10 }, { 0x4C550105, 10 }, { 525000, 10 }, { ASK(1, 0), 10 }, { ASK(1, 2), 10 }, { ASK(1, 4), 10 }, { ASK(1, 8), 10 }, { ASK(1, 0x85), 10 }, { ASK(1, 6), 13 }, { ASK(1, 7), 13 } };
    ULONG i, k = 1, why; if (g_N >= RTL_NUMBER_OF(g) + 15) ExitProcess(10);
    if (g_N < RTL_NUMBER_OF(g)) { UpAt(7, 1); Goes(g[g_N].Word, 1500); why = Param(L"LevelRefused"); if ((why & 0xFF) != g[g_N].Code) FAIL("0x%08x: refused with 0x%x", g[g_N].Word, why); Path("", "garbage"); On1(1, "garbage"); Goes(ASK(1, 5), 6500); Path("2345", "after garbage"); WorkEnd(); return; }
    i = g_N - RTL_NUMBER_OF(g);
    if (i == 0) { FkRegSet(PARAMS, L"LevelAsk", ASK(1, 5)); UpAt(7, 1); FkSleep(10000); Path("", "asked before the start"); CHECK(Param(L"LevelAsk") == 0 && Param(L"LevelAnswer") == 0); WorkEnd(); return; }
    if (i == 1) { UpAt(5, 1); Goes(ASK(1, 6), 1500); Says(L"LevelRefused", 1, 12, "above the ceiling"); Goes(ASK(2, 5), 6500); Goes(ASK(3, 6), 1500); Says(L"LevelRefused", 3, 12, "above the ceiling"); Path("2345", "the ceiling"); On1(5, "the ceiling"); WorkEnd(); return; }
    if (i == 2) { FkRegSet(PARAMS, L"StartGpuLevel", 1); Choose(6, 3, 1); Up(); Paint(4096); FkSleep(2500); Goes(ASK(1, 5), 1500); Says(L"LevelRefused", 1, 12, "not with this fuse"); Path("", "not with this fuse"); return; }
    UpAt(7, 1);
    if (i == 3 || i == 4) { Goes(ASK(7, 5), 6500); Path("2345", "7"); Goes(ASK(i == 3 ? 7 : 6, 1), 1500); Says(L"LevelRefused", i == 3 ? 7 : 6, 11, "an old number"); Goes(ASK(i == 3 ? 7 : 6, 6), 1500); Path("2345", "an old number"); On1(5, "an old number"); Says(L"LevelAnswer", 7, 2, "the answer of 7 stays"); WorkEnd(); return; }
    if (i == 5) { Goes(ASK(1, 5), 6500); Goes(ASK(2, 5), 1500); Says(L"LevelRefused", 2, 13, "there already"); Goes(ASK(3, 7), 1500); Says(L"LevelRefused", 3, 13, "a jump"); Path("2345", "there already"); WorkEnd(); return; }
    if (i == 6) { Goes(ASK(1, 5), 6500); g_FkRegStuck = L"LevelAsk"; Ask(ASK(2, 6)); FkSleep(5000); Path("2345", "it cannot be put back"); Says(L"LevelRefused", 2, 21, "it cannot be put back"); g_FkRegStuck = NULL; Ask(ASK(3, 6)); FkSleep(3000); Path("2345", "deaf"); WorkEnd(); return; }
    if (i == 7) { g_HmTemp[0] = T(700); why = 14; } else if (i == 8) { g_HmTemp[1] = T(700); why = 14; } else if (i == 9) { g_HmTemp[0] = T(799); why = 14; } else if (i == 10) { g_HmTemp[1] = 400; why = 15; } else if (i == 11) { Paint(40); why = 16; }
    else if (i == 12) { FkConsole(0); why = 16; } else if (i == 13) { HmPoke(0x3D90000, 0x59000005); why = 18; } else { HmPoke(0x3D90000 + 4, 27); HmPoke(0x3D90000 + 0x40, 0x5800); why = 18; }
    FkSleep(i == 10 ? 100 : 1100); Goes(ASK(k, 5), 1100); Says(L"LevelRefused", k, why, "refused"); Path("", "refused"); On1(1, "refused"); CHECK(Param(L"LevelAnswer") == 0);
    if (i == 13 || i == 14) { HmPoke(0x3D90000, 0xD9000005); HmPoke(0x3D90000 + 4, 15); HmPoke(0x3D90000 + 0x40, 0xE2AA); } if (i == 12) FkConsole(1); Paint(4096); g_HmTemp[0] = T(699); g_HmTemp[1] = T(699);
    FkSleep(8000); Path("", "a refused command does not come back"); Goes(ASK(k + 1, 5), 6500); Path("2345", "now it may"); On1(5, "now it may"); WorkEnd();
}
static const PCSTR kWay[6] = { "21", "231", "2341", "23451", "234561", "2345671" };
static VOID CaseLevelGmu(VOID)          /* N: which vote of the way up goes wrong.  M 0: that one, silent; 1: that one, the GMU says no; 2: silent from there on */
{
    ULONG n = 1, t; if (g_N >= 8) ExitProcess(10);
    UpAt(7, 1);
    if (g_N >= 6) {                             /* late, or with other messages in between: that is an answer */
        g_HmGmuFrom = 5; if (g_N == 6) { g_HmGmu = GmuGood; g_HmGmuDelayUs = 500000; } else g_HmGmu = g_M == 0 ? GmuForeign : g_M == 1 ? GmuFlood : GmuStale;
        Goes(ASK(1, 5), 9000); Path("2345", "late"); On1(5, "late"); Says(L"LevelAnswer", 1, 2, "late"); WorkEnd(); return;
    }
    g_HmGmu = g_M == 1 ? GmuNo : GmuSilent; g_HmGmuFrom = 5 + g_N; g_HmGmuCount = g_M == 2 ? 0 : 1; g_MayStop = g_M == 2;
    Goes(ASK(n++, 5), 9500); if (g_N >= 4) Goes(ASK(n++, 6), 5500); if (g_N == 5) Goes(ASK(n++, 7), 5500);
    Path(kWay[g_N], "a vote without an answer");
    if (g_M == 2) {
        CHECK(!HwReady() && Param(L"DeadWhy") == PipaDeadPower && Param(L"GpuState") == PipaGpuDead); Says(L"LevelAnswer", n - 1, 40, "stopped"); WorkEnd(); Mark();
        Goes(ASK(n, 5), 1500); Says(L"LevelRefused", n, 17, "a dead GPU"); Quiet("a command for a dead GPU"); Poke(0); Path(kWay[g_N], "dead"); return;
    }
    On1(1, "back"); Says(L"LevelAnswer", n - 1, 30, "back"); WorkGoesOn(); t = Param(L"ShowBeat"); Goes(ASK(n, 5), 1500); Says(L"LevelRefused", n, 19, "no way up any more"); FkSleep(5000); Path(kWay[g_N], "no way up any more"); CHECK(Param(L"ShowBeat") > t + 4);
    Goes(ASK(n + 1, 1), 1500); Says(L"LevelAnswer", n + 1, 2, "down is always allowed"); CHECK(HwReady()); WorkEnd();
}
static VOID CaseLevelPll(VOID)          /* the GMU says yes, and PLL0 shows something else.  M 0: after that vote only; 1: also after the way back */
{
    ULONG n = 1; static const ULONG was[6] = { 305000, 400000, 441600, 490000, 525000, 587000 }; if (g_N >= 6) ExitProcess(10);
    UpAt(7, 1); g_HmPllKhz = was[g_N]; g_HmPllFrom = 5 + g_N; g_HmPllCount = g_M ? 0 : 1;
    g_MayStop = g_M == 1; if (g_M && g_N == 0) g_HmPllKhz = 340000;
    Goes(ASK(n++, 5), 6500); if (g_N >= 4) Goes(ASK(n++, 6), 3000); if (g_N == 5) Goes(ASK(n++, 7), 3000);
    Path(kWay[g_N], "another clock"); if (g_M) { CHECK(!HwReady() && Param(L"DeadWhy") == PipaDeadPower); Says(L"LevelAnswer", n - 1, 40, "stopped"); WorkEnd(); Mark(); Poke(0); return; }
    On1(1, "back"); Says(L"LevelAnswer", n - 1, 31, "back"); WorkGoesOn(); Goes(ASK(n, 5), 6500); CHECK(g_HmLine == 5); WorkEnd();
}
static VOID CaseLevelStop(VOID)         /* what comes between the steps.  M 0: on the way to 525; 1: after the last step to 587, before the last look */
{
    ULONG n = 1, end, line, why = 0, dead = 0; CHAR way[16]; ULONG i; if (g_N >= 15) ExitProcess(10);
    UpAt(7, 1); g_MayStop = g_N == 2 || g_N == 7 || g_N == 8 || g_N == 10 || g_N == 14; if (g_M) Goes(ASK(n++, 5), 6500);
    end = g_FkHfiCount; Ask(ASK(n, g_M ? 6 : 5)); for (i = 0; i < 200 && g_FkHfiCount == end; i++) FkSleep(10); CHECK(g_FkHfiCount == end + 1); FkSleep(100); line = g_HmLine;
    if (g_N == 0) { g_HmTemp[0] = T(750); why = g_M ? 2 : 32; } if (g_N == 1) { g_HmTemp[1] = T(800); why = 32; } if (g_N == 2) { g_HmTemp[0] = T(850); why = 40; dead = PipaDeadHot; } if (g_N == 3) { g_HmTemp[0] = 400; why = 33; }
    if (g_N == 4) { Paint(0); why = 34; } if (g_N == 5) { FkConsole(0); why = 34; } if (g_N == 6) { Power(0, PowerDeviceD3); why = 34; } if (g_N == 7) { HmPoke(0x3DA8058, 0x402); why = 40; dead = PipaDeadHang; } if (g_N == 8) { HwPipaKill(PipaDeadHang); why = 40; dead = PipaDeadHang; }
    if (g_N == 9) { HmPoke(0x3D90000 + 4, 15); HmPoke(0x3D90000 + 0x40, 0xE2AA); why = 31; } if (g_N == 10) { g_HmTemp[0] = T(800); g_HmGmu = GmuSilent; g_HmGmuFrom = g_FkHfiCount; why = 40; dead = PipaDeadPower; } if (g_N == 11) { g_HmTemp[0] = T(800); g_HmGmu = GmuSilent; g_HmGmuFrom = g_FkHfiCount; g_HmGmuCount = 1; why = 32; }
    if (g_N == 13 || g_N == 14) { g_HmTemp[0] = T(800); g_HmPllKhz = 441600; g_HmPllFrom = g_FkHfiCount; g_HmPllCount = g_N == 13 ? 1 : 0; why = g_N == 13 ? 32 : 40; dead = g_N == 13 ? 0 : PipaDeadPower; }      /* the GMU says yes, PLL0 says no */
    if (g_N == 12) { g_HmTemp[0] = T(760); Ask(ASK(++n, 1)); why = 2; }
    FkSleep(1500); if (g_N == 3) g_HmTemp[0] = T(400); FkSleep(3000);
    for (i = 0; i < (g_M ? 5u : 1u); i++) way[i] = (CHAR)('2' + i); if (why != 2 && (dead == 0 || dead == PipaDeadPower)) way[i++] = '1'; if (g_N == 10 || g_N == 11 || g_N >= 13) way[i++] = '1'; if (g_N == 12) way[i++] = '1'; way[i] = 0;
    Path(way, "in between"); Says(L"LevelAnswer", n, why, "in between");
    if (dead) { CHECK(!HwReady() && Param(L"DeadWhy") == dead); WorkEnd(); Mark(); Goes(ASK(n + 1, 5), 1500); Poke(0); Path(way, "dead"); return; }
    if (why == 2 && g_N == 0) { On1(line, "75 degrees with nothing more to do"); WorkEnd(); return; }
    On1(1, "back"); FkConsole(1); Power(0, PowerDeviceD0); Visible(TRUE); Paint(4096); g_HmTemp[0] = g_HmTemp[1] = T(400); FkSleep(20000); Path(way, "cool and lit again: not up by itself"); if (g_N != 5 && g_N != 6) WorkGoesOn();
    Goes(ASK(n + 1, 5), 6500); if (g_N == 11) { Path(way, "after a vote without an answer"); Says(L"LevelRefused", n + 1, 19, "after a vote without an answer"); } else On1(5, "a new command");
    WorkEnd();
}
static VOID CaseLevelWarm(VOID)         /* 80.0 with no command on its way.  Once a command has moved the line, 305 MHz is proven or the GPU stops */
{
    static const struct { ULONG Up, Act, Count, PllBad; PCSTR Way; ULONG Dead; } k[] = { { 7, GmuGood, 1, 0, "2345671", 0 }, { 7, GmuSilent, 1, 0, "23456711", 0 }, { 7, GmuNo, 1, 0, "23456711", 0 }, { 7, GmuSilent, 0, 0, "23456711", PipaDeadPower }, { 7, GmuNo, 0, 0, "23456711", PipaDeadPower },
        { 7, GmuGood, 1, 670000, "23456711", 0 }, { 7, GmuGood, 0, 670000, "23456711", PipaDeadPower }, { 5, GmuSilent, 0, 0, "234511", PipaDeadPower }, { 5, GmuSilent, 1, 0, "234511", 0 } };
    ULONG i; if (g_N >= RTL_NUMBER_OF(k) + 5) ExitProcess(10);
    if (g_N >= RTL_NUMBER_OF(k)) {
        i = g_N - RTL_NUMBER_OF(k);
        if (i == 0) {                           /* no command, the GMU says yes, PLL0 stays: as before one vote and no stop, but no line is named */
            UpAt(5, 5); g_HmPllKhz = 525000; g_HmPllFrom = 5; g_HmTemp[0] = T(800); FkSleep(5000); Path("1", "one vote"); CHECK(HwReady() && Param(L"LevelNow") == 0 && Param(L"FreqKHz") == 0 && Param(L"LevelProof") == 0); WorkGoesOn(); WorkEnd(); return;
        }
        if (i == 4) {                           /* no command and no answer: one vote, the GPU goes on, no line is named, and no way up later */
            UpAt(5, 5); g_HmGmu = GmuSilent; g_HmGmuFrom = g_FkHfiCount; g_HmGmuCount = 1; g_HmTemp[0] = T(800); FkSleep(5000); Path("1", "one vote"); CHECK(HwReady() && Param(L"LevelNow") == 0 && Param(L"LevelProof") == 0);
            g_HmTemp[0] = T(400); Goes(ASK(1, 5), 6500); Path("1", "no way up"); Says(L"LevelRefused", 1, 19, "after a vote without an answer"); WorkGoesOn(); WorkEnd(); return;
        }
        g_HmPllKhz = 340000; UpAt(5, 5);        /* a PLL0 that says something else from the start on: the answer of the GMU has to do, and no healthy GPU is stopped for it */
        CHECK(Param(L"LevelProof") == 1 && Param(L"LevelNow") == 5);
        if (i == 1) { g_HmTemp[0] = T(800); FkSleep(5000); } if (i == 2) Goes(ASK(1, 1), 1500); if (i == 3) { Goes(ASK(1, 1), 1500); g_HmTemp[0] = T(800); FkSleep(5000); g_HmTemp[0] = T(400); Goes(ASK(2, 5), 1500); Says(L"LevelRefused", 2, 18, "a PLL0 that shows nothing"); }
        Path("1", "a strange PLL0"); On1(1, "a strange PLL0"); CHECK(Param(L"LevelProof") == 1); WorkGoesOn(); WorkEnd(); return;
    }
    UpAt(7, 1); CHECK(Param(L"LevelProof") == 2); Goes(ASK(1, 5), 6500); if (k[g_N].Up == 7) { Goes(ASK(2, 6), 3000); Goes(ASK(3, 7), 3000); } On1(k[g_N].Up, "up"); CHECK(Param(L"LevelProof") == 2);
    g_MayStop = k[g_N].Dead != 0; g_HmGmu = k[g_N].Act; g_HmGmuFrom = g_HmPllFrom = g_FkHfiCount; g_HmGmuCount = g_HmPllCount = k[g_N].Count; g_HmPllKhz = k[g_N].PllBad;
    g_HmTemp[0] = T(800); FkSleep(9000); Path(k[g_N].Way, "80 degrees");
    if (k[g_N].Dead) { CHECK(!HwReady() && Param(L"DeadWhy") == k[g_N].Dead && Param(L"LevelNow") == 0 && Param(L"FreqKHz") == 0 && Param(L"LevelProof") == 0); WorkEnd(); Mark(); Poke(0); Path(k[g_N].Way, "dead"); return; }
    On1(1, "80 degrees"); CHECK(Param(L"LevelProof") == 2); WorkGoesOn(); g_HmTemp[0] = T(400); FkSleep(20000); Path(k[g_N].Way, "cool again"); WorkEnd();
}
static VOID CaseRaceLevel(VOID) { g_Warm = g_Level = TRUE; FkRegSet(PARAMS, L"StartGpuLevel", 4); Choose(5, 2, 5); Race(); }

static ULONG Vsyncs(ULONG ms) { ULONG n = g_FkVsyncs; FkSleep(ms); return g_FkVsyncs - n; }
static VOID CaseVsync(VOID)
{
    static const struct { ULONG Value, Hz, Late; BOOLEAN On; ULONG Lo, Hi; } k[] = { { 1, 120, 16000, TRUE, 1198, 1201 }, { 1, 60, 16000, TRUE, 598, 601 }, { 1, 120, 0, TRUE, 1198, 1201 }, { 1, 120, 70000, TRUE, 1198, 1201 },
        { NONE, 120, 16000, FALSE, 950, 1020 }, { 0, 120, 16000, FALSE, 950, 1020 }, { 2, 120, 16000, FALSE, 950, 1020 }, { ~0u, 120, 16000, FALSE, 950, 1020 }, { 0x101, 120, 16000, FALSE, 950, 1020 } };
    DXGKARG_COMMITVIDPN cv; ULONG i, n, w; if (g_N >= RTL_NUMBER_OF(k)) ExitProcess(10);
    if (k[g_N].Value != NONE) FkRegSet(PARAMS, L"VsyncSchedule", k[g_N].Value); if (k[g_N].Hz == 60) FkRegSet(PARAMS, L"RefreshHz", 60);
    Up(); if (Param(L"VsyncNow") != k[g_N].On) FAIL("VsyncNow is %u", Param(L"VsyncNow"));
    RtlZeroMemory(&cv, sizeof(cv)); cv.hFunctionalVidPn = (D3DKMDT_HVIDPN)1; g_FkPinnedHz = k[g_N].Hz; (VOID)g_FkDdi.DxgkDdiCommitVidPn(g_Ctx, &cv); Visible(TRUE);
    CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiControlInterrupt(g_Ctx, DXGK_INTERRUPT_CRTC_VSYNC, TRUE))); g_FkLate = k[g_N].Late; FkSleep(100); w = g_FkWriteCount;
    for (i = 0; i < 3; i++) {
        n = Vsyncs(10000); if (n < k[g_N].Lo || n > k[g_N].Hi) FAIL("round %u: %u vertical blanks in 10 s, not %u..%u", i, n, k[g_N].Lo, k[g_N].Hi);
        Power(0, PowerDeviceD3); FkSleep(500); n = Vsyncs(20000 * i + 37); if (n != 0) FAIL("%u vertical blanks with the screen off", n);
        Power(0, PowerDeviceD0); CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiControlInterrupt(g_Ctx, DXGK_INTERRUPT_CRTC_VSYNC, TRUE))); n = Vsyncs(100); if (n > 13) FAIL("%u vertical blanks in the first 100 ms: those of the dark are caught up", n);
    }
    CHECK(g_FkWriteCount == w && HwReady());
}
/* the two loops of the driver that are assembly on ARM64 (disp.c CopyRowBurst64, eng_blt_fast.h): every length and place, with other bytes around and
 * nothing readable behind the source.  Only the ARM64 program proves something here; for x64 these are plain C (fk_shim.h). */
static VOID CaseCopies(VOID)
{
    PUCHAR s = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x3000, 1), d = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x3000, 1); ULONG n, so, a, i, len, swap; static UCHAR want[0x3000];
    if (g_N >= 2) ExitProcess(10);
    for (i = 0; i < 0x3000; i++) s[i] = (UCHAR)(i * 167 + (i >> 8) * 13 + 1);
    for (n = 0; n < 700; n++) for (so = 0; so < 16; so += g_N ? 4 : 1) for (a = 0; a < 16; a += g_N ? 4 : 5) for (swap = 0; swap < (g_N ? 4u : 1u); swap++) {
        PUCHAR from, to = d + 64 + a; len = n < 650 ? n : 7200 - (n - 650); if (g_N) { len &= ~3u; if (n & 3) break; }
        from = s + 0x3000 - so - len;                   /* so 0: the source ends where the readable memory ends */
        RtlFillMemory(d, len + 160, 0xA5); RtlFillMemory(want, len + 160, 0xA5);
        for (i = 0; i < len; i++) want[64 + a + i] = from[i];
        if (g_N == 0) FkCopyRow(to, from, len);
        else {
            for (i = 0; i < len; i += 4) { PUCHAR p = want + 64 + a + i; if (swap & 1) { UCHAR x = p[0]; p[0] = p[2]; p[2] = x; } if (swap & 2) p[3] = 0xFF; }
            a740_blt_row_fast((uint32_t *)to, (const uint32_t *)from, len / 4, swap & 1, swap >> 1);
        }
        for (i = 0; i < len + 160; i++) if (d[i] != want[i]) FAIL("%u bytes from +%u to +%u, kind %u: byte %d is %02x, not %02x", len, so, a, swap, (int)i - 64 - (int)a, d[i], want[i]);
    }
}
/* everything that reaches the hardware, for "run_wd.py same REVISION": N 0 no MaxGpuLevel, else N; M 0 a start with work and a stop, 1 the same at 84.9 C, 2 the screen goes off and on */
static VOID CaseTrace(VOID)
{
    ULONG i, k, f = 0; Choose(g_N ? g_N : NONE, NONE, 7); Up();
    if (g_M == 1) g_HmTemp[0] = T(849);
    for (i = 0; i < 100; i++) { f = Submit(); (VOID)HwSetPowerFState(i % 4); if (g_M == 2 && i % 20 == 10) Power(0, i % 40 == 10 ? PowerDeviceD3 : PowerDeviceD0); FkSleep(100); }
    CHECK(HwWaitFenceEx(f, 1000, TRUE)); CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); (VOID)g_FkDdi.DxgkDdiRemoveDevice(g_Ctx); g_FkDdi.DxgkDdiUnload();
    for (i = 0; i < g_FkWriteCount; i++) FkPrint("W %llx %llx\n", g_FkWrites[i].Pa, g_FkWrites[i].Value);
    for (i = 0; i < g_FkSmcCount; i++) FkPrint("S %u %llx %llx %llx %llx\n", g_FkSmc[i].WritesBefore, g_FkSmc[i].Regs[0], g_FkSmc[i].Regs[2], g_FkSmc[i].Regs[3], g_FkSmc[i].Regs[4]);
    for (i = 0; i < g_FkHfiCount; i++) for (k = 0; k < g_FkHfi[i].Words + 1; k++) FkPrint("H %u %u %u %x\n", i, g_FkHfi[i].Id, k, k ? g_FkHfi[i].Word[k - 1] : 0);
}

/* ---- what came with the patches of SharkyWoA (PR 58, 59) ---- */
/* a translation fault of the GPU's bank: one record of it, no fence and no ring write after it, the mark of the hang, a stop for good.  On pipa nobody calls HwIsr; here it stands for "the error bit is pending" */
static VOID Fault(ULONG fsr) { BOOLEAN dpc; HmPoke(0x3DA8060, 0x12345000); HmPoke(0x3DA8064, 1); HmPoke(0x3DA8058, fsr); HmPoke(0x3D00000 + 0x201 * 4, 1u << 9); (VOID)HwIsr(&dpc); HmPoke(0x3D00000 + 0x201 * 4, 0); }
static VOID CaseFault(VOID)
{
    static const ULONGLONG iova[1] = { 0x100000000ull }; static const ULONG dw[1] = { 16 }; A740_BO *bo; ULONG f = 0, last, ring, faults; ULONGLONG t; A740_RING_WAIT space = { 0 }; NTSTATUS st;
    if (g_N >= 6) ExitProcess(10);
    Program(); bo = MsmBoCreate(0x10000); CHECK(bo != NULL); EscapeSubmit(bo->Handle, TRUE); f = Submit(); CHECK(HwWaitFenceEx(f, 1000, TRUE));
    if (g_N == 3) { g_HmCpHangs = TRUE; f = Submit(); }
    last = HwLastSubmittedFence(); ring = RingWrites(); faults = HwFaultCount();
    if (g_N == 5) {                     /* FSR 0x400 alone is no translation fault: that submit goes on; the pending bit itself is on record */
        HmPoke(0x3DA8058, 0); Fault(0x400); f = Submit(); CHECK(HwReady() && !HwWedged() && FkLogHas("rbbm_err_irq") && HwWaitFenceEx(f, 1000, TRUE)); return;
    }
    Fault(0x402);
    if (g_N == 0) { EscapeSubmit(bo->Handle, FALSE); }
    if (g_N == 1) { st = HwSubmitPrio(0, iova, dw, 1, &f); if (st != STATUS_DEVICE_HARDWARE_ERROR) FAIL("the submit after the fault: %08x", st); }
    if (g_N == 2) {                     /* a caller that does not act on it: the mark is there at once, the watch stops the GPU */
        st = HwSubmitPrioEx(0, NULL, iova, dw, NULL, 1, &f, 0, &space, NULL); if (st != STATUS_DEVICE_HARDWARE_ERROR) FAIL("the submit after the fault: %08x", st);
        CHECK(HwWedged()); t = FkNow(); CHECK(!HwWaitFenceEx(last + 1, 5000, TRUE)); if (FkNow() - t > 100000) FAIL("a wait after the fault took %llu ms", (FkNow() - t) / 10000);
        FkSleep(1500);
    }
    if (g_N == 3) { t = FkNow(); CHECK(!HwWaitFenceEx(f, 100, TRUE)); if (FkNow() - t > 50000000) FAIL("the wait took %llu ms", (FkNow() - t) / 10000); g_HmCpHangs = FALSE; }
    if (g_N == 4) FkSleep(1500);        /* nobody submits or waits */
    if (HwReady() || !HwWedged()) FAIL("after the fault: ready %u, wedged %u", HwReady(), HwWedged());
    CHECK(Param(L"DeadWhy") == PipaDeadHang && Param(L"GpuState") == PipaGpuDead);
    if (HwLastSubmittedFence() != last || RingWrites() != ring) FAIL("work went to the ring after the fault: fence %u, not %u", HwLastSubmittedFence(), last);
    if (g_N <= 2 && (!FkLogHas("fault(rbbm_err_irq)") || FkLogHas("fault(stopped)"))) FAIL("the first record of the fault is missing or was written over");
    if (g_N != 3) CHECK(HwFaultCount() == faults);
    Poke(bo->Handle);
}
static VOID CaseEvict(VOID)             /* memory that a program has at an address of the GPU is not swapped out: a shader may use it without naming it in a submit */
{
    A740_BO *bo; ULONG i; if (g_N >= 1) ExitProcess(10);
    Program(); bo = MsmBoCreate(0x100000); CHECK(bo != NULL); bo->IsCompositorBo = FALSE; /* here every process looks like dwm */ EscapeSubmit(bo->Handle, TRUE); FkSleep(100);
    CHECK(!IsListEmpty(&bo->Vmas) && bo->Mdl != NULL && !bo->Evicted);
    for (i = 0; i < 3; i++) { SIZE_T n = MsmShrinkEvict(0x4000000, 0); if (n != 0 || bo->Evicted || bo->Mdl == NULL) FAIL("%llu bytes are swapped out, evicted %u", (ULONGLONG)n, bo->Evicted); EscapeSubmit(bo->Handle, TRUE); FkSleep(100); }
}
static ULONGLONG Asked(ULONG param)    /* DRM_MSM_GET_PARAM, the way the libraries ask */
{
    static DECLSPEC_ALIGN(8) struct topazgpu_escape e; struct drm_msm_param *p = (struct drm_msm_param *)e.data; NTSTATUS st;
    RtlZeroMemory(&e, sizeof(e)); e.magic = TOPAZGPU_ESC_MAGIC; e.nr = DRM_COMMAND_BASE + DRM_MSM_GET_PARAM; e.size = sizeof(*p); p->pipe = MSM_PIPE_3D0; p->param = param; p->value = 0xDEADBEEFull;
    st = MsmEscape(&e, g_Dev); if (!NT_SUCCESS(st) || e.ret != 0) FAIL("parameter 0x%x: %08x, %d", param, st, e.ret); return p->value;
}
static VOID CaseParams(VOID)            /* what Turnip builds its addresses of the tile memory from: base 0 as Linux says for the A650, and nothing of a program below it is in the way */
{
    ULONG i; ULONGLONG base, size;
    if (g_N >= 1) ExitProcess(10);
    Program(); base = Asked(MSM_PARAM_GMEM_BASE); size = Asked(MSM_PARAM_GMEM_SIZE);
    if (base != 0 || size != 0x120000) FAIL("the tile memory is told as 0x%llx + 0x%llx", base, size);
    CHECK(Asked(MSM_PARAM_CHIP_ID) == 0x06050002 && Asked(MSM_PARAM_GPU_ID) == 650 && Asked(MSM_PARAM_VA_START) >= base + size);
    for (i = 0; i < g_FkWriteCount; i++) if (g_FkWrites[i].Pa >= 0x3D00000 + 0xE0B * 4 && g_FkWrites[i].Pa <= 0x3D00000 + 0xE0E * 4) FAIL("UCHE_GMEM_RANGE is written");
}
/* the copy of a window whose frame is not ready.  N 0: the program needs longer than Windows is kept waiting; 1: it is done after 100 ms; 2: the GPU has been stopped; 3: ready */
static PULONG g_From; static ULONG g_FinishMs = 100;
static VOID Finish(PVOID c) { UNREFERENCED_PARAMETER(c); FkSleep(g_FinishMs); g_From[0] = 0x00ABCDEF; g_HmCpHangs = FALSE; (VOID)Submit(); /* the CP of the test looks at the ring when somebody rings */ }
static HANDLE Window(A740_BO *bo)
{
    static struct topazgpu_alloc desc; DXGKARG_CREATEALLOCATION ca; DXGK_ALLOCATIONINFO ai;
    RtlZeroMemory(&desc, sizeof(desc)); desc.magic = TOPAZGPU_ALLOC_MAGIC; desc.kind = TOPAZGPU_ALLOC_UMD; desc.width = desc.height = 64; desc.pitch = 256; desc.format = 21; desc.size = 0x4000; desc.bo = bo->Handle;
    RtlZeroMemory(&ca, sizeof(ca)); RtlZeroMemory(&ai, sizeof(ai)); ca.NumAllocations = 1; ca.pAllocationInfo = &ai; ai.pPrivateDriverData = &desc; ai.PrivateDriverDataSize = sizeof(desc);
    CHECK(g_FkDdi.DxgkDdiCreateAllocation(g_Ctx, &ca) == STATUS_SUCCESS && ((A740_ALLOCATION *)ai.hAllocation)->Bo == bo); return ai.hAllocation;
}
static VOID CaseCopy(VOID)
{
    static A740_CMD cmd[4]; static ULONG dma[64]; DXGK_ALLOCATIONLIST list[3]; D3DDDI_PATCHLOCATIONLIST patch[4]; DXGKARG_PRESENT p; DXGKARG_SUBMITCOMMAND s; A740_BO *from, *to; PULONG d; ULONGLONG t, ms; ULONG i, done; NTSTATUS st;
    if (g_N >= 4) ExitProcess(10);
    Program(); from = MsmBoCreate(0x4000); to = MsmBoCreate(0x4000); CHECK(from != NULL && to != NULL); EscapeSubmit(from->Handle, TRUE);
    g_From = (PULONG)MsmBoMapKernelVa(from); d = (PULONG)MsmBoMapKernelVa(to); CHECK(g_From != NULL && d != NULL); for (i = 0; i < 4096; i++) { g_From[i] = 0x00102030 + i; d[i] = 0; }
    RtlZeroMemory(list, sizeof(list)); list[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation = Window(from); list[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation = Window(to);
    if (g_N < 3) { g_HmCpHangs = TRUE; EscapeSubmit(from->Handle, 3); }
    if (g_N == 1) (VOID)FkThread("finish", Finish, NULL);
    if (g_N == 2) { HwPipaKill(PipaDeadHot); CHECK(HwWedged()); }
    RtlZeroMemory(&p, sizeof(p)); p.Flags.Blt = 1; p.pAllocationList = list; p.pDmaBuffer = dma; p.DmaSize = sizeof(dma); p.pDmaBufferPrivateData = cmd; p.DmaBufferPrivateDataSize = sizeof(cmd); p.pPatchLocationListOut = patch; p.PatchLocationListOutSize = 4;
    p.SrcRect.right = p.SrcRect.bottom = p.DstRect.right = p.DstRect.bottom = 64;
    t = FkNow(); st = g_FkDdi.DxgkDdiPresent(NULL, &p); ms = (FkNow() - t) / 10000;
    if (st != STATUS_SUCCESS) FAIL("DxgkDdiPresent answers %08x after %llu ms", st, ms);
    if (g_N == 0 ? ms < 240 || ms > 300 : g_N == 1 ? ms < 90 || ms > 130 : ms > 5) FAIL("DxgkDdiPresent took %llu ms", ms);
    CHECK(cmd[0].Op == A740_CMD_BLT && dma[0] == A740_CMD_BLT && p.pDmaBuffer == dma + 2 && p.pDmaBufferPrivateData == cmd + 1);
    RtlZeroMemory(&s, sizeof(s)); s.pDmaBufferPrivateData = cmd; s.DmaBufferPrivateDataSize = sizeof(cmd); s.DmaBufferPrivateDataSubmissionEndOffset = sizeof(A740_CMD); s.SubmissionFenceId = 77; done = g_FkCompleted;
    CHECK(g_FkDdi.DxgkDdiSubmitCommand(g_Ctx, &s) == STATUS_SUCCESS); FkSleep(400);
    for (i = 0; i < 4096; i++) if ((d[i] & 0xFFFFFF) != (g_From[i] & 0xFFFFFF)) FAIL("point %u of the window is %06x, not %06x", i, d[i], g_From[i]);
    if (g_N == 1) CHECK((d[0] & 0xFFFFFF) == 0xABCDEF);
    CHECK(g_FkCompleted > done); CHECK(HwWedged() == (g_N == 2));     /* a late frame alone stops nothing */
    if (g_N == 0) { g_HmCpHangs = FALSE; EscapeSubmit(from->Handle, TRUE); }
}
/* a window of the flip model whose frame goes to dwm.  N 0: not finished after 100 ms; 1: finished after 50 ms; 2: the GPU has been stopped; 3: ready; 4: late 300 times */
static VOID CaseFlip(VOID)
{
    DXGK_ALLOCATIONLIST list[3]; DXGKARG_PRESENT p; A740_BO *bo; ULONGLONG t, ms; ULONG i, late = g_N == 0 ? 1 : g_N == 4 ? 300 : 0; NTSTATUS st;
    if (g_N >= 5) ExitProcess(10);
    Program(); bo = MsmBoCreate(0x4000); CHECK(bo != NULL); EscapeSubmit(bo->Handle, TRUE); g_From = (PULONG)MsmBoMapKernelVa(bo); CHECK(g_From != NULL); g_FinishMs = 50;
    RtlZeroMemory(list, sizeof(list)); list[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation = Window(bo);
    if (g_N != 3) { g_HmCpHangs = TRUE; EscapeSubmit(bo->Handle, 3); }
    if (g_N == 1) (VOID)FkThread("finish", Finish, NULL);
    if (g_N == 2) { HwPipaKill(PipaDeadHot); CHECK(HwWedged()); }
    for (i = 0; i < (g_N == 4 ? 300u : 1u); i++) {
        RtlZeroMemory(&p, sizeof(p)); p.Flags.RedirectedFlip = 1; p.pAllocationList = list; bo->PresentedDwmSubmitSeq = 0;
        t = FkNow(); st = g_FkDdi.DxgkDdiPresent(NULL, &p); ms = (FkNow() - t) / 10000;
        if (st != STATUS_SUCCESS) FAIL("DxgkDdiPresent answers %08x after %llu ms", st, ms);
        if (late ? ms < 95 || ms > 130 : g_N == 1 ? ms < 45 || ms > 70 : ms > 5) FAIL("DxgkDdiPresent took %llu ms", ms);
        if (bo->PresentedDwmSubmitSeq == 0) FAIL("flip %u: the picture is not marked as handed to dwm", i + 1);
    }
    FkSleep(2100); if (Param(L"FlipLate") != late) FAIL("FlipLate is %u, not %u", Param(L"FlipLate"), late);
    CHECK(FkLogHas("goes to dwm unfinished") == (late != 0) && HwWedged() == (g_N == 2));
    if (g_N == 4) CHECK(FkLogHas("flip 8 goes") && !FkLogHas("flip 9 goes") && FkLogHas("flip 256 goes") && !FkLogHas("flip 257 goes"));
}
/* the screen turns: the old picture stays until there is a real one, 500 ms at most.  A picture is one colour here, so that its direction does not matter */
static PUCHAR g_Pixels[3]; static HANDLE g_Pic[3];
#define PIC_PAGES 5063u                 /* 7200 * 2880 */
static VOID Picture(ULONG i, ULONG colour, HANDLE process)
{
    static ULONGLONG pt[PIC_PAGES]; static DXGK_PTE pte[PIC_PAGES]; static struct topazgpu_alloc desc; DXGKARG_CREATEALLOCATION ca; DXGK_ALLOCATIONINFO ai; DXGKARG_BUILDPAGINGBUFFER bp; PHYSICAL_ADDRESS zero = { 0 }, high; ULONG k;
    high.QuadPart = -1; desc.magic = TOPAZGPU_ALLOC_MAGIC; desc.kind = D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE; desc.width = 1800; desc.height = 2880; desc.pitch = 7200; desc.format = 21; desc.size = PIC_PAGES * 4096; desc.flags = TOPAZGPU_ALLOC_F_PRIMARY;
    RtlZeroMemory(&ca, sizeof(ca)); RtlZeroMemory(&ai, sizeof(ai)); ca.NumAllocations = 1; ca.pAllocationInfo = &ai; ca.pPrivateDriverData = &desc; ca.PrivateDriverDataSize = sizeof(desc); CHECK(g_FkDdi.DxgkDdiCreateAllocation(g_Ctx, &ca) == STATUS_SUCCESS); g_Pic[i] = ai.hAllocation;
    g_Pixels[i] = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(PIC_PAGES * 4096, zero, high, zero, MmCached); CHECK(g_Pixels[i] != NULL); for (k = 0; k < PIC_PAGES * 1024; k++) ((PULONG)g_Pixels[i])[k] = colour;
    RtlZeroMemory(&bp, sizeof(bp)); bp.Operation = DXGK_OPERATION_UPDATE_PAGE_TABLE; bp.UpdatePageTable.PageTableAddress.CpuVirtual = pt; bp.UpdatePageTable.pPageTableEntries = pte; bp.UpdatePageTable.NumPageTableEntries = PIC_PAGES;
    bp.UpdatePageTable.hProcess = process; bp.UpdatePageTable.UpdateMode = DXGK_PAGETABLEUPDATE_CPU_VIRTUAL; bp.UpdatePageTable.FirstPteVirtualAddress = 0x40000000ull * (i + 1); bp.UpdatePageTable.hAllocation = g_Pic[i];
    RtlZeroMemory(pte, sizeof(pte)); for (k = 0; k < PIC_PAGES; k++) { pte[k].Valid = 1; pte[k].PageAddress = (ULONGLONG)(MmGetPhysicalAddress(g_Pixels[i]).QuadPart >> 12) + k; }
    CHECK(g_FkDdi.DxgkDdiBuildPagingBuffer(g_Ctx, &bp) == STATUS_SUCCESS); CHECK(((A740_ALLOCATION *)g_Pic[i])->PtVa != NULL);
}
static VOID Show(ULONG i, BOOLEAN modeChange) { DXGKARG_SETVIDPNSOURCEADDRESS a; RtlZeroMemory(&a, sizeof(a)); a.hAllocation = g_Pic[i]; a.PrimaryAddress.QuadPart = 0x40000000ll * (i + 1); a.Flags.ModeChange = modeChange; CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiSetVidPnSourceAddress(g_Ctx, &a))); }
static VOID Turn(D3DKMDT_VIDPN_PRESENT_PATH_ROTATION r) { DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH a; RtlZeroMemory(&a, sizeof(a)); a.VidPnPresentPathInfo.ContentTransformation.Rotation = r; CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiUpdateActiveVidPnPresentPath(g_Ctx, &a))); }
static VOID Drop(ULONG i) { DXGKARG_DESTROYALLOCATION d; RtlZeroMemory(&d, sizeof(d)); d.NumAllocations = 1; d.pAllocationList = &g_Pic[i]; CHECK(NT_SUCCESS(g_FkDdi.DxgkDdiDestroyAllocation(g_Ctx, &d))); MmFreeContiguousMemorySpecifyCache(g_Pixels[i], PIC_PAGES * 4096, MmCached); }
static VOID Sees(ULONG colour, PCSTR when) { PULONG fb = (PULONG)HmMemory(0x9C000000, 1); ULONG is = fb[1440 * 1800 + 900] & 0xFFFFFF; if (is != colour) FAIL("%s: the screen shows %06x, not %06x", when, is, colour); }
static VOID CaseTurn(VOID)
{
    enum { OLD = 0xC0C0C0, BLACK = 0, NEW = 0x4080FF }; DXGKARG_CREATEPROCESS cp; DXGKARG_COMMITVIDPN cv; ULONG w, i;
    if (g_N >= 8) ExitProcess(10);
    Up(); RtlZeroMemory(&cp, sizeof(cp)); CHECK(g_FkDdi.DxgkDdiCreateProcess(g_Ctx, &cp) == STATUS_SUCCESS);
    RtlZeroMemory(&cv, sizeof(cv)); cv.hFunctionalVidPn = (D3DKMDT_HVIDPN)1; g_FkPinnedHz = 120; (VOID)g_FkDdi.DxgkDdiCommitVidPn(g_Ctx, &cv); Visible(TRUE);
    Picture(0, OLD, cp.hKmdProcess); Picture(1, BLACK, cp.hKmdProcess); Picture(2, NEW, cp.hKmdProcess); w = g_FkWriteCount;
    Show(0, FALSE); FkSleep(1000); Sees(OLD, "before the turn");
    if (g_N == 0) { Show(1, FALSE); FkSleep(100); Sees(BLACK, "a black picture without a turn"); Turn(D3DKMDT_VPPR_ROTATE180); FkSleep(2000); Sees(BLACK, "a turn of a black picture"); Show(2, FALSE); FkSleep(100); Sees(NEW, "a picture"); }
    else Turn(D3DKMDT_VPPR_ROTATE180);
    if (g_N == 1) { for (i = 0; i < 9; i++) { Show(1, FALSE); FkSleep(50); Sees(OLD, "black in the first 450 ms"); } FkSleep(200); Sees(BLACK, "650 ms after the turn"); }      /* no picture of before without end */
    if (g_N == 2) { Show(1, FALSE); FkSleep(50); Sees(OLD, "black"); Show(2, FALSE); FkSleep(50); Sees(NEW, "a real picture"); Show(1, FALSE); FkSleep(50); Sees(BLACK, "black after the real picture"); }
    if (g_N == 3) { Show(1, FALSE); FkSleep(50); Drop(0); FkSleep(50); Sees(OLD, "the old surface is gone"); Drop(1); FkSleep(1000); Sees(OLD, "both are gone"); Show(2, FALSE); FkSleep(50); Sees(NEW, "a real picture"); }
    if (g_N == 4) { Show(2, TRUE); FkSleep(100); Sees(OLD, "a surface that is only bound"); Show(2, FALSE); FkSleep(50); Sees(NEW, "its first picture"); }
    if (g_N == 5) { Show(2, TRUE); FkSleep(650); Sees(NEW, "only bound, but the time is over"); }
    if (g_N == 6) { Show(1, FALSE); FkSleep(50); Power(0, PowerDeviceD3); FkSleep(100); Power(0, PowerDeviceD0); Visible(TRUE); Show(2, TRUE); FkSleep(100); Sees(NEW, "off and on again: nothing is held"); }
    CHECK(g_FkWriteCount == w && HwReady() && HmIntfClean());
    if (g_N == 7) { Show(1, FALSE); FkSleep(50); CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); if (FkTimersLeft() != 0) FAIL("%u timers are left after the stop", FkTimersLeft()); Drop(0); Drop(1); Drop(2); FkSleep(2000); }       /* the stop comes while the picture is held */
}

#ifndef WD_BASE
/* ---- the stop that also switches off the power of the GPU (Parameters\PowerOff) ---- */
static const struct { ULONGLONG Pa; ULONG Bits, Value, Stage; } kOff[] = {      /* every new write, in this order, and the mark that has to be on the disk before it */
    { 0x3D00000 + 0x3C45 * 4, ~0u, 2, PipaStOffBusAll }, { 0x3D7E100, ~0u, 0, PipaStOffSlumber }, { 0x3D8EC40, ~0u, 0, PipaStOffFence }, { 0x3D8EC1C, ~0u, 1, PipaStOffRsc }, { 0x3D8EC1C, ~0u, 0, PipaStOffRsc },
    { 0x3D9100C, 1, 1, PipaStOffGx }, { 0x3D91508, 1, 1, PipaStOffClamp }, { 0x3D91078, 1, 0, PipaStOffClock }, { 0x3D91098, 1, 0, PipaStOffClock + 1 }, { 0x3D9109C, 1, 0, PipaStOffClock + 2 },
    { 0x3D95000, 1, 0, PipaStOffClock + 3 }, { 0x171154, 1, 0, PipaStOffClock + 4 }, { 0x171018, 1, 0, PipaStOffCx }, { 0x17100C, 1, 0, PipaStOffCx }, { 0x3D9106C, 1, 1, PipaStOffCx } };
static ULONG g_New;
static VOID NewOne(ULONGLONG pa, ULONG v)
{
    if (g_New == RTL_NUMBER_OF(kOff)) FAIL("one write too many: 0x%X to 0x%llx", v, pa);
    if (pa != kOff[g_New].Pa || (v & kOff[g_New].Bits) != kOff[g_New].Value) FAIL("new write %u is 0x%X to 0x%llx, not 0x%X to 0x%llx", g_New, v, pa, kOff[g_New].Value, kOff[g_New].Pa);
    if (Param(L"Stage") != kOff[g_New].Stage) FAIL("the mark before 0x%llx is 0x%X, not 0x%X", pa, Param(L"Stage"), kOff[g_New].Stage);
    g_New++;
}
static ULONG Count(ULONG from, ULONGLONG pa, ULONG value) { ULONG i, n = 0; for (i = from; i < g_FkWriteCount; i++) if (g_FkWrites[i].Pa == pa && (ULONG)g_FkWrites[i].Value == value) n++; return n; }
static VOID CasePowerOff(VOID)          /* end: PowerOffEnd.  news: how many of the new writes were done.  sent: PREP_SLUMBER went out */
{
    static const struct { ULONG Fault, End, News, Sent; PCSTR What; } k[] = {
        { HmGood, PipaOffOk, 14, 1, "all good" }, { HmBusClientsStand, PipaOffBus, 0, 0, "the bus does not stop taking work" }, { HmBusAllStands, PipaOffBus, 1, 0, "the bus does not empty" },
        { HmCxStays, PipaOffCx, 14, 1, "somebody else holds CX" }, { HmNoSign, PipaOffNoSign, 0, 0, "0x1540 never says on" }, { HmGxStays, PipaOffGx, 5, 1, "GX stays on" },
        { HmCxBusy, PipaOffCxBusy, 2, 1, "the GMU sees the GPU busy" }, { HmRscAwake, PipaOffRsc, 4, 1, "the RSC does not sleep" }, { HmGmuNotIdle, PipaOffGmuBusy, 0, 0, "the GMU is not at its idle level" },
        { HmCxBack, PipaOffCxBack, 14, 1, "CX comes on again" } };
    static const ULONG act[4] = { GmuSilent, GmuNo, GmuError, GmuForeignOnly }, tcs[4] = { 0x346, 0x3EE, 0x496, 0x53E };
    ULONG w, h, f, end, news, sent, i, n = g_N, fault = n < 9 ? n : n == 26 ? 9 : 99; PCSTR what;
    static const struct { ULONG Stage, News, Sent; } mark[] = {     /* the disk does not take this mark: how far it goes */
        { PipaStOffOob, 0, 0 }, { PipaStOffBusClients, 0, 0 }, { PipaStOffBusAll, 0, 0 }, { PipaStOffSlumber, 1, 0 }, { PipaStOffFence, 1, 1 }, { PipaStOffRsc, 2, 1 }, { PipaStOffGx, 4, 1 }, { PipaStOffClamp, 5, 1 },
        { PipaStOffClock, 6, 1 }, { PipaStOffClock + 1, 7, 1 }, { PipaStOffClock + 2, 8, 1 }, { PipaStOffClock + 3, 9, 1 }, { PipaStOffClock + 4, 10, 1 }, { PipaStOffCx, 11, 1 }, { PipaStOffDone, 14, 1 } };
    const BOOLEAN disk = n >= 27; ULONG before;     /* before: the stop of before is done, 0x0808 and 0x0043; only while OOB is held */
    if (n >= 27 + RTL_NUMBER_OF(mark)) ExitProcess(10);
    if (n == 25) {                      /* without the permission, or with another number: not one new write, no new mark, the stop of before */
        FkRegSet(PARAMS, L"PowerOff", PIPA_POWEROFF_OK + 1); g_HmNewWrite = NewOne; Up(); CHECK(Param(L"PowerOff") == 0); f = Submit(); CHECK(HwWaitFenceEx(f, 1000, TRUE)); w = g_FkWriteCount; h = g_FkHfiCount;
        CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS && g_New == 0 && g_FkHfiCount == h && Param(L"PowerOffEnd") == 0xDEAD && Param(L"Stage") < PipaStOffOob && Count(w, 0x3D00000 + 0x808 * 4, 3) == 1); return;
    }
    if (fault < 10) { end = k[fault].End; news = k[fault].News; sent = k[fault].Sent; what = k[fault].What; }
    else if (disk) { end = PipaOffDisk; news = mark[n - 27].News; sent = mark[n - 27].Sent; what = "a mark does not get to the disk"; }
    else if (n < 13) { end = PipaOffSlumber; news = 1; sent = 1; what = "no good answer to PREP_SLUMBER"; }
    else if (n < 17) { end = PipaOffVotes; news = 2; sent = 1; what = "a vote is under way"; }
    else if (n == 24) { end = PipaOffOk; news = 14; sent = 1; what = "a foreign message before the answer"; }
    else { end = PipaOffBusy; news = 0; sent = 0; what = "the GPU is not healthy or not idle"; }
    news += sent;                       /* the power counter of the GMU, off right before PREP_SLUMBER: not in the numbers above */
    if (n < 9) g_HmFault = k[n].Fault == HmNoSign ? HmNoSign : HmGood;
    FkRegSet(PARAMS, L"PowerOff", PIPA_POWEROFF_OK); g_HmNewWrite = NewOne; Up(); CHECK(Param(L"PowerOff") == 0 && Param(L"PowerOffEnd") == PipaOffNone && g_New == 0);
    for (i = 0, f = 0; i < 60; i++) f = Submit(); CHECK(HwWaitFenceEx(f, 1000, TRUE));
    if (fault < 10) g_HmFault = k[fault].Fault;
    if (n >= 9 && n < 13) { g_HmGmu = act[n - 9]; g_HmGmuFrom = g_FkHfiCount; }
    if (n >= 13 && n < 17) HmPoke(0x3DE0000 + 4 * tcs[n - 13], 0);
    if (n == 17) { g_HmCpHangs = TRUE; (VOID)Submit(); }
    if (n == 18) HmPoke(0x3DA8058, 2);
    if (n == 19) HmPoke(0x3D00000 + 0x201 * 4, 1u << 9);
    if (n == 20) HmPoke(0x3D00000 + 0x84F * 4, 0);
    if (n == 21) { HwPipaKill(PipaDeadHang); end = PipaOffNone; what = "dead"; }
    if (n == 22) { HwPipaKill(PipaDeadHot); end = PipaOffNone; what = "too hot"; }
    if (n == 23) { FkSleep(3000); CHECK(HwReady()); g_HmFault = HmGood; end = PipaOffOk; news = 15; sent = 1; what = "after 3 s of rest"; }
    if (n == 24) { g_HmGmu = GmuForeign; g_HmGmuFrom = g_FkHfiCount; }
    if (disk) g_FkStageFails = mark[n - 27].Stage;
    before = end == PipaOffBusy || end == PipaOffNoSign || n == 27;
    w = g_FkWriteCount; h = g_FkHfiCount;
    CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); CHECK(!HwReady()); g_FkStageFails = 0;
    if (Param(L"PowerOffEnd") != end || g_New != news || g_FkHfiCount - h != sent) FAIL("%s: PowerOffEnd %u, not %u; %u new writes, not %u; %u messages, not %u", what, Param(L"PowerOffEnd"), end, g_New, news, g_FkHfiCount - h, sent);
    if (n != 21 && n != 22) {           /* OOB held: the stop of before.  Released: neither 0x0808 nor 0x0043 */
        if (Count(w, 0x3D00000 + 0x808 * 4, 3) != before || Count(w, 0x3D00000 + 0x43 * 4, 1) != before) FAIL("%s: 0x0808 = 3 %u times, 0x0043 = 1 %u times", what, Count(w, 0x3D00000 + 0x808 * 4, 3), Count(w, 0x3D00000 + 0x43 * 4, 1));
        if (Count(w, 0x3D7E000, 1) != 1) FAIL("%s: the GMU is not stopped", what);
        CHECK((HmPeek(0x3DA8030) & PIPA_TCR_CLOSED) == PIPA_TCR_CLOSED && (HmPeek(0x3DA9030) & PIPA_TCR_CLOSED) == PIPA_TCR_CLOSED);
        CHECK(HmPeek(0x3D00000 + 0x3C45 * 4) == 0);
    }
    if ((HmPeek(0x3D9106C) >> 31) != (end != PipaOffOk && n != 26 + RTL_NUMBER_OF(mark))) FAIL("%s: 0x106C is 0x%x", what, HmPeek(0x3D9106C));
    if (sent) CHECK(Param(L"SlumberCode") == (n == 9 || n == 12 ? 0xFFFFFFFF : n == 10 || n == 11 ? Param(L"SlumberCode") : 0) && Param(L"SlumberUs") != 0xDEAD && Param(L"SlumberState") == 0 && Param(L"SlumberCxBusy") == (n == 6 ? 1u << 23 : 0) && Param(L"GxOn100C") >> 31 == 1);
    if (sent && end != PipaOffSlumber && end != PipaOffCxBusy && news > 2) CHECK(Param(L"RsccSets") == (n >= 13 && n < 17 ? 0xF & ~(1u << (n - 13)) : 0xF));
    if (end == PipaOffOk) CHECK((Param(L"CxEnd106C") | Param(L"CxEnd1540")) >> 31 == 0 && Param(L"CxEndUs") >= 5000000 && Param(L"CxOffUs") < 1000000 && (Param(L"RscStatus0") & 1u << 16) && Param(L"GxOff1010") == 1u << 15);
    if (end == PipaOffCxBack) CHECK((Param(L"CxOff106C") | Param(L"CxOff1540")) >> 31 == 0 && (Param(L"CxEnd106C") & Param(L"CxEnd1540")) >> 31 == 1);
    if (end == PipaOffOk) CHECK(Param(L"Stage") == PipaStOffDone && (Param(L"CxOn106C") & Param(L"CxOn1540")) >> 31 == 1 && (Param(L"CxOff106C") | Param(L"CxOff1540")) >> 31 == 0 && (HmPeek(0x171004) & 1) == 1);
    Mark(); FkSleep(3000); CHECK(!HwStart()); CHECK(StartDevice() != STATUS_SUCCESS); CHECK(HwReadTsens() == 0); Quiet("after the stop");
    (VOID)g_FkDdi.DxgkDdiRemoveDevice(g_Ctx); g_FkDdi.DxgkDdiUnload(); Quiet("unload"); CHECK(g_FkContiguous == 0);
    FkFresh(); g_HmNewWrite = NULL; g_HmFault = HmGood; FkRegSet(PARAMS, L"Armed", PIPA_ARMED); FkRegSet(PARAMS, L"Aperture", PIPA_APERTURE_OK); FkRegSet(PARAMS, L"PowerOff", PIPA_POWEROFF_OK);
    if (Load() == STATUS_SUCCESS) FAIL("%s: the driver loads again", what); CHECK(Param(L"LoadStatus") == (n == 21 || n == 22 ? PipaLoadDead : PipaLoadSecond)); Quiet("the next load");
}
static VOID CasePowerOffLevel(VOID)     /* power off with the lines above 305 MHz: from any proven line, and refused with OOB still held after a lost vote or without a proof */
{
    static const struct { ULONG Max, Start; PCSTR Way; ULONG Line, Good; PCSTR What; } k[] = {
        { 7, 1, "", 1, 1, "line 1" }, { 5, 5, "", 5, 1, "line 5 from the start" }, { 7, 1, "2345", 5, 1, "line 5 by command" }, { 7, 1, "234567", 7, 1, "line 7 by command" },
        { 7, 1, "234561", 1, 0, "a silent vote for line 6, then 305 is proven" }, { 5, 5, "1", 1, 0, "no answer to the step down on heat" }, { 5, 5, "1", 1, 0, "the step down on heat is answered, PLL0 stays" },
        { 5, 5, "1", 1, 1, "the step down on heat" }, { 7, 1, "2345671", 1, 1, "the step down on heat after a command" }, { 7, 1, "23456711", 1, 0, "the step down on heat after a command: the second try is answered" },
        { 5, 5, "", 5, 1, "a PLL0 that shows nothing from the start on" }, { 7, 1, "2", 2, 0, "the stop comes right after a vote without an answer" } };
    ULONG n = g_N, w, h, i, good, line; PCSTR what; CHAR way[16]; const ULONG race = RTL_NUMBER_OF(k);
    if (n >= race + 40) ExitProcess(10);
    FkRegSet(PARAMS, L"PowerOff", PIPA_POWEROFF_OK); g_HmNewWrite = NewOne; if (n == 10) g_HmPllKhz = 340000;
    if (n < race) UpAt(k[n].Max, k[n].Start); else UpAt(7, 1);
    if (n == 2) Goes(ASK(1, 5), 6500);
    if (n == 3 || n == 4 || n == 8 || n == 9) { Goes(ASK(1, 5), 6500); if (n == 4) { g_HmGmu = GmuSilent; g_HmGmuFrom = g_FkHfiCount; g_HmGmuCount = 1; } Goes(ASK(2, 6), 4000); if (n != 4) Goes(ASK(3, 7), 3000); }
    if (n == 5 || n == 9) { g_HmGmu = GmuSilent; g_HmGmuFrom = g_FkHfiCount; g_HmGmuCount = 1; }
    if (n == 6) { g_HmPllKhz = 525000; g_HmPllFrom = 5; }
    if (n >= 5 && n <= 9) { g_HmTemp[0] = T(800); FkSleep(5000); }
    if (n < race && n != 11) { Path(k[n].Way, k[n].What); CHECK(HwReady()); }
    if (n < 4 || n == 7 || n == 8 || n == 10) On1(k[n].Line, k[n].What);
    if (n >= 11) {                      /* a command on its way: the stop comes at any moment of it, also before it is read and after the last step */
        if (n == 11) { g_HmGmu = GmuSilent; g_HmGmuFrom = g_FkHfiCount; g_HmGmuCount = 1; }
        h = g_FkHfiCount; Ask(ASK(1, 5)); if (n == 11) { for (i = 0; i < 200 && g_FkHfiCount == h; i++) FkSleep(10); CHECK(g_FkHfiCount > h); } else FkSleep((n - race) * 137);
    }
    g_Work = FALSE; for (i = 0; i < 50 && !FkThreadDone(g_Worker); i++) FkSleep(1); CHECK(FkThreadDone(g_Worker));
    w = g_FkWriteCount; good = n < race ? k[n].Good : 1; what = n < race ? k[n].What : "a command on its way";
    CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); CHECK(!HwReady());
    for (h = 5, i = 0; h < g_FkHfiCount && g_FkHfi[h].Id == 30; h++) if (i < sizeof(way) - 1) way[i++] = (CHAR)('0' + g_FkHfi[h].Word[1]);
    way[i] = 0; line = i == 0 ? (n < race ? k[n].Start : 1) : way[i - 1] - '0';
    if (n >= race) { if (strncmp(way, "2345", i) != 0 || i > 4) FAIL("%s: the way is %s", what, way); } else if (n != 11 && strcmp(way, k[n].Way) != 0) FAIL("%s: the way is %s, not %s", what, way, k[n].Way);
    if (n == 11 && way[0] != '2') FAIL("%s: the way is %s", what, way);
    if (g_FkHfiCount - h != good || (good && g_FkHfi[h].Id != 33)) FAIL("%s: %u messages after the votes", what, g_FkHfiCount - h);
    if (g_HmLine != line) FAIL("%s: the GMU was on line %u, not on %u", what, g_HmLine, line);
    if (Param(L"PowerOffEnd") != (good ? PipaOffOk : PipaOffBusy) || g_New != (good ? 15u : 0u)) FAIL("%s from line %u: PowerOffEnd %u, %u new writes", what, line, Param(L"PowerOffEnd"), g_New);
    if (Count(w, 0x3D00000 + 0x808 * 4, 3) != !good || Count(w, 0x3D7E000, 1) != 1) FAIL("%s: not the stop it should be", what);
    if (good) CHECK(Param(L"Stage") == PipaStOffDone && HmPeek(0x3D9106C) >> 31 == 0); else CHECK(Param(L"Stage") < PipaStOffOob && HmPeek(0x3D9106C) >> 31 == 1);
    Mark(); FkSleep(3000); CHECK(!HwStart()); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("after the stop");
}
static VOID CaseRacePowerOff(VOID)      /* M 1 always: StopDevice, a kill never switches the power off.  A step (M 4: down) and the stop, which comes at the N-th wait or stall of the step.  M 8: the GMU does not answer the vote */
{
    ULONG votes = 0; if (g_M & 8) { g_HmGmu = GmuSilent; g_HmGmuFrom = 5; }
    g_Warm = g_Level = TRUE; FkRegSet(PARAMS, L"StartGpuLevel", 4); FkRegSet(PARAMS, L"PowerOff", PIPA_POWEROFF_OK); g_HmNewWrite = NewOne; Choose(5, 2, 5); Race();
    while (5 + votes < g_FkHfiCount && g_FkHfi[5 + votes].Id == 30) votes++;
    if (votes != 0 && (g_M & 8)) { if (Param(L"PowerOffEnd") != PipaOffBusy || g_New != 0 || g_FkHfiCount != 5 + votes) FAIL("after a silent vote: PowerOffEnd %u, %u new writes, %u messages", Param(L"PowerOffEnd"), g_New, g_FkHfiCount); }
    else if (!(g_M & 8) && (Param(L"PowerOffEnd") != PipaOffOk || g_New != 15 || g_FkHfiCount != 6 + votes)) FAIL("%u votes: PowerOffEnd %u, %u new writes, %u messages", votes, Param(L"PowerOffEnd"), g_New, g_FkHfiCount);
}
/* a thread that waits for a frame reads the core of the GPU; at its N-th read the frame gets done after all, and the stop with power off comes.  It must
 * not take the mapping of the core away before that thread is out.  M 1 always: StopDevice; 2: the thread is held up for 3 s; 4: it waits 50 ms, not 500.
 * 8: the frame never gets done.  A hang is recorded only if the time of the wait was over when the stop came; without one the power goes off if the frame is there */
static VOID CaseRacePowerOffRead(VOID)
{
    ULONG end, dead; BOOLEAN late; g_Heals = (g_M & 8) == 0; FkRegSet(PARAMS, L"PowerOff", PIPA_POWEROFF_OK); g_HmNewWrite = NewOne; Race();
    end = Param(L"PowerOffEnd"); dead = Param(L"DeadWhy"); late = g_KillAt - g_WaitAt >= (g_M & 4 ? 50 : 500) * 10000ull;
    if (dead != 0 && (dead != PipaDeadHang || !late)) FAIL("DeadWhy %u, and the stop came %llu ms after the begin of the wait", dead, (g_KillAt - g_WaitAt) / 10000);
    if (late && !g_Heals && dead != PipaDeadHang) FAIL("a hang is not recorded because the stop came");
    if (dead != 0 ? (end != PipaOffBusy && end != PipaOffNone) || g_New != 0 : end != (g_Heals ? PipaOffOk : PipaOffBusy) || g_New != (g_Heals ? 15u : 0u)) FAIL("DeadWhy %u, PowerOffEnd %u, %u new writes", dead, end, g_New);
}
/* a program sleeps in its wait for a frame (500 ms) when StopDevice comes, N: at which moment.  M 0: the frame gets done right before, 1: never, 2: 100 ms after the stop began; 4: without the permission for power off */
static VOID FkSleepUs(ULONG us) { LARGE_INTEGER d; d.QuadPart = -10ll * us; if (us != 0) (VOID)KeDelayExecutionThread(KernelMode, FALSE, &d); }
static BOOLEAN g_Got; static VOID Sleeper(PVOID c) { UNREFERENCED_PARAMETER(c); g_Got = HwWaitFenceEx(g_Fence, 500, TRUE); }
static VOID Healer(PVOID c) { UNREFERENCED_PARAMETER(c); FkSleep(100); HmCpGoes(); }
static VOID CaseStopWait(VOID)
{
    static const ULONG us[] = { 0, 10, 1000, 2500, 100000, 250000, 480000, 497000, 498000, 498700, 499000, 499500, 499900, 502100, 505000, 600000, 1500000 };
    ULONG end, dead, m = g_M & 3; PVOID s, h = NULL; BOOLEAN late, power = (g_M & 4) == 0; if (g_N >= RTL_NUMBER_OF(us)) ExitProcess(10);
    if (power) { FkRegSet(PARAMS, L"PowerOff", PIPA_POWEROFF_OK); g_HmNewWrite = NewOne; } late = us[g_N] >= 500000;
    Up(); g_HmCpHangs = TRUE; g_Fence = Submit(); s = FkThread("sleeper", Sleeper, NULL); FkSleepUs(us[g_N]); CHECK(HwReady() == !late);
    if (m == 0 && !late) HmCpGoes(); if (m == 2 && !late) h = FkThread("healer", Healer, NULL);
    CHECK(g_FkDdi.DxgkDdiStopDevice(g_Ctx) == STATUS_SUCCESS); FkSleep(3000); CHECK(FkThreadDone(s) && (h == NULL || FkThreadDone(h))); CHECK(!HwReady());
    end = Param(L"PowerOffEnd"); dead = Param(L"DeadWhy");
    if (dead != (late ? PipaDeadHang : 0)) FAIL("the stop comes %u us after the begin of the wait: DeadWhy %u", us[g_N], dead);
    if (!power) CHECK(end == 0xDEAD && g_New == 0);
    else if (end != (late ? PipaOffNone : m == 1 ? PipaOffBusy : PipaOffOk) || g_New != (end == PipaOffOk ? 15u : 0u)) FAIL("the stop comes %u us after the begin of the wait: PowerOffEnd %u, %u new writes", us[g_N], end, g_New);
    Mark(); FkSleep(3000); CHECK(!HwStart()); CHECK(StartDevice() != STATUS_SUCCESS); Quiet("after the stop");
}
#endif
static const struct { PCSTR Name; VOID (*Run)(VOID); } kCases[] = {
#ifndef WD_BASE
    { "poweroff", CasePowerOff }, { "poweroff-level", CasePowerOffLevel }, { "race-poweroff", CaseRacePowerOff }, { "race-poweroff-read", CaseRacePowerOffRead }, { "stop-wait", CaseStopWait },
#endif
    { "start", CaseStart }, { "protect", CaseProtect }, { "gate", CaseGate }, { "hang", CaseHang }, { "reset", CaseReset }, { "first", CaseFirst },
    { "race-fence", CaseRaceFence }, { "race-temp", CaseRaceTemp }, { "sensor", CaseSensor }, { "ones", CaseOnes }, { "watch", CaseWatch }, { "again", CaseAgain }, { "reload", CaseReload }, { "stuck", CaseStuck }, { "trust", CaseTrust }, { "noted", CaseNoted }, { "stuck-run", CaseStuckRun }, { "race-submit", CaseRaceSubmit }, { "votes", CaseVotes }, { "rate", CaseRate }, { "pagetable", CasePageTable },
    { "lines", CaseLines }, { "words", CaseWords }, { "warm", CaseWarm }, { "gmu", CaseGmu }, { "race-warm", CaseRaceWarm }, { "race-level", CaseRaceLevel }, { "level", CaseLevel }, { "level-start", CaseLevelStart }, { "level-no", CaseLevelNo }, { "level-gmu", CaseLevelGmu }, { "level-pll", CaseLevelPll }, { "level-stop", CaseLevelStop }, { "level-warm", CaseLevelWarm }, { "screen", CaseScreen }, { "vsync", CaseVsync }, { "copies", CaseCopies }, { "fault", CaseFault }, { "turn", CaseTurn }, { "evict", CaseEvict }, { "params", CaseParams }, { "copy", CaseCopy }, { "flip", CaseFlip }, { "trace", CaseTrace } };
static BOOLEAN Word(PSTR *p, PCHAR out, ULONG room) { ULONG n = 0; BOOLEAN q; while (**p == ' ') (*p)++; q = **p == '"'; if (q) (*p)++; while (**p && (q ? **p != '"' : **p != ' ')) { if (n + 1 < room) out[n++] = **p; (*p)++; } if (**p) (*p)++; out[n] = 0; return n != 0; }
static ULONG Num(PCSTR s) { ULONG n = 0; while (*s >= '0' && *s <= '9') n = 10 * n + (ULONG)(*s++ - '0'); return n; }
VOID WdEntry(VOID);
VOID WdEntry(VOID)
{
    PSTR c = GetCommandLineA(); CHAR w[300], name[40]; ULONG i, k;
    (VOID)Word(&c, w, sizeof(w)); if (!Word(&c, name, sizeof(name))) ExitProcess(2);
    if (name[0] == '-') { g_FkVerbose = TRUE; if (!Word(&c, name, sizeof(name))) ExitProcess(2); }
    if (Word(&c, w, sizeof(w))) g_N = Num(w); if (Word(&c, w, sizeof(w))) g_M = Num(w);
    FkBoot();
    for (i = 0; i < RTL_NUMBER_OF(kCases); i++) { for (k = 0; name[k] && name[k] == kCases[i].Name[k]; k++) ; if (name[k] == kCases[i].Name[k]) { kCases[i].Run(); FkPrint("PASS %s %u %u\n", name, g_N, g_M); ExitProcess(0); } }
    ExitProcess(2);
}
