#!/usr/bin/env python3
"""acpicheck.py - read-only comparison of pipa UEFI boot images.

usage: python3 -I acpicheck.py --outdir DIR [--expect-changed SIG[,SIG]] [--expect-added SIG[,SIG]] BASE.img NEW1.img [NEW2.img ...]

For every image: unpack boot image -> gzip FD -> outer FV -> LZMA -> DXE FV,
dump every RAW ACPI table of the AcpiTables FFS to DIR/<image>/<SIG>.aml and
compare against BASE:
  - per-table length / sha256 / checksum validity
  - per-FFS (by GUID) identical / changed / added / removed, with UI names
  - outer FV files, the FD stub and the appended DTB
Prints a markdown report to stdout; exit 1 if anything other than the
AcpiTables FFS (+MCFG) and new FFS files differs.
"""
import hashlib, importlib.util, os, sys, uuid, lzma, struct

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('w2patch', os.path.join(_here, 'w2patch.py'))
w2 = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(w2)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def ui_name(data):
    try:
        for t, b in w2.parse_sections(data[24:]):
            if t == 0x15:
                return b[4:].decode('utf-16le').rstrip('\0')
    except SystemExit:
        pass
    return ''


def load(path):
    img = open(path, 'rb').read()
    k = w2.read_bootimg_v1(img)
    fd, dtb = w2.split_kernel(k)
    outer = fd[w2.FD_STUB:]
    oinfo = w2.parse_fv(outer)
    fvf = oinfo['files'][-1]
    gsec = w2.parse_sections(fvf['data'][24:])[0][1]
    inner = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(gsec[24:])
    isecs = w2.parse_sections(inner)
    dxefv = isecs[1][1][4:]
    dinfo = w2.parse_fv(dxefv)
    tables = []
    for f in dinfo['files']:
        if f['name'] == w2.ACPI_FFS:
            for t, b in w2.parse_sections(f['data'][24:]):
                if t == 0x19:
                    tables.append(b[4:])
    return {'img': img, 'fd': fd, 'stub': fd[:w2.FD_STUB], 'dtb': dtb, 'outer': oinfo, 'dxe': dinfo,
            'tables': tables, 'dxefv_len': len(dxefv), 'raw0': isecs[0][1]}


def main():
    args = sys.argv[1:]
    outdir = args[args.index('--outdir') + 1]
    del args[args.index('--outdir'):args.index('--outdir') + 2]
    expect = set()
    if '--expect-changed' in args:
        i = args.index('--expect-changed')
        expect = {x.encode() for x in args[i + 1].split(',') if x}
        del args[i:i + 2]
    expect_added = set()
    if '--expect-added' in args:               # r13a: a table added on purpose (w2patch --acpi-add), by signature
        i = args.index('--expect-added')
        expect_added = {x.encode() for x in args[i + 1].split(',') if x}
        del args[i:i + 2]
    allow_ffs = set()
    if '--allow-changed-ffs' in args:          # r14: an FFS replaced in place on purpose (GUID list)
        i = args.index('--allow-changed-ffs')
        allow_ffs = {uuid.UUID(x) for x in args[i + 1].split(',') if x}
        del args[i:i + 2]
    imgs = [(p, load(p)) for p in args]
    base_p, base = imgs[0]
    bad = 0
    out = []
    for p, d in imgs:
        tag = os.path.splitext(os.path.basename(p))[0]
        dd = os.path.join(outdir, tag)
        os.makedirs(dd, exist_ok=True)
        for t in d['tables']:
            open(os.path.join(dd, t[:4].decode() + '.aml'), 'wb').write(t)
    out.append('## ACPI tables in the AcpiTables FFS\n')
    out.append('| Table | ' + ' | '.join(os.path.basename(p) for p, _ in imgs) + ' | Result |')
    out.append('|---|' + '---|' * len(imgs) + '---|')
    sigs = []
    for _, d in imgs:
        for t in d['tables']:
            if t[:4] not in sigs:
                sigs.append(t[:4])
    for s in sigs:
        cells, vals = [], []
        for _, d in imgs:
            t = [x for x in d['tables'] if x[:4] == s]
            if not t:
                cells.append('—')
                vals.append(None)
                continue
            t = t[0]
            ok = 'ok' if sum(t) & 0xff == 0 else 'BAD-CSUM'
            cells.append(f'{len(t)} B `{sha(t)[:16]}` {ok}')
            vals.append(t)
        same = all(v == vals[0] for v in vals)
        if same:
            res = 'identical'
        elif vals[0] is None and (s == b'MCFG' or s in expect_added) and all(v == vals[1] for v in vals[1:]):
            res = 'NEW (expected)'
        elif s in expect and all(v is not None and sum(v) & 0xff == 0 for v in vals) and all(v == vals[1] for v in vals[1:]):
            res = 'CHANGED (expected)'
        else:
            res = 'DIFFERENT'
            bad += 1
        out.append(f'| {s.decode()} | ' + ' | '.join(cells) + f' | {res} |')

    for p, d in imgs[1:]:
        out.append(f'\n## {os.path.basename(p)} vs {os.path.basename(base_p)}: firmware structure\n')
        out.append(f'- image sha256 `{sha(d["img"])}` ({len(d["img"])} B)')
        out.append(f'- FD stub (0x70) identical: {d["stub"] == base["stub"]}; FD length {len(d["fd"])} (base {len(base["fd"])})')
        out.append(f'- DTB identical: {d["dtb"] == base["dtb"]} (sha256 `{sha(d["dtb"])[:16]}`)')
        if d['stub'] != base['stub'] or d['dtb'] != base['dtb'] or len(d['fd']) != len(base['fd']):
            bad += 1
        ob = base['outer']['files']
        on = d['outer']['files']
        osame = len(ob) == len(on) and all(a['data'] == b['data'] for a, b in zip(ob[:-1], on[:-1]))
        out.append(f'- outer FV: SEC + uefiplat.cfg identical: {osame}; only the compressed FV_IMAGE file differs')
        if not osame:
            bad += 1
        out.append(f'- inner RAW pre-section identical: {d["raw0"] == base["raw0"]}; DXE FV length {d["dxefv_len"]:#x} (base {base["dxefv_len"]:#x})')
        bmap = {f['name']: f for f in base['dxe']['files']}
        nmap = {f['name']: f for f in d['dxe']['files']}
        ident = sum(1 for g in bmap if g in nmap and bmap[g]['data'] == nmap[g]['data'])
        out.append(f'- DXE FV files: base {len(bmap)}, new {len(nmap)}, byte-identical {ident}')
        for g in bmap:
            if g not in nmap:
                out.append(f'  - REMOVED {g} {ui_name(bmap[g]["data"])}')
                bad += 1
            elif bmap[g]['data'] != nmap[g]['data']:
                out.append(f'  - CHANGED {g} "{ui_name(nmap[g]["data"])}" {len(bmap[g]["data"])} -> {len(nmap[g]["data"])} B')
                if g in allow_ffs:
                    out.append('    (allowed by --allow-changed-ffs)')
                elif g != w2.ACPI_FFS:
                    bad += 1
        for g in nmap:
            if g not in bmap:
                out.append(f'  - ADDED {g} "{ui_name(nmap[g]["data"])}" type {nmap[g]["type"]:#x} {len(nmap[g]["data"])} B')
    out.append(f'\nRESULT: {"PASS" if not bad else f"FAIL ({bad})"}')
    print('\n'.join(out))
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
