/******************************Module*Header*******************************\
* Module Name: pipa_reg.cxx
*
* pipadod: configuration and log in <service key>\Parameters (REG_DWORD values).
* Everything here runs at PASSIVE_LEVEL (DriverEntry, StartDevice, CommitVidPn, present).
*
* Fork of microsoft/Windows-driver-samples video/KMDOD (MS-PL, see LICENSE-MS-PL.txt).
\**************************************************************************/

#include "bdd.hxx"

// Defaults = stage 1 (stock KMDOD behaviour). Overwritten by PipaRegInit from the registry.
PIPADOD_CONFIG g_PipaCfg = { 1, 0, 60, 1, 0, 10, 0 };

static UNICODE_STRING g_ParamsPath = { 0, 0, NULL };   // <RegistryPath>\Parameters

#pragma code_seg("PAGE")

static NTSTATUS PipaRegOpen(_Out_ HANDLE* phKey)
{
    PAGED_CODE();

    *phKey = NULL;
    if (g_ParamsPath.Buffer == NULL)
    {
        return STATUS_INVALID_DEVICE_STATE;
    }

    OBJECT_ATTRIBUTES Oa;
    InitializeObjectAttributes(&Oa, &g_ParamsPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ULONG Disposition = 0;
    return ZwCreateKey(phKey, KEY_QUERY_VALUE | KEY_SET_VALUE, &Oa, 0, NULL, REG_OPTION_NON_VOLATILE, &Disposition);
}

static ULONG PipaRegRead(HANDLE hKey, _In_z_ PCWSTR pName, ULONG Default, ULONG Min, ULONG Max)
{
    PAGED_CODE();

    UNICODE_STRING Name;
    RtlInitUnicodeString(&Name, pName);

    union
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        UCHAR Raw[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    } Buf;
    ULONG ResultLength = 0;

    NTSTATUS Status = ZwQueryValueKey(hKey, &Name, KeyValuePartialInformation, &Buf, sizeof(Buf), &ResultLength);
    if (!NT_SUCCESS(Status) || (Buf.Info.Type != REG_DWORD) || (Buf.Info.DataLength != sizeof(ULONG)))
    {
        return Default;
    }

    ULONG Value;
    RtlCopyMemory(&Value, Buf.Info.Data, sizeof(Value));
    return ((Value < Min) || (Value > Max)) ? Default : Value;
}

static VOID PipaRegWrite(HANDLE hKey, _In_z_ PCWSTR pName, ULONG Value)
{
    PAGED_CODE();

    UNICODE_STRING Name;
    RtlInitUnicodeString(&Name, pName);
    (VOID)ZwSetValueKey(hKey, &Name, 0, REG_DWORD, &Value, sizeof(Value));
}

NTSTATUS PipaRegInit(_In_ PUNICODE_STRING pRegistryPath)
{
    PAGED_CODE();

    static const WCHAR Suffix[] = L"\\Parameters";

    if ((pRegistryPath == NULL) || (pRegistryPath->Buffer == NULL) ||
        (pRegistryPath->Length > (MAXUSHORT - sizeof(Suffix) - sizeof(WCHAR))))
    {
        return STATUS_INVALID_PARAMETER;
    }

    USHORT MaxLen = (USHORT)(pRegistryPath->Length + sizeof(Suffix));
    PWCH pBuf = (PWCH)ExAllocatePool2(POOL_FLAG_PAGED, MaxLen, BDDTAG);
    if (pBuf == NULL)
    {
        return STATUS_NO_MEMORY;
    }

    g_ParamsPath.Buffer = pBuf;
    g_ParamsPath.Length = 0;
    g_ParamsPath.MaximumLength = MaxLen;
    RtlAppendUnicodeStringToString(&g_ParamsPath, pRegistryPath);
    RtlAppendUnicodeToString(&g_ParamsPath, Suffix);

    HANDLE hKey;
    NTSTATUS Status = PipaRegOpen(&hKey);
    if (!NT_SUCCESS(Status))
    {
        return Status;   // config stays at the stage 1 defaults
    }

    g_PipaCfg.Stage       = PipaRegRead(hKey, L"Stage", 1, 1, PIPA_STAGE_MAX);
    g_PipaCfg.ManualFb    = PipaRegRead(hKey, L"ManualFb", 0, 0, 1);
    g_PipaCfg.PreferHz    = PipaRegRead(hKey, L"PreferHz", 60, 60, 120);
    if ((g_PipaCfg.PreferHz != 60) && (g_PipaCfg.PreferHz != 120))
    {
        g_PipaCfg.PreferHz = 60;
    }
    g_PipaCfg.VSyncTimer  = PipaRegRead(hKey, L"VSyncTimer", 1, 0, 1);
    g_PipaCfg.SyncPresent = PipaRegRead(hKey, L"SyncPresent", (g_PipaCfg.Stage >= 2) ? 1 : 0, 0, 1);
    g_PipaCfg.StatsSec    = PipaRegRead(hKey, L"StatsSec", 10, 1, 600);
    g_PipaCfg.MdssIrq     = 0;   // v0.1: the MDSS interrupt path does not exist; the value is ignored on purpose

    ULONG BootCount = PipaRegRead(hKey, L"BootCount", 0, 0, MAXULONG - 1) + 1;
    PipaRegWrite(hKey, L"BootCount", BootCount);
    PipaRegWrite(hKey, L"DrvVer", PIPADOD_VERSION);
    PipaRegWrite(hKey, L"StageEff", g_PipaCfg.Stage);
    PipaRegWrite(hKey, L"SyncPresentEff", g_PipaCfg.SyncPresent);
    PipaRegWrite(hKey, L"StartStep", 0);    // reset per boot, StartDevice fills it

    ZwClose(hKey);
    return STATUS_SUCCESS;
}

VOID PipaRegFree(VOID)
{
    PAGED_CODE();

    if (g_ParamsPath.Buffer != NULL)
    {
        ExFreePool(g_ParamsPath.Buffer);
        g_ParamsPath.Buffer = NULL;
        g_ParamsPath.Length = 0;
        g_ParamsPath.MaximumLength = 0;
    }
}

VOID PipaRegDword(_In_z_ PCWSTR pName, ULONG Value)
{
    PAGED_CODE();

    HANDLE hKey;
    if (NT_SUCCESS(PipaRegOpen(&hKey)))
    {
        PipaRegWrite(hKey, pName, Value);
        ZwClose(hKey);
    }
}

VOID PipaRegDwords(_In_reads_(Count) CONST PCWSTR* pNames, _In_reads_(Count) CONST ULONG* pValues, ULONG Count)
{
    PAGED_CODE();

    HANDLE hKey;
    if (NT_SUCCESS(PipaRegOpen(&hKey)))
    {
        for (ULONG i = 0; i < Count; ++i)
        {
            PipaRegWrite(hKey, pNames[i], pValues[i]);
        }
        ZwClose(hKey);
    }
}
