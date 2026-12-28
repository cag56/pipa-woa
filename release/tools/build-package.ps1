<#
 Assembles the LOCAL release package (binaries are NOT in git) and writes MANIFEST.sha256.
 Usage :  powershell -File build-package.ps1 -Builds DIR -Kits DIR -Certs DIR [-Out DIR]
 DRAFT: -Builds holds signed builds that are NOT published; -Certs holds the public halves of YOUR OWN test certificates (pipa-root.cer, pipa-sign.cer).
 Inputs are the signed, hardware-proven builds listed in release\docs\STATUS.md. Output: <Out>\ with install.cmd, install.ps1, uninstall.cmd,
 certs\, drivers\<component>\, docs\, MANIFEST.sha256 (plain `sha256sum -c` format: '<sha256>  relative/path', LF, no comments) and MANIFEST.sources.txt
 (path + where it came from). The vendor firmware (adsp.*, aw88230_*) is NOT copied by default: it belongs to the device owner and must be supplied by the
 user from their own tablet (see README). -IncludeVendorFirmware copies it from the local kit for the PRIVATE local build only; such a build never writes
 the repository copy. The default build also writes release\MANIFEST.sha256 and release\MANIFEST.sources.txt (git): names + sha256 + source only.
#>
param(
    [string]$Out    = (Join-Path (Get-Location) 'release-v01'),
    [Parameter(Mandatory)][string]$Builds,
    [Parameter(Mandatory)][string]$Kits,
    [Parameter(Mandatory)][string]$Certs,
    [switch]$IncludeVendorFirmware   # PRIVATE local build only: copy adsp.* / aw88230_* from the kit session-a1\fw
)
$ErrorActionPreference = 'Stop'
$Rel = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)   # ...\release
if (Test-Path $Out) { Remove-Item -LiteralPath $Out -Recurse -Force }
New-Item -ItemType Directory -Force -Path $Out | Out-Null

$rows = New-Object System.Collections.ArrayList
function Put([string]$src, [string]$dstRel, [string]$srcNote) {
    if (-not (Test-Path -LiteralPath $src)) { throw "missing source: $src" }
    $dst = Join-Path $Out $dstRel
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    Copy-Item -LiteralPath $src -Destination $dst
    $h = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash.ToLower()
    [void]$rows.Add([pscustomobject]@{ Sha=$h; Path=$dstRel; Note=$srcNote; Our=($srcNote -notlike 'vendor-fw*') })
}

# our scripts and public certificates
foreach ($f in 'install.cmd','install.ps1','uninstall.cmd') { Copy-Item (Join-Path $Rel $f) (Join-Path $Out $f) }
foreach ($f in 'pipa-root.cer','pipa-sign.cer') { Put (Join-Path $Certs $f) "certs\$f" 'public test certificate (no key)' }
foreach ($f in 'INSTALL.uk.md','INSTALL.en.md','SOURCES.md','STATUS.md') { Copy-Item (Join-Path $Rel "docs\$f") (Join-Path $Out $f) }
Copy-Item (Join-Path $Rel 'README.md') (Join-Path $Out 'README.md')

# drivers: signed hardware-proven builds
$map = @(
  @{ C='pep';        B='pipapep-3.0.0.35-signed';          S='Pep';    F='pipapep.sys','pipapep.inf','pipapep.cat';          N='pipapep 3.0.0.35, sleep-m1-sprint 5f86459, CI 50012098329 (default build, no ADSP key)' },
  @{ C='audio';      B='pipa-audio-1.0.7.6-signed';        S='';       F='pipa-audio.sys','pipa-audio.inf','pipa-audio.cat'; N='pipa-audio 1.0.7.6, audio-1076-mic a3c970a, CI 50030413320' },
  @{ C='touch-pen';  B='pipaprobe-1.0.0.53-signed';        S='Probe';  F='pipaprobe.sys','pipaprobe.inf','pipaprobe.cat';    N='pipaprobe 1.0.0.53, pen-sprint f9e8a96, CI 49366253692' },
  @{ C='brightness'; B='pipabl-v1.0.0.2-signed';           S='Bl';     F='pipabl.sys','pipabl.inf','pipabl.cat';             N='pipabl 1.0.0.2, fe15055, CI 46437439163' },
  @{ C='charging';   B='pipachg-v1.0.0.6-signed';          S='Chg';    F='pipachg.sys','pipachg.inf','pipachg.cat';          N='pipachg 1.0.0.6, d3799e9, CI 47453955081' }
)
foreach ($m in $map) {
    foreach ($f in $m.F) {
        $src = Join-Path (Join-Path $Builds $m.B) $(if ($m.S) { Join-Path $m.S $f } else { $f })
        Put $src ("drivers\{0}\{1}" -f $m.C, $f) ("builds\{0} ({1})" -f $m.B, $m.N)
    }
}

# audio flag (ours) always; vendor firmware only with -IncludeVendorFirmware (private local build)
$fw = Join-Path $Kits 'session-a1\fw'
foreach ($f in Get-ChildItem -LiteralPath $fw -File | Where-Object { $_.Name -match '^(adsp\.(b\d\d|mdt)|aw88230_2113_pipa\.bin|flag_norails)$' }) {
    if ($f.Name -eq 'flag_norails') { Put $f.FullName ("firmware\pipa-audio\{0}" -f $f.Name) 'ours: kit a1 flag (not vendor); flag_adsponly is deliberately NOT shipped (no-sound flag)'; continue }
    if ($IncludeVendorFirmware) { Put $f.FullName ("firmware\pipa-audio\{0}" -f $f.Name) 'vendor-fw: kits\session-a1\fw (device own Qualcomm/Xiaomi firmware; PRIVATE local build only, never in git, do not hand out)' }
}
if (-not $IncludeVendorFirmware) { Set-Content -LiteralPath (Join-Path $Out 'firmware\README-FIRMWARE.txt') -Encoding ASCII -Value @('The vendor firmware for audio (adsp.mdt, adsp.b00..b18, aw88230_2113_pipa.bin) is NOT part of this package.','Copy it from YOUR OWN tablet (it belongs to Qualcomm/Xiaomi) into firmware\pipa-audio\ and append its lines to MANIFEST.sha256:','  sha256sum firmware/pipa-audio/adsp.* firmware/pipa-audio/aw88230_2113_pipa.bin >> MANIFEST.sha256','Never hand a package that contains these files to anyone else.') }

# manifest: plain sha256sum -c format (LF, forward slashes, no comments); sources in a separate file
$sorted = $rows | Sort-Object Path
$nlf = [char]10
$m = ($sorted | ForEach-Object { '{0}  {1}' -f $_.Sha, ($_.Path -replace '\\', '/') }) -join $nlf
$src = ('# MANIFEST.sources.txt: where each file of MANIFEST.sha256 came from (not read by any script)' + $nlf) + (($sorted | ForEach-Object { '{0}  # {1}' -f ($_.Path -replace '\\', '/'), $_.Note }) -join $nlf)
$enc = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText((Join-Path $Out 'MANIFEST.sha256'), $m + $nlf, $enc)
[IO.File]::WriteAllText((Join-Path $Out 'MANIFEST.sources.txt'), $src + $nlf, $enc)
if (-not $IncludeVendorFirmware) {
    [IO.File]::WriteAllText((Join-Path $Rel 'MANIFEST.sha256'), $m + $nlf, $enc)
    [IO.File]::WriteAllText((Join-Path $Rel 'MANIFEST.sources.txt'), $src + $nlf, $enc)
}
"package: $Out ; files in manifest: $($rows.Count) ; vendor firmware included: $IncludeVendorFirmware"
