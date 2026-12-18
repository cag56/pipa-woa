#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Збірка й запуск хост-тестів «TSENS-капу» і мутантів (NOTES.md §10.26).

python3 -I pipapep/test/tscapmut.py [каталог]   # типово — тимчасовий
Код 0: базові тести пройшли і КОЖЕН мутант упіймано.
"""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
CC = ['cc', '-std=gnu99', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-variable',
      '-Wno-unused-const-variable', '-Wno-unused-local-typedefs']
CAP = ['-DTSC_CAP_ALLOWED=1']              # режим 2 — лише тут; tscapoff збирається без нього, як драйвер
FUNCS = ['PepRd', 'PepWrPerf', 'PepHwSetIdx', 'PepHwRestore', 'PepFailSafeSrc', 'PepFailSafe', 'PepDomCap', 'PepApplyDomain']


def rd(n):
    with open(os.path.join(SRC, n), encoding='utf-8') as f:
        return f.read()


def func(src, name):
    m = re.search(r'^static \w+ %s\([^;{]*\)\n\{.*?^\}\n' % name, src, re.M | re.S)
    if not m:
        sys.exit('не знайдено ' + name)
    return m.group(0)


def build(d, pure, glue, pep):
    """Розкласти файли як у репо: d/peptscap.h, d/test/*. Повертає (ok, вивід)."""
    t = os.path.join(d, 'test')
    os.makedirs(t, exist_ok=True)
    w = lambda p, s: open(os.path.join(d, p), 'w', encoding='utf-8').write(s)
    w('peptscap.h', pure)
    w('test/tscap_narrow.h', re.sub(r'\bL"', '"', glue))
    w('test/pep_extract.h', '\n'.join(func(pep, f) for f in FUNCS))
    defs = re.findall(r'^#define (?:PM_|FS_|EPSS_|TSENS_|PEP_NO_CAP|PEP_STALE_100NS|PEP_FS_NOMMIO|PEP_NOT_TRIED)[^\n]*', pep, re.M)
    dom = re.search(r'^typedef struct _PEP_DOM \{.*?^\} PEP_DOM;\n', pep, re.M | re.S).group(0)
    w('test/pepdefs.h', '\n'.join(re.sub(r'/\*.*', '', x) for x in defs) + '\n' + dom + 'static PEP_DOM gDom[EPSS_DOMAINS];\n')
    for n in ('tscapsim', 'tscapglue', 'tscapoff'):
        w('test/%s.c' % n, rd('test/%s.c' % n))
        r = subprocess.run(CC + ([] if n == 'tscapoff' else CAP) + (['-Werror'] if build.verbose else []) + ['-o', os.path.join(d, n), os.path.join(t, n + '.c')], capture_output=True, text=True)
        if r.returncode:
            return None, r.stderr[:1500]
        r = subprocess.run([os.path.join(d, n)], capture_output=True, text=True, timeout=60)
        if r.returncode:
            return False, n + ': ' + r.stdout.split('\n')[0]
        out = r.stdout.strip().split('\n')[-1]
        print('   ', n, out) if build.verbose else None
    return True, ''


# (файл, було, стало): P — peptscap.h, G — pipapep_tscap.h, C — pipapep.c
MUT = [
    ('P', 't >= c->T2) ? 2u', 't > c->T2) ? 2u'),
    ('P', '(t >= c->T1) ? 1u', '(t > c->T1) ? 1u'),
    ('P', 'if (want > s->Lvl) {', 'if (want != s->Lvl) {'),
    ('P', 't <= thr - c->Hyst', 't < thr - c->Hyst'),
    ('P', 't <= thr - c->Hyst', 't <= thr'),
    ('P', '(s->Lvl == 2) ? c->T2 : c->T1;', 'c->T1;'),
    ('P', '++s->CoolRun >= c->MinS', '++s->CoolRun > c->MinS'),
    ('P', '                    s->Lvl--;', '                    s->Lvl = 0;'),
    ('P', '            } else {\n                s->CoolRun = 0;', '            } else {\n                ;'),
    ('P', '        s->GoodRun = 0;\n        s->CoolRun = 0;\n        if (s->BadRun <', '        s->GoodRun = 0;\n        if (s->BadRun <'),
    ('P', '        s->GoodRun = 0;\n        s->CoolRun = 0;\n        if (s->BadRun <', '        s->CoolRun = 0;\n        if (s->BadRun <'),
    ('P', 's->BadRun >= c->BadRun', 's->BadRun > c->BadRun'),
    ('P', '        s->BadRun = 0;\n        if (s->Fault', '        if (s->Fault'),
    ('P', '                s->Lvl = 2;                                        /* вихід', '                s->Lvl = 0; /* вихід'),
    ('P', 'if (safe < cap) cap = safe;', 'cap = safe;'),
    ('P', 'if (safe >= rows) safe = 0;', ';'),
    ('P', 'if (bad != 0 || t == TSC_NONE) {', 'if (t == TSC_NONE) {'),
    ('P', 'if ((raw & TSC_ST_VALID) == 0) return TSC_NONE;', ''),
    ('P', 'if ((t & 0x800) != 0) t -= 0x1000;', ''),
    ('P', 't < TSC_T_MIN || t > TSC_T_MAX', 't < TSC_T_MIN'),
    ('P', 'if (s[n].Same >= c->StuckS && s[n].Hi - s[n].Lo >= c->StuckD) {', 'if (s[n].Same >= c->StuckS) {'),
    ('P', 'if (s[n].Same >= c->StuckS && s[n].Hi - s[n].Lo >= c->StuckD) {', 'if (0) {'),
    ('P', 'if (seen != 0 && minSame >= c->StuckS) {', 'if (0) {'),
    ('P', '2, 1, 1, 1, 2, 0xFF };', '1, 1, 1, 1, 2, 0xFF };'),
    ('P', 'r->Key == TSC_KEY) ? 2u : 1u', 'r->Key != 0) ? 2u : 1u'),
    ('P', 'if (r->Mode == 1) return 1;', 'if (r->Mode != 0 && r->Mode != 2) return 1;'),
    ('P', 'r->T1, 600, 900, 750', 'r->T1, 500, 900, 750'),
    ('P', 'r->T2, 600, 900, 800', 'r->T2, 600, 950, 800'),
    ('P', 'if (c->T2 < c->T1 + 20) {', 'if (0) {'),
    ('P', 'r->Idx1[d] >= rows[d]', 'r->Idx1[d] > rows[d]'),
    ('P', 'if (c->Idx2[d] > c->Idx1[d]) {', 'if (0) {'),
    ('P', 'if (e2on == 0) return TSC_W_E2;', ''),
    ('P', 'if (kill != 0) return TSC_W_KILL;', ''),
    ('P', 'if (fs != 0) return TSC_W_FS;', ''),
    ('P', 'if (tryPend != 0) return TSC_W_TRY;', ''),
    ('P', '(live < cur) ? live : cur', 'live'),
    ('P', 'busy != 0 || before < 0 || before != after', 'before < 0 || before != after'),
    ('P', 'busy != 0 || before < 0 || before != after', 'busy != 0 || before < 0'),
    ('P', 'if (v == TSC_RB_OK) *run = 0;', 'if (v != TSC_RB_BAD) *run = 0;'),
    ('P', '*run >= TSC_RB_RUN', '*run > TSC_RB_RUN'),
    ('G', '(why == TSC_W_ON) ? gTscCap[d] : PEP_NO_CAP', 'gTscCap[d]'),
    ('G', 'if (why == TSC_W_ON && any != 0 && !gTscPend) {', 'if (0) {'),
    ('G', 'if (gTscPendFail < TSC_PEND_TRIES) {', 'if (1) {'),
    ('G', 'if (gTscPendPrev != 0) TscKillWrite();', ''),
    ('G', 'if (NT_SUCCESS(gTscKillSt) && NT_SUCCESS(st)) (VOID)', '(VOID)'),
    ('G', 'if (((ULONG)gFailSafe & ~TSC_FS_POWER) != 0) return;', ''),
    ('G', 'if (((ULONG)gFailSafe & ~TSC_FS_POWER) != 0) return;', 'if (gFailSafe != 0) return;'),
    ('G', '((!gTscPend && !gTscPendDirty) || gTscPendClr || gTscKillNow != 0)) return;', '1) return;'),
    ('G', 'why = TSC_W_PEND;\n', 'why = TSC_W_PEND;\n        for (d = 0; d < EPSS_DOMAINS; d++) TscPublish(d, gTscCap[d]);\n'),  # M1
    ('G', '#define TSC_PEND_MS      120000UL', '#define TSC_PEND_MS      60000UL'),  # M2
    ('G', '#define TSC_PEND_MS      120000UL', '#define TSC_PEND_MS      121000UL'),
    ('G', 'gTscPendFail++;\n                gTscPendDirty = TRUE; ', 'gTscPendFail++; '),
    ('G', 'if (gTscPendDirty && !gTscPend && (gTscPendUndoN', 'if (0 && (gTscPendUndoN'),
    ('G', '((!gTscPend && !gTscPendDirty) || gTscPendClr', '(!gTscPend || gTscPendClr'),
    ('G', 'if (NT_SUCCESS(gTscPendClrSt)) gTscPendDirty = FALSE;', 'gTscPendDirty = FALSE;'),
    ('G', ' && gTsCapIdx[d] != (LONG)PEP_NO_CAP) {\n            PepFailSafe', ') {\n            PepFailSafe'),
    ('G', 'PepFailSafe(FS_TSCAP); ', ''),
    ('G', '            TscKillWrite();\n            return;', '            return;'),
    ('G', 'n = D->PerCore ? gDomCpus[Dom] : 1UL', 'n = 1UL'),
    ('G', 'gTscRbkPend |= 1UL << Dom;', ''),
    ('G', 'm = TscModeDown(gTscMode, TscMode(&r));', 'm = gTscMode;'),
    ('G', 'if (InterlockedCompareExchange(&gTscShut, 0, 0) != 0) {\n            why', 'if (0) {\n            why'),
    ('G', 'if (InterlockedCompareExchange(&gTscShut, 0, 0) != 0) {   /* вимкнення', 'if (0) {   /* вимкнення'),
    ('G', '    InterlockedExchange(&gTscShut, 1);\n', ''),
    ('G', '    InterlockedExchange(&gTscShut, 1);\n    TscPendClear();', '    TscPendClear();\n    InterlockedExchange(&gTscShut, 1);'),
    ('G', '                    gTscPendDirty = TRUE;  ', '                  '),
    ('G', 'if (gTscCfg.Mode == 0 && gTscKill == 0 && gTscPendPrev == 0) return;', ''),
    ('P', '#define TSC_CAP_ALLOWED 0', '#define TSC_CAP_ALLOWED 1'),
    ('P', '#else\n    if (r->Mode == 2) return 1;', '#else\n    if (r->Mode == 2) return 2;'),
    ('G', 'if (gTscMode == 0 && gTscWhy == TSC_W_OFF && ((!gTscPend && !gTscPendDirty) || gTscPendClr || gTscKillNow != 0)) return;',
     'if (gTscMode == 0) return;'),
    ('C', 'if (sc >= 0 && (ULONG)sc < cap) cap = (ULONG)sc;', ''),
    ('C', 'if (sc >= 0 && (ULONG)sc < cap) cap = (ULONG)sc;', 'if (sc != PEP_NO_CAP) cap = (ULONG)sc;'),
]


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix='tscap-')
    base = {'P': rd('peptscap.h'), 'G': rd('pipapep_tscap.h'), 'C': rd('pipapep.c')}
    build.verbose = True
    ok, msg = build(os.path.join(root, 'base'), base['P'], base['G'], base['C'])
    if not ok:
        sys.exit('БАЗА: ' + msg)
    build.verbose = False
    live = 0
    for i, (f, a, b) in enumerate(MUT):
        if base[f].count(a) != 1:
            sys.exit('мутант %d: шаблон знайдено %d разів: %r' % (i, base[f].count(a), a))
        m = dict(base)
        m[f] = base[f].replace(a, b)
        ok, msg = build(os.path.join(root, 'm%02d' % i), m['P'], m['G'], m['C'])
        if ok is not False:
            live += 1
            print('%s мутант %d (%s): %r -> %r %s' % ('ЖИВИЙ' if ok else 'НЕ ЗІБРАВСЯ', i, f, a, b, msg))
    print('%d мутантів, %d упіймано, %d не впіймано' % (len(MUT), len(MUT) - live, live))
    return 1 if live else 0


sys.exit(main())
