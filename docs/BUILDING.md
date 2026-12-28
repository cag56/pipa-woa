# Building

This repository is code and documents. It offers **no ready-made driver, no start image and no installer**, and no binary
from Qualcomm, Xiaomi or Microsoft is included. What you build here is not enough for a working Windows tablet: see
[section 6](#6-third-party-pieces-you-need-for-a-working-system). Where a build needs a third-party file, this page says where it comes
from; you obtain it yourself.

## 1. Windows drivers (`drivers/`)

You need Windows with Visual Studio 2022 (17.14, with the ARM64 tools), the Windows Driver Kit 10.0.26100 with its Visual Studio
extension, and Python 3. From the root of the repository:

```bat
powershell -ExecutionPolicy Bypass -File tools\build-drivers.ps1
```

This builds all ten drivers with their catalogs into `out\` and checks that `pipadsp`, `pipa-audio` and `pipa-sensors` contain
exactly one `smc` instruction. Add `-Only pipabl` to build a single driver. It signs, installs and uploads nothing. The workflow
[drivers.yml](../.github/workflows/drivers.yml) calls the same script.

**Checked on 2026-12-28:** all ten drivers, with catalogs and the `smc` check, were built this way on a GitHub runner, in a private
copy of this tree; no driver source has changed since. The host tests below passed on the last version.

To load a driver you must sign its `.sys` and `.cat` with a test certificate **that you make yourself**. This repository offers
none, and you should not install anybody else's ([why](SAFETY.md#6-test-signing)). Windows must be in test-signing mode. The
sensors also need the small device tool [tools/pipa-rootdev](../tools/pipa-rootdev/).

`pipadsp` contains exactly one `smc` instruction, in `dspsmc.asm`, in its own `DSPSMC` section;
`drivers/pipadsp/tools/no_smc.py --expect 1 --section DSPSMC pipadsp.sys` checks that the built binary has no other.

The INF-only packages in `drivers/inf-only/` contain no code: they bind inbox Windows drivers (USB hub, HID, storage (not tested),
RNDIS/NCM) to device IDs that the stock image does not index. They only need `Inf2Cat` and a test signature.

Host tests run on Linux without the tablet. The workflow [drivers.yml](../.github/workflows/drivers.yml) runs all of them (job
`host-tests`); these are the main ones:

```sh
bash drivers/pipaprobe/tests/run.sh
bash drivers/pipapep/test/run.sh
bash drivers/pipachg/test/run.sh
bash drivers/pipasmmu/tests/run.sh
bash drivers/pipa-audio/tests/run.sh
bash drivers/pipa-sensors/tests/run.sh
python3 -I drivers/pipadsp/test/dspmut.py
```

## 2. Sound and sensors

The sources are in [drivers/pipa-audio](../drivers/pipa-audio/) and [drivers/pipa-sensors](../drivers/pipa-sensors/), with shared code
in [drivers/pipa-common](../drivers/pipa-common/). They need firmware, amplifier profiles and calibration data that only your own
tablet has; none of that is in this repository.

## 3. GPU

The complete source is a public base, our patches and our files. [gpu/](../gpu/) holds the patches, the files, the build scripts
and a script that fetches the base at a fixed commit and checks the result. The base itself is not in this repository: it
carries files marked as ports of Linux code (GPL-2.0-only), and their licence is a question for the authors of the base.

The commands, the tools and their versions are in [gpu/README.md](../gpu/README.md). The GPU firmware comes from your own tablet.

**Checked on 2026-12-28:** base and patches together are the source that ran for 73 minutes that day (package 1.0.108.1), and
the kernel driver built from a clean clone is, apart from the signature and the checksum field, byte for byte the driver that ran.

**Not proven yet:** building the Direct3D 11 and Vulkan libraries from a clean copy. Their sources are fetched and match, and the
build script is there, but no complete build from a clean copy has succeeded so far (one attempt on 2026-12-28 ended with a
crash of the build tool). Expect to find problems there.

## 4. UEFI modules (`uefi/`)

Requirements: Linux, `gcc-aarch64-linux-gnu`, `uuid-dev`, `acpica-tools` (`iasl`), Python 3, and EDK II
`edk2-stable202405` with BaseTools built.

1. Generate the PCIe PHY table from your Linux checkout (GPL-2.0 values, not shipped here):
   `python3 -I uefi/tools/genphy.py <linux>/drivers/phy/qualcomm > uefi/PipaRtcPkg/PipaPcieDxe/PipaPciePhyTbl.h`
   (tested against Linux v7.1: 95 entries).
2. Build the DXE modules. `uefi/patcher/build-dxe.sh` builds all five; on 2026-12-28 it did so with `edk2-stable202405` and the
   Linux v7.1 table. The modules built that way have not been started on a tablet. Another compiler than ours gives other bytes than the reference hashes in the patcher. By hand
   (`PACKAGES_PATH=<edk2>:<repo>/uefi`):
   ```sh
   build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc
   build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc -m PipaRtcPkg/PipaVregDxe/PipaVregDxe.inf
   # PipaPcieDxe in the Windows (no-halt) r13 configuration, as compiled in CI:
   build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc -m PipaRtcPkg/PipaPcieDxe/PipaPcieDxe.inf \
     -D PIPA_PCIE_MAX_STEP=9 -D PIPA_D3F_SSDT=1 -D PIPA_D3F_OEMID=1 \
     -D PIPA_PCIE_SMMU_BYPASS=8 -D PIPA_PCIE_HALT=0 -D PIPA_PCIE_SMMU8_WIN=1 -D PIPA_PCIE_BDF_WRITE=1
   ```
   Invalid flag combinations are refused at compile time on purpose.
3. Patch the modules into a pipa UEFI image with `uefi/tools/w2patch.py` (new DXE FFS files, MCFG, MADT with the GIC
   MSI frame from `uefi/tools/madt_msi.py`). The base image is a community
   [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) build for pipa; it is not distributed here, and we
   did not build it ourselves. Obtain it from its publisher and record its SHA-256: `w2patch.py` refuses a base whose hash does
   not match `--base-sha256`.
4. `uefi/tools/acpicheck.py` compares the ACPI tables of the base and the patched images; everything except the
   intended changes must be byte-identical.
5. `PipaRtcInfoDxe` can embed a 12-byte default `RTCInfo` blob (`--dxe-raw`). It is device-specific and not shipped;
   without it the module uses `\EFI\pipa\RTCInfo.bin` from a FAT volume or does nothing.

The reference CI files used during development are in `uefi/ci/` (they expect `base/` with the image and its
checksum).

Run images only with `fastboot boot`. See [SAFETY.md](SAFETY.md).

## 5. ACPI (`acpi/`)

`acpi/pipa-pci0-ssdt-v30.asl` is the SSDT that `PipaPcieDxe` installs (embedded as `PipaPci0Ssdt.h`); compile with
`iasl` to inspect it. `v30b` is the variant with `_OSC` control set to 0. The DSDT itself is derived from the vendor
table and is not published.

## 6. Third-party pieces you need for a working system

| Piece | Where it comes from | Notes |
|---|---|---|
| Windows 11 ARM64 | Microsoft | Deployment to the tablet is outside the scope of this repository; see the guides of [WOA-Project](https://github.com/WOA-Project) and [Project Silicium](https://github.com/Project-Silicium). |
| Qualcomm SM8250 platform drivers (PMIC, battery, UART, BT, GPIO, I2C/SPI) | [WOA-Project/windows_silicon_qcom_kona](https://github.com/WOA-Project/windows_silicon_qcom_kona) and related platform packages | not redistributed here |
| Wi-Fi driver `qcwlan6800` (QCA6390) | [WOA-Project/Qualcomm-Reference-Drivers](https://github.com/WOA-Project/Qualcomm-Reference-Drivers) (8180 package) | enable only with the gates described in [qcwlan-on-pipa](findings/qcwlan-on-pipa.md) |
| Wi-Fi/BT board data and firmware | your own device / linux-firmware | never committed |
| Sound: DSP firmware (`adsp.*`), amplifier profiles | your own device | never committed |
| Sensors: DSP firmware and calibration | your own device | never committed |
| GPU microcode (`qcom/a650_sqe.fw`, `a650_gmu.bin`) | [linux-firmware](https://gitlab.com/kernel-firmware/linux-firmware) | fetch at build time with `tools/host/fetch-linux-firmware.sh`; never committed |
| GPU zap shader (`a650_zap`) | your own device | signed for the device; never committed |
| Touch firmware (NT36532) | your own device | never committed |
