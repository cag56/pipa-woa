/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi Pad 6 (pipa, SM8250-AC): 4x Awinic AW88261 smart amps for Windows ARM64.
 *
 * Replaces elish_cs35l41.c of lgs3137's elish-audio and keeps its elish_speaker_* API.
 * The I2C bit-bang helpers (QUP0 SE1 / SE3 pins taken over as GPIOs) come from that file.
 * The amp sequence follows Linux sound/soc/codecs/aw88261.c as patched for pipa (pipa-mainline):
 *   soft reset, profile 0 ("Music") registers from aw88230_2113_pipa.bin (Awinic ACF container),
 *   SYSCTRL / I2SCTRL1 / I2SCTRL2 / I2SCTRL3 forced to the pipa values (TDM, rx slot), then
 *   power up: PWDN off, PLL check, AMPPD off, SYSST check, ULS-HMUTE off, HMUTE off, volume.
 *
 * Bus 0 (QUP0 SE1, gpio4 SDA / gpio5 SCL):  0x36 "pr" (channel 0, rx slot 1, reset gpio144)
 *                                           0x37 "sl" (channel 1, rx slot 1, reset gpio62)
 * Bus 1 (QUP0 SE3, gpio119 SDA / gpio120 SCL): 0x34 "pl" (channel 2, rx slot 0, reset gpio6)
 *                                              0x35 "sr" (channel 3, rx slot 0, reset gpio78)
 * Register access: 8-bit register, 16-bit value, big endian on the wire.
 */
#include "elish_hw.h"

#define TLMM_WEST_PHYS      0x0F100000ULL
#define TLMM_SOUTH_PHYS     0x0F500000ULL
#define TLMM_NORTH_PHYS     0x0F900000ULL
#define TLMM_TILE_SIZE      0x00100000u
#define PIPA_NUM_AMPS       4u

#define GPIO_CFG(pin)       ((pin) * 0x1000u)
#define GPIO_IO(pin)        ((pin) * 0x1000u + 4u)
#define CFG_OUTPUT          (1u << 9)

/* AW88261 registers / bits (Linux aw88261.h) */
#define AW_ID               0x00
#define AW_SYSST            0x01
#define AW_SYSINT           0x02
#define AW_SYSCTRL          0x04
#define AW_SYSCTRL2         0x05
#define AW_I2SCTRL1         0x06
#define AW_I2SCTRL2         0x07
#define AW_I2SCTRL3         0x08
#define AW_CHIP_ID          0x2113
#define AW_SOFT_RESET       0x55aa
#define AW_PWDN             (1u << 0)
#define AW_AMPPD            (1u << 1)
#define AW_HMUTE            (1u << 8)
#define AW_ULS_HMUTE        (1u << 14)
#define AW_PLLS             (1u << 0)
#define AW_NOCLKS           (1u << 5)
#define AW_SYSST_CHECK      ((1u << 9) | (1u << 8) | (1u << 4) | (1u << 0))   /* BSTS SWS CLKS PLLS */
#define AW_VOL_MASK         0x03ffu
#define AW_MUTE_VOL         (90u * 8u)            /* 1/8 dB units */
#define AW_VOL_STEP         (6u * 8u)

typedef struct {
    u8         bus;
    u8         addr;
    const char *name;
    u32        rst_pin;
    u16        channel;    /* awinic,audio-channel: selects the ACF entry */
    u16        rx_slot;
} PIPA_AMP_DESC;

static const PIPA_AMP_DESC g_amps[PIPA_NUM_AMPS] = {
    { 0, 0x36, "pr", 144u, 0, 1 },
    { 0, 0x37, "sl", 62u,  1, 1 },
    { 1, 0x34, "pl", 6u,   2, 0 },
    { 1, 0x35, "sr", 78u,  3, 0 },
};

static const struct { u32 sda, scl; } g_i2c_bus[2] = {
    { 4u,   5u   }, /* QUP0 SE1 */
    { 119u, 120u }, /* QUP0 SE3 */
};

static const char g_tlmm_tile_map[] =
    "SSSSNNNNNNNNNNNNNNNNNNNNSSSSNNNNSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSNNNSSSSSSSS"
    "NNNNNNNNSSSSSSSNNNNNNNNNNNNNNNNNNNNNNNNNNNNNNNNNSSSSSSSSWWWWWWWWWWWWWWWWWWWWWWW"
    "WWWWWWWWWWWWWWWWWWWWWWWW";

static volatile u8 *g_tlmm[3]; /* 0=WEST, 1=SOUTH, 2=NORTH */
static u32 g_saved_cfg[2][2], g_saved_io[2][2];
static u32 g_reset_cfg[PIPA_NUM_AMPS], g_reset_io[PIPA_NUM_AMPS];
static u16 g_init_vol[PIPA_NUM_AMPS];   /* SYSCTRL2 volume from the profile, 1/8 dB */
static BOOLEAN g_present[PIPA_NUM_AMPS];
static BOOLEAN g_output_ready, g_output_on;
static u32 g_volume_atten = AW_MUTE_VOL;

/* 1.0.6.6: one lock for every amp I2C transaction (both bit-banged buses). Users: prepare, start (power-up,
 * retry), volume, health, dump, quiesce / stop, and the AmpPoll thread. A KMUTEX: PASSIVE_LEVEL callers only,
 * recursive for the owner. Initialised once in elish_speaker_prepare, before the first aw_read. */
static KMUTEX g_i2c_lock;
static BOOLEAN g_i2c_lock_init;

static void i2c_lock(void)   { if (g_i2c_lock_init) KeWaitForSingleObject(&g_i2c_lock, Executive, KernelMode, FALSE, NULL); }
static void i2c_unlock(void) { if (g_i2c_lock_init) KeReleaseMutex(&g_i2c_lock, FALSE); }

static volatile u8 *pin_tile(u32 pin)
{
    if (pin >= sizeof(g_tlmm_tile_map) - 1) return g_tlmm[2];
    char t = g_tlmm_tile_map[pin];
    if (t == 'W') return g_tlmm[0];
    if (t == 'S') return g_tlmm[1];
    return g_tlmm[2];
}

static u32 pin_rd_cfg(u32 pin) { return elish_rd32(pin_tile(pin), GPIO_CFG(pin)); }
static u32 pin_rd_io(u32 pin)  { return elish_rd32(pin_tile(pin), GPIO_IO(pin)); }
static void pin_wr_cfg(u32 pin, u32 v) { elish_wr32(pin_tile(pin), GPIO_CFG(pin), v); }
static void pin_wr_io(u32 pin, u32 v)  { elish_wr32(pin_tile(pin), GPIO_IO(pin), v); }

/* ---- bit-banged I2C (from lgs3137 elish_cs35l41.c) ---- */
static void i2c_line(u32 pin, BOOLEAN release)
{
    pin_wr_io(pin, 0);
    pin_wr_cfg(pin, release ? 0 : CFG_OUTPUT);
}

static BOOLEAN i2c_level(u32 pin)
{
    return (pin_rd_io(pin) & 1u) != 0;
}

static BOOLEAN i2c_take(u8 bus)
{
    u32 pins[2] = { g_i2c_bus[bus].sda, g_i2c_bus[bus].scl };
    for (u32 i = 0; i < 2; i++) {
        g_saved_cfg[bus][i] = pin_rd_cfg(pins[i]);
        g_saved_io[bus][i]  = pin_rd_io(pins[i]);
    }
    i2c_line(pins[0], TRUE);
    i2c_line(pins[1], TRUE);
    elish_spin_us(10);
    if (!i2c_level(pins[0]) || !i2c_level(pins[1])) {
        for (u32 i = 0; i < 2; i++) {
            pin_wr_io(pins[i], g_saved_io[bus][i] & 2u);
            pin_wr_cfg(pins[i], g_saved_cfg[bus][i]);
        }
        return FALSE;
    }
    return TRUE;
}

static void i2c_give(u8 bus)
{
    u32 pins[2] = { g_i2c_bus[bus].sda, g_i2c_bus[bus].scl };
    for (u32 i = 0; i < 2; i++) {
        pin_wr_io(pins[i], g_saved_io[bus][i] & 2u);
        pin_wr_cfg(pins[i], g_saved_cfg[bus][i]);
    }
}

static void i2c_start(u8 bus)
{
    u32 sda = g_i2c_bus[bus].sda, scl = g_i2c_bus[bus].scl;
    i2c_line(sda, TRUE);
    i2c_line(scl, TRUE);
    elish_spin_us(2);
    i2c_line(sda, FALSE);
    elish_spin_us(2);
    i2c_line(scl, FALSE);
    elish_spin_us(2);
}

static void i2c_stop(u8 bus)
{
    u32 sda = g_i2c_bus[bus].sda, scl = g_i2c_bus[bus].scl;
    i2c_line(sda, FALSE);
    elish_spin_us(2);
    i2c_line(scl, TRUE);
    elish_spin_us(2);
    i2c_line(sda, TRUE);
    elish_spin_us(2);
}

static BOOLEAN i2c_bit(u8 bus, BOOLEAN out)
{
    u32 sda = g_i2c_bus[bus].sda, scl = g_i2c_bus[bus].scl;
    i2c_line(sda, out);
    elish_spin_us(1);
    i2c_line(scl, TRUE);
    for (u32 t = 0; t < 200 && !i2c_level(scl); t++) elish_dsb();
    if (!i2c_level(scl)) return FALSE;
    elish_spin_us(1);
    i2c_line(scl, FALSE);
    elish_dsb();
    return TRUE;
}

static BOOLEAN i2c_tx(u8 bus, u8 byte)
{
    u32 sda = g_i2c_bus[bus].sda, scl = g_i2c_bus[bus].scl;
    for (int b = 7; b >= 0; b--) {
        if (!i2c_bit(bus, ((byte >> b) & 1) != 0)) return FALSE;
    }
    i2c_line(sda, TRUE);
    elish_spin_us(1);
    i2c_line(scl, TRUE);
    for (u32 t = 0; t < 200 && !i2c_level(scl); t++) elish_dsb();
    if (!i2c_level(scl)) return FALSE;
    BOOLEAN ack = !i2c_level(sda);
    elish_spin_us(1);
    i2c_line(scl, FALSE);
    elish_dsb();
    return ack;
}

static BOOLEAN i2c_rx(u8 bus, u8 *byte, BOOLEAN ack)
{
    u32 sda = g_i2c_bus[bus].sda, scl = g_i2c_bus[bus].scl;
    u8 v = 0;
    i2c_line(sda, TRUE);
    for (int b = 7; b >= 0; b--) {
        elish_spin_us(1);
        i2c_line(scl, TRUE);
        for (u32 t = 0; t < 200 && !i2c_level(scl); t++) elish_dsb();
        if (!i2c_level(scl)) return FALSE;
        if (i2c_level(sda)) v |= (u8)(1u << b);
        elish_spin_us(1);
        i2c_line(scl, FALSE);
        elish_dsb();
    }
    *byte = v;
    return i2c_bit(bus, !ack);
}

/* ---- AW88261 register access ---- */
static BOOLEAN aw_read(u32 idx, u8 reg, u16 *val)
{
    u8 bus = g_amps[idx].bus, addr = g_amps[idx].addr;
    i2c_lock();
    if (!i2c_take(bus)) { i2c_unlock(); return FALSE; }
    i2c_start(bus);
    BOOLEAN ok = i2c_tx(bus, (u8)(addr << 1)) && i2c_tx(bus, reg);
    if (ok) {
        u8 b[2] = { 0 };
        i2c_start(bus);
        ok = i2c_tx(bus, (u8)((addr << 1) | 1)) && i2c_rx(bus, &b[0], TRUE) && i2c_rx(bus, &b[1], FALSE);
        if (ok) *val = (u16)((b[0] << 8) | b[1]);
    }
    i2c_stop(bus);
    i2c_give(bus);
    i2c_unlock();
    return ok;
}

/* HW WRITE (amp, I2C): every amp register write goes through here */
static BOOLEAN aw_write(u32 idx, u8 reg, u16 val)
{
    u8 bus = g_amps[idx].bus, addr = g_amps[idx].addr;
    i2c_lock();
    if (!i2c_take(bus)) { i2c_unlock(); return FALSE; }
    i2c_start(bus);
    BOOLEAN ok = i2c_tx(bus, (u8)(addr << 1)) && i2c_tx(bus, reg) &&
                 i2c_tx(bus, (u8)(val >> 8)) && i2c_tx(bus, (u8)val);
    i2c_stop(bus);
    i2c_give(bus);
    i2c_unlock();
    return ok;
}

/* HW WRITE (amp, I2C): read-modify-write; the lock is held across both halves so no other user
 * (the poller only reads, but volume / stop may run from different threads) splits the pair. */
static BOOLEAN aw_update(u32 idx, u8 reg, u16 mask, u16 val)
{
    u16 cur = 0;
    i2c_lock();
    BOOLEAN ok = aw_read(idx, reg, &cur) && aw_write(idx, reg, (u16)((cur & ~mask) | (val & mask)));
    i2c_unlock();
    return ok;
}

/* Linux DB_TO_REG_VAL: 6 dB steps in bits 9:6, 1/8 dB in bits 5:0 */
static u16 aw_db_to_reg(u32 v)
{
    return (u16)(((v / AW_VOL_STEP) << 6) + (v % AW_VOL_STEP));
}
static u32 aw_reg_to_db(u16 r)
{
    return ((u32)(r >> 6) * AW_VOL_STEP) + (r & 0x3fu);
}

/* pipa (12 Dec): the right-hand pair (pr, sl on QUP0 SE1) crackles above ~68 % on the Windows
 * slider while the left pair is clean to 100 %.  Their profiles are identical, so cap the right pair's
 * level at the 68 % point: Windows ~-5.6 dB + the 3 dB driver ceiling = 69 eighths of a dB. */
#define PIPA_RIGHT_MIN_ATTEN 69u

/* 1.0.6.5 switches (set per stream by elish_speaker_config; defaults = 1.0.6.4) */
static u32 g_right_floor = PIPA_RIGHT_MIN_ATTEN;   /* Parameters\RightAttenFloor */
static u32 g_start_retry;                          /* Parameters\AmpStartRetry, 0 = 1.0.6.4 (no retry) */

void elish_speaker_config(u32 right_floor, u32 start_retry)
{
    g_right_floor = right_floor;
    g_start_retry = start_retry;
}

/* HW WRITE (amp, I2C): SYSCTRL2 volume bits (read-modify-write), as 1.0.6.4 */
static BOOLEAN aw_set_volume(u32 idx, u32 atten)
{
    if (g_amps[idx].bus == 0 && atten < g_right_floor) atten = g_right_floor;
    u32 v = atten + g_init_vol[idx];
    if (v > AW_MUTE_VOL) v = AW_MUTE_VOL;
    return aw_update(idx, AW_SYSCTRL2, AW_VOL_MASK, aw_db_to_reg(v));
}

/* ---- ACF (Awinic config container, header version 1) ----
 * header 80 bytes: ..., ddt_size @0x34, ddt_num @0x38, hdr_offset @0x3C, hdr_version @0x40;
 * entries of 64 bytes: type, dev_name[16], dev_index, dev_bus, dev_addr, dev_profile, data_type,
 * data_size, data_offset, data_crc, reserved[5].  Entry type 2 (DEFAULT_TYPE: by channel),
 * data_type 4 (HDR_REG): a 0x3C-byte bin header, a pair count at 0x3C, then (u16 reg, u16 val). */
static const u8 *acf_profile_regs(const u8 *acf, u32 sz, u16 channel, u32 *pairs)
{
    if (sz < 80) return NULL;
    u32 ddt_num = *(const u32 *)(acf + 0x38), hoff = *(const u32 *)(acf + 0x3C);
    for (u32 i = 0; i < ddt_num; i++) {
        u32 o = hoff + i * 64u;
        if (o + 64u > sz) break;
        const u8 *e = acf + o;
        u32 type = *(const u32 *)e;
        u16 idx = *(const u16 *)(e + 20), prof = *(const u16 *)(e + 26);
        u32 dtype = *(const u32 *)(e + 28), dsz = *(const u32 *)(e + 32), doff = *(const u32 *)(e + 36);
        if (type != 2 || idx != channel || prof != 0 || dtype != 4) continue;
        if (doff + dsz > sz || dsz < 0x40) return NULL;
        u32 n = *(const u32 *)(acf + doff + 0x3C);
        if (0x40u + n * 4u != dsz) {
            elish_log("aw88261: ACF channel %u: pair count %u does not match size %u\n", channel, n, dsz);
            return NULL;
        }
        *pairs = n;
        return acf + doff + 0x40;
    }
    return NULL;
}

/* 1.0.6.5: the 1.0.6.4 aw_load_profile split in two so AmpStartRetry can repeat it after the ACF is freed:
 * aw_build_profile makes the register list (no I/O), aw_program writes it. Same registers, values and order. */
#define AW_PROF_MAX 64u
static u32 g_prof_n[PIPA_NUM_AMPS];
static u8  g_prof_reg[PIPA_NUM_AMPS][AW_PROF_MAX];
static u16 g_prof_val[PIPA_NUM_AMPS][AW_PROF_MAX];

static BOOLEAN aw_build_profile(u32 idx, const u8 *acf, u32 acf_sz)
{
    u32 n = 0;
    const u8 *p = acf_profile_regs(acf, acf_sz, g_amps[idx].channel, &n);
    if (!p) {
        elish_log("aw88261: %s: no Music profile for channel %u in the ACF\n", g_amps[idx].name, g_amps[idx].channel);
        return FALSE;
    }
    g_prof_n[idx] = 0;
    for (u32 i = 0; i < n; i++) {
        u8 reg = p[i * 4];
        u16 val = (u16)(p[i * 4 + 2] | (p[i * 4 + 3] << 8));
        switch (reg) {   /* the registers Linux aw88261_dev_reg_update writes */
        case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
        case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x20: case 0x21: case 0x22:
        case 0x23: case 0x60: case 0x61:
            break;
        default:
            continue;
        }
        if (reg == AW_ID || reg == AW_SYSST || reg == AW_SYSINT || reg == 0x20 || reg == 0x21 || reg == 0x22 || reg == 0x23)
            continue;                            /* read-only status registers */
        if (reg == AW_SYSCTRL)  val = 0x3240;    /* pipa: 0b0011_0010_0100_0000 */
        if (reg == AW_I2SCTRL1) val = 0x04E8;    /* pipa: 0b000_01_00_11_10_1000 */
        if (reg == AW_I2SCTRL2) val = (u16)(0x5000u | (g_amps[idx].rx_slot << 4) | g_amps[idx].rx_slot);   /* pipa: TDM, rx slot */
        if (reg == AW_I2SCTRL3) val = 0x00F6;
        if (reg == AW_SYSCTRL2) g_init_vol[idx] = (u16)aw_reg_to_db(val & AW_VOL_MASK);
        if (g_prof_n[idx] >= AW_PROF_MAX) {
            elish_log("aw88261: %s: profile has more than %u registers\n", g_amps[idx].name, AW_PROF_MAX);
            return FALSE;
        }
        g_prof_reg[idx][g_prof_n[idx]] = reg;
        g_prof_val[idx][g_prof_n[idx]] = val;
        g_prof_n[idx]++;
    }
    return TRUE;
}

/* HW WRITE (amp, I2C), unchanged from 1.0.6.4: soft reset (reg 0x00 = 0x55AA), the profile registers listed by
 * aw_build_profile, then Linux dev_init: SYSCTRL ULS_HMUTE|HMUTE|AMPPD|PWDN on, SYSCTRL2 volume = mute. */
static BOOLEAN aw_program(u32 idx)
{
    if (!aw_write(idx, AW_ID, AW_SOFT_RESET)) return FALSE;
    elish_sleep_ms(2);
    u32 written = 0;
    for (u32 i = 0; i < g_prof_n[idx]; i++) {
        u8 reg = g_prof_reg[idx][i];
        if (!aw_write(idx, reg, g_prof_val[idx][i])) {
            elish_log("aw88261: %s: write reg 0x%02x failed\n", g_amps[idx].name, reg);
            return FALSE;
        }
        written++;
    }
    elish_log("aw88261: %s: profile written (%u registers, init volume %u/8 dB, slot %u)\n",
              g_amps[idx].name, written, g_init_vol[idx], g_amps[idx].rx_slot);
    /* Linux dev_init: clear int, uls hmute, mute, amppd, pwdn */
    u16 dummy;
    aw_read(idx, AW_SYSINT, &dummy);
    aw_update(idx, AW_SYSCTRL, AW_ULS_HMUTE | AW_HMUTE | AW_AMPPD | AW_PWDN,
              AW_ULS_HMUTE | AW_HMUTE | AW_AMPPD | AW_PWDN);
    aw_set_volume(idx, AW_MUTE_VOL);
    return TRUE;
}

static BOOLEAN aw_load_profile(u32 idx, const u8 *acf, u32 acf_sz)
{
    return aw_build_profile(idx, acf, acf_sz) && aw_program(idx);
}

void elish_speaker_quiesce(void)
{
    if (!g_tlmm[0] || !g_tlmm[1] || !g_tlmm[2]) return;
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
        if (!g_present[i]) continue;
        aw_update(i, AW_SYSCTRL, AW_ULS_HMUTE | AW_HMUTE, AW_ULS_HMUTE | AW_HMUTE);
        aw_update(i, AW_SYSCTRL, AW_AMPPD | AW_PWDN, AW_AMPPD | AW_PWDN);
    }
    g_output_on = FALSE;
}

BOOLEAN elish_speaker_healthy(void)
{
    if (!g_output_ready || !g_output_on) return FALSE;
    u32 ok = 0;
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
        u16 st = 0;
        if (!g_present[i]) continue;
        if (aw_read(i, AW_SYSST, &st) && (st & AW_PLLS) && !(st & AW_NOCLKS)) ok++;
    }
    return ok > 0;
}

BOOLEAN elish_speaker_prepare(void)
{
    if (!g_i2c_lock_init) {   /* 1.0.6.6: before the first amp access */
        KeInitializeMutex(&g_i2c_lock, 0);
        g_i2c_lock_init = TRUE;
    }
    if (!g_tlmm[0]) g_tlmm[0] = (volatile u8 *)elish_map_io(TLMM_WEST_PHYS, TLMM_TILE_SIZE, FALSE);
    if (!g_tlmm[1]) g_tlmm[1] = (volatile u8 *)elish_map_io(TLMM_SOUTH_PHYS, TLMM_TILE_SIZE, FALSE);
    if (!g_tlmm[2]) g_tlmm[2] = (volatile u8 *)elish_map_io(TLMM_NORTH_PHYS, TLMM_TILE_SIZE, FALSE);
    if (!g_tlmm[0] || !g_tlmm[1] || !g_tlmm[2]) return FALSE;

    /* reset-gpios are active high in the pipa DT: drive low (reset), then high (run) */
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
        u32 pin = g_amps[i].rst_pin;
        g_reset_cfg[i] = pin_rd_cfg(pin);
        g_reset_io[i]  = pin_rd_io(pin);
        pin_wr_io(pin, 0);
        pin_wr_cfg(pin, CFG_OUTPUT);
    }
    elish_sleep_ms(2);
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) pin_wr_io(g_amps[i].rst_pin, 2);
    elish_sleep_ms(10);

    u32 acf_sz = 0, found = 0;
    u8 *acf = elish_load_fw("aw88230_2113_pipa.bin", &acf_sz);
    if (!acf) {
        elish_log("aw88261: aw88230_2113_pipa.bin missing\n");
        return FALSE;
    }
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
        u16 id = 0;
        g_present[i] = FALSE;
        if (!aw_read(i, AW_ID, &id)) {
            elish_log("aw88261: %s (bus %u addr 0x%x): no answer\n", g_amps[i].name, g_amps[i].bus, g_amps[i].addr);
            continue;
        }
        if (id != AW_CHIP_ID) {
            elish_log("aw88261: %s: unexpected chip id 0x%04x\n", g_amps[i].name, id);
            continue;
        }
        if (!aw_load_profile(i, acf, acf_sz)) continue;
        g_present[i] = TRUE;
        found++;
    }
    elish_free_fw(acf);
    elish_log("aw88261: %u of %u amps prepared\n", found, PIPA_NUM_AMPS);
    if (!found) return FALSE;
    g_output_on = FALSE;
    g_output_ready = TRUE;
    return TRUE;
}

/* 1.0.6.4 power-up of one amp (Linux aw88261_dev_start up to the SYSST check).
 * Returns 0 = full start, 1 = PLL not locked (amp put back in PWDN), 2 = SYSST check failed (amp left running, as 1.0.6.4).
 * HW WRITE (amp, I2C): SYSCTRL PWDN off, AMPPD off; PWDN on after a PLL failure. */
static u32 aw_power_up(u32 i, u16 *pst)
{
    u16 st = 0;
    u32 t;
    aw_update(i, AW_SYSCTRL, AW_PWDN, 0);
    elish_sleep_ms(2);
    for (t = 0; t < 40; t++) {
        if (aw_read(i, AW_SYSST, &st) && (st & AW_PLLS) && !(st & AW_NOCLKS)) break;
        elish_sleep_ms(2);
    }
    if (t == 40) {
        elish_log("aw88261: %s: PLL not locked (sysst 0x%04x) - no TDM clock?\n", g_amps[i].name, st);
        aw_update(i, AW_SYSCTRL, AW_PWDN, AW_PWDN);
        *pst = st;
        return 1;
    }
    aw_update(i, AW_SYSCTRL, AW_AMPPD, 0);
    elish_sleep_ms(1);
    for (t = 0; t < 10; t++) {
        if (aw_read(i, AW_SYSST, &st) && (st & AW_SYSST_CHECK) == AW_SYSST_CHECK) break;
        elish_sleep_ms(2);
    }
    *pst = st;
    if (t == 10) {
        elish_log("aw88261: %s: sysst check 0x%04x (continuing)\n", g_amps[i].name, st);
        return 2;
    }
    return 0;
}

/* Linux aw88261_dev_start (the TDM clock is already running when this is called) */
BOOLEAN elish_speaker_start(void)
{
    u32 started = 0;
    if (!g_output_ready) return FALSE;
    if (g_output_on) return TRUE;
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
        u16 st = 0;
        u32 r, k;
        if (!g_present[i]) continue;
        r = aw_power_up(i, &st);
        /* 1.0.6.5 AmpStartRetry (0 = 1.0.6.4, loop not entered), as Linux aw88261_start_pa with awinic,sync-flag.
         * HW WRITE (amp, I2C): SYSCTRL AMPPD+PWDN on, then aw_program (soft reset + the same profile registers as
         * prepare), then power-up again. */
        for (k = 0; r != 0 && k < g_start_retry; k++) {
            elish_log("aw88261: %s: start retry %u/%u (sysst 0x%04x)\n", g_amps[i].name, k + 1, g_start_retry, st);
            aw_update(i, AW_SYSCTRL, AW_AMPPD | AW_PWDN, AW_AMPPD | AW_PWDN);
            if (!aw_program(i)) break;
            r = aw_power_up(i, &st);
        }
        if (r == 1) continue;
        if (r != 0 && g_start_retry) {
            /* Linux leaves the amp off after the last failed start. HW WRITE (amp, I2C): SYSCTRL AMPPD+PWDN on. */
            elish_log("aw88261: %s: left off after %u retries (sysst 0x%04x)\n", g_amps[i].name, g_start_retry, st);
            aw_update(i, AW_SYSCTRL, AW_AMPPD | AW_PWDN, AW_AMPPD | AW_PWDN);
            continue;
        }
        /* HW WRITE (amp, I2C): SYSCTRL ULS_HMUTE off, HMUTE off (1.0.6.4) */
        aw_update(i, AW_SYSCTRL, AW_ULS_HMUTE, 0);
        aw_update(i, AW_SYSCTRL, AW_HMUTE, 0);
        {   u16 dummy; aw_read(i, AW_SYSINT, &dummy); aw_read(i, AW_SYSINT, &dummy); }
        elish_log("aw88261: %s: started (sysst 0x%04x)\n", g_amps[i].name, st);
        started++;
    }
    if (!started) return FALSE;
    g_output_on = TRUE;
    g_volume_atten = AW_MUTE_VOL;
    return TRUE;
}

/* 1.0.6.5 AmpDump: READ ONLY (aw_read over the same bit-banged pins; no write, no new MMIO).
 * "stop" (full): reads 0x02 SYSINT first - that read clears its latched bits, the same access elish_speaker_start
 * already makes - then the register set the Fedora reference dumps (s3-golden skip list: 17-1f 26 2c-2f 41-4f 5d-5f 69+).
 * "tick": SYSST, SYSCTRL, SYSCTRL2 and the VBAT/PVDD/DACST/ANASTA1 sensors, no SYSINT. */
static const u8 g_dump_full[] = {
    0x02, 0x00, 0x01, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x27, 0x28, 0x29,
    0x2A, 0x2B, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D,
    0x3E, 0x3F, 0x40, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C,
    0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
};
static const u8 g_dump_tick[] = { 0x01, 0x04, 0x05, 0x20, 0x21, 0x23, 0x28 };

static void hex_put(char *d, u32 v, u32 digits)
{
    for (u32 k = 0; k < digits; k++) {
        u32 nib = (v >> ((digits - 1u - k) * 4u)) & 0xFu;
        d[k] = (char)(nib < 10u ? '0' + nib : 'a' + nib - 10u);
    }
}

void elish_speaker_dump(const char *tag, u32 stream, BOOLEAN full)
{
    const u8 *regs = full ? g_dump_full : g_dump_tick;
    u32 nr = full ? (u32)sizeof(g_dump_full) : (u32)sizeof(g_dump_tick);
    if (!g_output_ready || !g_tlmm[0] || !g_tlmm[1] || !g_tlmm[2]) return;
    u32 ms = (u32)(elish_now_us() / 1000u);
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
        char line[8u * 14u + 1u];
        u32 pos = 0, in_line = 0;
        if (!g_present[i]) continue;
        for (u32 k = 0; k < nr; k++) {
            u16 v = 0;
            BOOLEAN ok = aw_read(i, regs[k], &v);
            line[pos++] = ' ';
            hex_put(line + pos, regs[k], 2); pos += 2;
            line[pos++] = '=';
            if (ok) hex_put(line + pos, v, 4);
            else { line[pos] = '-'; line[pos + 1] = '-'; line[pos + 2] = '-'; line[pos + 3] = '-'; }
            pos += 4;
            if (++in_line == 14u || k + 1u == nr) {
                line[pos] = 0;
                elish_log("awdump %s s=%u t=%u %s%s\n", tag, stream, ms, g_amps[i].name, line);
                pos = 0; in_line = 0;
            }
        }
    }
}

/* ---- 1.0.6.6 AmpPoll (Parameters\AmpPoll = period in ms, 0 = off, default 0): READ ONLY ----
 * Own thread; every period reads SYSST (0x01) and SYSINT (0x02) of each present amp under g_i2c_lock. The SYSINT
 * read clears its latched bits - the same access elish_speaker_start and the "stop" awdump already make - so with
 * AmpPoll on, the stop dump's 0x02 only covers the last period. No register write, no new MMIO.
 * Results stay in RAM (per-amp aggregates + a ring of the last AP_RING non-nominal samples) and are logged at
 * elish_amppoll_stop, from the playback thread (queued log, one file write at stream stop). */
#define AP_RING  2048u
#define AP_FIRST 32u
typedef struct { u32 t_ms; u16 st, intr; u8 amp, ok, rsv[2]; } AP_ENT;
typedef struct { u32 polls, fails, int_or, st_and, st_or, last_st; u32 bit[16], first_ms[16]; } AP_AMP;
static AP_ENT g_ap_ring[AP_RING];
static AP_ENT g_ap_first[AP_FIRST];
static u32 g_ap_n;
static AP_AMP g_ap[PIPA_NUM_AMPS];
static PETHREAD g_ap_thread;
static volatile LONG g_ap_stop;
static u32 g_ap_period, g_ap_stream, g_ap_t0, g_ap_t1, g_ap_maxgap;
static const char *const g_ap_bitname[16] = {
    "PLLS", "OTHS", "BOPS", "OCDS", "CLKS", "NOCLKS", "WDS", "CLIPS",
    "SWS", "BSTS", "OVPS", "BSTOCS", "DSPS", "ADPS", "UVLS", "OVP2S"
};

static void ap_record(u32 t, u32 amp, u16 st, u16 intr, BOOLEAN ok)
{
    AP_ENT e;
    e.t_ms = t; e.st = st; e.intr = intr; e.amp = (u8)amp; e.ok = ok ? 1u : 0u; e.rsv[0] = e.rsv[1] = 0;
    if (g_ap_n < AP_FIRST) g_ap_first[g_ap_n] = e;
    g_ap_ring[g_ap_n % AP_RING] = e;
    g_ap_n++;
}

static VOID ap_thread_fn(PVOID ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY - 1);   /* short lock holds; playback (LOW_REALTIME) still wins */
    elish_logq_bind(1, TRUE);
    u32 prev = 0;
    while (!InterlockedCompareExchange(&g_ap_stop, 0, 0)) {
        u32 t = (u32)(elish_now_us() / 1000u);
        if (prev && t - prev > g_ap_maxgap) g_ap_maxgap = t - prev;
        prev = t;
        for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
            u16 st = 0, in = 0;
            AP_AMP *a = &g_ap[i];
            if (!g_present[i]) continue;
            BOOLEAN ok = aw_read(i, AW_SYSST, &st) && aw_read(i, AW_SYSINT, &in);   /* reads only */
            a->polls++;
            if (!ok) { a->fails++; ap_record(t, i, st, in, FALSE); continue; }
            a->int_or |= in; a->st_and &= st; a->st_or |= st;
            for (u32 b = 0; b < 16u; b++) {
                if (in & (1u << b)) { if (!a->bit[b]) a->first_ms[b] = t; a->bit[b]++; }
            }
            if (in || (st & AW_SYSST_CHECK) != AW_SYSST_CHECK || st != a->last_st) ap_record(t, i, st, in, TRUE);
            a->last_st = st;
        }
        g_ap_t1 = t;
        elish_sleep_ms(g_ap_period);
    }
    elish_logq_bind(1, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

BOOLEAN elish_amppoll_start(u32 period_ms, u32 stream)
{
    HANDLE th = NULL;
    if (g_ap_thread || !period_ms || !g_output_ready || !g_tlmm[0] || !g_tlmm[1] || !g_tlmm[2]) return FALSE;
    RtlZeroMemory(g_ap, sizeof(g_ap));
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) { g_ap[i].st_and = 0xffffu; g_ap[i].last_st = 0xffffffffu; }
    g_ap_n = 0; g_ap_maxgap = 0;
    g_ap_period = period_ms < 20u ? 20u : (period_ms > 1000u ? 1000u : period_ms);
    g_ap_stream = stream;
    g_ap_t0 = g_ap_t1 = (u32)(elish_now_us() / 1000u);
    InterlockedExchange(&g_ap_stop, 0);
    if (!NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, ap_thread_fn, NULL))) return FALSE;
    if (!NT_SUCCESS(ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_ap_thread, NULL))) {
        /* cannot join it: tell it to stop and wait for nothing (it only reads, and exits within one period) */
        InterlockedExchange(&g_ap_stop, 1);
        g_ap_thread = NULL;
        ZwClose(th);
        return FALSE;
    }
    ZwClose(th);
    elish_log("ampoll s=%u: started, %u ms\n", stream, g_ap_period);
    return TRUE;
}

static void ap_log_ent(const AP_ENT *e)
{
    elish_log("ampoll s=%u ev t=%u %s st=%04x int=%04x%s\n", g_ap_stream, e->t_ms,
              e->amp < PIPA_NUM_AMPS ? g_amps[e->amp].name : "?", e->st, e->intr, e->ok ? "" : " rdfail");
}

void elish_amppoll_stop(void)
{
    if (!g_ap_thread) return;
    InterlockedExchange(&g_ap_stop, 1);
    KeWaitForSingleObject(g_ap_thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(g_ap_thread);
    g_ap_thread = NULL;
    elish_log("ampoll s=%u: %u ms run, period %u ms, max gap %u ms, %u events recorded\n",
              g_ap_stream, g_ap_t1 - g_ap_t0, g_ap_period, g_ap_maxgap, g_ap_n);
    for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
        const AP_AMP *a = &g_ap[i];
        if (!g_present[i]) continue;
        elish_log("ampoll s=%u %s: polls=%u rdfail=%u st_and=%04x st_or=%04x int_or=%04x\n",
                  g_ap_stream, g_amps[i].name, a->polls, a->fails, a->st_and & 0xffffu, a->st_or, a->int_or);
        for (u32 b = 0; b < 16u; b++) {
            if (a->bit[b]) elish_log("ampoll s=%u %s: int b%u %s x%u first t=%u\n",
                                     g_ap_stream, g_amps[i].name, b, g_ap_bitname[b], a->bit[b], a->first_ms[b]);
        }
    }
    /* the first AP_FIRST events, then the last 160 (no overlap) */
    u32 nfirst = g_ap_n < AP_FIRST ? g_ap_n : AP_FIRST;
    for (u32 k = 0; k < nfirst; k++) ap_log_ent(&g_ap_first[k]);
    u32 lo = g_ap_n > 160u ? g_ap_n - 160u : 0u;
    if (lo < nfirst) lo = nfirst;
    if (g_ap_n > AP_RING && lo < g_ap_n - AP_RING) lo = g_ap_n - AP_RING;
    if (lo > nfirst) elish_log("ampoll s=%u: %u events not printed\n", g_ap_stream, lo - nfirst);
    for (u32 k = lo; k < g_ap_n; k++) ap_log_ent(&g_ap_ring[k % AP_RING]);
}

/* attenuation in 1/8 dB (0 = full volume), stepped like the CS35L41 version */
BOOLEAN elish_speaker_volume(u32 below, u32 step_ms)
{
    u32 target = below > AW_MUTE_VOL ? AW_MUTE_VOL : below;
    if (!g_output_ready || !g_output_on) return FALSE;
    for (;;) {
        u32 next = g_volume_atten;
        if (next > target) next = (next - target > 48) ? next - 48 : target;
        else if (next < target) next = (target - next > 48) ? next + 48 : target;
        else break;
        for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
            if (g_present[i]) aw_set_volume(i, next);
        }
        g_volume_atten = next;
        if (step_ms) elish_sleep_ms(step_ms);
    }
    return TRUE;
}

void elish_speaker_stop(void)
{
    if (!g_tlmm[0] || !g_tlmm[1] || !g_tlmm[2]) return;
    if (g_output_ready && g_output_on) {
        elish_speaker_volume(AW_MUTE_VOL, 1);
        elish_speaker_quiesce();
    }
}

void elish_speaker_shutdown(void)
{
    elish_speaker_stop();
    if (g_tlmm[0] && g_tlmm[1] && g_tlmm[2]) {
        for (u32 i = 0; i < PIPA_NUM_AMPS; i++) {
            pin_wr_io(g_amps[i].rst_pin, g_reset_io[i] & 2u);
            pin_wr_cfg(g_amps[i].rst_pin, g_reset_cfg[i]);
        }
    }
    for (u32 t = 0; t < 3; t++) {
        if (g_tlmm[t]) { elish_unmap_io((void *)g_tlmm[t], TLMM_TILE_SIZE); g_tlmm[t] = NULL; }
    }
    g_output_ready = FALSE;
    g_output_on = FALSE;
}
