/* pipa.c - see pipa.h.  Compiled as it is by tests/test_pipa_gate_host.c against a fake kernel. */
#ifdef PIPA_HOST_TEST
#include "../tests/pipa_fake_kernel.h"
#else
#include <ntifs.h>
#include <ntstrsafe.h>
VOID LogPrint(PCSTR Fmt, ...);
VOID A740SmcCall(ULONGLONG Regs[8]);
#endif
#include "pipa.h"
#include "pipa_sha256.h"

#define PIPA_TAG            '05A6'
#define PIPA_MIN_UPTIME     (180ull * 10000000ull)
#define PIPA_STEP_FILE      L"\\SystemRoot\\adreno650-step.txt"
#define PIPA_STEP_COPY      4096u               /* a sector of the UFS: replaced as a whole or not at all */
#define PIPA_SMC_RESUMES    1000u
#define PIPA_DEAD_OBJECT    L"\\Callback\\Adreno650GpuDead"
#define PIPA_ELISH_KEY      L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\elishrgpu"

static WCHAR g_Service[300];                    /* \Registry\Machine\...\Services\<name> */
static BOOLEAN g_Allowed, g_Aperture, g_Claimed, g_PowerOff;
static CHAR *g_StepText;
static ULONG g_StepUsed, g_StepCount;
static LONG g_DeadWhy;

static BOOLEAN DeadObject(BOOLEAN Create);

/* ---- registry ---- */

static HANDLE KeyOpen(PCWSTR Path, PCWSTR Sub, ACCESS_MASK Access)
{
    WCHAR full[340];
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;

    if (!NT_SUCCESS(RtlStringCbPrintfW(full, sizeof(full), L"%ws%ws", Path, Sub))) {
        return NULL;
    }
    RtlInitUnicodeString(&name, full);
    InitializeObjectAttributes(&oa, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NT_SUCCESS(ZwOpenKey(&key, Access, &oa)) ? key : NULL;
}

static BOOLEAN DwordRead(HANDLE Key, PCWSTR Name, ULONG *Value)
{
    union { KEY_VALUE_PARTIAL_INFORMATION Info; UCHAR Raw[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16]; } buf;
    UNICODE_STRING name;
    ULONG length = 0;

    RtlInitUnicodeString(&name, Name);
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &name, KeyValuePartialInformation, &buf, sizeof(buf), &length)) ||
        buf.Info.Type != REG_DWORD || buf.Info.DataLength != sizeof(ULONG)) {
        return FALSE;
    }
    RtlCopyMemory(Value, buf.Info.Data, sizeof(ULONG));
    return TRUE;
}

static BOOLEAN DwordSet(HANDLE Key, PCWSTR Name, ULONG Value)
{
    UNICODE_STRING name;

    RtlInitUnicodeString(&name, Name);
    return NT_SUCCESS(ZwSetValueKey(Key, &name, 0, REG_DWORD, &Value, sizeof(Value)));
}

/* On the disk for sure, as far as Windows can tell: written, flushed and read back */
static BOOLEAN DwordSetDurably(PCWSTR Sub, PCWSTR Name, ULONG Value)
{
    HANDLE key = KeyOpen(g_Service, Sub, KEY_READ | KEY_WRITE);
    ULONG back = ~Value;
    BOOLEAN ok;

    if (key == NULL) {
        return FALSE;
    }
    ok = DwordSet(key, Name, Value) && NT_SUCCESS(ZwFlushKey(key)) && DwordRead(key, Name, &back) && back == Value;
    ZwClose(key);
    return ok;
}

VOID PipaMark(PCWSTR Name, ULONG Value)
{
    HANDLE key = KeyOpen(g_Service, L"\\Parameters", KEY_WRITE);

    if (key != NULL) {
        (VOID)DwordSet(key, Name, Value);
        ZwClose(key);
    }
}

ULONG PipaParam(PCWSTR Name, ULONG Default)
{
    HANDLE key = KeyOpen(g_Service, L"\\Parameters", KEY_READ);
    ULONG value = Default;

    if (key != NULL) {
        if (!DwordRead(key, Name, &value)) {
            value = Default;
        }
        ZwClose(key);
    }
    return value;
}

/* ---- permission ---- */

static BOOLEAN KeyThere(PCWSTR Path, PCWSTR Sub)
{
    HANDLE key = KeyOpen(Path, Sub, KEY_READ);

    if (key == NULL) {
        return FALSE;
    }
    ZwClose(key);
    return TRUE;
}

static ULONG LoadCheck(VOID)
{
    ULONG armed, aperture, off;

    /* The safe way first: whatever happens from here on, the next start of Windows does not load this driver. */
    if (!DwordSetDurably(L"", L"Start", 4)) {
        return PipaLoadNotDisabled;
    }
    if (KeQueryInterruptTime() < PIPA_MIN_UPTIME ||
        !KeyThere(L"\\Registry\\Machine\\SOFTWARE", L"\\Microsoft\\Windows NT\\CurrentVersion")) {
        return PipaLoadTooEarly;
    }
    if (DeadObject(FALSE)) {
        return PipaLoadDead;
    }
    if (KeyThere(g_Service, L"\\GpuStartedThisBoot") || KeyThere(PIPA_ELISH_KEY, L"\\GpuStartedThisBoot")) {
        return PipaLoadSecond;
    }
    armed = PipaParam(L"Armed", 0);
    aperture = PipaParam(L"Aperture", 0);
    off = PipaParam(L"PowerOff", 0);
    if (armed != PIPA_ARMED) {
        return PipaLoadNotArmed;
    }
    /* Used up before it is used.  If the disk does not have it, a crash would find it again: then nothing starts. */
    if (!DwordSetDurably(L"\\Parameters", L"Aperture", 0) || !DwordSetDurably(L"\\Parameters", L"Armed", 0)) {
        return PipaLoadNotDurable;
    }
    if (off != 0 && !DwordSetDurably(L"\\Parameters", L"PowerOff", 0)) {
        return PipaLoadNotDurable;
    }
    g_Aperture = aperture == PIPA_APERTURE_OK;
    g_PowerOff = off == PIPA_POWEROFF_OK;
    return PipaLoadOk;
}

BOOLEAN PipaLoadGuard(PUNICODE_STRING RegistryPath)
{
    static const PCWSTR clear[] = {
        L"GpuState", L"DeadWhy", L"ShowBeat", L"ShowFrames", L"ShowLit", L"ShowOk", L"GpuHangs", L"GpuFault", L"FreqKHz",
        L"ShowState", L"ShowOff", L"ShowOffBeat", L"ShowOffs", L"LevelMax", L"LevelNow",
        L"LevelAsk", L"LevelAnswer", L"LevelRefused", L"LevelSteps", L"LevelProof"
    };
    ULONG status, i;

    g_Allowed = g_Aperture = g_Claimed = g_PowerOff = FALSE;
    g_DeadWhy = PipaDeadNo;
    if (RegistryPath->Length > sizeof(g_Service) - 2 * sizeof(WCHAR)) {
        return FALSE;
    }
    RtlZeroMemory(g_Service, sizeof(g_Service));
    RtlCopyMemory(g_Service, RegistryPath->Buffer, RegistryPath->Length);
    if (!KeyThere(g_Service, L"\\Parameters")) {
        (VOID)DwordSetDurably(L"", L"Start", 4);
        return FALSE;                           /* nowhere to say why; without this key there is no permission either */
    }
    PipaMark(L"StartStatus", 0xFFFFFFFFu);
    PipaMark(L"LoadStatus", 0xFFFFFFFFu);
    status = LoadCheck();
    PipaMark(L"LoadStatus", status);
    if (status != PipaLoadOk) {
        return FALSE;                           /* GpuState and DeadWhy of the load before stay as they are */
    }
    for (i = 0; i < sizeof(clear) / sizeof(clear[0]); i++) {
        PipaMark(clear[i], 0);
    }
    PipaMark(L"TempNow", PIPA_NO_TEMP);
    if (g_PowerOff) {
        PipaMark(L"PowerOffEnd", PipaOffNone);
    }
    g_Allowed = TRUE;
    if (!PipaStage(PipaStLoad)) {
        g_Allowed = FALSE;
        PipaMark(L"LoadStatus", PipaLoadNotDurable);
    }
    return g_Allowed;
}

/* dxgkrnl's AddDevice answers NOT_SUPPORTED unless it reads Start = 3.  In memory only, not flushed; AddDevice puts the 4 back. */
VOID PipaStartInMemory(VOID)
{
    HANDLE key = KeyOpen(g_Service, L"", KEY_WRITE);

    if (key != NULL) {
        (VOID)DwordSet(key, L"Start", 3);
        ZwClose(key);
    }
}

BOOLEAN PipaStartOffAgain(VOID)
{
    BOOLEAN ok = DwordSetDurably(L"", L"Start", 4);

    if (!ok) {
        g_Allowed = FALSE;
    }
    return ok;
}

/* A volatile key: gone with the power, so there is exactly one GPU start in between, whoever does it. */
static BOOLEAN ClaimUnder(PCWSTR Service)
{
    WCHAR full[340];
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    ULONG how = 0;

    if (!NT_SUCCESS(RtlStringCbPrintfW(full, sizeof(full), L"%ws\\GpuStartedThisBoot", Service))) {
        return FALSE;
    }
    RtlInitUnicodeString(&name, full);
    InitializeObjectAttributes(&oa, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&key, KEY_READ, &oa, 0, NULL, REG_OPTION_VOLATILE, &how))) {
        return FALSE;
    }
    ZwClose(key);
    return how == REG_CREATED_NEW_KEY;
}

BOOLEAN PipaGpuClaim(VOID)
{
    if (!g_Allowed || g_Claimed || PipaDead()) {
        return FALSE;
    }
    g_Claimed = ClaimUnder(g_Service) && (!KeyThere(PIPA_ELISH_KEY, L"") || ClaimUnder(PIPA_ELISH_KEY));
    return g_Claimed;
}

BOOLEAN PipaPowerOffAllowed(VOID)
{
    return g_Allowed && g_Claimed && g_PowerOff && !PipaDead();
}

/* The GPU is off until the power off.  The first reason stays; whoever watches GpuState gives the panel back. */

/* "Dead" holds until the power off, in three places, so that none of them alone is needed:
 * 1. g_DeadWhy in memory: this load of the driver.
 * 2. a permanent kernel object \Callback\Adreno650GpuDead: survives an unload and a new load of the driver, needs no
 *    registry, is gone with the power.
 * 3. the volatile key GpuStartedThisBoot (the same one a GPU start leaves): a later load is refused by LoadCheck. */
static BOOLEAN DeadObject(BOOLEAN Create)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    PCALLBACK_OBJECT object = NULL;

    RtlInitUnicodeString(&name, PIPA_DEAD_OBJECT);
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | (Create ? OBJ_PERMANENT : 0), NULL, NULL);
    if (!NT_SUCCESS(ExCreateCallback(&object, &oa, Create, TRUE))) {
        return FALSE;
    }
    ObDereferenceObject(object);
    return TRUE;
}

VOID PipaGpuDied(ULONG Why)
{
    if (Why == PipaDeadNo) {
        Why = PipaDeadStart;
    }
    if (InterlockedCompareExchange(&g_DeadWhy, (LONG)Why, PipaDeadNo) == PipaDeadNo) {
        LogPrint("pipa: GPU off until the power off, reason %u\n", Why);
        (VOID)DeadObject(TRUE);
        (VOID)ClaimUnder(g_Service);
        (VOID)DwordSetDurably(L"\\Parameters", L"DeadWhy", Why);
    }
    (VOID)DwordSetDurably(L"\\Parameters", L"GpuState", PipaGpuDead);
}

/* TRUE: no GPU start any more until the power off.  PASSIVE_LEVEL. */
BOOLEAN PipaDead(VOID)
{
    return g_DeadWhy != PipaDeadNo || DeadObject(FALSE);
}

ULONG PipaDeadWhy(VOID)
{
    return (ULONG)g_DeadWhy;
}

/* ---- markers ---- */

static NTSTATUS StepFileWrite(ULONG Stage)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    LARGE_INTEGER at;
    HANDLE file = NULL;
    CHAR line[64];
    ULONG n = 0, copy;
    NTSTATUS st;

    if (g_StepText == NULL) {
        g_StepText = (CHAR *)ExAllocatePool2(POOL_FLAG_NON_PAGED, PIPA_STEP_COPY, PIPA_TAG);
        if (g_StepText == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlFillMemory(g_StepText, PIPA_STEP_COPY, ' ');
    }
    st = RtlStringCbPrintfA(line, sizeof(line), "%10u ms  stage 0x%02X\r\n",
                            (unsigned)(KeQueryInterruptTime() / 10000u), (unsigned)Stage);
    if (!NT_SUCCESS(st)) {
        return st;
    }
    while (line[n] != 0) {
        n++;
    }
    if (g_StepUsed + n > PIPA_STEP_COPY) {
        g_StepUsed -= n;                        /* full: the last line is the one that counts */
    }
    RtlCopyMemory(g_StepText + g_StepUsed, line, n);
    g_StepUsed += n;

    RtlInitUnicodeString(&path, PIPA_STEP_FILE);
    InitializeObjectAttributes(&oa, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    st = ZwCreateFile(&file, GENERIC_WRITE | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN_IF,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH | FILE_NO_INTERMEDIATE_BUFFERING, NULL, 0);
    if (!NT_SUCCESS(st)) {
        return st;
    }
    /* In turns, so that the copy before survives a cut; the first time both, and the file has its size. */
    for (copy = g_StepCount == 0 ? 0 : (g_StepCount & 1u); NT_SUCCESS(st) && copy < 2u; copy++) {
        at.QuadPart = copy * PIPA_STEP_COPY;
        st = ZwWriteFile(file, NULL, NULL, NULL, &io, g_StepText, PIPA_STEP_COPY, &at, NULL);
        if (g_StepCount != 0) {
            break;
        }
    }
    g_StepCount++;
    if (NT_SUCCESS(st)) {
        st = ZwFlushBuffersFile(file, &io);
    }
    ZwClose(file);
    return st;
}

BOOLEAN PipaStage(ULONG Stage)
{
    if (!g_Allowed) {
        return FALSE;
    }
    PipaMark(L"StepFile", (ULONG)StepFileWrite(Stage));     /* the second witness; the registry decides */
    return DwordSetDurably(L"\\Parameters", L"Stage", Stage);
}

VOID PipaStarted(NTSTATUS Status)
{
    PipaMark(L"StartStatus", (ULONG)Status);
    if (NT_SUCCESS(Status)) {
        (VOID)PipaStage(PipaStStarted);
    }
}

/* ---- hardware ---- */

static BOOLEAN IsWindowsRam(ULONGLONG Pa, ULONGLONG Size)
{
    PPHYSICAL_MEMORY_RANGE r = MmGetPhysicalMemoryRanges();
    BOOLEAN hit = FALSE;
    ULONG i;

    if (r == NULL) {
        return TRUE;
    }
    for (i = 0; r[i].NumberOfBytes.QuadPart != 0; i++) {
        ULONGLONG from = (ULONGLONG)r[i].BaseAddress.QuadPart, to = from + (ULONGLONG)r[i].NumberOfBytes.QuadPart;

        hit = hit || (Pa < to && from < Pa + Size);
    }
    ExFreePool(r);
    return hit;
}

PVOID PipaMap(PHYSICAL_ADDRESS Pa, SIZE_T Size, ULONG Protect)
{
    ULONGLONG pa = (ULONGLONG)Pa.QuadPart;
    int access = PipaAccessOf(pa, Size);

    /* GCC holds the clocks of the whole system: the display and DP code of the base also map it (for I2C and DP
     * clocks).  Through this door nobody gets it; the GPU start has its own, PipaMapGcc. */
    if (!g_Allowed || access == PipaNo || access == PipaGccOnly) {
        LogPrint("pipa: no access to 0x%llx, 0x%llx bytes\n", pa, (ULONGLONG)Size);
        return NULL;
    }
    if (pa >= 0x80000000ull && IsWindowsRam(pa, Size)) {
        LogPrint("pipa: 0x%llx is memory of Windows, not mapped\n", pa);
        return NULL;
    }
    if (access == PipaRead) {
        Protect = PAGE_READONLY | PAGE_NOCACHE;     /* a write would stop Windows instead of reaching the register */
    }
    return MmMapIoSpaceEx(Pa, Size, Protect);
}

/* GCC for the GPU start only (hw.c BootPowerAndGmuLocked): it reads the GPU's reset and GPLL0's lock, switches on four
 * GPU branches (0x71004, 0x7100C, 0x71018, 0x71154) and sets one bit (16) of the shared votes 0x52000. */
PVOID PipaMapGcc(VOID)
{
    PHYSICAL_ADDRESS pa;

    pa.QuadPart = 0x00100000ll;
    if (!g_Allowed || !g_Claimed || PipaAccessOf(0x00100000ull, 0x00080000ull) != PipaGccOnly) {
        return NULL;
    }
    return MmMapIoSpaceEx(pa, 0x00080000u, PAGE_READWRITE | PAGE_NOCACHE);
}

BOOLEAN PipaMayHaveAperture(VOID)
{
    return g_Allowed && g_Aperture;
}

BOOLEAN PipaSmc(ULONGLONG Regs[8])
{
    ULONGLONG first[8];
    ULONG n, i;

    if (!g_Allowed || !g_Claimed || !PipaSmcAllowed(Regs[0], Regs[2], Regs[3], Regs[4]) ||
        ((Regs[0] == PIPA_SMC_APERTURE || Regs[0] == PIPA_SMC_IS_AVAIL) && !g_Aperture)) {
        LogPrint("pipa: call 0x%llx refused\n", Regs[0]);
        return FALSE;
    }
    for (i = 0; i < 8u; i++) {
        first[i] = Regs[i];
    }
    A740SmcCall(Regs);
    /* 1 = TrustZone was interrupted in the middle.  As Linux (__scm_smc_do_quirk): x0 = 1, x1..x5 as in the first
     * call, x6 = the session it gave back.  That continues the same call, it is not a second try.  "Busy" (-12)
     * and every other answer go back to the caller as they are. */
    for (n = 0; Regs[0] == 1ull && n < PIPA_SMC_RESUMES; n++) {
        ULONGLONG session = Regs[6];

        for (i = 1; i < 6u; i++) {
            Regs[i] = first[i];
        }
        Regs[6] = session;
        Regs[7] = 0;
        A740SmcCall(Regs);
    }
    return Regs[0] != 1ull;
}

/* ---- firmware ---- */

/* The folder of the .sys: only administrators and Windows may write there. */
static BOOLEAN DriverFolder(PWSTR Out, ULONG Bytes)
{
    union { KEY_VALUE_PARTIAL_INFORMATION Info; UCHAR Raw[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 520]; } buf;
    UNICODE_STRING name;
    HANDLE key = KeyOpen(g_Service, L"", KEY_READ);
    WCHAR *path = (WCHAR *)buf.Info.Data;
    ULONG length = 0, n;
    BOOLEAN ok = FALSE;

    if (key == NULL) {
        return FALSE;
    }
    RtlZeroMemory(&buf, sizeof(buf));
    RtlInitUnicodeString(&name, L"ImagePath");
    if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, &buf, sizeof(buf) - sizeof(WCHAR), &length)) &&
        (buf.Info.Type == REG_EXPAND_SZ || buf.Info.Type == REG_SZ)) {
        for (n = buf.Info.DataLength / sizeof(WCHAR); n > 0 && path[n - 1] != L'\\'; n--) ;
        path[n] = 0;                            /* with the last backslash */
        ok = n > 1 && NT_SUCCESS(RtlStringCbPrintfW(Out, Bytes, path[0] == L'\\' ? L"%ws" : L"\\SystemRoot\\%ws", path));
    }
    ZwClose(key);
    return ok;
}

BOOLEAN PipaReadFirmware(ULONG Which, PUCHAR Buffer, ULONG Capacity, PULONG Length)
{
    const PIPA_FILE *want = &g_PipaFiles[Which % 3u];
    WCHAR full[340];
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io = {0};
    LARGE_INTEGER at = {0};
    HANDLE file = NULL;
    UCHAR sum[32];
    SIZE_T used;
    NTSTATUS st;

    *Length = 0;
    if (want->Length >= Capacity || !DriverFolder(full, sizeof(full))) {
        return FALSE;
    }
    for (used = 0; full[used] != 0; used++) ;
    st = RtlStringCbCopyW(full + used, sizeof(full) - used * sizeof(WCHAR), want->Name);
    if (NT_SUCCESS(st)) {
        RtlInitUnicodeString(&path, full);
        InitializeObjectAttributes(&oa, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        st = ZwCreateFile(&file, FILE_READ_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    }
    if (NT_SUCCESS(st)) {
        /* one byte more than wanted, so that a longer file is not taken for ours */
        st = ZwReadFile(file, NULL, NULL, NULL, &io, Buffer, want->Length + 1u, &at, NULL);
        ZwClose(file);
    }
    if (!NT_SUCCESS(st) || io.Information != want->Length) {
        LogPrint("pipa: firmware %u not read, status %08x, %u bytes\n", Which, st, (ULONG)io.Information);
        return FALSE;
    }
    Sha256(Buffer, want->Length, sum);
    if (RtlCompareMemory(sum, want->Sha, sizeof(sum)) != sizeof(sum)) {
        LogPrint("pipa: firmware %u is not the file of this tablet\n", Which);
        RtlZeroMemory(Buffer, want->Length);
        return FALSE;
    }
    *Length = want->Length;
    return TRUE;
}
