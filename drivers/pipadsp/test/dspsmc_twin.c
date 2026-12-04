/*
 * dspsmc_twin.c -- host twin of dspsmc.asm (aarch64 Linux or qemu-aarch64 only): the asm is translated VERBATIM by test/asm2gas.py,
 * smc #0 at EL0 raises SIGILL, and the handler plays TZ: it records x0..x7, returns x0..x3 and x6, CLOBBERS x4, x5, x7..x17 (allowed by SMCCC)
 * and moves pc to the next instruction. Checks the second line of defence (x0 in {0x42000601, 0x42000207, 1}, x1 == 1), the
 * DSP_SMC_IN/OUT offsets and that the answer reaches out even after x16/x17 were clobbered.
 *   python3 -I test/asm2gas.py dspsmc.asm /tmp/x.S && cc -O1 -no-pie -o /tmp/twin test/dspsmc_twin.c /tmp/x.S && /tmp/twin
 */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>
#include <stddef.h>
#include "../dspcore.h"

int DspSmcRaw(const DSP_SMC_IN *in, DSP_SMC_OUT *out);

static int gFail, gChecks;
#define CHECK(c, ...) do { gChecks++; if (!(c)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static volatile int gSmc;
static unsigned long long gSeen[8];

static void OnIll(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = (ucontext_t *)ctx;
    unsigned int insn = *(unsigned int *)uc->uc_mcontext.pc;
    int i;
    (void)sig; (void)si;
    if ((insn & 0xFFE0001Fu) != 0xD4000003u) { static const char m[] = "SIGILL not on smc\n"; write(1, m, sizeof(m) - 1); _exit(3); }
    gSmc++;
    for (i = 0; i < 8; i++) gSeen[i] = uc->uc_mcontext.regs[i];
    uc->uc_mcontext.regs[0] = 0;
    uc->uc_mcontext.regs[1] = 0x1111ULL + gSeen[2];
    uc->uc_mcontext.regs[2] = 0x2222;
    uc->uc_mcontext.regs[3] = 0x3333;
    uc->uc_mcontext.regs[6] = 0x6666ULL ^ gSeen[6];
    for (i = 4; i <= 17; i++) if (i != 6) uc->uc_mcontext.regs[i] = 0xBAD0000000000000ULL | (unsigned)i;
    uc->uc_mcontext.pc += 4;
}

static int Call(unsigned long long x0, unsigned long long x1, unsigned long long x2, unsigned long long x6, DSP_SMC_OUT *o)
{
    DSP_SMC_IN in;
    int i;
    for (i = 0; i < 8; i++) in.X[i] = 0x7000ULL + (unsigned)i;
    in.X[0] = x0; in.X[1] = x1; in.X[2] = x2; in.X[6] = x6;
    memset(o, 0xEE, sizeof(*o));
    return DspSmcRaw(&in, o);
}

int main(void)
{
    struct sigaction sa;
    DSP_SMC_OUT o;
    int r, n;
    static const unsigned long long bad[] = { 0x42000201ULL, 0x42000202ULL, 0x42000205ULL, 0x42000206ULL, 0x42000C16ULL,
                                              0x0ULL, 0x2ULL, 0xC2000601ULL, 0x142000601ULL, 0x42000600ULL, 0x42000208ULL,
                                              0x84000000ULL, 0xFFFFFFFFFFFFFFF4ULL };
    unsigned i;

    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = OnIll;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGILL, &sa, NULL);

    CHECK(offsetof(DSP_SMC_IN, X[7]) == 56 && offsetof(DSP_SMC_OUT, X1) == 8 && offsetof(DSP_SMC_OUT, X3) == 24 &&
          offsetof(DSP_SMC_OUT, X6) == 32 && sizeof(DSP_SMC_OUT) == 40, "struct offsets used by asm");

    /* allowed: IS_CALL_AVAIL, PAS_IS_SUPPORTED, resume x0 = 1 */
    n = gSmc; r = Call(0x42000601ULL, 1, 0x02000207ULL, 0, &o);
    CHECK(r == 0 && gSmc == n + 1, "avail: r %d smc %d", r, gSmc - n);
    CHECK(gSeen[0] == 0x42000601ULL && gSeen[1] == 1 && gSeen[2] == 0x02000207ULL && gSeen[3] == 0x7003 && gSeen[4] == 0x7004 &&
          gSeen[5] == 0x7005 && gSeen[6] == 0 && gSeen[7] == 0x7007, "regs into smc = in.X[0..7]");
    CHECK(o.X0 == 0 && o.X1 == 0x1111ULL + 0x02000207ULL && o.X2 == 0x2222 && o.X3 == 0x3333 && o.X6 == 0x6666, "out after clobbered x16/x17");
    n = gSmc; r = Call(0x42000207ULL, 1, 12, 0, &o);
    CHECK(r == 0 && gSmc == n + 1 && gSeen[2] == 12 && o.X1 == 0x1111ULL + 12, "pas_is_supported(12)");
    n = gSmc; r = Call(1, 1, 0x02000601ULL, 0xABCDULL, &o);
    CHECK(r == 0 && gSmc == n + 1 && gSeen[0] == 1 && gSeen[6] == 0xABCDULL && o.X6 == (0x6666ULL ^ 0xABCDULL), "resume keeps x6 session");

    /* forbidden x0 and arginfo != 1 -- no smc at all */
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        n = gSmc; r = Call(bad[i], 1, 1, 0, &o);
        CHECK(r == -1 && gSmc == n && o.X0 == 0xEEEEEEEEEEEEEEEEULL, "x0 0x%llX must be refused (r %d)", bad[i], r);
    }
    for (i = 0; i < 6; i++) {
        static const unsigned long long ai[6] = { 0, 2, 0x82, 3, 0x101, 0x100000001ULL };
        n = gSmc; r = Call(0x42000601ULL, ai[i], 0x02000601ULL, 0, &o);
        CHECK(r == -1 && gSmc == n, "arginfo 0x%llX must be refused", ai[i]);
        n = gSmc; r = Call(1, ai[i], 0, 0, &o);
        CHECK(r == -1 && gSmc == n, "resume with arginfo 0x%llX must be refused", ai[i]);
    }
    printf("dspsmc_twin: %d checks, %d failed, smc executed %d\n", gChecks, gFail, gSmc);
    return gFail != 0;
}
