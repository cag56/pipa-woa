/*
 * pipabl.c -- KMDF driver: screen backlight (Kinetic KTZ8866 @ 0x11) on Xiaomi Pad 6 "pipa" (SM8250), Windows 11 ARM64.
 *
 * Binds to ACPI\PIPA0005 (\_SB.PBL0, pbl0.asl, _CRS = QUP1 SE3 window 0x00A8C000/0x4000).
 * Talks I2C by driving the GENI serial engine of Linux "i2c11" DIRECTLY (FIFO mode, polling), the same way the
 * project's touch driver drives SPI on SE4.  No qci2c / SpbCx / PEP.
 *
 * Sources (line numbers = ../../linux copies, torvalds/linux master fe6ff8d5d675):
 *   ktz8866.c:16-44 (regs, 11-bit split, BL_EN bit6), :71-89 (update_status), :96-125 (init)
 *   sm8250-xiaomi-pipa.dts:433-447 (i2c11 400 kHz, backlight@11, enable-gpios tlmm 139, 5 sinks), :60-80 (ENP/ENN 130/131)
 *   sm8250.dtsi:1938-1959 (i2c11 @a8c000, GCC_QUPV3_WRAP1_S3_CLK), :1791-1801 (qupv3_id_1 @ac0000), :5374-5379 (gpio60/61 qup11)
 *   gcc-sm8250.c:567-574 (s3 RCG 0x183a0, DFS), :2317-2333 (s3 branch: vote 0x52008 bit25, halt 0x1839c),
 *                :2237-2261 (wrap1 core_2x bit18 halt 0x23140, core bit19 halt 0x23138),
 *                :2533-2558 (wrap_1 m_ahb bit20 halt 0x18004, s_ahb bit21 halt 0x18008), :108-112 (parent map)
 *   clk-rcg2.c:26-47 (CMD/CFG layout), :55-60 (DFS regs), :1606-1650 (DFS perf decode)
 *   pinctrl-sm8250.c:1191-1192 (gpio60/61 SOUTH, f1 = qup11), :1270 (gpio139 WEST), :25-50 (ctl/io layout)
 *   geni-se.h:83-153 (SE regs), :160-237 (fields); qcom-geni-se.c:205-277, :312-383 (init), :385-404 (FIFO), :539-585 (packing)
 *   i2c-qcom-geni.c:24-56 (I2C regs/opcodes/params), :191-203 (SCL tables), :253-272 (conf), :320-326 (NACK),
 *                   :523-600 (one msg), :996-1018 (STOP_STRETCH between msgs)
 *   KTZ8866 datasheet rev 04b (Kinetic): Table 5-24 (register map), notes to Table 10 (LSB first, then MSB).
 *   pipa UEFI DisplayDxe.efi (sha256 6b94cd84...): M82 init writes 04=00 05=00 02=33 15=B1 03=CD 09=9F 08=5F, then
 *                   02=B3 15=E9 0D=24 0E=24 09=9F (0xcad4-0xcb14), level 04=01 05=7E (=1009) (0xd924-0xd938).
 *
 * SAFETY RULES (hard-coded):
 *   - Only registers 0x04, 0x05 (brightness) and 0x08 bit6 (BL_EN, read-modify-write) are ever written.
 *     OVP/IFS/bias/boost (0x02, 0x03, 0x09-0x0E, 0x11, 0x14, 0x15) stay as UEFI left them.
 *   - HWEN (GPIO139), ENP/ENN (GPIO130/131) are only READ.  Dropping HWEN resets the chip AND the LCD bias -> black panel.
 *   - GCC vote register: only OR (bits 18-21, 25); never cleared (other wrap1 users / touch use the same register).
 *   - SE registers are touched only after the s3/core/core2x CBCRs report CLK_OFF == 0 (reading an unclocked SE can hang).
 *   - Level < MinLevel (default 200) refused unless PIPABL_SETF_BELOWMIN.
 *   - 1.0.0.3: the clocks are looked at before EVERY transfer, not only at start (the display callback runs around standby).
 *   - 1.0.0.3: a dark backlight is the exception: only "display off" and SET_POWER(0) make it, and "display on", driver start,
 *     driver stop and SET_POWER(1) end it, with three tries (stop: ten); then again every 2 s until it is lit.
 *   - 1.0.0.3: 0x08 is written only while its other bits read 0x1F, so only 0x1F and 0x5F can go out.  Anything else means a bad read
 *     or a chip that lost its set-up; then nothing is written and the light stays off: OVP and current would be the chip's own
 *     defaults, and those registers are not ours.  A driver start or stop cannot help there, UEFI does (full power-off).
 *
 * Registry, HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0005\0\Device Parameters  (INF sets defaults):
 *   BlMode     0 = read-only snapshot (GCC/TLMM; SE only if already clocked)   1 = + clock vote + SE init + I2C READS
 *              2 = + brightness writes (set by w1.ps1 after the clean first start; INF default is 1)
 *   BusKHz     100 (default) or 400 (UEFI uses 400)
 *   MinLevel   200
 *   MaxLevel   1228 (60 % of 2047), range 1..2047, invalid -> 1228; every level write (SET_LEVEL, BootLevel, SET_POWER on,
 *              display restore) is clamped to it; MinLevel is lowered to MaxLevel if larger
 *   BootLevel  0xFFFFFFFF = keep what UEFI set; else apply at every start (written by brightness.ps1 -Save)
 *   BlinkTest  1 = after start dip the backlight twice (visible proof that writes work), then restore (INF default 0)
 *   DispOffCtl 1 = follow GUID_CONSOLE_DISPLAY_STATE: display "off" -> BL_EN=0, "on" -> restore (default 0)
 *              read at driver start only; counters Bl_DispOffN / OnN / ErrN / Last (last state Windows told),
 *              Bl_DarkMaxMs = longest display off that ended with light,
 *              Bl_LightLate = lit only by the 2 s timer, Bl_StopLit = 1 or 0xE000 | error if a stop had to light it
 *   SliderCtl  1 = follow the brightness slider of Windows: the GPU driver sends \Callback\PipaDisplayPower,
 *              Argument1 = 8..2047, Argument2 = 4; spread over MinLevel..MaxLevel, never outside (default 0, read at driver start only).
 *              Writes 0x04 and 0x05 only: it changes the level, it never lights or darkens and never saves BootLevel.
 *              Counters Bl_SliderN / BadN / ErrN / Last (last level written), Bl_SliderReg = status of the registration,
 *              Bl_SliderSeen = 1 once any message has arrived since the driver was loaded, good or bad (0 = the sender is silent, or uses another object)
 *   PinMux     1 = if GPIO60/61 are not on function qup11, mux them (0x004: f1, 2 mA, no pull) (default 1)
 * Diagnostics are written back to the same key as Bl_* values (they can be read offline from Linux with hivex tools).
 */
#include <ntddk.h>
#include <wdf.h>
#include "pipabl_ioctl.h"

#define BL_VER          5UL             /* 1 = 1.0.0.0 to 1.0.0.2, 3 = 1.0.0.3 */
#define BL_TAG          'lBpP'

/* ---- physical addresses ---- */
#define PA_GCC_P52      0x00152000ULL   /* vote reg +0x008  (gcc enable_reg 0x52008)                     */
#define PA_GCC_P18      0x00118000ULL   /* m_ahb +0x004, s_ahb +0x008, s3 CBCR +0x39C, s3 RCG +0x3A0       */
#define PA_GCC_P23      0x00123000ULL   /* wrap1 core +0x138, core_2x +0x140                               */
#define PA_QUP1_WRAP    0x00AC0000ULL   /* QUPV3_HW_VER_REG +0x4 (qcom-geni-se.c:188)                       */
#define PA_SE11         0x00A8C000ULL   /* also comes from _CRS                                            */
#define PA_TLMM_SOUTH   0x0F500000ULL
#define PA_TLMM_WEST    0x0F100000ULL
#define TLMM_PIN(base, n) ((base) + 0x1000ULL * (n))

#define GCC_VOTE        0x008
#define VOTE_WRAP1_S3   ((1UL << 18) | (1UL << 19) | (1UL << 20) | (1UL << 21) | (1UL << 25))
#define CBCR_M_AHB      0x004
#define CBCR_S_AHB      0x008
#define CBCR_S3         0x39C
#define RCG_S3          0x3A0           /* CMD; CFG +4; M +8; N +0xC; D +0x10; DFSR +0x14; PERF(l) +0x1C+4l */
#define CBCR_CORE       0x138
#define CBCR_CORE2X     0x140
#define CLK_OFF         0x80000000UL

/* ---- GENI SE ---- */
#define GENI_FORCE_DEFAULT_REG   0x020
#define GENI_OUTPUT_CTRL         0x024
#define SE_GENI_CGC_CTRL         0x028
#define SE_GENI_STATUS           0x040
#define GENI_SER_M_CLK_CFG       0x048
#define GENI_CLK_CTRL_RO         0x060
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
#define SE_GENI_TX_FIFO_STATUS   0x800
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
/* M_COMMON_GENI_M_IRQ_EN = GENMASK(6,1)|bits 22,23,24,25,28,29 (geni-se.h:239) + FIFO/done bits (qcom-geni-se.c:385-404) */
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
#define KTZ_ADDR                 0x11UL

/* KTZ8866 */
#define KTZ_DEVICE_ID   0x01
#define KTZ_BRT_LSB     0x04
#define KTZ_BRT_MSB     0x05
#define KTZ_BL_EN       0x08
#define KTZ_BL_EN_BIT   0x40
#define KTZ_SINKS       0x1F            /* the other bits of 0x08: 5 LED sinks; UEFI writes 0x5F, read as 0x5F on 30.11.2026 */
#define KTZ_LIT         (KTZ_BL_EN_BIT | KTZ_SINKS)
#define KTZ_REG_LAST    0x15

/* errors (PIPABL_INFO.LastError, Bl_Err) */
#define BL_E_NOTREADY   1
#define BL_E_TIMEOUT    2
#define BL_E_ADDRNACK   3
#define BL_E_DATANACK   4
#define BL_E_BUSPROTO   5
#define BL_E_ARBLOST    6
#define BL_E_CMDFAIL    7
#define BL_E_RXEMPTY    8
#define BL_E_BADREG     10
#define BL_E_DENIED     11
#define BL_E_CLOCK      12
#define BL_E_PROTO      13
#define BL_E_IFDIS      14
#define BL_E_SRCCLK     15
#define BL_E_BUSY       16
#define BL_E_NOTLIT     17              /* BL_EN written without an error, but it reads 0 */
#define BL_E_SINKS      18              /* 0x08: the bits other than BL_EN do not read 0x1F; nothing was written */

#define BL_RETRY_MS     2000

/* what the GPU driver sends with \Callback\PipaDisplayPower */
#define BL_SLIDER_MIN   8u
#define BL_SLIDER_MAX   PIPABL_MAX_LEVEL
#define BL_SLIDER_KIND  4u

typedef struct _BL_CTX {
    WDFDEVICE   Device;
    WDFWAITLOCK Lock;
    PUCHAR Se, G52, G18, G23, Qup, P60, P61, P130, P131, P139;
    ULONG  Mode, BusKHz, MinLevel, MaxLevel, BootLevel, Blink, DispOffCtl, SliderCtl, PinMux;
    ULONG  State, Level, SavedLevel, LastErr, Xfers, Errs, SclHz, ClkSel, SrcHz;
    ULONG  SerClk, SclCnt, SeAgain;                 /* what BlSeInit wrote; how often it had to be done again */
    ULONG  OffN, OnN, DispErr, DispLast, LightLate, DarkMaxMs;
    ULONGLONG DarkAt;                               /* interrupt time of the last display off; it counts standby too */
    BOOLEAN WantLit, Stopping;                      /* it should be lit but is not: Timer tries again; Stopping: no more timer */
    WDFTIMER Timer;
    PVOID  PwrHandle;
    PCALLBACK_OBJECT SliderObj;
    PVOID  SliderHandle;
    WDFWORKITEM SliderWork;
    volatile LONG SliderWant, SliderBad, SliderSeen; /* set at up to DISPATCH_LEVEL: only Interlocked; Want 0 = nothing new */
    ULONG  SliderN, SliderErr, SliderLast;          /* under Lock */
    BOOLEAN SeenSaved, Fresh;                       /* Bl_SliderSeen is in the registry; Fresh: PrepareHardware ran, nobody listens yet */
} BL_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(BL_CTX, BlCtx)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD BlEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE BlEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE BlEvtReleaseHardware;
EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT BlEvtSelfManagedIoInit;
EVT_WDF_DEVICE_SELF_MANAGED_IO_SUSPEND BlEvtSelfManagedIoSuspend;
EVT_WDF_DEVICE_SELF_MANAGED_IO_RESTART BlEvtSelfManagedIoRestart;
EVT_WDF_DEVICE_D0_ENTRY BlEvtD0Entry;
EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP BlEvtSelfManagedIoCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL BlEvtIoDeviceControl;
EVT_WDF_TIMER BlEvtTimer;
EVT_WDF_WORKITEM BlEvtSliderWork;
CALLBACK_FUNCTION BlSliderCb;
POWER_SETTING_CALLBACK BlDisplayStateCb;

static const GUID GUID_DEVINTERFACE_PIPABL = PIPABL_IFACE_GUID_INIT;
/* GUID_CONSOLE_DISPLAY_STATE {6FE69556-704A-47A0-8F24-C28D936FDA47} (wdm.h), defined locally: no INITGUID games */
static const GUID BL_GUID_CONSOLE_DISPLAY_STATE =
    { 0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 } };

/* ------------------------------------------------------------------ helpers */
static __forceinline ULONG Rd(PUCHAR b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static __forceinline VOID  Wr(PUCHAR b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }

static VOID Put(WDFKEY Key, PCWSTR Name, ULONG Val)
{
    UNICODE_STRING n;
    if (Key == NULL) return;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignULong(Key, &n, Val);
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

/* ------------------------------------------------------------------ clocks / pins */
static BOOLEAN BlClocksAreOn(BL_CTX *c)
{
    /* s_ahb has HW clock gating (gcc-sm8250.c:2549-2550) -> its CLK_OFF can read 1 when idle; not checked (touch does the same) */
    return ((Rd(c->G18, CBCR_S3) | Rd(c->G23, CBCR_CORE) | Rd(c->G23, CBCR_CORE2X)) & CLK_OFF) == 0;
}

static BOOLEAN BlClocksOn(BL_CTX *c)
{
    ULONG v, n;
    for (n = 0; n < 3; n++) {                       /* re-OR if someone raced our read-modify-write */
        v = Rd(c->G52, GCC_VOTE);
        if ((v & VOTE_WRAP1_S3) == VOTE_WRAP1_S3) break;
        Wr(c->G52, GCC_VOTE, v | VOTE_WRAP1_S3);
    }
    for (n = 0; n < 200; n++) {                     /* <= ~2 ms */
        if (BlClocksAreOn(c)) return TRUE;
        KeStallExecutionProcessor(10);
    }
    return FALSE;
}

static ULONG RcgHz(ULONG Cfg)                       /* clk-rcg2.c:26-47; parent map 0: TCXO 0, GPLL0 1 (600 MHz), GPLL0_EVEN 6 (300 MHz) */
{
    ULONG src = (Cfg >> 8) & 7, hid = Cfg & 0x1F, mode = (Cfg >> 12) & 3;
    ULONGLONG hz = (src == 0) ? 19200000ULL : (src == 1) ? 600000000ULL : (src == 6) ? 300000000ULL : 0;
    if (mode != 0) return 0;                        /* M/N in use: not a plain divider -> not 19.2/32 MHz for us */
    if (hid) hz = (hz * 2) / (hid + 1);
    return (ULONG)hz;
}

/* choose a 19.2 MHz (preferred) or 32 MHz SE source; sets c->ClkSel / c->SrcHz */
static BOOLEAN BlPickSource(BL_CTX *c, WDFKEY Key)
{
    ULONG dfs = Rd(c->G18, RCG_S3 + 0x14), l, hz, cfg;
    Put(Key, L"Bl_RcgCmd", Rd(c->G18, RCG_S3));
    Put(Key, L"Bl_RcgCfg", Rd(c->G18, RCG_S3 + 4));
    Put(Key, L"Bl_RcgDfsr", dfs);
    c->ClkSel = 0xFF; c->SrcHz = 0;
    if (dfs & 1) {                                  /* DFS: SE picks a perf level via SE_GENI_CLK_SEL (i2c-qcom-geni.c:259) */
        for (l = 0; l < 8; l++) {
            cfg = Rd(c->G18, RCG_S3 + 0x1C + 4 * l);
            if (l < 4) {
                static const PCWSTR nm[4] = { L"Bl_Perf0", L"Bl_Perf1", L"Bl_Perf2", L"Bl_Perf3" };
                Put(Key, nm[l], cfg);
            }
            hz = RcgHz(cfg);
            if (hz == 19200000UL) { c->ClkSel = l; c->SrcHz = hz; break; }
            if (hz == 32000000UL && c->ClkSel == 0xFF) { c->ClkSel = l; c->SrcHz = hz; }
        }
    } else {
        hz = RcgHz(Rd(c->G18, RCG_S3 + 4));
        if (hz == 19200000UL || hz == 32000000UL) { c->ClkSel = 0; c->SrcHz = hz; }
        else if (c->Mode >= 1) {                    /* no DFS and not 19.2: put the RCG on TCXO, divider bypass, no M/N */
            cfg = Rd(c->G18, RCG_S3 + 4) & ~(0x1FUL | (7UL << 8) | (3UL << 12));
            Wr(c->G18, RCG_S3 + 4, cfg);
            Wr(c->G18, RCG_S3, Rd(c->G18, RCG_S3) | 1UL);
            for (l = 0; l < 500 && (Rd(c->G18, RCG_S3) & 1UL); l++) KeStallExecutionProcessor(1);
            Put(Key, L"Bl_RcgFixed", Rd(c->G18, RCG_S3 + 4));
            c->ClkSel = 0; c->SrcHz = 19200000UL;
        }
    }
    Put(Key, L"Bl_ClkSel", c->ClkSel);
    Put(Key, L"Bl_SrcKHz", c->SrcHz / 1000);
    return c->ClkSel != 0xFF;
}

static VOID BlPins(BL_CTX *c, WDFKEY Key)
{
    ULONG g60 = Rd(c->P60, 0), g61 = Rd(c->P61, 0);
    Put(Key, L"Bl_G60_before", g60);
    Put(Key, L"Bl_G61_before", g61);
    Put(Key, L"Bl_G139", Rd(c->P139, 0));  Put(Key, L"Bl_G139_io", Rd(c->P139, 4));   /* HWEN: expect io bit0/1 high */
    Put(Key, L"Bl_G130", Rd(c->P130, 0));  Put(Key, L"Bl_G130_io", Rd(c->P130, 4));   /* ENP */
    Put(Key, L"Bl_G131", Rd(c->P131, 0));  Put(Key, L"Bl_G131_io", Rd(c->P131, 4));   /* ENN */
    if (c->PinMux && c->Mode >= 1) {
        /* pinctrl-sm8250.c:1191-1192 f1 = qup11; sm8250.dtsi:5374-5379 drive 2 mA, bias-disable -> ctl 0x004 */
        if (((g60 >> 2) & 0xF) != 1) Wr(c->P60, 0, 0x004);
        if (((g61 >> 2) & 0xF) != 1) Wr(c->P61, 0, 0x004);
        Put(Key, L"Bl_G60", Rd(c->P60, 0));
        Put(Key, L"Bl_G61", Rd(c->P61, 0));
    }
}

/* ------------------------------------------------------------------ GENI I2C core (FIFO, polling) */
static VOID GeniCancel(BL_CTX *c)
{
    PUCHAR se = c->Se;
    ULONG n;
    Wr(se, SE_GENI_M_CMD_CTRL_REG, M_GENI_CMD_CANCEL);
    for (n = 0; n < 1000 && !(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_CANCEL_EN); n++) KeStallExecutionProcessor(10);
    if (!(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_CANCEL_EN)) {
        Wr(se, SE_GENI_M_CMD_CTRL_REG, M_GENI_CMD_ABORT);
        for (n = 0; n < 1000 && !(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_ABORT_EN); n++) KeStallExecutionProcessor(10);
    }
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
}

/* wait for the current M command; returns 0 or BL_E_* */
static ULONG GeniWait(BL_CTX *c)
{
    PUCHAR se = c->Se;
    ULONG n, st = 0, err = 0;
    for (n = 0; n < 3000; n++) {                    /* 30 ms >> 3 bytes at 100 kHz (~0.3 ms) */
        st = Rd(se, SE_GENI_M_IRQ_STATUS);
        if (st & (M_CMD_DONE_EN | M_CMD_FAILURE_EN | M_CMD_ABORT_EN | M_CMD_OVERRUN_EN | M_ILLEGAL_CMD_EN)) break;
        KeStallExecutionProcessor(10);
    }
    if (st & (M_CMD_FAILURE_EN | M_CMD_OVERRUN_EN | M_ILLEGAL_CMD_EN)) {  /* i2c-qcom-geni.c:352-366 */
        if (st & M_GP_IRQ_1_EN) err = Rd(se, SE_GENI_M_GP_LENGTH) ? BL_E_DATANACK : BL_E_ADDRNACK; /* :320-326 */
        else if (st & M_GP_IRQ_3_EN) err = BL_E_BUSPROTO;
        else if (st & M_GP_IRQ_4_EN) err = BL_E_ARBLOST;
        else err = BL_E_CMDFAIL;
    } else if (!(st & M_CMD_DONE_EN)) {
        err = BL_E_TIMEOUT;
    }
    if (err != 0 && (!(st & M_CMD_DONE_EN) || err != BL_E_ADDRNACK)) GeniCancel(c);
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
    return err;
}

static ULONG I2cTx(BL_CTX *c, const UCHAR *Buf, ULONG Len, BOOLEAN NoStop)
{
    PUCHAR se = c->Se;
    ULONG i, p, w;
    if (Rd(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) { GeniCancel(c); if (Rd(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) return BL_E_BUSY; }
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
    Wr(se, SE_I2C_TX_TRANS_LEN, Len);
    Wr(se, SE_GENI_M_CMD0, (I2C_WRITE << 27) | (KTZ_ADDR << SLV_ADDR_SHFT) | (NoStop ? STOP_STRETCH : 0));
    for (i = 0; i < Len; i += 4) {                  /* byte 0 in bits 7:0 (i2c-qcom-geni.c:393-402) */
        w = 0;
        for (p = 0; p < 4 && i + p < Len; p++) w |= (ULONG)Buf[i + p] << (8 * p);
        Wr(se, SE_GENI_TX_FIFOn, w);
    }
    return GeniWait(c);
}

static ULONG I2cRx(BL_CTX *c, UCHAR *Buf, ULONG Len)
{
    PUCHAR se = c->Se;
    ULONG err, words, got = 0, j, w, p;
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
    Wr(se, SE_I2C_RX_TRANS_LEN, Len);
    Wr(se, SE_GENI_M_CMD0, (I2C_READ << 27) | (KTZ_ADDR << SLV_ADDR_SHFT));
    err = GeniWait(c);
    if (err) return err;
    words = Rd(se, SE_GENI_RX_FIFO_STATUS) & 0x1FFFFFFUL;     /* RX_FIFO_WC_MSK geni-se.h:278 */
    if (words > (Len + 3) / 4) words = (Len + 3) / 4;         /* never drain more words than this transfer can hold */
    for (j = 0; j < words; j++) {
        w = Rd(se, SE_GENI_RX_FIFOn);
        for (p = 0; p < 4 && got < Len; p++) { Buf[got++] = (UCHAR)(w & 0xFF); w >>= 8; }
    }
    return (got == Len) ? 0 : BL_E_RXEMPTY;
}

static ULONG BlSeInit(BL_CTX *c, WDFKEY Key);
static VOID BlSaveCounters(BL_CTX *c);

static ULONG BlSeAgain(BL_CTX *c)                             /* votes + SE setup, the same writes as at driver start */
{
    ULONG e;
    if (!BlClocksOn(c)) return BL_E_CLOCK;
    c->State &= ~PIPABL_ST_SE_READY;
    e = BlSeInit(c, NULL);
    c->State |= PIPABL_ST_SE_READY;                           /* also after an error: the next transfer tries again */
    c->SeAgain++;
    return e;
}

/* Before every transfer: reading an SE without its clock can hang the SoC, and after standby nobody promises that the clock
 * votes and the SE setup are still there.  Nothing is written while they are. */
static ULONG BlAwake(BL_CTX *c)
{
    if ((Rd(c->G52, GCC_VOTE) & VOTE_WRAP1_S3) == VOTE_WRAP1_S3 && BlClocksAreOn(c) &&
        Rd(c->Se, GENI_SER_M_CLK_CFG) == c->SerClk && Rd(c->Se, SE_I2C_SCL_COUNTERS) == c->SclCnt) return 0;
    return BlSeAgain(c);
}

static ULONG KtzRead(BL_CTX *c, UCHAR Reg, UCHAR *Val)       /* write reg (no STOP) + repeated START read */
{
    ULONG e;
    if (!(c->State & PIPABL_ST_SE_READY)) return BL_E_NOTREADY;
    if (Reg > 0x17) return BL_E_BADREG;
    e = BlAwake(c);
    if (!e) e = I2cTx(c, &Reg, 1, TRUE);
    if (!e) e = I2cRx(c, Val, 1);
    c->Xfers++;
    if (e) { c->Errs++; c->LastErr = e; }
    return e;
}

static ULONG KtzWrite(BL_CTX *c, UCHAR Reg, UCHAR Val)
{
    UCHAR b[2];
    ULONG e;
    if (!(c->State & PIPABL_ST_SE_READY)) return BL_E_NOTREADY;
    if (!(c->State & PIPABL_ST_WRITES)) return BL_E_DENIED;
    if (Reg != KTZ_BRT_LSB && Reg != KTZ_BRT_MSB && Reg != KTZ_BL_EN) return BL_E_DENIED;   /* hard whitelist */
    b[0] = Reg; b[1] = Val;
    e = BlAwake(c);
    if (!e) e = I2cTx(c, b, 2, FALSE);
    c->Xfers++;
    if (e) { c->Errs++; c->LastErr = e; }
    return e;
}

static ULONG KtzGetLevel(BL_CTX *c, ULONG *Level)
{
    UCHAR l = 0, m = 0;
    ULONG e = KtzRead(c, KTZ_BRT_LSB, &l);
    if (!e) e = KtzRead(c, KTZ_BRT_MSB, &m);
    if (!e) { *Level = ((ULONG)m << 3) | (l & 7); c->Level = *Level; }
    return e;
}

static ULONG KtzSetLevel(BL_CTX *c, ULONG Level)              /* LSB first, then MSB (datasheet Table 10 note 2; ktz8866.c:85-86) */
{
    ULONG e;
    if (Level > c->MaxLevel) Level = c->MaxLevel;                 /* every level write is capped by registry MaxLevel */
    e = KtzWrite(c, KTZ_BRT_LSB, (UCHAR)(Level & 7));
    if (!e) e = KtzWrite(c, KTZ_BRT_MSB, (UCHAR)((Level >> 3) & 0xFF));
    if (!e) c->Level = Level;
    return e;
}

static ULONG KtzReadEnable(BL_CTX *c, UCHAR *Val)             /* 0x08; an error unless the sink bits are what UEFI set */
{
    ULONG e = KtzRead(c, KTZ_BL_EN, Val);
    if (!e && (*Val & ~KTZ_BL_EN_BIT) != KTZ_SINKS) { c->Errs++; e = c->LastErr = BL_E_SINKS; }
    return e;
}

static ULONG KtzSetEnable(BL_CTX *c, BOOLEAN On)              /* only BL_EN bit6 changes: 0x5F or 0x1F (ktz8866.c:76-82) */
{
    UCHAR v = 0;
    ULONG e = KtzReadEnable(c, &v);
    return e ? e : KtzWrite(c, KTZ_BL_EN, On ? KTZ_LIT : KTZ_SINKS);
}

/* Light the backlight again and look; the SE is set up anew before every try but the first.  Level 0 = never read: the chip keeps its
 * own.  0x08 comes first: a chip that lost its set-up gets no write at all. */
static ULONG KtzLight(BL_CTX *c, ULONG Tries)
{
    ULONG e = 0, n;
    UCHAR v;
    for (n = 0; n < Tries; n++) {
        if (n) { SleepMs(20 * n); (VOID)BlSeAgain(c); }
        e = KtzReadEnable(c, &v);
        if (!e && c->Level) e = KtzSetLevel(c, c->Level);               /* re-arm code, then BL_EN (datasheet p.17) */
        if (!e) e = KtzWrite(c, KTZ_BL_EN, KTZ_LIT);
        if (!e) e = KtzReadEnable(c, &v);
        if (!e && v == KTZ_LIT) { c->State = (c->State | PIPABL_ST_BL_EN) & ~PIPABL_ST_BLANKED; c->WantLit = FALSE; return 0; }
        if (!e) e = c->LastErr = BL_E_NOTLIT;
        if (e == BL_E_DENIED || e == BL_E_NOTREADY) return e;           /* BlMode < 2 or no SE: this driver never made it dark */
    }
    c->State |= PIPABL_ST_BLANKED;
    c->WantLit = TRUE;
    return e;
}

/* Everywhere but at driver stop.  Lock held.  Not lit: BlEvtTimer tries again until it is, or until somebody wants it dark. */
static ULONG BlLight(BL_CTX *c)
{
    ULONG e = KtzLight(c, 3);
    if (c->WantLit && !c->Stopping) (VOID)WdfTimerStart(c->Timer, WDF_REL_TIMEOUT_IN_MS(BL_RETRY_MS));
    return e;
}

static ULONG BlDark(BL_CTX *c)
{
    ULONG e;
    if (!(c->State & PIPABL_ST_SE_READY)) return BL_E_NOTREADY;
    if (!(c->State & PIPABL_ST_WRITES)) return BL_E_DENIED;
    c->WantLit = FALSE;
    c->State |= PIPABL_ST_BLANKED;                            /* first: a write that went out but came back as an error is dark too */
    e = KtzSetEnable(c, FALSE);
    if (!e) c->State &= ~PIPABL_ST_BL_EN;
    return e;
}

/* SE init: qcom-geni-se.c geni_se_init()/io_init()/io_set_mode()/select_fifo_mode() + i2c conf; FIFO only */
static ULONG BlSeInit(BL_CTX *c, WDFKEY Key)
{
    PUCHAR se = c->Se;
    ULONG fw = Rd(se, GENI_FW_REVISION_RO), ifd = Rd(se, GENI_IF_DISABLE_RO), hw0 = Rd(se, SE_HW_PARAM_0);
    ULONG depth = (hw0 >> 16) & 0x3F, div, th, tl, tc;

    Put(Key, L"Bl_SeFwRev", fw);
    Put(Key, L"Bl_SeIfDis", ifd);
    Put(Key, L"Bl_SeHwP0", hw0);
    Put(Key, L"Bl_SeStatus", Rd(se, SE_GENI_STATUS));
    Put(Key, L"Bl_SeClkSel_before", Rd(se, SE_GENI_CLK_SEL));
    Put(Key, L"Bl_SeMClk_before", Rd(se, GENI_SER_M_CLK_CFG));
    Put(Key, L"Bl_SeScl_before", Rd(se, SE_I2C_SCL_COUNTERS));
    Put(Key, L"Bl_SeDmaEn_before", Rd(se, SE_GENI_DMA_MODE_EN));
    if (((fw >> 8) & 0xFF) != GENI_SE_I2C) return BL_E_PROTO;   /* geni-se.h:180, enum :33-41 */
    c->State |= PIPABL_ST_SE_I2C;
    if (ifd & 1) return BL_E_IFDIS;                             /* FIFO_IF_DISABLE: GSI-only SE */
    if (c->Mode < 1) return 0;
    if (!BlPickSource(c, Key)) return BL_E_SRCCLK;
    if (depth == 0) depth = 16;

    if (Rd(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) GeniCancel(c);
    Wr(se, SE_GSI_EVENT_EN, 0);
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFUL);
    Wr(se, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFUL);
    Wr(se, SE_DMA_TX_IRQ_CLR, 0xFFFFFFFFUL);
    Wr(se, SE_DMA_RX_IRQ_CLR, 0xFFFFFFFFUL);
    Wr(se, SE_GENI_CGC_CTRL, Rd(se, SE_GENI_CGC_CTRL) | 0x7F);          /* DEFAULT_CGC_EN */
    Wr(se, SE_DMA_GENERAL_CFG, Rd(se, SE_DMA_GENERAL_CFG) | 0xF);       /* AHB/DMA CGC on */
    Wr(se, GENI_OUTPUT_CTRL, 0x7F);
    Wr(se, GENI_FORCE_DEFAULT_REG, 1);
    Wr(se, SE_IRQ_EN, Rd(se, SE_IRQ_EN) | 0xF);                         /* GIC line itself is never enabled (no Interrupt in _CRS) */
    Wr(se, SE_GENI_DMA_MODE_EN, Rd(se, SE_GENI_DMA_MODE_EN) & ~1UL);    /* FIFO mode */
    Wr(se, SE_GENI_RX_WATERMARK_REG, depth - 1);
    Wr(se, SE_GENI_RX_RFR_WM_REG, depth);
    Wr(se, SE_GENI_M_IRQ_EN, Rd(se, SE_GENI_M_IRQ_EN) | M_IRQ_EN_VAL);
    Wr(se, SE_GENI_TX_WATERMARK_REG, 0);                                /* polling: no TX watermark IRQ */
    /* geni_se_config_packing(se, 8, 4, msb_to_lsb=true, tx, rx) = 0x7F8FE / 0xFFEFE, BYTE_GRAN 0 (qcom-geni-se.c:539-585) */
    Wr(se, SE_GENI_TX_PACKING_CFG0, 0x7F8FEUL);
    Wr(se, SE_GENI_TX_PACKING_CFG1, 0xFFEFEUL);
    Wr(se, SE_GENI_RX_PACKING_CFG0, 0x7F8FEUL);
    Wr(se, SE_GENI_RX_PACKING_CFG1, 0xFFEFEUL);
    Wr(se, SE_GENI_BYTE_GRAN, 0);

    /* SCL tables i2c-qcom-geni.c:191-203 {clk_div, t_high, t_low, t_cycle} */
    if (c->SrcHz == 19200000UL) {
        if (c->BusKHz >= 400) { div = 2; th = 5;  tl = 11; tc = 22; }
        else                  { div = 7; th = 10; tl = 12; tc = 26; }
    } else {                                                            /* 32 MHz */
        if (c->BusKHz >= 400) { div = 4;  th = 3; tl = 9;  tc = 19; }
        else                  { div = 12; th = 9; tl = 10; tc = 26; }
    }
    c->SclHz = c->SrcHz / (div * tc);
    Wr(se, SE_GENI_CLK_SEL, c->ClkSel & 7);
    Wr(se, GENI_SER_M_CLK_CFG, (div << 4) | 1);                         /* CLK_DIV_SHFT 4 | SER_CLK_EN */
    Wr(se, SE_I2C_SCL_COUNTERS, (th << 20) | (tl << 10) | tc);
    c->SerClk = Rd(se, GENI_SER_M_CLK_CFG);
    c->SclCnt = Rd(se, SE_I2C_SCL_COUNTERS);
    Put(Key, L"Bl_SclHz", c->SclHz);
    Put(Key, L"Bl_SeMClk", Rd(se, GENI_SER_M_CLK_CFG));
    Put(Key, L"Bl_SeScl", Rd(se, SE_I2C_SCL_COUNTERS));
    c->State |= PIPABL_ST_SE_READY;
    return 0;
}

/* ------------------------------------------------------------------ PnP */
NTSTATUS BlEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Trans)
{
    BL_CTX *c = BlCtx(Device);
    WDFKEY key = NULL;
    ULONG i, n, e;
    UNREFERENCED_PARAMETER(Raw);

    c->Stopping = FALSE;  c->WantLit = FALSE;  c->Fresh = TRUE;  c->DispLast = 0xFFFFFFFFUL;
    (VOID)WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key);
    c->Mode       = Get(key, L"BlMode", 1);
    c->BusKHz     = Get(key, L"BusKHz", 100);
    c->MinLevel   = Get(key, L"MinLevel", 200);
    c->BootLevel  = Get(key, L"BootLevel", 0xFFFFFFFFUL);
    c->Blink      = Get(key, L"BlinkTest", 0);
    c->DispOffCtl = Get(key, L"DispOffCtl", 0);
    c->SliderCtl  = Get(key, L"SliderCtl", 0);
    c->PinMux     = Get(key, L"PinMux", 1);
    c->MaxLevel   = Get(key, L"MaxLevel", 1228);
    if (c->MaxLevel < 1 || c->MaxLevel > PIPABL_MAX_LEVEL) c->MaxLevel = 1228;   /* invalid -> default (60 % of 2047) */
    if (c->MinLevel > c->MaxLevel) c->MinLevel = c->MaxLevel;
    Put(key, L"Bl_Ver", BL_VER);
    Put(key, L"Bl_Ms", (ULONG)(KeQueryInterruptTime() / 10000));
    Put(key, L"Bl_Err", 0xFFFF);                                        /* overwritten below; 0xFFFF = crashed midway */

    n = WdfCmResourceListGetCount(Trans);
    for (i = 0; i < n; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(Trans, i);
        if (d != NULL && d->Type == CmResourceTypeMemory && (ULONGLONG)d->u.Memory.Start.QuadPart == PA_SE11 && c->Se == NULL)
            c->Se = (PUCHAR)MmMapIoSpaceEx(d->u.Memory.Start, 0x4000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    c->G52 = MapPage(PA_GCC_P52);   c->G18 = MapPage(PA_GCC_P18);   c->G23 = MapPage(PA_GCC_P23);
    c->Qup = MapPage(PA_QUP1_WRAP);
    c->P60 = MapPage(TLMM_PIN(PA_TLMM_SOUTH, 60));  c->P61 = MapPage(TLMM_PIN(PA_TLMM_SOUTH, 61));
    c->P130 = MapPage(TLMM_PIN(PA_TLMM_SOUTH, 130)); c->P131 = MapPage(TLMM_PIN(PA_TLMM_SOUTH, 131));
    c->P139 = MapPage(TLMM_PIN(PA_TLMM_WEST, 139));
    Put(key, L"Bl_Mapped", (c->Se ? 1UL : 0) | (c->G52 ? 2UL : 0) | (c->G18 ? 4UL : 0) | (c->G23 ? 8UL : 0) |
                           (c->Qup ? 0x10UL : 0) | (c->P60 && c->P61 ? 0x20UL : 0) | (c->P130 && c->P131 && c->P139 ? 0x40UL : 0));
    if (!(c->Se && c->G52 && c->G18 && c->G23 && c->Qup && c->P60 && c->P61 && c->P130 && c->P131 && c->P139)) {
        Put(key, L"Bl_Err", 0xE0);
        goto out;
    }
    c->State |= PIPABL_ST_MAPPED;

    /* R0: read-only snapshot */
    Put(key, L"Bl_Vote_before", Rd(c->G52, GCC_VOTE));
    Put(key, L"Bl_CbMahb", Rd(c->G18, CBCR_M_AHB));  Put(key, L"Bl_CbSahb", Rd(c->G18, CBCR_S_AHB));
    Put(key, L"Bl_CbS3_before", Rd(c->G18, CBCR_S3));
    Put(key, L"Bl_CbCore_before", Rd(c->G23, CBCR_CORE));  Put(key, L"Bl_CbCore2x_before", Rd(c->G23, CBCR_CORE2X));
    BlPins(c, key);

    if (c->Mode >= 1) {
        if (!BlClocksOn(c)) { Put(key, L"Bl_Err", BL_E_CLOCK); goto out; }
    } else if (!BlClocksAreOn(c)) {
        Put(key, L"Bl_Err", 0);                                         /* mode 0 and SE unclocked: stop safely */
        goto out;
    }
    c->State |= PIPABL_ST_CLOCKS;
    Put(key, L"Bl_Vote", Rd(c->G52, GCC_VOTE));
    Put(key, L"Bl_CbS3", Rd(c->G18, CBCR_S3));
    Put(key, L"Bl_QupHwVer", Rd(c->Qup, 0x4));                          /* QUPV3_HW_VER_REG */

    e = BlSeInit(c, key);
    if (e || !(c->State & PIPABL_ST_SE_READY)) { Put(key, L"Bl_Err", e); goto out; }
    if (c->Mode >= 2) c->State |= PIPABL_ST_WRITES;

    /* R1: chip probe + full register dump (FLAG 0x0F read clears its latched bits -- harmless, informative) */
    {
        static const PCWSTR rn[KTZ_REG_LAST + 1] = {
            L"Ktz_00", L"Ktz_01", L"Ktz_02", L"Ktz_03", L"Ktz_04", L"Ktz_05", L"Ktz_06", L"Ktz_07",
            L"Ktz_08", L"Ktz_09", L"Ktz_0A", L"Ktz_0B", L"Ktz_0C", L"Ktz_0D", L"Ktz_0E", L"Ktz_0F",
            L"Ktz_10", L"Ktz_11", L"Ktz_12", L"Ktz_13", L"Ktz_14", L"Ktz_15" };
        UCHAR v = 0;
        for (i = 1; i <= KTZ_REG_LAST; i++) {
            e = KtzRead(c, (UCHAR)i, &v);
            Put(key, rn[i], e ? (0xE000UL | e) : (ULONG)v);
            if (i == KTZ_DEVICE_ID) {
                if (e) { Put(key, L"Bl_Err", e); goto out; }            /* first NACK -> stop, no write attempts */
                if (((v >> 3) & 7) == 4) c->State |= PIPABL_ST_CHIP_OK;  /* Table 6: bits 5:3 = 100b */
            }
        }
        if (!KtzRead(c, KTZ_BL_EN, &v) && v == KTZ_LIT) c->State |= PIPABL_ST_BL_EN;
        (VOID)KtzGetLevel(c, &c->SavedLevel);
        Put(key, L"Bl_LevelBoot", c->SavedLevel);
    }
    Put(key, L"Bl_Err", (c->State & PIPABL_ST_CHIP_OK) ? 0 : 0xC1);

out:
    Put(key, L"Bl_State", c->State);
    Put(key, L"Bl_Xfers", c->Xfers);
    Put(key, L"Bl_Errs", c->Errs);
    Put(key, L"Bl_LastErr", c->LastErr);
    if (key) WdfRegistryClose(key);
    return STATUS_SUCCESS;                                              /* always start: IOCTL GET_INFO reports state */
}

/* ------------------------------------------------------------------ brightness slider of Windows */
/* Runs at the sender's IRQL, up to DISPATCH_LEVEL, in the sender's thread: only takes note.  Anything a kernel driver may send
 * under this name comes here, so both arguments are looked at whole, before they are cut to 32 bits. */
VOID BlSliderCb(PVOID Context, PVOID Argument1, PVOID Argument2)
{
    BL_CTX *c = (BL_CTX *)Context;
    ULONG_PTR lv = (ULONG_PTR)Argument1;
    LONG first;
    if (c == NULL) return;
    first = !InterlockedExchange(&c->SliderSeen, 1);
    if ((ULONG_PTR)Argument2 != BL_SLIDER_KIND || lv < BL_SLIDER_MIN || lv > BL_SLIDER_MAX) {
        InterlockedIncrement(&c->SliderBad);
        if (first) WdfWorkItemEnqueue(c->SliderWork);           /* only to write down that somebody sends */
        return;
    }
    InterlockedExchange(&c->SliderWant, (LONG)lv);              /* a newer value replaces one not written yet */
    WdfWorkItemEnqueue(c->SliderWork);
}

static ULONG BlSliderLevel(const BL_CTX *c, ULONG Want)         /* 8..2047 -> MinLevel..MaxLevel; Min <= Max since PrepareHardware */
{
    ULONG lo = (c->MinLevel < BL_SLIDER_MIN) ? BL_SLIDER_MIN : c->MinLevel;         /* level 0 is dark: never from the slider */
    if (lo > c->MaxLevel) lo = c->MaxLevel;
    return lo + (Want - BL_SLIDER_MIN) * (c->MaxLevel - lo) / (BL_SLIDER_MAX - BL_SLIDER_MIN);
}

VOID BlEvtSliderWork(WDFWORKITEM Item)                          /* PASSIVE_LEVEL */
{
    BL_CTX *c = BlCtx((WDFDEVICE)WdfWorkItemGetParentObject(Item));
    ULONG want, lv, e, n;
    BOOLEAN save;
    UCHAR v;
    want = (ULONG)InterlockedExchange(&c->SliderWant, 0);
    if (want == 0) {                                            /* no value to write: no hardware */
        if (!c->SeenSaved) { c->SeenSaved = TRUE; BlSaveCounters(c); }
        return;
    }
    WdfWaitLockAcquire(c->Lock, NULL);
    lv = BlSliderLevel(c, want);
    e = KtzReadEnable(c, &v);                                   /* a chip that lost its set-up gets no write */
    if (!e) e = KtzSetLevel(c, lv);                             /* dark stays dark: 0x08 is not touched, "display on" uses this level */
    if (e) c->SliderErr++; else c->SliderLast = lv;
    n = e ? c->SliderErr : c->SliderN + 1;
    c->SliderN++;
    save = (n & (n - 1)) == 0;                                  /* change or error 1, 2, 4, 8...: neither a moving slider nor a dead bus may flood the registry */
    c->SeenSaved |= save;
    WdfWaitLockRelease(c->Lock);
    if (save) BlSaveCounters(c);
}

static NTSTATUS BlSliderStart(BL_CTX *c)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    NTSTATUS st;
    RtlInitUnicodeString(&name, L"\\Callback\\PipaDisplayPower");
    /* ExCreateCallback closes its handle: without OBJ_PERMANENT the object loses its name at once and the GPU driver, which comes later,
     * would make another one.  So it stays until the power off, as the GPU driver's own does; only our reference goes back. */
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    st = ExCreateCallback(&c->SliderObj, &oa, TRUE, TRUE);      /* whoever comes first creates it, the other one opens it */
    if (!NT_SUCCESS(st)) { c->SliderObj = NULL; return st; }
    c->SliderHandle = ExRegisterCallback(c->SliderObj, BlSliderCb, c);
    if (c->SliderHandle == NULL) { ObDereferenceObject(c->SliderObj); c->SliderObj = NULL; return STATUS_INSUFFICIENT_RESOURCES; }
    return STATUS_SUCCESS;
}

static VOID BlSliderStop(BL_CTX *c)                             /* without c->Lock: waits for the callback, then for the work item */
{
    if (c->SliderObj == NULL) return;
    ExUnregisterCallback(c->SliderHandle);
    WdfWorkItemFlush(c->SliderWork);
    ObDereferenceObject(c->SliderObj);
    c->SliderHandle = NULL;  c->SliderObj = NULL;
}

NTSTATUS BlEvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Trans)
{
    BL_CTX *c = BlCtx(Device);
    PVOID h;
    ULONG e;
    WDFKEY key = NULL;
    UNREFERENCED_PARAMETER(Trans);
    /* Stop the display callback, the timer and the slider first (outside c->Lock: all take it, stopping may wait for them), then under
     * the lock re-enable the backlight while the mappings are still alive, and only then drop State and unmap. */
    WdfWaitLockAcquire(c->Lock, NULL);
    h = c->PwrHandle; c->PwrHandle = NULL; c->Stopping = TRUE;
    WdfWaitLockRelease(c->Lock);
    if (h) (VOID)PoUnregisterPowerSettingCallback(h);
    (VOID)WdfTimerStop(c->Timer, TRUE);
    BlSliderStop(c);
    WdfWaitLockAcquire(c->Lock, NULL);
    if (c->State & PIPABL_ST_BLANKED) {                                 /* never leave the panel dark on driver stop: 10 tries */
        e = KtzLight(c, 10);
        if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key))) {
            Put(key, L"Bl_StopLit", e ? (0xE000UL | e) : 1);
            WdfRegistryClose(key);
        }
    }
    c->State = 0;
    Unmap(&c->Se, 0x4000);
    Unmap(&c->G52, PAGE_SIZE); Unmap(&c->G18, PAGE_SIZE); Unmap(&c->G23, PAGE_SIZE); Unmap(&c->Qup, PAGE_SIZE);
    Unmap(&c->P60, PAGE_SIZE); Unmap(&c->P61, PAGE_SIZE); Unmap(&c->P130, PAGE_SIZE); Unmap(&c->P131, PAGE_SIZE);
    Unmap(&c->P139, PAGE_SIZE);
    WdfWaitLockRelease(c->Lock);
    return STATUS_SUCCESS;
}

NTSTATUS BlEvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    /* First start (D3Final): PrepareHardware already did everything.  Return from Sx/D3: GCC votes and SE config may
     * have been lost [guess: depends on whether the SoC really power-collapsed CX]; KTZ8866 keeps its registers
     * because HWEN stays high.  Re-run clocks + SE init, no chip writes. */
    BL_CTX *c = BlCtx(Device);
    if (PreviousState != WdfPowerDeviceD3Final && (c->State & PIPABL_ST_SE_READY)) {
        WdfWaitLockAcquire(c->Lock, NULL);
        (VOID)BlSeAgain(c);
        WdfWaitLockRelease(c->Lock);
    }
    return STATUS_SUCCESS;
}

static VOID BlDispCounters(BL_CTX *c, WDFKEY Key)
{
    Put(Key, L"Bl_DispOffN", c->OffN);
    Put(Key, L"Bl_DispOnN", c->OnN);
    Put(Key, L"Bl_DispErrN", c->DispErr);
    Put(Key, L"Bl_DispLast", c->DispLast);                              /* 0 off, 1 on, 2 dimmed, 0xFFFFFFFF nothing yet */
    Put(Key, L"Bl_DarkMaxMs", c->DarkMaxMs);
    Put(Key, L"Bl_LightLate", c->LightLate);
    Put(Key, L"Bl_SeAgain", c->SeAgain);
    Put(Key, L"Bl_SliderSeen", (ULONG)c->SliderSeen);
    Put(Key, L"Bl_SliderN", c->SliderN);
    Put(Key, L"Bl_SliderBadN", (ULONG)c->SliderBad);
    Put(Key, L"Bl_SliderErrN", c->SliderErr);
    Put(Key, L"Bl_SliderLast", c->SliderLast);
    Put(Key, L"Bl_LastErr", c->LastErr);
}

static VOID BlSaveCounters(BL_CTX *c)
{
    WDFKEY key = NULL;
    if (NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        BlDispCounters(c, key);
        WdfRegistryClose(key);
    }
}

VOID BlEvtTimer(WDFTIMER Timer)                                         /* PASSIVE_LEVEL; one shot, BlLight starts it again */
{
    BL_CTX *c = BlCtx((WDFDEVICE)WdfTimerGetParentObject(Timer));
    BOOLEAN lit = FALSE;
    WdfWaitLockAcquire(c->Lock, NULL);
    if (c->WantLit && !c->Stopping && !BlLight(c)) { c->LightLate++; lit = TRUE; }
    WdfWaitLockRelease(c->Lock);
    if (lit) BlSaveCounters(c);
}

NTSTATUS BlDisplayStateCb(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context)
{
    BL_CTX *c = (BL_CTX *)Context;
    ULONG st;
    UNREFERENCED_PARAMETER(SettingGuid);
    if (Value == NULL || ValueLength < sizeof(ULONG) || c == NULL) return STATUS_SUCCESS;
    st = *(ULONG *)Value;                                               /* 0 off, 1 on, 2 dimmed */
    WdfWaitLockAcquire(c->Lock, NULL);
    c->DispLast = st;
    if (st == 0 && (!(c->State & PIPABL_ST_BLANKED) || c->WantLit)) {   /* WantLit: the last "on" was not proved, it may be lit */
        if (BlDark(c)) c->DispErr++; else { c->OffN++; c->DarkAt = KeQueryInterruptTime(); }
    } else if (st != 0 && (c->State & PIPABL_ST_BLANKED)) {
        if (BlLight(c)) c->DispErr++;
        else {
            c->OnN++;
            if (c->DarkAt && KeQueryInterruptTime() - c->DarkAt > c->DarkMaxMs * 10000ULL) c->DarkMaxMs = (ULONG)((KeQueryInterruptTime() - c->DarkAt) / 10000);
        }
        c->DarkAt = 0;
    }
    WdfWaitLockRelease(c->Lock);
    BlSaveCounters(c);
    return STATUS_SUCCESS;
}

/* First = the start of the driver: BootLevel and the blink test.  Otherwise the hardware was given back and handed out again (PnP
 * rebalance): the chip kept its level, only the light is looked at and the listeners are registered again. */
static NTSTATUS BlBegin(WDFDEVICE Device, BOOLEAN First)
{
    BL_CTX *c = BlCtx(Device);
    WDFKEY key = NULL;
    ULONG lv = 0, e = 0, k;

    c->Fresh = FALSE;
    if (!(c->State & PIPABL_ST_WRITES) || !(c->State & PIPABL_ST_CHIP_OK)) return STATUS_SUCCESS;
    (VOID)WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key);
    WdfWaitLockAcquire(c->Lock, NULL);
    if (!(c->State & PIPABL_ST_BL_EN)) {                                /* found dark (an earlier stop that could not light it) */
        e = BlLight(c);
        Put(key, L"Bl_StartLit", e ? (0xE000UL | e) : 1);
    }
    if (First && !e && c->BootLevel <= PIPABL_MAX_LEVEL) {
        lv = (c->BootLevel < c->MinLevel) ? c->MinLevel : c->BootLevel;
        e = KtzSetLevel(c, lv);
        Put(key, L"Bl_BootSet", e ? (0xE000UL | e) : lv);
    }
    if (First && c->Blink && !e) {                                      /* visible proof: two dips of ~1 s */
        ULONG base = c->Level, dip = (base > c->MinLevel + 400) ? base - 400 : base + 400;
        if (dip > c->MaxLevel) dip = c->MaxLevel;
        for (k = 0; k < 2 && !e; k++) {
            e = KtzSetLevel(c, dip);   if (!e) SleepMs(900);            /* BL_CFG2 ramp 256 ms (UEFI 0xCD) */
            if (!e) e = KtzSetLevel(c, base); if (!e) SleepMs(700);
        }
        Put(key, L"Bl_Blink", e ? (0xE000UL | e) : dip);
    }
    if (!KtzGetLevel(c, &lv)) Put(key, L"Bl_LevelNow", lv);
    BlDispCounters(c, key);                                             /* also when DispOffCtl is 0: no old numbers */
    WdfWaitLockRelease(c->Lock);

    if (c->DispOffCtl) {                                                /* Windows calls back with the present state at once */
        NTSTATUS s = PoRegisterPowerSettingCallback(WdfDeviceWdmGetDeviceObject(Device), &BL_GUID_CONSOLE_DISPLAY_STATE,
                                                    BlDisplayStateCb, c, &c->PwrHandle);
        if (NT_SUCCESS(s)) {
            WdfWaitLockAcquire(c->Lock, NULL);                          /* the callback may be changing State right now */
            c->State |= PIPABL_ST_DISPCTL;
            WdfWaitLockRelease(c->Lock);
        }
        Put(key, L"Bl_DispReg", (ULONG)s);
    }
    if (c->SliderCtl == 1) {                                            /* after BootLevel: a slider value is newer */
        NTSTATUS s = BlSliderStart(c);
        if (NT_SUCCESS(s)) {
            WdfWaitLockAcquire(c->Lock, NULL);
            c->State |= PIPABL_ST_SLIDER;
            WdfWaitLockRelease(c->Lock);
        }
        Put(key, L"Bl_SliderReg", (ULONG)s);
    }
    Put(key, L"Bl_State", c->State);
    Put(key, L"Bl_Xfers", c->Xfers);
    Put(key, L"Bl_Errs", c->Errs);
    Put(key, L"Bl_LastErr", c->LastErr);
    if (key) WdfRegistryClose(key);
    return STATUS_SUCCESS;
}

NTSTATUS BlEvtSelfManagedIoInit(WDFDEVICE Device) { return BlBegin(Device, TRUE); }                  /* once in the life of the device */

NTSTATUS BlEvtSelfManagedIoSuspend(WDFDEVICE Device)                    /* nothing to do: the framework calls Restart only after Suspend */
{
    UNREFERENCED_PARAMETER(Device);
    return STATUS_SUCCESS;
}

NTSTATUS BlEvtSelfManagedIoRestart(WDFDEVICE Device)                    /* every return to D0; after standby the listeners are still there */
{
    return BlCtx(Device)->Fresh ? BlBegin(Device, FALSE) : STATUS_SUCCESS;
}

VOID BlEvtSelfManagedIoCleanup(WDFDEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);                                     /* display callback + un-blank: BlEvtReleaseHardware */
}

/* ------------------------------------------------------------------ IOCTL */
static VOID FillInfo(BL_CTX *c, PIPABL_INFO *o)
{
    ULONG i;
    UCHAR v;
    ULONG ok = 0;
    RtlZeroMemory(o, sizeof(*o));
    if (c->State & PIPABL_ST_SE_READY) {
        for (i = 1; i <= KTZ_REG_LAST; i++) { v = 0; if (!KtzRead(c, (UCHAR)i, &v)) { o->Regs[i] = v; ok |= 1UL << i; } }
        /* only what was really read: a failed read must not become level 0, "display on" writes Level back */
        if ((ok & 0x30) == 0x30) c->Level = ((ULONG)o->Regs[KTZ_BRT_MSB] << 3) | (o->Regs[KTZ_BRT_LSB] & 7);
        if (ok & (1UL << KTZ_BL_EN)) {
            if (o->Regs[KTZ_BL_EN] == KTZ_LIT) c->State |= PIPABL_ST_BL_EN; else c->State &= ~PIPABL_ST_BL_EN;
        }
    }
    o->Version = BL_VER;   o->State = c->State;   o->Level = c->Level;   o->MaxLevel = c->MaxLevel;
    o->MinLevel = c->MinLevel;   o->LastError = c->LastErr;   o->Xfers = c->Xfers;   o->Errors = c->Errs;
    o->SclHz = c->SclHz;
}

VOID BlEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutLen, size_t InLen, ULONG Code)
{
    BL_CTX *c = BlCtx(WdfIoQueueGetDevice(Queue));
    NTSTATUS st = STATUS_SUCCESS;
    size_t info = 0;
    PVOID in = NULL, out = NULL;
    ULONG e = 0;

    UNREFERENCED_PARAMETER(InLen);
    WdfWaitLockAcquire(c->Lock, NULL);
    switch (Code) {
    case IOCTL_PIPABL_GET_INFO:
        st = WdfRequestRetrieveOutputBuffer(Request, sizeof(PIPABL_INFO), &out, NULL);
        if (NT_SUCCESS(st)) { FillInfo(c, (PIPABL_INFO *)out); info = sizeof(PIPABL_INFO); }
        break;
    case IOCTL_PIPABL_SET_LEVEL: {
        PIPABL_SET *s;
        st = WdfRequestRetrieveInputBuffer(Request, sizeof(PIPABL_SET), &in, NULL);
        if (!NT_SUCCESS(st)) break;
        s = (PIPABL_SET *)in;
        if (s->Level > PIPABL_MAX_LEVEL) { st = STATUS_INVALID_PARAMETER; break; }
        if (s->Level > c->MaxLevel) s->Level = c->MaxLevel;              /* clamp (also what BootLevel persists) */
        if (s->Level < c->MinLevel && !(s->Flags & PIPABL_SETF_BELOWMIN)) { st = STATUS_INVALID_PARAMETER; break; }
        e = KtzSetLevel(c, s->Level);
        if (!e && s->Level > 0 && !(c->State & PIPABL_ST_BL_EN) && c->DispLast != 0) e = BlLight(c);      /* dark stays dark while Windows has the display off */
        if (e) { st = (e == BL_E_DENIED) ? STATUS_ACCESS_DENIED : STATUS_IO_DEVICE_ERROR; break; }
        if (s->Flags & PIPABL_SETF_PERSIST) {
            WDFKEY key = NULL;
            if (NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                                    WDF_NO_OBJECT_ATTRIBUTES, &key))) {
                Put(key, L"BootLevel", s->Level);
                WdfRegistryClose(key);
            }
        }
        if (OutLen >= sizeof(PIPABL_INFO) && NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, sizeof(PIPABL_INFO), &out, NULL))) {
            FillInfo(c, (PIPABL_INFO *)out); info = sizeof(PIPABL_INFO);
        }
        break;
    }
    case IOCTL_PIPABL_READ_REG: {
        UCHAR v = 0;
        st = WdfRequestRetrieveInputBuffer(Request, sizeof(ULONG), &in, NULL);
        if (NT_SUCCESS(st)) st = WdfRequestRetrieveOutputBuffer(Request, sizeof(ULONG), &out, NULL);
        if (!NT_SUCCESS(st)) break;
        if (*(ULONG *)in > KTZ_REG_LAST) { st = STATUS_INVALID_PARAMETER; break; }
        e = KtzRead(c, (UCHAR)*(ULONG *)in, &v);
        if (e) { st = STATUS_IO_DEVICE_ERROR; break; }
        *(ULONG *)out = v; info = sizeof(ULONG);
        break;
    }
    case IOCTL_PIPABL_SET_POWER:
        st = WdfRequestRetrieveInputBuffer(Request, sizeof(ULONG), &in, NULL);
        if (!NT_SUCCESS(st)) break;
        e = *(ULONG *)in ? BlLight(c) : BlDark(c);                       /* dark: the next "display on" or a driver stop lights it too */
        if (e) st = (e == BL_E_DENIED) ? STATUS_ACCESS_DENIED : STATUS_IO_DEVICE_ERROR;
        break;
    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }
    WdfWaitLockRelease(c->Lock);
    WdfRequestCompleteWithInformation(Request, st, info);
}

NTSTATUS BlEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_QUEUE_CONFIG qc;
    WDFDEVICE dev;
    BL_CTX *c;
    NTSTATUS st;
    DECLARE_CONST_UNICODE_STRING(link, L"\\DosDevices\\PipaBacklight");
    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware   = BlEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware   = BlEvtReleaseHardware;
    pnp.EvtDeviceSelfManagedIoInit = BlEvtSelfManagedIoInit;
    pnp.EvtDeviceSelfManagedIoSuspend = BlEvtSelfManagedIoSuspend;
    pnp.EvtDeviceSelfManagedIoRestart = BlEvtSelfManagedIoRestart;
    pnp.EvtDeviceD0Entry           = BlEvtD0Entry;
    pnp.EvtDeviceSelfManagedIoCleanup = BlEvtSelfManagedIoCleanup;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);
    WdfDeviceInitSetDeviceType(DeviceInit, PIPABL_DEVTYPE);
    /* No WdfDeviceAssignS0IdleSettings: the device never idles -> no PoFx registration -> PEP never involved. */

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, BL_CTX);
    attr.ExecutionLevel = WdfExecutionLevelPassive;     /* WDFWAITLOCK + KeDelayExecutionThread + registry need PASSIVE_LEVEL; queue inherits */
    st = WdfDeviceCreate(&DeviceInit, &attr, &dev);
    if (!NT_SUCCESS(st)) return st;
    c = BlCtx(dev);
    c->Device = dev;
    st = WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &c->Lock);
    if (!NT_SUCCESS(st)) return st;

    {
        WDF_TIMER_CONFIG tc;
        WDF_OBJECT_ATTRIBUTES ta;
        WDF_TIMER_CONFIG_INIT(&tc, BlEvtTimer);
        tc.AutomaticSerialization = FALSE;                  /* required with a passive-level callback; c->Lock serialises */
        WDF_OBJECT_ATTRIBUTES_INIT(&ta);
        ta.ParentObject = dev;
        ta.ExecutionLevel = WdfExecutionLevelPassive;
        st = WdfTimerCreate(&tc, &ta, &c->Timer);
        if (!NT_SUCCESS(st)) return st;
    }
    {
        WDF_WORKITEM_CONFIG wc;
        WDF_OBJECT_ATTRIBUTES wa;
        WDF_WORKITEM_CONFIG_INIT(&wc, BlEvtSliderWork);
        wc.AutomaticSerialization = FALSE;                  /* c->Lock serialises */
        WDF_OBJECT_ATTRIBUTES_INIT(&wa);
        wa.ParentObject = dev;
        st = WdfWorkItemCreate(&wc, &wa, &c->SliderWork);
        if (!NT_SUCCESS(st)) return st;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchSequential);
    qc.EvtIoDeviceControl = BlEvtIoDeviceControl;
    qc.PowerManaged = WdfFalse;
    {
        WDF_OBJECT_ATTRIBUTES qa;
        WDF_OBJECT_ATTRIBUTES_INIT(&qa);
        qa.ExecutionLevel = WdfExecutionLevelPassive;   /* EvtIoDeviceControl takes a WDFWAITLOCK: never at DISPATCH_LEVEL */
        st = WdfIoQueueCreate(dev, &qc, &qa, NULL);
    }
    if (!NT_SUCCESS(st)) return st;

    st = WdfDeviceCreateSymbolicLink(dev, &link);
    if (!NT_SUCCESS(st)) return st;
    (VOID)WdfDeviceCreateDeviceInterface(dev, &GUID_DEVINTERFACE_PIPABL, NULL);
    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, BlEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
