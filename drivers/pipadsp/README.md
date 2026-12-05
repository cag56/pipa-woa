# pipadsp 0.1.0.2 — ADSP/SLPI core skeleton for pipa (Windows 11 ARM64) + SCM probe (mode 2)

## Summary

| | |
|---|---|
| **What it does** | Skeleton of the ADSP/SLPI loader. In this build it writes nothing to hardware; the only active mode is a whitelisted, value-only SCM probe (mode 2). Exactly one `smc` instruction in the binary. |
| **Status** | ⏳ built and host-tested, not run on hardware (0.1.0.2) |
| **Hardware ID** | `ACPI\PIPA0008` (SSDT `acpi/dspc.asl`) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipadsp.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`).

## Registry parameters

`Enum\ACPI\PIPA0008\0\Device Parameters`: `DspMode` (0), `DspSmcProbe` (0), `DspRd`; full table below.

## Rollback

Reinstall resets to safe defaults (`DspMode` 0); or uninstall the driver.

## Evidence

None on hardware. Host tests and mutants in `test/`; CI checks the `smc` count.

---

## Details

In this build the driver **writes nothing to hardware**. The only new thing in 0.1.0.2 is **mode 2 = SCM probe** (maintainer decision:
"only the mode 2 probe for now, no memory; PAS and MP_ASSIGN are separate decisions"): 8 value-only queries to TZ, no memory and no
state change. Modes 3/4 (PIL: PAS_INIT/MEM_SETUP/AUTH_AND_RESET) are not compiled in (`DSP_SMC_ALLOWED 0`, `#error` in a kernel build);
PAS_SHUTDOWN and MP_ASSIGN are never called. There is **exactly one** `smc` instruction in the `.sys`: `smc #0` in `dspsmc.asm`
(section `DSPSMC`, <= 0x100 B); CI: `tools/no_smc.py --expect 1 --section DSPSMC`.

Status: built and host-tested only; not yet run on the tablet.

## Mode 2: SMC allow-list (`gDspScmWl`, `dspcore.h` section 6)

| # | x0 | x1 | x2 | What is asked | Source (Linux v6.18) |
|---|---|---|---|---|---|
| 0 | 0x42000601 INFO_IS_CALL_AVAIL | 1 | 0x02000601 | self-check of the SMC64 convention (x0 = 0, x1 = 1, otherwise stop) | qcom_scm.c:226-260, :343-370; qcom_scm.h:113-114 |
| 1 | 0x42000601 | 1 | 0x02000207 | is PAS_IS_SUPPORTED available | qcom_scm.c:791-793 |
| 2–4 | 0x42000601 | 1 | 0x02000201 / 0x02000202 / 0x02000205 | are PAS_INIT_IMAGE / MEM_SETUP / AUTH_AND_RESET available (availability only) | qcom_scm.h:101-104 |
| 5 | 0x42000601 | 1 | 0x02000C16 | is MP_ASSIGN available (availability only) | qcom_scm.h:116,122 |
| 6, 7 | 0x42000207 PAS_IS_SUPPORTED | 1 | 1 / 12 | ADSP / SLPI (only if #1 = available) | qcom_scm.c:773-797; called in probe — qcom_wcnss.c:568 |

x3..x7 = 0; arginfo = `QCOM_SCM_ARGS(1)` (one value, no RO/RW pointers, qcom_scm.h:29-42); x0 = `ARM_SMCCC_CALL_VAL(STD,
SMC64, SIP, fnid)` (qcom_scm-smc.c:165-169). Two lines of defence: `DspScmProbeOk` (exact tuple) and `dspsmc.asm` itself (x0 in {0x42000601,
0x42000207, 1 = resume}, x1 = 1, otherwise -1 without smc).

Coexistence with qcscm: one SMC chain at a time (KMUTEX, PASSIVE_LEVEL, thread pinned to CPU0); INTERRUPTED (1) — resume with x0 = 1, the
same x1..x5, x6 = session from the answer, the lock is kept, up to 2000 times (more — the session is abandoned => `Dsp_AutoKill = 1`);
EBUSY (-12) — release the lock, 30 ms, repeat the whole call, up to 20 sleeps (as qcom_scm-smc.c:29-30,131-145); WAITQ_SLEEP (2) —
error; overall probe timeout 3 s (no new call starts after it).

## Files

| File | What |
|---|---|
| `dspcore.h` | pure logic: MBN/MDT parsing and the carveout plan, INIT_IMAGE metadata, SMEM (TOC, partitions, items), address allow-list, gates, SCM IDs and retries, vote aggregation |
| `pipadsp_run.h` | the sequence of one boot on top of a HAL (the same file in the driver and in `test/dspdrv.c`) |
| `pipadsp.c` | KMDF: the HAL on WDK (registry, ZwFlushKey, files, `MmGetPhysicalMemoryRanges`, `MmMapIoSpaceEx` READONLY+NOCACHE, SEH) |
| `pipadsp_pepif.h` | contract of the vote/QMP interface provided by pipapep (variant A), not implemented yet |
| `pipadsp.inf`, `pipadsp.vcxproj` | `ACPI\PIPA0008`, DspMode 0, DspRd 1 |
| `acpi/dspc.asl` | SSDT-PIPADSP0-01: `\_SB.DSPC`, no resources |
| `dspsmc.asm` | armasm64: `DspSmcRaw(in, out)` — the only `smc #0` (section `DSPSMC`), second line of the allow-list |
| `tools/no_smc.py` | CI and host: SMC (`(w & 0xFFE0001F) == 0xD4000003`, any imm16) in executable sections; `--expect 1 --section DSPSMC` — exactly one, `smc #0`, only in the wrapper; `--selftest` |
| `test/asm2gas.py`, `test/dspsmc_twin.c` | aarch64 twin of `dspsmc.asm` (verbatim translation to GNU as, smc at EL0 = SIGILL, the handler plays TZ and clobbers x4..x17) |
| `tools/dsp_fw_check.py` | offline: adsp/slpi headers, the same Span/Meta/FNV the driver writes; UEFI memory map (Reserved for ADSP/SLPI/SMEM) |
| `test/dspcore_test.c`, `test/dspdrv.c`, `test/dspmut.py` | host tests (P0/P1 = `DSP_SMC_PROBE`), TZ model, mutants of the C code, no_smc and the asm |

## Registry (`HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0008\0\Device Parameters`)

| Value | Written by | Meaning |
|---|---|---|
| `DspMode` | INF / human | 0 nothing (default), 1 read, 2 SCM probe (only with `DspSmcProbe = 1`, otherwise = 1 and `Dsp_Rej` \|= 0x10; MMIO bits ignored, `Dsp_Rej` \|= 0x8), 3–4 in this build = 1 (`Dsp_Rej` \|= 0x2), >4 = 0 (`Dsp_Rej` \|= 0x1); several MMIO bits in DspRd — `Dsp_Rej` \|= 0x4 |
| `DspSmcProbe` | INF (0) / human (1, set offline for boot D5) | 1 — permission for ONE attempt: the driver sets 0 at once (with flush), even if the gates refuse |
| `DspRd` | INF / human | 0x1 FW (no MMIO), 0x2 SMEM, 0x4 TCSR mutex 3, 0x8 SMR; of the MMIO bits the lowest one is taken per boot |
| `Dsp_AutoKill` | driver; cleared by a human | != 0 — no MMIO at all. Set on a Pend left from the previous boot (the main guard) and on a caught SEH; SEH does not catch SEA/XPU violations on ARM64 (bugcheck or reset) — then Pend triggers on the next boot |
| `Dsp_Pend` | driver | 1 (with flush) before the first mapping, 0 afterwards; still 1 at start => auto-kill, `Dsp_Fails`+1 |
| `AdspStartPending`, `SlpiStartPending` | future modes 3/4 | only read; they feed the shadow gates |
| `Dsp_Why` | driver | 0 read done / probe passed; 1 off / bit not set; 2 kill; 3 Pend of the previous boot; 4 another risky module; 5 Pend not written; 6 RAM; 15 SCM self-check failed; 16 call did not complete; 17 timeout; 18 INTERRUPTED abandoned (=> AutoKill); 19 not PASSIVE; 20 DspSmcProbe = 0 not written; 0x20 SEH |
| `Dsp_A_*`, `Dsp_S_*` | driver | Err, ErrIdx, Phnum, Nload (reloc<<16), Span, Lo, Meta, Fnv, Ram (1 = the carveout overlaps Windows RAM), PilWhy (build<<8 \| shadow) |
| `Dsp_SmemRam`, `Dsp_Smem*`, `Dsp_SocId`, `Dsp_A_Items`, `Dsp_S_Items` | driver | SMEM RAM overlap; version, partitions, socinfo (356 expected), item mask 429/443/478-480 (ADSP) and 430/481/478-480 (SLPI) |
| `Dsp_Lock3` | driver | 0 free, 1 APPS, anything else — a remote processor |
| `Dsp_SmmuId0`, `Dsp_SmrValid`, `Dsp_Smr541..1803` | driver | SMR index+1 for SIDs 0x541–0x543, 0x1801, 0x1803; 0 — none |
| `Dsp_Other` | driver | bits: 1 RpmhMode, 2 AopMode, 4 EpssMode>=2, 8 pipaaw AwMode |
| `Dsp_Scm_Self`, `_AvSup`, `_AvInit`, `_AvMem`, `_AvAuth`, `_AvAssign`, `_Sup1`, `_Sup12` | driver (mode 2) | 0xFFFFFFFF not asked; otherwise (x0 & 0xFFFF) << 16 \| x1 (0xFFF4 = EBUSY, 0x7FFF timeout, 0x7FFE HAL/asm refused) |
| `Dsp_Scm_Avail`, `Dsp_Scm_Done` | driver | bit i = query i of the table: x0 = 0 and x1 != 0 / an answer was received |
| `Dsp_Scm_Smc`, `_Busy`, `_Resume`, `_Ms`, `_Why` | driver | number of smc executed, EBUSY sleeps, resumes, ms, reason (as `Dsp_Why`) |

## Payload (not in git)

`C:\Windows\System32\drivers\pipadsp\adsp.mbn` and `slpi.mbn` — the device's own firmware files (Qualcomm/Xiaomi; not redistributed here). Check them
with `dsp_fw_check.py`; on the tablet `Dsp_A_Fnv`/`Dsp_S_Fnv` must equal the FNV printed by the tool.

## Host checks

```
python3 -I pipadsp/test/dspmut.py [adsp.mbn slpi.mbn]
python3 -I pipadsp/test/dspmut.py --twin-only            # on x86: DSP_TWIN_CC=aarch64-linux-gnu-gcc DSP_TWIN_RUN=qemu-aarch64
python3 -I pipadsp/tools/no_smc.py --expect 1 --section DSPSMC pipadsp.sys
python3 -I pipadsp/tools/dsp_fw_check.py --fw <dir> --uefi <fd-decompressed.bin>
```
