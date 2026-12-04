#!/usr/bin/env python3
"""vregstatus.py - decode the PipaVregStatus variable written by PipaVregDxe (UEFI-D2 / D2-dry).

  python3 -I tools/vregstatus.py FILE      # raw bytes of the variable (e.g. dumped on Windows with
                                           # GetFirmwareEnvironmentVariableExW, GUID {5d2f7c41-8a6b-4c3e-9f1d-2b7e604ac193})
  python3 -I tools/vregstatus.py --hex "01000000 07000000 ..."
"""
import struct, sys

FMT = '<IIII QQ 5I QQQ I IIIIII 8s8s'   # 120 bytes = sizeof (PIPA_VREG_STATUS)
STAGES = {1: 'entry', 2: 'ReadyToBoot', 3: 'diag', 4: 'cmd-db lookup', 5: 'handle', 6: 'issued', 7: 'done'}
FLAGS = {0: 'KILL_FILE', 1: 'DRY_BUILD', 2: 'VOTE_SENT', 3: 'REDUNDANT(req_id 0)', 4: 'BAD_SLAVE(ldoa16 not VRM)',
         5: 'BAD_REV', 6: 'PMIC_NOT_LDO'}
SPMI = ['not run', 'ok', 'no MMIO in GCD', 'arbiter version', 'no APID for PPID 0x14F', 'timeout', 'transfer error']
RES = ['ldoa16', 'smpa4', 'smpa5', 'smpa6', 'smpc8']


def l16a(b, st):
    if st != 1:
        return f'not read ({SPMI[st] if st < len(SPMI) else st})'
    typ, sub, st1, vlb, vub, mode, en = b[:7]
    mv = vlb | (vub << 8)
    return (f'type={typ:#04x}{"" if typ == 4 else " (NOT LDO!)"} sub={sub:#04x} status1={st1:#04x} vset={mv} mV '
            f'mode={mode:#04x} en_ctl={en:#04x} -> {"ON" if en & 0x80 else "OFF"}')


def main():
    if len(sys.argv) == 3 and sys.argv[1] == '--hex':
        raw = bytes.fromhex(sys.argv[2].replace(' ', ''))
    else:
        raw = open(sys.argv[1], 'rb').read()
    n = struct.calcsize(FMT)
    if len(raw) < n:
        sys.exit(f'too short: {len(raw)} < {n}')
    (ver, stage, flags, rtb, rrev, crev, a0, a1, a2, a3, a4, sth, sti, stc, req,
     typer, iidr, arbv, apid, spb, spa, before, after) = struct.unpack(FMT, raw[:n])
    print(f'version {ver}, stage {stage} ({STAGES.get(stage, "?")}), ReadyToBoot x{rtb}')
    print('flags: ' + (', '.join(v for k, v in FLAGS.items() if flags >> k & 1) or 'none'))
    print(f'RPMh rev {rrev:#x}, CmdDb rev {crev:#x}')
    for name, a in zip(RES, (a0, a1, a2, a3, a4)):
        print(f'  cmd-db {name:7s} = {a:#07x}  slave {(a >> 16) & 7}')
    print(f'create_handle {sth:#x}, issue {sti:#x} req_id {req}, churn_all {stc:#x}')
    if typer != 0xFFFFFFFF:
        itl = typer & 0x1F
        print(f'GICD_TYPER {typer:#010x}: ITLinesNumber {itl} -> max INTID {32 * (itl + 1) - 1:#x}; '
              f'MSI frame 0x320..0x37F {"fits" if 32 * (itl + 1) - 1 >= 0x37F else "DOES NOT FIT"}; IIDR {iidr:#010x}')
    else:
        print('GICD not read')
    print(f'SPMI arbiter {arbv:#010x}, APID {apid:#x}')
    print('L16A before: ' + l16a(before, spb))
    print('L16A after : ' + l16a(after, spa))


if __name__ == '__main__':
    main()
