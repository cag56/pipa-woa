# Building

Everything here builds from source. Nothing in this repository is a ready-to-flash image, and no binary from
Qualcomm, Xiaomi or Microsoft is included. Where a build needs a third-party file, this page says where it comes
from; you obtain it yourself.

## 1. Windows drivers (`drivers/`)

Requirements: Visual Studio 2022 with the ARM64 build tools, Windows Driver Kit (WDK) for Windows 11, Python 3 for the
helper checks.

```bat
msbuild drivers\pipabl\pipabl.vcxproj     /p:Configuration=Release /p:Platform=ARM64 /p:SignMode=Off
msbuild drivers\pipaaw\pipaaw.vcxproj     /p:Configuration=Release /p:Platform=ARM64 /p:SignMode=Off
msbuild drivers\pipasmmu\pipasmmu.vcxproj /p:Configuration=Release /p:Platform=ARM64 /p:SignMode=Off
msbuild drivers\pipadsp\pipadsp.vcxproj   /p:Configuration=Release /p:Platform=ARM64 /p:SignMode=Off
```

Then create a catalog for each package with `Inf2Cat /driver:<folder> /os:10_CO_ARM64`, and test-sign the `.sys`
and `.cat` with your own test certificate (Windows must be in test-signing mode). The same steps run in
[.github/workflows/drivers.yml](../.github/workflows/drivers.yml), which produces unsigned artifacts only.

`pipadsp` contains exactly one `smc` instruction, in `dspsmc.asm`, in its own `DSPSMC` section;
`drivers/pipadsp/tools/no_smc.py --expect 1 --section DSPSMC pipadsp.sys` checks that the built binary has no other.

The INF-only packages in `drivers/inf-only/` contain no code: they bind inbox Windows drivers (USB hub, HID, storage,
RNDIS/NCM) to device IDs that the stock image does not index. They only need `Inf2Cat` and a test signature.

Host tests (Linux, no hardware): `bash drivers/pipasmmu/tests/run.sh`, `python3 -I drivers/pipadsp/test/dspmut.py`.

`pipapep` (PEP) and `pipaprobe` (touch/pen) sources are in `drivers/pipapep` and `drivers/pipaprobe`.

## 2. UEFI modules (`uefi/`)

Requirements: Linux, `gcc-aarch64-linux-gnu`, `uuid-dev`, `acpica-tools` (`iasl`), Python 3, and EDK II
`edk2-stable202405` with BaseTools built.

1. Generate the PCIe PHY table from your Linux checkout (GPL-2.0 values, not shipped here):
   `python3 -I uefi/tools/genphy.py <linux>/drivers/phy/qualcomm > uefi/PipaRtcPkg/PipaPcieDxe/PipaPciePhyTbl.h`
   (tested against Linux v7.1: 95 entries).
2. Build the DXE modules (`PACKAGES_PATH=<edk2>:<repo>/uefi`):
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
   [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) build for pipa; it is not distributed here. Build it
   from Mu-Silicium or obtain it from its publisher, and record its SHA-256: `w2patch.py` refuses a base whose hash does
   not match `--base-sha256`.
4. `uefi/tools/acpicheck.py` compares the ACPI tables of the base and the patched images; everything except the
   intended changes must be byte-identical.
5. `PipaRtcInfoDxe` can embed a 12-byte default `RTCInfo` blob (`--dxe-raw`). It is device-specific and not shipped;
   without it the module uses `\EFI\pipa\RTCInfo.bin` from a FAT volume or does nothing.

The reference CI files used during development are in `uefi/ci/` (they expect `base/` with the image and its
checksum).

Run images only with `fastboot boot`. See [SAFETY.md](SAFETY.md).

## 3. ACPI (`acpi/`)

`acpi/pipa-pci0-ssdt-v30.asl` is the SSDT that `PipaPcieDxe` installs (embedded as `PipaPci0Ssdt.h`); compile with
`iasl` to inspect it. `v30b` is the variant with `_OSC` control set to 0. The DSDT itself is derived from the vendor
table and is not published.

## 4. Third-party pieces you need for a working system

| Piece | Where it comes from | Notes |
|---|---|---|
| Windows 11 ARM64 | Microsoft | Deployment to the tablet is outside the scope of this repository; see the guides of [WOA-Project](https://github.com/WOA-Project) and [Project Silicium](https://github.com/Project-Silicium). |
| Qualcomm SM8250 platform drivers (PMIC, battery, UART, BT, GPIO, I2C/SPI) | [WOA-Project/windows_silicon_qcom_kona](https://github.com/WOA-Project/windows_silicon_qcom_kona) and related platform packages | not redistributed here |
| Wi-Fi driver `qcwlan6800` (QCA6390) | [WOA-Project/Qualcomm-Reference-Drivers](https://github.com/WOA-Project/Qualcomm-Reference-Drivers) (8180 package) | enable only with the gates described in [qcwlan-on-pipa](findings/qcwlan-on-pipa.md) |
| Wi-Fi/BT board data and firmware | your own device / linux-firmware | never committed |
| GPU microcode (future work: `qcom/a650_sqe.fw`, `a650_gmu.bin`) | [linux-firmware](https://gitlab.com/kernel-firmware/linux-firmware) | fetch at build time with `tools/host/fetch-linux-firmware.sh`; never committed |
