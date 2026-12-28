/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi Mi Pad 5 Pro (elish) ADSP Real-Time Audio Engine:
 * SMMU 0x1801 + TLMM WEST MI2S2 + AFE 0x1004 + ADM + ASM + WaveRT Cyclic Buffer Feeder
 */
#include "elish_hw.h"
#include "pipa_coldstart.h"
#include "pipa_audio_lockmode.h"
#include "pipa_mic.h"
#include "pipa_pbclock.h"
#include "../../pipa-common/pipa_soclock.h"

/* ntoskrnl export, declared in ntifs.h only (this driver builds on ntddk.h) */
NTSYSAPI NTSTATUS NTAPI ZwWaitForSingleObject(HANDLE Handle, BOOLEAN Alertable, PLARGE_INTEGER Timeout);

volatile LONG g_pipa_soclock = 0;   /* 1.0.7.4: set once in DriverEntry (elish_sound_read_params), never changed after */

#define ELISH_DEBUG_LOG   0

#define TLMM_WEST_PHYS      0x0F100000ULL
#define TLMM_SIZE           0x00100000u
#define SMMU_PHYS           0x15000000ULL
#define SMMU_SIZE           0x00100000u
#define AUDIO_STREAM_SID    0x1801u
#define AUDIO_STREAM_BITS   (1ULL << 32)

#define GPIO_CFG(pin)       ((pin) * 0x1000u)
#define GPIO_IO(pin)        ((pin) * 0x1000u + 4u)
#define CFG_8MA             (3u << 6)
#define CFG_OUTPUT          (1u << 9)

#define APR_SVC_AFE         4u
#define APR_SVC_ASM         7u
#define APR_SVC_ADM         8u
#define APR_BASIC_RSP       0x000110E8u

#define AFE_PORT_TERT_MI2S  0x1004u
#define AFE_PORT_TERT_TDM_RX 0x9020u   /* pipa: 4x AW88261 on TERTIARY_TDM_RX_0 (Linux sm8250-xiaomi-pipa) */
#define AFE_MOD_TDM         0x0001028Au
#define AFE_PARAM_TDM_CFG   0x0001029Du
#define AFE_PARAM_SLOT_MAP  0x00010297u
#define AFE_CLK_TER_TDM_IBIT 0x204u
#define TDM_BCLK_HZ         12288000u  /* 48 kHz x 8 slots x 32 bit */
#define AFE_CMD_START       0x000100E5u
#define AFE_CMD_STOP        0x000100E6u
#define AFE_CMD_SET_PARAM2  0x000100EFu
#define AFE_SVC_SET_PARAM   0x000100F3u
#define AFE_MOD_I2S         0x0001020Cu
#define AFE_PARAM_I2S       0x0001020Du
#define AFE_MOD_CLOCK       0x0001028Fu
#define AFE_PARAM_CLOCK     0x00010290u

#define ADM_CMD_OPEN_V5     0x00010326u
#define ADM_RSP_OPEN_V5     0x00010329u
#define ADM_CMD_CLOSE_V5    0x00010327u
#define ADM_CMD_ROUTE_V5    0x00010325u

#define ASM_CMD_MAP         0x00010D92u
#define ASM_RSP_MAP         0x00010D93u
#define ASM_CMD_UNMAP       0x00010D94u
#define ASM_CMD_OPEN_WR_V3  0x00010DB3u
#define ASM_CMD_FMT_V2      0x00010D98u
#define ASM_CMD_RUN_V2      0x00010DAAu
#define ASM_CMD_WRITE_V2    0x00010DABu
#define ASM_EVT_WR_DONE_V2  0x00010D99u
#define ASM_CMD_OPEN_RD_V3  0x00010DB4u
#define ASM_CMD_ENCDEC_CFG  0x00010C10u
#define ASM_PARAM_ENC_CFG   0x00010DA3u
#define ASM_CMD_READ_V2     0x00010DACu
#define ASM_EVT_RD_DONE_V2  0x00010D9Au
#define ASM_CMD_CLOSE       0x00010BCDu
#define AFE_PORT_TX_CDC_DMA3 0xB037u
#define AFE_PARAM_CDC_DMA   0x000102B8u

/* 1.0.6.6 (opcodes from the pipa Android kernel YumeMichi/kernel_xiaomi_pipa @aeb7e463, techpack/audio) */
#define AFE_CMD_DTMF_CTL    0x00010102u   /* apr_audio-v2.h:12363 AFE_PORTS_CMD_DTMF_CTL, payload 12366-12405, sent q6afe.c:8211-8272 */
#define ASM_CMD_REG_UFLOW   0x00010BD5u   /* apr_audio-v2.h:7748 ASM_SESSION_CMD_REGISTER_FOR_RX_UNDERFLOW_EVENTS, q6asm.c:10895-10920 */
#define ASM_EVT_RX_UFLOW    0x00010C17u   /* apr_audio-v2.h:7779 ASM_SESSION_EVENT_RX_UNDERFLOW, q6asm.c:2377 */
#define ASM_CMD_SESSTIME_V3 0x00010D9Du   /* apr_audio-v2.h:7747, header only (q6asm.c:9988) */
#define ASM_RSP_SESSTIME_V3 0x00010D9Eu   /* apr_audio-v2.h:7781: status, time lsw, time msw in us (q6asm.c:2383-2390) */
#define DIAG_TOKEN_UFLOW    0x10000000u   /* async (no wait) tokens: outside the waited range (< 0x01000000), */
#define DIAG_TOKEN_STIME    0x08000000u   /* and without the WRITE_TOKEN / READ_TOKEN bits */
#define AFE_CLK_ATTR_COUPLE_NO        1u  /* 1.0.6.5 value */
#define AFE_CLK_ATTR_INVERT_COUPLE_NO 4u  /* Linux and Android pipa value, see param_tdm_clk_attr */

#define RATE                48000u
#define PERIODS             6u
#define PERIOD_FRAMES       480u /* 10 ms at 48 kHz */
#define PERIOD_BYTES        (PERIOD_FRAMES * 4u) /* 1920 bytes */
#define BUFFER_BYTES        (PERIODS * 8192u)    /* 24 KiB */
#define SESSION             1u
#define STREAM_PORT         ((SESSION << 8) | 1u)
#define SESSION_CAP         2u
#define STREAM_PORT_CAP     ((SESSION_CAP << 8) | 1u)
#define WRITE_TOKEN         0x80000000u
#define READ_TOKEN          0x40000000u

static volatile u8 *g_tlmm_west;
static u32 g_pin_cfg[4], g_pin_io[4];
static BOOLEAN g_pins_on;

static u8 *g_dma_va;
static u64 g_dma_dsp_addr;
static u32 g_map_handle, g_copp;
static BOOLEAN g_hw_open, g_afe_on, g_mapped, g_copp_open, g_stream_open;
static volatile LONG g_returned_mask, g_written_done;

/* Playback thread state */
static KMUTEX g_play_lock;
static BOOLEAN g_play_lock_init;
static PETHREAD g_play_thread;
static volatile LONG g_play_stop;
static u8 *g_cyclic_buf;
static u32 g_cyclic_size;
static volatile LONG64 g_play_pos;
static volatile LONG g_vol_atten = 128; /* -16 dB default */
static volatile LONG g_vol_dirty = 0;
/* 1.0.6.5 switches (Parameters, REG_DWORD, read at boot and at every stream open; see PlaybackThread) */
static volatile LONG g_vol_os_set = 0;     /* 1 once Windows has set a volume through the KS node */
static u16 g_tdm_delay = 0;                /* TdmDataDelay: 0 = Fedora (Linux q6afe never fills the field), 1 = 1.0.6.4 */
static u16 g_tdm_delay_active = 0xffffu;   /* delay the running TDM port was started with */
static volatile LONG g_stream_no;
/* 1.0.6.6 switches */
static u16 g_tdm_clk_attr = AFE_CLK_ATTR_INVERT_COUPLE_NO;   /* TdmClkAttr: clock attribute of TER_TDM_IBIT (4 default, 1 = 1.0.6.5) */
static u16 g_tdm_clk_attr_active = 0xffffu;                  /* attribute the running clock was enabled with */
static volatile LONG g_pbstat_on;                            /* PbStat of the running stream (asm_events reads it) */
/* 1.0.6.6 counters filled by asm_events (GLINK pump, under g_glink_lock: Interlocked / plain stores only, no log) */
static volatile LONG g_wr_err_mask;                          /* slots refused by the DSP (BASIC_RSP status != 0): not queued */
static volatile LONG g_ev_wrdone, g_ev_wrdone_bad, g_ev_ack0, g_ev_wrerr, g_ev_uflow, g_ev_uflow_rsp, g_ev_st_n, g_ev_st_bad;
static volatile u32 g_ev_wrdone_bad_st, g_ev_wrerr_st, g_ev_uflow_rsp_st;
static volatile LONG64 g_ev_st_us;

/* Capture state (WCD9380 + SWR2 + TX_CODEC_DMA_TX_3) */
static u8 *g_cap_dma_va;
static u64 g_cap_dma_dsp_addr;
static u32 g_cap_map_handle, g_cap_copp;
static u16 g_cap_port = AFE_PORT_TX_CDC_DMA3;
static u16 g_cap_ch = 1;
static BOOLEAN g_mic_ready, g_cap_afe_on, g_cap_mapped, g_cap_copp_open, g_cap_stream_open;
static volatile LONG g_cap_returned_mask;
static KMUTEX g_cap_lock;
static BOOLEAN g_cap_lock_init;
static PETHREAD g_cap_thread;
static volatile LONG g_cap_stop;
static PETHREAD g_init_thread;
static KEVENT   g_init_done_event;
static BOOLEAN  g_init_event_init;
static volatile LONG g_init_stop;

static void elish_sound_close_hw(void);
static u8 *g_cap_cyclic_buf;
static u32 g_cap_cyclic_size;
/* 1.0.7.7 M4 (MicStage 4 only): position / owner of the capture pin and the READ_V2 answers (asm_events -> CaptureThread) */
static KSPIN_LOCK g_cap_pos_lock;                        /* g_cap_pos and g_cap_owner */
static PMC_POS g_cap_pos;
static const void *g_cap_owner;
static u32 g_mic_stage;                                  /* 0 = off (MicEnable != 1); set once in mic_run */
static volatile LONG g_m4_gen, g_m4_done, g_m4_stale;
static volatile u32 g_m4_rd_st[PMC_CAP_SLOTS], g_m4_rd_size[PMC_CAP_SLOTS], g_m4_rd_off[PMC_CAP_SLOTS];
static volatile u32 g_rd_evt_op, g_rd_evt_w0, g_rd_evt_w1;

/* 1.0.7.4: body = 1.0.6.5 smmu_setup_audio_bypass, unchanged (wrapper below). */
static BOOLEAN smmu_setup_audio_bypass_raw(void)
{
    volatile u8 *smmu = (volatile u8 *)elish_map_io(SMMU_PHYS, SMMU_SIZE, FALSE);
    if (!smmu) return FALSE;
    u32 idr0 = elish_rd32(smmu, 0x020), idr1 = elish_rd32(smmu, 0x024);
    u32 matches = idr0 & 0xffu, num_cb = idr1 & 0xffu;
    u32 page_sz = (idr1 >> 31) ? 0x10000u : 0x1000u;
    u32 num_pages = 2u << ((idr1 >> 28) & 7u);
    BOOLEAN used_cb[128] = { FALSE };
    u32 free_idx = 0xFFFFFFFFu, covered_idx = 0xFFFFFFFFu, covered_s2cr = 0;
    BOOLEAN covered = FALSE;
    for (u32 n = 0; n < matches && n < 128u; n++) {
        u32 smr = elish_rd32(smmu, 0x800 + 4 * n), s2cr = elish_rd32(smmu, 0xc00 + 4 * n);
        if (smr & ELISH_BIT(31)) {
            if ((s2cr & 0xffu) < 128u) used_cb[s2cr & 0xffu] = TRUE;
            u32 id = smr & 0x7fffu, mask = (smr >> 16) & 0x7fffu;
            if (((id ^ AUDIO_STREAM_SID) & ~mask) == 0) {
                covered = TRUE;
                covered_idx = n;
                covered_s2cr = s2cr;
            }
        } else if (n >= 12u && free_idx == 0xFFFFFFFFu) {
            free_idx = n;
        }
    }
    BOOLEAN ok = covered;
    if (covered && (covered_s2cr & 0x30000u) == 0u) {
        u32 cb = covered_s2cr & 0xffu;
        u32 cb_off = (num_pages + cb) * page_sz;
        if (cb < num_cb && cb_off + 0x1000u <= SMMU_SIZE && (elish_rd32(smmu, cb_off) & 1u) != 0u) {
            /* Another SMMU driver enabled translation on this CB; switch our SMR to a fresh bypass CB */
            covered = FALSE;
            free_idx = covered_idx;
            ok = FALSE;
        }
    }
    if (!covered && free_idx != 0xFFFFFFFFu) {
        u32 free_cb = 0xFFFFFFFFu;
        for (u32 cb = 12u; cb < num_cb && cb < 128u; cb++) {
            u32 cb_off = (num_pages + cb) * page_sz;
            if (cb_off + 0x1000u > SMMU_SIZE) break;
            if (!used_cb[cb] && (elish_rd32(smmu, cb_off) & 1u) == 0) { free_cb = cb; break; }
        }
        if (free_cb != 0xFFFFFFFFu) {
            u32 cb_off = (num_pages + free_cb) * page_sz;
            elish_wr32(smmu, cb_off, 0u);
            elish_wr32(smmu, page_sz + 0x800u + 4u * free_cb, 1u);
            elish_wr32(smmu, page_sz + 4u * free_cb, 0x00210000u);
            elish_wr32(smmu, 0xc00u + 4u * free_idx, free_cb);
            elish_wr32(smmu, 0x800u + 4u * free_idx, 0x80000000u | AUDIO_STREAM_SID);
            u32 rb_smr = elish_rd32(smmu, 0x800u + 4u * free_idx);
            u32 rb_s2  = elish_rd32(smmu, 0xc00u + 4u * free_idx);
            elish_log("sound: SMMU SID 0x1801 idx=%u cb=%u SMR=0x%x S2CR=0x%x\n", free_idx, free_cb, rb_smr, rb_s2);
            ok = (rb_smr == (0x80000000u | AUDIO_STREAM_SID)) && ((rb_s2 & 0x300ffu) == free_cb);
        }
    }
    elish_unmap_io((void *)smmu, SMMU_SIZE);
    return ok;
}

/* 1.0.7.4: read-only twin of the raw scan (pipa_audio_lockmode.h). 1 = raw would write, 0 = raw would write nothing
 * (and return TRUE), -1 = no map (raw would return FALSE without writes). Reads only. */
static int smmu_audio_needs_write(void)
{
    u32 smr[128], s2cr[128];          /* 1 KiB of stack: playback and capture starts may run at the same time */
    volatile u8 *smmu = (volatile u8 *)elish_map_io(SMMU_PHYS, SMMU_SIZE, FALSE);
    if (!smmu) return -1;
    u32 idr0 = elish_rd32(smmu, 0x020), idr1 = elish_rd32(smmu, 0x024);
    u32 matches = idr0 & 0xffu, num_cb = idr1 & 0xffu;
    u32 page_sz = (idr1 >> 31) ? 0x10000u : 0x1000u;
    u32 num_pages = 2u << ((idr1 >> 28) & 7u);
    u32 n, cb = 0, cls;
    int cb_ok = 0, cb_m = 0;
    for (n = 0; n < matches && n < 128u; n++) { smr[n] = elish_rd32(smmu, 0x800 + 4 * n); s2cr[n] = elish_rd32(smmu, 0xc00 + 4 * n); }
    cls = pam_smmu_classify(matches, smr, s2cr, &cb);
    if (cls == PAM_COVERED_TRANS) {
        u32 cb_off = (num_pages + cb) * page_sz;
        cb_ok = (cb < num_cb && cb_off + 0x1000u <= SMMU_SIZE) ? 1 : 0;
        if (cb_ok) cb_m = (elish_rd32(smmu, cb_off) & 1u) ? 1 : 0;
    }
    elish_unmap_io((void *)smmu, SMMU_SIZE);
    return pam_smmu_needs_write(cls, cb_ok, cb_m);
}

/* 1.0.7.4: lock mode OFF -> 1.0.6.5 function directly. ON -> read-only check; nothing to write -> TRUE without L;
 * else L (\KernelObjects\PipaSocIpcLock, shared with pipa-sensors' SID 0x541 route) + raw (which scans again under L,
 * so it sees an SMR the sensors took and picks the next free one). L not taken -> FALSE, nothing written. */
static BOOLEAN smmu_setup_audio_bypass(void)
{
    PSL_LOCAL l;
    BOOLEAN ok;
    int need;
    if (!InterlockedCompareExchange(&g_pipa_soclock, 0, 0)) return smmu_setup_audio_bypass_raw();
    need = smmu_audio_needs_write();
    if (need < 0) return FALSE;
    if (need == 0) return TRUE;
    if (!psl_local_enter(&l, PSL_LOCAL_MS)) {
        elish_log("sound: SoC IPC lock (L) not taken - SMMU SID 0x1801 not routed, nothing written\n");
        return FALSE;
    }
    ok = smmu_setup_audio_bypass_raw();
    psl_local_leave(&l);
    return ok;
}

static BOOLEAN apr_cmd(const char *what, u8 svc, u16 port, u32 op, const void *pay, u32 len, u32 wanted, ELISH_APR_ANSWER *out)
{
    ELISH_APR_ANSWER local;
    if (!out) out = &local;
    if (!elish_adsp_apr(svc, port, 0, op, pay, len, 1000, out)) {
        elish_log("sound: %s (op 0x%x) TIMEOUT\n", what, op);
        return FALSE;
    }
    if (out->opcode == APR_BASIC_RSP && out->words[0] == op) {
        if (out->words[1] != 0) elish_log("sound: %s REFUSED err=%u\n", what, out->words[1]);
        return out->words[1] == 0 && wanted == 0;
    }
    return wanted != 0 && out->opcode == wanted;
}

/* 1.0.7.7 M4: answer to a CaptureThread READ_V2 (token = READ_TOKEN | stream generation << 8 | slot). Runs in whatever
 * thread pumps GLINK, under g_glink_lock: plain stores, then the done bit. */
static void m4_read_event(u32 op, u32 tok, const u32 *pay, u32 len)
{
    u32 p = tok & 31u;
    if (p >= PMC_CAP_SLOTS || ((tok >> 8) & 0xffu) != ((u32)InterlockedCompareExchange(&g_m4_gen, 0, 0) & 0xffu)) {
        InterlockedIncrement(&g_m4_stale);
        return;
    }
    if (op == APR_BASIC_RSP) {
        u32 status = len >= 8u ? pay[1] : 0xffffffffu;
        if (status == 0) return;                         /* command ACK, the data comes with READ_DONE */
        g_m4_rd_st[p] = status; g_m4_rd_size[p] = 0; g_m4_rd_off[p] = 0;
    } else {                                             /* READ_DONE_V2: status, addr lsw, msw, map, enc_framesize, offset */
        g_m4_rd_st[p] = len >= 24u ? pay[0] : 0xffffffffu;
        g_m4_rd_size[p] = pay[4]; g_m4_rd_off[p] = pay[5];
    }
    InterlockedOr(&g_m4_done, (LONG)(1u << p));          /* full barrier: the CaptureThread sees the stores above */
}

/* 1.0.8.0: answers that came after their command had timed out (MicStage 4; pmc_lt_token). Written under g_glink_lock by
 * whatever thread pumps, read by mic_owe_late: value first, then the Interlocked word. map / unmap keep the whole token, so
 * an answer for an older map can never count for the present one. */
static volatile LONG g_late_gen;                             /* number of the running / last stream open */
static volatile LONG g_late_map, g_late_map_no, g_late_unmap; /* token of: MAP done / MAP refused / UNMAP confirmed */
static volatile LONG g_late_copp;                            /* 1 = g_late_copp_id is an open COPP nobody closed */
static volatile u32 g_late_map_h, g_late_copp_id;

static void cap_late_event(u32 op, u32 tok, const u32 *pay, u32 len)
{
    u32 kind = pmc_lt_kind(tok);
    if (kind == PMC_LT_MAP) {
        if (op == ASM_RSP_MAP && len >= 4u) { g_late_map_h = pay[0]; InterlockedExchange(&g_late_map, (LONG)tok); }
        else if (op == APR_BASIC_RSP && len >= 8u && pay[0] == ASM_CMD_MAP && pay[1] != 0) InterlockedExchange(&g_late_map_no, (LONG)tok);
    } else if (len < 8u) {
        return;
    } else if (kind == PMC_LT_UNMAP) {
        if (op == APR_BASIC_RSP && pay[0] == ASM_CMD_UNMAP && pay[1] == 0) InterlockedExchange(&g_late_unmap, (LONG)tok);
    } else if (kind == PMC_LT_COPP && op == ADM_RSP_OPEN_V5 && pay[0] == 0) {   /* of any stream open: it is still open */
        g_late_copp_id = pay[1] & 0xffffu;
        InterlockedExchange(&g_late_copp, 1);
    }
}

static BOOLEAN asm_events(u8 svc, u16 port, u32 op, u32 tok, const u32 *pay, u32 len)
{
    UNREFERENCED_PARAMETER(port);
    if ((svc == APR_SVC_ASM || svc == APR_SVC_ADM) && pmc_lt_kind(tok)) { cap_late_event(op, tok, pay, len); return TRUE; }
    if (svc != APR_SVC_ASM) return FALSE;
    if (InterlockedCompareExchange(&g_pbstat_on, 0, 0)) {
        /* 1.0.6.6 PbStat=1. WRITE_DONE_V2 payload: addr lsw, addr msw, mem map handle, status. */
        if (op == ASM_EVT_WR_DONE_V2 && (tok & WRITE_TOKEN)) {
            InterlockedIncrement(&g_ev_wrdone);
            if (len >= 16u && pay[3] != 0) { InterlockedIncrement(&g_ev_wrdone_bad); g_ev_wrdone_bad_st = pay[3]; }
            InterlockedIncrement(&g_written_done);
            InterlockedOr(&g_returned_mask, (LONG)(1u << (tok & 31u)));
            return TRUE;
        }
        /* BASIC_RSP payload: opcode, status. A refused WRITE was never queued: it is no returned buffer and no
         * written period (1.0.6.5 counted it as both); the playback thread counts it and submits the slot again. */
        if (op == APR_BASIC_RSP && (tok & WRITE_TOKEN)) {
            u32 status = len >= 8u ? pay[1] : 0u;
            if (status != 0) {
                InterlockedIncrement(&g_ev_wrerr);
                g_ev_wrerr_st = status;
                InterlockedOr(&g_wr_err_mask, (LONG)(1u << (tok & 31u)));
                return TRUE;
            }
            InterlockedIncrement(&g_ev_ack0);   /* status 0: kept as 1.0.6.5 (returned), counted */
            InterlockedIncrement(&g_written_done);
            InterlockedOr(&g_returned_mask, (LONG)(1u << (tok & 31u)));
            return TRUE;
        }
        if (op == ASM_EVT_RX_UFLOW) { InterlockedIncrement(&g_ev_uflow); return TRUE; }
        if (op == APR_BASIC_RSP && tok == DIAG_TOKEN_UFLOW) {
            g_ev_uflow_rsp_st = len >= 8u ? pay[1] : 0xffffffffu;
            InterlockedIncrement(&g_ev_uflow_rsp);
            return TRUE;
        }
        if (op == ASM_RSP_SESSTIME_V3) {
            if (len >= 12u && pay[0] == 0) {
                InterlockedExchange64(&g_ev_st_us, (LONG64)(((u64)pay[2] << 32) | pay[1]));
                InterlockedIncrement(&g_ev_st_n);
            } else InterlockedIncrement(&g_ev_st_bad);
            return TRUE;
        }
        if (op == APR_BASIC_RSP && tok == DIAG_TOKEN_STIME) { InterlockedIncrement(&g_ev_st_bad); return TRUE; }
    }
    if ((op == ASM_EVT_WR_DONE_V2 || op == APR_BASIC_RSP) && (tok & WRITE_TOKEN)) {   /* PbStat=0: 1.0.6.5 */
        InterlockedIncrement(&g_written_done);
        InterlockedOr(&g_returned_mask, (LONG)(1u << (tok & 31u)));
        return TRUE;
    }
    if ((op == ASM_EVT_RD_DONE_V2 || op == APR_BASIC_RSP) && (tok & READ_TOKEN)) {
        if (g_mic_stage >= 4u) { m4_read_event(op, tok, pay, len); return TRUE; }
        g_rd_evt_op = op;
        g_rd_evt_w0 = pay ? pay[0] : 0;
        g_rd_evt_w1 = pay ? pay[1] : 0;
        InterlockedOr(&g_cap_returned_mask, (LONG)(1u << (tok & 31u)));
        return TRUE;
    }
    return FALSE;
}

static BOOLEAN pins_enable(void)
{
    static const struct { u32 pin, cfg, io; } pins[4] = {
        { 133, (1u << 2) | CFG_8MA | CFG_OUTPUT, 2 }, /* mi2s2_sck */
        { 135, (1u << 2) | CFG_8MA | CFG_OUTPUT, 2 }, /* mi2s2_ws */
        { 134, (1u << 2) | CFG_8MA, 0 },              /* mi2s2_data0 (SD0) */
        { 137, (3u << 2) | CFG_8MA, 0 },              /* mi2s2_data1 */
    };
    if (!g_tlmm_west) {
        g_tlmm_west = (volatile u8 *)elish_map_io(TLMM_WEST_PHYS, TLMM_SIZE, FALSE);
        if (!g_tlmm_west) return FALSE;
    }
    for (u32 i = 0; i < 4; i++) {
        g_pin_cfg[i] = elish_rd32(g_tlmm_west, GPIO_CFG(pins[i].pin));
        g_pin_io[i]  = elish_rd32(g_tlmm_west, GPIO_IO(pins[i].pin));
        elish_wr32(g_tlmm_west, GPIO_IO(pins[i].pin), pins[i].io);
        elish_wr32(g_tlmm_west, GPIO_CFG(pins[i].pin), pins[i].cfg);
    }
    g_pins_on = TRUE;
    return TRUE;
}

static void pins_disable(void)
{
    static const u32 pins[4] = { 133, 135, 134, 137 };
    if (g_pins_on && g_tlmm_west) {
        for (u32 i = 0; i < 4; i++) {
            elish_wr32(g_tlmm_west, GPIO_CFG(pins[i]), g_pin_cfg[i]);
            elish_wr32(g_tlmm_west, GPIO_IO(pins[i]), g_pin_io[i] & 2u);
        }
        g_pins_on = FALSE;
    }
    if (g_tlmm_west) { elish_unmap_io((void *)g_tlmm_west, TLMM_SIZE); g_tlmm_west = NULL; }
}

/* pipa (11 Dec): the speaker amps are fed over TDM, as Linux sm8250-xiaomi-pipa does:
 * TERTIARY_TDM_RX_0, 4 channels of 16 bit in 8 slots x 32 bit (slot mask 0x0f, slot offsets
 * 0/4/8/12 bytes), sync mode 1, internal sync source, bit clock TER_TDM_IBIT 12.288 MHz.  The
 * amps take slot 0 or 1 (left / right). */
static BOOLEAN afe_set_port_param(u16 port, u32 mod, u32 param, const void *data, u16 sz)
{
    #pragma pack(push, 1)
    struct { u32 mod, param; u16 sz, rsv; } hdr;
    #pragma pack(pop)
    u8 pkt[128];
    if (16u + sizeof(hdr) + sz > sizeof(pkt)) return FALSE;
    RtlZeroMemory(pkt, sizeof(pkt));
    *(u16 *)pkt = port;
    *(u16 *)(pkt + 2) = (u16)(sizeof(hdr) + sz);
    hdr.mod = mod; hdr.param = param; hdr.sz = sz; hdr.rsv = 0;
    RtlCopyMemory(pkt + 16, &hdr, sizeof(hdr));
    RtlCopyMemory(pkt + 16 + sizeof(hdr), data, sz);
    for (u32 r = 0; r < 3; r++) {
        ELISH_APR_ANSWER ans;
        if (elish_adsp_apr(APR_SVC_AFE, 0, 0, AFE_CMD_SET_PARAM2, pkt, 16u + sizeof(hdr) + sz, 400, &ans)) {
            if (ans.opcode == APR_BASIC_RSP && ans.words[1] == 0) return TRUE;
            elish_log("sound: AFE set param 0x%x on port 0x%x refused err=%u\n", param, port, ans.words[1]);
        }
        elish_sleep_ms(100);
    }
    return FALSE;
}

/* 1.0.6.6: the CLOCK_SET packet of 1.0.6.5 afe_start, moved here unchanged except for the attribute and enable:
 * AFE_SVC_CMD_SET_PARAM, 16-byte header (payload size, no out-of-band memory), module 0x1028F / param 0x10290,
 * afe_clk_set { version 1, clk_id 0x204 TER_TDM_IBIT, 12.288 MHz, clk_attri, clk_root 0, enable }.
 * attr 1 + en 1 gives the 1.0.6.5 bytes.
 * HW WRITE (ADSP AFE APR): LPASS clock 0x204 on (en 1) or off (en 0). */
static BOOLEAN afe_tdm_clock(u16 attr, u32 en, const char *what)
{
    #pragma pack(push, 1)
    struct { u32 mod, param; u16 sz, rsv; } hdr;
    struct { u32 ver, id, hz; u16 attr, root; u32 en; } clk = { 1, AFE_CLK_TER_TDM_IBIT, TDM_BCLK_HZ, 1, 0, 1 };
    #pragma pack(pop)
    u8 pkt[64];
    clk.attr = attr;
    clk.en = en;
    RtlZeroMemory(pkt, sizeof(pkt));
    *(u32 *)pkt = (u32)(sizeof(hdr) + sizeof(clk));
    hdr.mod = AFE_MOD_CLOCK; hdr.param = AFE_PARAM_CLOCK; hdr.sz = sizeof(clk); hdr.rsv = 0;
    RtlCopyMemory(pkt + 16, &hdr, sizeof(hdr));
    RtlCopyMemory(pkt + 16 + sizeof(hdr), &clk, sizeof(clk));
    return apr_cmd(what, APR_SVC_AFE, 0, AFE_SVC_SET_PARAM, pkt, 16 + sizeof(hdr) + sizeof(clk), 0, NULL);
}

static BOOLEAN afe_start(void)
{
    #pragma pack(push, 1)
    struct { u32 ver, nch, rate, bits; u16 fmt, sync_mode, sync_src, nslots, data_out, inv_sync, delay, slot_w; u32 slot_mask; } tdm = {
        1, 4, RATE, 16, 0, 1, 1, 8, 0, 0, 1, 32, 0x0f   /* 0x0003: data delay 1 (pipa DT qcom,tdm-data-delay = 1); 0x0002 had 0 and crackled */
    };
    struct { u32 ver; u16 nch, bits; u32 align; u16 map[8]; } smap = {
        1, 4, 16, 0, { 0, 4, 8, 12, 0xffff, 0xffff, 0xffff, 0xffff }
    };
    #pragma pack(pop)

    /* 1.0.6.5: Parameters\TdmDataDelay (default 0 = what Fedora / Linux q6afe really sends: q6afe_tdm_port_prepare never
     * fills ctrl_sync_data_delay). TdmDataDelay=1 sends the 1.0.6.4 packet byte for byte.
     * HW WRITE (ADSP AFE APR, port 0x9020): TDM_CFG, SLOT_MAP, CLOCK, START - the same packets as 1.0.6.4. */
    tdm.delay = g_tdm_delay;
    if (!afe_set_port_param(AFE_PORT_TERT_TDM_RX, AFE_MOD_I2S /* AUDIO_DEV_INTERFACE */, AFE_PARAM_TDM_CFG, &tdm, sizeof(tdm)))
        return FALSE;
    if (!afe_set_port_param(AFE_PORT_TERT_TDM_RX, AFE_MOD_TDM, AFE_PARAM_SLOT_MAP, &smap, sizeof(smap)))
        return FALSE;
    elish_log("sound: TDM port 0x%x configured (4 ch, 8x32 slots, mask 0x0f, data delay %u)\n", AFE_PORT_TERT_TDM_RX, (u32)tdm.delay);

    elish_log("sound: TDM clock 0x%x attr %u (TdmClkAttr; 1 = 1.0.6.5, 4 = Linux/Android pipa)\n",
              AFE_CLK_TER_TDM_IBIT, (u32)g_tdm_clk_attr);
    if (!afe_tdm_clock(g_tdm_clk_attr, 1, "AFE CLK on")) return FALSE;

    u16 st[2] = { AFE_PORT_TERT_TDM_RX, 0 };
    if (!apr_cmd("AFE START", APR_SVC_AFE, 0, AFE_CMD_START, st, sizeof(st), 0, NULL))
        return FALSE;
    elish_log("sound: TDM port started\n");
    g_afe_on = TRUE;
    g_tdm_delay_active = tdm.delay;
    g_tdm_clk_attr_active = g_tdm_clk_attr;
    return TRUE;
}

/* 1.0.6.5: TdmDataDelay changed since the port was started (live A/B between streams; the amps are in PWDN then).
 * 1.0.6.6: also TdmClkAttr. HW WRITE (ADSP AFE APR only, no amp register, no MMIO), in this order:
 *   1. AFE STOP on 0x9020 (as 1.0.6.5);
 *   2. only when the clock attribute changes: CLOCK_SET 0x204 enable 0 with the attribute it was enabled with,
 *      as Android does on a TDM shutdown (msm-dai-q6-v2.c msm_dai_q6_tdm_set_clk(.., false) after afe_close);
 *   3. afe_start: TDM_CFG, SLOT_MAP, CLOCK_SET enable 1 with the new attribute, START.
 * A delay-only change sends exactly the 1.0.6.5 sequence (no clock-off step). */
static BOOLEAN afe_retune(u16 delay, u16 attr)
{
    u16 st[2] = { AFE_PORT_TERT_TDM_RX, 0 };
    BOOLEAN clk_change = (g_tdm_clk_attr_active != 0xffffu && attr != g_tdm_clk_attr_active);
    elish_log("sound: TDM data delay %u -> %u: AFE STOP + reconfigure + START\n", (u32)g_tdm_delay_active, (u32)delay);
    if (clk_change)
        elish_log("sound: TDM clock attr %u -> %u: clock off between AFE STOP and START\n", (u32)g_tdm_clk_attr_active, (u32)attr);
    if (g_afe_on) {
        if (!apr_cmd("AFE STOP", APR_SVC_AFE, 0, AFE_CMD_STOP, st, sizeof(st), 0, NULL)) return FALSE;
        g_afe_on = FALSE;
    }
    if (clk_change) {
        if (!afe_tdm_clock(g_tdm_clk_attr_active, 0, "AFE CLK off")) return FALSE;
        g_tdm_clk_attr_active = 0xffffu;
    }
    g_tdm_delay = delay;
    g_tdm_clk_attr = attr;
    return afe_start();
}

static BOOLEAN stream_open_hw(void)
{
    PHYSICAL_ADDRESS low = { 0 }, high, bound = { 0 };
    high.QuadPart = 0xFFFFFFFFLL;
    g_dma_va = (u8 *)MmAllocateContiguousMemorySpecifyCache(BUFFER_BYTES, low, high, bound, MmNonCached);
    if (!g_dma_va) return FALSE;
    RtlZeroMemory(g_dma_va, BUFFER_BYTES);
    PHYSICAL_ADDRESS pa = MmGetPhysicalAddress(g_dma_va);
    g_dma_dsp_addr = (u64)pa.QuadPart | AUDIO_STREAM_BITS;

    #pragma pack(push, 1)
    struct { u16 pool, regions; u32 prop; u32 lo, hi, sz; } map = {
        3, 1, 0, (u32)g_dma_dsp_addr, (u32)(g_dma_dsp_addr >> 32), BUFFER_BYTES
    };
    struct { u16 flags, mode, ep1, ep2; u32 topo; u16 ch, bits; u32 rate; u8 chmap[8]; } open = {
        0, 1, AFE_PORT_TERT_TDM_RX, 0xffff, 0x00010312u, 4, 16, RATE, { 1, 2, 4, 5, 0, 0, 0, 0 }   /* pipa: FL FR LS RS like Linux */
    };
    struct { u32 mat, sess; u16 sid, copps; u16 copp[2]; } route = { 0, 1, SESSION, 1, { 0, 0 } };
    struct { u32 flags; u16 sink, bits; u32 topo, fmt; } wr = { 0, 0, 16, 0x00010c68u, 0x00010da5u };
    struct { u32 sz; u16 ch, bits; u32 rate; u16 is_sig, rsv; u8 chmap[8]; } fmt = {
        20, 2, 16, RATE, 1, 0, { 1, 2, 0, 0, 0, 0, 0, 0 }
    };
    #pragma pack(pop)
    u32 run[3] = { 0, 0, 0 };
    ELISH_APR_ANSWER ans;

    BOOLEAN map_ok = FALSE;
    for (u32 r = 0; r < 8; r++) {
        if (apr_cmd("ASM MAP", APR_SVC_ASM, 0, ASM_CMD_MAP, &map, sizeof(map), ASM_RSP_MAP, &ans)) {
            map_ok = TRUE;
            break;
        }
        elish_sleep_ms(100);
    }
    if (!map_ok) return FALSE;
    g_mapped = TRUE; g_map_handle = ans.words[0];
#if ELISH_DEBUG_LOG
    elish_log("sound: pb map=0x%x addr=0x%llx\n", g_map_handle, g_dma_dsp_addr);
#endif

    if (!apr_cmd("ADM OPEN", APR_SVC_ADM, AFE_PORT_TERT_TDM_RX, ADM_CMD_OPEN_V5, &open, sizeof(open), ADM_RSP_OPEN_V5, &ans) ||
        ans.words[0] != 0) return FALSE;
    g_copp_open = TRUE; g_copp = ans.words[1] & 0xffffu;
    route.copp[0] = (u16)g_copp;

    if (!apr_cmd("ASM OPEN", APR_SVC_ASM, STREAM_PORT, ASM_CMD_OPEN_WR_V3, &wr, sizeof(wr), 0, NULL)) return FALSE;
    g_stream_open = TRUE;

    return apr_cmd("ADM ROUTE", APR_SVC_ADM, 0, ADM_CMD_ROUTE_V5, &route, sizeof(route), 0, NULL) &&
           apr_cmd("ASM FMT", APR_SVC_ASM, STREAM_PORT, ASM_CMD_FMT_V2, &fmt, sizeof(fmt), 0, NULL) &&
           apr_cmd("ASM RUN", APR_SVC_ASM, STREAM_PORT, ASM_CMD_RUN_V2, run, sizeof(run), 0, NULL);
}


/* ---------------- 1.0.7.6 microphone: MicEnable + MicStage (pipa_mic.h). Replaces the 1.0.6.6 "#define ELISH_MIC_BRINGUP 0" probe (never compiled in pipa).
 * MicEnable != 1 (default): one registry read in elish_sound_open, nothing else -> 1.0.7.5 behaviour.
 *   M1 (MicStage 1): HW votes MACRO+DCODEC, AFE clocks TX_CORE_MCLK+NPL, reads only; at the end clocks off + devote.
 *   M2 (2): M1 (no devote) + LPI pins 0..2, VA fsgen, WCD reset, TX macro clocks, swr2 init/enum, WCD init + read-back,
 *           MIC BIAS3/4 off at the end.
 *   M3 (3): M2 + one stream at boot (TX_CODEC_DMA_TX_3, 2 ch), ~1 s of reads, peak/RMS per channel in the log, closed.
 *   M4 (4): M2 at boot; the stream is opened on the first capture-pin start, closed on stop (Windows endpoint).
 * Guards: no LPASS macro / swr2 / LPI MMIO before both HW votes are ACKed (non-zero handle) and both TX clocks are ACKed;
 * every SWR write is bounded (<= 20 ms: two FIFO waits of <= 10 ms); every step has a time budget and the whole boot run
 * <= 5 s (MIC_RUN_MS); any failure -> "mic: abort at <step>",
 * everything the mic opened is released, speakers keep working. No PMIC write (pmc_bob_stub only logs). ---------------- */
#define AFE_CMD_HW_VOTE         0x000100F4u   /* q6afe.c:47 AFE_CMD_REMOTE_LPASS_CORE_HW_VOTE_REQUEST */
#define AFE_RSP_HW_VOTE         0x000100F5u   /* q6afe.c:48 ..._RSP_..., payload word 0 = client handle */
#define AFE_CMD_HW_DEVOTE       0x000100F6u   /* q6afe.c:49 */
#define AFE_HW_MACRO_BLOCK      0x3u          /* q6afe.h:144 Q6AFE_LPASS_CORE_HW_MACRO_BLOCK */
#define AFE_HW_DCODEC_BLOCK     0x4u          /* q6afe.h:145 Q6AFE_LPASS_CORE_HW_DCODEC_BLOCK */
#define AFE_CLK_TX_CORE_MCLK    0x30Cu        /* q6afe.h:136 */
#define AFE_CLK_TX_CORE_NPL     0x30Du        /* q6afe.h:137 */
#define MIC_CLK_HZ              19200000u     /* lpass-tx-macro.c:208 MCLK_FREQ, :2319-2320 (mclk and npl) */
#define TLMM_SOUTH_PHYS         0x0F500000ULL
#define WCD_RST_PIN             32u           /* sm8250-xiaomi-pipa.dts:234 reset-gpios = <&tlmm 32 GPIO_ACTIVE_LOW> */
#define TXMACRO_PHYS            0x03220000ULL /* sm8250.dtsi txmacro@3220000 */
#define SWR2_PHYS               0x03230000ULL /* sm8250.dtsi swr2 soundwire@3230000 (iface clock = txmacro) */
#define VAMACRO_PHYS            0x03370000ULL /* sm8250.dtsi vamacro codec@3370000 */
#define LPASS_TLMM_PHYS         0x033C0000ULL /* sm8250.dtsi lpass_tlmm pinctrl@33c0000 */
#define MACRO_SIZE              0x1000u
#define SWR_SIZE                0x2000u
#define LPASS_TLMM_SIZE         0x10000u
#define MIC_CAP_BYTES           49152u
#define MIC_RD_BYTES            3840u         /* 960 stereo frames = 20 ms */
#define MIC_STEP_MS             1000u
#define MIC_MEASURE_MS          2000u
#define MIC_MEASURE_READS       50u
/* qcom SoundWire master (drivers/soundwire/qcom.c) */
#define SWRM_CMD_FIFO_WR_CMD    0x300u
#define SWRM_CMD_FIFO_RD_CMD    0x304u
#define SWRM_CMD_FIFO_STATUS    0x30Cu        /* qcom.c:78-79: bits 20:16 RD count, 12:8 WR count */
#define SWRM_CMD_FIFO_RD_FIFO   0x318u
#define SCP_STAT                0x0044u       /* sdw_registers.h:93, bit6 = CURR_BANK (:96) */

static u32 g_mic_h_macro, g_mic_h_dcodec;
static BOOLEAN g_mic_held_macro, g_mic_held_dcodec, g_mic_clk_mclk, g_mic_clk_npl;
static BOOLEAN g_mic_codec_ok, g_mic_stream_on, g_mic_micb_on;
static BOOLEAN g_cap_unmap_unconfirmed;   /* re-review Z2: an ASM CAP UNMAP got no ACK - buffer freed only after elish_adsp_stop */
static BOOLEAN g_mic_close_lost;          /* re-review Z1: a capture close (sent with a wait) got no answer this teardown */
static BOOLEAN g_mic_apr_noreply;         /* last mic_apr with a wait: no answer at all (not: answered with an error) */
static BOOLEAN g_mic_txm_on, g_mic_vam_on;       /* review F7: TX / VA macro clock bits set by M2 (cleared on teardown) */
static u64 g_mic_deadline_us;                    /* review F8: end of the whole boot-time mic_run (0 = none, M4 at runtime) */

#define MIC_RUN_MS              5000u         /* review F8: mic_run total <= 5 s (+ at most one APR wait + teardown) */

typedef struct { u64 t0; u32 ms; const char *step; } MIC_BUDGET;

static void mic_budget_start(MIC_BUDGET *b, const char *step, u32 ms) { b->t0 = elish_now_us(); b->ms = ms; b->step = step; }

static BOOLEAN mic_budget_ok(const MIC_BUDGET *b)
{
    u64 now = elish_now_us(), used = (now - b->t0) / 1000ull;
    if (g_mic_deadline_us && now > g_mic_deadline_us) {
        elish_log("mic: %s total mic budget %u ms exceeded\n", b->step, MIC_RUN_MS);
        return FALSE;
    }
    if (used <= b->ms) return TRUE;
    elish_log("mic: %s budget %u ms exceeded (%u ms)\n", b->step, b->ms, (u32)used);
    return FALSE;
}

/* 1.0.7.7: QPC in us (elish_now_us moves only with the timer tick, up to 15.6 ms). Any IRQL. */
static u64 mic_qpc_us(void)
{
    LARGE_INTEGER f, c = KeQueryPerformanceCounter(&f);
    u64 hz = (u64)f.QuadPart, t = (u64)c.QuadPart;
    return hz ? (t / hz) * 1000000ull + (t % hz) * 1000000ull / hz : 0;
}

/* APR wait for teardown commands: none once the mic_run deadline has passed (review F8) */
static u32 mic_td_wait(u32 wait) { return (g_mic_deadline_us && elish_now_us() > g_mic_deadline_us) ? 0u : wait; }

/* 1.0.7.8 D1: end of the running M4 open / close (elish_now_us), under g_cap_lock. 0 everywhere else (boot run, MicStage 0..3,
 * playback): then both helpers below are the plain 1.0.7.6 calls. */
static u64 g_m4_dl;
#define M4_OPEN_US   2000000ull     /* all ADSP commands of one capture start */
#define M4_CLOSE_US  1000000ull     /* all ADSP commands of one capture close */
#define M4_SEND_US    200000ull     /* one READ_V2 (send only)                */

static BOOLEAN cap_apr(u8 svc, u16 port, u32 op, const void *pay, u32 len, u32 ms, ELISH_APR_ANSWER *ans)
{
    u64 dl = g_m4_dl, one;
    u32 kind = op == ASM_CMD_MAP ? PMC_LT_MAP : op == ASM_CMD_UNMAP ? PMC_LT_UNMAP : op == ADM_CMD_OPEN_V5 ? PMC_LT_COPP : 0u, tok;
    if (dl == 0) return elish_adsp_apr(svc, port, 0, op, pay, len, ms, ans);
    tok = kind ? pmc_lt_token(kind, (u32)InterlockedCompareExchange(&g_late_gen, 0, 0)) : 0u;   /* 1.0.8.0 */
    one = elish_now_us();
    if (one >= dl) return FALSE;                 /* time is up: not sent, counts as unanswered */
    one += (u64)ms * 1000ull;
    return elish_adsp_apr_dl(svc, port, tok, op, pay, len, ms, ans, one < dl ? one : dl);
}

static PMC_OWE g_owe;                       /* 1.0.8.0: see pipa_mic.h; under g_cap_lock, MicStage 4 only */

/* 1.0.8.0: a capture command of a runtime open that got no answer at all may still be carried out later */
static BOOLEAN cap_unanswered(const ELISH_APR_ANSWER *a) { return g_mic_stage >= 4u && a->opcode == 0u; }

/* apr_cmd for the capture stream: the same status rule, bounded by g_m4_dl */
static BOOLEAN cap_cmd(const char *what, u8 svc, u16 port, u32 op, const void *pay, u32 len, u32 wanted, ELISH_APR_ANSWER *out)
{
    ELISH_APR_ANSWER local;
    if (g_m4_dl == 0) return apr_cmd(what, svc, port, op, pay, len, wanted, out);
    if (!out) out = &local;
    if (!cap_apr(svc, port, op, pay, len, 1000, out)) {
        elish_log("sound: %s (op 0x%x) TIMEOUT\n", what, op);
        return FALSE;
    }
    if (out->opcode == APR_BASIC_RSP && out->words[0] == op) {
        if (out->words[1] != 0) elish_log("sound: %s REFUSED err=%u\n", what, out->words[1]);
        return out->words[1] == 0 && wanted == 0;
    }
    return wanted != 0 && out->opcode == wanted;
}

/* apr_cmd with a caller-chosen wait (review F7). wait 0 = send only (TRUE = sent). Status rule as apr_cmd. */
static BOOLEAN mic_apr(const char *what, u8 svc, u16 port, u32 op, const void *pay, u32 len, u32 wanted, u32 wait, ELISH_APR_ANSWER *out)
{
    ELISH_APR_ANSWER local;
    g_mic_apr_noreply = FALSE;
    if (wait == 0u) return elish_adsp_apr(svc, port, 0, op, pay, len, 0, NULL);
    if (!out) out = &local;
    if (!cap_apr(svc, port, op, pay, len, wait, out)) {
        g_mic_apr_noreply = TRUE;
        elish_log("sound: %s (op 0x%x) TIMEOUT\n", what, op);
        return FALSE;
    }
    if (out->opcode == APR_BASIC_RSP && out->words[0] == op) {
        if (out->words[1] != 0) elish_log("sound: %s REFUSED err=%u\n", what, out->words[1]);
        return out->words[1] == 0 && wanted == 0;
    }
    return wanted != 0 && out->opcode == wanted;
}

/* HW WRITE (ADSP AFE APR): LPASS core HW vote (no register). */
static BOOLEAN mic_vote(u32 block, u32 *handle, BOOLEAN *held)
{
    #pragma pack(push, 1)
    struct { u32 block_id; char name[8]; } v = { 0, "pipamic" };
    #pragma pack(pop)
    ELISH_APR_ANSWER a;
    v.block_id = block;
    *handle = 0;
    if (!elish_adsp_apr(APR_SVC_AFE, 0, 0, AFE_CMD_HW_VOTE, &v, sizeof(v), 1000, &a)) {
        elish_log("mic: vote block %u TIMEOUT\n", block);
        return FALSE;
    }
    if (a.opcode != AFE_RSP_HW_VOTE) {
        elish_log("mic: vote block %u refused op=0x%x w0=0x%x w1=%u\n", block, a.opcode, a.words[0], a.words[1]);
        return FALSE;
    }
    *held = TRUE;
    *handle = a.words[0];
    if (*handle == 0) elish_log("mic: vote block %u ACK with handle 0 - no MMIO, no devote possible\n", block);
    return *handle != 0;
}

/* HW WRITE (ADSP AFE APR): devote; never with handle 0 (review F7). wait 0 = fire and forget (as 1.0.6.6 close_hw). */
static void mic_devote(u32 block, u32 handle, u32 wait)
{
    struct { u32 id, h; } d = { block, handle };
    ELISH_APR_ANSWER a;
    BOOLEAN got;
    if (handle == 0) return;
    got = elish_adsp_apr(APR_SVC_AFE, 0, 0, AFE_CMD_HW_DEVOTE, &d, sizeof(d), wait, wait ? &a : NULL);
    if (wait) elish_log("mic: devote block %u h=0x%x got=%u op=0x%x st=%u\n", block, handle, got, got ? a.opcode : 0, got ? a.words[1] : 0);
}

/* HW WRITE (ADSP AFE APR): AFE_PARAM_ID_CLOCK_SET (q6afe.c:86, struct :525-532), attr 1 = COUPLE_NO (q6afe.h:150, the
 * attribute sm8250.dtsi gives the txmacro clocks). Same packet layout as afe_tdm_clock. wait 0 = send only. */
static BOOLEAN mic_afe_clk(u32 id, u32 en, const char *what, u32 wait)
{
    #pragma pack(push, 1)
    struct { u32 mod, param; u16 sz, rsv; } hdr;
    struct { u32 ver, id, hz; u16 attr, root; u32 en; } clk = { 1, 0, MIC_CLK_HZ, AFE_CLK_ATTR_COUPLE_NO, 0, 0 };
    #pragma pack(pop)
    u8 pkt[64];
    clk.id = id;
    clk.en = en;
    RtlZeroMemory(pkt, sizeof(pkt));
    *(u32 *)pkt = (u32)(sizeof(hdr) + sizeof(clk));
    hdr.mod = AFE_MOD_CLOCK; hdr.param = AFE_PARAM_CLOCK; hdr.sz = sizeof(clk); hdr.rsv = 0;
    RtlCopyMemory(pkt + 16, &hdr, sizeof(hdr));
    RtlCopyMemory(pkt + 16 + sizeof(hdr), &clk, sizeof(clk));
    return mic_apr(what, APR_SVC_AFE, 0, AFE_SVC_SET_PARAM, pkt, 16 + sizeof(hdr) + sizeof(clk), 0, wait, NULL);
}

static void mic_td_fill(PMC_TD *t, BOOLEAN adsp_ok)
{
    t->adsp_ok = adsp_ok ? 1 : 0;
    t->stream = (g_mic_stream_on || g_cap_stream_open || g_cap_copp_open || g_cap_afe_on || g_cap_mapped ||
                 (g_cap_dma_va && !g_cap_unmap_unconfirmed)) ? 1 : 0;   /* Z2: an unconfirmed buffer waits for close_hw */
    t->micb = g_mic_micb_on ? 1 : 0;
    t->txm = (g_mic_txm_on || g_mic_vam_on) ? 1 : 0;
    t->clk_mclk = g_mic_clk_mclk ? 1 : 0;
    t->clk_npl = g_mic_clk_npl ? 1 : 0;
    t->held_macro = g_mic_held_macro ? 1 : 0;
    t->held_dcodec = g_mic_held_dcodec ? 1 : 0;
    t->h_macro = g_mic_h_macro;
    t->h_dcodec = g_mic_h_dcodec;
}

/* LPASS macro / swr2 MMIO allowed now (votes + clocks held, ADSP assumed up) */
static BOOLEAN mic_mmio_alive(void)
{
    PMC_TD t;
    mic_td_fill(&t, TRUE);
    return pmc_mmio_alive(&t) ? TRUE : FALSE;
}

static void mic_do(u32 act, BOOLEAN adsp_ok, u32 wait);

typedef struct { u32 wait; } MIC_TD_CTX;
static void mic_td_fill_cb(void *c, PMC_TD *t, int ok) { UNREFERENCED_PARAMETER(c); mic_td_fill(t, ok ? TRUE : FALSE); }
static void mic_td_act_cb(void *c, unsigned char a, int ok) { mic_do(a, ok ? TRUE : FALSE, ((MIC_TD_CTX *)c)->wait); }
static int mic_td_lost_cb(void *c)
{
    UNREFERENCED_PARAMETER(c);
    if (!g_mic_close_lost && !elish_adsp_dead()) return 0;
    elish_log("mic: teardown: ADSP %s - FORGET only (no LPASS MMIO, no more APR waits)\n",
              g_mic_close_lost ? "did not answer a capture close" : "crashed / GLINK down");
    return 1;
}

/* Runs the pmc_teardown actions through pmc_teardown_run (pipa_mic.h, host-tested order + re-review Z1: ADSP crash
 * flag or an unanswered capture close -> FORGET only). full FALSE: stream part only (STREAM / MICB_OFF / FORGET),
 * clocks and votes stay. full TRUE: everything, then every mic flag reset (review F1). */
static void mic_teardown(BOOLEAN adsp_ok, u32 wait, BOOLEAN full)
{
    MIC_TD_CTX c;
    PMC_OPS o;
    c.wait = wait;
    o.ctx = &c; o.fill = mic_td_fill_cb; o.act = mic_td_act_cb; o.lost = mic_td_lost_cb;
    g_mic_close_lost = FALSE;
    pmc_teardown_run(&o, adsp_ok ? 1 : 0, full ? 1 : 0);
    g_mic_close_lost = FALSE;
    g_mic_stream_on = FALSE;
    g_mic_micb_on = FALSE;
    if (!full) return;
    g_mic_txm_on = g_mic_vam_on = FALSE;
    g_mic_clk_npl = g_mic_clk_mclk = FALSE;
    g_mic_held_dcodec = g_mic_held_macro = FALSE;
    g_mic_h_dcodec = g_mic_h_macro = 0;
    g_mic_codec_ok = FALSE;
}

/* Clocks off + devote (and the macro clock bits first), only what the mic itself took. adsp_ok FALSE -> nothing sent,
 * no MMIO, state cleared. wait: APR wait per command (0 = no wait, used from close_hw like 1.0.6.6). */
static void mic_release(BOOLEAN adsp_ok, u32 wait)
{
    mic_teardown(adsp_ok, wait, TRUE);
}

/* ---- SoundWire command FIFO (swr2, WCD9380 TX slave = dev 1). SWRM_REG_VAL_PACK (qcom.c:125): data<<24 | dev<<20 |
 *      id<<16 | reg. ---- */
typedef struct { volatile u8 *swr; u32 wid; u8 rid; u32 nwr, werr; } MIC_SWR;

static BOOLEAN mic_swr_idle(volatile u8 *swr)
{
    for (u32 t = 0; t < 100u; t++) {             /* <= 10 ms per wait; a write waits twice (before + after) = <= 20 ms */
        if (((elish_rd32(swr, SWRM_CMD_FIFO_STATUS) >> 8) & 0x1Fu) == 0u) return TRUE;
        elish_spin_us(100);
    }
    return FALSE;
}

/* HW WRITE (SWR slave register via swr2 FIFO) */
static void mic_swr_wr(MIC_SWR *s, u16 reg, u8 v)
{
    if (!mic_swr_idle(s->swr)) s->werr++;
    s->wid = (s->wid < 14u) ? (s->wid + 1u) : 1u;
    elish_wr32(s->swr, SWRM_CMD_FIFO_WR_CMD, (u32)reg | (s->wid << 16) | (1u << 20) | ((u32)v << 24));
    if (!mic_swr_idle(s->swr)) s->werr++;
    elish_spin_us(150);
    s->nwr++;
}

/* Read one slave byte: value, or 0x100 when no answer within 3 ms (1.0.6.6 returned 0xFF = a valid value). */
static u32 swr_rd_byte(volatile u8 *swr, u16 reg, u8 *cid_io)
{
    u8 cid = *cid_io;
    cid = (cid < 14u) ? (u8)(cid + 1u) : 1u;
    *cid_io = cid;
    /* Drain stale RX FIFO */
    for (u32 d = 0; d < 16u && (((elish_rd32(swr, SWRM_CMD_FIFO_STATUS) >> 16) & 0x1Fu) > 0u); d++) {
        (void)elish_rd32(swr, SWRM_CMD_FIFO_RD_FIFO);
    }
    elish_wr32(swr, SWRM_CMD_FIFO_RD_CMD, (u32)reg | ((u32)cid << 16) | (1u << 20) | (1u << 24));
    for (u32 t = 0; t < 60u; t++) {
        elish_spin_us(50);
        if (((elish_rd32(swr, SWRM_CMD_FIFO_STATUS) >> 16) & 0x1Fu) > 0u) {
            u32 v = elish_rd32(swr, SWRM_CMD_FIFO_RD_FIFO);
            if (((v >> 8) & 0xFu) == cid) return v & 0xFFu;
        }
    }
    return 0x100u;
}

static u32 mic_swr_rd(MIC_SWR *s, u16 reg) { return swr_rd_byte(s->swr, reg, &s->rid); }

/* table writes; returns the number of read-back mismatches (rb rows) */
static u32 mic_swr_table(MIC_SWR *s, const PMC_WR *t, u32 n, const char *tag, BOOLEAN readback)
{
    u32 bad = 0, total = 0;
    for (u32 i = 0; i < n; i++) {
        mic_swr_wr(s, t[i].reg, t[i].val);
        if (t[i].ms) elish_sleep_ms(t[i].ms);
    }
    if (!readback) return 0;
    for (u32 i = 0; i < n; i++) {
        if (!t[i].rb) continue;
        total++;
        u32 v = mic_swr_rd(s, t[i].reg);
        if (v != t[i].val) { bad++; elish_log("mic: %s rb 0x%04x=0x%x exp=0x%02x\n", tag, t[i].reg, v, t[i].val); }
    }
    elish_log("mic: %s rb mismatches=%u/%u werr=%u\n", tag, bad, total, s->werr);
    return bad;
}

/* Broadcast bank switch (SCP_FRAMECTRL_B0 0x60 / _B1 0x70, value (row 50 -> idx 1) << 3 | (col 16 -> idx 7) = 0x0F as the
 * master frame shape 0x101C) and check: FIFO drained and SCP_STAT.CURR_BANK of dev 1 = new bank. FALSE -> caller aborts
 * before any AFE START. HW WRITE (SWR broadcast). */
static BOOLEAN mic_bank_switch(MIC_SWR *s, u32 bank)
{
    elish_wr32(s->swr, 0x208u, elish_rd32(s->swr, 0x200u));            /* clear stale interrupt status */
    elish_wr32(s->swr, SWRM_CMD_FIFO_WR_CMD, (bank ? 0x0070u : 0x0060u) | (0xFu << 16) | (0xFu << 20) | (0x0Fu << 24));
    BOOLEAN idle = mic_swr_idle(s->swr);
    elish_sleep_ms(10);
    u32 st = mic_swr_rd(s, SCP_STAT);
    BOOLEAN ok = idle && st < 0x100u && (((st >> 6) & 1u) == bank);
    elish_log("mic: bank switch -> %u fifo_idle=%u scp_stat=0x%x msts=0x%x %s\n", bank, idle, st,
              elish_rd32(s->swr, 0x104Cu), ok ? "ok" : "FAILED");
    return ok;
}

/* reads only: log non-zero 32-bit registers of [from, to], 4 per line */
static void mic_dump(volatile u8 *base, const char *tag, u32 from, u32 to)
{
    for (u32 o = from; o <= to; o += 16u) {
        u32 v[4];
        for (u32 k = 0; k < 4u; k++) v[k] = (o + 4u * k <= to) ? elish_rd32(base, o + 4u * k) : 0u;
        if (v[0] | v[1] | v[2] | v[3]) elish_log("mic: M1 %s %04x: %x %x %x %x\n", tag, o, v[0], v[1], v[2], v[3]);
    }
}

static BOOLEAN mic_abort(const char *where);
static void mic_stream_close(void);

/* review F3: swr2's iface clock is the txmacro output clock (sm8250.dtsi swr2 clocks = <&txmacro>): no swr2 MMIO unless
 * TX macro MCLK_CONTROL bit0 and SWR_CONTROL bit0 read back as 1. */
static BOOLEAN mic_swr_clock_ok(const char *who)
{
    volatile u8 *txm = (volatile u8 *)elish_map_io(TXMACRO_PHYS, MACRO_SIZE, FALSE);
    u32 mclk, swrc;
    if (!txm) return FALSE;
    mclk = elish_rd32(txm, 0x0000u);
    swrc = elish_rd32(txm, 0x0008u);
    elish_unmap_io((void *)txm, MACRO_SIZE);
    if ((mclk & 1u) && (swrc & 1u)) return TRUE;
    elish_log("mic: %s txm mclk=0x%x swr=0x%x - swr2 clock off, no swr2 access\n", who, mclk, swrc);
    return FALSE;
}

/* M1: votes + TX clocks, then reads only (no MMIO write). swr2 is NOT read here: its iface clock is the txmacro output
 * clock (sm8250.dtsi swr2 clocks = <&txmacro>), which is off until M2 step 4. */
static BOOLEAN mic_m1(u32 stage)
{
    MIC_BUDGET b;
    mic_budget_start(&b, "M1", MIC_STEP_MS);
    elish_log("mic: stage %u begin (M1)\n", stage);
    BOOLEAN vm = mic_vote(AFE_HW_MACRO_BLOCK, &g_mic_h_macro, &g_mic_held_macro);
    BOOLEAN vd = vm && mic_budget_ok(&b) && mic_vote(AFE_HW_DCODEC_BLOCK, &g_mic_h_dcodec, &g_mic_held_dcodec);
    if (vd && mic_budget_ok(&b)) g_mic_clk_mclk = mic_afe_clk(AFE_CLK_TX_CORE_MCLK, 1, "mic CLK mclk on", 1000);
    if (g_mic_clk_mclk && mic_budget_ok(&b)) g_mic_clk_npl = mic_afe_clk(AFE_CLK_TX_CORE_NPL, 1, "mic CLK npl on", 1000);
    elish_log("mic: M1 vote macro=0x%x dcodec=0x%x clk tx=%u npl=%u\n", g_mic_h_macro, g_mic_h_dcodec, g_mic_clk_mclk, g_mic_clk_npl);
    if (!vm || !vd || !g_mic_clk_mclk || !g_mic_clk_npl || !mic_budget_ok(&b)) return mic_abort("M1 votes/clocks");

    volatile u8 *tlmm_s = (volatile u8 *)elish_map_io(TLMM_SOUTH_PHYS, TLMM_SIZE, FALSE);
    if (tlmm_s) {
        elish_log("mic: M1 gpio32 cfg=0x%x io=0x%x\n", elish_rd32(tlmm_s, GPIO_CFG(WCD_RST_PIN)), elish_rd32(tlmm_s, GPIO_IO(WCD_RST_PIN)));
        elish_unmap_io((void *)tlmm_s, TLMM_SIZE);
    }
    volatile u8 *lpi = (volatile u8 *)elish_map_io(LPASS_TLMM_PHYS, LPASS_TLMM_SIZE, FALSE);
    if (lpi) {
        elish_log("mic: M1 lpi p0=0x%x p1=0x%x p2=0x%x\n", elish_rd32(lpi, 0x0000u), elish_rd32(lpi, 0x1000u), elish_rd32(lpi, 0x2000u));
        elish_unmap_io((void *)lpi, LPASS_TLMM_SIZE);
    }
    volatile u8 *vam = (volatile u8 *)elish_map_io(VAMACRO_PHYS, MACRO_SIZE, FALSE);
    if (vam) {
        mic_dump(vam, "vam", 0x0000u, 0x0080u);
        elish_log("mic: M1 vam mclk=0x%x fs=0x%x top=0x%x tx0=0x%x tx1=0x%x\n", elish_rd32(vam, 0x0000u), elish_rd32(vam, 0x0004u),
                  elish_rd32(vam, 0x0080u), elish_rd32(vam, 0x0400u), elish_rd32(vam, 0x0480u));
        elish_unmap_io((void *)vam, MACRO_SIZE);
    }
    volatile u8 *txm = (volatile u8 *)elish_map_io(TXMACRO_PHYS, MACRO_SIZE, FALSE);
    if (txm) {
        elish_log("mic: M1 txm mclk=0x%x fs=0x%x swr=0x%x\n", elish_rd32(txm, 0x0000u), elish_rd32(txm, 0x0004u), elish_rd32(txm, 0x0008u));
        mic_dump(txm, "txm", 0x0000u, 0x0110u);
        mic_dump(txm, "txm", 0x0400u, 0x04ACu);
        elish_unmap_io((void *)txm, MACRO_SIZE);
    }
    if (!mic_budget_ok(&b)) return mic_abort("M1 reads");
    if (stage == 1u) {
        mic_release(TRUE, 1000);
        elish_log("mic: M1 devote ok\n");
    }
    elish_log("mic: stage %u M1 end rc=1\n", stage);
    return TRUE;
}

/* M2: codec init, no stream. Writes are marked W2.x. */
static BOOLEAN mic_m2(u32 stage)
{
    MIC_BUDGET b;
    mic_budget_start(&b, "M2", MIC_STEP_MS);
    elish_log("mic: stage %u M2 begin\n", stage);

    /* 1. LPI TLMM pins 0..2 (TX SWR clk/data0/data1) to function 1: 1.0.6.6 values, no Fedora reference yet (R0). */
    volatile u8 *lpi = (volatile u8 *)elish_map_io(LPASS_TLMM_PHYS, LPASS_TLMM_SIZE, FALSE);
    if (!lpi) return mic_abort("M2 lpi map");
    {
        static const u32 lpi_cfg[3] = { 0x04u, 0x06u, 0x06u };
        u32 pre[3];
        for (u32 p = 0; p < 3u; p++) { pre[p] = elish_rd32(lpi, p * 0x1000u); elish_wr32(lpi, p * 0x1000u, lpi_cfg[p]); }
        elish_dsb();
        elish_log("mic: M2 lpi p0 0x%x->0x%x p1 0x%x->0x%x p2 0x%x->0x%x\n", pre[0], elish_rd32(lpi, 0x0000u),
                  pre[1], elish_rd32(lpi, 0x1000u), pre[2], elish_rd32(lpi, 0x2000u));
        elish_unmap_io((void *)lpi, LPASS_TLMM_SIZE);
    }

    /* 2. VA fsgen as va_clk_rsc_fs_gen_request (lpass-va-macro.c:458-470). VA TX0/TX1_PATH_CTL are NOT written
     *    (Fedora 0x04, ref 1747/1779 = reset value; 1.0.6.6 wrote 0x24). */
    volatile u8 *vam = (volatile u8 *)elish_map_io(VAMACRO_PHYS, MACRO_SIZE, FALSE);
    if (!vam) return mic_abort("M2 vam map");
    elish_wr32(vam, 0x0000u, elish_rd32(vam, 0x0000u) | 1u);                 /* MCLK_CONTROL EN (:458-460); ref 1491 */
    elish_wr32(vam, 0x0004u, elish_rd32(vam, 0x0004u) | 3u);                 /* FS_CNT EN + COUNTER_CLR (:462-464) */
    elish_wr32(vam, 0x0004u, (elish_rd32(vam, 0x0004u) & ~3u) | 1u);         /* FS_CNT EN, CLR off (:465-467); ref 1492 */
    elish_wr32(vam, 0x0080u, elish_rd32(vam, 0x0080u) | 2u);                 /* TOP_CFG0 FS_BROADCAST_EN (:469-471); ref 1523 */
    g_mic_vam_on = TRUE;                                                       /* teardown clears MCLK/FS EN (review F7) */
    elish_log("mic: M2 vam mclk=0x%x fs=0x%x top=0x%x\n", elish_rd32(vam, 0x0000u), elish_rd32(vam, 0x0004u), elish_rd32(vam, 0x0080u));
    elish_unmap_io((void *)vam, MACRO_SIZE);

    /* 3. WCD9380 reset pulse on GPIO32 (ACTIVE_LOW): low 20 ms, high, 20 ms. CFG: function 0 (GPIO) + output enable,
     *    pull and drive strength kept. */
    volatile u8 *tlmm_s = (volatile u8 *)elish_map_io(TLMM_SOUTH_PHYS, TLMM_SIZE, FALSE);
    if (!tlmm_s) return mic_abort("M2 tlmm map");
    {
        u32 cfg0 = elish_rd32(tlmm_s, GPIO_CFG(WCD_RST_PIN)), io0 = elish_rd32(tlmm_s, GPIO_IO(WCD_RST_PIN));
        elish_wr32(tlmm_s, GPIO_IO(WCD_RST_PIN), 0u);
        elish_wr32(tlmm_s, GPIO_CFG(WCD_RST_PIN), (cfg0 & ~0x3Cu) | CFG_OUTPUT);
        elish_sleep_ms(20);
        elish_wr32(tlmm_s, GPIO_IO(WCD_RST_PIN), 2u);
        elish_sleep_ms(20);
        elish_log("mic: M2 gpio32 cfg 0x%x->0x%x io 0x%x->0x%x (reset pulsed)\n", cfg0, elish_rd32(tlmm_s, GPIO_CFG(WCD_RST_PIN)),
                  io0, elish_rd32(tlmm_s, GPIO_IO(WCD_RST_PIN)));
        elish_unmap_io((void *)tlmm_s, TLMM_SIZE);
    }

    /* 4. TX macro clocks: tx_macro_mclk_enable (lpass-tx-macro.c:619-628) + SWR clock reset/enable (:2346-2349). */
    volatile u8 *txm = (volatile u8 *)elish_map_io(TXMACRO_PHYS, MACRO_SIZE, FALSE);
    if (!txm) return mic_abort("M2 txm map");
    g_mic_txm_on = TRUE;                                         /* teardown clears SWR/FS/MCLK EN (review F7) */
    elish_wr32(txm, 0x0090u, elish_rd32(txm, 0x0090u) | 1u);    /* TOP_CSR_FREQ_MCLK 9.6 MHz before MCLK EN (:621, review F2); ref 1035 */
    elish_wr32(txm, 0x0000u, elish_rd32(txm, 0x0000u) | 1u);    /* MCLK_CONTROL EN; ref 999 */
    elish_wr32(txm, 0x0004u, elish_rd32(txm, 0x0004u) | 1u);    /* FS_CNT_CONTROL EN; ref 1000 */
    elish_wr32(txm, 0x0008u, 2u);                                /* SWR_CONTROL reset */
    elish_sleep_ms(1);
    elish_wr32(txm, 0x0008u, 1u);                                /* SWR_CONTROL clk en; ref 1001 */
    elish_log("mic: M2 txm freq=0x%x mclk=0x%x fs=0x%x swr=0x%x\n", elish_rd32(txm, 0x0090u), elish_rd32(txm, 0x0000u),
              elish_rd32(txm, 0x0004u), elish_rd32(txm, 0x0008u));
    elish_unmap_io((void *)txm, MACRO_SIZE);
    if (!mic_budget_ok(&b)) return mic_abort("M2 clocks");
    if (!mic_swr_clock_ok("M2")) return mic_abort("M2 txm MCLK/SWR clock not on");   /* review F3: swr2 iface clock */

    /* 5. swr2 master init + enumeration (1.0.6.6 sequence, swr2 only; swr1 / RX macro dropped). */
    volatile u8 *swr = (volatile u8 *)elish_map_io(SWR2_PHYS, SWR_SIZE, FALSE);
    if (!swr) return mic_abort("M2 swr2 map");
    MIC_SWR s = { swr, 0, 0, 0, 0 };
    elish_log("mic: M2 swr2 pre ver=0x%x params=0x%x csts=0x%x msts=0x%x slv=0x%x\n", elish_rd32(swr, 0x00u), elish_rd32(swr, 0x100u),
              elish_rd32(swr, 0x14u), elish_rd32(swr, 0x104Cu), elish_rd32(swr, 0x1090u));
    elish_wr32(swr, 0x101Cu, (1u << 3) | 7u);                    /* MCP_FRAME_CTRL_BANK0 (qcom.c:89): 50 rows x 16 cols */
    elish_wr32(swr, 0x500u, 1u);                                 /* ENUMERATOR_CFG (qcom.c:86): auto enumeration */
    elish_wr32(swr, 0x1048u, pmc_mcp_cfg(elish_rd32(swr, 0x1048u)));    /* MCP_CFG NO_PINGS = 0x1f (qcom.c:851-853, review F4) */
    elish_wr32(swr, 0x1044u, 2u);                                /* MCP_BUS_CTRL (qcom.c:92): bus clock start */
    elish_wr32(swr, 0x314u, 0x80000007u);                        /* CMD_FIFO_CFG (qcom.c:80): retries 7 + continue */
    elish_wr32(swr, 0x04u, elish_rd32(swr, 0x04u) | 3u);         /* COMP_CFG (qcom.c:35): IRQ level + enable */
    elish_sleep_ms(50);
    u32 slv = elish_rd32(swr, 0x1090u);
    elish_log("mic: M2 swr2(TX) csts=0x%x msts=0x%x slv_sts=0x%x\n", elish_rd32(swr, 0x14u), elish_rd32(swr, 0x104Cu), slv);
    for (u32 m = 0; m < 4u; m++) {
        u32 id1 = elish_rd32(swr, 0x530u + 8u * m), id2 = elish_rd32(swr, 0x534u + 8u * m);   /* qcom.c:87 */
        if (id1 || id2) elish_log("mic: M2 swr2 dev[%u] id1=0x%08x id2=0x%08x\n", m, id1, id2);
    }
    if ((slv & 0xCu) == 0u) { elish_unmap_io((void *)swr, SWR_SIZE); return mic_abort("M2 enumeration (dev 1 absent)"); }
    elish_wr32(swr, 0x208u, elish_rd32(swr, 0x200u));            /* clear stale interrupts */
    elish_log("mic: M2 wcd pre slp=0x%x mux=0x%x ch2=0x%x id=0x%x.0x%x\n", mic_swr_rd(&s, 0x3103u), mic_swr_rd(&s, 0x3127u),
              mic_swr_rd(&s, 0x300Fu), mic_swr_rd(&s, 0x3401u), mic_swr_rd(&s, 0x3404u));

    /* 6-9. WCD io_init + TX path + MIC BIAS3/4 (pipa_mic.h pmc_wcd_init), read-back of every register written. */
    u32 bad = mic_swr_table(&s, pmc_wcd_init, PMC_N(pmc_wcd_init), "M2", TRUE);
    g_mic_micb_on = TRUE;
    /* 10. MIC BIAS3/4 EN off until a stream needs them. */
    mic_swr_table(&s, pmc_micb_off, PMC_N(pmc_micb_off), "M2 micb off", FALSE);
    g_mic_micb_on = FALSE;
    u32 werr = s.werr;
    elish_unmap_io((void *)swr, SWR_SIZE);
    if (werr) return mic_abort("M2 SWR write FIFO timeout");
    if (!mic_budget_ok(&b)) return mic_abort("M2 codec init");
    g_mic_codec_ok = TRUE;
    elish_log("mic: stage %u M2 end rc=1 mismatches=%u\n", stage, bad);
    return TRUE;
}

/* Programs the slave/master data ports (pipa_mic.h pmc_dp_* / pmc_mp_*) with checked bank switches. Only ch BIT(1) of
 * DP1 (ADC2) and DP2 (ADC4) is enabled (wcd938x-sdw.c:36-39), master ports 2/3 with EN_CHAN 0x02 and HCTRL 0xF0
 * (review F5/F6). No PREPARECTRL write (simple_ch_prep_sm ports). */
static BOOLEAN mic_ports(MIC_SWR *s)
{
    u32 i;
    /* 1. bank 1 transport: slave DP1/DP2 + master ports 2/3 */
    for (i = 0; i < PMC_N(pmc_dp_bank1); i++) mic_swr_wr(s, pmc_dp_bank1[i].reg, pmc_dp_bank1[i].val);
    for (i = 0; i < PMC_N(pmc_mp_bank1); i++) elish_wr32(s->swr, pmc_mp_bank1[i].off, pmc_mp_bank1[i].val);
    /* 2. bank switch -> 1 (checked) */
    if (!mic_bank_switch(s, 1u)) return FALSE;
    u32 ps1 = mic_swr_rd(s, 0x0104u), ps2 = mic_swr_rd(s, 0x0204u);   /* DPn_PREPARESTATUS, read only */
    /* 3. bank 0 transport + ChannelEn 0x02 */
    for (i = 0; i < PMC_N(pmc_dp_bank0); i++) mic_swr_wr(s, pmc_dp_bank0[i].reg, pmc_dp_bank0[i].val);
    for (i = 0; i < PMC_N(pmc_mp_bank0); i++) elish_wr32(s->swr, pmc_mp_bank0[i].off, pmc_mp_bank0[i].val);
    /* 4. bank switch -> 0 (checked) */
    if (!mic_bank_switch(s, 0u)) return FALSE;
    elish_log("mic: ports dp1ps=0x%x dp2ps=0x%x dp1b0=0x%x dp2b0=0x%x p2=0x%x p3=0x%x h2=0x%x h3=0x%x werr=%u\n", ps1, ps2,
              mic_swr_rd(s, 0x0120u), mic_swr_rd(s, 0x0220u), elish_rd32(s->swr, 0x1224u), elish_rd32(s->swr, 0x1324u),
              elish_rd32(s->swr, 0x1234u), elish_rd32(s->swr, 0x1334u), s->werr);
    return s->werr == 0u;
}

/* PMIC stub: BOB / LDO are NOT touched by this driver. */
static void pmc_bob_stub(void)
{
    elish_log("mic: no signal on both channels - MIC BIAS supply (BOB/LDO) would need a PMIC vote: NEEDS OPUS REVIEW + OWNER Y (nothing done)\n");
}

/* Opens the capture stream (M3 at boot, M4 on the capture pin): MIC BIAS3/4 on, TX macro, data ports, ASM map,
 * AFE TX_CODEC_DMA_TX_3 (2 ch mask 0x3, then 1 ch mask 0x1), START, ADM/ASM read session. FALSE -> everything closed. */
static BOOLEAN mic_stream_open(const char *who)
{
    MIC_BUDGET b;
    mic_budget_start(&b, who, MIC_STEP_MS);
    if (!g_mic_codec_ok || !mic_mmio_alive()) return FALSE;
    if (elish_adsp_dead()) { elish_log("mic: %s ADSP crashed / GLINK down - no stream\n", who); return FALSE; }   /* re-review Z1 */
    if (g_cap_dma_va) { elish_log("mic: %s previous capture buffer not released - no stream\n", who); return FALSE; }
    if (!mic_swr_clock_ok(who)) return FALSE;                                                                  /* review F3 */
    if (!smmu_setup_audio_bypass()) { elish_log("mic: %s SMMU SID 0x1801 not routed\n", who); return FALSE; }   /* L wrapper */
    InterlockedIncrement(&g_late_gen);          /* 1.0.8.0: nothing is owed here; answers for the last map say nothing any more */

    volatile u8 *swr = (volatile u8 *)elish_map_io(SWR2_PHYS, SWR_SIZE, FALSE);
    if (!swr) return FALSE;
    MIC_SWR s = { swr, 0, 0, 0, 0 };
    g_mic_micb_on = TRUE;
    u32 mb = mic_swr_table(&s, pmc_micb_on, PMC_N(pmc_micb_on), "micb on", TRUE);

    volatile u8 *txm = (volatile u8 *)elish_map_io(TXMACRO_PHYS, MACRO_SIZE, FALSE);
    u32 tbad = 0;
    if (txm) {
        for (u32 i = 0; i < PMC_N(pmc_txm_stream); i++) elish_wr32(txm, pmc_txm_stream[i].off, pmc_txm_stream[i].val);
        for (u32 i = 0; i < PMC_N(pmc_txm_stream); i++) {
            u32 v = elish_rd32(txm, pmc_txm_stream[i].off);
            if (v != pmc_txm_stream[i].val) { tbad++; elish_log("mic: txm rb 0x%04x=0x%x exp=0x%x\n", pmc_txm_stream[i].off, v, pmc_txm_stream[i].val); }
        }
        elish_unmap_io((void *)txm, MACRO_SIZE);
    }
    elish_log("mic: %s micb rb=%u txm rb mismatches=%u/%u\n", who, mb, tbad, PMC_N(pmc_txm_stream));
    BOOLEAN ports = txm && mic_ports(&s);
    elish_unmap_io((void *)swr, SWR_SIZE);
    if (!ports || !mic_budget_ok(&b)) { elish_log("mic: %s ports not ready - no AFE START\n", who); mic_stream_close(); return FALSE; }

    PHYSICAL_ADDRESS low = { 0 }, high, bound = { 0 };
    high.QuadPart = 0xFFFFFFFFLL;
    g_cap_dma_va = (u8 *)MmAllocateContiguousMemorySpecifyCache(MIC_CAP_BYTES, low, high, bound, MmNonCached);
    if (!g_cap_dma_va) { mic_stream_close(); return FALSE; }
    RtlZeroMemory(g_cap_dma_va, MIC_CAP_BYTES);
    g_cap_dma_dsp_addr = (u64)MmGetPhysicalAddress(g_cap_dma_va).QuadPart | AUDIO_STREAM_BITS;

    #pragma pack(push, 1)
    struct { u16 pool, regions; u32 prop; u32 lo, hi, sz; } cmap = { 3, 1, 0, (u32)g_cap_dma_dsp_addr, (u32)(g_cap_dma_dsp_addr >> 32), MIC_CAP_BYTES };
    struct { u32 mod, param; u16 sz, rsv; } hdr;
    struct { u32 ver, rate; u16 bits, fmt, ch, ch_mask; } cdc = { 1, RATE, 16, 0, 2, 3 };   /* q6afe.c:507-514 */
    #pragma pack(pop)
    ELISH_APR_ANSWER cans;
    RtlZeroMemory(&cans, sizeof(cans));
    if (!cap_cmd("ASM CAP MAP", APR_SVC_ASM, 0, ASM_CMD_MAP, &cmap, sizeof(cmap), ASM_RSP_MAP, &cans)) {
        /* 1.0.7.7 M4: no answer at all -> the DSP may have mapped the buffer later: keep it until the ADSP stops (Z2) */
        if (cap_unanswered(&cans)) { g_cap_unmap_unconfirmed = TRUE; g_owe.items |= PMC_OW_MAP; g_owe.have_map = 0; g_owe.map_refused = 0; }
        mic_stream_close();
        return FALSE;
    }
    g_cap_mapped = TRUE; g_cap_map_handle = cans.words[0];

    static const struct { u16 ch, mask; } tries[2] = { { 2u, 3u }, { 1u, 1u } };   /* DEC0+DEC1 as Fedora hw_params, then DEC0 */
    BOOLEAN accepted = FALSE;
    u8 pkt[64];
    for (u32 k = 0; k < 2u && !accepted; k++) {
        cdc.ch = tries[k].ch; cdc.ch_mask = tries[k].mask;
        RtlZeroMemory(pkt, sizeof(pkt));
        *(u16 *)pkt = AFE_PORT_TX_CDC_DMA3;
        *(u16 *)(pkt + 2) = (u16)(sizeof(hdr) + sizeof(cdc));
        hdr.mod = AFE_MOD_I2S; hdr.param = AFE_PARAM_CDC_DMA; hdr.sz = sizeof(cdc); hdr.rsv = 0;
        RtlCopyMemory(pkt + 16, &hdr, sizeof(hdr));
        RtlCopyMemory(pkt + 16 + sizeof(hdr), &cdc, sizeof(cdc));
        ELISH_APR_ANSWER ans;
        RtlZeroMemory(&ans, sizeof(ans));
        accepted = cap_apr(APR_SVC_AFE, 0, AFE_CMD_SET_PARAM2, pkt, 16 + sizeof(hdr) + sizeof(cdc), 1000, &ans) &&
                   ans.opcode == APR_BASIC_RSP && ans.words[0] == AFE_CMD_SET_PARAM2 && ans.words[1] == 0;
        elish_log("mic: probe port=0x%x ch=%u mask=0x%x %s (err=%u)\n", AFE_PORT_TX_CDC_DMA3, (u32)cdc.ch, (u32)cdc.ch_mask,
                  accepted ? "ACCEPTED" : "refused", ans.words[1]);
    }
    if (!accepted) { mic_stream_close(); return FALSE; }
    g_cap_port = AFE_PORT_TX_CDC_DMA3;
    g_cap_ch = cdc.ch;
    u16 st[2] = { AFE_PORT_TX_CDC_DMA3, 0 };
    RtlZeroMemory(&cans, sizeof(cans));
    if (!cap_cmd("AFE CDC_DMA START", APR_SVC_AFE, 0, AFE_CMD_START, st, sizeof(st), 0, &cans)) {
        if (cap_unanswered(&cans)) g_cap_afe_on = TRUE;        /* 1.0.8.0: the port may run -> the close sends STOP */
        mic_stream_close();
        return FALSE;
    }
    g_cap_afe_on = TRUE;

    u16 ch = g_cap_ch;
    #pragma pack(push, 1)
    struct { u16 flags, mode, ep1, ep2; u32 topo; u16 ch, bits; u32 rate; u8 chmap[8]; } copen = {
        0, 2, AFE_PORT_TX_CDC_DMA3, 0xffff, 0x00010312u, ch, 16, RATE, { 1, (u8)(ch > 1 ? 2 : 0), 0, 0, 0, 0, 0, 0 }
    };
    struct { u32 mat, sess; u16 sid, copps; u16 copp[2]; } croute = { 1, 1, SESSION_CAP, 1, { 0, 0 } };
    struct { u32 flags, src, topo, enc; u16 bits, rsv; } crd = { 0, 0, 0x00010C68u, 0x00010DA5u, 16, 0 };
    struct {
        u32 param_id, param_size, frames_per_buf, enc_cfg_blk_size;
        u16 ch, bits; u32 rate; u16 is_sig, rsv; u8 chmap[8];
    } enc = { ASM_PARAM_ENC_CFG, 28u, 0u, 20u, ch, 16u, RATE, 1u, 0u, { 1, (u8)(ch > 1 ? 2 : 0), 0, 0, 0, 0, 0, 0 } };
    #pragma pack(pop)
    u32 run[3] = { 0, 0, 0 };
    if (!cap_cmd("ADM CAP OPEN", APR_SVC_ADM, AFE_PORT_TX_CDC_DMA3, ADM_CMD_OPEN_V5, &copen, sizeof(copen), ADM_RSP_OPEN_V5, &cans) ||
        cans.words[0] != 0) { mic_stream_close(); return FALSE; }
    g_cap_copp_open = TRUE; g_cap_copp = cans.words[1] & 0xffffu;
    croute.copp[0] = (u16)g_cap_copp;
    RtlZeroMemory(&cans, sizeof(cans));
    if (!cap_cmd("ASM CAP OPEN_RD", APR_SVC_ASM, STREAM_PORT_CAP, ASM_CMD_OPEN_RD_V3, &crd, sizeof(crd), 0, &cans)) {
        if (cap_unanswered(&cans)) g_cap_stream_open = TRUE;   /* 1.0.8.0: the session may exist -> the close sends CLOSE */
        mic_stream_close();
        return FALSE;
    }
    g_cap_stream_open = TRUE;
    if (!cap_cmd("ADM CAP ROUTE", APR_SVC_ADM, 0, ADM_CMD_ROUTE_V5, &croute, sizeof(croute), 0, NULL) ||
        !cap_cmd("ASM CAP ENC", APR_SVC_ASM, STREAM_PORT_CAP, ASM_CMD_ENCDEC_CFG, &enc, sizeof(enc), 0, NULL) ||
        !cap_cmd("ASM CAP RUN", APR_SVC_ASM, STREAM_PORT_CAP, ASM_CMD_RUN_V2, run, sizeof(run), 0, NULL)) { mic_stream_close(); return FALSE; }
    volatile u8 *swa = (volatile u8 *)elish_map_io(SWR2_PHYS, SWR_SIZE, FALSE);
    if (swa) {
        elish_log("mic: post_afe swr2 csts=0x%x msts=0x%x slv=0x%x p2=0x%x p3=0x%x\n", elish_rd32(swa, 0x14u), elish_rd32(swa, 0x104Cu),
                  elish_rd32(swa, 0x1090u), elish_rd32(swa, 0x1224u), elish_rd32(swa, 0x1324u));
        elish_unmap_io((void *)swa, SWR_SIZE);
    }
    g_mic_stream_on = TRUE;
    elish_log("mic: %s stream open port=0x%x ch=%u (%u ms)\n", who, AFE_PORT_TX_CDC_DMA3, (u32)ch, (u32)((elish_now_us() - b.t0) / 1000ull));
    return TRUE;
}

/* re-review Z1: one capture close command; after the first one with a wait that got no answer, nothing more is sent */
static BOOLEAN mic_cap_close_cmd(const char *what, u8 svc, u16 port, u32 op, const void *pay, u32 len, u32 sw, BOOLEAN *gone)
{
    BOOLEAN r;
    if (*gone) { elish_log("mic: %s not sent (ADSP not answering)\n", what); return FALSE; }
    r = mic_apr(what, svc, port, op, pay, len, 0, sw, NULL);
    if (sw && g_mic_apr_noreply) *gone = TRUE;
    return r;
}

/* re-review Z2: capture buffer ownership after a stream close (pmc_cap_stream_close, host-tested) */
static void mic_cap_settle(BOOLEAN unmap_acked, const char *who)
{
    PMC_CAP c;
    c.mapped = g_cap_mapped ? 1 : 0; c.unconfirmed = g_cap_unmap_unconfirmed ? 1 : 0; c.buf = g_cap_dma_va ? 1 : 0;
    if (pmc_cap_stream_close(&c, unmap_acked ? 1 : 0)) {
        MmFreeContiguousMemorySpecifyCache(g_cap_dma_va, MIC_CAP_BYTES, MmNonCached);
        g_cap_dma_va = NULL;
    }
    if (g_mic_stage >= 4u && g_cap_mapped && c.unconfirmed) { g_owe.items |= PMC_OW_MAP; g_owe.map = g_cap_map_handle; g_owe.have_map = 1; }   /* 1.0.8.0 */
    if (c.unconfirmed && !g_cap_unmap_unconfirmed) elish_log("mic: %s: ASM unmap unconfirmed - capture buffer kept until ADSP stop\n", who);
    g_cap_mapped = FALSE;
    g_cap_unmap_unconfirmed = c.unconfirmed ? TRUE : FALSE;
}

/* One teardown action of pmc_teardown (pipa_mic.h). wait: APR wait (0 = send only); after the mic_run deadline 0. */
static void mic_do(u32 act, BOOLEAN adsp_ok, u32 wait)
{
    u32 w = mic_td_wait(wait);
    switch (act) {
    case PMC_A_STREAM: {
        u32 sw = mic_td_wait(wait ? wait : 250u);   /* the capture session is closed with an answer when possible */
        BOOLEAN gone = FALSE, acked = FALSE;
        u32 owe = 0;                                /* 1.0.8.0: gone after a command = that command got no answer / was not sent */
        if (g_cap_stream_open) { mic_cap_close_cmd("ASM CAP CLOSE", APR_SVC_ASM, STREAM_PORT_CAP, ASM_CMD_CLOSE, NULL, 0, sw, &gone); g_cap_stream_open = FALSE; if (gone) owe |= PMC_OW_STREAM; }
        if (g_cap_copp_open)   { mic_cap_close_cmd("ADM CAP CLOSE", APR_SVC_ADM, (u16)g_cap_copp, ADM_CMD_CLOSE_V5, NULL, 0, sw, &gone); g_cap_copp_open = FALSE; if (gone) { owe |= PMC_OW_COPP; g_owe.copp = g_cap_copp; } }
        if (g_cap_afe_on)      { u16 st[2] = { g_cap_port, 0 }; mic_cap_close_cmd("AFE CAP STOP", APR_SVC_AFE, 0, AFE_CMD_STOP, st, sizeof(st), sw, &gone); g_cap_afe_on = FALSE; if (gone) owe |= PMC_OW_AFE; }
        if (g_cap_mapped) {
            u32 h = g_cap_map_handle;
            acked = mic_cap_close_cmd("ASM CAP UNMAP", APR_SVC_ASM, 0, ASM_CMD_UNMAP, &h, sizeof(h), sw, &gone) && sw;
            if (!acked) { owe |= PMC_OW_MAP; g_owe.map_refused = gone ? 0 : 1; }     /* the item itself: mic_cap_settle */
        }
        if (g_mic_stage >= 4u && owe) {
            g_owe.items |= owe;
            elish_log("mic: close not confirmed by the ADSP, owed 0x%x - the next capture start repeats it\n", g_owe.items);
        }
        mic_cap_settle(acked, "stream close");   /* Z2: free only after a confirmed unmap; otherwise close_hw after ADSP stop */
        g_mic_close_lost = gone;                 /* Z1: pmc_teardown_run re-plans with adsp_ok 0 */
        break;
    }
    case PMC_A_MICB_OFF: {
        volatile u8 *swr;
        if (!mic_swr_clock_ok("micb off")) {      /* re-review Z1: no swr2 access without its iface clock */
            elish_log("mic: teardown: MIC BIAS state left as is\n");
            break;
        }
        swr = (volatile u8 *)elish_map_io(SWR2_PHYS, SWR_SIZE, FALSE);
        if (swr) {
            MIC_SWR s = { swr, 0, 0, 0, 0 };
            mic_swr_table(&s, pmc_micb_off, PMC_N(pmc_micb_off), "micb off", FALSE);
            elish_unmap_io((void *)swr, SWR_SIZE);
        }
        break;
    }
    case PMC_A_FORGET:
        /* no APR, no MMIO: capture session flags dropped; a mapped buffer counts as unconfirmed (Z2) */
        g_cap_stream_open = g_cap_copp_open = g_cap_afe_on = FALSE;
        if (g_cap_mapped) g_owe.map_refused = 0;
        mic_cap_settle(FALSE, "forget");
        elish_log("mic: teardown without LPASS MMIO (clocks/votes/ADSP gone) - MIC BIAS state left as is\n");
        break;
    case PMC_A_MACRO_OFF: {
        if (g_mic_txm_on) {
            volatile u8 *txm = (volatile u8 *)elish_map_io(TXMACRO_PHYS, MACRO_SIZE, FALSE);
            if (txm) {
                elish_wr32(txm, 0x0008u, elish_rd32(txm, 0x0008u) & ~1u);   /* SWR_CLK_EN 0 (lpass-tx-macro.c:2171-2172) */
                elish_wr32(txm, 0x0004u, elish_rd32(txm, 0x0004u) & ~1u);   /* FS_CNT EN 0 (:641-642) */
                elish_wr32(txm, 0x0000u, elish_rd32(txm, 0x0000u) & ~1u);   /* MCLK EN 0 (:643-644) */
                elish_unmap_io((void *)txm, MACRO_SIZE);
            }
        }
        if (g_mic_vam_on) {
            volatile u8 *vam = (volatile u8 *)elish_map_io(VAMACRO_PHYS, MACRO_SIZE, FALSE);
            if (vam) {
                elish_wr32(vam, 0x0000u, elish_rd32(vam, 0x0000u) & ~1u);   /* VA MCLK EN 0 (lpass-va-macro.c:473-474) */
                elish_wr32(vam, 0x0004u, elish_rd32(vam, 0x0004u) & ~1u);   /* VA FS_CNT EN 0 (:476-477) */
                elish_unmap_io((void *)vam, MACRO_SIZE);
            }
        }
        g_mic_txm_on = g_mic_vam_on = FALSE;
        break;
    }
    case PMC_A_CLK_OFF:
        if (g_mic_clk_npl)  mic_afe_clk(AFE_CLK_TX_CORE_NPL, 0, "mic CLK npl off", w);
        if (g_mic_clk_mclk) mic_afe_clk(AFE_CLK_TX_CORE_MCLK, 0, "mic CLK mclk off", w);
        g_mic_clk_npl = g_mic_clk_mclk = FALSE;
        break;
    case PMC_A_DEVOTE:
        if (g_mic_held_dcodec) mic_devote(AFE_HW_DCODEC_BLOCK, g_mic_h_dcodec, w);
        if (g_mic_held_macro)  mic_devote(AFE_HW_MACRO_BLOCK, g_mic_h_macro, w);
        break;
    default:
        break;
    }
    UNREFERENCED_PARAMETER(adsp_ok);
}

/* Closes whatever mic_stream_open opened (ASM / ADM / AFE / map / DMA) and switches MIC BIAS3/4 off; the SWR write only
 * while clocks and votes are held (otherwise flags only). Clocks and votes stay. */
static void mic_stream_close(void)
{
    if (g_mic_stage >= 4u) g_m4_dl = elish_now_us() + M4_CLOSE_US;   /* a fresh limit also after a failed open */
    mic_teardown(TRUE, 1000, FALSE);
    g_m4_dl = 0;
}

/* 1.0.8.0: late answers -> what is still owed. The capture buffer is freed only when its map is no longer owed. */
static void mic_owe_late(void)
{
    u32 gen = (u32)InterlockedCompareExchange(&g_late_gen, 0, 0);
    if (!(g_owe.items & PMC_OW_COPP) && InterlockedExchange(&g_late_copp, 0)) { g_owe.items |= PMC_OW_COPP; g_owe.copp = g_late_copp_id; }
    if ((g_owe.items & PMC_OW_MAP) && !g_owe.have_map) {
        if ((u32)InterlockedCompareExchange(&g_late_map, 0, 0) == pmc_lt_token(PMC_LT_MAP, gen)) { g_owe.have_map = 1; g_owe.map = g_late_map_h; }
        else if ((u32)InterlockedCompareExchange(&g_late_map_no, 0, 0) == pmc_lt_token(PMC_LT_MAP, gen)) g_owe.items &= ~PMC_OW_MAP;   /* never mapped */
    }
    if ((u32)InterlockedCompareExchange(&g_late_unmap, 0, 0) == pmc_lt_token(PMC_LT_UNMAP, gen)) g_owe.items &= ~PMC_OW_MAP;
    if (!(g_owe.items & PMC_OW_MAP) && g_cap_unmap_unconfirmed) {      /* in stage 4 every unconfirmed buffer is owed (mic_cap_settle, MAP) */
        if (g_cap_dma_va) { MmFreeContiguousMemorySpecifyCache(g_cap_dma_va, MIC_CAP_BYTES, MmNonCached); g_cap_dma_va = NULL; }
        g_cap_unmap_unconfirmed = FALSE;
        elish_log("mic: capture buffer released, the ADSP confirmed\n");
    }
}

/* HW (ADSP APR): the owed rest of an earlier close: the same four commands with the same payloads, each at most once per
 * call, within g_m4_dl. TRUE = nothing owed. After an unanswered command nothing is sent for MIC_OWE_PAUSE_US, however often
 * a program asks; therefore such a refused start is no failed capture (three of those switch the microphone off until the
 * reboot, and a program that retries quickly would use them up within one pause of the ADSP). Under g_cap_lock, no capture
 * stream open. */
#define MIC_OWE_PAUSE_US 5000000ull
static BOOLEAN mic_owe_settle(void)
{
    static u64 not_before;
    u32 it;
    mic_owe_late();
    if (!g_owe.items) return TRUE;
    if (elish_adsp_dead() || elish_now_us() < not_before) return FALSE;
    while ((it = pmc_owe_next(&g_owe)) != 0u) {
        ELISH_APR_ANSWER a;
        u16 st[2] = { AFE_PORT_TX_CDC_DMA3, 0 };
        u32 h = g_owe.map, op = ASM_CMD_UNMAP;
        BOOLEAN got;
        RtlZeroMemory(&a, sizeof(a));
        if (it == PMC_OW_STREAM)    { op = ASM_CMD_CLOSE;    got = cap_apr(APR_SVC_ASM, STREAM_PORT_CAP, op, NULL, 0, 1000, &a); }
        else if (it == PMC_OW_COPP) { op = ADM_CMD_CLOSE_V5; got = cap_apr(APR_SVC_ADM, (u16)g_owe.copp, op, NULL, 0, 1000, &a); }
        else if (it == PMC_OW_AFE)  { op = AFE_CMD_STOP;     got = cap_apr(APR_SVC_AFE, 0, op, st, sizeof(st), 1000, &a); }
        else                          got = cap_apr(APR_SVC_ASM, 0, op, &h, sizeof(h), 1000, &a);
        elish_log("mic: owed close 0x%x: answer=%u op=0x%x st=%u\n", it, got, a.opcode, a.words[1]);
        if (!pmc_owe_done(&g_owe, it, got, got && a.opcode == APR_BASIC_RSP && a.words[0] == op && a.words[1] == 0)) {
            not_before = elish_now_us() + MIC_OWE_PAUSE_US;
            break;
        }
    }
    mic_owe_late();
    return g_owe.items == 0u;
}

/* M3: one stream at boot, ~1 s of reads, peak/RMS per channel (no audio in the log), close. */
static BOOLEAN mic_m3(void)
{
    if (!mic_stream_open("M3")) return mic_abort("M3 stream open");
    MIC_BUDGET b;
    mic_budget_start(&b, "M3 reads", MIC_MEASURE_MS);
    PMC_STAT ps;
    RtlZeroMemory(&ps, sizeof(ps));
    u32 ok = 0, fail = 0, ch = g_cap_ch;
    for (u32 i = 0; i < MIC_MEASURE_READS && mic_budget_ok(&b); i++) {
        u32 rd[5] = { (u32)g_cap_dma_dsp_addr, (u32)(g_cap_dma_dsp_addr >> 32), g_cap_map_handle, MIC_RD_BYTES, 0u };
        ELISH_APR_ANSWER a;
        if (!elish_adsp_apr(APR_SVC_ASM, STREAM_PORT_CAP, READ_TOKEN | 0u, ASM_CMD_READ_V2, rd, sizeof(rd), 250, &a) ||
            a.opcode != ASM_EVT_RD_DONE_V2 || a.words[0] != 0) { fail++; continue; }
        u32 bytes = (a.words[4] && a.words[4] <= MIC_RD_BYTES) ? a.words[4] : MIC_RD_BYTES;   /* enc_framesize */
        pmc_stat_add(&ps, (const short *)g_cap_dma_va, bytes / (2u * ch), ch);
        ok++;
    }
    elish_log("mic: M3 reads ok=%u fail=%u ch=%u ch0 peak=%u rms=%u clip=%u ch1 peak=%u rms=%u clip=%u\n", ok, fail, ch,
              ps.peak[0], pmc_stat_rms(&ps, 0), ps.clip[0], ps.peak[1], pmc_stat_rms(&ps, 1), ps.clip[1]);
    if (ok && ps.peak[0] == 0 && ps.peak[1] == 0) pmc_bob_stub();
    mic_stream_close();
    elish_log("mic: stage 3 M3 end rc=%u\n", ok ? 1u : 0u);
    return TRUE;
}

static BOOLEAN mic_abort(const char *where)
{
    elish_log("mic: abort at %s (speakers unaffected)\n", where);
    mic_release(TRUE, 1000);   /* stream, MIC BIAS, macro clock bits, AFE clocks, votes - in this order (pmc_teardown) */
    g_mic_ready = FALSE;
    return FALSE;
}

static u32 param_dword(const WCHAR *name, u32 def);

/* elish_sound_open, after elish_speaker_prepare: MicEnable (one read); MicStage only when MicEnable == 1. */
static void mic_run(void)
{
    u32 en = param_dword(L"MicEnable", 0);
    u32 stage = (en == 1u) ? pmc_stage(1, en, 1, param_dword(L"MicStage", 0)) : PMC_STAGE_OFF;
    g_mic_stage = stage;
    if (stage == PMC_STAGE_OFF) {
        elish_log("mic: off (MicEnable=%u%s)\n", en, en == 1u ? ", MicStage absent/invalid" : "");
        return;
    }
    /* review F8: the whole boot-time run (M1..M3) <= MIC_RUN_MS; every step budget also checks this deadline, and the
     * teardown after it sends without waiting. elish_sound_wait_ready (25 s) is never starved. */
    g_mic_deadline_us = elish_now_us() + (u64)MIC_RUN_MS * 1000ull;
    if (mic_m1(stage) && stage != 1u && mic_m2(stage)) {
        if (stage == 3u) mic_m3();
        else if (stage == 4u) { g_mic_ready = TRUE; elish_log("mic: M4 armed - stream opens with the capture pin\n"); }
    }
    elish_log("mic: run done in %u ms\n", (u32)((elish_now_us() + (u64)MIC_RUN_MS * 1000ull - g_mic_deadline_us) / 1000ull));
    g_mic_deadline_us = 0;
}

/* pipa (12 Dec) bisect switches: an (empty) file of this name in System32\drivers\pipa-audio */
/* pipa port: existence only. v2 read the file through elish_load_fw(), which rejects size 0, so an EMPTY flag file
 * counted as ABSENT (flag_noaudio / flag_norails silently ignored). Now any file of that name sets the flag. */
BOOLEAN elish_flag(const char *name)
{
    WCHAR wpath[96];
    static const WCHAR prefix[] = L"\\SystemRoot\\System32\\drivers\\pipa-audio\\";
    SIZE_T p = 0, i = 0;
    while (prefix[p]) { wpath[p] = prefix[p]; p++; }
    while (name[i] && p + 1 < 96) { wpath[p++] = (WCHAR)(u8)name[i++]; }
    wpath[p] = 0;
    UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK io; HANDLE h;
    RtlInitUnicodeString(&u, wpath);
    InitializeObjectAttributes(&oa, &u, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenFile(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &io,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE))) {
        ZwClose(h);
        elish_log("sound: flag %s set\n", name);
        return TRUE;
    }
    return FALSE;
}

/* pipa: cold-start attempts (pipa_coldstart.h). Default 1 = one AUTH_AND_RESET, no PAS_SHUTDOWN + re-init in one boot. */
static volatile LONG g_cold_attempts = PCS_DEFAULT;
static volatile long g_cold_used;
static int  cs_stop(void *c) { (void)c; return InterlockedCompareExchange(&g_init_stop, 0, 0) != 0; }
static void cs_close_hw(void *c) { (void)c; elish_sound_close_hw(); }
static void cs_sleep(void *c, unsigned ms) { (void)c; elish_sleep_ms(ms); }
static int  cs_adsp_start(void *c) { (void)c; return elish_adsp_start() ? 1 : 0; }
static void cs_log_retry(void *c, unsigned k, unsigned n, unsigned ms) { (void)c; elish_log("sound: full ADSP cold-start retry %u/%u (wait %ums)...\n", k, n, ms); }

/* 1.0.6.3: boot marker Services\PipaAudio\Parameters\Volatile\ColdStartUsed (REG_OPTION_VOLATILE, gone at reboot) =
 * elish_adsp_start calls made in this boot, kept across driver unload/reload (pipa_coldstart.h). PASSIVE_LEVEL only
 * (init thread). The service key path is copied in DriverEntry (RegistryPath does not outlive it). */
static WCHAR g_svc_buf[256];
static UNICODE_STRING g_svc_path;
static const WCHAR g_cs_marker[] = L"ColdStartUsed";

static NTSTATUS cs_open_svc(HANDLE *hs, ACCESS_MASK acc)
{
    OBJECT_ATTRIBUTES oa;
    *hs = NULL;
    if (!g_svc_path.Length) return STATUS_OBJECT_NAME_NOT_FOUND;
    InitializeObjectAttributes(&oa, &g_svc_path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    return ZwOpenKey(hs, acc, &oa);
}

/* 1.0.6.5: services\<svc>\Parameters\<name> as REG_DWORD; absent / other type -> def. Read only, PASSIVE_LEVEL. */
static u32 param_dword(const WCHAR *name, u32 def)
{
    OBJECT_ATTRIBUTES oa; UNICODE_STRING sub, val; HANDLE hs = NULL, hp = NULL; ULONG got = 0; u32 v = def;
    union { KEY_VALUE_PARTIAL_INFORMATION i; UCHAR b[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8]; } kv;
    RtlZeroMemory(&kv, sizeof(kv));
    if (!NT_SUCCESS(cs_open_svc(&hs, KEY_READ))) return def;
    RtlInitUnicodeString(&sub, L"Parameters");
    InitializeObjectAttributes(&oa, &sub, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, hs, NULL);
    if (NT_SUCCESS(ZwOpenKey(&hp, KEY_READ, &oa))) {
        RtlInitUnicodeString(&val, name);
        if (NT_SUCCESS(ZwQueryValueKey(hp, &val, KeyValuePartialInformation, &kv, sizeof(kv), &got)) &&
            kv.i.Type == REG_DWORD && kv.i.DataLength == sizeof(u32))
            RtlCopyMemory(&v, kv.i.Data, sizeof(u32));
        ZwClose(hp);
    }
    ZwClose(hs);
    return v;
}

static u16 param_tdm_delay(void)
{
    u32 d = param_dword(L"TdmDataDelay", 0);
    return (u16)(d <= 1u ? d : 0u);   /* only 0 (Fedora) and 1 (1.0.6.4) are tested values */
}

/* 1.0.6.6 Parameters\TdmClkAttr: clk_attri of the TER_TDM_IBIT CLOCK_SET. Default 4 (INVERT_COUPLE_NO):
 *  - Linux pipa (sm8250-xiaomi-pipa, the Fedora reference): sound/soc/qcom/qdsp6/q6afe-dai.c:472-476, the TDM
 *    set_sysclk (q6tdm_ops :684) sends Q6AFE_LPASS_CLK_ATTRIBUTE_INVERT_COUPLE_NO for every TDM IBIT/EBIT clock;
 *  - Android pipa (YumeMichi/kernel_xiaomi_pipa @aeb7e463): techpack/audio/asoc/msm-dai-q6-v2.c:432-437 static
 *    tdm_clk_set.clk_attri = INVERT_COUPLE_NO, reset to it at :7843; the pipa DT does not override it;
 *  - 1.0.6.5 and the v2 port send 1 (COUPLE_NO) - no source for that value.
 * Only 1 and 4 are accepted; anything else -> 4. */
static u16 param_tdm_clk_attr(void)
{
    u32 a = param_dword(L"TdmClkAttr", AFE_CLK_ATTR_INVERT_COUPLE_NO);
    return (u16)((a == AFE_CLK_ATTR_COUPLE_NO || a == AFE_CLK_ATTR_INVERT_COUPLE_NO) ? a : AFE_CLK_ATTR_INVERT_COUPLE_NO);
}

/* 1.0.6.4 / 1.0.7.3 (review): KeyFlagsInformation (= 5 in KEY_INFORMATION_CLASS, wdm.h KEY_FLAGS_INFORMATION):
 * KeyFlags bit 0 = the key is volatile. Local layout so the build does not depend on the header spelling. */
typedef struct { ULONG Wow64Flags; ULONG KeyFlags; ULONG ControlFlags; } PIPA_KEY_FLAGS;
#define PIPA_KEY_FLAGS_CLASS   ((KEY_INFORMATION_CLASS)5)
#define PIPA_KEY_FLAG_VOLATILE 0x1u

/* 1 = volatile, 0 = NOT volatile, -1 = unknown (query failed) */
static int cs_key_volatile(HANDLE hk)
{
    PIPA_KEY_FLAGS kf; ULONG got = 0; NTSTATUS st;
    RtlZeroMemory(&kf, sizeof(kf));
    st = ZwQueryKey(hk, PIPA_KEY_FLAGS_CLASS, &kf, sizeof(kf), &got);
    if (!NT_SUCCESS(st) || got < 2u * sizeof(ULONG)) {
        elish_log("sound: boot marker: key flags query 0x%x (len %u) - volatility unknown\n", (unsigned)st, (unsigned)got);
        return -1;
    }
    return (kf.KeyFlags & PIPA_KEY_FLAG_VOLATILE) ? 1 : 0;
}

/* value in hk: 0 = absent, n = REG_DWORD n, PCS_BOOT_BAD = present but malformed / read error */
static unsigned cs_marker_query(HANDLE hk)
{
    UNICODE_STRING val; ULONG got = 0; NTSTATUS st; u32 v = 0;
    union { KEY_VALUE_PARTIAL_INFORMATION i; UCHAR b[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8]; } kv;
    RtlZeroMemory(&kv, sizeof(kv));
    RtlInitUnicodeString(&val, g_cs_marker);
    st = ZwQueryValueKey(hk, &val, KeyValuePartialInformation, &kv, sizeof(kv), &got);
    if (st == STATUS_OBJECT_NAME_NOT_FOUND) return 0;
    if (!NT_SUCCESS(st) || kv.i.Type != REG_DWORD || kv.i.DataLength != sizeof(u32)) return PCS_BOOT_BAD;
    RtlCopyMemory(&v, kv.i.Data, sizeof(u32));
    return (v == PCS_BOOT_BAD) ? PCS_BOOT_BAD : v;
}

static unsigned cs_boot_get(void *c)
{
    OBJECT_ATTRIBUTES oa; UNICODE_STRING sub; HANDLE hs = NULL, hv = NULL; NTSTATUS st; unsigned n;
    (void)c;
    st = cs_open_svc(&hs, KEY_READ);
    if (!NT_SUCCESS(st)) { elish_log("sound: boot marker: service key open 0x%x - no start\n", (unsigned)st); return PCS_BOOT_BAD; }
    RtlInitUnicodeString(&sub, L"Parameters\\Volatile");
    InitializeObjectAttributes(&oa, &sub, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, hs, NULL);
    st = ZwOpenKey(&hv, KEY_READ | DELETE, &oa);
    ZwClose(hs);
    if (st == STATUS_OBJECT_NAME_NOT_FOUND || st == STATUS_OBJECT_PATH_NOT_FOUND) n = 0;
    else if (!NT_SUCCESS(st)) n = PCS_BOOT_BAD;
    else {
        int vol = cs_key_volatile(hv);
        if (vol == 1) n = cs_marker_query(hv);
        else if (vol == 0) {
            /* a NON-volatile Parameters\Volatile (made by hand / offline reg load): its value would outlive the reboot and
             * keep audio off for good. Our own key is always created volatile and cs_boot_mark refuses to write into a
             * non-volatile one, so this value is not from a start in this boot: delete the key, count 0. */
            st = ZwDeleteKey(hv);
            elish_log("sound: boot marker key Volatile is NOT volatile - deleted (0x%x), counted as no start in this boot\n", (unsigned)st);
            n = NT_SUCCESS(st) ? 0 : PCS_BOOT_BAD;
        } else n = PCS_BOOT_BAD;
        ZwClose(hv);
    }
    if (n == PCS_BOOT_BAD) elish_log("sound: boot marker Volatile\\ColdStartUsed unreadable (0x%x) - no start\n", (unsigned)st);
    else elish_log("sound: boot marker Volatile\\ColdStartUsed=%u (ADSP starts already made in this boot)\n", n);
    return n;
}

static int cs_boot_mark(void *c, unsigned n)
{
    OBJECT_ATTRIBUTES oa; UNICODE_STRING sub, val; HANDLE hs = NULL, hp = NULL, hv = NULL;
    NTSTATUS st; ULONG disp = 0; u32 v = (u32)n; unsigned rb = PCS_BOOT_BAD;
    (void)c;
    st = cs_open_svc(&hs, KEY_CREATE_SUB_KEY | KEY_QUERY_VALUE);
    if (NT_SUCCESS(st)) {
        RtlInitUnicodeString(&sub, L"Parameters");
        InitializeObjectAttributes(&oa, &sub, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, hs, NULL);
        st = ZwCreateKey(&hp, KEY_CREATE_SUB_KEY | KEY_QUERY_VALUE, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, &disp);
        ZwClose(hs);
    }
    if (NT_SUCCESS(st)) {
        RtlInitUnicodeString(&sub, L"Volatile");
        InitializeObjectAttributes(&oa, &sub, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, hp, NULL);
        st = ZwCreateKey(&hv, KEY_SET_VALUE | KEY_QUERY_VALUE, &oa, 0, NULL, REG_OPTION_VOLATILE, &disp);
        ZwClose(hp);
        /* REG_OPTION_VOLATILE only applies to a NEW key: an existing key keeps its kind. Write only into a volatile one. */
        if (NT_SUCCESS(st) && disp != REG_CREATED_NEW_KEY && cs_key_volatile(hv) != 1) {
            elish_log("sound: boot marker key Volatile exists and is not (known) volatile (disp %u) - not written\n", (unsigned)disp);
            ZwClose(hv); hv = NULL;
            st = STATUS_OBJECT_TYPE_MISMATCH;
        }
    }
    if (NT_SUCCESS(st)) {
        RtlInitUnicodeString(&val, g_cs_marker);
        st = ZwSetValueKey(hv, &val, 0, REG_DWORD, &v, sizeof(v));
        if (NT_SUCCESS(st)) rb = cs_marker_query(hv);
        ZwClose(hv);
    }
    if (!NT_SUCCESS(st) || rb != n) {
        elish_log("sound: boot marker write ColdStartUsed=%u failed (st 0x%x, readback %u) - no ADSP start\n", n, (unsigned)st, rb);
        return 0;
    }
    elish_log("sound: boot marker ColdStartUsed=%u set (volatile, disp %u) before ADSP start\n", n, (unsigned)disp);
    return 1;
}
static unsigned cs_stage(void *c)
{
    (void)c;
    if (elish_flag("flag_adsponly")) { elish_log("sound: flag_adsponly - ADSP up, no TDM port / amps\n"); return PCS_ADSPONLY; }
    elish_sleep_ms(350);
    elish_adsp_set_events(asm_events);
    if (!smmu_setup_audio_bypass() || !pins_enable()) return PCS_FATAL;
    g_tdm_delay = param_tdm_delay();
    g_tdm_clk_attr = param_tdm_clk_attr();   /* 1.0.6.6 */
    if (!afe_start()) return PCS_RETRY;
    return stream_open_hw() ? PCS_READY : PCS_RETRY;
}

/* 1.0.7.4 (pipa_audio_lockmode.h): lock mode from PipaSensors\Parameters\SensorsEnable (REG_DWORD 1), once, DriverEntry.
 * ON -> also the volatile marker <our service>\Parameters\SocLock\Aware = 1 (gone at reboot; pipa-sensors waits for it).
 * OFF -> nothing else: no named event, no registry write (1.0.6.5 path). */
static void soclock_read_mode(void)
{
    static const WCHAR sns_path[] = L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\PipaSensors\\Parameters";
    OBJECT_ATTRIBUTES oa; UNICODE_STRING p, val, sub; HANDLE hk = NULL, hs = NULL, hp = NULL, hv = NULL; ULONG got = 0, disp = 0;
    union { KEY_VALUE_PARTIAL_INFORMATION i; UCHAR b[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8]; } kv;
    int present = 0, is_dword = 0; u32 v = 0, one = 1u; NTSTATUS st;
    RtlZeroMemory(&kv, sizeof(kv));
    RtlInitUnicodeString(&p, sns_path);
    InitializeObjectAttributes(&oa, &p, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&hk, KEY_READ, &oa))) {
        RtlInitUnicodeString(&val, L"SensorsEnable");
        if (NT_SUCCESS(ZwQueryValueKey(hk, &val, KeyValuePartialInformation, &kv, sizeof(kv), &got))) {
            present = 1;
            is_dword = (kv.i.Type == REG_DWORD && kv.i.DataLength == sizeof(u32));
            if (is_dword) RtlCopyMemory(&v, kv.i.Data, sizeof(u32));
        }
        ZwClose(hk);
    }
    if (!pam_lock_mode(present, is_dword, v)) {
        InterlockedExchange(&g_pipa_soclock, 0);
        elish_log("sound: SoC IPC lock mode OFF (PipaSensors SensorsEnable present=%d dword=%d value=%u) - 1.0.6.5 path\n",
                  present, is_dword, v);
        return;
    }
    InterlockedExchange(&g_pipa_soclock, 1);
    st = cs_open_svc(&hs, KEY_CREATE_SUB_KEY | KEY_QUERY_VALUE);
    if (NT_SUCCESS(st)) {
        RtlInitUnicodeString(&sub, L"Parameters");
        InitializeObjectAttributes(&oa, &sub, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, hs, NULL);
        st = ZwCreateKey(&hp, KEY_CREATE_SUB_KEY | KEY_QUERY_VALUE, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, &disp);
        ZwClose(hs);
    }
    if (NT_SUCCESS(st)) {
        RtlInitUnicodeString(&sub, L"SocLock");
        InitializeObjectAttributes(&oa, &sub, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, hp, NULL);
        st = ZwCreateKey(&hv, KEY_SET_VALUE | KEY_QUERY_VALUE, &oa, 0, NULL, REG_OPTION_VOLATILE, &disp);
        ZwClose(hp);
        if (NT_SUCCESS(st) && disp != REG_CREATED_NEW_KEY && cs_key_volatile(hv) != 1) {
            ZwClose(hv); hv = NULL;
            st = STATUS_OBJECT_TYPE_MISMATCH;           /* a non-volatile SocLock would outlive a downgrade: never write it */
        }
    }
    if (NT_SUCCESS(st)) {
        RtlInitUnicodeString(&val, L"Aware");
        st = ZwSetValueKey(hv, &val, 0, REG_DWORD, &one, sizeof(one));
        ZwClose(hv);
    }
    elish_log("sound: SoC IPC lock mode ON (PipaSensors SensorsEnable=1): QMP/SMEM/SMMU under \\KernelObjects\\PipaSocIpcLock; "
              "marker SocLock\\Aware st=0x%x\n", (unsigned)st);
}

/* DriverEntry: services\pipa-audio\Parameters\ColdStartRetries (REG_DWORD 1..3); absent / other -> 1. */
void elish_sound_read_params(PCUNICODE_STRING regpath)
{
    OBJECT_ATTRIBUTES oa; UNICODE_STRING sub, val; HANDLE hs = NULL, hp = NULL; ULONG got = 0;
    union { KEY_VALUE_PARTIAL_INFORMATION i; UCHAR b[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8]; } kv;
    int present = 0, is_dword = 0; u32 v = 0, n;
    RtlZeroMemory(&kv, sizeof(kv));
    g_svc_path.Buffer = g_svc_buf; g_svc_path.Length = 0; g_svc_path.MaximumLength = sizeof(g_svc_buf);
    if (regpath && regpath->Length && regpath->Length <= sizeof(g_svc_buf)) RtlCopyUnicodeString(&g_svc_path, regpath);
    else elish_log("sound: service key path missing/too long - boot marker unavailable, ADSP will not start\n");
    InitializeObjectAttributes(&oa, (PUNICODE_STRING)regpath, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (regpath && NT_SUCCESS(ZwOpenKey(&hs, KEY_READ, &oa))) {
        RtlInitUnicodeString(&sub, L"Parameters");
        InitializeObjectAttributes(&oa, &sub, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, hs, NULL);
        if (NT_SUCCESS(ZwOpenKey(&hp, KEY_READ, &oa))) {
            RtlInitUnicodeString(&val, L"ColdStartRetries");
            if (NT_SUCCESS(ZwQueryValueKey(hp, &val, KeyValuePartialInformation, &kv, sizeof(kv), &got))) {
                present = 1;
                is_dword = (kv.i.Type == REG_DWORD && kv.i.DataLength == sizeof(u32));
                if (is_dword) RtlCopyMemory(&v, kv.i.Data, sizeof(u32));
            }
            ZwClose(hp);
        }
        ZwClose(hs);
    }
    n = pcs_attempts(present, is_dword, v);
    InterlockedExchange(&g_cold_attempts, (LONG)n);
    elish_log("sound: ColdStartRetries present=%d dword=%d value=%u -> attempts=%u\n", present, is_dword, v, n);
    soclock_read_mode();
}

BOOLEAN elish_sound_open(void)
{
    if (!g_play_lock_init) {
        KeInitializeMutex(&g_play_lock, 0);
        g_play_lock_init = TRUE;
    }
    if (!g_cap_lock_init) {
        KeInitializeMutex(&g_cap_lock, 0);
        KeInitializeSpinLock(&g_cap_pos_lock);
        g_cap_lock_init = TRUE;
    }
    if (g_hw_open) return TRUE;
    if (elish_flag("flag_noaudio")) { elish_log("sound: flag_noaudio - ADSP not started\n"); return FALSE; }
    elish_log("sound: pipa-audio 1.0.8.0\n");
    elish_log("sound: opening ADSP + TERTIARY TDM + 4x AW88261 (pipa)\n");
    PCS_IO cio = { NULL, cs_stop, cs_close_hw, cs_sleep, cs_adsp_start, cs_stage, cs_log_retry, cs_boot_get, cs_boot_mark };
    u32 attempts = (u32)InterlockedCompareExchange(&g_cold_attempts, 0, 0);
    elish_log("sound: ADSP cold start, attempts=%u (Parameters\\ColdStartRetries)\n", attempts);
    u32 r = pcs_run(&cio, &g_cold_used, attempts);
    if (r == PCS_ADSPONLY) return TRUE;
    if (r == PCS_USED) { elish_log("sound: ADSP cold start already done in this driver load - stop, no second init\n"); return FALSE; }
    if (r == PCS_BOOTUSED) { elish_log("sound: ADSP cold start already used in this boot (earlier driver load) - no PAS_SHUTDOWN, no AUTH; audio off until reboot\n"); return FALSE; }
    if (r == PCS_NOMARK) { elish_log("sound: no boot marker - no (further) ADSP start, no PAS_SHUTDOWN; audio off\n"); return FALSE; }
    if (r == PCS_STOP) return FALSE;
    if (r != PCS_READY) {
        elish_log("sound: ADSP cold start failed (res %u, attempts %u) - stop, no retry\n", r, attempts);
        elish_sound_close_hw();
        return FALSE;
    }
    if (!elish_speaker_prepare()) {
        elish_sound_close_hw();
        return FALSE;
    }
    mic_run();   /* 1.0.7.6: MicEnable != 1 -> one registry read, nothing else */
    g_hw_open = TRUE;
    elish_log("sound: hardware ready for WaveRT playback + capture\n");
    return TRUE;
}

void elish_adsp_watch_tick(u32 seconds);
static PETHREAD g_watch_thread;                 /* 1.0.8.0: joined in elish_sound_close, before SMEM is unmapped */
static VOID sound_watch_thread_fn(PVOID ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    LARGE_INTEGER t0, t;
    /* 1.0.8.0 Parameters\WatchIdleMs (REG_DWORD 20..1000, default 20 = as before): pause between two looks while neither a
     * playback nor a capture stream runs. For measuring what the 50 wake-ups per second cost in sleep; every command with
     * a wait and every running stream pumps GLINK itself. */
    u32 idle = param_dword(L"WatchIdleMs", 20);
    if (idle < 20u || idle > 1000u) idle = 20u;
    elish_log("sound: watch thread, WatchIdleMs=%u\n", idle);
    KeQuerySystemTime(&t0);
    while (!InterlockedCompareExchange(&g_init_stop, 0, 0)) {
        KeQuerySystemTime(&t);
        elish_adsp_watch_tick((u32)((t.QuadPart - t0.QuadPart) / 10000000ll) + 6u);
        elish_sleep_ms((g_play_thread || g_cap_thread) ? 20u : idle);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID sound_init_thread_fn(PVOID ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    /* Let SLPI / qcpep / qcsmmu finish early-boot init before first ADSP load */
    for (u32 i = 0; i < 30; i++) {
        if (InterlockedCompareExchange(&g_init_stop, 0, 0)) {
            if (g_init_event_init) KeSetEvent(&g_init_done_event, 0, FALSE);
            PsTerminateSystemThread(STATUS_SUCCESS);
            return;
        }
        elish_sleep_ms(200);
    }
    BOOLEAN ok = elish_sound_open();
    if (!ok) elish_log("sound: async background init failed\n");
    if (ok && !g_watch_thread) {   /* pipa: keep GLINK serviced + catch ADSP crashes */
        HANDLE wh;
        if (NT_SUCCESS(PsCreateSystemThread(&wh, THREAD_ALL_ACCESS, NULL, NULL, NULL, sound_watch_thread_fn, NULL))) {
            if (!NT_SUCCESS(ObReferenceObjectByHandle(wh, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_watch_thread, NULL))) {
                g_watch_thread = NULL;            /* cannot join it later: end it now, the sound works without it */
                InterlockedExchange(&g_init_stop, 1);
                ZwWaitForSingleObject(wh, FALSE, NULL);
                InterlockedExchange(&g_init_stop, 0);
            }
            ZwClose(wh);
        }
    }
    if (g_init_event_init) KeSetEvent(&g_init_done_event, 0, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

BOOLEAN elish_sound_open_async(void)
{
    if (!g_play_lock_init) {
        KeInitializeMutex(&g_play_lock, 0);
        g_play_lock_init = TRUE;
    }
    if (!g_cap_lock_init) {
        KeInitializeMutex(&g_cap_lock, 0);
        KeInitializeSpinLock(&g_cap_pos_lock);
        g_cap_lock_init = TRUE;
    }
    if (!g_init_event_init) {
        KeInitializeEvent(&g_init_done_event, NotificationEvent, FALSE);
        g_init_event_init = TRUE;
    }
    if (g_hw_open) {
        KeSetEvent(&g_init_done_event, 0, FALSE);
        return TRUE;
    }
    if (g_init_thread) return TRUE;
    InterlockedExchange(&g_init_stop, 0);
    KeClearEvent(&g_init_done_event);
    HANDLE th = NULL;
    NTSTATUS st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, sound_init_thread_fn, NULL);
    if (!NT_SUCCESS(st)) {
        elish_log("sound: async thread create failed st=0x%x, fallback sync\n", (u32)st);
        return elish_sound_open();
    }
    ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_init_thread, NULL);
    ZwClose(th);
    elish_log("sound: background async init started\n");
    return TRUE;
}

static BOOLEAN elish_sound_wait_ready(void)
{
    if (g_hw_open) return TRUE;
    if (g_init_event_init && g_init_thread) {
        LARGE_INTEGER to;
        to.QuadPart = -250000000LL; /* 25s max */
        KeWaitForSingleObject(&g_init_done_event, Executive, KernelMode, FALSE, &to);
    }
    return g_hw_open;
}

/* 1.0.6.6 per-stream counters (RAM only, playback thread; logged once at stream stop) */
typedef struct {
    u32 loops, dt_max_us, dt_gt5, dt_gt20, dt_gt40;
    u64 dt_sum_us;
    u32 q_min, q_zero, submits, refused_resub;
    u32 edges, jumps[2], jump_max[2];
    BOOLEAN have_prev;
    s16 prev[2];
    u32 st_sent, st_seen, st_n_last;
    u64 st0_wall, st0_rend, st0_sub, st1_wall, st1_rend, st1_sub;
    s64 lag_min, lag_max;
} PB_STAT;

typedef struct { u32 diag, chan; } PB_CFG;

static s16 g_pb_scratch[PERIOD_FRAMES * 2u];   /* playback thread only */

/* 1 kHz at 48 kHz = 48 samples per cycle, 10 cycles per 480-frame period: every period starts at phase 0.
 * Amplitude 8231 = -12 dBFS. */
static const s16 g_sine_1k[48] = {
    0, 1074, 2130, 3150, 4115, 5011, 5820, 6530, 7128, 7604, 7951, 8161, 8231, 8161, 7951, 7604,
    7128, 6530, 5820, 5011, 4115, 3150, 2130, 1074, 0, -1074, -2130, -3150, -4115, -5011, -5820, -6530,
    -7128, -7604, -7951, -8161, -8231, -8161, -7951, -7604, -7128, -6530, -5820, -5011, -4116, -3150, -2130, -1074
};

/* sample jump at the edge between two submitted periods, per channel: |first - previous last| above 1024 and
 * above 4x the largest step inside the new period (a step the content itself does not make) */
static void pb_edge_check(PB_STAT *ps, const s16 *x)
{
    for (u32 c = 0; c < 2u; c++) {
        u32 inner = 0;
        for (u32 f = 1; f < PERIOD_FRAMES; f++) {
            s32 d = (s32)x[2u * f + c] - (s32)x[2u * (f - 1u) + c];
            if (d < 0) d = -d;
            if ((u32)d > inner) inner = (u32)d;
        }
        if (ps->have_prev) {
            s32 j = (s32)x[c] - (s32)ps->prev[c];
            if (j < 0) j = -j;
            if ((u32)j > ps->jump_max[c]) ps->jump_max[c] = (u32)j;
            if ((u32)j > 1024u && (u32)j > 4u * inner) ps->jumps[c]++;
        }
        ps->prev[c] = x[2u * (PERIOD_FRAMES - 1u) + c];
    }
    ps->have_prev = TRUE;
    ps->edges++;
}

/* Fills DMA period p and submits it. cfg->diag 0 + ps NULL = the 1.0.6.5 path byte for byte.
 * DiagSource 1: driver sine (WaveRT data ignored), 2: zeros (DSP DTMF on top); the WaveRT read cursor and
 * g_play_pos still advance so Windows sees the stream move. */
/* 1.0.8.0: a playback command without a wait gives up after 200 ms instead of up to 5000 sleeps (a minute and more) when
 * the ADSP takes nothing: the program that stops its sound waits for this thread. A command that goes out at once goes
 * out exactly as before. */
#define PB_SEND_US 200000ull
static BOOLEAN pb_send(u32 tok, u32 op, const void *pay, u32 len)
{
    return elish_adsp_apr_dl(APR_SVC_ASM, STREAM_PORT, tok, op, pay, len, 0, NULL, elish_now_us() + PB_SEND_US);
}

/* HW (ADSP ASM APR): queues the filled period p. FALSE = not sent; the data stays in the slot and can be sent again. */
static BOOLEAN write_period(u32 p, PB_STAT *ps)
{
    u32 wr[8] = { (u32)(g_dma_dsp_addr + 4096 * p), (u32)((g_dma_dsp_addr + 4096 * p) >> 32),
                  g_map_handle, PERIOD_BYTES, p, 0, 0, 0 };
    BOOLEAN sent = pb_send(WRITE_TOKEN | p, ASM_CMD_WRITE_V2, wr, sizeof(wr));
    if (sent && ps) ps->submits++;
    return sent;
}

/* 1.0.8.0: n periods pass without sound (pipa_pbclock.h) */
static void pb_skip(u32 n, u32 *read_off)
{
    if (!n || !g_cyclic_buf || !g_cyclic_size) return;
    *read_off = (*read_off + n * PERIOD_BYTES) % g_cyclic_size;
    InterlockedExchangeAdd64(&g_play_pos, (LONG64)n * PERIOD_BYTES);
}

/* 1.0.8.0: the amps are off (not started / no clock): only the position runs until the stream is stopped. No command. */
static void pb_silent(u32 *read_off)
{
    PBC c;
    pbc_init(&c, elish_now_us());
    c.stalled = 1;
    while (!InterlockedCompareExchange(&g_play_stop, 0, 0)) {
        pb_skip(pbc_step(&c, elish_now_us(), 0), read_off);
        elish_sleep_ms(5);
    }
}

static BOOLEAN fill_period(u32 p, u32 *read_off, const PB_CFG *cfg, PB_STAT *ps)
{
    u8 *dst = g_dma_va + 4096 * p;
    if (cfg->diag == 1u || cfg->diag == 2u) {
        if (cfg->diag == 1u) {
            for (u32 f = 0; f < PERIOD_FRAMES; f++) {
                s16 v = g_sine_1k[f % 48u];
                g_pb_scratch[2u * f]      = (cfg->chan & 1u) ? v : 0;
                g_pb_scratch[2u * f + 1u] = (cfg->chan & 2u) ? v : 0;
            }
            if (ps) pb_edge_check(ps, g_pb_scratch);
            RtlCopyMemory(dst, g_pb_scratch, PERIOD_BYTES);
        } else {
            RtlZeroMemory(dst, PERIOD_BYTES);
        }
        if (g_cyclic_buf && g_cyclic_size) {
            *read_off = (*read_off + PERIOD_BYTES) % g_cyclic_size;
            InterlockedExchangeAdd64(&g_play_pos, (LONG64)PERIOD_BYTES);
        }
    } else if (!g_cyclic_buf || !g_cyclic_size) {
        RtlZeroMemory(dst, PERIOD_BYTES);
    } else {
        u32 off = *read_off;
        u32 first = g_cyclic_size - off;
        u8 *to = ps ? (u8 *)g_pb_scratch : dst;   /* PbStat: through the cached scratch so the check never reads DMA memory */
        if (first >= PERIOD_BYTES) {
            RtlCopyMemory(to, g_cyclic_buf + off, PERIOD_BYTES);
            off += PERIOD_BYTES;
            if (off >= g_cyclic_size) off = 0;
        } else {
            RtlCopyMemory(to, g_cyclic_buf + off, first);
            RtlCopyMemory(to + first, g_cyclic_buf, PERIOD_BYTES - first);
            off = PERIOD_BYTES - first;
        }
        if (ps) {
            pb_edge_check(ps, g_pb_scratch);
            RtlCopyMemory(dst, g_pb_scratch, PERIOD_BYTES);
        }
        *read_off = off;
        InterlockedExchangeAdd64(&g_play_pos, (LONG64)PERIOD_BYTES);
    }
    elish_dsb();
    return write_period(p, ps);
}

/* 1.0.6.6 DiagSource=2: DSP-generated DTMF on the TDM port (AK q6afe.c afe_dtmf_generate_rx; payload
 * apr_audio-v2.h struct afe_dtmf_generation_command: s64 duration ms (-1 continuous, 0 off), high, low, gain
 * (the Android mixer allows 0..5000, msm-pcm-dtmf-v2.c:156-157; scale not documented), num_ports 1, port, 0).
 * HW WRITE (ADSP AFE APR): tone on / off. Waits for the reply (outside the streaming loop). */
static BOOLEAN afe_dtmf(s64 dur_ms, u16 hi, u16 lo, u16 gain)
{
    #pragma pack(push, 1)
    struct { s64 dur; u16 hi, lo, gain, nports, port, rsv; } d = { dur_ms, hi, lo, gain, 1, AFE_PORT_TERT_TDM_RX, 0 };
    #pragma pack(pop)
    ELISH_APR_ANSWER ans;
    if (!elish_adsp_apr(APR_SVC_AFE, 0, 0, AFE_CMD_DTMF_CTL, &d, sizeof(d), 1000, &ans)) {
        elish_log("sound: DTMF %s: no reply from AFE\n", dur_ms ? "on" : "off");
        return FALSE;
    }
    if (ans.opcode != APR_BASIC_RSP || ans.words[0] != AFE_CMD_DTMF_CTL || ans.words[1] != 0) {
        elish_log("sound: DTMF %s: AFE reply op 0x%x cmd 0x%x status %u\n", dur_ms ? "on" : "off", ans.opcode, ans.words[0], ans.words[1]);
        return FALSE;
    }
    elish_log("sound: DTMF %s (%u/%u Hz, gain %u, port 0x%x)\n", dur_ms ? "on" : "off", hi, lo, gain, AFE_PORT_TERT_TDM_RX);
    return TRUE;
}

static void pb_stat_log(u32 sn, const PB_STAT *ps)
{
    u32 avg = ps->loops ? (u32)(ps->dt_sum_us / ps->loops) : 0;
    elish_log("pbstat s=%u: loops=%u dt avg=%u max=%u us, >5ms=%u >20ms=%u >40ms=%u\n",
              sn, ps->loops, avg, ps->dt_max_us, ps->dt_gt5, ps->dt_gt20, ps->dt_gt40);
    elish_log("pbstat s=%u: queue min=%u zero=%u submits=%u wr_done=%u (status!=0: %u, last 0x%x) ack0=%u refused=%u (last 0x%x) resubmitted=%u\n",
              sn, ps->q_min, ps->q_zero, ps->submits, (u32)g_ev_wrdone, (u32)g_ev_wrdone_bad, g_ev_wrdone_bad_st,
              (u32)g_ev_ack0, (u32)g_ev_wrerr, g_ev_wrerr_st, ps->refused_resub);
    elish_log("pbstat s=%u: adsp underflow events=%u (register replies %u, last status 0x%x)\n",
              sn, (u32)g_ev_uflow, (u32)g_ev_uflow_rsp, g_ev_uflow_rsp_st);
    elish_log("pbstat s=%u: edges=%u jumps L=%u R=%u max L=%u R=%u\n",
              sn, ps->edges, ps->jumps[0], ps->jumps[1], ps->jump_max[0], ps->jump_max[1]);
    if (ps->st_seen >= 2u)
        elish_log("pbstat s=%u: sesstime sent=%u replies=%u bad=%u; over %llu us wall: rendered %llu us, submitted %llu us; lag change submitted-rendered min=%lld max=%lld us\n",
                  sn, ps->st_sent, ps->st_seen, (u32)g_ev_st_bad, ps->st1_wall - ps->st0_wall, ps->st1_rend - ps->st0_rend,
                  ps->st1_sub - ps->st0_sub, ps->lag_min, ps->lag_max);
    else
        elish_log("pbstat s=%u: sesstime sent=%u replies=%u bad=%u (too few for a rate)\n", sn, ps->st_sent, ps->st_seen, (u32)g_ev_st_bad);
}

static void PlaybackThread(PVOID ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    /* 1.0.6.6: every elish_log of this thread goes to the RAM queue; written out in one file write before the first
     * period is queued and once more at the end of the stream (no write-through per line while streaming). */
    elish_logq_bind(0, TRUE);
#if ELISH_DEBUG_LOG
    elish_log("sound: playback thread started\n");
#endif

    /* 1.0.6.5: switches read at every stream open (no reboot, no device restart). Defaults = 1.0.6.4 except TdmDataDelay. */
    u32 sn = (u32)InterlockedIncrement(&g_stream_no);
    u16 p_delay = param_tdm_delay();
    u32 p_dump  = param_dword(L"AmpDump", 1);
    u32 p_base  = param_dword(L"AmpBaseAtten", 128);
    u32 p_floor = param_dword(L"RightAttenFloor", 69);
    u32 p_retry = param_dword(L"AmpStartRetry", 0);
    if (p_dump > 2) p_dump = 2;
    if (p_base > 720) p_base = 720;
    if (p_floor > 720) p_floor = 720;
    if (p_retry > 5) p_retry = 5;
    /* 1.0.6.6 switches (Parameters, REG_DWORD, read at every stream open) */
    u16 p_attr  = param_tdm_clk_attr();                 /* TdmClkAttr 1 | 4 (default 4) */
    PB_CFG cfg;
    cfg.diag    = param_dword(L"DiagSource", 0);         /* 0 Windows, 1 driver sine, 2 zeros + DSP DTMF */
    cfg.chan    = param_dword(L"DiagChan", 3);           /* sine: 1 left, 2 right, 3 both */
    u32 p_hi    = param_dword(L"DiagDtmfHi", 1209);
    u32 p_lo    = param_dword(L"DiagDtmfLo", 697);
    u32 p_gain  = param_dword(L"DiagDtmfGain", 500);
    u32 p_poll  = param_dword(L"AmpPoll", 0);            /* ms, 0 = off */
    u32 p_stat  = param_dword(L"PbStat", 1);             /* counters + underflow events + session time */
    if (cfg.diag > 2) cfg.diag = 0;
    if (cfg.chan < 1 || cfg.chan > 3) cfg.chan = 3;
    if (p_hi < 100 || p_hi > 4000) p_hi = 1209;
    if (p_lo < 100 || p_lo > 4000) p_lo = 697;
    if (p_gain > 5000) p_gain = 5000;
    if (p_poll && p_poll < 20) p_poll = 20;
    if (p_poll > 1000) p_poll = 1000;
    if (p_stat > 1) p_stat = 1;
    elish_log("sound: 1.0.6.5 stream %u: TdmDataDelay=%u AmpDump=%u AmpBaseAtten=%u RightAttenFloor=%u AmpStartRetry=%u os_vol=%d\n",
              sn, (u32)p_delay, p_dump, p_base, p_floor, p_retry, (int)InterlockedCompareExchange(&g_vol_os_set, 0, 0));
    elish_log("sound: 1.0.6.6 stream %u: TdmClkAttr=%u (running %u) DiagSource=%u DiagChan=%u AmpPoll=%u PbStat=%u\n",
              sn, (u32)p_attr, (u32)g_tdm_clk_attr_active, cfg.diag, cfg.chan, p_poll, p_stat);
    if ((p_delay != g_tdm_delay_active || p_attr != g_tdm_clk_attr_active) && !afe_retune(p_delay, p_attr))
        elish_log("sound: stream %u: TDM retune to delay %u attr %u FAILED (port on=%d, active %u/%u)\n", sn, (u32)p_delay, (u32)p_attr,
                  (int)g_afe_on, (u32)g_tdm_delay_active, (u32)g_tdm_clk_attr_active);
    elish_speaker_config(p_floor, p_retry);
    /* while Windows has never set a volume, the amps use AmpBaseAtten (128 = the 1.0.6.4 default g_vol_atten) */
    if (!InterlockedCompareExchange(&g_vol_os_set, 0, 0)) InterlockedExchange(&g_vol_atten, (LONG)p_base);

    if (!elish_speaker_start()) {
        u32 off = 0;
        elish_log("sound: elish_speaker_start failed - stream %u runs without sound until it is stopped\n", sn);
        elish_logq_bind(0, FALSE);
        elish_logq_flush();
        pb_silent(&off);
        PsTerminateSystemThread(STATUS_UNSUCCESSFUL);
        return;
    }
    elish_speaker_volume((u32)InterlockedCompareExchange(&g_vol_atten, 0, 0), 2);
    InterlockedExchange(&g_vol_dirty, 0);

    BOOLEAN dtmf_on = FALSE;
    if (cfg.diag == 2) dtmf_on = afe_dtmf(-1, (u16)p_hi, (u16)p_lo, (u16)p_gain);   /* HW WRITE (ADSP AFE APR) */
    if (p_poll) elish_amppoll_start(p_poll, sn);   /* reads only */

    PB_STAT st, *ps = NULL;
    RtlZeroMemory(&st, sizeof(st));
    st.q_min = PERIODS;
    if (p_stat) {
        ps = &st;
        InterlockedExchange(&g_ev_wrdone, 0); InterlockedExchange(&g_ev_wrdone_bad, 0); InterlockedExchange(&g_ev_ack0, 0);
        InterlockedExchange(&g_ev_wrerr, 0); InterlockedExchange(&g_ev_uflow, 0); InterlockedExchange(&g_ev_uflow_rsp, 0);
        InterlockedExchange(&g_ev_st_n, 0); InterlockedExchange(&g_ev_st_bad, 0); InterlockedExchange(&g_wr_err_mask, 0);
        g_ev_wrdone_bad_st = 0; g_ev_wrerr_st = 0; g_ev_uflow_rsp_st = 0;
    }
    InterlockedExchange(&g_pbstat_on, p_stat ? 1 : 0);
    if (p_stat) {
        /* ASM session event registration, no wait: the reply and the events come through asm_events */
        u16 uf[2] = { 1, 0 };
        pb_send(DIAG_TOKEN_UFLOW, ASM_CMD_REG_UFLOW, uf, sizeof(uf));
    }
    elish_logq_flush();   /* one write: the stream start lines, before the first period is queued */

    InterlockedExchange(&g_returned_mask, 0);
    InterlockedExchange(&g_written_done, 0);
    u32 read_off = 0;
    u32 in_flight = 0;

    /* 1.0.8.0: a period that could not be sent (unsent) is sent again before anything else; until then the returned slots
     * wait in held, so the order stays and the position does not run ahead. Normally both stay empty. */
    u32 unsent = PERIODS, held = 0;
    BOOLEAN unhealthy = FALSE, was_stalled = FALSE;
    LONG done_prev = 0;
    u64 retry_at = 0;
    PBC clk;

    for (u32 p = 0; p < PERIODS; p++) {
        if (unsent != PERIODS) { held |= 1u << p; continue; }
        if (!fill_period(p, &read_off, &cfg, ps)) unsent = p;
        in_flight++;
    }
    pbc_init(&clk, elish_now_us());

    u32 health_ticks = 0;
    u64 t_prev = elish_now_us();
    u32 st_tick = 0;
    while (!InterlockedCompareExchange(&g_play_stop, 0, 0)) {
        elish_adsp_pump();
        if (ps) {
            u64 now = elish_now_us();
            u32 dt = (u32)(now - t_prev);
            t_prev = now;
            ps->loops++;
            ps->dt_sum_us += dt;
            if (dt > ps->dt_max_us) ps->dt_max_us = dt;
            if (dt > 5000u) ps->dt_gt5++;
            if (dt > 20000u) ps->dt_gt20++;
            if (dt > 40000u) ps->dt_gt40++;
        }
        LONG back = InterlockedExchange(&g_returned_mask, 0);
        LONG bad = ps ? InterlockedExchange(&g_wr_err_mask, 0) : 0;
        LONG both = back | bad;
        if (both) {
            for (u32 p = 0; p < PERIODS; p++) {
                if (!(both & (1 << p))) continue;
                in_flight--;
                if (ps && (bad & (1 << p))) ps->refused_resub++;
            }
            if (ps) {
                if (in_flight < ps->q_min) ps->q_min = in_flight;
                if (in_flight == 0) ps->q_zero++;
            }
            held |= (u32)both;
        }
        {
            /* 1.0.8.0: written_done counts every answer to a write, refused ones only through bad */
            LONG done = InterlockedCompareExchange(&g_written_done, 0, 0);
            u32 skip = pbc_step(&clk, elish_now_us(), done != done_prev || bad != 0);
            done_prev = done;
            if (clk.stalled != (was_stalled ? 1 : 0)) {
                was_stalled = clk.stalled ? TRUE : FALSE;
                elish_log("sound: stream %u: %s\n", sn, was_stalled ? "the ADSP answers no write - no sound, the position runs on" : "the ADSP answers again");
            }
            pb_skip(skip, &read_off);
        }
        if (unsent != PERIODS && elish_now_us() >= retry_at) {
            u64 t0 = elish_now_us();
            if (write_period(unsent, ps)) unsent = PERIODS;
            else {
                pbc_blocked(&clk, (u32)(elish_now_us() - t0));
                retry_at = clk.stalled ? elish_now_us() + PBC_RETRY_US : 0;
            }
        }
        for (u32 p = 0; held && unsent == PERIODS && p < PERIODS; p++) {
            if (!(held & (1u << p))) continue;
            if (InterlockedCompareExchange(&g_play_stop, 0, 0)) break;
            held &= ~(1u << p);
            if (!fill_period(p, &read_off, &cfg, ps)) unsent = p;
            in_flight++;
        }
        if (ps) {
            /* session time: no wait; the reply is taken from asm_events on a later loop */
            u32 n = (u32)InterlockedCompareExchange(&g_ev_st_n, 0, 0);
            if (n != ps->st_n_last) {
                u64 wall = elish_now_us(), rend = (u64)InterlockedCompareExchange64(&g_ev_st_us, 0, 0);
                u64 sub = (u64)ps->submits * 10000u;   /* 10 ms per period */
                ps->st_n_last = n;
                if (!ps->st_seen) { ps->st0_wall = wall; ps->st0_rend = rend; ps->st0_sub = sub; ps->lag_min = ps->lag_max = 0; }
                ps->st1_wall = wall; ps->st1_rend = rend; ps->st1_sub = sub;
                s64 lag = ((s64)sub - (s64)ps->st0_sub) - ((s64)rend - (s64)ps->st0_rend);   /* change since the first reply */
                if (lag < ps->lag_min) ps->lag_min = lag;
                if (lag > ps->lag_max) ps->lag_max = lag;
                ps->st_seen++;
            }
            if (++st_tick >= 250) {
                st_tick = 0;
                if (!clk.stalled && pb_send(DIAG_TOKEN_STIME, ASM_CMD_SESSTIME_V3, NULL, 0)) ps->st_sent++;
            }
        }
        if (InterlockedExchange(&g_vol_dirty, 0)) {
            elish_speaker_volume((u32)InterlockedCompareExchange(&g_vol_atten, 0, 0), 1);
        }
        if (++health_ticks >= 500) {
            health_ticks = 0;
            if (p_dump >= 2) elish_speaker_dump("tick", sn, FALSE);   /* reads only; queued log */
            if (!elish_speaker_healthy()) { unhealthy = TRUE; break; }
        }
        elish_sleep_ms(2);
    }

    /* Drain remaining in-flight periods briefly (up to 100 ms) */
    for (u32 w = 0; w < 50 && in_flight > 0; w++) {
        elish_adsp_pump();
        LONG back = InterlockedExchange(&g_returned_mask, 0);
        if (ps) back |= InterlockedExchange(&g_wr_err_mask, 0);
        for (u32 p = 0; p < PERIODS; p++) if (back & (1 << p)) in_flight--;
        elish_sleep_ms(2);
    }

    if (p_stat) {
        /* events off again: between streams nothing is queued and the session would underflow all the time */
        u16 uf[2] = { 0, 0 };
        pb_send(DIAG_TOKEN_UFLOW, ASM_CMD_REG_UFLOW, uf, sizeof(uf));
        elish_adsp_pump();
        pb_stat_log(sn, &st);
    }
    InterlockedExchange(&g_pbstat_on, 0);
    if (dtmf_on) afe_dtmf(0, (u16)p_hi, (u16)p_lo, (u16)p_gain);   /* HW WRITE (ADSP AFE APR): tone off */
    elish_amppoll_stop();   /* joins the poller before the stop dump: no SYSINT read race */
    if (p_dump >= 1) elish_speaker_dump("stop", sn, TRUE);   /* reads only; SYSINT read clears its latches */
    elish_speaker_stop();
    if (unhealthy) elish_log("sound: stream %u: no amp has a clock - amps off, no sound, the position runs on until the stop\n", sn);
    elish_logq_bind(0, FALSE);
    elish_logq_flush();   /* one write at stream stop */
    if (unhealthy) pb_silent(&read_off);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

BOOLEAN elish_sound_start_playback(u8 *cyclic_buf, u32 cyclic_size)
{
    if (!elish_sound_wait_ready()) return FALSE;
    smmu_setup_audio_bypass();
    KeWaitForSingleObject(&g_play_lock, Executive, KernelMode, FALSE, NULL);
    if (g_play_thread) {
        KeReleaseMutex(&g_play_lock, FALSE);
        return TRUE;
    }
    g_cyclic_buf = cyclic_buf;
    g_cyclic_size = cyclic_size;
    InterlockedExchange64(&g_play_pos, 0);
    InterlockedExchange(&g_play_stop, 0);
    HANDLE th = NULL;
    NTSTATUS st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, PlaybackThread, NULL);
    if (NT_SUCCESS(st)) {
        ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_play_thread, NULL);
        ZwClose(th);
    }
    KeReleaseMutex(&g_play_lock, FALSE);
    return NT_SUCCESS(st);
}

void elish_sound_stop_playback(void)
{
    if (!g_play_lock_init) return;
    KeWaitForSingleObject(&g_play_lock, Executive, KernelMode, FALSE, NULL);
    if (g_play_thread) {
        InterlockedExchange(&g_play_stop, 1);
        KeWaitForSingleObject(g_play_thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_play_thread);
        g_play_thread = NULL;
    }
    g_cyclic_buf = NULL;
    g_cyclic_size = 0;
    KeReleaseMutex(&g_play_lock, FALSE);
}

u64 elish_sound_get_position(void)
{
    u64 pos = (u64)InterlockedCompareExchange64(&g_play_pos, 0, 0);
    u32 sz = g_cyclic_size;
    return sz ? (pos % sz) : 0;
}

/* ---------------- 1.0.7.7 M4: capture pin (MicStage 4 only; g_mic_ready is TRUE in no other stage) ----------------
 * start_capture (KSSTATE_RUN) opens the ADSP stream (mic_stream_open, 85 ms on 17.12) and starts CaptureThread;
 * stop_capture (PAUSE / buffer free / pin close) joins the thread and closes the stream. The thread never writes to the
 * hardware: it sends ASM READ_V2 and copies. A fault (no data for 1 s, refused reads, a failed send) only stops this
 * capture: the position stands still, nothing is reset or restarted, playback is not touched; the stream is closed at the
 * stop. The ADSP never sees the WaveRT buffer (bounce copy from g_cap_dma_va, whose lifetime is Z2). */
typedef struct {
    u32 ok, err, sendfail, full, size0, last_err, bad_size, bad_off;
    int fault;
    u64 t_start, t_first, t_end;
    PMC_STAT early, rest;       /* levels of the first 200 ms / of the rest */
} CAP_STAT;
static CAP_STAT g_cap_st;                      /* thread only while it runs; read after the join */
static DECLSPEC_ALIGN(16) u32 g_cap_scratch[PMC_RD_FRAMES];  /* 960 stereo frames, cached, capture thread only */
static u32 g_m4_fails;                         /* failed captures in a row, under g_cap_lock */

/* HW (ADSP ASM APR): READ_V2 of slot p, no wait. FALSE = not sent. */
static BOOLEAN queue_cap_read(u32 p, u32 bytes)
{
    u64 addr = g_cap_dma_dsp_addr + PMC_SLOT_BYTES * p;
    u32 rd[5] = { (u32)addr, (u32)(addr >> 32), g_cap_map_handle, bytes, p };
    u32 tok = READ_TOKEN | (((u32)InterlockedCompareExchange(&g_m4_gen, 0, 0) & 0xffu) << 8) | p;
    return elish_adsp_apr_dl(APR_SVC_ASM, STREAM_PORT_CAP, tok, ASM_CMD_READ_V2, rd, sizeof(rd), 0, NULL, elish_now_us() + M4_SEND_US);
}

static void CaptureThread(PVOID ctx)
{
    CAP_STAT *cs = &g_cap_st;
    PMC_RING ring;
    u32 ch = g_cap_ch, fb = 2u * ch, cap = PMC_RD_FRAMES * fb, cerr = 0, p;
    u32 size = g_cap_cyclic_size, off;
    u64 last;
    UNREFERENCED_PARAMETER(ctx);
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    pmc_ring_init(&ring);
    off = (u32)(g_cap_pos.total % size);       /* 0 after KSSTATE_STOP, continues after a pause; this thread is the only writer */
    cs->t_start = last = mic_qpc_us();
    for (p = 0; p < PMC_CAP_SLOTS && !cs->fault; p++)
        if (!queue_cap_read(p, cap)) { cs->sendfail++; cs->fault = 3; }

    while (!InterlockedCompareExchange(&g_cap_stop, 0, 0)) {
        if (cs->fault) { elish_sleep_ms(10); continue; }   /* waits for the stop; nothing more is sent */
        elish_adsp_pump();
        u32 mask = (u32)InterlockedExchange(&g_m4_done, 0);
        if (mask == (1u << PMC_CAP_SLOTS) - 1u) cs->full++;   /* the DSP ran out of buffers: a gap in the recording */
        pmc_ring_add(&ring, mask);
        while (pmc_ring_pop(&ring, &p)) {
            u32 n = pmc_rd_len(g_m4_rd_st[p], g_m4_rd_size[p], g_m4_rd_off[p], cap);
            if (n) {
                u32 frames = n / fb;
                KIRQL irql;
                elish_dsb();
                pmc_copy32(g_cap_scratch, (const volatile u32 *)(g_cap_dma_va + PMC_SLOT_BYTES * p), n);
                if (!cs->ok) { cs->size0 = g_m4_rd_size[p]; cs->t_first = mic_qpc_us(); }
                pmc_stat_add(cs->ok < 10u ? &cs->early : &cs->rest, (const short *)g_cap_scratch, frames, ch);
                off = pmc_cap_put(g_cap_cyclic_buf, size, off, (const short *)g_cap_scratch, frames, ch);
                last = mic_qpc_us();
                KeAcquireSpinLock(&g_cap_pos_lock, &irql);   /* data first, then the position that covers it */
                pmc_pos_arrive(&g_cap_pos, frames * PMC_OUT_FRAME, last);
                KeReleaseSpinLock(&g_cap_pos_lock, irql);
                cs->ok++;
                cerr = 0;
            } else {
                cs->err++;
                cs->last_err = g_m4_rd_st[p]; cs->bad_size = g_m4_rd_size[p]; cs->bad_off = g_m4_rd_off[p];
                if (++cerr >= PMC_M4_MAX_ERR) break;
            }
            if (InterlockedCompareExchange(&g_cap_stop, 0, 0)) break;
            if (!queue_cap_read(p, cap)) { cs->sendfail++; cs->fault = 3; break; }
        }
        if (!cs->fault) cs->fault = pmc_cap_fault(mic_qpc_us(), last, cerr);
        if (!cs->fault) elish_sleep_ms(2);
    }
    cs->t_end = mic_qpc_us();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* after the thread is joined: one summary (levels only, no audio) and the fail counter */
static void mic_m4_summary(void)
{
    const CAP_STAT *cs = &g_cap_st;
    int v = pmc_m4_verdict(cs->ok, cs->fault, cs->t_end - cs->t_start);
    if (v >= 0) g_m4_fails = pmc_m4_fails(g_m4_fails, v);
    elish_log("mic: M4 capture stop: reads ok=%u err=%u (last 0x%x) sendfail=%u stale=%u full=%u fault=%d run=%u ms first=%u ms size=%u fails=%u\n",
              cs->ok, cs->err, cs->last_err, cs->sendfail, (u32)InterlockedCompareExchange(&g_m4_stale, 0, 0), cs->full, cs->fault,
              (u32)((cs->t_end - cs->t_start) / 1000ull), cs->ok ? (u32)((cs->t_first - cs->t_start) / 1000ull) : 0u,
              cs->size0, g_m4_fails);
    if (cs->err) elish_log("mic: M4 last failed read: status=0x%x size=%u off=%u\n", cs->last_err, cs->bad_size, cs->bad_off);
    elish_log("mic: M4 levels first 200 ms ch0 %u/%u ch1 %u/%u; rest ch0 peak=%u rms=%u clip=%u ch1 peak=%u rms=%u clip=%u\n",
              cs->early.peak[0], pmc_stat_rms(&cs->early, 0), cs->early.peak[1], pmc_stat_rms(&cs->early, 1),
              cs->rest.peak[0], pmc_stat_rms(&cs->rest, 0), cs->rest.clip[0],
              cs->rest.peak[1], pmc_stat_rms(&cs->rest, 1), cs->rest.clip[1]);
}

/* owner = the WaveRT stream object. Only one capture runs at a time (the pin has one instance; shared-mode clients are
 * mixed above the driver by the Windows audio engine). */
BOOLEAN elish_sound_start_capture(const void *owner, u8 *cyclic_buf, u32 cyclic_size)
{
    HANDLE th = NULL;
    KIRQL irql;
    NTSTATUS st;
    if (!elish_sound_wait_ready() || !g_mic_ready) return FALSE;   /* MicStage 0..3 always ends here, as in 1.0.7.6 */
    if (!owner || !cyclic_buf || cyclic_size < 2u * PMC_RD_FRAMES * PMC_OUT_FRAME || (cyclic_size % PMC_OUT_FRAME)) return FALSE;
    KeWaitForSingleObject(&g_cap_lock, Executive, KernelMode, FALSE, NULL);
    if (!g_mic_ready) { KeReleaseMutex(&g_cap_lock, FALSE); return FALSE; }   /* close_hw ran while we waited */
    if (g_cap_thread) {
        BOOLEAN mine = (g_cap_owner == owner);
        KeReleaseMutex(&g_cap_lock, FALSE);
        if (!mine) elish_log("mic: M4 capture start refused: another capture stream is running\n");
        return mine;
    }
    if (!pmc_m4_allowed(g_m4_fails)) {
        elish_log("mic: M4 capture start refused: %u failed captures in a row, no more ADSP commands until reboot\n", g_m4_fails);
        KeReleaseMutex(&g_cap_lock, FALSE);
        return FALSE;
    }
    if (!g_mic_stream_on) {                      /* 1.0.8.0: first what an earlier close still owes */
        BOOLEAN clear;
        g_m4_dl = elish_now_us() + M4_CLOSE_US;
        clear = mic_owe_settle();
        g_m4_dl = 0;
        if (!clear) {
            elish_log("mic: M4 capture start refused: earlier close still owed 0x%x (fails=%u, playback not touched)\n", g_owe.items, g_m4_fails);
            KeReleaseMutex(&g_cap_lock, FALSE);
            return FALSE;
        }
    }
    g_m4_dl = elish_now_us() + M4_OPEN_US;
    BOOLEAN opened = g_mic_stream_on || mic_stream_open("M4");
    g_m4_dl = 0;
    if (!opened) {
        g_m4_fails = pmc_m4_fails(g_m4_fails, 0);
        elish_log("mic: M4 capture start FAILED (fails=%u, playback not touched)\n", g_m4_fails);
        KeReleaseMutex(&g_cap_lock, FALSE);
        return FALSE;
    }
    g_cap_cyclic_buf = cyclic_buf;
    g_cap_cyclic_size = cyclic_size;
    RtlZeroMemory(&g_cap_st, sizeof(g_cap_st));
    KeAcquireSpinLock(&g_cap_pos_lock, &irql);
    if (g_cap_owner != owner) { pmc_pos_reset(&g_cap_pos); g_cap_owner = owner; }
    KeReleaseSpinLock(&g_cap_pos_lock, irql);
    InterlockedIncrement(&g_m4_gen);            /* read answers of an earlier stream no longer match */
    InterlockedExchange(&g_m4_done, 0);
    InterlockedExchange(&g_m4_stale, 0);
    InterlockedExchange(&g_cap_stop, 0);
    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, CaptureThread, NULL);
    if (NT_SUCCESS(st)) {
        st = ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_cap_thread, NULL);
        if (!NT_SUCCESS(st)) {                  /* cannot join through the object: stop and wait on the handle */
            g_cap_thread = NULL;
            InterlockedExchange(&g_cap_stop, 1);
            ZwWaitForSingleObject(th, FALSE, NULL);
        }
        ZwClose(th);
    }
    if (!NT_SUCCESS(st)) {
        mic_stream_close();
        g_cap_cyclic_buf = NULL;
        g_cap_cyclic_size = 0;
    }
    elish_log("mic: M4 capture start ch=%u ring=%u st=0x%x\n", (u32)g_cap_ch, cyclic_size, (u32)st);
    KeReleaseMutex(&g_cap_lock, FALSE);
    return NT_SUCCESS(st);
}

/* owner NULL = close_hw (whatever runs). In stage 4 a stream that does not own the running capture stops nothing. */
void elish_sound_stop_capture(const void *owner)
{
    KIRQL irql;
    BOOLEAN ran = FALSE;
    if (!g_cap_lock_init) return;
    KeWaitForSingleObject(&g_cap_lock, Executive, KernelMode, FALSE, NULL);
    if (owner && g_mic_stage >= 4u && g_cap_owner != owner) { KeReleaseMutex(&g_cap_lock, FALSE); return; }
    if (g_cap_thread) {
        InterlockedExchange(&g_cap_stop, 1);
        KeWaitForSingleObject(g_cap_thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_cap_thread);
        g_cap_thread = NULL;
        ran = TRUE;
    }
    if (g_mic_stream_on) mic_stream_close();
    if (ran) {
        KeAcquireSpinLock(&g_cap_pos_lock, &irql);
        pmc_pos_freeze(&g_cap_pos);
        KeReleaseSpinLock(&g_cap_pos_lock, irql);
        mic_m4_summary();
    }
    g_cap_cyclic_buf = NULL;
    g_cap_cyclic_size = 0;
    KeReleaseMutex(&g_cap_lock, FALSE);
}

/* KSSTATE_STOP or the end of the stream object: position back to 0, ownership released. Nothing runs at this point. */
void elish_sound_reset_capture(const void *owner)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_cap_pos_lock, &irql);
    if (owner && g_cap_owner == owner) { pmc_pos_reset(&g_cap_pos); g_cap_owner = NULL; }
    KeReleaseSpinLock(&g_cap_pos_lock, irql);
}

/* byte offset in the WaveRT ring of size bytes; 0 for a stream that does not own the capture. IRQL <= DISPATCH_LEVEL. */
u64 elish_sound_get_capture_position(const void *owner, u32 size)
{
    u64 pos = 0, now = mic_qpc_us();
    KIRQL irql;
    KeAcquireSpinLock(&g_cap_pos_lock, &irql);
    if (owner && g_cap_owner == owner) pos = pmc_pos_get(&g_cap_pos, now);
    KeReleaseSpinLock(&g_cap_pos_lock, irql);
    return size ? (pos % size) : 0;
}

/* 1 once MicStage 4 has brought the codec up: only then is the capture pin strict about its format */
BOOLEAN elish_sound_capture_armed(void) { return g_mic_ready; }

BOOLEAN elish_sound_capture_format(int is_pcm, u32 ch, u32 rate, u32 bits, u32 align)
{
    return pmc_m4_format_ok(is_pcm, ch, rate, bits, align) ? TRUE : FALSE;
}

void elish_sound_set_volume(s32 db_16_16, BOOLEAN muted)
{
    /* Windows volume is in 1/65536 dB (-96*65536 .. 0). CS35L41 attenuation is in 1/8 dB (0 .. 816). */
    u32 atten;
    if (muted || db_16_16 <= -96 * 65536) {
        atten = 816; /* -102 dB mute */
    } else if (db_16_16 >= 0) {
        atten = 24;  /* safe -3 dB ceiling below unity */
    } else {
        u32 neg_db_eighths = (u32)((-(s64)db_16_16) >> 13); /* divide by 8192 = 65536/8 */
        atten = neg_db_eighths + 24;
        if (atten > 816) atten = 816;
    }
    InterlockedExchange(&g_vol_atten, (LONG)atten);
    InterlockedExchange(&g_vol_os_set, 1);
    InterlockedExchange(&g_vol_dirty, 1);
    elish_log("sound: volume %d.%02u dB%s -> attenuation %u/8 dB\n", (int)(db_16_16 / 65536),
              (u32)(((db_16_16 < 0 ? -(s64)db_16_16 : db_16_16) % 65536) * 100 / 65536), muted ? " (muted)" : "", atten);
}

void elish_sound_close(void)
{
    InterlockedExchange(&g_init_stop, 1);
    if (g_init_thread && PsGetCurrentThread() != (PVOID)g_init_thread) {
        KeWaitForSingleObject(g_init_thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_init_thread);
        g_init_thread = NULL;
    }
    if (g_watch_thread) {   /* 1.0.8.0: it reads SMEM / IPCC and the GLINK buffers that elish_adsp_stop unmaps and frees */
        KeWaitForSingleObject(g_watch_thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_watch_thread);
        g_watch_thread = NULL;
    }
    elish_sound_close_hw();
}

static void elish_sound_close_hw(void)
{
    /* 1.0.7.6 re-review: the whole capture teardown under g_cap_lock (KMUTEX, PASSIVE_LEVEL like stop_capture; a KMUTEX
     * is recursive for its owner, so stop_capture's own acquire below nests). Keeps start_capture out until g_mic_ready
     * is FALSE and the capture buffer is settled. */
    BOOLEAN cap_locked = g_cap_lock_init;
    PMC_CAP cb;
    if (cap_locked) KeWaitForSingleObject(&g_cap_lock, Executive, KernelMode, FALSE, NULL);
    elish_sound_stop_capture(NULL);
    if (g_mic_stream_on || g_mic_micb_on) mic_stream_close();   /* 1.0.7.6 review F1: first, while mic clocks/votes are held */
    elish_sound_stop_playback();
    elish_speaker_shutdown();
    BOOLEAN adsp_ok = TRUE;
    if (g_stream_open) { if (!apr_cmd("ASM CLOSE", APR_SVC_ASM, STREAM_PORT, ASM_CMD_CLOSE, NULL, 0, 0, NULL)) adsp_ok = FALSE; g_stream_open = FALSE; }
    if (g_copp_open)   { if (adsp_ok && !apr_cmd("ADM CLOSE", APR_SVC_ADM, (u16)g_copp, ADM_CMD_CLOSE_V5, NULL, 0, 0, NULL)) adsp_ok = FALSE; g_copp_open = FALSE; }
    if (g_mapped)      { u32 h = g_map_handle; if (adsp_ok && !apr_cmd("ASM UNMAP", APR_SVC_ASM, 0, ASM_CMD_UNMAP, &h, sizeof(h), 0, NULL)) adsp_ok = FALSE; g_mapped = FALSE; }
    if (g_afe_on)      { u16 st[2] = { AFE_PORT_TERT_TDM_RX, 0 }; if (adsp_ok && !apr_cmd("AFE STOP", APR_SVC_AFE, 0, AFE_CMD_STOP, st, sizeof(st), 0, NULL)) adsp_ok = FALSE; g_afe_on = FALSE; }
    /* 1.0.7.6 (review F1): capture session close + MIC BIAS off while the mic clocks/votes are still held, then the
     * macro clock bits, AFE clocks off, devote (pmc_teardown order); every mic flag reset. Nothing with MicEnable != 1. */
    mic_release(adsp_ok, 0);
    pins_disable();
    if (g_cap_stream_open) { if (adsp_ok) apr_cmd("ASM CAP CLOSE", APR_SVC_ASM, STREAM_PORT_CAP, ASM_CMD_CLOSE, NULL, 0, 0, NULL); g_cap_stream_open = FALSE; }
    if (g_cap_copp_open)   { if (adsp_ok) apr_cmd("ADM CAP CLOSE", APR_SVC_ADM, (u16)g_cap_copp, ADM_CMD_CLOSE_V5, NULL, 0, 0, NULL); g_cap_copp_open = FALSE; }
    if (g_cap_mapped)      { u32 h = g_cap_map_handle; if (!adsp_ok || !apr_cmd("ASM CAP UNMAP", APR_SVC_ASM, 0, ASM_CMD_UNMAP, &h, sizeof(h), 0, NULL)) g_cap_unmap_unconfirmed = TRUE; g_cap_mapped = FALSE; }
    if (g_cap_afe_on)      { u16 st[2] = { g_cap_port, 0 }; if (adsp_ok) apr_cmd("AFE CAP STOP", APR_SVC_AFE, 0, AFE_CMD_STOP, st, sizeof(st), 0, NULL); g_cap_afe_on = FALSE; }
    g_mic_ready = FALSE;
    /* re-review Z2 (pmc_cap_close_hw): a confirmed capture buffer is freed here, before elish_adsp_stop, as in 1.0.7.5;
     * one whose unmap the DSP never confirmed only after elish_adsp_stop (PAS_SHUTDOWN), when nothing can DMA into it. */
    cb.mapped = 0; cb.unconfirmed = g_cap_unmap_unconfirmed ? 1 : 0; cb.buf = g_cap_dma_va ? 1 : 0;
    if (pmc_cap_close_hw(&cb, 0)) { MmFreeContiguousMemorySpecifyCache(g_cap_dma_va, MIC_CAP_BYTES, MmNonCached); g_cap_dma_va = NULL; }
    elish_adsp_stop();
    /* 1.0.8.0: after the ADSP stopped, not before: its unmap may have been refused or gone unanswered */
    if (g_dma_va) { MmFreeContiguousMemorySpecifyCache(g_dma_va, BUFFER_BYTES, MmNonCached); g_dma_va = NULL; }
    if (pmc_cap_close_hw(&cb, 1)) {
        MmFreeContiguousMemorySpecifyCache(g_cap_dma_va, MIC_CAP_BYTES, MmNonCached);
        g_cap_dma_va = NULL;
        elish_log("mic: capture buffer (unmap unconfirmed) freed after ADSP stop\n");
    }
    g_cap_unmap_unconfirmed = FALSE;
    g_owe.items = 0;                                              /* the ADSP is stopped: it holds nothing any more */
    g_hw_open = FALSE;
    if (cap_locked) KeReleaseMutex(&g_cap_lock, FALSE);
}
