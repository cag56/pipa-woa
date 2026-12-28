/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* lockmode_test.c -- host test of drivers/pipa-audio/src/pipa_audio_lockmode.h (x64, cl /W4 /O2 lockmode_test.c).
 * 1. pam_lock_mode: only REG_DWORD 1 = ON.
 * 2. pam_smmu_classify + pam_smmu_needs_write == "would smmu_setup_audio_bypass_raw (1.0.6.5) write?" on 200000 random
 *    SMMU tables. raw_would_write() below is the 1.0.6.5 scan copied line by line, with MMIO replaced by arrays.
 * Exit code = number of failures. */
#include <stdio.h>
#include <stdlib.h>
#include "../src/pipa_audio_lockmode.h"

static int g_fail;
#define CHECK(c, what) do { if (!(c)) { g_fail++; printf("FAIL %s (line %d)\n", what, __LINE__); } else printf("ok   %s\n", what); } while (0)

#define SMMU_SIZE 0x00100000u
typedef struct { unsigned matches, num_cb, page_sz, num_pages; unsigned smr[128], s2cr[128], cbm[128]; } TBL;

static unsigned cb_m_at(const TBL *t, unsigned cb_off)
{
    unsigned cb = cb_off / t->page_sz - t->num_pages;
    return cb < 128u ? t->cbm[cb] : 0u;
}

/* 1.0.6.5 smmu_setup_audio_bypass, decision part only: 1 = it writes (CB, CBAR, S2CR, SMR), 0 = no write */
static int raw_would_write(const TBL *t)
{
    int used_cb[128] = { 0 };
    unsigned free_idx = 0xFFFFFFFFu, covered_idx = 0xFFFFFFFFu, covered_s2cr = 0, n, cb;
    int covered = 0;
    for (n = 0; n < t->matches && n < 128u; n++) {
        unsigned smr = t->smr[n], s2cr = t->s2cr[n];
        if (smr & 0x80000000u) {
            if ((s2cr & 0xffu) < 128u) used_cb[s2cr & 0xffu] = 1;
            unsigned id = smr & 0x7fffu, mask = (smr >> 16) & 0x7fffu;
            if (((id ^ 0x1801u) & ~mask) == 0) { covered = 1; covered_idx = n; covered_s2cr = s2cr; }
        } else if (n >= 12u && free_idx == 0xFFFFFFFFu) {
            free_idx = n;
        }
    }
    if (covered && (covered_s2cr & 0x30000u) == 0u) {
        cb = covered_s2cr & 0xffu;
        unsigned cb_off = (t->num_pages + cb) * t->page_sz;
        if (cb < t->num_cb && cb_off + 0x1000u <= SMMU_SIZE && cb_m_at(t, cb_off) != 0u) { covered = 0; free_idx = covered_idx; }
    }
    if (!covered && free_idx != 0xFFFFFFFFu) {
        for (cb = 12u; cb < t->num_cb && cb < 128u; cb++) {
            unsigned cb_off = (t->num_pages + cb) * t->page_sz;
            if (cb_off + 0x1000u > SMMU_SIZE) break;
            if (!used_cb[cb] && cb_m_at(t, cb_off) == 0) return 1;
        }
    }
    return 0;
}

/* lock-mode decision; 1 = take L and run raw */
static int lock_would_run_raw(const TBL *t)
{
    unsigned cb = 0, cls = pam_smmu_classify(t->matches, t->smr, t->s2cr, &cb);
    int cb_ok = 0, cb_m = 0;
    if (cls == PAM_COVERED_TRANS) {
        unsigned cb_off = (t->num_pages + cb) * t->page_sz;
        cb_ok = (cb < t->num_cb && cb_off + 0x1000u <= SMMU_SIZE) ? 1 : 0;
        if (cb_ok) cb_m = cb_m_at(t, cb_off) ? 1 : 0;
    }
    return pam_smmu_needs_write(cls, cb_ok, cb_m);
}

static unsigned rnd(void) { return ((unsigned)rand() << 15) ^ (unsigned)rand(); }

int main(void)
{
    unsigned i, n, bad = 0, skipped_writes = 0, writes = 0;
    CHECK(pam_lock_mode(1, 1, 1u) == 1, "lock mode: REG_DWORD 1 = ON");
    CHECK(pam_lock_mode(0, 0, 0u) == 0, "lock mode: missing = OFF");
    CHECK(pam_lock_mode(1, 1, 0u) == 0, "lock mode: 0 = OFF");
    CHECK(pam_lock_mode(1, 1, 2u) == 0, "lock mode: 2 = OFF");
    CHECK(pam_lock_mode(1, 0, 1u) == 0, "lock mode: not a DWORD = OFF");

    srand(1065);
    for (i = 0; i < 200000u; i++) {
        TBL t;
        t.matches = 8u + rnd() % 120u; t.num_cb = 8u + rnd() % 60u;
        t.page_sz = (rnd() & 1u) ? 0x1000u : 0x10000u; t.num_pages = 2u << (rnd() % 3u);
        for (n = 0; n < 128u; n++) {
            unsigned r = rnd() % 8u;
            t.smr[n] = (r < 4u) ? (0x80000000u | (rnd() & 0x7fffu) | ((rnd() % 4u == 0u ? (rnd() & 0x7fffu) : 0u) << 16)) : 0u;
            if (r == 0u) t.smr[n] = 0x80000000u | 0x1801u;              /* often covered */
            t.s2cr[n] = (rnd() % 4u == 0u ? ((rnd() % 3u) << 16) : 0u) | (rnd() % 64u);
            t.cbm[n] = rnd() & 1u;
        }
        if (i % 3u == 0u) for (n = 0; n < 128u; n++) if ((t.smr[n] & 0x7fffu) == 0x1801u) t.smr[n] = 0u;  /* not covered */
        {
            int rw = raw_would_write(&t), lk = lock_would_run_raw(&t);
            writes += (unsigned)rw;
            if (rw && !lk) { bad++; if (bad < 5u) printf("  table %u: raw writes but lock path skips it\n", i); }
            if (!rw && lk) skipped_writes++;   /* takes L, raw then writes nothing: allowed (only costs L) */
        }
    }
    printf("     random tables: raw writes in %u, lock path runs raw without a write in %u\n", writes, skipped_writes);
    CHECK(bad == 0u, "SMMU: every table where 1.0.6.5 writes is run under L (no write ever skips L)");
    {
        TBL t = { 0 };
        unsigned cb = 0;
        t.matches = 64; t.num_cb = 32; t.page_sz = 0x1000u; t.num_pages = 32;
        t.smr[12] = 0x80000000u | 0x1801u; t.s2cr[12] = 14u; t.cbm[14] = 0u;
        CHECK(lock_would_run_raw(&t) == 0 && raw_would_write(&t) == 0, "covered on CB 14 with M=0: no L, no write (stream start)");
        t.cbm[14] = 1u;
        CHECK(lock_would_run_raw(&t) == 1 && raw_would_write(&t) == 1, "covered on a translating CB (M=1): L + rewrite");
        t.smr[12] = 0u;
        CHECK(pam_smmu_classify(t.matches, t.smr, t.s2cr, &cb) == PAM_NOT_COVERED && lock_would_run_raw(&t) == 1, "not covered: L");
    }
    printf("LOCKMODE TESTS: %s (%d failures)\n", g_fail ? "FAIL" : "ALL PASS", g_fail);
    return g_fail;
}
