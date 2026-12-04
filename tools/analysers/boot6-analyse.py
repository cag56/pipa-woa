#!/usr/bin/env -S python3 -I
# -*- coding: utf-8 -*-
"""Analyse the logs of boot 6 (the k1-k9 boot kit) after a read-only collection. Reads its input only, stdlib only.

  python3 -I boot6-analyse.py DIR [--out DIR2] [--boot5] [--bootid 0xNN]

Output: boot6-report.md and boot6-report.json in DIR or in --out. Exit code: 0 PASS, 1 FAIL, 2 INCOMPLETE, 3 run error.
Criteria: the boot 6 test plan ("PASS", "What k7 checks", "Failure branches") and the Wi-Fi plan (section 4).
Privacy: only numbers, times and known words go into the report; raw log lines are never copied; the Scrub filter runs on the output as well.
"""
import sys, os, re, json, struct, hashlib, argparse, datetime as dt, uuid, stat, traceback

PASS, FAIL, INC = 'PASS', 'FAIL', 'INCOMPLETE'
DAY = 86400.0
GAP = 5.0            # test plan PASS: no gaps > 5 s
MINUTES = 60         # test plan PASS: >= 60 min
NETPCT = 95.0        # test plan PASS: >= 95 %
MAXF = 400 << 20
R, P = 'boot 6 test plan', 'Wi-Fi plan'


# ---------- privacy ----------
class Scrub:
    RX = [(re.compile(r'(?i)\{?[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\}?'), '<guid>'),
          (re.compile(r'(?i)(\\Users\\|/home/)[^\\/:*?"<>|\r\n;]+'), r'\1<redacted>'),
          (re.compile(r'(?i)(?<![0-9a-f])(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}(?![0-9a-f])'), '<mac>'),
          (re.compile(r'(?i)(?<![0-9a-z])(?:[0-9a-f]{2} ){5}[0-9a-f]{2}(?![0-9a-z])'), '<mac>'),
          (re.compile(r'(?i)(?<![0-9a-z.])(?:[0-9a-f]{4}\.){2}[0-9a-f]{4}(?![0-9a-z])'), '<mac>'),
          (re.compile(r'(?i)(?<![0-9a-z])[0-9a-f]{12}(?![0-9a-z])'), '<mac>'),
          (re.compile(r'(?i)[0-9a-f:]{0,40}::[0-9a-f:.]{0,45}(?:%\w+)?'), '<ip>'),
          (re.compile(r'(?i)(?<![0-9a-z:])(?:[0-9a-f]{1,4}:){3,7}[0-9a-f]{1,4}(?:%\w+)?(?![0-9a-z])'), '<ip>'),
          (re.compile(r'(?<![\d.])\d{1,3}(?:\.\d{1,3}){3}(?![\d.])'), '<ip>'),
          (re.compile(r'S-1-5(?:-\d+)+'), '<sid>'),
          (re.compile(r'(?<![0-9A-Za-z])[0-9A-F]{4}-[0-9A-F]{4}(?![0-9A-Za-z-])'), '<serial>')]
    KEY = re.compile(r'(?i)(ssid|profile|localmac|peermac|bss(?!type)|computer|username|hostname|gateway|serial)')

    def __init__(s): s.words = set(); s.short = set()

    def learn(s, v):
        v = str(v or '').strip()
        if len(v) >= 3 and not re.fullmatch(r'[\d.]{1,4}', v): s.words.add(v)
        elif v: s.short.add(v)      # 'OK' or '7' replaced everywhere would break the verdict: short words only in raw STOP text

    def text(s, t, raw=False):
        for w in sorted(s.words | (s.short if raw else set()), key=len, reverse=True):
            t = re.sub(r'(?i)(?<!\w)' + re.escape(w) + r'(?!\w)', '<redacted>', t)
        for rx, r in s.RX: t = rx.sub(r, t)
        return t

    def obj(s, o):
        if isinstance(o, str): return s.text(o)
        if isinstance(o, dict): return {k: s.obj(v) for k, v in o.items()}
        if isinstance(o, (list, tuple)): return [s.obj(v) for v in o]
        return o


# ---------- reading ----------
def rd(path):
    st = os.lstat(path)
    if not stat.S_ISREG(st.st_mode) or st.st_size > MAXF: raise OSError('not a plain file or too big')
    with open(path, 'rb') as f: return f.read()


class Txt:
    """Text file: numbered lines, flags for empty, truncated and damaged (NUL bytes after a forced power-off)."""
    def __init__(s, path):
        b = rd(path); s.name = os.path.basename(path); s.size = len(b)
        if b[:2] == b'\xff\xfe': t = b[2:].decode('utf-16le', 'replace')
        elif b[:2] == b'\xfe\xff': t = b[2:].decode('utf-16be', 'replace')
        else: t = b.decode('cp1251', 'replace')
        s.nul = '\0' in t
        s.cut = bool(t) and not t.endswith(('\n', '\r'))
        t = t.replace('\r\r\n', '\n').replace('\r\n', '\n').replace('\r', '\n').replace('\0', '')
        s.lines = t.split('\n')
        if s.lines and s.lines[-1] == '': s.lines.pop()
    def flag(s): return ', '.join(x for x, y in (('empty', not s.size), ('contains NUL bytes (file damaged)', s.nul), ('last line truncated', s.cut)) if y)


def ft(v):
    try: return dt.datetime(1601, 1, 1) + dt.timedelta(microseconds=v // 10)
    except (OverflowError, ValueError): return None


# ---------- evtx (minimal BinXML parser, the same one used for boot 5) ----------
class Chunk:
    def __init__(s, c): s.c = c; s.t = {}
    def name(s, o):
        n = struct.unpack_from('<H', s.c, o + 6)[0]; return s.c[o + 8:o + 8 + n * 2].decode('utf-16le', 'replace'), 8 + n * 2 + 2
    def parse(s, p, end, depth=0):
        if depth > 12: raise ValueError('depth')
        c = s.c; stack = [('el', '#root', {}, [])]; attr = None
        def add(x):
            if attr is not None: stack[-1][2].setdefault(attr, []).append(x)
            else: stack[-1][3].append(x)
        while p < end:
            t = c[p]; b = t & 0x3f
            if b == 0: p += 1; break
            if b == 0x0f: p += 4
            elif b == 0x01:
                no = struct.unpack_from('<I', c, p + 7)[0]; q = p + 11; nm, l = s.name(no)
                if no == q: q += l
                if t & 0x40: q += 4
                e = ('el', nm, {}, []); stack[-1][3].append(e); stack.append(e); attr = None; p = q
            elif b == 0x02: attr = None; p += 1
            elif b in (0x03, 0x04): attr = None; stack.pop(); p += 1
            elif b == 0x05:
                n = struct.unpack_from('<H', c, p + 2)[0]; add(c[p + 4:p + 4 + 2 * n].decode('utf-16le', 'replace')); p += 4 + 2 * n
            elif b in (0x06, 0x09):
                no = struct.unpack_from('<I', c, p + 1)[0]; q = p + 5; nm, l = s.name(no)
                if no == q: q += l
                if b == 6: attr = nm
                else: add('&' + nm + ';')
                p = q
            elif b in (0x0d, 0x0e): add(('sub',) + struct.unpack_from('<HB', c, p + 1)); p += 4
            elif b == 0x08: add('&#%d;' % struct.unpack_from('<H', c, p + 1)[0]); p += 3
            elif b == 0x0c:
                do = struct.unpack_from('<I', c, p + 6)[0]; q = p + 10; ds = struct.unpack_from('<I', c, do + 20)[0]
                if do == q: q = do + 24 + ds
                if do not in s.t: s.t[do] = s.parse(do + 24, do + 24 + ds, depth + 1)
                n = struct.unpack_from('<I', c, q)[0]; q += 4
                if n > 4096: raise ValueError('subst')
                d = [struct.unpack_from('<HBB', c, q + 4 * k) for k in range(n)]; q += 4 * n; v = []
                for sz, ty, _ in d: v.append(s.val(q, sz, ty, depth)); q += sz
                stack[-1][3].append(s.sub(s.t[do], v)); p = q
            else: raise ValueError('token')
        return stack[0]
    def sub(s, n, v):
        if isinstance(n, str) or n is None: return n
        if n[0] == 'sub': return v[n[1]] if n[1] < len(v) else None
        return ('el', n[1], {k: [s.sub(x, v) for x in a] for k, a in n[2].items()}, [s.sub(x, v) for x in n[3]])
    def val(s, o, sz, ty, depth):
        b = s.c[o:o + sz]
        if sz == 0 or ty == 0: return None
        if ty == 0x21: return s.parse(o, o + sz, depth + 1)
        if ty == 1: return b.decode('utf-16le', 'replace').rstrip('\0')
        if ty == 0x81: return ' | '.join(b.decode('utf-16le', 'replace').split('\0'))
        if ty == 0x11 and sz == 8: return (ft(int.from_bytes(b, 'little')) or dt.datetime(1601, 1, 1)).isoformat()
        if ty in (4, 6, 8, 10, 13): return int.from_bytes(b, 'little')
        if ty in (3, 5, 7, 9): return int.from_bytes(b, 'little', signed=True)
        if ty in (0x14, 0x15, 0x10): return hex(int.from_bytes(b, 'little'))
        return b[:200].hex()


def walk(n, path, o):
    if n is None: return
    if not isinstance(n, tuple): o.append((path, n)); return
    p = path if n[1] == '#root' else path + '/' + n[1]
    nm = ''.join(str(x) for x in n[2].get('Name', [])) if n[1] == 'Data' else ''
    if nm: p += '[' + nm + ']'
    for k, a in n[2].items():
        if not (k == 'Name' and nm): o.append((p + '@' + k, ''.join(str(x) for x in a)))
    for x in n[3]: walk(x, p, o)


class Evtx:
    """ev: rec, t (UTC), id, prov, d (Data by name). damaged: why a negative finding ("no such event") is not proven."""
    def __init__(s, path, scrub):
        d = rd(path); s.name = os.path.basename(path); s.ev = []; s.damaged = []; bad = 0
        if d[:8] != b'ElfFile\0' or len(d) < 0x1000: s.damaged.append('no evtx header' if d else 'empty file'); return
        nch = struct.unpack_from('<H', d, 0x2a)[0]; fl = struct.unpack_from('<I', d, 0x78)[0]
        if fl & 1: s.damaged.append('log not closed (dirty flag)')
        if len(d) < 0x1000 + nch * 0x10000: s.damaged.append('file truncated')
        for k, co in enumerate(range(0x1000, len(d), 0x10000)):
            c = d[co:co + 0x10000]
            if c[:8] != b'ElfChnk\0':
                if k < nch: s.damaged.append('damaged chunk %d' % k)
                continue
            if len(c) < 0x200: s.damaged.append('truncated chunk %d' % k); continue
            fr = struct.unpack_from('<I', c, 0x30)[0]; ch = Chunk(c); p = 0x200
            while p + 24 <= min(fr, len(c)) and c[p:p + 4] == b'**\0\0':
                sz, rec, t = struct.unpack_from('<IQQ', c, p + 4)
                if sz < 28 or p + sz > len(c): bad += 1; break
                o = []
                try: walk(ch.parse(p + 24, p + sz - 4), '', o)
                except (ValueError, struct.error, IndexError, RecursionError, TypeError, AttributeError): bad += 1; p += sz; continue
                g = lambda e: next((v for kk, v in o if kk.endswith(e)), None)
                dd = {}
                for kk, v in o:
                    if '/System/' in kk or '@xmlns' in kk or v in ('', None): continue
                    m = re.search(r'\[([^\]]*)\]$', kk); key = m[1] if m else kk.rsplit('/', 1)[-1]
                    dd[key] = v
                    if Scrub.KEY.search(key): scrub.learn(v)
                scrub.learn(g('System/Computer'))
                try: i = int(g('System/EventID') or -1)
                except ValueError: i = -1
                s.ev.append(dict(rec=rec, t=ft(t), id=i, prov=str(g('Provider@Name') or '?'), d=dd, mut=any(isinstance(v, tuple) for v in dd.values())))
                p += sz
        if bad: s.damaged.append('records not read: %d' % bad)
        s.ev = [e for e in s.ev if e['t']]; s.ev.sort(key=lambda e: e['rec'])


# ---------- SYSTEM hive (read only) ----------
class Hive:
    def __init__(s, path):
        s.d = rd(path)
        if s.d[:4] != b'regf' or len(s.d) < 0x1020: raise ValueError('not regf')
        s.seq = struct.unpack_from('<II', s.d, 4); s.root = struct.unpack_from('<I', s.d, 0x24)[0]
    def cell(s, o): return 0x1000 + o + 4
    def subs(s, lst, depth=0):
        p = s.cell(lst); sig = s.d[p:p + 2]; n = struct.unpack_from('<H', s.d, p + 2)[0]
        for k in range(n):
            if sig in (b'lf', b'lh'): yield struct.unpack_from('<I', s.d, p + 4 + 8 * k)[0]
            elif sig == b'li': yield struct.unpack_from('<I', s.d, p + 4 + 4 * k)[0]
            elif sig == b'ri' and depth < 3: yield from s.subs(struct.unpack_from('<I', s.d, p + 4 + 4 * k)[0], depth + 1)
    def nm(s, p, ln, off, comp): b = s.d[p + off:p + off + ln]; return (b.decode('latin1') if comp else b.decode('utf-16le', 'replace')).lower()
    def key(s, path):
        o = s.root
        for w in path.lower().split('\\'):
            p = s.cell(o)
            if not struct.unpack_from('<I', s.d, p + 0x14)[0]: return None
            for c in s.subs(struct.unpack_from('<I', s.d, p + 0x1c)[0]):
                q = s.cell(c)
                if s.nm(q, struct.unpack_from('<H', s.d, q + 0x48)[0], 0x4c, s.d[q + 2] & 0x20) == w: o = c; break
            else: return None
        return o
    def dword(s, path, val):
        o = s.key(path)
        if o is None: return None
        p = s.cell(o); n, l = struct.unpack_from('<II', s.d, p + 0x24)
        for k in range(n):
            q = s.cell(struct.unpack_from('<I', s.d, s.cell(l) + 4 * k)[0]); ln, dl, do = struct.unpack_from('<HII', s.d, q + 2)
            if s.nm(q, ln, 0x14, s.d[q + 0x10] & 1) == val.lower() and dl & 0x80000000: return do
        return None


# ---------- ETL: counters only ----------
ETLN = {'9c205a39-1250-487d-abd7-e831c6290539': 'Kernel-PnP', '1a9443d4-b099-44d6-8eb1-829b9c2fe290': 'PCI',
        'cdead503-17f5-4a3e-b7ae-df8cc2902eb9': 'NDIS', '7b563579-53c8-44e7-8236-0f87b9fe6594': 'Kernel-WHEA'}


def etl(path):
    d = rd(path); n = {}; lo = hi = None
    if len(d) < 1024: raise ValueError('short')
    bs = struct.unpack_from('<I', d, 0)[0]
    if not 1024 <= bs <= 16 << 20: raise ValueError('buffer size')
    h = 72 + 32; pf, _, _, lost = struct.unpack_from('<qqII', d, h + 256)
    evl = struct.unpack_from('<I', d, h + 48)[0]
    for bo in range(0, len(d) - 71, bs):
        so = struct.unpack_from('<I', d, bo + 4)[0]; p = bo + 72; end = min(bo + min(so, bs), len(d))
        while p < end - 8:
            sz, t = struct.unpack_from('<HB', d, p)
            if t in (0x12, 0x13):
                if sz < 80 or p + sz > end: break
                ts = struct.unpack_from('<q', d, p + 16)[0]; g = str(uuid.UUID(bytes_le=d[p + 24:p + 40])); k = ETLN.get(g, 'other')
                n[k] = n.get(k, 0) + 1; lo = ts if lo is None else min(lo, ts); hi = ts if hi is None else max(hi, ts)
            elif t in (1, 2, 0x10, 0x11): sz = struct.unpack_from('<H', d, p + 4)[0]
            if sz < 8: break
            p += (sz + 7) & ~7
    span = round((hi - lo) / pf, 1) if lo is not None and 0 < pf < 10 ** 10 else None
    return dict(events=n, span_s=span, events_lost=evl, buffers_lost=lost, cut=len(d) % bs != 0)


# ---------- clock: Kernel-General 1 jumps ----------
def tod(h, m, s, c): return int(h) * 3600 + int(m) * 60 + int(s) + int(c) / 100


TOD = r'(\d{1,2}):(\d\d):(\d\d)[.,](\d\d)'


def secs(x): return x.hour * 3600 + x.minute * 60 + x.second + x.microsecond / 1e6


class Clock:
    def __init__(s, jumps): s.j = jumps      # (old, new) local time, in record order
    def gap(s, a, b):
        """Real gap between two times of day with clock jumps removed. -> (seconds, whether a jump was involved)"""
        raw = (b - a) % DAY; raw = 0.0 if raw > DAY - 2 else raw; best = raw; jumped = False
        for i in range(len(s.j)):
            mid = 0.0
            for k in range(i, len(s.j)):
                if k > i: mid += max(0.0, (s.j[k][0] - s.j[k - 1][1]).total_seconds())
                x = (secs(s.j[i][0]) - a) % DAY + mid + (b - secs(s.j[k][1])) % DAY
                if x < best - .4: best, jumped = x, True
        return best, jumped
    def mono(s, t, after=None):
        """Local time -> seconds from a reference without jumps. Several candidates: the first one not earlier than after."""
        off = 0.0; cand = []; base = dt.datetime(2000, 1, 1); start = None
        for old, new in s.j + [(None, None)]:
            if (start is None or t >= start - dt.timedelta(seconds=1)) and (old is None or t <= old + dt.timedelta(seconds=1)):
                cand.append((t - base).total_seconds() - off)
            if old is not None: off += (new - old).total_seconds(); start = new
        for c in cand:
            if after is None or c >= after - 2: return c
        return cand[-1] if cand else (t - base).total_seconds() - off


# ---------- analysis ----------
def hms(x): x = int(round(x)); return '%d:%02d:%02d' % (x // 3600, x // 60 % 60, x % 60)
def hh(t): return '%02d:%02d:%02d' % (t // 3600 % 24, t // 60 % 60, t % 60)


class An:
    LOGK = r'k[1-9]|off|guard'                       # log names C:\pipa\s9\out\NAME-time.log
    K4, K4OK, K4N = 'k4', r'^k4 OK\b', '"k4 OK"'       # the risky step and its success line (a subclass may override it)
    SEQ = ('k1', 'k2', 'k3', 'k4', 'guard', 'k5', 'k6', 'k7', 'k9')

    def __init__(s, root, boot5=False, bootid=None):
        s.root = root; s.b5 = boot5; s.cb = bootid.lower() if bootid else None; s.sc = Scrub()
        s.crit = []; s.facts = []; s.miss = []; s.t = {}; s.e = {}

    def C(s, i, title, st, why, ev=(), src=''): s.crit.append(dict(id=i, title=title, status=st, why=why, evidence=list(ev)[:12], source=src))
    def F(s, title, text, ev=()): s.facts.append(dict(title=title, text=text, evidence=list(ev)[:12]))
    def need(s, what):
        if what not in s.miss: s.miss.append(what)

    def path(s, *c):
        for x in c:
            p = os.path.join(s.root, x)
            if os.path.isfile(p) and not os.path.islink(p): return p
        return None

    def txt(s, key, label, *c):
        p = s.path(*c)
        if not p:
            if label: s.need(label)
            return None
        try: t = Txt(p)
        except OSError: s.need(label or os.path.basename(p)); return None
        if t.flag(): s.F('File ' + t.name, t.flag())
        s.t[key] = t; return t

    def evx(s, label, *c):
        p = s.path(*c)
        if not p:
            if label: s.need(label)
            return None
        try: e = Evtx(p, s.sc)
        except (OSError, struct.error): s.need(label or os.path.basename(p)); return None
        if e.damaged: s.F('Log ' + e.name, '; '.join(e.damaged[:3]))
        return e

    # --- input ---
    def load(s):
        s.o = ''
        if not s.b5:
            for c in ('s9/out', 's9out', 's9', '.'):
                q = os.path.join(s.root, c)
                if os.path.isdir(q) and any(re.match(r'(?i)(hb-|net-|k\d-.*\.log$|k1\.ok$)', f) for f in os.listdir(q)): s.o = c; break
            else: s.need('s9/out (folder C:\\pipa\\s9\\out)')
        o = (s.o or 's9/out') + '/'
        s.logs = []; s.orph = []
        if s.o:
            for f in sorted(os.listdir(os.path.join(s.root, s.o))):
                m = re.match(r'(?i)^(%s)-([\w-]+)\.log$' % s.LOGK, f)
                if not m or not s.path(o + f): continue
                try: t = Txt(s.path(o + f))
                except OSError: s.need(f); continue
                b = next((x[1].lower() for x in (re.search(r'BootId (0x[0-9A-Fa-f]+)', l) for l in t.lines[:2]) if x), None)
                if t.flag(): s.F('File ' + f, t.flag())
                d = re.match(r'(\d{4})(\d\d)(\d\d)-', m[2]); s.logs.append(dict(k=m[1].lower(), s=m[2], t=t, boot=b, date=tuple(map(int, d.groups())) if d else None))
            s.logs.sort(key=lambda l: l['s'])
            if not s.cb:
                t = s.txt('k1ok', 'k1.ok', o + 'k1.ok'); m = re.search(r'BOOTID=(0x[0-9A-Fa-f]+)', '\n'.join(t.lines) if t else '')
                if m: s.cb = m[1].lower()
                else:
                    c = [l['boot'] for l in s.logs if l['boot'] and l['k'][0] == 'k']; s.cb = c[-1] if c else None
            oth = sorted({l['boot'] for l in s.logs if l['boot'] and l['boot'] != s.cb})
            if oth: s.F('Logs of other boots', 'ignored: ' + ', '.join(oth))
            s.orph = [l['t'].name for l in s.logs if not l['boot']]   # boot unknown: empty or damaged log
            s.logs = [l for l in s.logs if l['boot'] == s.cb]
        for l in s.logs:
            l['l'] = []
            for n, x in enumerate(l['t'].lines, 1):
                m = re.search(TOD, x); d = re.search(r'(\d\d)\.(\d\d)\.(\d{4})', x[:m.start()]) if m else None
                if not m: continue
                try:
                    dd = dt.datetime(int(d[3]), int(d[2]), int(d[1])) if d else dt.datetime(*l['date'])
                    w = dd + dt.timedelta(seconds=tod(*m.groups()))
                except (ValueError, TypeError): continue
                l['l'].append((n, w, x[m.end():].strip()))
        cb = s.cb or '0x?'
        ls = [f for f in (os.listdir(os.path.join(s.root, s.o)) if s.o else [])]
        hb = next((f for f in ls if f.lower() == 'hb-%s.txt' % cb), None); nf = next((f for f in ls if f.lower() == 'net-%s.txt' % cb), None)
        if s.b5: s.txt('hb', 'hb.txt', 's8/b5/hb.txt')
        elif hb: s.txt('hb', hb, o + hb)
        else: s.need('hb-<BootId>.txt (k3)')
        if nf: s.txt('net', nf, o + nf)
        else: s.need('net-<BootId>.txt (k6)')
        b = 's8/b5/' if s.b5 else o
        s.sysv = s.evx('System.evtx', 'System.evtx', 'evtx/System.evtx')
        s.full = s.sysv is not None
        s.before = s.evx('sys-before.evtx (k1)', b + 'sys-before.evtx'); s.end = None
        if not s.sysv or not s.before: s.end = s.evx('sys-end.evtx (k9)', b + 'sys-end.evtx')
        if not s.sysv: s.sysv = s.end
        s.wlan = s.evx('WLAN-AutoConfig evtx', 'Microsoft-Windows-WLAN-AutoConfig%4Operational.evtx', 'evtx/Microsoft-Windows-WLAN-AutoConfig%4Operational.evtx', b + 'wlan-end.evtx')
        s.ncsi = s.evx('NCSI evtx', 'Microsoft-Windows-NCSI%4Operational.evtx', 'evtx/Microsoft-Windows-NCSI%4Operational.evtx', b + 'ncsi-end.evtx')
        s.pnp = s.evx('Kernel-PnP evtx (k5 pnp.evtx)', b + 'pnp.evtx', 'Microsoft-Windows-Kernel-PnP%4Configuration.evtx')
        s.txt('base', 'dumps-base.txt (k1)', b + 'dumps-base.txt'); s.txt('dend', 'dumps-end.txt (k9)', b + 'dumps-end.txt')
        s.txt('dls', 'dumps-ls.txt (listing taken from Linux)', 'dumps-ls.txt')
        s.txt('batt', 'batt-end.txt (k9)', b + 'batt-end.txt', 'pipa-out/batt.txt')
        s.txt('prob', 'problem-end.txt (k9)', b + 'problem-end.txt')
        s.txt('res', 'resmap.reg (k5)', b + 'resmap.reg')
        s.txt('smmu', 'smmu-ok.txt (k2)', b + 'smmu-ok.txt', 'smmu-ok.txt', 'smmu/smmu-ok.txt')
        s.txt('bdf', 'bdf-last.txt (k2)', b + 'bdf-last.txt', 'out/bdf-last.txt', 'smmu/out/bdf-last.txt')
        s.txt('setup', 'setupapi.dev.log', 'setupapi.dev.log')
        s.hive = None; hp = s.path('hive/SYSTEM')
        if hp:
            try: s.hive = Hive(hp)
            except (OSError, ValueError, struct.error): s.need('hive/SYSTEM (file not readable)')
        else: s.need('hive/SYSTEM')

    # --- the boot inside the System log ---
    def boot(s):
        s.seg = []; s.nxt = []; s.early = []; s.pmax = None; s.segok = False; jumps = []; s.bias = None; s.jdt = []
        if s.sysv and s.sysv.ev:
            ev = s.sysv.ev; st = [e['rec'] for e in ev if e['id'] == 12 and e['prov'].endswith('Kernel-General')]
            mark = s.before if s.before and s.before.ev else s.end if s.end and s.end.ev else None
            if st and mark:
                r0 = max(e['rec'] for e in mark.ev); a = [r for r in st if r <= r0]
                # k1 exports the log in the same boot as BOOTID; record r0 must also be in the full log
                same = any(e['rec'] == r0 and e['t'] == mark.ev[-1]['t'] for e in ev)
                if a and same:
                    lo = a[-1]; af = [r for r in st if r > lo]; hi = af[0] if af else None
                    s.seg = [e for e in ev if e['rec'] >= lo and (hi is None or e['rec'] < hi)]; h2 = af[1] if len(af) > 1 else None
                    s.nxt = [e for e in ev if hi is not None and e['rec'] >= hi and (h2 is None or e['rec'] < h2)]; s.segok = True
                    # boot 5: after a clean shutdown, 6009, 6005, 6013 of the NEXT boot have record numbers before Kernel-General 12 (5-7 earlier)
                    early = lambda e, r: r is not None and r - 15 <= e['rec'] < r and e['prov'] == 'EventLog' and e['id'] in (6005, 6008, 6009, 6013)
                    s.nxt = [e for e in s.seg if early(e, hi)] + s.nxt; s.seg = [e for e in s.seg if not early(e, hi)]
                    pv = [e for e in ev if (a[-2] if len(a) > 1 else 0) <= e['rec'] < lo]; s.early = [e for e in pv if early(e, lo)]
                    s.pmax = max((e['t'] for e in pv if not early(e, lo)), default=None)
            for e in s.seg or ev:
                if e['id'] == 1 and e['prov'].endswith('Kernel-General') and 'OldTime' in e['d'] and 'NewTime' in e['d']:
                    try: ol, nw = (dt.datetime.fromisoformat(str(e['d'][k]).rstrip('Z')[:26]) for k in ('OldTime', 'NewTime'))
                    except ValueError: continue
                    if s.seg and abs((nw - ol).total_seconds()) >= .5: jumps.append((ol, nw)); s.jdt.append(e['rec'])
                    if re.fullmatch(r'-?\d{1,3}', str(e['d'].get('TimeZoneBias', ''))): s.bias = int(e['d']['TimeZoneBias'])
        if s.bias is None and s.hive:
            try:
                cs = s.hive.dword('Select', 'Current') or 1; v = s.hive.dword('ControlSet%03d\\Control\\TimeZoneInformation' % cs, 'ActiveTimeBias')
                if v is not None: s.bias = v - (1 << 32) if v >> 31 else v
            except (struct.error, IndexError): pass
        tzn = 'from the logs'
        if s.bias is None: s.bias = int(-(dt.datetime.now().astimezone().utcoffset().total_seconds()) // 60); tzn = 'from this computer, not in the logs'
        s.L = lambda t: t - dt.timedelta(minutes=s.bias)
        s.ck = Clock([(s.L(a), s.L(b)) for a, b in jumps])
        s.F('Time zone', 'UTC%+g, %s' % (-s.bias / 60, tzn))
        for (a, b), r in zip(jumps, s.jdt):
            s.F('Clock jump', '%s -> %s (%+.0f s)' % (s.L(a).strftime('%d.%m %H:%M:%S'), s.L(b).strftime('%d.%m %H:%M:%S'), (b - a).total_seconds()), ['%s:rec %d' % (s.sysv.name, r)])
        if s.segok:
            k1 = next((l['l'][0][1] for l in s.logs if l['k'] == 'k1' and l['l']), None)
            a = min(s.L(e['t']) for e in s.seg); b = max(s.L(e['t']) for e in s.seg)
            if k1 and not a - dt.timedelta(minutes=5) <= k1 <= b + dt.timedelta(minutes=5):
                s.segok = False; s.F('Boot in the System log', 'the k1 time is outside the boot found via sys-before.evtx: the logs may be from another boot')
            else: s.F('Boot in the System log', 'records %d..%d, events %d; next boot in the log: %s' % (s.seg[0]['rec'], s.seg[-1]['rec'], len(s.seg), 'yes' if s.nxt else 'no'), ['%s:rec %d' % (s.sysv.name, s.seg[0]['rec'])])
        s.sysbad = (s.sysv.damaged[:2] if s.sysv else ['no System.evtx']) or ([] if s.segok else ['boot not identified in the log'])

    def say(s, k, rx):
        """All lines of the k logs (this boot) that contain rx -> [(log, line number, time, text, match)]"""
        out = []
        for l in s.logs:
            if l['k'] == k or k == '*':
                for n, w, x in l['l']:
                    m = re.search(rx, x)
                    if m: out.append((l, n, w, x, m))
        return out

    @staticmethod
    def at(h): return '%s:%d' % (h[0]['t'].name, h[1])

    def since(s, h, sec):
        """Log line h -> monotonic time of the event at time of day sec that happened after it."""
        return s.ck.mono(h[2]) + s.ck.gap(secs(h[2]), sec)[0]

    # --- heartbeat ---
    def pulse(s):
        src = R + ' "PASS": "no gaps > 5 s in hb-*.txt"'; t = s.t.get('hb'); s.hb = None
        if not t: return s.C('hb', 'Heartbeat without gaps > 5 s', INC, 'no hb file', src=src)
        rows = []; junk = []
        for n, x in enumerate(t.lines, 1):
            m = re.fullmatch(r'\s*(\d+)\s+' + TOD + r'\s*', x)
            if m: rows.append((n, int(m[1]), tod(*m.groups()[1:])))
            elif x.strip(): junk.append(n)
        if len(rows) < 2: return s.C('hb', 'Heartbeat without gaps > 5 s', INC, 'usable lines %d' % len(rows), [t.name + ':1'], src)
        cum = 0.0; gaps = []; rest = []; mx = 0.0; mxn = rows[0][0]; jn = 0
        for a, b in zip(rows, rows[1:]):
            g, j = s.ck.gap(a[2], b[2]); jn += j; cum += g
            new = b[1] <= a[1]
            if g > mx and not new: mx, mxn = g, b[0]
            if g > GAP or new: (rest if new else gaps).append((b[0], a[2], g))
        k3 = next((h for h in s.say('k3', r'k3 start')), None); s.hb = dict(n=len(rows), dur=cum, max=mx, first=rows[0][2], last=rows[-1][2], lastn=rows[-1][1], lastline=rows[-1][0], m0=None)
        if k3:
            s.hb['m0'] = s.since(k3, rows[0][2])
        s.F('Heartbeat', 'lines %d, %s - %s, duration %s, largest gap %.2f s, clock jumps removed %d' % (len(rows), hh(rows[0][2]), hh(rows[-1][2]), hms(cum), mx, jn), ['%s:%d' % (t.name, rows[0][0]), '%s:%d' % (t.name, mxn), '%s:%d' % (t.name, rows[-1][0])])
        ev = ['%s:%d (from %s, %.1f s)' % (t.name, n, hh(a), g) for n, a, g in gaps]
        if gaps and (not s.segok): st, why = INC, 'gaps > 5 s: %d, largest %.1f s; no System log of this boot, a clock jump is not excluded' % (len(gaps), max(g[2] for g in gaps))
        elif gaps: st, why = FAIL, 'gaps > 5 s: %d, largest %.1f s' % (len(gaps), max(g[2] for g in gaps))
        elif rest: st, why = INC, 'k3 was started again (%d): no heartbeat between the runs' % len(rest); ev = ['%s:%d' % (t.name, r[0]) for r in rest]
        elif t.nul or junk: st, why = INC, 'file damaged: unusable lines %d' % len(junk); ev = ['%s:%d' % (t.name, n) for n in junk]
        else:
            st, why = PASS, 'lines %d, largest gap %.2f s' % (len(rows), mx); ev = ['%s:%d' % (t.name, mxn)]
            k9 = s.say('k9', r'k9 start'); k4 = s.say(s.K4, s.K4OK)
            if k4 and s.hb['m0'] is not None and s.hb['m0'] > s.ck.mono(k4[-1][2]): st, why = INC, 'heartbeat started after ' + s.K4N; ev = ['%s:%d' % (t.name, rows[0][0]), s.at(k4[-1])]
            if k9 and s.hb['m0'] is not None and s.hb['lastn'] < 4700:
                d = s.ck.mono(k9[-1][2], s.hb['m0']) - s.hb['m0'] - cum
                if d > GAP: st, why = INC, 'heartbeat ended %s before k9 (k3 window closed?)' % hms(d); ev = ['%s:%d' % (t.name, rows[-1][0]), s.at(k9[-1])]
        s.C('hb', 'Heartbeat without gaps > 5 s', st, why, ev, src)

    # --- duration ---
    def dur(s):
        src = R + ' "PASS": ">= 60 min"; "k9 not earlier than 60 min"'; k4 = s.say(s.K4, s.K4OK); k9 = s.say('k9', r'k9 start')
        s.k4m = s.k9m = None; title = 'Duration >= %d min (from %s to k9)' % (MINUTES, s.K4N)
        if not k4: return s.C('dur', title, INC, 'no ' + s.K4N + ' line' + (', heartbeat lasted %s' % hms(s.hb['dur']) if s.hb else ''), src=src)
        s.k4m = s.ck.mono(k4[-1][2])
        if k9: s.k9m = s.ck.mono(k9[-1][2], s.k4m); e, ev = s.k9m, s.at(k9[-1])
        elif s.hb and s.hb['m0'] is not None: e, ev = s.hb['m0'] + s.hb['dur'], '%s:%d (end of heartbeat, no k9)' % (s.t['hb'].name, s.hb['lastline'])
        else: return s.C('dur', title, INC, 'neither k9 nor a k3 time', [s.at(k4[-1])], src)
        d = e - s.k4m; st = PASS if d >= MINUTES * 60 else FAIL
        if not s.segok and (d < 0 or d > 5 * 3600 or st == FAIL): st = INC
        s.C('dur', title, st, '%s' % hms(max(d, 0)) + ('' if s.segok else '; clock jumps not checked'), [s.at(k4[-1]), ev], src)

    # --- network ---
    def net(s):
        src = R + ' "PASS": ">= 95 % of the lines in net-*.txt are code 200 bytes 22"'; t = s.t.get('net'); title = 'Network: >= 95 % of lines code 200 bytes 22'
        if not t: return s.C('net', title, INC, 'no net file' + ('; k6 wrote NOT READY (no curl.exe)' if s.say('k6', 'NOT READY') else ''), src=src)
        rows = []
        for n, x in enumerate(t.lines, 1):
            if not x.strip(): continue
            m = re.match(r'\s*(\d+)\s+' + TOD, x); rows.append((n, int(m[1]) if m else None, tod(*m.groups()[1:]) if m else None, bool(re.search(r'\bcode 200 bytes 22 sec\b', x)) and bool(m)))
        if not rows: return s.C('net', title, INC, 'file is empty', [t.name + ':1'], src)
        good = sum(r[3] for r in rows); pct = 100.0 * good / len(rows); runs = []; i = 0
        while i < len(rows):
            if rows[i][3]: i += 1; continue
            j = i
            while j < len(rows) and not rows[j][3]: j += 1
            a = next((r for r in reversed(rows[:i]) if r[2] is not None), None) or next((r for r in rows[i:j] if r[2] is not None), None)
            b = next((r for r in rows[j:] if r[2] is not None), None) or next((r for r in reversed(rows[i:j]) if r[2] is not None), None)
            runs.append((j - i, rows[i][0], rows[j - 1][0], s.ck.gap(a[2], b[2])[0] if a and b else 0)); i = j
        w = max(runs, default=None, key=lambda r: (r[3], r[0])); ev = ['%s:%d..%d (%d lines, up to %s)' % (t.name, w[1], w[2], w[0], hms(w[3]))] if w else ['%s:%d..%d' % (t.name, rows[0][0], rows[-1][0])]
        why = '%d of %d = %.1f %%; ' % (good, len(rows), pct) + ('dropouts %d, longest %d lines, up to %s' % (len(runs), w[0], hms(w[3])) if w else 'no dropouts')
        st = PASS if pct >= NETPCT else FAIL
        tt = [r for r in rows if r[2] is not None]; k6 = s.say('k6', 'k6 start')
        if st == PASS and (t.nul or t.cut): st, why = INC, why + '; file truncated or damaged'
        if st == PASS:
            gp = [(s.ck.gap(a[2], b[2])[0], b[0]) for a, b in zip(tt, tt[1:])]; c = sum(g for g, n in gp); m0 = s.since(k6[0], tt[0][2]) if k6 and tt else None; bad = []
            if m0 is None or s.k4m is None: bad.append('start not anchored: no k6 log or no ' + s.K4N)
            elif m0 - s.k4m > 20 * 60: bad.append('started %s after %s' % (hms(m0 - s.k4m), s.K4N))
            if c < MINUTES * 60: bad.append('network checked for only %d min' % (c // 60))
            hole = max(gp, default=(0, 0))
            if hole[0] > 120: bad.append('k6 wrote nothing for %s' % hms(hole[0])); ev.append('%s:%d' % (t.name, hole[1]))   # k6 step: 30 s + curl up to 20 s
            if m0 is not None and s.k9m is not None and tt[-1][1] < 280 and s.k9m - m0 - c > 120: bad.append('k6 ended %s before k9' % hms(s.k9m - m0 - c))
            why += '; covered %s' % hms(c)
            if bad: st = INC; why += '; ' + '; '.join(bad); ev.append('%s:%d' % (t.name, rows[0][0]))
        s.C('net', title, st, why, ev, src)

    # --- WHEA ---
    def whea(s):
        src = R + ' "PASS": "no WHEA and no new dumps"'; W = lambda e: 'WHEA-Logger' in e['prov']
        ev = []; k7 = [h for h in s.say('k7', r'WHEA bytes (\d+)') if h[4][1] != '0']; ev += [s.at(h) for h in k7]
        if s.segok: ev += ['%s:rec %d (id %d)' % (s.sysv.name, e['rec'], e['id']) for e in s.seg + s.nxt if W(e)]
        if ev: st, why = FAIL, 'events or non-empty checks: %d' % len(ev)
        elif s.sysbad: st, why = INC, 'no events seen, but not proven: ' + '; '.join(s.sysbad)
        else: st, why, ev = PASS, 'WHEA-Logger 0 in this boot' + (' and in the next one' if s.nxt else ''), ['%s:rec %d..%d' % (s.sysv.name, s.seg[0]['rec'], (s.nxt or s.seg)[-1]['rec'])]
        if s.sysv: s.F('WHEA in the whole System log', str(sum(W(e) for e in s.sysv.ev)), [s.sysv.name])
        s.C('whea', 'No WHEA', st, why, ev, src)

    # --- dumps ---
    def dumps(s):
        src = R + ' "PASS": "no WHEA and no new dumps"; "dump list = k1 list"'
        def names(k):
            t = s.t.get(k); o = {}
            for n, x in enumerate(t.lines if t else [], 1):
                for m in re.finditer(r'(?i)([\w-]+\.dmp)\s*$', x.strip()): o.setdefault(m[1].lower(), n)
            return o
        b, e, l = names('base'), names('dend'), names('dls'); new = []
        if s.t.get('dend') or s.t.get('dls'): s.F('Dumps', 'k1: %s; k9: %s; Linux: %s' % tuple(len(x) if s.t.get(k) else 'no list' for x, k in ((b, 'base'), (e, 'dend'), (l, 'dls'))))
        if 'base' in s.t:
            new = ['%s:%d (%s)' % (s.t[k].name, n, f) for k, o in (('dend', e), ('dls', l)) for f, n in o.items() if f not in b]
        if new: st, why = FAIL, 'new files: %d' % len({x.split('(')[1] for x in new})
        elif 'base' not in s.t: st, why, new = INC, 'no k1 list, nothing to compare with; visible: ' + (', '.join(sorted(set(e) | set(l))) or 'nothing'), [s.t[k].name for k in ('dend', 'dls') if k in s.t]
        elif 'dls' not in s.t and 'dend' not in s.t: st, why = INC, 'no final list'
        elif 'dls' not in s.t: st, why, new = INC, 'no dumps-ls.txt: a dump after k9 would not be visible', [s.t['dend'].name]
        elif s.t['base'].nul or s.t['dls'].nul or any(x.strip() and not re.match(r'(?i)[A-Z]:\\|[\w-]+\.dmp$', x.strip()) for x in s.t['base'].lines) or not any('Minidump' in x for x in s.t['dls'].lines): st, why = INC, 'list empty or damaged'
        else: st, why, new = PASS, 'none new (k1 list: %d)' % len(b), [s.t['base'].name, s.t['dls'].name] + ([s.t['dend'].name] if 'dend' in s.t else [])
        s.C('dumps', 'No new dumps', st, why, new, src)

    # --- k7: driver, Start, cable ---
    def health(s):
        rx = r'power: time \S* ?cable ([01x]) charge (-?\d+) percent\. WHEA bytes (\d*)\. Driver (\d*)\. Start (\d*)'
        rounds = s.say('k7', r'k7: round (\d+)'); pw = s.say('k7', rx); src = R + ' "What k7 checks": RUNNING, Start=4'
        bad = [h for h in pw if h[4][4] != '4']; bs = [h for h in pw if h[4][5] != '4']; ev = [s.at(h) for h in bad]
        if pw: s.F('k7 rounds', '%d; %s' % (len(pw), '; '.join('%s cable %s charge %s%%' % (h[2].strftime('%H:%M'), h[4][1], h[4][2]) for h in pw)), [s.at(h) for h in pw])
        pe = s.t.get('prob'); pl = [n for n, x in enumerate(pe.lines if pe else [], 1) if 'DEV_1101' in x.upper()]
        ev += ['%s:%d (DEV_1101 in the problem list)' % (pe.name, n) for n in pl]
        scm = [e for e in s.seg if e['prov'] == 'Service Control Manager' and any('qcwlan' in str(v).lower() for v in e['d'].values())] if s.segok else []
        ev += ['%s:rec %d (SCM %d)' % (s.sysv.name, e['rec'], e['id']) for e in scm if e['id'] in (7000, 7001, 7009, 7011, 7023, 7024, 7031, 7034)]
        s.F('Service Control Manager, qcwlan', ', '.join('%s id %d' % (s.L(e['t']).strftime('%H:%M:%S'), e['id']) for e in scm) or 'no events', ['%s:rec %d' % (s.sysv.name, e['rec']) for e in scm])
        pts = [(s.k4m, s.K4N)] if s.k4m is not None else []
        for h in pw: pts.append((s.ck.mono(h[2], pts[-1][0] if pts else None), s.at(h)))
        if s.k9m is not None: pts.append((s.k9m, 'k9'))
        hole = max(((b[0] - a[0], a[1], b[1]) for a, b in zip(pts, pts[1:])), default=(0, '', ''))
        if ev: st, why = FAIL, 'driver not RUNNING or device has a problem'
        elif not pw: st, why = INC, 'no k7 rounds'
        elif len(rounds) > len(pw): st, why, ev = INC, 'k7 round without a power line: log truncated', [s.at(rounds[-1])]
        elif hole[0] > 22 * 60: st, why, ev = INC, 'gap of %s between k7 rounds, expected one every 20 min' % hms(hole[0]), [hole[1], hole[2]]
        elif not pe: st, why, ev = INC, 'rounds %d, all RUNNING; no problem-end.txt' % len(pw), [s.at(pw[-1])]
        else: st, why, ev = PASS, 'rounds %d, all RUNNING, largest gap %s; DEV_1101 not in problem-end.txt' % (len(pw), hms(hole[0])), [s.at(h) for h in pw]
        s.C('run', 'Driver RUNNING for the whole test', st, why, ev, src)
        s.start4 = [s.at(h) for h in bs]; s.pw = pw

    def power(s):
        src = P + ' section 4 "STOP": "charge <= 15 %, or AcOnline=0 for more than 10 min"; ' + R + ': from 90 % the cable may be removed'; title = 'Cable and charge'
        ev = []; un = 0; lo = []; pts = []; t = s.t.get('batt'); why = []
        for n, x in enumerate(t.lines if t else [], 1):
            m = re.match(r'\s*(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)\s+0x([0-9A-Fa-f]+)\s+\d+\s+(\d+)(?:[.,]\d+)?\s', x)
            if m and s.k4m is not None:
                try: w = s.ck.mono(dt.datetime.fromisoformat(m[1]))
                except ValueError: continue
                if s.k4m - 60 <= w <= (s.k9m or s.k4m + 6 * 3600): pts.append((w, int(m[2], 16) & 1, int(m[3]), '%s:%d' % (t.name, n)))
        pts.sort(); run = None
        for w, ac, pc, a in pts:
            if pc <= 15: lo.append(a)
            if ac or pc >= 90: run = None
            else:
                if run is None: run = (w, a)
                if w - run[0] > 600 and run[1] not in ev: ev.append(run[1])
        if pts: why.append('batt: lines %d, charge %d-%d %%, without cable %d' % (len(pts), min(p[2] for p in pts), max(p[2] for p in pts), sum(not p[1] for p in pts)))
        kp = [e for e in s.seg if e['id'] == 105 and e['prov'].endswith('Kernel-Power') and str(e['d'].get('FullChargeCapacity', '0')) not in ('0', '')] if s.segok else []
        if kp: s.F('Kernel-Power 105', '; '.join('%s AcOnline=%s' % (s.L(e['t']).strftime('%H:%M:%S'), '1' if str(e['d'].get('AcOnline')) in ('1', 'true', 'True') else '0') for e in kp), ['%s:rec %d' % (s.sysv.name, e['rec']) for e in kp])
        if s.b5: return s.C('power', title, INC, 'rule exists for boot 6 only, not applied to boot 5', src=src)
        for h in s.pw:
            if 0 <= int(h[4][2]) <= 15: lo.append(s.at(h))
            un += h[4][1] == 'x'
        stop = s.say('k7', r'STOP: no charger cable')
        ev = [a + ' (no cable > 10 min)' for a in ev] + [a + ' (charge <= 15 %)' for a in lo[:3]] + [s.at(h) for h in stop]
        if ev: st = FAIL; why.append('limit violated')
        elif not pts and not s.pw: st = INC; why.append('no power data for the test period')
        elif not pts and un: st = INC; why.append('k7: cable unknown in %d rounds, no batt-end.txt for the test period' % un)
        else: st = PASS; ev = [p[3] for p in pts[:1] + pts[-1:]] or [s.at(h) for h in s.pw]; why.append('limits respected')
        s.C('power', title, st, '; '.join(why), ev, src)

    # --- STOP in the logs ---
    def stops(s):
        src = R + ' "Failure branches": "STOP: ... then k9. No second attempt"'; h = s.say('*', r'STOP: ([ -~]{1,400})')
        bad = h; lost = [k for k in s.SEQ if not any(l['k'] == k for l in s.logs)]
        if bad: st, why, ev = FAIL, 'STOP in the logs: %d' % len(bad), ['%s (%s)' % (s.at(x), re.sub(r'[^A-Za-z0-9 ,.=<>-]', '', s.sc.text(x[4][1], True))) for x in bad]
        elif not any(l['k'] == s.K4 for l in s.logs): st, why, ev = INC, 'no %s logs' % s.K4, []
        elif lost: st, why, ev = INC, 'no STOP seen, but logs are missing: ' + ', '.join(lost), [l['t'].name for l in s.logs]
        elif s.orph or any(l['t'].flag() or not l['l'] for l in s.logs): st, why, ev = INC, 'no STOP seen, but some logs are empty or damaged', s.orph + [l['t'].name for l in s.logs if l['t'].flag()]
        else: st, why, ev = PASS, 'logs of this boot %d, no STOP' % len(s.logs), [l['t'].name for l in s.logs][:8]
        s.C('stop', 'No STOP', st, why, ev, src)
        c = s.say('k7', r'safety timer cancelled'); nc = s.say('k7', r'timer NOT cancelled, code (\d+)'); al = s.say('k7', r'STILL ACTIVE')
        ab = [e for e in s.seg if e['id'] == 1075 and e['prov'] == 'User32'] if s.segok else []
        s.F('30 min timer', 'cancelled by k7' if c else 'k7: NOT cancelled, code %s' % nc[-1][4][1] if nc else 'k7: still active' if al else 'no k7 line about the timer', [s.at(x) for x in c + nc + al] + ['%s:rec %d (User32 1075, cancellation)' % (s.sysv.name, e['rec']) for e in ab])

    # --- Wi-Fi really connected; gates of this boot ---
    def gate(s):
        src = R + ' steps 2 and 6 (k2: gates, Wi-Fi menu); ' + P + ' 2.1'; why = []; ev = []; ok = True
        if s.wlan is None or not s.segok: ok = False; why.append('no WLAN log or boot not identified')
        else:
            a = [e for e in s.wlan.ev if e['id'] == 8001 and min(x['t'] for x in s.seg) <= e['t'] <= max(x['t'] for x in s.seg)]
            b = [e for e in a if s.pmax is None or e['t'] > s.pmax]      # times before the end of the previous boot are ambiguous
            if s.k4m is not None: b = [e for e in b if s.k4m - 5 <= s.ck.mono(s.L(e['t']), s.k4m) <= (s.k9m if s.k9m is not None else 1e12)]
            ok &= bool(b); why.append('WLAN 8001 (connected) in this boot: %d' % len(b) + (', ambiguous %d' % (len(a) - len(b)) if len(a) > len(b) else '')); ev += ['%s:rec %d (%s)' % (s.wlan.name, e['rec'], s.L(e['t']).strftime('%H:%M:%S')) for e in b[:3]]
        for k, rx, nm in (('smmu', r'RESULT=OK\s*$', 'smmu-ok RESULT=OK'), ('bdf', r'VERDICT=BDF_OK\s*$', 'bdf-last BDF_OK')):
            t = s.t.get(k); L = t.lines if t else []; n = next((i for i, x in enumerate(L, 1) if re.match(rx, x)), None); b = next((m[1].lower() for m in (re.match(r'BOOTID=(0x[0-9A-Fa-f]+)\s*$', x) for x in L) if m), None)
            good = bool(n and b and s.cb and b == s.cb); ok &= good; why.append(nm + (' present' if good else ' MISSING' if not n else ' present, but BOOTID not proven'))
            if n: ev.append('%s:%d' % (t.name, n))
        s.C('wifi', 'Wi-Fi and gates', PASS if ok else INC, '; '.join(why), ev, src)

    # --- Start=4 and shutdown ---
    def shut(s):
        src = R + ' "PASS": "shut down via k9"; ' + P + ' section 4 "PASS": "clean shutdown with Start=4"'
        k9 = [l for l in s.logs if l['k'] == 'k9']; last = k9[-1] if k9 else None; ok = [(n, x) for n, w, x in (last['l'] if last else []) if re.match(r'off: OK, Start=4', x)]
        sd = [(n, w) for n, w, x in (last['l'] if last else []) if re.match(r'k9: shutdown /s /t 0', x)]; ref = [n for n, w, x in (last['l'] if last else []) if 'shutdown was refused' in x]
        nm = last['t'].name if last else ''; hv = None; hs = 'no hive'
        if s.hive:
            try:
                cs = s.hive.dword('Select', 'Current') or 1; hv = s.hive.dword('ControlSet%03d\\Services\\qcwlan' % cs, 'Start'); clean = s.hive.seq[0] == s.hive.seq[1]
                hs = 'hive: Start=%s, seq %s' % (hv, 'equal' if clean else 'DIFFERENT (log not replayed, the hive is not proof)')
                if not clean: hv = None
            except (struct.error, IndexError): hs = 'hive not readable'
            s.F('Start in the SYSTEM hive', hs, ['hive/SYSTEM'])
        ev = ['%s:%d' % (nm, n) for n, x in ok]
        ner = s.say('k9', r'off: ERROR'); nos = [h for h in s.say('k9', r'there is no qcwlan service') if h[0] is last]
        if s.start4: st, why, ev = FAIL, 'k7 saw Start other than 4', s.start4
        elif hv is not None and hv != 4: st, why, ev = FAIL, hs, ['hive/SYSTEM']
        elif nos: st, why, ev = FAIL, 'k9: no qcwlan service', [s.at(nos[0])]
        elif len(ok) >= 2: st, why = PASS, 'k9 proved Start=4 times: %d; %s' % (len(ok), hs)
        elif last and (ner or sd): st, why, ev = FAIL, 'k9: Start=4 confirmations %d, 2 required' % len(ok), ev + [s.at(h) for h in ner]
        else: st, why = INC, ('Start=4 confirmations in k9: %d' % len(ok) if last else 'no k9 log') + '; ' + hs
        s.C('start4', 'Start=4 twice in k9', st, why, ev, src)
        # shutdown
        u = [e for e in s.seg if e['id'] == 6006 and e['prov'] == 'EventLog'] if s.segok and s.full else []
        tm = [e for e in s.seg if e['id'] == 1074 and e['prov'] == 'User32'] if s.segok else []
        bad = [e for e in s.nxt if (e['id'] == 41 and e['prov'].endswith('Kernel-Power')) or (e['id'] == 6008 and e['prov'] == 'EventLog') or (e['id'] == 1001 and re.search('BugCheck|SystemErrorReporting', e['prov']))]
        old = [e for e in s.early + s.seg if e['id'] in (41, 6008) and (e['prov'].endswith('Kernel-Power') or e['prov'] == 'EventLog')] if s.segok else []
        rec = lambda L: ['%s:rec %d (id %d, %s)' % (s.sysv.name, e['rec'], e['id'], s.L(e['t']).strftime('%H:%M:%S')) for e in L]
        s.F('Shutdown in the System log', '1074: %d, 6006: %d; in the next boot 41/6008/BugCheck: %s' % (len(tm), len(u), len(bad) if s.nxt else 'no next boot in the log'), rec(tm + u + bad))
        if old: s.F('41/6008 at the start of this boot', 'refers to the previous boot', rec(old))
        title = 'Clean shutdown via k9'
        if bad: st, why, ev = FAIL, 'the next boot recorded an unclean shutdown or a BugCheck', rec(bad)
        elif ref: st, why, ev = FAIL, 'shutdown in k9 was refused', ['%s:%d' % (nm, n) for n in ref]
        elif not last and any(l['k'] == s.K4 for l in s.logs): st, why, ev = FAIL, '%s ran, but there is no k9 log: not shut down via k9' % s.K4, rec(u)
        elif not last: st, why, ev = INC, 'no k9 log' + ('; 6006 present' if u else ''), rec(u)
        elif not sd: st, why, ev = INC if last['t'].flag() or not last['l'] else FAIL, 'k9 did not reach shutdown /s /t 0', [nm]
        elif not s.full or s.sysbad: st, why, ev = INC, 'k9 issued shutdown, but 6006 is not proven: ' + '; '.join(s.sysbad or ['only sys-end.evtx is present']), ['%s:%d' % (nm, sd[-1][0])]
        elif not u: st, why, ev = FAIL, 'k9 issued shutdown, but there is no 6006 event', ['%s:%d' % (nm, sd[-1][0])]
        elif s.ck.mono(s.L(u[-1]['t']), s.k4m) < s.ck.mono(sd[-1][1], s.k4m) - 10: st, why, ev = INC, '6006 earlier than the k9 shutdown', ['%s:%d' % (nm, sd[-1][0])] + rec(u)
        else: st, why, ev = PASS, 'shutdown /s /t 0 in k9, then 6006', ['%s:%d' % (nm, sd[-1][0])] + rec(u)
        s.C('shut', title, st, why, ev, src)

    # --- facts that do not affect the verdict ---
    def extra(s):
        t0 = min((e['t'] for e in s.seg), default=None); t1 = max((e['t'] for e in s.seg), default=None); inb = lambda e: s.segok and t0 <= e['t'] <= t1
        if s.wlan and s.segok:
            NM = {8000: 'attempt', 8001: 'connected', 8002: 'failed', 8003: 'disconnected', 11004: 'security stop', 11005: 'security OK', 11006: 'security error'}
            E = [e for e in s.wlan.ev if inb(e)]; c = {}
            for e in E: c[e['id']] = c.get(e['id'], 0) + 1
            s.F('WLAN-AutoConfig', 'events %d; ' % len(E) + ', '.join('%d%s ×%d' % (k, ' (%s)' % NM[k] if k in NM else '', v) for k, v in sorted(c.items())), ['%s:rec %d (%d, %s)' % (s.wlan.name, e['rec'], e['id'], s.L(e['t']).strftime('%H:%M:%S')) for e in E if e['id'] in (8001, 8002, 8003)])
        if s.ncsi and s.segok:
            o = []; v = []
            for e in s.ncsi.ev:
                if e['id'] != 4042 or not inb(e): continue
                try: ty = int(str(e['d'].get('IfLuid', 0)), 0) >> 48; cap, pr = (int(str(e['d'].get(k, 0)), 0) for k in ('Capability', 'PreviousCapability'))
                except ValueError: continue
                o.append('%s %s %d->%d' % (s.L(e['t']).strftime('%H:%M:%S'), 'Wi-Fi' if ty == 71 else 'iftype %d' % ty, pr, cap)); v.append('%s:rec %d' % (s.ncsi.name, e['rec']))
            s.F('NCSI (2 = Internet)', '; '.join(o[-10:]) or 'no events', v[-10:])
        if s.pnp and s.segok:
            E = [e for e in s.pnp.ev if inb(e) and 'DEV_1101' in str(e['d'].get('DeviceInstanceId', '')).upper()]
            s.F('Kernel-PnP, DEV_1101', ', '.join('%s id %d problem %s' % (s.L(e['t']).strftime('%H:%M:%S'), e['id'], re.sub(r'[^0-9A-Fa-fx]', '', str(e['d'].get('Problem', '-'))) or '-') for e in E[-8:]) or 'no events', ['%s:rec %d' % (s.pnp.name, e['rec']) for e in E[-8:]])
        t = s.t.get('res')
        if t: s.msi(t)
        for k, a in (('smmu', r'RESULT=(\w+)'), ('bdf', r'VERDICT=(\w+)')):
            t = s.t.get(k)
            if t:
                x = '\n'.join(t.lines); m = re.search(a, x); b = re.search(r'BOOTID=(0x[0-9A-Fa-f]+)', x)
                s.F('Gate ' + t.name, '%s, BOOTID %s%s' % ((m[1] if m[1] in ('OK', 'BDF_OK') else 'not OK') if m else 'no result', b[1] if b else '?', '' if not (s.cb and b) else ' = test boot' if b[1].lower() == s.cb else ' NOT the test boot'), [t.name])
        t = s.t.get('setup')
        if t:
            n = []; cur = '?'; w = '?'
            for i, x in enumerate(t.lines, 1):
                m = re.match(r'>>>  Section start (\d{4}/\d\d/\d\d \d\d:\d\d:\d\d)', x)
                if m: cur = m[1]
                if 'Device Install for PCI\\VEN_17CB&DEV_1101' in x: n.append(i); w = cur
            s.F('setupapi: installs of device DEV_1101', '%d, section of the last one %s' % (len(n), w), ['%s:%d' % (t.name, n[-1])] if n else [])
        p = s.path('s8/b5-trace.etl') if s.b5 else s.path((s.o or 's9/out') + '/trace.etl'); s.etl = dict(decoded=False, note='ETL not decoded: there is no tracerpt on Linux; the mini parser counts events per provider but does not read their fields. Does not affect the verdict.')
        if not p: s.need('trace.etl (k2)'); s.etl['note'] = 'No ETL. ' + s.etl['note']
        else:
            try: s.etl['counts'] = etl(p); c = s.etl['counts']; x = ', '.join('%s %d' % kv for kv in sorted(c['events'].items())) or 'events 0'; s.F('ETL (counters only)', '%s; covered %s s; events lost %d, buffers lost %d%s' % (x, c['span_s'], c['events_lost'], c['buffers_lost'], '; file truncated' if c['cut'] else ''), [os.path.basename(p)])
            except (OSError, ValueError, struct.error, IndexError): s.etl['note'] = 'ETL damaged or empty. ' + s.etl['note']
        s.F('ETL: limitation', s.etl['note'])

    def msi(s, t):
        """RESOURCEMAP: interrupt descriptors of \\Device\\NTPNP_PCI*.Raw (CmResourceTypeInterrupt, flag MESSAGE 0x2)."""
        i = 0; out = []; ev = []
        while i < len(t.lines):
            m = re.match(r'"\\\\Device\\\\(NTPNP_PCI\w{4})\.Raw"=hex\(8\):(.*)', t.lines[i]); n = i + 1; i += 1
            if not m: continue
            h = m[2]
            while h.endswith('\\') and i < len(t.lines): h = h[:-1] + t.lines[i].strip(); i += 1
            try: b = bytes.fromhex(re.sub(r'[^0-9a-fA-F]', '', h)); cnt = struct.unpack_from('<I', b, 16)[0]
            except (ValueError, struct.error): continue
            for k in range(min(cnt, 64)):
                d = b[20 + 20 * k:40 + 20 * k]
                if len(d) == 20 and d[0] == 2:
                    fl, _, mc = struct.unpack_from('<HHH', d, 2); out.append('%s: %s' % (m[1], 'MSI, messages %d, flags 0x%x' % (mc, fl) if fl & 2 else 'INTx, flags 0x%x' % fl)); ev.append('%s:%d' % (t.name, n))
        s.F('PCI interrupts (resmap.reg)', '; '.join(out) or 'no descriptors found', ev)

    def sums(s):
        p = s.path('SHA256SUMS')
        if not p: return s.F('SHA256SUMS', 'no file, integrity of the collection not checked')
        bad = []; n = 0
        for x in Txt(p).lines:
            m = re.match(r'([0-9a-f]{64}) [ *](?:\./)?(.+)$', x)
            if not m or m[2].startswith('/') or '..' in m[2].split('/'): continue
            n += 1; q = s.path(m[2])
            try: good = bool(q) and hashlib.sha256(rd(q)).hexdigest() == m[1]
            except OSError: good = False
            if not good: bad.append(os.path.basename(m[2]))
        s.F('SHA256SUMS', 'lines %d, mismatched or missing: %d' % (n, len(bad)), bad)
        if bad: s.need('files that do not match SHA256SUMS: %d' % len(bad))
        s.badsum = bool(bad)

    def run(s):
        s.badsum = False
        s.load(); s.boot(); s.pulse(); s.dur(); s.net(); s.whea(); s.dumps(); s.health(); s.power(); s.stops(); s.gate(); s.shut(); s.extra(); s.sums()
        if s.badsum: s.C('sums', 'Integrity of the collection', INC, 'some files do not match SHA256SUMS', ['SHA256SUMS'], 'collection README')
        st = [c['status'] for c in s.crit]; v = FAIL if FAIL in st else INC if INC in st else PASS
        return s.sc.obj(dict(tool='boot6-analyse', mode='boot5' if s.b5 else 'boot6', input=os.path.basename(os.path.abspath(s.root)), bootid=s.cb, verdict=v,
                             criteria=s.crit, missing=s.miss, etl=s.etl, facts=s.facts))


def md(r):
    q = lambda x: str(x).replace('|', '/').replace('\n', ' ')
    o = ['# Boot 6: log analysis', '', '**Verdict: %s**. Input: `%s`, mode %s, BootId %s.' % (r['verdict'], r['input'], r['mode'], r['bootid'] or 'unknown'), '',
         'PASS only when every criterion is PASS. Any FAIL = FAIL. Missing evidence = INCOMPLETE.', '', '## Criteria', '| Criterion | Status | Why | Evidence | Source |', '|---|---|---|---|---|']
    o += ['| %s | **%s** | %s | %s | %s |' % tuple(q(x) for x in (c['title'], c['status'], c['why'], '; '.join(c['evidence']) or '–', c['source'])) for c in r['criteria']]
    o += ['', '## Missing'] + (['- ' + q(m) for m in r['missing']] or ['- nothing'])
    o += ['', '## Facts (do not affect the verdict)', '| Fact | Value | Evidence |', '|---|---|---|'] + ['| %s | %s | %s |' % (q(f['title']), q(f['text']), q('; '.join(f['evidence'])) or '–') for f in r['facts']]
    return '\n'.join(o) + '\n'


def put(path, text):
    """Our own report may be overwritten; never write through a symlink."""
    if os.path.islink(path): raise OSError('link')
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, 'w', encoding='utf-8') as f: f.write(text)


def main():
    a = argparse.ArgumentParser(description='Analyse the logs of boot 6'); a.add_argument('dir'); a.add_argument('--out'); a.add_argument('--boot5', action='store_true'); a.add_argument('--bootid')
    a = a.parse_args(); out = a.out or a.dir
    if not os.path.isdir(a.dir) or not os.path.isdir(out): print('ERROR: directory does not exist'); return 3
    if a.bootid and not re.fullmatch(r'0x[0-9A-Fa-f]{1,8}', a.bootid): print('ERROR: --bootid must look like 0x47'); return 3
    try:
        r = An(a.dir, a.boot5, a.bootid).run()
        put(os.path.join(out, 'boot6-report.json'), json.dumps(r, ensure_ascii=False, indent=1) + '\n'); put(os.path.join(out, 'boot6-report.md'), md(r))
    except Exception as e:  # the exception text may contain a log line: print only its type and location
        tb = traceback.extract_tb(e.__traceback__)[-1]; print('SCRIPT ERROR: %s, line %d. No verdict.' % (type(e).__name__, tb.lineno)); return 3
    print('VERDICT: ' + r['verdict'])
    for c in r['criteria']: print('%-8s %s: %s' % (c['status'], c['title'], c['why']))
    if r['missing']: print('Missing: ' + '; '.join(r['missing']))
    print('Report: boot6-report.md, boot6-report.json')
    return {PASS: 0, FAIL: 1, INC: 2}[r['verdict']]


if __name__ == '__main__': sys.exit(main())
