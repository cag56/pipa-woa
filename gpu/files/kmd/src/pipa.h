/* pipa.h - the one gate between this driver and pipa: permission, markers, addresses, TrustZone calls, firmware.
 * Everything is refused until PipaLoadGuard() has put Start = 4 and Armed = 0 on the disk. */
#pragma once
#include "pipa_policy.h"

/* load and way back */
BOOLEAN PipaLoadGuard(PUNICODE_STRING RegistryPath);    /* first line of DriverEntry; FALSE: go away */
VOID    PipaStartInMemory(VOID);                        /* last line of DriverEntry: dxgkrnl wants Start = 3 to be seen */
BOOLEAN PipaStartOffAgain(VOID);                        /* first line of AddDevice: Start = 4 on the disk */
BOOLEAN PipaGpuClaim(VOID);                             /* before the first access of the GPU; once per power on */

/* markers in Parameters */
BOOLEAN PipaStage(ULONG Stage);                         /* on the disk before the part; FALSE: do not do the part */
BOOLEAN PipaPowerOffAllowed(VOID);                      /* Parameters\PowerOff of this load, and the GPU is not dead.  PASSIVE_LEVEL */
VOID    PipaMark(PCWSTR Name, ULONG Value);
ULONG   PipaParam(PCWSTR Name, ULONG Default);
VOID    PipaGpuDied(ULONG Why);                         /* PASSIVE_LEVEL; GpuState = 3 and the first DeadWhy, on the disk */
ULONG   PipaDeadWhy(VOID);
BOOLEAN PipaDead(VOID);                                 /* PASSIVE_LEVEL; TRUE: no GPU start until the power off */

/* hardware */
PVOID   PipaMap(PHYSICAL_ADDRESS Pa, SIZE_T Size, ULONG Protect);
PVOID   PipaMapGcc(VOID);                               /* hw.c only, after the claim; PipaMap refuses GCC */
BOOLEAN PipaSmc(ULONGLONG Regs[8]);                     /* FALSE: refused, not called */
BOOLEAN PipaMayHaveAperture(VOID);
BOOLEAN PipaReadFirmware(ULONG Which, PUCHAR Buffer, ULONG Capacity, PULONG Length);

/* pipa_watch.c: once a second heat, picture, faults */
VOID    PipaWatchStart(VOID);
VOID    PipaWatchStop(VOID);
BOOLEAN PipaWatchRuns(VOID);
ULONG   PipaWatchTempCheck(VOID);                       /* before the GPU start: PipaDeadNo, PipaDeadHot, PipaDeadBlind */
VOID    PipaStarted(NTSTATUS Status);                   /* end of StartDevice: StartStatus, and stage 0x70 if good */
