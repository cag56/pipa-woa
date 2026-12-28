// SPDX-License-Identifier: MIT
// Shared-looking lines: WDK/KMDF API boilerplate (WDF types and *_INIT macros, PEP_DPM_* / IOCTL_HID_* case labels from
// pepfx.h / hidport.h) and register names from public Linux headers are kept as-is; all logic is original.
/*
 * probe.c — pipa probe. v12: NT36532 firmware download (idempotent) + polling of touch points from EVENT_BUF. Firmware from C:\\pipa\\fw\\nt36532_tianma.bin.
 * probe.c — pipa probe. v13: NT36532 firmware download + VHF HID touchscreen (resident EVENT_BUF polling thread). Firmware from C:\\pipa\\fw\\nt36532_tianma.bin.
 * v16: VHF unavailable (NOT_SUPPORTED on this image) -> HID miniport on top of hidclass+mshidkmdf (modelled on map220v/nt36523_win).
 *   INF: Class=HIDClass + UpperFilters=mshidkmdf. The default queue catches IOCTL_HID_* (EvtIoInternalDeviceControl);
 *   IOCTL_HID_READ_REPORT is parked in the manual queue ReportQueue, the resident thread completes it with a touch frame.
 *   Descriptor/report format (gRpt/HID_TOUCH_RPT) unchanged. Download (v8-v12) unchanged.
 * v17: download retry + wait for REK (0xA1), not INIT (0xA0). Fix for the intermittent "NF_ok=1 but scan does not start"
 *   (Th_Touch=0): the chip sometimes stuck in RESET_STATE_INIT. Now re-download up to 3 times until REK is reached.
 * v18: smoothness. 10 ms polling actually gave ~15.6 ms (typical Windows timer resolution) -> ~64 Hz with jitter.
 *   Now ExSetTimerResolution(1 ms) for the thread lifetime + 4 ms period (~250 Hz). Rate diagnostics:
 *   Th_Ms (uptime at heartbeat), Th_StartMs (thread start), Th_Frames (how many times EVENT_BUF actually changed = chip frames).
 * v19: ALWAYS download in PrepareHardware (skip on Fw_PreUp=1 removed). Reason: Linux (nt36xxx.c
 *   nvt_ts_suspend) sends HOST_CMD=0x11 (deep sleep) when the screen turns off — the firmware stays in SRAM, FWINFO is valid,
 *   but the chip does not scan (Th_Frames=1). After a reboot from Linux into Windows we saw "FW alive" and did not download -> touch dead.
 *   Linux always re-downloads on resume (nvt_update_firmware) — we do the same. Diagnostics: Prep_Cnt, Prep_Ms.
 * v20: v17 timing RESTORED (10 ms, no ExSetTimerResolution). After v18/v19 (4 ms, 1 ms timer) touch did not
 *   work in 2 boots in a row (Th_Frames 1-2) despite a valid download+REK. Suspicion: too frequent EVENT_BUF polling
 *   over SPI disturbs the chip. Everything else from v19 (always download, diagnostics) stays. Added Th_RdErr (SPI errors in the thread).
 * v21: (1) FIX BSOD WDF_VIOLATION 0x10D/0xD (WDF_POWER_MULTIPLE_PPO) on every shutdown: two power policy owners
 *   in the stack (us + hidclass). As in map220v: WdfDeviceInitSetPowerPolicyOwnership(FALSE).
 *   Because of the BSOD the registry was not flushed to disk -> stale counters, dirty NTFS, broken profile.
 *   (2) Rollback of v19: download only if FW is not alive (re-download over a live FW gave Fw_Rst=0xfe, NF_ok=0).
 *   10 ms polling as in v17. I.e. v21 = v17 + PPO fix + diagnostics.
 * v22: chip health monitor + auto-recovery (like ESD/WDT recovery in Linux nt36xxx.c):
 *   once per ~1 s the thread reads FWINFO (ver+~ver==0xFF); if FW is not alive, or EVENT_BUF[0..5] = 0x77 (FW-handshake ESD)
 *   and 1.5 s without touch, or [0..5] of 0xFD/0xFE for >10 polls in a row (WDT) -> full re-download (DoFlash) from the thread.
 *   Diagnostics: Wd_Cnt/Wd_Why/Wd_Ms (re-downloads), Th_LastFrMs (time of last frame), Th_Raw0/1 (current buffer bytes),
 *   Wd_FwBad (how many times FWINFO was invalid).
 * v23: chip-death DIAGNOSTICS (~5 s after the desktop appears -> EVENT_BUF = 0xFE). v22 auto re-download DISABLED
 *   (re-downloading over a live chip itself gives 0xFE — could have been finishing it off). Observe only:
 *   GPIO39 (touch INT): level on every poll, edge counter G39_Edges, time of last edge G39_LastMs — is the chip still scanning;
 *   once per ~1 s: Chk_Id (chip-id bytes 0x1FB104 — is SPI alive), Chk_Rst (RESET_COMPLETE), Chk_Fw (FWINFO ver<<8|~ver);
 *   Fe_FirstMs / Fe_Polls — when first and how many times the buffer was solid 0xFE/0xFD.
 * v24: READ LIKE LINUX (on INT, full packet). v23 showed: ~15 s after download the chip goes to
 *   NORMAL_RUN (0xA3), FW alive, chip-id readable, INT (GPIO39) toggles on touch, but EVENT_BUF[0..] = 0xFD.
 *   Linux reads points ONLY after INT and as a WHOLE 65+14+1 B packet (nvt_ts_work_func). We read 48 B blindly at 60 Hz.
 *   Now: GPIO39 polled every 1 ms (1 ms timer), SPI read only on the INT edge (or if INT hangs >20 ms),
 *   with one streaming full-duplex 80 B read (SpiReadLong). Without GPIO39 — old 10 ms mode. Diagnostics: Irq_Rd, Irq_Fd.
 * v25: INT EDGE LATCH in TLMM. v24: touch lives to the end of the session (Irq_Fd=0), but INT pulses are very short —
 *   in 3 min we saw only 251 (each exactly 1 sample) -> dropped frames = "jerks". Now GPIO39 INTR_CFG:
 *   rising edge detection + RAW_STATUS_EN, INTR_ENABLE=0 (nothing goes to the GIC). The edge is latched in INTR_STATUS (+0xC)
 *   regardless of pulse length; the thread checks the bit every 1 ms, clears it and reads the packet. Diagnostics: Irq_Lat, G39_IcOld/New.
 * v26: CORRECT CONTACT RELEASE (HID touch spec / map220v report.c). Previously on release we sent an empty
 *   frame with contactCount=0 -> Windows did not see tip-up of a specific contactId -> double tap/click did not work.
 *   Now: a contact that disappeared is sent once more with TipSwitch=0 (Confidence=1, last X/Y) and the same ContactID.
 *   If the release frame was not delivered (no parked read) — repeat until it is (LiftPending).
 *   An SPI read error is no longer treated as "everyone released". Diagnostics: Lift_Cnt, Lift_Drop.
 * v27: TOUCH WATCHDOG (W65). Trigger — chip state only: RESET_COMPLETE outside 0xA1..0xAF (A0) or FWINFO invalid,
 *   3 checks in a row, 1 s apart, with live chip-id 0x326503, >=30 s after start/recovery; A3 + frame <2 s — do not act.
 *   EVENT_BUF content (FD/FE/0x77) is NOT a trigger (lesson of v22). Steps: L0 read + REK <=500 ms, L1 re-download without
 *   eng_reset (like Linux ESD, 2 attempts), L2 DoFlash (as at boot). Limits: <=3 episodes/boot, backoff 0/30/120 s,
 *   repeated sleep <60 s after success = failure, 2 failures in a row -> Wd_State=3 (log only).
 *   Kill switch: Services\pipaprobe\Parameters\WdMode (0 = as v26, 1 = log only, 2 = recover; default 2; 3 -> 2).
 *   Diagnostics Wd_* (reset in PrepareHardware), ZwFlushKey after every event.
 * v28: POWER AND FORCED RE-DOWNLOAD (boot 2 on 01.12: after Modern Standby
 *   EVENT_BUF = FDFDFDFD on every INT ~600/s, Chk_Rst=A3, FWINFO valid -> the v27 watchdog stayed silent).
 *   (1) EvtDeviceD0Entry/D0Exit. D0Exit: pause the thread (no SPI reads, 1 ms timer released), wait for
 *       acknowledgement <= 1500 ms (no longer: no 0x9F). D0Entry: only flags + event, returns SUCCESS immediately;
 *       if PreviousState != D3Final -> forced re-download (like Linux nvt_ts_resume: nvt_update_firmware + REK)
 *       executed in the POLLING THREAD (it is the sole SPI owner -> no parallel SPI accesses by construction).
 *       Diagnostics: D0Entry_Cnt/Prev/Ms, D0Exit_Cnt/Target/Ms/Late/AckMs, Th_Paused, Th_PauseCnt.
 *   (2) Forced re-download PrbForceReflash: chip-id 0x326503 -> L1 (no eng_reset, 2 attempts) -> L2 (eng_reset,
 *       3 attempts); interrupted between attempts by pause/stop. Failure -> Fw_ReloadFail++, retry after 30 s
 *       (up to 2 times), without crashing. Fw_Reload*: Cnt/Ok/Fail/Rc/Why/Ms/DurMs/PreId/PreRst/ResRst/ResNf/Retry/Skip.
 *   (3) WdForce (Services\pipaprobe\Parameters, REG_DWORD): the thread re-reads it once per 1 s; !=0 -> immediately WdForce=0
 *       (one-shot, before the download), re-download, then WdForce_Done (+1, survives restarts), WdForce_Rc, WdForce_Ms.
 *   (4) restart-device: PrepareHardware counter per boot in the VOLATILE subkey Device Parameters\Session
 *       (gPrepCnt is reset when PnP unloads the driver after remove). Prep_BootCnt>1 and FW alive -> re-download
 *       in the thread. Kill switches: D0Reflash, RestartReflash (default 1).
 *   (5) New WDT trigger (like Linux nvt_wdt_fw_recovery): >=10 reads in a row with EVENT_BUF[0..5] = FD/FE (or 0x77),
 *       >=2 s without a valid frame, >=5 s after start/pause/download. Obeys WdMode (0 off, 1 log only, 2 act).
 *   (6) Any re-download (including the v27 watchdog's) — at most 1 per 30 s (from the end of the previous one; D0/
 *       restart/WdForce requests wait, they are not lost). 3 failures in a row -> Wd_Dead=1: the thread does not read INT and SPI, the GPIO39 edge
 *       latch is disabled, the 1 ms timer released; the only exit is WdForce=1 (success) or restart-device.
 *       Fw_ReloadWhy: 1 WdForce, 2 "IRQ without frames" (WDT), 3 D0Entry, 4 restart, 5 v27 watchdog; Fw_ReloadLastMs.
 *   The v27 watchdog (A0/FWLOST, L0/L1/L2, limits) is unchanged, only its L1/L2 are counted in the limit and in Wd_Dead.
 * v29: CORRECT SWRST ADDRESS (session 3: WdForce on a live chip -> rc 0x20, all SPI = 0xFE).
 *   0x69/0xAA are sent to SWRST_SIF 0x1FB43E, like the Xiaomi OEM (nt36xxx_mem_map.h:108-112, nt36xxx.c:592-636),
 *   not to 0x3F0FE (address of the old NT36523/28/75, mem_map.h:114-117, from mainline DT). Parameter SwrstAddr
 *   (only 0x1FB43E or 0x3F0FE) — rollback without rebuilding. BOOT (PrepareHardware, chip in ROM after UEFI) — as v27:
 *   eng_reset + 0x69 to BootSwrst (default 0x3F0FE), only the pause after eng_reset is 10 ms (OEM nt36xxx.c:3086).
 *   New: FwSwResetIdle (0xAA, 15 ms), FwChipTrim (0x69 + read 0x1FB104, up to 5 times at 10 ms, nt36xxx.c:2074-2160).
 *   Re-download over a live FW: chip-id FEFEFE or RESET_COMPLETE=FE -> idle + chip-trim; L1 = 3 attempts without eng_reset;
 *   L2 = idle + chip-trim + 3 attempts (no eng_reset). v27 watchdog L1/L2 — the same path. WDT with FE -> first 0xAA
 *   (nt36xxx.c:1811-1814). WdForce=2 — diagnostics without download. PrepareHardware: chip-id FE -> recovery and download;
 *   chip dead -> the thread starts in Wd_Dead (WdForce only). Per-step counters Fw_Br.., Fw_L1.., Fw_L2.., Fw_Idle.., Fw_Trim.., Fw_Diag.. (README).
 *   Z1: PrbPause — KeSetEvent before heartbeat. Z2: the v27 watchdog is interrupted by FlAbort, an interrupted run is not a failure.
 *   Z3: LastFlashMs and FailRun — in the volatile Device Parameters\Session (restart does not reset the limit).
 * v30: MEASUREMENT MARKS + DISPLAY (session 4: touch revived the WDT trigger during sleep).
 *   (1) Marks: Clk_SysFt (REG_QWORD FILETIME, KeQuerySystemTime) + Clk_IntMs in every heartbeat; Wdt_FirstBadMs /
 *       Wdt_PreGoodMs (start of the bad run >= 10 reads and the last good read before it); Th_FirstFrAfterFlashMs /
 *       Th_FirstFrAfterDispOnMs; Disp_On/Off*; ring of 8 events Ev0..Ev7 (kind | aux << 8 | seq << 24), EvN_Ms, EvN_Ft
 *       (REG_QWORD FILETIME of the event moment), Ev_Idx (total number of events).
 *   (2) PoRegisterPowerSettingCallback(GUID_CONSOLE_DISPLAY_STATE) in SelfManagedIoInit, unregistered in SelfManagedIoCleanup.
 *       The callback (PASSIVE) only sets flags, marks, an event in the ring and KeSetEvent(DispEvt); the first call (current
 *       state at registration) only sets Disp_Init. SPI — thread only.
 *   (3) Display-on (0/2 -> 1), Parameters\DispCheck=1 (default): chip-id + RESET_COMPLETE + EVENT_BUF; sick =
 *       chip-id FE / RESET_COMPLETE FE / chip-id invalid (2 reads) / >= 10 FD reads on INT in a row without a good one
 *       (1 s window) -> PrbForceReflash(why 7) through the 30 s limit (before a deferred download — re-check).
 *   (4) Parameters\DispSuspend=1 (default 0, read on the fly): display-off -> HOST_CMD 0x11 (deep sleep, OEM
 *       nt36xxx.c:3800-3803), 50 ms (:3844), thread in "sleep" (no SPI/watchdog/WDT, 1 ms timer released, once per 1 s
 *       only the INT latch for the counter). Display-on (or DispSuspend -> 0, or WdForce) -> re-download why 8 (like OEM
 *       nvt_ts_resume -> nvt_update_firmware, :3864-3916). Resume after resume — without the 30 s limit; we do not enter suspend
 *       if resume would be blocked by the limit (see README). Fw_ReloadWhy: 7 display-on check, 8 resume.
 * v31: SAFE DispCheck, SPARSE HEARTBEAT, DispSuspend FIXES.
 *   (1) DispCheck: verdict 5 (chip-id is not 0x326503) — log only (Disp_ChkIdLog), no download. A why 7 download that
 *       finished with rc 0xE0 (NOCHIP, nothing was written to the chip) is not counted in FailRun, in the 30 s limit, or in the
 *       WDT pause (Fw_ReloadNoop). Before a why 7 download — WdMode (0 nothing, 1 Disp_ChkWould only, 2 act) and a
 *       repeated read of chip-id/RESET_COMPLETE (recovered — Disp_ChkCancel). FE: 0xAA (idle) stays BEFORE the
 *       download (FwLivePrep, like OEM nt36xxx.c:1813-1826); 0xAA alone without a download = MCU in idle, touch dead (we do not do that).
 *   (2) Heartbeat: counters live in memory; to the registry — once per HbSec (default 60 s, 1..600) and on an event
 *       (display-off/on, D0Exit, end of download, first frame, Wd_Dead, suspend, SPI error — at most once per 5 s).
 *       Screen off (Disp_State 0) — no periodic writes at all; event writes remain (download during sleep).
 *       Parameters\HbNow != 0 -> one write immediately and HbNow = 0 (for touch31.cmd). Hb_Cnt/Hb_EvCnt/Hb_LastMs/Hb_Why.
 *   DispCheck in the INF is 0 by default (review).
 *   (3) DispSuspend (default 0): WdForce=1 in suspend no longer gives two downloads (resume = this download, WdForce
 *       is cleared and reported like a normal WdForce); heartbeat in suspend — event-driven only.
 * pen-01 (branch probe-pen-01 from v31): PEN, DISABLED by default. Parameters\PenEnable=1 (read once, in DeviceAdd; takes effect
 *   after restart-device or reboot) -> a second HID collection Digitizer/Pen (pen.h) + HOST_CMD 0x7B 0x01 after EVERY
 *   successful FW download, thread start, D3 pause and display-on. PenEnable=0: no new SPI, touch descriptor and reports
 *   byte-for-byte as in v31. Design and sources: see README.md.
 * pen-mode (branch pen-mode = v31 + pen-01, 1.0.0.51): the switch is renamed to Parameters\PenMode (PenEnable is no longer
 *   read). 0 (default, and any unknown value) = exactly v31; 1 = like pen-01 PenEnable=1; 2 = "observation":
 *   only Pen_* accounting from the same 79 bytes, no pen collection, no 0x7B (no new SPI write) — an answer to the
 *   question "do pen packets arrive without the command". Pen collection: + Invert, Eraser (always 0; HLK requires them).
 *   Pen_On = applied mode (0/1/2). Research: see README.md.
 * D2-2 (1.0.0.52, ProbeVer 0x34; everything below — only with PenMode 1 or 2, mode 0 = exactly v31):
 *   (1) Pen Hall: TLMM GPIO136/138 (WEST), read-only: CFG once and IN once per 10 ms, 50 ms debounce (pen.h PEN_DOCK).
 *       Review cc81f01: only with Parameters\PenHall = 1 (default 0 = TLMM WEST is not mapped, D2-1 on .52 = .51 in hardware terms);
 *       marker Device Parameters\Hall_Pend (set before the first access, cleared after the first IN read; left over
 *       from last time -> Hall_Skip 1, Hall is not touched). Hall_Ok requires a GPIO input AND a pull-up (CFG 1:0 = 3).
 *       Parameters\PenDock: 0 (default) = Hall_* and Pen_DockFr accounting; 1 = on the magnet (any pin LOW) no pen reports
 *       (exactly one release, Pen_DockSup); 2 = the same with HIGH polarity. The filter acts only when Hall_Ok = 1 (pin in
 *       GPIO-input mode). No TLMM writes, nothing new to the chip. Gate M4 decides between 1 and 2.
 *   (2) Pen_Hz / Pen_HzMax / Pen_GapMax: read rate with the pen in range and the largest gap in a stroke (HLK reference 133 Hz).
 *   (3) PenBtn2 = 1: button b1 = eraser button (Invert in range, Eraser instead of Tip, latched at the moment of touch, as MS requires).
 *       PenTilt: bit0/bit1 = invert the sign of X/Y tilt. Both default to 0 = 1.0.0.51 behaviour.
 * pen-sprint (1.0.0.53, ProbeVer 0x35): Parameters\PenEnable is the main switch ABOVE PenMode (pen.h PenModeEffective):
 *   value absent -> 1 (PenMode decides); 0 or anything else but 1 -> pen OFF (exactly v31). Read once in DeviceAdd,
 *   takes effect after restart-device. The INF sets PenEnable=1 and PenMode=1 (overwrites, no NOCLOBBER). Log: Pen_Enable, Pen_On.
 * v7 (retained): (1) vote bits wrap0 (6,7,8,9,14) in GCC 0x52008; (2) GPIO8-10 -> qup4, GPIO11 -> manual CS;
 *   (3) GENI SE4 SPI FIFO, mode 0, 8 bit, ~2.4 MHz; (4) NT36532 reads (trim/FWinfo/PID/reset).
 * v8 (new): after the reads — ZwReadFile of the firmware, header parser, bld hw-crc bank,
 *   nvt_write_firmware in small (<=59 B) transactions via the existing SpiXfer, auto-copy (cascade),
 *   fw_crc_enable, boot_ready, check_fw_reset_state(INIT), then get_fw_info + PID.
 *   Port from rr1111/linux-pipa (nt36523/): nt36xxx_fw_update.c (nvt_download_firmware_hw_crc, cascade),
 *   nt36xxx.c (nvt_* helpers), nt36xxx_mem_map.h (NT36532_cascade_memory_map, NT36532_hw_info).
 *   Firmware in SRAM does not survive a reboot — we download every time; flash/ROM is not touched (no brick).
 * Result — REG_DWORD in HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0001\<inst>\Device Parameters.
 */
#include <ntddk.h>
#include <wdf.h>
#include <hidport.h>   /* v16: HID miniport (hidclass + mshidkmdf); instead of vhf.h */
#include "touch.h"
#include "pen.h"       /* pen-01: pen packet parsing, HID Pen */

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD PrbEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE PrbEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE PrbEvtReleaseHardware;
EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT PrbEvtSelfManagedIoInit;
EVT_WDF_DEVICE_D0_ENTRY PrbEvtD0Entry;          /* v28 */
EVT_WDF_DEVICE_D0_EXIT PrbEvtD0Exit;            /* v28 */
EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP PrbEvtSelfManagedIoCleanup;   /* v30 */
EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL PrbEvtInternalDeviceControl;
POWER_SETTING_CALLBACK PrbDispCb;               /* v30 */

#define PRB_VER   54UL                 /* 0x36 = 1.0.0.54 (OffPollMs, PalmReject); 53 = pen-sprint (PenEnable), 52 = D2-2, 51 = pen-mode, 50 = pen-01 */
#define GCC_P17   0x00117000ULL
#define GCC_P23   0x00123000ULL
#define GCC_P52   0x00152000ULL
#define SE4_BASE  0x00990000ULL
#define MAP_LEN   0x1000
#define TLMM_NORTH_PA 0x0F900000ULL
#define NVT_MAX_ID    10UL                 /* touch ids 1..10 in EVENT_BUF */
#define TLMM_SOUTH 0x0F500000ULL
#define TLMM_WEST  0x0F100000ULL      /* D2-2: GPIO136/138 (pen Hall) — WEST tile (pinctrl-sm8250.c:1267,1269), read-only */
#define TLMM_QUP4_CFG 0x84UL
#define CLK_OFF   0x80000000UL
#define VOTE_WRAP0_SE4 ((1UL << 6) | (1UL << 7) | (1UL << 8) | (1UL << 9) | (1UL << 14))

#define PRB_POOL_TAG 'apiP'   /* 'Pipa' */

static ULONG PrbReadParam(_In_ PCWSTR name, _In_ ULONG def);   /* v29: defined below (Services\pipaprobe\Parameters) */
static volatile LONG gPrepCnt = 0;   /* v19 */
static ULONG gLastFwRst = 0xFFFFFFFFUL;   /* v27: last Fw_Rst of a download (0xFFFFFFFF = never downloaded) */
static ULONG gWdEpisodes = 0;             /* v27: recovery episodes per boot */
static ULONG gWdFails = 0;                /* v27: failures in a row */

static ULONG Rd(_In_ PUCHAR Base, _In_ ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Off));
}

static VOID Put(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ ULONG Val)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignULong(Key, &n, Val);
}

/* ---------------- GENI SPI (FIFO, polling) ---------------- */
#define GENI_FORCE_DEFAULT_REG   0x020
#define GENI_OUTPUT_CTRL         0x024
#define GENI_CGC_CTRL            0x028
#define SE_GENI_STATUS           0x040
#define GENI_SER_M_CLK_CFG       0x048
#define GENI_IF_DISABLE_RO       0x064
#define SE_GENI_CLK_SEL          0x07C
#define SE_SPI_CPHA              0x224
#define SE_SPI_LOOPBACK          0x22C
#define SE_SPI_CPOL              0x230
#define SE_SPI_DEMUX_OUTPUT_INV  0x24C
#define SE_SPI_DEMUX_SEL         0x250
#define SE_GENI_BYTE_GRAN        0x254
#define SE_GENI_DMA_MODE_EN      0x258
#define SE_GENI_TX_PACKING_CFG0  0x260
#define SE_GENI_TX_PACKING_CFG1  0x264
#define SE_SPI_WORD_LEN          0x268
#define SE_SPI_TX_TRANS_LEN      0x26C
#define SE_SPI_RX_TRANS_LEN      0x270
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
#define TX_FIFO_DEPTH            16UL
#define FW_BURST_MAX             0x2000UL   /* 8 KB per continuous burst (multiple of 0x80) */
#define SE_GENI_RX_WATERMARK_REG 0x810
#define SE_GENI_RX_RFR_WM_REG    0x814
#define SE_DMA_TX_IRQ_CLR        0xC44
#define SE_DMA_RX_IRQ_CLR        0xD44
#define SE_GSI_EVENT_EN          0xE18
#define SE_IRQ_EN                0xE1C
#define SE_DMA_GENERAL_CFG       0xE30

#define M_CMD_DONE      (1UL << 0)
#define M_CMD_CANCEL    (1UL << 4)
#define M_CMD_ABORT     (1UL << 5)
#define M_IRQ_EN_VAL    0x3FC0007FUL
#define SPI_TX_ONLY     1UL
#define SPI_FULL_DUPLEX 3UL
#define SPI_TARGET_HZ   2400000UL

/* ---------------- NT36532 cascade memory map (nt36xxx_mem_map.h) ---------------- */
#define NT_EVENT_BUF        0x125800UL
#define NT_BOOT_RDY_ADDR    0x1FB50DUL
#define NT_TX_AUTO_COPY_EN  0x1FC925UL
#define NT_ILM_DES_ADDR     0x1FB528UL
#define NT_DLM_DES_ADDR     0x1FB52CUL
#define NT_ILM_LENGTH_ADDR  0x1FB518UL
#define NT_DLM_LENGTH_ADDR  0x1FB530UL
#define NT_G_ILM_CHECKSUM   0x1FB500UL
#define NT_G_DLM_CHECKSUM   0x1FB504UL
#define NT_R_ILM_CHECKSUM   0x1FB520UL
#define NT_R_DLM_CHECKSUM   0x1FB524UL
#define NT_BLD_ILM_DLM_CRC  0x1FB533UL
#define NT_SWRST_N8_ADDR    0x0003F0FEUL   /* from the pipa DT (mainline); address of the old chips (OEM mem_map.h:114-117) */
#define NT_SWRST_SIF_ADDR   0x001FB43EUL   /* v29: NT36532 (OEM Xiaomi nt36xxx_mem_map.h:108-112) */
#define NT_CHIP_TRIM_ADDR   0x001FB104UL   /* chip_ver_trim_addr (mem_map.h:109) */
#define NT_CHIP_ID          0x00326503UL   /* NT36532 trim id 32 65 03 (mem_map.h:598) */
#define NT_ENG_RST_ADDR     0x007FFF80UL
/* event-map offsets */
#define NVT_EVB_HOST_CMD         0x50
#define NVT_EVB_RESET_COMPLETE   0x60
#define NVT_EVB_FWINFO           0x78
#define NVT_EVB_PROJECTID        0x9A
/* reset-complete states */
#define RST_STATE_INIT      0xA0
#define RST_STATE_REK       0xA1   /* ReK baseline — the chip really started scanning (v17) */
#define RST_STATE_MAX       0xAF
/* download */
#define NT_TRANSFER_LEN     59UL          /* payload per transaction (header+payload <= 60) */
#define FW_MAX_PART         40UL          /* 16 expected; with margin */
#define FW_PATH  L"\\??\\C:\\pipa\\fw\\nt36532_tianma.bin"

static VOID Wr(_In_ PUCHAR b, _In_ ULONG o, _In_ ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }

static VOID SleepMs(_In_ ULONG ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -(LONGLONG)ms * 10000;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

typedef struct _PRB_SPI {
    PUCHAR Se;
    PUCHAR Cs;
    ULONG  LastIrq;
    ULONG  LastSt;
} PRB_SPI;

static VOID CsSet(_In_ PRB_SPI *s, _In_ BOOLEAN active)
{
    Wr(s->Cs, 0x4, active ? 0x0 : 0x2);
    KeStallExecutionProcessor(2);
}

/* one transaction with CS low; rx may be NULL (TX only) */
static NTSTATUS SpiXfer(_In_ PRB_SPI *s, _In_reads_(len) const UCHAR *tx, _Out_writes_opt_(len) UCHAR *rx, _In_ ULONG len)
{
    PUCHAR se = s->Se;
    ULONG i, j, st = 0, n;

    if (len == 0 || len > 60) return STATUS_INVALID_PARAMETER;

    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    Wr(se, SE_SPI_TX_TRANS_LEN, len);
    if (rx != NULL) Wr(se, SE_SPI_RX_TRANS_LEN, len);

    CsSet(s, TRUE);
    Wr(se, SE_GENI_M_CMD0, ((rx != NULL) ? SPI_FULL_DUPLEX : SPI_TX_ONLY) << 27);
    for (i = 0; i < len; i += 4) {
        ULONG w = 0;
        for (j = 0; j < 4 && i + j < len; j++) w |= (ULONG)tx[i + j] << (8 * j);
        Wr(se, SE_GENI_TX_FIFOn, w);
    }
    for (n = 0; n < 20000; n++) {
        st = Rd(se, SE_GENI_M_IRQ_STATUS);
        if (st & M_CMD_DONE) break;
        KeStallExecutionProcessor(10);
    }
    s->LastIrq = st;
    s->LastSt  = Rd(se, SE_GENI_STATUS);
    if (!(st & M_CMD_DONE)) {
        Wr(se, SE_GENI_M_CMD_CTRL_REG, 1UL << 2);
        for (n = 0; n < 1000 && !(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_CANCEL); n++) KeStallExecutionProcessor(10);
        if (!(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_CANCEL)) {
            Wr(se, SE_GENI_M_CMD_CTRL_REG, 1UL << 1);
            for (n = 0; n < 1000 && !(Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_ABORT); n++) KeStallExecutionProcessor(10);
        }
        Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
        CsSet(s, FALSE);
        return STATUS_IO_TIMEOUT;
    }
    if (rx != NULL) {
        ULONG words = Rd(se, SE_GENI_RX_FIFO_STATUS) & 0x1FFFFFF, got = 0;
        for (i = 0; i < words; i++) {
            ULONG w = Rd(se, SE_GENI_RX_FIFOn);
            for (j = 0; j < 4 && got < len; j++) rx[got++] = (UCHAR)(w >> (8 * j));
        }
        for (; got < len; got++) rx[got] = 0xEE;
    }
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    CsSet(s, FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS NvtSetPage(_In_ PRB_SPI *s, _In_ ULONG addr)
{
    UCHAR b[3];
    b[0] = 0xFF; b[1] = (UCHAR)(addr >> 15); b[2] = (UCHAR)(addr >> 7);
    return SpiXfer(s, b, NULL, 3);
}

/* write payload to addr without changing page (caller sets the page); header = (addr&0x7F)|0x80 */
static NTSTATUS NvtWrRaw(_In_ PRB_SPI *s, _In_ ULONG addr, _In_reads_(n) const UCHAR *data, _In_ ULONG n)
{
    UCHAR b[64];
    ULONG k;
    if (n > 62) return STATUS_INVALID_PARAMETER;
    b[0] = (UCHAR)((addr & 0x7F) | 0x80);
    for (k = 0; k < n; k++) b[1 + k] = data[k];
    return SpiXfer(s, b, NULL, n + 1);
}

static NTSTATUS NvtWrite8(_In_ PRB_SPI *s, _In_ ULONG addr, _In_ UCHAR v)
{
    NTSTATUS st = NvtSetPage(s, addr);
    if (!NT_SUCCESS(st)) return st;
    return NvtWrRaw(s, addr, &v, 1);
}

/* read n data bytes from addr into out[0..n-1] (data from rx[2], as in the NovaTek driver) */
static NTSTATUS NvtReadBytes(_In_ PRB_SPI *s, _In_ ULONG addr, _Out_writes_(n) UCHAR *out, _In_ ULONG n)
{
    UCHAR tx[64] = { 0 }, rx[64];
    NTSTATUS st;
    ULONG k;
    if (n == 0 || n > 58) return STATUS_INVALID_PARAMETER;
    RtlFillMemory(rx, sizeof(rx), 0xCC);
    st = NvtSetPage(s, addr);
    if (!NT_SUCCESS(st)) return st;
    tx[0] = (UCHAR)addr;
    tx[0] &= 0x7F;                       /* bit 7 clear = read */
    st = SpiXfer(s, tx, rx, n + 2);
    if (!NT_SUCCESS(st)) return st;
    for (k = 0; k < n; k++) out[k] = rx[2 + k];
    return STATUS_SUCCESS;
}

/* v24: long read in one CS-low full-duplex transfer (we feed TX, drain RX on the fly). n <= 120.
 * Like CTP_SPI_READ in Linux: [addr&0x7F] + n + 1 dummy; data from rx[2..]. */
static NTSTATUS SpiReadLong(_In_ PRB_SPI *s, _In_ ULONG addr, _Out_writes_(n) UCHAR *out, _In_ ULONG n)
{
    PUCHAR se = s->Se;
    UCHAR rx[128];
    ULONG N = n + 2, sent = 0, got = 0, guard = 0, occ, avail, cnt, i, k;
    NTSTATUS st;

    if (n == 0 || n > 120) return STATUS_INVALID_PARAMETER;
    st = NvtSetPage(s, addr);
    if (!NT_SUCCESS(st)) return st;

    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    Wr(se, SE_SPI_TX_TRANS_LEN, N);
    Wr(se, SE_SPI_RX_TRANS_LEN, N);
    CsSet(s, TRUE);
    Wr(se, SE_GENI_M_CMD0, SPI_FULL_DUPLEX << 27);

    while (got < N) {
        if (sent < N) {
            occ = Rd(se, SE_GENI_TX_FIFO_STATUS) & 0x1FFFFFF;
            if (occ < 12) {
                for (avail = 12 - occ; avail > 0 && sent < N; avail--) {
                    ULONG w = 0;
                    for (k = 0; k < 4 && sent < N; k++, sent++)
                        if (sent == 0) w |= (ULONG)(addr & 0x7F);
                    Wr(se, SE_GENI_TX_FIFOn, w);
                }
            }
        }
        cnt = Rd(se, SE_GENI_RX_FIFO_STATUS) & 0x1FFFFFF;
        for (i = 0; i < cnt; i++) {
            ULONG w = Rd(se, SE_GENI_RX_FIFOn);
            for (k = 0; k < 4 && got < N; k++) rx[got++] = (UCHAR)(w >> (8 * k));
        }
        if (cnt) guard = 0;
        else if (++guard > 200000) {
            Wr(se, SE_GENI_M_CMD_CTRL_REG, 1UL << 2);
            KeStallExecutionProcessor(50);
            Wr(se, SE_GENI_M_CMD_CTRL_REG, 1UL << 1);
            Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
            CsSet(s, FALSE);
            return STATUS_IO_TIMEOUT;
        }
    }
    for (guard = 0; guard < 20000; guard++) {
        if (Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_DONE) break;
        KeStallExecutionProcessor(1);
    }
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    CsSet(s, FALSE);
    for (i = 0; i < n; i++) out[i] = rx[2 + i];
    return STATUS_SUCCESS;
}

/* old v7 dumps: 16 bytes -> 4 DWORD; rx[0..1] -> *_r */
static VOID PutDump(_In_ WDFKEY key, _In_reads_(5) const PCWSTR *names, _In_reads_(18) const UCHAR *rx)
{
    ULONG k;
    for (k = 0; k < 4; k++) {
        const UCHAR *b = rx + 2 + 4 * k;
        Put(key, names[k], ((ULONG)b[0] << 24) | ((ULONG)b[1] << 16) | ((ULONG)b[2] << 8) | b[3]);
    }
    Put(key, names[4], ((ULONG)rx[0] << 8) | rx[1]);
}

static NTSTATUS NvtReadN(_In_ PRB_SPI *s, _In_ ULONG addr, _Out_writes_(18) UCHAR *rx, _In_ ULONG n)
{
    UCHAR tx[18] = { 0 };
    NTSTATUS st;
    RtlFillMemory(rx, 18, 0xCC);
    st = NvtSetPage(s, addr);
    if (!NT_SUCCESS(st)) return st;
    tx[0] = (UCHAR)addr;
    tx[0] &= 0x7F;                       /* bit 7 clear = read */
    return SpiXfer(s, tx, rx, n + 2);
}

/* =================== v8: firmware download =================== */

typedef struct _NT_BIN {
    ULONG BIN_addr;
    ULONG SRAM_addr;
    ULONG size;
    ULONG crc;
} NT_BIN;

static ULONG B2W(_In_reads_(4) const UCHAR *d)
{
    return (ULONG)d[0] | ((ULONG)d[1] << 8) | ((ULONG)d[2] << 16) | ((ULONG)d[3] << 24);
}

/* read the firmware file into a NonPaged buffer (PASSIVE_LEVEL); the caller frees *buf */
static NTSTATUS FwRead(_Outptr_result_maybenull_ PUCHAR *buf, _Out_ ULONG *size, _Out_ ULONG *allocd)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING path;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    FILE_STANDARD_INFORMATION fsi;
    NTSTATUS st;
    PUCHAR p = NULL;
    ULONG fsize, asize, retry;
    LARGE_INTEGER off;

    *buf = NULL; *size = 0; *allocd = 0;

    RtlInitUnicodeString(&path, FW_PATH);
    InitializeObjectAttributes(&oa, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);

    /* the volume may not be mounted yet early in startup — a few attempts */
    st = STATUS_UNSUCCESSFUL;
    for (retry = 0; retry < 20; retry++) {
        st = ZwCreateFile(&h, FILE_READ_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                          FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (NT_SUCCESS(st)) break;
        SleepMs(200);
    }
    if (!NT_SUCCESS(st)) return st;

    st = ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
    if (!NT_SUCCESS(st)) { ZwClose(h); return st; }
    if (fsi.EndOfFile.QuadPart <= 0 || fsi.EndOfFile.QuadPart > (LONGLONG)(2 * 1024 * 1024)) {
        ZwClose(h); return STATUS_FILE_TOO_LARGE;
    }
    fsize = (ULONG)fsi.EndOfFile.QuadPart;
    asize = fsize + 0x40;

    p = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, asize, PRB_POOL_TAG);
    if (p == NULL) { ZwClose(h); return STATUS_INSUFFICIENT_RESOURCES; }
    RtlZeroMemory(p, asize);

    off.QuadPart = 0;
    st = ZwReadFile(h, NULL, NULL, NULL, &iosb, p, fsize, &off, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(st)) { ExFreePoolWithTag(p, PRB_POOL_TAG); return st; }
    if ((ULONG)iosb.Information != fsize) { ExFreePoolWithTag(p, PRB_POOL_TAG); return STATUS_END_OF_FILE; }

    *buf = p; *size = fsize; *allocd = asize;
    return STATUS_SUCCESS;
}

/* find the record size (trailing flag "NVT"/"MOD" at the end of the 4KB sector) */
static ULONG FwNeedWriteSize(_In_reads_(fwsize) const UCHAR *fw, _In_ ULONG fwsize)
{
    ULONG sectors = fwsize / 4096, i, pos;
    for (i = sectors; i > 0; i--) {
        pos = i * 4096 - 3;
        if (fw[pos] == 'N' && fw[pos + 1] == 'V' && fw[pos + 2] == 'T') return i * 4096;
        if (fw[pos] == 'M' && fw[pos + 1] == 'O' && fw[pos + 2] == 'D') return i * 4096;
    }
    return 0;
}

/* port of nvt_bin_header_parser (hw_crc, ilm_dlm_num=2). Returns 0 or -1. */
static LONG FwParse(_In_reads_(asize) const UCHAR *fw, _In_ ULONG fwsize, _In_ ULONG asize,
                    _Out_writes_(FW_MAX_PART) NT_BIN *bm, _Out_ ULONG *partition,
                    _Out_ ULONG *cascade2nd, _Out_ ULONG *infoSecNum)
{
    ULONG end, pos, list, info_sec_num = 0, ovly_info, ovly_sec_num, casc, part;
    ULONG find_bin_header = 0;
    const ULONG ilm_dlm_num = 2;

    *partition = 0; *cascade2nd = 0; *infoSecNum = 0;
    if (asize < 0x30) return -1;

    end = B2W(&fw[0]);
    casc = (fw[0x20] & 0x02) >> 1;

    if (casc) {
        pos = 0x30;
        while (pos < (end / 2) && info_sec_num < FW_MAX_PART) { info_sec_num++; pos += 0x10; }
        info_sec_num = info_sec_num + 1;
    } else {
        pos = 0x30;
        while (pos < end && info_sec_num < FW_MAX_PART) { info_sec_num++; pos += 0x10; }
    }

    ovly_info = (fw[0x28] & 0x10) >> 4;
    ovly_sec_num = ovly_info ? (fw[0x28] & 0x0F) : 0;

    part = ilm_dlm_num + ovly_sec_num + info_sec_num;
    if (part == 0 || part > FW_MAX_PART) return -1;

    for (list = 0; list < part; list++) {
        RtlZeroMemory(&bm[list], sizeof(NT_BIN));

        if (list < ilm_dlm_num) {
            if ((0x18 + list * 4 + 4) > asize || (8 + list * 12 + 4) > asize) return -1;
            bm[list].BIN_addr  = B2W(&fw[0 + list * 12]);
            bm[list].SRAM_addr = B2W(&fw[4 + list * 12]);
            bm[list].size      = B2W(&fw[8 + list * 12]);
            bm[list].crc       = B2W(&fw[0x18 + list * 4]);
        } else if (list < (ilm_dlm_num + info_sec_num)) {
            if (find_bin_header == 0) {
                pos = 0x30 + (0x10 * (list - ilm_dlm_num));
            } else if (find_bin_header && casc) {
                pos = end - 0x10;
            }
            if ((pos + 16) > asize) return -1;
            bm[list].SRAM_addr = B2W(&fw[pos]);
            bm[list].size      = B2W(&fw[pos + 4]);
            bm[list].BIN_addr  = B2W(&fw[pos + 8]);
            bm[list].crc       = B2W(&fw[pos + 12]);
            if ((bm[list].BIN_addr < end) && (bm[list].size != 0)) {
                find_bin_header = 1;
            }
        } else {
            pos = bm[1].BIN_addr + (0x10 * (list - ilm_dlm_num - info_sec_num));
            if ((pos + 16) > asize) return -1;
            bm[list].SRAM_addr = B2W(&fw[pos]);
            bm[list].size      = B2W(&fw[pos + 4]);
            bm[list].BIN_addr  = B2W(&fw[pos + 8]);
            bm[list].crc       = B2W(&fw[pos + 12]);
        }

        if ((bm[list].BIN_addr + bm[list].size) > fwsize) return -1;
    }

    *partition = part;
    *cascade2nd = casc;
    *infoSecNum = info_sec_num;
    return 0;
}

/* nvt_write_sram: write size bytes from fw[BIN] to SRAM in chunks <= NT_TRANSFER_LEN.
 * aligned=0 — as v8 (chunks of 59 B, crossing 128-B page boundaries);
 * aligned=1 — v9: a chunk never crosses the 0x80 boundary (the offset in the command is 7-bit). */
static NTSTATUS FwWriteSram(_In_ PRB_SPI *s, _In_reads_(asize) const UCHAR *fw, _In_ ULONG asize,
                            _In_ ULONG SRAM, _In_ ULONG size, _In_ ULONG BIN, _In_ ULONG aligned)
{
    ULONG len, room;
    UCHAR chunk[64];
    NTSTATUS st;

    while (size > 0) {
        len = (size < NT_TRANSFER_LEN) ? size : NT_TRANSFER_LEN;
        if (aligned) {
            room = 0x80 - (SRAM & 0x7F);
            if (len > room) len = room;
        }
        if ((BIN + len) > asize) return STATUS_BUFFER_OVERFLOW;

        st = NvtSetPage(s, SRAM);
        if (!NT_SUCCESS(st)) return st;
        chunk[0] = (UCHAR)((SRAM & 0x7F) | 0x80);
        RtlCopyMemory(chunk + 1, &fw[BIN], len);
        st = SpiXfer(s, chunk, NULL, len + 1);
        if (!NT_SUCCESS(st)) return st;

        SRAM += len;
        BIN  += len;
        size -= len;
    }
    return STATUS_SUCCESS;
}

/* v11: one continuous burst (CS held low, feed the TX FIFO, polling 0x800).
 * The header (offset|0x80) is sent ONCE at the start; then the chip auto-increments the address
 * across pages (like the Linux 63KB write). Underrun is safe: SCLK just pauses. */
static NTSTATUS FwStreamBurst(_In_ PRB_SPI *s, _In_ ULONG SRAM, _In_reads_(len) const UCHAR *src, _In_ ULONG len)
{
    PUCHAR se = s->Se;
    ULONG N = len + 1, sent = 0, occ, avail, i, n, guard = 0;
    ULONG st;

    st = (ULONG)NvtSetPage(s, SRAM);        /* separate transaction — set the page */
    if (!NT_SUCCESS((NTSTATUS)st)) return (NTSTATUS)st;

    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    Wr(se, SE_SPI_TX_TRANS_LEN, N);
    CsSet(s, TRUE);
    Wr(se, SE_GENI_M_CMD0, SPI_TX_ONLY << 27);

    while (sent < N) {
        occ = Rd(se, SE_GENI_TX_FIFO_STATUS) & 0x1FFFFFF;
        if (occ >= 12) {
            if (++guard > 2000000) {        /* stuck — CANCEL/ABORT, CS high */
                Wr(se, SE_GENI_M_CMD_CTRL_REG, 1UL << 2);
                KeStallExecutionProcessor(50);
                Wr(se, SE_GENI_M_CMD_CTRL_REG, 1UL << 1);
                Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
                CsSet(s, FALSE);
                return STATUS_IO_TIMEOUT;
            }
            continue;
        }
        guard = 0;
        avail = 12 - occ;
        for (i = 0; i < avail && sent < N; i++) {
            ULONG w = 0;
            for (n = 0; n < 4 && sent < N; n++) {
                UCHAR b = (sent == 0) ? (UCHAR)((SRAM & 0x7F) | 0x80) : src[sent - 1];
                w |= (ULONG)b << (8 * n);
                sent++;
            }
            Wr(se, SE_GENI_TX_FIFOn, w);
        }
    }

    for (guard = 0; guard < 200000; guard++) {
        if (Rd(se, SE_GENI_M_IRQ_STATUS) & M_CMD_DONE) break;
        KeStallExecutionProcessor(10);
    }
    s->LastIrq = Rd(se, SE_GENI_M_IRQ_STATUS);
    if (!(s->LastIrq & M_CMD_DONE)) {
        Wr(se, SE_GENI_M_CMD_CTRL_REG, 1UL << 2);
        KeStallExecutionProcessor(50);
        Wr(se, SE_GENI_M_CMD_CTRL_REG, 1UL << 1);
        Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
        CsSet(s, FALSE);
        return STATUS_IO_TIMEOUT;
    }
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    CsSet(s, FALSE);
    return STATUS_SUCCESS;
}

/* streaming section download: bursts <= FW_BURST_MAX, aligned to page boundaries, the header is always safe */
static NTSTATUS FwWriteSramStream(_In_ PRB_SPI *s, _In_reads_(asize) const UCHAR *fw, _In_ ULONG asize,
                                  _In_ ULONG SRAM, _In_ ULONG size, _In_ ULONG BIN)
{
    ULONG off, burst, room;
    NTSTATUS st;

    while (size > 0) {
        off = SRAM & 0x7F;
        if (off == 0x7F) return STATUS_INVALID_PARAMETER;   /* the header would become 0xFF (not for aligned sections) */
        burst = (size < FW_BURST_MAX) ? size : FW_BURST_MAX;
        if (off != 0) { room = 0x80 - off; if (burst > room) burst = room; }  /* first burst — up to the page boundary */
        if ((BIN + burst) > asize) return STATUS_BUFFER_OVERFLOW;

        st = FwStreamBurst(s, SRAM, &fw[BIN], burst);
        if (!NT_SUCCESS(st)) return st;

        SRAM += burst; BIN += burst; size -= burst;
    }
    return STATUS_SUCCESS;
}

/* method: 1 = chunks within a page (v9 mode B), 2 = streaming burst (v11) */
static NTSTATUS FwWriteFirmware(_In_ PRB_SPI *s, _In_reads_(asize) const UCHAR *fw, _In_ ULONG fwsize,
                                _In_ ULONG asize, _In_reads_(part) const NT_BIN *bm, _In_ ULONG part,
                                _In_ ULONG method)
{
    ULONG list, SRAM, size, BIN;
    NTSTATUS st;

    for (list = 0; list < part; list++) {
        SRAM = bm[list].SRAM_addr;
        size = bm[list].size;
        BIN  = bm[list].BIN_addr;

        if ((BIN + size) > fwsize) return STATUS_INVALID_PARAMETER;
        if (size == 0) continue;
        size = size + 1;

        st = (method == 2) ? FwWriteSramStream(s, fw, asize, SRAM, size, BIN)
                           : FwWriteSram(s, fw, asize, SRAM, size, BIN, 1);
        if (!NT_SUCCESS(st)) return st;
    }
    return STATUS_SUCCESS;
}

/* nvt_set_bld_crc_bank for one bank (hw_crc = 3 length bytes) */
static VOID FwSetCrcBank(_In_ PRB_SPI *s, _In_ ULONG desAddr, _In_ ULONG sramAddr,
                         _In_ ULONG lenAddr, _In_ ULONG size, _In_ ULONG gChkAddr, _In_ ULONG crc)
{
    UCHAR d[4];
    NvtSetPage(s, desAddr);                   /* all three addresses are in one page 0x3F6A */
    d[0] = (UCHAR)(sramAddr); d[1] = (UCHAR)(sramAddr >> 8); d[2] = (UCHAR)(sramAddr >> 16);
    NvtWrRaw(s, desAddr, d, 3);
    d[0] = (UCHAR)(size); d[1] = (UCHAR)(size >> 8); d[2] = (UCHAR)(size >> 16);
    NvtWrRaw(s, lenAddr, d, 3);
    d[0] = (UCHAR)(crc); d[1] = (UCHAR)(crc >> 8); d[2] = (UCHAR)(crc >> 16); d[3] = (UCHAR)(crc >> 24);
    NvtWrRaw(s, gChkAddr, d, 4);
}

static VOID FwSetBldHwCrc(_In_ PRB_SPI *s, _In_reads_(2) const NT_BIN *bm)
{
    FwSetCrcBank(s, NT_ILM_DES_ADDR, bm[0].SRAM_addr, NT_ILM_LENGTH_ADDR, bm[0].size, NT_G_ILM_CHECKSUM, bm[0].crc);
    FwSetCrcBank(s, NT_DLM_DES_ADDR, bm[1].SRAM_addr, NT_DLM_LENGTH_ADDR, bm[1].size, NT_G_DLM_CHECKSUM, bm[1].crc);
}

static VOID FwCrcEnable(_In_ PRB_SPI *s)
{
    UCHAR v;
    NvtSetPage(s, NT_EVENT_BUF);
    v = 0x00; NvtWrRaw(s, NT_EVENT_BUF | NVT_EVB_RESET_COMPLETE, &v, 1);
    v = 0xAE; NvtWrRaw(s, NT_EVENT_BUF | NVT_EVB_HOST_CMD, &v, 1);
}

static VOID FwBootReady(_In_ PRB_SPI *s)
{
    NvtWrite8(s, NT_BOOT_RDY_ADDR, 1);
    SleepMs(5);
}

/* nvt_bootloader_reset (OEM nt36xxx.c:623-636): 0x69 to SWRST, 5 ms. v29: the address is a parameter (0x1FB43E / 0x3F0FE).
 * We do not do SPI_RD_FAST off: it is disabled in the pipa DT (pipa-sm8250.dtsi:406), as in .28. */
static NTSTATUS FwBootloaderReset(_In_ PRB_SPI *s, _In_ ULONG swrst)
{
    NTSTATUS st = NvtWrite8(s, swrst, 0x69);
    SleepMs(5);
    return st;
}

/* v29: chip-id from the trim register 0x1FB104 (bytes 3..5); 0xFFFFFFFF = SPI error */
static ULONG FwReadChipId(_In_ PRB_SPI *s)
{
    UCHAR id[6];
    if (!NT_SUCCESS(NvtReadBytes(s, NT_CHIP_TRIM_ADDR, id, 6))) return 0xFFFFFFFFUL;
    return ((ULONG)id[3] << 16) | ((ULONG)id[4] << 8) | id[5];
}

/* v29: RESET_COMPLETE (EVENT_BUF+0x60); 0xFFFFFFFF = SPI error */
static ULONG FwReadRst(_In_ PRB_SPI *s)
{
    UCHAR r[1];
    return NT_SUCCESS(NvtReadBytes(s, NT_EVENT_BUF | NVT_EVB_RESET_COMPLETE, r, 1)) ? r[0] : 0xFFFFFFFFUL;
}

/* v29: nvt_sw_reset_idle (OEM nt36xxx.c:601-613): 0xAA to SWRST_SIF, 15 ms. 1 = written, 2 = SPI error */
static ULONG FwSwResetIdle(_In_ PRB_SPI *s, _In_ ULONG swrst)
{
    NTSTATUS st = NvtWrite8(s, swrst, 0xAA);
    SleepMs(15);
    return NT_SUCCESS(st) ? 1UL : 2UL;
}

/* v29: chip-trim like OEM nvt_ts_check_chip_ver_trim (nt36xxx.c:2074-2160): up to 5 times 0x69 (5 ms) + read 0x1FB104;
 * match 32 65 03 -> TRUE; otherwise 10 ms (:2158) and again. The dummy write of zeros to trim (OEM :2088-2097) is not done:
 * probe never did it, and the trim read at boot works without it. *tries — attempts used, *lastId — last id. */
#define TRIM_TRIES 5UL
static BOOLEAN FwChipTrim(_In_ PRB_SPI *s, _In_ ULONG swrst, _Out_ ULONG *tries, _Out_ ULONG *lastId)
{
    ULONG t, id = 0xFFFFFFFFUL;
    for (t = 1; t <= TRIM_TRIES; t++) {
        (VOID)FwBootloaderReset(s, swrst);
        id = FwReadChipId(s);
        if (id == NT_CHIP_ID) { *tries = t; *lastId = id; return TRUE; }
        SleepMs(10);
    }
    *tries = TRIM_TRIES; *lastId = id;
    return FALSE;
}

static VOID FwTxAutoCopyMode(_In_ PRB_SPI *s)
{
    NvtWrite8(s, NT_TX_AUTO_COPY_EN, 0x56);   /* CHECK_TX_AUTO_COPY_EN */
}

/* returns 0 (ok) or -1 */
static LONG FwWaitAutoCopy(_In_ PRB_SPI *s)
{
    UCHAR d;
    ULONG i;
    for (i = 0; i < 200; i++) {
        if (!NT_SUCCESS(NvtReadBytes(s, NT_TX_AUTO_COPY_EN, &d, 1))) return -1;
        if (d == 0x00) return 0;
        SleepMs(1);
    }
    return -1;
}

/* returns the last state value read (0xA0..0xAF = ready), *ok = 1/0 */
static UCHAR FwCheckResetState(_In_ PRB_SPI *s, _In_ UCHAR want, _Out_ ULONG *ok)
{
    UCHAR d[5];
    ULONG retry, retry_max = (want == RST_STATE_INIT) ? 10 : 50;   /* as Linux: wait longer for REK (~500 ms) */
    d[0] = 0;
    *ok = 0;
    for (retry = 0; retry <= retry_max; retry++) {
        if (NT_SUCCESS(NvtReadBytes(s, NT_EVENT_BUF | NVT_EVB_RESET_COMPLETE, d, 5))) {
            if (d[0] >= want && d[0] <= RST_STATE_MAX) { *ok = 1; return d[0]; }
        }
        SleepMs(10);
    }
    return d[0];
}

/* chip CRC results after download: flag, computed (R) and golden (G) values from registers */
static VOID FwReadBldCrc(_In_ PRB_SPI *s, _In_ WDFKEY key)
{
    UCHAR d[4];
    if (NT_SUCCESS(NvtReadBytes(s, NT_BLD_ILM_DLM_CRC, d, 1))) Put(key, L"Fw_Flag", d[0]);
    if (NT_SUCCESS(NvtReadBytes(s, NT_R_ILM_CHECKSUM, d, 4))) Put(key, L"Fw_IlmR", B2W(d));
    if (NT_SUCCESS(NvtReadBytes(s, NT_R_DLM_CHECKSUM, d, 4))) Put(key, L"Fw_DlmR", B2W(d));
    /* golden registers (should equal Fw_IlmC/Fw_DlmC if the bank write landed correctly) */
    if (NT_SUCCESS(NvtReadBytes(s, NT_G_ILM_CHECKSUM, d, 4))) Put(key, L"Fw_IlmGrb", B2W(d));
    if (NT_SUCCESS(NvtReadBytes(s, NT_G_DLM_CHECKSUM, d, 4))) Put(key, L"Fw_DlmGrb", B2W(d));
}

/* eng_reset at boot only (OEM nt36xxx.c:576-582, :3079). v29: the pause after it is 10 ms "after POR"
 * (OEM nt36xxx.c:3086-3087, RR nt36xxx.c:1301); parameter BootEngMs (1 = exactly v27). */
static VOID FwEngReset(_In_ PRB_SPI *s, _In_ ULONG ms)
{
    NvtWrite8(s, NT_ENG_RST_ADDR, 0x5A);   /* as in nvt_ts_probe before the download */
    SleepMs(ms);
}

/* compare SRAM with the file for one section: reads in 32 B windows, aligned (do not cross 0x80).
 * bad = number of differing bytes (0xFFFFFFFF = SPI error), first = address of the first difference,
 * eg = (expected << 8) | read for the first difference */
static VOID FwVerifyPart(_In_ PRB_SPI *s, _In_reads_(asize) const UCHAR *fw, _In_ ULONG asize,
                         _In_ const NT_BIN *b, _Out_ ULONG *bad, _Out_ ULONG *first, _Out_ ULONG *eg)
{
    ULONG a = b->SRAM_addr, end = b->SRAM_addr + b->size, n, k, off;
    UCHAR buf[32];

    *bad = 0; *first = 0xFFFFFFFF; *eg = 0;
    while (a < end) {
        n = 32 - (a & 31);
        if (n > end - a) n = end - a;
        off = b->BIN_addr + (a - b->SRAM_addr);
        if (off + n > asize) { *bad = 0xFFFFFFFE; return; }
        if (!NT_SUCCESS(NvtReadBytes(s, a, buf, n))) { *bad = 0xFFFFFFFF; return; }
        for (k = 0; k < n; k++) {
            if (buf[k] != fw[off + k]) {
                if (*first == 0xFFFFFFFF) { *first = a + k; *eg = ((ULONG)fw[off + k] << 8) | buf[k]; }
                (*bad)++;
            }
        }
        a += n;
    }
}

/* nvt_get_fw_info + nvt_read_pid; writes NF_* to the registry. Returns TRUE if FW is alive (ver+~ver=0xFF). */
static BOOLEAN FwGetInfo(_In_ PRB_SPI *s, _In_ WDFKEY key)
{
    UCHAR d[40], p[4];
    ULONG retry;
    BOOLEAN ok;
    for (retry = 0; retry < 4; retry++) {
        if (!NT_SUCCESS(NvtReadBytes(s, NT_EVENT_BUF | NVT_EVB_FWINFO, d, 38))) { Put(key, L"NF_err", 1); return FALSE; }
        if (((ULONG)d[0] + (ULONG)d[1]) == 0xFF) break;
    }
    ok = (((ULONG)d[0] + (ULONG)d[1]) == 0xFF);
    Put(key, L"NF_ver",  d[0]);
    Put(key, L"NF_bar",  d[1]);
    Put(key, L"NF_x",    d[2]);
    Put(key, L"NF_y",    d[3]);
    Put(key, L"NF_absX", ((ULONG)d[4] << 8) | d[5]);
    Put(key, L"NF_absY", ((ULONG)d[6] << 8) | d[7]);
    Put(key, L"NF_casc", d[33] & 0x01);
    Put(key, L"NF_ok",   ok ? 1UL : 0UL);

    if (NT_SUCCESS(NvtReadBytes(s, NT_EVENT_BUF | NVT_EVB_PROJECTID, p, 2)))
        Put(key, L"NF_pid", ((ULONG)p[1] << 8) | p[0]);
    return ok;
}

/* v12: polling of touch points from EVENT_BUF (~60 s or until enough touches are collected).
 * Point format (nvt_ts_work_func): 6 bytes per finger from EVENT_BUF:
 *   [0] bits[7:3]=id, bits[2:0]=state (1=enter,2=move); [1,2]=x hi,lo; [3,4]=y hi,lo; [5]=width. */
static VOID FwPollTouch(_In_ WDFKEY key, _In_ PRB_SPI *s)
{
    UCHAR buf[60];
    ULONG i, f, pos, id, state, x, y;
    ULONG poll = 0, touch = 0, lastId = 0, lastX = 0, lastY = 0;
    ULONG maxX = 0, maxY = 0, raw0 = 0, flush = 0;

    Put(key, L"Tc_Begin", 1);
    for (i = 0; i < 6000; i++) {           /* up to ~60 s */
        poll++;
        if (NT_SUCCESS(NvtReadBytes(s, NT_EVENT_BUF, buf, 48))) {   /* 8 fingers × 6 B */
            if (raw0 == 0) raw0 = ((ULONG)buf[0] << 24) | ((ULONG)buf[1] << 16) | ((ULONG)buf[2] << 8) | buf[3];
            for (f = 0; f < 8; f++) {
                pos = 6 * f;
                id = (ULONG)buf[pos] >> 3;
                state = (ULONG)buf[pos] & 0x07;
                if (id < 1 || id > NVT_MAX_ID) continue;
                if (state == 1 || state == 2) {
                    x = ((ULONG)buf[pos + 1] << 8) | buf[pos + 2];
                    y = ((ULONG)buf[pos + 3] << 8) | buf[pos + 4];
                    touch++;
                    lastId = id; lastX = x; lastY = y;
                    if (x > maxX) maxX = x;
                    if (y > maxY) maxY = y;
                    flush = 1;
                }
            }
        }
        if (flush || (i % 25) == 0) {
            Put(key, L"Tc_Poll", poll);  Put(key, L"Tc_Cnt", touch);
            Put(key, L"Tc_Id", lastId);  Put(key, L"Tc_X", lastX);  Put(key, L"Tc_Y", lastY);
            Put(key, L"Tc_MaxX", maxX);  Put(key, L"Tc_MaxY", maxY);  Put(key, L"Tc_Raw", raw0);
            flush = 0;
        }
        if (touch >= 150) break;           /* enough evidence — exit early */
        SleepMs(10);
    }
    Put(key, L"Tc_Poll", poll);  Put(key, L"Tc_Cnt", touch);
    Put(key, L"Tc_Id", lastId);  Put(key, L"Tc_X", lastX);  Put(key, L"Tc_Y", lastY);
    Put(key, L"Tc_MaxX", maxX);  Put(key, L"Tc_MaxY", maxY);  Put(key, L"Tc_Raw", raw0);
    Put(key, L"Tc_Done", 1);
}

/* v29: parameters of one download (input) and bootloader reset diagnostics (output) */
typedef struct _FW_OPT {
    ULONG   Swrst;      /* address for 0x69: 0x1FB43E (OEM) or 0x3F0FE (v27) */
    BOOLEAN Eng;        /* eng_reset before 0x69 — boot only */
    ULONG   EngMs;      /* pause after eng_reset */
    BOOLEAN BrRst;      /* read RESET_COMPLETE right after 0x69 (live paths only) */
    ULONG   BrId;       /* out: chip-id right after 0x69 + 5 ms (last attempt) */
    ULONG   BrRstV;     /* out: RESET_COMPLETE right after 0x69 (0xFFFFFFFF = not read) */
} FW_OPT;

/* full download cycle (hw_crc, cascade/auto-copy). *dlErr=0 ok */
static VOID FwDownloadHwCrc(_In_ PRB_SPI *s, _In_ WDFKEY key, _In_reads_(asize) const UCHAR *fw,
                            _In_ ULONG fwsize, _In_ ULONG asize, _In_reads_(part) const NT_BIN *bm,
                            _In_ ULONG part, _In_ ULONG cascade2nd, _Inout_ FW_OPT *o, _Out_ LONG *dlErr)
{
    ULONG ok = 0, bad, first, eg;
    NTSTATUS st;
    UCHAR rstVal = 0;

    *dlErr = -1;

    /* v10: ONE clean attempt (no A->B contamination), eng-reset as in Linux, write in mode B (chunks within a 128-B page — die0 verified in v9). */
    if (o->Eng) FwEngReset(s, o->EngMs);   /* v27: watchdog L1 — without eng_reset (like nvt_update_firmware in Linux) */
    (VOID)FwBootloaderReset(s, o->Swrst);
    /* v29: proof of bootloader reset — chip-id (like OEM chip-trim after 0x69) and, on live paths, RESET_COMPLETE */
    o->BrId = FwReadChipId(s);
    o->BrRstV = o->BrRst ? FwReadRst(s) : 0xFFFFFFFFUL;
    Put(key, L"Fw_BrAddr", o->Swrst);
    Put(key, L"Fw_BrId", o->BrId);
    Put(key, L"Fw_BrRst", o->BrRstV);
    FwSetBldHwCrc(s, bm);

    if (cascade2nd) FwTxAutoCopyMode(s);
    Put(key, L"Fw_Method", 2);
    st = FwWriteFirmware(s, fw, fwsize, asize, bm, part, 2);   /* v11: streaming burst */
    Put(key, L"Fw_WrErr", (ULONG)st);
    if (!NT_SUCCESS(st)) return;
    if (cascade2nd) Put(key, L"Fw_AutoCopy", (ULONG)FwWaitAutoCopy(s));

    /* compare die0 SRAM (ILM and DLM) with the file */
    FwVerifyPart(s, fw, asize, &bm[0], &bad, &first, &eg);
    Put(key, L"Fw_IlmBad", bad); Put(key, L"Fw_IlmFst", first); Put(key, L"Fw_IlmEG", eg);
    FwVerifyPart(s, fw, asize, &bm[1], &bad, &first, &eg);
    Put(key, L"Fw_DlmBad", bad); Put(key, L"Fw_DlmFst", first); Put(key, L"Fw_DlmEG", eg);

    FwCrcEnable(s);
    FwBootReady(s);

    rstVal = FwCheckResetState(s, RST_STATE_REK, &ok);   /* v17: wait for REK (scan started), not just INIT */
    Put(key, L"Fw_Rst", rstVal);
    gLastFwRst = rstVal;                                 /* v27: for Wd_BootFwRst */
    FwReadBldCrc(s, key);
    if (ok) *dlErr = 0;
}

/* download entry point: file read, parser, cycle, get_fw_info. Returns TRUE if FW is alive.
 * v27: doEng (eng_reset in every attempt), maxAtt (number of attempts), stop (check between attempts), *outDlErr. */
static BOOLEAN DoFlashEx(_In_ WDFKEY key, _In_ PRB_SPI *s, _Inout_ FW_OPT *o, _In_ ULONG maxAtt,
                         _In_opt_ volatile LONG *stop, _Out_opt_ LONG *outDlErr)
{
    PUCHAR fw = NULL;
    ULONG fwsize = 0, asize = 0, part = 0, casc = 0, infoSec = 0, nws;
    NT_BIN *bm = NULL;
    NTSTATUS st;
    LONG pr, dlErr = -1;
    BOOLEAN fwUp = FALSE;

    if (outDlErr != NULL) *outDlErr = -1;
    st = FwRead(&fw, &fwsize, &asize);
    Put(key, L"Fw_Open", (ULONG)st);
    if (!NT_SUCCESS(st)) return FALSE;
    Put(key, L"Fw_Size", fwsize);

    nws = FwNeedWriteSize(fw, fwsize);
    Put(key, L"Fw_WrSize", nws);
    if (nws >= 4096 && nws <= fwsize) {
        Put(key, L"Fw_BinVer", fw[nws - 4096]);
        Put(key, L"Fw_BinBar", fw[nws - 4096 + 1]);
    }

    bm = (NT_BIN *)ExAllocatePool2(POOL_FLAG_NON_PAGED, FW_MAX_PART * sizeof(NT_BIN), PRB_POOL_TAG);
    if (bm == NULL) { Put(key, L"Fw_Open", 0xE100); ExFreePoolWithTag(fw, PRB_POOL_TAG); return FALSE; }

    pr = FwParse(fw, fwsize, asize, bm, &part, &casc, &infoSec);
    Put(key, L"Fw_Parse", (ULONG)pr);
    Put(key, L"Fw_End",   B2W(&fw[0]));
    Put(key, L"Fw_Casc",  casc);
    Put(key, L"Fw_Info",  infoSec);
    Put(key, L"Fw_Part",  part);
    if (pr == 0 && part >= 2) {
        Put(key, L"Fw_IlmS", bm[0].SRAM_addr); Put(key, L"Fw_IlmL", bm[0].size); Put(key, L"Fw_IlmC", bm[0].crc);
        Put(key, L"Fw_DlmS", bm[1].SRAM_addr); Put(key, L"Fw_DlmL", bm[1].size); Put(key, L"Fw_DlmC", bm[1].crc);
    }

    if (pr == 0) {
        /* v17: download retry (like nvt_update_firmware, up to 3 attempts). Sometimes the chip gets stuck in INIT
         * (NF_ok=1 but scan does not start -> Th_Touch=0). Re-download until FW is alive AND REK is reached.
         * FwDownloadHwCrc itself does eng_reset+bootloader_reset at the start, so a retry is safe. */
        ULONG attempt;
        for (attempt = 1; attempt <= maxAtt; attempt++) {
            FwDownloadHwCrc(s, key, fw, fwsize, asize, bm, part, casc, o, &dlErr);
            fwUp = FwGetInfo(s, key);
            Put(key, L"Fw_Attempt", attempt);
            if (fwUp && dlErr == 0) break;     /* NF_ok && REK reached */
            if (stop != NULL && *stop != 0) break;   /* v27: thread stop */
            SleepMs(20);
        }
        Put(key, L"Fw_DlErr", (ULONG)dlErr);
    }
    if (outDlErr != NULL) *outDlErr = dlErr;

    ExFreePoolWithTag(bm, PRB_POOL_TAG);
    ExFreePoolWithTag(fw, PRB_POOL_TAG);
    return fwUp;
}

/* v29: SWRST address from Services\pipaprobe\Parameters\<name>; only 0x1FB43E or 0x3F0FE accepted, otherwise def */
static ULONG PrbSwrstParam(_In_ PCWSTR name, _In_ ULONG def)
{
    ULONG v = PrbReadParam(name, def);
    return (v == NT_SWRST_SIF_ADDR || v == NT_SWRST_N8_ADDR) ? v : def;
}

/* boot path (v21..v28): eng_reset, up to 3 attempts. v29: v27 behaviour — 0x69 to BootSwrst (default 0x3F0FE:
 * after UEFI the chip is in ROM, eng_reset has already stopped the MCU, so 0x69 resets nothing here); pause after eng_reset BootEngMs (10). */
static BOOLEAN DoFlash(_In_ WDFKEY key, _In_ PRB_SPI *s)
{
    FW_OPT o;
    RtlZeroMemory(&o, sizeof(o));
    o.Swrst = PrbSwrstParam(L"BootSwrst", NT_SWRST_N8_ADDR);
    o.Eng = TRUE;
    o.EngMs = PrbReadParam(L"BootEngMs", 10);
    if (o.EngMs < 1) o.EngMs = 1;
    if (o.EngMs > 50) o.EngMs = 50;
    o.BrRst = FALSE;
    Put(key, L"Fw_EngMs", o.EngMs);
    return DoFlashEx(key, s, &o, 3, NULL, NULL);
}

/* v29: diagnostics of a re-download over a live FW (step by step; L1/L2 separate, because DoFlashEx overwrites Fw_* on every attempt) */
typedef struct _FW_LD {
    ULONG Addr;                          /* Fw_SwrstAddr: address of 0xAA/0x69 in this re-download */
    ULONG WdtIdle;                       /* Fw_WdtIdle: WDT trigger with FE -> 0xAA before everything (1 ok, 2 SPI error) */
    ULONG FePre;                         /* Fw_FePre: 1 = chip-id FEFEFE or RESET_COMPLETE FE before the download */
    ULONG IdleRc, IdleId;                /* Fw_IdleRc (0 not sent, 1 ok, 2 SPI error), Fw_IdleId (chip-id after 0xAA) */
    ULONG TrimTries, TrimOk, TrimId;     /* Fw_TrimTries (0 not run, 1..5), Fw_TrimOk, Fw_TrimId */
    ULONG L1Rst, L1Nf, L1Id, L1Br;       /* after L1: RESET_COMPLETE, FWINFO ok, chip-id, chip-id right after 0x69 */
    ULONG L2IdleRc, L2Trim, L2Rst, L2Nf, L2Id, L2Br;   /* L2Trim = (ok << 8) | attempts */
    ULONG IdleCnt, TrimCnt;              /* over the device lifetime (not reset by FwLdBegin) */
} FW_LD;

static VOID FwLdBegin(_Inout_ FW_LD *ld, _In_ ULONG addr)
{
    ULONG ic = ld->IdleCnt, tc = ld->TrimCnt;
    RtlZeroMemory(ld, sizeof(*ld));
    ld->IdleCnt = ic; ld->TrimCnt = tc;
    ld->Addr = addr;
}

static VOID FwLdPut(_In_ WDFKEY key, _In_ const FW_LD *ld)
{
    Put(key, L"Fw_SwrstAddr", ld->Addr);
    Put(key, L"Fw_WdtIdle", ld->WdtIdle);
    Put(key, L"Fw_FePre", ld->FePre);
    Put(key, L"Fw_IdleRc", ld->IdleRc);
    Put(key, L"Fw_IdleId", ld->IdleId);
    Put(key, L"Fw_TrimTries", ld->TrimTries);
    Put(key, L"Fw_TrimOk", ld->TrimOk);
    Put(key, L"Fw_TrimId", ld->TrimId);
    Put(key, L"Fw_L1Rst", ld->L1Rst);
    Put(key, L"Fw_L1Nf", ld->L1Nf);
    Put(key, L"Fw_L1Id", ld->L1Id);
    Put(key, L"Fw_L1Br", ld->L1Br);
    Put(key, L"Fw_L2IdleRc", ld->L2IdleRc);
    Put(key, L"Fw_L2Trim", ld->L2Trim);
    Put(key, L"Fw_L2Rst", ld->L2Rst);
    Put(key, L"Fw_L2Nf", ld->L2Nf);
    Put(key, L"Fw_L2Id", ld->L2Id);
    Put(key, L"Fw_L2Br", ld->L2Br);
    Put(key, L"Fw_IdleCnt", ld->IdleCnt);
    Put(key, L"Fw_TrimCnt", ld->TrimCnt);
}

/* v29: check before a download over a live FW. chip-id FEFEFE or RESET_COMPLETE = FE -> 0xAA (15 ms) + chip-trim,
 * like OEM WDT recovery (nt36xxx.c:1811-1814) and chip-trim (nt36xxx.c:2074-2160). TRUE = chip-id 0x326503. */
static BOOLEAN FwLivePrep(_In_ PRB_SPI *s, _Inout_ FW_LD *ld, _In_ ULONG cid, _In_ ULONG rst)
{
    if (cid == 0xFEFEFEUL || rst == 0xFEUL) {
        ld->FePre = 1;
        ld->IdleRc = FwSwResetIdle(s, ld->Addr); ld->IdleCnt++;
        ld->IdleId = FwReadChipId(s);
        ld->TrimOk = FwChipTrim(s, ld->Addr, &ld->TrimTries, &ld->TrimId) ? 1UL : 0UL; ld->TrimCnt++;
        return ld->TrimOk ? TRUE : FALSE;
    }
    return (cid == NT_CHIP_ID) ? TRUE : FALSE;
}

/* v29: download over a live FW (like OEM resume: nvt_update_firmware, nt36xxx.c:3898-3913; fw_update.c:671-743).
 * L1: 0x69 to ld->Addr without eng_reset, 3 attempts (OEM retry > 2). L2: 0xAA + chip-trim + 3 attempts, also without eng_reset
 * (neither OEM nor Linux sends eng_reset to a live chip: nt36xxx.c:3079, probe only). Returns (step << 4) | ok. */
static ULONG FwLiveFlash(_In_ WDFKEY key, _In_ PRB_SPI *s, _Inout_ FW_LD *ld, _In_opt_ volatile LONG *stop)
{
    FW_OPT o;
    LONG dlErr = -1;
    BOOLEAN fwUp;
    ULONG step = 1, ok = 0, tries = 0, tid = 0;

    RtlZeroMemory(&o, sizeof(o));
    o.Swrst = ld->Addr; o.Eng = FALSE; o.BrRst = TRUE;
    fwUp = DoFlashEx(key, s, &o, 3, stop, &dlErr);
    if (fwUp && dlErr == 0) ok = 1;
    ld->L1Rst = FwReadRst(s); ld->L1Nf = fwUp ? 1UL : 0UL; ld->L1Id = FwReadChipId(s); ld->L1Br = o.BrId;
    if (!ok && (stop == NULL || *stop == 0)) {
        step = 2;
        ld->L2IdleRc = FwSwResetIdle(s, ld->Addr); ld->IdleCnt++;
        ld->TrimCnt++;
        if (FwChipTrim(s, ld->Addr, &tries, &tid)) {
            ld->L2Trim = 0x100UL | tries;
            o.BrId = 0;
            fwUp = DoFlashEx(key, s, &o, 3, stop, &dlErr);
            if (fwUp && dlErr == 0) ok = 1;
            ld->L2Nf = fwUp ? 1UL : 0UL; ld->L2Br = o.BrId;
        } else {
            ld->L2Trim = tries;
        }
        ld->L2Rst = FwReadRst(s); ld->L2Id = FwReadChipId(s);
    }
    return (step << 4) | ok;
}

/* =================== HID touchscreen (v16: hidclass + mshidkmdf) =================== */
#define RID_FINGER  0x01
#define RID_DEVCAPS 0x08

/* one finger contact (05 0D 09 22 + Logical Collection), X max=17999, Y max=28799 */
#define NT_FINGER \
    0x05,0x0D, 0x09,0x22, 0xA1,0x02, \
        0x09,0x42, 0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x01, 0x81,0x02, \
        0x09,0x32, 0x81,0x02, \
        0x09,0x47, 0x81,0x02, \
        0x95,0x05, 0x81,0x03, \
        0x75,0x08, 0x09,0x51, 0x95,0x01, 0x81,0x02, \
        0x05,0x01, 0x26,0x4F,0x46, 0x75,0x10, 0x09,0x30, 0x81,0x02, \
        0x26,0x7F,0x70, 0x09,0x31, 0x81,0x02, \
    0xC0

static const UCHAR gRpt[] = {
    0x05,0x0D, 0x09,0x04, 0xA1,0x01,     /* Digitizer / Touch Screen / App */
        0x85, RID_FINGER,
        NT_FINGER, NT_FINGER, NT_FINGER, NT_FINGER, NT_FINGER,
        NT_FINGER, NT_FINGER, NT_FINGER, NT_FINGER, NT_FINGER,
        0x05,0x0D, 0x09,0x54, 0x75,0x08, 0x95,0x01, 0x81,0x02,   /* Contact Count */
        0x85, RID_DEVCAPS, 0x09,0x55, 0x25,0x0A, 0xB1,0x02,      /* Max Contacts=10 (Feature) */
    0xC0
};

#pragma pack(push,1)
typedef struct { UCHAR flags; UCHAR contactId; USHORT x; USHORT y; } HID_FINGER; /* flags: b0 tip, b1 inrange, b2 confidence */
typedef struct { UCHAR reportId; HID_FINGER c[10]; UCHAR contactCount; } HID_TOUCH_RPT;
#pragma pack(pop)

/* pen-01: second top-level collection, appended after gRpt only when PenOn */
static const UCHAR gPenRpt[] = { PEN_REPORT_DESC };
C_ASSERT(sizeof(HID_PEN_RPT) == PEN_RPT_LEN);

/* HID descriptor (over gRpt) + identification — for IOCTL_HID_GET_* */
static const HID_DESCRIPTOR gHidDescriptor = {
    sizeof(HID_DESCRIPTOR),
    HID_HID_DESCRIPTOR_TYPE,
    HID_REVISION,
    0,                                /* bCountry */
    1,                                /* bNumDescriptors */
    { HID_REPORT_DESCRIPTOR_TYPE, (USHORT)sizeof(gRpt) }
};
static const USHORT gVendorID  = 0x0603;   /* Novatek */
static const USHORT gProductID = 0x5976;
static const USHORT gVersionID = 0x0012;
static const WCHAR  gManufacturer[] = L"Novatek";
static const WCHAR  gProduct[]      = L"NT36532";
static const WCHAR  gSerial[]       = L"pipa";

typedef struct _PRB_CTX {
    WDFDEVICE Device;
    PUCHAR Se, Cs;
    PRB_SPI Spi;
    BOOLEAN FwUp;
    WDFQUEUE ReportQueue;              /* manual: parking of IOCTL_HID_READ_REPORT */
    BOOLEAN Started;                   /* polling thread is running */
    PVOID ThreadObj;
    KEVENT StopEvt;
    volatile LONG Stop;
    ULONG PollCnt, TouchCnt, SubCnt;
    ULONG FrameCnt, StartMs, RdErr;
    ULONG LastFrMs, LastTouchMs, Raw0, Raw1;   /* v22 */
    ULONG WdCnt, WdWhy, WdMs, WdFwBad, WdFdCnt; BOOLEAN WdEsd; ULONG WdEsdMs;
    PUCHAR G39; ULONG G39Prev, G39Edges, G39LastMs, G39Hi;            /* v23: touch INT pin */
    ULONG ChkId, ChkRst, ChkFw, FeFirstMs, FePolls;                    /* v23 */
    ULONG IrqRd, IrqFd;                                                /* v24 */
    ULONG IrqLat, IcOld, IcNew;                                        /* v25 */
    ULONG PrevMask; USHORT PrevXs[10], PrevYs[10]; BOOLEAN LiftPending; ULONG LiftCnt, LiftDrop;  /* v26 */
    ULONG PalmOn, PalmMask, PalmCnt, WMax;   /* 1.0.0.54: PalmReject; contacts the firmware called a palm; their count; largest finger width */
    /* v27: watchdog (W65) */
    ULONG WdMode, WdState, WdTrig, WdWould, WdOk, WdReFail, WdSpiBad, WdWhyM, WdSusp;
    BOOLEAN WdFast, WdPendOk, WdBootSaved;
    ULONG WdTrigMs, WdA0FirstMs, WdDurMs, WdAliveMs, WdNextMs, WdLastOkMs, WdLastChkMs, WdHi0, WdNoLat0;
    ULONG WdPreRst, WdPreFw, WdPreId, WdRst6a, WdRst6b, WdEv[4], WdIntHi, WdRdNoLat, WdLastFrAge;
    ULONG WdStep, WdResRst, WdResNf, WdHist, WdA3Quiet, WdBootFwRst, WdBootNfOk;
    /* v28: power, forced re-download, WdForce, WDT */
    volatile LONG PauseReq;            /* D0Exit -> 1, D0Entry -> 0 */
    volatile LONG ReflashReq;          /* RL_WHY_* (D0, RESTART) — executed by the thread */
    volatile LONG FlAbort;             /* abort the download between attempts (pause/stop) */
    KEVENT WakeEvt;                    /* synchronization: wake the thread from pause */
    KEVENT PausedEvt;                  /* notification: thread is paused */
    BOOLEAN Paused, TmrHeld;
    volatile LONG D0EntryCnt, D0ExitCnt;
    ULONG D0EntryPrev, D0EntryMs, D0ExitTarget, D0ExitMs, D0ExitLate, D0ExitAckMs;
    ULONG PauseCnt, PausedMs, BootPrep;
    ULONG RlCnt, RlOk, RlFail, RlRc, RlWhy, RlWhyBits, RlWhyAll, RlMs, RlDurMs, RlPreId, RlPreRst, RlResRst, RlResNf;
    ULONG RlRetryN, RlRetryAt, RlRetryWhy, RlSkip, RlDefer;
    ULONG LastFlashMs, FailRun, Dead, DeadMs, DeadCnt; BOOLEAN DeadIdle;   /* limit and "touch dead" */
    ULONG WfSeen, WfRc, WfDone;
    ULONG BadRun, BadReads, LastGoodMs, WdtGraceMs, WdtLastMs, WdtTrig, WdtOk, WdtFail;
    ULONG WdtWould, WdtOff, WdtState, WdtPreRaw, WdtPreRun;
    /* v29 */
    FW_LD Ld;                          /* step-by-step diagnostics of the last re-download over a live FW */
    BOOLEAN SpiReady;                  /* SpiProbe initialised SE4 (the thread can start in Wd_Dead without FW) */
    ULONG DeadBoot;                    /* 1 = the thread started in Wd_Dead because PrepareHardware did not bring FW up */
    BOOLEAN WdtFe;                     /* WDT trigger: EVENT_BUF[0] = 0xFE -> 0xAA first */
    ULONG WdtFeIdle, WdAbort, ChipRecov;
    ULONG DgCnt, DgMs, DgAddr, DgPreId, DgPreRst, DgIdleRc, DgIdleId, DgIdleRst, DgTries, DgId, DgRst, DgNf, DgRc;
    /* v30: measurement marks */
    volatile LONG EvSeq;               /* event ring: total count (Ev_Idx); slot = (seq - 1) & 7 */
    ULONG EvK[8], EvMs[8];
    LONGLONG EvFt[8];
    ULONG GoodReads;                   /* good (not FD/FE/0x77) EVENT_BUF reads on INT */
    ULONG SerStartMs, SerPreGoodMs, SerLogged, WdtFirstBadMs, WdtPreGoodMs;
    volatile LONG FrArmFlash, FrArmDisp;
    ULONG FirstFrFlashMs, FirstFrDispMs, LastFlashWhy;
    /* v30: display */
    PVOID DispHandle;
    LONG DispRegSt;
    volatile LONG DispState;           /* -1 = not known yet (before the first callback call), 0 off, 1 on, 2 dimmed */
    ULONG DispInit;
    volatile LONG DispCbCnt, DispOnReq, DispOffReq, DispOnCnt, DispOffCnt, DispDimCnt;
    ULONG DispOnMs, DispOffMs, DispDimMs;
    LONGLONG DispOnFt, DispOffFt;
    ULONG OffPollMs, OffWaits;         /* 1.0.0.54: poll step while the display is off (0 = no slow poll), how many such waits */
    KEVENT DispEvt;                    /* synchronization: wake the thread from "sleep" (suspend) */
    ULONG CkPhase, CkT0, CkBad0, CkGood0, CkCnt, CkMs, CkId, CkId2, CkRst, CkRaw0, CkVerdict, CkDoneMs;
    ULONG CkSick, CkFlash, CkCancel, CkDefer, CkSkip, CkFl0, CkGoodP; BOOLEAN CkPend, CkDeferred;
    BOOLEAN Susp, SuspRetry;           /* SuspRetry: suspend deferred by the 30 s limit, retry as soon as allowed */
    ULONG SuspCnt, SuspRc, SuspMs, SuspSkip, SuspSkipWhy, SuspIrqSec, SuspIrqCur, SuspIrqFirstMs;
    ULONG ResCnt, ResRc, ResMs, ResReadyMs, ResWhy, ResOk, ResFail, ResAbort, ResBypass, ResDefer, ResDelay;
    /* v31: sparse heartbeat (event-driven write), safe DispCheck */
    volatile LONG HbReq;               /* HB_EV_* bits: important event — write at the first opportunity (also in sleep) */
    volatile LONG HbSoft;              /* HB_EV_* bits: soft event (SPI error) — only with the screen on */
    ULONG HbLastMs, HbEvMs, HbCnt, HbEvCnt, HbWhy, HbPeriod, HbRdErr0, HbNowCnt;
    ULONG RlNoop, CkIdLog, CkWould, CkWdOff, CkRecheck;
    /* pen-01: everything below works only with PenOn (Parameters\PenEnable=1 at DeviceAdd time) */
    BOOLEAN PenOn;                     /* PenMode = 1: HID Pen + command 0x7B */
    BOOLEAN PenWatch;                  /* pen-mode: PenMode = 2, accounting only (no HID pen, no write to the chip) */
    ULONG PenMode;                     /* applied mode (PEN_MODE_*), to the registry as Pen_On */
    ULONG PenEnable;                   /* pen-sprint: raw Parameters\PenEnable (value absent = 1), also written to Pen_Enable */
    BOOLEAN PenPend;                   /* PenRpt not delivered (no parked read) */
    BOOLEAN PenAckWait;                /* 0x7B written, waiting for HOST_CMD to clear */
    PEN_STATE Pen;
    HID_PEN_RPT PenRpt;
    ULONG PenDue, PenTry, PenArmT0, PenArmWhy;                     /* 0 = command not scheduled */
    ULONG PenArms, PenCmdCnt, PenCmdAck, PenCmdFail, PenCmdSpi, PenCmdSkip, PenCmdMs, PenCmdRst, PenCmdLast, PenCmdTries;
    ULONG PenData, PenNone, PenId, PenUnk, PenUnkFmt, PenRange, PenLastMs, PenSub, PenDrop, PenLift, PenStale;
    ULONG PenCsOk, PenCsBad, PenPtCsOk, PenPtCsBad, PenPMax, PenDMax, PenBtnOr, PenBat, PenRaw[4];
    ULONG PenScrOff;                   /* pen-mode Z1: pen frames while the screen is off (DispState 0), mode 1 — no reports */
    PEN_DOCK Dock;                     /* D2-2: pen Hall, debounce */
    PEN_RATE PenRate;                  /* D2-2: frame rate in range */
    PUCHAR Hall;                       /* D2-2: TLMM WEST GPIO136..138 (3 pages), PAGE_READONLY; NULL = not mapped */
    ULONG DockMode, HallCfg0, HallCfg1, HallOk, HallSamples, HallLastMs, PenDockFr, PenDockSup;
    BOOLEAN HallEn;                    /* U1: Parameters\PenHall = 1 (default 0 = TLMM WEST is not mapped at all) */
    BOOLEAN HallPend;                  /* U1: Hall_Pend = 1 written, the first IN read has not completed yet */
    ULONG HallSkip;                    /* U1: Hall_Pend left over from last time — Hall skipped (Hall_Skip 1) */
    LONG PenTxMin, PenTxMax, PenTyMin, PenTyMax;
    HID_DESCRIPTOR PenHidDesc;         /* descriptor for RptBoth */
    UCHAR RptBoth[sizeof(gRpt) + sizeof(gPenRpt)];                 /* unchanged touch collection + pen collection */
    UCHAR PrevBuf[48];
    LONG LastSub, LastX, LastY, PrevDown;
    LONG DescCnt, RptCnt, AttrCnt, StrCnt, RdPendCnt, RdDoneCnt, FeatCnt;  /* HID diagnostics */
} PRB_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(PRB_CTX, PrbCtx)

/* ======================= v30: event ring and timestamps ======================= */
#define EV_WDT_BAD    1UL    /* start of a bad run (ms = first bad read; written when the run reached 10) */
#define EV_FL_START   2UL    /* aux = Fw_ReloadWhy (0x10 = boot DoFlash) */
#define EV_FL_END     3UL    /* aux = why << 8 | ok (bit0) | aborted (bit1) */
#define EV_DISP_ON    4UL    /* aux = previous state (0 off, 2 dimmed) */
#define EV_DISP_OFF   5UL    /* aux = previous state */
#define EV_FIRST_FR   6UL    /* aux: bit0 first frame after download, bit1 — after display-on */
#define EV_D0ENTRY    7UL    /* aux = PreviousState */
#define EV_D0EXIT     8UL    /* aux = TargetState */
#define EV_DISP_DIM   9UL    /* aux = previous state */
#define EV_DISP_CHK   10UL   /* aux = check verdict (Disp_ChkVerdict) */
#define EV_SUSP       11UL   /* aux = Susp_Rc (1 HOST_CMD 0x11 written, 2 SPI error) */
#define EV_RES        12UL   /* aux = Res_Rc & 0xFFFF (re-download rc) */
#define EV_SUSP_SKIP  13UL   /* aux = Susp_SkipWhy */
#define SER_MIN_BAD   10UL   /* run = >= 10 bad reads in a row (like WDT_BAD_RUN) */

static ULONG MsNow(VOID) { return (ULONG)(KeQueryInterruptTime() / 10000); }

/* FILETIME of the moment ms (driver ms, KeQueryInterruptTime): current system time minus (now - ms). */
static LONGLONG FtAt(_In_ ULONG ms)
{
    LARGE_INTEGER st;
    ULONG now = MsNow();
    KeQuerySystemTime(&st);
    return st.QuadPart - (LONGLONG)(LONG)(now - ms) * 10000LL;
}

/* event into the ring; any IRQL <= DISPATCH, any thread (slot via InterlockedIncrement).
 * The reader (heartbeat) may see a half-written slot — cosmetic only, overwritten once per 1 s. */
static VOID PrbEv(_Inout_ PRB_CTX *c, _In_ ULONG kind, _In_ ULONG aux, _In_ ULONG ms)
{
    LONG seq = InterlockedIncrement(&c->EvSeq);
    ULONG i = (ULONG)(seq - 1) & 7;
    c->EvMs[i] = ms;
    c->EvFt[i] = FtAt(ms);
    c->EvK[i] = (kind & 0xFF) | ((aux & 0xFFFF) << 8) | (((ULONG)seq & 0xFF) << 24);
}

static VOID PutQ(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ LONGLONG Val)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignValue(Key, &n, REG_QWORD, sizeof(Val), &Val);
}

/* ======================= v31: sparse heartbeat ======================= */
#define HB_DEF_SEC       60UL        /* Parameters\HbSec: write period, 1..600 s */
#define HB_MAX_SEC       600UL
#define HB_EV_GAP_MS     1000UL      /* event writes — at most once per 1 s */
#define HB_SOFT_GAP_MS   5000UL      /* soft (SPI error) — at most once per 5 s and only with the screen on */
#define HB_EV_DISP_OFF   0x001UL
#define HB_EV_DISP_ON    0x002UL
#define HB_EV_FLASH      0x004UL     /* end of a download (any) */
#define HB_EV_FIRST_FR   0x008UL     /* first frame after download / display-on */
#define HB_EV_HBNOW      0x010UL     /* Parameters\HbNow */
#define HB_EV_RDERR      0x020UL     /* soft: SPI read error in the thread */
#define HB_EV_SUSP       0x040UL     /* entering and leaving suspend */
#define HB_EV_D0         0x080UL     /* D0Entry */
#define HB_EV_START      0x100UL     /* start of the polling thread */
#define HB_EV_PEN        0x200UL     /* pen-01: pen command summary (PenOn only) */

static VOID PrbHbKick(_Inout_ PRB_CTX *c, _In_ ULONG ev) { (VOID)InterlockedOr(&c->HbReq, (LONG)ev); }

/* screen off (or dimmed->off): "sleep" for the heartbeat — event writes only */
static BOOLEAN PrbScreenOff(_In_ const PRB_CTX *c) { return (c->DispState == 0) ? TRUE : FALSE; }

/* --- IOCTL_HID_* handlers (called from the default queue; <= DISPATCH_LEVEL) --- */

static NTSTATUS PrbHidGetDescriptor(_In_ PRB_CTX *c, _In_ WDFREQUEST Request)
{
    WDFMEMORY mem;
    NTSTATUS st = WdfRequestRetrieveOutputMemory(Request, &mem);   /* METHOD_NEITHER: buffer in Irp->UserBuffer */
    if (!NT_SUCCESS(st)) return st;
    if (c->PenOn) st = WdfMemoryCopyFromBuffer(mem, 0, &c->PenHidDesc, sizeof(c->PenHidDesc));
    else st = WdfMemoryCopyFromBuffer(mem, 0, (PVOID)&gHidDescriptor, sizeof(gHidDescriptor));
    if (NT_SUCCESS(st)) WdfRequestSetInformation(Request, sizeof(gHidDescriptor));
    return st;
}

static NTSTATUS PrbHidReportDescriptor(_In_ PRB_CTX *c, _In_ WDFREQUEST Request)
{
    WDFMEMORY mem;
    NTSTATUS st = WdfRequestRetrieveOutputMemory(Request, &mem);
    if (!NT_SUCCESS(st)) return st;
    if (c->PenOn) {
        st = WdfMemoryCopyFromBuffer(mem, 0, c->RptBoth, sizeof(c->RptBoth));
        if (NT_SUCCESS(st)) WdfRequestSetInformation(Request, sizeof(c->RptBoth));
        return st;
    }
    st = WdfMemoryCopyFromBuffer(mem, 0, (PVOID)gRpt, sizeof(gRpt));
    if (NT_SUCCESS(st)) WdfRequestSetInformation(Request, sizeof(gRpt));
    return st;
}

static NTSTATUS PrbHidAttributes(_In_ WDFREQUEST Request)
{
    PHID_DEVICE_ATTRIBUTES a;
    NTSTATUS st = WdfRequestRetrieveOutputBuffer(Request, sizeof(HID_DEVICE_ATTRIBUTES), (PVOID *)&a, NULL);
    if (!NT_SUCCESS(st)) return st;
    RtlZeroMemory(a, sizeof(*a));
    a->Size = sizeof(HID_DEVICE_ATTRIBUTES);
    a->VendorID = gVendorID;
    a->ProductID = gProductID;
    a->VersionNumber = gVersionID;
    WdfRequestSetInformation(Request, sizeof(HID_DEVICE_ATTRIBUTES));
    return STATUS_SUCCESS;
}

static NTSTATUS PrbHidString(_In_ WDFREQUEST Request)
{
    PIRP irp = WdfRequestWdmGetIrp(Request);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    ULONG id = (ULONG)((ULONG_PTR)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFF);
    const WCHAR *s;
    size_t n;
    switch (id) {
    case HID_STRING_ID_IMANUFACTURER: s = gManufacturer; break;
    case HID_STRING_ID_IPRODUCT:      s = gProduct;      break;
    case HID_STRING_ID_ISERIALNUMBER: s = gSerial;       break;
    default: return STATUS_INVALID_PARAMETER;
    }
    n = (wcslen(s) + 1) * sizeof(WCHAR);
    if (sp->Parameters.DeviceIoControl.OutputBufferLength < n) return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(irp->UserBuffer, s, n);
    irp->IoStatus.Information = n;
    return STATUS_SUCCESS;
}

/* GET_FEATURE report id 8 -> max contacts = 10 (reportBuffer[0]=id, [1]=data) */
static NTSTATUS PrbHidGetFeature(_In_ WDFREQUEST Request)
{
    PHID_XFER_PACKET pkt;
    WDF_REQUEST_PARAMETERS p;
    WDF_REQUEST_PARAMETERS_INIT(&p);
    WdfRequestGetParameters(Request, &p);
    if (p.Parameters.DeviceIoControl.OutputBufferLength < sizeof(HID_XFER_PACKET))
        return STATUS_BUFFER_TOO_SMALL;
    pkt = (PHID_XFER_PACKET)WdfRequestWdmGetIrp(Request)->UserBuffer;
    if (pkt == NULL || pkt->reportBuffer == NULL) return STATUS_INVALID_DEVICE_REQUEST;
    if (pkt->reportBuffer[0] == RID_DEVCAPS) {
        if (pkt->reportBufferLen < 2) return STATUS_INVALID_BUFFER_SIZE;
        pkt->reportBuffer[0] = RID_DEVCAPS;
        pkt->reportBuffer[1] = 10;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

/* default queue: mshidkmdf sends IOCTL_HID_* here as internal device control */
VOID PrbEvtInternalDeviceControl(_In_ WDFQUEUE Queue, _In_ WDFREQUEST Request,
                                 _In_ size_t OutputBufferLength, _In_ size_t InputBufferLength,
                                 _In_ ULONG IoControlCode)
{
    PRB_CTX *c = PrbCtx(WdfIoQueueGetDevice(Queue));
    NTSTATUS st;
    BOOLEAN pending = FALSE;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        InterlockedIncrement(&c->DescCnt); st = PrbHidGetDescriptor(c, Request); break;
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        InterlockedIncrement(&c->RptCnt);  st = PrbHidReportDescriptor(c, Request); break;
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        InterlockedIncrement(&c->AttrCnt); st = PrbHidAttributes(Request); break;
    case IOCTL_HID_GET_STRING:
        InterlockedIncrement(&c->StrCnt);  st = PrbHidString(Request); break;
    case IOCTL_HID_READ_REPORT:
        st = WdfRequestForwardToIoQueue(Request, c->ReportQueue);
        if (NT_SUCCESS(st)) { pending = TRUE; InterlockedIncrement(&c->RdPendCnt); }
        break;
    case IOCTL_HID_GET_FEATURE:
        InterlockedIncrement(&c->FeatCnt); st = PrbHidGetFeature(Request); break;
    case IOCTL_HID_SET_FEATURE:
        st = STATUS_SUCCESS; break;          /* input mode / latency — accept */
    default:
        st = STATUS_NOT_SUPPORTED; break;    /* WRITE_REPORT, ACTIVATE, DEACTIVATE, SEND_IDLE */
    }

    if (!pending) WdfRequestComplete(Request, st);
}

/* take the next parked read and complete it with a touch frame (called from the thread, PASSIVE) */
static BOOLEAN PrbCompleteRead(_Inout_ PRB_CTX *c, _In_ HID_TOUCH_RPT *rpt)
{
    WDFREQUEST req;
    PVOID out;
    size_t outLen;
    NTSTATUS st;

    st = WdfIoQueueRetrieveNextRequest(c->ReportQueue, &req);
    if (!NT_SUCCESS(st)) return FALSE;       /* no pending read — frame not delivered */

    st = WdfRequestRetrieveOutputBuffer(req, sizeof(HID_TOUCH_RPT), &out, &outLen);
    if (NT_SUCCESS(st) && outLen >= sizeof(HID_TOUCH_RPT)) {
        RtlCopyMemory(out, rpt, sizeof(HID_TOUCH_RPT));
        WdfRequestSetInformation(req, sizeof(HID_TOUCH_RPT));
        c->LastSub = 0;
        InterlockedIncrement(&c->RdDoneCnt);
        c->SubCnt++;
        WdfRequestComplete(req, STATUS_SUCCESS);
        return TRUE;
    }
    st = NT_SUCCESS(st) ? STATUS_BUFFER_TOO_SMALL : st;
    c->LastSub = (LONG)st;
    WdfRequestComplete(req, st);
    return FALSE;
}

/* =================== pen-01: pen (everything — from the polling thread only, PASSIVE, and only with PenOn) =================== */
#define PEN_CMD          0x7B        /* XM:1221, LX:1171, LN nt36xxx_ext_proc.c:48 */
#define PEN_CMD_ON       0x01        /* XM:1222 buf[2] = !!enable; LX:1172 !disable; LN:1334-1335 */
#define PEN_DELAY_MS     40UL        /* XM:1201 / LX:1162 msleep(35) before the command */
#define PEN_ACK_MS       20UL        /* LN nt36xxx_ext_proc.c:1010: 20 ms, then HOST_CMD must become 0 */
#define PEN_TRIES        5UL         /* LN:982 retry = 5 */
#define PEN_RDY_TRIES    25UL        /* FW not in REK..MAX yet: retry every 200 ms, up to 5 s */
#define PEN_RDY_MS       200UL
#define PEN_STALE_MS     1000UL      /* pen "in range" but no pen packets: release */
#define PEN_WHY_START    1UL
#define PEN_WHY_FLASH    2UL
#define PEN_WHY_L0       3UL         /* v27 watchdog, step L0: FW itself reached REK */
#define PEN_WHY_D0       4UL
#define PEN_WHY_DISPON   5UL

static VOID PrbPenPut(_In_ PRB_CTX *c, _In_ WDFKEY key)
{
    Put(key, L"Pen_Arms", c->PenArms);
    Put(key, L"Pen_ArmWhy", c->PenArmWhy);
    Put(key, L"Pen_CmdCnt", c->PenCmdCnt);
    Put(key, L"Pen_CmdAck", c->PenCmdAck);
    Put(key, L"Pen_CmdFail", c->PenCmdFail);
    Put(key, L"Pen_CmdSpi", c->PenCmdSpi);
    Put(key, L"Pen_CmdSkip", c->PenCmdSkip);
    Put(key, L"Pen_CmdTries", c->PenCmdTries);
    Put(key, L"Pen_CmdLast", c->PenCmdLast);
    Put(key, L"Pen_CmdRst", c->PenCmdRst);
    Put(key, L"Pen_CmdMs", c->PenCmdMs);
    Put(key, L"Pen_Data", c->PenData);
    Put(key, L"Pen_None", c->PenNone);
    Put(key, L"Pen_Id", c->PenId);
    Put(key, L"Pen_Unk", c->PenUnk);
    Put(key, L"Pen_UnkFmt", c->PenUnkFmt);
    Put(key, L"Pen_Range", c->PenRange);
    Put(key, L"Pen_LastMs", c->PenLastMs);
    Put(key, L"Pen_Sub", c->PenSub);
    Put(key, L"Pen_Drop", c->PenDrop);
    Put(key, L"Pen_Lift", c->PenLift);
    Put(key, L"Pen_Stale", c->PenStale);
    Put(key, L"Pen_CsOk", c->PenCsOk);
    Put(key, L"Pen_CsBad", c->PenCsBad);
    Put(key, L"Pen_PtCsOk", c->PenPtCsOk);
    Put(key, L"Pen_PtCsBad", c->PenPtCsBad);
    Put(key, L"Pen_PMax", c->PenPMax);
    Put(key, L"Pen_DMax", c->PenDMax);
    Put(key, L"Pen_BtnOr", c->PenBtnOr);
    Put(key, L"Pen_Bat", c->PenBat);
    Put(key, L"Pen_TxMin", (ULONG)c->PenTxMin);  /* signed: 0xffffffc4 = -60 */
    Put(key, L"Pen_TxMax", (ULONG)c->PenTxMax);
    Put(key, L"Pen_TyMin", (ULONG)c->PenTyMin);
    Put(key, L"Pen_TyMax", (ULONG)c->PenTyMax);
    Put(key, L"Pen_Raw0", c->PenRaw[0]);
    Put(key, L"Pen_Raw1", c->PenRaw[1]);
    Put(key, L"Pen_Raw2", c->PenRaw[2]);
    Put(key, L"Pen_Raw3", c->PenRaw[3]);
    Put(key, L"Pen_ScrOff", c->PenScrOff);       /* pen-mode Z1 */
    Put(key, L"Pen_Hz", c->PenRate.hz);          /* D2-2 */
    Put(key, L"Pen_HzMax", c->PenRate.hzMax);
    Put(key, L"Pen_GapMax", c->PenRate.gapMax);
    Put(key, L"Pen_DockFr", c->PenDockFr);
    Put(key, L"Pen_DockSup", c->PenDockSup);
    Put(key, L"Pen_Opt", (c->DockMode & 0xFF) | ((ULONG)c->Pen.btn2 << 8) | ((ULONG)c->Pen.tiltFlip << 16));
    Put(key, L"Hall_Ok", c->HallOk);
    Put(key, L"Hall_En", c->HallEn ? 1UL : 0UL);
    Put(key, L"Hall_Skip", c->HallSkip);
    Put(key, L"Hall_Cfg0", c->HallCfg0);
    Put(key, L"Hall_Cfg1", c->HallCfg1);
    Put(key, L"Hall_Raw", c->Dock.raw);
    Put(key, L"Hall_Dock", c->Dock.docked);
    Put(key, L"Hall_Docks", c->Dock.docks);
    Put(key, L"Hall_Edges", c->Dock.edges);
    Put(key, L"Hall_N", c->HallSamples);
}

/* deliver PenRpt; no parked read -> PenPend, the thread loop delivers it later (no SPI) */
static VOID PrbPenFlush(_Inout_ PRB_CTX *c)
{
    WDFREQUEST req;
    PVOID out;
    size_t outLen;
    if (!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(c->ReportQueue, &req))) { c->PenPend = TRUE; return; }
    if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(req, sizeof(HID_PEN_RPT), &out, &outLen))) {
        RtlCopyMemory(out, &c->PenRpt, sizeof(HID_PEN_RPT));
        WdfRequestSetInformation(req, sizeof(HID_PEN_RPT));
        InterlockedIncrement(&c->RdDoneCnt);
        c->PenSub++;
        c->PenPend = FALSE;
        WdfRequestComplete(req, STATUS_SUCCESS);
    } else {
        WdfRequestComplete(req, STATUS_BUFFER_TOO_SMALL);
        c->PenDrop++;
        c->PenPend = FALSE;
    }
}

static VOID PrbPenSend(_Inout_ PRB_CTX *c, _In_ const HID_PEN_RPT *r)
{
    if (c->PenPend) c->PenDrop++;                /* the previous report did not make it — the newer one replaces it */
    c->PenRpt = *r;
    PrbPenFlush(c);
}

/* release the pen (download, suspend, pause, silence) */
static VOID PrbPenLift(_Inout_ PRB_CTX *c)
{
    HID_PEN_RPT r;
    if (!c->PenOn) return;
    if (PenRelease(&c->Pen, &r)) { c->PenLift++; PrbPenSend(c, &r); }
}

/* schedule HOST_CMD 0x7B 0x01 (no earlier than 40 ms from now). A repeated call starts over. */
static VOID PrbPenArm(_Inout_ PRB_CTX *c, _In_ ULONG why)
{
    if (!c->PenOn) return;
    c->PenArms++;
    c->PenArmWhy = why;
    c->PenTry = 0;
    c->PenAckWait = FALSE;
    c->PenArmT0 = MsNow();
    c->PenDue = c->PenArmT0 + PEN_DELAY_MS; if (c->PenDue == 0) c->PenDue = 1;
}

static VOID PrbPenDisarm(_Inout_ PRB_CTX *c) { c->PenDue = 0; c->PenAckWait = FALSE; c->PenTry = 0; }

/* command step: FW in REK..MAX -> write {0x7B, 0x01} -> after 20 ms HOST_CMD must be 0 -> otherwise once more (up to 5).
 * A pen failure does not affect touch: no FailRun, no WDT, no re-download. */
static VOID PrbPenCmdStep(_Inout_ PRB_CTX *c, _In_ ULONG now)
{
    UCHAR v[2], a = 0xFF;
    if (c->PenAckWait) {
        c->PenAckWait = FALSE;
        if (NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_HOST_CMD, &a, 1))) c->PenCmdLast = a;
        else c->PenCmdSpi++;
        if (a == 0x00) { c->PenCmdAck++; c->PenCmdTries = c->PenTry; PrbPenDisarm(c); PrbHbKick(c, HB_EV_PEN); return; }
    }
    /* attempt limit — for both unconfirmed ones and those where the SPI write itself failed (review M1): no endless retry */
    if (c->PenTry >= PEN_TRIES) { c->PenCmdFail++; c->PenCmdTries = c->PenTry; PrbPenDisarm(c); PrbHbKick(c, HB_EV_PEN); return; }
    if (c->PenTry == 0) {                        /* first write: FW must be running (not bootloader, not FE/FD) */
        c->PenCmdRst = FwReadRst(&c->Spi);
        if (c->PenCmdRst < RST_STATE_REK || c->PenCmdRst > RST_STATE_MAX) {
            if ((now - c->PenArmT0) > PEN_RDY_TRIES * PEN_RDY_MS) { c->PenCmdSkip++; PrbPenDisarm(c); return; }
            c->PenDue = now + PEN_RDY_MS; if (c->PenDue == 0) c->PenDue = 1;
            return;
        }
    }
    v[0] = PEN_CMD; v[1] = PEN_CMD_ON;
    c->PenTry++;
    c->PenCmdCnt++;
    c->PenCmdMs = now;
    if (!NT_SUCCESS(NvtSetPage(&c->Spi, NT_EVENT_BUF | NVT_EVB_HOST_CMD)) ||
        !NT_SUCCESS(NvtWrRaw(&c->Spi, NT_EVENT_BUF | NVT_EVB_HOST_CMD, v, 2)))
        c->PenCmdSpi++;                          /* M1: not written — do not wait for ack (0 in HOST_CMD would be a false success), retry */
    else
        c->PenAckWait = TRUE;
    c->PenDue = now + PEN_ACK_MS; if (c->PenDue == 0) c->PenDue = 1;
}

/* every iteration of the working state (1 ms): command on schedule, "pen stuck in range". An undelivered report is re-sent by the thread. */
static VOID PrbPenTick(_Inout_ PRB_CTX *c)
{
    ULONG now = MsNow();
    if (c->PenDue != 0 && (LONG)(now - c->PenDue) >= 0) PrbPenCmdStep(c, now);
    if (c->Pen.active && (now - c->PenLastMs) > PEN_STALE_MS) { c->PenStale++; PrbPenLift(c); }
}

/* D2-2: "on the magnet" filter allowed: mode 1/2 and the pin really is a GPIO input */
static BOOLEAN PrbDockSuppress(_In_ const PRB_CTX *c)
{
    return (c->DockMode != PEN_DOCK_OBS && c->HallOk && c->Dock.docked) ? TRUE : FALSE;
}

/* U1: one-shot "armed" marker in Device Parameters\Hall_Pend (PASSIVE). Set with ZwFlushKey BEFORE the first access to TLMM WEST,
 * cleared after the first successful IN read. If it is left over (hang/BSOD during the read) -> the next start skips Hall (Hall_Skip 1). */
static ULONG PrbDevGet(_In_ PRB_CTX *c, _In_ PCWSTR name, _In_ ULONG def)
{
    WDFKEY k;
    UNICODE_STRING n;
    ULONG v = def;
    RtlInitUnicodeString(&n, name);
    if (NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &k))) {
        if (!NT_SUCCESS(WdfRegistryQueryULong(k, &n, &v))) v = def;
        WdfRegistryClose(k);
    }
    return v;
}

static VOID PrbDevSet(_In_ PRB_CTX *c, _In_ PCWSTR name, _In_ ULONG v)
{
    WDFKEY k;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &k))) return;
    Put(k, name, v);
    (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(k));   /* the marker must survive a BSOD */
    WdfRegistryClose(k);
}

/* D2-2: pen Hall, IN read only (bit0 of register +0x4) once per 10 ms. A transition "onto the magnet" with the filter — immediate release. */
#define HALL_MS          10UL
static VOID PrbHallTick(_Inout_ PRB_CTX *c)
{
    ULONG now, a, b;
    if (c->Hall == NULL) return;
    now = MsNow();
    if (c->Dock.init && (now - c->HallLastMs) < HALL_MS) return;
    c->HallLastMs = now;
    c->HallSamples++;
    a = READ_REGISTER_ULONG((volatile ULONG *)(c->Hall + 0x0004)) & 1;          /* GPIO136 */
    b = READ_REGISTER_ULONG((volatile ULONG *)(c->Hall + 0x2004)) & 1;          /* GPIO138 */
    if (c->HallPend) { c->HallPend = FALSE; PrbDevSet(c, L"Hall_Pend", 0); }   /* U1: first IN read passed */
    if (PenDockStep(&c->Dock, (UCHAR)(a | (b << 1)), c->DockMode, now) && PrbDockSuppress(c)) PrbPenLift(c);
}

/* pen-mode Z2: tilt min/max start at +127/-127 so that the first frame gives real bounds (not 0..x).
 * Pen_TxMin 0x7f and Pen_TxMax 0xffffff81 in the registry = no frames with data yet. */
static VOID PrbPenStatsInit(_Inout_ PRB_CTX *c)
{
    c->PenTxMin = 127; c->PenTxMax = -127;
    c->PenTyMin = 127; c->PenTyMax = -127;
}

/* the EVENT_BUF frame has already been read for touch (79 bytes since v24): parse bytes 65..78.
 * Pen_Data counts BUFFER READS with format 0x01 (on every INT edge or timeout), not individual firmware pen frames (review Z3). */
static VOID PrbPenFrame(_Inout_ PRB_CTX *c, _In_reads_(PEN_OFS + PEN_LEN) const UCHAR *buf)
{
    const UCHAR *b = buf + PEN_OFS;
    PEN_FRAME f;
    HID_PEN_RPT r;
    ULONG kind;
    RtlZeroMemory(&f, sizeof(f));
    kind = PenParse(b, &f);
    switch (kind) {
    case PEN_K_NONE: c->PenNone++; break;
    case PEN_K_ID:   c->PenId++; break;          /* pen identifier is not stored */
    case PEN_K_DATA:
        c->PenData++;
        c->PenLastMs = MsNow();
        if (f.dist != 0 || f.p != 0) PenRateStep(&c->PenRate, c->PenLastMs);   /* D2-2: only "in range" */
        if (c->HallOk && c->Dock.docked) c->PenDockFr++;                          /* D2-2 M4: pen frame while the pen is on the magnet */
        c->PenRaw[0] = ((ULONG)b[0] << 24) | ((ULONG)b[1] << 16) | ((ULONG)b[2] << 8) | b[3];
        c->PenRaw[1] = ((ULONG)b[4] << 24) | ((ULONG)b[5] << 16) | ((ULONG)b[6] << 8) | b[7];
        c->PenRaw[2] = ((ULONG)b[8] << 24) | ((ULONG)b[9] << 16) | ((ULONG)b[10] << 8) | b[11];
        c->PenRaw[3] = ((ULONG)b[12] << 8) | b[13];
        if (PenCsOk(b, PEN_LEN)) c->PenCsOk++; else c->PenCsBad++;          /* accounting only (OEM does not check) */
        if (PenCsOk(buf, PEN_OFS)) c->PenPtCsOk++; else c->PenPtCsBad++;    /* point checksum (XM:1698-1725): accounting only */
        if (f.p > c->PenPMax) c->PenPMax = f.p;
        if (f.dist > c->PenDMax) c->PenDMax = f.dist;
        c->PenBtnOr |= f.btn;
        c->PenBat = f.bat;
        if (f.tx < c->PenTxMin) c->PenTxMin = f.tx;
        if (f.tx > c->PenTxMax) c->PenTxMax = f.tx;
        if (f.ty < c->PenTyMin) c->PenTyMin = f.ty;
        if (f.ty > c->PenTyMax) c->PenTyMax = f.ty;
        break;
    case PEN_K_RANGE: c->PenRange++; break;
    default: c->PenUnk++; c->PenUnkFmt = b[0]; break;
    }
    if (!c->PenOn) return;                       /* pen-mode: PenWatch — accounting only */
    if (c->DispState == 0) {                     /* pen-mode Z1: screen off — no pen reports (do not wake the display with the pen/magnet). */
        c->PenScrOff++;                          /* The pen was in range — exactly one release (InRange=0, last X/Y), then silence */
        if (PenRelease(&c->Pen, &r)) { c->PenLift++; PrbPenSend(c, &r); }
        return;
    }
    if (PrbDockSuppress(c)) {                    /* D2-2 M4: pen on the magnet (PenDock 1/2) — like Z1: one release, then silence */
        c->PenDockSup++;
        if (PenRelease(&c->Pen, &r)) { c->PenLift++; PrbPenSend(c, &r); }
        return;
    }
    if (PenApply(&c->Pen, kind, &f, &r)) PrbPenSend(c, &r);
}

/* read EVENT_BUF, build the HID report, complete the parked read (only when there is a touch or a just-released one) */
static VOID PrbReportOnce(_Inout_ PRB_CTX *c)
{
    UCHAR buf[80];
    HID_TOUCH_RPT rpt;
    ULONG f, pos, id, state, x, y, down = 0, cur = 0, lifted, n, cid;

    RtlZeroMemory(&rpt, sizeof(rpt));
    rpt.reportId = RID_FINGER;

    if (NT_SUCCESS(SpiReadLong(&c->Spi, NT_EVENT_BUF, buf, 79))) {   /* v24: 65 points + 14 pen, as in Linux */
        BOOLEAN newFr = FALSE;                               /* v30: for first-frame marks */
        if (RtlCompareMemory(buf, c->PrevBuf, 48) != 48) {   /* v18: new frame from the chip */
            RtlCopyMemory(c->PrevBuf, buf, 48);
            c->FrameCnt++;
            c->LastFrMs = (ULONG)(KeQueryInterruptTime() / 10000);
            newFr = TRUE;
        }
        c->Raw0 = ((ULONG)buf[0] << 24) | ((ULONG)buf[1] << 16) | ((ULONG)buf[2] << 8) | buf[3];
        c->Raw1 = ((ULONG)buf[4] << 24) | ((ULONG)buf[5] << 16) | ((ULONG)buf[6] << 8) | buf[7];
        {   /* v22: FW-handshake ESD (all 0x77) and WDT (all 0xFD/0xFE), like nvt_fw_recovery/nvt_wdt_fw_recovery */
            ULONG k, is77 = 1, isFd = 1;
            for (k = 0; k < 6; k++) {
                if (buf[k] != 0x77) is77 = 0;
                if (buf[k] != 0xFD && buf[k] != 0xFE) isFd = 0;
            }
            if (isFd) c->IrqFd++;
            if (is77 && !c->WdEsd) { c->WdEsd = TRUE; c->WdEsdMs = (ULONG)(KeQueryInterruptTime() / 10000); }
            c->WdFdCnt = isFd ? c->WdFdCnt + 1 : 0;
            if (isFd) { c->FePolls++; if (c->FeFirstMs == 0) c->FeFirstMs = (ULONG)(KeQueryInterruptTime() / 10000); }
            /* v28: WDT trigger — a run of "bad" reads (FD/FE or 0x77) without a valid frame */
            if (isFd || is77) {
                if (c->BadRun == 0) {                /* v30: start of the run and the last good read before it */
                    c->SerStartMs = MsNow(); c->SerPreGoodMs = c->LastGoodMs; c->SerLogged = 0;
                }
                c->BadRun++; c->BadReads++;
                if (c->BadRun >= SER_MIN_BAD && !c->SerLogged) {   /* v30: only a real run, not a lone FD */
                    c->SerLogged = 1;
                    c->WdtFirstBadMs = c->SerStartMs; c->WdtPreGoodMs = c->SerPreGoodMs;
                    PrbEv(c, EV_WDT_BAD, 0, c->SerStartMs);
                }
            }
            else {
                c->BadRun = 0; c->LastGoodMs = (ULONG)(KeQueryInterruptTime() / 10000);
                c->GoodReads++;                      /* v30 */
                if (newFr && (c->FrArmFlash != 0 || c->FrArmDisp != 0)) {   /* v30: first good frame after an event */
                    ULONG fb = 0;
                    if (InterlockedExchange(&c->FrArmFlash, 0) != 0) { c->FirstFrFlashMs = c->LastGoodMs; fb |= 1; }
                    if (InterlockedExchange(&c->FrArmDisp, 0) != 0) { c->FirstFrDispMs = c->LastGoodMs; fb |= 2; }
                    if (fb) { PrbEv(c, EV_FIRST_FR, fb, c->LastGoodMs); PrbHbKick(c, HB_EV_FIRST_FR); }   /* v31 */
                }
            }
        }
        for (f = 0; f < 10; f++) {
            pos = 6 * f;
            id = (ULONG)buf[pos] >> 3;
            state = (ULONG)buf[pos] & 0x07;
            if (id < 1 || id > NVT_MAX_ID) continue;
            if (state == 1 || state == 2) {
                x = ((ULONG)buf[pos + 1] << 8) | buf[pos + 2];
                y = ((ULONG)buf[pos + 3] << 8) | buf[pos + 4];
                cid = id;
                cid--;                           /* chip ids are 1-based */
                if (down < 10 && !(cur & (1UL << cid))) {
                    if (buf[pos + 5] == TCH_W_PALM) {    /* 1.0.0.54: a palm, and it stays one until it is lifted */
                        if (!(c->PalmMask & (1UL << cid))) c->PalmCnt++;
                        c->PalmMask |= 1UL << cid;
                    } else if (!(c->PalmMask & (1UL << cid)) && buf[pos + 5] > c->WMax) c->WMax = buf[pos + 5];
                    rpt.c[down].flags = TchFlags(1, c->PalmOn, c->PalmMask, cid);   /* tip | inrange | confidence (not set = palm) */
                    rpt.c[down].contactId = (UCHAR)cid;
                    rpt.c[down].x = (USHORT)x;
                    rpt.c[down].y = (USHORT)y;
                    c->PrevXs[cid] = (USHORT)x; c->PrevYs[cid] = (USHORT)y;
                    cur |= 1UL << cid;
                    down++;
                }
                c->LastX = (LONG)x; c->LastY = (LONG)y;
            }
        }
    } else {
        c->RdErr++;                              /* v20: SPI read error in the thread */
        c->PollCnt++;
        return;                                  /* v26: not treated as a release */
    }

    /* v26: contacts that were in the previous frame and disappeared -> TipSwitch=0 with the same ContactID */
    lifted = c->PrevMask & ~cur;
    n = down;
    for (cid = 0; cid < 10 && n < 10; cid++) {
        if (!(lifted & (1UL << cid))) continue;
        rpt.c[n].flags = TchFlags(0, c->PalmOn, c->PalmMask, cid);   /* tip=0, inrange=0; confidence as in the contact */
        rpt.c[n].contactId = (UCHAR)cid;
        rpt.c[n].x = c->PrevXs[cid];
        rpt.c[n].y = c->PrevYs[cid];
        n++;
    }
    rpt.contactCount = (UCHAR)n;

    if (n > 0) {
        if (PrbCompleteRead(c, &rpt)) {          /* delivered */
            if (lifted) c->LiftCnt++;
            c->PrevMask = cur;
            c->PalmMask &= cur;                  /* 1.0.0.54: the release is delivered, the number may be a finger again */
            c->LiftPending = FALSE;
        } else {                                 /* not delivered: PrevMask untouched — the release will be repeated */
            if (lifted) { c->LiftDrop++; c->LiftPending = TRUE; }
            else c->PrevMask = cur;
        }
    } else {
        c->PrevMask = cur;
        c->PalmMask = 0;
        c->LiftPending = FALSE;
    }
    c->PrevDown = (LONG)down;
    if (down > 0) { c->TouchCnt++; c->LastTouchMs = (ULONG)(KeQueryInterruptTime() / 10000); c->WdEsd = FALSE; }
    c->PollCnt++;
    if (c->PenOn || c->PenWatch) PrbPenFrame(c, buf);   /* pen-01: the same 79 bytes, no new SPI */
}

/* v28: diagnostics of power / forced re-download / WdForce / WDT (into the already open Device Parameters key) */
static VOID PrbRlPut(_In_ PRB_CTX *c, _In_ WDFKEY key)
{
    Put(key, L"D0Entry_Cnt", (ULONG)c->D0EntryCnt);
    Put(key, L"D0Entry_Prev", c->D0EntryPrev);
    Put(key, L"D0Entry_Ms", c->D0EntryMs);
    Put(key, L"D0Exit_Cnt", (ULONG)c->D0ExitCnt);
    Put(key, L"D0Exit_Target", c->D0ExitTarget);
    Put(key, L"D0Exit_Ms", c->D0ExitMs);
    Put(key, L"D0Exit_Late", c->D0ExitLate);
    Put(key, L"D0Exit_AckMs", c->D0ExitAckMs);
    Put(key, L"Th_Paused", c->Paused ? 1UL : 0UL);
    Put(key, L"Th_PauseCnt", c->PauseCnt);
    Put(key, L"Th_PausedMs", c->PausedMs);
    Put(key, L"Prep_BootCnt", c->BootPrep);
    Put(key, L"Fw_ReloadCnt", c->RlCnt);
    Put(key, L"Fw_ReloadOk", c->RlOk);
    Put(key, L"Fw_ReloadFail", c->RlFail);
    Put(key, L"Fw_ReloadRc", c->RlRc);
    Put(key, L"Fw_ReloadWhy", c->RlWhy);          /* 1 WdForce, 2 IRQ without frames (WDT), 3 D0Entry, 4 restart, 5 v27 watchdog */
    Put(key, L"Fw_ReloadWhyBits", c->RlWhyBits);
    Put(key, L"Fw_ReloadWhyAll", c->RlWhyAll);
    Put(key, L"Fw_ReloadLastMs", c->RlMs);
    Put(key, L"Fw_ReloadDurMs", c->RlDurMs);
    Put(key, L"Fw_ReloadPreId", c->RlPreId);
    Put(key, L"Fw_ReloadPreRst", c->RlPreRst);
    Put(key, L"Fw_ReloadResRst", c->RlResRst);
    Put(key, L"Fw_ReloadResNf", c->RlResNf);
    Put(key, L"Fw_ReloadRetry", c->RlRetryN);
    Put(key, L"Fw_ReloadSkip", c->RlSkip);
    Put(key, L"Fw_ReloadDefer", c->RlDefer);
    Put(key, L"Fw_ReloadFailRun", c->FailRun);
    Put(key, L"Wd_Dead", c->Dead);
    Put(key, L"Wd_DeadMs", c->DeadMs);
    Put(key, L"Wd_DeadCnt", c->DeadCnt);
    Put(key, L"WdForce_Seen", c->WfSeen);
    Put(key, L"WdForce_Rc", c->WfRc);
    Put(key, L"WdForce_Done", c->WfDone);
    Put(key, L"Wdt_Trig", c->WdtTrig);
    Put(key, L"Wdt_Ok", c->WdtOk);
    Put(key, L"Wdt_Fail", c->WdtFail);
    Put(key, L"Wdt_Would", c->WdtWould);
    Put(key, L"Wdt_Off", c->WdtOff);
    Put(key, L"Wdt_State", c->WdtState);
    Put(key, L"Wdt_LastMs", c->WdtLastMs);
    Put(key, L"Wdt_PreRaw", c->WdtPreRaw);
    Put(key, L"Wdt_PreRun", c->WdtPreRun);
    Put(key, L"Wdt_BadRun", c->BadRun);
    Put(key, L"Wdt_BadReads", c->BadReads);
    Put(key, L"Wdt_LastGoodMs", c->LastGoodMs);
    /* v29 */
    FwLdPut(key, &c->Ld);
    Put(key, L"Wdt_FeIdle", c->WdtFeIdle);
    Put(key, L"Wd_Abort", c->WdAbort);
    Put(key, L"Wd_DeadBoot", c->DeadBoot);
    Put(key, L"Spi_ChipRecov", c->ChipRecov);
    Put(key, L"Fw_DiagCnt", c->DgCnt);
    Put(key, L"Fw_DiagMs", c->DgMs);
    Put(key, L"Fw_DiagAddr", c->DgAddr);
    Put(key, L"Fw_DiagPreId", c->DgPreId);
    Put(key, L"Fw_DiagPreRst", c->DgPreRst);
    Put(key, L"Fw_DiagIdleRc", c->DgIdleRc);
    Put(key, L"Fw_DiagIdleId", c->DgIdleId);
    Put(key, L"Fw_DiagIdleRst", c->DgIdleRst);
    Put(key, L"Fw_DiagTries", c->DgTries);
    Put(key, L"Fw_DiagId", c->DgId);
    Put(key, L"Fw_DiagRst", c->DgRst);
    Put(key, L"Fw_DiagNf", c->DgNf);
    Put(key, L"Fw_DiagRc", c->DgRc);
    /* v30: measurement marks, display, suspend/resume, event ring */
    {
        static const PCWSTR evn[8]  = { L"Ev0", L"Ev1", L"Ev2", L"Ev3", L"Ev4", L"Ev5", L"Ev6", L"Ev7" };
        static const PCWSTR evm[8]  = { L"Ev0_Ms", L"Ev1_Ms", L"Ev2_Ms", L"Ev3_Ms", L"Ev4_Ms", L"Ev5_Ms", L"Ev6_Ms", L"Ev7_Ms" };
        static const PCWSTR evf[8]  = { L"Ev0_Ft", L"Ev1_Ft", L"Ev2_Ft", L"Ev3_Ft", L"Ev4_Ft", L"Ev5_Ft", L"Ev6_Ft", L"Ev7_Ft" };
        LARGE_INTEGER st;
        ULONG i, ms;
        ms = MsNow();
        KeQuerySystemTime(&st);                  /* pair "system time + driver ms" at the same instant */
        PutQ(key, L"Clk_SysFt", st.QuadPart);
        Put(key, L"Clk_IntMs", ms);
        Put(key, L"Wdt_FirstBadMs", c->WdtFirstBadMs);
        Put(key, L"Wdt_PreGoodMs", c->WdtPreGoodMs);
        Put(key, L"Wdt_GoodReads", c->GoodReads);
        Put(key, L"Th_FirstFrAfterFlashMs", c->FirstFrFlashMs);
        Put(key, L"Th_FirstFrAfterDispOnMs", c->FirstFrDispMs);
        Put(key, L"Fw_LastFlashWhy", c->LastFlashWhy);
        Put(key, L"Disp_Reg", (ULONG)c->DispRegSt);
        Put(key, L"Disp_State", (ULONG)c->DispState);
        Put(key, L"Disp_Init", c->DispInit);
        Put(key, L"Disp_CbCnt", (ULONG)c->DispCbCnt);
        Put(key, L"Disp_OnMs", c->DispOnMs);
        Put(key, L"Disp_OffMs", c->DispOffMs);
        Put(key, L"Disp_DimMs", c->DispDimMs);
        Put(key, L"Disp_OnCnt", (ULONG)c->DispOnCnt);
        Put(key, L"Disp_OffCnt", (ULONG)c->DispOffCnt);
        Put(key, L"Disp_DimCnt", (ULONG)c->DispDimCnt);
        PutQ(key, L"Disp_OnFt", c->DispOnFt);
        PutQ(key, L"Disp_OffFt", c->DispOffFt);
        Put(key, L"Disp_ChkCnt", c->CkCnt);
        Put(key, L"Disp_ChkMs", c->CkMs);
        Put(key, L"Disp_ChkId", c->CkId);
        Put(key, L"Disp_ChkId2", c->CkId2);
        Put(key, L"Disp_ChkRst", c->CkRst);
        Put(key, L"Disp_ChkRaw0", c->CkRaw0);
        Put(key, L"Disp_ChkVerdict", c->CkVerdict);
        Put(key, L"Disp_ChkDoneMs", c->CkDoneMs);
        Put(key, L"Disp_ChkSick", c->CkSick);
        Put(key, L"Disp_ChkFlash", c->CkFlash);
        Put(key, L"Disp_ChkCancel", c->CkCancel);
        Put(key, L"Disp_ChkDefer", c->CkDefer);
        Put(key, L"Disp_ChkSkip", c->CkSkip);
        Put(key, L"Susp_On", c->Susp ? 1UL : 0UL);
        Put(key, L"Susp_Cnt", c->SuspCnt);
        Put(key, L"Susp_Rc", c->SuspRc);
        Put(key, L"Susp_Ms", c->SuspMs);
        Put(key, L"Susp_Skip", c->SuspSkip);
        Put(key, L"Susp_SkipWhy", c->SuspSkipWhy);
        Put(key, L"Susp_IrqSec", c->SuspIrqSec);
        Put(key, L"Susp_IrqCur", c->SuspIrqCur);
        Put(key, L"Susp_IrqFirstMs", c->SuspIrqFirstMs);
        Put(key, L"Res_Cnt", c->ResCnt);
        Put(key, L"Res_Rc", c->ResRc);
        Put(key, L"Res_Ms", c->ResMs);
        Put(key, L"Res_ReadyMs", c->ResReadyMs);
        Put(key, L"Res_Why", c->ResWhy);
        Put(key, L"Res_Ok", c->ResOk);
        Put(key, L"Res_Fail", c->ResFail);
        Put(key, L"Res_Abort", c->ResAbort);
        Put(key, L"Res_Bypass", c->ResBypass);
        Put(key, L"Res_Defer", c->ResDefer);
        Put(key, L"Res_DelayMs", c->ResDelay);
        Put(key, L"Ev_Idx", (ULONG)c->EvSeq);
        /* v31 */
        Put(key, L"Hb_Cnt", c->HbCnt);
        Put(key, L"Hb_EvCnt", c->HbEvCnt);
        Put(key, L"Hb_LastMs", c->HbLastMs);
        Put(key, L"Hb_Why", c->HbWhy);
        Put(key, L"Hb_PeriodMs", c->HbPeriod);
        Put(key, L"Hb_NowCnt", c->HbNowCnt);
        Put(key, L"Fw_ReloadNoop", c->RlNoop);
        Put(key, L"Disp_ChkIdLog", c->CkIdLog);
        Put(key, L"Disp_ChkWould", c->CkWould);
        Put(key, L"Disp_ChkWdOff", c->CkWdOff);
        Put(key, L"Disp_ChkRecheck", c->CkRecheck);
        for (i = 0; i < 8; i++) {
            Put(key, evn[i], c->EvK[i]);
            Put(key, evm[i], c->EvMs[i]);
            PutQ(key, evf[i], c->EvFt[i]);
        }
    }
    /* v29: one number for touch29.cmd: 1 = touch healthy (not Wd_Dead, chip-id 0x326503, REK..0xAF, FWINFO ok) */
    Put(key, L"Tp_Ok", (!c->Dead && !c->Susp && c->ChkId == NT_CHIP_ID && c->ChkRst >= RST_STATE_REK && c->ChkRst <= RST_STATE_MAX &&
                        ((c->ChkFw >> 8) + (c->ChkFw & 0xFF)) == 0xFF) ? 1UL : 0UL);
}

static VOID PrbHeartbeat(_Inout_ PRB_CTX *c)
{
    WDFKEY key;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) return;
    c->HbCnt++;                          /* v31: every heartbeat write (periodic and event-driven) */
    c->HbLastMs = MsNow();
    Put(key, L"Th_Run", 1);
    Put(key, L"Th_Ms", (ULONG)(KeQueryInterruptTime() / 10000));
    Put(key, L"Th_StartMs", c->StartMs);
    Put(key, L"Th_Frames", c->FrameCnt);
    Put(key, L"Th_RdErr", c->RdErr);
    Put(key, L"Th_LastFrMs", c->LastFrMs);
    Put(key, L"Th_LastTchMs", c->LastTouchMs);
    Put(key, L"Th_Raw0", c->Raw0);
    Put(key, L"Th_Raw1", c->Raw1);
    Put(key, L"Wd_LegWhy", c->WdWhy);    /* v27: old (v22/v23) reason 1/2/3 — informational only */
    Put(key, L"Wd_LegMs", c->WdMs);
    Put(key, L"Wd_FwBad", c->WdFwBad);
    Put(key, L"Wd_Mode", c->WdMode);
    Put(key, L"Wd_State", c->WdState);
    Put(key, L"Wd_Susp", c->WdSusp);
    Put(key, L"Wd_Trig", c->WdTrig);
    Put(key, L"Wd_Would", c->WdWould);
    Put(key, L"Wd_Cnt", gWdEpisodes);
    Put(key, L"Wd_Ok", c->WdOk);
    Put(key, L"Wd_ReFail", c->WdReFail);
    Put(key, L"Wd_SpiBad", c->WdSpiBad);
    Put(key, L"Wd_Why", c->WdWhyM);
    Put(key, L"Wd_A3Quiet", c->WdA3Quiet);
    Put(key, L"G39_Edges", c->G39Edges);
    Put(key, L"G39_LastMs", c->G39LastMs);
    Put(key, L"G39_Hi", c->G39Hi);
    Put(key, L"Chk_Id", c->ChkId);
    Put(key, L"Chk_Rst", c->ChkRst);
    Put(key, L"Chk_Fw", c->ChkFw);
    Put(key, L"Fe_FirstMs", c->FeFirstMs);
    Put(key, L"Fe_Polls", c->FePolls);
    Put(key, L"Irq_Rd", c->IrqRd);
    Put(key, L"Irq_Fd", c->IrqFd);
    Put(key, L"Irq_Lat", c->IrqLat);
    Put(key, L"Off_PollMs", c->OffPollMs); Put(key, L"Off_Waits", c->OffWaits);   /* 1.0.0.54 */
    Put(key, L"Palm_On", c->PalmOn); Put(key, L"Palm_Cnt", c->PalmCnt); Put(key, L"Touch_WMax", c->WMax);
    Put(key, L"Lift_Cnt", c->LiftCnt);
    Put(key, L"Lift_Drop", c->LiftDrop);
    Put(key, L"G39_IcOld", c->IcOld);
    Put(key, L"G39_IcNew", c->IcNew);
    Put(key, L"Th_Poll", c->PollCnt);
    Put(key, L"Th_Touch", c->TouchCnt);
    Put(key, L"Th_Sub", c->SubCnt);
    Put(key, L"Th_LastSub", (ULONG)c->LastSub);
    Put(key, L"Th_X", (ULONG)c->LastX);
    Put(key, L"Th_Y", (ULONG)c->LastY);
    Put(key, L"Hid_Desc", (ULONG)c->DescCnt);
    Put(key, L"Hid_Rpt",  (ULONG)c->RptCnt);
    Put(key, L"Hid_Attr", (ULONG)c->AttrCnt);
    Put(key, L"Hid_Str",  (ULONG)c->StrCnt);
    Put(key, L"Hid_RdP",  (ULONG)c->RdPendCnt);
    Put(key, L"Hid_RdD",  (ULONG)c->RdDoneCnt);
    Put(key, L"Hid_Feat", (ULONG)c->FeatCnt);
    PrbRlPut(c, key);                    /* v28 */
    if (c->PenOn || c->PenWatch) PrbPenPut(c, key);     /* pen-01; pen-mode: also in mode 2 */
    WdfRegistryClose(key);
}

/* from the thread (PASSIVE), on every iteration: event -> write; otherwise once per HbPeriod, but not with the screen off.
 * In-memory values are updated as before; to the registry (and then the hive's lazy flush to disk) — rarely. */
static VOID PrbHbStep(_Inout_ PRB_CTX *c, _Inout_ ULONG *lastHb)
{
    ULONG now = MsNow(), ev = 0, per;
    BOOLEAN off = PrbScreenOff(c);
    if (c->RdErr != c->HbRdErr0) { c->HbRdErr0 = c->RdErr; (VOID)InterlockedOr(&c->HbSoft, (LONG)HB_EV_RDERR); }
    if (c->HbReq != 0 && (now - c->HbEvMs) >= HB_EV_GAP_MS) {
        ev = (ULONG)InterlockedExchange(&c->HbReq, 0);
        if (!off) ev |= (ULONG)InterlockedExchange(&c->HbSoft, 0);
    } else if (!off && c->HbSoft != 0 && (now - c->HbEvMs) >= HB_SOFT_GAP_MS) {
        ev = (ULONG)InterlockedExchange(&c->HbSoft, 0);
    }
    if (ev != 0) {
        c->HbWhy = ev; c->HbEvCnt++; c->HbEvMs = now;
        PrbHeartbeat(c);
        *lastHb = now;
        return;
    }
    if (off) return;                             /* no periodic writes in sleep */
    per = (c->HbPeriod != 0) ? c->HbPeriod : HB_DEF_SEC * 1000UL;
    if ((now - *lastHb) >= per) { c->HbWhy = 0; PrbHeartbeat(c); *lastHb = now; }
}

/* v22: chip health check and re-download from the thread. why: 1=FWINFO invalid, 2=ESD 0x77, 3=WDT FD/FE */
static VOID PrbWatchdog(_Inout_ PRB_CTX *c, _In_ BOOLEAN checkInfo)
{
    ULONG why = 0, now = (ULONG)(KeQueryInterruptTime() / 10000);
    UCHAR d[2] = { 0, 0 };

    if (checkInfo && NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_FWINFO, d, 2))) {
        if (((ULONG)d[0] + (ULONG)d[1]) != 0xFF) { c->WdFwBad++; why = 1; }
    }
    if (!why && c->WdEsd && (now - c->WdEsdMs) > 1500) why = 2;
    if (!why && c->WdFdCnt > 10) why = 3;
    if (checkInfo) {   /* v23: chip state snapshot once per ~1 s */
        UCHAR id[6], r[1];
        if (NT_SUCCESS(NvtReadBytes(&c->Spi, 0x1FB104, id, 6)))
            c->ChkId = ((ULONG)id[3] << 16) | ((ULONG)id[4] << 8) | id[5];   /* normal: 0x326503 */
        if (NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_RESET_COMPLETE, r, 1))) c->ChkRst = r[0];
        c->ChkFw = ((ULONG)d[0] << 8) | d[1];
    }
    c->WdWhy = why;                           /* v23: only record the reason, do NOT re-download */
    if (why) c->WdMs = now;
    /* v22 auto re-download removed in v23 (see header) */
}

/* ======================= v27: touch watchdog (W65) ======================= */
#define WD_MODE_DEFAULT  2UL
#define WD_CHIP_ID       0x326503UL
#define WD_GRACE_MS      30000UL     /* after thread start / recovery */
#define WD_RESLEEP_MS    60000UL     /* repeated sleep earlier = failure */
#define WD_SUSP_N        3UL         /* checks in a row, 1 s apart */
#define WD_MAX_EPIS      3UL
#define WD_MAX_FAILS     2UL
#define WD_WHY_A0        1UL
#define WD_WHY_FWLOST    2UL
#define WD_WHY_INTSTUCK  4UL
#define WD_WHY_SPIBAD    8UL
#define RST_STATE_NRUN   0xA3

static const ULONG gWdBackoff[WD_MAX_EPIS] = { 0, 30000, 120000 };

static ULONG NowMs(VOID) { return (ULONG)(KeQueryInterruptTime() / 10000); }

static ULONG Be4(_In_reads_(4) const UCHAR *b)
{
    return ((ULONG)b[0] << 24) | ((ULONG)b[1] << 16) | ((ULONG)b[2] << 8) | b[3];
}

/* Services\pipaprobe\Parameters\WdMode (PASSIVE). No value -> 2; 3 (test) not implemented -> 2. */
static ULONG PrbReadWdMode(VOID)
{
    WDFKEY k;
    UNICODE_STRING n;
    ULONG v = WD_MODE_DEFAULT;
    RtlInitUnicodeString(&n, L"WdMode");
    if (NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &k))) {
        if (!NT_SUCCESS(WdfRegistryQueryULong(k, &n, &v))) v = WD_MODE_DEFAULT;
        WdfRegistryClose(k);
    }
    if (v > 2) v = 2;
    return v;
}

/* reset Wd_* in PrepareHardware (values survive boots; the old Wd_Why would be misleading) */
static VOID PrbWdResetDiag(_Inout_ PRB_CTX *c, _In_ WDFKEY key)
{
    static const PCWSTR names[] = {
        L"Wd_Cnt", L"Wd_Why", L"Wd_Ms", L"Wd_FwBad", L"Wd_LegWhy", L"Wd_LegMs", L"Wd_State", L"Wd_Susp",
        L"Wd_Trig", L"Wd_Would", L"Wd_Ok", L"Wd_ReFail", L"Wd_SpiBad", L"Wd_A0FirstMs", L"Wd_DurMs",
        L"Wd_PreRst", L"Wd_PreFw", L"Wd_PreId", L"Wd_Rst6a", L"Wd_Rst6b", L"Wd_Ev0", L"Wd_Ev1", L"Wd_Ev2",
        L"Wd_Ev3", L"Wd_IntHi", L"Wd_RdNoLat", L"Wd_LastFrAge", L"Wd_Step", L"Wd_ResRst", L"Wd_ResNf",
        L"Wd_Hist", L"Wd_A3Quiet", L"Wd_BootFwRst", L"Wd_BootNfOk"
    };
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(names); i++) Put(key, names[i], 0);
    c->WdState = 0; c->WdTrig = 0; c->WdWould = 0; c->WdOk = 0; c->WdReFail = 0; c->WdSpiBad = 0;
    c->WdWhyM = 0; c->WdSusp = 0; c->WdFast = FALSE; c->WdBootSaved = FALSE; c->WdA3Quiet = 0;
    c->WdWhy = 0; c->WdMs = 0; c->WdFwBad = 0; c->WdHist = 0;
    c->WdMode = PrbReadWdMode();
    Put(key, L"Wd_Mode", c->WdMode);
}

/* all Wd_* + ZwFlushKey (on events only: trigger, end of episode, giving up) */
static VOID PrbWdSave(_In_ PRB_CTX *c, _In_ BOOLEAN flush)
{
    WDFKEY key;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) return;
    Put(key, L"Wd_Mode", c->WdMode);
    Put(key, L"Wd_State", c->WdState);
    Put(key, L"Wd_Susp", c->WdSusp);
    Put(key, L"Wd_Trig", c->WdTrig);
    Put(key, L"Wd_Would", c->WdWould);
    Put(key, L"Wd_Cnt", gWdEpisodes);
    Put(key, L"Wd_Ok", c->WdOk);
    Put(key, L"Wd_ReFail", c->WdReFail);
    Put(key, L"Wd_SpiBad", c->WdSpiBad);
    Put(key, L"Wd_Why", c->WdWhyM);
    Put(key, L"Wd_Ms", c->WdTrigMs);
    Put(key, L"Wd_A0FirstMs", c->WdA0FirstMs);
    Put(key, L"Wd_DurMs", c->WdDurMs);
    Put(key, L"Wd_PreRst", c->WdPreRst);
    Put(key, L"Wd_PreFw", c->WdPreFw);
    Put(key, L"Wd_PreId", c->WdPreId);
    Put(key, L"Wd_Rst6a", c->WdRst6a);
    Put(key, L"Wd_Rst6b", c->WdRst6b);
    Put(key, L"Wd_Ev0", c->WdEv[0]);
    Put(key, L"Wd_Ev1", c->WdEv[1]);
    Put(key, L"Wd_Ev2", c->WdEv[2]);
    Put(key, L"Wd_Ev3", c->WdEv[3]);
    Put(key, L"Wd_IntHi", c->WdIntHi);
    Put(key, L"Wd_RdNoLat", c->WdRdNoLat);
    Put(key, L"Wd_LastFrAge", c->WdLastFrAge);
    Put(key, L"Wd_Step", c->WdStep);
    Put(key, L"Wd_ResRst", c->WdResRst);
    Put(key, L"Wd_ResNf", c->WdResNf);
    Put(key, L"Wd_Hist", c->WdHist);
    Put(key, L"Wd_A3Quiet", c->WdA3Quiet);
    if (c->WdBootSaved) {
        Put(key, L"Wd_BootFwRst", c->WdBootFwRst);
        Put(key, L"Wd_BootNfOk", c->WdBootNfOk);
    }
    if (flush) (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(key));
    WdfRegistryClose(key);
}

/* before a download: tip=0 for all PrevMask contacts (v26 LiftPending mechanism). TRUE = delivered or nothing to do */
static BOOLEAN PrbWdLiftAll(_Inout_ PRB_CTX *c)
{
    HID_TOUCH_RPT rpt;
    ULONG cid, n = 0, tries;
    if (c->PenOn) { PrbPenDisarm(c); PrbPenLift(c); }   /* pen-01: before download / suspend / diagnostics */
    if (c->PrevMask == 0) return TRUE;
    RtlZeroMemory(&rpt, sizeof(rpt));
    rpt.reportId = RID_FINGER;
    for (cid = 0; cid < 10; cid++) {
        if (!(c->PrevMask & (1UL << cid))) continue;
        rpt.c[n].flags = TchFlags(0, c->PalmOn, c->PalmMask, cid);   /* tip=0, inrange=0 */
        rpt.c[n].contactId = (UCHAR)cid;
        rpt.c[n].x = c->PrevXs[cid];
        rpt.c[n].y = c->PrevYs[cid];
        n++;
    }
    rpt.contactCount = (UCHAR)n;
    for (tries = 0; tries < 20 && c->Stop == 0; tries++) {   /* wait up to ~100 ms for a parked read */
        if (PrbCompleteRead(c, &rpt)) { c->LiftCnt++; c->PrevMask = 0; c->PalmMask = 0; c->LiftPending = FALSE; return TRUE; }
        SleepMs(5);
    }
    c->LiftDrop++;
    c->LiftPending = TRUE;                       /* keep PrevMask: the thread will deliver the release after the download */
    return FALSE;
}

/* after a recovery attempt: reset the frame state and the INT latch */
static VOID PrbWdResetTouch(_Inout_ PRB_CTX *c)
{
    RtlZeroMemory(c->PrevBuf, sizeof(c->PrevBuf));
    if (!c->LiftPending) { c->PrevMask = 0; c->PalmMask = 0; }
    c->WdFdCnt = 0;
    c->WdEsd = FALSE;
    if (c->G39 != NULL) {
        WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC), 0);
        c->G39Prev = READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x4)) & 1;
    }
}

static BOOLEAN FwInfoValid(_In_reads_(2) const UCHAR *d) { return (((ULONG)d[0] + (ULONG)d[1]) == 0xFF); }

/* v28: accounting of ANY re-download (forced or v27 watchdog): limit 1 per 30 s from the end of the previous one,
 * 3 failures in a row -> Wd_Dead=1 (the thread stops reading INT/SPI; the only exit is WdForce=1 or restart-device).
 * code: 1 WdForce, 2 WDT ("IRQ without frames"), 3 D0Entry, 4 restart, 5 v27 watchdog. */
#define RL_DEAD_FAILS    3UL

/* v29 (Z3): LastFlashMs and FailRun — in the volatile Device Parameters\Session (vanishes on reboot; survives
 * restart-device, when the device context is created anew). PASSIVE. */
static VOID PrbSessSave(_In_ PRB_CTX *c)
{
    WDFKEY dk, vk;
    UNICODE_STRING kn;
    ULONG disp = 0;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_WRITE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &dk))) return;
    RtlInitUnicodeString(&kn, L"Session");
    if (NT_SUCCESS(WdfRegistryCreateKey(dk, &kn, KEY_READ | KEY_SET_VALUE, REG_OPTION_VOLATILE, &disp,
                                        WDF_NO_OBJECT_ATTRIBUTES, &vk))) {
        Put(vk, L"LastFlashMs", c->LastFlashMs);
        Put(vk, L"FailRun", c->FailRun);
        WdfRegistryClose(vk);
    }
    WdfRegistryClose(dk);
}

static VOID PrbAccount(_Inout_ PRB_CTX *c, _In_ ULONG code, _In_ ULONG t0, _In_ BOOLEAN ok, _In_ BOOLEAN aborted)
{
    ULONG now = (ULONG)(KeQueryInterruptTime() / 10000);
    c->RlCnt++;
    c->RlWhy = code;
    c->RlMs = t0;
    c->RlDurMs = now - t0;
    c->LastFlashMs = now; if (c->LastFlashMs == 0) c->LastFlashMs = 1;
    if (ok) {
        c->RlOk++; c->FailRun = 0;
    } else if (!aborted) {
        c->RlFail++; c->FailRun++;
        if (c->FailRun >= RL_DEAD_FAILS && !c->Dead) { c->Dead = 1; c->DeadMs = now; c->DeadCnt++; }
    }
    /* v30: marks — end of download, reason of the last one (for the resume limit rule), waiting for the first frame */
    c->LastFlashWhy = code;
    PrbEv(c, EV_FL_END, (code << 8) | (ok ? 1UL : 0UL) | (aborted ? 2UL : 0UL), now);
    if (ok) InterlockedExchange(&c->FrArmFlash, 1);
    if (ok) PrbPenArm(c, PEN_WHY_FLASH);         /* pen-01: FW just came up from scratch — pen mode is off (XM:1829, LX:1816) */
    PrbHbKick(c, HB_EV_FLASH);                   /* v31: Th_* together with Fw_* after every download */
    PrbSessSave(c);                              /* v29 (Z3) */
}

/* recovery episode L0 -> L1 -> L2 (from the thread, PASSIVE; SPI belongs to the thread only) */
static VOID PrbWdRecover(_Inout_ PRB_CTX *c)
{
    WDFKEY key;
    UCHAR r[6], f[2], ev[80];
    ULONG ok = 0, t0 = NowMs(), step = 0, idx, rc;
    BOOLEAN aborted = FALSE;

    if (c->PauseReq == 0 && c->Stop == 0) InterlockedExchange(&c->FlAbort, 0);   /* v29 (Z2) */
    c->WdState = 2;
    c->WdBootSaved = TRUE;                       /* Wd_BootFwRst/Wd_BootNfOk (captured in SpiProbe) — to the registry before the download */
    PrbWdSave(c, TRUE);

    (VOID)PrbWdLiftAll(c);

    /* L0: non-invasive — read RESET_COMPLETE, FWINFO, the full EVENT_BUF packet; wait for REK up to 500 ms */
    step = 0;
    (VOID)NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_RESET_COMPLETE, r, 6);
    (VOID)NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_FWINFO, f, 2);
    (VOID)SpiReadLong(&c->Spi, NT_EVENT_BUF, ev, 79);
    {
        ULONG rok = 0;
        (VOID)FwCheckResetState(&c->Spi, RST_STATE_REK, &rok);
        if (rok && NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_FWINFO, f, 2)) && FwInfoValid(f)) ok = 1;
    }

    if (!ok && c->Stop == 0 &&
        NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                            WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        /* v29: L1/L2 — the shared path of download over a live FW (0x69 to SwrstAddr, L1 3 attempts, L2 = 0xAA + chip-trim
         * + 3 attempts; no eng_reset). Interruption — FlAbort (D0Exit/stop), like the forced re-download (Z2). */
        FwLdBegin(&c->Ld, PrbSwrstParam(L"SwrstAddr", NT_SWRST_SIF_ADDR));
        PrbEv(c, EV_FL_START, 5, NowMs());       /* v30: mark */
        rc = FwLiveFlash(key, &c->Spi, &c->Ld, &c->FlAbort);
        step = rc >> 4; ok = rc & 1;
        WdfRegistryClose(key);
        if (!ok && (c->FlAbort != 0 || c->Stop != 0)) { aborted = TRUE; c->WdAbort++; }
    }

    PrbWdResetTouch(c);

    /* result */
    c->WdResRst = NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_RESET_COMPLETE, r, 1)) ? r[0] : 0xFFFFFFFFUL;
    c->WdResNf = (NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_FWINFO, f, 2)) && FwInfoValid(f)) ? 1UL : 0UL;
    c->WdStep = step;
    c->WdHist = (c->WdHist << 8) | ((step << 4) | ok);
    c->WdDurMs = NowMs() - t0;

    gWdEpisodes++;
    if (ok) { c->WdOk++; c->WdPendOk = TRUE; c->WdLastOkMs = NowMs(); }
    else if (!aborted) { gWdFails++; c->WdPendOk = FALSE; }   /* v29 (Z2): interrupted by a pause — not a failure */
    else    { c->WdPendOk = FALSE; }
    c->WdState = (gWdFails >= WD_MAX_FAILS || (!ok && gWdEpisodes >= WD_MAX_EPIS)) ? 3 : 0;
    idx = (gWdEpisodes < WD_MAX_EPIS) ? gWdEpisodes : (WD_MAX_EPIS - 1);
    c->WdNextMs = NowMs() + gWdBackoff[idx];
    c->WdAliveMs = NowMs();
    c->WdSusp = 0; c->WdFast = FALSE; c->WdA0FirstMs = 0;
    c->WdHi0 = c->G39Hi; c->WdNoLat0 = c->IrqRd - c->IrqLat; c->WdLastChkMs = NowMs();
    if (step == 0 && ok) PrbPenArm(c, PEN_WHY_L0);   /* pen-01: FW may have restarted by itself */
    if (step >= 1) PrbAccount(c, 5, t0, ok ? TRUE : FALSE, aborted);   /* v28: L1/L2 -> limit/Wd_Dead; v29: aborted (Z2) */
    PrbWdSave(c, TRUE);
}

/* check (WdMode 1/2): once per 5 s, once per 1 s when suspicious. Trigger — RESET_COMPLETE/FWINFO state only. */
static VOID PrbWdCheck(_Inout_ PRB_CTX *c)
{
    UCHAR fw[2] = { 0, 0 }, id[6] = { 0 }, r[6] = { 0 };
    ULONG now = NowMs(), dt, dHi, dNoLat, noLat, why = 0;
    BOOLEAN fwOk, idOk, rOk, intStuck;

    fwOk = NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_FWINFO, fw, 2));
    idOk = NT_SUCCESS(NvtReadBytes(&c->Spi, 0x1FB104, id, 6));
    rOk  = NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_RESET_COMPLETE, r, 6));
    if (fwOk) {
        c->ChkFw = ((ULONG)fw[0] << 8) | fw[1];
        if (!FwInfoValid(fw)) c->WdFwBad++;
    }
    if (idOk) c->ChkId = ((ULONG)id[3] << 16) | ((ULONG)id[4] << 8) | id[5];
    if (rOk) c->ChkRst = r[0];

    /* window for INT_STUCK (log only): G39_Hi >= 900/s or (Irq_Rd - Irq_Lat) >= 30/s */
    dt = now - c->WdLastChkMs; if (dt == 0) dt = 1;
    noLat = c->IrqRd - c->IrqLat;
    dHi = c->G39Hi - c->WdHi0;
    dNoLat = noLat - c->WdNoLat0;
    c->WdHi0 = c->G39Hi; c->WdNoLat0 = noLat; c->WdLastChkMs = now;
    intStuck = ((ULONGLONG)dHi * 1000 >= 900ULL * dt) || ((ULONGLONG)dNoLat * 1000 >= 30ULL * dt);

    /* 60 s after success without another sleep — success counted, failure counter reset */
    if (c->WdPendOk && c->WdA0FirstMs == 0 && (now - c->WdLastOkMs) >= WD_RESLEEP_MS) { c->WdPendOk = FALSE; gWdFails = 0; }

    if (!idOk || c->ChkId != WD_CHIP_ID) {       /* SPI dead (error or foreign chip-id) — do not download */
        c->WdSpiBad++; c->WdWhyM |= WD_WHY_SPIBAD;
        c->WdSusp = 0; c->WdFast = FALSE; c->WdA0FirstMs = 0;
        return;
    }
    if (!rOk || !fwOk) return;                   /* no data — decide nothing */
    if (r[0] == RST_STATE_NRUN) {                /* A3: INT silence goes to the log only */
        ULONG ref = (c->G39LastMs > c->StartMs) ? c->G39LastMs : c->StartMs;
        if ((now - ref) > c->WdA3Quiet) c->WdA3Quiet = now - ref;
    }
    if (r[0] == RST_STATE_NRUN && c->LastFrMs != 0 && (now - c->LastFrMs) < 2000) {   /* safety check */
        c->WdSusp = 0; c->WdFast = FALSE; c->WdA0FirstMs = 0;
        if (c->WdState == 1) c->WdState = 0;
        return;
    }
    if (r[0] < RST_STATE_REK || r[0] > RST_STATE_MAX) why |= WD_WHY_A0;
    if (!FwInfoValid(fw)) why |= WD_WHY_FWLOST;
    if (why == 0 || (now - c->WdAliveMs) < WD_GRACE_MS) {
        c->WdSusp = 0; c->WdFast = FALSE; c->WdA0FirstMs = 0;
        if (c->WdState == 1) c->WdState = 0;
        return;
    }

    /* suspicion: checks once per 1 s */
    c->WdFast = TRUE;
    if (c->WdState == 0) c->WdState = 1;
    if (c->WdA0FirstMs == 0) c->WdA0FirstMs = now;
    if (c->WdSusp < WD_SUSP_N) c->WdSusp++;
    if (c->WdSusp < WD_SUSP_N) return;
    if (c->WdState != 3 && (LONG)(now - c->WdNextMs) < 0) return;   /* backoff: wait, do not count the trigger */

    /* TRIGGER */
    c->WdTrig++;
    c->WdWhyM |= why | (intStuck ? WD_WHY_INTSTUCK : 0);
    c->WdTrigMs = now;
    c->WdSusp = 0; c->WdFast = FALSE;
    c->WdAliveMs = now;                          /* the next trigger no earlier than 30 s from now */
    if (c->WdState == 3) { c->WdA0FirstMs = 0; return; }   /* gave up: counter only */

    c->WdPreRst = r[0];
    c->WdPreFw = c->ChkFw;
    c->WdPreId = c->ChkId;
    c->WdRst6a = Be4(r);
    c->WdRst6b = ((ULONG)r[4] << 8) | r[5];
    {
        UCHAR ev[16];
        ULONG k;
        if (NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF, ev, 16)))
            for (k = 0; k < 4; k++) c->WdEv[k] = Be4(&ev[4 * k]);
    }
    c->WdIntHi = (ULONG)(((ULONGLONG)dHi * 1000) / dt);
    c->WdRdNoLat = (ULONG)(((ULONGLONG)dNoLat * 1000) / dt);
    c->WdLastFrAge = (c->LastFrMs != 0) ? (now - c->LastFrMs) : 0xFFFFFFFFUL;

    if (c->WdPendOk && (c->WdA0FirstMs - c->WdLastOkMs) < WD_RESLEEP_MS) {   /* went to sleep again <60 s after success */
        c->WdPendOk = FALSE; c->WdReFail++; gWdFails++;
    }
    c->WdA0FirstMs = 0;

    c->WdMode = PrbReadWdMode();                 /* kill switch — once more before acting */
    if (c->WdMode == 0) { c->WdState = 0; PrbWdSave(c, TRUE); return; }
    if (c->WdMode == 1) { c->WdWould++; c->WdState = 0; PrbWdSave(c, TRUE); return; }
    if (gWdEpisodes >= WD_MAX_EPIS || gWdFails >= WD_MAX_FAILS) { c->WdState = 3; PrbWdSave(c, TRUE); return; }
    if (c->Stop != 0) return;

    PrbWdRecover(c);
}

/* ======================= v28: power, forced re-download, WdForce, WDT ======================= */
#define RL_WHY_D0        1UL         /* internal request bits (in the registry — Fw_ReloadWhyBits) */
#define RL_WHY_RESTART   2UL
#define RL_WHY_WDFORCE   4UL
#define RL_WHY_RETRY     8UL
#define RL_WHY_WDT       16UL
#define RL_WHY_DISP      32UL        /* v30: the display-on check found a sick chip (Fw_ReloadWhy 7) */
#define RL_WHY_RESUME    64UL        /* v30: leaving suspend (DispSuspend), like OEM nvt_ts_resume (Fw_ReloadWhy 8) */
#define RL_CODE_DISP     7UL
#define RL_CODE_RESUME   8UL
#define RL_RC_ABORT      0x100UL     /* aborted by pause/stop between attempts */
#define RL_RC_NOCHIP     0xE0UL      /* chip-id != 0x326503 — do not download */
#define RL_RC_NOKEY      0xE1UL
#define RL_RC_FEFAIL     0xE2UL      /* v29: FE -> 0xAA + chip-trim did not bring back chip-id 0x326503 */
#define RL_GAP_MS        30000UL     /* no more than 1 re-download per 30 s */
#define RL_MAX_RETRY     2UL
#define D0EXIT_WAIT_MS   1500UL
#define WDT_BAD_RUN      10UL        /* Linux nvt_wdt_fw_recovery: >10 FD reads in a row */
#define WDT_NOGOOD_MS    2000UL
#define WDT_GRACE_MS     5000UL

/* Services\pipaprobe\Parameters\<name> (PASSIVE); no value -> def */
static ULONG PrbReadParam(_In_ PCWSTR name, _In_ ULONG def)
{
    WDFKEY k;
    UNICODE_STRING n;
    ULONG v = def;
    RtlInitUnicodeString(&n, name);
    if (NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &k))) {
        if (!NT_SUCCESS(WdfRegistryQueryULong(k, &n, &v))) v = def;
        WdfRegistryClose(k);
    }
    return v;
}

static VOID PrbRlSave(_In_ PRB_CTX *c, _In_ BOOLEAN flush)
{
    WDFKEY key;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) return;
    PrbRlPut(c, key);
    if (flush) (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(key));
    WdfRegistryClose(key);
}

/* limit: >= 30 s have passed since the end of the previous (any) re-download */
static BOOLEAN PrbRateOk(_In_ PRB_CTX *c)
{
    return (c->LastFlashMs == 0 || (NowMs() - c->LastFlashMs) >= RL_GAP_MS) ? TRUE : FALSE;
}

/* request bits -> reason code for Fw_ReloadWhy */
static ULONG PrbWhyCode(_In_ ULONG why)
{
    if (why & RL_WHY_WDFORCE) return 1;
    if (why & RL_WHY_RESUME) return RL_CODE_RESUME;   /* v30 */
    if (why & RL_WHY_DISP) return RL_CODE_DISP;       /* v30 */
    if (why & RL_WHY_WDT) return 2;
    if (why & RL_WHY_D0) return 3;
    if (why & RL_WHY_RESTART) return 4;
    return 0;
}

/* Forced re-download (from the polling thread only, PASSIVE; SPI belongs to the thread only).
 * Like Linux nvt_ts_resume / nvt_wdt_fw_recovery: nvt_update_firmware (bootloader reset + download + REK).
 * rc = (step << 4) | ok [| RL_RC_ABORT], or RL_RC_NOCHIP / RL_RC_NOKEY. The rate limit is checked by the caller. */
static ULONG PrbForceReflash(_Inout_ PRB_CTX *c, _In_ ULONG why)
{
    WDFKEY key;
    UCHAR f[2] = { 0 };
    ULONG t0 = NowMs(), rc, code;
    BOOLEAN aborted = FALSE;
    /* v31 (review A): why 7 may turn out to be a noop (NOCHIP without a write to the chip). Then the state of the last real download
     * (Fw_* step diagnostics, Fw_ReloadPreId/PreRst/WhyBits/Rc) and another's deferred retry stay as they were. */
    FW_LD svLd;
    ULONG svRetryN = 0, svRetryAt = 0, svRetryWhy = 0, svWhyBits = 0, svPreId = 0, svPreRst = 0;
    BOOLEAN disp = (why & RL_WHY_DISP) ? TRUE : FALSE;
    BOOLEAN penDue = (c->PenDue != 0) ? TRUE : FALSE;

    PrbPenDisarm(c);                             /* pen-01 (review M3): on all paths; a successful download will re-schedule (PrbAccount) */
    if (disp) {
        svLd = c->Ld;
        svRetryN = c->RlRetryN; svRetryAt = c->RlRetryAt; svRetryWhy = c->RlRetryWhy;
        svWhyBits = c->RlWhyBits; svPreId = c->RlPreId; svPreRst = c->RlPreRst;
    } else {
        RtlZeroMemory(&svLd, sizeof(svLd));
    }
    if (c->PauseReq == 0 && c->Stop == 0) InterlockedExchange(&c->FlAbort, 0);
    if (why & RL_WHY_RETRY) {
        code = c->RlRetryWhy;                    /* the retry inherits the reason */
    } else {
        code = PrbWhyCode(why);
        c->RlRetryN = 0; c->RlRetryAt = 0; c->RlRetryWhy = code;
    }
    c->RlWhyBits = why; c->RlWhyAll |= why;
    FwLdBegin(&c->Ld, PrbSwrstParam(L"SwrstAddr", NT_SWRST_SIF_ADDR));   /* v29: default 0x1FB43E (OEM) */
    PrbEv(c, EV_FL_START, code, t0);             /* v30: mark */

    /* v29: WDT trigger, EVENT_BUF[0] = 0xFE -> 0xAA first, like OEM (nt36xxx.c:1811-1814); FD -> L1 right away */
    if ((why & RL_WHY_WDT) && c->WdtFe) {
        c->Ld.WdtIdle = FwSwResetIdle(&c->Spi, c->Ld.Addr); c->Ld.IdleCnt++;
        c->WdtFeIdle++;
    }
    c->RlPreId = FwReadChipId(&c->Spi);
    c->RlPreRst = FwReadRst(&c->Spi);
    /* v29: FEFEFE / RESET_COMPLETE FE -> 0xAA + chip-trim; NOCHIP only if chip-id is still not 0x326503 after that */
    if (!FwLivePrep(&c->Spi, &c->Ld, c->RlPreId, c->RlPreRst)) {
        /* v30: resume after deep sleep (HOST_CMD 0x11): OEM nvt_ts_resume sends 0x69 and downloads without checking chip-id
         * (nt36xxx_fw_update.c:671-680, 816-840). If chip-id is not readable — first 0xAA + chip-trim (Fw_FePre = 2). */
        if ((why & RL_WHY_RESUME) && !c->Ld.FePre) {
            c->Ld.FePre = 2;
            c->Ld.IdleRc = FwSwResetIdle(&c->Spi, c->Ld.Addr); c->Ld.IdleCnt++;
            c->Ld.IdleId = FwReadChipId(&c->Spi);
            c->Ld.TrimOk = FwChipTrim(&c->Spi, c->Ld.Addr, &c->Ld.TrimTries, &c->Ld.TrimId) ? 1UL : 0UL; c->Ld.TrimCnt++;
        }
        if (!c->Ld.TrimOk) {
            rc = c->Ld.FePre ? RL_RC_FEFAIL : RL_RC_NOCHIP;
            goto done;
        }
    }

    (VOID)PrbWdLiftAll(c);                       /* tip=0 for active contacts before the download */
    if (c->FlAbort != 0 || c->Stop != 0) { rc = RL_RC_ABORT; aborted = TRUE; goto done; }

    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) { rc = RL_RC_NOKEY; goto done; }
    rc = FwLiveFlash(key, &c->Spi, &c->Ld, &c->FlAbort);   /* L1 (3 attempts) -> L2 (0xAA + chip-trim + 3 attempts) */
    WdfRegistryClose(key);
    if (!(rc & 1) && (c->FlAbort != 0 || c->Stop != 0)) aborted = TRUE;
    rc |= (aborted ? RL_RC_ABORT : 0);

done:
    if (rc == RL_RC_NOCHIP && disp && c->Ld.FePre == 0) {
        /* v31: why 7 with chip-id "not 0x326503 and not FE": nothing written to the chip (neither 0xAA nor 0x69). Not a download:
         * no FailRun/Wd_Dead, no 30 s limit (LastFlashMs), no WDT and watchdog pause, frame state untouched.
         * Review A: restore Fw_* / Fw_Reload* and the deferred retry (RlRetry*) as they were before the call; Fw_ReloadRc
         * stays from the last real download. Only Fw_ReloadNoop and a flash-end event with aux lo-bit2 (4). */
        c->Ld = svLd;
        c->RlRetryN = svRetryN; c->RlRetryAt = svRetryAt; c->RlRetryWhy = svRetryWhy;
        c->RlWhyBits = svWhyBits; c->RlPreId = svPreId; c->RlPreRst = svPreRst;
        c->RlNoop++;
        PrbEv(c, EV_FL_END, (code << 8) | 4UL, NowMs());
        PrbHbKick(c, HB_EV_FLASH);
        PrbRlSave(c, TRUE);
        if (penDue) PrbPenArm(c, c->PenArmWhy);  /* pen-01: nothing was written to the chip — the command stays valid */
        return rc;
    }
    PrbWdResetTouch(c);
    c->RlResRst = FwReadRst(&c->Spi);
    c->RlResNf = (NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_FWINFO, f, 2)) && FwInfoValid(f)) ? 1UL : 0UL;
    c->RlRc = rc;
    PrbAccount(c, code, t0, (rc & 1) ? TRUE : FALSE, aborted);   /* limit, Fw_Reload*, Wd_Dead */
    if (rc & 1) {
        c->RlRetryN = 0; c->RlRetryAt = 0;
        if (c->Dead) { c->Dead = 0; c->DeadMs = 0; }           /* exit from "touch dead" (WdForce) */
    } else if (!aborted && !c->Dead && !(why & (RL_WHY_WDT | RL_WHY_DISP)) && c->RlRetryN < RL_MAX_RETRY) {   /* v30: DISP like WDT */
        c->RlRetryN++;                                         /* the retry no earlier than the 30 s limit */
        c->RlRetryAt = NowMs() + RL_GAP_MS;
        if (c->RlRetryAt == 0) c->RlRetryAt = 1;
    }
    /* pause for the v27 watchdog and the WDT trigger after any download */
    c->WdAliveMs = NowMs(); c->WdSusp = 0; c->WdFast = FALSE; c->WdA0FirstMs = 0;
    c->WdtGraceMs = NowMs(); c->BadRun = 0; c->LastGoodMs = NowMs();
    PrbRlSave(c, TRUE);
    return rc;
}

/* v29: WdForce=2 — diagnostics WITHOUT download: 0xAA (15 ms) -> chip-trim (0x69 + 0x1FB104, up to 5 times).
 * Answers the questions "does SIF respond to SWRST in the FE state" and "does 0x69 to 0x1FB43E really reset a live MCU"
 * (RESET_COMPLETE after trim should stop being A3). After that the MCU is in the bootloader: touch does not work until a download
 * (WdForce=1, or the v27 watchdog after >=30 s). Does not touch the re-download count or the 30 s limit.
 * Fw_DiagRc: bit0 = chip-id 0x326503 after trim, bit4 = SPI error on 0xAA, bit5 = RESET_COMPLETE after trim is not A3. */
static ULONG PrbFwDiag(_Inout_ PRB_CTX *c)
{
    UCHAR f[2] = { 0 };
    ULONG rc = 0, tries = 0, tid = 0;
    BOOLEAN ok;

    (VOID)PrbWdLiftAll(c);
    c->DgAddr = PrbSwrstParam(L"SwrstAddr", NT_SWRST_SIF_ADDR);
    c->DgPreId = FwReadChipId(&c->Spi);
    c->DgPreRst = FwReadRst(&c->Spi);
    c->DgIdleRc = FwSwResetIdle(&c->Spi, c->DgAddr); c->Ld.IdleCnt++;
    c->DgIdleId = FwReadChipId(&c->Spi);
    c->DgIdleRst = FwReadRst(&c->Spi);
    ok = FwChipTrim(&c->Spi, c->DgAddr, &tries, &tid); c->Ld.TrimCnt++;
    c->DgTries = tries;
    c->DgId = tid;
    c->DgRst = FwReadRst(&c->Spi);
    c->DgNf = (NT_SUCCESS(NvtReadBytes(&c->Spi, NT_EVENT_BUF | NVT_EVB_FWINFO, f, 2)) && FwInfoValid(f)) ? 1UL : 0UL;
    if (ok) rc |= 0x01;
    if (c->DgIdleRc != 1) rc |= 0x10;
    if (c->DgRst != RST_STATE_NRUN) rc |= 0x20;
    c->DgRc = rc;
    c->DgCnt++;
    c->DgMs = NowMs();
    /* frame/INT state — from a clean slate; v27 watchdog and WDT — pause (30 s / 5 s) to leave time for WdForce=1 */
    PrbWdResetTouch(c);
    c->WdAliveMs = NowMs(); c->WdSusp = 0; c->WdFast = FALSE; c->WdA0FirstMs = 0;
    c->WdtGraceMs = NowMs(); c->BadRun = 0; c->LastGoodMs = NowMs();
    return rc;
}

/* v31: Parameters\HbSec (heartbeat period, s) and HbNow (!= 0 -> one write immediately, HbNow = 0). Once per 1 s, PASSIVE. */
static VOID PrbHbPoll(_Inout_ PRB_CTX *c)
{
    WDFKEY k;
    UNICODE_STRING n;
    ULONG v;
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_SET_VALUE,
                                                       WDF_NO_OBJECT_ATTRIBUTES, &k))) return;
    RtlInitUnicodeString(&n, L"HbSec");
    if (!NT_SUCCESS(WdfRegistryQueryULong(k, &n, &v)) || v == 0) v = HB_DEF_SEC;
    if (v > HB_MAX_SEC) v = HB_MAX_SEC;
    c->HbPeriod = v * 1000UL;
    RtlInitUnicodeString(&n, L"HbNow");
    if (NT_SUCCESS(WdfRegistryQueryULong(k, &n, &v)) && v != 0) {
        (VOID)WdfRegistryAssignULong(k, &n, 0);
        c->HbNowCnt++;
        PrbHbKick(c, HB_EV_HBNOW);
    }
    WdfRegistryClose(k);
}

/* WdForce report: WdForce_Done (+1, survives restarts), WdForce_Rc, WdForce_Ms in Parameters.
 * v31: clear = TRUE — WdForce was performed another way (resume in suspend): first WdForce = 0. */
static VOID PrbWfDone(_Inout_ PRB_CTX *c, _In_ ULONG v, _In_ ULONG rc, _In_ BOOLEAN clear)
{
    WDFKEY k;
    UNICODE_STRING n;
    ULONG done = 0;
    c->WfSeen = v;
    c->WfRc = rc;
    if (NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_SET_VALUE,
                                                      WDF_NO_OBJECT_ATTRIBUTES, &k))) {
        if (clear) { RtlInitUnicodeString(&n, L"WdForce"); (VOID)WdfRegistryAssignULong(k, &n, 0); }
        RtlInitUnicodeString(&n, L"WdForce_Done");
        if (!NT_SUCCESS(WdfRegistryQueryULong(k, &n, &done))) done = 0;
        done++;
        c->WfDone = done;
        Put(k, L"WdForce_Done", done);
        Put(k, L"WdForce_Rc", rc);
        Put(k, L"WdForce_Ms", NowMs());
        (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(k));
        WdfRegistryClose(k);
    }
    PrbRlSave(c, TRUE);
}

/* WdForce: Services\pipaprobe\Parameters (the service's own key). !=0 -> immediately 0, re-download, WdForce_Done/Rc/Ms.
 * Works in the Wd_Dead state too (this is the way out of it). Until the 30 s limit has passed — the value is not touched (runs later). */
static VOID PrbWdForcePoll(_Inout_ PRB_CTX *c)
{
    WDFKEY k;
    UNICODE_STRING n;
    ULONG v = 0, rc;

    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_SET_VALUE,
                                                       WDF_NO_OBJECT_ATTRIBUTES, &k))) return;
    RtlInitUnicodeString(&n, L"WdForce");
    if (!NT_SUCCESS(WdfRegistryQueryULong(k, &n, &v)) || v == 0) { WdfRegistryClose(k); return; }
    if (v != 2 && !PrbRateOk(c)) { c->RlDefer++; WdfRegistryClose(k); return; }   /* v29: diagnostics (2) — no limit */
    (VOID)WdfRegistryAssignULong(k, &n, 0);      /* one-shot: clear BEFORE the download (no loop on failure) */
    (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(k));
    WdfRegistryClose(k);

    if (v == 2) rc = 0x200UL | PrbFwDiag(c);     /* v29: WdForce_Rc = 0x2xx — diagnostics, not a download */
    else rc = PrbForceReflash(c, RL_WHY_WDFORCE);
    PrbWfDone(c, v, rc, FALSE);
}

/* WDT trigger ("IRQ without frames"): INT present but EVENT_BUF is solid FD/FE (boot 2 state after sleep) */
static VOID PrbWdtCheck(_Inout_ PRB_CTX *c)
{
    ULONG now = NowMs(), rc, mode;

    if (c->BadRun < WDT_BAD_RUN || (now - c->LastGoodMs) < WDT_NOGOOD_MS) return;
    if ((now - c->WdtGraceMs) < WDT_GRACE_MS) return;
    if (!PrbRateOk(c)) return;
    if (c->WdtLastMs != 0 && (now - c->WdtLastMs) < RL_GAP_MS) return;   /* log mode also at most that often */

    mode = PrbReadWdMode();                      /* the same kill switch as the v27 watchdog */
    c->WdtLastMs = now; if (c->WdtLastMs == 0) c->WdtLastMs = 1;
    c->WdtPreRaw = c->Raw0; c->WdtPreRun = c->BadRun;
    if (mode == 0) { c->WdtOff++; return; }
    c->WdtTrig++;
    if (mode == 1) { c->WdtWould++; PrbRlSave(c, TRUE); return; }

    c->WdtState = 2;
    c->WdtFe = ((c->Raw0 >> 24) == 0xFE) ? TRUE : FALSE;   /* v29: OEM point_data[1] == 0xFE -> idle (nt36xxx.c:1813) */
    rc = PrbForceReflash(c, RL_WHY_WDT);
    c->WdtFe = FALSE;
    if (rc & 1) c->WdtOk++;
    else if (!(rc & RL_RC_ABORT)) c->WdtFail++;
    c->WdtState = 0;
    PrbRlSave(c, TRUE);
}

/* once per 1 s (working state): WdForce, retry of a failed re-download, WDT */
static VOID PrbSecondTick(_Inout_ PRB_CTX *c)
{
    if (c->Stop != 0 || c->PauseReq != 0) return;
    PrbHbPoll(c);                                /* v31 */
    PrbWdForcePoll(c);
    if (c->Stop != 0 || c->PauseReq != 0 || c->Dead) return;
    if (c->RlRetryAt != 0 && (LONG)(NowMs() - c->RlRetryAt) >= 0 && PrbRateOk(c)) {
        c->RlRetryAt = 0;
        (VOID)PrbForceReflash(c, RL_WHY_RETRY);
        return;
    }
    PrbWdtCheck(c);
}

/* pause (D3): no SPI, 1 ms timer released; wait for D0Entry or stop */
static VOID PrbPause(_Inout_ PRB_CTX *c)
{
    ULONG t0 = NowMs();
    if (c->PenOn) { PrbPenDisarm(c); PrbPenLift(c); }   /* pen-01: non-blocking; if not delivered the loop will deliver it */
    if (c->TmrHeld) { (VOID)ExSetTimerResolution(0, FALSE); c->TmrHeld = FALSE; }
    c->Paused = TRUE;
    c->PauseCnt++;
    KeSetEvent(&c->PausedEvt, 0, FALSE);         /* v29 (Z1): D0Exit acknowledgement — BEFORE the registry write */
    PrbHeartbeat(c);                             /* Th_Paused=1, D0Exit_* (no flush) */
    while (c->Stop == 0 && c->PauseReq != 0)
        (VOID)KeWaitForSingleObject(&c->WakeEvt, Executive, KernelMode, FALSE, NULL);
    KeClearEvent(&c->PausedEvt);
    c->Paused = FALSE;
    c->PausedMs += NowMs() - t0;
    if (c->Stop != 0) return;
    InterlockedExchange(&c->FlAbort, 0);
    if (c->G39 != NULL && !c->Dead && !c->Susp) { (VOID)ExSetTimerResolution(10000, TRUE); c->TmrHeld = TRUE; }   /* v30: !Susp */
    c->CkPhase = 0;                              /* v30: the display-on check window after D3 is invalid */
    PrbWdResetTouch(c);                          /* INT latch and frame — from a clean slate */
    c->WdAliveMs = NowMs(); c->WdLastChkMs = NowMs(); c->WdSusp = 0; c->WdFast = FALSE; c->WdA0FirstMs = 0;
    c->WdHi0 = c->G39Hi; c->WdNoLat0 = c->IrqRd - c->IrqLat;
    c->WdtGraceMs = NowMs(); c->LastGoodMs = NowMs(); c->BadRun = 0;
    if (!c->Dead && !c->Susp) PrbPenArm(c, PEN_WHY_D0);   /* pen-01: if there is a D0 download, it will re-schedule */
}

/* "touch dead" (Wd_Dead=1): INT and SPI are not polled, the TLMM edge latch is disabled, the 1 ms timer released.
 * Once per 500 ms: pause/stop, WdForce (the only exit besides restart-device), heartbeat once per 5 s. */
static VOID PrbDeadStep(_Inout_ PRB_CTX *c, _Inout_ ULONG *lastHb, _Inout_ ULONG *lastSec)
{
    LARGE_INTEGER due;
    ULONG now = NowMs();
    if (!c->DeadIdle) {
        c->DeadIdle = TRUE;
        if (c->TmrHeld) { (VOID)ExSetTimerResolution(0, FALSE); c->TmrHeld = FALSE; }
        if (c->G39 != NULL) {                    /* RAW_STATUS_EN=0: edges are no longer latched */
            WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x8),
                                 READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x8)) & ~(1UL << 4));
            WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC), 0);
        }
        c->RlRetryAt = 0; c->RlRetryN = 0;
        PrbHeartbeat(c);
        PrbRlSave(c, TRUE);                      /* Wd_Dead=1 — to disk immediately */
        *lastHb = now;
    }
    if ((now - *lastSec) >= 1000) {
        *lastSec = now;
        PrbHbPoll(c);                            /* v31 */
        PrbWdForcePoll(c);                       /* success -> Dead=0 */
        if (!c->Dead) {                          /* revived: restore the latch and the timer */
            c->DeadIdle = FALSE;
            if (c->G39 != NULL) {
                WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x8), c->IcNew);
                WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC), 0);
                c->G39Prev = READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x4)) & 1;
                (VOID)ExSetTimerResolution(10000, TRUE); c->TmrHeld = TRUE;
            }
            PrbRlSave(c, TRUE);
            return;
        }
    }
    PrbHbStep(c, lastHb);                        /* v31: instead of a write once per 5 s */
    due.QuadPart = -5000000;                     /* 500 ms: D0Exit gets the pause acknowledgement < 1500 ms */
    (VOID)KeWaitForSingleObject(&c->StopEvt, Executive, KernelMode, FALSE, &due);
}

/* request from D0Entry / PrepareHardware (RL_WHY_D0 | RL_WHY_RESTART); the caller checked the limit */
static VOID PrbReflashJob(_Inout_ PRB_CTX *c, _In_ ULONG why)
{
    if ((why & RL_WHY_D0) && PrbReadParam(L"D0Reflash", 1) == 0) { c->RlSkip++; why &= ~RL_WHY_D0; }
    if (c->Dead) { c->RlSkip++; why = 0; }       /* in "touch dead" — WdForce or restart-device only */
    if (why == 0) { PrbRlSave(c, TRUE); return; }
    (VOID)PrbForceReflash(c, why);
}

/* ======================= v30: display-on check, suspend / resume ======================= */
#define DISP_WIN_MS      1000UL      /* window for FD confirmation on INT after display-on */
#define CK_HEALTHY       1UL         /* good read on INT in the window */
#define CK_QUIET         2UL         /* chip-id ok, in the window neither a good read nor an FD run (INT silence) — do not touch */
#define CK_SICK_FD       3UL         /* 10 or more FD/FE/0x77 on INT in a row, not a single good one */
#define CK_SICK_FE       4UL         /* chip-id FEFEFE or RESET_COMPLETE FE (confirmed by a 2nd read 20 ms later) */
#define CK_SICK_ID       5UL         /* chip-id is not 0x326503 in two reads 20 ms apart */
#define CK_OFF           6UL         /* Parameters\DispCheck = 0 */
#define CK_SKIP          7UL         /* Wd_Dead: check not performed */
#define RES_DELAY_DEF    100UL       /* Parameters\ResDelayMs: pause before the download on display-on (panel/RESX) */
#define RES_DELAY_MAX    2000UL
#define SUSP_TICK_MS     1000UL

static VOID PrbDispVerdict(_Inout_ PRB_CTX *c, _In_ ULONG v)
{
    c->CkVerdict = v;
    c->CkDoneMs = NowMs();
    c->CkPhase = 0;
    PrbEv(c, EV_DISP_CHK, v, c->CkDoneMs);
    if ((v == CK_HEALTHY || v == CK_QUIET || v == CK_OFF) && c->CkPend) {   /* v31: a newer check cancels the old one */
        c->CkPend = FALSE; c->CkCancel++;
    }
    if (v == CK_SICK_ID) {
        /* v31: log only. chip-id "not 0x326503 and not FEFEFE" is neither the FE state nor WDT (in FD chip-id is readable);
         * the download here ended with rc 0xE0 (NOCHIP) without any write to the chip, but ate the 30 s limit (WDT stayed silent)
         * and +1 to FailRun (3 -> Wd_Dead). Real FW death is caught by the WDT trigger and the v27 watchdog. */
        c->CkSick++; c->CkIdLog++;
    } else if (v == CK_SICK_FD || v == CK_SICK_FE) {
        c->CkSick++;
        c->CkPend = TRUE; c->CkDeferred = FALSE;
        c->CkFl0 = c->LastFlashMs;               /* if someone else (WDT/watchdog) re-downloads before our download — cancel */
        c->CkGoodP = c->GoodReads;               /* if a good frame arrives — cancel */
    }
    PrbRlSave(c, TRUE);
}

/* display-on (0/2 -> 1) in the working state: cheap SPI reads, the decision — here or in the DISP_WIN_MS window.
 * Blind EVENT_BUF read (not on INT) for diagnostics only: in v23 it gave FD even on a healthy chip. */
static VOID PrbDispCheckStart(_Inout_ PRB_CTX *c)
{
    UCHAR ev[80];
    ULONG id, rst;
    if (PrbReadParam(L"DispCheck", 1) == 0) { c->CkSkip++; PrbDispVerdict(c, CK_OFF); return; }
    c->CkCnt++;
    c->CkMs = c->CkT0 = NowMs();
    c->CkId2 = 0;
    id = FwReadChipId(&c->Spi);
    rst = FwReadRst(&c->Spi);
    c->CkRaw0 = NT_SUCCESS(SpiReadLong(&c->Spi, NT_EVENT_BUF, ev, 79)) ? Be4(ev) : 0xFFFFFFFFUL;
    c->CkId = id; c->CkRst = rst;
    if (id != NT_CHIP_ID || rst == 0xFEUL) {     /* one bad read (the panel is just turning on) — not yet a diagnosis */
        SleepMs(20);
        id = FwReadChipId(&c->Spi);
        rst = FwReadRst(&c->Spi);
        c->CkId2 = id;
        if (id == 0xFEFEFEUL || rst == 0xFEUL) { PrbDispVerdict(c, CK_SICK_FE); return; }
        if (id != NT_CHIP_ID) { PrbDispVerdict(c, CK_SICK_ID); return; }
    }
    c->CkPhase = 1;                              /* chip-id ok: wait for evidence on INT (like Linux: >10 FD packets) */
    c->CkBad0 = c->BadReads;
    c->CkGood0 = c->GoodReads;
}

static VOID PrbDispCheckEval(_Inout_ PRB_CTX *c)
{
    if (c->GoodReads != c->CkGood0) { PrbDispVerdict(c, CK_HEALTHY); return; }
    if (c->BadRun >= SER_MIN_BAD && (c->BadReads - c->CkBad0) >= SER_MIN_BAD) { PrbDispVerdict(c, CK_SICK_FD); return; }
    if ((NowMs() - c->CkT0) >= DISP_WIN_MS) PrbDispVerdict(c, CK_QUIET);
}

/* sick -> PrbForceReflash(why 7) through the 30 s limit; before the download — check it has not recovered / been re-downloaded another way */
static VOID PrbDispPendStep(_Inout_ PRB_CTX *c)
{
    if (c->GoodReads != c->CkGoodP || c->LastFlashMs != c->CkFl0) { c->CkPend = FALSE; c->CkCancel++; PrbRlSave(c, FALSE); return; }
    if (!PrbRateOk(c)) { if (!c->CkDeferred) { c->CkDeferred = TRUE; c->CkDefer++; } return; }
    c->CkPend = FALSE;
    /* v31: re-check right before acting (the download could have waited up to 30 s for the limit). FE verdict: chip-id and
     * RESET_COMPLETE normal again — cancel. FD verdict: a good frame cancels this path (above). */
    if (c->CkVerdict == CK_SICK_FE) {
        ULONG id = FwReadChipId(&c->Spi), rst = FwReadRst(&c->Spi);
        c->CkRecheck++;
        if (id == NT_CHIP_ID && rst != 0xFEUL) { c->CkCancel++; PrbRlSave(c, FALSE); return; }
    }
    /* v31: the same switch as for WDT and the v27 watchdog: 0 nothing, 1 counter only, 2 act */
    {
        ULONG mode = PrbReadWdMode();
        if (mode == 0) { c->CkWdOff++; PrbRlSave(c, FALSE); return; }
        if (mode == 1) { c->CkWould++; PrbRlSave(c, FALSE); return; }
    }
    c->CkFlash++;
    (VOID)PrbForceReflash(c, RL_WHY_DISP);
}

/* display-off with DispSuspend=1: HOST_CMD 0x11 (deep sleep), like OEM nvt_ts_suspend (nt36xxx.c:3749-3851, branch db_wakeup == 0).
 * We do not enter if resume would be blocked by the 30 s limit (last download < 30 s ago and it was not a resume) or a retry of a failed
 * download is pending (the chip is unhealthy anyway). Susp_SkipWhy: 1 Wd_Dead, 2 limit, 3 retry pending, 4 screen already on. */
static VOID PrbSuspend(_Inout_ PRB_CTX *c)
{
    ULONG t0 = NowMs(), why = 0;
    NTSTATUS st;
    if (c->Dead) why = 1;
    else if (!PrbRateOk(c) && c->LastFlashWhy != RL_CODE_RESUME) why = 2;
    else if (c->RlRetryAt != 0) why = 3;
    else if (c->DispState != 0) why = 4;
    c->SuspRetry = (why == 2) ? TRUE : FALSE;    /* limit: enter later if the screen is still off */
    if (why) {
        c->SuspSkip++; c->SuspSkipWhy = why;
        PrbEv(c, EV_SUSP_SKIP, why, t0);
        PrbRlSave(c, TRUE);
        return;
    }
    c->CkPhase = 0; c->CkPend = FALSE;           /* the display-on check is replaced by resume (it always downloads) */
    (VOID)PrbWdLiftAll(c);                       /* OEM: release all touches (:3816-3828) */
    st = NvtWrite8(&c->Spi, NT_EVENT_BUF | NVT_EVB_HOST_CMD, 0x11);   /* OEM :3800-3803 «deep sleep mode» */
    SleepMs(50);                                 /* OEM :3844 msleep(50) */
    c->Susp = TRUE;
    c->SuspCnt++;
    c->SuspRc = NT_SUCCESS(st) ? 1UL : 2UL;
    c->SuspMs = t0;
    c->SuspIrqCur = 0;
    if (c->TmrHeld) { (VOID)ExSetTimerResolution(0, FALSE); c->TmrHeld = FALSE; }   /* do not wake the CPU every 1 ms anymore */
    if (c->G39 != NULL) WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC), 0);   /* latch from a clean slate */
    PrbEv(c, EV_SUSP, c->SuspRc, t0);
    PrbRlSave(c, TRUE);
}

/* leaving suspend: why 1 display-on, 2 DispSuspend -> 0, 4 WdForce. Always a download (deep sleep does not end by itself
 * without a HW reset; OEM nvt_ts_resume -> nvt_update_firmware). The 30 s limit does not apply if the last download was a resume too. */
static VOID PrbResume(_Inout_ PRB_CTX *c, _In_ ULONG why)
{
    ULONG t0 = NowMs(), rc, dl;
    if (!PrbRateOk(c) && c->LastFlashWhy != RL_CODE_RESUME) {   /* by construction PrbSuspend cannot happen; safety check */
        c->ResDefer++;
        return;                                  /* stay in suspend, the next tick will try again */
    }
    if (why == 1) {
        dl = PrbReadParam(L"ResDelayMs", RES_DELAY_DEF);
        if (dl > RES_DELAY_MAX) dl = RES_DELAY_MAX;
        c->ResDelay = dl;
        if (dl) SleepMs(dl);                     /* OEM :3897: RESX and panel DSI commands — before the download */
    }
    if (c->Stop != 0 || c->PauseReq != 0) return;   /* D0Exit/stop: resume after the pause */
    if (c->G39 != NULL) {                        /* INT latch and 1 ms timer — as in the working state */
        WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC), 0);
        c->G39Prev = READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x4)) & 1;
        if (!c->TmrHeld) { (VOID)ExSetTimerResolution(10000, TRUE); c->TmrHeld = TRUE; }
    }
    c->ResCnt++; c->ResWhy = why; c->ResMs = t0;
    if (!PrbRateOk(c)) c->ResBypass++;
    InterlockedAnd(&c->ReflashReq, ~(LONG)(RL_WHY_D0 | RL_WHY_RESTART));   /* the resume download covers them */
    rc = PrbForceReflash(c, RL_WHY_RESUME);
    c->ResRc = rc;
    if (rc & RL_RC_ABORT) {                      /* D0Exit/stop in the middle of a download: stay in suspend */
        c->ResAbort++;
        if (c->TmrHeld) { (VOID)ExSetTimerResolution(0, FALSE); c->TmrHeld = FALSE; }
        PrbEv(c, EV_RES, rc & 0xFFFF, NowMs());
        PrbRlSave(c, TRUE);
        return;
    }
    c->Susp = FALSE;
    PrbHbKick(c, HB_EV_SUSP);                    /* v31 */
    if (rc & 1) { c->ResOk++; c->ResReadyMs = NowMs() - ((why == 1) ? c->DispOnMs : t0); }
    else { c->ResFail++; c->ResReadyMs = 0xFFFFFFFFUL; }
    PrbEv(c, EV_RES, rc & 0xFFFF, NowMs());
    PrbRlSave(c, TRUE);
}

/* thread in suspend: no SPI, no v27 watchdog and WDT, 1 ms timer released. Woken by DispEvt (callback, D0Exit)
 * or once per 1 s: INT latch (counter Susp_IrqSec only — seconds with an edge; INT does not go to the GIC anyway since v25),
 * DispSuspend, WdForce. */
static VOID PrbSuspStep(_Inout_ PRB_CTX *c, _Inout_ ULONG *lastHb, _Inout_ ULONG *lastSec)
{
    PVOID objs[2];
    LARGE_INTEGER due;
    ULONG now = NowMs(), why = 0, wf = 0;

    (VOID)InterlockedExchange(&c->DispOnReq, 0);   /* decision — by the current state, not by the request history */
    (VOID)InterlockedExchange(&c->DispOffReq, 0);
    if ((now - *lastSec) >= SUSP_TICK_MS) {
        *lastSec = now;
        if (c->G39 != NULL && (READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC)) & 1)) {
            WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC), 0);
            c->SuspIrqSec++; c->SuspIrqCur++;
            if (c->SuspIrqCur == 1) c->SuspIrqFirstMs = now;
        }
        PrbHbPoll(c);                            /* v31: HbNow works in suspend too */
        wf = PrbReadParam(L"WdForce", 0);
        if (PrbReadParam(L"DispSuspend", 0) != 1) why = 2;   /* 1 -> 0 on the fly: straight back to the working state */
        else if (wf != 0) why = 4;
    }
    if (c->DispState == 1 || c->DispState == 2) why = 1;
    if (why) {
        PrbResume(c, why);
        if (!c->Susp) {
            /* v31: WdForce=1 in suspend — resume is this download. Report and clear WdForce, otherwise the working state
             * would do a second download after 30 s (v30, README "Risks" 4). WdForce=2 (diagnostics) stays. */
            if (wf == 1) PrbWfDone(c, 1, c->ResRc, TRUE);
            return;
        }
    }
    if (c->Stop != 0 || c->PauseReq != 0) return;
    PrbHbStep(c, lastHb);                        /* v31: screen off in suspend — event writes only */
    objs[0] = &c->StopEvt; objs[1] = &c->DispEvt;
    due.QuadPart = -(LONGLONG)SUSP_TICK_MS * 10000;
    (VOID)KeWaitForMultipleObjects(2, objs, WaitAny, Executive, KernelMode, FALSE, &due, NULL);
}

/* working state: requests from the display callback */
static VOID PrbDispStep(_Inout_ PRB_CTX *c)
{
    if (c->DispOffReq != 0) {
        (VOID)InterlockedExchange(&c->DispOffReq, 0);
        c->SuspRetry = FALSE;
        if (c->DispState == 0 && PrbReadParam(L"DispSuspend", 0) == 1) {
            PrbSuspend(c);
            if (c->Susp) return;
        }
    }
    if (c->SuspRetry) {                          /* deferred by the limit suspend: screen still off and the limit has passed */
        if (c->DispState != 0) c->SuspRetry = FALSE;
        else if (PrbRateOk(c)) {
            c->SuspRetry = FALSE;
            if (PrbReadParam(L"DispSuspend", 0) == 1) { PrbSuspend(c); if (c->Susp) return; }
        }
    }
    if (c->DispOnReq != 0) {
        (VOID)InterlockedExchange(&c->DispOnReq, 0);
        PrbPenArm(c, PEN_WHY_DISPON);            /* pen-01: FW may have lost pen mode while the screen was off */
        PrbDispCheckStart(c);
    }
    if (c->CkPhase == 1) PrbDispCheckEval(c);
    if (c->CkPend) PrbDispPendStep(c);
}

/* 1.0.0.54: the wait between two looks at the chip. Display off (DispState 0) and OffPollMs set: the 1 ms timer is released,
 * the thread wakes every OffPollMs instead of 1000 times a second. An INT edge waits in the TLMM latch, so the touch is not lost.
 * DispEvt (new state, D0Exit) ends the wait at once, so display-on is seen without delay. */
static VOID PrbIdleWait(_Inout_ PRB_CTX *c, _In_ BOOLEAN irqMode)
{
    LARGE_INTEGER due;
    PVOID objs[2];
    if (irqMode && c->DispState == 0 && c->OffPollMs != 0) {
        if (c->TmrHeld) { (VOID)ExSetTimerResolution(0, FALSE); c->TmrHeld = FALSE; }
        c->OffWaits++;
        objs[0] = &c->StopEvt; objs[1] = &c->DispEvt;
        due.QuadPart = -(LONGLONG)c->OffPollMs * 10000;
        (VOID)KeWaitForMultipleObjects(2, objs, WaitAny, Executive, KernelMode, FALSE, &due, NULL);
        return;
    }
    if (irqMode && !c->TmrHeld) { (VOID)ExSetTimerResolution(10000, TRUE); c->TmrHeld = TRUE; }
    due.QuadPart = irqMode ? -10000 : -100000;
    (VOID)KeWaitForSingleObject(&c->StopEvt, Executive, KernelMode, FALSE, &due);
}

static VOID PrbPollThread(_In_ PVOID ctxv)
{
    PRB_CTX *c = (PRB_CTX *)ctxv;
    ULONG now, lastRd = 0, lastHb = 0, lastChk = 0, lastSec = 0;
    BOOLEAN irqMode = (c->G39 != NULL);
    if (irqMode) { (VOID)ExSetTimerResolution(10000, TRUE); c->TmrHeld = TRUE; }   /* v24: 1 ms for INT polling */
    c->StartMs = (ULONG)(KeQueryInterruptTime() / 10000);
    /* v27: watchdog state at thread start */
    c->WdAliveMs = c->StartMs; c->WdLastChkMs = c->StartMs; c->WdNextMs = c->StartMs;
    c->WdHi0 = c->G39Hi; c->WdNoLat0 = c->IrqRd - c->IrqLat;
    c->WdSusp = 0; c->WdFast = FALSE; c->WdA0FirstMs = 0;
    c->WdtGraceMs = c->StartMs; c->LastGoodMs = c->StartMs; c->BadRun = 0;   /* v28 */
    PrbHbKick(c, HB_EV_START);                   /* v31: first write immediately, then once per HbSec */
    if (!c->Dead) PrbPenArm(c, PEN_WHY_START);   /* pen-01: after the boot download (XM nt36xxx_fw_update.c:887) */
    while (c->Stop == 0) {
        if (c->PenPend) PrbPenFlush(c);                               /* pen-01: in any state, no SPI */
        if (c->PauseReq != 0) { PrbPause(c); lastRd = 0; lastChk = NowMs(); lastSec = NowMs(); continue; }   /* v28: D3 */
        if (c->Dead) {                                                /* v28: "touch dead" — no INT/SPI */
            if (c->DispOnReq != 0 || c->DispOffReq != 0) {             /* v30: no SPI — accounting only */
                (VOID)InterlockedExchange(&c->DispOnReq, 0); (VOID)InterlockedExchange(&c->DispOffReq, 0);
                c->CkSkip++; c->CkVerdict = CK_SKIP; c->CkPhase = 0; c->CkPend = FALSE;
            }
            if (c->ReflashReq != 0) PrbReflashJob(c, (ULONG)InterlockedExchange(&c->ReflashReq, 0));   /* Skip log only */
            PrbDeadStep(c, &lastHb, &lastSec);
            if (!c->Dead) { lastRd = 0; lastChk = NowMs(); }
            continue;
        }
        if (c->Susp) {                                                /* v30: touch in deep sleep (DispSuspend) */
            PrbSuspStep(c, &lastHb, &lastSec);
            if (!c->Susp) { lastRd = 0; lastChk = NowMs(); lastSec = NowMs(); }
            continue;
        }
        if (c->ReflashReq != 0 && PrbRateOk(c)) {                     /* v28: D0 after D3 / restart-device (30 s limit) */
            PrbReflashJob(c, (ULONG)InterlockedExchange(&c->ReflashReq, 0));
            lastRd = 0; lastChk = NowMs(); lastSec = NowMs();
            continue;
        }
        now = (ULONG)(KeQueryInterruptTime() / 10000);
        if (irqMode) {
            ULONG lv = READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x4)) & 1;
            BOOLEAN rise = (lv && !c->G39Prev);
            if (READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC)) & 1) {   /* v25: latched edge */
                WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC), 0);      /* clear BEFORE the read */
                c->IrqLat++;
                rise = TRUE;
            }
            if (lv) c->G39Hi++;
            if (lv != c->G39Prev) { c->G39Edges++; c->G39LastMs = now; c->G39Prev = lv; }
            if (rise || (lv && (now - lastRd) > 20) || (c->LiftPending && (now - lastRd) > 5)) {          /* data ready: read like nvt_ts_work_func */
                PrbReportOnce(c); c->IrqRd++; lastRd = now;
            }
        } else {
            PrbReportOnce(c);                                  /* fallback without GPIO39: as v17 */
        }
        if (c->PenOn) PrbPenTick(c);                           /* pen-01 */
        if (c->PenOn || c->PenWatch) PrbHallTick(c);           /* D2-2: pen Hall (read-only), once per 10 ms */
        if ((now - lastChk) >= (c->WdFast ? 1000UL : 5000UL)) {
            if (c->WdMode == 0) { PrbWatchdog(c, TRUE); lastChk = now; }   /* v27: WdMode=0 — exactly v26 */
            else { PrbWdCheck(c); lastChk = (ULONG)(KeQueryInterruptTime() / 10000); }   /* an episode can last seconds */
        }
        if (c->DispOnReq != 0 || c->DispOffReq != 0 || c->CkPhase != 0 || c->CkPend || c->SuspRetry) {   /* v30: display */
            PrbDispStep(c);
            if (c->Susp) {                       /* v31 (review C): event write of entering suspend */
                lastSec = NowMs();
                c->HbWhy = HB_EV_SUSP; c->HbEvCnt++; c->HbEvMs = NowMs();
                PrbHeartbeat(c); lastHb = NowMs();
                continue;
            }
        }
        if ((now - lastSec) >= 1000) { PrbSecondTick(c); lastSec = NowMs(); }   /* v28: WdForce, retry, WDT */
        PrbHbStep(c, &lastHb);                   /* v31: once per HbSec (60 s) and on an event; in sleep — events only */
        PrbIdleWait(c, irqMode);                 /* 1.0.0.54: 1 ms, or OffPollMs while the display is off */
    }
    PrbHeartbeat(c);
    if (c->TmrHeld) { (VOID)ExSetTimerResolution(0, FALSE); c->TmrHeld = FALSE; }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* start the resident polling thread (frames are delivered via ReportQueue in PrbCompleteRead).
 * Called from SelfManagedIoInit after the download. VHF is no longer used. */
/* D2-2 / U1 / U2: start of the Hall read (PASSIVE, in PrbStartTouch before the thread). */
static VOID PrbHallStart(_Inout_ PRB_CTX *c, _In_ WDFKEY key)
{
    /* D2-2: TLMM WEST GPIO136..138, READ-ONLY (PAGE_READONLY). U1: only with PenHall = 1 and PenMode 1/2; marker Hall_Pend.
     * The map is 3 consecutive pages: 136 (+0x0000), 137 (+0x1000, sec_mi2s/audio — mapped but NOT read), 138 (+0x2000). */
    if ((c->PenOn || c->PenWatch) && c->HallEn && c->Hall == NULL && c->HallSkip == 0) {
        if (PrbDevGet(c, L"Hall_Pend", 0) != 0) {
            c->HallSkip = 1;                     /* last time the first read did not complete: Hall is no longer touched */
            Put(key, L"Hall_Skip", 1);
        } else {
            PHYSICAL_ADDRESS pa;
            PrbDevSet(c, L"Hall_Pend", 1);       /* armed: BEFORE the map and the first read */
            c->HallPend = TRUE;
            pa.QuadPart = (LONGLONG)(TLMM_WEST + 136 * 0x1000);
            c->Hall = (PUCHAR)MmMapIoSpaceEx(pa, 3 * 0x1000, PAGE_READONLY | PAGE_NOCACHE);
            if (c->Hall != NULL) {
                c->HallCfg0 = Rd(c->Hall, 0x0000);
                c->HallCfg1 = Rd(c->Hall, 0x2000);
                /* U2: GPIO, input and pull-up (pen.h PenHallCfgOk). Otherwise Hall_Ok 0 and no filter, accounting only */
                c->HallOk = PenHallCfgOk(c->HallCfg0, c->HallCfg1);
            } else {
                c->HallPend = FALSE;             /* nothing was read */
                PrbDevSet(c, L"Hall_Pend", 0);
            }
        }
    }
}

/* U1: stop (PrbStopTouch, the thread is already stopped). The map was released without failure — clear the marker too, even if IN was never read. */
static VOID PrbHallStop(_Inout_ PRB_CTX *c)
{
    if (c->Hall == NULL) return;
    MmUnmapIoSpace(c->Hall, 3 * 0x1000);
    c->Hall = NULL;
    if (c->HallPend) { c->HallPend = FALSE; PrbDevSet(c, L"Hall_Pend", 0); }
}

static VOID PrbStartTouch(_In_ PRB_CTX *c, _In_ WDFKEY key)
{
    HANDLE h;
    OBJECT_ATTRIBUTES oa;

    if ((!c->FwUp && !c->SpiReady) || c->Se == NULL || c->Started) return;
    if (!c->FwUp) {
        /* v29: FW did not come up in PrepareHardware (chip FE / download failed), but SE4 is alive — start the thread
         * straight in Wd_Dead: INT and SPI are not polled, only WdForce works (1 = re-download with 0xAA + chip-trim,
         * 2 = diagnostics). This way touch29.cmd can revive the chip without a reboot. Kill switch: Parameters\DeadStart=0. */
        if (PrbReadParam(L"DeadStart", 1) == 0) return;
        c->Dead = 1; c->DeadMs = NowMs(); c->DeadCnt++; c->DeadIdle = FALSE; c->DeadBoot = 1;
        Put(key, L"Wd_DeadBoot", 1);
    }

    /* v28: pause events — before the thread starts (D0Exit/D0Entry touch them only when Started && ThreadObj) */
    KeInitializeEvent(&c->WakeEvt, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->PausedEvt, NotificationEvent, FALSE);
    c->PauseReq = 0;
    c->FlAbort = 0;
    c->Paused = FALSE;
    c->TmrHeld = FALSE;
    /* ReflashReq is NOT cleared: PrepareHardware may have set it (restart-device) */
    c->Started = TRUE;
    c->Stop = 0;
    {   /* v23: TLMM south, GPIO39 — read-only */
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)(TLMM_SOUTH + 39 * 0x1000);
        c->G39 = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        if (c->G39 != NULL) {   /* v25: rising-edge detection with a latch, no interrupt to the CPU (like msm_gpio_irq_set_type) */
            ULONG ic = READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x8));
            c->IcOld = ic;
            ic &= ~0x1FUL;                         /* enable(0)=0, pol(1), detect(2..3), raw_en(4) — rewritten */
            ic |= (1UL << 4) | (1UL << 2) | (1UL << 1);  /* RAW_STATUS_EN | DETECT=rising | POL=high */
            WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x8), ic);
            WRITE_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0xC), 0);   /* clear the status */
            c->IcNew = READ_REGISTER_ULONG((volatile ULONG *)(c->G39 + 0x8));
        }
    }
    PrbHallStart(c, key);                        /* D2-2 / U1: only with PenHall = 1 and PenMode 1/2 */
    KeInitializeEvent(&c->StopEvt, NotificationEvent, FALSE);
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, &oa, NULL, NULL, PrbPollThread, c))) {
        if (!NT_SUCCESS(ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, &c->ThreadObj, NULL)))
            c->ThreadObj = NULL;
        ZwClose(h);
        Put(key, L"Th_Started", 1);
    }
}

static VOID PrbStopTouch(_In_ PRB_CTX *c)
{
    if (c->ThreadObj != NULL) {
        InterlockedExchange(&c->Stop, 1);
        InterlockedExchange(&c->FlAbort, 1);           /* v28: abort the download between attempts */
        KeSetEvent(&c->StopEvt, 0, FALSE);
        KeSetEvent(&c->WakeEvt, 0, FALSE);             /* v28: wake from pause */
        KeWaitForSingleObject(c->ThreadObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->ThreadObj);
        c->ThreadObj = NULL;
    }
    c->Started = FALSE;
    if (c->G39 != NULL) { MmUnmapIoSpace(c->G39, 0x1000); c->G39 = NULL; }
    PrbHallStop(c);                                    /* D2-2 / U1 */
    /* parked reads will be cancelled by the framework on device removal (ReportQueue is not power-managed) */
}

NTSTATUS
PrbEvtReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST ResourcesTranslated)
{
    PRB_CTX *c = PrbCtx(Device);
    UNREFERENCED_PARAMETER(ResourcesTranslated);
    PrbStopTouch(c);                       /* first stop the thread/VHF — then remove the mappings */
    if (c->Se != NULL) { MmUnmapIoSpace(c->Se, MAP_LEN); c->Se = NULL; }
    if (c->Cs != NULL) { MmUnmapIoSpace(c->Cs, 0x1000); c->Cs = NULL; }
    return STATUS_SUCCESS;
}

/* v30: GUID_CONSOLE_DISPLAY_STATE {6FE69556-704A-47A0-8F24-C28D936FDA47}: 0 off, 1 on, 2 dimmed (MS Learn,
 * "Power Setting GUIDs"). Our own copy, so as not to depend on INITGUID. */
static const GUID gGuidConsoleDisplay =
    { 0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 } };

/* v30: display state callback. PASSIVE_LEVEL, arbitrary thread (MS Learn, PoRegisterPowerSettingCallback, Remarks:
 * "The power manager calls a power-setting callback at IRQL = PASSIVE_LEVEL"). Waits for nothing, touches neither SPI nor the registry:
 * only state, marks, an event in the ring, a flag for the thread and KeSetEvent. The first call (current state at registration,
 * "regardless of whether the power setting has actually changed") — Disp_Init only, no event. */
_Use_decl_annotations_
NTSTATUS
PrbDispCb(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context)
{
    PRB_CTX *c = (PRB_CTX *)Context;
    ULONG nv, ms;
    LONG old;
    if (c == NULL || Value == NULL || ValueLength < sizeof(ULONG) || SettingGuid == NULL) return STATUS_SUCCESS;
    if (RtlCompareMemory(SettingGuid, &gGuidConsoleDisplay, sizeof(GUID)) != sizeof(GUID)) return STATUS_SUCCESS;
    nv = *(const ULONG *)Value;
    ms = MsNow();
    InterlockedIncrement(&c->DispCbCnt);
    old = InterlockedExchange(&c->DispState, (LONG)nv);
    if (old == -1) { c->DispInit = nv; return STATUS_SUCCESS; }   /* first call: state at registration time */
    if (old == (LONG)nv) return STATUS_SUCCESS;
    if (nv == 1) {                               /* off -> on or dimmed -> on */
        c->DispOnMs = ms; c->DispOnFt = FtAt(ms);
        InterlockedIncrement(&c->DispOnCnt);
        InterlockedExchange(&c->FrArmDisp, 1);
        PrbEv(c, EV_DISP_ON, (ULONG)old, ms);
        PrbHbKick(c, HB_EV_DISP_ON);             /* v31: a fresh write immediately after waking (auto-collect +10 s) */
        InterlockedExchange(&c->DispOnReq, 1);
    } else if (nv == 0) {
        c->DispOffMs = ms; c->DispOffFt = FtAt(ms);
        InterlockedIncrement(&c->DispOffCnt);
        PrbEv(c, EV_DISP_OFF, (ULONG)old, ms);
        PrbHbKick(c, HB_EV_DISP_OFF);            /* v31: last write before sleep */
        InterlockedExchange(&c->DispOffReq, 1);
    } else {
        c->DispDimMs = ms;
        InterlockedIncrement(&c->DispDimCnt);
        PrbEv(c, EV_DISP_DIM, (ULONG)old, ms);
    }
    KeSetEvent(&c->DispEvt, 0, FALSE);
    return STATUS_SUCCESS;
}

/* we start the polling thread here (the device is already in D0). mshidkmdf already sends IOCTL_HID_* to the default queue. */
NTSTATUS
PrbEvtSelfManagedIoInit(_In_ WDFDEVICE Device)
{
    PRB_CTX *c = PrbCtx(Device);
    WDFKEY key;
    if ((c->FwUp || c->SpiReady) && c->Se != NULL && !c->Started) {   /* v29: also without FW (start in Wd_Dead) */
        if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                                WDF_NO_OBJECT_ATTRIBUTES, &key))) {
            if (c->ReportQueue != NULL) Put(key, L"Hid_Q", 1);
            PrbStartTouch(c, key);
            /* v30: display state (PASSIVE; MS: KMDF — register in SelfManagedIoInit, unregister in SelfManagedIoCleanup).
             * The first callback call may arrive before PoRegisterPowerSettingCallback returns — it only sets Disp_Init. */
            if (c->Started && c->DispHandle == NULL) {
                NTSTATUS rs = PoRegisterPowerSettingCallback(WdfDeviceWdmGetDeviceObject(Device), &gGuidConsoleDisplay,
                                                             PrbDispCb, c, &c->DispHandle);
                c->DispRegSt = (LONG)rs;
                if (!NT_SUCCESS(rs)) c->DispHandle = NULL;
                Put(key, L"Disp_Reg", (ULONG)rs);
            }
            WdfRegistryClose(key);
        }
    }
    return STATUS_SUCCESS;
}

/* v30: unregister the display callback (after ReleaseHardware the thread is already stopped; the callback only writes to the context, which is still alive) */
VOID
PrbEvtSelfManagedIoCleanup(_In_ WDFDEVICE Device)
{
    PRB_CTX *c = PrbCtx(Device);
    if (c->DispHandle != NULL) {
        (VOID)PoUnregisterPowerSettingCallback(c->DispHandle);
        c->DispHandle = NULL;
    }
}

/* v28: D0Entry — flags and event only, SUCCESS immediately (no SPI and no registry on the power path).
 * The first entry after PrepareHardware has PreviousState = D3Final: there is no thread yet (SelfManagedIoInit starts it). */
NTSTATUS
PrbEvtD0Entry(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    PRB_CTX *c = PrbCtx(Device);
    InterlockedIncrement(&c->D0EntryCnt);
    c->D0EntryPrev = (ULONG)PreviousState;
    c->D0EntryMs = NowMs();
    PrbEv(c, EV_D0ENTRY, (ULONG)PreviousState, c->D0EntryMs);   /* v30: mark (memory only) */
    PrbHbKick(c, HB_EV_D0);                      /* v31: the thread will write it (we do not touch the registry here) */
    if (c->Started && c->ThreadObj != NULL) {
        if (PreviousState != WdfPowerDeviceD3Final) InterlockedOr(&c->ReflashReq, (LONG)RL_WHY_D0);
        InterlockedExchange(&c->PauseReq, 0);
        KeSetEvent(&c->WakeEvt, 0, FALSE);
    }
    return STATUS_SUCCESS;
}

/* v28: D0Exit — pause the thread (SPI and the 1 ms timer stop), wait for acknowledgement bounded by D0EXIT_WAIT_MS.
 * If the thread is in the middle of a download — it is interrupted between attempts; we do not wait longer than the bound (no 0x9F). */
NTSTATUS
PrbEvtD0Exit(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    PRB_CTX *c = PrbCtx(Device);
    InterlockedIncrement(&c->D0ExitCnt);
    c->D0ExitTarget = (ULONG)TargetState;
    c->D0ExitMs = NowMs();
    PrbEv(c, EV_D0EXIT, (ULONG)TargetState, c->D0ExitMs);       /* v30: mark (memory only) */
    if (c->Started && c->ThreadObj != NULL) {
        LARGE_INTEGER to;
        InterlockedExchange(&c->PauseReq, 1);
        InterlockedExchange(&c->FlAbort, 1);
        KeSetEvent(&c->DispEvt, 0, FALSE);       /* v30: wake the thread if it is in suspend (waits 1 s) */
        to.QuadPart = -(LONGLONG)D0EXIT_WAIT_MS * 10000;
        if (KeWaitForSingleObject(&c->PausedEvt, Executive, KernelMode, FALSE, &to) == STATUS_TIMEOUT) c->D0ExitLate++;
        c->D0ExitAckMs = NowMs() - c->D0ExitMs;
    }
    return STATUS_SUCCESS;
}

/* v28: PrepareHardware counter for THIS boot — in the volatile subkey Device Parameters\Session
 * (vanishes on reboot; unlike gPrepCnt it survives driver unload after remove). */
static ULONG PrbBootPrepCount(_In_ WDFDEVICE Device)
{
    WDFKEY dk, vk;
    UNICODE_STRING kn, vn;
    ULONG v = 0, disp = 0, t;
    PRB_CTX *c = PrbCtx(Device);
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_WRITE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &dk))) return 0;
    RtlInitUnicodeString(&kn, L"Session");
    if (NT_SUCCESS(WdfRegistryCreateKey(dk, &kn, KEY_READ | KEY_SET_VALUE, REG_OPTION_VOLATILE, &disp,
                                        WDF_NO_OBJECT_ATTRIBUTES, &vk))) {
        RtlInitUnicodeString(&vn, L"PrepN");
        if (!NT_SUCCESS(WdfRegistryQueryULong(vk, &vn, &v))) v = 0;
        v++;
        (VOID)WdfRegistryAssignULong(vk, &vn, v);
        /* v29 (Z3): the 30 s limit and failures in a row survive restart-device */
        RtlInitUnicodeString(&vn, L"LastFlashMs");
        if (NT_SUCCESS(WdfRegistryQueryULong(vk, &vn, &t))) c->LastFlashMs = t;
        RtlInitUnicodeString(&vn, L"FailRun");
        if (NT_SUCCESS(WdfRegistryQueryULong(vk, &vn, &t))) c->FailRun = t;
        WdfRegistryClose(vk);
    }
    WdfRegistryClose(dk);
    return v;
}

/* =================== SPI probe (v7) + download (v8) =================== */

static BOOLEAN SpiProbe(_In_ PRB_CTX *ctx, _In_ WDFKEY key, _In_ PUCHAR se, _In_ PUCHAR p17)
{
    PRB_SPI s;
    PHYSICAL_ADDRESS pa;
    ULONG dfs, perf0, cfgv, srcHz, sel, d, div;
    NTSTATUS st;
    BOOLEAN chipOk = FALSE;
    BOOLEAN fwUp = FALSE;
    BOOLEAN idFe = FALSE, recovered = FALSE;   /* v29 */

    RtlZeroMemory(&s, sizeof(s));
    s.Se = se;

    Put(key, L"Spi_IfDisable", Rd(se, GENI_IF_DISABLE_RO));
    if (Rd(se, GENI_IF_DISABLE_RO) & 1) { Put(key, L"Spi_Err", 0xF1F0); return FALSE; }

    dfs   = Rd(p17, 0x4E4);
    perf0 = Rd(p17, 0x4EC);
    cfgv  = (dfs & 1) ? perf0 : Rd(p17, 0x4D4);
    sel = (cfgv >> 8) & 7; d = cfgv & 0x1F;
    srcHz = (sel == 1) ? 600000000UL : (sel == 6) ? 300000000UL : 19200000UL;
    if (d) srcHz = (ULONG)(((ULONGLONG)srcHz * 2) / (d + 1));
    div = (srcHz + SPI_TARGET_HZ - 1) / SPI_TARGET_HZ;
    if (div < 1) div = 1;
    if (div > 4095) div = 4095;
    Put(key, L"Spi_DfsCmd", dfs);
    Put(key, L"Spi_Perf0", perf0);
    Put(key, L"Spi_SrcKHz", srcHz / 1000);
    Put(key, L"Spi_Div", div);

    pa.QuadPart = (LONGLONG)(TLMM_NORTH_PA + 11 * 0x1000);
    s.Cs = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (s.Cs == NULL) { Put(key, L"Spi_Err", 0xF1F1); return FALSE; }
    Wr(s.Cs, 0x4, 0x2);
    Wr(s.Cs, 0x0, (1UL << 9) | (2UL << 6));
    Put(key, L"G11_cs", Rd(s.Cs, 0x0));

    Wr(se, SE_GSI_EVENT_EN, 0);
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    Wr(se, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFF);
    Wr(se, SE_DMA_TX_IRQ_CLR, 0xFFFFFFFF);
    Wr(se, SE_DMA_RX_IRQ_CLR, 0xFFFFFFFF);
    Wr(se, GENI_CGC_CTRL, Rd(se, GENI_CGC_CTRL) | 0x7F);
    Wr(se, SE_DMA_GENERAL_CFG, Rd(se, SE_DMA_GENERAL_CFG) | 0xF);
    Wr(se, GENI_OUTPUT_CTRL, 0x7F);
    Wr(se, GENI_FORCE_DEFAULT_REG, 1);
    Wr(se, SE_IRQ_EN, Rd(se, SE_IRQ_EN) | 0xF);
    Wr(se, SE_GENI_DMA_MODE_EN, Rd(se, SE_GENI_DMA_MODE_EN) & ~1UL);
    Wr(se, SE_GENI_RX_WATERMARK_REG, 1);
    Wr(se, SE_GENI_RX_RFR_WM_REG, 14);
    Wr(se, SE_GENI_M_IRQ_EN, Rd(se, SE_GENI_M_IRQ_EN) | M_IRQ_EN_VAL);

    Wr(se, SE_SPI_LOOPBACK, 0);
    Wr(se, SE_SPI_DEMUX_SEL, 0);
    Wr(se, SE_SPI_CPHA, 0);
    Wr(se, SE_SPI_CPOL, 0);
    Wr(se, SE_SPI_DEMUX_OUTPUT_INV, 0);
    Wr(se, SE_GENI_TX_PACKING_CFG0, 0x7F8FE);
    Wr(se, SE_GENI_TX_PACKING_CFG1, 0xFFEFE);
    Wr(se, SE_GENI_RX_PACKING_CFG0, 0x7F8FE);
    Wr(se, SE_GENI_RX_PACKING_CFG1, 0xFFEFE);
    Wr(se, SE_GENI_BYTE_GRAN, 0);
    Wr(se, SE_SPI_WORD_LEN, 8 - 4);
    Wr(se, SE_GENI_CLK_SEL, 0);
    Wr(se, GENI_SER_M_CLK_CFG, (div << 4) | 1);
    Put(key, L"Spi_Init", 1);

    {
        static const PCWSTR nt[5] = { L"T_0", L"T_1", L"T_2", L"T_3", L"T_r" };
        static const PCWSTR nf[5] = { L"F_0", L"F_1", L"F_2", L"F_3", L"F_r" };
        static const PCWSTR np[5] = { L"P_0", L"P_1", L"P_2", L"P_3", L"P_r" };
        static const PCWSTR nr[5] = { L"R_0", L"R_1", L"R_2", L"R_3", L"R_r" };
        UCHAR dd[18];

        st = NvtReadN(&s, 0x1FB104, dd, 16);
        Put(key, L"Spi_MIrq", s.LastIrq);
        Put(key, L"Spi_GeniSt", s.LastSt);
        if (!NT_SUCCESS(st)) { Put(key, L"Spi_Err", 0xE001); goto out; }
        PutDump(key, nt, dd);
        /* chip-id bytes: dd[2..] -> expect .. .. .. 32 65 03 (rx[2..]=20 00 00 32 65 03) */
        chipOk = (dd[5] == 0x32 && dd[6] == 0x65 && dd[7] == 0x03);
        idFe = (dd[5] == 0xFE && dd[6] == 0xFE && dd[7] == 0xFE);   /* v29: FE state (session 3: T_* = FEFEFEFE) */
        Put(key, L"Spi_ChipOk", chipOk ? 1UL : 0UL);
        ctx->SpiReady = TRUE;                   /* v29: SE4 alive — the thread can start even without FW */

        st = NvtReadN(&s, NT_EVENT_BUF | 0x78, dd, 16);
        if (NT_SUCCESS(st)) PutDump(key, nf, dd);

        st = NvtReadN(&s, NT_EVENT_BUF | 0x9A, dd, 16);
        if (NT_SUCCESS(st)) PutDump(key, np, dd);

        st = NvtReadN(&s, NT_EVENT_BUF | 0x60, dd, 16);
        if (NT_SUCCESS(st)) PutDump(key, nr, dd);
        Put(key, L"Spi_Err", 0);
    }

    /* v29: chip-id FE (restart-device / rollback after a failed download over a live FW) -> 0xAA + chip-trim like OEM
     * (nt36xxx.c:1811-1814, :2074-2160), and only with a valid chip-id — download with the new sequence (below).
     * Spi_ChipRecov: 0 not needed, 1 recovered, 2 failed, 3 disabled (ProbeRecover=0). */
    ctx->ChipRecov = 0;
    if (!chipOk && idFe) {
        if (PrbReadParam(L"ProbeRecover", 1) != 0) {
            FwLdBegin(&ctx->Ld, PrbSwrstParam(L"SwrstAddr", NT_SWRST_SIF_ADDR));
            if (FwLivePrep(&s, &ctx->Ld, 0xFEFEFEUL, 0xFEUL)) { chipOk = TRUE; recovered = TRUE; ctx->ChipRecov = 1; }
            else ctx->ChipRecov = 2;
            FwLdPut(key, &ctx->Ld);
        } else {
            ctx->ChipRecov = 3;
        }
    }
    Put(key, L"Spi_ChipRecov", ctx->ChipRecov);

    /* v8/v12: download if chip-id is confirmed. PrepareHardware may run >1 time per
     * boot, so first check whether FW is already alive (RUN mode) — and then do NOT touch
     * the chip (a repeated download would kill the working firmware), but poll touch right away. */
    if (chipOk && recovered) {
        /* v29: after chip-trim the MCU is in the bootloader, FWINFO in SRAM may be a "valid" leftover — always download,
         * like a re-download over a live FW (0x69 to SwrstAddr, no eng_reset: L1 3 attempts, L2 0xAA + trim + 3). */
        ULONG t0 = NowMs(), rc;
        Put(key, L"Fw_PreUp", 2);
        rc = FwLiveFlash(key, &s, &ctx->Ld, NULL);
        fwUp = (rc & 1) ? TRUE : FALSE;
        FwLdPut(key, &ctx->Ld);
        ctx->RlRc = rc;
        ctx->RlPreId = 0xFEFEFEUL;
        ctx->RlResRst = FwReadRst(&s);
        PrbAccount(ctx, 6, t0, fwUp, FALSE);     /* Fw_ReloadWhy=6: recovery from FE in PrepareHardware */
        PrbRlPut(ctx, key);
        Put(key, L"Prep_Reflash", 3);
        ctx->WdBootFwRst = gLastFwRst;
        ctx->WdBootNfOk = fwUp ? 1UL : 0UL;
    } else if (chipOk) {
        fwUp = FwGetInfo(&s, key);              /* diagnostics only: FW may be in SRAM but the chip in deep sleep */
        Put(key, L"Fw_PreUp", fwUp ? 1UL : 0UL);
        if (!fwUp) {
            PrbEv(ctx, EV_FL_START, 0x10, NowMs());   /* v30: mark of the boot download (why 0x10) */
            fwUp = DoFlash(key, &s);            /* v21: as v17 — a live firmware is not touched */
            ctx->LastFlashMs = NowMs();         /* v28: the boot download also counts in the 1 per 30 s limit */
            if (ctx->LastFlashMs == 0) ctx->LastFlashMs = 1;
            ctx->LastFlashWhy = 0x10;           /* v30: marks */
            PrbEv(ctx, EV_FL_END, (0x10UL << 8) | (fwUp ? 1UL : 0UL), ctx->LastFlashMs);
            if (fwUp) InterlockedExchange(&ctx->FrArmFlash, 1);
            PrbSessSave(ctx);                   /* v29 (Z3) */
            Put(key, L"Prep_Reflash", 0);
        } else if (ctx->BootPrep > 1 || gPrepCnt > 1) {
            /* v28: repeated PrepareHardware per boot (restart-device) with "FW alive" — forced re-download
             * in the thread (asynchronously, the same path as D0/WdForce). Kill switch Parameters\RestartReflash=0. */
            if (PrbReadParam(L"RestartReflash", 1) != 0) {
                InterlockedOr(&ctx->ReflashReq, (LONG)RL_WHY_RESTART);
                Put(key, L"Prep_Reflash", 1);
            } else {
                Put(key, L"Prep_Reflash", 2);
            }
        } else {
            Put(key, L"Prep_Reflash", 0);
        }
        ctx->WdBootFwRst = gLastFwRst;          /* v27: boot values before the watchdog's recovery */
        ctx->WdBootNfOk = fwUp ? 1UL : 0UL;
    }

out:
    Put(key, L"Spi_MIrqEnd", s.LastIrq);
    Wr(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    Wr(se, SE_IRQ_EN, 0);
    CsSet(&s, FALSE);
    /* v13: mappings are NOT removed — the polling thread uses them; ReleaseHardware frees them */
    ctx->Cs = s.Cs;
    ctx->Spi = s;
    ctx->FwUp = fwUp;
    return fwUp;
}

NTSTATUS
PrbEvtPrepareHardware(_In_ WDFDEVICE Device,
                      _In_ WDFCMRESLIST ResourcesRaw,
                      _In_ WDFCMRESLIST ResourcesTranslated)
{
    PUCHAR p17 = NULL, p23 = NULL, p52 = NULL, se4 = NULL;
    ULONG i, count, mem = 0;
    BOOLEAN spiOk = FALSE;
    WDFKEY key;
    NTSTATUS status;
    PRB_CTX *ctx = PrbCtx(Device);

    UNREFERENCED_PARAMETER(ResourcesRaw);

    ctx->Device = Device;
    InterlockedIncrement(&gPrepCnt);

    status = WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                      WDF_NO_OBJECT_ATTRIBUTES, &key);
    if (!NT_SUCCESS(status)) {
        return STATUS_SUCCESS;
    }

    count = WdfCmResourceListGetCount(ResourcesTranslated);
    for (i = 0; i < count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        PUCHAR va;
        if (d == NULL || d->Type != CmResourceTypeMemory) {
            continue;
        }
        mem++;
        va = (PUCHAR)MmMapIoSpaceEx(d->u.Memory.Start, MAP_LEN,
                 ((((ULONGLONG)d->u.Memory.Start.QuadPart == GCC_P52) || ((ULONGLONG)d->u.Memory.Start.QuadPart == SE4_BASE)) ? PAGE_READWRITE : PAGE_READONLY) | PAGE_NOCACHE);
        switch ((ULONGLONG)d->u.Memory.Start.QuadPart) {
        case GCC_P17:  p17 = va; break;
        case GCC_P23:  p23 = va; break;
        case GCC_P52:  p52 = va; break;
        case SE4_BASE: se4 = va; break;
        default:       if (va != NULL) MmUnmapIoSpace(va, MAP_LEN); break;
        }
    }

    Put(key, L"ProbeVer", PRB_VER);
    Put(key, L"Pen_On", ctx->PenMode);                                   /* pen-mode: applied PenMode (0/1/2) */
    Put(key, L"Pen_Enable", ctx->PenEnable);                             /* pen-sprint: raw PenEnable */
    PrbWdResetDiag(ctx, key);                                            /* v27: Wd_* = 0, Wd_Mode */
    Put(key, L"Prep_Cnt", (ULONG)gPrepCnt);                              /* v19: how many times PrepareHardware ran over the driver lifetime */
    ctx->BootPrep = PrbBootPrepCount(Device);                            /* v28: per boot (volatile key) */
    PrbRlPut(ctx, key);                                                  /* v28: D0_*, Fw_Reload_*, Wdt_* of the current context */
    Put(key, L"Prep_Ms", (ULONG)(KeQueryInterruptTime() / 10000));      /* v19: uptime of this call */
    Put(key, L"MemCount", mem);
    Put(key, L"Mapped", (p17 ? 1UL : 0) | (p23 ? 2UL : 0) | (p52 ? 4UL : 0) | (se4 ? 8UL : 0));

    if (p17 != NULL && p23 != NULL && p52 != NULL) {
        ULONG vote0 = Rd(p52, 0x008);
        ULONG s4_0  = Rd(p17, 0x4CC);
        ULONG mahb, sahb, s4, core, core2x, vote, n;
        BOOLEAN on;

        Put(key, L"VOTE_before", vote0);
        Put(key, L"S4_before",   s4_0);

        WRITE_REGISTER_ULONG((volatile ULONG *)(p52 + 0x008), vote0 | VOTE_WRAP0_SE4);
        Put(key, L"VoteWritten", 1);

        for (n = 0; n < 100; n++) {
            if (((Rd(p17, 0x4CC) | Rd(p23, 0x000) | Rd(p23, 0x008)) & CLK_OFF) == 0) break;
            KeStallExecutionProcessor(10);
        }
        Put(key, L"WaitLoops", n);

        mahb   = Rd(p17, 0x004);
        sahb   = Rd(p17, 0x008);
        s4     = Rd(p17, 0x4CC);
        core   = Rd(p23, 0x000);
        core2x = Rd(p23, 0x008);
        vote   = Rd(p52, 0x008);
        on = ((vote & VOTE_WRAP0_SE4) == VOTE_WRAP0_SE4) && (((s4 | core | core2x) & CLK_OFF) == 0);

        Put(key, L"CBCR_mahb",   mahb);
        Put(key, L"CBCR_sahb",   sahb);
        Put(key, L"CBCR_s4",     s4);
        Put(key, L"CBCR_core",   core);
        Put(key, L"CBCR_core2x", core2x);
        Put(key, L"S4_RCG_CMD",  Rd(p17, 0x4D0));
        Put(key, L"S4_RCG_CFG",  Rd(p17, 0x4D4));
        Put(key, L"VOTE_52008",  vote);
        Put(key, L"AllClocksOn", on ? 1UL : 0UL);
        spiOk = on;

        if (on && se4 != NULL) {
            Put(key, L"SE4_FwRev",    Rd(se4, 0x068));
            Put(key, L"SE4_Status",   Rd(se4, 0x040));
            Put(key, L"SE4_HwParam0", Rd(se4, 0xE24));
        }
    }

    {
        static const PCWSTR before[4] = { L"G8_before", L"G9_before", L"G10_before", L"G11_before" };
        static const PCWSTR after[4]  = { L"G8_cfg",    L"G9_cfg",    L"G10_cfg",    L"G11_cfg" };
        PHYSICAL_ADDRESS pa;
        PUCHAR t;
        ULONG g;

        pa.QuadPart = (LONGLONG)(TLMM_NORTH_PA + 0x8000);
        t = (PUCHAR)MmMapIoSpaceEx(pa, 4 * 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        if (t != NULL) {
            for (g = 0; g < 4; g++) Put(key, before[g], Rd(t, g * 0x1000));
            for (g = 0; g < 3; g++) WRITE_REGISTER_ULONG((volatile ULONG *)(t + g * 0x1000), TLMM_QUP4_CFG);
            for (g = 0; g < 4; g++) Put(key, after[g], Rd(t, g * 0x1000));
            Put(key, L"PinsWritten", 1);
            MmUnmapIoSpace(t, 4 * 0x1000);
        }

        pa.QuadPart = (LONGLONG)(TLMM_SOUTH + 39 * 0x1000);
        t = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READONLY | PAGE_NOCACHE);
        if (t != NULL) {
            Put(key, L"G39_cfg", Rd(t, 0x0));
            Put(key, L"G39_io",  Rd(t, 0x4));
            MmUnmapIoSpace(t, 0x1000);
        }
    }

    if (spiOk && se4 != NULL && p17 != NULL) {
        ctx->Se = se4;                      /* ownership -> ctx (ReleaseHardware frees it) */
        (VOID)SpiProbe(ctx, key, se4, p17); /* sets ctx->Cs, ctx->Spi, ctx->FwUp */
        /* v16: the polling thread is started in SelfManagedIoInit (device in D0), not here */
    }

    if (p17 != NULL) MmUnmapIoSpace(p17, MAP_LEN);
    if (p23 != NULL) MmUnmapIoSpace(p23, MAP_LEN);
    if (p52 != NULL) MmUnmapIoSpace(p52, MAP_LEN);
    if (se4 != NULL && ctx->Se != se4) MmUnmapIoSpace(se4, MAP_LEN);  /* only if not handed over to ctx */

    WdfRegistryClose(key);
    return STATUS_SUCCESS;
}

NTSTATUS
PrbEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_QUEUE_CONFIG qc;
    WDFDEVICE device;
    WDFQUEUE dflt;
    PRB_CTX *c;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(Driver);

    /* v21: the power policy owner in the HID stack is hidclass; otherwise 0x10D/0xD on power transitions (map220v does the same) */
    WdfDeviceInitSetPowerPolicyOwnership(DeviceInit, FALSE);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = PrbEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = PrbEvtReleaseHardware;       /* thread stop + unmap */
    pnp.EvtDeviceSelfManagedIoInit = PrbEvtSelfManagedIoInit;   /* thread start in D0 */
    pnp.EvtDeviceD0Entry = PrbEvtD0Entry;                       /* v28: resume the thread (+ re-download after D3) */
    pnp.EvtDeviceD0Exit = PrbEvtD0Exit;                         /* v28: thread pause in D3 */
    pnp.EvtDeviceSelfManagedIoCleanup = PrbEvtSelfManagedIoCleanup;   /* v30: unregister the display callback */
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, PRB_CTX);
    st = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(st)) return st;

    c = PrbCtx(device);
    c->Device = device;
    c->DispState = -1;                           /* v30: display state not known yet (before the first callback call) */
    KeInitializeEvent(&c->DispEvt, SynchronizationEvent, FALSE);
    c->OffPollMs = TchOffPoll(PrbReadParam(L"OffPollMs", 0));   /* 1.0.0.54: value absent = 0 = exactly 1.0.0.53 */
    c->PalmOn = (PrbReadParam(L"PalmReject", 0) == 1) ? 1UL : 0UL;

    /* pen-01: the switch is read once, before the queues are created: the descriptor cannot change under hidclass.
     * pen-mode: Parameters\PenMode; 1 = HID + command, 2 = accounting only, other = 0 (exactly v31) */
    c->PenEnable = PrbReadParam(L"PenEnable", PEN_ENABLE_DEF);   /* pen-sprint: main switch, 0 = exactly v31 */
    c->PenMode = PenModeEffective(c->PenEnable, PrbReadParam(L"PenMode", 0));
    if (c->PenMode == PEN_MODE_WATCH) c->PenWatch = TRUE;
    PrbPenStatsInit(c);                          /* pen-mode Z2 */
    if (c->PenMode != PEN_MODE_OFF) {            /* D2-2: mode 0 reads no new keys */
        c->DockMode = PenDockModeFromReg(PrbReadParam(L"PenDock", 0));
        c->Pen.btn2 = (UCHAR)((PrbReadParam(L"PenBtn2", 0) == 1) ? 1 : 0);
        c->Pen.tiltFlip = (UCHAR)(PrbReadParam(L"PenTilt", 0) & 3);
        c->HallEn = (PrbReadParam(L"PenHall", 0) == 1) ? TRUE : FALSE;   /* U1: default 0 = TLMM WEST is not mapped */
    }
    if (c->PenMode == PEN_MODE_HID) {
        RtlCopyMemory(c->RptBoth, gRpt, sizeof(gRpt));
        RtlCopyMemory(c->RptBoth + sizeof(gRpt), gPenRpt, sizeof(gPenRpt));
        c->PenHidDesc = gHidDescriptor;
        c->PenHidDesc.DescriptorList[0].wReportLength = (USHORT)sizeof(c->RptBoth);
        c->PenOn = TRUE;
    }

    /* default parallel queue: mshidkmdf sends IOCTL_HID_* here (internal device control) */
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchParallel);
    qc.EvtIoInternalDeviceControl = PrbEvtInternalDeviceControl;
    qc.PowerManaged = WdfFalse;
    st = WdfIoQueueCreate(device, &qc, WDF_NO_OBJECT_ATTRIBUTES, &dflt);
    if (!NT_SUCCESS(st)) return st;

    /* manual queue: IOCTL_HID_READ_REPORT is parked here until a touch frame appears */
    WDF_IO_QUEUE_CONFIG_INIT(&qc, WdfIoQueueDispatchManual);
    qc.PowerManaged = WdfFalse;
    st = WdfIoQueueCreate(device, &qc, WDF_NO_OBJECT_ATTRIBUTES, &c->ReportQueue);
    if (!NT_SUCCESS(st)) return st;

    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, PrbEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES,
                           &config, WDF_NO_HANDLE);
}
