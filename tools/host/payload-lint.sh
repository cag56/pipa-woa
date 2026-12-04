#!/usr/bin/env bash
# payload-lint.sh <payload_dir>: lint of a Windows payload BEFORE it is staged to the partition. Read only.
#   1. FORBIDDEN words (case-insensitive, also in comments) in *.cmd *.bat *.ps1 *.xml (UTF-16 xml/files go through iconv). Reason: power/battery
#      queries through the management stack or powercfg reports touch the battery and trap the machine (trap 8 / 0x7E) until B19 is installed.
#   2. *.cmd *.bat *.ps1 must be ASCII only and CRLF (no bare LF line).
#   3. *.cmd *.bat: redirection characters inside message text (the label sub 'echo %~1' turns them into redirections and cuts files):
#      a) 'call :label "..."' whose quoted text has <, >, | or & ; b) 'echo' text with an unquoted arrow or compare (->, =>, <-, >=, <=). Real redirects
#      (>nul, >>"%LOG%" echo ..., > "file" 2>&1, echo x> file) are not flagged.
#   4. Windows PowerShell 5.1 only (the powershell.exe of Windows 11; PowerShell 7 is not installed): no PowerShell 6/7-only API or syntax
#      (see docs/findings/ps51-tickcount64.md: [Environment]::TickCount64 is absent in 5.1 -> empty -> UPS=0 -> k1 'NOT READY Windows runs 0 s'). TickCount64 is refused anywhere
#      (also comments, also xml); the other PS 7 forms (?? ?. ?[ ternary && || -Parallel Join-String Get-Uptime -AsByteStream utf8NoBOM -AsHashtable
#      Get-Error Test-Json $IsWindows $PSStyle -UnixTimeSeconds -AsUTC -LeafBase ...) in *.ps1 and in the quoted text of 'powershell' lines of *.cmd/*.bat.
# Any hit -> exit 1 with a list file:line. Clean -> prints "payload-lint OK" and exits 0. Files named *.bak* are skipped.
# The list below is the single source: keep it in sync with the project rule (docs/SAFETY.md).
set -u
DIR=${1:-}
[ -d "$DIR" ] || { echo "payload-lint: usage: $0 <payload_dir>" >&2; exit 2; }
FORBID='sleepstudy|batteryreport|srumutil|energy|Get-WmiObject|Get-CimInstance|wmic|Win32_Battery|BatteryStatus|root\\wmi'
rc=0
n=0
txt(){ # print the file as UTF-8 text (BOM FF FE or FE FF = UTF-16)
  local f=$1 b
  b=$(head -c2 "$f" | od -An -tx1 | tr -d ' \n')
  if [ "$b" = fffe ] || [ "$b" = feff ]; then iconv -f UTF-16 -t UTF-8 "$f" 2>/dev/null; else cat "$f"; fi
}

cmdtext(){ # rule 3 for one .cmd/.bat file; prints "line: text" per problem
  python3 -I - "$1" <<'PYEOF'
import re,sys
for n,l in enumerate(open(sys.argv[1],encoding='ascii',errors='replace').read().splitlines(),1):
    t=l.strip()
    if re.match(r'(?i)(@?rem\b|::)',t): continue
    for m in re.finditer(r'(?i)\bcall\s+:\w+(.*)$',l):
        if any(re.search(r'[<>|&]',q) for q in re.findall(r'"([^"]*)"',m.group(1))): print("%d: call :label text has a redirect/pipe character: %s"%(n,l.strip()[:100])); break
    m=re.search(r'(?i)(?:^|[\s&(@])echo(?:[\s(.]|$)(.*)$',l)
    if m:
        rest=re.sub(r'"[^"]*"','',m.group(1)); rest=rest.replace('^>','').replace('^<','')
        if re.search(r'[-=]>|<[-=]|>=|<=',rest): print("%d: echo text has an arrow/compare (redirect): %s"%(n,l.strip()[:100]))
PYEOF
}
ps7(){ # rule 4 for one .cmd/.bat/.ps1 file; prints "line: text" per problem
  python3 -I - "$1" <<'PYEOF'
import re,sys
fn=sys.argv[1]; ps1=fn.lower().endswith('.ps1')
R=[(r'\?\?','?? / ??= (null-coalescing, PS 7)'),(r'(\}|\w)\?[.\[]\w','?. or ?[ (null-conditional, PS 7)'),(r'&&|\|\|','&& or || (pipeline chain, PS 7)'),
   (r'(^|[\s(])[^\s?]+\s\?\s[^:{]*\s:\s','a ? b : c (ternary, PS 7)'),(r'-Parallel\b','ForEach-Object -Parallel (PS 7)'),(r'\bJoin-String\b','Join-String (PS 6.2)'),
   (r'\bGet-Uptime\b','Get-Uptime (PS 6)'),(r'-AsByteStream\b','-AsByteStream (PS 6)'),(r'\butf8(No)?BOM\b','-Encoding utf8NoBOM/utf8BOM (PS 6)'),
   (r'-AsHashtable\b','-AsHashtable (PS 6)'),(r'\bGet-Error\b','Get-Error (PS 7)'),(r'\bTest-Json\b','Test-Json (PS 6.1)'),
   (r'\$(IsWindows|IsLinux|IsMacOS|IsCoreCLR|PSStyle)\b','$IsWindows/$PSStyle (PS 6/7)'),(r'-UnixTimeSeconds\b|-AsUTC\b','Get-Date -UnixTimeSeconds/-AsUTC (PS 7)'),
   (r'-LeafBase\b|Split-Path[^|;]*-Extension\b','Split-Path -LeafBase/-Extension (PS 6)'),(r'ConvertFrom-Json[^|;]*-Depth\b','ConvertFrom-Json -Depth (PS 6.2)'),
   (r'Select-String[^|;]*-Raw\b','Select-String -Raw (PS 7)')]
here=False   # .ps1 here-string @" ... "@ (e.g. C# of Add-Type): no PS syntax rules inside, TickCount64 still refused (.NET Framework 4.8 has none either)
for n,l in enumerate(open(fn,encoding='ascii',errors='replace').read().splitlines(),1):
    if re.search(r'(?i)tickcount64',l): print('%d: [Environment]::TickCount64 is not in Windows PowerShell 5.1 (use [long][Environment]::TickCount -band 4294967295): %s'%(n,l.strip()[:90])); continue
    if ps1:
        if here:
            if re.match(r'\s*["\']@',l): here=False
            continue
        if re.search(r'@["\']\s*$',l): here=True
        if re.match(r'\s*#',l): continue
        segs=[l]
    else:
        if re.match(r'(?i)\s*(@?rem\b|::)',l): continue
        m=re.search(r'(?i)\bpowershell(\.exe)?\b',l)
        if not m: continue
        segs=re.findall(r'"([^"]*)"',l[m.end():])
    for sg in segs:
        hit=[d for r,d in R if re.search(r,sg,re.I)]
        if hit: print('%d: PowerShell 6/7 only, not in Windows PowerShell 5.1: %s: %s'%(n,', '.join(hit),l.strip()[:90])); break
PYEOF
}
while IFS= read -r -d '' f; do
  n=$((n+1))
  rel=${f#"$DIR"/}
  hits=$(txt "$f" | grep -n -i -E "$FORBID" || true)
  if [ -n "$hits" ]; then
    while IFS= read -r h; do echo "payload-lint FAIL: $rel:${h%%:*}: forbidden word: $(printf '%s' "${h#*:}" | cut -c1-100)"; done <<< "$hits"
    rc=1
  fi
  case "$f" in *.xml)
    t64=$(txt "$f" | grep -n -i 'TickCount64' | cut -d: -f1 | head -3 | tr '\n' ' ')
    [ -z "$t64" ] || { echo "payload-lint FAIL: $rel: TickCount64 (not in Windows PowerShell 5.1) at line(s) $t64"; rc=1; } ;;
  esac
  case "$f" in
    *.cmd|*.bat|*.ps1)
      p7=$(ps7 "$f" | tr '\r' ' ')
      if [ -n "$p7" ]; then while IFS= read -r h; do echo "payload-lint FAIL: $rel:$h"; done <<< "$p7"; rc=1; fi
      bad=$(LC_ALL=C grep -n -P '[^\x00-\x7F]' "$f" | head -3 | cut -d: -f1 | tr '\n' ' ')
      [ -z "$bad" ] || { echo "payload-lint FAIL: $rel: non-ASCII at line(s) $bad"; rc=1; }
      lf=$(LC_ALL=C grep -n -v -P '\r$' "$f" | head -3 | cut -d: -f1 | tr '\n' ' ')
      [ -z "$lf" ] || { echo "payload-lint FAIL: $rel: not CRLF at line(s) $lf"; rc=1; }
      case "$f" in *.cmd|*.bat)
        ct=$(cmdtext "$f" | tr '\r' ' ')
        if [ -n "$ct" ]; then while IFS= read -r h; do echo "payload-lint FAIL: $rel:$h"; done <<< "$ct"; rc=1; fi ;;
      esac
      ;;
  esac
done < <(find "$DIR" -type f \( -name '*.cmd' -o -name '*.bat' -o -name '*.ps1' -o -name '*.xml' \) ! -name '*.bak*' -print0 | sort -z)
[ "$rc" = 0 ] && echo "payload-lint OK ($n files checked in $DIR)"
exit $rc
