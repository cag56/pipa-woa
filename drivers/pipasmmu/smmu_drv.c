/*
 * smmu_drv.c -- pipasmmu 1.0.0.5: apps SMMU readback and (armed by hand only) the PCIe0 stream mapping, Windows 11 ARM64, pipa.
 * A legacy kernel service (no INF, no device node, no device object, no IOCTL): `sc start pipasmmu` runs DriverEntry once,
 * the results stay in the registry, `sc stop pipasmmu` unloads it. StartType 3: never loaded by Windows on its own.
 *
 * Services\pipasmmu\Parameters (REG_DWORD, created as 0 by smmu-run.cmd install; a missing value = 0):
 *   SmmuRead   1 or 2 = the one minimal readback (smmu_core.h; the two values mean the same since 1.0.0.5), 0 = nothing.
 *   SmmuWrite  1 = after a readback create the missing SMRs (only together with PcieOnly = SmmuCbMode = SmmuVaOk = 1), anything else = nothing.
 *   PcieOnly   must be 1 for a write: confirms "SIDs 0x1C00/0x1C01 only" (nothing else is implemented).
 *   SmmuCbMode must be 1 for an SMMU write: the bank of the display stream 0x820. 0 (new context bank) needs reads of foreign banks: the code
 *              is gone, refused with 0x8E before anything is mapped. Anything else, or a wrong value type = refused.
 *   SmmuVaOk   1 = the person accepts that VA64, FSR and CBAR of the display bank are UNKNOWN (never read). Must be 1 for an SMMU write (else 0x8F,
 *              nothing mapped). In a read run 0 means: a good mapping gives 0x30 VA64_UNKNOWN instead of OK.
 *   BdfRead    1 = only the BDF->SID table of the PCIe0 wrapper: dump and verdict, no SMMU access (bdf_core.h). Alone.
 *   BdfWrite   1 together with SmmuWrite = 1 and PcieOnly = 1: write that table and NOTHING in the SMMU. SmmuRead, SmmuCbMode and SmmuVaOk must be 0.
 *   Open       1 while a run is in flight (flushed before the first MMIO). Found set at the start = the last run never came
 *              back (hang, 0x124): no MMIO until `smmu-run.cmd again` clears it. Step = the last step reached,
 *              At = physical address of the SMMU register that is accessed next. Both are flushed before that access (0 = none).
 * One-shot: SmmuRead = SmmuWrite = PcieOnly = SmmuCbMode = SmmuVaOk = BdfRead = BdfWrite = 0 is written, flushed and read back BEFORE the first mapping.
 * Services\pipasmmu\Run (results, deleted and created again by every start) and Services\pipasmmu\Boot are VOLATILE keys: they
 * exist only for this boot. Boot\WriteTried = one write attempt per boot, also over an unload and reload of the driver; taken back only
 * when the write refused the state of the display bank before the first write (sm_not_tried). Boot\BdfTried = the same for the BDF table, counted on its own.
 *
 * Mapped are only two 4 KB pages: GR0 (PAGE_READONLY in a read run) and, once the display bank is known, the first page of that bank, always
 * PAGE_READONLY. GR1 and every other bank have no virtual address at all, so no bug here can touch them. All MMIO is aligned 32 bit, Device-nGnRnE.
 * Nothing here can catch an SError or a synchronous external abort (bugcheck 0x124): the flushed Step is the evidence.
 */
#include <ntifs.h>
#include <aux_klib.h>
#include "smmu_core.h"
#include "bdf_core.h"

#define SM_TAG    'mSpP'
#define SM_BUILD  0x01000005UL           /* 1.0.0.5 */

/* wrapper codes (Run\Code), next to SM_* */
#define SMD_IDLE      0x80UL             /* both switches 0: nothing done */
#define SMD_OPEN      0x81UL             /* the previous run never came back */
#define SMD_DISARM    0x82UL             /* the switches could not be cleared for sure */
#define SMD_NOMAP     0x83UL
#define SMD_NOMEM     0x84UL
#define SMD_PCIEONLY  0x85UL             /* SmmuWrite = 1 without PcieOnly = 1 */
#define SMD_TRIED     0x86UL             /* a write was already tried in this boot */
#define SMD_SMMUSVC   0x87UL             /* another SMMU driver (or pipapwr) is in Services */
#define SMD_WLAN      0x88UL             /* a qcwlan driver is already loaded */
#define SMD_IORT      0x89UL             /* ACPI has an IORT: Windows knows the SMMU */
#define SMD_UNKNOWN   0x8AUL             /* one of these checks could not be done */
#define SMD_BADVAL    0x8BUL             /* SmmuRead/SmmuWrite/SmmuCbMode/SmmuVaOk value not defined */
#define SMD_BDFARM    0x8DUL             /* BdfWrite = 1 without SmmuWrite = 1 */
#define SMD_WLANSTART 0x8CUL             /* a qcwlan service exists and its Start is not 4 */
#define SMD_NEWCB     0x8EUL             /* SmmuWrite = 1 with SmmuCbMode = 0: a new context bank is not possible any more */
#define SMD_VAUNK     0x8FUL             /* SmmuWrite = 1 without SmmuVaOk = 1 */

/* Exported by ntoskrnl, not declared in the WDK headers. */
extern POBJECT_TYPE *IoDriverObjectType;
NTKERNELAPI NTSTATUS NTAPI ObReferenceObjectByName(_In_ PUNICODE_STRING ObjectName, _In_ ULONG Attributes,
    _In_opt_ PACCESS_STATE AccessState, _In_opt_ ACCESS_MASK DesiredAccess, _In_ POBJECT_TYPE ObjectType,
    _In_ KPROCESSOR_MODE AccessMode, _Inout_opt_ PVOID ParseContext, _Out_ PVOID *Object);

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD SmUnload;

typedef struct _SM_CTX {
    HANDLE Par;                          /* Parameters */
    HANDLE Run;                          /* volatile, fresh for every start */
    HANDLE Boot;                         /* volatile, kept until the reboot */
    PUCHAR Gr0;                          /* page 0 of the SMMU */
    PUCHAR Cb;                           /* first page of the display bank, read only; NULL until the core asks for it */
    ULONG CbOff;                         /* its offset */
    KIRQL Irql;
    ULONG Flushes;
    ULONGLONG FlushTime;                 /* 100 ns units, how long the breadcrumbs took */
    struct sm_rec *Rec;
    BOOLEAN DispDone;                    /* the display bank is already reported (as the write saw it) */
} SM_CTX;

/* ---- registry ---- */
static NTSTATUS SmPut(_In_ HANDLE k, _In_z_ PCWSTR name, _In_ ULONG type, _In_reads_bytes_(cb) const VOID *data, _In_ ULONG cb)
{
    UNICODE_STRING u;
    RtlInitUnicodeString(&u, name);
    return ZwSetValueKey(k, &u, 0, type, (PVOID)data, cb);
}
static NTSTATUS SmPutD(_In_ HANDLE k, _In_z_ PCWSTR name, _In_ ULONG v) { return SmPut(k, name, REG_DWORD, &v, sizeof(v)); }
static NTSTATUS SmGetD(_In_ HANDLE k, _In_z_ PCWSTR name, _Out_ PULONG v)
{
    UNICODE_STRING u;
    union { KEY_VALUE_PARTIAL_INFORMATION i; UCHAR b[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)]; } q;
    ULONG got = 0;
    NTSTATUS st;
    *v = 0;
    RtlInitUnicodeString(&u, name);
    st = ZwQueryValueKey(k, &u, KeyValuePartialInformation, &q, sizeof(q), &got);
    if (!NT_SUCCESS(st)) return st;
    if (q.i.Type != REG_DWORD || q.i.DataLength != sizeof(ULONG)) return STATUS_OBJECT_TYPE_MISMATCH;
    RtlCopyMemory(v, q.i.Data, sizeof(ULONG));
    return STATUS_SUCCESS;
}
static NTSTATUS SmOpen(_In_opt_ HANDLE root, _In_ PUNICODE_STRING path, _In_ BOOLEAN create, _In_ ULONG options, _Out_ PHANDLE k)
{
    OBJECT_ATTRIBUTES oa;
    ULONG disp;
    *k = NULL;
    InitializeObjectAttributes(&oa, path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, root, NULL);
    if (create) return ZwCreateKey(k, KEY_ALL_ACCESS, &oa, 0, NULL, options, &disp);
    return ZwOpenKey(k, KEY_READ, &oa);
}
static VOID SmAscii(_In_ HANDLE k, _In_z_ PCWSTR name, _In_z_ const char *s)
{
    WCHAR w[128];
    ULONG i = 0;
    while (s[i] && i < 127) { w[i] = (WCHAR)(UCHAR)s[i]; i++; }
    w[i] = 0;
    (VOID)SmPut(k, name, REG_SZ, w, (i + 1) * sizeof(WCHAR));
}

/* ---- small text builder (ASCII) ---- */
typedef struct { char b[128]; ULONG n; } SM_TXT;
static VOID TxC(_Inout_ SM_TXT *t, char c) { if (t->n < sizeof(t->b) - 1) { t->b[t->n++] = c; t->b[t->n] = 0; } }
static VOID TxS(_Inout_ SM_TXT *t, _In_z_ const char *s) { while (*s) TxC(t, *s++); }
static VOID TxD(_Inout_ SM_TXT *t, ULONG v)
{
    char d[10];
    ULONG i = 0;
    do { d[i++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (i) TxC(t, d[--i]);
}
static VOID TxX(_Inout_ SM_TXT *t, ULONG v)
{
    ULONG s;
    TxS(t, "0x");
    for (s = 32; s; s -= 4) TxC(t, "0123456789ABCDEF"[(v >> (s - 4)) & 0xF]);
}

/* ---- core callbacks ---- (every offset already passed sm_rd_ok / sm_wr_ok) */
static sm_u32 SmRd(void *ctx, sm_u32 off)
{
    SM_CTX *c = (SM_CTX *)ctx;
    if (off & 3) return SM_NOTREAD;
    if (off < PAGE_SIZE) return READ_REGISTER_ULONG((volatile ULONG *)(c->Gr0 + off));            /* DSB before */
    if (!c->Cb || off != c->CbOff) return SM_NOTREAD;                                             /* SCTLR only */
    return READ_REGISTER_ULONG((volatile ULONG *)c->Cb);
}
static void SmWr(void *ctx, sm_u32 off, sm_u32 v)
{
    SM_CTX *c = (SM_CTX *)ctx;
    if ((off & 3) || off < SM_SMR(0) || off >= SM_S2CR(SM_MAX_SMR)) return;                       /* SMR and S2CR only */
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG((volatile ULONG *)(c->Gr0 + off), v);     /* DSB before */
    _DataSynchronizationBarrier();                                 /* dsb sy: the next write (S2CR -> SMR) starts after this one */
}
static NTSTATUS SmPutPlan(_In_ SM_CTX *c)
{
    ULONG p[9], i;
    const struct sm_rec *r = c->Rec;
    for (i = 0; i < 2; i++) { p[3 * i] = r->e[i].idx; p[3 * i + 1] = r->e[i].smr_old; p[3 * i + 2] = r->e[i].s2_old; }
    p[6] = r->wcb; p[7] = r->wsctlr;             /* the display bank, never written */
    p[8] = r->cbmode;
    return SmPut(c->Par, L"Plan", REG_BINARY, p, sizeof(p));
}
static int SmStep(void *ctx, sm_u32 step, sm_u32 off)
{
    SM_CTX *c = (SM_CTX *)ctx;
    PHYSICAL_ADDRESS pa;
    ULONGLONG t;
    NTSTATUS st = STATUS_SUCCESS;

    if (step == SM_ST_SCTLR && !c->Cb) {         /* a mapping does not touch the device */
        if ((off & (PAGE_SIZE - 1)) || off < PAGE_SIZE || off > SM_WINDOW - PAGE_SIZE) return 0;
        pa.QuadPart = (LONGLONG)SM_BASE + off;
        c->Cb = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READONLY | PAGE_NOCACHE);
        if (!c->Cb) return 0;
        c->CbOff = off;
    }
    t = KeQueryInterruptTime();
    if (step == SM_ST_WRITE) st = SmPutPlan(c);  /* indices, CB and every old value, on disk before the first write */
    if (NT_SUCCESS(st)) st = SmPutD(c->Par, L"Step", step);
    if (NT_SUCCESS(st)) st = SmPutD(c->Par, L"At", step == SM_ST_DONE ? 0 : SM_BASE + off);
    if (NT_SUCCESS(st)) st = ZwFlushKey(c->Par);
    c->FlushTime += KeQueryInterruptTime() - t;
    c->Flushes++;
    return NT_SUCCESS(st);
}
static void SmCrit(void *ctx, int enter)
{
    SM_CTX *c = (SM_CTX *)ctx;
    if (enter) KeRaiseIrql(DISPATCH_LEVEL, &c->Irql); else KeLowerIrql(c->Irql);
}

/* ---- who else could own the SMMU (write only) ---- */
static ULONG SmCheckServices(_In_ HANDLE run)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services");
    UNICODE_STRING drv;
    HANDLE k, sk;
    ULONG i, got, n, start, have, res = SM_OK, seen = 0;
    int cls;
    NTSTATUS st;
    PVOID obj;
    const ULONG cb = 1024;
    PKEY_BASIC_INFORMATION b;
    WCHAR w[80];

    if (!NT_SUCCESS(SmOpen(NULL, &path, FALSE, 0, &k))) return SMD_UNKNOWN;
    b = (PKEY_BASIC_INFORMATION)ExAllocatePool2(POOL_FLAG_PAGED, cb, SM_TAG);
    if (!b) { ZwClose(k); return SMD_NOMEM; }
    for (i = 0; res == SM_OK; i++) {
        st = ZwEnumerateKey(k, i, KeyBasicInformation, b, cb, &got);
        if (st == STATUS_NO_MORE_ENTRIES) break;
        if (!NT_SUCCESS(st)) { res = SMD_UNKNOWN; break; }
        seen++;
        n = b->NameLength / sizeof(WCHAR);
        cls = sm_svc_class((const unsigned short *)b->Name, n);
        if (cls == SM_SVC_NONE) continue;
        if (cls == SM_SVC_SMMU) res = SMD_SMMUSVC;
        if (cls == SM_SVC_WLAN && n >= 60) res = SMD_UNKNOWN;
        if (cls == SM_SVC_WLAN && n < 60) {
            drv.Buffer = b->Name;                          /* Start must be 4: a reboot would load it without the mapping */
            drv.Length = drv.MaximumLength = (USHORT)b->NameLength;
            have = 0;
            start = 0;
            if (NT_SUCCESS(SmOpen(k, &drv, FALSE, 0, &sk))) {
                have = NT_SUCCESS(SmGetD(sk, L"Start", &start));
                ZwClose(sk);
            }
            if (!sm_wlan_start_ok((int)have, start)) res = SMD_WLANSTART;
            RtlCopyMemory(w, L"\\Driver\\", 8 * sizeof(WCHAR));
            RtlCopyMemory(w + 8, b->Name, n * sizeof(WCHAR));
            w[8 + n] = 0;
            RtlInitUnicodeString(&drv, w);
            st = ObReferenceObjectByName(&drv, OBJ_CASE_INSENSITIVE, NULL, 0, *IoDriverObjectType, KernelMode, NULL, &obj);
            if (NT_SUCCESS(st)) { ObDereferenceObject(obj); res = SMD_WLAN; }
            else if (st != STATUS_OBJECT_NAME_NOT_FOUND) res = SMD_UNKNOWN;
        }
        if (res != SM_OK) (VOID)SmPut(run, L"RefusedBy", REG_SZ, b->Name, n * sizeof(WCHAR));
    }
    if (res == SM_OK && seen < 50) res = SMD_UNKNOWN;       /* not a believable list */
    (VOID)SmPutD(run, L"Services", seen);
    ExFreePoolWithTag(b, SM_TAG);
    ZwClose(k);
    return res;
}
static ULONG SmCheckIort(_In_ HANDLE run)
{
    ULONG ids[64], got = 0, i, apic = 0, iort = 0;
    NTSTATUS st = AuxKlibInitialize();
    if (NT_SUCCESS(st)) st = AuxKlibEnumerateSystemFirmwareTables('ACPI', ids, sizeof(ids), &got);
    (VOID)SmPutD(run, L"AcpiRc", (ULONG)st);
    if (!NT_SUCCESS(st)) return SMD_UNKNOWN;
    for (i = 0; i < got / sizeof(ULONG) && i < RTL_NUMBER_OF(ids); i++) {
        if (ids[i] == 'CIPA') apic = 1;                     /* "APIC" in memory order */
        if (ids[i] == 'TROI') iort = 1;                     /* "IORT" */
    }
    (VOID)SmPutD(run, L"AcpiIort", iort);
    return iort ? SMD_IORT : apic ? SM_OK : SMD_UNKNOWN;
}

/* ---- results ---- */
static VOID SmPutSid(_In_ SM_CTX *c, _In_z_ PCWSTR name, _In_ ULONG k)
{
    SM_TXT t;
    const struct sm_rec *r = c->Rec;
    ULONG i = r->sid_idx[k];
    t.n = 0;
    if (!r->ns2 || r->ns2 != r->n) { TxS(&t, "not read"); }
    else if (r->sid_cnt[k] == 0 || i >= SM_MAX_SMR) { TxS(&t, "none"); }
    else { TxD(&t, i); TxC(&t, ','); TxX(&t, r->smr[i]); TxC(&t, ','); TxX(&t, r->s2cr[i]); }
    SmAscii(c->Run, name, t.b);
}
/* The bank of 0x820: SCTLR is the only register that is read. No DispRegs/OurCb values since 1.0.0.5. */
static VOID SmPutDisp(_In_ SM_CTX *c)
{
    const struct sm_rec *r = c->Rec;
    SM_TXT t;
    t.n = 0;
    SmPutD(c->Run, L"DispCode", sm_disp_eval(r));           /* 1 = the write would accept the bank; 0 = not read */
    SmAscii(c->Run, L"Va64", "UNKNOWN, not read (also FSR, CBAR, TTBR)");
    if (!r->sctlr_ok) {
        if (!r->ns2 || r->ns2 != r->n) TxS(&t, "not read");
        else { TxS(&t, "none, SMRs that match 0x820: "); TxD(&t, r->disp_cnt); }
    } else {
        TxS(&t, "cb "); TxD(&t, r->disp_cb); TxS(&t, " SMR "); TxD(&t, r->disp_idx);
        TxS(&t, " SCTLR "); TxX(&t, r->sctlr); TxS(&t, " VA64=UNKNOWN");
    }
    SmAscii(c->Run, L"DisplayCb", t.b);
}
static VOID SmReport(_In_ SM_CTX *c)
{
    const struct sm_rec *r = c->Rec;
    SM_TXT t;
    ULONG i;
    WCHAR nm[8];

    if (r->nid > 0) SmPutD(c->Run, L"ID0", r->id0); else SmAscii(c->Run, L"ID0", "not read");
    if (r->nid > 1) SmPutD(c->Run, L"ID1", r->id1); else SmAscii(c->Run, L"ID1", "not read");
    SmPutD(c->Run, L"SmrRead", r->nsmr);                    /* how many entries of the two tables were really read */
    SmPutD(c->Run, L"S2Read", r->ns2);
    if (r->ns2 && r->ns2 == r->n) SmPutD(c->Run, L"Valid", r->nvalid); else SmAscii(c->Run, L"Valid", "not read");
    SmPutD(c->Run, L"Unstable", r->unstable);
    SmPutD(c->Run, L"ReadBlocked", r->rblocked);
    SmPutD(c->Run, L"NoCrumb", r->nocrumb);
    SmPutD(c->Run, L"FreeFirst", r->free_first);            /* first VALID = 0 entry; FreeIdx = the one that the write takes, 0xFFFFFFFF = none or not read */
    SmPutD(c->Run, L"FreeIdx", r->free_idx);
    SmPutD(c->Run, L"SkipS2", r->skip_s2);                  /* free entries whose S2CR is not FAULT: information only */
    for (i = 0; i < r->nsmr && i < SM_MAX_SMR; i++) {       /* S000..S127: valid entries and every S2CR that was read and is not FAULT */
        if (!(r->smr[i] & SM_SMR_VALID) && (i >= r->ns2 || SM_S2_TYPE(r->s2cr[i]) == 2)) continue;
        nm[0] = L'S'; nm[1] = (WCHAR)(L'0' + i / 100); nm[2] = (WCHAR)(L'0' + i / 10 % 10); nm[3] = (WCHAR)(L'0' + i % 10); nm[4] = 0;
        t.n = 0;
        TxS(&t, "SMR "); TxX(&t, r->smr[i]); TxS(&t, " S2CR "); if (i < r->ns2) TxX(&t, r->s2cr[i]); else TxS(&t, "not read");
        SmAscii(c->Run, nm, t.b);
    }
    SmPutD(c->Run, L"CbNote", r->note);                     /* SM_N_*: 1 display CB, 2 stall, 0x10 attributes, 0x20 users, 0x40 VA64 unknown */
    if (!c->DispDone) SmPutDisp(c);
    SmPutSid(c, L"SID1C00", 0);
    SmPutSid(c, L"SID1C01", 1);
    t.n = 0;
    if (!r->ns2 || r->ns2 != r->n) TxS(&t, "not read"); else if (r->cb == SM_NOTREAD) TxS(&t, "none"); else TxD(&t, r->cb);
    SmAscii(c->Run, L"CB", t.b);
}

/* ---- one run ---- */
static ULONG SmRun(_In_ SM_CTX *c, _In_ ULONG wrm, _In_ ULONG cbm, _In_ ULONG vaok)
{
    struct sm_io io;
    PHYSICAL_ADDRESS pa;
    ULONG code, i;

    c->Rec = (struct sm_rec *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(struct sm_rec), SM_TAG);
    if (!c->Rec) return SMD_NOMEM;
    pa.QuadPart = SM_BASE;
    c->Gr0 = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, (wrm ? PAGE_READWRITE : PAGE_READONLY) | PAGE_NOCACHE);
    if (!c->Gr0) return SMD_NOMAP;

    io.ctx = c;
    io.rd = SmRd;
    io.wr = wrm ? SmWr : NULL;
    io.step = SmStep;
    io.crit = SmCrit;

    code = sm_read(&io, c->Rec, vaok);
    if (wrm) {
        struct sm_rec *r = c->Rec;
        ULONG w = sm_write(&io, r, cbm);
        ULONG v[2 * 9];
        SmPutDisp(c); c->DispDone = TRUE;                   /* what the write saw, also when it refused (the record is read anew below) */
        if (sm_not_tried(r)) (VOID)SmPutD(c->Boot, L"WriteTried", 0);
        SmPutD(c->Run, L"WriteCode", w);
        SmAscii(c->Run, L"WriteResult", sm_name(w));
        SmPutD(c->Run, L"Writes", r->nwrites);
        SmPutD(c->Run, L"Blocked", r->wblocked);
        SmPutD(c->Run, L"RolledBack", r->rolled);
        SmPutD(c->Run, L"NotRestored", r->notrestored);
        SmPutD(c->Run, L"CbKept", r->cb_kept);
        SmPutD(c->Run, L"CbDiff", r->wdiff);
        SmPutD(c->Run, L"WriteCb", r->wcb);
        for (i = 0; i < 2; i++) {
            v[9 * i] = r->e[i].idx; v[9 * i + 1] = r->e[i].smr_old; v[9 * i + 2] = r->e[i].s2_old;
            v[9 * i + 3] = r->e[i].smr_new; v[9 * i + 4] = r->e[i].s2_mid; v[9 * i + 5] = r->e[i].s2_new;
            v[9 * i + 6] = r->e[i].smr_back; v[9 * i + 7] = r->e[i].s2_back; v[9 * i + 8] = r->e[i].did;
        }
        SmPut(c->Run, L"Pair", REG_BINARY, v, sizeof(v));
        code = sm_read(&io, r, vaok);                       /* a fresh readback decides, also after EXISTS */
        if (w != SM_OK && w != SM_W_EXISTS) code = w;       /* a failed write never gives OK */
    }
    SmReport(c);
    SmPutD(c->Run, L"Flushes", c->Flushes);
    SmPutD(c->Run, L"FlushMs", (ULONG)(c->FlushTime / 10000));
    return code;
}

/* ---- BDF->SID table ---- */
typedef struct _SM_BDF {
    SM_CTX *c;
    PUCHAR Parf, GccPcie, GccVote;       /* GCC: two read only pages */
    struct bdf_rec r;
} SM_BDF;
static sm_u32 BdGcc(void *ctx, sm_u32 off)
{
    SM_BDF *b = (SM_BDF *)ctx;
    PUCHAR p = (off & ~0xFFFu) == (BDF_GCC_GDSCR & ~0xFFFu) ? b->GccPcie : (off & ~0xFFFu) == (BDF_GCC_VOTE & ~0xFFFu) ? b->GccVote : NULL;
    if (!p || (off & 3)) return SM_NOTREAD;
    return READ_REGISTER_ULONG((volatile ULONG *)(p + (off & 0xFFF)));
}
static sm_u32 BdRd(void *ctx, sm_u32 off)
{
    SM_BDF *b = (SM_BDF *)ctx;
    if ((off & 3) || off > BDF_PARF_SIZE - 4) return SM_NOTREAD;
    return READ_REGISTER_ULONG((volatile ULONG *)(b->Parf + off));
}
static void BdWr(void *ctx, sm_u32 off, sm_u32 v)
{
    SM_BDF *b = (SM_BDF *)ctx;
    if ((off & 3) || off < BDF_TABLE(0) || off > BDF_TABLE(BDF_N - 1)) return;      /* second check, next to bdf_wr_ok */
    WRITE_REGISTER_ULONG((volatile ULONG *)(b->Parf + off), v);
    _DataSynchronizationBarrier();
}
static void BdStep(void *ctx, sm_u32 step)
{
    SM_BDF *b = (SM_BDF *)ctx;
    (VOID)SmPutD(b->c->Par, L"Step", step);
    (VOID)ZwFlushKey(b->c->Par);
}
static int BdSave(void *ctx)             /* the old table on the disk before the first write, or no write at all */
{
    SM_BDF *b = (SM_BDF *)ctx;
    return NT_SUCCESS(SmPut(b->c->Par, L"BdfOld", REG_BINARY, b->r.tab, sizeof(b->r.tab))) && NT_SUCCESS(ZwFlushKey(b->c->Par));
}
static void BdCrit(void *ctx, int enter) { SmCrit(((SM_BDF *)ctx)->c, enter); }
static PUCHAR BdMap(_In_ ULONG pa32, _In_ ULONG size, _In_ ULONG prot)
{
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = pa32;
    return (PUCHAR)MmMapIoSpaceEx(pa, size, prot | PAGE_NOCACHE);
}
static ULONG SmBdfRun(_In_ SM_CTX *c, _In_ ULONG wrm)
{
    struct bdf_io io;
    ULONG code = SMD_NOMAP;
    SM_BDF *b = (SM_BDF *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(SM_BDF), SM_TAG);
    struct bdf_rec *r;

    if (!b) return SMD_NOMEM;
    r = &b->r;
    b->c = c;
    b->GccPcie = BdMap(BDF_GCC_PA + (BDF_GCC_GDSCR & ~0xFFFu), PAGE_SIZE, PAGE_READONLY);
    b->GccVote = BdMap(BDF_GCC_PA + (BDF_GCC_VOTE & ~0xFFFu), PAGE_SIZE, PAGE_READONLY);
    b->Parf = BdMap(BDF_PARF_PA, BDF_PARF_SIZE, wrm ? PAGE_READWRITE : PAGE_READONLY);     /* a mapping does not touch the device */
    if (b->GccPcie && b->GccVote && b->Parf) {
        io.ctx = b;
        io.gcc = BdGcc;
        io.rd = BdRd;
        io.wr = wrm ? BdWr : NULL;
        io.step = BdStep;
        io.save = BdSave;
        io.crit = BdCrit;
        code = bdf_read(&io, r);
        if (wrm) {
            SmAscii(c->Run, L"BdfBefore", bdf_name(code));
            code = bdf_write(&io, r);
            if (bdf_not_tried(r)) (VOID)SmPutD(c->Boot, L"BdfTried", 0);
            SmPutD(c->Run, L"WriteCode", code);
            SmAscii(c->Run, L"WriteResult", bdf_name(code));
            SmPutD(c->Run, L"Writes", r->nwrites);
            SmPutD(c->Run, L"Blocked", r->wblocked);
            SmPutD(c->Run, L"RolledBack", r->rolled);
            SmPutD(c->Run, L"NotRestored", r->notrestored);
            SmPutD(c->Run, L"BdfBadIdx", r->bad_idx);
            if (r->backed) SmPut(c->Run, L"BdfBack", REG_BINARY, r->back, sizeof(r->back));
        }
        SmAscii(c->Run, L"BdfVerdict", bdf_name(code));
        SmPut(c->Run, L"BdfGcc", REG_BINARY, r->gcc, sizeof(r->gcc));      /* GDSCR BCR VOTE CFG_AHB AUX SLV_AXI MSTR_AXI (last look) */
        SmPutD(c->Run, L"BdfLtssm", r->ltssm);
        if (r->dumped) {
            SmPutD(c->Run, L"BdfCfg", r->cfg);
            SmPutD(c->Run, L"BdfNonZero", r->nonzero);
            SmPutD(c->Run, L"Bdf00", r->tab[0]);
            SmPutD(c->Run, L"Bdf15", r->tab[BDF_EP_IDX]);
            SmPut(c->Run, L"BdfTable", REG_BINARY, r->tab, sizeof(r->tab));        /* as it was before any write */
        }
    }
    if (b->Parf) MmUnmapIoSpace(b->Parf, BDF_PARF_SIZE);
    if (b->GccVote) MmUnmapIoSpace(b->GccVote, PAGE_SIZE);
    if (b->GccPcie) MmUnmapIoSpace(b->GccPcie, PAGE_SIZE);
    ExFreePoolWithTag(b, SM_TAG);
    return code;
}

VOID SmUnload(_In_ PDRIVER_OBJECT d) { UNREFERENCED_PARAMETER(d); }

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING par = RTL_CONSTANT_STRING(L"Parameters"), run = RTL_CONSTANT_STRING(L"Run"), boot = RTL_CONSTANT_STRING(L"Boot");
    UNICODE_STRING pf = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters");
    HANDLE svc = NULL, k;
    SM_CTX c;
    ULONG rdm = 0, wrm = 0, cbm = 0, vaok = 0, bdr = 0, bdw = 0, pcie = 0, open = 0, tried = 0, code, v;
    NTSTATUS st;

    DriverObject->DriverUnload = SmUnload;
    RtlZeroMemory(&c, sizeof(c));
    if (!NT_SUCCESS(SmOpen(NULL, RegistryPath, TRUE, REG_OPTION_NON_VOLATILE, &svc))) return STATUS_SUCCESS;
    st = SmOpen(svc, &par, TRUE, REG_OPTION_NON_VOLATILE, &c.Par);
    if (NT_SUCCESS(st)) st = SmOpen(svc, &boot, TRUE, REG_OPTION_VOLATILE, &c.Boot);
    if (NT_SUCCESS(st)) st = SmOpen(svc, &run, TRUE, REG_OPTION_VOLATILE, &c.Run);
    if (NT_SUCCESS(st)) {                                           /* no value of an older run may survive */
        st = ZwDeleteKey(c.Run);
        ZwClose(c.Run);
        c.Run = NULL;
        if (NT_SUCCESS(st)) st = SmOpen(svc, &run, TRUE, REG_OPTION_VOLATILE, &c.Run);
    }
    ZwClose(svc);
    if (!NT_SUCCESS(st)) goto out;

    (VOID)SmGetD(c.Par, L"SmmuRead", &rdm);
    (VOID)SmGetD(c.Par, L"SmmuWrite", &wrm);
    (VOID)SmGetD(c.Par, L"PcieOnly", &pcie);
    st = SmGetD(c.Par, L"SmmuCbMode", &cbm);
    if (!NT_SUCCESS(st) && st != STATUS_OBJECT_NAME_NOT_FOUND) cbm = ~0UL;      /* unreadable is refused */
    st = SmGetD(c.Par, L"SmmuVaOk", &vaok);
    if (!NT_SUCCESS(st) && st != STATUS_OBJECT_NAME_NOT_FOUND) vaok = ~0UL;
    (VOID)SmGetD(c.Par, L"BdfRead", &bdr);
    st = SmGetD(c.Par, L"BdfWrite", &bdw);
    if (!NT_SUCCESS(st) && st != STATUS_OBJECT_NAME_NOT_FOUND) bdw = ~0UL;      /* unreadable must not turn into an SMMU write */
    (VOID)SmGetD(c.Par, L"Open", &open);
    (VOID)SmGetD(c.Boot, bdw ? L"BdfTried" : L"WriteTried", &tried);
    SmPutD(c.Run, L"Build", SM_BUILD);
    SmPutD(c.Run, L"ReadSeen", rdm);
    SmPutD(c.Run, L"WriteSeen", wrm);
    SmPutD(c.Run, L"CbModeSeen", cbm);
    SmPutD(c.Run, L"VaOkSeen", vaok);
    SmPutD(c.Run, L"BdfReadSeen", bdr);
    SmPutD(c.Run, L"BdfWriteSeen", bdw);
    if (NT_SUCCESS(SmOpen(NULL, &pf, FALSE, 0, &k))) {      /* ties the result to what the marker will say */
        if (NT_SUCCESS(SmGetD(k, L"BootId", &v))) SmPutD(c.Run, L"BootId", v);
        if (NT_SUCCESS(SmGetD(k, L"BaseTime", &v))) SmPutD(c.Run, L"BaseTime", v);
        ZwClose(k);
    }

    if (rdm == 0 && wrm == 0 && bdr == 0 && bdw == 0) { code = SMD_IDLE; goto done; }       /* the default: no mapping, no MMIO */

    /* one-shot: cleared, on disk and read back before anything else */
    st = SmPutD(c.Par, L"SmmuRead", 0);
    if (NT_SUCCESS(st)) st = SmPutD(c.Par, L"SmmuWrite", 0);
    if (NT_SUCCESS(st)) st = SmPutD(c.Par, L"PcieOnly", 0);
    if (NT_SUCCESS(st)) st = SmPutD(c.Par, L"SmmuCbMode", 0);
    if (NT_SUCCESS(st)) st = SmPutD(c.Par, L"SmmuVaOk", 0);
    if (NT_SUCCESS(st)) st = SmPutD(c.Par, L"BdfRead", 0);
    if (NT_SUCCESS(st)) st = SmPutD(c.Par, L"BdfWrite", 0);
    if (NT_SUCCESS(st) && !open) st = SmPutD(c.Par, L"Step", 0);    /* 0 = before the first access (mapping) */
    if (NT_SUCCESS(st) && !open) st = SmPutD(c.Par, L"At", 0);
    if (NT_SUCCESS(st) && !open) st = SmPutD(c.Par, L"Open", 1);
    if (NT_SUCCESS(st)) st = ZwFlushKey(c.Par);
    if (!NT_SUCCESS(st) || !NT_SUCCESS(SmGetD(c.Par, L"SmmuRead", &v)) || v || !NT_SUCCESS(SmGetD(c.Par, L"SmmuWrite", &v)) || v ||
        !NT_SUCCESS(SmGetD(c.Par, L"SmmuCbMode", &v)) || v || !NT_SUCCESS(SmGetD(c.Par, L"SmmuVaOk", &v)) || v ||
        !NT_SUCCESS(SmGetD(c.Par, L"BdfRead", &v)) || v ||
        !NT_SUCCESS(SmGetD(c.Par, L"BdfWrite", &v)) || v) {
        code = SMD_DISARM;                                          /* Open stays: the next run needs a look */
        goto done;
    }
    if (open) { code = SMD_OPEN; goto done; }                       /* Open and Step keep the evidence */

    if (rdm > 2 || wrm > 1 || cbm > SM_CB_DISPLAY || vaok > 1) code = SMD_BADVAL;
    else if (bdr > 1 || bdw > 1 || ((bdr || bdw) && (rdm || cbm || vaok)) || (bdr && (wrm || bdw))) code = SMD_BADVAL;     /* never mixed with an SMMU run */
    else if (bdw && !wrm) code = SMD_BDFARM;
    else if (!wrm) code = SM_OK;
    else if (pcie != 1) code = SMD_PCIEONLY;
    else if (!bdw && cbm != SM_CB_DISPLAY) code = SMD_NEWCB;        /* a new bank would need reads of foreign banks: the code is gone */
    else if (!bdw && vaok != 1) code = SMD_VAUNK;
    else if (tried) code = SMD_TRIED;
    else {
        code = SmCheckServices(c.Run);
        if (code == SM_OK) code = SmCheckIort(c.Run);
        if (code == SM_OK && !NT_SUCCESS(SmPutD(c.Boot, bdw ? L"BdfTried" : L"WriteTried", 1))) code = SMD_UNKNOWN;
    }
    if (code == SM_OK && (bdr || bdw)) code = SmBdfRun(&c, bdw);
    else if (code == SM_OK) {
        code = SmRun(&c, wrm, cbm, vaok);
        if (c.Cb) MmUnmapIoSpace(c.Cb, PAGE_SIZE);
        if (c.Gr0) MmUnmapIoSpace(c.Gr0, PAGE_SIZE);
        if (c.Rec) ExFreePoolWithTag(c.Rec, SM_TAG);
    }
    (VOID)SmPutD(c.Par, L"Open", 0);
    (VOID)SmPutD(c.Par, L"LastCode", code);
    (VOID)ZwFlushKey(c.Par);

done:
    SmAscii(c.Run, L"Reason", code >= SMD_IDLE ? "WRAPPER" : (bdr || bdw) ? bdf_name(code) : sm_name(code));
    SmPutD(c.Run, L"Code", code);                                   /* last: smmu-run.cmd waits for it */
out:
    if (c.Run) ZwClose(c.Run);
    if (c.Boot) ZwClose(c.Boot);
    if (c.Par) ZwClose(c.Par);
    return STATUS_SUCCESS;                                          /* loaded and idle; `sc stop` unloads it */
}
