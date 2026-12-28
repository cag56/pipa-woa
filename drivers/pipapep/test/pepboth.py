#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""3.0.0.26 (+ .28 ADSP, .30 AdDeviceAdd in PepEvtDeviceAdd): both modules together (test/pepboth.c), the order of calls in the sources and a few mutants.

python3 -I pipapep/test/pepboth.py [dir]   # default — temporary
Exit 0: call order is right, the test passed, every mutant caught.
"""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
CC = ['cc', '-std=gnu99', '-O1', '-g', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-const-variable',
      '-Wno-multichar', '-fsanitize=address,undefined', '-DTSC_CAP_ALLOWED=1', '-DEPS_WR_ALLOWED=1']
FUNCS = ['PepRd', 'PepWrPerf', 'PepHwSetIdx', 'PepHwRestore', 'PepFailSafeSrc', 'PepFailSafe', 'PepDomCap', 'PepApplyDomain']
FILES = ['pipapep.c', 'pipapep_se6.h', 'pipapep_qc.h', 'pipapep_rpmh.h', 'pipapep_tscap.h', 'peptscap.h', 'rpmh_core.h',
         'pipapep_epss.h', 'pepepss.h']


def rd(n):
    with open(os.path.join(SRC, n), encoding='utf-8') as f:
        return f.read()


def func(src, name, static=True):
    m = re.search(r'^%sVOID %s\([^;{]*\)\n\{.*?^\}\n' % ('static ' if static else '', name), src, re.M | re.S) or \
        re.search(r'^static \w+ %s\([^;{]*\)\n\{.*?^\}\n' % name, src, re.M | re.S)
    if not m:
        sys.exit('not found ' + name)
    return m.group(0)


def order(s, body_of, names):
    b = re.sub(r'/\*.*?\*/', '', func(s['pipapep.c'], body_of, False), flags=re.S)
    pos = []
    for n in names:
        if b.count(n + '(') != 1:
            return '%s: %s calls %d' % (body_of, n, b.count(n + '('))
        pos.append(b.index(n + '('))
    return '' if pos == sorted(pos) else '%s: order is not %s' % (body_of, names)


# each call — exactly once and as a separate statement (no comments); removal, duplicate or "if (0)" — failure
ONCE = [('pipapep.c', 'RpReadParameters(key);'), ('pipapep.c', 'TscReadParameters(key);'), ('pipapep.c', 'RpEntry();'),
        ('pipapep.c', 'TscEntry();'), ('pipapep.c', 'RpFlush(key);'), ('pipapep.c', 'TscFlush(key);'),
        ('pipapep_qc.h', 'RpReadLive(key);'),
        ('pipapep.c', 'EpsReadParameters(key);'), ('pipapep.c', 'EpsEntry();'), ('pipapep.c', 'EpsFlush(key);'),
        ('pipapep.c', 'AdReadParameters(key);'), ('pipapep.c', 'AdEntry();'), ('pipapep.c', 'AdFlush(key);'),
        ('pipapep.c', 'AdD0Exit();'), ('pipapep_qc.h', 'AdShutdown();'),
        ('pipapep_qc.h', 'else if (AdQueryInterface(S, St)) return TRUE;'),
        ('pipapep.c', 'AdDeviceAdd(device);')]


def calls(s):
    bare = {n: re.sub(r'/\*.*?\*/', '', x, flags=re.S) for n, x in s.items()}
    for f, c in ONCE:
        n = len(re.findall(r'^[ \t]*' + re.escape(c), bare[f], re.M))
        if n != 1 or len(re.findall(r'\b' + re.escape(c), bare[f])) != 1:
            return '%s: %s calls %d' % (f, c, n)
    sh = func(bare['pipapep_se6.h'], 'PepEvtShutdown', False)
    pos = [sh.find(x) for x in ('QcShutdown();', 'TscShutdown();', 'EpsShutdown();', 'InterlockedExchange(&gClean, 1);',
                                'PepFlush(dev, TRUE);', 'BcmShutdown();')]
    if -1 in pos or pos != sorted(pos) or sh.count('EpsShutdown();') != 1 or len(re.findall(r'^    BcmShutdown\(\);', sh, re.M)) != 1:
        return 'PepEvtShutdown: the order is not QcShutdown, TscShutdown, EpsShutdown, gClean=1, PepFlush, BcmShutdown'
    if re.findall(r'^#define PEP_BUILD\s+(\S+)', bare['pipapep.c'], re.M) != ['0x0003002EUL']:
        return 'PEP_BUILD is not 0x0003002E'
    if not re.search(r'^DriverVer\s*=\s*\d\d/\d\d/\d{4},3\.0\.0\.46\s*$', rd('pipapep.inf'), re.M):
        return 'DriverVer in pipapep.inf is not 3.0.0.46'
    # 3.0.0.30: device interface pepif -- in PepEvtDeviceAdd AFTER a successful WdfDeviceCreate (no condition around the call)
    da = re.search(r'^NTSTATUS PepEvtDeviceAdd\([^;{]*\)\n\{.*?^\}\n', bare['pipapep.c'], re.M | re.S)
    da = da.group(0) if da else ''
    if not 0 <= da.find('if (!NT_SUCCESS(status)) return status;') < da.find('\n    AdDeviceAdd(device);') or \
            da.find('WdfDeviceCreate(&DeviceInit') > da.find('if (!NT_SUCCESS(status)) return status;'):
        return 'PepEvtDeviceAdd: AdDeviceAdd is not after WdfDeviceCreate / not a statement of its own'
    # 3.0.0.28: automatic release of the ADSP -- in D0Exit and BEFORE PepFailSafe(FS_D0EXIT); AdShutdown -- in QcShutdown after RpShutdown
    d0 = re.search(r'^NTSTATUS PepEvtD0Exit\([^;{]*\)\n\{.*?^\}\n', bare['pipapep.c'], re.M | re.S)
    d0 = d0.group(0) if d0 else ''
    if not 0 <= d0.find('AdD0Exit();') < d0.find('PepFailSafe(FS_D0EXIT);'):
        return 'PepEvtD0Exit: AdD0Exit is not before PepFailSafe(FS_D0EXIT)'
    qs = func(bare['pipapep_qc.h'], 'QcShutdown', False)
    if not 0 <= qs.find('RpShutdown();') < qs.find('AdShutdown();'):
        return 'QcShutdown: AdShutdown is not after RpShutdown'
    return ''


def run(d, s):
    """'' — all good, otherwise the failure text."""
    r = order(s, 'PepEvtTimer', ['Se6Tick', 'QcTick', 'RpTick', 'AdTick', 'PepThermal', 'PepLmh', 'TscTick', 'EpsTick', 'PepApplyDomain',
                                 'TscVerify'])
    r = r or calls(s)
    if r:
        return r
    t = os.path.join(d, 'test')
    os.makedirs(t, exist_ok=True)
    w = lambda p, x: open(os.path.join(d, p), 'w', encoding='utf-8').write(x)
    nar = lambda x: re.sub(r'\bL"', '"', x)
    pep = s['pipapep.c']
    w('peptscap.h', s['peptscap.h'])
    w('rpmh_core.h', s['rpmh_core.h'])
    w('test/tscap_narrow.h', nar(s['pipapep_tscap.h']))
    w('pepepss.h', s['pepepss.h'])
    w('test/epss_narrow.h', nar(s['pipapep_epss.h']).replace('#include "pepepss.h"', '#include "../pepepss.h"'))
    w('test/rpmh_narrow.h', nar(s['pipapep_rpmh.h']).replace('"rpmh_core.h"', '"../rpmh_core.h"'))
    w('test/pep_extract.h', '\n'.join(func(pep, f) for f in FUNCS))
    w('test/shut_extract.h', nar(func(s['pipapep_qc.h'], 'QcShutdown') + func(s['pipapep_se6.h'], 'PepEvtShutdown', False)))
    defs = re.findall(r'^#define (?:PM_|FS_|EPSS_|TSENS_|PEP_NO_CAP|PEP_STALE_100NS|PEP_FS_NOMMIO|PEP_NOT_TRIED)[^\n]*', pep, re.M)
    dom = re.search(r'^typedef struct _PEP_DOM \{.*?^\} PEP_DOM;\n', pep, re.M | re.S).group(0)
    w('test/pepdefs.h', '\n'.join(re.sub(r'/\*.*', '', x) for x in defs) + '\n' + dom + 'static PEP_DOM gDom[EPSS_DOMAINS];\n')
    for n in ('tscapglue.c', 'pepboth.c'):
        w('test/' + n, rd('test/' + n))
    exe = os.path.join(d, 'pepboth')
    r = subprocess.run(CC + ['-o', exe, os.path.join(t, 'pepboth.c')], capture_output=True, text=True)
    if r.returncode or r.stderr:
        sys.exit('BUILD FAILED / warnings:\n' + r.stderr[:3000])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
    run.out = r.stdout.strip()
    return '' if r.returncode == 0 else (run.out + r.stderr)[:400]


MUT = [
    ('pipapep_se6.h', '    TscShutdown();  ', '    '),
    ('pipapep_qc.h', '    RpShutdown();  ', '    '),
    ('pipapep_rpmh.h', 'InterlockedExchange(&gRpShut, 1);', ''),
    ('pipapep_rpmh.h', '    if (gRpMode == 0) {\n        RpSetWhy(RP_WHY_OFF);\n        return;\n    }\n', ''),
    ('pipapep_rpmh.h', 'if (gRpKillPar != 0) {', 'if (0) {'),
    ('peptscap.h', 'if (r->Mode == 1) return 1;', 'if (r->Mode <= 1) return 1;'),
    ('pipapep_tscap.h', '(why == TSC_W_ON) ? gTscCap[d] : PEP_NO_CAP', 'gTscCap[d]'),
    ('pipapep_tscap.h', 'L"TsCap_AutoKill", REG_DWORD', 'L"Rpmh_AutoKill", REG_DWORD'),
    ('pipapep.c', '        TscTick();  ', '        '),
    # merge review: these survived until calls() existed
    ('pipapep.c', '    RpReadParameters(key);', '    '),
    ('pipapep.c', '    TscReadParameters(key);', '    '),
    ('pipapep.c', '    RpEntry();', '    '),
    ('pipapep.c', '    TscEntry();', '    '),
    ('pipapep.c', '    RpFlush(key);', '    '),
    ('pipapep.c', '    TscFlush(key);', '    '),
    ('pipapep_qc.h', '            RpReadLive(key);', '            '),
    ('pipapep.c', '    RpEntry();', '    if (0) RpEntry();'),
    ('pipapep_se6.h', '    QcShutdown();  ', '    InterlockedExchange(&gClean, 1); QcShutdown();  '),
    ('pipapep.c', '0x0003002EUL', '0x00030025UL'),
    # 3.0.0.43: BcmShutdown -- last
    ('pipapep_se6.h', '    BcmShutdown();  ', '    '),
    ('pipapep_se6.h', '    if (dev != NULL) PepFlush(dev, TRUE);\n    BcmShutdown();  ', '    BcmShutdown();\n    if (dev != NULL) PepFlush(dev, TRUE);  '),
    # 3.0.0.30: device interface pepif
    ('pipapep.c', '    AdDeviceAdd(device);  ', '    '),
    ('pipapep.c', '    AdDeviceAdd(device);  ', '    AdDeviceAdd(device); AdDeviceAdd(device);  '),
    ('pipapep.c', '    if (NT_SUCCESS(gRegStatus)) gPnpDev = device;', '    if (NT_SUCCESS(gRegStatus)) AdDeviceAdd(device);'),
    ('pipapep.c', '    status = WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &device);\n    if (!NT_SUCCESS(status)) return status;\n\n    if (NT_SUCCESS(gRegStatus)) WdfDeviceSetStaticStopRemove(device, FALSE);\n    if (NT_SUCCESS(gRegStatus)) gPnpDev = device;   /* 3.0.0.19: for PepFlush from IRP_MJ_SHUTDOWN (only the pinned device) */\n    AdDeviceAdd(device);                            /* 3.0.0.30: device interface pepif -- only build E and AdspMode 3 */\n',
                  '    AdDeviceAdd(device);                            /* 3.0.0.30: device interface pepif -- only build E and AdspMode 3 */\n    status = WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &device);\n    if (!NT_SUCCESS(status)) return status;\n\n    if (NT_SUCCESS(gRegStatus)) WdfDeviceSetStaticStopRemove(device, FALSE);\n    if (NT_SUCCESS(gRegStatus)) gPnpDev = device;   /* 3.0.0.19: for PepFlush from IRP_MJ_SHUTDOWN (only the pinned device) */\n'),
    ('pipapep.c', '    if (NT_SUCCESS(gRegStatus)) gPnpDev = device;   /* 3.0.0.19: for PepFlush from IRP_MJ_SHUTDOWN (only the pinned device) */\n    AdDeviceAdd(device);  ',
                  '    if (NT_SUCCESS(gRegStatus)) gPnpDev = device;   /* 3.0.0.19: for PepFlush from IRP_MJ_SHUTDOWN (only the pinned device) */\n    if (gRegStatus == 0) AdDeviceAdd(device);  '),
    # 3.0.0.28: module ADSP rails
    ('pipapep.c', '    AdTick();  ', '    '),
    ('pipapep.c', '    AdReadParameters(key);', '    '),
    ('pipapep.c', '    AdEntry();', '    '),
    ('pipapep.c', '    AdFlush(key);', '    '),
    ('pipapep.c', '    AdD0Exit();  ', '    '),
    ('pipapep.c', '    AdD0Exit();  ', '    PepFailSafe(FS_D0EXIT); AdD0Exit();  '),
    ('pipapep_qc.h', '    AdShutdown();  ', '    '),
    ('pipapep_qc.h', '    else if (AdQueryInterface(S, St)) return TRUE;', '    else if (0) return TRUE;'),
    # 3.0.0.27: EPSS module
    ('pipapep.c', '        EpsTick();  ', '        '),
    ('pipapep.c', '    EpsReadParameters(key);', '    '),
    ('pipapep.c', '    EpsEntry();', '    '),
    ('pipapep.c', '    EpsFlush(key);', '    '),
    ('pipapep_se6.h', '    EpsShutdown();  ', '    '),
    ('pipapep_se6.h', '    TscShutdown();  ', '    EpsShutdown(); TscShutdown();  '),
    ('pipapep_epss.h', 'L"Epss_AutoKill", REG_DWORD', 'L"TsCap_AutoKill", REG_DWORD'),
    ('pipapep_epss.h', 'e2 = (gE2Req || gE2On != 0 || (gModeEff & PM_E2) != 0) ? 1UL : 0UL;', 'e2 = 0;'),
    ('pipapep_epss.h', 'if (why == EPS_W_ON && gRpMode != 0) why = EPS_W_ONE;', ';'),
]


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix='pepboth-')
    base = {n: rd(n) for n in FILES}
    r = run(os.path.join(root, 'base'), base)
    if r:
        sys.exit('BASE: ' + r)
    print('    pepboth', run.out, '(call order in PepEvtTimer verified)')
    live = 0
    for i, (f, a, b) in enumerate(MUT):
        if base[f].count(a) != 1:
            sys.exit('mutant %d: pattern found %d times: %r' % (i, base[f].count(a), a))
        m = dict(base)
        m[f] = base[f].replace(a, b)
        r = run(os.path.join(root, 'm%02d' % i), m)
        if r:
            print('    caught %2d %-16s %s' % (i, f, r.replace(root, '').split('\n')[0][:110]))
        else:
            live += 1
            print('LIVE mutant %d (%s): %r -> %r' % (i, f, a, b))
    print('%d mutants, %d caught, %d not caught' % (len(MUT), len(MUT) - live, live))
    return 1 if live else 0


sys.exit(main())
