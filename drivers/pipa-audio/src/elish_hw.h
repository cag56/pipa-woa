/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <ntddk.h>
#include <stdarg.h>
#include <intrin.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned char      u8, uint8_t;
typedef unsigned short     u16, uint16_t;
typedef unsigned int       u32, uint32_t;
typedef unsigned long long u64, uint64_t;
typedef signed short       s16;
typedef signed int         s32;
typedef signed long long   s64;

void elish_smc_raw(u64 regs[8]);

#define ELISH_BIT(n) (1u << (n))
#define ELISH_TAG    'AlEh'

/* Logging to \SystemRoot\Temp\elish-audio.log + DbgPrintEx */
void elish_log_init(void);
void elish_log_close(void);
void elish_log(const char *fmt, ...);
void elish_logq_bind(ULONG slot, BOOLEAN on);   /* 1.0.6.6: 0 = playback thread, 1 = amp poller; on = current thread */
void elish_logq_flush(void);                     /* 1.0.6.6: PASSIVE_LEVEL, one file write of the queued lines */

/* Timing */
static __inline void elish_spin_us(u32 us)
{
    KeStallExecutionProcessor(us);
}

static __inline void elish_sleep_ms(u32 ms)
{
    LARGE_INTEGER interval;
    interval.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

static __inline u64 elish_now_us(void)
{
    return (u64)KeQueryInterruptTime() / 10ULL;
}

static __inline void elish_dsb(void)
{
    __dsb(_ARM64_BARRIER_SY);
}

static __inline u32 elish_rd32(volatile void *base, u32 off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)((const volatile u8 *)base + off));
}

static __inline void elish_wr32(volatile void *base, u32 off, u32 val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)((volatile u8 *)base + off), val);
}

static __inline void *elish_map_io(u64 phys, SIZE_T size, BOOLEAN write_combine)
{
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)phys;
    return MmMapIoSpace(pa, size, write_combine ? MmWriteCombined : MmNonCached);
}

static __inline void elish_unmap_io(void *va, SIZE_T size)
{
    if (va) MmUnmapIoSpace(va, size);
}

/* File loader from \SystemRoot\System32\drivers\pipa-audio\<name> */
u8 *elish_load_fw(const char *name, u32 *out_size);
void elish_free_fw(u8 *buf);

/* APR answer & event callback */
typedef struct {
    u32 opcode;
    u32 token;
    u32 length;
    u32 words[64];
} ELISH_APR_ANSWER;

typedef BOOLEAN (*ELISH_APR_EVENT_FN)(u8 service, u16 port, u32 opcode, u32 token,
                                    const u32 *payload, u32 length);

/* ADSP / GLINK / APR */
BOOLEAN elish_adsp_start(void);
void    elish_adsp_stop(void);
void    elish_adsp_set_events(ELISH_APR_EVENT_FN fn);
void    elish_adsp_pump(void);
BOOLEAN elish_adsp_dead(void);   /* 1.0.7.6: GLINK down/broken or SMP2P DSP_FATAL (read-only) */
BOOLEAN elish_adsp_apr(u8 service, u16 port, u32 token, u32 opcode,
                     const void *payload, u32 length, u32 timeout_ms,
                     ELISH_APR_ANSWER *answer);
/* 1.0.7.8: the same with an absolute elish_now_us() deadline for the whole call (0 = none); MicStage 4 runtime only */
BOOLEAN elish_adsp_apr_dl(u8 service, u16 port, u32 token, u32 opcode,
                     const void *payload, u32 length, u32 timeout_ms,
                     ELISH_APR_ANSWER *answer, u64 deadline_us);

/* CS35L41 Stereo Speakers */
BOOLEAN elish_speaker_prepare(void);
BOOLEAN elish_speaker_start(void);
BOOLEAN elish_speaker_volume(u32 attenuation_eighths_db, u32 step_ms);
BOOLEAN elish_speaker_healthy(void);
void    elish_speaker_stop(void);
void    elish_speaker_shutdown(void);
void    elish_speaker_quiesce(void);
void    elish_speaker_config(u32 right_floor, u32 start_retry);           /* 1.0.6.5 */
void    elish_speaker_dump(const char *tag, u32 stream, BOOLEAN full);    /* 1.0.6.5, reads only */
BOOLEAN elish_amppoll_start(u32 period_ms, u32 stream);                 /* 1.0.6.6 AmpPoll, reads only */
void    elish_amppoll_stop(void);                                         /* joins the poller, logs (queued) its results */

/* Sound (SMMU 0x1801 + MI2S2 + AFE 0x1004 + ADM + ASM + WaveRT streaming) */
BOOLEAN elish_sound_open(void);
BOOLEAN elish_sound_open_async(void);
void    elish_sound_close(void);
void    elish_sound_read_params(PCUNICODE_STRING regpath);
/* 1.0.7.4: 1 = SoC IPC lock mode (PipaSensors SensorsEnable=1, read once in DriverEntry; pipa_audio_lockmode.h) */
extern volatile LONG g_pipa_soclock;
BOOLEAN elish_sound_start_playback(u8 *cyclic_buf, u32 cyclic_size);
void    elish_sound_stop_playback(void);
u64     elish_sound_get_position(void);
void    elish_sound_set_volume(s32 db_16_16, BOOLEAN muted);
/* 1.0.7.7: owner = the WaveRT stream object (NULL in stop = whatever runs, close_hw only) */
BOOLEAN elish_sound_start_capture(const void *owner, u8 *cyclic_buf, u32 cyclic_size);
void    elish_sound_stop_capture(const void *owner);
void    elish_sound_reset_capture(const void *owner);
u64     elish_sound_get_capture_position(const void *owner, u32 size);
BOOLEAN elish_sound_capture_armed(void);
BOOLEAN elish_sound_capture_format(int is_pcm, u32 ch, u32 rate, u32 bits, u32 align);

#ifdef __cplusplus
}
#endif
