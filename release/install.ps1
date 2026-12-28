<#
 pipa-woa release v0.1 DRAFT - installer / uninstaller (PowerShell 5.1, run as administrator via install.cmd / uninstall.cmd).

 The package needs the UEFI image r13a and our PEP (pipapep 3.0.0.35, component 'pep', explicit opt-in, own gates, reboot needed).

 Install:
   1. read-only gates: administrator, ARM64, test signing ON (locale independent), PEP node ACPI\PIPA0002, MANIFEST.sha256 matches every file,
      every .sys/.cat Authenticode Valid (UnknownError accepted ONLY before the test certificates are imported) AND signed by certs\pipa-sign.cer of the package.
   2. plan, then Y/N (only Y or N). Charging has its own extra Y/N and is never in the defaults.
   3. imports the PUBLIC test certificates of whoever built the package (certs\pipa-root.cer, certs\pipa-sign.cer; this repository holds none), reads them back, strict signature re-check; else STOP before any driver is added.
   4. per component (pep first, then brightness, touch-pen, charging, audio last): state entry FIRST (state.json is appended, never overwritten), backups, then writes, read back.
 Audio: copies the MANIFEST-listed firmware + flag_norails, DELETES flag_adsponly if present (it means "ADSP only, no TDM/amps": no sound), sets pipapep AdspMode/RpmhMode = 0
 (previous values recorded, absent = recorded as absent), removes old pipadsp packages (exported first, restorable) and sets pipadsp Start=4.
 Never touches: bootloader, partitions, slots, UEFI, ESP, userdata. No fastboot. Test signing is NOT switched on here.
 PEP (pipapep, boot-start power driver): never in the defaults; only with -Components pep, which shows the installed version/values, refuses a downgrade,
 asks its own Y/N, adds the signed package and writes every risky switch (RpmhMode EpssMode TsCapMode AdspMode SleepM0 SlpStats SlpQuiet BcmMode BcmWriteOk) = 0
 (previous values recorded in state.json). PepMode is NOT touched. A reboot is needed; audio is installed in a SECOND run after that reboot.
 Params: -Components a,b (default brightness,touch-pen,audio; pep and charging only when named)  -DryRun  -Uninstall
#>
[CmdletBinding()]
param(
    [string[]]$Components = @('brightness','touch-pen','audio'),
    [switch]$DryRun,
    [switch]$Uninstall
)
$ErrorActionPreference = 'Continue'   # native tools write to stderr; every check below is explicit
$ExplicitComponents = $PSBoundParameters.ContainsKey('Components')
$Components = @($Components | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$Root      = Split-Path -Parent $MyInvocation.MyCommand.Path
$WorkDir   = 'C:\pipa-release'
$LogDir    = Join-Path $WorkDir 'logs'
$StateFile = Join-Path $WorkDir 'state.json'
$FwDir     = Join-Path $env:SystemRoot 'System32\drivers\pipa-audio'
$PepKey    = 'HKLM:\SYSTEM\CurrentControlSet\Services\pipapep\Parameters'
$PepSvc    = 'HKLM:\SYSTEM\CurrentControlSet\Services\pipapep'
$PepSwitches = @('RpmhMode','EpssMode','TsCapMode','AdspMode','SleepM0','SlpStats','SlpQuiet','BcmMode','BcmWriteOk')
$DspSvc    = 'HKLM:\SYSTEM\CurrentControlSet\Services\pipadsp'
$ChgKey    = 'HKLM:\SYSTEM\CurrentControlSet\Services\pipachg\Parameters'
$Stamp     = Get-Date -Format 'yyyyMMdd-HHmmss'

# order = install order (audio last); uninstall walks it backwards
$Catalog = [ordered]@{
  'pep'        = @{ Dir='drivers\pep';        Inf='pipapep.inf';    Ver='3.0.0.35'; Hwid='ACPI\PIPA0002'; Needs=@() }
  'brightness' = @{ Dir='drivers\brightness'; Inf='pipabl.inf';     Ver='1.0.0.2';  Hwid='ACPI\PIPA0005'; Needs=@() }
  'touch-pen'  = @{ Dir='drivers\touch-pen';  Inf='pipaprobe.inf';  Ver='1.0.0.53'; Hwid='ACPI\PIPA0001'; Needs=@() }
  'charging'   = @{ Dir='drivers\charging';   Inf='pipachg.inf';    Ver='1.0.0.6';  Hwid='ACPI\QCOM25CE'; Needs=@('ACPI\QCOM25CE') }
  'audio'      = @{ Dir='drivers\audio';      Inf='pipa-audio.inf'; Ver='1.0.7.6';  Hwid='ACPI\PIPA0008'; Needs=@() }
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
function Test-VerGreater([string]$a, [string]$b) { try { return ([version]$a) -gt ([version]$b) } catch { return $true } }   # unparsable = treat as newer (fail closed)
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
function Test-TestSigning {
    # bcdedit keys ("testsigning") are not localized, the value word is. Accept the common spellings; anything else = not ON (fail closed).
    $raw = @(& bcdedit.exe /enum '{current}' 2>&1)
    foreach ($l in $raw) { Add-Content -LiteralPath $LogFile -Value ("  | " + $l) }
    foreach ($l in $raw) {
        if ("$l" -match '^\s*testsigning\s+(\S+)\s*$') {
            $v = $Matches[1].ToLower()
            $yes = @('yes','true','on','1','ja','oui','si','sim','evet','tak','ano','igen',('\u0442\u0430\u043a' | ForEach-Object { [regex]::Unescape($_) }),([regex]::Unescape('\u0434\u0430')),([regex]::Unescape('s\u00ed')),([regex]::Unescape('s\u00ec')),([regex]::Unescape('kyll\u00e4')))
            Say "bcdedit testsigning value: '$($Matches[1])'"
            return ($yes -contains $v)
        }
    }
    Say 'bcdedit shows no testsigning line (means OFF)'
    return $false
}

# ---- state: appended, never overwritten
$script:StateComps = New-Object System.Collections.ArrayList
$script:StateCreated = (Get-Date -Format s)
function Load-State {
    if (-not (Test-Path $StateFile)) { return $false }
    $o = Get-Content $StateFile -Raw | ConvertFrom-Json
    $script:StateCreated = $o.created
    foreach ($c in @($o.components)) { [void]$script:StateComps.Add($c) }
    return $true
}
function Save-State {
    if (Test-Path $StateFile) { Copy-Item -LiteralPath $StateFile -Destination ("$StateFile.bak-$Stamp") -Force }
    $obj = [ordered]@{ created = $script:StateCreated; updated = (Get-Date -Format s); package = 'v0.1-draft'; components = @($script:StateComps) }
    ($obj | ConvertTo-Json -Depth 8) | Set-Content -LiteralPath $StateFile -Encoding ASCII
}

# ------------------------------------------------------------------ common gates
Say "pipa-woa release v0.1 DRAFT; mode=$(if($Uninstall){'uninstall'}elseif($DryRun){'dry-run'}else{'install'}); components=$($Components -join ',')"
$ident = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $ident.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { Stop-Now 'not an administrator' 3 }
foreach ($c in $Components) { if (-not $Catalog.Contains($c)) { Stop-Now "unknown component '$c' (known: $($Catalog.Keys -join ', '))" 2 } }
$Sel = @($Catalog.Keys | Where-Object { $Components -contains $_ })   # catalog order whatever the user typed

# ------------------------------------------------------------------ uninstall
if ($Uninstall) {
    if (-not (Load-State)) { Stop-Now "no $StateFile : nothing recorded by install.cmd, nothing to remove" 4 }
    # uninstall with no -Components = every recorded component except charging and pep (only when named)
    if (-not $ExplicitComponents) { $Sel = @($Sel | Where-Object { $_ -ne 'charging' -and $_ -ne 'pep' }) }   # charging and pep only when named
    $todo = @($script:StateComps | Where-Object { ($Sel -contains $_.name) -and -not $_.removed })
    [array]::Reverse($todo)
    Say "state: created $script:StateCreated; entries: $(($script:StateComps | ForEach-Object { $_.name }) -join ', ')"
    if ($todo.Count -eq 0) { Stop-Now 'none of the selected components is recorded as installed' 4 }
    Say 'PLAN (uninstall):'
    foreach ($c in $todo) {
        if ($c.name -eq 'charging') { Say '  - charging: ONLY DISABLED (Services\pipachg\Parameters UserOff=1, read live, effective within 10 s). The package and the UpperFilters binding stay: never pnputil-delete pipachg while UpperFilters names it. Full removal is a manual, reviewed step (see INSTALL docs).' }
        elseif ($c.name -eq 'pep') { Say '  - pep: ONLY DISABLED (Services\pipapep\Parameters Enable=0 = DriverEntry returns at once, effective after a REBOOT). A PEP cannot be unregistered at run time: the package stays in the store; full removal = manual offline step (README of pipapep, "Rollback").' }
        else { Say ("  - {0}: pnputil /delete-driver {1} /uninstall{2}" -f $c.name, ($c.oem -join ','), $(if($c.name -eq 'audio'){' + remove the firmware files this installer wrote, restore backed-up firmware/flags, pipapep AdspMode/RpmhMode (deleted if they were absent), pipadsp packages and Start'}else{''})) }
    }
    Say 'WARNING: removing touch-pen removes the only touch driver of this tablet. Test certificates stay in the stores (see INSTALL docs).'
    if (-not (Ask-YN 'Apply the uninstall plan now')) { Say 'N: nothing was changed'; exit 1 }
    foreach ($c in $todo) {
        if ($c.name -eq 'charging') {
            if (-not (Test-Path $ChgKey)) { New-Item -Path $ChgKey -Force | Out-Null }
            New-ItemProperty -Path $ChgKey -Name UserOff -Value 1 -PropertyType DWord -Force -ErrorAction Stop | Out-Null
            if ((Get-ItemProperty $ChgKey).UserOff -ne 1) { Say 'WARNING: UserOff read back is not 1' } else { Say 'charging: UserOff=1 (read back). Re-enable: UserOff=0.' }
            $c | Add-Member -NotePropertyName removed -NotePropertyValue ("disabled " + (Get-Date -Format s)) -Force
            continue
        }
        if ($c.name -eq 'pep') {
            if (-not (Test-Path $PepKey)) { New-Item -Path $PepKey -Force | Out-Null }
            New-ItemProperty -Path $PepKey -Name Enable -Value 0 -PropertyType DWord -Force -ErrorAction Stop | Out-Null
            if ((Get-ItemProperty $PepKey).Enable -ne 0) { Say 'WARNING: pipapep Enable read back is not 0' } else { Say 'pep: Enable=0 (read back); REBOOT needed. Re-enable: Enable=1. Switch values before the install are in state.json (pepSw).' }
            $c | Add-Member -NotePropertyName removed -NotePropertyValue ("disabled " + (Get-Date -Format s)) -Force
            continue
        }
        foreach ($o in @($c.oem)) { $rc = Run-Pnputil @('/delete-driver', $o, '/uninstall'); if ($rc -ne 0 -and $rc -ne 3010) { Say "WARNING: delete $o returned $rc (in use? restart and repeat)" } }
        if ($c.name -eq 'audio') {
            foreach ($f in @($c.fwWritten)) { $p = Join-Path $FwDir $f; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force; Say "removed $p" } }
            foreach ($f in @($c.fwBackedUp)) { $b = Join-Path $c.fwBackupDir $f; if (Test-Path -LiteralPath $b) { Copy-Item -LiteralPath $b -Destination (Join-Path $FwDir $f) -Force; Say "restored $f" } }
            if ($c.pepPrev) {
                foreach ($n in 'AdspMode','RpmhMode') {
                    $pv = $c.pepPrev.$n
                    if ($null -eq $pv -or -not (Test-Path $PepKey)) { continue }
                    if ($pv.present) { New-ItemProperty -Path $PepKey -Name $n -Value ([int]$pv.value) -PropertyType DWord -Force | Out-Null; Say "pipapep $n restored to $($pv.value)" }
                    else { Remove-ItemProperty -Path $PepKey -Name $n -ErrorAction SilentlyContinue; Say "pipapep $n was absent before: deleted" }
                }
            }
            if ($c.dsp) {
                foreach ($r in @($c.dsp.removed)) {
                    $inf = Get-ChildItem -LiteralPath $r.dir -Filter '*.inf' -ErrorAction SilentlyContinue | Select-Object -First 1
                    if ($inf) { [void](Run-Pnputil @('/add-driver', $inf.FullName)); Say "pipadsp package $($r.oem) re-added to the store (was exported to $($r.dir))" }
                }
                if ($c.dsp.startPresent -and (Test-Path $DspSvc)) { New-ItemProperty -Path $DspSvc -Name Start -Value ([int]$c.dsp.start) -PropertyType DWord -Force | Out-Null; Say "pipadsp Start restored to $($c.dsp.start)" }
            }
        }
        $left = foreach ($o in @($c.oem)) { (Get-WindowsDriver -Online -All | Where-Object { $_.Driver -eq $o }) }
        if ($left) { Say "WARNING: $($c.name) still in the driver store: restart, then run uninstall.cmd again" } else { Say "$($c.name): removed (read back)" }
        $c | Add-Member -NotePropertyName removed -NotePropertyValue (Get-Date -Format s) -Force
    }
    Save-State
    Say "Restart the tablet when ready (restart or shutdown /s /t 0). Log: $LogFile"
    exit 0
}

# ------------------------------------------------------------------ install: gates (read only)
if ($env:PROCESSOR_ARCHITECTURE -ne 'ARM64' -and $env:PROCESSOR_ARCHITEW6432 -ne 'ARM64') { Stop-Now "not an ARM64 Windows (PROCESSOR_ARCHITECTURE=$env:PROCESSOR_ARCHITECTURE)" 4 }
if (-not (Test-TestSigning)) { Stop-Now 'test signing is not ON (bcdedit {current}). Test-signed drivers will not load. This script does not turn it on: follow INSTALL docs step "test signing", restart, run again' 4 }
Say 'gate: testsigning = ON'
if (-not (Test-Path 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0002')) { Stop-Now 'ACPI\PIPA0002 (PEP node of the pipa UEFI image) is not present: wrong UEFI image, or not a pipa tablet' 4 }
Say 'gate: ACPI\PIPA0002 present'

$manifest = Join-Path $Root 'MANIFEST.sha256'
if (-not (Test-Path $manifest)) { Stop-Now 'MANIFEST.sha256 missing from the package' 12 }
$mf = @{}
foreach ($line in Get-Content $manifest) {
    if ($line -match '^\s*#' -or $line.Trim() -eq '') { continue }
    # plain `sha256sum -c` format: "<64 hex>  <path>" ("*" before the path allowed); no inline comments; paths with / (normalised to \)
    if ($line -notmatch '^([0-9a-fA-F]{64}) [ *](\S.*?)\s*$') { Stop-Now "MANIFEST.sha256: malformed line: $line" 12 }
    $mf[($Matches[2] -replace '/', '\')] = $Matches[1].ToLower()
}
$badSha = @()
foreach ($k in $mf.Keys) {
    $fp = Join-Path $Root $k
    if (-not (Test-Path -LiteralPath $fp)) { $badSha += "$k MISSING"; continue }
    if ((Sha256 $fp) -ne $mf[$k]) { $badSha += "$k SHA" }
}
if ($badSha.Count) { Stop-Now ("package does not match MANIFEST.sha256: " + ($badSha -join '; ')) 12 }
Say "gate: MANIFEST.sha256 matches ($($mf.Count) files)"

# The certificates belong to whoever built and signed the package; both files are covered by MANIFEST.sha256 above.
$certRoot = Join-Path $Root 'certs\pipa-root.cer'; $certSign = Join-Path $Root 'certs\pipa-sign.cer'
foreach ($c in $certRoot, $certSign) { if (-not (Test-Path -LiteralPath $c)) { Stop-Now "missing $c" 12 } }
if (-not $mf.ContainsKey('certs\pipa-root.cer') -or -not $mf.ContainsKey('certs\pipa-sign.cer')) { Stop-Now 'the certificates are not listed in MANIFEST.sha256' 12 }
$TpRoot = (New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $certRoot).Thumbprint
$TpSign = (New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $certSign).Thumbprint
Say "gate: test certificates of the package: root $TpRoot, signer $TpSign"

$sigFiles = @()
foreach ($c in $Sel) { $sigFiles += Get-ChildItem -LiteralPath (Join-Path $Root $Catalog[$c].Dir) -File | Where-Object { $_.Extension -in '.sys','.cat' } | ForEach-Object { $_.FullName } }
$haveCerts = (Test-CertStore 'Root' $TpRoot) -and (Test-CertStore 'TrustedPublisher' $TpSign)
$bad = Check-Sigs $sigFiles $haveCerts   # strict only when the certs are already imported
if ($bad.Count) { Stop-Now ("signature gate failed for: " + (($bad | ForEach-Object { Split-Path -Leaf $_ }) -join ', ') + " (need Authenticode Valid, or UnknownError before the certificate import, and signer $TpSign)") 15 }
Say "gate: signatures OK ($($sigFiles.Count) files, certs already imported: $haveCerts)"

$fwKeys = @($mf.Keys | Where-Object { $_ -like 'firmware\pipa-audio\*' })
$plan = @()
foreach ($c in $Sel) {
    $d = $Catalog[$c]
    foreach ($need in $d.Needs) {
        if (-not (Test-Path ("HKLM:\SYSTEM\CurrentControlSet\Enum\" + $need))) { Stop-Now "component $c needs device $need, which is not present" 4 }
    }
    $node = Test-Path ("HKLM:\SYSTEM\CurrentControlSet\Enum\" + $d.Hwid)
    $already = Get-Published $d.Inf $d.Ver
    $note = if ($node) { "device $($d.Hwid) present" } else { "device $($d.Hwid) not present now (driver goes to the store only)" }
    $plan += "  - {0}: {1} {2} -> pnputil /add-driver /install; {3}; already in store: [{4}]" -f $c, $d.Inf, $d.Ver, $note, ($already -join ',')
}
if ($Sel -contains 'pep') {
    $pd = $Catalog['pep']
    $pubAll = @(Get-WindowsDriver -Online -All -ErrorAction Stop | Where-Object { (Split-Path -Leaf $_.OriginalFileName) -eq $pd.Inf })
    foreach ($x in $pubAll) { Say ("pep: installed package {0} version {1}" -f $x.Driver, $x.Version) }
    if ($pubAll.Count -eq 0) { Say 'pep: no pipapep package in the driver store yet' }
    foreach ($x in $pubAll) { if (Test-VerGreater $x.Version $pd.Ver) { Stop-Now "pep: the store already has pipapep $($x.Version), newer than this package ($($pd.Ver)); a downgrade of a boot-start PEP is refused" 4 } }
    $svc = Get-ItemProperty $PepSvc -ErrorAction SilentlyContinue
    if ($svc) { Say ("pep: service present, Start={0}, ImagePath={1}" -f $svc.Start, $svc.ImagePath) } else { Say 'pep: no pipapep service key yet' }
    $pk = Get-ItemProperty $PepKey -ErrorAction SilentlyContinue
    foreach ($n in (@('Enable','PepMode') + $PepSwitches)) {
        $has = $null -ne $pk -and ($pk.PSObject.Properties.Name -contains $n)
        Say ("pep: Parameters\{0} = {1}" -f $n, $(if ($has) { $pk.$n } else { '(absent)' }))
    }
    $plan += "  - pep: pipapep.inf $($pd.Ver) (BOOT-START POWER DRIVER for ACPI\PIPA0002, only for UEFI r13a/D2) -> pnputil /add-driver /install; then these switches are written 0 (previous values recorded): $($PepSwitches -join ' '); PepMode is NOT changed. A REBOOT is required, and a PEP cannot be removed while Windows runs (rollback = Enable=0, see README of pipapep). Install audio in a SECOND run after that reboot."
}
if ($Sel -contains 'audio') {
    if (($Sel -contains 'pep') -and -not (Test-Path $PepKey)) { Stop-Now 'audio and pep in one run: install pep first, REBOOT, then install audio in a second run' 4 }
    if (-not (Test-Path $PepKey)) { Stop-Now 'audio: pipapep service Parameters key not found. pipapep (PEP, ACPI\PIPA0002) must be installed first: run install.cmd -Components pep, reboot, then install audio (audio is verified with pipapep 3.0.0.35 on r13a, see STATUS.md)' 4 }
    $q = 'HKLM:\SYSTEM\CurrentControlSet\Services\qcwlan'
    if (Test-Path $q) {
        $qs = (Get-ItemProperty $q).Start
        if ($qs -ne 4) { Stop-Now "audio: qcwlan Start is $qs, must be 4 (Wi-Fi is armed later by the radio scripts; this installer does not change it)" 14 }
    }
    foreach ($f in 'adsp.mdt','aw88230_2113_pipa.bin','flag_norails') { if (-not $mf.ContainsKey("firmware\pipa-audio\$f")) { Stop-Now "audio: firmware\pipa-audio\$f is not in the package manifest. The vendor firmware (adsp.*, aw88230_*) is NOT part of this package: copy it from YOUR OWN tablet into firmware\pipa-audio\ and append its lines to MANIFEST.sha256 (sha256sum firmware/pipa-audio/* >> MANIFEST.sha256, see README)" 13 } }
    if ($mf.ContainsKey('firmware\pipa-audio\flag_adsponly')) { Stop-Now 'audio: the package must not contain flag_adsponly (no-sound flag)' 13 }
    $nOld = (Get-PublishedAll 'pipadsp.inf').Count
    $hadAdspOnly = Test-Path -LiteralPath (Join-Path $FwDir 'flag_adsponly')
    $plan += "  - audio extras: copy $($fwKeys.Count) manifest-listed firmware/flag files to $FwDir (existing same-name files are backed up); flag_adsponly present now: $hadAdspOnly -> it is DELETED (backed up; it means 'ADSP only, no TDM/amps' = no sound); pipapep AdspMode=0 RpmhMode=0 (previous values recorded); remove $nOld old pipadsp package(s) (exported first) and set pipadsp Start=4 if the service exists"
}
if ($Sel -contains 'charging') {
    $plan += "  - charging is OPT-IN and asks its own Y/N: it raises the PMIC input current limit to 2000 mA (IclMa), FV unchanged, 9 V is NO-GO; switch: Services\pipachg\Parameters UserOff=1"
}
Say 'PLAN:'
Say '  0 import test certificates if missing (public .cer: root -> Root, signer -> TrustedPublisher); strict signature re-check'
foreach ($p in $plan) { Say $p }
Say "  then: state.json (appended) + log in $WorkDir. Restart afterwards (restart or shutdown /s /t 0)."
Say 'This script writes only to the Windows driver store, registry, certificate stores, the pipa-audio firmware folder and C:\pipa-release. Never flash anything.'
if ($DryRun) { Say 'dry-run: no changes were made'; exit 0 }
if ($Sel -contains 'charging') {
    if (-not (Ask-YN 'CHARGING: raise the PMIC input current limit to 2000 mA (IclMa), FV unchanged, 9 V NO-GO. Install pipachg')) { Say 'N: charging removed from the plan'; $Sel = @($Sel | Where-Object { $_ -ne 'charging' }) }
}
if ($Sel -contains 'pep') {
    if (-not (Ask-YN 'PEP: install the boot-start power driver pipapep (reboot needed; a wrong UEFI image or a bad PEP can stop Windows from booting; rollback = boot D2 + Enable=0). Install pipapep')) { Say 'N: pep removed from the plan'; $Sel = @($Sel | Where-Object { $_ -ne 'pep' }) }
}
if (-not (Ask-YN 'Write these changes now')) { Say 'N: nothing was written'; exit 1 }

# ------------------------------------------------------------------ writes
[void](Load-State)
$bk = Join-Path $WorkDir "backup-$Stamp"; New-Item -ItemType Directory -Force -Path $bk | Out-Null
foreach ($k in 'HKLM\SYSTEM\CurrentControlSet\Services\pipapep','HKLM\SYSTEM\CurrentControlSet\Services\pipapep\Parameters','HKLM\SYSTEM\CurrentControlSet\Services\pipadsp','HKLM\SYSTEM\CurrentControlSet\Services\PipaAudio','HKLM\SYSTEM\CurrentControlSet\Services\pipachg') {
    & reg.exe export $k (Join-Path $bk ((($k -split '\\')[-2..-1] -join '-') + '.reg')) /y 2>&1 | Out-Null
}
Say "registry backup (what exists) in $bk"

if (-not (Test-CertStore 'Root' $TpRoot))             { & certutil.exe -addstore Root $certRoot 2>&1 | ForEach-Object { Add-Content $LogFile "  | $_" } }
if (-not (Test-CertStore 'TrustedPublisher' $TpSign)) { & certutil.exe -addstore TrustedPublisher $certSign 2>&1 | ForEach-Object { Add-Content $LogFile "  | $_" } }
if (-not (Test-CertStore 'Root' $TpRoot))             { Stop-Now "root certificate $TpRoot is not in Root after the import (no driver was added)" 5 }
if (-not (Test-CertStore 'TrustedPublisher' $TpSign)) { Stop-Now "signing certificate $TpSign is not in TrustedPublisher after the import (no driver was added)" 5 }
Say 'certificates read back OK'
$bad = Check-Sigs $sigFiles $true
if ($bad.Count) { Stop-Now ("strict signature gate failed after the certificate import for: " + (($bad | ForEach-Object { Split-Path -Leaf $_ }) -join ', ') + " (no driver was added)") 15 }
Say "strict signature re-check OK (all Valid, signer $TpSign)"

foreach ($c in $Sel) {
    $d = $Catalog[$c]
    Say "---- $c"
    $entry = [ordered]@{ name = $c; when = (Get-Date -Format s); inf = $d.Inf; ver = $d.Ver; backup = $bk; oem = @(); fwWritten = @(); fwBackedUp = @(); fwBackupDir = ''; pepPrev = $null; dsp = $null; pepSw = $null }
    [void]$script:StateComps.Add($entry)
    Save-State                                   # the record exists BEFORE the first write of this component
    if ($c -eq 'pep') {
        $pk0 = Get-ItemProperty $PepKey -ErrorAction SilentlyContinue
        $psw = [ordered]@{}
        foreach ($n in $PepSwitches) { $has = $null -ne $pk0 -and ($pk0.PSObject.Properties.Name -contains $n); $psw[$n] = [ordered]@{ present = $has; value = $(if ($has) { [int]$pk0.$n } else { $null }) } }
        $entry.pepSw = $psw; Save-State
    }
    if ($c -eq 'audio') {
        $firstAudio = -not (@($script:StateComps | Where-Object { $_.name -eq 'audio' -and $_ -ne $entry -and $_.pepPrev -and -not $_.removed }).Count)
        # firmware: MANIFEST-listed files only; existing same-name files and flag_adsponly are backed up first
        $fwb = Join-Path $bk 'fw'; New-Item -ItemType Directory -Force -Path $fwb | Out-Null
        $entry.fwBackupDir = $fwb; Save-State
        New-Item -ItemType Directory -Force -Path $FwDir | Out-Null
        foreach ($k in $fwKeys) {
            $name = Split-Path -Leaf $k
            $src = Join-Path $Root $k; $dst = Join-Path $FwDir $name
            if (Test-Path -LiteralPath $dst) { Copy-Item -LiteralPath $dst -Destination (Join-Path $fwb $name) -Force; $entry.fwBackedUp += $name; Save-State }
            $entry.fwWritten += $name; Save-State
            Copy-Item -LiteralPath $src -Destination $dst -Force -ErrorAction Stop
            if ((Sha256 $dst) -ne $mf[$k]) { Stop-Now "firmware copy read-back differs: $name" 5 }
        }
        Say "firmware: $($fwKeys.Count) manifest files copied and read back to $FwDir"
        $ao = Join-Path $FwDir 'flag_adsponly'
        if (Test-Path -LiteralPath $ao) {
            Copy-Item -LiteralPath $ao -Destination (Join-Path $fwb 'flag_adsponly') -Force
            if ($entry.fwBackedUp -notcontains 'flag_adsponly') { $entry.fwBackedUp += 'flag_adsponly' }
            Save-State
            Remove-Item -LiteralPath $ao -Force
            if (Test-Path -LiteralPath $ao) { Stop-Now 'flag_adsponly could not be deleted' 5 }
            Say 'flag_adsponly deleted (backed up in state)'
        }
        # pipapep values: record the ORIGINAL ones only once (first audio install); absent is recorded as absent
        if ($firstAudio) {
            $prev = [ordered]@{}
            $pp = Get-ItemProperty $PepKey -ErrorAction SilentlyContinue
            foreach ($n in 'AdspMode','RpmhMode') {
                $has = $null -ne $pp -and ($pp.PSObject.Properties.Name -contains $n)
                $prev[$n] = [ordered]@{ present = $has; value = $(if ($has) { [int]$pp.$n } else { $null }) }
            }
            $entry.pepPrev = $prev; Save-State
        }
        foreach ($n in 'AdspMode','RpmhMode') { New-ItemProperty -Path $PepKey -Name $n -Value 0 -PropertyType DWord -Force -ErrorAction Stop | Out-Null }
        foreach ($n in 'AdspMode','RpmhMode') { if ((Get-ItemProperty $PepKey).$n -ne 0) { Stop-Now "pipapep $n read back is not 0" 5 } }
        Say 'pipapep AdspMode=0 RpmhMode=0 (read back)'
        # old pipadsp: export each package, record, then delete; record Start
        $ds = Get-ItemProperty $DspSvc -ErrorAction SilentlyContinue
        $dsp = [ordered]@{ startPresent = ($null -ne $ds -and ($ds.PSObject.Properties.Name -contains 'Start')); start = $(if ($null -ne $ds -and ($ds.PSObject.Properties.Name -contains 'Start')) { [int]$ds.Start } else { $null }); removed = @() }
        $entry.dsp = $dsp; Save-State
        foreach ($o in (Get-PublishedAll 'pipadsp.inf')) {
            $ed = Join-Path $bk ("pipadsp-" + ($o -replace '\.inf$','')); New-Item -ItemType Directory -Force -Path $ed | Out-Null
            $rc = Run-Pnputil @('/export-driver', $o, $ed)
            if ($rc -ne 0) { Stop-Now "could not export $o before deleting it (rc $rc); nothing deleted" 5 }
            $dsp.removed += [ordered]@{ oem = $o; dir = $ed }; Save-State
            [void](Run-Pnputil @('/delete-driver', $o, '/uninstall', '/force'))
        }
        if (Get-PublishedAll 'pipadsp.inf') { Stop-Now 'old pipadsp packages are still in the driver store' 5 }
        if (Test-Path $DspSvc) { New-ItemProperty -Path $DspSvc -Name Start -Value 4 -PropertyType DWord -Force | Out-Null; Say 'pipadsp service Start=4' }
    }
    $inf = Join-Path (Join-Path $Root $d.Dir) $d.Inf
    $rc = Run-Pnputil @('/add-driver', $inf, '/install')
    if ($rc -ne 0 -and $rc -ne 3010 -and $rc -ne 259) { Stop-Now "pnputil /add-driver $c failed ($rc). Components before it stay installed; see log" 5 }
    $pub = Get-Published $d.Inf $d.Ver
    if (-not $pub) { Stop-Now "$c is not in the driver store after the add (read back)" 5 }
    $entry.oem = @($pub); Save-State
    Say "$c published as $($pub -join ',') (read back)"
    if ($c -eq 'pep') {
        if (-not (Test-Path $PepKey)) { Stop-Now 'pep: Parameters key not created by the INF; reboot and run install.cmd -Components pep again (nothing else was changed)' 5 }
        foreach ($n in $PepSwitches) { New-ItemProperty -Path $PepKey -Name $n -Value 0 -PropertyType DWord -Force -ErrorAction Stop | Out-Null }
        foreach ($n in $PepSwitches) { if ((Get-ItemProperty $PepKey).$n -ne 0) { Stop-Now "pep: $n read back is not 0" 5 } }
        Say "pep: risky switches written 0 and read back ($($PepSwitches -join ' ')); PepMode untouched. REBOOT REQUIRED before the new PEP runs; install audio after it."
    }
}
Say 'DONE. Restart (or shutdown /s /t 0; REQUIRED after pep). After the boot: Device Manager has no yellow marks on the pipa devices; audio: see INSTALL docs "first check".'
Say "state: $StateFile ; log: $LogFile"
exit 0

