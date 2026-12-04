/*
 * pipadsp.c -- KMDF skeleton of pipadsp 0.1.0.2 (pipa, SM8250, Windows 11 ARM64): the future ADSP/SLPI core (PIL + SMEM + SMP2P +
 * GLINK + IPCC 261 + SCM PAS), shared by audio (ADSP) and sensors (SLPI). Design notes and address table:
 * see drivers/pipadsp/README.md.
 *
 * THIS BUILD DOES NOT WRITE HARDWARE; the only non-read step is the mode 2 SMC queries (no memory, no state change):
 *   DspMode 0 (default, INF) -- only the ACPI node and the registry (Dsp_Ver, Dsp_Mode, Dsp_Why).
 *   DspMode 1 -- read only, by DspRd bits (default 0x1):
 *       0x1 FW   -- headers of adsp.mbn/slpi.mbn from \SystemRoot\System32\drivers\pipadsp\ (ELF, phdr, hash, carveout plan),
 *                   check that the carveout and SMEM do not overlap Windows RAM (MmGetPhysicalMemoryRanges). No MMIO.
 *       0x2 SMEM -- header page, TOC, APPS and global partitions (0x80900000), READONLY|NOCACHE.
 *       0x4 TCSR -- the word of SMEM mutex 3 (0x01F43000).
 *       0x8 SMR  -- ID0 and SMR(i) of the apps SMMU (0x15000000); S2CR, banks and sCR0 are not read.
 *       Only ONE of the MMIO bits is taken per boot (the lowest). Dsp_Pend=1 (with ZwFlushKey) before the first mapping.
 *   DspMode 2 (SCM probe, DSP_SMC_PROBE 1 from pipadsp.vcxproj; maintainer decision) -- only if DspSmcProbe = 1 as well
 *       (default 0, otherwise acts as 1, Dsp_Rej |= 0x10). 8 queries from gDspScmWl (dspcore.h section 6): IS_CALL_AVAIL for itself,
 *       PAS_IS_SUPPORTED, PAS_INIT_IMAGE, PAS_MEM_SETUP, PAS_AUTH_AND_RESET, MP_ASSIGN (availability only) and
 *       PAS_IS_SUPPORTED(1)/(12). Before the first SMC DspSmcProbe = 0 and Dsp_Pend = 1 (both with ZwFlushKey). The smc instruction is
 *       the ONLY one, in dspsmc.asm (section DSPSMC; CI tools/no_smc.py --expect 1 --section DSPSMC). No MMIO in that boot.
 *   DspMode 3 (PIL SLPI), 4 (PIL ADSP) -- REFUSED: DSP_SMC_ALLOWED 0 (#error in the kernel build), acts as 1, Dsp_Rej |= 0x2
 *       (DSP_REJ_BUILD, bit 1). The PIL gates are only computed (Dsp_A_PilWhy/Dsp_S_PilWhy, "shadow").
 * Never: IPCC (+0x10 RECV_ID clears pending), AOSS QMP, RSC/TCS, cmd-db, GCC, TLMM, PMIC, carveouts (RAM query only).
 *
 * Registry: HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0008\0\Device Parameters (the INF sets DspMode/DspRd).
 *   Dsp_AutoKill != 0 -- the module reads nothing until a human sets 0. Dsp_Pend left from the previous boot => auto-kill.
 *   AdspStartPending / SlpiStartPending -- guard for the future modes 3/4 (only read; they feed the shadow gates).
 * One risky module per boot: if pipapep RpmhMode/AopMode != 0 or EpssMode >= 2, or pipaaw AwMode != 0 -- no MMIO.
 */
#include <ntddk.h>
#include <wdf.h>
#include "dspcore.h"

#define DSP_TAG 'pDsP'

typedef struct _DSP_CTX { WDFDEVICE Device; } DSP_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DSP_CTX, DspCtx)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD DspEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE DspEvtPrepareHardware;

static WDFKEY gKey;
static LONG gRan;                       /* one run per driver load */

/* ------------------------------------------------------------------ HAL for pipadsp_run.h */
static int DspHalGet(const wchar_t *name, unsigned int *v)
{
    UNICODE_STRING n;
    ULONG x = 0;
    if (gKey == NULL) return -1;
    RtlInitUnicodeString(&n, name);
    if (!NT_SUCCESS(WdfRegistryQueryULong(gKey, &n, &x))) return -1;
    *v = x;
    return 0;
}

static void DspHalPut(const wchar_t *name, unsigned int v)
{
    UNICODE_STRING n;
    if (gKey == NULL) return;
    RtlInitUnicodeString(&n, name);
    (VOID)WdfRegistryAssignULong(gKey, &n, v);
}

static int DspHalPutDurable(const wchar_t *name, unsigned int v)
{
    UNICODE_STRING n;
    if (gKey == NULL) return -1;
    RtlInitUnicodeString(&n, name);
    if (!NT_SUCCESS(WdfRegistryAssignULong(gKey, &n, v))) return -1;
    return NT_SUCCESS(ZwFlushKey(WdfRegistryWdmGetHandle(gKey))) ? 0 : -1;
}

static ULONG DspZwDword(PCWSTR path, PCWSTR value)
{
    UNICODE_STRING p, v;
    OBJECT_ATTRIBUTES oa;
    HANDLE h;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION kv = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    ULONG got = 0, r = 0;
    RtlInitUnicodeString(&p, path);
    RtlInitUnicodeString(&v, value);
    InitializeObjectAttributes(&oa, &p, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&h, KEY_QUERY_VALUE, &oa))) return 0;
    if (NT_SUCCESS(ZwQueryValueKey(h, &v, KeyValuePartialInformation, kv, sizeof(buf), &got)) &&
        kv->Type == REG_DWORD && kv->DataLength == sizeof(ULONG))
        r = *(ULONG *)kv->Data;
    ZwClose(h);
    return r;
}

/* who: bit0 RpmhMode, bit1 AopMode, bit2 EpssMode>=2, bit3 pipaaw AwMode */
static int DspHalOtherRisky(unsigned int *who)
{
    static const WCHAR pep[] = L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\pipapep\\Parameters";
    static const WCHAR aw[] = L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Enum\\ACPI\\PIPA0007\\0\\Device Parameters";
    unsigned int w = 0;
    if (DspZwDword(pep, L"RpmhMode") != 0) w |= 1;
    if (DspZwDword(pep, L"AopMode") != 0) w |= 2;
    if (DspZwDword(pep, L"EpssMode") >= 2) w |= 4;
    if (DspZwDword(aw, L"AwMode") != 0) w |= 8;
    *who = w;
    return w != 0;
}

static int DspHalReadHead(unsigned int ss, unsigned char *buf, unsigned int max, unsigned int *got, unsigned long long *fileSize)
{
    static const PCWSTR path[DSP_SS_N] = {
        L"\\SystemRoot\\System32\\drivers\\pipadsp\\adsp.mbn", L"\\SystemRoot\\System32\\drivers\\pipadsp\\slpi.mbn" };
    UNICODE_STRING p;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    FILE_STANDARD_INFORMATION si;
    LARGE_INTEGER off;
    HANDLE h;
    NTSTATUS st;
    ULONG n;
    if (ss >= DSP_SS_N) return -1;
    RtlInitUnicodeString(&p, path[ss]);
    InitializeObjectAttributes(&oa, &p, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    st = ZwCreateFile(&h, GENERIC_READ | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(st)) return -1;
    st = ZwQueryInformationFile(h, &io, &si, sizeof(si), FileStandardInformation);
    if (!NT_SUCCESS(st) || si.EndOfFile.QuadPart <= 0) { ZwClose(h); return -1; }
    n = (si.EndOfFile.QuadPart < (LONGLONG)max) ? (ULONG)si.EndOfFile.QuadPart : max;
    off.QuadPart = 0;
    st = ZwReadFile(h, NULL, NULL, NULL, &io, buf, n, &off, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(st) || io.Information != n) return -1;
    *got = n;
    *fileSize = (unsigned long long)si.EndOfFile.QuadPart;
    return 0;
}

static int DspHalRamHit(unsigned long long pa, unsigned long long len)
{
    PPHYSICAL_MEMORY_RANGE r = MmGetPhysicalMemoryRanges();
    ULONG i;
    int hit = 0;
    if (r == NULL) return -1;
    for (i = 0; r[i].BaseAddress.QuadPart != 0 || r[i].NumberOfBytes.QuadPart != 0; i++)
        if (DspOverlap(pa, len, (dsp_u64)r[i].BaseAddress.QuadPart, (dsp_u64)r[i].NumberOfBytes.QuadPart)) hit = 1;
    ExFreePool(r);
    return hit;
}

static void *DspHalMap(unsigned long long pa, unsigned int len)
{
    PHYSICAL_ADDRESS p;
    if (!DspPaAllowed(pa, len)) return NULL;                          /* second line of defence: allow-list only */
    p.QuadPart = (LONGLONG)pa;
    return MmMapIoSpaceEx(p, len, PAGE_READONLY | PAGE_NOCACHE);     /* there is no fallback RW or cached mapping */
}

static void DspHalUnmap(void *va, unsigned int len) { if (va) MmUnmapIoSpace(va, len); }

static int DspHalRd32(const void *va, unsigned int off, unsigned int *v)
{
    /* SEH catches only synchronous access exceptions (e.g. a bad VA); a bus SEA/XPU abort on ARM64 never reaches here. */
    __try {
        *v = READ_REGISTER_ULONG((volatile ULONG *)((const UCHAR *)va + off));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ mode 2 HAL (SCM probe) */
#if DSP_SMC_PROBE
int DspSmcRaw(const DSP_SMC_IN *in, DSP_SMC_OUT *out);          /* dspsmc.asm: the ONLY smc instruction; -1 = refused by the asm */

static KMUTEX gScmMutex;
static LONG gScmInit;
static GROUP_AFFINITY gScmOld;

/* PASSIVE_LEVEL + thread pinned to CPU0 for the whole probe (INTERRUPTED resumes on the same core). */
static int DspHalScmBegin(void)
{
    GROUP_AFFINITY a;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return -1;
    if (InterlockedCompareExchange(&gScmInit, 1, 0) == 0) KeInitializeMutex(&gScmMutex, 0);
    RtlZeroMemory(&a, sizeof(a));
    a.Group = 0;
    a.Mask = 1;
    KeSetSystemGroupAffinityThread(&a, &gScmOld);
    return 0;
}
static void DspHalScmEnd(void) { KeRevertToUserGroupAffinityThread(&gScmOld); }
/* KMUTEX: IRQL stays PASSIVE (only normal kernel APCs are disabled); one SMC chain at a time in this driver. There is no lock
 * between drivers (qcscm): TZ answers EBUSY itself, and we wait 30 ms with the lock released (as Linux does). */
static void DspHalScmLock(void) { (VOID)KeWaitForSingleObject(&gScmMutex, Executive, KernelMode, FALSE, NULL); }
static void DspHalScmUnlock(void) { (VOID)KeReleaseMutex(&gScmMutex, FALSE); }
static int DspHalSmc(const DSP_SMC_IN *in, DSP_SMC_OUT *out)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return -1;
    return DspSmcRaw(in, out) == 0 ? 0 : -1;
}
static unsigned int DspHalMs(void) { return (unsigned int)(KeQueryInterruptTime() / 10000ULL); }
static void DspHalSleepMs(unsigned int ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -10000LL * (LONGLONG)ms;
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &t);
}
#endif

#include "pipadsp_run.h"

/* ------------------------------------------------------------------ PnP */
NTSTATUS DspEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Trans)
{
    UCHAR *buf;
    DSP_PHDR *ph;
    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Trans);

    if (InterlockedExchange(&gRan, 1) != 0) return STATUS_SUCCESS;      /* PrepareHardware a second time in this load -- nothing */
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_SET_VALUE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &gKey))) {
        gKey = NULL;
        return STATUS_SUCCESS;                                           /* without the registry the mode is unknown => nothing */
    }
    buf = (UCHAR *)ExAllocatePool2(POOL_FLAG_PAGED, DSP_HEAD_MAX, DSP_TAG);
    ph = (DSP_PHDR *)ExAllocatePool2(POOL_FLAG_PAGED, sizeof(DSP_PHDR) * DSP_ELF_MAXPH, DSP_TAG);
    if (buf != NULL && ph != NULL) (VOID)DspRun(buf, ph);
    else DspHalPut(L"Dsp_Err", 0xE1);
    if (buf) ExFreePoolWithTag(buf, DSP_TAG);
    if (ph) ExFreePoolWithTag(ph, DSP_TAG);
    WdfRegistryClose(gKey);
    gKey = NULL;
    return STATUS_SUCCESS;                                               /* always start; results go to the registry */
}

NTSTATUS DspEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDFDEVICE dev;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = DspEvtPrepareHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);
    /* No S0Idle: PoFx/PEP are not involved. No I/O queues: this build exposes no external interface. */
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, DSP_CTX);
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    st = WdfDeviceCreate(&DeviceInit, &attr, &dev);
    if (!NT_SUCCESS(st)) return st;
    DspCtx(dev)->Device = dev;
    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, DspEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
