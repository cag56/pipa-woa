#!/usr/bin/env bash
# linux-bl-baseline.sh -- L0: backlight reference values from Linux (Fedora) on pipa. READ ONLY (no I2C/register writes).
#   sudo bash linux-bl-baseline.sh [OUT_DIR]      (default ~/pipa/bl-baseline-<date>)
# What it collects:
#   1. sysfs backlight: brightness / actual_brightness / max_brightness (ktz8866.c: max 2047, default 1500)
#   2. KTZ8866 registers 0x01..0x15 via i2cget -f (the ktz8866 driver holds the address, hence -f; reading is safe;
#      0x0F = FLAG: reading clears the OVP/OCP latches -- harmless)
#   3. i2c11 clock rates (debugfs clk): gcc_qupv3_wrap1_s3_clk(_src), wrap_1 m/s ahb, core
#   4. pinmux GPIO 60/61 (qup11), 130/131 (ENP/ENN), 139 (HWEN) from debugfs pinctrl
#   5. dmesg lines about ktz8866 / geni i2c, compatible strings from the live DT
# Compare later with the Windows Ktz_* values (driver Device Parameters): registers 02/03/09/0D/0E/15 must match
# (UEFI DisplayDxe sets them; Linux changes only 03, 08, 09, 14 and the level -- ktz8866.c:96-125).
set -u
OUT=${1:-$HOME/pipa/bl-baseline-$(date +%Y%m%d-%H%M)}
mkdir -p "$OUT"
log(){ echo "$*" | tee -a "$OUT/summary.txt"; }
: > "$OUT/summary.txt"

log "== backlight sysfs"
for d in /sys/class/backlight/*; do
  [ -e "$d" ] || continue
  log "$d: brightness=$(cat $d/brightness 2>/dev/null) actual=$(cat $d/actual_brightness 2>/dev/null) max=$(cat $d/max_brightness 2>/dev/null) type=$(cat $d/type 2>/dev/null)"
done

log "== KTZ8866 i2c"
BUS=""
for dev in /sys/bus/i2c/devices/*-0011; do
  [ -e "$dev" ] || continue
  n=$(cat "$dev/name" 2>/dev/null)
  log "$(basename $dev): name=$n driver=$(basename "$(readlink -f $dev/driver 2>/dev/null)" 2>/dev/null) of_node=$(tr -d '\0' < $dev/of_node/compatible 2>/dev/null)"
  case "$n" in *ktz8866*) BUS=$(basename "$dev" | cut -d- -f1);; esac
done
if [ -n "$BUS" ]; then
  log "adapter: $(cat /sys/bus/i2c/devices/i2c-$BUS/name 2>/dev/null)  ($(readlink -f /sys/bus/i2c/devices/i2c-$BUS/device 2>/dev/null))"
  if command -v i2cget >/dev/null; then
    line="regs 01..15:"
    for r in $(seq 1 21); do
      v=$(i2cget -f -y "$BUS" 0x11 $r b 2>/dev/null || echo "--")
      line="$line ${v#0x}"
    done
    log "$line"
  else
    log "i2c-tools is not installed: sudo dnf install i2c-tools  (then run again)"
  fi
else
  log "ktz8866 at 0x11 not found in /sys/bus/i2c/devices"
fi

log "== clocks (debugfs)"
mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug 2>/dev/null
for c in gcc_qupv3_wrap1_s3_clk gcc_qupv3_wrap1_s3_clk_src gcc_qupv3_wrap_1_m_ahb_clk gcc_qupv3_wrap_1_s_ahb_clk gcc_qupv3_wrap1_core_clk gcc_qupv3_wrap1_core_2x_clk; do
  d=/sys/kernel/debug/clk/$c
  [ -d $d ] && log "$c rate=$(cat $d/clk_rate 2>/dev/null) enable=$(cat $d/clk_enable_count 2>/dev/null) prepare=$(cat $d/clk_prepare_count 2>/dev/null)"
done

log "== pinmux"
for f in /sys/kernel/debug/pinctrl/*/pinmux-pins; do
  grep -E "^pin (60|61|130|131|139) " "$f" 2>/dev/null | while read -r l; do log "$(basename $(dirname $f)): $l"; done
done
for f in /sys/kernel/debug/gpio; do
  grep -E "gpio(60|61|130|131|139)\b" "$f" 2>/dev/null | while read -r l; do log "gpio: $l"; done
done

log "== dmesg"
dmesg 2>/dev/null | grep -iE "ktz8866|geni_i2c|a8c000|backlight" | tail -n 30 | tee -a "$OUT/summary.txt" >/dev/null
tr -d '\0' < /proc/device-tree/compatible > "$OUT/dt-compatible.txt" 2>/dev/null
log "OUT=$OUT"
