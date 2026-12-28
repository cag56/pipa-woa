/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* pipa_mic.h -- pipa-audio 1.0.7.6: microphone switches and register tables (pure C, host test tests/mic_test.c).
 *
 * Route = the reference: a register dump under Linux on the same tablet:
 *   ch0: AMIC5 -> WCD ADC4 (INP5, MIC BIAS4) -> SWR DP2 -> TX macro SWR "ADC3" -> DEC0
 *   ch1: AMIC3 -> WCD ADC2 (INP3, MIC BIAS3) -> SWR DP1 -> TX macro SWR "ADC1" -> DEC1
 *   DEC0+DEC1 -> TX_AIF1 -> AFE TX_CODEC_DMA_TX_3 (0xB037), 2 ch, 48 kHz, 16 bit.
 * 1.0.6.6 took ch1 from WCD ADC1 (AMIC1, MIC BIAS1): wrong line, fixed here.
 *
 * Every value cites "ref NNNN" = line of that dump (mic-ref.txt, regmap, not published; taken while
 * `arecord -D hw:0,2 -c 2` ran) and/or a Linux source line of pipa-mainline/linux, branch pipa/6.15.11 (values only):
 *   wcd938x.c / wcd938x.h / lpass-tx-macro.c / lpass-va-macro.c = sound/soc/codecs/..., q6afe.* = sound/soc/qcom/qdsp6/...
 *
 * Switches (Services\<svc>\Parameters, REG_DWORD):
 *   MicEnable  1 = mic code runs; absent / anything else = OFF = 1.0.7.5 behaviour (one registry read, nothing else).
 *   MicStage   read ONLY when MicEnable == 1. 1 = M1, 2 = M2, 3 = M3, 4 = M4; absent / other -> OFF.
 * No PMIC write anywhere: MICBIAS is made by the codec's own LDO from VDD_MIC_BIAS = vreg_bob (pipa DTS :239), and BOB is
 * already on in Windows (parent of l17a = UFS VCC). If M3 sees no signal, pmc_bob_stub() only logs (see elish_sound.c). */
#pragma once

#define PMC_STAGE_OFF 0u
#define PMC_STAGE_MAX 4u

/* enable_ok: MicEnable present as REG_DWORD; stage_ok: MicStage present as REG_DWORD */
static unsigned int pmc_stage(int enable_ok, unsigned int enable, int stage_ok, unsigned int stage)
{
    if (!enable_ok || enable != 1u) return PMC_STAGE_OFF;
    if (!stage_ok || stage < 1u || stage > PMC_STAGE_MAX) return PMC_STAGE_OFF;
    return stage;
}

/* One SoundWire write to the WCD9380 TX slave (dev 1 on swr2). Register numbers = Linux regmap numbers 1:1
 * (WCD938X_BASE_ADDRESS 0x3000, wcd938x.h). ms = sleep after the write. rb = 1: last write of this register in the
 * table, read back and compared with val. */
typedef struct { unsigned short reg; unsigned char val, ms, rb; } PMC_WR;

/* M2: wcd938x_io_init (wcd938x.c:343-394) in Linux order with the Fedora end values, then the TX path settings the
 * ADC2/ADC4 DAPM events leave behind, then MIC BIAS3/4 on (switched off again at the end of M2, see pmc_micb_off). */
static const PMC_WR pmc_wcd_init[] = {
    { 0x3103, 0x1E, 0, 0 },  /* SLEEP_CTL |= 0x0E (wcd938x.c:347; reset value 0x16)                              */
    { 0x3103, 0x9E, 1, 0 },  /* SLEEP_CTL |= 0x80 (wcd938x.c:348), 1 ms (:349-350)                               */
    { 0x3103, 0xDE, 1, 1 },  /* SLEEP_CTL |= 0x40 (wcd938x.c:351), 1 ms; ref 2160 = de                            */
    { 0x312A, 0x00, 0, 1 },  /* LDORXTX_CONFIG bit4 = 0 (wcd938x.c:354, wcd938x.h:264); ref 2173 = 00            */
    { 0x3029, 0x85, 0, 1 },  /* BIAS_VBG_FINE_ADJ hi nibble 8 (wcd938x.c:355); ref 2015 = 85                     */
    { 0x3001, 0x80, 0, 0 },  /* ANA_BIAS ANALOG_BIAS_EN (wcd938x.c:357)                                         */
    { 0x3001, 0xC0, 10, 0 }, /* ANA_BIAS + PRECHRG (wcd938x.c:358), 10 ms (:360)                                */
    { 0x3001, 0x80, 0, 1 },  /* ANA_BIAS PRECHRG off (wcd938x.c:362); ref 1984 = 80                              */
    { 0x3132, 0x00, 0, 1 },  /* HPH_NEW_INT_RDAC_GAIN_CTL (wcd938x.c:363); ref 2176 = 00                         */
    { 0x3140, 0x95, 0, 1 },  /* HPH_NEW_INT_RDAC_HD2_CTL_L_NEW (wcd938x.c:365, wcd938x.h:283); ref 2190 = 95     */
    { 0x3141, 0x95, 0, 1 },  /* HPH_NEW_INT_RDAC_HD2_CTL_R_NEW (wcd938x.c:367, wcd938x.h:284); ref 2191 = 95     */
    { 0x30DD, 0xA8, 0, 1 },  /* HPH_REFBUFF_UHQA_CTL (wcd938x.c:369); ref 2141 = a8                              */
    { 0x345B, 0x06, 0, 1 },  /* DIGITAL_CDC_DMIC_CTL bit1 (wcd938x.c:371); ref 2326 = 06                         */
    { 0x31E1, 0x14, 0, 1 },  /* TX_COM_NEW_INT_TXFE_ICTRL_STG2CASC_ULP (wcd938x.c:374); ref 2233 = 14            */
    { 0x31DF, 0x08, 0, 1 },  /* TX_COM_NEW_INT_TXFE_ICTRL_STG2MAIN_ULP (wcd938x.c:376); ref 2231 = 08            */
    { 0x34D0, 0x55, 0, 1 },  /* DIGITAL_TX_REQ_FB_CTL_0 (wcd938x.c:379, wcd938x.h:577); ref 2438 = 55            */
    { 0x34D1, 0x44, 0, 1 },  /* DIGITAL_TX_REQ_FB_CTL_1 (wcd938x.c:380); ref 2439 = 44                           */
    { 0x34D2, 0x11, 0, 1 },  /* DIGITAL_TX_REQ_FB_CTL_2 (wcd938x.c:381); ref 2440 = 11                           */
    { 0x34D3, 0x00, 0, 1 },  /* DIGITAL_TX_REQ_FB_CTL_3 (wcd938x.c:382); ref 2441 = 00                           */
    { 0x34D4, 0x00, 0, 1 },  /* DIGITAL_TX_REQ_FB_CTL_4 (wcd938x.c:383); ref 2442 = 00                           */
    { 0x306B, 0xFA, 0, 1 },  /* MICB1_TEST_CTL_1 noise filter (wcd938x.c:386); ref 2029 = fa                      */
    { 0x306E, 0xFA, 0, 1 },  /* MICB2_TEST_CTL_1 (wcd938x.c:387); ref 2032 = fa                                  */
    { 0x3071, 0xFA, 0, 1 },  /* MICB3_TEST_CTL_1 (wcd938x.c:388); ref 2035 = fa                                  */
    { 0x3074, 0xFA, 0, 1 },  /* MICB4_TEST_CTL_1 (wcd938x.c:389); ref 2038 = fa                                  */
    { 0x308F, 0xFA, 0, 1 },  /* TX_3_4_TEST_BLK_EN2 bit0 = 0 (wcd938x.c:391); ref 2065 = fa                      */
    { 0x30E2, 0xD9, 0, 1 },  /* HPH_SURGE_HPHLR_SURGE_EN (wcd938x.c:392); ref 2146 = d9                          */
    { 0x346B, 0x4C, 0, 1 },  /* DIGITAL_INTR_MASK_0 (regmap-irq mask_base, wcd938x.c:281); ref 2339 = 4c         */
    /* TX path (what the ADC2/ADC4 DAPM events leave in Fedora) */
    { 0x3405, 0x00, 0, 1 },  /* DIGITAL_SWR_TX_CLK_RATE: 9.6 MHz (wcd938x.c:314 set_swr_clk_rate); ref 2245 = 00 */
    { 0x3408, 0x18, 0, 1 },  /* CDC_ANA_CLK_CTL ANA_TX_CLK_EN + DIV2 (wcd938x.c:1182, :1185); ref 2248 = 18        */
    { 0x3409, 0xF0, 0, 1 },  /* CDC_DIG_CLK_CTL TXD0..3_CLK_EN (wcd938x.h:351-354, wcd938x.c:1382); ref 2249 = f0 */
    { 0x3417, 0x1F, 0, 1 },  /* CDC_ANA_TX_CLK_CTL (wcd938x.c:1388 TX_SC_CLK_EN); ref 2259 = 1f                  */
    { 0x3457, 0x02, 0, 1 },  /* CDC_REQ_CTL FS_RATE_4P8=1 NO_NOTCH=0 (wcd938x.c:1238, :1241); ref 2323 = 02        */
    { 0x3410, 0x30, 0, 1 },  /* CDC_TX_ANA_MODE_0_1: TXD1 (ADC2) NORMAL (wcd938x.c:1259, .h:368); ref 2256 = 30  */
    { 0x3411, 0x30, 0, 1 },  /* CDC_TX_ANA_MODE_2_3: TXD3 (ADC4) NORMAL (wcd938x.c:1275, .h:371); ref 2257 = 30  */
    { 0x3127, 0x80, 0, 1 },  /* TX_NEW_AMIC_MUX_CFG bit7: ADC2 MUX = INP3 (AMIC3) (wcd938x.c:1714); ref 2170 = 80 */
    { 0x300F, 0x34, 1, 0 },  /* ANA_TX_CH2: ADC2 gain 20 + HPF2_INIT (bit5, wcd938x.h:28; wcd938x.c:1242), 1 ms   */
    { 0x300F, 0x14, 0, 1 },  /* ANA_TX_CH2: HPF2_INIT = 0 (wcd938x.c:1285), ADC2 gain 20; ref 1990 = 14          */
    { 0x3011, 0x34, 1, 0 },  /* ANA_TX_CH4: ADC4 gain 20 + HPF4_INIT (bit5, wcd938x.h:32), 1 ms                   */
    { 0x3011, 0x14, 0, 1 },  /* ANA_TX_CH4: HPF4_INIT = 0, ADC4 gain 20; ref 1992 = 14                            */
    { 0x3025, 0x63, 0, 1 },  /* ANA_MICB3: EN=01 + 2.75 V (wcd938x.h:72-74, wcd938x.c:1390-1392; DTS :243); ref 2012 = 63 */
    { 0x3026, 0x63, 0, 1 },  /* ANA_MICB4: EN=01 + 2.75 V (DTS :244); ref 2013 = 63                               */
};

/* MIC BIAS3/4 on before a stream (M3/M4) and off (EN=00, voltage kept, the form MICB1 has in ref 2009 = 23) after it. */
static const PMC_WR pmc_micb_on[]  = { { 0x3025, 0x63, 0, 1 }, { 0x3026, 0x63, 0, 1 } };   /* ref 2012/2013 */
static const PMC_WR pmc_micb_off[] = { { 0x3025, 0x23, 0, 1 }, { 0x3026, 0x23, 0, 1 } };   /* wcd938x.c:1418-1419 EN=0 */

/* TX macro (0x03220000, MMIO, offsets = CDC_TX_* of lpass-tx-macro.c:19-107). PATH_CTL (clock enable) last. */
typedef struct { unsigned short off; unsigned int val; } PMC_MM;
static const PMC_MM pmc_txm_stream[] = {
    { 0x0088, 0x00 },        /* TOP_CSR_SWR_CTRL; ref 1033                                                       */
    { 0x0090, 0x01 },        /* TOP_CSR_FREQ_MCLK; ref 1035                                                      */
    { 0x00A4, 0x0C },        /* TOP_CSR_TX_I2S_CTL; ref 1040                                                     */
    { 0x00C0, 0x0E }, { 0x00C4, 0x0E }, { 0x00C8, 0x0E }, { 0x00CC, 0x0E },   /* SWR_DMIC0..3_CTL; ref 1047-1050   */
    { 0x00D0, 0x00 }, { 0x00D4, 0x00 },                                       /* SWR_AMIC0/1_CTL; ref 1051-1052    */
    { 0x0100, 0x04 },        /* ADC_MUX0_CFG0: DEC0 SMIC = SWR "ADC3" (= WCD ADC4) (lpass-tx-macro.c:1642); ref 1063 */
    { 0x0104, 0x01 },        /* ADC_MUX0_CFG1: DEC0 = SWR_MIC; ref 1064                                          */
    { 0x0108, 0x02 },        /* ADC_MUX1_CFG0: DEC1 SMIC = SWR "ADC1" (= WCD ADC2); ref 1065 (1.0.6.6 had 0x01 = ADC1) */
    { 0x010C, 0x01 },        /* ADC_MUX1_CFG1: DEC1 = SWR_MIC; ref 1066                                          */
    { 0x0110, 0x00 }, { 0x0114, 0x00 }, { 0x0118, 0x00 }, { 0x011C, 0x00 },   /* ADC_MUX2/3; ref 1067-1070         */
    { 0x0404, 0x10 }, { 0x0408, 0x0B },                  /* TX0 PATH_CFG0/CFG1; ref 1256-1257                      */
    { 0x040C, 0xFC },        /* TX0_TX_VOL_CTL -4 dB (lpass-tx-macro.c:98, TX_DEC0 Volume 80); ref 1258           */
    { 0x0418, 0x01 }, { 0x041C, 0x3C }, { 0x0420, 0x20 }, { 0x042C, 0x0A },   /* TX0 SEC2/3/4/7; ref 1261-1263, 1266 */
    { 0x0484, 0x10 }, { 0x0488, 0x0B },                  /* TX1 PATH_CFG0/CFG1; ref 1288-1289                      */
    { 0x048C, 0xFC },        /* TX1_TX_VOL_CTL -4 dB (TX_DEC1 Volume 80); ref 1290                                */
    { 0x0498, 0x01 }, { 0x049C, 0x3C }, { 0x04A0, 0x20 },                     /* TX1 SEC2/3/4; ref 1293-1295        */
    { 0x0400, 0x24 },        /* TX0_TX_PATH_CTL: clk en + 48 kHz (lpass-tx-macro.c:89); ref 1255                  */
    { 0x0480, 0x24 },        /* TX1_TX_PATH_CTL; ref 1287                                                         */
};

#define PMC_N(a) ((unsigned int)(sizeof(a) / sizeof((a)[0])))

/* ---- 1.0.7.6 review F4-F6: swr2 master / WCD TX slave data ports (drivers/soundwire/qcom.c, sdw_registers.h) ---- */
/* MCP_CFG (qcom.c:94): only MAX_NUM_OF_CMD_NO_PINGS (bits 21:17, qcom.c:95) = SWRM_DEF_CMD_NO_PINGS 0x1f (qcom.c:96),
 * written with u32p_replace_bits as qcom.c:851-853. Bits 16:8 are left as they are (1.0.6.6 set 0x003FFF00). */
#define PMC_MCP_CFG_MASK 0x003E0000u
#define PMC_MCP_CFG_VAL  0x003E0000u
static unsigned int pmc_mcp_cfg(unsigned int old) { return (old & ~PMC_MCP_CFG_MASK) | PMC_MCP_CFG_VAL; }

/* WCD TX slave: ADC2 = DP1 (ADC_1_2_PORT) ch BIT(1), ADC4 = DP2 (ADC_3_4_PORT) ch BIT(1) (wcd938x-sdw.c:36-39).
 * DPn registers: n * 0x100 + 0x20/0x30 (bank 0/1) + field (sdw_registers.h DPN_*). Values other than ChannelEn = 1.0.6.6
 * (no Fedora dump of SCP/DP registers yet, R0). PREPARECTRL (0x0105/0x0205) is not written: WCD938x data ports are
 * simple_ch_prep_sm (review F6). */
static const PMC_WR pmc_dp_bank1[] = {
    { 0x0102, 0x00, 0, 0 }, { 0x0202, 0x00, 0, 0 },                              /* DPn_PORTCTRL                    */
    { 0x0132, 0x01, 0, 0 }, { 0x0134, 0x01, 0, 0 }, { 0x0135, 0x00, 0, 0 }, { 0x0138, 0x00, 0, 0 },   /* DP1 bank 1    */
    { 0x0232, 0x01, 0, 0 }, { 0x0234, 0x00, 0, 0 }, { 0x0235, 0x00, 0, 0 }, { 0x0238, 0x01, 0, 0 },   /* DP2 bank 1    */
};
static const PMC_WR pmc_dp_bank0[] = {
    { 0x0122, 0x01, 0, 0 }, { 0x0124, 0x01, 0, 0 }, { 0x0125, 0x00, 0, 0 }, { 0x0128, 0x00, 0, 0 },   /* DP1 bank 0    */
    { 0x0222, 0x01, 0, 0 }, { 0x0224, 0x00, 0, 0 }, { 0x0225, 0x00, 0, 0 }, { 0x0228, 0x01, 0, 0 },   /* DP2 bank 0    */
    { 0x0120, 0x02, 0, 1 },  /* DP1 ChannelEn bank 0: ch BIT(1) = ADC2 only (1.0.6.6: 0x03 = ADC1+ADC2)              */
    { 0x0220, 0x02, 0, 1 },  /* DP2 ChannelEn bank 0: ch BIT(1) = ADC4 only                                          */
};
/* swr2 master ports 2/3 (pipa DTS :1029 qcom,tx-port-mapping = <2 3 4 5>). Offsets qcom.c:102-108:
 * PORT_CTRL 0x1124, PORT_CTRL_2 0x1128, BLOCK_CTRL_1 0x112C, PORT_HCTRL 0x1134 (+0x100 per port, +0x40 for bank 1).
 * HCTRL = (SWR_HSTOP_MAX_VAL 0xF << 4) | SWR_HSTART_MIN_VAL 0 = 0xF0 (qcom.c:135-136, :1029); 1.0.6.6 wrote 0.
 * PORT_CTRL EN_CHAN (bits 31:24, qcom.c:117) = 0x02 on bank 0 (1.0.6.6: 0x03). */
static const PMC_MM pmc_mp_bank1[] = {
    { 0x105C, 0x0F },                                                   /* MCP_FRAME_CTRL_BANK1 (qcom.c:89): 50x16     */
    { 0x122C, 0x00 }, { 0x1268, 0x00 }, { 0x1274, 0xF0 }, { 0x1264, 0x00000101u },   /* port 2: BLK1, CTRL_2, HCTRL, CTRL */
    { 0x132C, 0x00 }, { 0x1368, 0x01 }, { 0x1374, 0xF0 }, { 0x1364, 0x00000001u },   /* port 3                       */
    { 0x1424, 0x00 }, { 0x1464, 0x00 }, { 0x1524, 0x00 }, { 0x1564, 0x00 },          /* ports 4/5 off (both banks)   */
};
static const PMC_MM pmc_mp_bank0[] = {
    { 0x101C, 0x0F },                                                   /* MCP_FRAME_CTRL_BANK0                         */
    { 0x1228, 0x00 }, { 0x1234, 0xF0 }, { 0x1224, 0x02000101u },        /* port 2: CTRL_2, HCTRL, CTRL (EN_CHAN 0x02)   */
    { 0x1328, 0x01 }, { 0x1334, 0xF0 }, { 0x1324, 0x02000001u },        /* port 3                                       */
};

/* ---- 1.0.7.6 review F1/F7: teardown order (pure; elish_sound.c mic_teardown runs exactly these actions) ----
 * stream close (APR, while clocks are on) -> MIC BIAS off (SWR, only while LPASS MMIO is alive) -> TX/VA macro clocks off
 * (MMIO, Linux order: swclk_gate_disable lpass-tx-macro.c:2171-2174, tx_macro_mclk_enable(false) :641-644,
 * va fsgen off lpass-va-macro.c:473-477) -> AFE clocks off (APR) -> devote (APR, only non-zero handles). */
#define PMC_A_STREAM   1u   /* ASM/ADM/AFE close of the capture session + DMA free                      */
#define PMC_A_MICB_OFF 2u   /* SWR: MICB3/4 = 0x23                                                       */
#define PMC_A_FORGET   3u   /* MMIO not possible any more: flags only, no write                           */
#define PMC_A_MACRO_OFF 4u  /* MMIO: TX SWR_CONTROL 0, FS_CNT EN 0, MCLK EN 0; VA MCLK EN 0, FS_CNT EN 0   */
#define PMC_A_CLK_OFF  5u   /* APR: CLOCK_SET en 0 for each clock the mic enabled                         */
#define PMC_A_DEVOTE   6u   /* APR: HW_DEVOTE for each vote with a non-zero handle                       */
typedef struct {
    int adsp_ok, stream, micb, txm, clk_mclk, clk_npl, held_macro, held_dcodec;
    unsigned int h_macro, h_dcodec;
} PMC_TD;

/* LPASS macro / swr2 MMIO allowed: ADSP up, both clocks and both votes (non-zero handles) still held */
static int pmc_mmio_alive(const PMC_TD *t)
{
    return t->adsp_ok && t->clk_mclk && t->clk_npl && t->held_macro && t->held_dcodec && t->h_macro && t->h_dcodec;
}

static unsigned int pmc_teardown(const PMC_TD *t, unsigned char *a, unsigned int max)
{
    unsigned int n = 0;
    int alive = pmc_mmio_alive(t);
    if (t->stream && t->adsp_ok && n < max) a[n++] = PMC_A_STREAM;
    if (t->micb && n < max) a[n++] = (alive && t->txm) ? PMC_A_MICB_OFF : PMC_A_FORGET;
    else if (t->stream && !t->adsp_ok && n < max) a[n++] = PMC_A_FORGET;
    if (t->txm && alive && n < max) a[n++] = PMC_A_MACRO_OFF;
    if (t->adsp_ok && (t->clk_mclk || t->clk_npl) && n < max) a[n++] = PMC_A_CLK_OFF;
    if (t->adsp_ok && ((t->held_macro && t->h_macro) || (t->held_dcodec && t->h_dcodec)) && n < max) a[n++] = PMC_A_DEVOTE;
    return n;
}

/* ---- 1.0.7.6 re-review Z1: ADSP lost during the teardown (pure engine; mic_teardown in elish_sound.c is a thin wrapper).
 * ops->lost() = ADSP crash flag (SMP2P slave-kernel fatal bit / GLINK down or broken) OR a capture close sent with a wait
 * got no answer. Asked once before the first action (only when there is something to tear down - the MicEnable=0 state
 * never calls it) and once after STREAM. lost -> the rest is re-planned with adsp_ok 0: FORGET only, no LPASS MMIO
 * (MICB_OFF / MACRO_OFF) and no further APR (CLK_OFF / DEVOTE), so no more waits. */
typedef struct {
    void *ctx;
    void (*fill)(void *ctx, PMC_TD *t, int adsp_ok);         /* current driver state -> PMC_TD                    */
    void (*act)(void *ctx, unsigned char a, int adsp_ok);    /* runs one PMC_A_* action                           */
    int  (*lost)(void *ctx);                                 /* 1 = ADSP crashed or a capture close went unanswered */
} PMC_OPS;

static unsigned int pmc_teardown_run(const PMC_OPS *o, int adsp_ok, int full)
{
    PMC_TD t;
    unsigned char a[8];
    unsigned int n, i, done = 0;
    int ok = adsp_ok;
    o->fill(o->ctx, &t, ok);
    n = pmc_teardown(&t, a, 8);
    if (n && ok && o->lost(o->ctx)) {                        /* crashed before we started: FORGET only */
        ok = 0;
        o->fill(o->ctx, &t, 0);
        n = pmc_teardown(&t, a, 8);
    }
    for (i = 0; i < n; i++) {
        if (!full && a[i] > PMC_A_FORGET) break;
        o->act(o->ctx, a[i], ok);
        done++;
        if (a[i] == PMC_A_STREAM && o->lost(o->ctx)) {       /* close unanswered: never STREAM again (adsp_ok 0) */
            ok = 0;
            o->fill(o->ctx, &t, 0);
            n = pmc_teardown(&t, a, 8);
            i = (unsigned int)-1;                            /* restart with the new plan (i++ -> 0) */
        }
    }
    return done;
}

/* ---- 1.0.7.6 re-review Z2: capture DMA buffer ownership.
 * mapped: the DSP holds an ASM map of the buffer. unconfirmed: an unmap was due but no ACK came (timeout, no wait,
 * ADSP lost) - the DSP may still DMA into it, so the buffer is NOT freed in the stream teardown; close_hw frees it only
 * after elish_adsp_stop (PAS_SHUTDOWN). A confirmed buffer is freed where 1.0.7.5 freed it (close_hw, before
 * elish_adsp_stop) or right in the stream teardown. A buffer that was never mapped is the driver's alone. */
typedef struct { int mapped, unconfirmed, buf; } PMC_CAP;

/* stream teardown (STREAM with unmap_acked = the ASM UNMAP answer; FORGET with 0). Returns 1 = free the buffer now. */
static int pmc_cap_stream_close(PMC_CAP *c, int unmap_acked)
{
    if (c->mapped && !unmap_acked) c->unconfirmed = 1;
    c->mapped = 0;
    if (c->buf && !c->unconfirmed) { c->buf = 0; return 1; }
    return 0;
}

/* close_hw: adsp_stopped 0 = before elish_adsp_stop, 1 = after. Returns 1 = free the buffer now. */
static int pmc_cap_close_hw(PMC_CAP *c, int adsp_stopped)
{
    if (!c->buf) return 0;
    if (!adsp_stopped && (c->mapped || c->unconfirmed)) return 0;
    c->buf = 0;
    if (adsp_stopped) c->mapped = c->unconfirmed = 0;
    return 1;
}

/* ---- 1.0.8.0: what the ADSP may still hold after a capture close it did not answer (MicStage 4 only) ----
 * Until 1.0.7.8 one unanswered close meant: no microphone until the reboot. Now the rest of the close is owed and the next
 * capture start sends it first, in the order of the normal close, stopping at the first command without an answer.
 * STREAM / COPP / AFE: any answer settles them (a refusal = it was not open any more). MAP decides about memory: only a
 * confirmed unmap settles it - status 0 now, or a late status 0 of an earlier unmap of the same map. A refused unmap is not
 * sent again; the buffer then stays with the driver until the ADSP stops, as in 1.0.7.8. */
#define PMC_OW_STREAM 1u
#define PMC_OW_COPP   2u
#define PMC_OW_AFE    4u
#define PMC_OW_MAP    8u
typedef struct { unsigned int items, copp, map; int have_map, map_refused; } PMC_OWE;

/* the next command to send, 0 = nothing (left) that can be sent */
static unsigned int pmc_owe_next(const PMC_OWE *o)
{
    if (o->items & PMC_OW_STREAM) return PMC_OW_STREAM;
    if (o->items & PMC_OW_COPP) return PMC_OW_COPP;
    if (o->items & PMC_OW_AFE) return PMC_OW_AFE;
    return ((o->items & PMC_OW_MAP) && o->have_map && !o->map_refused) ? PMC_OW_MAP : 0u;
}

/* result of that command; returns 1 = go on with the next one, 0 = no answer: send nothing more now */
static int pmc_owe_done(PMC_OWE *o, unsigned int item, int answered, int ok)
{
    if (!answered) return 0;
    if (item == PMC_OW_MAP && !ok) { o->map_refused = 1; return 1; }
    o->items &= ~item;
    return 1;
}

/* Tokens of the commands whose late answer matters: MAP (its handle), UNMAP (its status 0), ADM OPEN (its COPP).
 * 0x02000000 = outside the automatic tokens (< 0x01000000), the diagnostic ones and the READ / WRITE bits. gen = number
 * of the stream open; every unmap of one map has the same token, so the first confirmation counts whenever it comes. */
#define PMC_LT_BASE  0x02000000u
#define PMC_LT_MAP   1u
#define PMC_LT_UNMAP 2u
#define PMC_LT_COPP  3u
static unsigned int pmc_lt_token(unsigned int kind, unsigned int gen) { return PMC_LT_BASE | (kind << 16) | (gen & 0xffffu); }
static unsigned int pmc_lt_kind(unsigned int tok)
{
    unsigned int k = (tok >> 16) & 0xffu;
    return ((tok & 0xff000000u) == PMC_LT_BASE && k >= PMC_LT_MAP && k <= PMC_LT_COPP) ? k : 0u;
}

static unsigned int pmc_isqrt64(unsigned long long v)
{
    unsigned long long r = 0, bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    return (unsigned int)r;
}

/* peak / sum of squares per channel over interleaved 16-bit frames (ch 1 or 2) */
typedef struct { unsigned int peak[2]; unsigned long long sq[2]; unsigned long long n; unsigned int clip[2]; } PMC_STAT;

static void pmc_stat_add(PMC_STAT *s, const short *x, unsigned int frames, unsigned int ch)
{
    unsigned int f, c;
    if (ch < 1u || ch > 2u) return;
    for (f = 0; f < frames; f++) {
        for (c = 0; c < ch; c++) {
            int v = x[f * ch + c];
            unsigned int a = (unsigned int)(v < 0 ? -v : v);
            if (a > s->peak[c]) s->peak[c] = a;
            if (v == 32767 || v == -32768) s->clip[c]++;
            s->sq[c] += (unsigned long long)a * a;
        }
    }
    s->n += frames;
}

static unsigned int pmc_stat_rms(const PMC_STAT *s, unsigned int c)
{
    return (c < 2u && s->n) ? pmc_isqrt64(s->sq[c] / s->n) : 0u;
}

/* ---- 1.0.7.7 M4 (MicStage 4 only): capture stream bookkeeping, pure, host-tested (tests/mic_test.c section 10).
 * The DSP fills PMC_CAP_SLOTS buffers of 20 ms (PMC_RD_FRAMES, the read size proven by M3 on 17.12) in the order they
 * were queued; the capture thread copies them into the WaveRT ring (always 48 kHz / 16 bit / 2 ch). */
#define PMC_CAP_SLOTS    6u
#define PMC_SLOT_BYTES   8192u      /* slot spacing in the DMA buffer (6 x 8192 = MIC_CAP_BYTES)  */
#define PMC_RD_FRAMES    960u       /* 20 ms at 48 kHz; 2 ch = 3840 bytes                          */
#define PMC_OUT_FRAME    4u         /* WaveRT frame: 2 ch x 16 bit                                 */
#define PMC_BYTES_PER_MS 192u       /* 48 frames x 4 bytes                                         */
#define PMC_M4_STALL_US  1000000ull /* no data for 1 s -> this capture has failed                  */
#define PMC_M4_MAX_ERR   8u         /* consecutive refused / failed reads -> this capture has failed */
#define PMC_M4_MAX_FAILS 3u         /* failed captures in a row -> no further opens until reboot   */

/* completed slots are consumed strictly in queue order: 5 before 0 after a wrap, although bit 0 is lower */
typedef struct { unsigned int next, done; } PMC_RING;
static void pmc_ring_init(PMC_RING *r) { r->next = 0; r->done = 0; }
static void pmc_ring_add(PMC_RING *r, unsigned int mask) { r->done |= mask & ((1u << PMC_CAP_SLOTS) - 1u); }
static int pmc_ring_pop(PMC_RING *r, unsigned int *slot)
{
    if (!(r->done & (1u << r->next))) return 0;
    *slot = r->next;
    r->done &= ~(1u << r->next);
    r->next = (r->next + 1u) % PMC_CAP_SLOTS;
    return 1;
}

/* Usable bytes of a READ_DONE (status, enc_framesize, offset) in a slot of cap bytes; 0 = failed read, nothing is copied.
 * Accepted only: status 0, offset 0, size <= cap, size a multiple of 4. Size 0 counts as a full buffer (the rule M3
 * measured with; the slot is ours, so the copy stays inside it). */
static unsigned int pmc_rd_len(unsigned int status, unsigned int size, unsigned int off, unsigned int cap)
{
    if (status != 0u || off != 0u || size > cap || (size % 4u) != 0u || (cap % 4u) != 0u) return 0u;
    return size ? size : cap;
}

/* DMA buffer -> cached memory in aligned 32-bit loads only: safe for every MmNonCached mapping (a memcpy may use unaligned
 * or vector loads, which fault on Device memory). src and dst 4-aligned, bytes a multiple of 4 (pmc_rd_len). */
static void pmc_copy32(unsigned int *dst, const volatile unsigned int *src, unsigned int bytes)
{
    unsigned int i;
    for (i = 0; i < bytes / 4u; i++) dst[i] = src[i];
}

/* frames of ch (1 or 2) channels -> stereo ring of size bytes (a multiple of 4) at offset off; returns the new offset */
static unsigned int pmc_cap_put(unsigned char *ring, unsigned int size, unsigned int off, const short *x, unsigned int frames, unsigned int ch)
{
    unsigned int f;
    for (f = 0; f < frames; f++) {
        short *d = (short *)(ring + off);
        d[0] = x[f * ch];
        d[1] = (ch > 1u) ? x[f * ch + 1u] : x[f * ch];
        off += PMC_OUT_FRAME;
        if (off >= size) off = 0;
    }
    return off;
}

/* Capture position reported to Windows. total = bytes written to the ring since KSSTATE_STOP. Between two 20 ms arrivals
 * the position moves with the clock from base (total before the last arrival) to total: never past written data, never
 * backwards. freeze (pause / stop of the thread): base = total. */
typedef struct { unsigned long long total, base, t_us; } PMC_POS;
static void pmc_pos_reset(PMC_POS *p) { p->total = p->base = p->t_us = 0; }
static void pmc_pos_arrive(PMC_POS *p, unsigned int bytes, unsigned long long now_us) { p->base = p->total; p->total += bytes; p->t_us = now_us; }
static void pmc_pos_freeze(PMC_POS *p) { p->base = p->total; }
static unsigned long long pmc_pos_get(const PMC_POS *p, unsigned long long now_us)
{
    unsigned long long el = now_us > p->t_us ? now_us - p->t_us : 0, n, span = p->total - p->base;
    if (el >= 1000000ull) return p->total;
    n = (el * PMC_BYTES_PER_MS / 1000ull) & ~3ull;
    return p->base + (n < span ? n : span);
}

/* 0 = running, 1 = no data for PMC_M4_STALL_US, 2 = too many consecutive read errors */
static int pmc_cap_fault(unsigned long long now_us, unsigned long long last_us, unsigned int cerr)
{
    if (cerr >= PMC_M4_MAX_ERR) return 2;
    return (now_us > last_us && now_us - last_us > PMC_M4_STALL_US) ? 1 : 0;
}

/* consecutive failed captures: good (data and no fault) clears the count */
static unsigned int pmc_m4_fails(unsigned int fails, int good) { return good ? 0u : (fails < 0xffffu ? fails + 1u : fails); }
/* 1 = good (data, no fault), 0 = failed (fault, or more than PMC_M4_NODATA_US without any data), -1 = closed too early to tell */
#define PMC_M4_NODATA_US 300000ull
static int pmc_m4_verdict(unsigned int ok, int fault, unsigned long long run_us)
{
    if (fault != 0) return 0;
    if (ok != 0u) return 1;
    return run_us > PMC_M4_NODATA_US ? 0 : -1;
}
static int pmc_m4_allowed(unsigned int fails) { return fails < PMC_M4_MAX_FAILS; }

/* The only capture-pin format: 48 kHz, 16 bit, 2 channels, PCM (is_pcm: WAVE_FORMAT_PCM or EXTENSIBLE + PCM subformat).
 * Needed because a KSDATARANGE_AUDIO gives MaximumChannels: a mono request passes the port's range check. */
static int pmc_m4_format_ok(int is_pcm, unsigned int ch, unsigned int rate, unsigned int bits, unsigned int align)
{
    return is_pcm && ch == 2u && rate == 48000u && bits == 16u && align == PMC_OUT_FRAME;
}
