# pipadsp 0.1.0.5 — ADSP/SLPI core skeleton for pipa (Windows 11 ARM64) + SCM probe (mode 2) + read-only SMEM/TCSR stages

## Summary

| | |
|---|---|
| **What it does** | Skeleton of the ADSP/SLPI loader. In this build it writes nothing to hardware: it reads the firmware headers from disk, reads SMEM and the TCSR mutex through read-only mappings, and has a whitelisted, value-only SCM probe (mode 2). Exactly one `smc` instruction in the binary. |
| **Status** | 🔧 read-only stages run on hardware 2026-12-05 (S1-A, A2, B, D PASS; D: TocBad 0, SkipHost 4, SmemParts 6, SocId 0x164, RdErr 0); this driver never started the ADSP. Replaced by [pipa-audio](../pipa-audio/) and [pipa-sensors](../pipa-sensors/), which do; kept for its read-only stages and tests |
| **Hardware ID** | `ACPI\PIPA0008` (SSDT `acpi/dspc.asl`) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipadsp.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`).

## Registry parameters

`Enum\ACPI\PIPA0008\0\Device Parameters`: `DspMode` (0), `DspSmcProbe` (0), `DspRd` (1); results in `Dsp_*`; full table below.

## Rollback

Reinstall resets to safe defaults (`DspMode` 0, `DspRd` 1); or uninstall the driver. If a previous boot died in the middle of a read, the driver sets `Dsp_AutoKill` and reads nothing until a human clears it.

## Evidence

Read-only stages run on the tablet on 2026-12-05 and passed: S1-A (node `PIPA0008` appears, firmware headers read), A2 (SMEM readable from Windows, `SocId` 356 = 0x164), B (TrustZone answers the SCM probe), D (this version, 0.1.0.5: `Dsp_TocBad` 0, `Dsp_TocSkipHost` 4, `Dsp_SmemParts` 6, `Dsp_SocId` 0x164, `Dsp_RdErr` 0). The ADSP has **not** been started and there is no sound. The SMEM item 429 (the ADSP "out" item) is absent (`Dsp_A_Items` 0): it is created by the next stage, whose code has not been verified on hardware yet. Host tests and mutants are in `test/`; CI checks the `smc` count.

## Changelog

- **0.1.0.5** — Entries of other hosts in the SMEM TOC are skipped *before* the bounds check, as Linux does (the check order in `qcom_smem_enumerate_partitions` / `qcom_smem_set_global_partition` is unconfirmed, from memory): `off == 0` or `size == 0` is skipped, then the hosts (`DspSmemPartAllowed`: APPS = 0 as host0 or host1, or both 0xFFFE); foreign entries are skipped silently and counted in the new `Dsp_TocSkipHost`, not in `Dsp_TocBad`. The bounds are **not** relaxed: an APPS or global entry on the TOC page itself is still rejected. The overlap check (0x40) counts against all non-empty entries, foreign ones too. `Dsp_SmemParts` now counts only APPS/global entries within the bounds (in 0.1.0.4: all entries within the bounds). Reason: on S1-A2 entry 0 was the TOC page itself (`0x1FF000`/`0x1000`, hosts `0xFFFF`/`0xFFFF`, flags 1) and was counted as bad (`TocNum` 11, `TocBad` 1, `BadWhy` 0x10, `SmemParts` 9, `SocId` 0x164, `A_Items` 0). Host reproduction of those 11 entries: `TocBad` 0, `SkipHost` 4, `SmemParts` 6, `SocId` 0x164, `A_Items` 0, `RdErr` 0; stage D gave the same values on hardware. Mode 2 does not read SMEM.
- **0.1.0.4** — Diagnostics after S1-A (`Dsp_RdErr` 5 = `DSP_SE_ENTRY`, `Dsp_SmemParts` 0, `Dsp_Reads` 22 = 2 header + 8 TOC header + 12 entry 0: `$TOC` and version 1 were found, entry 0 rejected). The raw TOC now goes to the registry: `Dsp_TocPa` (0x80AFF000), `Dsp_SmemSize`, `Dsp_TocM0..M3` (the first 16 bytes: magic, version, num_entries, reserved), `Dsp_TocNum`, `Dsp_TocN<i>O/S/H` (offset, size, host0 | host1 << 16 for i < 16, i in hex), `Dsp_TocBad`, `Dsp_TocBadIdx`, `Dsp_TocBadWhy` (1 offset < 4 KiB, 2 offset % 4, 4 size % 4, 8 size < 32, 0x10 the end reaches the TOC page, 0x20 outside SMEM, 0x40 overlaps another entry), `Dsp_TocBadW0..WB` (the raw 48 bytes of the first rejected entry). A rejected entry is not mapped; the remaining APPS/global partitions are still read (`Dsp_RdErr` stays 5). Boot A2 = `DspMode 1`, `DspRd 2`.
- **0.1.0.3** — `DspRd` is a bit mask: SMEM (2) and the TCSR mutex 3 (4) are read in **one boot** (boot S1-A = `DspMode 1`, `DspRd 7`: files/RAM, SMEM, mutex), in turn, under one `Dsp_Pend`. Before each region `Dsp_RdStep` (2/4/8 = the region in flight) is written to disk and survives a reset. The RAM check of all regions happens before the first mapping. SEH => `Dsp_AutoKill` and nothing further is read. SMR (8) only alone (rejected with others, `Dsp_Rej` 0x4). New values `Dsp_RdTried`, `Dsp_RdDone`, `Dsp_RdErrBit`, `Dsp_RdStep`; `Dsp_Bit` is now a mask. `WAITQ_SLEEP` (x0 = 2) in mode 2 means the TZ session was abandoned => `Dsp_AutoKill = 1` (it was a plain failure). `DSP_SMC_ALLOWED` stays 0. Firmware is never committed (`*.mbn` is git-ignored).

---

## Details

In this build the driver **writes nothing to hardware**. Mode 2 (new in 0.1.0.2) is the **SCM probe** (maintainer decision:
"only the mode 2 probe for now, no memory; PAS and MP_ASSIGN are separate decisions"): 8 value-only queries to TZ, no memory and no
state change. Modes 3/4 (PIL: PAS_INIT/MEM_SETUP/AUTH_AND_RESET) are not compiled in (`DSP_SMC_ALLOWED 0`, `#error` in a kernel build);
PAS_SHUTDOWN and MP_ASSIGN are never called. There is **exactly one** `smc` instruction in the `.sys`: `smc #0` in `dspsmc.asm`
(section `DSPSMC`, <= 0x100 B); CI: `tools/no_smc.py --expect 1 --section DSPSMC`.

Status: the read-only stages (modes 0/1, SMEM/TCSR reads, the SCM probe) have run on the tablet (see Evidence); modes 3/4 (PIL) do not exist in the build; the ADSP has not been started.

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
| `DspMode` | INF / human | 0 nothing (default), 1 read, 2 SCM probe (only with `DspSmcProbe = 1`, otherwise = 1 and `Dsp_Rej` \|= 0x10; MMIO bits ignored, `Dsp_Rej` \|= 0x8), 3–4 in this build = 1 (`Dsp_Rej` \|= 0x2), >4 = 0 (`Dsp_Rej` \|= 0x1); SMR (0x8) together with other MMIO bits is dropped — `Dsp_Rej` \|= 0x4 |
| `DspSmcProbe` | INF (0) / human (1, set offline for boot D5) | 1 — permission for ONE attempt: the driver sets 0 at once (with flush), even if the gates refuse |
| `DspRd` | INF / human | bit mask: 0x1 FW (no MMIO), 0x2 SMEM, 0x4 TCSR mutex 3, 0x8 SMR. SMEM and TCSR may be combined (boot S1-A = 7, read in turn under one `Dsp_Pend`); SMR only alone |
| `Dsp_AutoKill` | driver; cleared by a human | != 0 — no MMIO at all. Set on a Pend left from the previous boot (the main guard) and on a caught SEH; SEH does not catch SEA/XPU violations on ARM64 (bugcheck or reset) — then Pend triggers on the next boot |
| `Dsp_Pend` | driver | 1 (with flush) before the first mapping, 0 afterwards; still 1 at start => auto-kill, `Dsp_Fails`+1 |
| `Dsp_Bit`, `Dsp_RdTried`, `Dsp_RdDone`, `Dsp_RdErr`, `Dsp_RdErrBit`, `Dsp_Reads` | driver | mask of the MMIO set of this boot; bits tried / done; the first error of the set (0 = all read, 5 = `DSP_SE_ENTRY`: a TOC entry was skipped) and its bit; number of 32-bit reads |
| `Dsp_RdStep` | driver (with flush) | 2/4/8 = the region in flight, written to disk before each region; it survives a reset, so the analysis shows which region was being read |
| `Dsp_TocPa`, `Dsp_SmemSize`, `Dsp_TocM0..M3`, `Dsp_TocNum` | driver | raw SMEM TOC: its physical address, SMEM size, the first 16 bytes (magic, version, num_entries, reserved), number of entries |
| `Dsp_TocN<i>O/S/H` | driver | offset, size, host0 \| host1 << 16 of TOC entry i (i < 16, hex), empty entries included |
| `Dsp_TocBad`, `_TocBadIdx`, `_TocBadWhy`, `_TocBadW0..WB` | driver | rejected entries (within the bounds of the APPS/global ones): count, first index, why (1 offset < 4 KiB, 2 offset % 4, 4 size % 4, 8 size < 32, 0x10 the end reaches the TOC page, 0x20 outside SMEM, 0x40 overlaps another entry), raw 48 bytes of the first one |
| `Dsp_TocSkipHost` | driver | 0.1.0.5: non-empty entries of other hosts (and the TOC page itself), skipped before the bounds check |
| `AdspStartPending`, `SlpiStartPending` | future modes 3/4 | only read; they feed the shadow gates |
| `Dsp_Why` | driver | 0 read done / probe passed; 1 off / bit not set; 2 kill; 3 Pend of the previous boot; 4 another risky module; 5 Pend not written; 6 RAM; 15 SCM self-check failed; 16 call did not complete; 17 timeout; 18 INTERRUPTED abandoned (=> AutoKill); 19 not PASSIVE; 20 DspSmcProbe = 0 not written; 0x20 SEH |
| `Dsp_A_*`, `Dsp_S_*` | driver | Err, ErrIdx, Phnum, Nload (reloc<<16), Span, Lo, Meta, Fnv, Ram (1 = the carveout overlaps Windows RAM), PilWhy (build<<8 \| shadow) |
| `Dsp_SmemRam`, `Dsp_Smem*`, `Dsp_SocId`, `Dsp_A_Items`, `Dsp_S_Items` | driver | SMEM RAM overlap; version, `Dsp_SmemParts` (APPS/global entries within the bounds, 0.1.0.5), socinfo (356 = 0x164 expected), item mask 429/443/478-480 (ADSP) and 430/481/478-480 (SLPI) |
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
