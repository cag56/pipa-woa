# SPDX-License-Identifier: MIT
# build-drivers.ps1 [-Only pipabl,pipapep] -- builds the kernel drivers of this repository for ARM64 (Release, unsigned) and their catalogs.
# Needs Visual Studio 2022 with the ARM64 tools, the WDK with its Visual Studio extension, and Python 3.  Run it from the root of the
# repository.  Results: out\<driver>.  It signs, installs and uploads nothing.
param([string[]]$Only)
$ErrorActionPreference = 'Stop'
Set-Location (Split-Path $PSScriptRoot)
$all = 'pipabl', 'pipaaw', 'pipasmmu', 'pipadsp', 'pipapep', 'pipaprobe', 'pipachg', 'pipadod', 'pipa-audio', 'pipa-sensors'
$i2c = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Recurse -Filter Inf2Cat.exe | Where-Object FullName -Match '\\x86\\' | Select-Object -Last 1
# the 64 bit MSBuild: with the 32 bit one the ApiValidator step of pipadod cannot start its checker (error 193)
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
$msbuild = Join-Path $vs 'MSBuild\Current\Bin\amd64\MSBuild.exe'
$bad = @()
foreach ($d in $all) {
    if ($Only -and $d -notin $Only) { continue }
    Write-Host "==== $d"
    try {
        & $msbuild "drivers\$d\$d.vcxproj" /p:Configuration=Release /p:Platform=ARM64 /p:SignMode=Off /m /nologo /v:minimal | Out-Host
        if ($LASTEXITCODE) { throw "msbuild exit $LASTEXITCODE" }
        $sys = Get-ChildItem -Recurse "drivers\$d" -Filter "$d.sys" | Select-Object -First 1
        if (-not $sys) { throw 'no .sys' }
        if (Test-Path "out\$d") { Remove-Item -Recurse -Force "out\$d" }
        New-Item -ItemType Directory -Force "out\$d" | Out-Null
        Copy-Item $sys.FullName "out\$d"
        Get-ChildItem "drivers\$d\*.inf", "drivers\$d\pkg\*.inf" -ErrorAction SilentlyContinue | Copy-Item -Destination "out\$d"
        if (Test-Path "out\$d\*.inf") {
            & $i2c.FullName /driver:"$PWD\out\$d" /os:10_CO_ARM64 /uselocaltime | Out-Host
            if ($LASTEXITCODE) { throw "Inf2Cat exit $LASTEXITCODE" }
        }
        # these drivers may contain exactly one SMC instruction
        if ($d -eq 'pipadsp') {
            & python -I drivers\pipadsp\tools\no_smc.py --selftest | Out-Host; if ($LASTEXITCODE) { throw 'no_smc.py selftest' }
            & python -I drivers\pipadsp\tools\no_smc.py --expect 1 --section DSPSMC $sys.FullName | Out-Host; if ($LASTEXITCODE) { throw 'SMC check' }
        } elseif ($d -in 'pipa-audio', 'pipa-sensors') {
            $b = [IO.File]::ReadAllBytes($sys.FullName); $n = 0
            for ($i = 0; $i -le $b.Length - 4; $i += 4) { if ($b[$i] -eq 3 -and $b[$i + 1] -eq 0 -and $b[$i + 2] -eq 0 -and $b[$i + 3] -eq 0xD4) { $n++ } }
            if ($n -ne 1) { throw "smc instructions: $n" }
        }
        Get-FileHash "out\$d\*" -Algorithm SHA256 | ForEach-Object { "$($_.Hash.ToLower())  $(Split-Path $_.Path -Leaf)" }
    } catch { Write-Host "FAILED $d : $_"; $bad += $d }
}
if ($bad) { Write-Host "FAILED: $($bad -join ', ')"; exit 1 }
Write-Host 'all built'
