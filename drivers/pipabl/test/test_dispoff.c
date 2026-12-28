// SPDX-License-Identifier: MIT
/* test_dispoff.c -- the real pipabl.c on a PC with a model of the clocks, the GENI SE and the KTZ8866.
 *   cc -Ifake -I.. -o t test_dispoff.c && ./t [-v]      (-DSRC='"other.c"' runs another version)
 * -v prints every write that leaves the driver (chip, GCC, TLMM), in order: that is the write list for the owner. */
#ifndef SRC
#define SRC "../pipabl.c"
#endif
#include SRC

/* ---------------------------------------------------------------- model */
static struct { ULONGLONG pa; ULONG *mem; } g_map[16]; static int g_nmap;
static UCHAR K[0x18]; static int verbose, lockd, fatal, bad, nfail, failN, ndisp, chipW, gccW, tlmmW, dark, deaf;
static double us; static UCHAR tx[8]; static int ntx, want, regp, rxn; static UCHAR rxv; static ULONG cmd, irq;
static struct { const wchar_t *n; ULONG v; } reg[128]; static int nreg, skipOne, noclk;
static int glitch, glitchAt; static EVT_WDF_TIMER *tmf; static double tmDue; static int race;   /* reads of 0x08 that say 0x00 without an error: how many, after how many good ones */
static POWER_SETTING_CALLBACK *cb; static PVOID cbctx; static ULONG dispState = 1; static int regFlushed;

static ULONG *mem(ULONGLONG pa) { for (int i = 0; i < g_nmap; i++) if (g_map[i].pa == pa) return g_map[i].mem;
    g_map[g_nmap].pa = pa; return g_map[g_nmap++].mem = calloc(1, 0x4000); }
static int irql; static int w8, regW;
static ULONGLONG find(volatile ULONG *p, ULONG *off) { if (irql) { bad++; printf("HARDWARE IN THE CALLBACK\n"); } for (int i = 0; i < g_nmap; i++) if (p >= g_map[i].mem && p < g_map[i].mem + 0x1000)
    { *off = (ULONG)((char *)p - (char *)g_map[i].mem); return g_map[i].pa; } fatal++; printf("FATAL: access outside a mapping\n"); exit(1); }
static int clocked(void) { return !noclk && (mem(PA_GCC_P52)[2] & VOTE_WRAP1_S3) == VOTE_WRAP1_S3; }
static void done(int err) { irq = err ? (M_CMD_FAILURE_EN | M_GP_IRQ_1_EN) : M_CMD_DONE_EN; }
static void finish(void) {              /* a complete M command */
    int e = failN > 0; if (e) { failN--; nfail++; }
    if (skipOne && ntx == 2 && (cmd >> 27) == I2C_WRITE) { e = 1; skipOne = 0; }
    us += 9.5 * (ntx + 1) * 9.48;       /* 105.5 kHz, address + bytes */
    if ((cmd >> 27) == I2C_READ) { if (!e) { rxv = K[regp]; rxn = 1; if (regp == 8 && glitch) { if (glitchAt) glitchAt--; else { glitch--; rxv = 0; } } } done(e); return; }
    if (!e || deaf) { regp = tx[0]; if (ntx == 2) { K[tx[0]] = tx[1]; chipW++; if (tx[0] == 8) w8++;
        if (tx[0] != 4 && tx[0] != 5 && tx[0] != 8) { bad++; printf("BAD REGISTER %02X\n", tx[0]); }
        if (tx[0] == 8 && tx[1] != 0x1F && tx[1] != 0x5F) { bad++; printf("SINK BITS CHANGED %02X\n", tx[1]); }
        if (verbose) printf("    %9.2f ms  KTZ8866 0x%02X = 0x%02X\n", us / 1000, tx[0], tx[1]); } }
    done(e); }
ULONG READ_REGISTER_ULONG(volatile ULONG *p) {
    ULONG o; ULONGLONG pa = find(p, &o);
    if (pa == PA_SE11) { if (!clocked()) { fatal++; if (fatal == 1) printf("FATAL: SE read at 0x%X without its clock\n", o); return 0; }
        switch (o) { case GENI_FW_REVISION_RO: return GENI_SE_I2C << 8; case GENI_IF_DISABLE_RO: return 0; case SE_HW_PARAM_0: return 16UL << 16;
        case SE_GENI_STATUS: return 0; case SE_GENI_M_IRQ_STATUS: return irq; case SE_GENI_RX_FIFO_STATUS: return rxn;
        case SE_GENI_RX_FIFOn: rxn = 0; return rxv; } }
    if (pa == PA_GCC_P18 && o == CBCR_S3) return clocked() ? 0x1 : 0x80000000u;
    if (pa == PA_GCC_P23) return clocked() ? 0x1 : 0x80000000u;
    if (pa == PA_GCC_P18 && o == RCG_S3 + 0x14) return 1;       /* DFS, perf level 0 = 19.2 MHz */
    if (pa == PA_GCC_P18 && o == RCG_S3) return 0;
    return *p; }
void WRITE_REGISTER_ULONG(volatile ULONG *p, ULONG v) {
    ULONG o; ULONGLONG pa = find(p, &o);
    if (pa == PA_SE11) { if (!clocked()) { fatal++; if (fatal == 1) printf("FATAL: SE write at 0x%X without its clock\n", o); return; }
        if (o == SE_GENI_M_IRQ_CLEAR) { irq = 0; return; }
        if (o == SE_GENI_M_CMD_CTRL_REG) { irq |= M_CMD_CANCEL_EN; return; }
        if (o == SE_I2C_TX_TRANS_LEN) want = v;
        if (o == SE_GENI_M_CMD0) { cmd = v; ntx = 0; if (((v >> 9) & 0x7F) != 0x11) { bad++; printf("BAD ADDRESS\n"); } if ((v >> 27) == I2C_READ) finish(); return; }
        if (o == SE_GENI_TX_FIFOn) { for (int i = 0; i < 4 && ntx < want; i++) tx[ntx++] = (UCHAR)(v >> (8 * i)); if (ntx == want) finish(); return; }
        *p = v; return; }
    if (pa == PA_GCC_P52 && o == GCC_VOTE) { if (*p & ~v) { bad++; printf("VOTE BITS CLEARED\n"); } gccW++; }
    else if (pa >= PA_TLMM_WEST) tlmmW++;
    else { bad++; printf("UNEXPECTED WRITE %llX+%X\n", (unsigned long long)pa, o); }
    if (verbose) printf("    %9.2f ms  phys 0x%08llX = 0x%08X\n", us / 1000, (unsigned long long)pa + o, v);
    *p = v; }
PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS p, SIZE_T n, ULONG prot) { return mem((ULONGLONG)p.QuadPart); }
void MmUnmapIoSpace(PVOID p, SIZE_T n) { }
void KeStallExecutionProcessor(ULONG u) { us += u; }
void KeDelayExecutionThread(int m, BOOLEAN a, LARGE_INTEGER *d) { us += -d->QuadPart / 10.0; }
ULONGLONG KeQueryInterruptTime(void) { return (ULONGLONG)(us * 10); }
void WdfWaitLockAcquire(WDFWAITLOCK l, void *t) { if (irql) { bad++; printf("WAIT LOCK IN THE CALLBACK\n"); } if (lockd++) { bad++; printf("LOCK TAKEN TWICE\n"); } }
void WdfWaitLockRelease(WDFWAITLOCK l) { if (--lockd) { bad++; printf("LOCK NOT HELD\n"); } }
NTSTATUS WdfTimerCreate(WDF_TIMER_CONFIG *t, WDF_OBJECT_ATTRIBUTES *a, WDFTIMER *h) { tmf = t->EvtTimerFunc; *h = (void *)6; if (t->AutomaticSerialization || t->Period || a->ExecutionLevel != WdfExecutionLevelPassive || !a->ParentObject) { bad++; printf("TIMER SET-UP\n"); } return 0; }
BOOLEAN WdfTimerStart(WDFTIMER t, LONGLONG due) { if (t != (void *)6 || g_ctx.Se == NULL) { bad++; printf("TIMER STARTED TOO LATE\n"); } tmDue = us - due / 10.0; return 0; }
static NTSTATUS io(ULONG code, ULONG a, ULONG b);
BOOLEAN WdfTimerStop(WDFTIMER t, BOOLEAN wait) { if (lockd || !wait) { bad++; printf("TIMER STOP UNDER THE LOCK\n"); } tmDue = 0; if (race) { race = 0; io(IOCTL_PIPABL_SET_POWER, 1, 0); } return 0; }      /* race: a program asks for the light just then */
NTSTATUS PoRegisterPowerSettingCallback(PVOID d, LPCGUID g, POWER_SETTING_CALLBACK *f, PVOID c, PVOID *h) {
    if (lockd) { bad++; printf("REGISTER UNDER THE LOCK\n"); } cb = f; cbctx = c; *h = (void *)5; f(g, &dispState, 4, c); return 0; }
NTSTATUS PoUnregisterPowerSettingCallback(PVOID h) { if (lockd) { bad++; printf("UNREGISTER UNDER THE LOCK\n"); } cb = NULL; return 0; }
NTSTATUS WdfDeviceOpenRegistryKey(WDFDEVICE d, ULONG w, ULONG a, void *at, WDFKEY *k) { *k = (void *)7; return 0; }
void WdfRegistryClose(WDFKEY k) { }
static ULONG *R(const wchar_t *n, int make) { for (int i = 0; i < nreg; i++) if (!wcscmp(reg[i].n, n)) return &reg[i].v; if (!make) return NULL; reg[nreg].n = n; return &reg[nreg++].v; }
NTSTATUS WdfRegistryAssignULong(WDFKEY k, UNICODE_STRING *n, ULONG v) { if (irql) { bad++; printf("REGISTRY IN THE CALLBACK\n"); } regW++; *R(n->s, 1) = v; return 0; }
NTSTATUS WdfRegistryQueryULong(WDFKEY k, UNICODE_STRING *n, ULONG *v) { ULONG *p = R(n->s, 0); if (!p) return -1; *v = *p; return 0; }
ULONG WdfCmResourceListGetCount(WDFCMRESLIST l) { return 1; }
PCM_PARTIAL_RESOURCE_DESCRIPTOR WdfCmResourceListGetDescriptor(WDFCMRESLIST l, ULONG i) { static CM_PARTIAL_RESOURCE_DESCRIPTOR d; d.Type = CmResourceTypeMemory; d.u.Memory.Start.QuadPart = PA_SE11; return &d; }
static UCHAR iob[256]; static NTSTATUS iost;
NTSTATUS WdfRequestRetrieveOutputBuffer(WDFREQUEST r, size_t n, PVOID *b, size_t *l) { *b = iob; return 0; }
NTSTATUS WdfRequestRetrieveInputBuffer(WDFREQUEST r, size_t n, PVOID *b, size_t *l) { *b = iob; return 0; }
void WdfRequestCompleteWithInformation(WDFREQUEST r, NTSTATUS s, size_t i) { iost = s; }

/* the slider: callback objects with names, one work item, and the IRQL of the sender.  As in Windows ExCreateCallback closes its handle
 * before it returns: an object without OBJ_PERMANENT has lost its name by then, whoever opens the name next gets a new object. */
static struct { int named, permanent, refs; } ob[32]; static int nob; static PCALLBACK_OBJECT scbo, gpuo;
static CALLBACK_FUNCTION *scb; static PVOID scbctx; static EVT_WDF_WORKITEM *wif; static int queued, orefs, oFail, regFail, byGpu;
#define OB(o) ((int)((uintptr_t)(o) - 0x100))
NTSTATUS ExCreateCallback(PCALLBACK_OBJECT *o, OBJECT_ATTRIBUTES *a, BOOLEAN create, BOOLEAN multiple) { int k;
    if (wcscmp(a->Name->s, L"\\Callback\\PipaDisplayPower") || !create || !multiple || !(a->Attributes & OBJ_CASE_INSENSITIVE)) { bad++; printf("CALLBACK OBJECT\n"); }
    if (oFail) return -1; for (k = 0; k < nob && !ob[k].named; k++) ;
    if (k == nob) { ob[k].permanent = (a->Attributes & OBJ_PERMANENT) != 0; ob[k].named = ob[k].permanent; ob[k].refs = 0; nob++; }
    ob[k].refs++; if (!byGpu) orefs++; *o = (void *)(uintptr_t)(0x100 + k); return 0; }
PVOID ExRegisterCallback(PCALLBACK_OBJECT o, CALLBACK_FUNCTION *f, PVOID ctx) { if (regFail) return NULL; if (lockd || scb || OB(o) < 0 || OB(o) >= nob || !ob[OB(o)].refs) { bad++; printf("SLIDER REGISTER\n"); } scb = f; scbctx = ctx; scbo = o; return (void *)9; }
void ExUnregisterCallback(PVOID h) { if (lockd || h != (void *)9 || !scb) { bad++; printf("SLIDER UNREGISTER\n"); } scb = NULL; }
void ObDereferenceObject(PVOID o) { if (o != (PVOID)scbo && !regFail) { bad++; printf("WRONG OBJECT\n"); } if (OB(o) < 0 || OB(o) >= nob || ob[OB(o)].refs <= 0 || scb) { bad++; printf("OBJECT GONE TOO EARLY\n"); return; } ob[OB(o)].refs--; orefs--; }
static void gpu(ULONG level) {          /* DispPipaBacklight of the GPU driver: opens the name at its first message and keeps the object */
    if (!gpuo) { UNICODE_STRING u = { L"\\Callback\\PipaDisplayPower" }; OBJECT_ATTRIBUTES a = { &u, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT }; byGpu = 1; if (ExCreateCallback(&gpuo, &a, TRUE, TRUE)) gpuo = NULL; byGpu = 0; }
    if (gpuo && scb && scbo == gpuo) scb(scbctx, (PVOID)(ULONG_PTR)level, (PVOID)(ULONG_PTR)4); }
NTSTATUS WdfWorkItemCreate(WDF_WORKITEM_CONFIG *w, WDF_OBJECT_ATTRIBUTES *a, WDFWORKITEM *h) { if (w->AutomaticSerialization || !a->ParentObject) { bad++; printf("WORK ITEM SET-UP\n"); } wif = w->EvtWorkItemFunc; *h = (void *)10; return 0; }
void WdfWorkItemEnqueue(WDFWORKITEM w) { if (w != (void *)10 || !g_ctx.Se) { bad++; printf("WORK ITEM TOO LATE\n"); } queued = 1; }
static void work(void) { if (queued) { queued = 0; wif((void *)10); } }
void WdfWorkItemFlush(WDFWORKITEM w) { if (lockd || scb || !g_ctx.Se) { bad++; printf("WORK ITEM FLUSH\n"); } work(); }

/* ---------------------------------------------------------------- cases */
static int fails, total; static const char *name;
#define OK(x) do { total++; if (!(x)) { fails++; printf("  FAIL %s: %s (line %d)\n", name, #x, __LINE__); } } while (0)
static int lit(void) { return K[8] == 0x5F; }
static void later(int n) { while (n-- && tmDue) { if (us < tmDue) us = tmDue; tmDue = 0; tmf((void *)6); } }       /* n times: the timer, if it runs */
static ULONG level(void) { return ((ULONG)K[5] << 3) | (K[4] & 7); }
static void disp(ULONG s) { dispState = s; if (cb) cb(NULL, &s, 4, cbctx); }
static NTSTATUS io(ULONG code, ULONG a, ULONG b) { ULONG v[2] = { a, b }; memset(iob, 0, sizeof iob); memcpy(iob, v, 8); BlEvtIoDeviceControl(NULL, NULL, 64, 8, code); return iost; }
static void uefi(void) { static const UCHAR k[0x16] = { 0, 0x21, 0xB3, 0xCD, 1, 0x7E, 0, 0, 0x5F, 0x9F, 0x11, 0, 0x28, 0x24, 0x24, 0, 0x80, 0x77, 0xFF, 7, 0x44, 0xE9 }; memcpy(K, k, sizeof k); }
static void start(const char *n, ULONG ctl) {           /* the values of the tablet, 30.11.2026 */
    name = n; if (verbose) printf("%s\n", n);
    for (int i = 0; i < g_nmap; i++) memset(g_map[i].mem, 0, 0x4000);
    mem(PA_GCC_P18)[(RCG_S3 + 0x1C) / 4] = 0; mem(PA_GCC_P52)[2] = 0x0E0343C0; mem(TLMM_PIN(PA_TLMM_SOUTH, 60))[0] = 4; mem(TLMM_PIN(PA_TLMM_SOUTH, 61))[0] = 4;
    memset(&g_ctx, 0, sizeof g_ctx); { PWDFDEVICE_INIT in = NULL; BlEvtDeviceAdd(NULL, in); } nreg = 0; us = 0; failN = deaf = nfail = glitch = glitchAt = 0; tmDue = 0; cb = NULL; dispState = 1; irq = 0;
    *R(L"BlMode", 1) = 2; *R(L"MaxLevel", 1) = 1500; *R(L"BootLevel", 1) = 1392; *R(L"MinLevel", 1) = 200; *R(L"DispOffCtl", 1) = ctl; }
static void run(void) { chipW = gccW = tlmmW = 0; BlEvtPrepareHardware(NULL, NULL, NULL); BlEvtD0Entry(NULL, WdfPowerDeviceD3Final); BlEvtSelfManagedIoInit(NULL); }
#define SAY(...) do { if (verbose) printf("  " __VA_ARGS__); } while (0)

int main(int c, char **v) {
    double t; ULONG i, n;
    verbose = c > 1 && !strcmp(v[1], "-v"); setvbuf(stdout, NULL, _IONBF, 0);

    uefi(); start("1 normal start, off, on", 1); run(); OK(level() == 1392 && lit() && chipW == 2 && gccW == 1 && tlmmW == 0 && cb);
    SAY("-- display off\n"); n = chipW; t = us; disp(0); OK(!lit() && chipW == n + 1 && level() == 1392); SAY("   took %.2f ms\n", (us - t) / 1000);
    SAY("-- display on\n"); n = chipW; t = us; disp(1); OK(lit() && chipW == n + 3 && level() == 1392); SAY("   took %.2f ms\n", (us - t) / 1000);
    OK(R(L"Bl_DispOffN", 0) && *R(L"Bl_DispOffN", 0) == 1 && *R(L"Bl_DispOnN", 0) == 1 && *R(L"Bl_DispErrN", 0) == 0);
    SAY("-- the same state again, and dimmed\n"); n = chipW; disp(1); disp(2); OK(chipW == n); disp(0); disp(0); OK(chipW == n + 1); disp(2); OK(lit()); OK(chipW == n + 4);

    start("1b how long it was dark", 1); uefi(); run(); disp(0); us += 60e6; disp(1); disp(0); us += 5e6; disp(1); OK(*R(L"Bl_DarkMaxMs", 0) >= 60000 && *R(L"Bl_DarkMaxMs", 0) < 60100); io(IOCTL_PIPABL_SET_POWER, 0, 0); us += 90e6; disp(1); OK(*R(L"Bl_DarkMaxMs", 0) < 60100);

    start("2 fifty quick changes", 1); uefi(); run(); for (i = 0; i < 50; i++) disp(i & 1); OK(lit() && level() == 1392 && !(g_ctx.State & PIPABL_ST_BLANKED)); disp(0); OK(!lit()); disp(1); OK(lit());

    start("3 switch 0: nothing follows the display", 0); uefi(); run(); OK(!cb && chipW == 2 && lit());

    start("4 clock votes gone in standby", 1); uefi(); run(); disp(0); mem(PA_GCC_P52)[2] &= ~VOTE_WRAP1_S3; fatal = 0; disp(1); OK(fatal == 0); OK(lit()); fatal = 0;

    start("5 SE setup gone in standby", 1); uefi(); run(); disp(0); memset(mem(PA_SE11), 0, 0x4000); disp(1); OK(lit() && mem(PA_SE11)[SE_GENI_TX_PACKING_CFG0 / 4] == 0x7F8FE && mem(PA_SE11)[SE_I2C_SCL_COUNTERS / 4] != 0);

    for (i = 1; i <= 12; i++) { start("6 first transfers of on fail", 1); uefi(); run(); disp(0); failN = i; disp(1); failN = 0;
        if (i <= 2) OK(lit() && level() == 1392); if (!lit()) { OK(g_ctx.State & PIPABL_ST_BLANKED); disp(1); } OK(lit() && level() == 1392); }

    start("7 off fails: stays lit", 1); uefi(); run(); failN = 1; disp(0); failN = 0; OK(lit()); disp(1); OK(lit() && level() == 1392);
    start("8 off went out but came back as an error", 1); uefi(); run(); deaf = skipOne = 1; disp(0); deaf = 0;     /* the read is good, the write is done and reports an error */
    OK(!lit()); disp(1); OK(lit());

    start("9 GET_INFO with errors while dark", 1); uefi(); run(); disp(0); failN = 100; io(IOCTL_PIPABL_GET_INFO, 0, 0); failN = 0; disp(1); OK(lit() && level() == 1392);

    start("10 driver stop while dark", 1); uefi(); run(); disp(0); BlEvtReleaseHardware(NULL, NULL); OK(lit() && !cb);
    start("11 driver stop while dark, first try fails", 1); uefi(); run(); disp(0); failN = 1; BlEvtReleaseHardware(NULL, NULL); failN = 0; OK(lit());
    start("12 start finds it dark", 0); uefi(); K[8] = 0x1F; run(); OK(lit() && level() == 1392);
    start("13 start while the display is off", 1); uefi(); dispState = 0; run(); OK(!lit()); OK(g_ctx.State & PIPABL_ST_BLANKED); disp(1); OK(lit());

    start("14 new brightness while dark", 1); uefi(); run(); disp(0); OK(io(IOCTL_PIPABL_SET_LEVEL, 700, 0) == 0); OK(!lit()); disp(1); OK(lit() && level() == 700);
    start("15 SET_POWER", 1); uefi(); run(); disp(0); OK(io(IOCTL_PIPABL_SET_POWER, 1, 0) == 0 && lit()); disp(1); OK(lit()); disp(0); OK(!lit()); disp(1); OK(lit());
    io(IOCTL_PIPABL_SET_POWER, 0, 0); OK(!lit()); disp(0); disp(1); OK(lit());
    start("16 return from D3 while dark", 1); uefi(); run(); disp(0); mem(PA_GCC_P52)[2] = 0; memset(mem(PA_SE11), 0, 0x4000); BlEvtD0Entry(NULL, 4); disp(1); OK(lit() && fatal == 0);
    start("17 return from D3, clock comes only later", 1); uefi(); run(); disp(0); noclk = 1; BlEvtD0Entry(NULL, 4); noclk = 0; disp(1); OK(lit());


    /* ---- the review of 00013c7: 0x08 reads something else than 0x1F / 0x5F */
    start("18 the chip lost its set-up while dark: no write at all", 1); uefi(); run(); disp(0); memset(K, 0, sizeof K); K[1] = 0x21; n = chipW; disp(1); OK(chipW == n && K[8] == 0); OK(g_ctx.LastErr == 18 && *R(L"Bl_DispErrN", 0) == 1 && *R(L"Bl_DispOnN", 0) == 0);
    OK(io(IOCTL_PIPABL_GET_INFO, 0, 0) == 0 && !(((PIPABL_INFO *)iob)->State & PIPABL_ST_BL_EN) && ((PIPABL_INFO *)iob)->LastError == 18); OK(io(IOCTL_PIPABL_SET_POWER, 1, 0) < 0 && io(IOCTL_PIPABL_SET_POWER, 0, 0) < 0 && chipW == n);
    BlEvtReleaseHardware(NULL, NULL); OK(chipW == n && *R(L"Bl_StopLit", 1) == 0xE012);
    start("19 the start finds a chip without its set-up", 1); uefi(); K[8] = 0; run(); OK(chipW == 0 && K[8] == 0); later(3); OK(chipW == 0); uefi(); K[8] = 0x1F; later(1); OK(lit() && *R(L"Bl_LightLate", 0) == 1);
    for (i = 0; i < 16; i++) { ULONG w[] = { 0x1E, 0x3F, 0x9F, 0xDF, 0x5E, 0x40, 0xFF, 0x7F, 0x4F, 0x0F, 0x00, 0x20, 0x80, 0x5D, 0x57, 0x1B };
        start("20 any other value: nothing is written", 1); uefi(); run(); K[8] = (UCHAR)w[i]; n = chipW; disp(0); disp(1); later(2); OK(chipW == n && K[8] == w[i]); }
    for (i = 0; i < 4; i++) { start("21 one bad read of 0x08 at on", 1); uefi(); run(); disp(0); glitch = 1; glitchAt = i; disp(1); glitch = 0; OK(lit() && level() == 1392 && *R(L"Bl_DispOnN", 0) == 1); }
    start("22 one bad read of 0x08 at off", 1); uefi(); run(); glitch = 1; n = chipW; disp(0); OK(chipW == n && lit() && *R(L"Bl_DispErrN", 0) == 1); disp(1); OK(lit() && level() == 1392); disp(0); OK(!lit());
    start("23 only bad reads, then good ones", 1); uefi(); run(); disp(0); glitch = 100; n = chipW; disp(1); OK(chipW == n && !lit()); later(3); OK(chipW == n); glitch = 0; later(1); OK(lit() && level() == 1392 && !tmDue);

    /* ---- the light comes back whoever made it dark */
    for (i = 3; i <= 40; i += 7) { start("24 the bus fails at on for a while", 1); uefi(); run(); disp(0); failN = i * 3; disp(1); later(20); failN = 0; later(1); OK(lit() && level() == 1392 && !tmDue && !(g_ctx.State & PIPABL_ST_BLANKED)); }
    start("25 no clock at on, it comes later", 1); uefi(); run(); disp(0); noclk = 1; mem(PA_GCC_P52)[2] = 0; disp(1); later(2); OK(!lit()); noclk = 0; later(1); OK(lit() && fatal == 0);
    start("26 on fails, then off: the timer must not light it", 1); uefi(); run(); disp(0); failN = 1000; disp(1); failN = 0; disp(0); later(3); OK(!lit() && !tmDue); disp(1); OK(lit());
    start("27 the last look at on fails (it is lit), then off", 1); uefi(); run(); disp(0); glitch = 100; glitchAt = 1; disp(1); glitch = 0; OK(lit()); disp(0); OK(!lit()); later(2); OK(!lit()); disp(1); OK(lit());
    for (i = 0; i < 2; i++) { start("28 SET_POWER 0, then off and on of Windows, or only on", 1); uefi(); run(); OK(io(IOCTL_PIPABL_SET_POWER, 0, 0) == 0 && !lit()); later(3); OK(!lit()); if (i) disp(0); disp(1); OK(lit() && level() == 1392); }
    for (i = 0; i < 2; i++) { start("29 SET_POWER 0, then driver stop", i); uefi(); run(); io(IOCTL_PIPABL_SET_POWER, 0, 0); OK(!lit()); BlEvtReleaseHardware(NULL, NULL); OK(lit() && *R(L"Bl_StopLit", 0) == 1); }
    for (i = 0; i < 2; i++) { start("30 SET_POWER 0, then a new brightness", i); uefi(); run(); io(IOCTL_PIPABL_SET_POWER, 0, 0); OK(io(IOCTL_PIPABL_SET_LEVEL, 700, 0) == 0 && lit() && level() == 700); }
    for (i = 1; i <= 9; i++) { start("31 driver stop while dark, the first tries fail", 1); uefi(); run(); disp(0); failN = i; BlEvtReleaseHardware(NULL, NULL); OK(lit()); failN = 0; }
    start("32 driver stop while the timer runs", 1); uefi(); run(); disp(0); failN = 1000; disp(1); OK(tmDue); BlEvtReleaseHardware(NULL, NULL); OK(!tmDue && !lit()); failN = 0; run(); OK(lit() && level() == 1392);
    start("33 a program asks for the light during a driver stop", 1); uefi(); run(); disp(0); failN = 1000; race = 1; BlEvtReleaseHardware(NULL, NULL); OK(!race && !tmDue); failN = 0;
    start("34 the start cannot light it", 0); uefi(); K[8] = 0x1F; BlEvtPrepareHardware(NULL, NULL, NULL); failN = 1000; BlEvtSelfManagedIoInit(NULL); OK(!lit() && tmDue); failN = 0; later(1); OK(lit());
    start("35 BlMode 1: SET_POWER is refused and leaves nothing behind", 0); uefi(); *R(L"BlMode", 1) = 1; run(); OK(io(IOCTL_PIPABL_SET_POWER, 0, 0) == STATUS_ACCESS_DENIED && io(IOCTL_PIPABL_SET_POWER, 1, 0) == STATUS_ACCESS_DENIED && chipW == 0 && !(g_ctx.State & PIPABL_ST_BLANKED) && !tmDue);


    /* ---- 1.0.0.4: the brightness slider of Windows */
#define SEND(a, b) do { if (scb) { irql = 2; scb(scbctx, (PVOID)(ULONG_PTR)(a), (PVOID)(ULONG_PTR)(b)); irql = 0; } } while (0)
#define SL(n, on) start(n, 0); uefi(); queued = 0; scb = NULL; scbo = gpuo = NULL; orefs = nob = 0; if ((on) >= 0) *R(L"SliderCtl", 1) = (ULONG)(on)
    for (i = 0; i < 3; i++) { SL("40 slider not switched on: nothing is registered", i == 0 ? -1 : i == 1 ? 0 : 2); run(); OK(!scb && orefs == 0 && !(g_ctx.State & PIPABL_ST_SLIDER) && chipW == 2 && level() == 1392); BlEvtReleaseHardware(NULL, NULL); }
    SL("41 slider ends and middle", 1); run(); OK(scb && orefs == 1 && (g_ctx.State & PIPABL_ST_SLIDER) && chipW == 2 && level() == 1392); w8 = 0; n = chipW;
    SAY("-- slider at 0 %%\n"); SEND(8, 4); OK(chipW == n && level() == 1392); work(); OK(level() == 200 && chipW == n + 2);
    SAY("-- slider at 100 %%\n"); SEND(2047, 4); work(); OK(level() == 1500 && chipW == n + 4); SEND(517, 4); work(); OK(level() == 524); OK(w8 == 0 && lit()); OK(*R(L"BootLevel", 0) == 1392);
    BlEvtReleaseHardware(NULL, NULL); OK(!scb && orefs == 0 && level() == 524);
    SL("42 wrong messages", 1); run(); n = chipW; { ULONGLONG w[][2] = { { 0, 4 }, { 7, 4 }, { 2048, 4 }, { 0xFFFFFFFFu, 4 }, { 0x100000400ull, 4 }, { ~0ull, 4 }, { 1000, 0 }, { 1000, 3 }, { 1000, 5 }, { 1000, 0x100000004ull } };
        for (i = 0; i < 10; i++) { SEND(w[i][0], w[i][1]); OK(queued == (i == 0)); work(); } OK(chipW == n && level() == 1392 && g_ctx.SliderBad == 10 && g_ctx.SliderN == 0); }
    SL("43 a fast slider: the newest value, once", 1); run(); n = chipW; for (i = 100; i <= 2000; i += 19) SEND(i, 4); SEND(1000, 4); work(); work(); OK(chipW == n + 2 && level() == 200 + 992 * 1300 / 2039);
    SL("44 slider while the display is off", 1); *R(L"DispOffCtl", 1) = 1; run(); disp(0); w8 = 0; SEND(8, 4); work(); OK(!lit() && w8 == 0 && level() == 200); io(IOCTL_PIPABL_GET_INFO, 0, 0); disp(1); OK(lit() && level() == 200);
    SL("45 slider while the light is still wanted", 1); *R(L"DispOffCtl", 1) = 1; run(); disp(0); failN = 1000; disp(1); failN = 0; SEND(2047, 4); work(); OK(!lit()); later(1); OK(lit() && level() == 1500);
    SL("46 a chip that lost its set-up gets no write", 1); run(); memset(K, 0, sizeof K); n = chipW; SEND(900, 4); work(); OK(chipW == n && g_ctx.SliderErr == 1 && g_ctx.LastErr == 18 && *R(L"Bl_SliderErrN", 0) == 1);
    SL("47 clocks and SE setup gone", 1); run(); mem(PA_GCC_P52)[2] &= ~VOTE_WRAP1_S3; memset(mem(PA_SE11), 0, 0x4000); SEND(2047, 4); work(); OK(fatal == 0 && level() == 1500); fatal = 0;
    for (i = 1; i <= 4; i++) { SL("48 the bus fails, the next value is good", 1); run(); failN = i; SEND(8, 4); work(); failN = 0; OK(lit()); SEND(2047, 4); work(); OK(level() == 1500 && lit()); }
    SL("49 driver stop with a value under way", 1); run(); SEND(8, 4); BlEvtReleaseHardware(NULL, NULL); OK(!queued && !scb && orefs == 0 && level() == 200 && lit()); run(); OK(scb && orefs == 1); BlEvtReleaseHardware(NULL, NULL); OK(orefs == 0);
    SL("50 BlMode 1: no writes, no slider", 1); *R(L"BlMode", 1) = 1; run(); OK(!scb && orefs == 0 && chipW == 0); BlEvtReleaseHardware(NULL, NULL);
    SL("51 no callback object", 1); oFail = 1; run(); oFail = 0; OK(!scb && orefs == 0 && !(g_ctx.State & PIPABL_ST_SLIDER) && lit()); BlEvtReleaseHardware(NULL, NULL);
    SL("52 registration refused", 1); regFail = 1; run(); regFail = 0; OK(!scb && orefs == 0 && !(g_ctx.State & PIPABL_ST_SLIDER)); BlEvtReleaseHardware(NULL, NULL);
    { ULONG lim[][2] = { { 200, 1500 }, { 200, 1228 }, { 0, 2047 }, { 1900, 1500 }, { 2047, 2047 }, { 0, 1 }, { 0xFFFFFFFFu, 2047 }, { 0, 0 } };
      for (i = 0; i < 8; i++) { ULONG a, last = 0, okv = 1, x = 0; SL("53 every value stays inside the limits and rises", 1); *R(L"MinLevel", 1) = lim[i][0]; *R(L"MaxLevel", 1) = lim[i][1]; run();
        for (a = 8; a <= 2047; a++) { x = BlSliderLevel(&g_ctx, a); if (x < last || x == 0 || x < g_ctx.MinLevel || x > g_ctx.MaxLevel) okv = 0; last = x; } OK(okv && x == g_ctx.MaxLevel); } }
    SL("54 a thousand steps do not flood the registry", 1); run(); regW = 0; for (i = 0; i < 1000; i++) { SEND(8 + i, 4); work(); } OK(g_ctx.SliderN == 1000 && regW <= 200);


    /* ---- 1.0.0.5 */
#define V(n) (*R(L"" n, 1))
#define BACK() do { if (g_pnp.EvtDeviceSelfManagedIoRestart) g_pnp.EvtDeviceSelfManagedIoRestart(NULL); } while (0)
    SL("55 pipabl starts before the first message of the GPU driver", 1); run(); OK(V("Bl_SliderReg") == 0 && V("Bl_SliderSeen") == 0); gpu(2047); work(); OK(level() == 1500 && nob == 1); OK(V("Bl_SliderSeen") == 1); gpu(8); work(); OK(level() == 200);
    BlEvtReleaseHardware(NULL, NULL); OK(orefs == 0); run(); gpu(2047); work(); OK(level() == 1500 && nob == 1); BlEvtReleaseHardware(NULL, NULL);
    SL("56 the GPU driver sends before pipabl starts", 1); gpu(8); run(); OK(level() == 1392); gpu(2047); work(); OK(level() == 1500 && nob == 1); OK(V("Bl_SliderSeen") == 1); BlEvtReleaseHardware(NULL, NULL);
    SL("57 pipabl stops and starts again before the first message", 1); run(); BlEvtReleaseHardware(NULL, NULL); run(); gpu(8); work(); OK(level() == 200 && nob == 1); BlEvtReleaseHardware(NULL, NULL);
    SL("58 a wrong message is seen too, once, without the chip", 1); run(); n = chipW; t = us; regW = 0; for (i = 0; i < 100; i++) { SEND(3000, 4); work(); } OK(V("Bl_SliderSeen") == 1 && chipW == n && us == t && regW > 0 && regW < 40); BlEvtReleaseHardware(NULL, NULL);
    SL("59 a dead bus does not flood the registry", 1); run(); for (i = 0; i < 4; i++) { SEND(100, 4); work(); } regW = 0; failN = 1000000; for (i = 0; i < 1000; i++) { SEND(8 + i, 4); work(); if (i == 0) OK(V("Bl_SliderErrN") == 1); } failN = 0; OK(g_ctx.SliderErr == 1000 && regW <= 200); SEND(2047, 4); work(); OK(level() == 1500); BlEvtReleaseHardware(NULL, NULL);
    SL("60 the hardware is given back and handed out again (PnP rebalance)", 1); V("BlinkTest") = 1; run(); gpu(8); work(); n = chipW; BlEvtReleaseHardware(NULL, NULL); BlEvtPrepareHardware(NULL, NULL, NULL); BlEvtD0Entry(NULL, WdfPowerDeviceD3Final); BACK(); OK(chipW == n && level() == 200 && lit()); gpu(2047); work(); OK(level() == 1500 && orefs == 1 && (g_ctx.State & PIPABL_ST_SLIDER)); BlEvtReleaseHardware(NULL, NULL); OK(orefs == 0);
    SL("61 the same with the display off", 0); V("DispOffCtl") = 1; run(); disp(0); BlEvtReleaseHardware(NULL, NULL); OK(lit()); BlEvtPrepareHardware(NULL, NULL, NULL); BACK(); OK(cb && !lit()); disp(1); OK(lit() && level() == 1392); BlEvtReleaseHardware(NULL, NULL);
    SL("62 standby only: nothing is registered twice, dark stays dark", 1); V("DispOffCtl") = 1; run(); disp(0); n = chipW; BlEvtD0Entry(NULL, 4); BACK(); BACK(); OK(orefs == 1 && scb && !lit() && chipW == n); disp(1); OK(lit()); gpu(8); work(); OK(level() == 200); BlEvtReleaseHardware(NULL, NULL);
    SL("63 the stop could not light it, the restart does", 1); V("DispOffCtl") = 1; run(); disp(0); failN = 1000; BlEvtReleaseHardware(NULL, NULL); failN = 0; OK(!lit()); dispState = 1; BlEvtPrepareHardware(NULL, NULL, NULL); BACK(); OK(lit() && level() == 1392); BlEvtReleaseHardware(NULL, NULL);
    SL("64 switched off: the restart registers nothing either", 0); run(); BlEvtReleaseHardware(NULL, NULL); BlEvtPrepareHardware(NULL, NULL, NULL); BACK(); gpu(8); work(); OK(!scb && !cb && level() == 1392 && V("Bl_SliderSeen") == 0); BlEvtReleaseHardware(NULL, NULL);

    name = "all"; OK(bad == 0 && lockd == 0 && fatal == 0);
    printf("%d checks, %d failed\n", total, fails); return fails != 0; }
