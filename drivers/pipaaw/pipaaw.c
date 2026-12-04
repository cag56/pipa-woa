/*
 * pipaaw.c -- KMDF driver, stage S1 of the pipa audio plan: 4x Awinic AW88261 smart amplifiers on
 * Xiaomi Pad 6 "pipa" (SM8250), Windows 11 ARM64.  PROBE ONLY: reads chip ID and status registers, writes NOTHING
 * to the amplifiers.  There is no code path that powers an amplifier up, unmutes it or touches its volume.
 *
 * Binds to ACPI\PIPA0007 (\_SB.AMPS, amps.asl; _CRS = QUP0 SE1 window 0x00984000 + QUP0 SE3 window 0x0098C000).
 * I2C is done by driving the GENI serial engines DIRECTLY (FIFO, polling) -- the same code as pipabl.c (KTZ8866 on
 * QUP1 SE3), which works on this tablet (the KTZ8866 answers, 0 errors).
 * No qci2c, no SpbCx, no PEP, no PoFx (the device never idles).
 *
 * Sources (ML = pipa-mainline Linux @c5a31c1; bt-kit = upstream Linux drivers/clk/qcom and drivers/pinctrl/qcom copies):
 *   ML dts/qcom/sm8250-xiaomi-pipa.dts:748-831   amps: i2c1 0x36 (reset gpio144) / 0x37 (gpio62), i2c3 0x34 (gpio6) /
 *                                                0x35 (gpio78), all "GPIO_ACTIVE_HIGH", 400 kHz, channel 0..3, rx_slot 1/1/0/0
 *   ML dts/qcom/sm8250-xiaomi-pipa.dts:1386-1415 INT pins (pinctrl only, not wired to the amp nodes): 7, 92, 129, 67
 *   ML dts/qcom/sm8250.dtsi:1406-1425, 1513-1530  i2c1 @984000 GIC_SPI 602, i2c3 @98c000 GIC_SPI 604; :5269-5287 pins
 *                                                4/5 = qup1, 119/120 = qup3 (drive 2 mA, bias-disable)
 *   bt-kit gcc-sm8250.c:392 (s1 RCG 0x17140), :440 (s3 RCG 0x173a0), :2111-2120 (s1 vote bit11, halt 0x1713c),
 *          :2147-2156 (s3 bit13, halt 0x1739c), :2068-2085 (core2x bit9 halt 0x23008, core bit8 halt 0x23000),
 *          :2506-2525 (wrap0 m_ahb bit6 halt 0x17004, s_ahb bit7 halt 0x17008, hwcg)
 *   bt-kit pinctrl-sm8250.c:1135-1138 (4,5,6,7 NORTH), :1193 (62 SOUTH), :1198 (67 NORTH), :1209 (78 NORTH),
 *          :1223 (92 NORTH), :1250-1251 (119,120 NORTH, f1 = qup3), :1260 (129 SOUTH), :1275 (144 WEST); :25-50 ctl/io
 *   ML sound/soc/codecs/aw88261.h:14-40 (regs), :416 (CHIP_ID 0x2113); aw88261.c:21-27 (8-bit reg, 16-bit BE value),
 *          :1182-1188 (reset: low 1 ms, high 1 ms), :1222-1227 (chip id check)
 *   GENI I2C: see pipabl.c header (geni-se.h, qcom-geni-se.c, i2c-qcom-geni.c line refs; SCL tables re-checked against
 *          git.kernel.org v6.15 i2c-qcom-geni.c:150-155: 19.2 MHz/400 kHz = {2, 5, 11, 22}).
 *
 * Live state known before writing this (measured on a 2026-11-30 boot): GCC vote 0x152008 = 0x0E3D43C0 with pipapep
 * running => bits 11 (s1) and 13 (s3) are NOT voted under Windows; bits 6-9 (wrap0 ahb/core) and 14 (s4, touch) are.
 *
 * SAFETY RULES (hard-coded):
 *   - AW88261: only READS.  Reg 0x02 (SYSINT, read clears) is never read.  No soft reset (0x00 <- 0x55AA), no ACF table,
 *     no SYSCTRL/SYSCTRL2 writes.  AW_WRITES_ALLOWED is 0 and there is no write helper compiled at all.
 *   - GCC 0x152008: only OR of bits 6-9, 11, 13; never cleared (touch s4, pipapep s6, pipabl wrap1 share the register).
 *   - SE registers are touched only after s1/s3 + core/core2x CBCRs report CLK_OFF == 0 (an unclocked SE can hang).
 *   - TLMM: I2C pins 4/5/119/120 muxed to f1 only if PinMux=1 and they are not already f1.  Reset pins 144/62/6/78:
 *     ResetCtl=0 (INF default) = ONLY READ; ResetCtl=1 = only after that amp NACKed/timed out in this boot AND the pin's
 *     physical level is low (io bit0 == 0): OUT=0, OE, 1 ms, OUT=1, 2 ms (aw88261.c:1182-1188), then one re-read (_Id2).
 *     I2C pins are muxed only after the SE reported I2C firmware and FIFO enabled.  INT pins 7/92/129/67: only read.  TDM pins 133-137: only read (they belong to ADSP).
 *   - Any NACK on an amp: recorded, next amp.  Nothing retried in a loop.
 *
 * Registry, HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0007\0\Device Parameters (INF sets defaults):
 *   AwMode    0 = read-only snapshot (GCC/TLMM; SE regs only if already clocked, no I2C) (INF + driver default)
 *             1 = + clock vote + SE init + I2C reads
 *             2 = reserved for "init powered-down"; NOT compiled (AW_WRITES_ALLOWED 0) => acts as 1, Aw_Err2 = 0xD2
 *   BusKHz    400 (DTS) or 100
 *   PinMux    1 = mux GPIO4/5 (qup1) and 119/120 (qup3) to f1 if not already (default 1)
 *   ResetCtl  0 = reset pins only read (default); 1 = release reset as above (stage B3)
 *   BusMask   bit0 = SE1 (0x36/0x37), bit1 = SE3 (0x34/0x35); default 3
 * Diagnostics are written back to the same key as Aw_* values (they can be read offline from Linux, as for pipabl).
 */
#include <ntddk.h>
#include <wdf.h>
#include <ntstrsafe.h>

#define AW_VER              1UL
#define AW_WRITES_ALLOWED   0           /* compile-time gate; there is deliberately no #if branch that uses it */

/* ---- physical addresses ---- */
#define PA_GCC_P52      0x00152000ULL   /* vote reg +0x008 (gcc enable_reg 0x52008)                         */
#define PA_GCC_P17      0x00117000ULL   /* m_ahb +0x004, s_ahb +0x008, s1 CBCR +0x13C, s1 RCG +0x140,       */
                                        /* s3 CBCR +0x39C, s3 RCG +0x3A0                                    */
#define PA_GCC_P23      0x00123000ULL   /* wrap0 core +0x000, core_2x +0x008                                */
#define PA_QUP0_WRAP    0x009C0000ULL   /* qupv3_id_0 (sm8250.dtsi:1364); QUPV3_HW_VER_REG +0x4             */
#define PA_SE1          0x00984000ULL
#define PA_SE3          0x0098C000ULL
#define PA_TLMM_WEST    0x0F100000ULL
#define PA_TLMM_SOUTH   0x0F500000ULL
#define PA_TLMM_NORTH   0x0F900000ULL
#define TLMM_PIN(base, n) ((base) + 0x1000ULL * (n))

#define GCC_VOTE        0x008
#define VOTE_WRAP0_AHB_CORE ((1UL << 6) | (1UL << 7) | (1UL << 8) | (1UL << 9))
#define VOTE_S1         (1UL << 11)
#define VOTE_S3         (1UL << 13)
#define CBCR_M_AHB      0x004
#define CBCR_S_AHB      0x008
#define CBCR_S1         0x13C
#define RCG_S1          0x140
#define CBCR_S3         0x39C
#define RCG_S3          0x3A0           /* CMD; CFG +4; DFSR +0x14; PERF(l) +0x1C+4l (clk-rcg2.c:26-60)     */
#define CBCR_CORE       0x000
#define CBCR_CORE2X     0x008
#define CLK_OFF         0x80000000UL

/* ---- GENI SE (geni-se.h:83-153, qcom-geni-se.c:205-277) ---- */
#define GENI_FORCE_DEFAULT_REG   0x020
#define GENI_OUTPUT_CTRL         0x024
#define SE_GENI_CGC_CTRL         0x028
#define SE_GENI_STATUS           0x040
#define GENI_SER_M_CLK_CFG       0x048
#define GENI_IF_DISABLE_RO       0x064
#define GENI_FW_REVISION_RO      0x068
#define SE_GENI_CLK_SEL          0x07C
#define SE_GENI_BYTE_GRAN        0x254
#define SE_GENI_DMA_MODE_EN      0x258
#define SE_GENI_TX_PACKING_CFG0  0x260
#define SE_GENI_TX_PACKING_CFG1  0x264
#define SE_I2C_TX_TRANS_LEN      0x26C
#define SE_I2C_RX_TRANS_LEN      0x270
#define SE_I2C_SCL_COUNTERS      0x278
#define SE_GENI_RX_PACKING_CFG0  0x284
#define SE_GENI_RX_PACKING_CFG1  0x288
#define SE_GENI_M_CMD0           0x600
#define SE_GENI_M_CMD_CTRL_REG   0x604
#define SE_GENI_M_IRQ_STATUS     0x610
#define SE_GENI_M_IRQ_EN         0x614
#define SE_GENI_M_IRQ_CLEAR      0x618
#define SE_GENI_S_IRQ_CLEAR      0x648
#define SE_GENI_TX_FIFOn         0x700
#define SE_GENI_RX_FIFOn         0x780
#define SE_GENI_RX_FIFO_STATUS   0x804
#define SE_GENI_TX_WATERMARK_REG 0x80C
#define SE_GENI_RX_WATERMARK_REG 0x810
#define SE_GENI_RX_RFR_WM_REG    0x814
#define SE_GENI_M_GP_LENGTH      0x910
#define SE_DMA_TX_IRQ_CLR        0xC44
#define SE_DMA_RX_IRQ_CLR        0xD44
#define SE_GSI_EVENT_EN          0xE18
#define SE_IRQ_EN                0xE1C
#define SE_HW_PARAM_0            0xE24
#define SE_DMA_GENERAL_CFG       0xE30

#define M_CMD_DONE_EN            (1UL << 0)
#define M_CMD_OVERRUN_EN         (1UL << 1)
#define M_ILLEGAL_CMD_EN         (1UL << 2)
#define M_CMD_FAILURE_EN         (1UL << 3)
#define M_CMD_CANCEL_EN          (1UL << 4)
#define M_CMD_ABORT_EN           (1UL << 5)
#define M_GP_IRQ_1_EN            (1UL << 10)
#define M_GP_IRQ_3_EN            (1UL << 12)
#define M_GP_IRQ_4_EN            (1UL << 13)
#define M_RX_FIFO_WATERMARK_EN   (1UL << 26)
#define M_RX_FIFO_LAST_EN        (1UL << 27)
#define M_TX_FIFO_WATERMARK_EN   (1UL << 30)
#define M_IRQ_EN_VAL             (0x7EUL | (1UL << 22) | (1UL << 23) | (1UL << 24) | (1UL << 25) | (1UL << 28) | (1UL << 29) | \
                                  M_CMD_DONE_EN | M_TX_FIFO_WATERMARK_EN | M_RX_FIFO_WATERMARK_EN | M_RX_FIFO_LAST_EN)
#define M_GENI_CMD_ACTIVE        (1UL << 0)
#define M_GENI_CMD_CANCEL        (1UL << 2)
#define M_GENI_CMD_ABORT         (1UL << 1)
#define GENI_SE_I2C              3UL

#define I2C_WRITE                0x1UL
#define I2C_READ                 0x2UL
#define STOP_STRETCH             (1UL << 2)
#define SLV_ADDR_SHFT            9

/* ---- AW88261 (aw88261.h) ---- */
#define AW_REG_ID        0x00
#define AW_REG_SYSST     0x01
#define AW_REG_SYSCTRL   0x04
#define AW_REG_SYSCTRL2  0x05
#define AW_REG_I2SCTRL1  0x06
#define AW_REG_I2SCTRL2  0x07
#define AW_REG_I2SCTRL3  0x08
#define AW_REG_VBAT      0x21
#define AW_REG_TEMP      0x22
#define AW_REG_PVDD      0x23
#define AW_CHIP_ID       0x2113

/* ---- errors (Aw_Err*, Aw_*_Id high word) ---- */
#define AW_E_NOTREADY   1
#define AW_E_TIMEOUT    2
#define AW_E_ADDRNACK   3
#define AW_E_DATANACK   4
#define AW_E_BUSPROTO   5
#define AW_E_ARBLOST    6
#define AW_E_CMDFAIL    7
#define AW_E_RXEMPTY    8
#define AW_E_CLOCK      12
#define AW_E_PROTO      13
#define AW_E_IFDIS      14
#define AW_E_SRCCLK     15
#define AW_E_BUSY       16
#define AW_E_BADID      17

/* ---- context ---- */
#define AW_NBUS 2
#define AW_NAMP 4

typedef struct _AW_BUS {
    PUCHAR Se;              /* 0x4000 window from _CRS                                  */
    ULONGLONG Pa;
    ULONG  VoteBit, Cbcr, Rcg;
    ULONG  PinA, PinB;      /* SDA/SCL, NORTH tile, f1                                   */
    ULONG  ClkSel, SrcHz, SclHz, Ready;
    PCWSTR Tag;             /* "Aw_Se1_" / "Aw_Se3_" prefix (names built below)          */
} AW_BUS;

typedef struct _AW_AMP {
    ULONG Bus, Addr, ResetPin, IntPin, Channel, RxSlot;
    ULONGLONG ResetTile, IntTile;
    PCWSTR Name;            /* "Aw36" ...                                                */
} AW_AMP;

static const AW_AMP gAmps[AW_NAMP] = {
    /* bus  addr  reset  int  ch slot  reset tile      int tile        */
    { 0, 0x36, 144, 129, 0, 1, PA_TLMM_WEST,  PA_TLMM_SOUTH, L"Aw36" },   /* "PR", dts:753-765 */
    { 0, 0x37,  62,  67, 1, 1, PA_TLMM_SOUTH, PA_TLMM_NORTH, L"Aw37" },   /* "SL", dts:767-778 */
    { 1, 0x34,   6,   7, 2, 0, PA_TLMM_NORTH, PA_TLMM_NORTH, L"Aw34" },   /* "PL", dts:806-817 */
    { 1, 0x35,  78,  92, 3, 0, PA_TLMM_NORTH, PA_TLMM_NORTH, L"Aw35" },   /* "SR", dts:819-830 */
};

typedef struct _AW_CTX {
    WDFDEVICE   Device;
    AW_BUS      Bus[AW_NBUS];
    PUCHAR      G52, G17, G23, Qup;
    PUCHAR      PinI2c[4];          /* 4, 5, 119, 120 */
    PUCHAR      PinRst[AW_NAMP], PinInt[AW_NAMP];
    PUCHAR      PinTdm[5];          /* 133, 134, 135, 136, 137 (read only) */
    ULONG       Mode, BusKHz, PinMux, ResetCtl, BusMask;
    ULONG       State, Xfers, Errs, LastErr;
} AW_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(AW_CTX, AwCtx)

#define AW_ST_MAPPED    0x0001u
#define AW_ST_CLK_SE1   0x0002u
#define AW_ST_CLK_SE3   0x0004u
#define AW_ST_SE1_READY 0x0008u
#define AW_ST_SE3_READY 0x0010u
#define AW_ST_AMP_OK(i) (0x0100u << (i))     /* chip id 0x2113 read on amp i */

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD AwEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE AwEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE AwEvtReleaseHardware;

/* ------------------------------------------------------------------ helpers (as pipabl.c) */
static __forceinline ULONG Rd(PUCHAR b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static __forceinline VOID  Wr(PUCHAR b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }

static VOID Put(WDFKEY Key, PCWSTR Name, ULONG Val)
{
    UNICODE_STRING n;
    if (Key == NULL) return;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignULong(Key, &n, Val);
}

/* Name = Prefix + Suffix (both short ASCII-only literals) */
static VOID Put2(WDFKEY Key, PCWSTR Prefix, PCWSTR Suffix, ULONG Val)
{
    WCHAR buf[48];
    if (Key == NULL) return;
    if (!NT_SUCCESS(RtlStringCbCopyW(buf, sizeof(buf), Prefix))) return;
    if (!NT_SUCCESS(RtlStringCbCatW(buf, sizeof(buf), Suffix))) return;
    Put(Key, buf, Val);
}

static ULONG Get(WDFKEY Key, PCWSTR Name, ULONG Def)
{
    UNICODE_STRING n;
    ULONG v;
    if (Key == NULL) return Def;
    RtlInitUnicodeString(&n, Name);
    return NT_SUCCESS(WdfRegistryQueryULong(Key, &n, &v)) ? v : Def;
}

static PUCHAR MapPage(ULONGLONG Pa)
{
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)Pa;
    return (PUCHAR)MmMapIoSpaceEx(p, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
}

static VOID Unmap(PUCHAR *Va, SIZE_T Len)
{
    if (*Va != NULL) { MmUnmapIoSpace(*Va, Len); *Va = NULL; }
}

static VOID SleepMs(ULONG Ms)
{
    LARGE_INTEGER d;
    d.QuadPart = -10LL * 1000 * (LONGLONG)Ms;
    KeDelayExecutionThread(KernelMode, FALSE, &d);
}

/* ------------------------------------------------------------------ clocks */
static BOOLEAN AwClocksAreOn(AW_CTX *c, AW_BUS *b)
{
    /* s_ahb is HW-gated (gcc-sm8250.c:2521) -> CLK_OFF may read 1 when idle; not checked (as pipabl/touch) */
    return ((Rd(c->G17, b->Cbcr) | Rd(c->G23, CBCR_CORE) | Rd(c->G23, CBCR_CORE2X) | Rd(c->G17, CBCR_M_AHB)) & CLK_OFF) == 0;
}

static BOOLEAN AwClocksOn(AW_CTX *c, AW_BUS *b)
{
    ULONG v, n, want = VOTE_WRAP0_AHB_CORE | b->VoteBit;
    for (n = 0; n < 3; n++) {                       /* OR only; re-OR if someone raced our read-modify-write */
        v = Rd(c->G52, GCC_VOTE);
        if ((v & want) == want) break;
        Wr(c->G52, GCC_VOTE, v | want);
    }
    for (n = 0; n < 200; n++) {                     /* <= ~2 ms */
        if (AwClocksAreOn(c, b)) return TRUE;
        KeStallExecutionProcessor(10);
    }
    return FALSE;
}

static ULONG RcgHz(ULONG Cfg)                       /* clk-rcg2.c:26-47; parent map 0: TCXO 0, GPLL0 1 (600 MHz), GPLL0_EVEN 6 (300 MHz) */
{
    ULONG src = (Cfg >> 8) & 7, hid = Cfg & 0x1F, mode = (Cfg >> 12) & 3;
    ULONGLONG hz = (src == 0) ? 19200000ULL : (src == 1) ? 600000000ULL : (src == 6) ? 300000000ULL : 0;
    if (mode != 0) return 0;
    if (hid) hz = (hz * 2) / (hid + 1);
    return (ULONG)hz;
}

/* 19.2 MHz only (the 32 MHz table differs between kernel versions -> not used).  Never reprograms the RCG:
 * if neither CFG nor a DFS perf level gives 19.2 MHz, the bus is left alone (Aw_SeN_Err = AW_E_SRCCLK). */
static BOOLEAN AwPickSource(AW_CTX *c, AW_BUS *b, WDFKEY Key)
{
    ULONG dfs = Rd(c->G17, b->Rcg + 0x14), l, cfg;
    Put2(Key, b->Tag, L"RcgCmd", Rd(c->G17, b->Rcg));
    Put2(Key, b->Tag, L"RcgCfg", Rd(c->G17, b->Rcg + 4));
    Put2(Key, b->Tag, L"RcgDfsr", dfs);
    b->ClkSel = 0xFF; b->SrcHz = 0;
    if (dfs & 1) {
        for (l = 0; l < 8; l++) {
            cfg = Rd(c->G17, b->Rcg + 0x1C + 4 * l);
            if (RcgHz(cfg) == 19200000UL) { b->ClkSel = l; b->SrcHz = 19200000UL; break; }
        }
    } else if (RcgHz(Rd(c->G17, b->Rcg + 4)) == 19200000UL) {
        b->ClkSel = 0; b->SrcHz = 19200000UL;
    }
    Put2(Key, b->Tag, L"ClkSel", b->ClkSel);
    return b->ClkSel != 0xFF;
}

/* ------------------------------------------------------------------ pins */
static VOID AwPinsSnapshot(AW_CTX *c, WDFKEY Key)
{
    static const PCWSTR ni2c[4] = { L"Aw_G004", L"Aw_G005", L"Aw_G119", L"Aw_G120" };
    static const PCWSTR ntdm[5] = { L"Aw_G133", L"Aw_G134", L"Aw_G135", L"Aw_G136", L"Aw_G137" };
    ULONG i;
    for (i = 0; i < 4; i++) Put(Key, ni2c[i], Rd(c->PinI2c[i], 0));
    for (i = 0; i < 5; i++) Put(Key, ntdm[i], Rd(c->PinTdm[i], 0) | (Rd(c->PinTdm[i], 4) << 16));
    for (i = 0; i < AW_NAMP; i++) {
        Put2(Key, gAmps[i].Name, L"_RstCtl", Rd(c->PinRst[i], 0));
        Put2(Key, gAmps[i].Name, L"_RstIo", Rd(c->PinRst[i], 4));
        Put2(Key, gAmps[i].Name, L"_IntCtl", Rd(c->PinInt[i], 0));
        Put2(Key, gAmps[i].Name, L"_IntIo", Rd(c->PinInt[i], 4));
    }
}

static VOID AwPinMux(AW_CTX *c, ULONG BusIdx, WDFKEY Key)
{
    /* sm8250.dtsi:5269-5287: f1 (qup1/qup3), drive 2 mA (drv field 0), bias-disable (pull 0) -> ctl 0x004 */
    ULONG k = BusIdx * 2, j;
    for (j = k; j < k + 2; j++) {
        if (((Rd(c->PinI2c[j], 0) >> 2) & 0xF) != 1) Wr(c->PinI2c[j], 0, 0x004);
    }
    Put2(Key, c->Bus[BusIdx].Tag, L"PinA", Rd(c->PinI2c[k], 0));
    Put2(Key, c->Bus[BusIdx].Tag, L"PinB", Rd(c->PinI2c[k + 1], 0));
}

/* ResetCtl=1 only, and only called after the amp NACKed / timed out in this boot (AwProbeAmp).
 * ctl layout pinctrl-msm: pull [1:0], func [5:2], drv [8:6], OE bit9; io: bit0 IN (physical level), bit1 OUT.
 * The pin is touched ONLY if its physical level is low ((io & 1) == 0 = amp held in reset).  Returns TRUE if pulsed. */
static BOOLEAN AwReleaseReset(AW_CTX *c, ULONG i, WDFKEY Key)
{
    PUCHAR p = c->PinRst[i];
    ULONG io = Rd(p, 4);
    if (io & 1UL) {
        Put2(Key, gAmps[i].Name, L"_RstDone", 0);    /* physical level high: not in reset -> untouched */
        return FALSE;
    }
    Wr(p, 4, 0);                                     /* OUT=0 before OE: no glitch high                      */
    Wr(p, 0, 0x200);                                 /* func0, 2 mA, no pull, OE                               */
    SleepMs(1);
    Wr(p, 4, 2);                                     /* OUT=1: reset released (aw88261.c:1184-1187)           */
    SleepMs(2);
    Put2(Key, gAmps[i].Name, L"_RstDone", 1);
    Put2(Key, gAmps[i].Name, L"_RstCtlNow", Rd(p, 0));
    Put2(Key, gAmps[i].Name, L"_RstIoNow", Rd(p, 4));
    return TRUE;
}

/* ------------------------------------------------------------------ GENI I2C core (FIFO, polling; = pipabl.c) */
static VOID GeniCancel(PUCHAR se)
{
    ULONG n;
    Wr(se, SE_GENI_M_CMD_CTRL_REG, M_GENI_CMD_CANCEL);
    for (n = 0; n < 1000 && !(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_CANCEL_EN); n++) KeStallExecutionProcessor(10);
    if (!(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_CANCEL_EN)) {
        Wr(se, SE_GENI_M_CMD_CTRL_REG, M_GENI_CMD_ABORT);
        for (n = 0; n < 1000 && !(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_ABORT_EN); n++) KeStallExecutionProcessor(10);
    }
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
}

static ULONG GeniWait(PUCHAR se)
{
    ULONG n, st = 0, err = 0;
    for (n = 0; n < 3000; n++) {                    /* 30 ms >> 4 bytes at 100 kHz */
        st = Rd(se, SE_GENI_M_IRQ_STATUS);
        if (st & (M_CMD_DONE_EN | M_CMD_FAILURE_EN | M_CMD_ABORT_EN | M_CMD_OVERRUN_EN | M_ILLEGAL_CMD_EN)) break;
        KeStallExecutionProcessor(10);
    }
    if (st & (M_CMD_FAILURE_EN | M_CMD_OVERRUN_EN | M_ILLEGAL_CMD_EN)) {
        if (st & M_GP_IRQ_1_EN) err = Rd(se, SE_GENI_M_GP_LENGTH) ? AW_E_DATANACK : AW_E_ADDRNACK;
        else if (st & M_GP_IRQ_3_EN) err = AW_E_BUSPROTO;
        else if (st & M_GP_IRQ_4_EN) err = AW_E_ARBLOST;
        else err = AW_E_CMDFAIL;
    } else if (!(st & M_CMD_DONE_EN)) {
        err = AW_E_TIMEOUT;
    }
    if (err != 0 && (!(st & M_CMD_DONE_EN) || err != AW_E_ADDRNACK)) GeniCancel(se);
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
    return err;
}

static ULONG I2cTx1NoStop(PUCHAR se, ULONG Addr, UCHAR Byte)
{
    if (Rd(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) { GeniCancel(se); if (Rd(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) return AW_E_BUSY; }
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
    Wr(se, SE_I2C_TX_TRANS_LEN, 1);
    Wr(se, SE_GENI_M_CMD0, (I2C_WRITE << 27) | (Addr << SLV_ADDR_SHFT) | STOP_STRETCH);
    Wr(se, SE_GENI_TX_FIFOn, (ULONG)Byte);
    return GeniWait(se);
}

static ULONG I2cRx(PUCHAR se, ULONG Addr, UCHAR *Buf, ULONG Len)
{
    ULONG err, words, got = 0, j, w, p;
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
    Wr(se, SE_I2C_RX_TRANS_LEN, Len);
    Wr(se, SE_GENI_M_CMD0, (I2C_READ << 27) | (Addr << SLV_ADDR_SHFT));
    err = GeniWait(se);
    if (err) return err;
    words = Rd(se, SE_GENI_RX_FIFO_STATUS) & 0x1FFFFFFUL;
    if (words > (Len + 3) / 4) words = (Len + 3) / 4;
    for (j = 0; j < words; j++) {
        w = Rd(se, SE_GENI_RX_FIFOn);
        for (p = 0; p < 4 && got < Len; p++) { Buf[got++] = (UCHAR)(w & 0xFF); w >>= 8; }
    }
    return (got == Len) ? 0 : AW_E_RXEMPTY;
}

/* AW88261: 8-bit register address, 16-bit big-endian value (aw88261.c:21-27).  Read only; 0x02 refused. */
static ULONG AwRead(AW_CTX *c, const AW_AMP *a, UCHAR Reg, ULONG *Val)
{
    AW_BUS *b = &c->Bus[a->Bus];
    UCHAR v[2] = { 0, 0 };
    ULONG e;
    if (!b->Ready) return AW_E_NOTREADY;
    if (Reg == 0x02) return AW_E_CMDFAIL;           /* SYSINT: read clears latched faults -> leave for Linux/ADSP stage */
    e = I2cTx1NoStop(b->Se, a->Addr, Reg);
    if (!e) e = I2cRx(b->Se, a->Addr, v, 2);
    c->Xfers++;
    if (e) { c->Errs++; c->LastErr = e; return e; }
    *Val = ((ULONG)v[0] << 8) | v[1];
    return 0;
}

/* SE init: qcom-geni-se.c geni_se_init()/io_init()/io_set_mode()/select_fifo_mode() + i2c conf; FIFO only (= pipabl) */
static ULONG AwSeInit(AW_CTX *c, AW_BUS *b, WDFKEY Key)
{
    PUCHAR se = b->Se;
    ULONG fw = Rd(se, GENI_FW_REVISION_RO), ifd = Rd(se, GENI_IF_DISABLE_RO), hw0 = Rd(se, SE_HW_PARAM_0);
    ULONG depth = (hw0 >> 16) & 0x3F, div, th, tl, tc;

    Put2(Key, b->Tag, L"FwRev", fw);
    Put2(Key, b->Tag, L"IfDis", ifd);
    Put2(Key, b->Tag, L"HwP0", hw0);
    Put2(Key, b->Tag, L"Status", Rd(se, SE_GENI_STATUS));
    Put2(Key, b->Tag, L"DmaEn0", Rd(se, SE_GENI_DMA_MODE_EN));
    Put2(Key, b->Tag, L"ClkSel0", Rd(se, SE_GENI_CLK_SEL));
    Put2(Key, b->Tag, L"MClk0", Rd(se, GENI_SER_M_CLK_CFG));
    Put2(Key, b->Tag, L"Scl0", Rd(se, SE_I2C_SCL_COUNTERS));
    if (((fw >> 8) & 0xFF) != GENI_SE_I2C) return AW_E_PROTO;   /* SE not loaded with I2C firmware: stop */
    if (ifd & 1) return AW_E_IFDIS;                             /* FIFO_IF_DISABLE: GSI-only SE -> needs GPI DMA */
    if (c->Mode < 1) return 0;
    if (c->PinMux) AwPinMux(c, (ULONG)(b - c->Bus), Key);      /* only for an SE that is I2C firmware + FIFO */
    if (!AwPickSource(c, b, Key)) return AW_E_SRCCLK;
    if (depth == 0) depth = 16;

    if (Rd(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) GeniCancel(se);
    Wr(se, SE_GSI_EVENT_EN, 0);
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
    Wr(se, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFUL);
    Wr(se, SE_DMA_TX_IRQ_CLR, 0xFFFFFFFFUL);
    Wr(se, SE_DMA_RX_IRQ_CLR, 0xFFFFFFFFUL);
    Wr(se, SE_GENI_CGC_CTRL, Rd(se, SE_GENI_CGC_CTRL) | 0x7F);
    Wr(se, SE_DMA_GENERAL_CFG, Rd(se, SE_DMA_GENERAL_CFG) | 0xF);
    Wr(se, GENI_OUTPUT_CTRL, 0x7F);
    Wr(se, GENI_FORCE_DEFAULT_REG, 1);
    Wr(se, SE_IRQ_EN, Rd(se, SE_IRQ_EN) | 0xF);                 /* GIC SPI 602/604 never enabled: no Interrupt in _CRS */
    Wr(se, SE_GENI_DMA_MODE_EN, Rd(se, SE_GENI_DMA_MODE_EN) & ~1UL);
    Wr(se, SE_GENI_RX_WATERMARK_REG, depth - 1);
    Wr(se, SE_GENI_RX_RFR_WM_REG, depth);
    Wr(se, SE_GENI_M_IRQ_EN, Rd(se, SE_GENI_M_IRQ_EN) | M_IRQ_EN_VAL);
    Wr(se, SE_GENI_TX_WATERMARK_REG, 0);
    Wr(se, SE_GENI_TX_PACKING_CFG0, 0x7F8FEUL);
    Wr(se, SE_GENI_TX_PACKING_CFG1, 0xFFEFEUL);
    Wr(se, SE_GENI_RX_PACKING_CFG0, 0x7F8FEUL);
    Wr(se, SE_GENI_RX_PACKING_CFG1, 0xFFEFEUL);
    Wr(se, SE_GENI_BYTE_GRAN, 0);

    if (c->BusKHz >= 400) { div = 2; th = 5;  tl = 11; tc = 22; }   /* i2c-qcom-geni.c v6.15:150-155 */
    else                  { div = 7; th = 10; tl = 12; tc = 26; }
    b->SclHz = b->SrcHz / (div * tc);
    Wr(se, SE_GENI_CLK_SEL, b->ClkSel & 7);
    Wr(se, GENI_SER_M_CLK_CFG, (div << 4) | 1);
    Wr(se, SE_I2C_SCL_COUNTERS, (th << 20) | (tl << 10) | tc);
    Put2(Key, b->Tag, L"SclHz", b->SclHz);
    b->Ready = 1;
    return 0;
}

/* ------------------------------------------------------------------ probe of one amp (reads only) */
static ULONG AwProbeAmp(AW_CTX *c, ULONG i, WDFKEY Key, PCWSTR IdName)
{
    static const UCHAR regs[] = { AW_REG_SYSST, AW_REG_SYSCTRL, AW_REG_SYSCTRL2, AW_REG_I2SCTRL1, AW_REG_I2SCTRL2,
                                  AW_REG_I2SCTRL3, AW_REG_VBAT, AW_REG_TEMP, AW_REG_PVDD };
    static const PCWSTR rn[] = { L"_01", L"_04", L"_05", L"_06", L"_07", L"_08", L"_21", L"_22", L"_23" };
    const AW_AMP *a = &gAmps[i];
    ULONG v = 0, e, k;

    e = AwRead(c, a, AW_REG_ID, &v);
    Put2(Key, a->Name, IdName, e ? (0xE0000UL | e) : v);
    if (e) return e;                                 /* NACK/timeout: no further transfers to this address */
    if (v != AW_CHIP_ID) { Put2(Key, a->Name, L"_Err", AW_E_BADID); return AW_E_BADID; }
    c->State |= AW_ST_AMP_OK(i);
    for (k = 0; k < ARRAYSIZE(regs); k++) {
        e = AwRead(c, a, regs[k], &v);
        Put2(Key, a->Name, rn[k], e ? (0xE0000UL | e) : v);
        if (e) break;
    }
    return 0;
}

/* ------------------------------------------------------------------ PnP */
NTSTATUS AwEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Trans)
{
    AW_CTX *c = AwCtx(Device);
    WDFKEY key = NULL;
    ULONG i, n, e, ok;
    static const ULONG i2cPins[4] = { 4, 5, 119, 120 };
    static const ULONG tdmPins[5] = { 133, 134, 135, 136, 137 };
    UNREFERENCED_PARAMETER(Raw);

    (VOID)WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key);
    c->Mode     = Get(key, L"AwMode", 0);
    c->BusKHz   = Get(key, L"BusKHz", 400);
    c->PinMux   = Get(key, L"PinMux", 1);
    c->ResetCtl = Get(key, L"ResetCtl", 0);
    c->BusMask  = Get(key, L"BusMask", 3) & 3;
    Put(key, L"Aw_Ver", AW_VER);
    Put(key, L"Aw_Ms", (ULONG)(KeQueryInterruptTime() / 10000));
    Put(key, L"Aw_Err", 0xFFFF);                                        /* overwritten below; 0xFFFF = crashed midway */
    if (c->Mode >= 2) { Put(key, L"Aw_Err2", 0xD2); c->Mode = 1; }      /* writes not compiled (AW_WRITES_ALLOWED 0) */

    c->Bus[0].Pa = PA_SE1; c->Bus[0].VoteBit = VOTE_S1; c->Bus[0].Cbcr = CBCR_S1; c->Bus[0].Rcg = RCG_S1; c->Bus[0].Tag = L"Aw_Se1_";
    c->Bus[1].Pa = PA_SE3; c->Bus[1].VoteBit = VOTE_S3; c->Bus[1].Cbcr = CBCR_S3; c->Bus[1].Rcg = RCG_S3; c->Bus[1].Tag = L"Aw_Se3_";

    n = WdfCmResourceListGetCount(Trans);
    for (i = 0; i < n; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(Trans, i);
        ULONG k;
        if (d == NULL || d->Type != CmResourceTypeMemory) continue;
        for (k = 0; k < AW_NBUS; k++) {
            if ((ULONGLONG)d->u.Memory.Start.QuadPart == c->Bus[k].Pa && c->Bus[k].Se == NULL)
                c->Bus[k].Se = (PUCHAR)MmMapIoSpaceEx(d->u.Memory.Start, 0x4000, PAGE_READWRITE | PAGE_NOCACHE);
        }
    }
    c->G52 = MapPage(PA_GCC_P52);  c->G17 = MapPage(PA_GCC_P17);  c->G23 = MapPage(PA_GCC_P23);  c->Qup = MapPage(PA_QUP0_WRAP);
    ok = (c->Bus[0].Se && c->Bus[1].Se && c->G52 && c->G17 && c->G23 && c->Qup) ? 1 : 0;
    for (i = 0; i < 4; i++) { c->PinI2c[i] = MapPage(TLMM_PIN(PA_TLMM_NORTH, i2cPins[i])); if (!c->PinI2c[i]) ok = 0; }
    for (i = 0; i < 5; i++) { c->PinTdm[i] = MapPage(TLMM_PIN(PA_TLMM_WEST, tdmPins[i])); if (!c->PinTdm[i]) ok = 0; }
    for (i = 0; i < AW_NAMP; i++) {
        c->PinRst[i] = MapPage(TLMM_PIN(gAmps[i].ResetTile, gAmps[i].ResetPin));
        c->PinInt[i] = MapPage(TLMM_PIN(gAmps[i].IntTile, gAmps[i].IntPin));
        if (!c->PinRst[i] || !c->PinInt[i]) ok = 0;
    }
    Put(key, L"Aw_Mapped", ok);
    if (!ok) { Put(key, L"Aw_Err", 0xE0); goto out; }
    c->State |= AW_ST_MAPPED;

    /* R0: read-only snapshot (always) */
    Put(key, L"Aw_Vote_before", Rd(c->G52, GCC_VOTE));
    Put(key, L"Aw_CbMahb", Rd(c->G17, CBCR_M_AHB));
    Put(key, L"Aw_CbSahb", Rd(c->G17, CBCR_S_AHB));
    Put(key, L"Aw_CbS1_before", Rd(c->G17, CBCR_S1));
    Put(key, L"Aw_CbS3_before", Rd(c->G17, CBCR_S3));
    Put(key, L"Aw_CbCore", Rd(c->G23, CBCR_CORE));
    Put(key, L"Aw_CbCore2x", Rd(c->G23, CBCR_CORE2X));
    AwPinsSnapshot(c, key);

    for (i = 0; i < AW_NBUS; i++) {
        AW_BUS *b = &c->Bus[i];
        if (!(c->BusMask & (1UL << i))) { Put2(key, b->Tag, L"Err", 0xFE); continue; }
        if (c->Mode >= 1) {
            if (!AwClocksOn(c, b)) { Put2(key, b->Tag, L"Err", AW_E_CLOCK); continue; }
        } else if (!AwClocksAreOn(c, b)) {
            Put2(key, b->Tag, L"Err", 0);                               /* mode 0 + unclocked SE: never touch it */
            continue;
        }
        c->State |= (i == 0) ? AW_ST_CLK_SE1 : AW_ST_CLK_SE3;
        Put2(key, b->Tag, L"Cbcr", Rd(c->G17, b->Cbcr));
        e = AwSeInit(c, b, key);                                        /* pins are muxed inside, after FW/FIFO checks */
        Put2(key, b->Tag, L"Err", e);
        if (!e && b->Ready) c->State |= (i == 0) ? AW_ST_SE1_READY : AW_ST_SE3_READY;
    }
    Put(key, L"Aw_Vote", Rd(c->G52, GCC_VOTE));
    Put(key, L"Aw_QupHwVer", Rd(c->Qup, 0x4));

    if (c->Mode >= 1) {
        for (i = 0; i < AW_NAMP; i++) {
            if (!c->Bus[gAmps[i].Bus].Ready) continue;
            e = AwProbeAmp(c, i, key, L"_Id");
            /* B3 only: reset is released solely after a NACK/timeout AND with the pin physically low */
            if (c->ResetCtl == 1 && (e == AW_E_ADDRNACK || e == AW_E_TIMEOUT) && AwReleaseReset(c, i, key))
                (VOID)AwProbeAmp(c, i, key, L"_Id2");
        }
    }
    Put(key, L"Aw_Err", 0);

out:
    Put(key, L"Aw_State", c->State);
    Put(key, L"Aw_Xfers", c->Xfers);
    Put(key, L"Aw_Errs", c->Errs);
    Put(key, L"Aw_LastErr", c->LastErr);
    if (key) WdfRegistryClose(key);
    return STATUS_SUCCESS;                          /* always start; results live in the registry */
}

NTSTATUS AwEvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Trans)
{
    AW_CTX *c = AwCtx(Device);
    ULONG i;
    UNREFERENCED_PARAMETER(Trans);
    c->State = 0;                                    /* GCC votes stay (OR-only policy); amps untouched */
    for (i = 0; i < AW_NBUS; i++) { c->Bus[i].Ready = 0; Unmap(&c->Bus[i].Se, 0x4000); }
    Unmap(&c->G52, PAGE_SIZE); Unmap(&c->G17, PAGE_SIZE); Unmap(&c->G23, PAGE_SIZE); Unmap(&c->Qup, PAGE_SIZE);
    for (i = 0; i < 4; i++) Unmap(&c->PinI2c[i], PAGE_SIZE);
    for (i = 0; i < 5; i++) Unmap(&c->PinTdm[i], PAGE_SIZE);
    for (i = 0; i < AW_NAMP; i++) { Unmap(&c->PinRst[i], PAGE_SIZE); Unmap(&c->PinInt[i], PAGE_SIZE); }
    return STATUS_SUCCESS;
}

NTSTATUS AwEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDFDEVICE dev;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = AwEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = AwEvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);
    /* No WdfDeviceAssignS0IdleSettings: never idles -> no PoFx registration -> PEP never involved. No I/O queue. */

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, AW_CTX);
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    st = WdfDeviceCreate(&DeviceInit, &attr, &dev);
    if (!NT_SUCCESS(st)) return st;
    AwCtx(dev)->Device = dev;
    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, AwEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
