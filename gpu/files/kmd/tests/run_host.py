#!/usr/bin/env python3
"""run_host.py [-j N] [-k] [NAME ...]   the host tests of this driver, each in its own process, with address and
undefined-behaviour sanitizers.  CC chooses the compiler (clang).  On Windows: CC=x86_64-w64-mingw32-clang of llvm-mingw.
Without a name: all.  base: the 15 that came with the driver.  Exit code 0: every one of them was built and passed."""
import argparse, concurrent.futures, os, pathlib, re, subprocess, sys, tempfile, time

HERE = pathlib.Path(__file__).resolve().parent
WIN = os.name == 'nt'
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-fno-omit-frame-pointer']
WARN = ['-Wall', '-Wextra']

# name -> further sources, further options
BASE = {
    'test_disp_cursor_host': (['../src/disp_mpo.c', '../src/dp.c'], []),
    'test_disp_flip_sync_host': ([], []),
    'test_disp_mpo_host': (['../src/disp_mpo.c'], []),
    'test_disp_rotate_host': ([], []),
    'test_disp_ubwc_host': (['../src/disp_mpo.c', '../src/dp.c'], []),
    'test_dp_linux1to1_host': (['../src/dp.c'], ['-Wl,--stack,8388608'] if WIN else []),
    'test_eng_blt_fast_host': ([], ['-pthread', '-static'] if WIN else ['-pthread']),
    'test_eng_fence_order_host': ([], []),
    'test_hw_teardown_rundown_host': ([], ['-pthread', '-static'] if WIN else ['-pthread']),
    'test_mainline_perf_host': (['../src/a740_sched.c'], []),
    'test_msm_present_host': ([], []),
    'test_thermal_profile_host': (['../src/a740_sched.c'], []),
}
BASE_PY = ['test_submit_waits', 'test_vidmm', 'test_vsync', 'test_disp_rotation_hold']
OURS = {
    'test_pipa_gate_host': ([], ['-DPIPA_HOST_TEST', '-fshort-wchar']),
    'test_pipa_vsync_host': ([], []),
}
OURS_PY = ['test_pipa_vsync']
# Without NEON this copy reads 8 bytes at any address: allowed for the machine, not by C.  On ARM64 it is not this code.
BASE['test_eng_blt_fast_host'][1].append('-fno-sanitize=alignment')


def run(cmd, seconds):
    try:
        r = subprocess.run(cmd, cwd=HERE, capture_output=True, timeout=seconds, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'PYTHONUTF8': '1'})
        return r.returncode, (r.stdout + r.stderr).decode('utf-8', 'replace')
    except subprocess.TimeoutExpired as e:
        return 124, 'longer than %d s\n%s' % (seconds, (e.stdout or b'').decode('utf-8', 'replace')[-2000:])


def one(name, tmp):
    t = time.time(); cc = os.environ.get('CC', 'clang')
    if name in BASE_PY + OURS_PY:
        rc, out = run([sys.executable, '-I', name + '.py'], 300)
        return name, rc, out, '', time.time() - t
    more, opt = {**BASE, **OURS}[name]; exe = str(pathlib.Path(tmp) / (name + '.exe'))
    rc, out = run([cc, '-std=c11', '-O1', '-g', *WARN, *SAN, '-I.', '-I../src', '-I..', '-o', exe, name + '.c', *more, *opt] + ([] if WIN else ['-lm']), 240)
    warn = str(len(re.findall('warning:', out)))
    if rc: return name, rc, 'NOT BUILT\n' + out, warn, time.time() - t
    rc, out = run([exe], 240)
    return name, rc, out, warn, time.time() - t


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('names', nargs='*'); p.add_argument('-j', type=int, default=os.cpu_count() or 2); a = p.parse_args()
    known = [*BASE, *BASE_PY, *OURS, *OURS_PY]; names = []
    for n in a.names or ['all']: names += {'all': known, 'base': [*BASE, *BASE_PY], 'ours': [*OURS, *OURS_PY]}.get(n, [n])
    if [n for n in names if n not in known]: sys.exit('STOP: no such test in %s' % ', '.join(names))
    there = {f.stem for f in HERE.glob('test_*') if f.suffix in ('.c', '.py')}
    bad = ['%s has no line in run_host.py' % n for n in sorted(there - set(known))]     # a test nobody runs is no test
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp, concurrent.futures.ThreadPoolExecutor(a.j) as ex:
        for name, rc, out, warn, sec in ex.map(lambda n: one(n, tmp), names):
            last = [l for l in out.splitlines() if l.strip()][-1:] or ['']
            print('%-4s %-32s %5.1f s  %s%s' % ('ok' if rc == 0 else 'RED', name, sec, '%s warnings  ' % warn if warn not in ('', '0') else '', last[0][:110]), flush=True)
            if rc: bad.append(name); print('\n'.join('     | ' + l for l in out.splitlines()[:40]), flush=True)
    print('%d of %d passed' % (len(names) - len([b for b in bad if b in names]), len(names)))
    for b in bad: print('RED: ' + b)
    sys.exit(1 if bad else 0)


main()
