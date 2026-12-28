#!/usr/bin/env python3
"""fvcompare.py - encoder-independent comparison of two pipa UEFI boot images.

The only part of an image that depends on the LZMA encoder is the compressed FV_IMAGE
file. Everything else (boot header, FD stub, DTB, outer FV without that file) and the
DECOMPRESSED payload (RAW pre-section + DXE FV) must match bit for bit.

  fvcompare.py A.img B.img      exit 0 = identical (or only the LZMA bytes differ),
                                exit 1 = a real difference, exit 2 = error
  fvcompare.py --inner-sha A.img   print sha256 of the decompressed payload

Library use: inner_sha(path) -> hex string of the decompressed LZMA payload,
             layers(path) -> dict of sha256 per layer.
"""
import hashlib, importlib.util, lzma, os, sys

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('w2patch', os.path.join(_here, '..', 'tools', 'w2patch.py'))
w2 = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(w2)


def _h(b):
    return hashlib.sha256(b).hexdigest()


def layers(path):
    img = open(path, 'rb').read()
    k = w2.read_bootimg_v1(img)
    fd, dtb = w2.split_kernel(k)
    outer = fd[w2.FD_STUB:]
    oinfo = w2.parse_fv(outer)
    fvf = oinfo['files'][-1]
    gsec = w2.parse_sections(fvf['data'][24:])[0][1]
    inner = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(gsec[24:])
    others = b''.join(f['data'] for f in oinfo['files'][:-1])
    return {
        'image': _h(img),
        'fd_stub': _h(fd[:w2.FD_STUB]),
        'dtb': _h(dtb),
        'outer_fv_without_FV_IMAGE': _h(others),
        'inner_payload_decompressed': _h(inner),
        'lzma_stream': _h(gsec[24:]),
    }


def inner_sha(path):
    return layers(path)['inner_payload_decompressed']


def main(argv):
    if len(argv) == 2 and argv[0] == '--inner-sha':
        print(inner_sha(argv[1]))
        return 0
    if len(argv) != 2:
        print(__doc__)
        return 2
    a, b = layers(argv[0]), layers(argv[1])
    bad = 0
    for k in a:
        same = a[k] == b[k]
        print(f'{k:30s} {"same" if same else "DIFFERENT"}')
        if not same and k not in ('image', 'lzma_stream'):
            bad = 1
    if a['image'] == b['image']:
        print('RESULT: BIT-IDENTICAL')
        return 0
    if bad:
        print('RESULT: DIFFERENT (decompressed content or headers differ)')
        return 1
    print('RESULT: SAME CONTENT, LZMA bytes differ (other encoder); not bit-identical')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
