<#
 Assembles the LOCAL release package (binaries are NOT in git) and writes MANIFEST.sha256.
 Usage (on the maintainer laptop):  powershell -File build-package.ps1 [-Out C:\pipa-work\builds\release-v01] [-Builds C:\pipa-work\builds] [-Kits C:\pipa-work\kits]
 Inputs are the signed, hardware-proven builds listed in release\docs\STATUS.md. Output: <Out>\ with install.cmd, install.ps1, uninstall.cmd,
 certs\, drivers\<component>\, firmware\pipa-audio\, docs\, MANIFEST.sha256  (format: sha256  relative\path  # source).
 The copy of MANIFEST.sha256 without binaries is also written to release\MANIFEST.sha256 (git): names + sha256 + source only.
#>
param(
    [string]$Out    = 'C:\pipa-work\builds\release-v01',
    [string]$Builds = 'C:\pipa-work\builds',
    [string]$Kits   = 'C:\pipa-work\kits'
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
foreach ($f in 'pipa-root.cer','pipa-sign.cer') { Put (Join-Path $Rel "certs\$f") "certs\$f" 'public test certificate (no key)' }
foreach ($f in 'INSTALL.uk.md','INSTALL.en.md','SOURCES.md','STATUS.md') { Copy-Item (Join-Path $Rel "docs\$f") (Join-Path $Out $f) }
Copy-Item (Join-Path $Rel 'README.md') (Join-Path $Out 'README.md')

# drivers: signed hardware-proven builds
$map = @(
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

# audio firmware + flags: from the kit a1 (vendor files: stay local, never in git)
$fw = Join-Path $Kits 'session-a1\fw'
foreach ($f in Get-ChildItem -LiteralPath $fw -File | Where-Object { $_.Name -match '^(adsp\.(b\d\d|mdt)|aw88230_2113_pipa\.bin|flag_norails)$' }) {
    $note = if ($f.Name -eq 'flag_norails') { 'ours: kit a1 flag (not vendor); flag_adsponly is deliberately NOT shipped (no-sound flag)' } else { 'vendor-fw: kits\session-a1\fw (device own Qualcomm/Xiaomi firmware; never in git, do not redistribute)' }
    Put $f.FullName ("firmware\pipa-audio\{0}" -f $f.Name) $note
}

# manifest
$lines = @('# pipa-woa release v0.1 DRAFT  MANIFEST: sha256  path  # source', '# every file listed here must match, install.ps1 checks them before any write')
foreach ($r in ($rows | Sort-Object Path)) { $lines += ('{0}  {1}  # {2}' -f $r.Sha, $r.Path, $r.Note) }
$lines | Set-Content -LiteralPath (Join-Path $Out 'MANIFEST.sha256') -Encoding ASCII
$lines | Set-Content -LiteralPath (Join-Path $Rel 'MANIFEST.sha256') -Encoding ASCII
"package: $Out ; files in manifest: $($rows.Count)"


