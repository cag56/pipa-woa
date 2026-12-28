#!/usr/bin/env python3
"""run_wd.py TOOLS all | CASE [N [M]] | mutants [PART/PARTS or a pattern of names] | build | same REVISION | pack DIR    the whole driver, its real sources, as a program on Windows for ARM64.
WD_ARCH=x64 in the environment: the same sources and cases as a program for x64, to run on a laptop.  What that does NOT prove is listed in
wd/fk_shim.h under _M_AMD64: it is the logic of the driver, not its ARM64 code.  WD_JOBS=N: at most N at a time (default: all processors).
same REVISION: the register writes, calls and GMU messages of kmd/src of that revision and of this one, with MaxGpuLevel absent, 1 and 5 in both; any difference is red.  WD_OUT=x: another output
folder, for two runs at a time.  pack DIR: the ARM64 programs and a script into DIR, to run all cases on an ARM64 Windows in user mode (see wd/README-tablet.txt there).
TOOLS is what toolchain.py makes (clang 18.1.8, WDK 10.0.26100).  wd/: the kernel, dxgkrnl and the Adreno 650 it runs on (fk.h says how).
Every case is a process of its own: the state of the driver lives as long as the process.  Exit code 0: all green (mutants: all seen)."""
import concurrent.futures, hashlib, os, pathlib, re, shutil, subprocess, sys, tempfile, time

HERE = pathlib.Path(__file__).resolve().parent; KMD = HERE.parent
DRIVER = 'ddi hw disp disp_mpo dp eng msm a740_sched log pipa pipa_watch'.split()
INSTEAD = {'disp': 'wd_disp', 'pipa': 'wd_pipa'}        # these two are included by a file of the test
WORLD = ['fk_kernel', 'fk_dxgk', 'fk_hw', 'wd_main']
CASES = [('poweroff', 0, [0]), ('start', 1, [0]), ('protect', 1, [0]), ('gate', 0, [0]), ('hang', 1, [0, 1]), ('reset', 0, [0]), ('first', 0, [0]), ('sensor', 0, [0]), ('watch', 0, [0]), ('ones', 0, [0]), ('again', 0, [0]), ('reload', 0, [0]), ('stuck', 0, [0]), ('trust', 0, [0]), ('noted', 0, [0]), ('stuck-run', 0, [0]), ('votes', 1, [0]),
         ('lines', 0, [0]), ('words', 0, [0]), ('warm', 0, [0]), ('gmu', 0, [0, 1]), ('screen', 0, [0, 1, 2, 3]),
         ('vsync', 0, [0]), ('copies', 0, [0]), ('fault', 0, [0]), ('turn', 0, [0]), ('evict', 0, [0]), ('params', 0, [0]), ('copy', 0, [0]), ('flip', 0, [0]), ('rate', 0, [0]), ('pagetable', 0, [0]), ('race-submit', 0, [0, 2]), ('race-temp', 0, [0, 1, 2, 3]), ('race-fence', 0, [0, 1, 2, 3, 4]), ('race-warm', 0, [0, 1, 2, 3]), ('race-level', 0, [0, 1, 2, 3, 4, 5]),
         ('level', 0, [0]), ('level-start', 0, [0]), ('level-no', 0, [0]), ('level-gmu', 0, [0, 1, 2]), ('level-pll', 0, [0, 1]), ('level-stop', 0, [0, 1]), ('level-warm', 0, [0]), ('poweroff-level', 0, [0]), ('race-poweroff', 0, [1, 3, 5, 9]), ('race-poweroff-read', 0, [1, 3, 5, 7, 9, 13]), ('stop-wait', 0, [0, 1, 2, 4, 5, 6])]      # name, steps (0: until exit code 10), M
MAPS = {}
KERNEL32 = 'VirtualAlloc VirtualFree VirtualProtect GetStdHandle WriteFile ExitProcess ConvertThreadToFiber CreateFiberEx SwitchToFiber GetModuleHandleA AddVectoredExceptionHandler GetCommandLineA CreateThread OpenThread GetCurrentThreadId SuspendThread GetThreadContext Sleep'
NTDLL = ('memcpy memset memmove memcmp strlen wcslen strcmp strncmp strstr wcscmp _wcsicmp _wcsnicmp _stricmp _strnicmp _vsnprintf _vsnwprintf _snprintf __C_specific_handler __chkstk '
         'RtlInitUnicodeString RtlCompareMemory RtlCopyUnicodeString RtlEqualUnicodeString RtlCompareUnicodeString RtlInitAnsiString RtlUnicodeStringToAnsiString RtlFreeAnsiString RtlFreeUnicodeString RtlRandomEx')
X64 = os.environ.get('WD_ARCH', '') == 'x64'
JOBS = int(os.environ.get('WD_JOBS', '0')) or os.cpu_count()
F = (('--target=x86_64-pc-windows-msvc' if X64 else '--target=aarch64-pc-windows-msvc') + ' /nologo /c /kernel /O2 /GS- /Gy /W2 -Wno-microsoft-anon-tag -Wno-pragma-pack -Wno-ignored-pragma-intrinsic -Wno-unknown-pragmas -Wno-nonportable-include-path '
     '-Wno-ignored-attributes -Wno-unused-function -Wno-unused-variable -Wno-inconsistent-dllimport -Wno-macro-redefined -Wno-empty-body -Wno-sizeof-array-div -fms-compatibility-version=19.40 ' + ('/D_AMD64_ /DAMD64' if X64 else '/D_ARM64_ /DARM64') + ' /D_WIN64 /D_KERNEL_MODE /DWINNT=1 '
     '/D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 /DNTDDI_VERSION=0x0A000010 /DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1 /D_USE_DECLSPECS_FOR_SAL=0 -D__ptr32= -D__ptr64= /X').split()


# WD_ARCH=x64 only: the three assembly blocks of disp.c become plain C in a copy of the sources; the driver's files are not touched.
X64_STANDINS = [
    ('disp.c', re.compile(r'    __asm__ __volatile__\("dsb sy" ::: "memory"\);\n'), '    /* x64 stand-in: no barrier */\n', 2),
    ('disp.c', re.compile(r'        __asm__ __volatile__\(\n            "1:\\n"\n.*?"cc", "memory"\n        \);\n', re.S),
     '        /* x64 stand-in for the ARM64 copy loop */\n        RtlCopyMemory(Dst, Src, blocks << 7); Dst += blocks << 7; Src += blocks << 7; blocks = 0;\n', 1),
]


def standins(kmd):       # kmd: a copy
    for f, old, new, count in X64_STANDINS:
        p = kmd / 'src' / f; t = p.read_bytes().decode('utf-8').replace('\r\n', '\n'); t, n = old.subn(new, t)
        if n != count: sys.exit('x64 stand-in: %s has the place %d times, not %d' % (f, n, count))
        p.write_bytes(t.encode('utf-8'))


def run(a, **k): return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace', **k)


def compile_(tools, kmd, out, name):
    wd = kmd / 'tests/wd'
    src = wd / (INSTEAD.get(name, name) + '.c') if name in INSTEAD or name in WORLD else kmd / 'src' / (name + '.c')
    shim = (['/FI' + str(wd / 'fk_x64.h')] if X64 else []) if name in WORLD and name != 'wd_main' else ['/FI' + str(wd / 'fk_shim.h')]
    inc = tools / 'inc'
    r = run([tools / 'bin/clang-cl.exe', *F, *shim, *(['/DFK_LOG'] if name == 'log' else []), *(['/DFK_DRIVER'] if name in DRIVER else []), '/I' + str(kmd), '/I' + str(kmd / 'src'), '/I' + str(wd),
             '/imsvc', inc / 'km', '/imsvc', inc / 'km/crt', '/imsvc', inc / 'shared', src, '/Fo' + str(out / (name + '.obj'))])
    return '' if r.returncode == 0 else '\n'.join(x for x in (r.stdout + r.stderr).splitlines() if 'error' in x)[:3000] or 'clang ended with %d' % r.returncode


def link(tools, objs, libs, exe):
    r = run([tools / 'bin/lld-link.exe', '/nologo', '/machine:x64' if X64 else '/machine:arm64', '/subsystem:console', '/entry:WdEntry', '/nodefaultlib', '/ignore:4217', '/ignore:4049', '/ignore:4286', '/opt:noref,noicf', '/map:' + str(exe) + '.map', '/out:' + str(exe),
             '/errorlimit:0', *objs, *libs])
    return '' if r.returncode == 0 else '\n'.join(x for x in (r.stdout + r.stderr).splitlines() if 'error' in x)[:9000] or 'lld-link ended with %d' % r.returncode


def libraries(tools, out):
    libs = []
    for dll, names in (('kernel32', KERNEL32), ('ntdll', NTDLL)):
        (out / (dll + '.def')).write_text('LIBRARY %s.dll\nEXPORTS\n%s\n' % (dll, '\n'.join(names.split())))
        r = run([tools / 'bin/lld-link.exe', '/lib', '/machine:x64' if X64 else '/machine:arm64', '/def:' + str(out / (dll + '.def')), '/out:' + str(out / (dll + '.lib'))])
        if r.returncode: sys.exit('import library: ' + r.stdout + r.stderr)
        libs.append(out / (dll + '.lib'))
    return libs


def build(tools, kmd, out, only=None, base=None):       # only: these files again, the other objects from base
    todo = only or DRIVER + WORLD
    with concurrent.futures.ThreadPoolExecutor(JOBS) as ex: bad = [(n, e) for n, e in zip(todo, ex.map(lambda n: compile_(tools, kmd, out, n), todo)) if e]
    if bad: return '\n'.join('%s:\n%s' % x for x in bad)
    objs = [(out if n in todo else base) / (n + '.obj') for n in DRIVER + WORLD]
    return link(tools, objs, libraries(tools, out) if base is None else [base / 'kernel32.lib', base / 'ntdll.lib'], out / 'wd.exe')


def names(exe, text):          # "  at RVA": the function of the map
    if '\n  at ' not in text: return text
    if exe not in MAPS: MAPS[exe] = sorted((int(m[2], 16) - 0x140000000, m[1]) for m in re.finditer(r'^ [0-9a-f]{4}:[0-9a-f]{8} +(\S+) +([0-9a-f]{16}) ', pathlib.Path(str(exe) + '.map').read_text(errors='replace'), re.M))
    def one(m):
        a = int(m[1], 16); below = [x for x in MAPS[exe] if x[0] <= a]
        return '  at %s+0x%x' % (below[-1][1], a - below[-1][0]) if below and a < 0x4000000 else m[0]
    return re.sub(r'^  at ([0-9a-f]+)$', one, text, flags=re.M)


def case(exe, name, n, m, verbose=False):
    try: r = run([exe, *(['-v'] if verbose else []), name, n, m], timeout=60)
    except subprocess.TimeoutExpired as e: return -1, (e.stdout or b'').decode('utf-8', 'replace')[-3000:] + '\nNO END after 60 s'
    return r.returncode, names(exe, r.stdout + r.stderr)


def tail(text, n=45): return '\n'.join('    ' + x for x in text.splitlines()[-n:])


def steps(exe, name, count, ms, stop=False):            # yields (n, m, code, text); with exit code 10 the case has no more steps
    bad = 0
    for m in ms:
        n = 1 if name.startswith('race') else 0
        while n < 400:
            code, text = case(exe, name, n, m)
            if code == 10: break
            yield n, m, code, text
            bad += code != 0
            if bad and (stop or bad > (30 if count == 0 and not name.startswith('race') else 1)): return
            n += 1
            if count and n >= count: break


def every(exe):
    def one(c): t = time.time(); return list(steps(exe, *c)), time.time() - t
    red = 0
    with concurrent.futures.ThreadPoolExecutor(JOBS) as ex:
        for (name, _, _), (all_, t) in zip(CASES, ex.map(one, CASES)):
            bad = [x for x in all_ if x[2]]
            print('%-5s %-11s %d of %d steps, %.0f s' % ('RED' if bad or not all_ else 'green', name, len(all_) - len(bad), len(all_), t), flush=True)
            for n, m, code, text in bad: print('  %s %d %d: exit code %d (%#x)\n%s' % (name, n, m, code, code & 0xFFFFFFFF, tail(text)), flush=True)
            red += bool(bad) or not all_
    print('%d of %d cases green' % (len(CASES) - red, len(CASES))); return red


# ---- faults ----  name, cases that must go red ('' = must stay green), then (file, old, new) once or more; old must be there exactly once
RESTART = '''
BOOLEAN HwMutantRestart(VOID)
{
    BOOLEAN ok;
    (void)HwRecover();
    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    g_HwInitFailed = g_HwWedged = FALSE; g_HwDead = FALSE;
    ok = HwStartLocked();
    KeReleaseMutex(&g_HwLock, FALSE);
    return ok;
}
'''
AGAIN = [('hw.c', '\nVOID HwPipaKill(ULONG Why)\n', RESTART + '\nVOID HwPipaKill(ULONG Why)\n'), ('adreno740.h', 'BOOLEAN   HwRecover(VOID);', 'BOOLEAN   HwRecover(VOID); BOOLEAN HwMutantRestart(VOID);'),
         ('pipa.c', 'if (!g_Allowed || g_Claimed || PipaDead()) {\n        return FALSE;', 'if (g_Claimed) return TRUE;\n    if (!g_Allowed) {\n        return FALSE;'),
         ('hw.c', '    if (g_HwInitFailed || g_HwWedged || PipaDead()) return FALSE;', '    if (g_HwInitFailed || g_HwWedged) return FALSE;')]
CP = '    if (!ProgramA740AndStartCpLocked(fwBuf)) goto fail;'
RECOVER = '        HwStopLockedEx(TRUE);\n        g_HwWedged = TRUE;\n'
MUTANTS = [
    ('0xF810 = 0 written directly at the start', 'start', ('hw.c', CP, '    W32(g_Kgsl, 0xF810u * 4u, 0u);\n' + CP)),
    ('0xF810 through KgslW32: the guard drops it', '', ('hw.c', CP, '    KgslW32(0xF810u, 0u);\n' + CP)),
    ('0xF810 through KgslW32 without the guard', 'start', ('hw.c', CP, '    KgslW32(0xF810u, 0u);\n' + CP), ('hw.c', '    if (PipaGpuRegDenied(dw)) return;\n', '')),
    ('0xF400 written at the stop', 'start', ('hw.c', '    HwFencePollStop();\n    HaltCpLocked();\n', '    HwFencePollStop();\n    if (g_Kgsl) W32(g_Kgsl, 0xF400u * 4u, 0u);\n    HaltCpLocked();\n')),
    ('the interrupt mask is written as it is', 'start', ('hw.c', '    if (!PIPA_GPU_IRQ && dw == 0x0038u) v = 0u;\n', '')),
    ('PIPA_GPU_IRQ 1', 'start', ('adreno740.h', '#define PIPA_GPU_IRQ 0 ', '#define PIPA_GPU_IRQ 1 ')),
    ('HwRecover starts again at the end', 'hang reset first', *AGAIN, ('hw.c', RECOVER, RECOVER + '        g_HwInitFailed = g_HwWedged = FALSE; (VOID)HwStartLocked();\n')),
    ('HwRecover says it worked', 'hang first', ('hw.c', '        LogFlush();\n    }\n    return FALSE;\n}\n\n', '        LogFlush();\n    }\n    return TRUE;\n}\n\n')),
    ('HwRecover before the start leaves no mark', 'first', ('hw.c', '    g_HwDead = TRUE;\n    g_HwWedged = TRUE;\n    g_HwInitFailed = TRUE;', '    if (g_HwReady) g_HwDead = g_HwWedged = g_HwInitFailed = TRUE;'), ('hw.c', RECOVER, '        HwStopLockedEx(TRUE);\n')),
    ('restart: wait for a fence', 'hang', *AGAIN, ('hw.c', '        if (KeGetCurrentIrql() == PASSIVE_LEVEL) {\n            (void)HwRecover();', '        if (KeGetCurrentIrql() == PASSIVE_LEVEL) {\n            (void)HwMutantRestart();')),
    ('restart: HwPipaKill', 'hang reset first', *AGAIN, ('hw.c', '    PipaGpuDied(Why);\n    (void)HwRecover();', '    PipaGpuDied(Why);\n    (void)HwMutantRestart();')),
    ('restart: submit', 'race-submit', *AGAIN, ('msm.c', '|| !HwRecover()) {', '|| !HwMutantRestart()) {')),
    ('restart: ResetFromTimeout', 'hang reset', *AGAIN, ('ddi.c', '    if (HwReady() || HwWedged()) {\n        (void)HwRecover();', '    if (HwReady() || HwWedged()) {\n        (void)HwMutantRestart();')),
    ('restart: RestartFromTimeout', 'hang', *AGAIN, ('ddi.c', '    if (!HwReady() || HwWedged()) {\n        (void)HwRecover();', '    if (!HwReady() || HwWedged()) {\n        (void)HwMutantRestart();')),
    ('restart: ResetEngine', 'hang', *AGAIN, ('ddi.c', '    if (HwWedged() && KeGetCurrentIrql() == PASSIVE_LEVEL) {\n        (void)HwRecover();', '    if (HwWedged() && KeGetCurrentIrql() == PASSIVE_LEVEL) {\n        (void)HwMutantRestart();')),
    ('no reference: first look of a wait', 'race-fence', ('hw.c', '    if (WedgeOnTimeout && g_HwReady && HwAcquireMemRef()) {', '    if (WedgeOnTimeout && g_HwReady) {'), ('hw.c', '            hasProgSnap    = TRUE;\n            (void)HwKeepaliveVote(FALSE);\n        }\n        HwReleaseMemRef();\n', '            hasProgSnap    = TRUE;\n            (void)HwKeepaliveVote(FALSE);\n        }\n')),
    ('no reference: look at the end of the time', 'race-fence', ('hw.c', '                    g_HwReady && HwAcquireMemRef()) {       /*', '                    g_HwReady) {       /*'), ('hw.c', '                        snap = TRUE;\n                    }\n                    HwReleaseMemRef();\n', '                        snap = TRUE;\n                    }\n')),
    ('no reference: last look before HwRecover', 'race-fence', ('hw.c', '        if (g_HwReady && HwAcquireMemRef()) {               /*', '        if (g_HwReady) {               /*'), ('hw.c', '          HwReleaseMemRef();                                /* before HwRecover: its stop waits for all references */\n', '')),
    ('the reference is kept over HwRecover', 'hang race-fence', ('hw.c', '          HwReleaseMemRef();                                /* before HwRecover: its stop waits for all references */\n', '')),
    ('no reference: HwReadTsens', 'race-temp', ('hw.c', '    if (!g_HwReady || !HwAcquireMemRef()) return 0u;\n    {\n', '    if (!g_HwReady) return 0u;\n    {\n'), ('hw.c', '            StallUs(100u);\n        }\n    }\n    HwReleaseMemRef();\n    return result;', '            StallUs(100u);\n        }\n    }\n    return result;')),
    ('the stop does not wait for the readers', 'race-fence race-temp', ('hw.c', '        ExWaitForRundownProtectionRelease(&g_HwMemRundown);\n        g_HwMemRundownArmed = FALSE;\n    }\n    safeFreeCb0', '        g_HwMemRundownArmed = FALSE;\n    }\n    safeFreeCb0')),
    ('the heat before the start is only written down', 'sensor', ('ddi.c', '        if (heat != PipaDeadNo) {\n            PipaGpuDied(heat);', '        if (0) {')),
    ('the heat is looked at after the start', 'sensor', ('ddi.c', '        ULONG heat = PipaWatchTempCheck();\n', '        ULONG heat = HwStart() ? PipaWatchTempCheck() : PipaDeadStart;\n')),
    ('only the first sensor', 'sensor watch', ('pipa_watch.c', '    for (i = 0; i < 2u; i++) {\n        ULONG v;', '    for (i = 0; i < 1u; i++) {\n        ULONG v;')),
    ('a sensor without a value is left out', 'sensor watch', ('pipa_watch.c', '        if (t == PIPA_NO_TEMP) {\n            return PIPA_NO_TEMP;\n        }\n', '        if (t == PIPA_NO_TEMP) {\n            continue;\n        }\n')),
    ('the limit is 90 C', 'sensor watch', ('pipa_policy.h', '#define PIPA_HOT                850', '#define PIPA_HOT                900')),
    ('the watch only writes down that it is too hot', 'watch', ('pipa_watch.c', '            HwPipaKill((ULONG)heat);\n', '')),
    ('a blind watch goes on', 'watch', ('pipa_policy.h', 'return ++*blind >= PIPA_BLIND ?', 'return ++*blind >= 100u * PIPA_BLIND ?')),
    ('a fault of the bank is only written down', 'reset', ('pipa_watch.c', '            HwPipaKill(PipaDeadHang);\n', '')),
    ('the zap only if 0xF400 is not 0', 'trust', ('hw.c', '(for the record; not used)\\n", KgslR32(0xF400u));\n    {\n', '(for the record; not used)\\n", KgslR32(0xF400u));\n    if (KgslR32(0xF400u) != 0u) {\n')),
    ('the secure mode after the zap is not looked at', 'trust', ('hw.c', '!= 2u || KgslR32(0xF400u) != 0u ||\n', '!= 2u ||\n')),
    ('a no of TrustZone to the zap is no stop', 'trust', ('hw.c', '        if (r0 != 0 || r1 != 0) {\n            PipaGpuDied(PipaDeadSmc);\n            return FALSE;\n        }\n        g_ZapLoaded = TRUE;', '        g_ZapLoaded = TRUE;')),
    ('any answer of the two blocks is good', 'stuck stuck-run', ('hw.c', '    return prot != 0xFFFFFFFFu && (prot & 1u) != 0u && sctlr != 0xFFFFFFFFu && (sctlr & 1u) != 0u;', '    return TRUE;')),
    ('the answer of the GPU is not looked at before the zap', 'stuck', ('hw.c', '    if (!HwPipaAnswersLocked()) {\n        LogPrint("hw: pipa: the GPU does not', '    if (0) {\n        LogPrint("hw: pipa: the GPU does not')),
    ('the watch does not ask whether the blocks answer', 'stuck-run', ('hw.c', '        if (!HwPipaAnswersLocked()) {\n            /*', '        if (0) {\n            /*')),
    ('a dead RSC is only written down', 'stuck noted', ('hw.c', '        if (seq0 == 0xFFFFFFFFu) {', '        if (0) {')),
    ('the RSC is asked to wake', 'start noted', ('hw.c', '    W32(g_Pdc, PDC_GPU_ENABLE_PDC, 0x80000001u);\n    DmbSy();\n', '    W32(g_Pdc, PDC_GPU_ENABLE_PDC, 0x80000001u);\n    DmbSy();\n    W32(g_Gmu, 0x24C1Cu, 2u);\n')),
    ('0x14730 comes after the firmware', 'start noted', ('hw.c', '    W32(g_Gmu, 0x14730u, 1u); /* GMU_GENERAL_7 (0x1f9cc): TCM retention */\n', ''), ('hw.c', '    LogPrint("hw: [3e] a650_gmu.bin loaded', '    W32(g_Gmu, 0x14730u, 1u);\n    LogPrint("hw: [3e] a650_gmu.bin loaded')),
    ('the update bit of the GMU clock is not looked at', 'noted', ('hw.c', '(R32(g_Gpucc, GPUCC_GMU_RCG_CMD) & 1u) != 0u || R32(', '0 || R32(')),
    ('a GMU clock of all ones is good', 'noted', ('hw.c', ' || R32(g_Gpucc, GPUCC_GMU_RCG_CMD + 4u) == 0xFFFFFFFFu) {', ') {')),
    ('dead is only in the memory of this load', 'reload', ('pipa.c', '        (VOID)DeadObject(TRUE);\n        (VOID)ClaimUnder(g_Service);\n', '')),
    ('dead is no permanent object', 'reload', ('pipa.c', '(Create ? OBJ_PERMANENT : 0)', '0')),
    ('StartDevice does not ask whether the GPU is dead', 'again', ('ddi.c', '    if (PipaDead()) {\n', '    if (0) {\n'), ('hw.c', '    if (g_HwInitFailed || g_HwWedged || PipaDead()) return FALSE;', '    if (g_HwInitFailed || g_HwWedged) return FALSE;'), ('pipa.c', '    if (!g_Allowed || g_Claimed || PipaDead()) {', '    if (!g_Allowed || g_Claimed) {'), ('pipa.c', '        (VOID)ClaimUnder(g_Service);\n', '')),
    ('all ones of a sensor are a temperature', 'ones', ('pipa_policy.h', ' || status == 0xFFFFFFFFu || t < PIPA_TEMP_MIN ||', ' || t < -400 ||')),
    ('CP_PROTECT_CNTL 3', 'protect', ('hw.c', 'KgslW32(0x084Fu, 0x0000000Bu);', 'KgslW32(0x084Fu, 0x00000003u);')),
    ('the last entry in slot 39', 'protect', ('hw.c', 'KgslW32(0x0850u + A650_PROTECT_SLOTS - 1u,', 'KgslW32(0x0850u + RTL_NUMBER_OF(kA650Protect) - 1u,')),
    ('0x1C800 is open', 'protect', ('hw.c', ' A650_PROT_NORDWR(0x1C800u, 0x1FFFu),', '')),
    ('one range is a page shorter', 'protect', ('hw.c', 'A650_PROT_NORDWR(0x0F000u, 0x0BFFu)', 'A650_PROT_NORDWR(0x0F000u, 0x07FFu)')),
    ('the protection comes after the CP runs', 'protect', ('hw.c', '    KgslW32(0x084Fu, 0x0000000Bu);\n', ''), ('hw.c', '    if (!PipaStage(PipaStGpuReady)) goto fail;\n', '    if (!PipaStage(PipaStGpuReady)) goto fail;\n    KgslW32(0x084Fu, 0x0000000Bu);\n')),
    ('the start votes for (6, 1)', 'votes', ('hw.c', 'hfiMsg[0] = 1u; hfiMsg[1] = startLevel; hfiMsg[2] = 0u;\n        if (!PipaVoteAllowed(hfiMsg[1], hfiMsg[2], g_PipaLevelMax) ||', 'hfiMsg[0] = 1u; hfiMsg[1] = 6u; hfiMsg[2] = 1u;\n        if (')),
    ('the frequency thread runs, its votes are refused', '', ('hw.c', '    if (ok) HwFencePollStart();\n', '    if (ok) { HwFencePollStart(); HwDcvsThreadStart(); }\n')),
    ('the frequency thread runs and may vote', 'votes', ('hw.c', '    if (ok) HwFencePollStart();\n', '    if (ok) { HwFencePollStart(); HwDcvsThreadStart(); }\n'), ('pipa_policy.h', '    return gpuLevel >= 1u && gpuLevel <= maxLevel && maxLevel <= PIPA_LEVEL_TOP && bwLevel == 0u;', '    (void)gpuLevel; (void)bwLevel; (void)maxLevel; return 1;')),
    ('N1: other pages, the old mapping stays', 'pagetable', ('ddi.c', '                        if (changes) {\n', '                        if (0) {\n')),
    ('N2: invalidation without hAllocation is not seen', 'pagetable', ('ddi.c', '                if (found != NULL) {\n                    AllocUnmapPt(found);\n', '                if (found != NULL) {\n')),
    ('60 Hz: the register says 120 to the vsync timer', 'rate', ('disp.c', '    g_TargetHz = SHENG_BOOT_HZ;\n', '    g_TargetHz = 120;\n')),
    ('60 Hz: the panel counts as 120', 'rate', ('disp.c', '    g_DispStarted = TRUE;\n    g_TimerResSet = FALSE;\n    g_HwPanelHz = SHENG_BOOT_HZ;\n', '    g_DispStarted = TRUE;\n    g_TimerResSet = FALSE;\n    g_HwPanelHz = 120u;\n')),
    ('60 Hz: the monitor offers 120', 'rate', ('disp.c', 'NTSTATUS DispRecommendMonitorModes(const DXGKARG_RECOMMENDMONITORMODES *A)\n{\n    const DXGK_MONITORSOURCEMODESET_INTERFACE *ifm;\n    const UINT kHz[2] = { SHENG_BOOT_HZ,', 'NTSTATUS DispRecommendMonitorModes(const DXGKARG_RECOMMENDMONITORMODES *A)\n{\n    const DXGK_MONITORSOURCEMODESET_INTERFACE *ifm;\n    const UINT kHz[2] = { 120u,')),
    ('60 Hz: the target offers 120', 'rate', ('disp.c', '    const D3DKMDT_VIDPN_TARGET_MODE *pinned = NULL;\n    NTSTATUS st;\n    const UINT kHz[2] = { SHENG_BOOT_HZ,', '    const D3DKMDT_VIDPN_TARGET_MODE *pinned = NULL;\n    NTSTATUS st;\n    const UINT kHz[2] = { 120u,')),
    ('60 Hz: the EDID says 120', 'rate', ('disp.c', '        if (SHENG_BOOT_HZ == 60u) {', '        if (0) {')),
    ('a rate of Windows is taken over', 'rate', ('disp.c', '        UNREFERENCED_PARAMETER(Hz);\n        return FALSE;\n', '        UNREFERENCED_PARAMETER(Hz);\n        return TRUE;\n')),
    ('the copy leaves out the last bytes of a row', 'copies', ('disp.c', '    SIZE_T rem = Bytes & 127u;', '    SIZE_T rem = Bytes & 126u;')),
    ('VsyncSchedule is not read', 'vsync', ('disp.c', 'g_PipaVsOn = PipaParam(L"VsyncSchedule", 0u) == 1u ? TRUE : FALSE;', 'g_PipaVsOn = FALSE;')),
    ('no VsyncSchedule is 1', 'vsync', ('disp.c', 'PipaParam(L"VsyncSchedule", 0u) == 1u', 'PipaParam(L"VsyncSchedule", 1u) == 1u')),
    ('any VsyncSchedule but 0 is 1', 'vsync', ('disp.c', 'PipaParam(L"VsyncSchedule", 0u) == 1u', 'PipaParam(L"VsyncSchedule", 0u) != 0u')),
    ('VsyncSchedule: a period after each expiry', 'vsync', ('disp_pipa_vsync.h', '    v->deadline += v->period;\n    while', '    v->deadline = now + v->period;\n    while')),
    ('VsyncSchedule: always 120', 'vsync', ('disp.c', 'pipa_vs_init(&g_PipaVs, g_PipaBootHz);', 'pipa_vs_init(&g_PipaVs, 120u);')),
    # the lines above 305 MHz
    ('MaxGpuLevel is not read', 'lines', ('hw.c', 'g_PipaLevelMax = PipaMaxLevel(PipaParam(L"MaxGpuLevel", 1u),', 'g_PipaLevelMax = PipaMaxLevel(1u,')),
    ('no MaxGpuLevel is 525 MHz', 'lines votes', ('hw.c', 'g_PipaLevelMax = PipaMaxLevel(PipaParam(L"MaxGpuLevel", 1u),', 'g_PipaLevelMax = PipaMaxLevel(PipaParam(L"MaxGpuLevel", 5u),')),
    ('no SpeedBin counts as 2', 'lines', ('hw.c', 'g_PipaLevelMax = PipaMaxLevel(PipaParam(L"MaxGpuLevel", 1u), PipaParam(L"SpeedBin", 0xFFFFFFFFu));', 'g_PipaLevelMax = PipaMaxLevel(PipaParam(L"MaxGpuLevel", 1u), PipaParam(L"SpeedBin", 2u));')),
    ('587 and 670 MHz for every chip', 'lines', ('pipa_policy.h', ' && (speedBin == 1u || speedBin == 2u)) {', ') {')),
    ('587 and 670 MHz for speed bin 3', 'lines', ('pipa_policy.h', '(speedBin == 1u || speedBin == 2u)', '(speedBin >= 1u && speedBin <= 3u)')),
    ('587 and 670 MHz for speed bin 0', 'lines', ('pipa_policy.h', '(speedBin == 1u || speedBin == 2u)', '(speedBin <= 2u)')),
    ('6 and 7 without the bin become 525 MHz', 'lines', ('pipa_policy.h', '        return wanted;\n    }\n    return 1u;\n', '        return wanted;\n    }\n    return wanted == 6u || wanted == 7u ? 5u : 1u;\n')),
    ('a number too high is the highest line', 'lines', ('pipa_policy.h', '        return wanted;\n    }\n    return 1u;\n', '        return wanted;\n    }\n    return wanted > 7u ? 7u : 1u;\n')),
    ('the table has N rows instead of N + 1', 'lines votes', ('hw.c', 'hfiMsg[0] = g_PipaLevelMax + 1u; hfiMsg[1] = 2u;', 'hfiMsg[0] = g_PipaLevelMax; hfiMsg[1] = 2u;')),
    ('the table says 8 rows always', 'lines votes', ('hw.c', 'hfiMsg[0] = g_PipaLevelMax + 1u; hfiMsg[1] = 2u;', 'hfiMsg[0] = 8u; hfiMsg[1] = 2u;')),
    ('the last row is missing', 'lines votes', ('hw.c', '        for (ULONG i = 1u; i <= g_PipaLevelMax; i++) {\n            hfiMsg[2u', '        for (ULONG i = 1u; i < g_PipaLevelMax; i++) {\n            hfiMsg[2u')),
    ('every row has the voltage of the chosen line', 'lines', ('hw.c', 'hfiMsg[2u + 3u * i] = gxVote[i];', 'hfiMsg[2u + 3u * i] = gxVote[g_PipaLevelMax];')),
    ('525 MHz with the voltage of 490', 'lines', ('pipa_policy.h', '{ 525000u, 224u, 0x00E00406u }', '{ 525000u, 192u, 0x00C00305u }')),
    ('line 5 is 587 MHz', 'lines', ('pipa_policy.h', '{ 525000u, 224u, 0x00E00406u }', '{ 587000u, 224u, 0x00E00406u }')),
    ('the start votes for line 1 always', 'lines', ('hw.c', 'hfiMsg[0] = 1u; hfiMsg[1] = startLevel; hfiMsg[2] = 0u;', 'hfiMsg[0] = 1u; hfiMsg[1] = 1u; hfiMsg[2] = 0u;')),
    ('the start asks for a memory line', 'lines votes', ('hw.c', 'hfiMsg[0] = 1u; hfiMsg[1] = startLevel; hfiMsg[2] = 0u;\n        if (!PipaVoteAllowed(hfiMsg[1], hfiMsg[2], g_PipaLevelMax) ||', 'hfiMsg[0] = 1u; hfiMsg[1] = startLevel; hfiMsg[2] = 1u;\n        if (')),
    ('a foreign voltage word is only written down', 'words', ('hw.c', '            if (gxVote[i] != g_PipaLevels[i].Vote) {', '            if (0) {')),
    ('only the word of the chosen line is looked at', 'words', ('hw.c', '            if (gxVote[i] != g_PipaLevels[i].Vote) {', '            if (i == g_PipaLevelMax && gxVote[i] != g_PipaLevels[i].Vote) {')),
    ('a translation fault does not carry the mark of the hang', 'fault', ('hw.c', '        g_HwWedged = TRUE;      /* pipa: no restart, so', '        /* pipa: no restart, so')),
    ('a translation fault is not kept', 'fault', ('hw.c', '        InterlockedExchange(&g_TranslationFault, 1);\n        g_HwWedged = TRUE; ', '        g_HwWedged = TRUE; ')),
    ('the submit goes on after a translation fault', 'fault', ('hw.c', '    if (g_TranslationFault) {\n        /* Caller drops', '    if (0) {\n        /* Caller drops')),
    ('the watch does not see a fault that nobody answered', 'fault', ('hw.c', '    if (g_TranslationFault && !g_HwDead) {', '    if (0) {')),
    ('a second record is written over the first', 'fault', ('hw.c', '            if (!g_TranslationFault) HwDumpFaultStateLocked("stopped", errSnap);', '            HwDumpFaultStateLocked("stopped", errSnap);')),
    ('FSR 0x400 counts as a translation fault', 'fault', ('a740_sched.h', '(A740_RBBM_CP_HW_ERROR_IRQ | A740_RBBM_HANG_IRQ)) && (fsr & (1u << 1));', '(A740_RBBM_CP_HW_ERROR_IRQ | A740_RBBM_HANG_IRQ)) && fsr;')),
    ('a submit does not stop the GPU after the fault: only the watch does', 'fault', ('hw.c', '    if (g_TranslationFault && KeGetCurrentIrql() == PASSIVE_LEVEL)\n        (void)HwRecover();', '')),
    ('a translation fault starts the GPU again', 'fault', *AGAIN, ('hw.c', '    if (g_TranslationFault && KeGetCurrentIrql() == PASSIVE_LEVEL)\n        (void)HwRecover();', '    if (g_TranslationFault && KeGetCurrentIrql() == PASSIVE_LEVEL)\n        (void)HwMutantRestart();')),
    ('memory with an address of the GPU is swapped out', 'evict', ('msm.c', '    return IsListEmpty(&Bo->Maps) && IsListEmpty(&Bo->Vmas);', '    return IsListEmpty(&Bo->Maps);')),
    ('the tile memory is told at 1 MiB', 'params', ('msm.c', 'A->value = A740_GMEM_BASE; break;', 'A->value = 0x100000ULL; break;')),
    ('UCHE_GMEM_RANGE is written', 'params', ('hw.c', '    KgslW32(0x0E18u, 0x00000804u); /* UCHE_FILTER_CNTL */\n', '    KgslW32(0x0E18u, 0x00000804u); /* UCHE_FILTER_CNTL */\n    KgslW32(0x0E0Bu, 0x100000u);\n')),
    ('a late frame is an error of Present (PR 58)', 'copy', ('ddi.c', '            (void)MsmWaitPresentReady(c->Src, 250u);\n', '            if (!MsmWaitPresentReady(c->Src, 250u))\n                return HwWedged() ? STATUS_DEVICE_HARDWARE_ERROR : STATUS_IO_TIMEOUT;\n')),
    ('the copy of a late frame is dropped (PR 58)', 'copy', ('eng.c', '        (void)MsmWaitPresentReady(C->Src, 250u);', '        if (!MsmWaitPresentReady(C->Src, 250u)) return;')),
    ('Present does not wait for the frame', 'copy', ('ddi.c', '            (void)MsmWaitPresentReady(c->Src, 250u);\n', '')),
    ('Present waits a second', 'copy', ('ddi.c', '(void)MsmWaitPresentReady(c->Src, 250u);', '(void)MsmWaitPresentReady(c->Src, 1000u);')),
    ('a late flip is an error of Present', 'flip', ('ddi.c', '                    ULONG late = (ULONG)InterlockedIncrement(&g_LateFlips);\n', '                    ULONG late = (ULONG)InterlockedIncrement(&g_LateFlips);\n                    if (late) return STATUS_IO_TIMEOUT;\n')),
    ('a flip on a stopped GPU is an error of Present', 'flip', ('ddi.c', '                MsmMarkRedirected(srcAl->Bo);\n', '                if (HwWedged()) return STATUS_DEVICE_HARDWARE_ERROR;\n                MsmMarkRedirected(srcAl->Bo);\n')),
    ('a late flip is not marked for dwm', 'flip', ('ddi.c', '                MsmMarkRedirected(srcAl->Bo);\n', '                if (MsmTryPresentReady(srcAl)) MsmMarkRedirected(srcAl->Bo);\n')),
    ('flips on a stopped GPU count as late', 'flip', ('ddi.c', '!MsmWaitPresentReady(srcAl, 100u) && !HwWedged()) {', '!MsmWaitPresentReady(srcAl, 100u)) {')),
    ('a flip does not wait for the frame', 'flip', ('ddi.c', '!MsmWaitPresentReady(srcAl, 100u) && ', '!MsmTryPresentReady(srcAl) && ')),
    ('FlipLate is not written', 'flip', ('pipa_watch.c', '        PipaMark(L"FlipLate", TgLateFlips());', '')),
    ('every late flip is in the log', 'flip', ('ddi.c', 'late <= 8u || (late & 255u) == 0u', 'late != 0u')),
    ('the turn holds nothing', 'turn', ('disp.c', '    if (!g_DispStarted || !g_RotationTimer || g_Tgt0PathOff ||', '    if (1 || !g_DispStarted || !g_RotationTimer || g_Tgt0PathOff ||')),
    ('the old picture stays without end', 'turn', ('disp.c', '    if (KeQueryInterruptTime() < (ULONGLONG)until) return TRUE;', '    if (1) return TRUE;')),
    ('the old picture stays for 2 s', 'turn', ('disp.c', '(Empty ? 1250000LL : 5000000LL)', '(Empty ? 1250000LL : 20000000LL)')),
    ('nobody wakes the copy when the time is over', 'turn', ('disp.c', '        (void)ExSetTimer(g_RotationTimer, -(delay > 0 ? delay : 1LL), 0, NULL);', '        (void)delay;')),
    ('a black picture ends the hold', 'turn', ('disp.c', '    return !DispAllocHasUbwcHint(Al) && DispIsSampledBlack(Al);\n}\n\nstatic VOID DispAcknowledgePanelFlip', '    return FALSE;\n}\n\nstatic VOID DispAcknowledgePanelFlip')),
    ('a surface that is only bound is shown', 'turn', ('disp.c', '    if (g_RotationInput != ROTATION_PRESENT) return TRUE;', ''), ('disp.c', '    if (DispRotationHolding() && g_RotationInput != ROTATION_PRESENT) {', '    if (0) {')),
    ('a real picture does not end the hold', 'turn', ('disp.c', '    if (g_RotationUntil) DispEndRotationHold("release-replacement");', '')),
    ('the hold lives on through the screen off', 'turn', ('disp.c', '            DispEndRotationHold("release-power");\n', '')),
    ('the timer of the turn is not deleted at the stop', 'turn', ('disp.c', '    (void)ExDeleteTimer(g_RotationTimer, TRUE, TRUE, NULL);\n    g_RotationTimer = NULL;\n    DispDpPipelineDisable();', '    DispDpPipelineDisable();')),
    # another line while the GPU runs: LevelAsk
    ('no StartGpuLevel is line 1', 'level level-start', ('pipa_policy.h', 'maxLevel <= PIPA_LEVEL_OPEN ? maxLevel : 1u;', 'maxLevel <= PIPA_LEVEL_OPEN ? 1u : 1u;')),
    ('no StartGpuLevel is the ceiling, also 670 MHz', 'level level-start lines', ('pipa_policy.h', 'maxLevel <= PIPA_LEVEL_OPEN ? maxLevel : 1u;', 'maxLevel <= PIPA_LEVEL_TOP ? maxLevel : 1u;')),
    ('no StartGpuLevel is 525 MHz with a higher ceiling', 'level level-start lines', ('pipa_policy.h', 'maxLevel <= PIPA_LEVEL_OPEN ? maxLevel : 1u;', 'maxLevel <= PIPA_LEVEL_OPEN ? maxLevel : 5u;')),
    ('StartGpuLevel may be 6 and 7', 'level level-start', ('pipa_policy.h', 'wanted <= maxLevel && wanted <= PIPA_LEVEL_OPEN ? wanted', 'wanted <= maxLevel ? wanted')),
    ('StartGpuLevel 6 and 7 become 5', 'level level-start', ('pipa_policy.h', 'wanted <= maxLevel && wanted <= PIPA_LEVEL_OPEN ? wanted : 1u;', 'wanted <= maxLevel && wanted <= PIPA_LEVEL_OPEN ? wanted : maxLevel > 5u && wanted > 5u ? 5u : 1u;')),
    ('a StartGpuLevel above the ceiling is the ceiling', 'level level-start', ('pipa_policy.h', 'wanted <= PIPA_LEVEL_OPEN ? wanted : 1u;', 'wanted <= PIPA_LEVEL_OPEN ? wanted : maxLevel;')),
    ('StartGpuLevel is not read', 'level', ('hw.c', 'PipaStartLevel(PipaParam(L"StartGpuLevel", PIPA_LEVEL_NONE), g_PipaLevelMax)', 'g_PipaLevelMax')),
    ('LevelNow is the ceiling', 'level', ('hw.c', 'g_PipaLevelNow = startLevel;', 'g_PipaLevelNow = g_PipaLevelMax;')),
    ('the first four letters are not looked at', 'level-no', ('pipa_policy.h', '(word & 0xFFFF0000u) != PIPA_ASK_MAGIC || n == 0u', 'n == 0u')),
    ('number 0 is a number', 'level-no', ('pipa_policy.h', '(word & 0xFFFF0000u) != PIPA_ASK_MAGIC || n == 0u', '(word & 0xFFFF0000u) != PIPA_ASK_MAGIC')),
    ('a number counts twice', 'level-no', ('pipa_policy.h', 'if (n <= lastNumber)', 'if (n < lastNumber)')),
    ('any other number counts', 'level-no', ('pipa_policy.h', 'if (n <= lastNumber)', 'if (n == lastNumber)')),
    ('the last number is not kept', 'level-no', ('pipa_watch.c', '            g_Ask.Last = number; ', '            ')),
    ('lines 2..4 may be asked for', 'level-no', ('pipa_policy.h', '(l < PIPA_LEVEL_OPEN || l > PIPA_LEVEL_TOP)) {\n        return PipaAskGarbage;', '(l < 2u || l > PIPA_LEVEL_TOP)) {\n        return PipaAskGarbage;')),
    ('above the ceiling is only a jump', 'level-no', ('pipa_policy.h', '        if (l > maxLevel) {\n            return PipaAskCeiling;\n        }\n', '')),
    ('a command may jump over a station', 'level-no', ('pipa_policy.h', '        if (l != next) {', '        if (l < next) {')),
    ('a command up to where the GPU is', 'level-no', ('pipa_policy.h', '        if (l != next) {', '        if (l > next) {')),
    ('70.0 is cool enough', 'level-no', ('pipa_watch.c', 'Temp >= PIPA_COOL ? PipaAskHot', 'Temp > PIPA_COOL ? PipaAskHot')),
    ('up at 79 degrees', 'level-no', ('pipa_policy.h', '#define PIPA_COOL               700 ', '#define PIPA_COOL               800 ')),
    ('up only below 69.9', 'level-no', ('pipa_policy.h', '#define PIPA_COOL               700 ', '#define PIPA_COOL               699 ')),
    ('up without a temperature', 'level-no', ('pipa_watch.c', 'return Temp == PIPA_NO_TEMP ? PipaAskNoTemp : Temp >= PIPA_COOL', 'return Temp != PIPA_NO_TEMP && Temp >= PIPA_COOL')),
    ('up without a picture', 'level-no', ('pipa_watch.c', 'PipaAskHot : State != PipaShowPicture ? PipaAskNoPicture : 0u;', 'PipaAskHot : 0u;')),
    ('up in the dark', 'level-no', ('pipa_watch.c', 'PipaAskHot : State != PipaShowPicture ? PipaAskNoPicture : 0u;', 'PipaAskHot : State == PipaShowBlack ? PipaAskNoPicture : 0u;')),
    ('up although the clock cannot be read', 'level-no', ('pipa_watch.c', 'if (why == 0u && !HwPipaClockIs(now)) {', 'if (0) {')),
    ('a second command takes the place of the first', 'level', ('pipa_watch.c', 'why = g_Ask.Goes ? PipaAskBusy : lost', 'why = lost')),
    ('the command stays in the registry', 'level level-no', ('pipa_watch.c', '        PipaMark(L"LevelAsk", 0u);\n', '')),
    ('it does not matter that the command stays', 'level-no', ('pipa_watch.c', '            g_Ask.Deaf = TRUE;\n', '')),
    ('a command from before the start counts', 'level-no', ('pipa_watch.c', '    (VOID)AskTake(); ', '    '), ('pipa.c', 'L"LevelAsk", L"LevelAnswer"', 'L"LevelAnswer"')),
    ('two lines at once', 'level', ('pipa_watch.c', 'why = HwPipaLevelStep(now + 1u);', 'why = HwPipaLevelStep(now + 1u); if (why == PipaStepGood) why = HwPipaLevelStep(now + 2u);')),
    ('a jump over a line', 'level', ('hw.c', '(To == from + 1u && To <= g_PipaLevelMax', '(To > from && To <= g_PipaLevelMax'), ('pipa_watch.c', 'why = HwPipaLevelStep(now + 1u);', 'why = HwPipaLevelStep(g_Ask.Goal);')),
    ('done without a last look', 'level level-stop', ('pipa_watch.c', '    PipaMark(L"LevelSteps", ++g_Ask.Steps);\n', '    PipaMark(L"LevelSteps", ++g_Ask.Steps);\n    if (now + 1u == g_Ask.Goal) { AskEnd(PipaAskDone); return; }\n')),
    ('a silent GMU is no reason to go back', 'level-gmu', ('pipa_watch.c', '    if (why != PipaStepGood) {\n        AskEnd(why == PipaStepNoGpu ?', '    if (why != PipaStepGood && why != PipaStepSilent) {\n        AskEnd(why == PipaStepNoGpu ?')),
    ('up again after a vote without an answer', 'level-gmu', ('pipa_watch.c', 'PipaAskBusy : lost ? PipaAskLost : AskMay', 'PipaAskBusy : AskMay'), ('hw.c', '&& !g_PipaVoteLost && HwPipaClockIsLocked(from)', '&& HwPipaClockIsLocked(from)')),
    ('a step down without an answer is forgotten', 'level-warm', ('hw.c', '        if (!done) g_PipaVoteLost = TRUE;\n', '')),
    ('no stop when the way back fails', 'level-gmu level-pll', ('pipa_watch.c', '            HwPipaKill(PipaDeadPower);\n            Why = PipaAskStopped;', '            Why = PipaAskStopped;')),
    ('the PLL is not looked at after a step', 'level-pll', ('hw.c', '        } else if (g_PipaClockKnown && !HwPipaClockIsLocked(To)) {', '        } else if (0) {')),
    ('the PLL is not looked at a second later', 'level-stop', ('pipa_watch.c', 'State != PipaShowPicture || !HwPipaClockIs(now)) {', 'State != PipaShowPicture) {')),
    ('twice the clock is no clock', 'level', ('pipa_policy.h', 'for (i = 1u; i <= 2u; i++) {', 'for (i = 1u; i <= 1u; i++) {')),
    ('any clock will do', 'level-pll', ('pipa_policy.h', '#define PIPA_PLL_NEAR_KHZ       1000u', '#define PIPA_PLL_NEAR_KHZ       90000u')),
    ('a PLL that is off will do', 'level-no', ('pipa_policy.h', '(mode & 0x80000001u) != 0x80000001u || ', '')),
    ('75 degrees on the way: on it goes', 'level-stop', ('pipa_watch.c', '    if (why != 0u) {                            /* on the way,', '    if (why != 0u && why != PipaAskHot) {       /* on the way,')),
    ('75 degrees on the way: it stays there', 'level-stop', ('pipa_watch.c', '        AskEnd(why == PipaAskHot ? PipaAskBackHot :', '        g_Ask.Goes = FALSE; if (0) AskEnd(why == PipaAskHot ? PipaAskBackHot :')),
    ('no picture on the way: on it goes', 'level-stop', ('pipa_watch.c', 'Temp == PIPA_NO_TEMP || State != PipaShowPicture || !HwPipaClockIs(now)', 'Temp == PIPA_NO_TEMP || !HwPipaClockIs(now)'), ('pipa_watch.c', 'PipaAskHot : State != PipaShowPicture ? PipaAskNoPicture : 0u;', 'PipaAskHot : 0u;')),
    ('down waits for the others', 'level', ('pipa_watch.c', '            } else if (level != 1u) {', '            } else {')),
    ('down only when it is cool', 'level-stop', ('pipa_watch.c', '    if (g_Ask.Goal == 1u) { ', '    if (g_Ask.Goal == 1u && Temp < PIPA_COOL) { ')),
    ('the level step does not ask whether the GPU still runs', 'race-level', ('hw.c', 'g_PipaLevelMax) || g_HfiVa == NULL) return FALSE;', 'g_PipaLevelMax)) return FALSE;'), ('hw.c', '    if (!g_HwReady || g_HwWedged) {\n        how = PipaStepNoGpu;\n    } else if', '    if')),
    ('LevelNow names a line without an answer', 'gmu level-warm', ('hw.c', '        g_PipaLevelSure = done && (', '        g_PipaLevelSure = TRUE || ('), ('hw.c', '        g_PipaLevelSure = how == PipaStepGood;', '        g_PipaLevelSure = TRUE;')),
    ('LevelNow names a line that PLL0 does not show', 'level-warm', ('hw.c', 'g_PipaLevelSure = done && (!g_PipaClockKnown || HwPipaClockIsLocked(1u));', 'g_PipaLevelSure = done;')),
    ('80 degrees after a command: the old way, one try and no stop', 'level-warm', ('pipa_watch.c', '            if (HwPipaAsked()) {\n                AskWarm();\n            } else if', '            if')),
    ('80 degrees after a command: no second try', 'level-warm', ('pipa_watch.c', '    if (how != PipaStepGood && how != PipaStepNoGpu) {\n        how = HwPipaLevelStep(1u);\n    }\n', '')),
    ('80 degrees after a command: no stop', 'level-warm', ('pipa_watch.c', 'after two tries (%u): the GPU is stopped (DeadWhy 11)\\n", how);\n        HwPipaKill(PipaDeadPower);', 'after two tries (%u): the GPU is stopped (DeadWhy 11)\\n", how);')),
    ('80 degrees without a command: the strict way too', 'gmu', ('pipa_watch.c', 'if (HwPipaAsked()) {', 'if (1) {')),
    ('80 degrees: a vote each second on a proven line 1', 'level-warm', ('hw.c', 'To == 1u && from == 1u && g_PipaLevelSure) {', 'To == 1u && from == 1u && 0) {')),
    ('line 1 counts as reached without a proof', 'level-warm', ('hw.c', 'To == 1u && from == 1u && g_PipaLevelSure) {', 'To == 1u && from == 1u) {')),
    ('down needs a PLL that never showed anything', 'level-warm', ('hw.c', '} else if (g_PipaClockKnown && !HwPipaClockIsLocked(To)) {', '} else if (!HwPipaClockIsLocked(To)) {')),
    ('LevelProof says 2 always', 'level-warm', ('hw.c', 'HwPipaClockIsLocked(startLevel) ? 2u : 1u', 'HwPipaClockIsLocked(startLevel) ? 2u : 2u')),
    ('L of the PLLs is read from USER_CTL_U', 'lines', ('hw.c', '#define PIPA_PLL_L_VAL             0x04U', '#define PIPA_PLL_L_VAL             0x10U')),
    ('ALPHA of the PLLs is read from USER_CTL_U1', 'lines', ('hw.c', '#define PIPA_PLL_ALPHA_VAL         0x40U', '#define PIPA_PLL_ALPHA_VAL         0x14U')),
    ('the mark Pll0L is that of the other PLL', 'lines', ('hw.c', 'PipaMark(L"Pll0L", R32(g_Gpucc, GPUCC_PLL0_BASE', 'PipaMark(L"Pll0L", R32(g_Gpucc, GPUCC_PLL1_BASE')),
    ('the words of all seven lines are looked at', 'words', ('hw.c', '        for (ULONG i = 1u; i <= g_PipaLevelMax; i++) {\n            gxVote[i]', '        for (ULONG i = 1u; i <= PIPA_LEVEL_TOP; i++) {\n            gxVote[i]')),
    # the step to 305 MHz
    ('no step on heat', 'warm gmu', ('pipa_watch.c', '} else if (HwPipaStepDown()) {', '} else if (0) {')),
    ('the step comes at 80.1 C', 'warm gmu', ('pipa_policy.h', '#define PIPA_WARM               800', '#define PIPA_WARM               801')),
    ('the step comes at 79.9 C', 'warm lines', ('pipa_policy.h', '#define PIPA_WARM               800', '#define PIPA_WARM               799')),
    ('the step again every second', 'warm gmu', ('hw.c', '        g_PipaLevelNow = 1u;    /* also', '        /* also')),
    ('a step without an answer is tried again', 'gmu', ('hw.c', '        g_PipaLevelNow = 1u;    /* also', '        if (done) g_PipaLevelNow = 1u;    /* also')),
    ('the step goes to 400 MHz', 'warm gmu', ('hw.c', 'done = HwDcvsSendVoteLocked(1u, 0u, (ULONGLONG)g_PipaLevels[1].Khz', 'done = HwDcvsSendVoteLocked(2u, 0u, (ULONGLONG)g_PipaLevels[1].Khz')),
    ('a step also on line 1', 'warm', ('hw.c', '    if (g_HwReady && !g_HwWedged && g_PipaLevelNow > 1u) {', '    if (g_HwReady && !g_HwWedged) {')),
    ('the step does not hold the lock of the GPU', 'warm', ('hw.c', '    BOOLEAN done = FALSE, sent = FALSE;\n\n    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);\n    if (g_HwReady && !g_HwWedged && g_PipaLevelNow > 1u) {', '    BOOLEAN done = FALSE, sent = FALSE;\n\n    if (g_HwReady && !g_HwWedged && g_PipaLevelNow > 1u) {'),
        ('hw.c', 'done ? "answered" : "FAILED");\n    }\n    KeReleaseMutex(&g_HwLock, FALSE);\n', 'done ? "answered" : "FAILED");\n    }\n')),
    ('the step does not ask whether the GPU still runs: the vote has a second guard', '', ('hw.c', '    if (g_HwReady && !g_HwWedged && g_PipaLevelNow > 1u) {', '    if (g_PipaLevelNow > 1u) {')),
    ('the step and the vote do not ask whether the GPU still runs', 'race-warm', ('hw.c', 'g_PipaLevelMax) || g_HfiVa == NULL) return FALSE;', 'g_PipaLevelMax)) return FALSE;'), ('hw.c', '    if (g_HwReady && !g_HwWedged && g_PipaLevelNow > 1u) {', '    if (g_PipaLevelNow > 1u) {')),
    ('a silent GMU at the step stops the GPU', 'gmu', ('pipa_watch.c', '} else if (HwPipaStepDown()) {', '} else if (!HwPipaStepDown()) { HwPipaKill(PipaDeadHang); } else {')),
    ('no stop at 85 C any more after the step', 'warm gmu', ('pipa_watch.c', '        if (heat != PipaDeadNo && HwReady()) {', '        if (heat != PipaDeadNo && HwReady() && !(heat == PipaDeadHot && PipaParam(L"LevelNow", 0u) < PipaParam(L"LevelMax", 0u))) {')),
    ('a foreign message ends the step (as before 551dbe4)', 'gmu', ('hw.c', 'msg, 3u, Label, TRUE)) {', 'msg, 3u, Label, FALSE)) {')),
    ('a foreign message counts as the answer', 'gmu', ('hw.c', 'passed over\\n", label, rhdr);\n            continue;', 'passed over\\n", label, rhdr);\n            return TRUE;')),
    ('a foreign message is taken for an answer to look into', '', ('hw.c', '        if (((rhdr >> 16) & 0xFu) != 1u) {\n', '        if (((rhdr >> 16) & 0xFu) != 1u && !(SkipForeign && (pkt[1] >> 20) != seq)) {\n')),
    ('the type of a message is not looked at', 'gmu', ('hw.c', '        if (((rhdr >> 16) & 0xFu) != 1u) {\n', '        if (0) {\n')),
    ('an error report is passed over', 'gmu', ('hw.c', '        if ((rhdr & 0xFFu) == 100u) return FALSE;\n', '        if ((rhdr & 0xFFu) == 100u) continue;\n')),
    ('an error report is not looked at', 'gmu', ('hw.c', '        if ((rhdr & 0xFFu) == 100u) return FALSE;\n', '')),
    ('an answer with an error is good', 'gmu', ('hw.c', '        if (pkt[2] != 0u) {\n            LogPrint("hw: HFI %s err', '        if (0) {\n            LogPrint("hw: HFI %s err')),
    ('an old answer counts for the new vote', 'gmu', ('hw.c', '        if ((pkt[1] >> 20) != seq) continue;\n', '        if ((pkt[1] >> 20) != seq) return FALSE;\n')),
    ('the start passes over a foreign message', 'gmu', ('hw.c', 'return HfiSendWaitEx(hfiVa, seq, msgId, pay, words, label, FALSE);', 'return HfiSendWaitEx(hfiVa, seq, msgId, pay, words, label, TRUE);')),
    # the screen
    ('off on purpose is black', 'screen', ('disp.c', '    *Off = (g_DispStarted && (', '    *Off = (0 && (')),
    ('off: the console display is forgotten', 'screen', ('disp.c', '                              InterlockedCompareExchange(&g_DispLowPower, 0, 0) != 0)) ? 1u : 0u;', '                              0)) ? 1u : 0u;')),
    ('power off: also without permission', 'poweroff', ('pipa.c', '    return g_Allowed && g_Claimed && g_PowerOff && !PipaDead();', '    return g_Allowed && g_Claimed && !PipaDead();')),
    ('power off: any number is the permission', 'poweroff', ('pipa.c', '    g_PowerOff = off == PIPA_POWEROFF_OK;', '    g_PowerOff = off != 0;')),
    ('power off: the permission is not used up', 'poweroff', ('pipa.c', '    if (off != 0 && !DwordSetDurably(L"\\\\Parameters", L"PowerOff", 0)) {', '    if (0) {')),
    ('power off: also after a lost vote or on a line that is not proven', 'poweroff-level', ('hw.c', '    if (g_PipaVoteLost || !g_PipaLevelSure) {', '    if (0) {')),
    ('power off: a lost vote does not count once 305 is proven', 'poweroff-level', ('hw.c', '    if (g_PipaVoteLost || !g_PipaLevelSure) {', '    if (!g_PipaLevelSure) {')),
    ('power off: an answered vote that PLL0 does not show is good', 'poweroff-level', ('hw.c', '    if (g_PipaVoteLost || !g_PipaLevelSure) {', '    if (g_PipaVoteLost) {')),
    ('power off: only from line 1', 'poweroff-level', ('hw.c', '    if (g_PipaVoteLost || !g_PipaLevelSure) {', '    if (g_PipaVoteLost || !g_PipaLevelSure || g_PipaLevelNow != 1u) {')),
    ('power off: refused only after OOB is released', 'poweroff-level', ('hw.c', '    if (g_PipaVoteLost || !g_PipaLevelSure) {', '    if (0) {'), ('hw.c', '    ok = OffBusLocked();\n', '    ok = OffBusLocked(); if (g_PipaVoteLost || !g_PipaLevelSure) { OffFails(PipaOffBusy); ok = FALSE; }\n')),
    ('our own stop does not mark itself', 'stop-wait', ('hw.c', '    InterlockedExchange(&g_PipaOwnStop, 1);     /* before g_HwReady goes: whoever waits for a frame then knows why */\n', '')),
    ('our own stop marks itself only after g_HwReady', 'stop-wait', ('hw.c', '    InterlockedExchange(&g_PipaOwnStop, 1);     /* before g_HwReady goes: whoever waits for a frame then knows why */\n', ''), ('hw.c', '        (void)DisableCb0Locked();\n    }\n    KeReleaseMutex(&g_HwLock, FALSE);\n', '        (void)DisableCb0Locked();\n    }\n    InterlockedExchange(&g_PipaOwnStop, 1);\n    KeReleaseMutex(&g_HwLock, FALSE);\n')),
    ('a waiter that sees our stop calls it a hang', 'stop-wait race-poweroff-read', ('hw.c', '{ ownStop = HwPipaStoppedByUs(); break; }', '{ break; }')),
    ('a waiter whose time ends during our stop calls it a hang', 'stop-wait', ('hw.c', '                if (ownStop) break;\n', '                ownStop = FALSE;\n')),
    ('a hang found before our stop is not recorded any more', 'race-poweroff-read', ('hw.c', '    if (WedgeOnTimeout && !ownStop) {', '    if (WedgeOnTimeout && !ownStop && g_PipaOwnStop == 0) {')),
    ('our stop counts also for a GPU that somebody else stopped', 'stop-wait', ('hw.c', '    return !g_HwReady && InterlockedCompareExchange(&g_PipaOwnStop, 0, 0) != 0 && !g_HwWedged;', '    return TRUE;')),
    ('power off: the power counter of the GMU stays on', 'poweroff', ('hw.c', '    GmuDwW32(0x1F840u, 0u);  ', '    ')),
    ('power off: the readers are not waited for', 'race-poweroff-read', ('hw.c', '    if (g_HwMemRundownInit && g_HwMemRundownArmed) {\n        ExWaitForRundownProtectionRelease(&g_HwMemRundown);\n        g_HwMemRundownArmed = FALSE;\n    }\n\n    /* A vote', '\n    /* A vote')),
    ('power off: the idle proof is left out', 'poweroff', ('hw.c', '    if (!OffIdleLocked()) { OffFails(PipaOffBusy); return; }\n', '')),
    ('power off: errors do not count', 'poweroff', ('hw.c', '    return HwPipaAnswersLocked() && (KgslR32(0x0201u) & A740_RBBM_INT_ERROR_BITS) == 0u &&\n           (R32(g_Smmu, CB0_OFF + 0x058u) & 0xC00001FEu) == 0u;', '    return HwPipaAnswersLocked();')),
    ('power off: no sign is a sign', 'poweroff', ('hw.c', '{ OffFails(PipaOffNoSign); return; }', '{ }')),
    ('power off: the idle level of the GMU is not looked at', 'poweroff', ('hw.c', '    if (!PollReg(g_Gmu, 0x143B0u, 0xFFFFFFFFu, 0u, 100000u)) {', '    if (0) {')),
    ('power off: the bus is not asked', 'poweroff', ('hw.c', '    if (!ok) OffFails(PipaOffBus);\n', '')),
    ('power off: the core stays mapped', 'poweroff', ('hw.c', '    UnmapIo(&g_Kgsl, SZ_KGSL);                  /* no access', '    /* no access')),
    ('power off: refused after OOB, the core stays mapped (before R6 42)', 'poweroff', ('hw.c', '    UnmapIo(&g_Kgsl, SZ_KGSL);                  /* no access', '    if (ok) UnmapIo(&g_Kgsl, SZ_KGSL);          /* no access')),
    ('power off: no mark before DVM, MEMNOC and CX', 'poweroff', ('hw.c', '    if (!OffStep(PipaStOffCx)) return;\n', '')),
    ('power off: a mark on the disk between DVM and CX', 'poweroff', ('hw.c', '    (void)R32(g_Gcc, GCC_GPU_MEMNOC_GFX_CBCR);\n', '    if (!OffStep(PipaStOffCx + 0x10)) return;\n')),
    ('power off: a silent GMU is good', 'poweroff', ('hw.c', '    if (!ok) { OffFails(PipaOffSlumber); return; }\n', '')),
    ('power off: a busy GPU is good', 'poweroff', ('hw.c', '{ OffFails(PipaOffCxBusy); return; }', '{ }')),
    ('power off: votes are not waited for', 'poweroff', ('hw.c', '{ OffFails(PipaOffVotes); return; }', '{ }')),
    ('power off: the RSC has to sleep, or not', 'poweroff', ('hw.c', '    if (!ok) OffFails(PipaOffRsc);\n', '')),
    ('power off: the request to the RSC stays', 'poweroff', ('hw.c', '    W32(g_Gmu, 0x24C1Cu, 0u);\n', '')),
    ('power off: GX is not looked at', 'poweroff', ('hw.c', '        OffFails(PipaOffGx);\n        return;\n', '')),
    ('power off: CX off is believed', 'poweroff', ('hw.c', '    if (((cx | sign) & 0x80000000u) != 0u) { OffFails(PipaOffCx); return; }\n', '')),
    ('power off: coming back is not seen', 'poweroff', ('hw.c', '    if (((cx | sign) & 0x80000000u) != 0u) { OffFails(PipaOffCxBack); return; }\n', '')),
    ('power off: a mark is left out', 'poweroff', ('hw.c', '        if (!OffStep(PipaStOffClock + i)) return;\n', '')),
    ('power off: clocks go off before the mappings', 'poweroff', ('hw.c', '    if (g_OffEnd == PipaOffOk) {\n        if (safeFreeCb0 && safeFreeGmu) OffGxLocked();', '    if (g_OffEnd == PipaOffOk) {\n        if (safeFreeCb0 && safeFreeGmu) { OffGxLocked(); OffPowerLocked(); }')),
    ('off: a hidden source is forgotten', 'screen', ('disp.c', '    *Off = (g_DispStarted && (InterlockedCompareExchange(&g_DisplayBlank, 0, 0) != 0 ||', '    *Off = (g_DispStarted && (0 ||')),
    ('a black picture counts as off on purpose', 'screen', ('pipa_policy.h', '    return lit >= PIPA_LIT_MIN ? PipaShowPicture : PipaShowBlack;', '    return lit >= PIPA_LIT_MIN ? PipaShowPicture : PipaShowOff;')),
    ('off on purpose also with a dead GPU', 'screen', ('pipa_policy.h', '    if (!gpuRuns) {\n        return PipaShowBlack;\n    }\n', '')),
    ('ShowOk 1 also while it is off', 'screen', ('pipa_watch.c', 'state == PipaShowPicture ? 1u : 0u', 'state != PipaShowBlack ? 1u : 0u')),
    ('one lit point fewer is a picture', 'screen', ('pipa_policy.h', '#define PIPA_LIT_MIN            41u', '#define PIPA_LIT_MIN            40u')),
    ('the time off does not begin anew', 'screen', ('pipa_watch.c', '                offs++;\n                offBeat = 0;\n', '                offs++;\n')),
    ('ShowOffBeat stands still', 'screen', ('pipa_watch.c', '        if (off) {\n            offBeat++;\n        }\n', '        if (off && offBeat < 60u) {\n            offBeat++;\n        }\n')),
    ('the heat is not looked at in the dark', 'screen', ('pipa_watch.c', '        if (heat != PipaDeadNo && HwReady()) {', '        if (heat != PipaDeadNo && HwReady() && !wasOff) {')),
    ('no step in the dark', 'screen', ('pipa_watch.c', 'temp >= PIPA_WARM && HwReady()) {', 'temp >= PIPA_WARM && HwReady() && !wasOff) {')),
    ('the poll stays slow after the dark', 'screen', ('pipa_watch.c', '            HwPipaPollSlow(off != 0);', '            if (off) HwPipaPollSlow(TRUE);')),
    ('the poll does not get slower in the dark', 'screen', ('pipa_watch.c', '            HwPipaPollSlow(off != 0);', '')),
    ('the poll is started again on a stopped GPU', 'screen', ('hw.c', '        if (g_HwReady && g_FencePollTimer != NULL) {\n            HwFencePollStart();', '        if (g_FencePollTimer != NULL) {\n            HwFencePollStart();')),
]


def mutate(tools, base, i, dark):
    name, want, *edits = MUTANTS[i]
    if set(want.split()) & dark: return name, 'NOTHING PROVEN', 'red without the fault too: ' + ' '.join(set(want.split()) & dark)
    with tempfile.TemporaryDirectory(prefix='wdm') as d:
        d = pathlib.Path(d); kmd = d / 'kmd'; shutil.copytree(KMD, kmd, ignore=shutil.ignore_patterns('wdout*', '__pycache__')); out = d / 'o'; out.mkdir(); files = set()
        if X64: standins(kmd)
        for f, old, new in edits:
            p = kmd / 'src' / f; t = p.read_bytes().decode('utf-8').replace('\r\n', '\n')
            if t.count(old) != 1: return name, 'NO SUCH PLACE', '%s has it %d times: %s' % (f, t.count(old), old[:120])
            p.write_bytes(t.replace(old, new).encode('utf-8')); files.add(f)
        only = [f[:-2] for f in files if f.endswith('.c')] if all(f.endswith('.c') for f in files) else DRIVER + ['wd_main']
        e = build(tools, kmd, out, only, base)
        if e: return name, 'NOT BUILT', e
        red, green, wrong = [], [], ''
        for c, count, ms in CASES:
            if c not in want.split() if want else c in dark: continue
            x = [s for s in steps(out / 'wd.exe', c, count, ms, stop=True)]
            if x and x[-1][2]: wrong = wrong or x[-1][3]; red.append('%s %d %d: %s' % (c, x[-1][0], x[-1][1], ([l for l in x[-1][3].splitlines() if l.startswith(('FAULT', 'CRASH', 'NO END'))] or ['exit code %d' % x[-1][2]])[-1]))
            else: green.append(c)
    if not want: return name, 'as it should be, green' if not red else 'WRONGLY RED', '; '.join(red) + '\n' + tail(wrong, 14)
    return name, 'seen' if red and not green else 'SURVIVED in ' + ' '.join(green), '\n          '.join(red)


README = '''Whole-driver tests of kmd %(rev)s as ARM64 programs (built %(day)s on the laptop, clang 18.1.8)

What it is: wd.exe is the driver's own sources, compiled for ARM64, over a make-believe kernel and a make-believe GPU inside ONE ordinary process.
It is no driver.  It needs no admin right, opens no device, reads and writes no registry and no register of the tablet: its "registry" and its
"registers" are arrays in its own memory.  Run it in an ordinary start of Windows, as an ordinary user.

Run:      run.cmd            (about %(steps)d processes one after the other in 4 parts at a time)
Writes:   only here in this folder: results-0.txt .. results-3.txt, out-0.txt .. out-3.txt, done-0.txt .. done-3.txt, RESULT.txt.  Nothing else.
Look at:  RESULT.txt, last line "PASS" or "FAIL n".  A red step has its log in results-*.txt; the numbers after "at" are places in wd.exe,
          the map for them stays on the laptop (%(map)s).
Stop:     close the window.  Nothing has to be undone.  Delete the folder afterwards.
wd.exe sha256 %(sha)s

What a PASS proves: the ARM64 code that this clang makes of the driver's sources does the same as the x64 one in all these cases, and the two assembly
copy loops are right (case copies).  What it does NOT prove: anything about the real GMU, GPU, TrustZone or dxgkrnl (they are models here), the memory
barriers between processors and the GPU (one thread runs at a time), the .sys file itself (it is linked from the same sources in another way), smc_arm64.S.
'''
RUN = r'''@echo off
setlocal
cd /d "%~dp0"
if /i not "%PROCESSOR_ARCHITECTURE%"=="ARM64" if /i not "%PROCESSOR_ARCHITEW6432%"=="ARM64" (echo STOP: this is no ARM64 Windows& exit /b 2)
del /q results-?.txt out-?.txt done-?.txt RESULT.txt 2>nul
echo start %TIME%
for %%p in (0 1 2 3) do start "" /b /belownormal cmd /c .\part.cmd %%p
set /a left=600
:wait
if exist done-0.txt if exist done-1.txt if exist done-2.txt if exist done-3.txt goto end
set /a left-=1
if %left% leq 0 (>RESULT.txt echo FAIL no end after 10 minutes& type RESULT.txt& exit /b 1)
ping -n 2 127.0.0.1 >nul
goto wait
:end
set /a bad=0
set /a ran=0
for %%p in (0 1 2 3) do for /f "usebackq tokens=1,2" %%a in ("done-%%p.txt") do (set /a ran+=%%a& set /a bad+=%%b)
>RESULT.txt echo %ran% steps, end %TIME%
if %ran% neq @STEPS@ (>>RESULT.txt echo FAIL only %ran% of @STEPS@ steps ran) else if %bad% equ 0 (>>RESULT.txt echo PASS) else (>>RESULT.txt echo FAIL %bad%)
type RESULT.txt
if %ran% neq @STEPS@ exit /b 1
if %bad% neq 0 exit /b 1
exit /b 0
'''
PART = r'''@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"
set /a ran=0
set /a bad=0
for /f "usebackq tokens=1-4" %%a in ("steps-%1.txt") do (
  .\wd.exe %%a %%b %%c >out-%1.txt 2>&1
  set code=!errorlevel!
  set /a ran+=1
  if "!code!"=="%%d" (>>results-%1.txt echo ok  %%a %%b %%c) else (
    set /a bad+=1
    >>results-%1.txt echo RED %%a %%b %%c: exit code !code!, not %%d
    type out-%1.txt>>results-%1.txt
  )
)
(echo !ran! !bad!)>done-%1.tmp
ren done-%1.tmp done-%1.txt
'''


def pack(tools, d):                     # the x64 program says which steps there are; the ARM64 one goes into the folder, nothing of it is run here
    if not X64: sys.exit('pack: with WD_ARCH=x64 only, the list of steps comes from a run on this machine')
    lines = []
    with concurrent.futures.ThreadPoolExecutor(JOBS) as ex:
        for (name, _, ms), all_ in zip(CASES, ex.map(lambda c: list(steps(tools[1], *c)), CASES)):
            if not all_ or any(x[2] for x in all_): sys.exit('pack: %s is red on this machine' % name)
            lines += ['%s %d %d 0' % (name, n, m) for n, m, _, _ in all_]
            if name.startswith('race'): lines += ['%s %d %d 10' % (name, max(x[0] for x in all_ if x[1] == m) + 1, m) for m in ms if any(x[1] == m for x in all_)]
    if d.exists() and any(d.iterdir()): sys.exit('pack: %s is not empty' % d)
    d.mkdir(parents=True, exist_ok=True); o = HERE / 'wdout-pack'; shutil.rmtree(o, ignore_errors=True)
    r = subprocess.run([sys.executable, str(HERE / 'run_wd.py'), str(tools[0]), 'build'], env={**os.environ, 'WD_ARCH': '', 'WD_OUT': '-pack'}, capture_output=True, text=True)
    if r.returncode: sys.exit('pack: the ARM64 program: ' + r.stdout + r.stderr)
    shutil.copy(o / 'wd.exe', d / 'wd.exe'); b = (d / 'wd.exe').read_bytes(); pe = int.from_bytes(b[60:64], 'little')
    if b[pe + 4:pe + 6] != b'\x64\xaa': sys.exit('pack: wd.exe is no ARM64 program')
    git = lambda *a: subprocess.run(['git', '-C', str(KMD.parent), *a], capture_output=True, text=True, check=True).stdout.strip()
    rev = git('rev-parse', '--short', 'HEAD') + (' with changes that are not committed' if git('status', '--porcelain', 'kmd') else '')
    for p in range(4): (d / ('steps-%d.txt' % p)).write_bytes(('\r\n'.join(lines[p::4]) + '\r\n').encode())
    for n, t in (('run.cmd', RUN.replace('@STEPS@', str(len(lines)))), ('part.cmd', PART), ('README-tablet.txt', README % dict(rev=rev, day=time.strftime('%d.%m.%Y'), steps=len(lines), map='wd.exe.map beside the folder', sha=hashlib.sha256(b).hexdigest()))):
        (d / n).write_bytes(t.replace('\n', '\r\n').encode())
    shutil.copy(str(o / 'wd.exe') + '.map', str(d) + '.wd.exe.map'); print('%s: %d steps, %d bytes, driver %s' % (d, len(lines), sum(f.stat().st_size for f in d.iterdir()), rev)); return 0


def same(tools, out, rev):              # the driver of another revision (kmd/src) under the test world of today: does the hardware get the same?
    old = out / 'old'; o = old / 'o'; o.mkdir(parents=True); shutil.copytree(KMD / 'tests/wd', old / 'kmd/tests/wd')
    tar = subprocess.run(['git', '-C', str(KMD.parent), 'archive', rev, 'kmd'], capture_output=True, check=True).stdout
    (old / 'src.tar').write_bytes(tar); (old / 'x').mkdir(); subprocess.run(['tar', '-xf', 'src.tar', '-C', 'x'], cwd=old, check=True)
    for f in (old / 'x/kmd').iterdir():
        if f.name != 'tests': shutil.move(str(f), str(old / 'kmd' / f.name))
    if X64: standins(old / 'kmd')
    F.append('/DWD_BASE'); e = build(tools, old / 'kmd', o); F.remove('/DWD_BASE')
    if e: sys.exit('NOT BUILT\n' + e)
    bad = 0
    for m, what in enumerate(('work and stop', '84.9 C', 'screen off and on')):
        for n in (0, 1, 5):             # each value against the same value of the old driver
            want = case(o / 'wd.exe', 'trace', n, m); got = case(out / 'wd.exe', 'trace', n, m)
            if want[0] or want[1].count('\n') < 500: sys.exit('the old driver with MaxGpuLevel %s: exit code %d\n%s' % (n or 'absent', want[0], tail(want[1])))
            a, b = ([x for x in r[1].splitlines() if x[:2] in ('W ', 'S ', 'H ')] for r in (want, got)); eq = got[0] == 0 and a == b; bad += not eq
            print('%-18s MaxGpuLevel %-6s %s (%d writes, %d calls, %d words to the GMU)' % (what, n or 'absent', 'the same as ' + rev if eq else 'NOT the same as ' + rev, *(sum(x[0] == c for x in b) for c in 'WSH')))
            if not eq: print('    exit code %d; only old: %s\n    only new: %s' % (got[0], '; '.join(sorted(set(a) - set(b)))[:600], '; '.join(sorted(set(b) - set(a)))[:600]))
    return 1 if bad else 0


def main():
    a = sys.argv[1:]
    if len(a) < 2: sys.exit(__doc__)
    tools = pathlib.Path(a[0]).resolve(); out = HERE / (('wdout-x64' if X64 else 'wdout') + os.environ.get('WD_OUT', '')); shutil.rmtree(out, ignore_errors=True); out.mkdir(); t = time.time()
    kmd = KMD
    if X64:
        kmd = out / 'kmd'; shutil.copytree(KMD, kmd, ignore=shutil.ignore_patterns('wdout*', '__pycache__')); standins(kmd)
        print('x64: the logic of the driver, NOT its ARM64 code (stand-ins: wd/fk_shim.h)', flush=True)
    e = build(tools, kmd, out)
    if e: sys.exit('NOT BUILT\n' + e)
    print('built in %.0f s, %d bytes' % (time.time() - t, (out / 'wd.exe').stat().st_size), flush=True)
    if a[1] == 'build': return 0
    if a[1] == 'all': return 1 if every(out / 'wd.exe') else 0
    if a[1] == 'same': return same(tools, out, a[2])
    if a[1] == 'pack': return pack((tools, out / 'wd.exe'), pathlib.Path(a[2]).resolve())
    if a[1] == 'mutants':
        some = len(a) > 2 and not re.fullmatch(r'\d+/\d+', a[2]); part, parts = map(int, a[2].split('/')) if len(a) > 2 and not some else (0, 1); bad = 0
        mine = [i for i, m in enumerate(MUTANTS) if re.search(a[2], m[0])] if some else range(part, len(MUTANTS), parts)
        dark = {c for c, count, ms in CASES if c not in ('race-fence', 'race-temp') and any(x[2] for x in steps(out / 'wd.exe', c, count, ms, stop=True))}; print('red without a fault:', ' '.join(sorted(dark)) or 'none', flush=True)
        ex = concurrent.futures.ThreadPoolExecutor(JOBS)
        for name, how, text in ex.map(lambda i: mutate(tools, out, i, dark), mine):
            ok = how in ('seen', 'as it should be, green'); bad += not ok
            print('%s %-52s %s\n          %s' % ('ok ' if ok else 'BAD', name, how, text), flush=True)
        print('%d faults, %d not as they should be' % (len(mine), bad)); return 1 if bad else 0
    code, text = case(out / 'wd.exe', a[1], *(a[2:4] + ['0', '0'])[:2], verbose=True); print(text); return code


if __name__ == '__main__': sys.exit(main())
