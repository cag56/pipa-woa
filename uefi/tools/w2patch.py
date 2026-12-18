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
  --acpi-add FILE     (r13a) append FILE (any valid ACPI table except the
                      fixed-role ones: DSDT/FACP/FACS/RSDT/XSDT/RSD ) as a new
                      RAW section before the USER_INTERFACE section; refused if
                      a table with the same signature AND OEM Table ID exists;
                      every old section must stay byte-identical, in order
  --dxe-efi/--dxe-depex/--dxe-guid/--dxe-name [--dxe-raw]
                      append a new DXE_DRIVER FFS at the end of the DXE FV
  --dxe-bytepatch GUID OLDHEX NEWHEX COUNT
                      (kep) same-length in-place replacement inside the PE32
                      section of FFS GUID (DXE_DRIVER, attr 0); OLD must occur
                      exactly COUNT times (in the PE and in the whole DXE FV),
                      NEW must not occur in the base PE, no base relocation may
                      touch the bytes, PE CheckSum must be 0; must be the only
                      operation; the DXE FV must differ only in those bytes
  --lzma liblzma:DLL  compress with liblzma >= 5.4 (LZMA1EXT, known size, no EOPM)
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


def lzma_compress_liblzma(dll, data, props_hdr):
    """--lzma liblzma:<path to liblzma-5.dll> (xz >= 5.4, e.g. Git for Windows
    ucrt64). Classic .lzma stream like edk2 LzmaCompress: 13-byte header with the
    base image's props/dict and the REAL size, and NO end-of-payload marker
    (LZMA_FILTER_LZMA1EXT with ext_size = len(data), ext_flags = 0).
    Verified by liblzma decode with known size and EOPM forbidden (which also
    requires the range coder to finish with code == 0, the condition edk2
    LzmaDec_DecodeToDic uses for LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK) and
    by python's lzma FORMAT_ALONE decoder."""
    import ctypes
    if len(props_hdr) != 5:
        die('lzma props header must be 5 bytes')
    pb, rest = divmod(props_hdr[0], 45)
    lp, lc = divmod(rest, 9)
    dsz = struct.unpack_from('<I', props_hdr, 1)[0]
    L = ctypes.CDLL(dll)
    L.lzma_version_string.restype = ctypes.c_char_p
    ver = L.lzma_version_string().decode()
    if tuple(int(x) for x in ver.split('.')[:2]) < (5, 4):
        die(f'liblzma {ver} < 5.4 (no LZMA1EXT)')

    class Opt(ctypes.Structure):
        _fields_ = [('dict_size', ctypes.c_uint32), ('preset_dict', ctypes.c_void_p), ('preset_dict_size', ctypes.c_uint32),
                    ('lc', ctypes.c_uint32), ('lp', ctypes.c_uint32), ('pb', ctypes.c_uint32), ('mode', ctypes.c_int),
                    ('nice_len', ctypes.c_uint32), ('mf', ctypes.c_int), ('depth', ctypes.c_uint32),
                    ('ext_flags', ctypes.c_uint32), ('ext_size_low', ctypes.c_uint32), ('ext_size_high', ctypes.c_uint32),
                    ('reserved_int4', ctypes.c_uint32), ('re1', ctypes.c_int), ('re2', ctypes.c_int), ('re3', ctypes.c_int),
                    ('re4', ctypes.c_int), ('rp1', ctypes.c_void_p), ('rp2', ctypes.c_void_p)]

    class Filt(ctypes.Structure):
        _fields_ = [('id', ctypes.c_uint64), ('options', ctypes.c_void_p)]
    LZMA1EXT, VLI_UNKNOWN = 0x4000000000000002, 0xFFFFFFFFFFFFFFFF
    o = Opt()
    if L.lzma_lzma_preset(ctypes.byref(o), ctypes.c_uint32(9 | 0x80000000)):
        die('lzma_lzma_preset failed')
    o.dict_size, o.lc, o.lp, o.pb = dsz, lc, lp, pb
    o.ext_flags, o.ext_size_low, o.ext_size_high = 0, len(data) & 0xFFFFFFFF, len(data) >> 32
    fl = (Filt * 2)(Filt(LZMA1EXT, ctypes.cast(ctypes.byref(o), ctypes.c_void_p)), Filt(VLI_UNKNOWN, None))
    osz = len(data) + len(data) // 2 + 65536
    out = ctypes.create_string_buffer(osz)
    pos = ctypes.c_size_t(0)
    L.lzma_raw_buffer_encode.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t,
                                         ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_size_t]
    r = L.lzma_raw_buffer_encode(fl, None, data, len(data), out, ctypes.byref(pos), osz)
    if r != 0:
        die(f'lzma_raw_buffer_encode failed: {r}')
    raw = out.raw[:pos.value]
    # decode back with liblzma: known size, EOPM not allowed, must consume every byte
    dbuf = ctypes.create_string_buffer(len(data) + 16)
    ipos, opos = ctypes.c_size_t(0), ctypes.c_size_t(0)
    L.lzma_raw_buffer_decode.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_size_t),
                                         ctypes.c_size_t, ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_size_t]
    r = L.lzma_raw_buffer_decode(fl, None, raw, ctypes.byref(ipos), len(raw), dbuf, ctypes.byref(opos), len(data) + 16)
    if r != 0 or ipos.value != len(raw) or opos.value != len(data) or dbuf.raw[:len(data)] != data:
        die(f'liblzma known-size/no-EOPM round trip failed: ret {r} in {ipos.value}/{len(raw)} out {opos.value}')
    res = props_hdr + struct.pack('<Q', len(data)) + raw
    if lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(res) != data:
        die('python FORMAT_ALONE round trip mismatch')
    return res, ver


def pe_reloc_hits(pe, ranges):
    """Base relocations of PE image `pe` (file bytes) that touch any file-offset range [a,b)."""
    p = struct.unpack_from('<I', pe, 0x3c)[0]
    nsec = struct.unpack_from('<H', pe, p + 6)[0]
    osz = struct.unpack_from('<H', pe, p + 20)[0]
    oh = p + 24
    secs = [struct.unpack_from('<8sIIII', pe, oh + osz + 40 * i) for i in range(nsec)]

    def f2r(o):
        for _, vs, va, rs, ro in secs:
            if ro <= o < ro + rs:
                return va + o - ro
        die(f'file offset {o:#x} not inside any PE section')
    rr = [(f2r(a), f2r(a) + (b - a)) for a, b in ranges]
    nrva = struct.unpack_from('<I', pe, oh + 108)[0]
    if nrva < 6:
        return []
    rva, size = struct.unpack_from('<II', pe, oh + 112 + 5 * 8)
    if not rva:
        return []
    ro = None
    for _, vs, va, rs, raw in secs:
        if va <= rva < va + rs:
            ro = raw + rva - va
    if ro is None:
        die('reloc directory not in file')
    hits, o, end = [], ro, ro + size
    widths = {0: 0, 3: 4, 10: 8}
    while o + 8 <= end:
        pg, bs = struct.unpack_from('<II', pe, o)
        if bs < 8:
            break
        for i in range((bs - 8) // 2):
            e = struct.unpack_from('<H', pe, o + 8 + 2 * i)[0]
            t, a = e >> 12, pg + (e & 0xfff)
            if t not in widths:
                die(f'unsupported relocation type {t} at RVA {a:#x}')
            wdt = widths[t]
            if wdt and any(a < hi and lo < a + wdt for lo, hi in rr):
                hits.append((t, a))
        o += bs
    return hits


def ui_name_of(f):
    for t, b in parse_sections(f['data'][24:]):
        if t == 0x15:
            return b[4:].decode('utf-16le', errors='replace').rstrip('\0')
    return '?'


def dxe_bytepatch(f, old, new, count):
    """In-place same-length replacement inside the PE32 section of one FFS.
    Returns (new FFS bytes, list of absolute offsets inside the FFS)."""
    if len(old) != len(new) or not old or old == new:
        die('--dxe-bytepatch: OLD/NEW must be non-empty, different and of equal length')
    if f['type'] != 0x07 or f['attr'] != 0:
        die(f'--dxe-bytepatch: FFS {f["name"]} is not a DXE_DRIVER with attr 0 (type {f["type"]:#x} attr {f["attr"]:#x})')
    secs = parse_sections(f['data'][24:])
    if make_ffs(f['name'], f['type'], f['attr'], sections_concat([b for _, b in secs])) != f['data']:
        die('--dxe-bytepatch: FFS rebuild self-test failed')
    pes, off = [], 24
    for t, b in secs:
        off += (-off) % 4
        if t == 0x10:
            pes.append((off + 4, b[4:]))
        off += len(b)
    if len(pes) != 1:
        die(f'--dxe-bytepatch: expected exactly one PE32 section, found {len(pes)}')
    peoff, pe = pes[0]
    if f['data'][peoff:peoff + len(pe)] != pe or pe[:2] != b'MZ':
        die('--dxe-bytepatch: PE32 section offset self-test failed')
    p = struct.unpack_from('<I', pe, 0x3c)[0]
    if pe[p:p + 4] != b'PE\0\0' or struct.unpack_from('<H', pe, p + 4)[0] != 0xaa64:
        die('--dxe-bytepatch: not an AARCH64 PE')
    if struct.unpack_from('<I', pe, p + 24 + 64)[0] != 0:
        die('--dxe-bytepatch: PE CheckSum field is non-zero (recompute not implemented)')
    hits, i = [], pe.find(old)
    while i >= 0:
        hits.append(i)
        i = pe.find(old, i + 1)
    if len(hits) != count:
        die(f'--dxe-bytepatch: OLD found {len(hits)} times in the PE, expected {count} -> STOP')
    if f['data'].count(old) != count:
        die('--dxe-bytepatch: OLD also occurs outside the PE32 section -> STOP')
    if pe.find(new) >= 0:
        die('--dxe-bytepatch: NEW already present in the base PE (result would be ambiguous)')
    for a, b in zip(hits, hits[1:]):
        if b < a + len(old):
            die('--dxe-bytepatch: overlapping OLD occurrences')
    rel = pe_reloc_hits(pe, [(h, h + len(old)) for h in hits])
    if rel:
        die(f'--dxe-bytepatch: base relocations touch the patched bytes: {rel}')
    data = bytearray(f['data'])
    for h in hits:
        data[peoff + h:peoff + h + len(old)] = new
    data = bytes(data)
    if len(data) != len(f['data']) or data[:24] != f['data'][:24]:
        die('--dxe-bytepatch: FFS header/size changed')
    if make_ffs(f['name'], f['type'], f['attr'], data[24:]) != data:
        die('--dxe-bytepatch: FFS header checksum no longer valid')
    diff = [k for k in range(len(data)) if data[k] != f['data'][k]]
    allowed = {peoff + h + j for h in hits for j in range(len(old))}
    if not diff or set(diff) - allowed:
        die('--dxe-bytepatch: bytes outside the OLD windows changed')
    if data.count(old) != 0 or data.count(new) != count:
        die('--dxe-bytepatch: post-patch OLD/NEW counts wrong')
    return data, [peoff + h for h in hits], diff


# ---------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base', required=True)
    ap.add_argument('--base-sha256', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--lzma', required=True,
                    help='edk2 BaseTools LzmaCompress, or liblzma:<liblzma-5.dll> (>=5.4; no EOPM, see lzma_compress_liblzma)')
    ap.add_argument('--dxe-bytepatch', nargs=4, metavar=('GUID', 'OLDHEX', 'NEWHEX', 'COUNT'),
                    help='kep: same-length in-place byte replacement inside the PE32 section of FFS GUID; '
                         'OLD must occur exactly COUNT times; every other FFS byte-identical at the same offset')
    ap.add_argument('--mcfg')
    ap.add_argument('--acpi-replace')
    ap.add_argument('--acpi-add', help='r13a: append one ACPI table (e.g. SSDT) to the AcpiTables FFS')
    ap.add_argument('--dxe-efi', '--dxe-add', dest='dxe_efi', help='add a new DXE_DRIVER FFS (--dxe-add is an alias)')
    ap.add_argument('--dxe-ssdt', action='append', default=[],
                    help='ps1: embed this SSDT as a RAW section (in order) in the DXE FFS added by --dxe-efi')
    ap.add_argument('--acpi-remove', action='append', default=[],
                    help='ps1: UNTESTED (not used by any build): remove the SSDT RAW section of the AcpiTables FFS: SSDT:OEMTABLEID (exactly one match)')
    ap.add_argument('--dxe-depex')
    ap.add_argument('--dxe-guid')
    ap.add_argument('--dxe-name')
    ap.add_argument('--dxe-raw')
    ap.add_argument('--dxe-replace', action='store_true',
                    help='r14: replace the existing FFS with --dxe-guid in place (keeps its RAW and UI sections unless --dxe-raw)')
    ap.add_argument('--report')
    a = ap.parse_args()

    if a.dxe_ssdt and not a.dxe_efi:
        die('--dxe-ssdt requires --dxe-add/--dxe-efi')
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

        for spec in a.acpi_remove:
            sig, _, oem = spec.partition(':')
            if sig != 'SSDT' or len(oem) != 8:
                die('--acpi-remove: only SSDT:<8-char OEM Table ID> is supported')
            idx = names.index(ACPI_FFS)
            f = files[idx]
            fsecs = parse_sections(f['data'][24:])
            types = [t for t, _ in fsecs]
            if types[-1] != 0x15 or any(t != 0x19 for t in types[:-1]):
                die(f'AcpiTables FFS layout unexpected: {types}')
            if make_ffs(f['name'], f['type'], f['attr'], sections_concat([b for _, b in fsecs])) != f['data']:
                die('AcpiTables FFS rebuild self-test failed')
            hits = [i for i, (t, b) in enumerate(fsecs) if t == 0x19 and b[4:8] == b'SSDT' and b[4 + 16:4 + 24] == oem.encode()]
            if len(hits) != 1:
                die(f'--acpi-remove: expected exactly one SSDT {oem}, found {len(hits)}')
            gone = fsecs[hits[0]][1][4:]
            newsecs = [b for i, (_, b) in enumerate(fsecs) if i != hits[0]]
            f['data'] = make_ffs(f['name'], f['type'], f['attr'], sections_concat(newsecs))
            changed.append(f'AcpiTables FFS: - RAW SSDT {oem} ({len(gone)} B sha256 {sha(gone)}); other sections byte-identical')

        if a.acpi_add:
            tbl = open(a.acpi_add, 'rb').read()
            if len(tbl) < 36 or struct.unpack_from('<I', tbl, 4)[0] != len(tbl) or sum(tbl) & 0xff:
                die('--acpi-add table invalid (length/checksum)')
            if tbl[:4] in (b'DSDT', b'FACP', b'FACS', b'RSDT', b'XSDT', b'RSD ') or not all(0x20 <= c < 0x7f for c in tbl[:4]):
                die(f'--acpi-add: signature {tbl[:4]!r} not allowed (fixed-role table or not printable)')
            idx = names.index(ACPI_FFS)
            f = files[idx]
            fsecs = parse_sections(f['data'][24:])
            types = [t for t, _ in fsecs]
            if types[-1] != 0x15 or any(t != 0x19 for t in types[:-1]):
                die(f'AcpiTables FFS layout unexpected: {types}')
            dup = [b[4:] for t, b in fsecs if t == 0x19 and b[4:8] == tbl[:4] and b[4 + 16:4 + 24] == tbl[16:24]]
            if dup:
                die(f'--acpi-add: {tbl[:4]!r} with OEM Table ID {tbl[16:24]!r} already present')
            if make_ffs(f['name'], f['type'], f['attr'], sections_concat([b for _, b in fsecs])) != f['data']:
                die('AcpiTables FFS rebuild self-test failed')
            newsecs = [b for _, b in fsecs[:-1]] + [section(0x19, tbl), fsecs[-1][1]]
            f['data'] = make_ffs(f['name'], f['type'], f['attr'], sections_concat(newsecs))
            chk = parse_sections(f['data'][24:])
            if [b for _, b in chk[:-2]] != [b for _, b in fsecs[:-1]] or chk[-1][1] != fsecs[-1][1] or chk[-2][1][4:] != tbl:
                die('--acpi-add: re-parse of the new AcpiTables FFS differs from old sections + table')
            sigs = [b[4:8].decode() for t, b in fsecs if t == 0x19]
            changed.append(f'AcpiTables FFS: + RAW {tbl[:4].decode()} OEM {tbl[10:16].decode(errors="replace").strip()}/'
                           f'{tbl[16:24].decode(errors="replace").strip()} rev {struct.unpack_from("<I", tbl, 24)[0]:#x} '
                           f'({len(tbl)} B, sha256 {sha(tbl)}), tables {sigs} -> +{tbl[:4].decode()}; old sections byte-identical')

        if a.dxe_efi:
            for k in ('dxe_depex', 'dxe_guid', 'dxe_name'):
                if not getattr(a, k):
                    die(f'--{k.replace("_", "-")} required with --dxe-efi')
            g = uuid.UUID(a.dxe_guid)
            if a.dxe_replace:
                if names.count(g) != 1:
                    die('--dxe-replace: DXE GUID not present exactly once in FV')
            elif g in names:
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
            old_raw = None
            if a.dxe_replace:
                ridx = names.index(g)
                rf = dinfo['files'][ridx]
                if rf['type'] != 0x07 or rf['attr'] != 0:
                    die('--dxe-replace: old FFS is not a DXE_DRIVER with attr 0')
                osecs = parse_sections(rf['data'][24:])
                otypes = [t for t, _ in osecs]
                if otypes not in ([0x13, 0x10, 0x15], [0x13, 0x10, 0x19, 0x15]):
                    die(f'--dxe-replace: old FFS layout unexpected: {otypes}')
                if make_ffs(g, 0x07, 0, sections_concat([b for _, b in osecs])) != rf['data']:
                    die('--dxe-replace: old FFS rebuild self-test failed')
                if osecs[-1][1][4:] != a.dxe_name.encode('utf-16le') + b'\0\0':
                    die('--dxe-replace: UI name differs')
                if osecs[0][1][4:] != open(a.dxe_depex, 'rb').read():
                    die('--dxe-replace: depex differs from the old one')
                if 0x19 in otypes and not a.dxe_raw:
                    old_raw = osecs[otypes.index(0x19)][1]
            if old_raw is not None:
                secs_new.append(old_raw)
            if a.dxe_raw:
                raw = open(a.dxe_raw, 'rb').read()
                if len(raw) != 12 or raw[6] != 1 or any(raw[7:]):
                    die('--dxe-raw must be a valid 12-byte RTCInfo')
                secs_new.append(section(0x19, raw))
            for sp in a.dxe_ssdt:
                t = open(sp, 'rb').read()
                if len(t) < 36 or t[:4] != b'SSDT' or struct.unpack_from('<I', t, 4)[0] != len(t) or sum(t) & 0xff:
                    die(f'--dxe-ssdt {sp}: not a valid SSDT (signature/length/checksum)')
                secs_new.append(section(0x19, t))
                changed.append(f'  DXE FFS RAW SSDT OEM {t[16:24].decode(errors="replace")} ({len(t)} B sha256 {sha(t)})')
            secs_new.append(section(0x15, a.dxe_name.encode('utf-16le') + b'\0\0'))
            newffs = {'name': g, 'type': 0x07, 'attr': 0,
                      'data': make_ffs(g, 0x07, 0, sections_concat(secs_new))}
            if a.dxe_replace:
                files[ridx] = newffs
                changed.append(f'~ DXE_DRIVER FFS {g} replaced in place: {len(rf["data"])} -> {len(newffs["data"])} B, '
                               f'old raw {"kept " + old_raw[4:].hex() if old_raw is not None else "none"}')
            else:
                files.append(newffs)
            changed.append(f'+ DXE_DRIVER FFS {g} "{a.dxe_name}" (PE {len(efi)} B sha256 {sha(efi)}, '
                           f'depex {depex.hex()}, raw {"none" if not a.dxe_raw else open(a.dxe_raw, "rb").read().hex()})')

        bp_guid, bp_abs = None, []
        if a.dxe_bytepatch:
            g_s, old_h, new_h, cnt_s = a.dxe_bytepatch
            bp_guid = uuid.UUID(g_s)
            if names.count(bp_guid) != 1:
                die('--dxe-bytepatch: GUID not present exactly once in the DXE FV')
            if any(getattr(a, k) for k in ('mcfg', 'acpi_replace', 'acpi_add', 'acpi_remove', 'dxe_efi')):
                die('--dxe-bytepatch must be the only operation of a build')
            old_b, new_b, cnt = bytes.fromhex(old_h), bytes.fromhex(new_h), int(cnt_s, 0)
            bidx = names.index(bp_guid)
            if dxefv.count(old_b) != cnt:
                die(f'--dxe-bytepatch: OLD occurs {dxefv.count(old_b)} times in the whole DXE FV, expected {cnt} -> STOP')
            ndata, hits, diff = dxe_bytepatch(dinfo['files'][bidx], old_b, new_b, cnt)
            files[bidx] = dict(dinfo['files'][bidx], data=ndata)
            base_off = dinfo['files'][bidx]['off']
            bp_abs = sorted(base_off + k for k in diff)
            changed.append(f'~ DXE FFS {bp_guid} "{ui_name_of(dinfo["files"][bidx])}" bytepatch {old_h} -> {new_h} x{cnt}: '
                           f'FFS offsets {[hex(h) for h in hits]}, changed bytes at DXE FV offsets {[hex(x) for x in bp_abs]}')

        newfv, used = build_fv(dxefv, dinfo, files)
        if a.dxe_bytepatch:
            if len(newfv) != len(dxefv) or newfv[:dinfo['first']] != dxefv[:dinfo['first']]:
                die('--dxe-bytepatch: FV header/length changed')
            fvdiff = [k for k in range(len(dxefv)) if newfv[k] != dxefv[k]]
            if fvdiff != bp_abs:
                die(f'--dxe-bytepatch: DXE FV differs outside the patch: {[hex(x) for x in fvdiff[:16]]}')
            log(f'bytepatch: DXE FV differs from base in exactly {len(fvdiff)} byte(s): {[hex(x) for x in fvdiff]}')
        # every untouched file must be byte-identical; files before AcpiTables must keep their offsets
        chk = parse_fv(newfv)
        acpi_idx = names.index(ACPI_FFS)
        for i, f in enumerate(dinfo['files']):
            nf = chk['files'][i]
            if nf['name'] != f['name']:
                die('file order changed')
            if (a.mcfg or a.acpi_replace or a.acpi_add or a.acpi_remove) and i == acpi_idx:
                continue
            if a.dxe_bytepatch:
                if nf['off'] != f['off'] or len(nf['data']) != len(f['data']) or nf['data'][:24] != f['data'][:24]:
                    die(f'--dxe-bytepatch: file {f["name"]} moved / resized / header changed')
                if nf['name'] == bp_guid:
                    continue
            if a.dxe_replace and nf['name'] == uuid.UUID(a.dxe_guid):
                if i <= acpi_idx:
                    die('--dxe-replace: replaced FFS is not after AcpiTables')
                continue
            if nf['data'] != f['data']:
                die(f'file {f["name"]} changed unexpectedly')
            if i < acpi_idx and nf['off'] != f['off']:
                die(f'file {f["name"]} moved')
        log(f'new DXE FV len {len(newfv):#x} (was {len(dxefv):#x}), used {used:#x}')
        for c in changed:
            log('  ' + c)

        newinner = sections_concat([raw0, section(0x17, newfv)])
        if a.lzma.startswith('liblzma:'):
            comp, lver = lzma_compress_liblzma(a.lzma[8:], newinner, gsec[doff:doff + 5])
            log(f'LZMA: liblzma {lver} LZMA1EXT (base props {gsec[doff:doff + 5].hex()}, real size, no EOPM)')
        else:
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
