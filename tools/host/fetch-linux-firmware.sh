#!/usr/bin/env bash
# fetch-linux-firmware.sh <path-in-linux-firmware> [expected-sha256]
# Downloads one file from the linux-firmware repository (e.g. qcom/a650_sqe.fw) into ./firmware/<path>.
# Firmware is NEVER committed to this repository; fetch it at build/test time. Prints the SHA-256.
# Example: tools/host/fetch-linux-firmware.sh qcom/a650_sqe.fw
set -euo pipefail
[ $# -ge 1 ] || { echo "usage: $0 <path-in-linux-firmware> [sha256]" >&2; exit 2; }
p=$1; want=${2:-}
case "$p" in *..*|/*) echo "bad path: $p" >&2; exit 2;; esac
url="https://gitlab.com/kernel-firmware/linux-firmware/-/raw/main/$p"
out="firmware/$p"; mkdir -p "$(dirname "$out")"
timeout 60 curl -sSfL -o "$out.part" "$url"
got=$(sha256sum "$out.part" | cut -d' ' -f1)
if [ -n "$want" ] && [ "$got" != "$want" ]; then rm -f "$out.part"; echo "SHA-256 mismatch: $got" >&2; exit 1; fi
mv "$out.part" "$out"
echo "$got  $out"
