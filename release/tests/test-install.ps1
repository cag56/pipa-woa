# Laptop-only checks of install.ps1 (no install is run, nothing is written): parse, catalog, defaults, version gate, manifest format.
# usage: powershell -File release\tests\test-install.ps1 [-Package C:\path\to\package]
param([string]$Package = '')
$ErrorActionPreference = 'Stop'
$Rel = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$ip = Join-Path $Rel 'install.ps1'
$fail = 0
function T([string]$n, [bool]$ok) { if ($ok) { "PASS $n" } else { "FAIL $n"; $script:fail++ } }
$err = $null; $tok = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($ip, [ref]$tok, [ref]$err)
T 'install.ps1 parses' (-not $err)
$src = Get-Content -Raw $ip
T 'catalog has pep, audio 1.0.7.6' (($src -match "'pep'\s+= @\{[^}]*Ver='3\.0\.0\.35'") -and ($src -match "Ver='1\.0\.7\.6'"))
T 'defaults do not name pep' ($src -match "\[string\[\]\]\`$Components = @\('brightness','touch-pen','audio'\)")
T 'pep has its own Y/N and downgrade refusal' (($src -match 'PEP: install the boot-start') -and ($src -match 'downgrade of a boot-start PEP is refused'))
T 'risky switches list' ($src -match "PepSwitches = @\('RpmhMode','EpssMode','TsCapMode','AdspMode','SleepM0','SlpStats','SlpQuiet','BcmMode','BcmWriteOk'\)")
T 'no fastboot/flash call' (-not ($src -match '(?im)^\s*[^#\r\n]*(&\s*)?fastboot(\.exe)?\s'))
# version gate function, extracted from the script and executed
$f = $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Test-VerGreater' }, $true)[0]
Invoke-Expression $f.Extent.Text
T 'Test-VerGreater 3.0.0.36 > 3.0.0.35' (Test-VerGreater '3.0.0.36' '3.0.0.35')
T 'Test-VerGreater 3.0.0.35 !> 3.0.0.35' (-not (Test-VerGreater '3.0.0.35' '3.0.0.35'))
T 'Test-VerGreater 3.0.0.30 !> 3.0.0.35' (-not (Test-VerGreater '3.0.0.30' '3.0.0.35'))
T 'Test-VerGreater garbage fails closed' (Test-VerGreater 'x' '3.0.0.35')
# manifest line regex (same as install.ps1)
$rx = '^([0-9a-fA-F]{64}) [ *](\S.*?)\s*$'
$h = 'a' * 64
T 'manifest: two-space line ok' (("$h  drivers/pep/pipapep.sys") -match $rx)
T 'manifest: star line ok' (("$h *drivers/pep/pipapep.sys") -match $rx)
T 'manifest: inline comment must not look valid as a plain path' ((("$h  x # c") -match $rx) -and ($Matches[2] -eq 'x # c'))
T 'manifest: short hash rejected' (-not (("abc  x") -match $rx))
if ($Package) {
    $m = Get-Content (Join-Path $Package 'MANIFEST.sha256')
    T 'package manifest: every line plain' (@($m | Where-Object { $_ -notmatch $rx }).Count -eq 0)
    T 'package manifest: no # in lines' (@($m | Where-Object { $_ -match '#' }).Count -eq 0)
    $bad = 0
    foreach ($l in $m) { if ($l -match $rx) { $p = Join-Path $Package ($Matches[2] -replace '/', '\'); if (-not (Test-Path -LiteralPath $p) -or (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLower() -ne $Matches[1].ToLower()) { $bad++ } } }
    T 'package manifest: all files present and sha match' ($bad -eq 0)
    T 'package has pep files' ((Test-Path (Join-Path $Package 'drivers\pep\pipapep.sys')) -and (Test-Path (Join-Path $Package 'drivers\pep\pipapep.inf')) -and (Test-Path (Join-Path $Package 'drivers\pep\pipapep.cat')))
}
if ($fail) { "$fail FAILED"; exit 1 } else { 'ALL PASS' }
