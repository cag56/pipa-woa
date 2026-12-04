#!/usr/bin/env python3
"""w2patch.py - binary patch of the randomux69 Mu-Silicium pipa UEFI boot image.

Layout of the base image (all verified at run time, any mismatch aborts):
  Android boot image v1, page 2048, ramdisk/second/dtbo empty
    kernel = gzip(FD) + DTB
      FD = 0x70-byte ARM64 Image stub + outer FV (0x300000)
        outer FV: SEC, uefiplat.cfg, FV_IMAGE file
          FV_IMAGE file -> GUID-defined LZMA section ->
            RAW(empty) + FV_IMAGE section -> DXE FV
              ... FFS 7e374e25-... "AcpiTables" (RAW sections = ACPI tables) ...

Operations:
  --mcfg FILE         append FILE as a new RAW section to the AcpiTables FFS
                      (before its USER_INTERFACE section)
  --acpi-replace FILE replace the RAW section of the AcpiTables FFS whose table
                      signature equals FILE's (e.g. APIC); the order is kept
  --dxe-efi/--dxe-depex/--dxe-guid/--dxe-name [--dxe-raw]
                      append a new DXE_DRIVER FFS at the end of the DXE FV
Every FFS other than the patched/added ones is copied byte-for-byte; files
after AcpiTables only move by the AcpiTables size delta (8-byte aligned).
The DXE FV grows in 4 KiB blocks only if needed. Recompression uses the
edk2 LzmaCompress tool (--lzma). The boot image is rebuilt from the base
header (self-tested: repacking the base kernel must give the base sha256).

Run with python3 -I.
"""
import argparse, gzip, hashlib, lzma, os, struct, subprocess, sys, tempfile, uuid

ACPI_FFS = uuid.UUID('7e374e25-8e01-4fee-87f2-390c23c606cd')
LZMA_GUID = uuid.UUID('ee4e5898-3914-4259-9d6e-dc7bd79403cf')
FV_FS2 = uuid.UUID('8c8ce578-8a3d-4f1c-9935-896185c32dd3')
FD_STUB = 0x70
BLOCK = 0x1000


log_lines = []


def log(s):
    log_lines.append(s)
    print(s)


def die(s):
    print('FATAL: ' + s, file=sys.stderr)
    sys.exit(2)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def a8(x):
    return (x + 7) & ~7


def a4(x):
    return (x + 3) & ~3


# ---------------------------------------------------------------- boot image
def read_bootimg_v1(img):
    if img[:8] != b'ANDROID!':
        die('not an Android boot image')
    ksz, kaddr, rsz, raddr, ssz, saddr, tags, page, hv = struct.unpack_from('<9I', img, 8)
    if hv != 1 or page != 2048 or rsz != 0 or ssz != 0:
        die(f'unexpected boot header: hv={hv} page={page} ramdisk={rsz} second={ssz}')
    dtbo_sz = struct.unpack_from('<I', img, 1632)[0]
    if dtbo_sz != 0:
        die('recovery dtbo present')
    return img[page:page + ksz]


def repack_bootimg_v1(base_img, kernel):
    """Rebuild a v1 boot image from base_img's header with a new kernel.
    Only kernel_size and the mkbootimg SHA-1 id change (id = sha1 over
    kernel, u32 size, ramdisk(empty), 0, second, 0, recovery_dtbo, 0 - same as AOSP mkbootimg)."""
    page = struct.unpack_from('<I', base_img, 36)[0]
    hsz = struct.unpack_from('<I', base_img, 1644)[0]
    if hsz != 1648:
        die('unexpected v1 header size')
    h = bytearray(base_img[:page])
    struct.pack_into('<I', h, 8, len(kernel))
    s1 = hashlib.sha1()
    s1.update(kernel)
    s1.update(struct.pack('<I', len(kernel)))
    for _ in range(3):          # ramdisk (empty file), second (none), recovery_dtbo (none)
        s1.update(struct.pack('<I', 0))
    h[576:608] = s1.digest() + b'\0' * 12
    pad = (-len(kernel)) % page
    return bytes(h) + kernel + b'\0' * pad


def split_kernel(k):
    import zlib
    zlib_d = zlib.decompressobj(16 + zlib.MAX_WBITS)
    fd = zlib_d.decompress(k)
    if not zlib_d.eof:
        die('gzip stream not terminated')
    dtb = zlib_d.unused_data
    if dtb[:4] != b'\xd0\x0d\xfe\xed' or struct.unpack('>I', dtb[4:8])[0] != len(dtb):
        die('DTB after gzip FD not found / size mismatch')
    return fd, dtb


# ---------------------------------------------------------------- FFS / FV
def ffs_header_checksum(hdr):
    h = bytearray(hdr)
    h[16] = 0      # IntegrityCheck.Header
    h[17] = 0      # IntegrityCheck.File
    h[23] = 0      # State
    return (0x100 - (sum(h) & 0xff)) & 0xff


def make_ffs(name, ftype, attr, body):
    if attr & 0x01:
        die('large FFS not supported')
    if attr & 0x40:
        die('FFS_ATTRIB_CHECKSUM not supported')
    size = 24 + len(body)
    if size > 0xffffff:
        die('FFS too large')
    hdr = bytearray(name.bytes_le + b'\0\0' + bytes([ftype, attr]) + size.to_bytes(3, 'little') + b'\0')
    hdr[16] = ffs_header_checksum(hdr)
    hdr[17] = 0xAA
    hdr[23] = 0xF8   # EFI_FILE_HEADER_CONSTRUCTION|VALID|DATA_VALID, erase polarity 1
    return bytes(hdr) + body


def section(stype, body):
    size = 4 + len(body)
    if size > 0xffffff:
        die('section too large')
    return size.to_bytes(3, 'little') + bytes([stype]) + body


def sections_concat(secs):
    out = b''
    for s in secs:
        out += b'\0' * (a4(len(out)) - len(out)) + s
    return out


def parse_sections(buf):
    res, off = [], 0
    while off + 4 <= len(buf):
        sz = int.from_bytes(buf[off:off + 3], 'little')
        if sz == 0xffffff or sz < 4:
            die('unsupported section header')
        res.append((buf[off + 3], buf[off:off + sz]))
        off = a4(off + sz)
    return res


def parse_fv(fv):
    if fv[0x28:0x2c] != b'_FVH':
        die('no _FVH')
    if uuid.UUID(bytes_le=fv[0x10:0x20]) != FV_FS2:
        die('FV is not FFS2')
    flen = struct.unpack_from('<Q', fv, 0x20)[0]
    attr = struct.unpack_from('<I', fv, 0x2c)[0]
    hlen = struct.unpack_from('<H', fv, 0x30)[0]
    extoff = struct.unpack_from('<H', fv, 0x34)[0]
    nblk, blen, z1, z2 = struct.unpack_from('<IIII', fv, 0x38)
    if not attr & 0x800:
        die('FV erase polarity is not 1')
    if hlen != 0x48 or z1 or z2 or nblk * blen != flen or blen != BLOCK:
        die(f'unexpected FV block map {nblk}x{blen} len {flen:#x} hlen {hlen:#x}')
    first = hlen
    if extoff:
        esz = struct.unpack_from('<I', fv, extoff + 16)[0]
        first = a8(extoff + esz)
    files, off = [], first
    while off + 24 <= flen:
        h = fv[off:off + 24]
        if h == b'\xff' * 24:
            break
        if h[19] & 0x01:
            die('large file in FV')
        sz = int.from_bytes(h[20:23], 'little')
        if h[23] != 0xF8:
            die(f'file at {off:#x} has state {h[23]:#x}')
        files.append({'off': off, 'name': uuid.UUID(bytes_le=h[:16]), 'type': h[18], 'attr': h[19],
                      'data': fv[off:off + sz]})
        off = a8(off + sz)
    if set(fv[off:flen]) - {0xff}:
        die('non-erased bytes after last file')
    return {'len': flen, 'first': first, 'files': files, 'end': off}


def build_fv(orig_fv, info, files):
    """Lay files out from info['first'] (8-aligned), grow FV in 4K blocks if needed."""
    body = bytearray(orig_fv[:info['first']])
    for f in files:
        body += b'\xff' * (a8(len(body)) - len(body))
        if len(body) != f.get('off', -1) and f['attr'] & 0x3a:
            die(f'file {f["name"]} must move but has alignment attributes {f["attr"]:#x}')
        body += f['data']
    used = len(body)
    flen = max(info['len'], (used + BLOCK - 1) // BLOCK * BLOCK)
    body += b'\xff' * (flen - used)
    struct.pack_into('<Q', body, 0x20, flen)
    struct.pack_into('<I', body, 0x38, flen // BLOCK)
    struct.pack_into('<H', body, 0x32, 0)
    csum = 0
    for i in range(0, 0x48, 2):
        csum = (csum + struct.unpack_from('<H', body, i)[0]) & 0xffff
    struct.pack_into('<H', body, 0x32, (0x10000 - csum) & 0xffff)
    return bytes(body), used


# ---------------------------------------------------------------- LZMA
def lzma_compress(tool, data, tmpdir):
    i = os.path.join(tmpdir, 'lz.in')
    o = os.path.join(tmpdir, 'lz.out')
    open(i, 'wb').write(data)
    subprocess.run([tool, '-e', '-o', o, i], check=True, stdout=subprocess.DEVNULL)
    out = open(o, 'rb').read()
    if struct.unpack_from('<Q', out, 5)[0] != len(data):
        die('LzmaCompress header size mismatch')
    if lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(out) != data:
        die('LZMA round-trip mismatch')
    return out


# ---------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base', required=True)
    ap.add_argument('--base-sha256', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--lzma', required=True, help='edk2 BaseTools LzmaCompress')
    ap.add_argument('--mcfg')
    ap.add_argument('--acpi-replace')
    ap.add_argument('--dxe-efi')
    ap.add_argument('--dxe-depex')
    ap.add_argument('--dxe-guid')
    ap.add_argument('--dxe-name')
    ap.add_argument('--dxe-raw')
    ap.add_argument('--report')
    a = ap.parse_args()

    img = open(a.base, 'rb').read()
    if sha(img) != a.base_sha256:
        die('base image sha256 mismatch')
    log(f'base {a.base} sha256 {sha(img)}')

    with tempfile.TemporaryDirectory() as td:
        kernel = read_bootimg_v1(img)
        if sha(repack_bootimg_v1(img, kernel)) != a.base_sha256:
            die('repack self-test: repacked base differs from base')
        log('repack self-test: OK (base repacks bit-identical)')

        fd, dtb = split_kernel(kernel)
        log(f'FD {len(fd)} bytes sha256 {sha(fd)}; DTB {len(dtb)} bytes sha256 {sha(dtb)}')
        outer = fd[FD_STUB:]
        oinfo = parse_fv(outer)
        if len(outer) != oinfo['len']:
            die('FD length != stub + outer FV')
        fvimg = [f for f in oinfo['files'] if f['type'] == 0x0b]
        if len(fvimg) != 1 or fvimg[0] is not oinfo['files'][-1]:
            die('expected exactly one FV_IMAGE file, last in outer FV')
        fvf = fvimg[0]
        secs = parse_sections(fvf['data'][24:])
        if len(secs) != 1 or secs[0][0] != 0x02:
            die('FV_IMAGE file does not hold exactly one GUID-defined section')
        gsec = secs[0][1]
        if uuid.UUID(bytes_le=gsec[4:20]) != LZMA_GUID:
            die('GUID section is not LZMA')
        doff, gattr = struct.unpack_from('<HH', gsec, 20)
        if doff != 24:
            die('unexpected GUID section data offset')
        inner = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(gsec[doff:])
        isecs = parse_sections(inner)
        if [t for t, _ in isecs] != [0x19, 0x17]:
            die('inner stream is not RAW + FV_IMAGE')
        raw0 = isecs[0][1]
        dxefv = isecs[1][1][4:]
        dinfo = parse_fv(dxefv)
        if len(dxefv) != dinfo['len']:
            die('DXE FV section length mismatch')
        log(f'DXE FV len {dinfo["len"]:#x}, {len(dinfo["files"])} files, used {dinfo["end"]:#x}')

        names = [f['name'] for f in dinfo['files']]
        files = [dict(f) for f in dinfo['files']]
        changed = []

        if a.mcfg:
            mcfg = open(a.mcfg, 'rb').read()
            if mcfg[:4] != b'MCFG' or struct.unpack_from('<I', mcfg, 4)[0] != len(mcfg) or sum(mcfg) & 0xff:
                die('MCFG file invalid (signature/length/checksum)')
            idx = names.index(ACPI_FFS)
            f = files[idx]
            fsecs = parse_sections(f['data'][24:])
            types = [t for t, _ in fsecs]
            if types[-1] != 0x15 or any(t != 0x19 for t in types[:-1]):
                die(f'AcpiTables FFS layout unexpected: {types}')
            sigs = [b[4:8] for t, b in fsecs if t == 0x19]
            if b'MCFG' in sigs:
                die('base already has MCFG')
            newsecs = [b for _, b in fsecs[:-1]] + [section(0x19, mcfg), fsecs[-1][1]]
            f['data'] = make_ffs(f['name'], f['type'], f['attr'], sections_concat(newsecs))
            if make_ffs(f['name'], f['type'], f['attr'], sections_concat([b for _, b in fsecs])) != dinfo['files'][idx]['data']:
                die('AcpiTables FFS rebuild self-test failed')
            changed.append(f'AcpiTables FFS: + RAW MCFG ({len(mcfg)} B, sha256 {sha(mcfg)}), tables {[s.decode() for s in sigs]} -> +MCFG')

        if a.acpi_replace:
            tbl = open(a.acpi_replace, 'rb').read()
            if len(tbl) < 36 or struct.unpack_from('<I', tbl, 4)[0] != len(tbl) or sum(tbl) & 0xff:
                die('--acpi-replace table invalid (length/checksum)')
            idx = names.index(ACPI_FFS)
            f = files[idx]
            fsecs = parse_sections(f['data'][24:])
            types = [t for t, _ in fsecs]
            if types[-1] != 0x15 or any(t != 0x19 for t in types[:-1]):
                die(f'AcpiTables FFS layout unexpected: {types}')
            hits = [i for i, (t, b) in enumerate(fsecs) if t == 0x19 and b[4:8] == tbl[:4]]
            if len(hits) != 1:
                die(f'expected exactly one {tbl[:4]!r} RAW section, found {len(hits)}')
            old_tbl = fsecs[hits[0]][1][4:]
            if old_tbl == tbl:
                die('replacement table is identical to the base one')
            newsecs = [b for _, b in fsecs]
            newsecs[hits[0]] = section(0x19, tbl)
            f['data'] = make_ffs(f['name'], f['type'], f['attr'], sections_concat(newsecs))
            changed.append(f'AcpiTables FFS: {tbl[:4].decode()} replaced ({len(old_tbl)} B sha256 {sha(old_tbl)} -> '
                           f'{len(tbl)} B sha256 {sha(tbl)})')

        if a.dxe_efi:
            for k in ('dxe_depex', 'dxe_guid', 'dxe_name'):
                if not getattr(a, k):
                    die(f'--{k.replace("_", "-")} required with --dxe-efi')
            g = uuid.UUID(a.dxe_guid)
            if g in names:
                die('DXE GUID already present in FV')
            efi = open(a.dxe_efi, 'rb').read()
            if efi[:2] != b'MZ':
                die('DXE .efi is not PE')
            pe = struct.unpack_from('<I', efi, 0x3c)[0]
            if efi[pe:pe + 4] != b'PE\0\0' or struct.unpack_from('<H', efi, pe + 4)[0] != 0xaa64:
                die('DXE .efi is not AARCH64 PE')
            sub = struct.unpack_from('<H', efi, pe + 24 + 68)[0]
            if sub not in (11, 12):
                die(f'DXE subsystem {sub} is not a boot-service (11) or runtime (12) driver')
            if sub == 12 and struct.unpack_from('<I', efi, pe + 24 + 32)[0] < 0x10000:
                die('runtime driver section alignment < 64 KiB')
            depex = open(a.dxe_depex, 'rb').read()
            if not depex or depex[-1] != 0x08:
                die('depex does not end with END opcode')
            secs_new = [section(0x13, depex), section(0x10, efi)]
            if a.dxe_raw:
                raw = open(a.dxe_raw, 'rb').read()
                if len(raw) != 12 or raw[6] != 1 or any(raw[7:]):
                    die('--dxe-raw must be a valid 12-byte RTCInfo')
                secs_new.append(section(0x19, raw))
            secs_new.append(section(0x15, a.dxe_name.encode('utf-16le') + b'\0\0'))
            files.append({'name': g, 'type': 0x07, 'attr': 0,
                          'data': make_ffs(g, 0x07, 0, sections_concat(secs_new))})
            changed.append(f'+ DXE_DRIVER FFS {g} "{a.dxe_name}" (PE {len(efi)} B sha256 {sha(efi)}, '
                           f'depex {depex.hex()}, raw {"none" if not a.dxe_raw else open(a.dxe_raw, "rb").read().hex()})')

        newfv, used = build_fv(dxefv, dinfo, files)
        # every untouched file must be byte-identical; files before AcpiTables must keep their offsets
        chk = parse_fv(newfv)
        acpi_idx = names.index(ACPI_FFS)
        for i, f in enumerate(dinfo['files']):
            nf = chk['files'][i]
            if nf['name'] != f['name']:
                die('file order changed')
            if (a.mcfg or a.acpi_replace) and i == acpi_idx:
                continue
            if nf['data'] != f['data']:
                die(f'file {f["name"]} changed unexpectedly')
            if i < acpi_idx and nf['off'] != f['off']:
                die(f'file {f["name"]} moved')
        log(f'new DXE FV len {len(newfv):#x} (was {len(dxefv):#x}), used {used:#x}')
        for c in changed:
            log('  ' + c)

        newinner = sections_concat([raw0, section(0x17, newfv)])
        comp = lzma_compress(a.lzma, newinner, td)
        newg = (24 + len(comp)).to_bytes(3, 'little') + bytes([0x02]) + LZMA_GUID.bytes_le + struct.pack('<HH', 24, gattr) + comp
        newfvf = make_ffs(fvf['name'], 0x0b, fvf['attr'], newg)
        newouter = bytearray(outer[:fvf['off']]) + newfvf
        if len(newouter) > oinfo['len']:
            die('outer FV overflow')
        newouter += b'\xff' * (oinfo['len'] - len(newouter))
        newouter = bytes(newouter)
        o2 = parse_fv(newouter)
        for i, f in enumerate(oinfo['files'][:-1]):
            if o2['files'][i]['data'] != f['data'] or o2['files'][i]['off'] != f['off']:
                die('outer FV file changed unexpectedly')
        if newouter[:oinfo['first']] != outer[:oinfo['first']]:
            die('outer FV header changed')
        newfd = fd[:FD_STUB] + newouter
        if len(newfd) != len(fd):
            die('FD length changed')
        log(f'LZMA {len(gsec) - 24} -> {len(comp)} B; outer FV_IMAGE file {len(fvf["data"]):#x} -> {len(newfvf):#x}; '
            f'outer free {oinfo["len"] - fvf["off"] - len(newfvf):#x}')

        gz = gzip.compress(newfd, compresslevel=9, mtime=0)
        newkernel = gz + dtb
        out = repack_bootimg_v1(img, newkernel)
        open(a.out, 'wb').write(out)
        k2 = read_bootimg_v1(out)
        fd2, dtb2 = split_kernel(k2)
        if fd2 != newfd or dtb2 != dtb:
            die('re-read of output image mismatch')
        log(f'FD new sha256 {sha(newfd)}')
        log(f'OUT {a.out} {len(out)} B sha256 {sha(out)}')

    if a.report:
        open(a.report, 'w').write('\n'.join(log_lines) + '\n')


if __name__ == '__main__':
    main()
