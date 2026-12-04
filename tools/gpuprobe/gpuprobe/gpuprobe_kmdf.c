/*
 * gpuprobe_kmdf.c -- pipagpuprobe 1a, KMDF wrapper (Windows 11 ARM64, pipa SM8250 / Adreno 650).
 * Root-enumerated (ROOT\PIPAGPUPROBE), class System, demand-start. No ACPI resources: the windows of gpuprobe_core.c
 * are mapped with MmMapIoSpaceEx(PAGE_NOCACHE) (cmd-db PAGE_READONLY) only for the run that needs them, then unmapped.
 *
 * One-shot trigger, like WdForce in probe.c:2511-2515: EvtDevicePrepareHardware (device start and every
 * `pnputil /restart-device`) reads Services\pipagpuprobe\Parameters\RunMask. 0 -> nothing at all. Not 0 -> RunMask = 0
 * and ZwFlushKey, read back, BEFORE any mapping or MMIO; only then the run. If the write, the flush or the read back
 * fails there is no run: ClearRc = the status, Code 0xA4, Verdict 3 (FAIL) and a NORUN line in the log (review 2 N3).
 * A RunMask that is already armed in the first GP_MIN_UP_SEC after the start of Windows was left by a crash between reg add
 * and the disarm above (PnP starts the device at boot): disarmed the same way, Code 0xA5, no mapping, no MMIO (review 3 M2). After a crash and
 * reboot RunMask is 0, so the driver does nothing (no boot loop).
 *
 * Journal (no ETW: its buffers are lost on a hard reset):
 *   1. Parameters: Intent (REG_SZ, the "WILL ..." line) + IntentSeq, ZwFlushKey before every access; L1_*..L6_*, Step,
 *      Stop, Code, Verdict, Rb* (names in gp_value_names; deleted at the start of each run), RunSeq, RunMs, LogRc, MapFail.
 *   2. C:\pipa\g1a\out\gpuprobe.log (append): the "WILL ..." line, then ZwFlushBuffersFile, before every access; values
 *      and steps in between. No file (folder missing) -> registry only, LogRc says why.
 */
#include <ntifs.h>      /* ZwFlushBuffersFile; includes ntddk.h */
#include <wdf.h>
#include "gpuprobe_core.h"

#define GP_POOL_TAG 'pGpP'
#define GP_LOG_PATH L"\\??\\C:\\pipa\\g1a\\out\\gpuprobe.log"
#define GP_MIN_UP_SEC 180UL
#define GP_DRIVER_BUILD 0x01000003UL       /* 1.0.0.3, also in the INF DriverVer */

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD GpEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE GpEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE GpEvtReleaseHardware;

typedef struct _GP_RUN {
    HANDLE Key;                 /* Parameters (owned by the WDFKEY) */
    HANDLE File;
    PUCHAR Va[GP_WINDOWS];
    PUCHAR Snap;
    ULONG IntentSeq;
    ULONG LineSeq;
    ULONGLONG T0;               /* KeQueryInterruptTime at the start, 100 ns */
} GP_RUN;

/* Wrapper-own names, deleted at the start of a run with gp_value_names. RunSeq and PrepCount persist. The first two (Intent,
 * IntentSeq: the access in flight at a crash) are kept when the run is refused. */
static const char *const GpOwnNames[] = {"Intent", "IntentSeq", "UpSec", "LogRc", "MapFail", "RunMs", "ClearRc", "Build", NULL};

/* ---- registry ---- */
static VOID GpName(_In_z_ const char *a, _Out_writes_(48) PWCHAR w, _Out_ PUNICODE_STRING u)
{
    USHORT i = 0;
    while (a[i] && i < 47) { w[i] = (WCHAR)(UCHAR)a[i]; i++; }
    w[i] = 0;
    u->Buffer = w;
    u->Length = (USHORT)(i * sizeof(WCHAR));
    u->MaximumLength = (USHORT)((i + 1) * sizeof(WCHAR));
}
static VOID GpPutDword(_In_ GP_RUN *r, _In_z_ const char *name, _In_ ULONG v)
{
    WCHAR w[48];
    UNICODE_STRING u;
    GpName(name, w, &u);
    (VOID)ZwSetValueKey(r->Key, &u, 0, REG_DWORD, &v, sizeof(v));
}
static VOID GpPutSz(_In_ GP_RUN *r, _In_z_ const char *name, _In_z_ const char *text)
{
    WCHAR w[48], t[160];
    UNICODE_STRING u;
    ULONG i = 0;
    GpName(name, w, &u);
    while (text[i] && i < 159) { t[i] = (WCHAR)(UCHAR)text[i]; i++; }
    t[i] = 0;
    (VOID)ZwSetValueKey(r->Key, &u, 0, REG_SZ, t, (i + 1) * sizeof(WCHAR));
}
static VOID GpDelete(_In_ GP_RUN *r, _In_z_ const char *name)
{
    WCHAR w[48];
    UNICODE_STRING u;
    GpName(name, w, &u);
    (VOID)ZwDeleteValueKey(r->Key, &u);
}
static ULONG GpGetDword(_In_ GP_RUN *r, _In_z_ const char *name, _In_ ULONG dflt)
{
    WCHAR w[48];
    UNICODE_STRING u;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION p = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    ULONG got = 0;
    GpName(name, w, &u);
    if (!NT_SUCCESS(ZwQueryValueKey(r->Key, &u, KeyValuePartialInformation, p, sizeof(buf), &got)) ||
        p->Type != REG_DWORD || p->DataLength != sizeof(ULONG)) return dflt;
    return *(ULONG UNALIGNED *)p->Data;
}

/* ---- log file ---- */
static ULONG GpDec(_Out_writes_(12) char *s, _In_ ULONG v)
{
    char t[12];
    ULONG n = 0, i;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 11);
    for (i = 0; i < n; i++) s[i] = t[n - 1 - i];
    return n;
}
static VOID GpLine(_In_ GP_RUN *r, _In_z_ const char *line, _In_ BOOLEAN flush)
{
    char b[200];
    ULONG n = 0, i = 0;
    IO_STATUS_BLOCK iosb;
    if (!r->File) return;
    n += GpDec(b + n, ++r->LineSeq); b[n++] = ' ';
    n += GpDec(b + n, (ULONG)((KeQueryInterruptTime() - r->T0) / 10000)); b[n++] = 'm'; b[n++] = 's'; b[n++] = ' ';
    while (line[i] && n < sizeof(b) - 2) b[n++] = line[i++];
    b[n++] = '\r'; b[n++] = '\n';
    (VOID)ZwWriteFile(r->File, NULL, NULL, NULL, &iosb, b, n, NULL, NULL);
    if (flush) (VOID)ZwFlushBuffersFile(r->File, &iosb);
}
static NTSTATUS GpOpenLog(_Inout_ GP_RUN *r)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    RtlInitUnicodeString(&path, GP_LOG_PATH);
    InitializeObjectAttributes(&oa, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    return ZwCreateFile(&r->File, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ, FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE |
                        FILE_WRITE_THROUGH, NULL, 0);
}

/* ---- gp_io callbacks ---- */
static int GpRead32(void *ctx, unsigned win, uint32_t off, uint32_t *out)
{
    GP_RUN *r = (GP_RUN *)ctx;
    if (win >= GP_WINDOWS || !r->Va[win] || (off & 3) || off > gp_windows[win].bytes - 4) return -1;
    *out = READ_REGISTER_ULONG((volatile ULONG *)(r->Va[win] + off));
    return 0;
}
static int GpWrite32(void *ctx, unsigned win, uint32_t off, uint32_t value)
{
    GP_RUN *r = (GP_RUN *)ctx;
    if (win >= GP_WINDOWS || !r->Va[win] || gp_windows[win].readonly || (off & 3) || off > gp_windows[win].bytes - 4)
        return -1;
    WRITE_REGISTER_ULONG((volatile ULONG *)(r->Va[win] + off), value);
    return 0;
}
static void GpDelay(void *ctx, unsigned us)
{
    UNREFERENCED_PARAMETER(ctx);
    while (us) {                                   /* KeStallExecutionProcessor: short stalls only */
        unsigned s = us > 10 ? 10 : us;
        KeStallExecutionProcessor(s);
        us -= s;
    }
}
static void GpIntent(void *ctx, const char *line, uint32_t pa)
{
    GP_RUN *r = (GP_RUN *)ctx;
    UNREFERENCED_PARAMETER(pa);
    GpPutSz(r, "Intent", line);
    GpPutDword(r, "IntentSeq", ++r->IntentSeq);
    (VOID)ZwFlushKey(r->Key);                     /* 1: registry first, it survives a hard reset best */
    GpLine(r, line, TRUE);                        /* 2: "WILL ..." + ZwFlushBuffersFile */
}
static void GpNote(void *ctx, const char *line) { GpLine((GP_RUN *)ctx, line, FALSE); }
static void GpPut(void *ctx, const char *name, uint32_t value) { GpPutDword((GP_RUN *)ctx, name, value); }
static const uint8_t *GpSnapshot(void *ctx, unsigned win, uint32_t bytes)
{
    GP_RUN *r = (GP_RUN *)ctx;
    ULONG i;
    if (win >= GP_WINDOWS || !r->Va[win] || bytes > gp_windows[win].bytes || (bytes & 3)) return NULL;
    if (!r->Snap) r->Snap = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, gp_windows[GP_W_CMDDB].bytes, GP_POOL_TAG);
    if (!r->Snap) return NULL;
    for (i = 0; i < bytes / 4; i++)               /* aligned 32-bit loads from the uncached mapping */
        ((ULONG *)r->Snap)[i] = READ_REGISTER_ULONG((volatile ULONG *)(r->Va[win] + 4 * i));
    return r->Snap;
}

/* ---- one run ---- */
static VOID GpRunOnce(VOID)
{
    WDFKEY k;
    GP_RUN r;
    struct gp_io io;
    struct gp_result res;
    UNICODE_STRING n;
    ULONG mask = 0, back, need = 0, have = 0, mapfail = 0, i, seq, up, refuse;
    NTSTATUS st, fl, clr;

    RtlZeroMemory(&r, sizeof(r));
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_SET_VALUE,
                                                       WDF_NO_OBJECT_ATTRIBUTES, &k))) return;
    r.Key = WdfRegistryWdmGetHandle(k);
    GpPutDword(&r, "PrepCount", GpGetDword(&r, "PrepCount", 0) + 1);
    RtlInitUnicodeString(&n, L"RunMask");
    if (!NT_SUCCESS(WdfRegistryQueryULong(k, &n, &mask))) mask = 0;
    if (mask == 0) {                              /* the normal case on every boot: nothing */
        (VOID)ZwFlushKey(r.Key);
        WdfRegistryClose(k);
        return;
    }
    up = (ULONG)(KeQueryInterruptTime() / 10000000ULL);       /* before the flush, so a slow flush cannot carry it past the limit */
    /* One-shot: RunMask = 0 + flush BEFORE any mapping or MMIO, and check that it stuck. */
    st = WdfRegistryAssignULong(k, &n, 0);
    fl = ZwFlushKey(r.Key);                       /* not on disk = a crash could repeat the run at the next boot */
    back = GpGetDword(&r, "RunMask", 0xFFFFFFFFUL);
    clr = !NT_SUCCESS(st) ? st : !NT_SUCCESS(fl) ? fl : back != 0 ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
    refuse = !NT_SUCCESS(clr) ? GP_F_DISARM : up < GP_MIN_UP_SEC ? GP_F_EARLY : 0;
    for (i = 0; gp_value_names[i]; i++) GpDelete(&r, gp_value_names[i]);
    for (i = refuse ? 2 : 0; GpOwnNames[i]; i++) GpDelete(&r, GpOwnNames[i]);
    seq = GpGetDword(&r, "RunSeq", 0) + 1;
    GpPutDword(&r, "RunSeq", seq);
    GpPutDword(&r, "Build", GP_DRIVER_BUILD);
    GpPutDword(&r, "ClearRc", (ULONG)clr);
    GpPutDword(&r, "UpSec", up);
    (VOID)ZwFlushKey(r.Key);

    r.T0 = KeQueryInterruptTime();
    st = GpOpenLog(&r);
    if (!NT_SUCCESS(st)) r.File = NULL;
    GpPutDword(&r, "LogRc", (ULONG)st);
    {
        char b[64];
        ULONG p = 0;
        const char *h = "RUN ";
        while (*h) b[p++] = *h++;
        p += GpDec(b + p, seq);
        b[p++] = ' '; b[p++] = 'm'; b[p++] = 'a'; b[p++] = 's'; b[p++] = 'k'; b[p++] = ' ';
        p += GpDec(b + p, mask);
        b[p] = 0;
        GpLine(&r, b, TRUE);
    }

    if (refuse) {                                 /* not disarmed for sure / too early -> no mapping, no MMIO, a clear result */
        char b[80];
        ULONG p = 0, s;
        const char *h = refuse == GP_F_EARLY ? "NORUN FAIL 0xA5 early ClearRc 0x" : "NORUN FAIL 0xA4 disarm ClearRc 0x";
        while (*h) b[p++] = *h++;
        for (s = 32; s; s -= 4) b[p++] = "0123456789ABCDEF"[((ULONG)clr >> (s - 4)) & 0xF];
        b[p++] = ' '; b[p++] = 'u'; b[p++] = 'p'; b[p++] = ' ';
        p += GpDec(b + p, up);
        b[p++] = 's';
        b[p] = 0;
        GpLine(&r, b, TRUE);
        GpPutDword(&r, "RunMaskSeen", mask);
        GpPutDword(&r, "Writes", 0);
        GpPutDword(&r, "Code", refuse);
        GpPutDword(&r, "Verdict", GP_V_FAIL);     /* last: g1a-run.cmd waits for it */
        (VOID)ZwFlushKey(r.Key);
        if (r.File) ZwClose(r.File);
        WdfRegistryClose(k);
        return;
    }

    if (gp_check_mask(mask) == 0) need = gp_windows_needed(mask);
    for (i = 0; i < GP_WINDOWS; i++) {
        PHYSICAL_ADDRESS pa;
        if (!(need & (1UL << i))) continue;
        pa.QuadPart = (LONGLONG)gp_windows[i].base;
        r.Va[i] = (PUCHAR)MmMapIoSpaceEx(pa, gp_windows[i].bytes,
                                         (gp_windows[i].readonly ? PAGE_READONLY : PAGE_READWRITE) | PAGE_NOCACHE);
        if (r.Va[i]) have |= 1UL << i; else mapfail |= 1UL << i;
    }
    GpPutDword(&r, "MapFail", mapfail);

    io.ctx = &r;
    io.read32 = GpRead32;
    io.write32 = GpWrite32;
    io.delay_us = GpDelay;
    io.intent = GpIntent;
    io.note = GpNote;
    io.put = GpPut;
    io.snapshot = GpSnapshot;
    (VOID)gp_run(&io, mask, have, &res);          /* stop 1 (a window missing) is decided in the core: no MMIO */

    for (i = 0; i < GP_WINDOWS; i++) if (r.Va[i]) { MmUnmapIoSpace(r.Va[i], gp_windows[i].bytes); r.Va[i] = NULL; }
    if (r.Snap) { ExFreePoolWithTag(r.Snap, GP_POOL_TAG); r.Snap = NULL; }
    GpPutDword(&r, "RunMs", (ULONG)((KeQueryInterruptTime() - r.T0) / 10000));
    (VOID)ZwFlushKey(r.Key);
    if (r.File) {
        IO_STATUS_BLOCK iosb;
        (VOID)ZwFlushBuffersFile(r.File, &iosb);
        ZwClose(r.File);
    }
    WdfRegistryClose(k);
}

NTSTATUS GpEvtPrepareHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);
    PAGED_CODE();
    GpRunOnce();
    return STATUS_SUCCESS;                        /* never fail the start: no PnP retry loop */
}

NTSTATUS GpEvtReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Translated);
    return STATUS_SUCCESS;                        /* nothing stays mapped between runs */
}

NTSTATUS GpEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDFDEVICE device;
    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = GpEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = GpEvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);
    return WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &device);
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, GpEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
