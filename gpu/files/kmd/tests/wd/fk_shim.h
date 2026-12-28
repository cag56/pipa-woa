/* fk_shim.h - put before every source of the driver (/FI): the real WDK headers first, then the few inline functions of them that touch
 * hardware or the shared page of the kernel go to fk_kernel.c instead.  Everything else of the kernel is an ordinary import. */
#pragma once
/* ---- WD_ARCH=x64: the same sources as a program for a laptop.  Every stand-in for something that exists only on ARM64 is
 * named here and in run_wd.py X64_STANDINS; a green x64 run says that the LOGIC of the driver is right, not its ARM64 code:
 *  1. __dmb / __dsb (memory barriers, hw.c DmbSy/DsbSy, disp.c, dp.c): nothing.  The test kernel has one processor and no cache.
 *  2. the three assembly blocks of disp.c ("dsb sy" twice, the 128-byte copy loop of CopyRowBurst64): plain C (run_wd.py).
 *  3. eng_blt_fast.h: its own C path instead of the NEON one (the driver chooses by __aarch64__).
 *  4. KeGetCurrentIrql / KeRaiseIrql of the x64 headers read CR8: sent to the test kernel's IRQL (FkCr8Read, FkCr8Write).
 *  5. smc_arm64.S is not in either program: TrustZone is fk_hw.c A740SmcCall.
 *  6. size of long, structure layout and calling convention are those of x64 Windows, the same LLP64 as ARM64 Windows;
 *     alignment faults, the order of bytes in registers and the real compiler output for ARM64 are not looked at. */
#include "fk_x64.h"
#include <ntifs.h>
#ifdef FK_LOG
#include <stdarg.h>
int __cdecl FkVsnprintf(PCHAR, SIZE_T, PCSTR, va_list);
#define _vsnprintf FkVsnprintf
#endif
#include <ntstrsafe.h>
#include <dispmprt.h>
#include <d3dkmddi.h>
#include <intrin.h>
#include "fk.h"
#ifdef FK_DRIVER                         /* the data of the driver in sections of its own, for FkFresh */
#pragma data_seg(".drvd")
#pragma bss_seg(".drvb")
#endif
#undef KeQueryInterruptTime
#define KeQueryInterruptTime() FkNow()
#define READ_REGISTER_UCHAR(p) ((UCHAR)FkRead((const volatile VOID *)(p), 1))
#define READ_REGISTER_USHORT(p) ((USHORT)FkRead((const volatile VOID *)(p), 2))
#define READ_REGISTER_ULONG(p) ((ULONG)FkRead((const volatile VOID *)(p), 4))
#define READ_REGISTER_ULONG64(p) FkRead((const volatile VOID *)(p), 8)
#define WRITE_REGISTER_UCHAR(p, v) FkWrite((volatile VOID *)(p), (v), 1)
#define WRITE_REGISTER_USHORT(p, v) FkWrite((volatile VOID *)(p), (v), 2)
#define WRITE_REGISTER_ULONG(p, v) FkWrite((volatile VOID *)(p), (v), 4)
#define WRITE_REGISTER_ULONG64(p, v) FkWrite((volatile VOID *)(p), (v), 8)
#undef YieldProcessor
#define YieldProcessor() FkPause()
