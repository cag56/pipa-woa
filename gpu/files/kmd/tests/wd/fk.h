/* fk.h - a Windows kernel for one test process: one processor, threads that change only where they wait, a clock that only moves when
 * somebody waits, stalls, reads a register or asks for the time.  The same test always takes the same way. */
#pragma once

ULONGLONG FkNow(VOID);                                  /* 100 ns since the boot */
ULONGLONG FkRead(const volatile VOID *Va, ULONG Bytes);
VOID FkWrite(volatile VOID *Va, ULONGLONG Value, ULONG Bytes);

/* ---- for the tests ---- */
DECLSPEC_NORETURN VOID FkFail(PCSTR File, int Line, PCSTR Fmt, ...);
VOID FkPrint(PCSTR Fmt, ...);
#define FAIL(...) FkFail(__FILE__, __LINE__, __VA_ARGS__)
#define CHECK(...) do { if (!(__VA_ARGS__)) FAIL("%s", #__VA_ARGS__); } while (0)

VOID FkBoot(VOID);                                      /* main calls it first */
VOID FkSleep(ULONG Ms);                                 /* the test waits, the driver goes on */
VOID FkYield(VOID);                                     /* the others run, the clock may stand still */
typedef VOID FK_THREAD(PVOID);
PVOID FkThread(PCSTR Name, FK_THREAD *Start, PVOID Context);    /* a thread of the test */
BOOLEAN FkThreadDone(PVOID Thread);
BOOLEAN FkThreadBlocked(PVOID Thread);                  /* it waits and nothing that has happened so far wakes it */
VOID FkPause(VOID);                                      /* YieldProcessor */
extern PCWSTR g_FkRegStuck;                             /* a value of the registry that nobody can write any more */
extern BOOLEAN g_FkVerbose; BOOLEAN FkLogHas(PCSTR Text);
PCSTR FkMe(VOID);                                       /* the name of this thread */

/* registry, one flat table "path|name"; numbers and text */
VOID FkRegSet(PCWSTR Path, PCWSTR Name, ULONG Value);
VOID FkRegText(PCWSTR Path, PCWSTR Name, PCWSTR Text);
VOID FkRegKey(PCWSTR Path);
ULONG FkRegGet(PCWSTR Path, PCWSTR Name, ULONG Default);
VOID FkFilePut(PCWSTR Path, const VOID *Data, ULONG Bytes);

/* memory */
PVOID FkPaToVa(ULONGLONG Pa);                           /* NULL: no memory of Windows there */
extern ULONG g_FkContiguous;                            /* contiguous blocks still held */
extern PVOID g_FkLastMapped; extern ULONG g_FkMapCount, g_FkUnmapCount;     /* MmMapLockedPagesSpecifyCache */

/* faults put in by a test */
extern BOOLEAN g_FkSyncFails;                           /* DxgkCbSynchronizeExecution answers with an error */
extern VOID (*g_FkReadHook)(ULONGLONG Pa);              /* before a register is read, on the thread that reads */
extern VOID (*g_FkStallHook)(VOID);                     /* after a stall at PASSIVE_LEVEL: on the tablet other processors work in that time */
extern VOID (*g_FkWaitHook)(VOID);                      /* before a thread waits for an object, on that thread */
VOID FkFresh(VOID);                                     /* after an unload: the data of the driver as a new load finds it.  Registry, files, permanent objects stay */
extern BOOLEAN g_FkQuiet;
extern ULONG g_FkLate;                                  /* every one-shot timer fires this much too late, 100 ns */
VOID FkConsole(ULONG State);                            /* Windows tells GUID_CONSOLE_DISPLAY_STATE: 0 off, 1 on, 2 dim */
ULONG FkTimersLeft(VOID); /* that exist and have a callback */ ULONG FkTimers(ULONGLONG Period);                       /* timers that are set now with this period, 100 ns */
VOID FkFirmware(VOID);                                  /* wd_pipa.c: three made-up firmware files, with their sums in the table */

extern ULONG g_FkStageFails;                            /* the registry refuses this value of Stage; 0: none */
/* ---- the hardware, fk_hw.c ---- */
enum { HmGood, HmBusClientsStand, HmBusAllStands, HmCxStays, HmNoSign, HmGxStays, HmCxBusy, HmRscAwake, HmGmuNotIdle, HmCxBack };
VOID HmCpGoes(VOID);                                    /* a GPU that hangs goes on, and does what was asked of it */
extern ULONG g_HmFault; extern VOID (*g_HmNewWrite)(ULONGLONG Pa, ULONG Value);     /* before each write that only the stop with power off does */
typedef struct { ULONGLONG Pa, Value, Time; ULONG Bytes; PCSTR Thread; } FK_WRITE;
extern FK_WRITE g_FkWrites[]; extern ULONG g_FkWriteCount;
typedef struct { ULONGLONG Regs[8]; ULONG WritesBefore; } FK_SMC;
extern FK_SMC g_FkSmc[]; extern ULONG g_FkSmcCount;
typedef struct { ULONG Id, Words, Word[160]; } FK_HFI;
extern FK_HFI g_FkHfi[]; extern ULONG g_FkHfiCount;

VOID HmBoot(VOID);
PVOID HmMemory(ULONGLONG Pa, SIZE_T Size);              /* a mapping that is real memory (cmd-db, zap, framebuffer), else NULL */
BOOLEAN HmKnown(ULONGLONG Pa, SIZE_T Size); BOOLEAN HmIntfClean(VOID);
ULONGLONG HmRead(ULONGLONG Pa, ULONG Bytes);
VOID HmWrite(ULONGLONG Pa, ULONGLONG Value, ULONG Bytes);
VOID HmTick(VOID);                                      /* time went on */
ULONG HmPeek(ULONGLONG Pa); VOID HmPoke(ULONGLONG Pa, ULONG Value);     /* by the test, not recorded */
extern BOOLEAN g_HmCpHangs;                             /* the CP takes nothing from the ring any more */
extern ULONG g_HmTemp[2];                               /* what the two sensors of the GPU show: status words */
extern ULONGLONG g_HmStuckFrom, g_HmStuckTo; extern ULONG g_HmStuckValue;   /* registers from..to-1 all read as this value; 0..0: none */
extern ULONG g_HmFences;                                /* fences written by the CP */
extern BOOLEAN g_HmSecure;                              /* the GPU is still in secure mode */
extern ULONG g_HmSmcNo;                                 /* this call of the start (1..) gets an error from TrustZone; 0: none */
/* the GMU: it takes the table of lines (message 4) and refuses, by stopping the test, a vote (30) for a line it was not told or above g_HmLineTop */
extern ULONG g_HmLineTop, g_HmLines, g_HmLine;          /* the highest line this test allows (1 if it says nothing); lines in the table, off counted; the line voted last */
enum { GmuGood, GmuSilent, GmuForeign, GmuForeignOnly, GmuError, GmuErrorAck, GmuNo, GmuStale, GmuFlood, GmuShort, GmuForeignLong };
extern ULONG g_HmGmu, g_HmGmuFrom;                      /* what it does wrong, from this message of the start on (0..) */
extern ULONG g_HmGmuCount;                              /* so many of them only; 0: all from there on */
extern ULONG g_HmPllTimes, g_HmPllKhz, g_HmPllFrom, g_HmPllCount;       /* PLL0 runs at 1 or 2 times the clock; from this message on, so many times (0: always), it shows g_HmPllKhz, whatever the vote (0: it is right) */
extern ULONG g_HmGmuDelayUs;                            /* it answers those messages only after this time */
extern BOOLEAN g_HmGmuBusy;                             /* such a message waits for its answer */
extern ULONG g_HmWrites38;                              /* writes of the interrupt mask, all of 0 (another value stops the test) */

/* ---- dxgkrnl, fk_dxgk.c ---- */
extern DRIVER_INITIALIZATION_DATA g_FkDdi; extern ULONG g_FkInits;     /* what the driver gave to DxgkInitialize, and how often */
extern DXGKRNL_INTERFACE g_FkDxgk;
extern DXGK_DISPLAY_INFORMATION g_FkPost;               /* what AcquirePostDisplayOwnership hands over */
extern ULONG g_FkVsyncs, g_FkCompleted, g_FkPinnedHz;   /* interrupts told to dxgkrnl; the rate of the VidPn, 0 = no mode pinned */
extern ULONG g_FkRates[32]; extern ULONG g_FkRateCount; /* every rate the driver offers */
extern const DXGK_MONITORSOURCEMODESET_INTERFACE g_FkMonitor;
