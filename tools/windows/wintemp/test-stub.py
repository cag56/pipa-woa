#!/usr/bin/env python3
# Linux stub test: temp.ps1 is not run (no pwsh here); checks decoding spec on sample data, and file hygiene.
import struct, re, sys, os
here = os.path.dirname(os.path.abspath(__file__))
def dec(raw):
    if not raw & 0x200000: return None
    t = raw & 0xFFF
    if t & 0x800: t -= 4096
    return t/10 if -200 <= t <= 1250 else None
raws = [0x200000|456, 0x200000|(4096-35), 456, 0x200000|1250, 0x200000|1251, 0x200000|900, 0]
exp = [45.6, -3.5, None, 125.0, None, 90.0, None]
assert [dec(r) for r in raws] == exp, [dec(r) for r in raws]
bad = re.compile(r'sleepstudy|batteryreport|srumutil|energy|Get-WmiObject|Get-CimInstance|wmic|Win32_Battery|BatteryStatus|root\\wmi', re.I)
for f in ("temp.ps1", "temp.cmd"):
    d = open(os.path.join(here, f), "rb").read()
    assert not bad.search(d.decode()), f
    assert all(b < 128 for b in d), f + " non-ascii"
    assert d.count(b"\n") == d.count(b"\r\n"), f + " not CRLF"
    assert b"Set-ItemProperty" not in d and b"New-ItemProperty" not in d and b"Remove-" not in d and b"reg add" not in d.lower()
print("wintemp stub OK (decode, no forbidden words, ASCII, CRLF, read-only)")
