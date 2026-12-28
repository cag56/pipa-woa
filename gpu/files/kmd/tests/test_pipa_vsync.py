#!/usr/bin/env python3
"""test_pipa_vsync_host.c once as it is, then with every rule of disp_pipa_vsync.h undone: each of those must fail.
Needs a C compiler: CC, else clang, else cc."""
import concurrent.futures, os, pathlib, shutil, subprocess, sys, tempfile

HERE = pathlib.Path(__file__).resolve().parent
SRC = HERE.parent / 'src' / 'disp_pipa_vsync.h'
TEST = HERE / 'test_pipa_vsync_host.c'
CC = os.environ.get('CC') or shutil.which('clang') or 'cc'

M = [                                               # name, old, new
    ('period: 120.000 Hz', '#define PIPA_VS_PERIOD_120      83334ull', '#define PIPA_VS_PERIOD_120      83333ull'),
    ('init: 60 is not two frames', 'hz == 60u ? 2u * PIPA_VS_PERIOD_120 : PIPA_VS_PERIOD_120', 'PIPA_VS_PERIOD_120'),
    ('init: everything is two frames', 'hz == 60u ? 2u * PIPA_VS_PERIOD_120 : PIPA_VS_PERIOD_120', '2u * PIPA_VS_PERIOD_120'),
    ('next: the base way, a period after each expiry', '    v->deadline += v->period;\n    while', '    v->deadline = now + v->period;\n    while'),
    ('next: snap is not obeyed', 'if (snap || v->deadline == 0u || ', 'if (v->deadline == 0u || '),
    ('next: the first call', 'if (snap || v->deadline == 0u || ', 'if (snap || '),
    ('next: never begins again', ' || now > v->deadline + PIPA_VS_LOST * v->period) {', ') {'),
    ('next: begins again at three periods', 'now > v->deadline + PIPA_VS_LOST * v->period', 'now >= v->deadline + PIPA_VS_LOST * v->period'),
    ('next: begins again after one period', '#define PIPA_VS_LOST            3u', '#define PIPA_VS_LOST            1u'),
    ('next: missed ticks are bunched', '    while (v->deadline < now + PIPA_VS_MIN_AHEAD) {\n        v->deadline += v->period;\n        v->skipped++;\n    }\n', ''),
    ('next: a tick in the past', 'while (v->deadline < now + PIPA_VS_MIN_AHEAD) {', 'while (v->deadline + v->period < now + PIPA_VS_MIN_AHEAD) {'),
    ('next: 1 ms is too near', 'while (v->deadline < now + PIPA_VS_MIN_AHEAD) {', 'while (v->deadline <= now + PIPA_VS_MIN_AHEAD) {'),
    ('next: nearer than 1 ms', '#define PIPA_VS_MIN_AHEAD       10000ull', '#define PIPA_VS_MIN_AHEAD       5000ull'),
    ('next: skips are not counted', '        v->skipped++;\n', ''),
]


def build(header, tmp, name):
    d = pathlib.Path(tmp) / name
    d.mkdir()
    (d / 'disp_pipa_vsync.h').write_text(header, encoding='utf-8', newline='\n')
    exe = d / 't.exe'
    r = subprocess.run([CC, '-std=c11', '-O1', '-g', '-w', '-I', str(d), '-o', str(exe), str(TEST)], capture_output=True)
    if r.returncode:
        return 'NOT BUILT', (r.stdout + r.stderr).decode('utf-8', 'replace')[-1500:]
    try:
        r = subprocess.run([str(exe)], capture_output=True, timeout=120)
    except subprocess.TimeoutExpired:
        return 'RED', 'longer than 120 s'
    return ('GREEN' if r.returncode == 0 else 'RED'), (r.stdout + r.stderr).decode('utf-8', 'replace')[-1500:]


def main():
    text = SRC.read_text(encoding='utf-8')
    bad = []
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        state, out = build(text, tmp, 'asis')
        print('as it is: %s  %s' % (state, out.strip().splitlines()[-1] if out.strip() else ''))
        if state != 'GREEN':
            print(out)
            sys.exit(1)
        jobs = []
        for i, (name, old, new) in enumerate(M):
            if text.count(old) != 1:
                bad.append('%s: its text is there %d times' % (name, text.count(old)))
                continue
            jobs.append((name, text.replace(old, new), 'm%03d' % i))
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 2) as ex:
            for (name, _, _), (state, out) in zip(jobs, ex.map(lambda j: build(j[1], tmp, j[2]), jobs)):
                if state != 'RED':
                    bad.append('%s: %s' % (name, state))
                    if state == 'NOT BUILT':
                        print(out)
    print('%d mutants, %d not caught' % (len(M), len(bad)))
    for b in bad:
        print('NOT CAUGHT: ' + b)
    if len(sys.argv) > 1 and sys.argv[1] == '--list':
        for name, _, _ in M:
            print('  ' + name)
    sys.exit(1 if bad else 0)


main()
