/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* pipa_sns_switch.h -- main switch of pipa-sensors, read at every PrepareHardware (no reinstall needed).
 * Services\PipaSensors\Parameters\SensorsEnable: exactly 1 = run; missing, 0 or anything else = OFF (like PenEnable of pipaprobe).
 * The INF writes 1 with NOCLOBBER, so a 0 set by hand or offline by the stage script survives a reinstall.
 * Old switches still win: Parameters\Disable != 0, or the file %SystemRoot%\System32\drivers\pipa-sensors\disable.
 * OFF = the driver only writes its log: no MMIO, SCM, SMMU, SMEM, QMP, no HID device. Pure C (host test: tests/switch_test.c). */
#pragma once

#define PIPA_SNS_REG_MISSING 0xFFFFFFFFu        /* what the caller passes for a value that is not there / not a DWORD */

static int pipa_sns_enabled(unsigned int sensors_enable, unsigned int disable, int flag_file)
{
    if (flag_file) return 0;
    if (disable != 0u && disable != PIPA_SNS_REG_MISSING) return 0;
    return sensors_enable == 1u;
}

/* sensors-1065/1031: audio gate (PipaSocIpcLock contract with pipa-audio 1.0.7.4/1.0.7.5).
 * The sensors write shared SoC IPC state (APPS SMMU SMR/S2CR, SMEM, QMP) only if the audio driver of this boot also
 * serializes on \KernelObjects\PipaSocIpcLock (volatile marker SocLock\Aware=1 of this boot).
 * 1.0.3.1 (review F3): Aware=1 is the ONLY go. "No PipaAudio service" or "Start=4 and not loaded" no longer go alone,
 * so SLPI never starts on D2 / the emergency image (no audio there) or with audio switched off. The other inputs are logged only:
 *   svc_present  Services\PipaAudio exists
 *   start        Services\PipaAudio\Start            (PIPA_SNS_REG_MISSING if absent)
 *   enum_count   Services\PipaAudio\Enum\Count      (volatile, made by PnP when the driver is bound in this boot)
 *   aware        Services\PipaAudio\Parameters\SocLock\Aware (volatile, written by audio 1.0.7.4/1.0.7.5 in lock mode only)
 * 1 = go now; 0 = not (yet): the caller polls until its timeout and then stops without touching the hardware. */
static int pipa_sns_audio_gate(int svc_present, unsigned int start, unsigned int enum_count, unsigned int aware)
{
    (void)svc_present; (void)start; (void)enum_count;             /* 1.0.3.1: logged by the caller, never a go */
    return aware == 1u;                                           /* lock-aware audio in lock mode, this boot */
}

/* sensors-1065: Parameters\RotateEnable, exactly 1 = the accelerometer collection reports data (Windows auto-rotate);
 * missing/0/other = the collection says Sensor State 3 (Not Available) and no input reports (samples only logged). */
static int pipa_sns_rotate(unsigned int rotate_enable)
{
    return rotate_enable == 1u;
}

/* 1.0.3.2: Parameters\OffPollMs = pause of the worker while the display is off; missing or 0 = 10 ms always, exactly 1.0.3.1.
 * Upper limit 200 ms: three streams of 10 Hz share the QRTR credit (10 packets a port until we answer). */
#define PIPA_SNS_POLL_MS 10u
static unsigned int pipa_sns_off_poll(unsigned int v)
{
    if (v == 0u || v == PIPA_SNS_REG_MISSING) return 0u;
    return v < PIPA_SNS_POLL_MS ? PIPA_SNS_POLL_MS : v > 200u ? 200u : v;
}
/* display: GUID_CONSOLE_DISPLAY_STATE 0 off, 1 on, 2 dimmed, -1 not known yet. settled = the sensor search is over (its ticks and the
 * file requests of the SLPI at start count on 10 ms). */
static unsigned int pipa_sns_pump_ms(long display, int settled, unsigned int off_ms)
{
    return (display == 0 && settled && off_ms != 0u) ? off_ms : PIPA_SNS_POLL_MS;
}

/* 1.0.3.2: ambient light in lux for report 4; the descriptor ends at 0x1FFFF, a larger value would be thrown away by Windows. */
#define PIPA_SNS_LUX_MAX 0x1FFFFu
static unsigned int pipa_sns_lux(int milli_lux)
{
    unsigned int v = milli_lux > 0 ? (unsigned int)milli_lux / 1000u : 0u;
    return v > PIPA_SNS_LUX_MAX ? PIPA_SNS_LUX_MAX : v;
}
