#!/usr/bin/env python3
"""pipa_uefi_patch.py - one wrapper around our patch chain for the pipa UEFI image.

You supply the base image (we ship none). The wrapper:
  1. checks the sha256 of the base (or of the stage you start from) against chain.json;
  2. checks the sha256 of every input (our DXE .efi/.depex built from source, our SSDT .aml);
  3. runs ../tools/w2patch.py step by step, never writing to the input path;
  4. checks every stage with ../tools/acpicheck.py (must say RESULT: PASS);
  5. writes <out-dir>/pipa_uefi-<target>.img and <out-dir>/report.txt with the sha256 of every step and
     the comparison with our reference hashes (bit-identical, or same decompressed content with another LZMA encoder).

It refuses (exit 2) on any mismatch, never overwrites anything, and never starts fastboot or any other
flashing tool. Starting the image is up to you: `fastboot boot` only, never `fastboot flash`.

Example (continue from a D2 image, produce r13a):
  python3 -I pipa_uefi_patch.py --base pipa_uefi-D2.img --start d2 --target r13a \
      --inputs ./inputs --lzma /path/to/LzmaCompress --out-dir ./out

Exit codes: 0 ok, 2 refused/error, 3 ok but not bit-identical to the reference AND --require-reference was given.
"""
import argparse, hashlib, json, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, '..', '..'))
TOOLS = os.path.join(HERE, '..', 'tools')
sys.path.insert(0, HERE)

EXPERIMENTAL_NOTE = ('EXPERIMENTAL: this image has NOT been booted on the tablet. Boot only with `fastboot boot`, '
                     'only after the checks in INSTALL-WINDOWS say GO.')


def die(msg, code=2):
    print('REFUSED: ' + msg, file=sys.stderr)
    sys.exit(code)


def sha_file(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def load_chain():
    with open(os.path.join(HERE, 'chain.json'), encoding='utf-8') as f:
        return json.load(f)


def path_to(chain, start, target):
    """list of stage ids from after `start` up to `target` (inclusive)"""
    st = chain['stages']
    if start not in st or target not in st:
        die(f'unknown stage; known: {", ".join(st)}')
    path, cur = [], target
    while cur != start:
        if cur not in st or 'parent' not in st[cur]:
            die(f'stage {target} is not reachable from {start}')
        path.append(cur)
        cur = st[cur]['parent']
    return list(reversed(path))


def find_input(name, spec, inputs_dir, work, iasl, own_build, notes):
    p = os.path.join(inputs_dir, name) if inputs_dir else None
    if (not p or not os.path.isfile(p)) and spec['kind'] == 'aml' and iasl:
        asl = os.path.join(REPO, spec['asl'])
        if not os.path.isfile(asl):
            die(f'{name}: ASL source {spec["asl"]} not found')
        p = os.path.join(work, name)
        r = subprocess.run([iasl, '-p', p, asl], capture_output=True, text=True)
        if r.returncode != 0 or not os.path.isfile(p):
            die(f'{name}: iasl failed:\n{r.stdout}{r.stderr}')
        notes.append(f'{name}: compiled from {spec["asl"]} with {iasl}')
    if not p or not os.path.isfile(p):
        hint = {'dxe': 'build it with build-dxe.sh from our sources',
                'aml': 'give --iasl or put the compiled table into --inputs',
                'data': 'device-specific data, supply it yourself'}.get(spec['kind'], '')
        die(f'input {name} not found in --inputs ({hint})')
    got = sha_file(p)
    want = spec.get('sha256')
    if want is None:
        notes.append(f'{name}: no reference hash recorded (sha256 {got}); the step hash is the only check')
    elif got != want:
        msg = f'input {name}: sha256 {got} != pinned {want}'
        if not own_build:
            die(msg + ' (a different compiler gives different bytes; use --accept-own-build to continue with your own build; '
                      'the result will then not be bit-comparable to our reference)')
        notes.append('WARNING (own build accepted): ' + msg)
    return p


def run_w2patch(py, base_img, base_sha, out_img, report, lzma_spec, args):
    cmd = [py, '-I', '-B', os.path.join(TOOLS, 'w2patch.py'), '--base', base_img, '--base-sha256', base_sha,
           '--lzma', lzma_spec] + args + ['--out', out_img, '--report', report]
    r = subprocess.run(cmd, capture_output=True, text=True)
    return r.returncode, (r.stdout or '') + (r.stderr or '')


def run_acpicheck(py, outdir, extra, imgs):
    cmd = [py, '-I', '-B', os.path.join(TOOLS, 'acpicheck.py'), '--outdir', outdir] + extra + imgs
    r = subprocess.run(cmd, capture_output=True, text=True)
    out = (r.stdout or '') + (r.stderr or '')
    return ('RESULT: PASS' in out and r.returncode == 0), out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--base', help='the image you supply (the original v1 base, or the image of --start)')
    ap.add_argument('--start', default='v1', help='stage the base file is (default v1)')
    ap.add_argument('--target', default='r13a', help='stage to produce (default r13a)')
    ap.add_argument('--inputs', help='directory with our built DXE (.efi/.depex) and SSDT (.aml) files')
    ap.add_argument('--lzma', help='edk2 LzmaCompress, or liblzma:<path to liblzma-5.dll/.so> (xz >= 5.4)')
    ap.add_argument('--iasl', help='iasl binary: compile the SSDT from our ASL when the .aml is not in --inputs')
    ap.add_argument('--out-dir', help='new or empty directory for the result')
    ap.add_argument('--accept-own-build', action='store_true', help='accept inputs whose hash differs from ours (own compiler)')
    ap.add_argument('--allow-experimental', action='store_true', help='needed for stages marked experimental')
    ap.add_argument('--require-reference', action='store_true', help='exit 3 unless the final image equals our reference sha or its decompressed content')
    ap.add_argument('--compare-ref', help='a reference image to compare with (fvcompare), for tests')
    ap.add_argument('--list', action='store_true', help='list stages and exit')
    ap.add_argument('--dry-run', action='store_true', help='check base and inputs, print the plan, write nothing')
    a = ap.parse_args()
    chain = load_chain()
    st = chain['stages']
    if a.list:
        for k, v in st.items():
            print(f'{k:12s} parent={v.get("parent", "-"):9s} {"EXPERIMENTAL " if v.get("experimental") else ""}{v["desc"]}')
        return 0
    for need in ('base', 'lzma', 'out_dir'):
        if not getattr(a, need):
            die(f'--{need.replace("_", "-")} is required')
    if a.start != 'v1' and st[a.start].get('experimental') and not a.allow_experimental:
        die(f'start stage {a.start} is experimental; add --allow-experimental')
    plan = path_to(chain, a.start, a.target)
    if not plan:
        die('start == target: nothing to do')
    exp = [s for s in plan if st[s].get('experimental')]
    if exp and not a.allow_experimental:
        die(f'stage(s) {", ".join(exp)} are EXPERIMENTAL (not tested on hardware); add --allow-experimental if you accept that')

    base = os.path.abspath(a.base)
    if not os.path.isfile(base):
        die(f'base {base} is not a file')
    want_sha = st[a.start]['output_sha256']
    got_sha = sha_file(base)
    if got_sha != want_sha:
        die(f'base sha256 {got_sha} != expected for stage {a.start}: {want_sha}. This is not the image we built the chain on; stop.')
    out_dir = os.path.abspath(a.out_dir)
    if os.path.exists(out_dir) and (not os.path.isdir(out_dir) or os.listdir(out_dir)):
        die(f'--out-dir {out_dir} exists and is not an empty directory (nothing is ever overwritten)')
    if a.lzma.startswith('liblzma:'):
        if not os.path.isfile(a.lzma[8:]):
            die('liblzma library not found: ' + a.lzma[8:])
    elif not os.path.isfile(a.lzma):
        die('--lzma tool not found: ' + a.lzma)
    inputs_dir = os.path.abspath(a.inputs) if a.inputs else None
    if inputs_dir and not os.path.isdir(inputs_dir):
        die('--inputs is not a directory')

    # collect the inputs used by the plan
    names = []
    for s in plan:
        for step in st[s]['steps']:
            for t in step.get('args', []):
                if t.startswith('{in:'):
                    names.append(t[4:-1])
            if step['kind'] == 'madt-msi':
                pass
    names = list(dict.fromkeys(names))

    work = tempfile.mkdtemp(prefix='pipa-uefi-patch-')
    notes, res = [], {}
    try:
        for n in names:
            res[n] = find_input(n, chain['inputs'][n], inputs_dir, work, a.iasl, a.accept_own_build, notes)
        print(f'base ok: stage {a.start}, sha256 {got_sha}')
        print('plan: ' + ' -> '.join([a.start] + plan))
        for n, p in res.items():
            print(f'input ok: {n} {sha_file(p)}')
        for n in notes:
            print('note: ' + n)
        if a.dry_run:
            print('dry-run: nothing written')
            return 0

        os.makedirs(out_dir, exist_ok=True)
        py = sys.executable
        cur_img, cur_sha = base, got_sha
        report = [f'pipa_uefi_patch report', f'base: stage {a.start} sha256 {got_sha}', f'lzma: {a.lzma}']
        report += ['note: ' + n for n in notes]
        own = a.accept_own_build and any('own build' in n for n in notes)
        step_no = 0
        for s in plan:
            stage = st[s]
            stage_in = cur_img
            for step in stage['steps']:
                step_no += 1
                out_img = os.path.join(work, f'step{step_no:02d}.img')
                rep = os.path.join(work, f'step{step_no:02d}-report.txt')
                if step['kind'] == 'madt-msi':
                    ok, o = run_acpicheck(py, os.path.join(work, 'acpi-msi'), [], [cur_img])
                    apic = os.path.join(work, 'acpi-msi', os.path.splitext(os.path.basename(cur_img))[0], 'APIC.aml')
                    if not os.path.isfile(apic):
                        die('could not extract APIC from ' + cur_img + '\n' + o)
                    new_apic = os.path.join(work, 'APIC-msi.aml')
                    r = subprocess.run([py, '-I', '-B', os.path.join(TOOLS, 'madt_msi.py'), '--in', apic, '--out', new_apic,
                                        '--base', step['msi_base'], '--spi-base', step['spi_base'], '--spi-count', step['spi_count']],
                                       capture_output=True, text=True)
                    if r.returncode != 0:
                        die('madt_msi failed:\n' + r.stdout + r.stderr)
                    args = ['--acpi-replace', new_apic]
                else:
                    args = [res[t[4:-1]] if t.startswith('{in:') else t for t in step['args']]
                code, o = run_w2patch(py, cur_img, cur_sha, out_img, rep, a.lzma, args)
                if code != 0:
                    die(f'w2patch failed at step "{step["name"]}":\n{o}')
                new_sha = sha_file(out_img)
                line = f'step {step_no} [{s}] {step["name"]}: sha256 {new_sha}'
                want = step.get('expect_sha256')
                if want:
                    if new_sha != want:
                        msg = f'{line} != expected {want}'
                        if not a.accept_own_build:
                            die(msg)
                        report.append('WARNING (own build accepted): ' + msg)
                    else:
                        line += ' (= our reference)'
                print(line)
                report.append(line)
                cur_img, cur_sha = out_img, new_sha
            if 'acpicheck' in stage:
                ok, o = run_acpicheck(py, os.path.join(work, 'acpi-' + s), stage['acpicheck'], [stage_in, cur_img])
                if not ok:
                    die(f'acpicheck of stage {s} did not PASS:\n{o}')
                print(f'acpicheck {s}: RESULT: PASS')
                report.append(f'acpicheck {s}: PASS')

        # final comparison with our reference
        final = st[a.target]
        import fvcompare
        inner = fvcompare.inner_sha(cur_img)
        verdict = 'NOT COMPARED'
        bitid = cur_sha == final['output_sha256']
        same_content = inner == final.get('inner_sha256')
        if bitid:
            verdict = 'BIT-IDENTICAL to our reference'
        elif same_content:
            verdict = ('SAME CONTENT as our reference (decompressed volumes identical); the compressed bytes differ because our reference '
                       f'was made with {final.get("output_encoder", "?")} and yours is another encoder/version. This is expected and not an error.')
        else:
            verdict = ('DIFFERENT from our reference (decompressed content differs)'
                       + (' - expected, you accepted your own build' if a.accept_own_build else ' - UNEXPECTED, do not use this image'))
        if a.compare_ref:
            r = subprocess.run([py, '-I', '-B', os.path.join(HERE, 'fvcompare.py'), cur_img, a.compare_ref], capture_output=True, text=True)
            report.append('compare-ref:\n' + r.stdout)
        if not bitid and not same_content and not a.accept_own_build:
            die('result differs from our reference in content although all inputs matched our hashes: ' + verdict)
        dest = os.path.join(out_dir, f'pipa_uefi-{a.target}.img')
        if os.path.exists(dest):
            die('output exists')
        shutil.copyfile(cur_img, dest)
        report += [f'target: {a.target}', f'output: {dest}', f'output sha256: {cur_sha}', f'decompressed payload sha256: {inner}',
                   f'reference sha256: {final["output_sha256"]} (encoder {final.get("output_encoder", "?")})', f'verdict: {verdict}']
        if exp or final.get('experimental'):
            report.append(EXPERIMENTAL_NOTE)
        report.append('Start with: fastboot boot <image>   (never fastboot flash)')
        with open(os.path.join(out_dir, 'report.txt'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(report) + '\n')
        print(f'output: {dest}\noutput sha256: {cur_sha}\nverdict: {verdict}')
        if exp or final.get('experimental'):
            print(EXPERIMENTAL_NOTE)
        if a.require_reference and not (bitid or same_content):
            return 3
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
