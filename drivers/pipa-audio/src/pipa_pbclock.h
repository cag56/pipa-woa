/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* pipa_pbclock.h -- 1.0.8.0: the position of a playback stream keeps running when no sound comes out (pure C, host test:
 * tests/sound_test.c through the real elish_sound.c).
 * Windows and the programs take their time from the stream position. Until 1.0.7.8 it moved only when the ADSP returned a
 * buffer: with a silent ADSP or amps that did not start it stood still, and films and programs froze instead of going on
 * without sound. This only counts time: no command, no register, no change of the queue. */
#pragma once

#define PBC_PERIOD_US 10000u      /* one period = 10 ms                                                          */
#define PBC_STEP_US   20000u      /* one loop counts for at most this much: a long sleep of the tablet is no stall */
#define PBC_STALL_US  2000000u    /* loop time without any answer to a write -> stalled (normal: one every 10 ms) */
#define PBC_JUMP_US   1000000u    /* stalled: the most one loop may move the position (a sleep is not played later) */
#define PBC_RETRY_US  1000000u    /* stalled: a write that does not go out is tried again once a second           */

typedef struct { unsigned long long last_us; unsigned int idle_us, acc_us; int stalled; } PBC;

static void pbc_init(PBC *c, unsigned long long now_us) { c->last_us = now_us; c->idle_us = c->acc_us = 0; c->stalled = 0; }

/* A write waited us in vain to be sent: that time counts in full, the ADSP had it. */
static void pbc_blocked(PBC *c, unsigned int us) { if (!c->stalled) c->idle_us += us; }

/* One loop. answered = the ADSP answered at least one write since the last call. Returns the periods to add to the
 * position now (0 as long as the stream is not stalled). */
static unsigned int pbc_step(PBC *c, unsigned long long now_us, int answered)
{
    unsigned long long dt = now_us > c->last_us ? now_us - c->last_us : 0;
    unsigned int n;
    if (dt > (c->stalled ? PBC_JUMP_US : PBC_STEP_US)) dt = c->stalled ? PBC_JUMP_US : PBC_STEP_US;
    c->last_us = now_us;
    if (answered) { c->idle_us = c->acc_us = 0; c->stalled = 0; return 0; }
    if (!c->stalled) {
        c->idle_us += (unsigned int)dt;
        if (c->idle_us < PBC_STALL_US) return 0;
        c->stalled = 1;
        c->acc_us = 0;
    }
    c->acc_us += (unsigned int)dt;
    n = c->acc_us / PBC_PERIOD_US;
    c->acc_us -= n * PBC_PERIOD_US;
    return n;
}
