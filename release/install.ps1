<#
 pipa-woa release v0.1 DRAFT - installer / uninstaller (PowerShell 5.1, run as administrator via install.cmd / uninstall.cmd).

 What it does (install):
   1. gates, read only: administrator, ARM64, test signing = Yes, PEP node ACPI\PIPA0002 present, MANIFEST.sha256 matches every file,
      every .sys/.cat: Authenticode Valid or UnknownError (UnknownError is accepted ONLY before the test certificates are imported)
      AND signer thumbprint = 2CE3B264BE1B10B11EE6CA7415A9D865F2F1B00E. Any mismatch = STOP, nothing written.
   2. prints the plan, asks Y/N (only Y or N is accepted).
   3. imports the PUBLIC test certificates (root -> Root, signer -> TrustedPublisher), reads them back, re-checks that every
      .sys/.cat is now strictly Valid with the same signer; else STOP before any driver is added.
   4. per component, in a safe order (brightness, touch-pen, charging, audio): backup of touched registry keys, pnputil /add-driver /install,
      read back of the published name; audio also: firmware + flag files, pipapep AdspMode/RpmhMode = 0, removal of old pipadsp packages.
   5. writes C:\pipa-release\state.json (used by uninstall) and a log in C:\pipa-release\logs\.
 Never touches: bootloader, partitions, slots, UEFI, ESP, userdata. No fastboot. Test signing is NOT switched on by this script.
 Params: -Components a,b   (default all four)   -DryRun (gates + plan only)   -Uninstall
#>
[CmdletBinding()]
param(
    [string[]]$Components = @('brightness','touch-pen','charging','audio'),
    [switch]$DryRun,
    [switch]$Uninstall
)
$ErrorActionPreference = 'Continue'   # native tools write to stderr; every check below is explicit
$Components = @($Components | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$Root      = Split-Path -Parent $MyInvocation.MyCommand.Path
$WorkDir   = 'C:\pipa-release'
$LogDir    = Join-Path $WorkDir 'logs'
$StateFile = Join-Path $WorkDir 'state.json'
$TpSign    = '2CE3B264BE1B10B11EE6CA7415A9D865F2F1B00E'
$TpRoot    = '33629A0D3BF03C9C8AF0AFA848A3CD0FABF7A7E6'
$FwDir     = Join-Path $env:SystemRoot 'System32\drivers\pipa-audio'
$PepKey    = 'HKLM:\SYSTEM\CurrentControlSet\Services\pipapep\Parameters'
$DspSvc    = 'HKLM:\SYSTEM\CurrentControlSet\Services\pipadsp'
$Stamp     = Get-Date -Format 'yyyyMMdd-HHmmss'

# order = install order (audio last); uninstall walks it backwards
$Catalog = [ordered]@{
  'brightness' = @{ Dir='drivers\brightness'; Inf='pipabl.inf';     Ver='1.0.0.2'; Hwid='ACPI\PIPA0005'; Needs=@() }
  'touch-pen'  = @{ Dir='drivers\touch-pen';  Inf='pipaprobe.inf';  Ver='1.0.0.53'; Hwid='ACPI\PIPA0001'; Needs=@() }
  'charging'   = @{ Dir='drivers\charging';   Inf='pipachg.inf';    Ver='1.0.0.6'; Hwid='ACPI\QCOM25CE'; Needs=@('ACPI\QCOM25CE') }
  'audio'      = @{ Dir='drivers\audio';      Inf='pipa-audio.inf'; Ver='1.0.6.6'; Hwid='ACPI\PIPA0008'; Needs=@() }
}

New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$LogFile = Join-Path $LogDir ("{0}-{1}.log" -f $(if($Uninstall){'uninstall'}else{'install'}), $Stamp)
function Say([string]$m)  { $l = '{0} {1}' -f (Get-Date -Format 'HH:mm:ss'), $m; Write-Host $l; Add-Content -LiteralPath $LogFile -Value $l }
function Stop-Now([string]$m, [int]$rc = 4) { Say "STOP: $m"; Say "Nothing further was written. Log: $LogFile"; exit $rc }
function Ask-YN([string]$q) {
    while ($true) {
        $a = Read-Host "$q [Y/N]"
        if ($a -ceq 'Y') { Say "answer: Y"; return $true }
        if ($a -ceq 'N') { Say "answer: N"; return $false }
        Write-Host 'Answer only Y or N.'
    }
}
function Sha256([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLower() }

function Get-Published([string]$inf, [string]$ver) {
    # locale independent: Get-WindowsDriver, not pnputil text
    @(Get-WindowsDriver -Online -All -ErrorAction Stop | Where-Object { (Split-Path -Leaf $_.OriginalFileName) -eq $inf -and $_.Version -eq $ver } | ForEach-Object { $_.Driver })
}
function Get-PublishedAll([string]$inf) {
    @(Get-WindowsDriver -Online -All -ErrorAction Stop | Where-Object { (Split-Path -Leaf $_.OriginalFileName) -eq $inf } | ForEach-Object { $_.Driver })
}
function Test-CertStore([string]$store, [string]$tp) {
    $null -ne (Get-ChildItem "Cert:\LocalMachine\$store" -ErrorAction SilentlyContinue | Where-Object { $_.Thumbprint -eq $tp })
}
function Check-Sigs([string[]]$files, [bool]$strict) {
    $bad = @()
    foreach ($f in $files) {
        $s = Get-AuthenticodeSignature -LiteralPath $f
        $t = ''; if ($s.SignerCertificate) { $t = $s.SignerCertificate.Thumbprint }
        Say ("SIG {0} status={1} signer={2}" -f $f.Substring($Root.Length).TrimStart('\'), $s.Status, $t)
        $okStatus = ($s.Status -eq 'Valid') -or ((-not $strict) -and ($s.Status -eq 'UnknownError'))
        if (-not $okStatus -or $t -ne $TpSign) { $bad += $f }
    }
    return ,$bad
}
function Run-Pnputil([string[]]$a) {
    Say ("pnputil " + ($a -join ' '))
    $out = & pnputil.exe @a 2>&1
    $rc = $LASTEXITCODE
    foreach ($l in $out) { Add-Content -LiteralPath $LogFile -Value ("  | " + $l) }
    Say "pnputil exit $rc"
    return $rc
}
function Load-State { if (Test-Path $StateFile) { Get-Content $StateFile -Raw | ConvertFrom-Json } else { $null } }

# ------------------------------------------------------------------ common gates
Say "pipa-woa release v0.1 DRAFT; mode=$(if($Uninstall){'uninstall'}elseif($DryRun){'dry-run'}else{'install'}); components=$($Components -join ',')"
$ident = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $ident.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { Stop-Now 'not an administrator' 3 }
foreach ($c in $Components) { if (-not $Catalog.Contains($c)) { Stop-Now "unknown component '$c' (known: $($Catalog.Keys -join ', '))" 2 } }
# keep catalog order whatever the user typed
$Sel = @($Catalog.Keys | Where-Object { $Components -contains $_ })

# ------------------------------------------------------------------ uninstall
if ($Uninstall) {
    $st = Load-State
    if (-not $st) { Stop-Now "no $StateFile : nothing recorded by install.cmd, nothing to remove" 4 }
    Say "state: installed $($st.when); components: $(($st.components | ForEach-Object { $_.name }) -join ', ')"
    $todo = @($st.components | Where-Object { $Sel -contains $_.name })
    [array]::Reverse($todo)
    if ($todo.Count -eq 0) { Stop-Now 'none of the selected components is recorded as installed' 4 }
    Say 'PLAN (uninstall):'
    foreach ($c in $todo) { Say ("  - {0}: pnputil /delete-driver {1} /uninstall{2}" -f $c.name, ($c.oem -join ','), $(if($c.name -eq 'audio'){' + remove firmware files this installer wrote + restore pipapep AdspMode/RpmhMode'}else{''})) }
    Say 'WARNING: removing touch-pen removes the only touch driver of this tablet; removing audio/charging/brightness reverts to no driver. Test certificates stay in the stores (see INSTALL docs to delete them).'
    if (-not (Ask-YN 'Remove these components now')) { Say 'N: nothing was changed'; exit 1 }
    foreach ($c in $todo) {
        foreach ($o in $c.oem) { $rc = Run-Pnputil @('/delete-driver', $o, '/uninstall'); if ($rc -ne 0 -and $rc -ne 3010) { Say "WARNING: delete $o returned $rc (in use? reboot and repeat)" } }
        if ($c.name -eq 'audio') {
            foreach ($f in $c.fwFiles) { $p = Join-Path $FwDir $f; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force; Say "removed $p" } }
            if ($c.pepPrev) {
                foreach ($n in 'AdspMode','RpmhMode') {
                    $pv = $c.pepPrev.$n
                    if ($null -ne $pv -and (Test-Path $PepKey)) { New-ItemProperty -Path $PepKey -Name $n -Value ([int]$pv) -PropertyType DWord -Force | Out-Null; Say "pipapep $n restored to $pv" }
                }
            }
        }
        $left = foreach ($o in $c.oem) { (Get-WindowsDriver -Online -All | Where-Object { $_.Driver -eq $o }) }
        if ($left) { Say "WARNING: $($c.name) still in the driver store after delete: reboot, then run uninstall.cmd again" } else { Say "$($c.name): removed (read back)" }
    }
    Say "Restart the tablet when ready (restart or shutdown /s /t 0). Log: $LogFile"
    exit 0
}

# ------------------------------------------------------------------ install: gates (read only)
if ($env:PROCESSOR_ARCHITECTURE -ne 'ARM64' -and $env:PROCESSOR_ARCHITEW6432 -ne 'ARM64') { Stop-Now "not an ARM64 Windows (PROCESSOR_ARCHITECTURE=$env:PROCESSOR_ARCHITECTURE)" 4 }
$bcd = (& bcdedit.exe /enum '{current}' 2>&1) -join "`n"
Add-Content -LiteralPath $LogFile -Value $bcd
if ($bcd -notmatch '(?im)^\s*testsigning\s+Yes\s*$') { Stop-Now 'test signing is not ON (bcdedit {current} does not show testsigning Yes). Test-signed drivers will not load. This script does not turn it on: follow INSTALL docs step "test signing", reboot, run again' 4 }
Say 'gate: testsigning = Yes'
if (-not (Test-Path 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0002')) { Stop-Now 'ACPI\PIPA0002 (PEP node of the pipa UEFI image) is not present: this is not a pipa image, or the UEFI image is wrong' 4 }
Say 'gate: ACPI\PIPA0002 present'

$manifest = Join-Path $Root 'MANIFEST.sha256'
if (-not (Test-Path $manifest)) { Stop-Now 'MANIFEST.sha256 missing from the package' 12 }
$mf = @{}
foreach ($line in Get-Content $manifest) {
    if ($line -match '^\s*#' -or $line.Trim() -eq '') { continue }
    $p = $line -split '\s+', 3
    $mf[$p[1]] = $p[0].ToLower()
}
$badSha = @()
foreach ($k in $mf.Keys) {
    $fp = Join-Path $Root $k
    if (-not (Test-Path -LiteralPath $fp)) { $badSha += "$k MISSING"; continue }
    if ((Sha256 $fp) -ne $mf[$k]) { $badSha += "$k SHA" }
}
if ($badSha.Count) { Stop-Now ("package does not match MANIFEST.sha256: " + ($badSha -join '; ')) 12 }
Say "gate: MANIFEST.sha256 matches ($($mf.Count) files)"

$certRoot = Join-Path $Root 'certs\pipa-root.cer'; $certSign = Join-Path $Root 'certs\pipa-sign.cer'
foreach ($pair in @(@($certRoot,$TpRoot), @($certSign,$TpSign))) {
    if (-not (Test-Path $pair[0])) { Stop-Now "missing $($pair[0])" 12 }
    $x = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $pair[0]
    if ($x.Thumbprint -ne $pair[1]) { Stop-Now "certificate $($pair[0]) has thumbprint $($x.Thumbprint), expected $($pair[1])" 12 }
}
Say 'gate: public test certificates present, thumbprints OK'

$sigFiles = @()
foreach ($c in $Sel) { $sigFiles += Get-ChildItem -LiteralPath (Join-Path $Root $Catalog[$c].Dir) -File | Where-Object { $_.Extension -in '.sys','.cat' } | ForEach-Object { $_.FullName } }
$haveCerts = (Test-CertStore 'Root' $TpRoot) -and (Test-CertStore 'TrustedPublisher' $TpSign)
$bad = Check-Sigs $sigFiles $haveCerts   # strict only when the certs are already imported
if ($bad.Count) { Stop-Now ("signature gate failed for: " + (($bad | ForEach-Object { Split-Path -Leaf $_ }) -join ', ') + " (need Authenticode Valid, or UnknownError before the certificate import, and signer $TpSign)") 15 }
Say "gate: signatures OK ($($sigFiles.Count) files, certs already imported: $haveCerts)"

# per component gates
$plan = @()
foreach ($c in $Sel) {
    $d = $Catalog[$c]
    foreach ($need in $d.Needs) {
        if (-not (Test-Path ("HKLM:\SYSTEM\CurrentControlSet\Enum\" + $need))) { Stop-Now "component $c needs device $need, which is not present" 4 }
    }
    $node = Test-Path ("HKLM:\SYSTEM\CurrentControlSet\Enum\" + $d.Hwid)
    $already = Get-Published $d.Inf $d.Ver
    $note = if ($node) { "device $($d.Hwid) present" } else { "device $($d.Hwid) NOT present now (driver goes to the store only; normal on image D2 for audio)" }
    $plan += "  - {0}: {1} {2} -> pnputil /add-driver /install; {3}; already in store: [{4}]" -f $c, $d.Inf, $d.Ver, $note, ($already -join ',')
}
if ($Sel -contains 'audio') {
    if (-not (Test-Path $PepKey)) { Stop-Now 'audio: pipapep service Parameters key not found. pipapep (PEP, ACPI\PIPA0002) must be installed first - see STATUS.md (PEP version is an open item of v0.1)' 4 }
    $q = 'HKLM:\SYSTEM\CurrentControlSet\Services\qcwlan'
    if (Test-Path $q) {
        $qs = (Get-ItemProperty $q).Start
        if ($qs -ne 4) { Stop-Now "audio: qcwlan Start is $qs, must be 4 (Wi-Fi is armed later by the radio scripts; this installer does not change it)" 14 }
    }
    foreach ($f in 'adsp.mdt','aw88230_2113_pipa.bin','flag_norails','flag_adsponly') { if (-not $mf.ContainsKey("firmware\pipa-audio\$f")) { Stop-Now "audio: firmware\pipa-audio\$f is not in the package manifest" 13 } }
    $nOld = (Get-PublishedAll 'pipadsp.inf').Count
    $plan += "  - audio extras: copy firmware+flags to $FwDir; pipapep AdspMode=0 RpmhMode=0; remove $nOld old pipadsp package(s) and set service pipadsp Start=4 (if it exists)"
}
Say 'PLAN:'
Say '  0 import test certificates if missing (public .cer: root -> Root, signer -> TrustedPublisher); strict signature re-check'
foreach ($p in $plan) { Say $p }
Say "  then: state.json + log in $WorkDir. Reboot afterwards (shutdown /s /t 0 or restart)."
Say 'Risks: see INSTALL docs. Never flash anything; this script writes only to the Windows driver store, registry, certificate stores and C:\pipa-release.'
if ($DryRun) { Say 'dry-run: no changes were made'; exit 0 }
if (-not (Ask-YN 'Write these changes now')) { Say 'N: nothing was written'; exit 1 }

# ------------------------------------------------------------------ writes
$bk = Join-Path $WorkDir "backup-$Stamp"; New-Item -ItemType Directory -Force -Path $bk | Out-Null
foreach ($k in 'HKLM\SYSTEM\CurrentControlSet\Services\pipapep\Parameters','HKLM\SYSTEM\CurrentControlSet\Services\pipadsp','HKLM\SYSTEM\CurrentControlSet\Services\PipaAudio') {
    & reg.exe export $k (Join-Path $bk ((($k -split '\\')[-2..-1] -join '-') + '.reg')) /y 2>&1 | Out-Null
}
Say "registry backup (what exists) in $bk"

# 0 certificates
if (-not (Test-CertStore 'Root' $TpRoot))             { & certutil.exe -addstore Root $certRoot 2>&1 | ForEach-Object { Add-Content $LogFile "  | $_" } }
if (-not (Test-CertStore 'TrustedPublisher' $TpSign)) { & certutil.exe -addstore TrustedPublisher $certSign 2>&1 | ForEach-Object { Add-Content $LogFile "  | $_" } }
if (-not (Test-CertStore 'Root' $TpRoot))             { Stop-Now "root certificate $TpRoot is not in Root after the import (no driver was added)" 5 }
if (-not (Test-CertStore 'TrustedPublisher' $TpSign)) { Stop-Now "signing certificate $TpSign is not in TrustedPublisher after the import (no driver was added)" 5 }
Say 'certificates read back OK'
$bad = Check-Sigs $sigFiles $true
if ($bad.Count) { Stop-Now ("strict signature gate failed after the certificate import for: " + (($bad | ForEach-Object { Split-Path -Leaf $_ }) -join ', ') + " (no driver was added)") 15 }
Say "strict signature re-check OK (all Valid, signer $TpSign)"

$state = [ordered]@{ when = (Get-Date -Format s); package = 'v0.1-draft'; backup = $bk; components = @() }
foreach ($c in $Sel) {
    $d = $Catalog[$c]
    Say "---- $c"
    $entry = [ordered]@{ name = $c; inf = $d.Inf; ver = $d.Ver; oem = @(); fwFiles = @(); pepPrev = $null }
    if ($c -eq 'audio') {
        # firmware + flags (only files of the manifest; hashes verified again after the copy)
        New-Item -ItemType Directory -Force -Path $FwDir | Out-Null
        $src = Join-Path $Root 'firmware\pipa-audio'
        foreach ($f in Get-ChildItem -LiteralPath $src -File) {
            $dst = Join-Path $FwDir $f.Name
            Copy-Item -LiteralPath $f.FullName -Destination $dst -Force -ErrorAction Stop
            if ((Sha256 $dst) -ne (Sha256 $f.FullName)) { Stop-Now "firmware copy read-back differs: $($f.Name)" 5 }
            $entry.fwFiles += $f.Name
        }
        Say "firmware: $($entry.fwFiles.Count) files copied and read back to $FwDir"
        $prev = [ordered]@{}
        foreach ($n in 'AdspMode','RpmhMode') { $prev[$n] = (Get-ItemProperty $PepKey -ErrorAction SilentlyContinue).$n }
        $entry.pepPrev = $prev
        foreach ($n in 'AdspMode','RpmhMode') { New-ItemProperty -Path $PepKey -Name $n -Value 0 -PropertyType DWord -Force -ErrorAction Stop | Out-Null }
        foreach ($n in 'AdspMode','RpmhMode') { if ((Get-ItemProperty $PepKey).$n -ne 0) { Stop-Now "pipapep $n read back is not 0" 5 } }
        Say 'pipapep AdspMode=0 RpmhMode=0 (read back)'
        foreach ($o in (Get-PublishedAll 'pipadsp.inf')) { [void](Run-Pnputil @('/delete-driver', $o, '/uninstall', '/force')) }
        if (Get-PublishedAll 'pipadsp.inf') { Stop-Now 'old pipadsp packages are still in the driver store' 5 }
        if (Test-Path $DspSvc) { New-ItemProperty -Path $DspSvc -Name Start -Value 4 -PropertyType DWord -Force | Out-Null; Say 'pipadsp service Start=4' }
    }
    $inf = Join-Path (Join-Path $Root $d.Dir) $d.Inf
    $rc = Run-Pnputil @('/add-driver', $inf, '/install')
    if ($rc -ne 0 -and $rc -ne 3010 -and $rc -ne 259) { Stop-Now "pnputil /add-driver $c failed ($rc). Components before it stay installed; see log" 5 }
    $pub = Get-Published $d.Inf $d.Ver
    if (-not $pub) { Stop-Now "$c is not in the driver store after the add (read back)" 5 }
    $entry.oem = @($pub)
    Say "$c published as $($pub -join ',') (read back)"
    $state.components += $entry
    ($state | ConvertTo-Json -Depth 6) | Set-Content -LiteralPath $StateFile -Encoding ASCII   # after every component: a STOP later still leaves the record
}
Say 'DONE. Now restart (or shutdown /s /t 0). After the boot check: Device Manager has no yellow marks on the pipa devices; audio: INSTALL docs "first check".'
Say "state: $StateFile ; log: $LogFile"
exit 0
