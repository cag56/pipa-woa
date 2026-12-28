#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Builds and runs the host model of module 4 "ADSP rails" (3.0.0.30) and its mutants.

python3 -I pipapep/test/adspmut.py [folder [numbers,with,commas]]   # default folder: a temporary one
Code 0: the base passed and EVERY mutant was caught.
adspsim -- adspsim.c with -DADSP_WR_ALLOWED=1 and both test keys (pure logic pepadsp.h + pipapep_adsp.h with stand-ins for the WDK);
adspoff -- the same file WITHOUT the permission, as the ordinary driver build: modes 2/3 only dry / without pepif;
adspc / adspe (base and group K) -- with the permission but only with the test key (as the build for boot C) / only with the service key;
nowr -- the preprocessor (cc -E) over pipapep_adsp.h: without the permission the text of the module has no WRITE_REGISTER_ULONG, AdIoWr, PAGE_READWRITE,
IPCC address or "gAdLive = TRUE"; with the permission all of it is there (so the check does see it). Base: the same over the whole pipapep.c with empty
WDK headers, and "permission without a key does not compile".
Groups: I -- write / RW mapping / IPCC outside #if and the value of SEND_ID; K -- build keys; R -- stop and the lock gAdMx ("another thread"
takes the lock between the check and the lock: gOnLock in adspsim.c); C -- the end of boot C (off is a must, rails to 0).
V -- marker Adsp_Pend before arming, taking the message back on a QMP time-out, limits of the window in AdIoWr, rest of ADDR / DATA in dry.
N -- 3.0.0.30: device interface pepif (AdDeviceAdd): only build E (nowr: the default and the C build have no code), only mode 3, key, kill,
once per boot, GUID of the contract of pipadsp, Adsp_DiSt only in mode 3; outside mode 3 a snapshot of the whole module state does not change.
Groups of mutants: H -- wrong hlvl; W -- access outside the whitelist; P -- Drop / off under Pin, Hold, on a time-out after AUTH 0,
"Drop sends load_state off"; F -- work without flag / key / marker; D -- diagnostics of boot C (IRQ_EN, STATUS on a time-out, ring, late reads, QMP ack); the rest -- the QMP and TCS protocol.
"""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
CC = ['cc', '-std=gnu99', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-parameter', '-Wno-sign-compare',
      '-Wno-multichar', '-Wno-unused-variable', '-Wno-unused-but-set-variable']
FILES = ['pepadsp.h', 'rpmh_core.h', 'pipapep_adsp.h', 'test/adspsim.c']


def rd(n):
    with open(os.path.join(SRC, n), encoding='utf-8') as f:
        return f.read()


WR_TOKENS = ['WRITE_REGISTER_ULONG', 'AdIoWr', 'PAGE_READWRITE', '0x0040800Cu', 'gAdLive = TRUE']
DI_TOKENS = ['WdfDeviceCreateDeviceInterface', 'gAdDiSt', 'Adsp_DiSt']    # 3.0.0.30: only build E (permission + service key)
ADSP_FILES = ('pipapep_adsp.h', 'pepadsp.h')


def cpp(path, defs, inc=()):
    """The text after the preprocessor, sorted by file of origin (markers "# N "file""); None -- the preprocessor refused."""
    r = subprocess.run(['cc', '-E', '-x', 'c'] + ['-I' + i for i in inc] + defs + [path], capture_output=True, text=True)
    if r.returncode:
        return None
    by, cur = {}, ''
    for line in r.stdout.split('\n'):
        m = re.match(r'# \d+ "([^"]*)"', line)
        if m:
            cur = os.path.basename(m.group(1))
        else:
            by[cur] = by.get(cur, '') + line + '\n'
    return by


def nowr(d):
    """'' -- in a build without the permission the ADSP module has no means of writing, and in a build with it they are there."""
    h = os.path.join(d, 'pipapep_adsp.h')
    off, on = cpp(h, []), cpp(h, ['-DADSP_WR_ALLOWED=1', '-DADSP_TEST_KEY=0x1234'])
    if off is None or on is None:
        return 'nowr: the preprocessor refused'
    for t in WR_TOKENS:
        for f in ADSP_FILES:
            if t in off.get(f, ''):
                return 'nowr: %s in %s without ADSP_WR_ALLOWED' % (t, f)
        if t not in on.get('pipapep_adsp.h', ''):
            return 'nowr: the check does not see %s in a build with the permission' % t
    e = cpp(h, ['-DADSP_WR_ALLOWED=1', '-DADSP_SVC_KEY=0x5678'])
    if e is None:
        return 'nowr: the preprocessor refused (build E)'
    for t in DI_TOKENS:                                      # 3.0.0.30: interface pepif -- only in build E
        for f in ADSP_FILES:
            if t in off.get(f, '') or t in on.get(f, ''):
                return 'nowr: %s in %s of the default build / build C' % (t, f)
        if t not in e.get('pipapep_adsp.h', ''):
            return 'nowr: the check does not see %s in build E' % t
    return ''


def drvtu(d):
    """The whole pipapep.c (empty WDK headers), default build: no means of writing on the ADSP path; the permission is on nowhere."""
    stub = os.path.join(d, 'wdkstub')
    os.makedirs(stub, exist_ok=True)
    for n in ('ntifs.h', 'wdf.h', 'pepfx.h'):
        open(os.path.join(stub, n), 'w').close()
    by = cpp(os.path.join(SRC, 'pipapep.c'), [], [stub])
    if by is None:
        return 'drvtu: the preprocessor refused'
    if not by.get('pipapep_adsp.h') or not by.get('pepadsp.h'):
        return 'drvtu: the ADSP module did not get into pipapep.c'
    for t in WR_TOKENS:
        for f in ADSP_FILES:
            if t in by[f]:
                return 'drvtu: %s in %s of the default build' % (t, f)
    for t in DI_TOKENS:                                      # 3.0.0.30: no pepif interface in the whole pipapep.c of the default build
        for f, x in by.items():
            if t in x:
                return 'drvtu: %s in %s of the default build' % (t, f)
    if 'AdDeviceAdd(device);' not in by.get('pipapep.c', ''):
        return 'drvtu: PepEvtDeviceAdd does not call AdDeviceAdd'
    if 'ADSP_WR_ALLOWED' in ''.join(by.values()):
        return 'drvtu: ADSP_WR_ALLOWED was not expanded'
    n = sum(len(re.findall(r'^[ \t]*#[ \t]*(?:define|undef)[ \t]+ADSP_(?:WR_ALLOWED|TEST_KEY|SVC_KEY)\b', rd(f), re.M))
            for f in os.listdir(SRC) if f.endswith(('.c', '.h')))
    if n != 3:
        return 'drvtu: ADSP_WR_ALLOWED / keys are defined %d times (must be 3, only in pipapep_adsp.h)' % n
    if not re.search(r'^#define ADSP_WR_ALLOWED  0 ', rd('pipapep_adsp.h'), re.M):
        return 'drvtu: the default ADSP_WR_ALLOWED is not 0'
    for f in ('pipapep.vcxproj', 'pipapep.inf', 'pipapep.c', 'pipapep_adsp.h', 'pepadsp.h'):
        if re.search(r'ADSP_(?:TEST|SVC)_KEY\s*=?\s*0x[0-9A-Fa-f]{5,}', rd(f)):
            return 'drvtu: %s holds something like a key value' % f
    return ''


VARIANTS = (('adspsim', ['-DADSP_WR_ALLOWED=1']), ('adspoff', ['-DADSP_EXPECT_OFF']))
VARIANTS_K = (('adspc', ['-DADSP_WR_ALLOWED=1', '-DADSP_BUILD_C']), ('adspe', ['-DADSP_WR_ALLOWED=1', '-DADSP_BUILD_E']))


def build(d, s, verbose=False, full=False):
    """(True, '') -- all passed; (False, text) -- a test failed / hung; (None, text) -- did not compile."""
    os.makedirs(os.path.join(d, 'test'), exist_ok=True)
    for n, x in s.items():
        with open(os.path.join(d, n), 'w', encoding='utf-8') as f:
            f.write(x)
    r = nowr(d)
    if r:
        return False, r
    outs = []
    if full:                                                 # a permission to write without any key must not compile
        r = subprocess.run(CC + ['-fsyntax-only', '-DADSP_WR_ALLOWED=1', '-DADSP_NO_KEYS', os.path.join(d, 'test', 'adspsim.c')],
                           capture_output=True, text=True)
        if r.returncode == 0 or 'ADSP_WR_ALLOWED 1 needs' not in r.stderr:
            return False, 'nokeys: a build with ADSP_WR_ALLOWED 1 and no key compiled'
        outs.append('nokeys: does not compile (#error), as it should be')
    for n, defs in VARIANTS + (VARIANTS_K if full else ()):
        exe = os.path.join(d, n)
        r = subprocess.run(CC + defs + (['-Werror'] if verbose else []) + ['-o', exe, os.path.join(d, 'test', 'adspsim.c')],
                           capture_output=True, text=True)
        if r.returncode:
            return None, n + ': ' + r.stderr[:1500]
        try:
            r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
        except subprocess.TimeoutExpired:
            return False, n + ': hung (60 s)'
        if r.returncode:
            fails = [x for x in r.stdout.split('\n') if x.startswith('FAIL')]
            return False, n + ': ' + (fails[0] if fails else r.stdout[-200:] + r.stderr[-200:])
        outs.append(r.stdout.strip().split('\n')[-1])
    return True, '\n'.join(outs)


P, G = 'pepadsp.h', 'pipapep_adsp.h'
MUT = [
    # ---- H: wrong hlvl ----
    ('H', P, 's->P.RTop[Rail] = n - 1u;', 's->P.RTop[Rail] = n;'),
    ('H', P, 'if (i > 0 && v == 0) { c = i; break; }', ';'),
    ('H', P, 'else if (in[r] >= s->P.RCnt[r]) return PA_R_ARG;', 'else if (in[r] > 0xFFFFu) return PA_R_ARG;'),
    ('H', P, '(Addr >> 16) != PA_SLV_ARC) return 0;', '0) return 0;'),
    ('H', P, 'PA_RT_LMX, s->P.RAddr[r], s->P.Agg[r])) return 0;', 'PA_RT_LMX, s->P.RAddr[1u - r], s->P.Agg[r])) return 0;'),
    ('H', P, 'PA_RT_LMX, s->P.RAddr[r], s->P.Agg[r])) return 0;', 'PA_RT_LMX, s->P.RAddr[r], s->P.Agg[r] + 1u)) return 0;'),
    ('H', P, 'if (s->P.Lvl[c][r] > m) m = s->P.Lvl[c][r];', 'if (s->P.Lvl[c][r] < m || m == 0) m = s->P.Lvl[c][r];'),
    ('H', P, 'AuxLen > 2u * PA_LVL_MAXN) return 0;', '0) return 0;'),
    ('H', P, 'if (i > 0 && v <= prev) return 0;', ';'),
    ('H', P, 'if (s->P.RAddr[0] != 0 && s->P.RAddr[0] == s->P.RAddr[1]) {', 'if (0) {'),
    ('H', P, '(s->P.DbRc == RPDB_OK) ? w[i].Usable : 0u', '1u'),
    ('H', P, 'if (s->P.Live != 0) s->P.Hw[r] = s->P.Agg[r];', ';'),
    ('H', P, '#define PA_MSGID_WR      (8u | (1u << 8) | (1u << 16))', '#define PA_MSGID_WR      (8u | (1u << 8))'),
    ('H', P, "{ 'l', 'm', 'x', '.', 'l', 'v', 'l', 0 }", "{ 'm', 'x', '.', 'l', 'v', 'l', 0, 0 }"),
    # ---- W: whitelist ----
    ('W', P, '        return Acc == PA_ACC_WR && Off == 0;', '        return Off == 0;'),
    ('W', P, 'return Acc == PA_ACC_WR && (Off == PA_T_IRQ_CLR ||', 'return Acc == PA_ACC_WR && (Off == PA_T_IRQ_EN || Off == PA_T_IRQ_CLR ||'),
    ('W', P, 'return Acc == PA_ACC_WR && (Off == PA_T_IRQ_CLR ||', 'return Acc == PA_ACC_WR && (Off == PA_T_WAITC || Off == PA_T_IRQ_CLR ||'),
    ('W', P, 'Off - MbOff < PA_Q_BOX && Off - MbOff < MbSize', 'Off - MbOff < MbSize'),
    ('W', P, 'Off - MbOff < PA_Q_BOX && Off - MbOff < MbSize', 'Off - MbOff < PA_Q_BOX'),
    ('W', P, '        if (Acc == PA_ACC_RD) return Off <= PA_QD_MOFF;', '        if (Acc == PA_ACC_RD) return 1;'),
    ('W', P, 'Off == PA_QD_UCH_ACK || Off == PA_QD_MLINK || Off == PA_QD_MCH);', 'Off == PA_QD_UCH_ACK || Off == PA_QD_MLINK || Off == PA_QD_MCH || Off == PA_QD_MSIZE);'),
    ('W', P, '    if (!PaWlOk(Win, Off, PA_ACC_WR, s->P.MbOff, s->P.MbSize)) {', '    if (0) {'),
    ('W', P, '    if (!PaWlOk(Win, Off, PA_ACC_RD, s->P.MbOff, s->P.MbSize)) {', '    if (0) {'),
    ('W', P, '    if ((Off & 3u) != 0) return 0;\n    switch (Win) {', '    switch (Win) {'),
    ('W', P, 'return Acc == PA_ACC_RD && (Off == PA_R_ID || Off == PA_R_CFG);', 'return Acc == PA_ACC_RD && Off < 0x10u;'),
    ('W', P, '        return Acc == PA_ACC_RD && Off < PA_CMDDB_BYTES;', '        return Off < PA_CMDDB_BYTES;'),
    ('W', P, '#define PA_TCS_PHYS      0x18220D00u', '#define PA_TCS_PHYS      0x18220FA0u'),
    ('I', P, '    return PaWr(s, PA_W_IPCC, 0u, PA_IPCC_VAL);', '    return PaWr(s, PA_W_IPCC, 0u, 1u);'),
    ('I', P, '#define PA_IPCC_AOP      0u ', '#define PA_IPCC_AOP      8u '),
    ('I', P, '#define PA_IPCC_QMP      0u ', '#define PA_IPCC_QMP      2u '),
    ('I', P, '#define PA_IPCC_VAL      ((PA_IPCC_AOP << 16) | PA_IPCC_QMP)', '#define PA_IPCC_VAL      ((8u << 16) | PA_IPCC_QMP)'),
    ('I', P, '#define PA_IPCC_SEND     0x0040800Cu ', '#define PA_IPCC_SEND     0x00408010u '),
    # ---- P: pin, Hold, time-out after AUTH 0, Drop != off ----
    ('P', P, '        s->P.KeepN++;\n        return PA_R_KEPT;', '        s->P.KeepN++;\n        break;'),
    ('P', P, '    case PA_DR_UNSURE:\n', ''),
    ('P', P, '        s->P.Pin |= bit;\n        s->P.Hold |= bit;\n        s->P.KeepN++;', '        s->P.KeepN++;'),
    ('P', P, '        if (((s->P.Pin | s->P.Hold) & bit) != 0) {', '        if (0) {'),
    ('P', P, '        if (((s->P.Pin | s->P.Hold) & bit) != 0) {', '        if ((s->P.Hold & bit) != 0) {'),
    ('P', P, '        if ((s->P.Hold & bit) != 0) {', '        if (0) {'),
    ('P', P, '    if (((s->P.Pin | s->P.Hold) & (1u << Client)) != 0) {', '    if (0) {'),
    ('P', P, '    if (((s->P.Pin | s->P.Hold) & (1u << Client)) != 0) {', '    if ((s->P.Pin & (1u << Client)) != 0) {'),
    ('P', P, '    for (r = 0; r < 2u; r++) if (!PaRailWrite(s, r)) ok = 0;\n    s->P.DropN++;',
             '    for (r = 0; r < 2u; r++) if (!PaRailWrite(s, r)) ok = 0;\n    if (s->P.QLoad == 1u && !PaQmpSend(s, 0u)) ok = 0;\n    s->P.DropN++;'),
    ('P', P, '    for (r = 0; r < 2u; r++) if (!PaRailWrite(s, r)) ok = 0;\n    s->P.DropN++;',
             '    for (r = 0; r < 2u; r++) if (!PaRailWrite(s, r)) ok = 0;\n    if (Reason != PA_DR_HANDOVER && s->P.QLoad == 1u && !PaQmpSend(s, 0u)) ok = 0;\n    s->P.DropN++;'),
    ('P', P, '        s->P.Pin &= ~bit;\n        s->P.Hold |= bit;', '        s->P.Pin &= ~bit;'),
    ('P', P, '(void)PaDrop(s, c, PA_DR_PREAUTH);', '(void)PaDrop(s, c, PA_DR_AUTHFAIL);'),
    ('P', P, '    (void)PaLoad(s, PA_CL_ADSP, 0u, 0u);\n}', '    if (s->P.QLoad == 1u) (void)PaQmpSend(s, 0u);\n}'),
    ('P', P, '    s->P.Pin |= 1u << Client;\n    return PA_R_OK;', '    return PA_R_OK;'),
    ('P', G, '        PaAutoDrop(&gAd);\n', '        (void)PaDrop(&gAd, 0, PA_DR_AUTHFAIL);\n        (void)PaLoad(&gAd, 0, 0u, 0u);\n'),
    ('P', G, '        PaAutoDrop(&gAd);\n', ''),
    ('P', G, '    gAdStop = TRUE;\n    if (gAdPend && !gAdKillNow) AdPendClear();', '    gAdStop = TRUE;\n    if (gAdLive) PaAutoDrop(&gAd);\n    if (gAdPend && !gAdKillNow) AdPendClear();'),
    ('P', G, '    if (gAdLive && !gAdDropped) {', '    if (gAdLive) {'),
    ('P', G, 'gAdKillNow || gAdStop || AdOther()) return FALSE;', 'gAdKillNow || AdOther()) return FALSE;'),
    ('P', G, '    if (gAdKillNow) return;\n    gAdKillNow = TRUE;', '    if (gAdKillNow) return;\n    if (gAdLive) PaAutoDrop(&gAd);\n    gAdKillNow = TRUE;'),
    # ---- F: without flag / key / marker ----
    ('F', P, '    if (s->P.Live == 0) {                                    /* dry: plan only */', '    if (0) {'),
    ('F', G, '#define ADSP_WR_ALLOWED  0 ', '#define ADSP_WR_ALLOWED  1 '),
    ('F', G, '#if ADSP_WR_ALLOWED\n#if (ADSP_TEST_KEY) != 0\n', '#if 1\n#if (ADSP_TEST_KEY) != 0\n'),
    ('F', G, 'if (gAdMode == 2) return (BOOLEAN)(gAdKeyT == ADSP_TEST_KEY);', 'if (gAdMode == 2) return TRUE;'),
    ('F', G, 'if (gAdMode == 3) return (BOOLEAN)(gAdKeyS == ADSP_SVC_KEY);', 'if (gAdMode == 3) return TRUE;'),
    ('F', G, 'if (gAdMode == 2) return (BOOLEAN)(gAdKeyT == ADSP_TEST_KEY);', 'if (gAdMode == 2) return (BOOLEAN)(gAdKeyT != 0);'),
    ('F', G, 'if (gAdMode == 3) return (BOOLEAN)(gAdKeyS == ADSP_SVC_KEY);', 'if (gAdMode == 3) return (BOOLEAN)(gAdKeyS != 0);'),
    ('F', G, '    if (gAdMode == 0) return;                                /* off: nothing more is read */\n', ''),
    ('F', G, '    if (gAdMode == 0) return;\n    now = PepNowMs();', '    now = PepNowMs();'),
    ('F', G, '    if (gAdMode != 3 || g == NULL ||', '    if (g == NULL ||'),
    ('F', G, '    if (!AdCanWrite() || gAdKillPar != 0 ||', '    if (gAdKillPar != 0 ||'),
    ('F', G, '    if (!AdCanWrite() || gAdKillPar != 0 || gAdKillNow ||', '    if (!AdCanWrite() ||'),
    ('F', G, 'S->Parameters.QueryInterface.Version != AD_PEPIF_VERSION) {', '0) {'),
    ('F', G, 'S->Parameters.QueryInterface.Size != sizeof(AD_PEPIF) ||', ''),
    ('F', G, '    if (!NT_SUCCESS(gAdPendSt)) {', '    if (0) {'),
    ('F', G, '    if (gAdPendPrev != 0) AdKill(TRUE);', '    ;'),
    ('F', G, '    if (gAdKillPar != 0) {\n        AdSetWhy(AD_W_KILL);\n        return;\n    }', ''),
    ('F', G, '    if (!NT_SUCCESS(gAdKeySt)) {', '    if (0) {'),
    ('F', G, 'gAdKeySt = PepParamPut((gAdMode == 2) ? L"AdspTestKey" : L"AdspSvcKey", REG_DWORD, &z, sizeof(z));', 'gAdKeySt = STATUS_SUCCESS;'),
    ('F', G, '!PaDryClean(&gAdDry.P, gAdUpOk)) {', '0) {'),
    ('F', G, '    if (!AdCanWrite()) {\n        AdSetWhy(AD_W_NOWR);\n        return FALSE;\n    }', ''),
    ('F', G, '    if (Write) prot = PAGE_READWRITE | PAGE_NOCACHE;', '    prot = PAGE_READWRITE | PAGE_NOCACHE;'),
    ('F', G, '    ULONG prot = PAGE_READONLY | PAGE_NOCACHE;', '    ULONG prot = PAGE_READONLY;'),
    ('F', G, '    if (Write) prot = PAGE_READWRITE | PAGE_NOCACHE;', '    if (Write) prot = PAGE_READWRITE;'),
    ('F', G, '    if (Write) {\n        pa.QuadPart = (LONGLONG)(PA_IPCC_SEND & ~0xFFFu);', '    {\n        pa.QuadPart = (LONGLONG)(PA_IPCC_SEND & ~0xFFFu);'),
    ('F', G, '    return (BOOLEAN)(gRpMode != 0 || gEpsMode != 0);', '    return FALSE;'),
    ('F', G, '#define AD_DELAY_MS      120000UL', '#define AD_DELAY_MS      110000UL'),
    ('F', G, '    if (gClean != 0 || gNoMmio != 0) return;                 /* sleep / shutdown: no MMIO from the tick */\n', ''),
    ('F', G, '    if (((ULONG)gFailSafe & ~AD_FS_POWER) != 0 || gClean != 0) return FALSE;', '    if (((ULONG)gFailSafe & ~AD_FS_POWER) != 0) return FALSE;'),
    ('F', G, '    if (((ULONG)gFailSafe & ~AD_FS_POWER) != 0) {            /* FailSafe happened', '    if (gFailSafe != 0) {            /* FailSafe happened'),
    ('F', G, '    if (gAdSeh != 0) {                                       /* an exception', '    if (0) {                                       /* an exception'),
    ('F', G, '        gAdWhy = AD_W_ERR;\n        AdKill(FALSE);\n    }\n    AdTouch();\n}', '    }\n    AdTouch();\n}'),
    ('F', G, '#define AD_HOLD_MS       10000UL', '#define AD_HOLD_MS       5000UL'),
    ('F', G, '#define AD_PEND_WR_MS    300000UL', '#define AD_PEND_WR_MS    60000UL'),
    ('F', G, '#define AD_CONFIRM_MS    60000UL', '#define AD_CONFIRM_MS    30000UL'),
    ('F', G, '    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_ACCESS_DENIED;\n    AdLock();\n    gAdIfN[1]++;', '    AdLock();\n    gAdIfN[1]++;'),
    ('F', G, '    gAdMapRc = RpRamCheck();', '    gAdMapRc = 0;'),
    # ---- QMP protocol ----
    ('Q', P, '    if (s->P.QState == PA_QS_UP && UpOk != 0) {', '    if (s->P.QState == PA_QS_UP) {'),
    ('Q', P, '    if (s->P.QState != PA_QS_FREE) {', '    if (0) {'),
    ('Q', P, '    if (up == 8u) return PA_QS_UP;\n    if (upRest != 0) return PA_QS_PART;', '    if (up == 8u) return PA_QS_UP;'),
    ('Q', P, '        if (v != 0 && v != PA_Q_UP && v != PA_Q_DOWN) return PA_QS_FOREIGN;\n', ''),
    ('Q', P, '    if (BoxLen != 0) return PA_QS_BOXBUSY;\n', ''),
    ('Q', P, '    for (i = 0; i < PA_Q_WORDS; i++) if (a[i] != b[i]) return PA_QS_MOVING;\n', ''),
    ('Q', P, '    if (d[0] != PA_Q_MAGIC || d[1] != 1u) return 0;\n', ''),
    ('Q', P, 'size < PA_Q_BOX || size > PA_MSGRAM_BYTES - off) return 0;', 'size > PA_MSGRAM_BYTES - off) return 0;'),
    ('Q', P, '    if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO && PaQmpGeoSame(s)) {', '    if (0) {'),
    ('Q', P, '        if (ch != 0) (void)PaWr(s, PA_W_MSGRAM, PA_QD_MCH, PA_Q_DOWN);', '        (void)PaWr(s, PA_W_MSGRAM, PA_QD_MCH, PA_Q_DOWN);'),
    ('Q', P, '        if (s->Io.NowMs(s->Io.Ctx) - t0 >= PA_Q_TMO_MS) {', '        if (s->Io.NowMs(s->Io.Ctx) - t0 >= 100u) {'),
    ('Q', P, '!PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, PA_QD_ULINK_ACK, v, 1u)) return 0;', '!PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, PA_QD_ULINK_ACK, PA_Q_DOWN, 1u)) return 0;'),
    ('Q', P, '    if (!PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, off, PA_Q_MSG_LEN, 1u)) return 0;', '    if (!PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, off, 52u, 1u)) return 0;'),
    ('Q', P, '    if (v != 0) {\n        PaErr(s, &s->P.ErrQ, PA_E_QBUSY, PA_W_MSGRAM, off);', '    if (0) {\n        PaErr(s, &s->P.ErrQ, PA_E_QBUSY, PA_W_MSGRAM, off);'),
    ('Q', P, '    if (!PaQmpGeo(d, &off, &size) || off != s->P.MbOff || size != s->P.MbSize ||', '    if (!PaQmpGeo(d, &off, &size) ||'),
    ('Q', P, 'd[PA_QD_MCH_ACK / 4u] != PA_Q_UP ||', ''),
    ('Q', P, '    if (s->P.ErrQ != 0 || s->P.ErrAll != 0 || s->P.QOpen == 0) return 0;', '    if (s->P.ErrAll != 0 || s->P.QOpen == 0) return 0;'),
    ('Q', P, "        m[n++] = 'f';\n        m[n++] = 'f';", "        m[n++] = 'n';"),
    ('Q', P, '        if (r == Val) return 1;', '        return 1;'),
    ('Q', P, '    if (s->P.QLoad != 1u) return PA_R_OK;                    /* there was no "on" from us: nothing to take back */\n', ''),
    # ---- TCS protocol ----
    ('T', P, '    if ((s->P.TPre[0] & 1u) == 0 || s->P.TPre[1] != 0 ||', '    if (s->P.TPre[1] != 0 ||'),
    ('T', P, 's->P.TPre[1] != 0 || s->P.TPre[2] != 0 ||', 's->P.TPre[2] != 0 ||'),
    ('T', P, 's->P.TPre[2] != 0 || s->P.TPre[3] != 0 ||', 's->P.TPre[3] != 0 ||'),
    ('T', P, 's->P.TPre[3] != 0 || (s->P.TPre[4] & 1u) != 0) {', '(s->P.TPre[4] & 1u) != 0) {'),
    ('T', P, 's->P.TPre[3] != 0 || (s->P.TPre[4] & 1u) != 0) {', 's->P.TPre[3] != 0) {'),
    # (the end is IRQ_STATUS b0; mutants of that condition are in group D)
    ('T', P, '            s->Io.Wait(s->Io.Ctx, PA_T_STALE_US);', '            ;'),
    # "time-out => break instead of return" is equivalent: PaWrV checks the latch ErrT too, the clean-up is not written. So together:
    ('T', P, '                PaErr(s, L, PA_E_TTMO, PA_W_TCS, PA_T_CMDST);\n                s->P.ErrVal = v;',
             '                s->P.ErrVal = v;\n                break;'),
    ('T', P, '#define PA_T_TMO_MS      100u ', '#define PA_T_TMO_MS      40u '),
    ('T', P, ' || !PaWrV(s, L, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN, PA_RB_TRIES)) return 0;\n    if (!PaWr(s, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN | PA_CTRL_TRIG)) return 0;',
             ') return 0;\n    if (!PaWr(s, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN | PA_CTRL_TRIG)) return 0;'),
    ('T', P, '!PaWrV(s, L, PA_W_TCS, PA_T_DATA, Data, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CMDEN, 1u, PA_RB_TRIES) ||',
             '!PaWrV(s, L, PA_W_TCS, PA_T_DATA, Data, PA_RB_TRIES) ||'),
    ('T', P, '!PaWrV(s, L, PA_W_TCS, PA_T_DATA, Data, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CMDEN, 1u, PA_RB_TRIES) ||',
             '!PaWrV(s, L, PA_W_TCS, PA_T_DATA, Data, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CMDEN, 3u, PA_RB_TRIES) ||'),
    ('T', P, '        !PaWrV(s, L, PA_W_TCS, PA_T_CMDEN, 0u, PA_RB_TRIES)) return 0;', '        0) return 0;'),
    ('T', P, '    if (!PaWrV(s, L, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CTRL, 0u, PA_RB_TRIES) ||',
             '    if (!PaWrV(s, L, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN, PA_RB_TRIES) ||'),
    # "IRQ_CLEAR without the condition (v & 1)" is equivalent: a transaction ends only with IRQ_STATUS b0 = 1, so the condition is always true.
    ('T', P, '    if ((v & 1u) != 0 && !PaWr(s, PA_W_TCS, PA_T_IRQ_CLR, 1u)) return 0;', '    ;'),
    ('T', P, '    if (s->P.ErrT != 0 || s->P.ErrAll != 0 || s->P.RscOk == 0) return 0;', '    if (s->P.ErrT != 0 || s->P.ErrAll != 0) return 0;'),
    # "PaTcsSend without the check of ErrT" is equivalent: PaWrV checks the same latch before every write (two barriers).
    ('T', P, '    if (((id >> 16) & 0xFFu) != PA_RSC_MAJOR || ', '    if ('),
    ('T', P, '((cfg >> (6u * PA_DRV_ID)) & 0x3Fu) == 0 || ', ''),
    ('T', P, '#define PA_RB_TRIES      50u ', '#define PA_RB_TRIES      2u '),
    ('T', P, '    if (s->P.Hw[r] == PA_HW_NONE && s->P.Agg[r] == 0) return 1;      /* there was no vote of ours: nothing to take back */\n', ''),
    ('T', P, '        s->P.Lvl[Client][0] = old[0];                        /* the latch is already set: nothing more is written */\n        s->P.Lvl[Client][1] = old[1];\n', ''),
    # ---- D: diagnostics of boot C: IRQ_EN, STATUS on a time-out, ring, late reads, QMP ack; reads only ----
    ('D', P, '            if ((irq & 1u) != 0) {', '            if ((irq & 2u) != 0) {'),
    ('D', P, '            if ((irq & 1u) != 0) {', '            if ((irq & 1u) != 0 && (v & PA_CMDST_COMPL) != 0) {'),
    ('D', P, '            if ((irq & 1u) != 0) {', '            if ((v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {'),
    ('D', P, '            if ((irq & 1u) != 0) {', '            if ((v & PA_CMDST_COMPL) != 0) {'),
    ('D', P, '            if ((irq & 1u) != 0) {', '            if ((s->P.TPre[4] & 1u) != 0) {'),
    ('D', P, '            if ((irq & 1u) != 0) {', '            if (1) {'),
    ('D', P, '!PaRd(s, PA_W_TCS, PA_T_IRQ_ST, &irq)) return 0;', '!PaRd(s, PA_W_TCS, PA_T_IRQ_EN, &irq)) return 0;'),
    ('D', P, '            X[5] = irq;\n', '            ;\n'),
    ('D', P, '    X[5] = s->P.TPre[4];\n', '    ;\n'),
    ('D', P, '                s->P.TTmoIrq = irq;\n', '                s->P.TTmoIrq = 0;\n'),
    ('D', P, '    s->P.Ring[i].Irq = Irq;\n', '    s->P.Ring[i].Irq = 0;\n'),
    ('D', P, 'x[3], x[5], x[6]);', 'x[3], 0, x[6]);'),
    ('D', P, 'PaRd(s, PA_W_TCS, PA_T_IRQ_EN, &s->P.TIrqEn)', 'PaRd(s, PA_W_TCS, PA_T_IRQ_ST, &s->P.TIrqEn)'),
    ('D', P, '    X[3] = s->P.TIrqEn;\n', '    X[3] = 0;\n'),
    ('D', P, '    X[1] = s->P.TPre[0];\n', '    X[1] = 0;\n'),
    ('D', P, '    X[0] = s->P.TPre[5];\n', '    X[0] = 0;\n'),
    ('D', P, '            X[0] = v;\n', '            ;\n'),
    ('D', P, '            X[1] = st;\n', '            ;\n'),
    ('D', P, '            X[2] = s->P.TPolls;\n', '            ;\n'),
    ('D', P, '    X[4] = 1;\n', '    ;\n'),
    ('D', P, '                s->P.TTmoSt = st; ', '                s->P.TTmoSt = v; '),
    ('D', P, '                s->P.TTmoSt = st; ', '                s->P.TTmoSt = 0; '),
    ('D', P, '                s->P.TTmoOp = Type;\n', '                s->P.TTmoOp = PA_RT_LCX;\n'),
    ('D', P, '                s->P.TTmoMs = s->Io.NowMs(s->Io.Ctx);\n', '                s->P.TTmoMs = 0;\n'),
    ('D', P, '                s->P.TLateOn = 1; ', '                s->P.TLateOn = 0; '),
    ('D', P, '    unsigned int i = s->P.RingN % PA_RING_N;', '    unsigned int i = s->P.RingN % 4u;'),
    ('D', P, '    unsigned int i = s->P.RingN % PA_RING_N;', '    unsigned int i = 0;'),
    ('D', P, '    s->P.RingN++;\n', '    ;\n'),
    ('D', P, '    s->P.Ring[i].Type = Type;\n', '    s->P.Ring[i].Type = 0;\n'),
    ('D', P, '    s->P.Ring[i].Ms = Ms;\n', '    s->P.Ring[i].Ms = 0;\n'),
    ('D', P, '    s->P.Ring[i].CmdSt = CmdSt;\n', '    s->P.Ring[i].CmdSt = 0;\n'),
    ('D', P, '    s->P.Ring[i].St = St;\n', '    s->P.Ring[i].St = 0;\n'),
    ('D', P, '    s->P.Ring[i].Res = Res;\n', '    s->P.Ring[i].Res = 0;\n'),
    ('D', P, '    s->P.Ring[i].Aux = Aux;\n', '    s->P.Ring[i].Aux = 0;\n'),
    ('D', P, '    s->P.Ring[i].IrqEn = IrqEn;\n', '    s->P.Ring[i].IrqEn = 0;\n'),
    ('D', P, '    if (Ok != 0) return 0;\n    if (*Latch != 0) return *Latch;', '    if (*Latch != 0) return *Latch;'),
    ('D', P, '    if (*Latch != 0) return *Latch;\n', '    if (0) return *Latch;\n'),
    ('D', P, '    return (s->P.ErrAll != 0) ? (0x80u | s->P.ErrAll) : 0xFFu;', '    return 0xFFu;'),
    ('D', P, '    if (x[4] != 0) PaRing(', '    if (0) PaRing('),
    ('D', P, '    if (st != 0) PaRing(', '    if (0) PaRing('),
    ('D', P, 'PaRing(s, Type, t0, x[0], x[1],', 'PaRing(s, Type, 0, x[0], x[1],'),
    ('D', P, 'PaRes(s, (unsigned int)r, &s->P.ErrT), x[2], x[3], x[5], x[6]);', 'PaRes(s, (unsigned int)r, &s->P.ErrT), x[2], 0, x[5], x[6]);'),
    ('D', P, 'PaRes(s, (unsigned int)r, &s->P.ErrT), x[2], x[3], x[5], x[6]);', 'PaRes(s, (unsigned int)r, &s->P.ErrT), 0, x[3], x[5], x[6]);'),
    ('D', P, '(r == 0) ? PA_RT_LCX : PA_RT_LMX', 'PA_RT_LCX'),
    ('D', P, '(On != 0) ? PA_RT_QON : PA_RT_QOFF, t0,', 'PA_RT_QON, t0,'),
    ('D', P, '(On != 0) ? PA_RT_QON : PA_RT_QOFF, t0,', '(On != 0) ? PA_RT_QON : PA_RT_QOFF, 0,'),
    ('D', P, 'PaRes(s, (unsigned int)r, &s->P.ErrQ), ack, 0, 0, 0);', 'PaRes(s, (unsigned int)r, &s->P.ErrQ), 0, 0, 0, 0);'),
    ('D', P, '    tk = s->Io.NowMs(s->Io.Ctx);\n', '    tk = 0;\n'),
    ('D', P, '*Ack = s->P.QAckMs = s->Io.NowMs(s->Io.Ctx) - tk;', '*Ack = s->P.QAckMs = 0;'),
    ('D', P, '*Ack = s->P.QAckMs = s->Io.NowMs(s->Io.Ctx) - tk;', 's->P.QAckMs = s->Io.NowMs(s->Io.Ctx) - tk;'),
    ('D', P, '    if (s->P.Live != 0) *Ack', '    if (s->P.Live == 0) *Ack'),
    ('D', P, '    v = PaQWait(s, off, 0u, PA_E_QTMO_MSG);\n', '    v = PaQWait(s, off, 0u, PA_E_QTMO_MSG);\n    (void)PaWr(s, PA_W_MSGRAM, off, 0u);\n'),
    ('D', P, '= { 1000u, 10000u, 60000u };\n    unsigned int n = s->P.TLateN', '= { 500u, 10000u, 60000u };\n    unsigned int n = s->P.TLateN'),
    ('D', P, '= { 1000u, 10000u, 60000u };\n    unsigned int n = s->P.TLateN', '= { 1000u, 5000u, 60000u };\n    unsigned int n = s->P.TLateN'),
    ('D', P, '= { 1000u, 10000u, 60000u };\n    unsigned int n = s->P.TLateN', '= { 1000u, 10000u, 30000u };\n    unsigned int n = s->P.TLateN'),
    ('D', P, '= { 1000u, 10000u, 60000u };\n    if (s->P.TLateOn == 0', '= { 1000u, 10000u, 30000u };\n    if (s->P.TLateOn == 0'),
    ('D', P, 'now - s->P.TTmoMs < due[n]) return 0;', 'now - s->P.TTmoMs < 1000u) return 0;'),
    ('D', P, 'now - s->P.TTmoMs < due[n]) return 0;', '0) return 0;'),
    ('D', P, '>= due[s->P.TLateN]) ? 1u : 0u;', '>= due[0]) ? 1u : 0u;'),
    ('D', P, '    if (s->P.TLateOn == 0 || s->P.TLateN >= PA_LATE_N || s->P.ErrAll != 0) return 0;\n    return', '    if (s->P.TLateOn == 0 || s->P.TLateN >= PA_LATE_N) return 0;\n    return'),
    ('D', P, '    s->P.TLate[n][0] = a;\n', '    s->P.TLate[n][0] = b;\n'),
    ('D', P, '    s->P.TLate[n][1] = b;\n', '    s->P.TLate[n][1] = a;\n'),
    ('D', P, '    s->P.TLate[n][2] = c;\n', '    s->P.TLate[n][2] = a;\n'),
    ('D', P, '    s->P.TLateMs[n] = now - s->P.TTmoMs;\n', '    s->P.TLateMs[n] = 0;\n'),
    ('D', P, 'PaRd(s, PA_W_TCS, PA_T_IRQ_ST, &c)) return 0;\n    s->P.TLate', 'PaRd(s, PA_W_TCS, PA_T_IRQ_EN, &c)) return 0;\n    s->P.TLate'),
    ('D', P, 'if (!PaRd(s, PA_W_TCS, PA_T_STATUS, &a) || ', 'if (!PaRd(s, PA_W_TCS, PA_T_CTRL, &a) || '),
    ('D', P, '    s->P.TLateN = n + 1u;\n', '    s->P.TLateN = n + 1u;\n    (void)PaWr(s, PA_W_TCS, PA_T_CTRL, 0u);\n'),
    ('D', P, '    s->P.TLateN = n + 1u;\n', '    s->P.TLateN = n + 1u;\n    (void)PaWr(s, PA_W_TCS, PA_T_IRQ_CLR, 1u);\n'),
    ('D', G, '    AdLate();                                                /* reads', '    if (!gAdKillNow) AdLate();                               /* reads'),
    ('D', G, '    AdLate();                                                /* reads only; before the kill branch, because that one returns */\n', '    ;\n'),
    ('D', G, 'PaLate(&gAd) != 0) AdTouch();', 'PaLate(&gAd) != 0) ;'),
    # ---- D: equivalent ones (taken out of MUT; one line of reason each) ----
    # D-eq 182: PaLate without "|| ErrAll != 0" is equivalent: under ErrAll PaRd returns 0 at once, PaLate records nothing and returns 0.
    # D-eq 194/195/196: AdLate without the outer gClean / gNoMmio is equivalent: the same checks are repeated under the lock (gClean == 0 && gNoMmio == 0 && PaLate), the outer ones only save the lock.
    # D-eq 194/195/196: equivalent only in the single-threaded host model; they guard against a race between the check and the lock -- a known limit of the model
    # D-eq 198: AdLate without "if (!PaLateDue) return" is equivalent: PaLate itself refuses when it is not due (only one lock too many).
    # ---- D: condition of the end of TCS0: IRQ / COMPL+idle+TPre COMPL=0 / TMO; TDoneBy, TComplStale, RingBy ----
    ('D', P, '            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {', '            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0) {'),
    ('D', P, '            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {', '            if ((v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {'),
    ('D', P, '            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {', '            if (s->P.TComplStale == 0 && (st & 1u) != 0) {'),
    ('D', P, '            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {', '            if (0) {'),
    ('D', P, '            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {', '            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0 && (st & 1u) == 0) {'),
    ('D', P, '                s->P.TDoneBy = X[6] = PA_DB_IRQ;', '                s->P.TDoneBy = X[6] = PA_DB_COMPL;'),
    ('D', P, '                s->P.TDoneBy = X[6] = PA_DB_COMPL;', '                s->P.TDoneBy = X[6] = PA_DB_IRQ;'),
    ('D', P, '                s->P.TDoneBy = X[6] = PA_DB_TMO;', '                s->P.TDoneBy = X[6] = PA_DB_IRQ;'),
    ('D', P, '                s->P.TDoneBy = X[6] = PA_DB_IRQ;', '                s->P.TDoneBy = PA_DB_IRQ;'),
    ('D', P, '                s->P.TDoneBy = X[6] = PA_DB_COMPL;', '                s->P.TDoneBy = PA_DB_COMPL;'),
    ('D', P, '                s->P.TDoneBy = X[6] = PA_DB_TMO;', '                s->P.TDoneBy = PA_DB_TMO;'),
    ('D', P, '    s->P.TComplStale = ((s->P.TPre[5] & PA_CMDST_COMPL) != 0) ? 1u : 0u;', '    s->P.TComplStale = 0;'),
    ('D', P, '    s->P.TComplStale = ((s->P.TPre[5] & PA_CMDST_COMPL) != 0) ? 1u : 0u;', '    s->P.TComplStale = ((s->P.TPre[5] & PA_CMDST_COMPL) == 0) ? 1u : 0u;'),
    ('D', P, '    s->P.RingBy[i] = DoneBy;\n', '    s->P.RingBy[i] = 0;\n'),
    ('D', P, 'x[2], x[3], x[5], x[6]);', 'x[2], x[3], x[5], 0);'),
    ('D', P, '                s->P.TDoneBy = X[6] = PA_DB_TMO;', '                s->P.TDoneBy = X[6] = 0;'),
    # ---- I: 3.0.0.29 -- write, RW mapping, IPCC only under #if ADSP_WR_ALLOWED (caught by nowr and the build adspoff) ----
    ('I', G, '#if ADSP_WR_ALLOWED\nstatic int AdIoWr(', '#if 1\nstatic int AdIoWr('),
    ('I', G, '#if ADSP_WR_ALLOWED\n    AdIoWr,\n#else\n    NULL, ', '#if 1\n    AdIoWr,\n#else\n    NULL, '),
    ('I', G, '#if ADSP_WR_ALLOWED\n    if (Write) prot = PAGE_READWRITE | PAGE_NOCACHE;\n#else\n    if (Write) return FALSE;\n#endif',
             '    if (Write) prot = PAGE_READWRITE | PAGE_NOCACHE;'),
    ('I', G, '#if ADSP_WR_ALLOWED\n    if (Write) {\n        pa.QuadPart = (LONGLONG)(PA_IPCC_SEND & ~0xFFFu);', '#if 1\n    if (Write) {\n        pa.QuadPart = (LONGLONG)(PA_IPCC_SEND & ~0xFFFu);'),
    ('I', G, '#if ADSP_WR_ALLOWED\n    if (Write) gAdMap[PA_W_IPCC] =', '#if 1\n    if (Write) gAdMap[PA_W_IPCC] ='),
    ('I', G, '{\n#if ADSP_WR_ALLOWED\n    ULONG z = 0, one = 1;\n\n    if (gAdLive) return TRUE;', '{\n#if 1\n    ULONG z = 0, one = 1;\n\n    if (gAdLive) return TRUE;'),
    ('I', G, '    if (b == NULL || !gAdLive) return 0; ', '    if (b == NULL) return 0; '),
    # I-eq: «#I-eq: taking out "#else if (Write) return FALSE" is equivalent in a build without the permission: AdArm has no body there, so nobody calls AdMapPages(TRUE).
    # ---- K: build keys (adspc -- only the test key, adspe -- only the service key, nokeys -- none) ----
    ('K', G, '#if (ADSP_SVC_KEY) != 0\n    if (gAdMode == 3)', '#if 1\n    if (gAdMode == 3)'),
    ('K', G, '#if (ADSP_TEST_KEY) != 0\n    if (gAdMode == 2)', '#if 1\n    if (gAdMode == 2)'),
    ('K', G, '#if ADSP_WR_ALLOWED && (ADSP_TEST_KEY) == 0 && (ADSP_SVC_KEY) == 0', '#if 0'),
    ('K', G, '#if ADSP_WR_ALLOWED && (ADSP_TEST_KEY) == 0 && (ADSP_SVC_KEY) == 0', '#if ADSP_WR_ALLOWED && (ADSP_TEST_KEY) == 0 && (ADSP_SVC_KEY) != 0'),
    ('K', G, '#define ADSP_SVC_KEY     0\n', '#define ADSP_SVC_KEY     0x0B0B0B0BUL\n'),
    ('K', G, '#define ADSP_TEST_KEY    0\n', '#define ADSP_TEST_KEY    0x0A0A0A0AUL\n'),
    # ---- R: stop and the lock gAdMx: the decision to act only under the lock ("another thread" in the model: gOnLock) ----
    ('R', G, '    if (gAdPend && gAdDryDone && AdPendDue(now)) {           /* without the lock -- only a hint whether to take the lock */\n        AdLock();                                            /* the decision is made under the lock: a stop and a fresh write are visible only here */\n        if (!gAdStop && gAdPend',
             '    if (gAdPend && gAdDryDone && !gAdStop && AdPendDue(now)) {\n        AdLock();\n        if (gAdPend'),
    ('R', G, '        if (!gAdStop && gAdPend && !gAdKillNow && AdPendDue(PepNowMs())) AdPendClear();', '        if (gAdPend && !gAdKillNow && AdPendDue(PepNowMs())) AdPendClear();'),
    ('R', G, '        if (!gAdStop && gAdPend && !gAdKillNow && AdPendDue(PepNowMs())) AdPendClear();', '        if (!gAdStop && gAdPend && !gAdKillNow && AdPendDue(now)) AdPendClear();'),
    ('R', G, '        if (!gAdStop && gAdPend && !gAdKillNow && AdPendDue(PepNowMs())) AdPendClear();', '        if (!gAdStop && gAdPend && !gAdKillNow) AdPendClear();'),
    ('R', G, '    if (!gAdStop) AdSelfTest();', '    AdSelfTest();'),
    ('R', G, '        if (!gAdStop) (VOID)AdDry();', '        (VOID)AdDry();'),
    ('R', G, '    if (gClean == 0 && gNoMmio == 0 && PaLate(&gAd) != 0) AdTouch();', '    if (gNoMmio == 0 && PaLate(&gAd) != 0) AdTouch();'),
    ('R', G, '    if (gClean == 0 && gNoMmio == 0 && PaLate(&gAd) != 0) AdTouch();', '    if (gClean == 0 && PaLate(&gAd) != 0) AdTouch();'),
    ('R', G, '    if (!gAdLive) return (BOOLEAN)(Now - gAdDryMs >= AD_CONFIRM_MS);\n', ''),
    ('R', G, '    return (BOOLEAN)(gAdWrMs != 0 && Now - gAdWrMs >= AD_PEND_WR_MS);', '    return (BOOLEAN)(Now - gAdDryMs >= AD_PEND_WR_MS);'),
    ('R', G, '    gAdStop = TRUE;\n    if (gAdLive && !gAdDropped) {', '    if (gAdLive && !gAdDropped) {'),
    # ---- C: the end of boot C -- load_state off is a must (C has no Pin / Hold), rails go to 0 ----
    ('C', G, '        r = PaLoad(&gAd, PA_CL_ADSP, 0u, gAdUpOk);           /* boot C', '        r = PA_R_OK;                                         /* boot C'),
    ('C', G, '        r = PaLoad(&gAd, PA_CL_ADSP, 0u, gAdUpOk);           /* boot C', '        r = PaLoad(&gAd, PA_CL_ADSP, 1u, gAdUpOk);           /* boot C'),
    ('C', G, '        gAdPhase = (r == PA_R_OK && gAd.P.QLoad == 2u) ? 2UL : 8UL;', '        gAdPhase = (r == PA_R_OK) ? 2UL : 8UL;'),
    ('C', G, '        gAdPhase = (r == PA_R_OK && gAd.P.QLoad == 2u) ? 2UL : 8UL;', '        gAdPhase = 4UL;'),
    ('C', G, '        r = PaDrop(&gAd, PA_CL_ADSP, PA_DR_PREAUTH);', '        r = PA_R_OK;'),
    ('C', G, '        r = PaDrop(&gAd, PA_CL_ADSP, PA_DR_PREAUTH);', '        r = PaDrop(&gAd, PA_CL_ADSP, PA_DR_HANDOVER);'),
    ('C', G, '        r = PaDrop(&gAd, PA_CL_ADSP, PA_DR_PREAUTH);', '        r = PaDrop(&gAd, PA_CL_ADSP, PA_DR_TIMEOUT);'),
    ('C', G, '        r = PaVote(&gAd, PA_CL_ADSP, PA_LVL_TOP, PA_LVL_TOP);', '        r = PaVote(&gAd, 1u, PA_LVL_TOP, PA_LVL_TOP);'),
    ('C', G, '        r = PaLoad(&gAd, PA_CL_ADSP, 1u, gAdUpOk);\n        gAdHoldMs = PepNowMs();', '        r = PaLoad(&gAd, PA_CL_ADSP, 1u, 1u);\n        gAdHoldMs = PepNowMs();'),
    # ---- V: marker before arming, taking the message back on a QMP time-out, limits of the window in AdIoWr, rest of TCS0 in dry ----
    ('V', G, '    if (!gAdPend) {\n        gAdPend = TRUE; ', '    if (0) {\n        gAdPend = TRUE; '),
    ('V', G, '    if (!gAdPend || !NT_SUCCESS(gAdPendSt)) {', '    if (0) {'),
    ('V', G, '        gAdPendSt = PepParamPut(L"Adsp_Pend", REG_DWORD, &one, sizeof(one));\n    }\n    if (!gAdPend', '        gAdPendSt = STATUS_SUCCESS;\n    }\n    if (!gAdPend'),
    ('V', G, '        gAdPendSt = PepParamPut(L"Adsp_Pend", REG_DWORD, &one, sizeof(one));\n    }\n    if (!gAdPend', '        gAdPendSt = PepParamPut(L"Adsp_Pend", REG_DWORD, &z, sizeof(z));\n    }\n    if (!gAdPend'),
    ('V', P, '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWr(s, PA_W_MSGRAM, off, 0u); ', '        ; '),
    ('V', P, '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWr(s, PA_W_MSGRAM, off, 0u); ',
             '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) { (void)PaWr(s, PA_W_MSGRAM, off, 0u); (void)PaKick(s); } '),
    ('V', P, '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWr(s, PA_W_MSGRAM, off, 0u); ',
             '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) { (void)PaWr(s, PA_W_MSGRAM, off, 0u); (void)PaWr(s, PA_W_MSGRAM, off, 0u); } '),
    ('V', P, '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWr(s, PA_W_MSGRAM, off, 0u); ',
             '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWr(s, PA_W_MSGRAM, off + 4u, 0u); '),
    ('V', P, '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWr(s, PA_W_MSGRAM, off, 0u); ',
             '        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWrV(s, &s->P.ErrAll, PA_W_MSGRAM, off, 1u, 1u); '),
    # V-eq: "without the condition ErrAll == 0 && ErrQ == QTMO_MSG" is equivalent: PaQWait returns 0 only with ErrQ = QTMO_MSG or with ErrAll (then PaWr refuses itself).
    ('V', G, '    if (Off >= span[Win] || (Off & 3u) != 0) return 0; ', '    ; '),
    ('V', G, '    if (Off >= span[Win] || (Off & 3u) != 0) return 0; ', '    if ((Off & 3u) != 0) return 0; '),
    ('V', G, '    if (Off >= span[Win] || (Off & 3u) != 0) return 0; ', '    if (Off >= span[Win]) return 0; '),
    ('V', G, '{ 0u, PA_MSGRAM_BYTES, 4u, PA_TCS_BYTES, 0u };', '{ 0u, 0x1000u, 4u, PA_TCS_BYTES, 0u };'),
    ('V', G, '{ 0u, PA_MSGRAM_BYTES, 4u, PA_TCS_BYTES, 0u };', '{ 0u, PA_MSGRAM_BYTES, 4u, 0x300u, 0u };'),
    ('V', G, '{ 0u, PA_MSGRAM_BYTES, 4u, PA_TCS_BYTES, 0u };', '{ 0u, PA_MSGRAM_BYTES, 4u, PA_TCS_BYTES, 0x1000u };'),
    ('V', G, '{ 0u, PA_MSGRAM_BYTES, 4u, PA_TCS_BYTES, 0u };', '{ PA_CMDDB_BYTES, PA_MSGRAM_BYTES, 4u, PA_TCS_BYTES, 0u };'),
    ('V', P, '        if (PaRd(s, PA_W_TCS, PA_T_ADDR, &s->P.TPreAddr)) (void)PaRd(s, PA_W_TCS, PA_T_DATA, &s->P.TPreData);', '        ;'),
    ('V', P, '        if (PaRd(s, PA_W_TCS, PA_T_ADDR, &s->P.TPreAddr)) (void)PaRd(s, PA_W_TCS, PA_T_DATA, &s->P.TPreData);',
             '        if (PaRd(s, PA_W_TCS, PA_T_DATA, &s->P.TPreAddr)) (void)PaRd(s, PA_W_TCS, PA_T_ADDR, &s->P.TPreData);'),
    ('V', P, '        if (PaRd(s, PA_W_TCS, PA_T_ADDR, &s->P.TPreAddr)) (void)PaRd(s, PA_W_TCS, PA_T_DATA, &s->P.TPreData);',
             '        if (PaRd(s, PA_W_TCS, PA_T_ADDR, &s->P.TPreAddr)) (void)PaRd(s, PA_W_TCS, PA_T_DATA, &s->P.TPreData);\n        (void)PaWr(s, PA_W_TCS, PA_T_ADDR, 0u);'),
    ('V', P, '    if (s->P.Live == 0 && s->P.RscOk != 0) {                 /* rest', '    if (s->P.Live == 0) {                 /* rest'),
    ('V', P, '    if (s->P.Live == 0 && s->P.RscOk != 0) {                 /* rest', '    if (s->P.RscOk != 0) {                 /* rest'),
    # ---- N: 3.0.0.30 -- device interface pepif (AdDeviceAdd) ----
    ('N', G, '    if (gAdMode != 3) return;\n    if (gAdDiSt', '    if (gAdDiSt'),
    ('N', G, '    if (gAdMode != 3) return;\n    if (gAdDiSt', '    if (gAdMode < 2) return;\n    if (gAdDiSt'),
    ('N', G, '    if (gAdMode != 3) return;\n    if (gAdDiSt', '    if (gAdMode == 0) return;\n    if (gAdDiSt'),
    ('N', G, '    if (gAdDiSt != PEP_NOT_TRIED) return;\n', ''),
    ('N', G, 'if (AdCanWrite() && gAdKillPar == 0 && !gAdKillNow) {', 'if (gAdKillPar == 0 && !gAdKillNow) {'),
    ('N', G, 'if (AdCanWrite() && gAdKillPar == 0 && !gAdKillNow) {', 'if (AdCanWrite() && !gAdKillNow) {'),
    ('N', G, 'if (AdCanWrite() && gAdKillPar == 0 && !gAdKillNow) {', 'if (AdCanWrite() && gAdKillPar == 0) {'),
    ('N', G, 'else gAdDiSt = WdfDeviceCreateDeviceInterface(Dev, &GUID_PIPADSP_PEPIF, NULL);',
             'else (VOID)WdfDeviceCreateDeviceInterface(Dev, &GUID_PIPADSP_PEPIF, NULL);'),
    ('N', G, '        if (AdOther()) gAdDiSt = AD_DI_OTHER;', '        if (0) gAdDiSt = AD_DI_OTHER;'),
    ('N', G, '        if (AdOther()) gAdDiSt = AD_DI_OTHER;', '        if (gRpMode != 0) gAdDiSt = AD_DI_OTHER;'),
    ('N', G, '        if (AdOther()) gAdDiSt = AD_DI_OTHER;', '        if (gEpsMode != 0) gAdDiSt = AD_DI_OTHER;'),
    ('N', G, '        if (AdOther()) gAdDiSt = AD_DI_OTHER;', '        if (AdOther()) gAdDiSt = STATUS_SUCCESS;'),
    ('N', G, '        if (AdOther()) gAdDiSt = AD_DI_OTHER;', '        if (AdOther()) gAdDiSt = PEP_NOT_TRIED;'),
    ('N', G, 'static const GUID GUID_PIPADSP_PEPIF = { 0x5ceceab2, 0xbfcb, 0x4dd7, { 0x90, 0x05, 0x4c, 0xd6, 0x1c, 0x20, 0x06, 0x93 } };',
             'static const GUID GUID_PIPADSP_PEPIF = { 0x5ceceab2, 0xbfcb, 0x4dd7, { 0x90, 0x05, 0x4c, 0xd6, 0x1c, 0x20, 0x06, 0x94 } };'),
    ('N', G, '    AdTouch();                                               /* mode 3: Adsp_*', '    /* mode 3: Adsp_*'),
    ('N', G, '    if (gAdMode == 3) PutU(Key, L"Adsp_DiSt", (ULONG)gAdDiSt);', '    PutU(Key, L"Adsp_DiSt", (ULONG)gAdDiSt);'),
    ('N', G, '#define AD_SVC_BUILD     (ADSP_WR_ALLOWED && (ADSP_SVC_KEY) != 0)', '#define AD_SVC_BUILD     (ADSP_WR_ALLOWED)'),
    ('N', G, '#define AD_SVC_BUILD     (ADSP_WR_ALLOWED && (ADSP_SVC_KEY) != 0)', '#define AD_SVC_BUILD     1'),
    ('N', G, '#define AD_SVC_BUILD     (ADSP_WR_ALLOWED && (ADSP_SVC_KEY) != 0)', '#define AD_SVC_BUILD     ((ADSP_SVC_KEY) != 0)'),
    ('N', G, '    if (gAdMode != 3) return;\n    if (gAdDiSt', '    AdTouch();\n    if (gAdMode != 3) return;\n    if (gAdDiSt'),
]


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix='adspmut-')
    base = {n: rd(n) for n in FILES}
    ok, out = build(os.path.join(root, 'base'), base, True, True)
    if not ok:
        sys.exit('BASE: ' + out)
    for x in out.split('\n'):
        print('   ', x)
    r = drvtu(os.path.join(root, 'base'))
    if r:
        sys.exit('BASE: ' + r)
    print('        nowr / drvtu: in the default build (pipapep_adsp.h alone and the whole pipapep.c) the ADSP path does not have:  ' + ', '.join(WR_TOKENS))
    print('        nowr / drvtu (3.0.0.30): the default build and build C do not have: ' + ', '.join(DI_TOKENS) + '; build E has it')
    live = 0
    grp = {}
    only = [int(x) for x in sys.argv[2].split(',')] if len(sys.argv) > 2 else None   # only these numbers (for debugging)
    for i, (g, fn, a, b) in enumerate(MUT):
        if base[fn].count(a) != 1:
            sys.exit('mutant %d: pattern found %d times: %r' % (i, base[fn].count(a), a))
        if only is not None and i not in only:
            continue
        m = dict(base)
        m[fn] = base[fn].replace(a, b)
        ok, out = build(os.path.join(root, 'm%03d' % i), m, False, g in ('K', 'N'))
        n = grp.setdefault(g, [0, 0])
        n[0] += 1
        if ok:
            live += 1
            print('LIVE mutant %d [%s] (%s): %r -> %r' % (i, g, fn, a[:70], b[:70]))
        else:
            n[1] += 1
            print('        caught %3d %s %s' % (i, g, ('did not compile:  ' if ok is None else '') + out.replace(root, '').split('\n')[0][:110]))
    print('groups:  ' + ', '.join('%s %d/%d' % (g, v[1], v[0]) for g, v in sorted(grp.items())))
    total = sum(v[0] for v in grp.values())
    print('%d mutants, %d caught, %d not caught' % (total, total - live, live))
    return 1 if live else 0


sys.exit(main())
