#!/usr/bin/env python3
"""a0-decode.py: decode chg-snap.ps1 output (A0, PM8150B read-only snapshot from Windows). Read only, no device access.

Usage:
  a0-decode.py FILE [--all]        decoded report: header, gates G2/G3/G4, transitions, alarms, per-state summary
  a0-decode.py --encode N          byte qcpmicext writes for request value N: (UINT8)(N*1000) = N*232 mod 256
  a0-decode.py --preimage 0xC      request values N (mod 32) that produce byte C (only C % 8 == 0 is reachable)
Exit: 0 decoded without ALARM, 1 at least one ALARM, 2 usage/parse error.

Sources:
  docs/findings/charging-900ma.md (register map, bits, decoded meaning)
  Linux downstream smb5-reg.h and smb5-lib.c (Xiaomi pipa kernel source; USB51 modes)
  upstream-style qcom_fg.c (pipa mainline kernel; fuel gauge SRAM/register layout)
  Encode/Preimage: the same arithmetic is described in inciAli/UsbNabu (GPL-2.0) charge_policy.h; here it is re-derived
  (1000 mod 256 = 232 = 8*29, and 29^-1 mod 32 = 21), no code taken.
Maintainer limit (hard): <= 4350 mV and <= 2 A at 5 V; project T <= 45 C.
"""
import re
import sys

LIMIT_MV = 4350
LIMIT_MA = 2000
LIMIT_T = 45

# The reviewed A0 whitelist (must equal the ALLOWED array in chg-snap.ps1; test/test_a0.py checks this).
WHITELIST = [
    0x0104, 0x0105,
    0x1006, 0x1007, 0x100D, 0x1061, 0x1070,
    0x1106, 0x1107, 0x1108, 0x110A, 0x110B, 0x118C,
    0x1307, 0x1308, 0x1309, 0x1310, 0x1340, 0x1342, 0x1358,
    0x1360, 0x1362, 0x1363, 0x1365, 0x1366,
    0x1370, 0x1380,
    0x1506, 0x1507, 0x1508, 0x1509, 0x150B, 0x150D, 0x1544,
    0x1606, 0x1607, 0x1608, 0x1609, 0x160A,
    0x4009, 0x400A, 0x41A0, 0x41A1, 0x41A2, 0x41A3, 0x4288, 0x4289,
]


# ---------------- qcpmicext encoding bug (docs/findings/charging-900ma.md) ----------------
def encode(value):
    """Byte that qcpmicext writes for request value N: (UINT8)(N*1000) == N*232 mod 256."""
    return (value * 232) & 0xFF


def preimage(byte):
    """Smallest N (0..31) with encode(N) == byte, or None if byte % 8 != 0 (unreachable). All N = P + 32k work."""
    if byte & 7:
        return None
    p = ((byte >> 3) * 21) & 31
    assert encode(p) == byte
    return p


# ---------------- scales ----------------
def ma50(b):
    return 50 * b


def float_mv(b):
    return 3600 + 10 * b


def bits(b, names):
    return ','.join(n for i, n in names if b & (1 << i)) or '-'


APSD = [(0, 'SDP'), (1, 'OCP'), (2, 'CDP'), (3, 'DCP'), (4, 'FLOAT'), (5, 'QC2'), (6, 'QC3')]
RP = [(3, 'Rp-std'), (2, 'Rp-1.5A'), (1, 'Rp-3.0A'), (0, 'Rp-short'), (6, 'DAM-500'), (5, 'DAM-1500'), (4, 'DAM-3000')]
PP = [(7, 'SS_DONE'), (6, 'USBIN_SUSP'), (5, 'DCIN_SUSP'), (4, 'USE_USBIN'), (3, 'USE_DCIN'), (0, 'VALID_SRC')]
APSD_ST = [(0, 'DTC_DONE'), (1, 'QC_CHARGER'), (2, 'QC_AUTH_DONE'), (3, 'VADP_CHG_DONE'), (4, 'ENUM_DONE'), (5, 'SLOW_PLUGIN_TO'), (6, 'HVDCP_CHECK_TO')]
USBIN_RT = [(7, 'ICL_CHANGE'), (6, 'SRC_CHANGE'), (5, 'REVI'), (4, 'PLUGIN'), (3, 'OV'), (2, 'UV'), (1, 'VASHDN'), (0, 'COLLAPSE')]
TC_MISC = [(0, 'CC_ATTACHED'), (1, 'CC_ORIENT'), (3, 'TCCDEB_DONE'), (4, 'VBUS_ERR'), (6, 'SNK_SRC_MODE'), (7, 'WATER')]
TC_SRC = [(5, 'HIGH_BATT'), (4, 'DEBUG_ACC'), (3, 'RD_OPEN'), (2, 'RD_RA_VCONN'), (1, 'RA_OPEN'), (0, 'AUDIO_RA_RA')]
TEMP7 = [(5, 'HOT_SOFT'), (4, 'COLD_SOFT'), (3, 'TOO_HOT'), (2, 'TOO_COLD'), (1, 'HOT_AFP'), (0, 'COLD_AFP')]
STAT2 = [(7, 'DROP_VREF'), (6, 'VBATT_LTET_RECHG'), (5, 'VBATT_GTET_INHIBIT'), (4, 'VBATT_GTET_FLOAT'), (3, 'BATT_GT_FULL_ON'),
         (2, 'SFT_EXPIRE'), (1, 'BAT_OV'), (0, 'BAT_TERM_MISSING')]
TRANGE = [(6, 'THERM_REG_ACTIVE'), (5, 'TLIM'), (4, 'ALERT'), (3, 'ABOVE'), (2, 'WITHIN'), (1, 'BELOW'), (0, 'THERMREG_DIS')]
TSTAT = [(3, 'SHDN'), (2, 'RST'), (1, 'UB'), (0, 'LB')]
OPT1 = [(6, 'HVDCP_AUTH_ALG'), (5, 'HVDCP_AUTONOMOUS'), (3, 'BC1P2_SRC_DETECT'), (2, 'HVDCP_EN'), (1, 'HVDCP_NO_AUTH_QC3')]
OPT2 = [(5, 'DCD_TIMEOUT_SEL'), (2, 'FLOAT_DIS_CHGING'), (1, 'SUSPEND_FLOAT'), (0, 'FORCE_FLOAT_SDP')]
AICLO = [(7, 'SUSPEND_ON_COLLAPSE'), (4, 'PERIODIC_RERUN'), (3, 'AICL_ADC_EN'), (2, 'AICL_EN')]
# 0x1006[2:0]: downstream and mainline disagree on 0,1,2,6; only 3,4,5,7 are named (see docs/findings/charging-900ma.md)
CHG_STATE = {3: 'FULLON', 4: 'TAPER', 5: 'TERMINATE', 7: 'DISABLE'}


def icl_mode(r1366, r1370):
    """Effective input limit from USBIN_ICL_OPTIONS (smb5-lib-pipa.c:1845-1860, :182-199)."""
    if r1366 is None:
        return None, 'n/a'
    if r1366 & 1:
        if r1370 is None:
            return None, 'HC (1370 n/a)'
        return ma50(r1370), 'HC %d mA (1370)' % ma50(r1370)
    # USB mode (HC=0): b1 USB51_MODE, b2 CFG_USB3P0_SEL (smb5-lib.c:1813-1823): 0 USB2 100, 4 USB3 150, 2 USB2 500, 6 USB3 900
    usb, name = {0: (100, 'USB2'), 4: (150, 'USB3'), 2: (500, 'USB2'), 6: (900, 'USB3')}[r1366 & 6]
    return usb, '%s %d mA' % (name, usb)


def fg_values(r):
    out = {}
    if 0x4009 in r and 0x400A in r:
        c = min(r[0x4009], r[0x400A])
        out['soc_raw'] = c
        out['soc_pct'] = round((c - 1) * 98 / (0xFF - 2)) + 1 if c > 0 else 0   # qcom_fg.c:488-499
    if 0x41A0 in r and 0x41A1 in r:
        out['vbat_mv'] = round((r[0x41A1] << 8 | r[0x41A0]) * 0.12207)           # 122.07 uV/LSB (qcom_fg.c:745-751)
    if 0x41A2 in r and 0x41A3 in r:
        raw = r[0x41A3] << 8 | r[0x41A2]
        if raw >= 0x8000:
            raw -= 0x10000
        out['ibat_ma'] = round(-raw * 0.488281)                                  # + = into battery (qcom_fg.c:705-726)
    if 0x4288 in r and 0x4289 in r:
        t = (r[0x4289] & 3) << 8 | r[0x4288]                                     # gen4 RRADC batt temp, deg C [judgement: 10-bit signed]
        if t >= 512:
            t -= 1024
        out['tbat_c'] = t
        out['tbat_raw16'] = r[0x4289] << 8 | r[0x4288]
    return out


LINE = re.compile(r'^([SP]) (\d+) (\S+) ?(.*)$')


def parse(path):
    head, samples, events, regs_seen = [], [], [], set()
    with open(path, encoding='ascii', errors='replace') as f:
        for raw in f:
            l = raw.rstrip('\r\n')
            if not l:
                continue
            m = LINE.match(l)
            if m:
                kind, n, t, rest = m.groups()
                r, torn = {}, []
                for tok in rest.split():
                    if tok.startswith('TORN='):
                        torn = [int(x, 16) for x in tok[5:].split(',') if x]
                        continue
                    a, _, b = tok.partition('=')
                    r[int(a, 16)] = int(b, 16)
                regs_seen.update(r)
                samples.append({'kind': kind, 'n': int(n), 't': t, 'r': r, 'torn': torn})
            elif l.startswith('H '):
                head.append(l)
            else:
                events.append(l)
    return head, samples, events, regs_seen


def decode_sample(r, last_cfg):
    d = {}
    if 0x1006 in r:
        s = r[0x1006] & 7
        d['1006'] = 'state=%d%s zero_cc=%d step=%d' % (s, '(' + CHG_STATE[s] + ')' if s in CHG_STATE else '', r[0x1006] >> 6 & 1, r[0x1006] >> 3 & 7)
    if 0x1007 in r: d['1007'] = bits(r[0x1007], STAT2)
    if 0x100D in r: d['100D'] = bits(r[0x100D], TEMP7)
    for a, name in ((0x1106, 'icl_max'), (0x1107, 'icl_status'), (0x1108, 'aicl_icl')):
        if a in r: d['%04X' % a] = '%s=%d mA' % (name, ma50(r[a]))
    if 0x110A in r: d['110A'] = 'aicl_done=%d soft_ilimit=%d' % (r[0x110A] & 1, r[0x110A] >> 6 & 1)
    if 0x110B in r: d['110B'] = bits(r[0x110B], PP) + ' path=%d' % (r[0x110B] >> 1 & 3)
    if 0x1307 in r: d['1307'] = bits(r[0x1307], APSD_ST)
    if 0x1308 in r: d['1308'] = bits(r[0x1308], APSD) + ('' if r.get(0x1307, 0) & 1 else ' (DTC not done: do not trust)')
    if 0x1309 in r: d['1309'] = bits(r[0x1309], [(0, 'QC5V'), (1, 'QC9V'), (2, 'QC12V')])
    if 0x1310 in r: d['1310'] = bits(r[0x1310], USBIN_RT)
    if 0x1506 in r: d['1506'] = bits(r[0x1506], RP)
    if 0x1507 in r: d['1507'] = 'dbg_acc_rpstd=%d' % (r[0x1507] & 1)
    if 0x1508 in r: d['1508'] = bits(r[0x1508], TC_SRC)
    if 0x1509 in r: d['1509'] = 'attach_detach=%d' % (r[0x1509] >> 5 & 1)
    if 0x150B in r: d['150B'] = bits(r[0x150B], TC_MISC)
    if 0x150D in r: d['150D'] = 'legacy=%d noncompliant=%d' % (r[0x150D] >> 1 & 1, r[0x150D] & 1)
    if 0x1606 in r: d['1606'] = bits(r[0x1606], TRANGE)
    for a, name in ((0x1607, 'die'), (0x1608, 'skin'), (0x1609, 'conn'), (0x160A, 'smb')):
        if a in r: d['%04X' % a] = name + ':' + bits(r[a], TSTAT)
    c = dict(last_cfg)
    if 0x1061 in c: d['1061'] = 'fcc=%d mA' % ma50(c[0x1061])
    if 0x1070 in c: d['1070'] = 'float=%d mV' % float_mv(c[0x1070])
    if 0x1340 in c: d['1340'] = 'usbin_suspend_cmd=%d' % (c[0x1340] & 1)
    if 0x1342 in c: d['1342'] = 'icl_override=%d' % (c[0x1342] & 1)
    if 0x1358 in c: d['1358'] = 'bc1p2_start_on_cc=%d' % (c[0x1358] >> 7 & 1)
    if 0x1360 in c: d['1360'] = 'adapter_allow=0x%X' % (c[0x1360] & 0xF)
    if 0x118C in c: d['118C'] = 'DCDC_CFG_REF_MAX_PSNS raw=0x%02X (smb5-reg.h:157; written by qcpmicext FA0, a1-disasm.md:33)' % c[0x118C]
    if 0x1362 in c: d['1362'] = bits(c[0x1362], OPT1)
    if 0x1363 in c: d['1363'] = bits(c[0x1363], OPT2)
    if 0x1365 in c: d['1365'] = 'icl_override_after_apsd=%d' % (c[0x1365] >> 4 & 1)
    if 0x1366 in c:
        d['1366'] = 'mode_chg(HC)=%d usb51=%d usb3p0=%d -> %s' % (c[0x1366] & 1, c[0x1366] >> 1 & 1, c[0x1366] >> 2 & 1, icl_mode(c[0x1366], c.get(0x1370))[1])
    if 0x1370 in c: d['1370'] = 'icl_cfg=%d mA' % ma50(c[0x1370])
    if 0x1380 in c: d['1380'] = bits(c[0x1380], AICLO)
    if 0x1544 in c:
        x = c[0x1544]
        d['1544'] = 'typec_disable=%d snk_only=%d src_only=%d try=%d' % (x & 1, x >> 1 & 1, x >> 2 & 1, x >> 3 & 3)
    return d


def alarms_for(r, last_cfg, fg):
    """Return list of (level, text). ALARM = maintainer limit crossed (> 4350 mV / > 2 A) or T > 45 C."""
    out = []
    c = last_cfg
    if 0x1070 in r and float_mv(r[0x1070]) > LIMIT_MV:
        out.append(('ALARM', '> 4350 mV: float cfg 1070=0x%02X = %d mV' % (r[0x1070], float_mv(r[0x1070]))))
    if 'vbat_mv' in fg and fg['vbat_mv'] > LIMIT_MV:
        out.append(('ALARM', '> 4350 mV: Vbat (FG 41A0) = %d mV' % fg['vbat_mv']))
    if 'tbat_c' in fg and fg['tbat_c'] > LIMIT_T:
        out.append(('ALARM', '> 45 C: Tbat (FG 4288) = %d C' % fg['tbat_c']))
    if 0x1108 in r and ma50(r[0x1108]) > LIMIT_MA:
        out.append(('ALARM', '> 2 A: AICL settled ICL 1108=0x%02X = %d mA' % (r[0x1108], ma50(r[0x1108]))))
    eff, txt = icl_mode(c.get(0x1366), c.get(0x1370))
    if eff is not None and eff > LIMIT_MA:
        out.append(('ALARM', '> 2 A: effective input limit %s' % txt))
    elif c.get(0x1370) is not None and ma50(c[0x1370]) > LIMIT_MA:
        out.append(('INFO', '1370=0x%02X (%d mA) above 2 A but inactive: %s' % (c[0x1370], ma50(c[0x1370]), txt)))
    if 'soc_pct' in fg and 'vbat_mv' in fg and fg['soc_pct'] <= 2 and fg['vbat_mv'] >= 3700:
        out.append(('SUSPECT', 'stuck-1%%: SOC %d%% at Vbat %d mV (known fuel-gauge 1 %% issue; log only, fix nothing)' % (fg['soc_pct'], fg['vbat_mv'])))
    return out


def report(path, show_all=False, out=print):
    head, samples, events, seen = parse(path)
    rc = 0
    out('== a0-decode %s ==' % path)
    for h in head:
        out(h)
    extra = sorted(a for a in seen if a not in WHITELIST)
    if extra:
        out('PARSE-WARN: addresses outside the A0 whitelist in data: ' + ' '.join('%04X' % a for a in extra))
    rev = [e for e in events if e.startswith('REV ')]
    errs = [e for e in events if e.startswith('ERR')]
    out('G2 (REV 51/20): ' + ('OK' if any('OK' in e for e in rev) else 'FAIL/absent'))
    out('G3 (no IOCTL error): ' + ('OK' if not errs else 'FAIL: ' + ' | '.join(errs)))
    if not samples:
        out('no samples')
        return 2 if not head else rc
    last_cfg, prev_dec, g4_bad, g4_n, susp_since = {}, None, 0, 0, None
    segs, seg = [], None
    alarm_count = {}
    for s in samples:
        r = s['r']
        for a in r:
            if (a >> 8) == 0x13 and a >= 0x1340 or a in (0x1061, 0x1070, 0x118C, 0x1544):
                last_cfg[a] = r[a]
        fg = fg_values(r)
        dec = decode_sample(r, last_cfg)
        plug = (r.get(0x1310, 0) >> 4) & 1
        if not plug:
            g4_n += 1
            if r.get(0x150B, 0) & 1:
                g4_bad += 1
        key = {k: dec[k] for k in ('1006', '1308', '1506', '150B', '110B', '1366', '1107', '1108') if k in dec}
        if show_all or key != prev_dec:
            out('-- n=%d %s %s' % (s['n'], s['t'], '(partial)' if s['kind'] == 'P' else ''))
            for k in sorted(dec):
                a = int(k, 16)
                b = r.get(a, last_cfg.get(a))
                out('   %s=%s  %s' % (k, '%02X' % b if b is not None else '??', dec[k]))
            if fg:
                out('   FG   ' + ' '.join('%s=%s' % kv for kv in sorted(fg.items())))
            if s['torn']:
                out('   TORN ' + ','.join('%04X' % a for a in s['torn']))
            prev_dec = key
        for lvl, txt in alarms_for(r, last_cfg, fg):
            k = (lvl, txt.split(':')[0])
            alarm_count[k] = alarm_count.get(k, 0) + 1
            if alarm_count[k] <= 3:
                out('%s n=%d %s %s' % (lvl, s['n'], s['t'], txt))
            if lvl == 'ALARM':
                rc = 1
        if plug and (r.get(0x110B, 0) >> 6) & 1:
            susp_since = susp_since if susp_since is not None else s['n']
        else:
            susp_since = None
        if seg is None or seg['plug'] != plug or seg['apsd'] != r.get(0x1308) or seg['rp'] != r.get(0x1506):
            seg = {'plug': plug, 'apsd': r.get(0x1308), 'rp': r.get(0x1506), 'n0': s['n'], 'n1': s['n'], 'i': [], 'v': [], 'icl': set(), 'aicl': set(), 'mode': set()}
            segs.append(seg)
        seg['n1'] = s['n']
        if 'ibat_ma' in fg: seg['i'].append(fg['ibat_ma'])
        if 'vbat_mv' in fg: seg['v'].append(fg['vbat_mv'])
        if 0x1107 in r: seg['icl'].add(ma50(r[0x1107]))
        if 0x1108 in r: seg['aicl'].add(ma50(r[0x1108]))
        seg['mode'].add(icl_mode(last_cfg.get(0x1366), last_cfg.get(0x1370))[1])
    for k, v in sorted(alarm_count.items()):
        if v > 3:
            out('%s %s: %d samples in total (first 3 shown)' % (k[0], k[1], v))
    # G4 only applies to samples without cable (1310.PLUGIN=0); a plugged-only state has nothing to check
    if g4_n == 0:
        out('G4 (no cable): n/a, cable present (1310.PLUGIN=1) in all %d samples' % len(samples))
    else:
        out('G4 (no cable: 1310.PLUGIN=0 and 150B.CC_ATTACHED=0, %d of %d samples): ' % (g4_n, len(samples))
            + ('OK' if g4_bad == 0 else 'FAIL in %d samples: do not trust the decode' % g4_bad))
    out('== states (segments by plug / APSD / Rp) ==')
    for g in segs:
        ia = round(sum(g['i']) / len(g['i'])) if g['i'] else None
        va = round(sum(g['v']) / len(g['v'])) if g['v'] else None
        pw = round(ia * va / 1000) if ia is not None and va is not None else None
        out('n=%d..%d plug=%d apsd=[%s] rp=[%s] mode=%s icl_status=%s aicl=%s Ibat_avg=%s mA Vbat_avg=%s mV Pbat=%s mW' % (
            g['n0'], g['n1'], g['plug'], bits(g['apsd'] or 0, APSD), bits(g['rp'] or 0, RP), '/'.join(sorted(g['mode'])),
            sorted(g['icl']), sorted(g['aicl']), ia, va, pw))
    for e in events:
        if not e.startswith('REV'):
            out('EVENT ' + e)
    out('RESULT: ' + ('ALARM present (maintainer limit <= 4350 mV, <= 2 A at 5 V, T <= 45 C)' if rc else 'no ALARM'))
    return rc


def main(argv):
    if len(argv) >= 2 and argv[0] == '--encode':
        n = int(argv[1], 0)
        b = encode(n)
        print('encode(%d) = 0x%02X  (as ICL/FCC %d mA, as float %d mV)' % (n, b, ma50(b), float_mv(b)))
        return 0
    if len(argv) >= 2 and argv[0] == '--preimage':
        b = int(argv[1], 0)
        p = preimage(b)
        if p is None:
            print('0x%02X unreachable through qcpmicext (not a multiple of 8)' % b)
            return 2
        print('preimage(0x%02X) = %d (+32k), e.g. %d, %d; as float %d mV, as current %d mA' % (b, p, p, p + 32 * 135, float_mv(b), ma50(b)))
        return 0
    if not argv or argv[0].startswith('-'):
        print(__doc__)
        return 2
    return report(argv[0], show_all='--all' in argv)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
