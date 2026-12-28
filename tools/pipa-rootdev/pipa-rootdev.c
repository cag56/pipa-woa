/* SPDX-License-Identifier: MIT */
/* pipa-rootdev.c -- minimal root-enumerated device tool (what "devcon install/remove" does, nothing else).
 *   pipa-rootdev create <HWID>   create ONE device ROOT\SYSTEM\NNNN with hardware ID <HWID> (class System), unless a device
 *                                with that hardware ID already exists (present or not): then nothing is done (rc 0, "exists").
 *                                No driver is installed here: afterwards `pnputil /add-driver <inf> /install`.
 *   pipa-rootdev remove <HWID>   remove every device (present or not) whose hardware ID list contains <HWID> (DIF_REMOVE).
 *   pipa-rootdev list   <HWID>   print the instance IDs, touch nothing.
 * Only HWIDs starting with ROOT\PIPA are accepted. Exit codes: 0 ok, 1 usage, 2 SetupAPI error, 3 reboot needed (remove).
 * Build: cl /W4 /O2 pipa-rootdev.c setupapi.lib (ARM64: vcvarsamd64_arm64). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <stdio.h>
#include <wchar.h>

static int has_hwid(HDEVINFO set, SP_DEVINFO_DATA *d, const wchar_t *hwid)
{
    wchar_t buf[2048];
    DWORD type = 0, need = 0;
    const wchar_t *p;
    if (!SetupDiGetDeviceRegistryPropertyW(set, d, SPDRP_HARDWAREID, &type, (BYTE *)buf, sizeof(buf) - 4, &need)) return 0;
    buf[(sizeof(buf) / sizeof(buf[0])) - 2] = 0; buf[(sizeof(buf) / sizeof(buf[0])) - 1] = 0;
    for (p = buf; *p; p += wcslen(p) + 1) if (_wcsicmp(p, hwid) == 0) return 1;
    return 0;
}

/* op: 0 list, 1 remove. Returns count, -1 error; *reboot set if a removal needs one. */
static int walk(const wchar_t *hwid, int op, int *reboot)
{
    HDEVINFO set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES);    /* no DIGCF_PRESENT: also phantoms */
    SP_DEVINFO_DATA d;
    DWORD i;
    int n = 0;
    wchar_t inst[512];
    if (set == INVALID_HANDLE_VALUE) return -1;
    d.cbSize = sizeof(d);
    for (i = 0; SetupDiEnumDeviceInfo(set, i, &d); i++) {
        if (!has_hwid(set, &d, hwid)) continue;
        if (!SetupDiGetDeviceInstanceIdW(set, &d, inst, 512, NULL)) wcscpy_s(inst, 512, L"?");
        n++;
        if (op == 0) { wprintf(L"%s\n", inst); continue; }
        if (SetupDiCallClassInstaller(DIF_REMOVE, set, &d)) {
            SP_DEVINSTALL_PARAMS_W ip;
            ip.cbSize = sizeof(ip);
            if (SetupDiGetDeviceInstallParamsW(set, &d, &ip) && (ip.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART))) *reboot = 1;
            wprintf(L"removed %s\n", inst);
        } else {
            wprintf(L"remove FAILED %s err=%lu\n", inst, GetLastError());
            n = -1;
            break;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return n;
}

static int create(const wchar_t *hwid)
{
    HDEVINFO set;
    SP_DEVINFO_DATA d;
    wchar_t multi[256], inst[512];
    size_t len = wcslen(hwid);
    int r = 0;
    if (len + 2 > 256) return 1;
    wmemset(multi, 0, 256);
    wmemcpy(multi, hwid, len);
    set = SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_SYSTEM, NULL);
    if (set == INVALID_HANDLE_VALUE) { wprintf(L"SetupDiCreateDeviceInfoList err=%lu\n", GetLastError()); return 2; }
    d.cbSize = sizeof(d);
    if (!SetupDiCreateDeviceInfoW(set, L"System", &GUID_DEVCLASS_SYSTEM, NULL, NULL, DICD_GENERATE_ID, &d)) {
        wprintf(L"SetupDiCreateDeviceInfo err=%lu\n", GetLastError()); r = 2; goto done;
    }
    if (!SetupDiSetDeviceRegistryPropertyW(set, &d, SPDRP_HARDWAREID, (const BYTE *)multi, (DWORD)((len + 2) * sizeof(wchar_t)))) {
        wprintf(L"SetupDiSetDeviceRegistryProperty err=%lu\n", GetLastError()); r = 2; goto done;
    }
    if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, &d)) {
        wprintf(L"DIF_REGISTERDEVICE err=%lu\n", GetLastError()); r = 2; goto done;
    }
    if (!SetupDiGetDeviceInstanceIdW(set, &d, inst, 512, NULL)) wcscpy_s(inst, 512, L"?");
    wprintf(L"created %s hwid %s (no driver yet: pnputil /add-driver <inf> /install)\n", inst, hwid);
done:
    SetupDiDestroyDeviceInfoList(set);
    return r;
}

int wmain(int argc, wchar_t **argv)
{
    int reboot = 0, n;
    if (argc != 3 || _wcsnicmp(argv[2], L"ROOT\\PIPA", 9) != 0) {
        wprintf(L"usage: pipa-rootdev create|remove|list ROOT\\PIPAnnnn\n");
        return 1;
    }
    if (_wcsicmp(argv[1], L"list") == 0) {
        n = walk(argv[2], 0, &reboot);
        if (n < 0) return 2;
        wprintf(L"count %d\n", n);
        return 0;
    }
    if (_wcsicmp(argv[1], L"create") == 0) {
        n = walk(argv[2], 0, &reboot);
        if (n < 0) return 2;
        if (n > 0) { wprintf(L"exists (%d) - nothing created\n", n); return 0; }
        return create(argv[2]);
    }
    if (_wcsicmp(argv[1], L"remove") == 0) {
        n = walk(argv[2], 1, &reboot);
        if (n < 0) return 2;
        wprintf(L"removed count %d%s\n", n, reboot ? L", REBOOT needed" : L"");
        return reboot ? 3 : 0;
    }
    wprintf(L"usage: pipa-rootdev create|remove|list ROOT\\PIPAnnnn\n");
    return 1;
}
