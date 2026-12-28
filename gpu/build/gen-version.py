# SPDX-License-Identifier: AGPL-3.0-or-later
# gen-version.py <gen_dxvk_version.py> --root .. --flags .. : the same version of the shader cache on every machine.
# Two things depend on the machine otherwise: the folders inside --flags, and the order of the files (Windows sorts Path without case). LB_MAP: from=to;from=to
import os, sys, argparse, hashlib, pathlib, importlib.util
s = importlib.util.spec_from_file_location('g', sys.argv[1]); g = importlib.util.module_from_spec(s); s.loader.exec_module(g)
p = argparse.ArgumentParser(); [p.add_argument('--' + x) for x in ('root', 'output', 'target', 'compiler', 'flags')]; a = p.parse_args(sys.argv[2:])
for m in os.environ['LB_MAP'].split(';'): x, y = m.split('='); a.flags = a.flags.replace(x, y)
g.sorted = lambda paths: sorted(paths, key=lambda q: q.as_posix())
g.generate(pathlib.Path(a.root), pathlib.Path(a.output), a.target, a.compiler, a.flags); print('version', g.version(pathlib.Path(a.root), a.target, a.compiler, a.flags)); print('flags', a.flags)
