#!/usr/bin/env python3
# Find the ACPI DSDT inside a UEFI image (raw FD or LZMA-compressed streams inside it).
# Reads the input file only. Usage: python3 -I dsdt_scan.py <image> <output_dir>
import hashlib
import lzma
import os
import struct
import sys


def valid_dsdt(buf, off, out):
    if buf[off:off + 4] != b'DSDT' or off + 36 > len(buf):
        return None
    length = struct.unpack_from('<I', buf, off + 4)[0]
    if length < 36 or length > 1 << 20 or off + length > len(buf):
        return None
    table = buf[off:off + length]
    csum_ok = (sum(table) & 0xFF) == 0
    oemid = table[10:16]
    tableid = table[16:24]
    oemrev = struct.unpack_from('<I', table, 24)[0]
    rev = table[8]
    sha = hashlib.sha256(table).hexdigest()
    name = f'DSDT-{length}-{sha[:16]}.aml'
    path = os.path.join(out, name)
    with open(path, 'wb') as f:
        f.write(table)
    return {
        'offset': off, 'len': length, 'rev': rev, 'csum_ok': csum_ok,
        'oemid': oemid, 'tableid': tableid, 'oemrev': oemrev,
        'sha16': sha[:16], 'file': path,
    }


def scan_blob(buf, label, out, results):
    off = buf.find(b'DSDT')
    while off != -1:
        r = valid_dsdt(buf, off, out)
        if r:
            r['src'] = label
            results.append(r)
        off = buf.find(b'DSDT', off + 1)


def lzma_candidates(data):
    # LZMA-alone header: props(1) + dict(u32 LE), dict is a power of two 4K..64M
    n = len(data)
    i = 0
    while True:
        i = data.find(b'\x5d', i)
        if i == -1 or i + 13 > n:
            break
        d = struct.unpack_from('<I', data, i + 1)[0]
        if 4096 <= d <= 64 << 20 and (d & (d - 1)) == 0:
            yield i
        i += 1


def try_lzma(data, off):
    variants = []
    # variant 1: header with the real size (as in lzma-alone)
    variants.append(data[off:off + 0x2000000])
    # variant 2: no size field: insert 'unknown' (0xFF*8)
    variants.append(data[off:off + 5] + b'\xff' * 8 + data[off + 5:off + 0x2000000])
    for v in variants:
        try:
            dec = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
            out = dec.decompress(v, max_length=64 << 20)
            if len(out) > 1024:
                return out
        except lzma.LZMAError:
            continue
        except Exception:
            continue
    return None


def main():
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    with open(src, 'rb') as f:
        raw = f.read()
    results = []
    scan_blob(raw, 'raw', out, results)
    decoded = 0
    seen = set()
    for off in lzma_candidates(raw):
        blob = try_lzma(raw, off)
        if blob is None:
            continue
        h = hashlib.sha256(blob).digest()
        if h in seen:
            continue
        seen.add(h)
        decoded += 1
        scan_blob(blob, f'lzma@{off:#x}', out, results)
    print(f'image: {src} ({len(raw)} B), LZMA streams decoded: {decoded}')
    uniq = {}
    for r in results:
        uniq.setdefault((r['len'], r['sha16']), r)
    if not uniq:
        print('DSDT not found')
    for r in uniq.values():
        print(
            f"DSDT len={r['len']} rev={r['rev']} csum_ok={r['csum_ok']} "
            f"OEMID={r['oemid']!r} TableID={r['tableid']!r} OEMrev={r['oemrev']} "
            f"sha16={r['sha16']} src={r['src']} off={r['offset']:#x} file={r['file']}"
        )


if __name__ == '__main__':
    main()
