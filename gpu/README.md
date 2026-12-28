# gpu: Adreno 650 driver for the Xiaomi Pad 6

A WDDM kernel driver, a D3D11 library (DXVK) and a Vulkan library (Mesa Turnip) for Windows 11 ARM64.
**License: AGPL-3.0-or-later** ([LICENSE](LICENSE)) for everything in this folder; parts inside the base keep their own licenses.

The complete source is **a public base + our patches + our files**. The base is not in this repository because it carries files marked
as ports of Linux code (GPL-2.0-only), and their license is a question for the authors of the base, not for us.

| Folder | What | Author |
|---|---|---|
| `patches/nishant713/` | ten patches that bring the base to this tablet | nishant713, [woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2) `gpu/a650/kmd-patches`, AGPL-3.0-or-later |
| `patches/pipa/` | our changes to files of the base, 24 to 26 Dec 2026 | cag56; imports are named below |
| `files/` | files we added: start gate, write policy, watchdog, tests, patches for DXVK and Mesa | cag56; `kmd/tests/test_disp_rotation_hold.py` is from SharkyWoA |
| `pipa0650.asl` | the ACPI device the driver binds to | cag56 |
| `fetch-source.sh`, `build/` | get and build the source | cag56 |

Taken over from SharkyWoA (AGPL-3.0-or-later) inside our patches: pull requests 58, 59, 60 and 61 of
[Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD) and 14 of
[Adreno740-D3D11-DXVK](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK).

## Where the base comes from

[JopangJovan/windows_oem_xiaomi_umi](https://github.com/JopangJovan/windows_oem_xiaomi_umi), folder `Source/GPU`, commit
`7217db8d294a369e29b9e1b5b25f6300495b31dd`. It is a port of SharkyWoA's Adreno 740 driver to the SM8250.
`kmd/src/dp.c`, `dp.h`, `dp_hw_core.c` and `dp_hw_core.h` (DisplayPort output) are the files marked as ports; other files name Linux as
the source of register values. None of our patches touches the four files. The kernel driver is still compiled with them, but this
tablet has no working monitor output. If you want to pass on a **built** driver, settle that question first.

Firmware (`a650_gmu.bin`, `a650_sqe.fw`, `a650_zap.elf`) belongs to Qualcomm and Xiaomi. It is not here; the driver needs the files of your
own device and checks their sha256.

## Get and build the source

Windows x64, Git Bash. Nothing is installed or signed.

```bash
bash gpu/fetch-source.sh work                       # work/src; stops at the first difference
python gpu/build/toolchain.py tools                 # LLVM 18.1.8, WDK and SDK 10.0.26100.6584, fixed sha256
bash gpu/build/build-kernel.sh work/src tools out-kernel
export LLVM_MINGW=... WDK_INC=...                   # see below
bash gpu/build/build-libraries.sh d3d11  work/src out-d3d11
bash gpu/build/build-libraries.sh vulkan work/src out-vulkan
```

Tools for the two libraries (put them in place yourself):

| Tool | Version | sha256 of the archive |
|---|---|---|
| llvm-mingw | 20261104, ucrt, x86_64 | `552191b5754c49a5a20723276a6fc56541ea1922c4c50b7b669022333fc1b40f` |
| win_flex_bison (rename `win_flex.exe` to `flex.exe`) | 2.5.25 | `8d324b62be33604b2c45ad1dd34ab93d722534448f55a16ca7292de32b6ac135` |
| glslang | 16.6.0, windows-x86_64-release | `82bf434e69b9bb4829de7e2b4bc2c5e7a7861e53d66cf75e5cc70f5f694a8d9b` |
| meson, ninja, mako, pyyaml, packaging | 1.12.1, 1.13.2, 1.4.3, 6.0.5, 26.4 | from PyPI |
| Windows SDK headers `um`, `shared`, `km` | 10.0.26100.6584 | `microsoft.windows.sdk.cpp` and `microsoft.windows.wdk.arm64` from nuget.org |

| Base of a library | Commit |
|---|---|
| [anonymix007/dxvk](https://github.com/anonymix007/dxvk) (zlib license) | `086cea5b0008506d2c0779722f088998b0f00982` |
| [Mesa](https://gitlab.freedesktop.org/mesa/mesa) (mostly MIT) | `3b45ed48e81f5237e66199add1d4aaa25150e270` |

The submodules of DXVK are pinned in `build/build-libraries.sh`.

## What was proven, 28 Dec 2026

- **Source.** `fetch-source.sh`, run from a clean clone of this repository, takes the base from its public address and gives exactly the
  tree the driver of 28 Dec 2026 was built from. Compared: the git tree hashes, for the kernel driver (`d445142e...`), for the D3D11
  library, for the Vulkan library and for the shared patches. The script stops on any difference.
- **Kernel driver.** `build-kernel.sh` on that source gives `Adreno650.sys` with sha256 `57562aad...`. It is byte for byte the driver file
  that ran on the tablet on 28 Dec 2026, apart from the test signature and the checksum field that signing changes. The INF is equal too.
- **Host tests.** The 19 host tests of the kernel driver pass on that source.
- **Libraries.** Built from that source, both libraries are byte for byte the files that ran on 28 Dec 2026: D3D11 has sha256
  `b5610e2c...`, Vulkan `2f54ab62...`. D3D11 came out of `build-libraries.sh` in one go. The Vulkan build broke off once, when build
  programs crashed on the build computer. It was continued by hand in the same folder, with the same steps and 3 jobs instead of 6; one
  uninterrupted run of the script has not been shown for it. If yours breaks off, start in an empty folder with fewer jobs (last argument).
- **Not checked.** The builds used compilers that were already on the build computer; a fresh download with `toolchain.py` was not repeated.

## State

It ran on one tablet on 28 Dec 2026 for 73 minutes: 20 501 frames, no hang, with the desktop, Edge and an x64 test program, at up to
670 MHz. It is **started by hand** and is not a daily driver yet. A stop of the GPU holds until the next power on.

Risks: a wrong register or voltage can hang the tablet until a forced power off. The limits in `files/kmd/src/pipa_policy.h`
(which registers may be written, highest clock and voltage level, back to 305 MHz at 80 °C, stop at 85 °C) are there for this tablet;
do not raise them. Every clock above 525 MHz has to be asked for while the driver runs.

Host tests: `python work/src/kmd/tests/run_host.py` (needs clang; on Windows `CC=x86_64-w64-mingw32-clang` of llvm-mingw).
