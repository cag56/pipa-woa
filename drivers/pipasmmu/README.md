# pipasmmu 1.0.0.5: apps SMMU readback and the PCIe0 mapping from Windows

## Summary

| | |
|---|---|
| **What it does** | Legacy kernel service that reads the apps SMMU (PCIe0 mapping, BDF-to-SID table) from Windows and writes the gate files used before the Wi-Fi driver is enabled; writes only with explicit switches and automatic rollback. |
| **Status** | ✅ read mode used in boots 3-6 (1.0.0.5) |
| **Hardware ID** | None: no INF and no device; a service named `pipasmmu` (demand start) |
| **License** | MIT |

## Install and uninstall

From an elevated prompt in `C:\pipa\smmu\` (script and `.sys` side by side): `smmu-run.cmd install`, then `smmu-run.cmd check` and `smmu-run.cmd readmin`. Uninstall: `smmu-run.cmd uninstall`.

## Registry parameters

`HKLM\SYSTEM\CurrentControlSet\Services\pipasmmu\Parameters` (switches, breadcrumbs `Open`, `Step`, `At`, `Plan`); volatile key `Run` for results; details below.

## Rollback

`smmu-run.cmd uninstall` stops and deletes the service; a mapping made by a write stays until reboot.

## Evidence

[docs/boot-reports/boot6.md](../../docs/boot-reports/boot6.md), [docs/findings/smmu-under-qhee.md](../../docs/findings/smmu-under-qhee.md), [bdf-sid-table](../../docs/findings/bdf-sid-table.md)

---

## Details

Separate legacy kernel service (StartType 3, no INF, no device). Reasons not to put it into pipapep: pipapep is boot-start and cannot be
unloaded, so a new build needs a reboot and a bad one stops the boot; a separate service leaves pipapep 3.0.0.22 r2 byte-identical, uses no
pipapep version number (.24 = A+2, .25+ = DRIPS) and can be started, stopped and deleted in one boot.

- `smmu_core.c/.h`: plain C logic (minimal readback, marker conditions, write to the display bank, rollback, whitelists).
- `bdf_core.c/.h`: plain C logic of the BDF->SID table (since 1.0.0.3).
- `smmu_drv.c`: switches, one-shot disarm, crash breadcrumb (`Parameters\Open`, `Step`, `At`, `Plan`), MMIO, results in the volatile key `Run`.
- `smmu-run.cmd`: user side, the only writer of `C:\pipa\smmu\smmu-ok.txt` (contract v2, see the header of wlan-install.cmd).
- `tests/run.sh`: host model with the whitelist of registers, scenarios, mutants.

Order on the device (folder `C:\pipa\smmu\`, elevated cmd), one step at a time:

1. `smmu-run.cmd install` (touches no hardware)
2. `smmu-run.cmd check` (Start 0x3, all switches and Open 0x0)
3. `smmu-run.cmd readmin` (`read` is the same run since 1.0.0.5)
4. Read the output and the log in `C:\pipa\smmu\out\` before going on.

Do not run it before the UEFI image r12-halt (the same set of registers, nothing to lose on NTFS) came through S11 on this tablet.

Without a mapping `RESULT FAIL`, Code 0x22, NO_SMR is the NORMAL answer: the readback worked, there is just nothing to mark. Other codes: stop
and send the log.

## Minimal access set (new in 1.0.0.5, maintainer decision)

The UEFI image r11-halt hung in S11 before its first write, after S10 had read sCR0, ID0, ID1 and all SMRs. Which of the later reads hung is
NOT known (GICD_TYPER, S2CR of all entries, registers of context banks). So everything the mapping sequence does not need is gone, as code:

| mode | reads | writes |
|---|---|---|
| readmin, read | ID0 +0x20, ID1 +0x24, SMR +0x800+4i, S2CR +0xC00+4i (i < NUMSMRG = 87), SCTLR of the display bank | none |
| write | the same registers again | S2CR[free], SMR[free] for 0x1C00, then for 0x1C01 |
| bdfread, bdfwrite | unchanged, no SMMU access (next chapter) | bdfwrite: the 256 entries |

Not read in any mode: sCR0, CBAR, CBA2R (GR1), TCR, TTBR, MAIR, FSR, any bank but the display one, GICD. Three layers: the core asks `sm_rd_ok` and
`sm_wr_ok` before every access; the driver maps only two 4 KB pages (GR0, and the page of the display bank, always read only) and serves one offset
of the second one; the host model fails on any other address. `write PCIE_ONLY` without DISPLAY_CB (new context bank, SmmuCbMode 0) had to read
foreign banks: refused by the script and by the driver (0x8E), before anything is mapped.

**VA64 is UNKNOWN.** CBA2R is not read, so nobody here knows if DMA above 4 GB faults (VA64 = 0) and, with CFCFG = 1, stalls the bank together with
the display. The tablet has RAM above 4 GB; whether DMA above 4 GB works through this bank is untested. HALIOMMU in our own firmware makes banks with VA64 = 1: an
expectation, not a measurement. FSR (an old fault), CBAR type and TTBR are unknown too. 1.0.0.4 refused VA64 = 0, a recorded fault and a wrong CBAR
type; this version cannot. So nothing is allowed silently:

- `write PCIE_ONLY DISPLAY_CB VA64_UNKNOWN_OK`: without the last word refused by the script, without `SmmuVaOk` = 1 refused by the driver (0x8F).
- `readmin VA64_UNKNOWN_OK`: without the word a good mapping (also one made by UEFI) ends with 0x30 VA64_UNKNOWN and no marker.
- `Run\Va64` and `DisplayCb` say UNKNOWN; `smmu-last.txt` gets `VA64=UNKNOWN` and `VA64_UNKNOWN_ACCEPTED=1`. The marker keeps the 7 lines of contract v2.

The word is the person's decision over a possible hang with qcwlan. It is one-shot like the other switches.

### Breadcrumbs

`Parameters\Step` and `Parameters\At` (physical address of the next register) are set and flushed before the access. If that fails, the run stops
(0x31, 0x4F; after a write: rolled back). One flush each: ID0, ID1; the SMR loop (names 0x15000800: this tablet read all SMRs in S10 of every image);
S2CR of every VALID entry; every run of invalid S2CR entries (names the first one); SCTLR; the second pass; every one of the four writes; done.
Measured in the host model: 17 flushes for readmin, 23 up to the end of the write, 17 more for its readback = 40 (plus 2 of the one-shot). One flush is
estimated at 5 to 50 ms: 0.1 to 0.9 s and 0.2 to 2 s. `Run\Flushes` and `Run\FlushMs` give the real numbers. A flush before every S2CR would add 76 per
pass and tell nothing new about invalid entries. Reads in the second pass, the rescans and between crit(1) and crit(0) (no flush possible at
DISPATCH_LEVEL) only repeat registers that were already read under their own breadcrumb. After a hang the address in `At`
is the last access that surely had begun or was about to; the hang can also be right after it.
The four writes have a flush in between, so each one is its own DISPATCH_LEVEL section that first compares both tables and SCTLR. A rollback runs in
the section of the failed write, without a flush: then `At` still names that write.

### Gates

The sequence: S2CR, dsb, SMR, dsb, mask 0, one SID after the other with the free index worked out anew, readback with mask 0x300FF.
The free entry is the first one with VALID = 0, whatever its S2CR is, but an old S2CR of type BYPASS or 3 stops the run before the first write
(0x51 OLD_S2CR_TYPE); the last index is never used; exactly one SMR for the display stream 0x820 is required; the marker requires the exact SMR,
S2CR 0x000000XX, both on the display bank, M = 0.

Gone, because they needed a removed read: CLIENTPD and EXIDENABLE (sCR0; S10 of r11-halt: 0x002F0406, both 0), CBAR type, VA64, FSR, TTBR, TCR.
A mapping on a new bank (UEFI r9) can no longer be verified: 0x32 NOT_DISPLAY_CB, no marker.

### The write

0x1C00 then 0x1C01: S2CR, dsb, readback, SMR, dsb, readback of both, then everything once more. A SID that a valid SMR already covers is not written:
both covered = EXISTS; S2CR of a covering SMR FAULT = 0x50, nothing written. Rollback: SMR, then S2CR, second SID first; the bank is never written.
S2CR gets its exact old value (TRANS or FAULT) only if the SMR then reads VALID = 0, or if it is still our SMR and the old value is FAULT. An entry that
somebody took between our S2CR and our SMR write is left alone: `NotRestored` is not 0, `CbKept` can be 1.
Every other gate is the old one: PcieOnly = 1, one write per boot, all qcwlan* with Start = 4, no IORT, no other SMMU driver. There is no bypass.
The LAST run of this boot must be `readmin` or `read` with `Run\DispCode` = 1 (one SMR for 0x820, TRANS, bank in range, M = 0) and the same .sys.

Swapped .sys: `readmin` stores the SHA256 of `C:\pipa\smmu\pipasmmu.sys`, taken right before its `sc start`, in the volatile value `Run\SysSha`, together
with `Run\Build` of the driver that really ran. The write compares both, and the hash once more right before its own `sc start`. After a
new .sys: `uninstall`, `install`, `readmin` again (`uninstall` deletes `Run`). Limits: it protects against mistakes, not against an administrator who
edits `Run` by hand, or a file replaced in the moment between the hash and `sc start`. `sc start` by hand passes the script gates; the gates
of the driver remain.

If a run stops early (0x20, 0x31), what was not read says "not read"; `SmrRead` and `S2Read` count the entries that were.

`Run\CbNote`: 1 display bank, 2 CFCFG = 1 (the firmware's setting, not changed), 0x10 attribute bits in SCTLR, 0x20 more users, 0x40 VA64, FSR, CBAR unknown.

## BDF->SID table of the PCIe0 wrapper (new in 1.0.0.3)

The SMMU sees the SID that the wrapper makes from the requester BDF (PARF 0x01C00000: table +0x2000..+0x23FC, CFG +0x2C00). Wanted = what Linux
programs (pcie-qcom.c, qcom_pcie_config_sid_1_9_0): all 256 entries 0, then [0x15] = 0x01000100 (01:00.0 -> 0x1C01). CFG bit 0 = BYPASS.

- `smmu-run.cmd bdfread` (`BdfRead` = 1): dump and verdict, no write, no SMMU access, the marker stays. Code 1 BDF_OK, 0x65 BDF_ZERO, 0x66 BDF_OTHER.
- `smmu-run.cmd bdfwrite BDF_TABLE` (`SmmuWrite` = 1 and `PcieOnly` = 1 and `BdfWrite` = 1): writes the table and nothing in the SMMU. The last run in
  this boot must be `bdfread` of the same .sys file. All other gates of `write` apply (qcwlan Start = 4 or absent, no other SMMU driver, no IORT).
  Own counter `Boot\BdfTried`, once per boot, not used up if nothing was written. `uninstall` + `install` resets it like `WriteTried`: do not do that. `SmmuWrite` without `BdfWrite` never touches PARF.
- Order on the device: `bdfread`, look, `bdfwrite BDF_TABLE`, then `readmin` (the marker was deleted) and the SMMU write.

Gates before every phase (PARF without clocks hangs the SoC), GCC registers only: GDSC PWR_ON and not collapsing, controller BCR 0 (0x60); cfg_ahb,
aux, slv_axi, mstr_axi each with CLK_OFF = 0 and held by a vote or the enable bit (0x61). HW_CTL or the FSM state do not count as "on". So a clock that
the hardware gates while idle can give 0x61: `BdfGcc` has the raw values, try `bdfread` again, do not loosen the gate.
Then exactly one PARF read, PARF_LTSSM: it must be enabled + L0 (0x111), else 0x62 and neither CFG nor table is touched. The state of the link is not
visible without the controller, so this read itself is only behind the clock gate. The gates cannot see a clock that dies between two accesses.

Write: the 256 old values are saved (`Parameters\BdfOld`, flushed, before the first write; if that fails: 0x6B, nothing written), everything is compared again at DISPATCH_LEVEL (0x67 if it moved),
already wanted = nothing written; 256 x 0, [0x15], each with dsb; readback of all 256 and of CFG. Any difference: the old values go back with
their own readback: 0x68 = restored, 0x69 BDF_NOT_RESTORED = not (`NotRestored` = number of entries, 257 = clocks gone, PARF left alone): shut down completely.
CFG bit 0 = 1: 0x64, refused, never cleared (only the table is allowed by design). 0x63 = a register reads all ones, 0x6A = code bug.
0x6C = HW_CTL is 1 in CFG_AHB or SLV_AXI: bdfwrite refuses, bdfread still works. Checked before the saving and again at DISPATCH_LEVEL.

### Conditions for bdfwrite

- B1: at least 3 identical `bdfread` runs with 0x65 or 0x66 and none with 0x61 or 0x62. With code 1 (BDF_OK) no write is needed.
- B2: `BdfGcc` shows HW_CTL (bit 1) = 0 in CFG_AHB (4th value) and SLV_AXI (6th value). Otherwise do not write; the driver refuses too (0x6C).
- B3: no qcwlan service, or Start = 4 and not loaded; the endpoint has no driver; ASPM is not enabled; CFG bit 0 = 0; BEFORE the SMMU write. The driver
  and the script check only qcwlan, L0 at that moment and CFG bit 0. No driver on the endpoint, ASPM and the order are up to the person.
- B4: 0x68, 0x69, 0x6A or `NotRestored` not 0: shut down completely, no second try.

Result file: `C:\pipa\smmu\out\bdf-last.txt` (MODE, WHEN, BOOTID, BASETIME as in the marker, VERDICT, CODE), deleted at the start of every BDF run. An early
refusal writes RESULT=FAIL and WHY instead. `bdfread` never deletes the marker and says so on a failure ("marker not touched"). The marker smmu-ok.txt is unchanged (contract v2, 7 lines): the parser in wlan-install.cmd (`:mk1`) ignores
unknown keys and would accept one more line, but a BDF line would come from another run than the SMMU lines. wlan-install.cmd does not check the BDF table.
Proposal of the reviewer, NOT done: wlan-install.cmd could require VERDICT=BDF_OK with the BOOTID and BASETIME of this boot. A separate decision.
The table is lost with the power domain or a controller reset, and at every reboot unless UEFI writes it.

After a write that did not end with OK or EXISTS: no second try, shut down completely first (not a driver restart). `uninstall` + `install`
deletes `Boot\WriteTried`, so it would allow a second write in the same boot: do not do that. STOP at once, do not enable qcwlan, shut down
completely if `NotRestored` is not 0, `CbKept` is 1 or `Blocked` is not 0 (the script prints [STOP]).

`NotRestored` is a real possibility, not a theory: the hypervisor may ignore S2CR writes of type FAULT (Linux S2CR quirk), and the rollback usually writes an old FAULT value. After a failed write S2CR can then stay TRANS
with an invalid SMR. Such an SMR matches nothing, so no stream uses it, but the state is not the old one: `NotRestored` is not 0, shut down completely.
We never write S2CR BYPASS to get around it.

The mapping is gone after every reboot. Before ANY reboot with UEFI that does not map (not r9): `wlan-install.cmd disable`. After an
unplanned reboot with qcwlan at Start=3 the card would do DMA without an SMR (fault, possible hang). There is no autostart on
purpose: it needs a boot-start service with its own crash counter and is a separate decision after a first manual CREATED.

After a hang or 0x124: `smmu-run.cmd check` shows `Open = 0x1`, `Step` and `At` (address): 1 GR0, 2 SMR loop, 3 S2CR, 4 SCTLR of the display bank, 6 second
table pass, 7 selection (the same registers), 8 a write (`Plan` = the old values), 9 done; BDF runs (`At` = 0): 10 GCC, 11 PARF_LTSSM, 12 CFG and table, 13 the
write (`BdfOld`). Runs are refused until `again`. Step 0 with Open = 0x1: it stopped before the first access. 3 and 4 meant other things before 1.0.0.5.

Codes (`Run\Code`): 1 OK; readback 0x20, 0x22 - 0x27, 0x2A, 0x2D, 0x2E, new 0x30 VA64_UNKNOWN, 0x31 BREADCRUMB, 0x32 NOT_DISPLAY_CB; write 0x40, 0x41, 0x43,
0x45 - 0x4D, new 0x4F BREADCRUMB_WRITE, 0x50 COVERED_BY_FAULT, 0x51 OLD_S2CR_TYPE (smmu_core.h; 0x4B, 0x4C = refused, the attempt of the boot is not used);
0x60 - 0x6C BDF table (bdf_core.h); wrapper 0x80 - 0x8D, new 0x8E no new context bank, 0x8F VA64 not confirmed (smmu_drv.c).
Retired: 0x21, 0x28, 0x29, 0x2B, 0x2C, 0x2F, 0x42, 0x44, 0x4E.
Build: CI build-pipasmmu (push to pep-smmu), sign the .sys locally with an embedded signature like pipapep.
