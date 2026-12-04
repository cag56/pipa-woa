/******************************Module*Header*******************************\
* Module Name: pipa_vsync.cxx
*
* pipadod: VSync emulation for a display-only driver (stage >= 2) and present statistics.
*
* dxgkrnl enables/disables VSync reporting through DxgkDdiControlInterrupt(DXGK_INTERRUPT_DISPLAYONLY_VSYNC).
* While enabled and a mode with a known refresh is committed, a periodic high-resolution EX_TIMER
* (ExAllocateTimer + EX_TIMER_HIGH_RESOLUTION) fires at 60 or 120 Hz; its DISPATCH_LEVEL callback reports
* DXGK_INTERRUPT_DISPLAYONLY_VSYNC through DxgkCbSynchronizeExecution -> DxgkCbNotifyInterrupt + DxgkCbQueueDpc
* (the same path the stock sample uses for PRESENT_PROGRESS), dxgkrnl then calls DxgkDdiDpcRoutine
* -> DxgkCbNotifyDpc. No hardware is touched. The timer is not phase-locked to the panel scan-out
* (MDSS keeps scanning at 120 Hz from the UEFI setup); see research/pipadod-20261201.md for the MDSS plan.
*
* Fork of microsoft/Windows-driver-samples video/KMDOD (MS-PL, see LICENSE-MS-PL.txt).
\**************************************************************************/

#include "bdd.hxx"

//
// Non-paged: timer callback (DISPATCH_LEVEL)
//
#pragma code_seg(push)
#pragma code_seg()

static EXT_CALLBACK PipaVsyncTimerCallback;

static VOID PipaVsyncTimerCallback(_In_ PEX_TIMER Timer, _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Timer);

    if (Context != NULL)
    {
        reinterpret_cast<BASIC_DISPLAY_DRIVER*>(Context)->VsyncTick();
    }
}

VOID BASIC_DISPLAY_DRIVER::VsyncTick(VOID)
{
    if (!m_VsyncRunning)
    {
        return;
    }

    ULONG64 Qpc;
    LONG64 Now = (LONG64)KeQueryInterruptTimePrecise(&Qpc);
    LONG64 Last = InterlockedExchange64(&m_LastVsync, Now);
    LONGLONG Period = m_VsyncPeriod;

    if ((Last != 0) && (Period > 0) && ((Now - Last) > (Period + Period / 2)))
    {
        InterlockedIncrement(&m_Stats.VsyncLate);
        LONGLONG Lost = (Now - Last + Period / 2) / Period - 1;
        if (Lost > 0)
        {
            InterlockedAdd(&m_Stats.VsyncMissed, (LONG)((Lost > 1000) ? 1000 : Lost));
        }
    }

    InterlockedIncrement(&m_Stats.VsyncCount);

    // One child, ChildUid 0 = VidPn target 0 (MAX_CHILDREN == 1).
    PipaNotifyVsync(&m_DxgkInterface, 0);
}

#pragma code_seg(pop)

#pragma code_seg("PAGE")

// Arm, re-arm or disarm the VSync timer for the current state. PASSIVE_LEVEL.
VOID BASIC_DISPLAY_DRIVER::VsyncUpdate(VOID)
{
    PAGED_CODE();

    BOOLEAN Want = (g_PipaCfg.Stage >= 2) && (g_PipaCfg.VSyncTimer != 0) && m_VsyncWanted && (m_TargetHz != 0) &&
                   m_Flags.DriverStarted && m_CurrentModes[0].Flags.FrameBufferIsActive;
    LONGLONG Period = Want ? ((10000000LL + m_TargetHz / 2) / m_TargetHz) : 0;   // 100 ns units

    ExAcquireFastMutex(&m_VsyncLock);

    if ((m_pVsyncTimer == NULL) && Want)
    {
        m_pVsyncTimer = ExAllocateTimer(PipaVsyncTimerCallback, this, EX_TIMER_HIGH_RESOLUTION);
    }

    if (m_pVsyncTimer != NULL)
    {
        if (m_VsyncRunning && (!Want || (Period != m_VsyncPeriod)))
        {
            InterlockedExchange(&m_VsyncRunning, 0);
            ExCancelTimer(m_pVsyncTimer, NULL);
        }

        if (Want && !m_VsyncRunning)
        {
            m_VsyncPeriod = Period;
            InterlockedExchange64(&m_LastVsync, 0);
            InterlockedExchange(&m_VsyncRunning, 1);
            ExSetTimer(m_pVsyncTimer, -Period, Period, NULL);
        }
    }

    ExReleaseFastMutex(&m_VsyncLock);
}

// Stop and free the timer; waits for a running callback. PASSIVE_LEVEL (StopDevice, destructor).
VOID BASIC_DISPLAY_DRIVER::VsyncTeardown(VOID)
{
    PAGED_CODE();

    ExAcquireFastMutex(&m_VsyncLock);
    PEX_TIMER pTimer = m_pVsyncTimer;
    m_pVsyncTimer = NULL;
    InterlockedExchange(&m_VsyncRunning, 0);
    ExReleaseFastMutex(&m_VsyncLock);

    if (pTimer != NULL)
    {
        ExDeleteTimer(pTimer, TRUE, TRUE, NULL);
    }
    m_VsyncWanted = FALSE;
}

NTSTATUS BASIC_DISPLAY_DRIVER::ControlInterrupt(_In_ DXGK_INTERRUPT_TYPE InterruptType, _In_ BOOLEAN EnableInterrupt)
{
    PAGED_CODE();

    if (InterruptType != DXGK_INTERRUPT_DISPLAYONLY_VSYNC)
    {
        return STATUS_NOT_IMPLEMENTED;
    }

    InterlockedIncrement(&m_Stats.VsyncToggles);
    m_VsyncWanted = EnableInterrupt;
    VsyncUpdate();
    StatsMaybeFlush(FALSE);
    return STATUS_SUCCESS;
}

// Scan line estimated from the timer phase: a tick = start of vertical blank (242 lines), then 2880 active lines.
NTSTATUS BASIC_DISPLAY_DRIVER::GetScanLine(_Inout_ DXGKARG_GETSCANLINE* pGetScanLine)
{
    PAGED_CODE();

    pGetScanLine->InVerticalBlank = FALSE;
    pGetScanLine->ScanLine = 0;

    LONGLONG Period = m_VsyncPeriod;
    LONG64 Last = m_LastVsync;
    if (!m_VsyncRunning || (Period <= 0) || (Last == 0))
    {
        return STATUS_SUCCESS;
    }

    ULONG64 Qpc;
    LONG64 Now = (LONG64)KeQueryInterruptTimePrecise(&Qpc);
    LONGLONG Phase = (Now > Last) ? ((Now - Last) % Period) : 0;
    UINT Line = (UINT)((Phase * PIPA_VTOTAL) / Period);
    UINT Blank = PIPA_VTOTAL - PIPA_PANEL_H;

    if (Line < Blank)
    {
        pGetScanLine->InVerticalBlank = TRUE;
        pGetScanLine->ScanLine = PIPA_PANEL_H + Line;
    }
    else
    {
        pGetScanLine->ScanLine = Line - Blank;
    }
    return STATUS_SUCCESS;
}

VOID BASIC_DISPLAY_DRIVER::StatsPresentDone(ULONG Microseconds)
{
    PAGED_CODE();

    LONG Us = (Microseconds > 0x7FFFFFFFu) ? 0x7FFFFFFF : (LONG)Microseconds;
    InterlockedIncrement(&m_Stats.PresentCount);
    InterlockedIncrement(&m_Stats.WinPresents);
    InterlockedAdd(&m_Stats.WinUsSum, Us);
    for (LONG Old = m_Stats.WinUsMax; Us > Old; Old = m_Stats.WinUsMax)
    {
        if (InterlockedCompareExchange(&m_Stats.WinUsMax, Us, Old) == Old)
        {
            break;
        }
    }

    ULONG PeriodUs = (m_TargetHz != 0) ? (1000000u / m_TargetHz) : 16667u;
    if (Microseconds > PeriodUs)
    {
        InterlockedIncrement(&m_Stats.PresentOverrun);
    }

    StatsMaybeFlush(FALSE);
}

// Write the counters to Parameters every StatsSec seconds (or now when Force). PASSIVE_LEVEL.
// One flusher at a time (Flushing); presents on other threads keep counting with Interlocked ops meanwhile.
VOID BASIC_DISPLAY_DRIVER::StatsMaybeFlush(BOOLEAN Force)
{
    PAGED_CODE();

    if (InterlockedCompareExchange(&m_Stats.Flushing, 1, 0) != 0)
    {
        return;
    }
    StatsFlushLocked(Force);
    InterlockedExchange(&m_Stats.Flushing, 0);
}

VOID BASIC_DISPLAY_DRIVER::StatsFlushLocked(BOOLEAN Force)
{
    PAGED_CODE();

    LONGLONG Now = KeQueryPerformanceCounter(NULL).QuadPart;
    if ((m_Stats.WinStartQpc == 0) || (m_QpcFreq.QuadPart == 0))
    {
        m_Stats.WinStartQpc = Now;
        m_StatsLastFlushQpc = Now;
        if (m_QpcFreq.QuadPart == 0)
        {
            KeQueryPerformanceCounter(&m_QpcFreq);
        }
        return;
    }

    if (!Force && ((Now - m_StatsLastFlushQpc) < ((LONGLONG)g_PipaCfg.StatsSec * m_QpcFreq.QuadPart)))
    {
        return;
    }

    LONGLONG Window = Now - m_Stats.WinStartQpc;
    LONG WinPresents = InterlockedExchange(&m_Stats.WinPresents, 0);
    LONG WinUsSum = InterlockedExchange(&m_Stats.WinUsSum, 0);
    LONG WinUsMax = InterlockedExchange(&m_Stats.WinUsMax, 0);
    ULONG FpsX10 = (Window > 0) ? (ULONG)(((LONGLONG)WinPresents * 10 * m_QpcFreq.QuadPart) / Window) : 0;
    ULONG UsAvg = (WinPresents > 0) ? (ULONG)(WinUsSum / WinPresents) : 0;

    static const PCWSTR Names[] = {
        L"PresentCount", L"PresentSkipped", L"PresentOverrun", L"FpsX10", L"PresentUsAvg", L"PresentUsMax",
        L"VsyncCount", L"VsyncLate", L"VsyncMissed", L"VsyncToggles", L"VsyncHz",
    };
    ULONG Values[ARRAYSIZE(Names)] = {
        (ULONG)m_Stats.PresentCount, (ULONG)m_Stats.PresentSkipped, (ULONG)m_Stats.PresentOverrun, FpsX10, UsAvg,
        (ULONG)WinUsMax, (ULONG)m_Stats.VsyncCount, (ULONG)m_Stats.VsyncLate, (ULONG)m_Stats.VsyncMissed,
        (ULONG)m_Stats.VsyncToggles, m_VsyncRunning ? m_TargetHz : 0,
    };
    PipaRegDwords(Names, Values, ARRAYSIZE(Names));

    m_Stats.WinStartQpc = Now;
    m_StatsLastFlushQpc = Now;
}
