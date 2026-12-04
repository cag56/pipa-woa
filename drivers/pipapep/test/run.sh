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
python3 -I "$T/epssmut.py" "$B/epss"
python3 -I "$T/tscapmut.py" "$B/tscap"
echo "pipapep host tests: OK"
