#!/usr/bin/env python3
# cmd-labels.py [--require LISTFILE] <file.cmd|dir>...
#   1. every "call :x" and "goto :x" in a .cmd/.bat has a label ":x" (goto :eof is fine); duplicate labels fail.
#   2. rem lines (rem, @rem, ::) must not contain < > | & (cmd may parse them as redirection or pipes).
#   3. --require LISTFILE: lines "file.cmd: label label ..." (or "file.cmd label label"): those labels must exist in the file with that basename.
# Read only. Exit 1 on any problem. Files with .bak or .bad in the name are skipped.
import re, sys, os
args = sys.argv[1:]; req = {}
if args and args[0] == '--require':
    for l in open(args[1], encoding='ascii'):
        l = l.strip()
        if not l or l.startswith('#'): continue
        f, _, rest = l.partition(':') if ':' in l.split()[0] else (l.split()[0], '', ' '.join(l.split()[1:]))
        req[f.strip()] = [x.lstrip(':').lower() for x in rest.split()]
    args = args[2:]
def files(a):
    if os.path.isdir(a):
        for r, _, fs in os.walk(a):
            for f in fs:
                if f.lower().endswith(('.cmd', '.bat')) and '.bak' not in f and '.bad' not in f: yield os.path.join(r, f)
    else: yield a
rc = 0; n = 0
for a in args:
    for f in files(a):
        n += 1
        labels = []; refs = []
        for i, l in enumerate(open(f, encoding='ascii', errors='replace').read().splitlines(), 1):
            if re.match(r'\s*(@?rem\b|::)', l, re.I):
                if re.search(r'[<>|&]', l): print("cmd-labels FAIL: %s:%d: rem line has one of < > | &" % (f, i)); rc = 1
                continue
            m = re.match(r'\s*:([^\s:][^\s]*)', l)
            if m: labels.append(m.group(1).lower()); continue
            for m in re.finditer(r'(?i)\b(?:call|goto)\s+:([^\s"&|<>)]+)', l): refs.append((i, m.group(1).lower()))
        ls = set(labels)
        for i, r in refs:
            if r != "eof" and "%" not in r and r not in ls: print("cmd-labels FAIL: %s:%d: no label :%s" % (f, i, r)); rc = 1
        for x in sorted(ls):
            if labels.count(x) > 1: print("cmd-labels FAIL: %s: duplicate label :%s" % (f, x)); rc = 1
        for x in req.get(os.path.basename(f), []):
            if x not in ls: print("cmd-labels FAIL: %s: required label :%s is missing" % (f, x)); rc = 1
if rc == 0: print("cmd-labels OK (%d files)" % n)
sys.exit(rc)
