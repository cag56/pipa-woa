## @file
#  Builds PipaRtcInfoDxe only (edk2-stable202405, GCC5, AARCH64).
#  Copyright (c) 2026 cag56
#  SPDX-License-Identifier: MIT
##
[Defines]
  PLATFORM_NAME           = PipaRtcPkg
  PLATFORM_GUID           = 6f1b6a2e-5b0e-4d1c-9a3e-2f7c1d9b8e41
  PLATFORM_VERSION        = 1.0
  DSC_SPECIFICATION       = 0x00010005
  OUTPUT_DIRECTORY        = Build/PipaRtcPkg
  SUPPORTED_ARCHITECTURES = AARCH64
  BUILD_TARGETS           = RELEASE|DEBUG
  SKUID_IDENTIFIER        = DEFAULT
  DEFINE PIPA_FAKE_RAW    = 0
  DEFINE PIPA_VREG_DRY    = 0
  DEFINE PIPA_PCIE_MAX_STEP = 3
  DEFINE PIPA_PCIE_VOTE_L16A = 0
  DEFINE PIPA_PCIE_BLOCKER = 0
  DEFINE PIPA_PCIE_PROBE_MIRROR = 0
  DEFINE PIPA_PCIE_SMMU_BYPASS = 0
  DEFINE PIPA_PCIE_HALT = 0
  DEFINE PIPA_PCIE_SMMU8_WIN = 0
  DEFINE PIPA_PCIE_BDF_WRITE = 0
  DEFINE PIPA_D3F_SSDT = 0
  DEFINE PIPA_D3F_OEMID = 0
  DEFINE PIPA_D3F_OSC0 = 0

[LibraryClasses]
  UefiDriverEntryPoint|MdePkg/Library/UefiDriverEntryPoint/UefiDriverEntryPoint.inf
  UefiBootServicesTableLib|MdePkg/Library/UefiBootServicesTableLib/UefiBootServicesTableLib.inf
  UefiRuntimeServicesTableLib|MdePkg/Library/UefiRuntimeServicesTableLib/UefiRuntimeServicesTableLib.inf
  UefiLib|MdePkg/Library/UefiLib/UefiLib.inf
  BaseLib|MdePkg/Library/BaseLib/BaseLib.inf
  BaseMemoryLib|MdePkg/Library/BaseMemoryLib/BaseMemoryLib.inf
  MemoryAllocationLib|MdePkg/Library/UefiMemoryAllocationLib/UefiMemoryAllocationLib.inf
  DebugLib|MdePkg/Library/BaseDebugLibNull/BaseDebugLibNull.inf
  PrintLib|MdePkg/Library/BasePrintLib/BasePrintLib.inf
  PcdLib|MdePkg/Library/BasePcdLibNull/BasePcdLibNull.inf
  DevicePathLib|MdePkg/Library/UefiDevicePathLib/UefiDevicePathLib.inf
  RegisterFilterLib|MdePkg/Library/RegisterFilterLibNull/RegisterFilterLibNull.inf
  DxeServicesTableLib|MdePkg/Library/DxeServicesTableLib/DxeServicesTableLib.inf

[LibraryClasses.AARCH64]
  NULL|ArmPkg/Library/CompilerIntrinsicsLib/CompilerIntrinsicsLib.inf

[Components.AARCH64]
  PipaRtcPkg/PipaRtcInfoDxe/PipaRtcInfoDxe.inf
  PipaRtcPkg/PipaRtcTimeDxe/PipaRtcTimeDxe.inf
  PipaRtcPkg/PipaProfileSelectDxe/PipaProfileSelectDxe.inf
  PipaRtcPkg/PipaVregDxe/PipaVregDxe.inf {
    <BuildOptions>
      GCC:*_*_AARCH64_CC_FLAGS = -DPIPA_VREG_DRY=$(PIPA_VREG_DRY)
  }
  PipaRtcPkg/PipaPcieDxe/PipaPcieDxe.inf {
    <BuildOptions>
      GCC:*_*_AARCH64_CC_FLAGS = -DPIPA_PCIE_MAX_STEP=$(PIPA_PCIE_MAX_STEP) -DPIPA_PCIE_VOTE_L16A=$(PIPA_PCIE_VOTE_L16A) -DPIPA_PCIE_BLOCKER=$(PIPA_PCIE_BLOCKER) -DPIPA_PCIE_PROBE_MIRROR=$(PIPA_PCIE_PROBE_MIRROR) -DPIPA_PCIE_SMMU_BYPASS=$(PIPA_PCIE_SMMU_BYPASS) -DPIPA_PCIE_HALT=$(PIPA_PCIE_HALT) -DPIPA_PCIE_SMMU8_WIN=$(PIPA_PCIE_SMMU8_WIN) -DPIPA_PCIE_BDF_WRITE=$(PIPA_PCIE_BDF_WRITE) -DPIPA_D3F_SSDT=$(PIPA_D3F_SSDT) -DPIPA_D3F_OEMID=$(PIPA_D3F_OEMID) -DPIPA_D3F_OSC0=$(PIPA_D3F_OSC0)
  }

[BuildOptions]
  # Ubuntu cross GCC enables -fstack-protector by default; edk2-stable202405 has no StackCheckLib.
!if $(PIPA_FAKE_RAW) != 0
  # QEMU test build only: PipaRtcTimeDxe uses a fixed raw counter instead of SPMI MMIO.
  GCC:*_*_AARCH64_CC_FLAGS    = -fno-stack-protector -DPIPA_RTC_FAKE_RAW=$(PIPA_FAKE_RAW)
!else
  GCC:*_*_AARCH64_CC_FLAGS    = -fno-stack-protector
!endif
  GCC:*_*_AARCH64_DLINK_FLAGS = -fno-stack-protector

[BuildOptions.common.EDKII.DXE_RUNTIME_DRIVER]
  # UEFI spec: AArch64 runtime images need 64 KiB section alignment.
  GCC:*_*_AARCH64_DLINK_FLAGS = -z common-page-size=0x10000 -fno-stack-protector
