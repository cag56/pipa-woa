#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Збірка й запуск хост-тестів модуля «EPSS напряму» (3.0.0.27) і мутантів (NOTES.md §10.27).

python3 -I pipapep/test/epssmut.py [каталог]   # типово — тимчасовий
Код 0: базові тести пройшли і КОЖЕН мутант упіймано.
epsssim (чиста логіка, -DEPS_WR_ALLOWED=1), epssglue (pipapep_epss.h + справжні PepHwSetIdx/PepHwRestore/PepFailSafe*/
PepApplyDomain з pipapep.c + справжній pipapep_tscap.h, -DEPS_WR_ALLOWED=1), epssoff (та сама глина БЕЗ дозволу — як драйвер).
"""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
CC = ['cc', '-std=gnu99', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-variable',
      '-Wno-unused-const-variable', '-Wno-unused-local-typedefs', '-Wno-unused-parameter', '-Wno-sign-compare']
ALLOW = ['-DEPS_WR_ALLOWED=1', '-DTSC_CAP_ALLOWED=1']
FUNCS = ['PepRd', 'PepWrPerf', 'PepHwSetIdx', 'PepHwRestore', 'PepFailSafeSrc', 'PepFailSafe', 'PepDomCap', 'PepApplyDomain']
FILES = ['pepepss.h', 'pipapep_epss.h', 'peptscap.h', 'pipapep_tscap.h', 'pipapep.c']


def rd(n):
    with open(os.path.join(SRC, n), encoding='utf-8') as f:
        return f.read()


def func(src, name):
    m = re.search(r'^static \w+ %s\([^;{]*\)\n\{.*?^\}\n' % name, src, re.M | re.S)
    if not m:
        sys.exit('не знайдено ' + name)
    return m.group(0)


def build(d, s, verbose=False):
    """(True, '') — усе пройшло; (False, текст) — тест упав; (None, текст) — не зібралось."""
    t = os.path.join(d, 'test')
    os.makedirs(t, exist_ok=True)
    w = lambda p, x: open(os.path.join(d, p), 'w', encoding='utf-8').write(x)
    nar = lambda x: re.sub(r'\bL"', '"', x)
    pep = s['pipapep.c']
    w('pepepss.h', s['pepepss.h'])
    w('peptscap.h', s['peptscap.h'])
    w('test/tscap_narrow.h', nar(s['pipapep_tscap.h']))
    w('test/epss_narrow.h', nar(s['pipapep_epss.h']).replace('#include "pepepss.h"', '#include "../pepepss.h"'))
    w('test/pep_extract.h', '\n'.join(func(pep, f) for f in FUNCS))
    defs = re.findall(r'^#define (?:PM_|FS_|EPSS_|TSENS_|PEP_NO_CAP|PEP_STALE_100NS|PEP_FS_NOMMIO|PEP_NOT_TRIED)[^\n]*', pep, re.M)
    dom = re.search(r'^typedef struct _PEP_DOM \{.*?^\} PEP_DOM;\n', pep, re.M | re.S).group(0)
    w('test/pepdefs.h', '\n'.join(re.sub(r'/\*.*', '', x) for x in defs) + '\n' + dom + 'static PEP_DOM gDom[EPSS_DOMAINS];\n')
    for n in ('tscapglue.c', 'epssglue.c', 'epsssim.c', 'epssoff.c'):
        w('test/' + n, rd('test/' + n))
    outs = []
    for n in ('epsssim', 'epssglue', 'epssoff'):
        exe = os.path.join(d, n)
        r = subprocess.run(CC + ([] if n == 'epssoff' else ALLOW) + (['-Werror'] if verbose else []) +
                           ['-o', exe, os.path.join(t, n + '.c')], capture_output=True, text=True)
        if r.returncode:
            return None, n + ': ' + r.stderr[:1500]
        r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
        if r.returncode:
            fails = [x for x in r.stdout.split('\n') if x.startswith('FAIL')]
            return False, n + ': ' + (fails[0] if fails else r.stdout[-200:] + r.stderr[-200:])
        outs.append(r.stdout.strip().split('\n')[-1])
    return True, '\n'.join(outs)


# (файл, було, стало): P — pepepss.h, G — pipapep_epss.h
MUT = [
    ('P', 'if (r->Mode == 1) return 1;', 'if (r->Mode <= 1) return 1;'),
    ('P', 'r->Key == EPS_KEY) ? 2u : 1u', 'r->Key != 0) ? 2u : 1u'),
    ('P', '(r->Have & EPS_P_KEY) != 0 && r->Key == EPS_KEY', 'r->Key == EPS_KEY'),
    ('P', 'r->Idx[d] >= rows[d] || r->Idx[d] > gEpsHardMax[d]', 'r->Idx[d] > rows[d] || r->Idx[d] > gEpsHardMax[d]'),
    ('P', 'r->Idx[d] >= rows[d] || r->Idx[d] > gEpsHardMax[d]', 'r->Idx[d] >= rows[d]'),
    ('P', 'static const unsigned char gEpsHardMax[EPS_DOMS] = { 16, 11, 10 };', 'static const unsigned char gEpsHardMax[EPS_DOMS] = { 16, 11, 20 };'),
    ('P', '    if (mode != 2) return EPS_W_LOG;\n', ''),
    ('P', '    if (latch != 0) return latch;\n', ''),
    ('P', '    if (fs != 0) return EPS_W_FS;\n', ''),
    ('P', '    if (e2 != 0) return EPS_W_E2;\n', ''),
    ('P', '    if (hwOk == 0) return EPS_W_HW;\n', ''),
    ('P', '    if (early != 0) return EPS_W_WAIT;\n', ''),
    ('P', '    if (tsOk == 0) return EPS_W_TS;\n', ''),
    ('P', '    if (kill != 0) return EPS_W_KILL;\n', ''),
    ('P', 'return (live < cur) ? live : cur;', 'return live;'),
    ('P', '    if (maxIdx < t) t = maxIdx;\n', ''),
    ('P', '    if (gEpsHardMax[d] < t) t = gEpsHardMax[d];\n', ''),
    ('P', '    if (tscCap < t) t = tscCap;\n', ''),
    ('P', '    if (rows - 1 < t) t = rows - 1;\n', ''),
    ('P', 'if (tAll != TSC_NONE && tAll >= hot) return 1;', 'if (tAll != TSC_NONE && tAll > hot) return 1;'),
    ('P', 'if (t[d] != TSC_NONE && t[d] >= hot) return 1;', 'if (d == 0 && t[d] != TSC_NONE && t[d] >= hot) return 1;'),
    ('P', 'if (t < 750) return 2;', 'if (t <= 750) return 2;'),
    ('P', '(req < rows && srcReq != 0 && l < lReq)', '(req < rows && l < lReq)'),
    ('P', '(ours == 0 && e2on == 0 && perf != safe)', '(e2on == 0 && perf != safe)'),
    ('P', 'static const unsigned char gEpsIdxDef[EPS_DOMS] = { 13, 9, 8 };', 'static const unsigned char gEpsIdxDef[EPS_DOMS] = { 13, 9, 9 };'),
    ('G', '#define EPS_WAIT_MS      120000UL', '#define EPS_WAIT_MS      110000UL'),
    ('G', 'if (gEpsPendPrev != 0) EpsKillWrite();', ';'),
    ('G', 'e2 = (gE2Req || gE2On != 0 || (gModeEff & PM_E2) != 0) ? 1UL : 0UL;', 'e2 = (gE2On != 0) ? 1UL : 0UL;'),
    ('G', 'if (D->Ro == NULL || !D->Enabled || !D->LutOk || !D->LutMatch || D->Rows == 0) return 0;', 'if (D->Ro == NULL || !D->Enabled || !D->LutOk || D->Rows == 0) return 0;'),
    # той самий рядок у EpsHwOk — еквівалентний (EpsHwOk кличуть лише з hw = R1+R2), тому мутуємо hw самого тіку
    ('G', 'BOOLEAN hw = ((gModeEff & (PM_R1 | PM_R2)) == (PM_R1 | PM_R2));\n    LONG64', 'BOOLEAN hw = ((gModeEff & PM_R1) != 0);\n    LONG64'),
    ('G', '(gTsBadRun == 0 && gTs[0] != NULL && now - gThermOkTime <= PEP_STALE_100NS)', '(gTs[0] != NULL)'),
    ('G', 'if (gEpsWrMask != 0 && gTsBadRun >= TSENS_BAD_RUN) EpsAbort(EPS_W_TSBAD);', ';'),
    ('G', '        if (gEpsWrMask != 0) EpsAbort(EPS_W_HOT);', '        if (0) EpsAbort(EPS_W_HOT);'),
    ('G', '        else if (gEpsMode == 2 && e2 == 0 && gEpsLatch == 0) gEpsLatch = EPS_W_HOT;', '        else if (0) gEpsLatch = EPS_W_HOT;'),
    ('G', 'if (EpsVerify() != 0 && gEpsWrMask != 0) {', 'if (0) {'),
    ('G', 'v = (D->Perf == gEpsWr[d]) ? TSC_RB_OK : TSC_RB_BAD;', 'v = TSC_RB_OK;'),
    ('G', '    PepFailSafe(FS_EPSS);\n', ''),
    ('G', '    EpsKillWrite();\n    EpsRingAdd(Latch | 0x80UL);', '    EpsRingAdd(Latch | 0x80UL);'),
    ('G', '            EpsRestore(why);', '            ;'),
    ('G', '                PepHwRestore(d);\n                gEpsRbkPend |= 1UL << d;', '                gEpsRbkPend |= 1UL << d;'),
    ('G', 'if (why == EPS_W_ON && need != 0 && !gEpsPend) {', 'if (0) {'),
    # «PendDirty = TRUE після успіху» — еквівалентний (Dirty діє лише при !gEpsPend); замість нього — без Dirty при невдачі
    ('G', '                gEpsPendFail++;\n                gEpsPendDirty = TRUE;', '                gEpsPendFail++;'),
    ('G', '            } else {\n                gEpsPendFail++;\n                gEpsPendDirty = TRUE;\n            }', '            } else {\n                gEpsPendFail++;\n                gEpsPendDirty = TRUE;\n                why = EPS_W_ON;\n            }'),
    ('G', 'if (gEpsPend && !gEpsPendClr && PepNowMs() - gEpsPendMs >= EPS_PEND_MS) EpsPendClear();', ';'),
    ('G', 'if (((ULONG)gFailSafe & ~EPS_FS_POWER) != 0) return;', ';'),
    ('G', '    InterlockedExchange(&gEpsShut, 1);\n    EpsPendClear();', '    EpsPendClear();'),
    ('G', 'if (why == EPS_W_ON && need != 0 && InterlockedCompareExchange(&gEpsShut, 0, 0) != 0) why = EPS_W_SHUT;', ';'),
    ('G', '        if (InterlockedCompareExchange(&gEpsShut, 0, 0) != 0) {\n            why = EPS_W_SHUT;\n        } else if', '        if (0) {\n            why = EPS_W_SHUT;\n        } else if'),
    ('G', 'if (!EpsMapRw()) {', 'if (!EpsMapRw() && 0) {'),
    ('G', '            InterlockedOr(&gWroteMask, 1L << d);                    /* ДО запису', '            /* ДО запису'),
    ('G', '    if (gEpsMode != 0 && (gTick % EPS_POLL_TICKS) == 0) EpsPollMode();\n    if (gFailSafe', '    if (gFailSafe'),
    ('G', 'm = EpsModeDown(gEpsMode, EpsMode(&r));', 'm = EpsMode(&r);'),
    ('G', 'gEpsCap[d] = TscDomCap(&gTscCfg, &gEpsDom[d], d, D->Safe[0], D->Rows);', 'gEpsCap[d] = PEP_NO_CAP;'),
    ('G', '(VOID)TscDomStep(&gTscCfg, &gEpsDom[d], t, gEpsSmp.Bad[d]);', '(VOID)TscDomStep(&gTscCfg, &gEpsDom[d], t, 0);'),
    ('G', 'if (gEpsCfg.Mode == 0 && gEpsKill == 0 && gEpsPendPrev == 0) return;', 'if (0) return;'),
    ('G', 'if (gEpsMode == 0 && gEpsWhy == EPS_W_OFF && gEpsWrMask == 0 && gEpsRbkPend == 0 &&', 'if (gEpsWhy == EPS_W_OFF && gEpsWrMask == 0 && gEpsRbkPend == 0 && gEpsMode < 2 &&'),
    # «t >= Rows» у EpsWrite — запасна перевірка (EpsTarget уже < Rows), мутант еквівалентний; замість нього:
    ('G', '            gEpsWr[d] = t;\n            gEpsWrMask |= 1UL << d;', '            gEpsWrMask |= 1UL << d;'),
    ('G', 'gEpsLmhS[d][b]++;', ';'),
    ('G', 'gEpsForN[d]++;', ';'),
    ('G', 'if (D->Perf == D->Safe[0]) {', 'if (1) {'),
    ('G', 'if (why == EPS_W_ON && gRpMode != 0) why = EPS_W_ONE;', ';'),
]


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix='epssmut-')
    base = {n: rd(n) for n in FILES}
    ok, out = build(os.path.join(root, 'base'), base, True)
    if not ok:
        sys.exit('БАЗА: ' + out)
    for x in out.split('\n'):
        print('   ', x)
    live = 0
    key = {'P': 'pepepss.h', 'G': 'pipapep_epss.h'}
    for i, (f, a, b) in enumerate(MUT):
        fn = key[f]
        if base[fn].count(a) != 1:
            sys.exit('мутант %d: шаблон знайдено %d разів: %r' % (i, base[fn].count(a), a))
        m = dict(base)
        m[fn] = base[fn].replace(a, b)
        ok, out = build(os.path.join(root, 'm%02d' % i), m)
        if ok:
            live += 1
            print('ЖИВИЙ мутант %d (%s): %r -> %r' % (i, fn, a[:60], b[:60]))
        else:
            print('    упіймано %2d %s %s' % (i, f, ('не зібрався: ' if ok is None else '') + out.replace(root, '').split('\n')[0][:100]))
    print('%d мутантів, %d упіймано, %d не впіймано' % (len(MUT), len(MUT) - live, live))
    return 1 if live else 0


sys.exit(main())
