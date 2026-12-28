/* pipa_watch.c - once a second while the driver is started: heat, errors of the GPU, a sign of life for the kit.
 * The GPU has no interrupt line in the first start and no frequency thread, so this thread is what notices that it is
 * too hot (85.0 C, or three looks in a row without a valid value), that it reported an error, or that its SMMU bank
 * faulted.  In each case the GPU is stopped for good (HwPipaKill -> HwRecover: normal stop order, no restart) and the
 * reason is on the disk; the kit's guard gives the panel back. */
#include "adreno740.h"

#define WATCH_TSENS0        0x0C263000ull       /* sensor 15: gpu-top  (sm8250.dtsi) */
#define WATCH_TSENS1        0x0C265000ull       /* sensor 8:  gpu-bottom */
#define WATCH_STATUS(n)     (0x00A0u + 4u * (n))
#define WATCH_TRIES         20u

static PKTHREAD g_WatchThread;
static KEVENT g_WatchStop;
static volatile UCHAR *g_WatchSensor[2];

/* The warmer of the two sensors of the GPU, 0.1 C; PIPA_NO_TEMP if either gives no valid value */
static int WatchTemp(VOID)
{
    static const ULONG sensor[2] = { 15u, 8u };
    int warmest = -10000;
    ULONG i, tries;

    for (i = 0; i < 2u; i++) {
        ULONG v;
        int t;

        if (g_WatchSensor[i] == NULL) {
            return PIPA_NO_TEMP;
        }
        v = READ_REGISTER_ULONG((volatile ULONG *)(g_WatchSensor[i] + WATCH_STATUS(sensor[i])));
        /* while a sensor stores a new value its VALID is 0 for a moment: read again, as Linux does */
        for (tries = 1; (v & (1u << 21)) == 0 && tries < WATCH_TRIES; tries++) {
            KeStallExecutionProcessor(1);
            v = READ_REGISTER_ULONG((volatile ULONG *)(g_WatchSensor[i] + WATCH_STATUS(sensor[i])));
        }
        t = PipaTempOf(v);
        if (t == PIPA_NO_TEMP) {
            return PIPA_NO_TEMP;
        }
        if (t > warmest) {
            warmest = t;
        }
    }
    return warmest;
}

/* ---- Parameters\LevelAsk ---- the kit asks for another line, this thread goes there one line a look (pipa_policy.h) */
static struct { BOOLEAN Deaf, Goes, Look; ULONG Last, Number, Goal, Steps; } g_Ask;

static VOID AskAnswer(PCWSTR Name, ULONG Number, ULONG Why)
{
    PipaMark(Name, Number << 8 | Why);
    LogPrint("pipa: watch: command %u for the GPU line: %s %u\n", Number,
             Why == PipaAskGoing ? "goes" : Why == PipaAskDone ? "done" : Name[5] == L'R' ? "REFUSED" : "GIVEN UP", Why);
}

/* The command is over.  Unless it reached its goal the GPU goes back to 305 MHz, and if that cannot be shown it is stopped. */
static VOID AskEnd(ULONG Why)
{
    g_Ask.Goes = g_Ask.Look = FALSE;
    if (Why != PipaAskDone && Why != PipaAskStopped) {
        ULONG how = HwPipaLevelStep(1u);

        if (how == PipaStepNoGpu) {
            Why = PipaAskStopped;
        } else if (how != PipaStepGood) {
            LogPrint("pipa: watch: the way back to 305 MHz failed (%u): the GPU is stopped (DeadWhy 11)\n", how);
            HwPipaKill(PipaDeadPower);
            Why = PipaAskStopped;
        }
    }
    AskAnswer(L"LevelAnswer", g_Ask.Number, Why);
}

/* 80.0 C in a start where a command has moved the line: the GPU may be above 525 MHz, so line 1 has to be proven, by the
 * answer of the GMU and by PLL0.  Two tries, then the GPU is stopped.  Nothing is sent when line 1 is proven already. */
static VOID AskWarm(VOID)
{
    ULONG how = HwPipaLevelStep(1u);

    if (how != PipaStepGood && how != PipaStepNoGpu) {
        how = HwPipaLevelStep(1u);
    }
    if (how != PipaStepGood && how != PipaStepNoGpu) {
        LogPrint("pipa: watch: WARM, and 305 MHz is not proven after two tries (%u): the GPU is stopped (DeadWhy 11)\n", how);
        HwPipaKill(PipaDeadPower);
    }
}

/* 0, or why there is no way up at this look */
static ULONG AskMay(int Temp, int State)
{
    return Temp == PIPA_NO_TEMP ? PipaAskNoTemp : Temp >= PIPA_COOL ? PipaAskHot : State != PipaShowPicture ? PipaAskNoPicture : 0u;
}

static ULONG AskTake(VOID)
{
    ULONG word = PipaParam(L"LevelAsk", 0u);

    if (word != 0u) {
        PipaMark(L"LevelAsk", 0u);
        if (PipaParam(L"LevelAsk", 1u) != 0u) {
            g_Ask.Deaf = TRUE;
            LogPrint("pipa: watch: LevelAsk cannot be put back to 0: no command for the GPU line in this start\n");
        }
    }
    return word;
}

/* At the end of each look, with what this look saw: the warmer sensor, the picture. */
static VOID AskLook(int Temp, int State)
{
    ULONG word = g_Ask.Deaf ? 0u : AskTake(), now, max, number, level, why;
    BOOLEAN lost, runs = HwReady() && !HwWedged();

    if (g_Ask.Goes && !runs) {
        AskEnd(PipaAskStopped);
    }
    HwPipaLevels(&now, &max, &lost);
    if (word != 0u) {
        why = PipaAskRead(word, g_Ask.Last, now, max, &number, &level);
        if (why == 0u) {
            g_Ask.Last = number;                /* used up, whatever comes of it */
            if (g_Ask.Deaf) {
                why = PipaAskDeaf;
            } else if (!runs) {
                why = PipaAskNoGpu;
            } else if (level != 1u) {
                why = g_Ask.Goes ? PipaAskBusy : lost ? PipaAskLost : AskMay(Temp, State);
                if (why == 0u && !HwPipaClockIs(now)) {
                    why = PipaAskNoClock;
                }
            }
        }
        if (why != 0u) {
            AskAnswer(L"LevelRefused", number, why);
        } else {
            g_Ask.Number = number;
            g_Ask.Goal = level;
            g_Ask.Goes = TRUE;
            g_Ask.Look = FALSE;
            AskAnswer(L"LevelAnswer", number, PipaAskGoing);
        }
    }
    if (!g_Ask.Goes) {
        return;
    }
    if (g_Ask.Goal == 1u) {                     /* down: at once, whatever the heat and the picture are */
        why = HwPipaLevelStep(1u);
        AskEnd(why == PipaStepGood ? PipaAskDone : PipaAskBackSilent);
        return;
    }
    why = AskMay(Temp, State);
    if (g_Ask.Look) {                           /* the look after a step: is all as it was? */
        if (Temp == PIPA_NO_TEMP || State != PipaShowPicture || !HwPipaClockIs(now)) {
            AskEnd(Temp == PIPA_NO_TEMP ? PipaAskBackNoTemp : State != PipaShowPicture ? PipaAskBackNoPicture : PipaAskBackClock);
            return;
        }
        if (now == g_Ask.Goal) {
            AskEnd(PipaAskDone);
            return;
        }
    }
    if (why != 0u) {                            /* on the way, and no further: not left on a line nobody asked for */
        AskEnd(why == PipaAskHot ? PipaAskBackHot : why == PipaAskNoTemp ? PipaAskBackNoTemp : PipaAskBackNoPicture);
        return;
    }
    LogPrint("pipa: watch: line %u -> %u at %d.%d C\n", now, now + 1u, Temp / 10, Temp % 10);
    why = HwPipaLevelStep(now + 1u);
    if (why != PipaStepGood) {
        AskEnd(why == PipaStepNoGpu ? PipaAskStopped : why == PipaStepSilent ? PipaAskBackSilent : PipaAskBackClock);
        return;
    }
    PipaMark(L"LevelSteps", ++g_Ask.Steps);
    g_Ask.Look = TRUE;
}

static KSTART_ROUTINE WatchThread;
static VOID WatchThread(PVOID Context)
{
    LARGE_INTEGER second;
    unsigned blind = 0;
    ULONG beat = 0, offBeat = 0, offs = 0, wasOff = 0;

    UNREFERENCED_PARAMETER(Context);
    second.QuadPart = -10000000LL;
    RtlZeroMemory(&g_Ask, sizeof(g_Ask));
    (VOID)AskTake();                            /* what was asked before the start is not a command */
    while (KeWaitForSingleObject(&g_WatchStop, Executive, KernelMode, FALSE, &second) == STATUS_TIMEOUT) {
        ULONG int0 = 0, fsr = 0, frames = 0, lit = 0, off = 0;
        int state;
        int temp = WatchTemp();
        int heat = PipaHeatJudge(temp, &blind);

        beat++;
        PipaMark(L"TempNow", (ULONG)temp);
        if (heat != PipaDeadNo && HwReady()) {
            if (heat == PipaDeadHot) {
                LogPrint("pipa: watch: TOO HOT: %d.%d C, limit %d.%d C: the GPU is stopped (DeadWhy 3)\n",
                         temp / 10, temp % 10, PIPA_HOT / 10, PIPA_HOT % 10);
            } else {
                LogPrint("pipa: watch: NO TEMPERATURE for %u looks in a row (sensor not valid): the GPU is stopped (DeadWhy 4)\n", blind);
            }
            HwPipaKill((ULONG)heat);
        }
        /* warm, not yet hot: one step down to 305 MHz, kept until somebody asks for more again (LevelAsk, below
         * PIPA_COOL only).  A command on its way ends in AskLook of this look: 80.0 is above PIPA_COOL. */
        if (heat == PipaDeadNo && temp != PIPA_NO_TEMP && temp >= PIPA_WARM && HwReady()) {
            if (HwPipaAsked()) {
                AskWarm();
            } else if (HwPipaStepDown()) {
                LogPrint("pipa: watch: WARM: %d.%d C, limit %d.%d C: the GPU runs on 305 MHz from now on\n",
                         temp / 10, temp % 10, PIPA_WARM / 10, PIPA_WARM % 10);
            }
        }
        if (HwPipaLook(&int0, &fsr)) {
            LogPrint("pipa: watch: GPU error, int0=%08x bank0 fsr=%08x: the GPU is stopped\n", int0, fsr);
            PipaMark(L"GpuFault", fsr != 0 ? fsr : int0);
            HwPipaKill(PipaDeadHang);
        }
        DispPipaShow(&frames, &lit, &off);
        state = PipaShowState(HwReady() && !HwWedged(), off != 0, lit);
        if (off != wasOff) {
            /* heat, errors and the answer check above go on while the screen is off: only "no picture" is excused */
            LogPrint("pipa: watch: screen %s by Windows (frames %u, lit %u)\n", off ? "OFF on purpose" : "ON again", frames, lit);
            if (off) {
                offs++;
                offBeat = 0;
            }
            HwPipaPollSlow(off != 0);
            wasOff = off;
        }
        if (off) {
            offBeat++;
        }
        PipaMark(L"ShowFrames", frames);
        PipaMark(L"ShowLit", lit);
        PipaMark(L"ShowOff", off);              /* 1: Windows has the screen off */
        PipaMark(L"ShowOffBeat", offBeat);      /* seconds of this off time; stands still when the screen is on */
        PipaMark(L"ShowOffs", offs);            /* how many times since the start */
        PipaMark(L"ShowState", (ULONG)state);   /* 0 black, 1 picture, 2 off on purpose (pipa_policy.h) */
        PipaMark(L"ShowOk", state == PipaShowPicture ? 1u : 0u);
        PipaMark(L"SyncFallback", TgSyncFallbacks());
        PipaMark(L"FlipLate", TgLateFlips());   /* window frames handed to dwm after 100 ms although not finished */
        PipaMark(L"ShowBeat", beat);
        AskLook(temp, state);
        if ((beat & 1u) == 0 || beat <= 20u) {
            LogFlush();                         /* the log is on the disk at least every 2 s */
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

VOID PipaWatchStart(VOID)
{
    PHYSICAL_ADDRESS pa;
    HANDLE thread = NULL;

    if (g_WatchThread != NULL) {
        return;
    }
    pa.QuadPart = (LONGLONG)WATCH_TSENS0;
    g_WatchSensor[0] = (volatile UCHAR *)PipaMap(pa, 0x1000u, PAGE_READONLY | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)WATCH_TSENS1;
    g_WatchSensor[1] = (volatile UCHAR *)PipaMap(pa, 0x1000u, PAGE_READONLY | PAGE_NOCACHE);
    KeInitializeEvent(&g_WatchStop, NotificationEvent, FALSE);
    if (NT_SUCCESS(PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, WatchThread, NULL))) {
        if (!NT_SUCCESS(ObReferenceObjectByHandle(thread, SYNCHRONIZE, *PsThreadType, KernelMode,
                                                  (PVOID *)&g_WatchThread, NULL))) {
            g_WatchThread = NULL;               /* it runs, but nobody can wait for it: stop it now */
            KeSetEvent(&g_WatchStop, IO_NO_INCREMENT, FALSE);
        }
        ZwClose(thread);
    }
}

/* One look for StartDevice, before the GPU is touched: PipaDeadNo, PipaDeadHot or PipaDeadBlind.  A sensor that gives
 * no valid value now would make the watch stop a healthy GPU three seconds later; better not to start it. */
ULONG PipaWatchTempCheck(VOID)
{
    int temp = WatchTemp();

    PipaMark(L"TempNow", (ULONG)temp);
    if (temp == PIPA_NO_TEMP) {
        LogPrint("pipa: watch: NO TEMPERATURE before the start (sensor not valid): no GPU start (DeadWhy 4)\n");
        return PipaDeadBlind;
    }
    if (temp >= PIPA_HOT) {
        LogPrint("pipa: watch: TOO HOT before the start: %d.%d C: no GPU start (DeadWhy 3)\n", temp / 10, temp % 10);
        return PipaDeadHot;
    }
    LogPrint("pipa: watch: %d.%d C before the start\n", temp / 10, temp % 10);
    return PipaDeadNo;
}

/* FALSE: there is no watch, so nothing would stop a hot GPU; the caller refuses the start */
BOOLEAN PipaWatchRuns(VOID)
{
    return g_WatchThread != NULL && g_WatchSensor[0] != NULL && g_WatchSensor[1] != NULL;
}

VOID PipaWatchStop(VOID)
{
    ULONG i;

    if (g_WatchThread != NULL) {
        KeSetEvent(&g_WatchStop, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(g_WatchThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_WatchThread);
        g_WatchThread = NULL;
    }
    for (i = 0; i < 2u; i++) {
        if (g_WatchSensor[i] != NULL) {
            MmUnmapIoSpace((PVOID)g_WatchSensor[i], 0x1000u);
            g_WatchSensor[i] = NULL;
        }
    }
}
