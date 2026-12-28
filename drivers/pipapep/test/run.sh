#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# run.sh -- host tests of pipapep: plain C models of the driver logic, then the mutant checks (every mutant must be caught).
# Nothing is installed and nothing touches hardware; build products go to a temporary directory.
set -euo pipefail
T=$(cd "$(dirname "$0")" && pwd); B=$(mktemp -d); trap 'rm -rf "$B"' EXIT
# run NAME [cc options]: build NAME.c and run it; a build error or a failed check stops everything
run() { local n=$1; shift; cc "$@" -I"$T/.." -o "$B/$n" "$T/$n.c"; timeout 120 "$B/$n"; }
SAN=(-fsanitize=address,undefined -fno-sanitize-recover=all)
run thrsim -std=c99 -O2 -Wall -Wextra -Wconversion -Werror
run tscapsim -std=c99 -O2 -Wall -Wextra -Wconversion -Werror -DTSC_CAP_ALLOWED=1
run rpmhtest -std=c99 -O1 -g -Wall -Wextra -Werror "${SAN[@]}"
run rpmhdrv -std=gnu99 -O1 -g -Wall -Wno-unused-function -Wno-multichar -pthread "${SAN[@]}"
python3 -I "$T/pepboth.py" "$B/both"
# the two small helpers, and four broken versions of them that the test has to catch
run helptest -std=gnu99 -O1 -g -Wall -Wextra -Werror -pthread "${SAN[@]}"
for m in 1 2 3 4; do
  cc -std=gnu99 -O1 -pthread -DHELP_MUTANT=$m -o "$B/helpmut" "$T/helptest.c"
  if timeout 120 "$B/helpmut" > /dev/null; then echo "helptest: mutant $m was not caught"; exit 1; fi
done
echo "helptest: 4 mutants caught"
# modules for sleep (M0/M1/M2), DDR/BCM, L3 and the ADSP rails: host models
run sstsim -std=gnu99 -O1 -g -Wall -Wextra -Werror "${SAN[@]}"
run bcmsim -std=gnu99 -O1 -g -Wall -Wextra -Werror -Wno-unused-function "${SAN[@]}"
run slp0sim -std=gnu99 -O1 -g -Wall -Wextra -Werror "${SAN[@]}"
python3 -I "$T/l3mut.py"        # builds l3sim.c with the real header, then its mutants
python3 -I "$T/adspmut.py" "$B/adsp"
python3 -I "$T/epssmut.py" "$B/epss"
python3 -I "$T/tscapmut.py" "$B/tscap"
echo "pipapep host tests: OK"
