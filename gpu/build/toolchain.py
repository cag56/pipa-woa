# SPDX-License-Identifier: AGPL-3.0-or-later
"""toolchain.py DIR [CACHE] - the tools of build-kernel.sh.

DIR/bin                clang, clang-cl, lld-link, llvm-rc and their headers, LLVM 18.1.8, official release for Windows x64
DIR/inc/{km,shared}    headers, DIR/lib: km ARM64 libraries; WDK and SDK 10.0.26100.6584 from nuget.org
Every archive has a fixed sha256 (about 1 GB in all); CACHE is a folder that may have some of them.  Nothing is installed.
The WDK, the SDK and LLVM come under their own licences and are not part of this repository."""
import hashlib
import pathlib
import subprocess
import sys
import urllib.request
import zipfile

NUGET = 'https://api.nuget.org/v3-flatcontainer/'
SEVEN = 'https://github.com/ip7z/7zip/releases/download/26.06/'
FILES = {       # the sum of LLVM is also the one in microsoft/winget-pkgs, those of 7-Zip in the release on GitHub
    '7zr.exe': (SEVEN + '7zr.exe', 'e80db2dad715a6c5adabe292d31ed54e11f4e9b99ca349827b50573b175891bc'),
    '7z2606-x64.exe': (SEVEN + '7z2606-x64.exe', '9b697f65ecc2d9b0152f5ee96d72dde522a7827690349d9307935dacf40f42ec'),
    'LLVM-18.1.8-win64.exe': ('https://github.com/llvm/llvm-project/releases/download/llvmorg-18.1.8/LLVM-18.1.8-win64.exe',
                              '94af030060d88cc17e9f00ef1663ebdc1126b35e16bebdfa1e807984b70abd8f'),
}
for name, sha in (('wdk.arm64', 'e705b2a63eab891def8f98087666f93e8f21da8e3b5def81a624b83fef5bdae9'),
                  ('wdk.x64', 'c393d03dfb640b5c92f546b32f6770ef68cd3aaf691956e7d66d8e2c28a1b55e'),
                  ('sdk.cpp', '5d31b38205bdd9ac761b4cb39fbbc6b7209b01c11194324afc674d7d119483a0')):
    f = f'microsoft.windows.{name}.10.0.26100.6584.nupkg'
    FILES[f] = (f'{NUGET}microsoft.windows.{name}/10.0.26100.6584/{f}', sha)
INC = 'c/Include/10.0.26100.0/'
LIB = 'c/Lib/10.0.26100.0/km/ARM64/'


def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        while b := f.read(1 << 20):
            h.update(b)
    return h.hexdigest()


def fetch(dl, caches, name):
    url, want = FILES[name]
    for c in [dl, *caches]:
        if (c / name).is_file() and sha256(c / name) == want:
            return c / name
    print('download', name, flush=True)
    urllib.request.urlretrieve(url, dl / name)
    if sha256(dl / name) != want:
        sys.exit(f'STOP: {name} is not the file with sha256 {want}')
    return dl / name


def main():
    out = pathlib.Path(sys.argv[1]).resolve()
    if (out / 'READY').is_file():
        return print('there already:', out)
    dl = out / 'dl'
    dl.mkdir(parents=True, exist_ok=True)
    got = {n: fetch(dl, [pathlib.Path(c) for c in sys.argv[2:]], n) for n in FILES}
    subprocess.run([str(got['7zr.exe']), 'x', '-y', f'-o{dl / "7z"}', str(got['7z2606-x64.exe']), '7z.exe', '7z.dll'], check=True, stdout=subprocess.DEVNULL)
    subprocess.run([str(dl / '7z' / '7z.exe'), 'x', '-y', f'-o{out}', str(got['LLVM-18.1.8-win64.exe']),
                    *(f'bin/{x}.exe' for x in ('clang', 'clang-cl', 'lld-link', 'llvm-rc', 'llvm-readobj', 'llvm-objdump')), 'lib/clang'],
                   check=True, stdout=subprocess.DEVNULL)
    seen = {}
    for name in ('sdk.cpp', 'wdk.arm64', 'wdk.x64'):
        with zipfile.ZipFile(got[f'microsoft.windows.{name}.10.0.26100.6584.nupkg']) as z:
            for n in z.namelist():
                m = n.replace('//', '/')
                if name == 'wdk.x64':
                    to = 'infverif/' + m.split('/')[-1] if m in ('c/tools/10.0.26100.0/x64/infverif.exe', 'c/build/10.0.26100.0/bin/x64/infverif.dll') else None
                elif m.startswith((INC + 'km/', INC + 'shared/')):
                    to = 'inc/' + m[len(INC):]
                else:
                    to = 'lib/km/' + m[len(LIB):] if m.startswith(LIB) and name == 'wdk.arm64' else None
                if to is None or m.endswith('/'):
                    continue
                if '..' in to or ':' in to:
                    sys.exit('STOP: ' + n)
                b = z.read(n)
                if seen.setdefault(to.lower(), b) != b:
                    sys.exit(f'STOP: two different {to}')
                p = out / to
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(b)
    (out / 'READY').write_text('\n'.join(f'{v[1]} *{k}' for k, v in FILES.items()) + '\n')
    print(len(seen), 'files of the WDK and SDK')


main()
