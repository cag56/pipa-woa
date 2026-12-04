/******************************Module*Header*******************************\
* Module Name: pipadod.hxx
*
* pipadod additions to the KMDOD sample for Xiaomi Pad 6 (pipa, SM8250):
* registry config and log, panel timings, scaling, VSync timer, stats.
*
* Fork of microsoft/Windows-driver-samples video/KMDOD (MS-PL, see LICENSE-MS-PL.txt).
\**************************************************************************/
#ifndef _PIPADOD_HXX_
#define _PIPADOD_HXX_

#define PIPADOD_VERSION           0x00000100   // 0.1.0, written to Parameters\DrvVer

// Panel (DSI dual, DSC) as UEFI GOP leaves it: native portrait 1800x2880 BGRA8888.
#define PIPA_PANEL_W              1800
#define PIPA_PANEL_H              2880
#define PIPA_HTOTAL               1948         // 1800 + 100 FP + 46 BP + 2 SW
#define PIPA_VTOTAL               3122         // 2880 + 26 FP + 214 BP + 2 SW
#define PIPA_FB_MIN_BYTES         (PIPA_PANEL_W * 4u * PIPA_PANEL_H)

// Stage = cumulative feature level, Services\pipadod\Parameters\Stage (DWORD):
//   1  D1: stock KMDOD behaviour (POST mode only, VSyncFreq NOTSPECIFIED) + registry log
//   2  + EDID (60 Hz DTD, 148x237 mm), target mode 60/1, VSync timer, synchronous present, rotations 0/90/180/270
//   3  + target mode 120/1 (refresh switch in Settings)
//   4  + source modes 1200x1920 (x1.5) and 900x1440 (x2), NEON scaling in PresentDisplayOnly
#define PIPA_STAGE_MAX            4

typedef struct _PIPADOD_CONFIG
{
    ULONG Stage;        // 1..4, default 1
    ULONG ManualFb;     // 1 = if POST ownership is not given, drive the _CRS memory as 1800x2880 (D2); default 0
    ULONG PreferHz;     // preferred target mode, 60 or 120; default 60
    ULONG VSyncTimer;   // 1 = report DXGK_INTERRUPT_DISPLAYONLY_VSYNC from a high-resolution timer; default 1
    ULONG SyncPresent;  // 1 = always synchronous present; default 0 in stage 1 (stock alternation), 1 in stage >= 2
    ULONG StatsSec;     // statistics flush period in seconds (1..600); default 10 (each flush writes the SYSTEM hive)
    ULONG MdssIrq;      // reserved for the MDSS interrupt plan, ignored by v0.1 (always off)
} PIPADOD_CONFIG;

extern PIPADOD_CONFIG g_PipaCfg;

// Registry log, PASSIVE_LEVEL only. Values go to <service key>\Parameters.
NTSTATUS PipaRegInit(_In_ PUNICODE_STRING pRegistryPath);   // DriverEntry: keep the path, read the config, BootCount++
VOID     PipaRegFree(VOID);
VOID     PipaRegDword(_In_z_ PCWSTR pName, ULONG Value);
VOID     PipaRegDwords(_In_reads_(Count) CONST PCWSTR* pNames, _In_reads_(Count) CONST ULONG* pValues, ULONG Count);

// Statistics (section 6 of the plan). Updated at PASSIVE (present) and DISPATCH (VSync timer).
typedef struct _PIPA_STATS
{
    volatile LONG  PresentCount;     // presents that reached the blit
    volatile LONG  PresentSkipped;   // presents dropped: source not visible / monitor off / FB inactive
    volatile LONG  PresentOverrun;   // presents whose blit took longer than one VSync period
    volatile LONG  VsyncCount;       // VSync interrupts reported to dxgkrnl
    volatile LONG  VsyncLate;        // timer ticks that arrived > 1.5 periods after the previous one
    volatile LONG  VsyncMissed;      // periods lost in those late ticks (frames DWM could not get)
    volatile LONG  VsyncToggles;     // DxgkDdiControlInterrupt calls for DISPLAYONLY_VSYNC
    volatile LONG  WinPresents;      // presents in the current window (Interlocked: async presents run on worker threads)
    volatile LONG  WinUsSum;         // blit time sum in the window, us
    volatile LONG  WinUsMax;         // blit time max in the window, us
    volatile LONG  Flushing;         // 1 while one thread writes the registry (single flusher)
    LONGLONG       WinStartQpc;      // window start (KeQueryPerformanceCounter), flusher only
} PIPA_STATS;

// Scaled blit (pipa_scale.cxx). Src rect in desktop (pSource) coordinates; destination written with the
// path rotation through the stock GetRowStart/GetPitches addressing. ScaleX2 = 3 (x1.5) or 4 (x2).
typedef struct _PIPA_SCALE_JOB
{
    BYTE*        pDst;          // mapped frame buffer
    UINT         DstPitch;      // frame buffer pitch, bytes
    UINT         DstW;          // frame buffer width/height in native (unrotated) orientation
    UINT         DstH;
    D3DKMDT_VIDPN_PRESENT_PATH_ROTATION Rotation;
    CONST BYTE*  pSrc;          // DWM surface (desktop orientation)
    LONG         SrcPitch;
    UINT         SrcW;          // desktop-oriented source size (swapped for 90/270)
    UINT         SrcH;
    UINT         ScaleX2;
    UINT32*      pLines;        // scratch, PIPA_SCALE_LINES rows of PIPA_SCALE_LINE_PX pixels
} PIPA_SCALE_JOB;

#define PIPA_SCALE_LINE_PX        2880   // longest scaled row (landscape)
#define PIPA_SCALE_LINES          4
#define PIPA_SCALE_SCRATCH_BYTES  (PIPA_SCALE_LINE_PX * PIPA_SCALE_LINES * sizeof(UINT32))

VOID PipaScaleRect(_In_ CONST PIPA_SCALE_JOB* pJob, _In_ CONST RECT* pRect);

// Stock blit helpers (bltfuncs.cxx), reused by the scaler for rotated writes.
VOID  GetPitches(_In_ CONST BLT_INFO* pBltInfo, _Out_ LONG* pPixelPitch, _Out_ LONG* pRowPitch);
BYTE* GetRowStart(_In_ CONST BLT_INFO* pBltInfo, CONST RECT* pRect);

// VSync notification through DxgkCbSynchronizeExecution (blthw.cxx, non-paged), IRQL <= DISPATCH_LEVEL.
VOID PipaNotifyVsync(_In_ CONST DXGKRNL_INTERFACE* pDxgkInterface, D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId);

// EDID helpers (bdd_util.cxx, stock code, now declared).
BOOLEAN IsEdidHeaderValid(_In_reads_bytes_(EDID_V1_BLOCK_SIZE) const BYTE* pEdid);
BOOLEAN IsEdidChecksumValid(_In_reads_bytes_(EDID_V1_BLOCK_SIZE) const BYTE* pEdid);

#endif // _PIPADOD_HXX_
