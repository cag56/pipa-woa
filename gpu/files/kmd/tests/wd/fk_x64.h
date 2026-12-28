/* fk_x64.h - WD_ARCH=x64 only, before every source of the test program (run_wd.py puts it there).  The x64 headers of the WDK
 * have a few inline functions that read registers of the processor (CR8 for the IRQL, GS for the current thread); here they
 * get other names while the headers are read, and the names the driver uses go to the test kernel (fk_kernel.c).
 * See the list of stand-ins in fk_shim.h. */
#pragma once
#if defined(_M_AMD64)
#define __readcr8 FkCr8Read
#define __writecr8 FkCr8Write
#define KeGetCurrentThread FkWdkCurrentThread
#include <ntifs.h>
#undef __readcr8
#undef __writecr8
#undef KeGetCurrentThread
PKTHREAD KeGetCurrentThread(VOID);
#define __dmb(x) ((void)0)
#define __dsb(x) ((void)0)
#define _ARM64_BARRIER_SY 0xF
#endif
