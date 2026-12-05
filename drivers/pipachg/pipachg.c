/*
 * pipachg.c -- KMDF upper filter on PEXT (ACPI\QCOM25CE, qcpmicext8250) for the Xiaomi Pad 6 (pipa), ARM64.
 * Raises the USBIN input current limit from the stock USB3 900 mA to 2000 mA (HC mode) at 5 V, behind gates.
 * Spec: the A3 design notes (not published) (A3, rev own 04.12.2026). Decisions: chgcore.c.
 *
 * What the driver does in the PMIC:
 *   - nothing directly; it rewrites fields of qcbattmngr's 0x801B0FA0 (p[3] -> 9 = 2000 mA preimage) and
 *     0x801B0FD0 (p[3] HC bit, only behind the gates), and sends own requests only in the lowering direction
 *     (FD0 {1,1,1,0}, emergency FE4 suspend), each checked by ChgOwnIoctlAllowed();
 *   - reads only through 0x80110FAC on \DosDevices\QCOMPMIC, whitelist ChgReadAllowed();
 *   - battery temperature only through the battery class IOCTLs (no WMI).
 * Registry: Services\pipachg\Parameters (Enabled, NoAttach, BootAttempts, LastExit*, Trips, ...).
 */
#include <ntddk.h>
#include <wdf.h>
#include "chgcore.h"

#define CHG_VERSION 0x01000006u          /* 1.0.0.6 -> Parameters\Pipachg_Build */

/* battery class (batclass.h values; not included to keep the header set small) */
static const GUID kBatteryGuid = { 0x72631e54, 0x78a4, 0x11d0, { 0xbc, 0xf7, 0x00, 0xaa, 0x00, 0xb7, 0xb3, 0x2a } };
#define CHG_IOCTL_BATTERY_QUERY_TAG         0x294040u   /* CTL_CODE(0x29, 0x10, METHOD_BUFFERED, FILE_READ_ACCESS) */
#define CHG_IOCTL_BATTERY_QUERY_INFORMATION 0x294044u   /* CTL_CODE(0x29, 0x11, METHOD_BUFFERED, FILE_READ_ACCESS) */
#define CHG_BATTERY_TEMPERATURE_LEVEL 2u
typedef struct _CHG_BATTERY_QUERY { ULONG Tag; ULONG Level; LONG AtRate; } CHG_BATTERY_QUERY;

typedef struct _CHG_CTX {
    WDFDEVICE   Device;
    WDFIOTARGET Lower;               /* qcpmicext (local target) */
    WDFIOTARGET Pmic;                /* \DosDevices\QCOMPMIC, opened on first read */
    WDFWAITLOCK Lock;                /* serialises FA0/FD0 (ours and qcbattmngr's), watchdog and exit */
    WDFTIMER    Timer;
    WDFWORKITEM Work;
    WDFWORKITEM TempWork;            /* battery temperature (P3): own item, not flushed by D0Exit */
    WDFIOTARGET Battery;             /* cached battery class target, used only by TempWork */
    LONG        Exiting;
    LONG        TempSeq, TempOk, TempDeciK, BatteryPresent;
    LONG        SeenTempSeq;
    LONG        Arming;              /* R2: ChgTryArm guard */
    CHG_STATE   St;
    CHG_OPS     Ops;
    LONG        UnplugPending;
    ULONG       Ticks;
    ULONG       WrittenTrips;
    ULONG       WrittenRaises;
    ULONG       WrittenOneShot;
    ULONG       WrittenAttempts;
    ULONG       WrittenRaiseLog;
    ULONG       WrittenMode;
    ULONG       WrittenLevelChanges;
    ULONG       WrittenUnplugs;
    ULONG       RaiseBudget;         /* defence in depth: own raise/mode FA0+FD0 left this boot: (2 + 6) x (10 - prior) */
    BOOLEAN     ShutdownRegistered;
} CHG_CTX, *PCHG_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CHG_CTX, ChgGetCtx)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD ChgEvtDeviceAdd;
EVT_WDF_DEVICE_D0_ENTRY ChgEvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT ChgEvtD0Exit;
EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT ChgEvtSelfManagedIoInit;
EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP ChgEvtSelfManagedIoCleanup;
EVT_WDFDEVICE_WDM_IRP_PREPROCESS ChgEvtPreprocessPower;
EVT_WDFDEVICE_WDM_IRP_PREPROCESS ChgEvtPreprocessShutdown;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL ChgEvtIoDeviceControl;
EVT_WDF_REQUEST_COMPLETION_ROUTINE ChgFb4Done;
EVT_WDF_TIMER ChgEvtTimer;
EVT_WDF_WORKITEM ChgEvtWork;
EVT_WDF_WORKITEM ChgEvtTempWork;

static chg_u32 NowS(void)
{
    return (chg_u32)(KeQueryInterruptTime() / 10000000ull);
}

/* ------------------------------------------------------------------ registry (Services\pipachg\Parameters) */
static NTSTATUS ParamsOpen(WDFKEY *key)
{
    return WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, key);
}

static ULONG ParamGet(WDFKEY key, PCWSTR name, ULONG def)
{
    UNICODE_STRING u;
    ULONG v = def;
    RtlInitUnicodeString(&u, name);
    if (!NT_SUCCESS(WdfRegistryQueryULong(key, &u, &v))) v = def;
    return v;
}

static VOID ParamSet(WDFKEY key, PCWSTR name, ULONG v)
{
    UNICODE_STRING u;
    RtlInitUnicodeString(&u, name);
    (VOID)WdfRegistryAssignULong(key, &u, v);
}

static VOID ParamFlush(WDFKEY key)
{
    (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(key));
}

/* ------------------------------------------------------------------ ops for the core */
static NTSTATUS ChgOpenPmic(PCHG_CTX ctx)
{
    WDF_OBJECT_ATTRIBUTES a;
    WDF_IO_TARGET_OPEN_PARAMS op;
    WDFIOTARGET t = NULL;
    NTSTATUS status;
    DECLARE_CONST_UNICODE_STRING(name, L"\\DosDevices\\QCOMPMIC");

    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = ctx->Device;
    status = WdfIoTargetCreate(ctx->Device, &a, &t);
    if (!NT_SUCCESS(status)) return status;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&op, &name, GENERIC_READ);
    op.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
    status = WdfIoTargetOpen(t, &op);
    if (!NT_SUCCESS(status)) { WdfObjectDelete(t); return status; }
    ctx->Pmic = t;
    return STATUS_SUCCESS;
}

/* PMIC read through 0x80110FAC only: in {2, addr}, out {byte, ..., ULONG status} */
static int ChgOpRead(void *c, chg_u32 addr, chg_u8 *val)
{
    PCHG_CTX ctx = (PCHG_CTX)c;
    ULONG in[2];
    UCHAR out[8];
    WDF_MEMORY_DESCRIPTOR mi, mo;
    WDF_REQUEST_SEND_OPTIONS o;
    ULONG_PTR got = 0;
    NTSTATUS status;

    if (!ChgReadAllowed(addr) || KeGetCurrentIrql() != PASSIVE_LEVEL) return -1;
    if (ctx->Pmic == NULL && !NT_SUCCESS(ChgOpenPmic(ctx))) return -1;
    in[0] = CHG_PMIC_INDEX;
    in[1] = addr;
    RtlZeroMemory(out, sizeof(out));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&mi, in, sizeof(in));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&mo, out, sizeof(out));
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    o.Timeout = WDF_REL_TIMEOUT_IN_MS(200);
    status = WdfIoTargetSendIoctlSynchronously(ctx->Pmic, NULL, CHG_IOCTL_PMIC_READ, &mi, &mo, &o, &got);
    if (!NT_SUCCESS(status) || got != sizeof(out)) return -1;
    if ((ULONG)out[4] | ((ULONG)out[5] << 8) | ((ULONG)out[6] << 16) | ((ULONG)out[7] << 24)) return -1;
    *val = out[0];
    return 0;
}

/* own request to qcpmicext: only what ChgOwnIoctlAllowed() accepts (FD0 {1,1,1,0}, FE4 suspend) */
static int ChgOpSend(void *c, chg_u32 code, const chg_u8 *in, chg_u32 inLen, chg_u32 *out0)
{
    PCHG_CTX ctx = (PCHG_CTX)c;
    UCHAR ib[20];
    ULONG ob = 0;
    WDF_MEMORY_DESCRIPTOR mi, mo;
    WDF_REQUEST_SEND_OPTIONS o;
    ULONG_PTR got = 0;
    NTSTATUS status;

    *out0 = 0xFFFFFFFFu;
    if (inLen > sizeof(ib) || KeGetCurrentIrql() != PASSIVE_LEVEL) return (int)STATUS_ACCESS_DENIED;
    if (!ChgOwnIoctlAllowed(code, in, inLen)) {
        /* owner variant A: the one-shot raise (own FA0 cap, own FD0 HC), budget 2 per device */
        if (!ChgOwnRaiseAllowed(code, in, inLen) || ctx->RaiseBudget == 0) return (int)STATUS_ACCESS_DENIED;
        ctx->RaiseBudget--;
    }
    RtlCopyMemory(ib, in, inLen);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&mi, ib, inLen);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&mo, &ob, sizeof(ob));
    /* IGNORE_TARGET_STATE: the local target may already be stopping in D0Exit; lowering must still go out */
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT | WDF_REQUEST_SEND_OPTION_IGNORE_TARGET_STATE);
    o.Timeout = WDF_REL_TIMEOUT_IN_MS(500);
    status = WdfIoTargetSendIoctlSynchronously(ctx->Lower, NULL, code, &mi, &mo, &o, &got);
    if (!NT_SUCCESS(status)) return (int)status;
    *out0 = got >= sizeof(ob) ? ob : 0;     /* the 0x1366 readback is the real check */
    return 0;
}

static void ChgOpLog(void *c, chg_u32 ev, chg_u32 a, chg_u32 b)
{
    UNREFERENCED_PARAMETER(c);
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "pipachg: ev %u a 0x%x b 0x%x\n", ev, a, b);
}

/* one read-only battery class IOCTL with a ULONG output (tag or temperature) */
static NTSTATUS ChgBatteryIoctl(WDFIOTARGET t, ULONG code, PVOID in, ULONG inLen, ULONG *out)
{
    WDF_MEMORY_DESCRIPTOR mi, mo;
    WDF_REQUEST_SEND_OPTIONS o;
    ULONG_PTR got = 0;
    NTSTATUS status;

    if (code != CHG_IOCTL_BATTERY_QUERY_TAG && code != CHG_IOCTL_BATTERY_QUERY_INFORMATION) return STATUS_ACCESS_DENIED;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&mi, in, inLen);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&mo, out, sizeof(*out));
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    o.Timeout = WDF_REL_TIMEOUT_IN_MS(500);
    status = WdfIoTargetSendIoctlSynchronously(t, NULL, code, &mi, &mo, &o, &got);
    if (NT_SUCCESS(status) && got < sizeof(*out)) status = STATUS_INFO_LENGTH_MISMATCH;
    return status;
}

/*
 * Battery temperature through the battery class (first battery interface). P3: runs ONLY in its own work item
 * (ChgEvtTempWork), never under the lock and never waited for by D0Exit: WdfIoTargetOpen/ZwCreateFile has no
 * timeout, so a hung open must not hold the power IRP (0x9F). The target is opened once and cached; the IOCTLs
 * have 500 ms timeouts; on an IOCTL error the target is dropped and reopened at a later poll.
 */
static NTSTATUS ChgQueryBatteryTemp(PCHG_CTX ctx, ULONG *deciK, BOOLEAN *present)
{
    PWSTR links = NULL;
    UNICODE_STRING name;
    WDF_OBJECT_ATTRIBUTES a;
    WDF_IO_TARGET_OPEN_PARAMS op;
    WDFIOTARGET t = NULL;
    NTSTATUS status;
    ULONG wait = 0, tag = 0;
    CHG_BATTERY_QUERY q;

    *deciK = 0;
    *present = ctx->Battery != NULL;
    if (ctx->Battery == NULL) {
        status = IoGetDeviceInterfaces(&kBatteryGuid, NULL, 0, &links);
        if (!NT_SUCCESS(status) || links == NULL) return NT_SUCCESS(status) ? STATUS_NOT_FOUND : status;
        if (links[0] == L'\0') { ExFreePool(links); return STATUS_NOT_FOUND; }
        *present = TRUE;
        RtlInitUnicodeString(&name, links);
        WDF_OBJECT_ATTRIBUTES_INIT(&a);
        a.ParentObject = ctx->Device;
        status = WdfIoTargetCreate(ctx->Device, &a, &t);
        if (NT_SUCCESS(status)) {
            WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&op, &name, GENERIC_READ);
            op.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
            status = WdfIoTargetOpen(t, &op);
            if (NT_SUCCESS(status)) ctx->Battery = t;
            else WdfObjectDelete(t);
        }
        ExFreePool(links);
        if (!NT_SUCCESS(status)) return status;
    }
    status = ChgBatteryIoctl(ctx->Battery, CHG_IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait), &tag);
    if (NT_SUCCESS(status) && tag == 0) status = STATUS_NOT_FOUND;
    if (NT_SUCCESS(status)) {
        q.Tag = tag;
        q.Level = CHG_BATTERY_TEMPERATURE_LEVEL;
        q.AtRate = 0;
        status = ChgBatteryIoctl(ctx->Battery, CHG_IOCTL_BATTERY_QUERY_INFORMATION, &q, sizeof(q), deciK);
    }
    if (!NT_SUCCESS(status)) { WdfObjectDelete(ctx->Battery); ctx->Battery = NULL; }
    return status;
}

VOID ChgEvtTempWork(WDFWORKITEM WorkItem)
{
    PCHG_CTX ctx = ChgGetCtx(WdfWorkItemGetParentObject(WorkItem));
    ULONG deciK = 0;
    BOOLEAN present = FALSE;
    NTSTATUS status;

    if (InterlockedCompareExchange(&ctx->Exiting, 0, 0)) return;
    status = ChgQueryBatteryTemp(ctx, &deciK, &present);
    InterlockedExchange(&ctx->TempDeciK, (LONG)deciK);
    InterlockedExchange(&ctx->TempOk, NT_SUCCESS(status) ? 1 : 0);
    InterlockedExchange(&ctx->BatteryPresent, present ? 1 : 0);
    InterlockedIncrement(&ctx->TempSeq);              /* publish after the values */
}

/* ------------------------------------------------------------------ registry bookkeeping after core decisions */
static VOID ChgWriteCounters(PCHG_CTX ctx, ULONG trips, ULONG reason, ULONG raises, ULONG errors, ULONG lastFe4, ULONG oneShot, ULONG unplugs, ULONG attempts, ULONG mode, ULONG effIcl, ULONG effFcc, BOOLEAN resetBoot)
{
    WDFKEY key;
    if (!NT_SUCCESS(ParamsOpen(&key))) return;
    if (resetBoot) ParamSet(key, L"BootAttempts", 0);
    ParamSet(key, L"Trips", trips);
    ParamSet(key, L"Unplugs", unplugs);
    ParamSet(key, L"LastTripReason", reason);
    ParamSet(key, L"Raises", raises);
    ParamSet(key, L"Errors", errors);
    ParamSet(key, L"LastFe4", lastFe4);
    ParamSet(key, L"OneShot", oneShot);          /* 0x100 = attempt of this plug session spent; low byte CHG_R_* (0 = raised) */
    ParamSet(key, L"RaiseAttempts", attempts);   /* this boot (informational copy; the limit uses ThisBoot) */
    ParamSet(key, L"IclEffMa", effIcl);          /* what IclMa really programs: 2000 | 2800 (IclMa = 3000) */
    ParamSet(key, L"FccEffMa", effFcc);          /* FccMa rounded: 2500 -> 2400; 0 = qcbattmngr's FCC */
    ParamSet(key, L"ModeState", mode);           /* b0-3 2|3 A now, b4-7 ups this session, b8-15 config rejects, b16 IclMa=3000, b20-24 FCC preimage */
    ParamFlush(key);
    WdfRegistryClose(key);
    UNREFERENCED_PARAMETER(ctx);
}

/* lowering to stock on the way out (D0Exit, IRP_MJ_SHUTDOWN, QUERY_POWER S4/S5); results to the registry */
static VOID ChgExitToStock(PCHG_CTX ctx, ULONG state)
{
    CHG_EXIT_RESULT r;
    WDFKEY key;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    WdfWaitLockAcquire(ctx->Lock, NULL);
    ctx->St.Now = NowS();
    if (ctx->Pmic == NULL) {
        /* R3: never open QCOMPMIC lazily on the way out (WdfIoTargetOpen has no timeout): record and send nothing */
        r.Fd0Status = 1;
        r.Reg1366 = CHG_EXIT_NO_PMIC;
        r.Lower = -1;
    } else {
        ChgOnExit(&ctx->St, &ctx->Ops, &r);
    }
    WdfWaitLockRelease(ctx->Lock);
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "pipachg: exit state 0x%x fd0 %d 1366 0x%x lower %d\n",
               state, r.Fd0Status, r.Reg1366, r.Lower);
    if (!NT_SUCCESS(ParamsOpen(&key))) return;
    ParamSet(key, L"LastExitFd0", (ULONG)r.Fd0Status);
    ParamSet(key, L"LastExit1366", r.Reg1366);
    ParamSet(key, L"LastExitState", state);
    ParamSet(key, L"LastExitLower", (ULONG)r.Lower);
    ParamFlush(key);
    WdfRegistryClose(key);
}

/*: temperature level transitions (0 stock, 2, 3) */
typedef struct _CHG_LEVEL_LOG { ULONG Changes, FromTo, T, Reason, Thermal; } CHG_LEVEL_LOG;

static VOID ChgWriteLevel(const CHG_LEVEL_LOG *l)
{
    WDFKEY key;
    if (!NT_SUCCESS(ParamsOpen(&key))) return;
    ParamSet(key, L"LastLevel", l->FromTo);          /* (from << 8) | to: 0 stock, 2 = 2 A, 3 = "3 A" (2800 mA) */
    ParamSet(key, L"LastLevelT", l->T);              /* deci-C at the transition (signed), 0x7FFF = no T */
    ParamSet(key, L"LastLevelReason", l->Reason);    /* CHG_R_*: 0 up, 31 >40 C, 13 >43 C, 34 >45 C, 14 <10 C, 15 no T, 30 HC off, 27 IclMa, 35 qcbattmngr FA0 */
    ParamSet(key, L"LevelChanges", l->Changes);
    ParamSet(key, L"ThermalStocks", l->Thermal);
    ParamFlush(key);
    WdfRegistryClose(key);
}

/* ------------------------------------------------------------------ watchdog: 1 s timer -> passive work item */
VOID ChgEvtTimer(WDFTIMER Timer)
{
    PCHG_CTX ctx = ChgGetCtx(WdfTimerGetParentObject(Timer));
    WdfWorkItemEnqueue(ctx->Work);       /* no-op if already queued */
}

/*
 * P1: arming with a delay. AddDevice of a boot-start driver runs before SMSS, when the SYSTEM hive is not
 * written to disk (ZwFlushKey there is a no-op), so the boot counter is taken here: >= 120 s after boot and
 * with the battery interface present. BootAttempts++ and ZwFlushKey FIRST, then Armed. Until then the filter
 * is a pure pass-through. A crash before arming (boot-start phase) is NOT counted: only the offline rollback helps.
 */
/*
 * R1 + 1.0.0.4: BootAttempts++ and the raise limit (10 attempts) are per BOOT, not per device object.
 * Parameters\ThisBoot is a VOLATILE key (gone after a reboot): created by the first arming of this boot with
 * RaiseAttempts = 0; a re-added PEXT instance in the same boot (pnputil update, disable/enable, rebalance) finds
 * it, arms without the increment and continues from its RaiseAttempts (unreadable -> 10 = passive).
 * If the key cannot be created, the filter does not arm (pass-through).
 */
static NTSTATUS ChgThisBootOpen(WDFKEY params, ULONG disposition, HANDLE *h, ULONG *disp)
{
    UNICODE_STRING n;
    OBJECT_ATTRIBUTES oa;
    RtlInitUnicodeString(&n, L"ThisBoot");
    InitializeObjectAttributes(&oa, &n, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, WdfRegistryWdmGetHandle(params), NULL);
    if (disposition == 0) return ZwOpenKey(h, KEY_SET_VALUE, &oa);
    return ZwCreateKey(h, KEY_QUERY_VALUE | KEY_SET_VALUE, &oa, 0, NULL, REG_OPTION_VOLATILE, disp);
}

static VOID ChgThisBootSet(HANDLE h, ULONG v)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, L"RaiseAttempts");
    (VOID)ZwSetValueKey(h, &n, 0, REG_DWORD, &v, sizeof(v));
}

static NTSTATUS ChgThisBoot(WDFKEY params, BOOLEAN *existed, ULONG *prior)
{
    UNICODE_STRING n;
    HANDLE h = NULL;
    ULONG disp = 0, got = 0;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION pi = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    NTSTATUS status;

    *existed = FALSE;
    *prior = CHG_RAISE_MAX_PER_BOOT;                    /* safe side */
    status = ChgThisBootOpen(params, 1, &h, &disp);
    if (!NT_SUCCESS(status)) return status;
    *existed = (disp == REG_OPENED_EXISTING_KEY) ? TRUE : FALSE;
    if (!*existed) {
        *prior = 0;
        ChgThisBootSet(h, 0);
    } else {
        RtlInitUnicodeString(&n, L"RaiseAttempts");
        if (NT_SUCCESS(ZwQueryValueKey(h, &n, KeyValuePartialInformation, pi, sizeof(buf), &got)) &&
            pi->Type == REG_DWORD && pi->DataLength == sizeof(ULONG)) {
            RtlCopyMemory(prior, pi->Data, sizeof(ULONG));
            if (*prior > CHG_RAISE_MAX_PER_BOOT) *prior = CHG_RAISE_MAX_PER_BOOT;
        }
    }
    ZwClose(h);
    return STATUS_SUCCESS;
}

/* after each raise attempt: the per-boot count for a later instance of this boot */
static VOID ChgThisBootStore(ULONG attempts)
{
    WDFKEY key;
    HANDLE h = NULL;
    if (!NT_SUCCESS(ParamsOpen(&key))) return;
    if (NT_SUCCESS(ChgThisBootOpen(key, 0, &h, NULL))) {
        ChgThisBootSet(h, attempts);
        ZwClose(h);
    }
    WdfRegistryClose(key);
}

static VOID ChgTryArm(PCHG_CTX ctx, BOOLEAN battery)
{
    WDFKEY key;
    ULONG boot;
    chg_u32 newBoot = 0;
    chg_u32 now = NowS();
    int due, arm;
    BOOLEAN repeat = FALSE;
    ULONG prior = CHG_RAISE_MAX_PER_BOOT;

    /* R2: one arming at a time (the work item can be re-queued by the timer and by ChgFb4Done) */
    if (InterlockedCompareExchange(&ctx->Arming, 1, 0) != 0) return;
    WdfWaitLockAcquire(ctx->Lock, NULL);
    due = ChgArmDue(&ctx->St, now, battery ? 1 : 0);
    WdfWaitLockRelease(ctx->Lock);
    if (!due || !NT_SUCCESS(ParamsOpen(&key))) goto out;
    if (!NT_SUCCESS(ChgThisBoot(key, &repeat, &prior))) {    /* safe side: no arming, retry at a later poll */
        WdfRegistryClose(key);
        goto out;
    }
    boot = ParamGet(key, L"BootAttempts", 0);
    arm = ChgArmDecide(boot, repeat ? 1 : 0, &newBoot);
    if (arm && !repeat) ParamSet(key, L"BootAttempts", newBoot);
    if (arm) ParamSet(key, L"Pipachg_Build", CHG_VERSION);
    ParamSet(key, L"Armed", arm ? 1 : 0);
    ParamSet(key, L"ArmRepeat", repeat ? 1 : 0);
    ParamSet(key, L"ArmTimeS", now);
    ParamFlush(key);
    WdfRegistryClose(key);
    WdfWaitLockAcquire(ctx->Lock, NULL);
    /* defence in depth: at most one FA0 + one FD0 per remaining attempt of this boot */
    /* per remaining attempt: raise FA0+FD0, <= 6 mode FA0, <= 3 restore FA0 (one per 3 A entry) */
    if (arm) ctx->RaiseBudget = (CHG_RAISE_BUDGET + CHG_MODE_SENDS_MAX + CHG_MODE_UPS_MAX) * (CHG_RAISE_MAX_PER_BOOT - prior);
    ChgSetArmed(&ctx->St, arm, repeat ? 1 : 0, prior, now);
    ctx->WrittenAttempts = ctx->St.RaiseAttempts;
    WdfWaitLockRelease(ctx->Lock);
out:
    InterlockedExchange(&ctx->Arming, 0);
}

VOID ChgEvtWork(WDFWORKITEM WorkItem)
{
    PCHG_CTX ctx = ChgGetCtx(WdfWorkItemGetParentObject(WorkItem));
    BOOLEAN poll = (ctx->Ticks++ % CHG_T_POLL_S) == 0;
    BOOLEAN tempOk = FALSE, haveEnabled = FALSE, reset, battery = FALSE, newTemp = FALSE;
    ULONG deciK = 0, enabled = 0, userOff = 0, iclMa = CHG_ICL_2A_MA, fccMa = 0, mode, trips, reason, raises, errors, lastFe4, oneShot, unplugs, attempts;
    chg_u32 effIcl = 0, effFcc = 0;
    CHG_LEVEL_LOG lvl;
    WDFKEY key;

    if (poll) {
        LONG seq;
        /* temperature comes from TempWork (outside the lock: the battery stack may talk to this filter) */
        if (!InterlockedCompareExchange(&ctx->Exiting, 0, 0)) WdfWorkItemEnqueue(ctx->TempWork);
        seq = InterlockedCompareExchange(&ctx->TempSeq, 0, 0);
        newTemp = seq != ctx->SeenTempSeq;
        if (newTemp) {
            ctx->SeenTempSeq = seq;
            tempOk = InterlockedCompareExchange(&ctx->TempOk, 0, 0) ? TRUE : FALSE;
            deciK = (ULONG)InterlockedCompareExchange(&ctx->TempDeciK, 0, 0);
        }
        battery = InterlockedCompareExchange(&ctx->BatteryPresent, 0, 0) ? TRUE : FALSE;
        ChgTryArm(ctx, battery);
        if (NT_SUCCESS(ParamsOpen(&key))) {
            enabled = ParamGet(key, L"Enabled", 0);     /* INF: 1 (rewritten on every install/update) */
            userOff = ParamGet(key, L"UserOff", 0);     /* owner's switch, never written by the INF: 1 = off */
            iclMa = ParamGet(key, L"IclMa", CHG_ICL_2A_MA); /* 2000 | 3000 (3 A mode, owner opt-in); else 2000 + log */
            fccMa = ParamGet(key, L"FccMa", 0);         /* 0 = qcbattmngr's FCC; 400..2500 (3 A mode only) */
            haveEnabled = TRUE;
            WdfRegistryClose(key);
        }
    }
    WdfWaitLockAcquire(ctx->Lock, NULL);
    ctx->St.Now = NowS();
    if (newTemp) ChgTempUpdate(&ctx->St, tempOk, deciK, ctx->St.Now);
    if (haveEnabled) {
        ChgSetEnabled(&ctx->St, &ctx->Ops, ChgEffectiveEnabled(enabled, userOff));
        (VOID)ChgSetConfig(&ctx->St, &ctx->Ops, iclMa, fccMa);
    }
    if (InterlockedExchange(&ctx->UnplugPending, 0)) ChgNoteUnplug(&ctx->St);
    reset = ChgWatchdogTick(&ctx->St, &ctx->Ops, ctx->St.Now) ? TRUE : FALSE;
    trips = ctx->St.Trips; reason = ctx->St.TripReason; raises = ctx->St.Raises; unplugs = ctx->St.Unplugs;
    oneShot = ctx->St.OneShotDone ? 0x100u | ctx->St.OneShotReason : ctx->St.OneShotReason;
    errors = ctx->St.Errors; lastFe4 = (ULONG)ctx->St.LastFe4; attempts = ctx->St.RaiseAttempts;
    mode = (ctx->St.Mode3 ? 3u : 2u) | (ctx->St.ModeUps << 4) | ((ctx->St.CfgRejects & 0xFFu) << 8) | ((ULONG)ctx->St.Cfg3A << 16) | ((ctx->St.CfgFccPre & 0x1Fu) << 20);
    ChgCfgEffective(&ctx->St, &effIcl, &effFcc);
    lvl.Changes = ctx->St.LevelChanges; lvl.FromTo = (ctx->St.LastLevelFrom << 8) | ctx->St.LastLevelTo;
    lvl.T = (ULONG)ctx->St.LastLevelT; lvl.Reason = ctx->St.LastLevelReason; lvl.Thermal = ctx->St.ThermalStocks;
    WdfWaitLockRelease(ctx->Lock);

    if (attempts != ctx->WrittenAttempts) {
        ctx->WrittenAttempts = attempts;
        ChgThisBootStore(attempts);
    }

    if (reset || trips != ctx->WrittenTrips || raises != ctx->WrittenRaises || oneShot != ctx->WrittenOneShot ||
        unplugs != ctx->WrittenUnplugs || attempts != ctx->WrittenRaiseLog || mode != ctx->WrittenMode) {
        ctx->WrittenMode = mode;
        ctx->WrittenRaiseLog = attempts;
        ctx->WrittenUnplugs = unplugs;
        ctx->WrittenTrips = trips;
        ctx->WrittenRaises = raises;
        ctx->WrittenOneShot = oneShot;
        ChgWriteCounters(ctx, trips, reason, raises, errors, lastFe4, oneShot, unplugs, attempts, mode, effIcl, effFcc, reset);
    }
    if (lvl.Changes != ctx->WrittenLevelChanges) {
        ctx->WrittenLevelChanges = lvl.Changes;
        ChgWriteLevel(&lvl);
    }
}

/* ------------------------------------------------------------------ I/O path */
static VOID ChgForwardAsync(PCHG_CTX ctx, WDFREQUEST Request)
{
    WDF_REQUEST_SEND_OPTIONS o;
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_SEND_AND_FORGET);
    if (!WdfRequestSend(Request, ctx->Lower, &o))
        WdfRequestComplete(Request, WdfRequestGetStatus(Request));
}

/* FA0 / FD0 (from qcbattmngr and PTCC): rewritten in place and forwarded synchronously under the lock */
static VOID ChgForwardSerialized(PCHG_CTX ctx, WDFREQUEST Request, ULONG Code, size_t OutLen)
{
    PVOID inBuf = NULL, outBuf = NULL;
    size_t inLen = 0, outSize = 0;
    WDF_REQUEST_SEND_OPTIONS o;
    NTSTATUS status;
    ULONG_PTR info;
    chg_u32 out0 = 0;
    int ok;

    if (!NT_SUCCESS(WdfRequestRetrieveInputBuffer(Request, 1, &inBuf, &inLen))) { inBuf = NULL; inLen = 0; }
    if (OutLen >= sizeof(ULONG) && !NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, sizeof(ULONG), &outBuf, &outSize)))
        outBuf = NULL;
    if (inLen > 0xFFFF) inLen = 0xFFFF;

    WdfWaitLockAcquire(ctx->Lock, NULL);
    ctx->St.Now = NowS();
    if (Code == CHG_IOCTL_FA0) ChgOnFa0(&ctx->St, (chg_u8 *)inBuf, (chg_u32)inLen);
    else                       ChgOnFd0(&ctx->St, &ctx->Ops, (chg_u8 *)inBuf, (chg_u32)inLen);

    WdfRequestFormatRequestUsingCurrentType(Request);
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_SYNCHRONOUS | WDF_REQUEST_SEND_OPTION_TIMEOUT);
    o.Timeout = WDF_REL_TIMEOUT_IN_MS(2000);
    (VOID)WdfRequestSend(Request, ctx->Lower, &o);
    status = WdfRequestGetStatus(Request);
    info = WdfRequestGetInformation(Request);
    ok = NT_SUCCESS(status);
    if (ok && outBuf != NULL && info >= sizeof(ULONG)) out0 = *(ULONG UNALIGNED *)outBuf;
    if (Code == CHG_IOCTL_FA0) ChgOnFa0Done(&ctx->St, ok, out0);
    else                       ChgOnFd0Done(&ctx->St, ok, out0);
    WdfWaitLockRelease(ctx->Lock);

    WdfRequestCompleteWithInformation(Request, status, info);
}

VOID ChgFb4Done(WDFREQUEST Request, WDFIOTARGET Target, PWDF_REQUEST_COMPLETION_PARAMS Params, WDFCONTEXT Context)
{
    PCHG_CTX ctx = (PCHG_CTX)Context;
    NTSTATUS status = Params->IoStatus.Status;
    ULONG_PTR info = Params->IoStatus.Information;
    PVOID out = NULL;
    size_t outLen = 0;

    UNREFERENCED_PARAMETER(Target);
    if (NT_SUCCESS(status) && info >= 12 && NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, 12, &out, &outLen)) &&
        ChgFb4IsUnplug(1, (const chg_u8 *)out, 12)) {
        InterlockedExchange(&ctx->UnplugPending, 1);
        WdfWorkItemEnqueue(ctx->Work);
    }
    WdfRequestCompleteWithInformation(Request, status, info);
}

static VOID ChgForwardFb4(PCHG_CTX ctx, WDFREQUEST Request)
{
    WdfRequestFormatRequestUsingCurrentType(Request);
    WdfRequestSetCompletionRoutine(Request, ChgFb4Done, ctx);
    if (!WdfRequestSend(Request, ctx->Lower, WDF_NO_SEND_OPTIONS))
        WdfRequestComplete(Request, WdfRequestGetStatus(Request));
}

VOID ChgEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutputBufferLength, size_t InputBufferLength, ULONG IoControlCode)
{
    PCHG_CTX ctx = ChgGetCtx(WdfIoQueueGetDevice(Queue));
    UNREFERENCED_PARAMETER(InputBufferLength);
    switch (IoControlCode) {
    case CHG_IOCTL_FA0:
    case CHG_IOCTL_FD0:
        ChgForwardSerialized(ctx, Request, IoControlCode, OutputBufferLength);
        return;
    case CHG_IOCTL_FB4:
        ChgForwardFb4(ctx, Request);
        return;
    default:
        ChgForwardAsync(ctx, Request);        /* FE4 (also b4=0 from qcbattmngr), 5068, 1040, ...: unchanged */
        return;
    }
}

/* ------------------------------------------------------------------ PnP / power */
NTSTATUS ChgEvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    PCHG_CTX ctx = ChgGetCtx(Device);
    UNREFERENCED_PARAMETER(PreviousState);
    WdfWaitLockAcquire(ctx->Lock, NULL);
    ctx->St.QcpmicStarted = 1;
    WdfWaitLockRelease(ctx->Lock);
    InterlockedExchange(&ctx->Exiting, 0);
    WdfTimerStart(ctx->Timer, WDF_REL_TIMEOUT_IN_MS(1000));
    return STATUS_SUCCESS;
}

NTSTATUS ChgEvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    PCHG_CTX ctx = ChgGetCtx(Device);
    ULONG state = CHG_EXIT_D3;

    if (TargetState == WdfPowerDevicePrepareForHibernation) state = CHG_EXIT_S4;
    else if (TargetState == WdfPowerDeviceD3Final) state = CHG_EXIT_S5;
    InterlockedExchange(&ctx->Exiting, 1);           /* TempWork: no new battery opens */
    if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
        WdfTimerStop(ctx->Timer, TRUE);
        WdfWorkItemFlush(ctx->Work);                  /* watchdog only (bounded: PMIC 200 ms, own sends 500 ms); TempWork is NOT flushed */
    } else {
        WdfTimerStop(ctx->Timer, FALSE);
    }
    /* upper filter: runs before qcpmicext leaves D0, so the lowering FD0 still reaches the PMIC */
    ChgExitToStock(ctx, state);
    return STATUS_SUCCESS;
}

NTSTATUS ChgEvtSelfManagedIoInit(WDFDEVICE Device)
{
    PCHG_CTX ctx = ChgGetCtx(Device);
    if (NT_SUCCESS(IoRegisterShutdownNotification(WdfDeviceWdmGetDeviceObject(Device))))
        ctx->ShutdownRegistered = TRUE;
    return STATUS_SUCCESS;
}

VOID ChgEvtSelfManagedIoCleanup(WDFDEVICE Device)
{
    PCHG_CTX ctx = ChgGetCtx(Device);
    if (ctx->ShutdownRegistered) {
        IoUnregisterShutdownNotification(WdfDeviceWdmGetDeviceObject(Device));
        ctx->ShutdownRegistered = FALSE;
    }
}

/* IRP_MJ_SHUTDOWN (registered by this filter only): lower to stock, complete */
NTSTATUS ChgEvtPreprocessShutdown(WDFDEVICE Device, PIRP Irp)
{
    ChgExitToStock(ChgGetCtx(Device), CHG_EXIT_SHUTDOWN_IRP);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* IRP_MN_QUERY_POWER for S4/S5: lower to stock, never fail the query, pass it on unchanged */
NTSTATUS ChgEvtPreprocessPower(WDFDEVICE Device, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    if (s->MinorFunction == IRP_MN_QUERY_POWER && s->Parameters.Power.Type == SystemPowerState &&
        s->Parameters.Power.State.SystemState >= PowerSystemHibernate && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        ChgExitToStock(ChgGetCtx(Device), s->Parameters.Power.State.SystemState == PowerSystemHibernate ?
                       CHG_EXIT_QUERY_S4 : CHG_EXIT_QUERY_S5);
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
}

/* ------------------------------------------------------------------ AddDevice / DriverEntry */
NTSTATUS ChgEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDFKEY key;
    ULONG boot, noAttach, enabled, userOff;
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES a;
    WDF_TIMER_CONFIG tc;
    WDF_WORKITEM_CONFIG wc;
    WDF_IO_QUEUE_CONFIG qc;
    WDFDEVICE dev;
    PCHG_CTX ctx;
    NTSTATUS status;
    UCHAR powerMinors[1] = { IRP_MN_QUERY_POWER };

    UNREFERENCED_PARAMETER(Driver);

    /* boot-start, before SMSS: READ ONLY (a write would not reach the disk). >= 3 or NoAttach=1 -> stay out.
       The counter is incremented at arming (ChgTryArm, >= 120 s). */
    status = ParamsOpen(&key);
    if (!NT_SUCCESS(status)) return STATUS_SUCCESS;          /* no parameters: do not attach */
    boot = ParamGet(key, L"BootAttempts", 0);
    noAttach = ParamGet(key, L"NoAttach", 0);
    enabled = ParamGet(key, L"Enabled", 0);
    userOff = ParamGet(key, L"UserOff", 0);
    WdfRegistryClose(key);
    if (ChgBootDecide(boot, noAttach) == CHG_BOOT_SKIP)
        return STATUS_SUCCESS;                                /* passive: not attached, pure pass-through */

    WdfFdoInitSetFilter(DeviceInit);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceD0Entry = ChgEvtD0Entry;
    pnp.EvtDeviceD0Exit = ChgEvtD0Exit;
    pnp.EvtDeviceSelfManagedIoInit = ChgEvtSelfManagedIoInit;
    pnp.EvtDeviceSelfManagedIoCleanup = ChgEvtSelfManagedIoCleanup;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    status = WdfDeviceInitAssignWdmIrpPreprocessCallback(DeviceInit, ChgEvtPreprocessPower, IRP_MJ_POWER, powerMinors, 1);
    if (!NT_SUCCESS(status)) return status;
    status = WdfDeviceInitAssignWdmIrpPreprocessCallback(DeviceInit, ChgEvtPreprocessShutdown, IRP_MJ_SHUTDOWN, NULL, 0);
    if (!NT_SUCCESS(status)) return status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, CHG_CTX);
    status = WdfDeviceCreate(&DeviceInit, &a, &dev);
    if (!NT_SUCCESS(status)) return status;

    ctx = ChgGetCtx(dev);
    ctx->Device = dev;
    ctx->Lower = WdfDeviceGetIoTarget(dev);
    ctx->Ops.Ctx = ctx;
    ctx->Ops.Read = ChgOpRead;
    ctx->Ops.Send = ChgOpSend;
    ctx->Ops.Log = ChgOpLog;
    ctx->RaiseBudget = 0;                                    /* set at arming */
    ChgInit(&ctx->St, ChgEffectiveEnabled(enabled, userOff), NowS());

    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = dev;
    status = WdfWaitLockCreate(&a, &ctx->Lock);
    if (!NT_SUCCESS(status)) return status;

    WDF_WORKITEM_CONFIG_INIT(&wc, ChgEvtWork);
    wc.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = dev;
    status = WdfWorkItemCreate(&wc, &a, &ctx->Work);
    if (!NT_SUCCESS(status)) return status;

    WDF_WORKITEM_CONFIG_INIT(&wc, ChgEvtTempWork);
    wc.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = dev;
    status = WdfWorkItemCreate(&wc, &a, &ctx->TempWork);
    if (!NT_SUCCESS(status)) return status;

    WDF_TIMER_CONFIG_INIT_PERIODIC(&tc, ChgEvtTimer, 1000);   /* 1 s (sleep-friendly period: later stage) */
    tc.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = dev;
    status = WdfTimerCreate(&tc, &a, &ctx->Timer);
    if (!NT_SUCCESS(status)) return status;

    /* every request passes; FA0/FD0 handled at PASSIVE (they block on the lock and are sent synchronously) */
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchParallel);
    qc.EvtIoDeviceControl = ChgEvtIoDeviceControl;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfIoQueueCreate(dev, &qc, &a, WDF_NO_HANDLE);
    return status;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, ChgEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
