#!/usr/bin/env python3
"""Host tests of pipadsp and mutants.

python3 -I pipadsp/test/dspmut.py [adsp.mbn slpi.mbn]
python3 -I pipadsp/test/dspmut.py --twin-only      # only the dspsmc.asm twin and its mutants (CI: qemu-aarch64)
Exit 0: the base tests passed (dspcore: P0, P1, P1+ALLOWED; dspdrv: P0, P1 -- P = DSP_SMC_PROBE) and EVERY mutant was caught.
Firmware files (optional) are only for checking the real headers; they are not in git.
Also static checks of the driver: only one smc, in dspsmc.asm (section DSPSMC), no asm/intrinsics in C, no writes to
registers, no RW mappings, DspSmcRaw is called from one place; tools/no_smc.py --selftest and its mutants; #error for a
kernel build with DSP_SMC_ALLOWED. The dspsmc.asm twin (test/asm2gas.py + test/dspsmc_twin.c) and its mutants run on aarch64
(or with DSP_TWIN_CC/DSP_TWIN_RUN, e.g. aarch64-linux-gnu-gcc and qemu-aarch64); otherwise "twin: skip" (CI on x86 -- skip).
"""
import os, platform, re, shlex, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
CC = ['cc', '-std=gnu99', '-O1', '-g', '-Wall', '-Wextra', '-Wno-unused-function']
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']

MUT = [
    ('dspcore.h', '(p->Flags & DSP_MDT_TYPE_MASK) != DSP_MDT_TYPE_HASH && p->Msz != 0', 'p->Msz != 0'),
    ('dspcore.h', 'if (p->Fsz > p->Msz) return DspElfFail(m, DSP_E_FSZMSZ, i);', ''),
    ('dspcore.h', '(dsp_u64)p->Off + p->Fsz > fileSize)', '(dsp_u64)p->Off + p->Fsz > fileSize + 0x100000)'),
    ('dspcore.h', 'if (nhash > 1)', 'if (nhash > 2)'),
    ('dspcore.h', 'if (m->Nreloc != 0 && m->Nreloc != m->Nload)', 'if (0)'),
    ('dspcore.h', 'if (m->Span == 0 || m->Span > size)', 'if (m->Span == 0)'),
    ('dspcore.h', 'if (off + ph[i].Msz > size)', 'if (off > size)'),
    ('dspcore.h', '== fileSize) ? m->EhdrSize : ph[m->HashIdx].Off', '== fileSize) ? ph[m->HashIdx].Off : ph[m->HashIdx].Off'),
    ('dspcore.h', 'if (ph[0].Off != 0 || m->EhdrSize < tab', 'if (m->EhdrSize < tab'),
    ('dspcore.h', 'return h0 == DSP_SMEM_HOST_APPS || h1 == DSP_SMEM_HOST_APPS;', 'return 1;'),
    ('dspcore.h', 'if (end > DSP_SMEM_TOC_OFF) w |= 0x10u;', 'if (end > DSP_SMEM_SIZE) w |= 0x10u;'),
    ('dspcore.h', 'if (off < DSP_PAGE) w |= 0x1u;', ''),
    # ---- 0.1.0.4: TOC diagnostics and skipping of out-of-bounds entries ----
    ('dspcore.h', 'if (end > DSP_SMEM_SIZE) w |= 0x20u;', ''),
    ('dspcore.h', 'if (size < 32u) w |= 0x8u;', ''),
    ('dspcore.h', 'if (off & 3u) w |= 0x2u;', ''),
    ('dspcore.h', 'if (size & 3u) w |= 0x4u;', ''),
    ('dspcore.h', '            continue;                                                  /* not in t->P', '            /* not in t->P'),
    ('dspcore.h', 'return t->Bad ? DSP_SE_ENTRY : DSP_SE_OK;', 'return DSP_SE_OK;'),
    ('dspcore.h', 'if (t->Bad++ == 0) {', 'if (++t->Bad) {'),
    ('dspcore.h', 'for (k = 0; k < 4; k++) t->Hdr[k] = DspLe32(h + 4u * k);   /* before the magic check', '/* before the magic check'),
    ('dspcore.h', 't->E[i][2] = DspLe32(e + 12);', 't->E[i][2] = DspLe32(e + 8);'),
    ('dspcore.h', '    t->Num = n;\n', ''),
    ('dspcore.h', '(dsp_u64)t->RawOff[k] < (dsp_u64)off + size) w |= 0x40u;', '(dsp_u64)t->RawOff[k] < (dsp_u64)off + size) w |= 0;'),
    ('dspcore.h', 'if (k != i && t->RawOff[k] != 0 && t->RawSize[k] != 0 &&', 'if (k != i && t->RawOff[k] != 0 && t->RawSize[k] != 0 && k < i &&'),
    # ---- 0.1.0.5: host filter BEFORE the bounds (S1-A2: entry 0 = the TOC page, 0xFFFF/0xFFFF) ----
    ('dspcore.h', '        if (!DspSmemPartAllowed(t->RawH[i] & 0xFFFFu, t->RawH[i] >> 16)) { t->Skip++; continue; }', ''),
    ('dspcore.h', '{ t->Skip++; continue; }', '{ continue; }'),
    ('dspcore.h', 'if (!DspSmemPartAllowed(t->RawH[i] & 0xFFFFu, t->RawH[i] >> 16))', 'if (!DspSmemPartAllowed(t->RawH[i] & 0xFFFFu, t->RawH[i] & 0xFFFFu))'),
    ('dspcore.h', 'if (!DspSmemPartAllowed(t->RawH[i] & 0xFFFFu, t->RawH[i] >> 16))', 'if (0)'),
    ('dspcore.h', 't->RawH[i] = DspLe32(e + 12);', 't->RawH[i] = DspLe32(e + 8);'),
    ('dspcore.h', 'if (h0 == DSP_SMEM_GLOBAL && h1 == DSP_SMEM_GLOBAL) return 1;', 'if (h0 == DSP_SMEM_GLOBAL || h1 == DSP_SMEM_GLOBAL) return 1;'),
    ('dspcore.h', 'if (k != i && t->RawOff[k] != 0 && t->RawSize[k] != 0 &&',
     'if (k != i && t->RawOff[k] != 0 && t->RawSize[k] != 0 && DspSmemPartAllowed(t->RawH[k] & 0xFFFFu, t->RawH[k] >> 16) &&'),
    ('dspcore.h', 't->N = 0; t->Num = 0; t->Bad = 0; t->Skip = 0;', 't->N = 0; t->Num = 0; t->Bad = 0;'),
    ('pipadsp_run.h', '    DspHalPut(L"Dsp_TocSkipHost", t->Skip);\n', ''),
    ('pipadsp_run.h', 'if (te != DSP_SE_OK && te != DSP_SE_ENTRY) return te;', 'if (te != DSP_SE_OK) return te;'),
    ('pipadsp_run.h', 'return te;                                                      /* 0.1.0.4', 'return DSP_SE_OK;                                               /* 0.1.0.4'),
    ('pipadsp_run.h', 'n[k++] = L"0123456789ABCDEF"[i & 15u];', "n[k++] = L'0';"),
    ('pipadsp_run.h', 'for (i = 0; i < 12; i++) DspPutIdx(L"Dsp_TocBadW", i, 0, t->BadRaw[i]);', 'for (i = 0; i < 12; i++) DspPutIdx(L"Dsp_TocBadW", i, 0, t->BadRaw[0]);'),
    ('pipadsp_run.h', '    if (t->Bad != 0)\n        for', '    for'),
    ('pipadsp_run.h', 'for (i = 0; i < t->Num && i < DSP_TOC_DG_N; i++) {', 'for (i = 0; i < DSP_TOC_DG_N; i++) {'),
    ('dspcore.h', 'if (DspLe16(e) != DSP_SMEM_CANARY) return DSP_SE_CANARY;\n        esz = DspLe32(e + 4); pd = DspLe16(e + 8); ph',
     'esz = DspLe32(e + 4); pd = DspLe16(e + 8); ph'),
    ('dspcore.h', 'next < at || next > fu ||', 'next < at ||'),
    ('dspcore.h', 'if (size != p->Size) return DSP_SE_PRTSIZE;', ''),
    ('dspcore.h', 'pa + len <= gDspPaRd[i].Pa + gDspPaRd[i].Len', 'pa <= gDspPaRd[i].Pa + gDspPaRd[i].Len'),
    ('dspcore.h', 'if ((m & DSP_RD_SMR) && (m & DSP_RD_COMBO))', 'if (0)'),
    ('dspcore.h', '*rej |= DSP_REJ_MULTI; m &= ~DSP_RD_SMR;', '*rej |= DSP_REJ_MULTI;'),
    ('dspcore.h', '#define DSP_RD_COMBO   (DSP_RD_SMEM | DSP_RD_TCSR)', '#define DSP_RD_COMBO   (DSP_RD_SMEM)'),
    ('dspcore.h', '    if (pendPrev) return DSP_W_PENDPREV;\n    if (other) return DSP_W_ONE;\n    if (!pendOk) return DSP_W_PEND;\n    if (ramHit)',
     '    if (pendPrev) return DSP_W_PENDPREV;\n    if (!pendOk) return DSP_W_PEND;\n    if (ramHit)'),
    ('dspcore.h', '    if (ramHit) return DSP_W_RAM;\n    return DSP_W_ON;', '    return DSP_W_ON;'),
    ('dspcore.h', '    if (!pendOk) return DSP_W_PEND;\n    if (ramHit) return DSP_W_RAM;\n    return DSP_W_ON;',
     '    if (ramHit) return DSP_W_RAM;\n    return DSP_W_ON;'),
    ('dspcore.h', '    *rej |= DSP_REJ_BUILD;\n    return DSP_M_READ;', '    return raw;'),
    ('dspcore.h', '    return 0;\n}\n\n/*\n * MODE 2 ALLOW-LIST', '    return fn == DSP_SCM_PAS_SHUTDOWN;\n}\n\n/*\n * MODE 2 ALLOW-LIST'),
    ('dspcore.h', '(++*busy > DSP_SCM_BUSY_MAX)', '(++*busy > DSP_SCM_BUSY_MAX + 5)'),
    ('dspcore.h', 'if (a0 == DSP_SCM_WAITQ_SLEEP) return DSP_SA_FAIL;', ''),
    ('dspcore.h', 'if (v->Lvl[c][r] > m)', 'if (v->Lvl[c][r] > m && c == 0)'),
    ('dspcore.h', 'lcx > DSP_VOTE_MAX || ', ''),
    ('dspcore.h', '(smr >> 31) != 0 && ', ''),
    ('dspcore.h', '    if (sPend) return DSP_W_SPEND;\n    if (other) return DSP_W_ONE;\n    if (tried)', '    if (other) return DSP_W_ONE;\n    if (tried)'),
    ('dspcore.h', '    if (tried) return DSP_W_ONCE;\n', ''),
    ('dspcore.h', '    if (!pepIf) return DSP_W_PEPIF;\n    if (!lockFree)', '    if (!lockFree)'),
    ('pipadsp_run.h', 'if (why == DSP_W_ON && DspHalPutDurable(L"Dsp_Pend", 1) != 0) why = DSP_W_PEND;\n    if (why == DSP_W_ON) {\n        dsp_u32 tried',
     'if (why == DSP_W_ON) {\n        dsp_u32 tried'),
    ('pipadsp_run.h', 'if (DspHalPutDurable(L"Dsp_RdStep", bit) != 0) { why = DSP_W_PEND; break; }', '(void)DspHalPutDurable(L"Dsp_RdStep", bit);'),
    ('pipadsp_run.h', 'if (DspHalPutDurable(L"Dsp_RdStep", bit) != 0) { why = DSP_W_PEND; break; }', ''),
    ('pipadsp_run.h', '                why = 0x20u;                            /* SEH: exception while reading; nothing is read after it */\n                break;',
     '                why = 0x20u;'),
    ('pipadsp_run.h', 'for (bit = DSP_RD_SMEM; why == DSP_W_ON && bit <= DSP_RD_SMR; bit <<= 1)', 'for (bit = DSP_RD_SMEM; why == DSP_W_ON && bit <= DSP_RD_SMEM; bit <<= 1)'),
    ('pipadsp_run.h', 'else if (e1 == 0) { e1 = e; eb = bit; }', 'else { e1 = e; eb = bit; }'),
    ('pipadsp_run.h', '        (void)DspHalPutDurable(L"Dsp_RdStep", 0);\n', ''),
    ('pipadsp_run.h', 'if (DspHalPutDurable(L"Dsp_AutoKill", 1) == 0) {', 'if (0) {'),
    ('pipadsp_run.h', 'if (r.Seh || e == 0x200u) {', 'if (e == 0x200u) {'),
    # 0.1.0.5: the mutant "remove DspSmemPartAllowed in DspRdSmem" is now equivalent (there are no foreign entries in t.P) -- it was replaced by
    # the host-filter mutants in DspSmemToc below; DSP_SE_FOREIGN in DspSmemItems is checked separately by dspcore_test.
    ('pipadsp_run.h', '    if (mode == DSP_M_OFF) {', '    if (0) {'),
    ('pipadsp_run.h', 'DspHalRamHit(DspRdPa(bit), DspRdLen(bit)) != 0) why = DSP_W_RAM;', 'DspHalRamHit(DspRdPa(bit), DspRdLen(bit)) > 0) why = DSP_W_RAM;'),
    ('pipadsp_run.h', '        (void)DspHalPutDurable(L"Dsp_Pend", 0);\n    }\n    DspHalPut(L"Dsp_Why"', '    }\n    DspHalPut(L"Dsp_Why"'),
    ('pipadsp_run.h', 'n == 0 || n > DSP_SMMU_MAXSMR || id0 == 0xFFFFFFFFu', 'n == 0'),
    ('pipadsp_run.h', 'why = DspGateRead(mode, set, killPrev, pendPrev,', 'why = DspGateRead(mode, set, killPrev, 0,'),
    ('pipadsp_run.h', '        DspWinClose(r);\n        if (e != DSP_SE_OK) return 0x1000u', '        if (e != DSP_SE_OK) return 0x1000u'),
    # ---- mode 2 (SCM probe) ----
    ('dspcore.h', '{ DSP_SCM_PAS_ISSUP,  1u, 12u },', '{ DSP_SCM_PAS_SHUTDOWN, 1u, 12u },'),
    ('dspcore.h', '{ DSP_SCM_INFO_AVAIL, 1u, DSP_SCM_AVAIL_ARG(0x0C, 0x16) },', '{ DSP_SCM_MP_ASSIGN, 1u, 0 },'),
    ('dspcore.h', 'if (in->X[3] | in->X[4] | in->X[5] | in->X[6] | in->X[7]) return -1;', 'if (in->X[3]) return -1;'),
    ('dspcore.h', ' && in->X[1] == gDspScmWl[i].ArgInfo', ''),
    ('dspcore.h', 'if (probeKey == 1u) return DSP_M_SCMPROBE;', 'if (probeKey != 0u) return DSP_M_SCMPROBE;'),
    ('dspcore.h', '    if (mode != DSP_M_SCMPROBE) return DSP_W_OFF;\n', ''),
    ('dspcore.h', '    if (other) return DSP_W_ONE;\n    if (!pendOk) return DSP_W_PEND;\n    return DSP_W_ON;\n#endif\n}',
     '    if (!pendOk) return DSP_W_PEND;\n    return DSP_W_ON;\n#endif\n}'),
    ('dspcore.h', 'return (v >= -0x10000LL && v <= 0x10000LL) ? (int)v : -0x10001;', 'return (int)v;'),
    ('pipadsp_run.h', 'if (why == DSP_W_ON && DspHalPutDurable(L"Dsp_Pend", 1) != 0) why = DSP_W_PEND;\n        if (why == DSP_W_ON) {\n            why = DspScmProbe',
     'if (why == DSP_W_ON) {\n            why = DspScmProbe'),
    ('pipadsp_run.h', 'keyOk = DspHalPutDurable(L"DspSmcProbe", 0) == 0;', 'keyOk = 1;'),
    ('pipadsp_run.h', 'if (why == DSP_W_ON && !keyOk) why = DSP_W_KEYW;', ''),
    ('pipadsp_run.h', '            in.X[6] = out.X6;\n', ''),
    ('pipadsp_run.h', '            in.X[0] = DSP_SCM_INTERRUPTED; ', '            in.X[0] = DSP_SCM_INTERRUPTED; in.X[2] = 0; '),
    ('pipadsp_run.h', '        DspHalScmUnlock();\n        *x0 = out.X0; *x1 = out.X1;', '        *x0 = out.X0; *x1 = out.X1;'),
    ('pipadsp_run.h', 'if (DspScmRc(out.X0) == DSP_SCM_INTERRUPTED || DspScmRc(out.X0) == DSP_SCM_WAITQ_SLEEP) st->Abandon = 1;', ''),
    ('pipadsp_run.h', ' || DspScmRc(out.X0) == DSP_SCM_WAITQ_SLEEP) st->Abandon = 1;', ') st->Abandon = 1;'),
    ('pipadsp_run.h', 'if ((q == DSP_SCM_Q_SUP1 || q == DSP_SCM_Q_SUP12) && !(avail & (1u << DSP_SCM_Q_AVSUP))) continue;', ''),
    ('pipadsp_run.h', 'if (q == DSP_SCM_Q_SELF && !(x0 == 0 && x1 == 1)) why = DSP_W_SCMSELF;', ''),
    ('pipadsp_run.h', 'if (DspHalMs() - st->T0 > DSP_SCM_TIMEOUT_MS)', 'if (0)'),
    ('pipadsp_run.h', 'st->Busy++; DspHalSleepMs(DSP_SCM_BUSY_MS);', 'st->Busy++;'),
    ('pipadsp_run.h', 'pinned = DspHalScmBegin() == 0;', 'pinned = 1; (void)DspHalScmBegin();'),
    ('pipadsp_run.h', 'if (rdm & DSP_RD_MMIO) rej |= DSP_REJ_MMIO2;', ''),
    ('pipadsp_run.h', '        DspHalPut(L"Dsp_Why", why);\n        DspHalPut(L"Dsp_Err", 0);\n        return why;\n    }\n#endif', '    }\n#endif'),
    ('pipadsp_run.h', 'why = DspGateScm(mode, killPrev, pendPrev, other, 1);', 'why = DspGateScm(mode, killPrev, 0, other, 1);'),
    ('pipadsp_run.h', 'if (why == DSP_W_SCMABAND) {', 'if (0) {'),
    ('pipadsp_run.h', '            (void)DspHalPutDurable(L"Dsp_Pend", 0);\n        }\n        for (ss = 0;', '        }\n        for (ss = 0;'),
]

# dspsmc.asm mutants -- caught by the twin (only if it can be run)
ASM_MUT = [
    ('        cmp     x0, #1\n        bne     DspSmcNo\n', '        cmp     x0, #1\n'),        # any x0
    ('        cmp     x1, #1\n        bne     DspSmcNo\n', ''),                             # arginfo is not checked
    ('movz    x9, #0x0207', 'movz    x9, #0x0201'),                                         # PAS_INIT instead of IS_SUPPORTED
    ('        str     x6, [x9, #32]', '        str     x5, [x9, #32]'),                       # the session is lost
    ('        ldp     x6, x7, [x16, #48]', '        ldp     x7, x6, [x16, #48]'),           # x6 not from in.X[6]
    ('        ldr     x9, =gDspSmcOut\n        ldr     x9, [x9]\n', '        mov     x9, x16\n'),   # relies on x16 after the smc
]


BUILDS = (('dspdrv-p1', 'dspdrv.c', ['-DDSP_SMC_PROBE=1']),
          ('dspcore-p1', 'dspcore_test.c', ['-DDSP_SMC_ALLOWED=0', '-DDSP_SMC_PROBE=1']),
          ('dspdrv-p0', 'dspdrv.c', ['-DDSP_SMC_PROBE=0']),
          ('dspcore-p0', 'dspcore_test.c', ['-DDSP_SMC_ALLOWED=0', '-DDSP_SMC_PROBE=0']),
          ('dspcore-a1', 'dspcore_test.c', ['-DDSP_SMC_ALLOWED=1', '-DDSP_SMC_PROBE=1']))


def build_run(d, fw):
    outs = []
    for name, src, defs in BUILDS:
        exe = os.path.join(d, name)
        r = subprocess.run(CC + SAN + defs + ['-o', exe, os.path.join(d, 'test', src)], capture_output=True, text=True)
        if r.returncode:
            return None, name + ': ' + r.stderr[:800]
        try:
            r = subprocess.run([exe] + (fw if name.startswith('dspcore') else []), capture_output=True, text=True, timeout=120)
        except subprocess.TimeoutExpired:
            return False, name + ': timeout'
        if r.returncode:
            fails = [x for x in r.stdout.split('\n') if x.startswith('FAIL')]
            return False, name + ': ' + (fails[0] if fails else (r.stdout[-200:] + r.stderr[-300:]))
        outs.append(r.stdout.strip().split('\n')[-1])
        outs += [x for x in r.stdout.split('\n') if x.startswith('info') and name == 'dspcore-p0']
    return True, '\n'.join(outs)


def stage(d, files):
    os.makedirs(os.path.join(d, 'test'), exist_ok=True)
    for n, s in files.items():
        with open(os.path.join(d, n), 'w', encoding='utf-8') as f:
            f.write(s)


def strip_c(s):
    return re.sub(r'//[^\n]*', '', re.sub(r'/\*.*?\*/', '', s, flags=re.S))


def static_checks():
    bad = []
    rd = lambda n: open(os.path.join(SRC, n), encoding='utf-8').read()
    # dspsmc.asm: exactly one smc (#0), one CODE section DSPSMC, one EXPORT, no hvc/svc/msr/sys/br
    asm = [l.split(';', 1)[0].rstrip() for l in rd('dspsmc.asm').split('\n')]
    ins = [l.strip().lower() for l in asm if l[:1].isspace() and l.strip()]
    smc = [l for l in ins if re.match(r'smc\b', l)]
    if smc != ['smc     #0']:
        bad.append('dspsmc.asm: smc lines %r (want exactly one "smc #0")' % smc)
    areas = [l for l in ins if l.startswith('area')]
    if [a for a in areas if 'code' in a] != ['area    |dspsmc|, code, readonly, align=3'] or len(areas) != 2:
        bad.append('dspsmc.asm: AREA %r' % areas)
    if [l for l in ins if l.startswith('export')] != ['export  dspsmcraw']:
        bad.append('dspsmc.asm: EXPORT')
    if [l for l in ins if re.match(r'(hvc|svc|msr|mrs|sys|br|blr|b|bl|eret|dc|ic|tlbi|at)\b', l)]:
        bad.append('dspsmc.asm: forbidden instruction')
    if not ('#0x0601' in rd('dspsmc.asm') and '#0x0207' in rd('dspsmc.asm') and '#0x4200, lsl #16' in rd('dspsmc.asm')):
        bad.append('dspsmc.asm: second barrier constants missing')
    # C: DspSmcRaw -- only in pipadsp.c (the declaration + one call in DspHalSmc under DSP_SMC_PROBE); DspHalSmc -- one call
    c = strip_c(rd('pipadsp.c'))
    if c.count('DspSmcRaw') != 2 or 'return DspSmcRaw(in, out) == 0 ? 0 : -1;' not in c:
        bad.append('pipadsp.c: DspSmcRaw used %d times' % c.count('DspSmcRaw'))
    pb = c[c.find('#if DSP_SMC_PROBE'):]
    if c.find('#if DSP_SMC_PROBE') < 0 or pb.find('DspSmcRaw') > pb.find('#endif'):
        bad.append('pipadsp.c: DspSmcRaw outside #if DSP_SMC_PROBE')
    for n in ('pipadsp_run.h', 'dspcore.h'):
        if 'DspSmcRaw' in strip_c(rd(n)):
            bad.append('%s: DspSmcRaw referenced' % n)
    if strip_c(rd('pipadsp_run.h')).count('DspHalSmc(') != 1:
        bad.append('pipadsp_run.h: DspHalSmc called %d times' % strip_c(rd('pipadsp_run.h')).count('DspHalSmc('))
    vx = rd('pipadsp.vcxproj')
    if '_KERNEL_MODE;DSP_SMC_PROBE=1;' not in vx or 'DSP_SMC_ALLOWED' in vx or '<MARMASM Include="dspsmc.asm" />' not in vx:
        bad.append('pipadsp.vcxproj: defines / MARMASM')
    if 'HKR,,"DspSmcProbe", 0x00010001, 0' not in rd('pipadsp.inf'):
        bad.append('pipadsp.inf: DspSmcProbe default 0')
    for n in ('pipadsp.c', 'pipadsp_run.h', 'dspcore.h'):
        s = open(os.path.join(SRC, n), encoding='utf-8').read()
        code = re.sub(r'/\*.*?\*/', '', s, flags=re.S)
        code = re.sub(r'//[^\n]*', '', code)
        for pat, why in ((r'\bsmc\s*#', 'smc instruction'), (r'__asm|\basm\s*\(|__smc\b|\bsmc\s*\(', 'inline asm / smc intrinsic'),
                         (r'WRITE_REGISTER', 'MMIO write'), (r'PAGE_READWRITE|PAGE_EXECUTE', 'RW/X mapping'),
                         (r'MmMapIoSpace\s*\(', 'MmMapIoSpace without Ex'),
                         (r'0x0*408000|0x0*408010|0x0?C300000|0x18220000|0x80860000', 'IPCC/QMP/RSC/cmd-db address in code')):
            if re.search(pat, code, re.I):
                bad.append('%s: %s' % (n, why))
    return bad


NOSMC_MUT = [
    ('SMC_MASK, SMC_VAL = 0xFFE0001F, 0xD4000003', 'SMC_MASK, SMC_VAL = 0xFFFFFFFF, 0xD4000003'),   # only smc #0
    ('if ch & 0x20000020:', 'if ch & 0x20:'),
    ('for k in range(0, n - 3, 4):', 'for k in range(0, n - 4, 4):'),
    ('if (w & SMC_MASK) == SMC_VAL:', 'if w == SMC_VAL:'),
    ('    if vsz > WRAP_MAX:', '    if False:'),
    ('        if n != section:', '        if False:'),
    ('        if (w >> 5) & 0xFFFF:', '        if False:'),
    ('    if len(wrap) != 1:', '    if len(wrap) < 1:'),
    ('    if not ch & 0x20000000:', '    if False:'),
    ('    if len(hits) != expect:', '    if len(hits) > expect:'),
]


def nosmc_checks(d):
    """no_smc.py --selftest passes, and every scanner mutant fails the selftest"""
    src = open(os.path.join(SRC, 'tools', 'no_smc.py'), encoding='utf-8').read()
    out = []
    for i, (old, new) in enumerate([(None, None)] + NOSMC_MUT):
        if old is not None and src.count(old) != 1:
            return False, 'no_smc mutant %d: pattern found %d times' % (i, src.count(old))
        f = os.path.join(d, 'no_smc_%d.py' % i)
        with open(f, 'w', encoding='utf-8') as fh:
            fh.write(src if old is None else src.replace(old, new))
        r = subprocess.run([sys.executable, '-I', f, '--selftest'], capture_output=True, text=True, timeout=60)
        if old is None and r.returncode != 0:
            return False, 'no_smc selftest failed: ' + r.stdout[-300:]
        if old is not None and r.returncode == 0:
            return False, 'no_smc mutant %d SURVIVED: %r' % (i, old)
        out.append('base ok' if old is None else 'm%d caught' % i)
    return True, 'no_smc: selftest ok, mutants %d of %d caught' % (len(NOSMC_MUT), len(NOSMC_MUT))


def kernel_guard(d):
    """a kernel build (_KERNEL_MODE) with DSP_SMC_ALLOWED=1 must not compile (#error), with 0 -- must compile"""
    f = os.path.join(d, 'kg.c')
    with open(f, 'w') as fh:
        fh.write('#include "%s"\nint main(void) { return 0; }\n' % os.path.join(SRC, 'dspcore.h'))
    res = []
    for a, p in ((0, 0), (1, 0), (0, 1), (1, 1)):
        r = subprocess.run(['cc', '-std=gnu99', '-fsyntax-only', '-D_KERNEL_MODE', '-DDSP_SMC_ALLOWED=%d' % a, '-DDSP_SMC_PROBE=%d' % p, f],
                           capture_output=True, text=True)
        res.append(r.returncode == 0)
    ok = res == [True, False, True, False]
    return ok, 'kernel guard: _KERNEL_MODE ALLOWED=0 compiles %s (PROBE=1 %s), ALLOWED=1 #error %s (PROBE=1 %s)' % (
        res[0], res[2], not res[1], not res[3])


def twin_tools():
    cc = os.environ.get('DSP_TWIN_CC')
    run = shlex.split(os.environ.get('DSP_TWIN_RUN', ''))
    if cc:
        return [cc, '-static'], run
    if platform.machine() in ('aarch64', 'arm64') and sys.platform.startswith('linux'):
        return ['cc'], []
    return None, None


def twin_one(d, asm_src, tag):
    """None = the build failed, True = the test passed, False = it failed"""
    cc, run = twin_tools()
    sys.dont_write_bytecode = True
    sys.path.insert(0, HERE)
    import asm2gas
    try:
        gas = asm2gas.translate(asm_src)
    except ValueError as e:
        return None, str(e)
    s = os.path.join(d, 'twin_%s.S' % tag)
    exe = os.path.join(d, 'twin_%s' % tag)
    open(s, 'w').write(gas)
    r = subprocess.run(cc + ['-std=gnu99', '-O1', '-no-pie', '-Wall', '-Wno-unused-function', '-o', exe,
                             os.path.join(HERE, 'dspsmc_twin.c'), s], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr[:400]
    try:
        r = subprocess.run(run + [exe], capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        return False, 'timeout'
    return r.returncode == 0, (r.stdout.strip().split('\n') or [''])[-1]


def twin_checks(d):
    cc, _ = twin_tools()
    if cc is None:
        return True, 'twin: skip (not aarch64 and no DSP_TWIN_CC)'
    src = open(os.path.join(SRC, 'dspsmc.asm'), encoding='utf-8').read()
    ok, out = twin_one(d, src, 'base')
    if ok is not True:
        return False, 'twin base: %s' % out
    caught = 0
    for i, (old, new) in enumerate(ASM_MUT):
        if src.count(old) != 1:
            return False, 'asm mutant %d: pattern found %d times' % (i, src.count(old))
        m, mo = twin_one(d, src.replace(old, new), 'm%d' % i)
        if m is None:
            return False, 'asm mutant %d does not assemble: %s' % (i, mo)
        if m:
            return False, 'asm mutant %d SURVIVED: %r' % (i, old)
        caught += 1
    return True, '%s; asm mutants %d of %d caught' % (out, caught, len(ASM_MUT))


def main():
    if sys.argv[1:] == ['--twin-only']:
        d = tempfile.mkdtemp(prefix='dsptwin-')
        try:
            ok, out = twin_checks(d)
            print(out)
            return 0 if ok and 'skip' not in out else 1
        finally:
            shutil.rmtree(d, ignore_errors=True)
    fw = sys.argv[1:3] if len(sys.argv) >= 3 else []
    names = ['dspcore.h', 'pipadsp_run.h', 'test/dspcore_test.c', 'test/dspdrv.c']
    base = {n: open(os.path.join(SRC, n), encoding='utf-8').read() for n in names}
    bad = static_checks()
    print('static:', 'ok' if not bad else '; '.join(bad))
    d = tempfile.mkdtemp(prefix='dspmut-')
    try:
        stage(d, base)
        ok, out = build_run(d, fw)
        print(out)
        if ok is not True:
            print('BASE FAIL:', out)
            return 1
        for fn in (nosmc_checks, kernel_guard, twin_checks):
            ok, out = fn(d)
            print(out)
            if not ok:
                print('FAIL:', out)
                return 1
        caught = 0
        for i, (fn, old, new) in enumerate(MUT):
            if base[fn].count(old) != 1:
                print('mutant %d: pattern found %d times in %s -- fix the list' % (i, base[fn].count(old), fn))
                return 1
            m = dict(base)
            m[fn] = base[fn].replace(old, new)
            md = os.path.join(d, 'm%d' % i)
            stage(md, m)
            ok, out = build_run(md, fw)
            if ok is None:
                print('mutant %2d: does not compile -- %s' % (i, out[:200]))
                return 1
            if ok:
                print('mutant %2d SURVIVED: %s: %r' % (i, fn, old[:70]))
            else:
                caught += 1
                print('mutant %2d caught (%s)' % (i, out.split(':')[0]))
            shutil.rmtree(md, ignore_errors=True)
        print('mutants: %d of %d caught' % (caught, len(MUT)))
        return 0 if caught == len(MUT) and not bad else 1
    finally:
        shutil.rmtree(d, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
