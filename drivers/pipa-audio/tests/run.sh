#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Host tests of pipa-audio (Linux, clang). Installs nothing; binaries go to folder $1 (default: a new mktemp folder).
set -eu
N=$(cd "$(dirname "$0")" && pwd); t=${1:-$(mktemp -d)}; bad=0
F="-g -O1 -fshort-wchar -fno-strict-aliasing -Wall -Wno-unused -Wno-multichar -Wno-four-char-constants -Wno-microsoft -Wno-pointer-sign -Wno-empty-body -I$N/fake"
clang $F -fsanitize=undefined -fno-sanitize=alignment -fno-sanitize-recover=all -o "$t/sound" "$N/sound_test.c"
clang $F -Wl,--unresolved-symbols=ignore-all -no-pie -o "$t/apr" "$N/apr_test.c"
for x in coldstart mic lockmode; do clang -w -fshort-wchar -o "$t/$x" "$N/${x}_test.c"; done
c=$N/../../pipa-common/tests; clang -w -fshort-wchar -pthread -I"$c/linux" -o "$t/soclock" "$c/soclock_test.c"   # linux/windows.h: the Win32 calls of the test on pthreads
for x in sound apr coldstart mic lockmode soclock; do
  if timeout 300 "$t/$x" > "$t/$x.txt" 2>&1; then echo "PASS $x: $(grep -ci '^ok' "$t/$x.txt") ok"; else echo "FAIL $x"; grep -E 'FAIL|RED' "$t/$x.txt" | head; bad=1; fi
done
exit $bad
