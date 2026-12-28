#!/usr/bin/env python3
"""mutate_host.py [PART/PARTS] [-l]   faults put into pipa.c, pipa_policy.h and pipa_sha256.h one at a time; test_pipa_gate_host has to see each.
Made by rule: every if inverted and never taken, && for ||, comparisons, every number of the two headers, every statement left out.
Exit code 0: every fault that compiles was seen, except those in SAME (no difference in behaviour, with the reason)."""
import concurrent.futures, os, pathlib, re, shutil, subprocess, sys, tempfile

HERE = pathlib.Path(__file__).resolve().parent; SRC = HERE.parent / 'src'
FILES = ['pipa.c', 'pipa_policy.h', 'pipa_sha256.h']
SAME = {        # parts of the description of a survivor -> why it is no fault
    ('compare >=', '| if (wanted > PIPA_LEVEL_OPEN && wanted <= PIPA_LEVEL_TOP'): 'line 5 has returned in the if before',
    ('never', '| if (g_StepText == NULL) {'): 'the kernel of the test never refuses memory; without the buffer the next line would fault',
    ('left out', '| value = Default;'): 'DwordRead writes only what it read',
    ('compare >=', '| if (RegistryPath->Length > '): 'refuses one character earlier, at 298: no service has such a name',
    ('never', '| if (!KeyThere(g_Service, L"\\\\Parameters"))'): 'LoadCheck then writes Start = 4 and finds no permission',
    ('never', '| if (!NT_SUCCESS(st)) {', 'after (unsigned)(KeQueryInterruptTime()'): 'a line of 27 characters always fits',
    ('compare >=', '| if (g_StepUsed + n > PIPA_STEP_COPY)'): 'every line has 27 characters: 4096 is never met exactly',
    ('compare >', '| if (pa >= 0x80000000ull'): 'no range of the table begins at 0x80000000',
    ('compare <=', '| for (i = 1; i < 6u; i++)'): 'x6 is written right after the loop',
    ('left out', '| Regs[6] = session;'): 'the call left it there: x0 and x1..x5 are the only ones changed since',
    ('left out', '| RtlZeroMemory(&buf, sizeof(buf));'): 'only what ZwQueryValueKey wrote is read',
    ('number: [i], 0u', '| } else if (PipaSmrCovers(smr[i], 0u, 0x401u))'): 'bit 0 is in the mask',
    ('number:  p = 0', '| unsigned p = 0, s = 0, j;'): 'the loop sets p or the function returns',
    ('number', '0 ? 0x1000 | int t = (int)(status & 0xFFFu)'): 'a number with its sign bit is below 0.1 C either way: no value',
    ('number: s == 0xFFFFFFFFu', '| return (status & (1u << 21)) == 0'): 'all ones is also the number -0.1 C, below the range: no value either way',
    ('compare >', '| if (at >= blocks * 64u - 8u)'): 'the first of the 8 bytes of the length is 0 for every file under 2^53 bytes',
}


def blank(t):       # comments, strings and #lines become spaces, the length stays
    keep = lambda m: re.sub(r'[^\n]', ' ', m.group(0))
    t = re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', keep, t, flags=re.S)
    return re.sub(r'^#(?!define)[^\n]*', keep, t, flags=re.M)


def close(t, i):    # t[i] is an open bracket: where is the end of it?
    d = 0
    for j in range(i, len(t)):
        d += (t[j] == '(') - (t[j] == ')')
        if d == 0: return j
    raise ValueError


def mutants(name, t):
    b = blank(t); line = lambda i: t.count('\n', 0, i) + 1; out = []

    def add(what, i, j, new):
        a, z = t.rfind('\n', 0, i) + 1, t.find('\n', j); prev = t[t.rfind('\n', 0, max(a - 1, 0)) + 1:a]; flat = lambda s: re.sub(r'\s+', ' ', s).strip()
        out.append((name, '%s:%d %s: %s | %s | after %s' % (name, line(i), what, re.sub(r'\s+', ' ', t[max(a, i - 5) if what.startswith('number') else i:j])[:90], flat(t[a:z])[:120], flat(prev)[:60]), t[:i] + new + t[j:]))
    for m in re.finditer(r'\b(?:if|while) \(', b):
        i, j = m.end() - 1, close(b, m.end() - 1); c = t[i:j + 1]
        if m.group(0).startswith('if'): add('inverted', i, j + 1, '(!%s)' % c)
        add('never', i, j + 1, '(0 && %s)' % c)
    for m in re.finditer(r'&&|\|\|', b): add('and/or', m.start(), m.end(), '||' if m.group(0) == '&&' else '&&')
    for m in re.finditer(r' (<=|>=|==|!=|<|>) ', b):
        for new in {'<': ['<=', '>='], '<=': ['<', '>'], '>': ['>=', '<='], '>=': ['>', '<'], '==': ['!='], '!=': ['==']}[m.group(1)]:
            add('compare ' + new, m.start(1), m.end(1), new)
    if name != 'pipa.c':
        for m in re.finditer(r'(?<![\w.])(0x[0-9A-Fa-f]+|\d+)(u?l*)\b', b):
            if re.match(r'\s*\]', b[m.end():]) or re.match(r'#pragma', t[t.rfind('\n', 0, m.start()) + 1:]): continue
            n = int(m.group(1), 0); add('number', m.start(), m.end(), hex(n + 1) + m.group(2))
            if n >= 0x1000 and n % 0x800 == 0: add('number, a page more', m.start(), m.end(), hex(n + 0x1000) + m.group(2))
    for m in re.finditer(r'^( {4,})(?!return|break|else|case|static|LogPrint|\})([\w(*][^;{}]*;)', b, re.M):       # a statement on lines of its own
        s = m.group(2)
        if re.match(r'(?:const )?[\w]+ \*?\w+(?:\[[^;]*)?(?: =|,|;)', s) and not re.match(r'\w+ = |\w+ [|&^+-]= ', s): continue   # a declaration
        add('left out', m.start(2), m.end(2), ';')
    return out


def one(m, cc):
    name, what, text = m
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        d = pathlib.Path(d); (d / 'src').mkdir(); (d / 'tests').mkdir()
        for f in FILES + ['pipa.h']: shutil.copy(SRC / f, d / 'src')
        for f in ('pipa_fake_kernel.h', 'test_pipa_gate_host.c'): shutil.copy(HERE / f, d / 'tests')
        (d / 'src' / name).write_bytes(text.encode())
        r = subprocess.run([cc, '-std=c11', '-O2', '-w', '-fsanitize=undefined', '-fno-sanitize-recover=undefined', '-DPIPA_HOST_TEST', '-fshort-wchar', '-o', 't.exe',
                            'test_pipa_gate_host.c'], cwd=d / 'tests', capture_output=True)
        if r.returncode: return what, 'not built'
        try: r = subprocess.run([str(d / 'tests' / 't.exe')], cwd=d / 'tests', capture_output=True, timeout=120)
        except subprocess.TimeoutExpired: return what, 'killed (never ends)'
        return what, 'killed' if r.returncode else 'SURVIVED'


def main():
    part, parts = map(int, (sys.argv[1] if len(sys.argv) > 1 and '/' in sys.argv[1] else '0/1').split('/'))
    every = [m for f in FILES for m in mutants(f, (SRC / f).read_bytes().decode().replace('\r\n', '\n'))]
    if '-l' in sys.argv: return print('\n'.join(m[1] for m in every), '\n%d' % len(every))
    mine = every[part::parts]; cc = os.environ.get('CC', 'clang'); n = {}; bad = []
    ok = one((FILES[0], 'unchanged', (SRC / FILES[0]).read_text(encoding='utf-8')), cc)
    if ok[1] != 'SURVIVED': sys.exit('STOP: the unchanged driver: ' + ok[1])
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as ex:
        for what, how in ex.map(lambda m: one(m, cc), mine):
            n[how.split(' (')[0]] = n.get(how.split(' (')[0], 0) + 1
            if how == 'not built': print('not built  ' + what)
            if how == 'SURVIVED':
                why = next((w for k, w in SAME.items() if all(x in what for x in k)), None)
                print(('same       ' if why else 'SURVIVED   ') + what + ('   [%s]' % why if why else ''), flush=True)
                if not why: bad.append(what)
    print('part %d/%d of %d: %s, %d survivors without a reason' % (part, parts, len(every), n, len(bad)))
    sys.exit(1 if bad else 0)


main()
