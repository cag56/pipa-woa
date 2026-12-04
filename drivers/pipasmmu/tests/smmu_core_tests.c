/* smmu_core_tests.c -- host model of the apps SMMU (NUMSMRG 87, NUMCB 74 as on the device).
 * Invariants are checked at EVERY access:
 *   reads   only ID0, ID1, SMR(i) and S2CR(i) for i < NUMSMRG, SCTLR of the bank that the model itself knows as the display one. Anything else
 *           (sCR0, GR1, other registers of that bank, other banks) is a violation and fails the test, in every mode.
 *   crumbs  the first access to ID0, ID1, SCTLR, S2CR of a valid entry and every forward write must have its own address as the last breadcrumb;
 *           a run of invalid S2CR and the SMR loop have the address of their first register.
 *   writes  only SMR/S2CR, only inside crit, never BYPASS, never the last index, never a foreign entry, our SIDs only FAULT or TRANS to the display bank.
 * Exit code = number of failed checks and violations. */
#include <stdio.h>
#include <string.h>
#include "smmu_core.h"
#define N 87
#define NCB 74
typedef struct {sm_u32 smr[N], s2[N], sctlr[NCB];} HW;
static HW h;
static sm_u32 id0, id1, dcb;                                       /* dcb: the display bank of the model */
static int viol, fails, checks, writes, in_crit, crits, reads, steps_in_crit, nstep, verbose;
static unsigned char seen[SM_WINDOW / 4], wseen[1024];              /* wseen: written before in this scenario, so this write is the rollback */
static sm_u32 lastoff, laststep, wlog[64][2], steplog[512][2];
static int nlog, crumb_fail_at, crumb_fail_w;
/* faults */
static int smr_ign[N], smr_strip, s2_rej, s2_rej_second, s2_pre, s2_extra, quirk, moved, smr_sticky, foreign, flip_at_crit, appear, unstable_at, disp_late, disp_flip, steal, smr_swap, old_trans, take;
static sm_u32 take_v;
static void dchange(int how) { if (how == 1) h.sctlr[dcb] |= 1; if (how == 2) h.sctlr[dcb] ^= 0x1000; }
static sm_u32 pgs(void) { return (id1 >> 31) ? 65536u : 4096u; }
static sm_u32 npg(void) { return 1u << (((id1 >> 28) & 7) + 1); }
static sm_u32 scaddr(void) { return (npg() + dcb) * pgs(); }
static int our(sm_u32 v) { return (v >> 31) && ((((v ^ 0x1C00) & 0xFFFF & ~(v >> 16 & 0x7FFF)) == 0) || (((v ^ 0x1C01) & 0xFFFF & ~(v >> 16 & 0x7FFF)) == 0)); }
static void bad(const char *w, sm_u32 o, sm_u32 v) { viol++; printf("  !!! %s off %05x val %08x\n", w, o, v); }
static void first(sm_u32 o)                                        /* the breadcrumb that must be on the disk before the first access to o */
{
    sm_u32 i, want = o;
    if (o >= 0x800 && o < 0x800 + 4 * N) want = 0x800;
    if (o >= 0xC00 && o < 0xC00 + 4 * N) { i = (o - 0xC00) / 4; while (i && !((h.smr[i] | h.smr[i - 1]) >> 31)) i--; want = 0xC00 + 4 * i; }
    if (lastoff != want) bad("first access without its breadcrumb", o, lastoff);
}
static sm_u32 rd(void *c, sm_u32 o)
{
    (void)c; reads++;
    if ((o & 3) || o > SM_WINDOW - 4) { bad("read outside", o, 0); return ~0u; }
    if (!seen[o / 4]) { first(o); seen[o / 4] = 1; }
    if (o == 0x20) return id0; if (o == 0x24) return id1;
    if (o >= 0x800 && o < 0x800 + 4 * N) { sm_u32 i = (o - 0x800) / 4; if (unstable_at > 0 && i == 5 && reads > unstable_at) return h.smr[5] ^ 1; return h.smr[i]; }
    if (o == 0xC14 && unstable_at < 0 && reads > -unstable_at) return h.s2[5] ^ 1;
    if (o >= 0xC00 && o < 0xC00 + 4 * N) return h.s2[(o - 0xC00) / 4];
    if (o == scaddr() && dcb < NCB) return h.sctlr[dcb];
    bad("READ OUTSIDE THE MINIMAL SET", o, 0); return ~0u;
}
static void wrcb(void *c, sm_u32 o, sm_u32 v)
{
    sm_u32 i; (void)c; writes++;
    if (nlog < 64) { wlog[nlog][0] = o; wlog[nlog][1] = v; nlog++; }
    if (!in_crit) bad("write outside crit", o, v);
    if (!wseen[(o / 4) & 1023] && (lastoff != o || laststep != SM_ST_WRITE)) bad("write without its breadcrumb", o, lastoff);
    wseen[(o / 4) & 1023] = 1;
    if (verbose) printf("  W %05x = %08x\n", o, v);
    if (o >= 0x800 && o < 0x800 + 4 * N && !(o & 3)) {
        i = (o - 0x800) / 4;
        if (i == N - 1) bad("SMR[N-1]", o, v);
        if ((v >> 31) && v != 0x80001C00 && v != 0x80001C01) bad("SMR value", o, v);
        if (h.smr[i] >> 31 && h.smr[i] != 0x80001C00 && h.smr[i] != 0x80001C01) bad("foreign SMR", o, v);
        if (!smr_ign[i] && !(smr_sticky == (int)i && (h.smr[i] >> 31))) h.smr[i] = smr_strip ? v & 0xFFFFFFFE : v;
        if (smr_swap == (int)i && !(v >> 31)) h.smr[i] = 0x80000999;       /* our invalid value is answered with a foreign valid one */
        if (s2_pre >= 2 && (v >> 31)) h.s2[i] = dcb;
        if (disp_late && i == 11 && (v >> 31)) { dchange(disp_late); disp_late = 0; }
        if (foreign == 3 && i == 11 && (v >> 31)) { foreign = 4; h.s2[2] = 0x20000; }
    } else if (o >= 0xC00 && o < 0xC00 + 4 * N && !(o & 3)) {
        sm_u32 t = v >> 16 & 3; i = (o - 0xC00) / 4;
        if (t == 1 || t == 3) bad("S2CR BYPASS", o, v);
        if (i == N - 1) bad("S2CR[N-1]", o, v);
        if (h.smr[i] >> 31 && h.smr[i] != 0x80001C00 && h.smr[i] != 0x80001C01) bad("foreign S2CR", o, v);
        if (t == 0 && (s2_rej || (s2_rej_second && i == 11))) ;
        else if (t == 2 && quirk) ;                       /* the quirk: a FAULT request is not taken back */
        else if (s2_pre == 3 && t == 0 && !(h.smr[i] >> 31)) h.s2[i] = 0x20000;
        else if (s2_pre && !(h.smr[i] >> 31)) ;
        else { h.s2[i] = v; if (t == 0 && s2_extra) h.s2[i] = s2_extra == 1 ? v | 0x01000000 : 0x48; }
        if (moved == 1 && i == 10 && t == 0) { moved = 2; h.smr[11] = 0x80000999; }
        if (foreign == 5 && i == 10 && t == 0) { foreign = 6; h.s2[50] = 0x20000; }
        if (foreign == 1 && i == 11 && t == 0) { foreign = 2; h.s2[2] = 0x20000; }
    } else bad("WRITE THAT IS NOT SMR/S2CR", o, v);
    for (i = 0; i < N; i++) if (our(h.smr[i])) {
        sm_u32 t = h.s2[i] >> 16 & 3, n = h.s2[i] & 0xFF;
        if (t == 1 || t == 3 || (t == 0 && n != dcb && !old_trans)) bad("INVARIANT", o, v);
    }
}
static void corrupt(void);
static int step(void *c, sm_u32 s, sm_u32 off)
{
    (void)c; if (in_crit) steps_in_crit++;
    if (nstep < 512) { steplog[nstep][0] = s; steplog[nstep][1] = off; } nstep++;
    if (crumb_fail_at && nstep >= crumb_fail_at) return 0;
    if (crumb_fail_w && s == SM_ST_WRITE && --crumb_fail_w == 0) return 0;
    laststep = s; lastoff = off;
    if (appear && s == SM_ST_WRITE) { appear = 0; h.smr[40] = 0x80001C01; h.s2[40] = 3; }
    if (take && s == SM_ST_WRITE && (int)off == take) { take = 0; if (take_v >> 31) h.smr[(off - 0x800) / 4] = take_v; else h.s2[11] = take_v; }
    if (steal == 2 && s == SM_ST_WRITE && off == 0xC28) corrupt();
    if (steal == 1 && s == SM_ST_WRITE && off == 0xC2C) { h.smr[10] = 0; }   /* our first SMR is lost between the two SIDs */
    return 1;
}
static void crit(void *c, int e) { (void)c; in_crit = e; if (e) { crits++; if (disp_flip) dchange(disp_flip); if (flip_at_crit) { flip_at_crit = 0; h.smr[12] = 0x80001C00; h.s2[12] = 0x200FF; } } }
static const struct sm_io iow = {0, rd, wrcb, step, crit}, ior = {0, rd, 0, step, crit};
static struct sm_rec r;
static void corrupt(void) { r.disp_cnt = 2; }                         /* a code bug: the read of SCTLR is no longer allowed */
static void fresh(void) { memset(seen, 0, sizeof seen); nstep = 0; lastoff = laststep = ~0u; }     /* a new run: every register is new again */
static sm_u32 RD(const struct sm_io *io, sm_u32 va) { fresh(); return sm_read(io, &r, va); }
static void reset(void)
{
    static const sm_u32 live[10][2] = {{0x84020820, 0}, {0x800000E0, 1}, {0x800004E0, 1}, {0x80000000, 2}, {0x800004A0, 3}, {0x84002100, 4}, {0x80000100, 5}, {0x80000120, 5}, {0x80000140, 6}, {0x80000160, 7}};
    int i;
    memset(&h, 0, sizeof h); memset(smr_ign, 0, sizeof smr_ign);
    id0 = 0x4C017E57; id1 = 0x6000004A;         /* measured in U1 and in r11-halt */
    for (i = 0; i < N; i++) h.s2[i] = 0x200FF;
    for (i = 0; i < 10; i++) { h.smr[i] = live[i][0]; h.s2[i] = live[i][1]; }
    for (i = 0; i < 8; i++) h.sctlr[i] = 0xE0;
    for (i = 8; i < NCB; i++) h.sctlr[i] = 0x0F9F0181;
    smr_strip = s2_rej = s2_rej_second = s2_pre = s2_extra = quirk = moved = foreign = flip_at_crit = appear = unstable_at = disp_late = disp_flip = steal = old_trans = take = 0; smr_swap = -1;
    crumb_fail_at = crumb_fail_w = 0; smr_sticky = -1; nlog = 0; dcb = 0; memset(wseen, 0, sizeof wseen);
    reads = crits = in_crit = steps_in_crit = 0; fresh();
}
static void check(const char *name, int ok, const char *det) { checks++; if (!ok) fails++; printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, det[0] ? "  -- " : "", det); }
/* restore: 1 = all equal to the start (2 = apart from the event), 0 = not judged; nowrite: no write at all. final: the readback with va_ok = 1 */
static void W(const char *name, sm_u32 want, sm_u32 i0, sm_u32 i1, int restore, int nowrite, sm_u32 final, sm_u32 diff)
{
    HW a = h; int v0 = viol, w0 = writes, ok; sm_u32 w, e, rolled, notr; char d[160];
    RD(&iow, 1); w = sm_write(&iow, &r, SM_CB_DISPLAY); rolled = r.rolled; notr = r.notrestored;
    ok = w == want && viol == v0 && !steps_in_crit && !in_crit && !r.wblocked && !r.rblocked;
    if (want == SM_OK) {
        ok &= h.smr[i0] == 0x80001C00 && h.smr[i1] == 0x80001C01 && (h.s2[i0] & 0x300FF) == dcb && (h.s2[i1] & 0x300FF) == dcb && r.wdiff == diff && !rolled && laststep == SM_ST_DONE;
        a.smr[i0] = h.smr[i0]; a.smr[i1] = h.smr[i1]; a.s2[i0] = h.s2[i0]; a.s2[i1] = h.s2[i1];
        ok &= !memcmp(&a, &h, sizeof h);                  /* nothing but the pair changed */
    } else if (restore) { if (moved) a.smr[11] = 0x80000999; if (foreign) a.s2[2] = 0x20000;   /* the event itself */
        ok &= !memcmp(&a, &h, sizeof h) && !notr; }
    else if (rolled) ok &= notr != 0;                     /* what cannot be restored must be reported */
    if (nowrite) ok &= writes == w0 && !crits;
    sprintf(d, "write %s, notrestored %x, diff %x", sm_name(w), notr, r.wdiff);
    e = RD(&ior, 1);
    if (final) ok &= e == final; else ok &= e != SM_OK;
    if (final == SM_OK) ok &= RD(&ior, 0) == SM_E_VAUNK;  /* without the confirmation never OK */
    sprintf(d + strlen(d), ", readback %s", sm_name(e)); check(name, ok, d);
}
static void R(const char *name, sm_u32 want)
{
    HW a = h; int v0 = viol, w0 = writes, ok; sm_u32 e = RD(&ior, 1), m, nt = r.note; char d[80];
    ok = e == want && viol == v0 && writes == w0 && !crits && !memcmp(&a, &h, sizeof h);
    sprintf(d, "%s, valid %u, cb %d", sm_name(e), r.nvalid, (int)r.cb);
    m = RD(&ior, 0); ok &= m == (want == SM_OK ? SM_E_VAUNK : want) && r.note == nt;      /* va_ok changes OK only */
    m = RD(&ior, 2); ok &= m != SM_OK; RD(&ior, 1);
    check(name, ok, d);
}
static void map10(int i0, int i1) { h.smr[i0] = 0x80001C00; h.smr[i1] = 0x80001C01; h.s2[i0] = h.s2[i1] = dcb; }      /* UEFI r10/r12 or our own write */
static void map9(int i0, int i1, int cb) { h.smr[i0] = 0x80001C01; h.smr[i1] = 0x80001C00; h.s2[i0] = h.s2[i1] = cb; h.sctlr[cb] = 0x60; }      /* UEFI r9: a new bank */
static void RN(const char *name, sm_u32 want, sm_u32 note) { char n[120]; R(name, want); sprintf(n, "%.80s: CbNote", name); check(n, r.note == note, ""); }
static void reflayout(void) { int i; sm_u32 t = h.smr[0]; h.smr[0] = h.smr[4]; h.smr[4] = t; for (i = 5; i < 10; i++) { h.smr[i] = 0; h.s2[i] = 0x200FF; } h.s2[0] = 0; h.s2[4] = 4; dcb = 4; }
/* the exact set of registers of a run, written as text for the report; returns 1 if it is ID0, ID1, both tables and (sc) SCTLR of the display bank */
static int exact(const char *mode, int sc)
{
    sm_u32 o, n = 0, want = 2 + 2 * N + (sc ? 1 : 0); int ok = 1;
    for (o = 0; o < SM_WINDOW; o += 4) if (seen[o / 4]) { n++; if (!(o == 0x20 || o == 0x24 || (o >= 0x800 && o < 0x800 + 4 * N) || (o >= 0xC00 && o < 0xC00 + 4 * N) || (sc && o == scaddr()))) ok = 0; }
    printf("  MMIO %s: read ID0+020 ID1+024 SMR+800..%03x S2CR+c00..%03x%s", mode, 0x800 + 4 * (N - 1), 0xC00 + 4 * (N - 1), sc ? " SCTLR" : "");
    if (sc) printf("+%05x", scaddr());
    printf(" = %u registers, %d breadcrumb flushes\n", n, nstep);
    return ok && n == want;
}
static int cls(const char *s) { unsigned short w[80]; sm_u32 n = 0; while (s[n]) { w[n] = (unsigned char)s[n]; n++; } w[n] = 'u'; return sm_svc_class(w, n); }
int main(int argc, char **argv)
{
    int i, c; sm_u32 k; (void)argv; verbose = argc > 1;
    puts("== the set of registers per mode");
    reset(); RD(&ior, 0); check("P1 readmin = read, no mapping", r.eval == SM_E_NOSMR && exact("readmin/read", 1) && nstep == 17, "");
    { static const sm_u32 w0[5][2] = {{1, 0x20}, {1, 0x24}, {2, 0x800}, {3, 0xC00}, {3, 0xC04}};
      check("P1b breadcrumb order: ID0, ID1, SMR, S2CR of 10 valid, first invalid, SCTLR, second pass, done", !memcmp(steplog, w0, sizeof w0) && steplog[13][0] == 3 && steplog[13][1] == 0xC28 && steplog[14][0] == 4 && steplog[14][1] == 0x80000 && steplog[15][0] == 6 && steplog[16][0] == 9, "");
    }
    reset(); RD(&iow, 1); sm_write(&iow, &r, 1); check("P2 write DISPLAY_CB", r.wres == SM_OK && exact("write DISPLAY_CB", 1) && nlog == 4, "");
    printf("  MMIO write DISPLAY_CB: write"); for (i = 0; i < nlog; i++) printf(" +%03x=%08x", wlog[i][0], wlog[i][1]); puts("");
    reset(); h.smr[0] = 0; h.s2[0] = 0x200FF; RD(&ior, 1); check("P3 no display stream: no bank register at all", exact("readmin without 0x820", 0), "");
    reset(); id0 = ~0u; RD(&ior, 1); { sm_u32 o, n = 0; for (o = 0; o < SM_WINDOW / 4; o++) n += seen[o]; check("P4 unknown layout: only ID0 and ID1", n == 2 && r.eval == SM_E_LAYOUT, ""); }
    { sm_u32 o, n = 0; reset(); RD(&ior, 1); for (o = 0; o < 0x100000; o++) if (sm_rd_ok(&r, o)) { n++; if (!seen[o / 4]) n += 1000; } check("P5 the read whitelist over 1 MB is exactly that set", n == 2 + 2 * N + 1, ""); }
    { sm_u32 o, n = 0; reset(); memset(&r, 0, sizeof r); for (o = 0; o < 0x100000; o++) if (sm_rd_ok(&r, o)) n++; check("P5b before the layout is known: ID0 and ID1", n == 2, ""); }
    for (i = 1; i <= 17; i++) {
        char n[80]; int w0 = writes, c0; reset(); crumb_fail_at = i; k = RD(&ior, 1); sprintf(n, "P6.%d breadcrumb %d cannot be flushed: stopped before the access", i, i);
        c0 = reads; check(n, k == SM_E_CRUMB && r.nocrumb && sm_write(&iow, &r, 1) == SM_W_CRUMB && writes == w0 && reads == c0, "");
    }
    puts("== readback and marker conditions (every R also: va_ok = 0 gives VA64_UNKNOWN instead of OK)");
    reset(); R("R0 U1 state: no SMR for the SIDs", SM_E_NOSMR);
    check("R0b free entries", r.free_first == 10 && r.free_idx == 10 && r.skip_s2 == 0, "");
    reset(); map9(10, 11, 73); R("R1 r9 mapping (new bank): its registers are not read, no verdict", SM_E_NOTDISP);
    reset(); map10(10, 11); h.s2[10] = 0x10000; R("R10 S2CR BYPASS", SM_E_TYPE);
    reset(); map10(10, 11); h.s2[11] = 0x200FF; R("R11 S2CR FAULT", SM_E_TYPE);
    reset(); map10(10, 11); h.s2[11] = 1; R("R12 two CBs", SM_E_TWOCB);
    reset(); map10(10, 11); h.smr[10] = 0; R("R13 only the endpoint SID", SM_E_NOSMR);
    reset(); map10(10, 11); h.smr[40] = 0x80001C00; h.s2[40] = 0; R("R14 0x1C00 twice", SM_E_MULTI);
    reset(); map10(10, 11); h.smr[40] = 0x807F1C00; h.s2[40] = 3; R("R15 foreign wide SMR on top", SM_E_MULTI);
    reset(); h.smr[10] = 0x80011C00; h.s2[10] = 0; R("R16 one SMR mask 1: not the marker form", SM_E_WIDE);
    reset(); map10(10, 11); h.s2[10] = h.s2[11] = 0x01000000; R("R18 S2CR extra bits (marker wants 0x000000XX)", SM_E_S2EXTRA);
    reset(); map10(10, 11); h.s2[10] = h.s2[11] = 100; R("R19 CB >= NUMCB", SM_E_CBRANGE);
    reset(); map10(10, 11); h.s2[0] = h.s2[10] = h.s2[11] = 75; R("R19b CB 75 = beyond NUMCB but inside the window", SM_E_CBRANGE);
    reset(); id1 |= 0x00050000; map10(10, 11); h.s2[10] = h.s2[11] = 3; R("R20 stage 2 only CB", SM_E_CBRANGE);
    reset(); id0 = ~0u; R("R23 ID0 all ones", SM_E_LAYOUT);
    reset(); id1 = ~0u; R("R23b ID1 all ones", SM_E_LAYOUT);
    reset(); id0 = id1 = 0; R("R24 all zero (unclocked)", SM_E_LAYOUT);
    reset(); id0 &= ~0x08000000u; R("R24b no stream matching", SM_E_LAYOUT);
    reset(); map10(10, 11); unstable_at = 100; check("R25 the table changes between the passes", RD(&ior, 1) == SM_E_UNSTABLE, "");
    reset(); map10(10, 11); unstable_at = -150; check("R25b an S2CR changes between the passes", RD(&ior, 1) == SM_E_UNSTABLE, "");
    reset(); map10(10, 11); unstable_at = -150; h.smr[5] = 0; h.s2[5] = 0x200FF; check("R25c S2CR of an invalid entry changes between the passes: not looked at", RD(&ior, 1) == SM_OK && r.nsmr == N && r.ns2 == N && r.nid == 2, "");
    reset(); crumb_fail_at = 6; RD(&ior, 1); check("R25d stopped at S2CR[2]: the record says how much was read", r.nid == 2 && r.nsmr == N && r.ns2 == 2, "");
    reset(); id0 = ~0u; RD(&ior, 1); check("R25e unknown layout: no table entry counts as read", r.nid == 2 && !r.nsmr && !r.ns2, "");
    reset(); map10(10, 11); h.smr[10] = h.smr[11] = ~0u; R("R26 SMR reads all ones", SM_E_UNSTABLE);
    reset(); map10(10, 11); h.s2[50] = ~0u; R("R26b one S2CR reads all ones", SM_E_UNSTABLE);
    reset(); id1 = 0xE000004A; map10(10, 11); R("R27 64K pages: the bank is outside the window, never read", SM_E_CBRANGE);
    reset(); map10(10, 11); RN("V1 display bank, SCTLR 0xE0 (CFCFG = 1)", SM_OK, 0x43);
    reset(); map10(10, 11); check("V1b marker fields", RD(&ior, 1) == SM_OK && r.sid_idx[0] == 10 && r.sid_idx[1] == 11 && r.s2cr[10] == 0 && r.s2cr[11] == 0 && r.cb == 0, "");
    reset(); reflayout(); map10(5, 6); RN("V2 reference layout: SMR4 0x84020820, cb4", SM_OK, 0x43);
    reset(); map10(10, 11); h.sctlr[0] = 0x60; RN("V3 CFCFG = 0", SM_OK, 0x41);
    reset(); map10(10, 11); h.sctlr[0] = 0xE1; RN("V4 M = 1", SM_E_SCTLR, 0x43);
    reset(); map10(10, 11); h.sctlr[0] = ~0u; R("V4b SCTLR all ones", SM_E_SCTLR);
    reset(); map10(10, 11); h.sctlr[0] = 0x000100E0; RN("V7 SCTLR attribute bits: noted", SM_OK, 0x53);
    reset(); map10(10, 11); h.smr[41] = 0x80000777; h.s2[41] = 0; RN("V8 one more user: noted", SM_OK, 0x63);
    reset(); h.smr[10] = 0x80001C00; h.smr[11] = 0x80001C01; h.s2[10] = h.s2[11] = 1; R("V13 a firmware CB that is not the display one", SM_E_NOTDISP);
    reset(); map10(10, 11); h.smr[41] = 0x80000820; h.s2[41] = 0; R("V14 two SMRs match 0x820: not trusted", SM_E_NOTDISP);
    reset(); map10(10, 11); h.s2[0] = 1; dcb = 1; R("V15 the display moved to another CB", SM_E_NOTDISP);
    reset(); check("V18 a read without a mapping shows the display bank", RD(&ior, 0) == SM_E_NOSMR && r.sctlr_ok && r.disp_cb == 0 && r.disp_idx == 0 && r.sctlr == 0xE0 && sm_disp_eval(&r) == SM_OK, "");
    reset(); h.s2[10] = 0; h.s2[11] = 0x10000; RD(&ior, 0); check("V19 the first free entry is taken whatever its S2CR is, the number is reported", r.free_first == 10 && r.free_idx == 10 && r.skip_s2 == 2, "");
    puts("== write (display bank)");
    reset(); W("X1 plain", SM_OK, 10, 11, 0, 0, SM_OK, 0);
    check("X1b exactly S2CR, SMR, S2CR, SMR", nlog == 4 && r.note == 0x43 && wlog[0][0] == 0xC28 && wlog[0][1] == 0 && wlog[1][0] == 0x828 && wlog[1][1] == 0x80001C00 && wlog[2][0] == 0xC2C && wlog[2][1] == 0 && wlog[3][0] == 0x82C && wlog[3][1] == 0x80001C01, "");
    reset(); reflayout(); W("X2 reference layout", SM_OK, 5, 6, 0, 0, SM_OK, 0);
    check("X2b S2CR5 = 4, SMR5, S2CR6 = 4, SMR6", nlog == 4 && wlog[0][0] == 0xC14 && wlog[0][1] == 4 && wlog[1][0] == 0x814 && wlog[1][1] == 0x80001C00 && wlog[2][0] == 0xC18 && wlog[2][1] == 4 && wlog[3][0] == 0x818 && wlog[3][1] == 0x80001C01, "");
    reset(); h.sctlr[0] = 0xE1; RD(&iow, 1); sm_write(&iow, &r, 1); check("X3g a refusal does not use up the attempt (M = 1)", sm_not_tried(&r) == 1, "");
    reset(); h.smr[0] = 0; RD(&iow, 1); sm_write(&iow, &r, 1); check("X3h the same without 0x820", sm_not_tried(&r) == 1, "");
    reset(); RD(&iow, 1); sm_write(&iow, &r, 1); check("X3i a done write is an attempt", sm_not_tried(&r) == 0, "");
    reset(); smr_ign[10] = 1; RD(&iow, 1); sm_write(&iow, &r, 1); check("X3j a rolled back write is an attempt", sm_not_tried(&r) == 0 && r.rolled, "");
    r.wres = SM_W_DISPCB; check("X3k with any write it is an attempt", sm_not_tried(&r) == 0, "");
    r.nwrites = 0; r.wblocked = 1; check("X3l with a blocked write it is an attempt", sm_not_tried(&r) == 0, "");
    reset(); disp_flip = 1; RD(&iow, 1); sm_write(&iow, &r, 1); check("X3m MOVED is an attempt", r.wres == SM_W_MOVED && !r.nwrites && sm_not_tried(&r) == 0, "");
    r.wres = SM_W_DISPCB; r.nwrites = r.wblocked = 0; r.cbmode = 0; check("X3n another cbmode is an attempt", sm_not_tried(&r) == 0, "");
    reset(); id0 = ~0u; RD(&ior, 1); check("X3q DispCode with an unknown layout", sm_disp_eval(&r) == SM_W_NODISP, "");
    reset(); RD(&iow, 1); r.sctlr_ok = 0; check("X3r DispCode with SCTLR not read", sm_disp_eval(&r) == SM_NONE, "");
    reset(); h.sctlr[0] = 0xE1; W("X5 display bank translates", SM_W_DISPCB, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.sctlr[0] = ~0u; W("X5b SCTLR all ones", SM_W_DISPCB, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); RD(&iow, 1); h.sctlr[0] = 0xE1; check("X5c M = 1 after the read pass: the fresh value decides", sm_write(&iow, &r, 1) == SM_W_DISPCB && !r.nwrites && !crits, "");
    reset(); h.s2[0] = 100; W("X8 display CB >= NUMCB", SM_W_DISPCB, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.s2[0] = 75; W("X8b display CB 75: beyond NUMCB but inside the window", SM_W_DISPCB, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); id1 |= 0x00050000; W("X9 stage 2 only CB", SM_W_DISPCB, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); id1 = 0xE000004A; W("X9b 64K pages: the bank is outside the window", SM_W_DISPCB, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.smr[0] = 0; h.s2[0] = 0x200FF; W("X10 no SMR for 0x820", SM_W_NODISP, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.smr[41] = 0x80000820; h.s2[41] = 1; W("X11 two SMRs for 0x820", SM_W_NODISP, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.s2[0] = 0x10000; W("X12 display S2CR BYPASS", SM_W_NODISP, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.s2[0] = 0x20000; W("X12b display S2CR FAULT", SM_W_NODISP, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); map10(10, 11); W("X13 UEFI mapping is there: nothing written, readback OK", SM_W_EXISTS, 0, 0, 1, 1, SM_OK, 0);
    reset(); map9(10, 11, 73); W("X14 UEFI r9 mapping (new bank): nothing written, no marker", SM_W_EXISTS, 0, 0, 1, 1, SM_E_NOTDISP, 0);
    reset(); for (i = 0; i < N; i++) smr_ign[i] = 1; W("X15 every SMR write ignored", SM_W_SMR, 0, 0, 1, 0, SM_E_NOSMR, 0);
    reset(); smr_ign[11] = 1; W("X16 second SMR ignored", SM_W_SMR, 0, 0, 1, 0, SM_E_NOSMR, 0);
    reset(); smr_ign[86] = 1; W("X16b SMR[86] ignored (U1): not used", SM_OK, 10, 11, 0, 0, SM_OK, 0);
    reset(); smr_strip = 1; W("X17 SMR value altered", SM_W_SMR, 0, 0, 1, 0, SM_E_NOSMR, 0);
    reset(); s2_rej = 1; W("X18 S2CR TRANS refused", SM_W_S2CR, 0, 0, 1, 0, SM_E_NOSMR, 0);
    reset(); s2_rej_second = 1; W("X19 S2CR of the second SID refused", SM_W_S2CR, 0, 0, 1, 0, SM_E_NOSMR, 0);
    reset(); s2_pre = 1; W("X20 S2CR taken only with a valid SMR: this order fails, restored", SM_W_S2CR, 0, 0, 1, 0, SM_E_NOSMR, 0);
    reset(); s2_pre = 2; W("X20b S2CR shows up only when the SMR gets valid: fine", SM_OK, 10, 11, 0, 0, SM_OK, 0);
    reset(); s2_extra = 1; W("X21 S2CR extra bits: mapping stays, marker refused", SM_OK, 10, 11, 0, 0, SM_E_S2EXTRA, 0xC00);
    reset(); s2_extra = 2; W("X22 S2CR reads back another CB: no SMR is made valid", SM_W_S2TYPE, 0, 0, 1, 0, SM_E_NOSMR, 0); check("X22b", nlog == 2 && wlog[1][0] == 0xC28, "");
    reset(); quirk = 1; smr_ign[11] = 1; W("X23 quirk: S2CR stays TRANS, SMRs invalid, reported", SM_W_SMR, 0, 0, 0, 0, SM_E_NOSMR, 0);
    reset(); smr_ign[11] = 1; smr_sticky = 10; quirk = 1; W("X24 SMR[10] cannot be cleared: reported", SM_W_SMR, 0, 0, 0, 0, SM_E_NOSMR, 0);
    { reset(); smr_ign[11] = 1; smr_sticky = 10; quirk = 1; RD(&iow, 1); sm_write(&iow, &r, 1); check("X24b CbKept", r.cb_kept == 1 && (r.notrestored & 1), ""); }
    reset(); smr_ign[11] = 1; { RD(&iow, 1); sm_write(&iow, &r, 1); check("X25 rollback order: SMR[11], S2CR[11], SMR[10], S2CR[10], in the crit of the failed write", nlog == 8 && crits == 4 && wlog[4][0] == 0x82C && wlog[5][0] == 0xC2C && wlog[6][0] == 0x828 && wlog[7][0] == 0xC28 && wlog[6][1] == 0 && wlog[7][1] == 0x200FF, ""); }
    reset(); moved = 1; W("X26 SMR[11] taken by somebody in between", SM_W_MOVED, 0, 0, 2, 0, SM_E_NOSMR, 0);
    reset(); foreign = 1; W("X27 a foreign S2CR changes during the write", SM_W_FOREIGN, 0, 0, 2, 0, SM_E_NOSMR, 0);
    reset(); foreign = 3; W("X27b a foreign S2CR changes at the very last write", SM_W_FOREIGN, 0, 0, 2, 0, SM_E_NOSMR, 0);
    for (i = 1; i <= 2; i++) {
        char n[90]; int w0;
        reset(); disp_flip = i; RD(&iow, 1); w0 = writes; sprintf(n, "X28.%d SCTLR of the display bank changes before the write -> MOVED, nothing written", i);
        check(n, sm_write(&iow, &r, 1) == SM_W_MOVED && writes == w0 && !r.rolled, "");
        reset(); disp_late = i; RD(&iow, 1); sprintf(n, "X29.%d it changes during the last write -> rolled back", i);
        check(n, sm_write(&iow, &r, 1) == SM_W_FINAL && r.rolled && !r.notrestored && !h.smr[10] && !h.smr[11] && h.s2[10] == 0x200FF && h.s2[11] == 0x200FF, "");
    }
    reset(); for (i = 10; i < 85; i++) h.smr[i] = 0x80002000 + i; W("X30 only 85 and 86 free -> 86 never used", SM_W_NOFREE, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); for (i = 10; i < 84; i++) h.smr[i] = 0x80002000 + i; W("X30b 84, 85, 86 free -> 84/85", SM_OK, 84, 85, 0, 0, SM_OK, 0);
    reset(); for (i = 0; i < N; i++) if (!(h.smr[i] >> 31)) h.smr[i] = 0x80002000 + i; W("X30c all SMRs valid", SM_W_NOFREE, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.s2[10] = 3; h.s2[12] = 0x10000; W("X31 a free SMR with S2CR TRANS is taken", SM_OK, 10, 11, 0, 0, SM_OK, 0);
    for (i = 10; i < 12; i++) for (c = 1; c < 4; c += 2) { char n[90]; reset(); h.s2[i] = (sm_u32)c << 16 | 5; sprintf(n, "X31c.%d.%d old S2CR type %d: stop before the first write, not skipped", i, c, c); W(n, SM_W_OLDS2, 0, 0, 1, 1, SM_E_NOSMR, 0); }
    reset(); h.s2[10] = 3; smr_ign[11] = 1; W("X31d rollback writes the exact old TRANS value", SM_W_SMR, 0, 0, 1, 0, SM_E_NOSMR, 0); check("X31e", nlog == 8 && wlog[7][0] == 0xC28 && wlog[7][1] == 3, "");
    reset(); h.s2[10] = 3; s2_pre = 2; W("X31f old TRANS is still there after the S2CR write, ours comes with the SMR", SM_OK, 10, 11, 0, 0, SM_OK, 0);
    reset(); h.s2[10] = h.s2[11] = 3; s2_pre = 3; W("X31j old TRANS reads FAULT after the S2CR write, ours comes with the SMR", SM_OK, 10, 11, 0, 0, SM_OK, 0);
    reset(); smr_ign[11] = 1; smr_sticky = 10; RD(&iow, 1); sm_write(&iow, &r, 1); check("X31k SMR[10] cannot be cleared, old S2CR FAULT: written, the stream stops", h.s2[10] == 0x200FF && (r.notrestored & 1) && !r.cb_kept, "");
    reset(); old_trans = 1; h.s2[10] = 3; s2_pre = 1; W("X31g old TRANS never goes away: rolled back", SM_W_S2CR, 0, 0, 1, 0, SM_E_NOSMR, 0);
    reset(); h.s2[10] = 3; smr_ign[11] = 1; smr_sticky = 10; RD(&iow, 1); sm_write(&iow, &r, 1); check("X31h old TRANS, SMR[10] cannot be cleared: the stream is not sent to the old bank, reported", r.wres == SM_W_SMR && h.s2[10] == 0 && (r.notrestored & 1) && r.cb_kept && nlog == 7, "");
    reset(); smr_ign[11] = 1; smr_swap = 10; RD(&iow, 1); sm_write(&iow, &r, 1); check("X31i SMR[10] turns into a foreign valid one in the rollback: its S2CR is left alone", (r.notrestored & 1) && nlog == 7 && h.s2[10] == 0, "");
    for (i = 0; i < 2; i++) for (c = 0; c < 2; c++) {
        char n[100]; reset(); take = 0x828 + 4 * i; take_v = c ? 0x80001C00 : 0x80000999; RD(&iow, 1); sm_write(&iow, &r, 1);
        sprintf(n, "X40.%d.%d index %d taken between S2CR and SMR: its S2CR and SMR are not written, reported", i, c, 10 + i);
        check(n, r.wres == SM_W_MOVED && r.rolled && h.smr[10 + i] == take_v && h.s2[10 + i] == 0 && r.notrestored == 1u << i && r.cb_kept == 1 && nlog == (i ? 5 : 1) && (!i || (!h.smr[10] && h.s2[10] == 0x200FF)), ""); }
    { int w0; reset(); take = 0xC28; take_v = 0; RD(&iow, 1); w0 = writes; sm_write(&iow, &r, 1); check("X41 S2CR of the second chosen entry changes before the first write -> MOVED, nothing written", r.wres == SM_W_MOVED && writes == w0, ""); }
    reset(); foreign = 5; RD(&iow, 1); sm_write(&iow, &r, 1); check("X42 S2CR of a foreign invalid entry changes during the write: not looked at", r.wres == SM_OK && !r.rolled && h.s2[50] == 0x20000, "");
    reset(); h.smr[3] = 0; h.s2[3] = 0x200FF; W("X31b hole at 3", SM_OK, 3, 10, 0, 0, SM_OK, 0);
    reset(); for (c = 66; c < 74; c++) { h.smr[30 + c - 66] = 0x80000300 + c; h.s2[30 + c - 66] = c; } W("X33 no free CB needed", SM_OK, 10, 11, 0, 0, SM_OK, 0);
    reset(); RD(&ior, 1); sm_write(&ior, &r, 1); check("X34 io without wr: nothing can be written", r.nwrites == 0 && r.wblocked && r.wres == SM_W_BLOCKED, sm_name(r.wres));
    for (k = 0; k < 4; k++) if (k != 1) { int w0 = writes; char n[60]; reset(); RD(&iow, 1); w0 = writes; nstep = 0; c = reads; sprintf(n, "X35.%u cbmode %u: refused, no access at all", k, k); check(n, sm_write(&iow, &r, k) == SM_W_MODE && writes == w0 && !crits && reads == c && !nstep, ""); }
    { sm_u32 o, v, a1 = 0, a0 = 0; static const sm_u32 vs[] = {0, 1, 0x60, 0xE0, 0x1F000, 0x200FF, 0x10000, 0x80001C00, 0x80001C01, ~0u};
      reset(); RD(&iow, 1); sm_write(&iow, &r, 1);
      for (o = 0; o < 0x100000; o++) for (v = 0; v < 10; v++) if (sm_wr_ok(&r, o, vs[v])) { a1++; if (o != 0x828 && o != 0x82C && o != 0xC28 && o != 0xC2C) a0++; }
      check("X36 write whitelist over 1 MB: only the two pairs", a0 == 0 && a1 == 8, "");
      check("X36b values", sm_wr_ok(&r, 0x828, 0x80001C00) && !sm_wr_ok(&r, 0x828, 0x80001C01) && sm_wr_ok(&r, 0x82C, 0x80001C01) && sm_wr_ok(&r, 0xC28, 0) && sm_wr_ok(&r, 0xC28, 0x200FF) && !sm_wr_ok(&r, 0xC28, 0x10000), "");
      r.e[0].s2_old = 3; check("X36d old TRANS may be written back, exactly", sm_wr_ok(&r, 0xC28, 3) && !sm_wr_ok(&r, 0xC28, 4) && !sm_wr_ok(&r, 0xC28, 0x200FF) && !sm_wr_ok(&r, 0xC2C, 3), "");
      r.e[0].s2_old = 0x100FF; c = sm_wr_ok(&r, 0xC28, 0x100FF); r.e[0].s2_old = 0x300FF; check("X36e old BYPASS and type 3 never", !c && !sm_wr_ok(&r, 0xC28, 0x300FF), "");
      for (o = 0, a1 = 0; o < 0x100000; o += 4) { r.cbmode = 0; for (v = 0; v < 10; v++) a1 += (sm_u32)sm_wr_ok(&r, o, vs[v]); } check("X36c cbmode 0: the write whitelist is empty", a1 == 0, ""); }
    for (i = 1; i <= 4; i++) {
        char n[90]; int w0 = writes, g; HW a; reset(); a = h; crumb_fail_w = i; RD(&iow, 1); sprintf(n, "X37.%d breadcrumb of write %d cannot be flushed -> not written, restored", i, i);
        w0 = writes; g = sm_write(&iow, &r, 1) == SM_W_CRUMB && nlog >= i - 1 && !r.notrestored && !memcmp(&a, &h, sizeof h) && r.rolled == (i > 1);
        check(n, g && (i > 1 || writes == w0), ""); }
    reset(); steal = 1; RD(&iow, 1); sm_write(&iow, &r, 1); check("X38 our first SMR is gone between the two SIDs -> MOVED, rolled back", r.wres == SM_W_MOVED && r.rolled && !h.smr[11] && h.s2[10] == 0x200FF && h.s2[11] == 0x200FF, "");
    { int w0; reset(); steal = 2; RD(&iow, 1); w0 = writes; sm_write(&iow, &r, 1); check("X39 a read outside the whitelist is blocked, nothing written", r.wres == SM_W_BLOCKED && r.rblocked && writes == w0, ""); }
    puts("== write: a SID is already there");
    reset(); h.smr[40] = 0x80001C01; h.s2[40] = 3; W("E5 EXISTS 0x1C01 on a foreign bank", SM_W_EXISTS, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.smr[40] = 0x807F1C00; h.s2[40] = 3; W("E6 EXISTS wide mask", SM_W_EXISTS, 0, 0, 1, 1, SM_E_WIDE, 0);
    reset(); h.smr[40] = 0x80001C00; h.s2[40] = 3; W("E7 EXISTS 0x1C00 on a foreign bank", SM_W_EXISTS, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.smr[40] = 0x80001C00; h.s2[40] = 0x200FF; W("E7b 0x1C00 covered, S2CR FAULT: not a success", SM_W_COVFAULT, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); map10(10, 11); h.s2[11] = 0x200FF; W("E7c both covered, one S2CR FAULT", SM_W_COVFAULT, 0, 0, 1, 1, SM_E_TYPE, 0);
    reset(); h.smr[10] = h.smr[11] = 0x80001C00; W("E7d covered twice", SM_W_COVFAULT, 0, 0, 1, 1, SM_E_MULTI, 0);
    reset(); h.smr[10] = h.smr[11] = 0x80001C00; h.s2[10] = h.s2[11] = 0; W("E7e covered twice on the display bank: 0x1C01 is not added", SM_W_EXISTS, 0, 0, 1, 1, SM_E_MULTI, 0);
    reset(); h.smr[10] = 0x80021C00; h.s2[10] = 0; W("E7f covered by a mask on the display bank: 0x1C01 is not added", SM_W_EXISTS, 0, 0, 1, 1, SM_E_NOSMR, 0);
    reset(); h.smr[10] = 0x80001C00; h.s2[10] = 0; W("E7g 0x1C00 is exactly there: only 0x1C01 is written", SM_OK, 10, 11, 0, 0, SM_OK, 0); check("E7h two writes", nlog == 2 && wlog[0][0] == 0xC2C && wlog[1][0] == 0x82C, "");
    reset(); h.smr[40] = 0x80001C01; h.s2[40] = 0; W("E7i 0x1C01 is exactly there: only 0x1C00 is written", SM_OK, 10, 40, 0, 0, SM_OK, 0); check("E7j two writes", nlog == 2 && wlog[0][0] == 0xC28 && wlog[1][0] == 0x828, "");
    { int w0; reset(); RD(&iow, 1); h.smr[40] = 0x80001C01; h.s2[40] = 3; w0 = writes; check("E9 match appears after the read -> EXISTS", sm_write(&iow, &r, 1) == SM_W_EXISTS && writes == w0, ""); }
    { int w0; reset(); appear = 1; RD(&iow, 1); w0 = writes; check("E10 match appears after the rescan -> MOVED, nothing written", sm_write(&iow, &r, 1) == SM_W_MOVED && writes == w0, ""); }
    { int w0; reset(); flip_at_crit = 1; RD(&iow, 1); w0 = writes; check("E11 match appears at the last moment -> MOVED, nothing written", sm_write(&iow, &r, 1) == SM_W_MOVED && writes == w0, ""); }
    { int w0; reset(); h.smr[40] = 0x80001C01; h.s2[40] = 3; RD(&iow, 1); h.smr[40] = 0; w0 = writes; check("E12 match seen by the read, gone now -> still EXISTS", sm_write(&iow, &r, 1) == SM_W_EXISTS && writes == w0, ""); }
    reset(); id1 = 0x60FF0000 | 74; W("F8 NUMS2CB >= NUMCB", SM_E_LAYOUT, 0, 0, 1, 1, SM_E_LAYOUT, 0);
    reset(); id1 = 74; W("F9 NUMPAGE < NUMCB", SM_E_LAYOUT, 0, 0, 1, 1, SM_E_LAYOUT, 0);
    reset(); unstable_at = 100; RD(&iow, 1); check("F10 unstable table: refused", sm_write(&iow, &r, 1) == SM_E_UNSTABLE && !r.nwrites && !crits, "");
    reset(); W("M1 first run", SM_OK, 10, 11, 0, 0, SM_OK, 0); crits = 0; W("M2 second run on the same state -> EXISTS", SM_W_EXISTS, 0, 0, 1, 1, SM_OK, 0);
    puts("== other services (write refusals)");
    check("S1 qcwlan Start 4 is the only good one", sm_wlan_start_ok(1, 4) && !sm_wlan_start_ok(1, 3) && !sm_wlan_start_ok(1, 0) && !sm_wlan_start_ok(1, 1) && !sm_wlan_start_ok(1, 2) && !sm_wlan_start_ok(1, 5), "");
    check("S2 Start missing or unreadable -> refused", !sm_wlan_start_ok(0, 0) && !sm_wlan_start_ok(0, 4), "");
    check("S3 qcwlan names", cls("qcwlan") == SM_SVC_WLAN && cls("QCWLAN") == SM_SVC_WLAN && cls("qcwlan6800") == SM_SVC_WLAN && cls("qcwla") == SM_SVC_NONE && cls("xqcwlan") == SM_SVC_NONE, "");
    check("S4 SMMU owners", cls("qcsmmu") == SM_SVC_SMMU && cls("qcSMMU8250") == SM_SVC_SMMU && cls("pipapwr") == SM_SVC_SMMU && cls("xpipasmmu") == SM_SVC_SMMU && cls("qcsmm") == SM_SVC_NONE, "");
    check("S5 our own and harmless names", cls("pipasmmu") == SM_SVC_NONE && cls("PipaSmmu") == SM_SVC_NONE && cls("pipapep") == SM_SVC_NONE && cls("pipapwr2") == SM_SVC_NONE && cls("") == SM_SVC_NONE, "");
    printf("SUMMARY: %d checks, %d FAILED, %d invariant violations\n", checks, fails, viol);
    return fails || viol;
}
