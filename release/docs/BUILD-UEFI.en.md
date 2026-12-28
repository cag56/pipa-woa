# Building the UEFI image r13a yourself (v0.1 DRAFT, PRIVATE)

> [!WARNING]
> **Draft, not available.** This text was written on 2026-12-21 for a planned version 0.1. There is no installer, no package
> and no ready-made driver to download, so the steps below cannot be followed. It is kept as a record. Versions and results
> in it are out of date: the current state is in the [project README](../../README.md).

Status: private draft written from our own build records. Nothing here is published. We ship **no firmware image**: every pipa UEFI image
contains Qualcomm/Xiaomi blobs inherited from the base. We would ship only a **patcher** (our DXE sources, our SSDT sources, `w2patch.py`,
`acpicheck.py`) and you bring the base image yourself. Images are started with `fastboot boot` only (see INSTALL-WINDOWS, safeguards).

## 0. Honest correction first: we do NOT build the base from Mu-Silicium

- Our images are a **binary patch** of a ready-made community image, not a rebuild of Mu-Silicium. The base is the file
  `pipa_uefi-v1.img` (**sha256 `312a1efd264bd5f1261afe6fad79fa431a1d7d4caf82362ddaec742a001b1d22`**), a binary build by "randomux69"
  (reference: github.com/RandomUx69/Port-Windows-11-Xiaomi-Pad-6). It is a Mu-Silicium/Mu-Qcom derivative (era Mu-Qcom 2.2-2.3, inferred from
  the contents, not from a label). Our records say: "no sources, release URL unknown".
- Upstream repo and commit/tag of that base: **to be confirmed** (not recorded). Project: github.com/Project-Silicium/Mu-Silicium. Our private
  private mirror is only a copy for reading; its HEAD is not the commit the base was built from.
- Three Mu-Silicium release images for pipa (`Mu-pipa.img` 2.2 sha `9bd1a70a...`, `Mu-pipa_6GB.img` / `Mu-pipa_8GB.img` 2.3) are in our
  archive, but our chain was **never built on them**. Whether `w2patch.py` accepts them (it needs the same FV layout) is **untested**. `w2patch.py`
  refuses a base whose hash differs from `--base-sha256`; with another base you must supply your own hash and judge the result with `acpicheck.py`
  (step 6). Nothing below is promised to work on another base.
- So "build D2-equivalent" below means: take the base, apply our patches in order, and compare **structure** with the reference reports.

## 0b. The patcher: one script instead of the manual chain (v0.1 DRAFT)

Since this draft the chain of section 3 is automated in `uefi/patcher/` (`pipa_uefi_patch.py`, `chain.json`; see `uefi/patcher/README.md`). It contains only our
sources, hashes and byte-patch descriptions, **no image and no vendor binary**. You bring the base image; the script refuses (exit 2) when its sha256 is not
`312a1efd...1d22`, when any input (our DXE `.efi`/`.depex`, our SSDT `.aml`) differs from the pinned hash, or when the output directory is not new/empty.
It never overwrites its input, never calls fastboot, and checks every stage with `acpicheck.py` (`RESULT: PASS` required).

```sh
python3 -I uefi/patcher/pipa_uefi_patch.py --list
bash uefi/patcher/build-dxe.sh <edk2 dir> ./inputs <linux tree for genphy.py>      # our DXEs from source (Linux, see section 4)
python3 -I uefi/patcher/pipa_uefi_patch.py --base pipa_uefi-v1.img --target r13a --inputs ./inputs \
    --lzma <edk2>/BaseTools/Source/C/bin/LzmaCompress --out-dir ./out --iasl iasl
```
Result: `out/pipa_uefi-r13a.img` and `out/report.txt` (sha256 of every step, comparison with our reference). Stages: `v1 -> d2 -> r13 -> r13a`
(r13a is the image the verified audio boots use), then `r13a -> r13a-kep-ge80 -> r13a-kep-ge80-p1` (main image) and, **EXPERIMENTAL**, `d2 -> ps2 -> kep-ge80 -> kep-ge80-p1`.

**Main image `r13a-kep-ge80-p1` (sha256 `b880763ee716449b5c47c0648d448e758543ba13405db32a3985f279bffcdf9f`) = r13a + the KEP fix for the BSOD 0xA0 at shutdown.** It patches 9 bytes of `BdsDxe` in RAM (winload hook at +0x80, KEP shell code with only MEM_PROTECT). Build: `--start r13a --base <your r13a> --target r13a-kep-ge80-p1 --lzma ...` (or from `v1`). Booted on our tablet 19.12.2026 (boot 10): clean shutdown 3 times (2 with this image), no 0xA0. Three events are a small sample. The ProfileSelect variants (`ps2`, `kep-ge80`, `kep-ge80-p1`) are EXPERIMENTAL and need `--allow-experimental` (`cd47f117` was booted once, with the D2 profile). Rollback: boot r13a or D2 (the patch lives only in RAM; `fastboot boot` only).

### What was actually tested (laptop, Windows, Python 3.12, liblzma 5.8.4 from Git for Windows; honest)
| Run | Result |
|---|---|
| D2 -> ps2 -> kep-ge80 -> kep-ge80-p1 (our D2 + our prebuilt ProfileSelect DXE + SSDTs taken out of our own r13a/r13b images, all hashes pinned) | **bit-identical** to our `r13a-ps2-kep-ge80-p1` (`cd47f117...`); also ps2 -> p1 alone |
| **r13a -> r13a-kep-ge80 -> r13a-kep-ge80-p1** (our r13a, liblzma 5.8.4, 20.12.2026, test in `uefi/patcher/tests`) | **bit-identical** to our main image `b880763e...` (acpicheck PASS at both steps). Built from OUR r13a file; from a r13a you built yourself with another LZMA encoder expect `SAME CONTENT` instead of bit-identical |
| r13 -> r13a | same decompressed volumes as our r13a, **not** bit-identical: our r13a was compressed with edk2 `LzmaCompress`, the laptop only has liblzma (other encoder bytes). With edk2 `LzmaCompress` a bit-identical result is expected, **not tried** |
| D2 -> ps2 | same as above (same decompressed content, other LZMA bytes) |
| refusals (wrong base sha, tampered input, existing out dir, experimental without flag, unknown stage) | all refused, nothing written (`uefi/patcher/tests/test_refusals.py` + manual runs) |
| **v1 -> D2** (MCFG, RTCInfo, RTCTime, MSI frame, Vreg) | **NOT tested**: there is no `pipa_uefi-v1.img` on the development laptop. Written after our CI recipe, untested |
| building our DXEs (`build-dxe.sh`), PipaPcieDxe for r13 | **NOT tested**: no aarch64 toolchain on the laptop; the r13 stage was not run |
| compiling the SSDT from our ASL with `iasl` | **NOT tested**: no `iasl` on the laptop. The repo `dspc.asl` differs from the source r13a was built from (gap 5); if your `iasl` gives other bytes the script refuses unless `--accept-own-build` |
| a second person reproducing this | never done |

With another compiler your DXE bytes differ from ours: use `--accept-own-build` (the image is then judged by `acpicheck` and the decompressed payload, not by our hash).
The RTC blob `RTCInfo-default.bin` is device-specific data, not in git; D2 only reproduces our hash with the same blob.

## 1. What you need

- Linux (we use Fedora aarch64 on the tablet itself, user level, no sudo; an Ubuntu x86_64 cross-compile also worked in CI).
- `gcc` (native aarch64, or `gcc-aarch64-linux-gnu` + `GCC5_AARCH64_PREFIX=aarch64-linux-gnu-`), `uuid-dev`, `acpica-tools` (`iasl`), Python 3, `git`.
- edk2 tag `edk2-stable202405`, commit **`3e722403cd16388a0e4044e705a2b34c841d76ca`**, with BaseTools built (with gcc 16 we needed
  `CC='gcc -std=gnu17' EXTRA_OPTFLAGS=-Wno-error`). You need `BaseTools/Source/C/bin/LzmaCompress`.
- The base image above (not supplied; you get it from its publisher; this is why we ship only a patcher).
- Our sources (private repo `cag56/pipa-woa`: `uefi/`, `drivers/pipadsp/acpi/`, `drivers/pipaaw/acpi/`) and the patch tools (section 3).

## 2. Get and verify the base

```sh
sha256sum pipa_uefi-v1.img     # must print 312a1efd264bd5f1261afe6fad79fa431a1d7d4caf82362ddaec742a001b1d22
```
If the hash differs you have a different base: stop. Every `w2patch.py` call below repeats `--base-sha256` and refuses on mismatch.
We know of **no upstream-published SHA256 of this image** (to be confirmed); the value above is the hash of the file we received.

## 3. The patch chain (each step = one `w2patch.py` run on the previous image)

| Image | Adds | Our input | Reference sha256 (our local Fedora build) |
|---|---|---|---|
| A | v1 + MCFG as a new RAW section of the `AcpiTables` FFS | `uefi/acpi/pipa-MCFG.asl` -> `iasl` -> `.aml` | CI build `d30add92...` |
| B | A + `PipaRtcInfoDxe` | `uefi/PipaRtcPkg/PipaRtcInfoDxe` (+ optional 12-byte `RTCInfo` blob, device-specific, not shipped) | CI build `fe04a0c9...` |
| C | B + `PipaRtcTimeDxe` | `uefi/PipaRtcPkg/PipaRtcTimeDxe` | `cf9aa43ad17a...` |
| D1 | C + GIC MSI frame in the MADT | `uefi/tools/madt_msi.py --base 0x17A10000 --spi-base 0x320 --spi-count 0x60` on the extracted APIC, then `--acpi-replace` | `59e2d8aa...` |
| **D2** | D1 + `PipaVregDxe` (one RPMh vote, rail `ldoa16` 3024 mV) | `uefi/PipaRtcPkg/PipaVregDxe` | **`4c6a99186caecf8bcc9dc520bb5460ebcea0338ae0a9dd16b97e78f3282f7574`** |
| **r13** | D2 + `PipaPcieDxe` (PCIe0, SMMU route, BDF->SID table, SSDT `PIPAPCI0` embedded in the DXE) | `uefi/PipaRtcPkg/PipaPcieDxe`, flags in section 4; PHY table from `genphy.py` (GPL-2.0 data from a Linux tree, not shipped) | `7457eff2be36800bca865e8b2c96ec666f9772b30ee966eea278618e019b2f77` |
| **r13a** | r13 + one SSDT `PIPADSP0` (`\_SB.DSPC`, `_HID PIPA0008`) as a new RAW section of `AcpiTables` | `SSDT-PIPADSP0-01.aml` (92 B), `--acpi-add` | **`df48d2573b1b8d24903009f341cc07128c4cc5ad9adc05211778a29c74db1492`** |
| r13b (not needed for v0.1) | r13a + SSDT `PIPAAUD0` (`PIPA0007`) | `SSDT-PIPAAUD0-01.aml` | `520696323c2f...9458` |

Notes:
- **The D2 / r13 / r13a hashes above are from our local Fedora build** (native aarch64 gcc 16.2.1, GCC5 RELEASE, edk2 3e722403). The same sources built
  in CI on Ubuntu with a cross compiler give different bytes (CI D2 = `64686c87...`). A different compiler produces a different `.efi`, so **do not
  expect the same final sha256**; expect the same structure (step 6). On our Fedora machine D2 was reproduced bit-exact (two builds, `cmp`).
- D2 = base + MCFG + RTCInfo + RTCTime + MSI frame + Vreg, applied in this order; A..D1 are intermediate images and are not used on their own any more.
  Reference `acpicheck` reports for C->D1 and D1->D2 are in our private `images/uefi/D2/`.
- `w2patch.py` options used: `--base --base-sha256 --lzma <LzmaCompress> --out --report`, then per step `--mcfg`, `--dxe-efi/--dxe-depex/--dxe-guid/--dxe-name`
  (new DXE FFS), `--dxe-raw` (RTCInfo default), `--acpi-replace` (APIC), `--acpi-add` (SSDT).
- GUIDs seen in our logs: `PipaPcieDxe` = `9b4e1c27-6a3d-4f85-b2e9-0c7d5a18f364`; `PipaProfileSelectDxe` (optional, section 8) = `c4a7d1e5-52b8-4f3a-9d06-7e1b3a9f8c20`;
  the others come from the `FILE_GUID` line of each `.inf`.

## 4. Build our DXE modules (from source)

```sh
export WORKSPACE=$PWD/ws PACKAGES_PATH=<edk2>:<pipa-woa>/uefi EDK_TOOLS_PATH=<edk2>/BaseTools
source <edk2>/edksetup.sh BaseTools
python3 -I <pipa-woa>/uefi/tools/genphy.py <linux>/drivers/phy/qualcomm > <pipa-woa>/uefi/PipaRtcPkg/PipaPcieDxe/PipaPciePhyTbl.h   # r13 only
build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc                       # PipaRtcInfoDxe, PipaRtcTimeDxe
build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc -m PipaRtcPkg/PipaVregDxe/PipaVregDxe.inf
build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc -m PipaRtcPkg/PipaPcieDxe/PipaPcieDxe.inf \
  -D PIPA_PCIE_MAX_STEP=9 -D PIPA_D3F_SSDT=1 -D PIPA_D3F_OEMID=1 -D PIPA_PCIE_SMMU_BYPASS=8 \
  -D PIPA_PCIE_HALT=0 -D PIPA_PCIE_SMMU8_WIN=1 -D PIPA_PCIE_BDF_WRITE=1
```
Each build leaves `X.efi` and `X.depex` under `Build/.../OUTPUT/`; those two files go to `w2patch.py`.
Safety check we used: `python3 -I uefi/tools/check_vote.py PipaVregDxe.efi --expect present` (the `-D PIPA_VREG_DRY=1` twin must give `--expect absent`).

## 5. Make r13a

1. Compile the SSDT: `iasl` on `drivers/pipadsp/acpi/dspc.asl` (our r13a used iasl 20260930; result: OEM `PIPA` / `PIPADSP0` rev 1, 92 bytes).
2. Run the last step with a `w2patch.py` that has `--acpi-add` (now in the repo, `uefi/tools/`):
```sh
python3 -I w2patch.py --base pipa_uefi-r13.img \
  --base-sha256 7457eff2be36800bca865e8b2c96ec666f9772b30ee966eea278618e019b2f77 \
  --lzma <edk2>/BaseTools/Source/C/bin/LzmaCompress \
  --acpi-add SSDT-PIPADSP0-01.aml --out pipa_uefi-r13a.img --report r13a-report.txt
```
   Expected log lines: `repack self-test: OK`; `AcpiTables FFS: + RAW SSDT OEM PIPA /PIPADSP0 rev 0x1 (92 B ...) ... old sections byte-identical`;
   `DXE FV len 0xc10000 ... used 0xc0fb70 -> 0xc0fbcc`.

## 6. Verify (check.ps1-style comparison)

Everything except the intended change must stay byte-identical:
```sh
python3 -I acpicheck.py --outdir out/acpi --expect-added SSDT pipa_uefi-r13.img pipa_uefi-r13a.img
```
Expected: `RESULT: PASS`; `APIC/DSDT/FACP/GTDT/MCFG` identical, `SSDT` new; DXE FV 180 files, 179 byte-identical, only `AcpiTables` 7802 -> 7898 B;
FD stub, FD length, DTB, outer FV `SEC` and `uefiplat.cfg` identical. Then compare the sha256 of your D2/r13/r13a with section 3: a match means your
toolchain is equivalent; a mismatch alone is not an error, a **structural** mismatch is. Our private `check.ps1` (kit `uefi-ps1`) does the same kind of
check for the ProfileSelect image against D2/r13/r13a/r13b (each file hash-checked, then ACPI/DXE comparison) and prints `RESULT: PASS`.

## 7. Patcher inputs and their hashes

| Input | What | sha256 | In git? |
|---|---|---|---|
| `pipa_uefi-v1.img` | base, not ours, contains blobs | `312a1efd264bd5f1261afe6fad79fa431a1d7d4caf82362ddaec742a001b1d22` | NO, never |
| `SSDT-PIPADSP0-01.aml` | SSDT, `PIPA0008` | `0d56ac4c2b1eade8b1b1839341628268fda05c95ae0c3ffe53164f094fb90c9a` | built from our source `drivers/pipadsp/acpi/dspc.asl` (see gap 5) |
| `SSDT-PIPAAUD0-01.aml` | SSDT, `PIPA0007` (r13b only) | `06557b636ea421a0aebe683bda557c7535a01f332f98f2bdb107079c598120dd` | built from our `drivers/pipaaw/acpi/amps.asl` |
| `PipaPcieDxe` `.efi` / `.depex` (r13) | DXE | `cca4db1f8fc9ecba0a87c48a45426978dfcfa8522c90484809e0dcd33fe9dba0` / `0079f088c8df4e4ececd385bcef119eedbcea87256c7ae57a71af3c340d83b9d` (built from commit `3c9970f3`, edk2 3e722403) | built from source in `cag56/pipa-woa` `uefi/` |
| `PipaVregDxe` `.efi` | DXE (depex file has the same sha as above) | `9077be9f44eb2862866b2791d93e93aa1a9454ccf3253b496e958c09688f7cb1` | built from source, same repo |
| `PipaVregDxe-dry.efi` | diagnostics twin, never votes | `ba6f5bf9732ee7ead52aab1bca1049ee2a7f215be91a2faa824b1df264cd7e20` | same |
| `w2patch.py` | patcher | `1d95ad22350ab4d14cde20bb5f2b8d082c3d635a0f6d495e20a5d3b637912ab5` (repo `uefi/tools/`, with `--dxe-bytepatch`/`--lzma liblzma:`) / `3f88a419...` (r13a build) | ours (repo `uefi/tools/` has this version since this draft) |
| `acpicheck.py` | comparer | `47725ef9554d3f0a363de0cf5ab1386c5a5ec887a4e1281599e47a1064d03a57` | ours (repo `uefi/tools/` has this version since this draft) |

Our own binaries (`.efi`, `.aml`) are derived from our sources; whether they may be committed is a **separate decision**. Prefer rebuilding. No `.img`,
no `.mbn`, no vendor file ever goes into git.

## 8. Optional: ProfileSelect (one image, profile from a file)

`PipaProfileSelectDxe` (private kit `uefi-ps1`; image `ProfileSelect-v2` sha `ffa358d9...6b6d`) = D2 + one DXE that reads `\EFI\pipa\profile.txt` on the ESP
(read-only) and installs the SSDT of the chosen profile at ReadyToBoot. **Not booted on hardware yet; not part of v0.1.** The kit's `build-ps1.sh` shows the
exact DSC/INF build, pins edk2 `3e722403` and the D2 sha, builds twice and `cmp`s.

## 9. Gaps (not documented or not verified)

1. Upstream repo, commit or tag of the randomux69 base image: **to be confirmed**; no upstream SHA256 in our records.
2. We have no URL for the base (release page unknown). Without it nothing here can be run; this is a blocker for any third person.
3. The local wrappers (`make-r13win.sh`, `build-r13a.sh`) live on the Fedora tablet (`~/projects/pipa-uefi-r13-wt`) and are listed by hash in
   `images/uefi/r13*/SHA256SUMS`; the commands above are reconstructed from their logs, the kit `build-ps1.sh` and `docs/BUILDING.md`, not run again.
4. (Closed in this draft) `uefi/tools/w2patch.py` and `uefi/tools/acpicheck.py` in the repo are now the newer versions (`--acpi-add`, `--expect-added`, `--dxe-bytepatch`, `--lzma liblzma:...`, `--dxe-replace`, `--dxe-ssdt`); the wrapper `uefi/patcher/` calls them. Their sha256 differ from the ones in section 7 (newer tools).
5. `drivers/pipadsp/acpi/dspc.asl` in the repo (sha `b90d6df8...`) is not byte-identical to the source r13a was built from (`8b13b727...`); equivalence of
   the compiled AML was not re-checked.
6. A rebuild of r13a from scratch by a second person has never been done.
