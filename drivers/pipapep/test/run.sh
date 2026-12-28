#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# run.sh -- host tests of pipapep: plain C models of the driver logic, then the mutant checks (every mutant must be caught).
# Nothing is installed and nothing touches hardware; build products go to a temporary directory.
set -euo pipefail
T=$(cd "$(dirname "$0")" && pwd); B=$(mktemp -d); trap 'rm -rf "$B"' EXIT
SAN=(-fsanitize=address,undefined -fno-sanitize-recover=all)
cc -std=c99 -O2 -Wall -Wextra -Wconversion -Werror -o "$B/thrsim" "$T/thrsim.c" && timeout 120 "$B/thrsim"
cc -std=c99 -O2 -Wall -Wextra -Wconversion -Werror -DTSC_CAP_ALLOWED=1 -o "$B/tscapsim" "$T/tscapsim.c" && timeout 120 "$B/tscapsim"
cc -std=c99 -O1 -g -Wall -Wextra -Werror "${SAN[@]}" -o "$B/rpmhtest" "$T/rpmhtest.c" && timeout 120 "$B/rpmhtest"
cc -std=gnu99 -O1 -g -Wall -Wno-unused-function -Wno-multichar -pthread "${SAN[@]}" -o "$B/rpmhdrv" "$T/rpmhdrv.c" && timeout 120 "$B/rpmhdrv"
python3 -I "$T/pepboth.py" "$B/both"
# the two small helpers, and four broken versions of them that the test has to catch
cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -pthread "${SAN[@]}" -o "$B/helptest" "$T/helptest.c" && timeout 120 "$B/helptest"
for m in 1 2 3 4; do
  cc -std=gnu99 -O1 -pthread -DHELP_MUTANT=$m -o "$B/helpmut" "$T/helptest.c"
  if timeout 120 "$B/helpmut" > /dev/null; then echo "helptest: mutant $m was not caught"; exit 1; fi
done
echo "helptest: 4 mutants caught"
# modules for sleep (M0/M1/M2), DDR/BCM, L3 and the ADSP rails: host models
cc -std=gnu99 -O1 -g -Wall -Wextra -Werror "${SAN[@]}" -o "$B/sstsim" "$T/sstsim.c" && timeout 120 "$B/sstsim"
cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -Wno-unused-function "${SAN[@]}" -o "$B/bcmsim" "$T/bcmsim.c" && timeout 120 "$B/bcmsim"
cc -std=gnu99 -O1 -g -Wall -Wextra -Werror "${SAN[@]}" -o "$B/slp0sim" "$T/slp0sim.c" && timeout 120 "$B/slp0sim"
cc -std=gnu99 -O1 -g -Wall -Wextra -Wno-unused-function "${SAN[@]}" -o "$B/l3sim" "$T/l3sim.c" && timeout 120 "$B/l3sim"
python3 -I "$T/adspmut.py" "$B/adsp"
python3 -I "$T/epssmut.py" "$B/epss"
python3 -I "$T/tscapmut.py" "$B/tscap"
echo "pipapep host tests: OK"
