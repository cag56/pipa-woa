# check-host.ps1 - read-only readiness check for the future installer.
# Windows PowerShell 5.1, ASCII only. No modules, no administrator rights.
# It installs nothing and changes nothing. Exit: 0 = READY, 1 = not ready, 2 = bad parameters.

param(
    [string]$Manifest = '',
    [string]$Folder = '',
    [string]$Fastboot = '',
    [string]$MinFreeGB = '20',
    [switch]$Json
)

function Fail-Params {
    param([string]$Message)
    [Console]::Error.WriteLine("check-host: $Message")
    exit 2
}

function Get-FileLine {
    param($Entry, $BaseDir)
    $name = $Entry.name
    if ($null -eq $name -or $name -isnot [string] -or $name.Trim() -eq '') {
        return 'BAD file (unnamed): missing name field'
    }
    if ($name.IndexOfAny([System.IO.Path]::GetInvalidFileNameChars()) -ge 0 -or $name -like '*..*') {
        $shown = $name -replace '[\x00-\x1f]', '?'
        return "BAD file ${shown}: unsafe name"
    }
    $bNum = $Entry.bytes -as [double]
    if ($null -eq $Entry.bytes -or $null -eq $bNum -or $bNum -lt 0 -or $bNum -ne [math]::Floor($bNum)) {
        return "BAD file ${name}: bad bytes field"
    }
    $bytes = $bNum -as [long]
    if ($null -eq $bytes) {
        return "BAD file ${name}: bad bytes field"
    }
    $sha = $Entry.sha256
    if ($null -eq $sha -or $sha -isnot [string] -or $sha -notmatch '^[0-9a-fA-F]{64}$') {
        return "BAD file ${name}: bad sha256 field"
    }
    $full = Join-Path -Path $BaseDir -ChildPath $name
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
        return "MISSING file ${name}: not found"
    }
    try {
        $actual = (Get-Item -LiteralPath $full -ErrorAction Stop).Length
        if ($actual -ne $bytes) {
            return "BAD file ${name}: size $actual, expected $bytes"
        }
        $hash = (Get-FileHash -LiteralPath $full -Algorithm SHA256 -ErrorAction Stop).Hash
        if (-not [string]::Equals($hash, $sha, [System.StringComparison]::OrdinalIgnoreCase)) {
            return "BAD file ${name}: sha256 mismatch"
        }
        return "OK file ${name}: size $bytes, sha256 ok"
    } catch {
        return "BAD file ${name}: cannot read"
    }
}

if ($args.Count -gt 0) {
    Fail-Params "unknown parameter: $($args[0])"
}

$need = 0.0
if (-not [double]::TryParse($MinFreeGB, [System.Globalization.NumberStyles]::Float, [System.Globalization.CultureInfo]::InvariantCulture, [ref]$need) -or -not ($need -gt 0)) {
    Fail-Params '-MinFreeGB must be a number greater than 0'
}

if ($Manifest -ne '') {
    if (-not (Test-Path -LiteralPath $Manifest -PathType Leaf)) {
        Fail-Params "manifest not found: $Manifest"
    }
}

if ($Folder -ne '') {
    if (-not (Test-Path -LiteralPath $Folder -PathType Container)) {
        Fail-Params "folder not found: $Folder"
    }
}

$manifestFull = ''
if ($Manifest -ne '') {
    $manifestFull = (Resolve-Path -LiteralPath $Manifest).Path
}

$folderPath = ''
if ($Folder -ne '') {
    $folderPath = $Folder
} elseif ($Manifest -ne '') {
    $folderPath = Split-Path -Parent $manifestFull
} else {
    $folderPath = (Get-Location).Path
}
$folderFull = (Resolve-Path -LiteralPath $folderPath).Path

# 1. Windows version: Windows 10 build 19041 or newer.
try {
    $os = Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' -ErrorAction Stop
    $major = [int]$os.CurrentMajorVersionNumber
    $minor = [int]$os.CurrentMinorVersionNumber
    $build = 0
    if ($os.PSObject.Properties.Name -contains 'CurrentBuildNumber') {
        $build = [int]$os.CurrentBuildNumber
    } elseif ($os.PSObject.Properties.Name -contains 'CurrentBuild') {
        $build = [int]$os.CurrentBuild
    }
    if (($major -gt 10) -or ($major -eq 10 -and $build -ge 19041)) {
        $winLine = "OK windows: Windows $major.$minor build $build"
    } else {
        $winLine = "BAD windows: build $build is older than 19041"
    }
} catch {
    $winLine = 'BAD windows: could not read version'
}

# 2. Architecture of the PC: x64 or ARM64.
try {
    $archRaw = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment' -Name 'PROCESSOR_ARCHITECTURE' -ErrorAction Stop).PROCESSOR_ARCHITECTURE
} catch {
    $archRaw = ''
}
if ([string]::IsNullOrEmpty($archRaw)) {
    $archRaw = $env:PROCESSOR_ARCHITECTURE
}
if ($archRaw -eq 'AMD64') {
    $archLine = 'OK arch: x64'
} elseif ($archRaw -eq 'ARM64') {
    $archLine = 'OK arch: ARM64'
} else {
    $archLine = "BAD arch: $archRaw"
}

# 3. fastboot is present and reports a version (fastboot --version does not talk to a device).
$fbPath = ''
if ($Fastboot -ne '') {
    $fbPath = $Fastboot
} else {
    $c = Get-Command 'fastboot' -ErrorAction SilentlyContinue
    if ($null -ne $c) {
        $c = $c[0]
        if ($null -ne $c.Source) { $fbPath = [string]$c.Source }
        elseif ($null -ne $c.Path) { $fbPath = [string]$c.Path }
        elseif ($null -ne $c.Definition) { $fbPath = [string]$c.Definition }
    }
}
if ($fbPath -eq '') {
    $fbLine = 'MISSING fastboot: not found in PATH'
} elseif (-not (Test-Path -LiteralPath $fbPath -PathType Leaf)) {
    $fbLine = 'MISSING fastboot: the given path does not exist'
} else {
    try {
        $raw = & $fbPath --version 2>&1
        $fbExit = $LASTEXITCODE
    } catch {
        $raw = @()
        $fbExit = $null
    }
    $parts = @($raw | ForEach-Object {
        if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message }
        else { [string]$_ }
    })
    # Only the version line: real fastboot also prints "Installed as <path>", which holds the user name.
    $fbText = ''
    foreach ($p in $parts) {
        if ($p.Trim() -like 'fastboot version *') {
            $fbText = $p.Trim()
            break
        }
    }
    if ($null -eq $fbExit) {
        $fbLine = 'BAD fastboot: could not be run'
    } elseif ($fbExit -ne 0) {
        $fbLine = "BAD fastboot: --version failed (exit $fbExit)"
    } elseif ($fbText -eq '') {
        $fbLine = 'BAD fastboot: no version text'
    } else {
        $fbLine = "OK fastboot: $fbText"
    }
}

# 4. Free space on the drive of the folder.
$driveName = [System.IO.Path]::GetPathRoot($folderFull)
$drive = New-Object System.IO.DriveInfo($driveName)
$freeGB = $drive.AvailableFreeSpace / 1073741824.0
$freeWhole = [math]::Floor($freeGB)
if ($freeGB -ge $need) {
    $spaceLine = "OK space: $freeWhole GB free (need $need GB)"
} else {
    $spaceLine = "BAD space: $freeWhole GB free, need $need GB"
}

# 5. Every file of the manifest: present, the right size, the right SHA-256.
$fileLines = @()
if ($Manifest -ne '') {
    try {
        $manifestText = Get-Content -LiteralPath $manifestFull -Raw -ErrorAction Stop
    } catch {
        $manifestText = ''
    }
    if ($null -eq $manifestText) {
        $manifestText = ''
    }
    try {
        $data = $manifestText | ConvertFrom-Json
    } catch {
        $data = $null
    }
    if ($null -eq $data) {
        $fileLines = @('BAD manifest: not valid JSON')
    } elseif ($data -isnot [System.Management.Automation.PSCustomObject]) {
        $fileLines = @('BAD manifest: not a JSON object')
    } elseif ($data.example -isnot [bool]) {
        $fileLines = @('BAD manifest: example field must be true or false')
    } elseif ($data.example) {
        $fileLines = @('BAD manifest: example is true (this is the example manifest, not a real one)')
    } elseif (-not ($data.PSObject.Properties.Name -contains 'files')) {
        $fileLines = @('BAD manifest: missing files field')
    } elseif ($null -eq $data.files -or @($data.files).Count -eq 0) {
        $fileLines = @('BAD manifest: file list is empty')
    } else {
        foreach ($entry in @($data.files)) {
            $fileLines += (Get-FileLine -Entry $entry -BaseDir $folderFull)
        }
    }
}

$results = @()
$results += $winLine
$results += $archLine
$results += $fbLine
$results += $spaceLine
if ($Manifest -ne '') {
    $results += $fileLines
}

$total = $results.Count
$okCount = 0
$badCount = 0
$missingCount = 0
foreach ($line in $results) {
    if ($line.StartsWith('OK ')) {
        $okCount++
    } elseif ($line.StartsWith('BAD ')) {
        $badCount++
    } elseif ($line.StartsWith('MISSING ')) {
        $missingCount++
    }
}
$notOk = $badCount + $missingCount
if ($notOk -eq 0) {
    $verdict = 'READY'
    $exitCode = 0
} else {
    $verdict = "NOT READY: $notOk of $total"
    $exitCode = 1
}

if ($Json) {
    $obj = [PSCustomObject]@{
        ready = ($notOk -eq 0)
        verdict = $verdict
        ok = $okCount
        bad = $badCount
        missing = $missingCount
        total = $total
        lines = $results
    }
    $obj | ConvertTo-Json
} else {
    foreach ($line in $results) {
        Write-Output $line
    }
    Write-Output $verdict
}

exit $exitCode
