vendor/unixnu -- third-party sources used by pipagpuprobe (pipa GPU probe 1a). Downloaded data: not trusted, no
upstream scripts are run; only the C files below are compiled (host tests; GpuPowerBoard.h also in the KMDF build).

pipa/        from github.com/xVanTuring/UniXNU-pipa, package/, commit cdb3d62771e31d48d832853ee0c90964346d78da
             (2026-10-26), LICENSE = that repo's LICENSE (BSD-2-Clause-Patent, "UniXNU contributors").
             GpuPowerBoard.h, GpuPowerBoardTests.c, A650Gmu.c, A650Gmu.h, A650GmuTests.c
AdrenoFirmware/  from github.com/UniXNU/AdrenoFirmware, commit 20ad3d7aca14bd46aecab6335c780f5413fa054b (2026-10-25),
             LICENSE = that repo's LICENSE (BSD-2-Clause-Patent, "ArmVirtPlatform contributors").
             AdrenoFirmware.[ch], AdrenoHfi.[ch], AdrenoHfiStartup.[ch], AdrenoHfiVotes.[ch]

Modified by pipa (2026-12-02, review Z3), marked "modified by pipa" in the files:
  pipa/A650Gmu.h       A650_GMU_CORE_BYTES 0x30000 -> 0x26000 (the GMU window must end where GPUCC 0x3D90000 starts;
                       the farthest core register A650Gmu.c uses is dword 0x9311 = byte 0x24C44).
  pipa/A650GmuTests.c  the peer bounds the core window by 0x26000, records the farthest core byte touched
                       (0x24c44 with the synthetic image and with a650_gmu.bin), and checks that 0x30000 is refused.
All other files are byte-identical to the downloads. SPDX lines are kept.
