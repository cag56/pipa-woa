#!/usr/bin/env -S python3 -I
# -*- coding: utf-8 -*-
"""Shared log analysis for the D2-a, D2-b and .27 A boots (k-script kits of those sessions) after a read-only collection.
Reads its input only, stdlib only. Evtx, Txt, Scrub, rd, put come from boot6-analyse.py (the same parser, not a copy).
Inputs in the collection DIR: k/ (C:\\pipa\\TAG\\out), sp/ (C:\\pipa\\sp\\out), a0/ (C:\\pipa\\a0, D2-a only), db/ (C:\\pipa\\db\\out, .27 A only),
System.evtx, dumps-ls.txt. Output: <boot>-report.md and .json. Exit code: 0 PASS, 1 FAIL, 2 INCOMPLETE, 3 run error.
Criteria: the README of each boot kit and the D2 boot plan. Raw log lines never go into the report, only numbers, states and known words.
"""
import sys, os, re, json, glob, argparse, importlib.util
sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
_s = importlib.util.spec_from_file_location('boot6an', os.path.join(HERE, 'boot6-analyse.py')); B6 = importlib.util.module_from_spec(_s); _s.loader.exec_module(B6)
PASS, FAIL, INC = B6.PASS, B6.FAIL, B6.INC
INFO = 'INFO'
BUILD = {'0x30016': '22', '0x30019': '25', '0x3001a': '26', '0x3001b': '27'}
NONET = {'7a', '7b'}          # D2 has no network: these health checks always FAIL
CRASH = ((41, 'Kernel-Power'), (1001, 'BugCheck'), (1001, 'SystemErrorReporting'), (6008, 'EventLog'))


def kv(path):
    """KEY=VALUE file (k-script states, summary)"""
    d = {}
    for l in B6.Txt(path).lines:
        if '=' in l: k, v = l.split('=', 1); d[k.strip()] = v.strip()
    return d


def regtxt(path):
    """reg query output: name -> value (third word)"""
    d = {}
    for l in B6.Txt(path).lines:
        m = re.match(r'\s+(\S+)\s+(REG_\w+)\s+(\S+)', l)
        if m: d[m[1]] = m[3].lower()
    return d


class An:
    def __init__(s, root, boot):
        s.root = root; s.boot = boot; s.crit = []; s.facts = []; s.missing = []; s.scrub = B6.Scrub()
        s.k = os.path.join(root, 'k'); s.sp = os.path.join(root, 'sp')

    def C(s, i, title, st, why, ev=(), src=''): s.crit.append(dict(id=i, title=title, status=st, why=why, evidence=list(ev)[:12], source=src))
    def F(s, title, text): s.facts.append(dict(title=title, text=text))
    def p(s, *c): return os.path.join(s.root, *c)
    def ex(s, *c): return os.path.isfile(s.p(*c))

    # ---------- k-scripts
    def state(s, name):
        f = s.p('k', name)
        return kv(f) if os.path.isfile(f) else {}

    def results(s):
        """RESULT kN PASS|FAIL from the k logs, BootId of every run"""
        r = []
        for f in sorted(glob.glob(s.p('k', 'k*-*.log'))):
            t = B6.Txt(f); bid = None
            for i, l in enumerate(t.lines, 1):
                m = re.search(r'---- \w+ (k\d) start, BootId (0x[0-9a-fA-F]+) ----', l)
                if m: bid = m[2].lower()
                m = re.search(r'RESULT (k\d) (PASS|FAIL)', l)
                if m: r.append(dict(k=m[1], res=m[2], bid=bid, src='%s:%d' % (os.path.basename(f), i)))
            if t.nul or t.cut: s.F('log ' + os.path.basename(f), t.flag())
        return r

    def last(s, res, k):
        x = [e for e in res if e['k'] == k]
        return x[-1] if x else None

    def kstep(s, i, title, res, k, need=True):
        """criterion "kN PASS": the state file and the RESULT line must agree"""
        st = s.state(k + '.st'); e = s.last(res, k)
        if not st and not e:
            if need: s.C(i, title, INC, '%s did not run or its log was not collected' % k, src='k/%s.st' % k); s.missing.append(k)
            return None
        ev = ['%s.st STATE=%s BOOTID=%s' % (k, st.get('STATE'), st.get('BOOTID'))] + (['%s %s' % (e['src'], e['res'])] if e else [])
        if st.get('STATE') == 'PASS' and (not e or e['res'] == 'PASS'): s.C(i, title, PASS, 'the k-script itself reported PASS', ev, 'k/'); return st
        if st.get('STATE') == 'FAIL' or (e and e['res'] == 'FAIL'): s.C(i, title, FAIL, 'the k-script reported FAIL (RESULT line in the log)', ev, 'k/'); return st
        s.C(i, title, INC, 'state %s is neither PASS nor FAIL' % st.get('STATE'), ev, 'k/'); return st

    def values(s, i, title, fn, want):
        """want: name -> value, or (value, None) = that value or absent"""
        f = s.p('k', fn)
        if not os.path.isfile(f): s.C(i, title, INC, 'missing ' + fn, src='k/' + fn); s.missing.append(fn); return
        d = regtxt(f); bad = []; ev = []
        for n, w in want.items():
            v = d.get(n); ok = (v in w) if isinstance(w, tuple) else (v == w)
            ev.append('%s=%s' % (n, v or 'absent'))
            if not ok: bad.append('%s=%s (expected %s)' % (n, v or 'absent', '/'.join(x or 'absent' for x in w) if isinstance(w, tuple) else w))
        s.C(i, title, FAIL if bad else PASS, '; '.join(bad) or 'all values as expected', ev, 'k/' + fn)

    def health(s, i, title, steps, ver):
        base = s.p('da-base.txt') if os.path.isfile(s.p('da-base.txt')) else s.p('k', 'hc-base.txt')
        bset = set(B6.Txt(base).lines) if os.path.isfile(base) else None
        if bset is None: s.F('D2-a health baseline', 'absent; expected FAIL only 7a 7b')
        bad = []; ev = []; seen = 0
        for k in steps:
            f = s.p('k', 'health-%s.txt' % k)
            if not os.path.isfile(f): continue
            seen += 1; L = B6.Txt(f).lines
            l9 = [l for l in L if '9a pipapep Pep_Build' in l]
            if not l9 or not l9[0].startswith('[OK') or ('= 3.0.0.%s' % ver) not in l9[0]: bad.append('%s: 9a not OK for build .%s' % (k, ver))
            ids = {l.split(']', 1)[1].split()[0] for l in L if l.startswith('[FAIL') and ']' in l and l.split(']', 1)[1].split()}
            new = sorted(ids - NONET - (bset or set()))
            ev.append('%s FAIL: %s' % (k, ' '.join(sorted(ids)) or '-'))
            if new: bad.append('%s: new FAIL %s' % (k, ' '.join(new)))
        if not seen: s.C(i, title, INC, 'no health files %s' % '/'.join(steps), src='k/health-*.txt'); s.missing.append('health'); return
        s.C(i, title, FAIL if bad else PASS, '; '.join(bad) or 'same as D2-a (build .22), no network 7a/7b', ev, 'k/health-*.txt')

    # ---------- crashes: evtx by record number, dumps by name
    def evtx(s, f):
        try: return B6.Evtx(f, s.scrub) if os.path.isfile(f) else None
        except OSError: return None

    def crashes(s, i, title):
        """baseline: sys-k1.evtx (k1 of this boot, before any change); end: System.evtx from the collection (or sys-k9.evtx). New records = session time, both parts for .27 A"""
        a = s.evtx(s.p('k', 'sys-k1.evtx')); b = s.evtx(s.p('System.evtx')) or s.evtx(s.p('k', 'sys-k9.evtx'))
        if not a or not b: s.C(i, title, INC, 'missing k/sys-k1.evtx or System.evtx', src='k/, System.evtx'); s.missing.append('evtx'); return
        lo = max((e['rec'] for e in a.ev), default=0); bad = []
        new = [e for e in b.ev if e['rec'] > lo]
        w = [e for e in new if 'WHEA' in e['prov']]; c = [e for e in new if any(e['id'] == n and p in e['prov'] for n, p in CRASH)]
        ev = ['records before k1: %d' % lo, '%s: new %d, WHEA %d, 41/1001/6008 %d' % (b.name, len(new), len(w), len(c))]
        if w: bad.append('WHEA %d' % len(w))
        if c: bad.append('crash %s' % ','.join(str(e['id']) for e in c[:4]))
        for x in (a, b):
            if x.damaged: s.F('evtx ' + x.name, '; '.join(x.damaged))
        d0 = s.p('k', 'dumps-k1.txt'); dl = s.p('dumps-ls.txt')
        if os.path.isfile(d0) and os.path.isfile(dl):
            n0 = {re.split(r'[\\/]', l)[-1].strip().lower() for l in B6.Txt(d0).lines if l.strip()}
            n1 = {l.split()[-1].lower() for l in B6.Txt(dl).lines if re.search(r'(?i)\.dmp\s*$', l)}
            nd = sorted(n1 - n0); ev.append('dumps before %d, after %d' % (len(n0), len(n1)))
            if nd: bad.append('new dumps %d' % len(nd))
        else: s.F('dumps', 'missing k/dumps-k1.txt or dumps-ls.txt: comparison skipped')
        for f in glob.glob(s.p('k', 'k*-*.log')):
            if any(re.search(r'a new (WHEA event|dump file)', l) for l in B6.Txt(f).lines): bad.append('the k-script saw a new WHEA event or dump'); break
        s.C(i, title, FAIL if bad else PASS, '; '.join(sorted(set(bad))) or 'no new WHEA, 41, 1001, 6008 or dumps', ev, 'k/sys-k1.evtx, System.evtx, dumps-ls.txt')

    def clean(s, i, title, nboots=1):
        sm = sorted(glob.glob(s.p('k', 'summary*.txt')))
        k9 = [f for f in glob.glob(s.p('k', 'k9-*.log')) if any('shutdown /s /t 0' in l for l in B6.Txt(f).lines)]
        sysv = s.evtx(s.p('System.evtx')); ends = [s.evtx(s.p('k', 'sys-k9.evtx'))]
        ev = ['summary: %d, k9 up to shutdown: %d' % (len(sm), len(k9))]
        if len(sm) < nboots or len(k9) < nboots: s.C(i, title, INC if not sm else FAIL, 'k9 reached shutdown %d time(s), %d required' % (len(k9), nboots), ev, 'k/summary*.txt'); return
        if not sysv: s.C(i, title, INC, 'no System.evtx after the shutdown', ev, 'System.evtx'); s.missing.append('System.evtx'); return
        hi = max((e['rec'] for x in ends if x for e in x.ev), default=0)
        after = [e for e in sysv.ev if e['rec'] > hi]
        sd = [e for e in after if e['id'] in (1074, 6006)]
        ev.append('after the last k9: records %d, 1074/6006: %d' % (len(after), len(sd)))
        s.C(i, title, PASS if sd else FAIL, 'clean shutdown present (1074/6006)' if sd else 'no 1074/6006 after k9: shutdown not proven', ev, 'System.evtx')

    def wifi(s, i):
        q = []
        for f in sorted(glob.glob(s.p('k', 'k9-*.log'))):
            for l in B6.Txt(f).lines:
                m = re.search(r'Start of qcwlan: sc qc (\S*), registry (\S*)', l)
                if m: q.append((m[1], m[2]))
        if not q: s.C(i, 'Wi-Fi disabled (Start=4)', INC, 'no "Start of qcwlan" line in k9', src='k/k9-*.log'); return
        ok = all(a == '4' and b.lower() == '0x4' for a, b in q)
        s.C(i, 'Wi-Fi disabled (Start=4)', PASS if ok else FAIL, 'Start=4 in every k9' if ok else 'Start is not 4: %s' % q, ['%s/%s' % x for x in q], 'k/k9-*.log')

    def splog(s, name):
        fs = sorted(glob.glob(s.p('sp', name + '-*.log')))
        return fs[-1] if fs else None

    def install(s, i, ver, need):
        st = s.state('install.st'); f = s.splog('install-%s' % ver)
        if not st:
            if need: s.C(i, 'install-%s' % ver, INC, 'no install.st: the install k-script did not run', src='k/install.st'); s.missing.append('install')
            else: s.C(i, 'install-%s' % ver, INFO, 'not run in this boot (variant: install-25 at the end of D2-a2)', src='k/install.st')
            return
        ev = ['install.st %s BOOTID=%s' % (st.get('STATE'), st.get('BOOTID'))]; okl = False; pc = None
        if f:
            L = B6.Txt(f).lines
            okl = any(('OK: 3.0.0.%s is installed' % ver) in l for l in L)
            pc = [re.search(r'pnputil exit code (\d+)', l)[1] for l in L if re.search(r'pnputil exit code (\d+)', l)]
            ev.append('%s: OK line %s, pnputil codes %s' % (os.path.basename(f), 'present' if okl else 'absent', ','.join(pc) or '-'))
            if any(re.search(r'\bBAD:', l) for l in L): ev.append('BAD line present')
        rb = s.splog('rollback-22')
        if rb: s.F('rollback-22', 'log %s present: the rollback was run' % os.path.basename(rb))
        if st.get('STATE') == 'RC0' and okl and pc and pc[-1] in ('0', '3010'): s.C(i, 'install-%s' % ver, PASS, 'code 0, the sp log proves the install', ev, 'k/install.st, sp/'); return
        if st.get('STATE') == 'RC0' and not f: s.C(i, 'install-%s' % ver, INC, 'code 0, but the sp log was not collected', ev, 'sp/'); s.missing.append('sp-log'); return
        s.C(i, 'install-%s' % ver, FAIL, 'state %s; no proof of the install' % st.get('STATE'), ev, 'k/install.st, sp/')

    def a0(s, i):
        st = s.state('a0.st'); fs = [s.p('k', 'a0-%d.txt' % n) for n in (1, 2, 3)]
        if not st: s.C(i, 'A0 (3 cable states)', INC, 'k2 did not run', src='k/a0.st'); return
        ev = ['a0.st %s' % st.get('STATE')]; bad = []; plug = []
        for n, f in enumerate(fs, 1):
            if not os.path.isfile(f): bad.append('state %d: no data' % n); continue
            L = B6.Txt(f).lines
            if any(l.startswith('ALARM') for l in L): bad.append('state %d: ALARM' % n)
            if any(l.startswith('ERR') for l in L): bad.append('state %d: ERR' % n)
            if not any('REV 0104=51 0105=20 OK' in l for l in L): bad.append('state %d: no REV OK' % n)
            if not any(re.match(r'END .* rc=0\s*$', l) for l in L): bad.append('state %d: END is not rc=0' % n)
            pl = {m[1] for l in L for m in [re.search(r'\bplug=(\d)', l)] if m}; plug.append(pl)
            ev.append('state %d: lines %d, plug %s' % (n, len(L), '/'.join(sorted(pl)) or '-'))
        if len(plug) == 3 and plug[0] and plug[0] != {'0'}: s.F('A0 G4', 'in state 1 (no cable) plug is not 0: compare with the photo')
        if st.get('STATE') == 'ALARM': bad.append('ALARM')
        s.C(i, 'A0 (3 cable states)', FAIL if bad else PASS, '; '.join(dict.fromkeys(bad)) or 'REV OK, END rc=0, no ALARM and no ERR', ev, 'k/a0-*.txt')

    def charge(s):
        for f in sorted(glob.glob(s.p('k', 'k*-*.log'))):
            for l in B6.Txt(f).lines:
                m = re.search(r'charge (-?\d+) percent', l)
                if m: s.F('charge', '%s: %s %%' % (os.path.basename(f).split('-')[0], m[1])); break

    def verdict(s, crit_ids):
        cs = [c for c in s.crit if c['id'] in crit_ids]
        if any(c['status'] == FAIL for c in cs): return FAIL
        if any(c['status'] == INC for c in cs): return INC
        return PASS

    def report(s, title, crit_ids, out):
        r = dict(boot=s.boot, title=title, verdict=s.verdict(crit_ids), input=os.path.basename(os.path.abspath(s.root)), criteria=s.crit, facts=s.facts, missing=sorted(set(s.missing)))
        r = s.scrub.obj(r); q = lambda x: str(x).replace('|', '/').replace('\n', ' ')
        o = ['# %s: log analysis' % title, '', '**Verdict: %s**. Input: `%s`.' % (r['verdict'], r['input']), '',
             'PASS only when every main criterion (marked *) is PASS. Any FAIL = FAIL. Missing evidence = INCOMPLETE.', '',
             '| Criterion | Status | Why | Evidence | Source |', '|---|---|---|---|---|']
        o += ['| %s%s | **%s** | %s | %s | %s |' % ((q(c['title']), ' *' if c['id'] in crit_ids else '') + tuple(q(x) for x in (c['status'], c['why'], '; '.join(c['evidence']) or '–', c['source']))) for c in r['criteria']]
        o += ['', '## Missing'] + (['- ' + q(m) for m in r['missing']] or ['- nothing']) + ['', '## Facts (do not affect the verdict)'] + (['- %s: %s' % (q(f['title']), q(f['text'])) for f in r['facts']] or ['- none'])
        os.makedirs(out, exist_ok=True)
        B6.put(os.path.join(out, s.boot + '-report.md'), '\n'.join(o) + '\n'); B6.put(os.path.join(out, s.boot + '-report.json'), json.dumps(r, ensure_ascii=False, indent=1))
        print('VERDICT %s: %s' % (title, r['verdict']))
        for c in r['criteria']: print('  %-9s %s%s: %s' % (c['status'], c['title'], ' *' if c['id'] in crit_ids else '', c['why']))
        print('Report: %s-report.md, %s-report.json in %s' % (s.boot, s.boot, out))
        return {PASS: 0, FAIL: 1, INC: 2}[r['verdict']]


def d2a(a):
    res = a.results()
    a.kstep('k1', 'k1: checks on build .22', res, 'k1')
    a.values('v1', 'k1: PEP values (.22, E2, no fail-safe)', 'pep-k1.txt', {'Pep_Build': '0x30016', 'Pep_E2On': '0x1', 'Pep_FailSafe': '0x0', 'Pep_E2TryPend': '0x0'})
    a.a0('a0')
    a.install('in', '25', need=False)
    a.crashes('cr', 'no crashes (WHEA, 41, 1001, 6008, dumps)')
    a.wifi('wf'); a.clean('end', 'clean shutdown via k9'); a.charge()
    return ['k1', 'v1', 'a0', 'in', 'cr', 'wf', 'end']


def d2b(a):
    res = a.results()
    a.kstep('k1', 'k1: first start of build .25', res, 'k1'); a.kstep('k2', 'k2: 10 min, touch, BT, repeated values', res, 'k2')
    w = {'Pep_Build': '0x30019', 'Pep_E2On': '0x1', 'Pep_FailSafe': '0x0', 'Pep_E2TryPend': '0x0', 'Rpmh_Mode': ('0x0', None), 'Rpmh_Why': ('0x1', None)}
    a.values('v1', 'k1: PEP values (.25, modes 0)', 'pep-k1.txt', w); a.values('v2', 'k2: PEP values after 10 min', 'pep-k2.txt', w)
    a.health('hc', 'health same as D2-a', ['k1', 'k2'], '25')
    st = a.state('pass.ok'); a.C('po', 'pass.ok (gate for .27 A)', PASS if st.get('STATE') == 'PASS' else (FAIL if st else INC), 'present' if st.get('STATE') == 'PASS' else 'absent or not PASS', ['STATE=%s' % st.get('STATE')], 'k/pass.ok')
    a.crashes('cr', 'no crashes (WHEA, 41, 1001, 6008, dumps)')
    a.wifi('wf'); a.clean('end', 'clean shutdown via k9'); a.charge()
    if a.splog('rollback-22'): a.F('attention', 'sp/ has a rollback-22 log: the next start must be build .22')
    return ['k1', 'k2', 'v1', 'v2', 'hc', 'po', 'cr', 'wf', 'end']


def p27a(a):
    res = a.results()
    db = a.p('db', 'pass.ok'); dbs = kv(db) if os.path.isfile(db) else {}
    a.C('db', 'gate: D2-b PASS', PASS if dbs.get('STATE') == 'PASS' else INC, 'db/pass.ok STATE=%s' % dbs.get('STATE'), src='db/pass.ok')
    a.kstep('k1', 'part 1, k1: build .25 a second time, conditions of plan 10.26.4', res, 'k1')
    a.install('in', '27', need=True)
    a.kstep('k3', 'part 2, k3: first start of build .27', res, 'k3'); a.kstep('k4', 'part 2, k4: 10 min, touch, BT', res, 'k4')
    w = {'Pep_Build': '0x3001b', 'Pep_E2On': '0x1', 'Pep_FailSafe': '0x0', 'Pep_E2TryPend': '0x0', 'Epss_Mode': '0x0', 'Epss_Why': '0x1',
         'TsCap_Mode': '0x0', 'TsCap_Why': '0x1', 'Rpmh_Mode': ('0x0', None), 'Rpmh_Why': ('0x1', None)}
    a.values('v3', 'k3: PEP values (.27: Epss_Mode 0, Epss_Why 1)', 'pep-k3.txt', w); a.values('v4', 'k4: PEP values after 10 min', 'pep-k4.txt', w)
    a.values('p3', 'k3: Parameters switches (all 0)', 'par-k3.txt', {'EpssMode': ('0x0', None), 'Epss_Pend': ('0x0', None), 'Epss_AutoKill': ('0x0', None),
                                                                      'TsCapMode': ('0x0', None), 'RpmhMode': ('0x0', None), 'EpssKey': (None,), 'TsCapKey': (None,)})
    a.health('hc', 'health same as D2-a', ['k3', 'k4'], '27')
    st = a.state('pass.ok'); a.C('po', 'pass.ok (.27 A)', PASS if st.get('STATE') == 'PASS' else (FAIL if st else INC), 'present' if st.get('STATE') == 'PASS' else 'absent or not PASS', ['STATE=%s' % st.get('STATE')], 'k/pass.ok')
    a.crashes('cr', 'no crashes (WHEA, 41, 1001, 6008, dumps) since k1 of part 1')
    a.wifi('wf'); a.clean('end', 'clean shutdown via k9 (both parts)', nboots=2 if a.state('k3.st') else 1); a.charge()
    if a.splog('rollback-22'): a.F('attention', 'sp/ has a rollback-22 log: the next start must be build .22')
    return ['db', 'k1', 'in', 'k3', 'k4', 'v3', 'v4', 'p3', 'hc', 'po', 'cr', 'wf', 'end']


BOOTS = {'d2a': ('Boot D2-a', d2a), 'd2b': ('Boot D2-b', d2b), 'p27a': ('Boot .27 A', p27a)}


def main(boot, argv=None):
    ap = argparse.ArgumentParser(description='Log analysis: ' + BOOTS[boot][0]); ap.add_argument('dir'); ap.add_argument('--out')
    x = ap.parse_args(argv); out = x.out or x.dir
    if not os.path.isdir(x.dir): print('ERROR: directory does not exist'); return 3
    if not os.path.isdir(os.path.join(x.dir, 'k')): print('ERROR: no k/ (C:\\pipa\\TAG\\out) in the directory: this is not a collection directory'); return 3
    a = An(x.dir, boot)
    try: ids = BOOTS[boot][1](a)
    except Exception as e: print('ANALYSIS ERROR: %s' % type(e).__name__); return 3
    return a.report(BOOTS[boot][0], ids, out)
