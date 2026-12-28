/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi Pad 5 Pro (elish) SLPI Sensor Hub Stage 1 Driver (elish-sensors.sys)
 * pipa port (pipa-sensors.sys, ACPI\PIPA0009): kill switches, start delay, axis flags; see drivers/pipa-sensors/SOURCE.txt */

#include "elish_sensors.h"
#include "pipa_sns_switch.h"
#include <wdf.h>

static HANDLE g_LogHandle = NULL;

void elish_log_init(void)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    RtlInitUnicodeString(&path, L"\\SystemRoot\\Temp\\pipa-sensors.log");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ZwCreateFile(&g_LogHandle, FILE_GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL,
                 FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                 FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
}

void elish_log_close(void)
{
    if (g_LogHandle) { ZwClose(g_LogHandle); g_LogHandle = NULL; }
}

void elish_log(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    int len = 0;
    va_start(ap, fmt);
    const char *p = fmt;
    while (*p && len < (int)sizeof(buf) - 2) {
        if (*p == '%' && p[1]) {
            p++;
            int is_ll = 0;
            if (*p == 'l' && p[1] == 'l') { is_ll = 1; p += 2; }
            if (*p == 's') {
                const char *s = va_arg(ap, const char *);
                if (!s) s = "(null)";
                while (*s && len < (int)sizeof(buf) - 2) buf[len++] = *s++;
            } else if (*p == 'u' || *p == 'd') {
                int is_signed = (*p == 'd');
                long long v = is_ll ? va_arg(ap, long long) : (is_signed ? (long long)va_arg(ap, int) : (long long)va_arg(ap, unsigned int));
                if (is_signed && v < 0) { buf[len++] = '-'; v = -v; }
                char tmp[24]; int n = 0;
                unsigned long long uv = (unsigned long long)v;
                do { tmp[n++] = (char)('0' + (uv % 10)); uv /= 10; } while (uv && n < 24);
                while (n-- > 0 && len < (int)sizeof(buf) - 2) buf[len++] = tmp[n];
            } else if (*p == 'x' || *p == 'X') {
                unsigned long long v = is_ll ? va_arg(ap, unsigned long long) : (unsigned long long)va_arg(ap, unsigned int);
                const char *hex = (*p == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
                char tmp[20]; int n = 0;
                do { tmp[n++] = hex[v & 0xF]; v >>= 4; } while (v && n < 20);
                while (n-- > 0 && len < (int)sizeof(buf) - 2) buf[len++] = tmp[n];
            } else {
                buf[len++] = *p;
            }
            p++;
        } else {
            buf[len++] = *p++;
        }
    }
    va_end(ap);
    buf[len] = '\0';
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "elish-sns: %s", buf);
    if (g_LogHandle && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        IO_STATUS_BLOCK iosb;
        ZwWriteFile(g_LogHandle, NULL, NULL, NULL, &iosb, buf, (ULONG)len, NULL, NULL);
    }
}

u8 *elish_load_fw(const char *name, u32 *out_size)
{
    WCHAR wpath[160];
    const WCHAR *prefix = L"\\SystemRoot\\System32\\drivers\\pipa-sensors\\";
    u32 idx = 0;
    while (prefix[idx]) { wpath[idx] = prefix[idx]; idx++; }
    for (u32 i = 0; name[i] && idx < 158; i++) wpath[idx++] = (WCHAR)name[i];
    wpath[idx] = 0;

    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    FILE_STANDARD_INFORMATION fsi;
    *out_size = 0;

    RtlInitUnicodeString(&path, wpath);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = ZwCreateFile(&h, FILE_GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL,
                               FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                               FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st)) return NULL;

    st = ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
    if (!NT_SUCCESS(st) || fsi.EndOfFile.QuadPart <= 0 || fsi.EndOfFile.QuadPart > 8 * 1024 * 1024) {
        ZwClose(h); return NULL;
    }
    u32 sz = (u32)fsi.EndOfFile.QuadPart;
    u8 *buf = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, ELISH_TAG);
    if (!buf) { ZwClose(h); return NULL; }
    st = ZwReadFile(h, NULL, NULL, NULL, &iosb, buf, sz, NULL, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(st) || iosb.Information != sz) {
        ExFreePoolWithTag(buf, ELISH_TAG);
        return NULL;
    }
    *out_size = sz;
    return buf;
}

void elish_free_fw(u8 *buf)
{
    if (buf) ExFreePoolWithTag(buf, ELISH_TAG);
}

/* ---- pipa port: switches read at PrepareHardware, no reinstall needed ----
 * HKLM\SYSTEM\CurrentControlSet\Services\PipaSensors\Parameters:
 *   SensorsEnable DWORD main switch, exactly 1 = run; missing/0/other = OFF (pipa_sns_switch.h). INF sets 1 (NOCLOBBER).
 *   Disable      DWORD 1 = do nothing (no SLPI/SMEM/SCM/SMMU/QMP access, no HID)   default 0
 *   StartDelayMs DWORD delay before SLPI start (lets pipa-audio finish QMP/SMEM)   default 5000, max 60000
 *   OffPollMs    DWORD pause of the worker while the display is off (0 or missing = 10 ms always, 1.0.3.1); INF sets 100
 *   AxisFlags    DWORD see elish_hid_sns.c pipa_axes()                             default 0
 * File flag: \SystemRoot\System32\drivers\pipa-sensors\disable exists (any size) = Disable. */
static WCHAR   g_ParamPath[300];
static BOOLEAN g_Disabled = FALSE;
static ULONG   g_StartDelayMs = 5000;
static ULONG   g_AudioWaitMs = 30000;
ULONG          g_PipaAxisFlags = 0;
ULONG          g_PipaRotate = 0;     /* sensors-1065: 1 = accelerometer reports data (RotateEnable=1) */

static ULONG pipa_reg_dword(PCWSTR name, ULONG def)
{
    ULONG val = def, dflt = def;
    RTL_QUERY_REGISTRY_TABLE q[2];
    if (!g_ParamPath[0]) return def;
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = (PWSTR)name;
    q[0].EntryContext = &val;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_DWORD;
    q[0].DefaultData = &dflt;
    q[0].DefaultLength = sizeof(ULONG);
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, g_ParamPath, q, NULL, NULL))) return def;
    return val;
}

static BOOLEAN pipa_file_exists(PCWSTR nt_path)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    RtlInitUnicodeString(&path, nt_path);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = ZwCreateFile(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                               FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st)) return FALSE;
    ZwClose(h);
    return TRUE;
}

static volatile BOOLEAN g_StopThread = FALSE;
static ULONG         g_OffPollMs = 0;
static volatile LONG g_Display = -1;     /* GUID_CONSOLE_DISPLAY_STATE: -1 not known yet, 0 off, 1 on, 2 dimmed */
static PVOID         g_DisplayReg = NULL;

/* {6FE69556-704A-47A0-8F24-C28D936FDA47} (wdm.h), own copy as in pipaprobe and pipabl */
static const GUID g_GuidConsoleDisplay =
    { 0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 } };

/* PASSIVE_LEVEL. Only takes note; the worker looks at it before every pause. */
static NTSTATUS PipaDisplayCb(LPCGUID Guid, PVOID Value, ULONG Len, PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    if (Guid && Value && Len >= sizeof(ULONG) && RtlCompareMemory(Guid, &g_GuidConsoleDisplay, sizeof(GUID)) == sizeof(GUID))
        InterlockedExchange(&g_Display, *(const LONG *)Value);
    return STATUS_SUCCESS;
}
static PKTHREAD g_WorkerThread = NULL;

/* sensors-1065: DWORD under Services\<rel>; def if the key/value is absent or not a DWORD. */
static ULONG pipa_svc_dword(PCWSTR rel, PCWSTR name, ULONG def)
{
    ULONG val = def, dflt = def;
    RTL_QUERY_REGISTRY_TABLE q[2];
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = (PWSTR)name;
    q[0].EntryContext = &val;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_DWORD;
    q[0].DefaultData = &dflt;
    q[0].DefaultLength = sizeof(ULONG);
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, rel, q, NULL, NULL))) return def;
    return val;
}

/* sensors-1065: wait until pipa-audio of this boot is lock-aware (pipa_sns_audio_gate). 1 = go, 0 = stop (no hardware). */
static int pipa_audio_gate_wait(void)
{
    ULONG waited = 0;
    for (;;) {
        int svc = NT_SUCCESS(RtlCheckRegistryKey(RTL_REGISTRY_SERVICES, L"PipaAudio")) ? 1 : 0;
        ULONG start = pipa_svc_dword(L"PipaAudio", L"Start", PIPA_SNS_REG_MISSING);
        ULONG cnt = pipa_svc_dword(L"PipaAudio\\Enum", L"Count", PIPA_SNS_REG_MISSING);
        ULONG aware = pipa_svc_dword(L"PipaAudio\\Parameters\\SocLock", L"Aware", PIPA_SNS_REG_MISSING);
        if (pipa_sns_audio_gate(svc, start, cnt, aware)) {
            elish_log("pipa: audio gate GO (svc=%d Start=0x%x Enum.Count=0x%x SocLock.Aware=0x%x, waited %u ms)\n",
                      svc, start, cnt, aware, waited);
            return 1;
        }
        if (g_StopThread || waited >= g_AudioWaitMs) {
            elish_log("pipa: audio gate STOP - pipa-audio is not lock-aware in this boot (svc=%d Start=0x%x Enum.Count=0x%x "
                      "SocLock.Aware=0x%x after %u ms; needs pipa-audio 1.0.7.5 with SensorsEnable=1: sns.cmd on + reboot) - no SMMU/SMEM/QMP/SLPI\n",
                      svc, start, cnt, aware, waited);
            return 0;
        }
        elish_sleep_ms(500);
        waited += 500;
    }
}

static VOID SensorWorkerThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);

    /* Wait so pipa-audio ADSP boot finishes QMP/SMEM first (elish: 1500 ms; pipa: Parameters\StartDelayMs) */
    elish_sleep_ms(g_StartDelayMs);
    if (g_StopThread) { PsTerminateSystemThread(STATUS_SUCCESS); return; }

    /* sensors-1065: shared SoC IPC state only together with a lock-aware pipa-audio (or none) */
    if (!pipa_audio_gate_wait()) { PsTerminateSystemThread(STATUS_SUCCESS); return; }
    if (g_StopThread) { PsTerminateSystemThread(STATUS_SUCCESS); return; }

    /* pipa: SID 0x541 first; a write the hypervisor ignores (readback differs) = clean stop before PAS/SMEM/QMP */
    if (!pipa_sensors_smmu_route()) {
        elish_log("slpi: SMMU route of SID 0x541 FAILED - stop, SLPI not loaded, no QMP\n");
        PsTerminateSystemThread(STATUS_SUCCESS);
        return;
    }
    if (g_StopThread) { PsTerminateSystemThread(STATUS_SUCCESS); return; }

    elish_sns_init();
    elish_slpi_set_qrtr_rx(elish_sns_on_qrtr);
    elish_slpi_set_fastrpc_rx(elish_fastrpc_on_rx);
    if (!elish_slpi_start()) {
        elish_log("slpi: elish_slpi_start FAILED\n");
        PsTerminateSystemThread(STATUS_SUCCESS);
        return;
    }

    elish_sns_publish_tftp();
    elish_log("slpi: worker thread pumping QRTR + FastRPC + QMI sensors...\n");

    while (!g_StopThread) {
        elish_slpi_pump();
        elish_fastrpc_try_start();
        elish_sns_tick();
        elish_sleep_ms(pipa_sns_pump_ms(g_Display, elish_sns_settled(), g_OffPollMs));
    }

    elish_log("slpi: worker thread stopping\n");
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS EvtDevicePrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);

    elish_log_init();
    elish_log("=== pipa-sensors.sys build 0x0002-pipa2 (elish-sensors v1.0.0.14, lock+smmu, sensors-1065 audio gate, 1.0.3.2 OffPollMs) PrepareHardware ===\n");

    {
        ULONG en = pipa_reg_dword(L"SensorsEnable", PIPA_SNS_REG_MISSING);
        ULONG dis = pipa_reg_dword(L"Disable", PIPA_SNS_REG_MISSING);
        int flag = pipa_file_exists(L"\\SystemRoot\\System32\\drivers\\pipa-sensors\\disable") ? 1 : 0;
        g_Disabled = pipa_sns_enabled(en, dis, flag) ? FALSE : TRUE;
        if (g_Disabled) {
            elish_log("pipa: OFF (SensorsEnable=0x%x Disable=0x%x flag=%d; run needs SensorsEnable=1) - no SLPI, no HID\n",
                      en, dis, flag);
            return STATUS_SUCCESS;
        }
    }
    g_StartDelayMs = pipa_reg_dword(L"StartDelayMs", 5000);
    if (g_StartDelayMs > 60000) g_StartDelayMs = 60000;
    g_PipaAxisFlags = pipa_reg_dword(L"AxisFlags", 0) & 0xFu;
    g_PipaRotate = pipa_sns_rotate(pipa_reg_dword(L"RotateEnable", PIPA_SNS_REG_MISSING)) ? 1u : 0u;
    g_AudioWaitMs = pipa_reg_dword(L"AudioWaitMs", 30000);
    if (g_AudioWaitMs > 120000) g_AudioWaitMs = 120000;
    g_OffPollMs = pipa_sns_off_poll(pipa_reg_dword(L"OffPollMs", PIPA_SNS_REG_MISSING));
    elish_log("pipa: enabled, StartDelayMs=%u AxisFlags=0x%x RotateEnable=%u AudioWaitMs=%u OffPollMs=%u (1.0.3.2)\n",
              g_StartDelayMs, g_PipaAxisFlags, g_PipaRotate, g_AudioWaitMs, g_OffPollMs);

    elish_hid_init(Device);

    g_StopThread = FALSE;
    HANDLE hThread = NULL;
    NTSTATUS st;
    InterlockedExchange(&g_Display, -1);
    if (g_OffPollMs != 0) {      /* a failure leaves -1 = 10 ms, as before */
        st = PoRegisterPowerSettingCallback(WdfDeviceWdmGetDeviceObject(Device), &g_GuidConsoleDisplay, PipaDisplayCb, NULL, &g_DisplayReg);
        if (!NT_SUCCESS(st)) { g_DisplayReg = NULL; elish_log("pipa: no display messages 0x%x, worker stays at 10 ms\n", (u32)st); }
    }
    st = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, SensorWorkerThread, NULL);
    if (NT_SUCCESS(st) && hThread) {
        ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_WorkerThread, NULL);
        ZwClose(hThread);
    } else {
        elish_log("slpi: PsCreateSystemThread failed 0x%x\n", (u32)st);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS EvtDeviceReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Translated);
    if (g_Disabled) { elish_log_close(); return STATUS_SUCCESS; }
    if (g_DisplayReg) { PoUnregisterPowerSettingCallback(g_DisplayReg); g_DisplayReg = NULL; }
    g_StopThread = TRUE;
    if (g_WorkerThread) {
        KeWaitForSingleObject(g_WorkerThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_WorkerThread);
        g_WorkerThread = NULL;
    }
    elish_hid_stop();
    elish_fastrpc_stop();
    elish_slpi_stop();
    elish_log_close();
    return STATUS_SUCCESS;
}

static NTSTATUS EvtDriverDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = EvtDevicePrepareHardware;
    pnp.EvtDeviceReleaseHardware = EvtDeviceReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDFDEVICE dev = NULL;
    return WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &dev);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    /* pipa port: remember <service key>\Parameters for the switches */
    {
        static const WCHAR suffix[] = L"\\Parameters";
        USHORT n = RegistryPath ? (USHORT)(RegistryPath->Length / sizeof(WCHAR)) : 0;
        if (n && n + (sizeof(suffix) / sizeof(WCHAR)) < (sizeof(g_ParamPath) / sizeof(WCHAR))) {
            RtlCopyMemory(g_ParamPath, RegistryPath->Buffer, n * sizeof(WCHAR));
            RtlCopyMemory(g_ParamPath + n, suffix, sizeof(suffix));
        } else {
            g_ParamPath[0] = 0;
        }
    }
    WDF_DRIVER_CONFIG_INIT(&cfg, EvtDriverDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
