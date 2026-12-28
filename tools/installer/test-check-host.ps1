# test-check-host.ps1 - tests for check-host.ps1 (Windows PowerShell 5.1, no modules).
# Starts check-host.ps1 in a separate powershell process and checks the exit code and the exact lines.

$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$checkHost = Join-Path $here 'check-host.ps1'
$exampleManifest = Join-Path $here 'manifest.example.json'
$powershell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'

$tempRoot = Join-Path $env:TEMP ('check-host-test-' + [System.Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $tempRoot

$script:failCount = 0
$script:caseNum = 0

function Run-Check {
    param([string[]]$CheckArgs, [string]$NewPath)
    $ErrorActionPreference = 'Continue'   # native stderr must not abort the test run
    $oldPath = $env:Path
    try {
        if ($null -ne $NewPath) {
            $env:Path = $NewPath
        }
        $raw = & $powershell -NoProfile -ExecutionPolicy Bypass -File $checkHost @CheckArgs 2>&1
        $code = $LASTEXITCODE
        $lines = @($raw | ForEach-Object {
            if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message }
            else { [string]$_ }
        })
        return [PSCustomObject]@{ Code = $code; Lines = $lines }
    } finally {
        $env:Path = $oldPath
    }
}

function Get-WinLine {
    $os = Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' -ErrorAction Stop
    $major = [int]$os.CurrentMajorVersionNumber
    $minor = [int]$os.CurrentMinorVersionNumber
    $build = 0
    if ($os.PSObject.Properties.Name -contains 'CurrentBuildNumber') { $build = [int]$os.CurrentBuildNumber }
    elseif ($os.PSObject.Properties.Name -contains 'CurrentBuild') { $build = [int]$os.CurrentBuild }
    return "OK windows: Windows $major.$minor build $build"
}

function Get-ArchLine {
    $raw = ''
    try {
        $raw = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment' -Name 'PROCESSOR_ARCHITECTURE' -ErrorAction Stop).PROCESSOR_ARCHITECTURE
    } catch {
        $raw = ''
    }
    if ([string]::IsNullOrEmpty($raw)) { $raw = $env:PROCESSOR_ARCHITECTURE }
    if ($raw -eq 'AMD64') { return 'OK arch: x64' }
    if ($raw -eq 'ARM64') { return 'OK arch: ARM64' }
    return "BAD arch: $raw"
}

function Get-SpaceLine {
    param([string]$Folder, [double]$MinFree)
    $full = (Resolve-Path -LiteralPath $Folder).Path
    $root = [System.IO.Path]::GetPathRoot($full)
    $free = (New-Object System.IO.DriveInfo($root)).AvailableFreeSpace / 1073741824.0
    $whole = [math]::Floor($free)
    if ($free -ge $MinFree) { return "OK space: $whole GB free (need $MinFree GB)" }
    return "BAD space: $whole GB free, need $MinFree GB"
}

function Write-ManifestFile {
    param([string]$Path, [string]$Json)
    [System.IO.File]::WriteAllText($Path, $Json, [System.Text.Encoding]::ASCII)
}

function Assert-Case {
    param([string]$Name, [string[]]$CheckArgs, [int]$WantCode, [string[]]$WantAll, [string]$NewPath)
    $script:caseNum++
    $r = Run-Check -CheckArgs $CheckArgs -NewPath $NewPath
    $got = $r.Lines -join "`n"
    $want = $WantAll -join "`n"
    if ($r.Code -eq $WantCode -and $got -eq $want) {
        Write-Host "PASS $($script:caseNum) $Name"
    } else {
        $script:failCount++
        Write-Host "FAIL $Name`: expected exit $WantCode, got $($r.Code)"
        if ($got -ne $want) {
            Write-Host '  expected output:'
            foreach ($w in $WantAll) { Write-Host ('    ' + $w) }
            Write-Host '  got output:'
            foreach ($g in $r.Lines) { Write-Host ('    ' + $g) }
        }
    }
}

try {
    $goodFastboot = Join-Path $tempRoot 'fastboot.cmd'
    $failFastboot = Join-Path $tempRoot 'fastboot-fail.cmd'
    $hello = Join-Path $tempRoot 'hello.bin'
    $emptyPathDir = Join-Path $tempRoot 'no-fastboot'

    Set-Content -LiteralPath $goodFastboot -Encoding Ascii -Value '@echo off', 'echo fastboot version 1.2.3-fake', 'echo Installed as C:\Users\someone\fastboot.exe', 'exit /b 0'
    Set-Content -LiteralPath $failFastboot -Encoding Ascii -Value '@echo off', 'echo fastboot: cannot run', 'exit /b 1'
    $null = New-Item -ItemType Directory -Path $emptyPathDir

    $fileContent = 'hello world'
    [System.IO.File]::WriteAllText($hello, $fileContent, [System.Text.Encoding]::ASCII)
    $fileBytes = [System.Text.Encoding]::ASCII.GetByteCount($fileContent)
    $fileSha = (Get-FileHash -LiteralPath $hello -Algorithm SHA256).Hash

    $mGood = Join-Path $tempRoot 'good.json'
    Write-ManifestFile -Path $mGood -Json ('{"example": false, "files": [{"name": "hello.bin", "bytes": ' + $fileBytes + ', "sha256": "' + $fileSha + '"}]}')

    $mMissingFile = Join-Path $tempRoot 'missing-file.json'
    Write-ManifestFile -Path $mMissingFile -Json ('{"example": false, "files": [{"name": "missing.bin", "bytes": 1, "sha256": "' + $fileSha + '"}]}')

    $mWrongSize = Join-Path $tempRoot 'wrong-size.json'
    Write-ManifestFile -Path $mWrongSize -Json ('{"example": false, "files": [{"name": "hello.bin", "bytes": 999, "sha256": "' + $fileSha + '"}]}')

    $wrongSha = 'a' * 64
    $mWrongSum = Join-Path $tempRoot 'wrong-sum.json'
    Write-ManifestFile -Path $mWrongSum -Json ('{"example": false, "files": [{"name": "hello.bin", "bytes": ' + $fileBytes + ', "sha256": "' + $wrongSha + '"}]}')

    $mBadName = Join-Path $tempRoot 'bad-name.json'
    Write-ManifestFile -Path $mBadName -Json ('{"example": false, "files": [{"name": "..\\evil.bin", "bytes": 1, "sha256": "' + $fileSha + '"}]}')

    $mBroken = Join-Path $tempRoot 'broken.json'
    Write-ManifestFile -Path $mBroken -Json '{ this is not json'

    $mEmpty = Join-Path $tempRoot 'empty.json'
    Write-ManifestFile -Path $mEmpty -Json '{"example": false, "files": []}'

    $mNoFiles = Join-Path $tempRoot 'nofiles.json'
    Write-ManifestFile -Path $mNoFiles -Json '{"example": false}'

    $entry = '{"name": "hello.bin", "bytes": ' + $fileBytes + ', "sha256": "' + $fileSha + '"}'
    $mNoExample = Join-Path $tempRoot 'no-example.json'
    Write-ManifestFile -Path $mNoExample -Json ('{"files": [' + $entry + ']}')

    $mBadChars = Join-Path $tempRoot 'bad-chars.json'
    Write-ManifestFile -Path $mBadChars -Json ('{"example": false, "files": [{"name": "a\nREADY", "bytes": 1, "sha256": "' + $fileSha + '"}]}')

    $mNoBytes = Join-Path $tempRoot 'no-bytes.json'
    Write-ManifestFile -Path $mNoBytes -Json ('{"example": false, "files": [{"name": "hello.bin", "sha256": "' + $fileSha + '"}]}')

    $junkFastboot = Join-Path $tempRoot 'junk.exe'
    Write-ManifestFile -Path $junkFastboot -Json 'junk'

    $winLine = Get-WinLine
    $archLine = Get-ArchLine
    $fbGood = 'OK fastboot: fastboot version 1.2.3-fake'
    $spaceOK = Get-SpaceLine -Folder $tempRoot -MinFree 1
    $spaceHuge = Get-SpaceLine -Folder $tempRoot -MinFree 999999999
    $spaceHere = Get-SpaceLine -Folder $here -MinFree 1
    $fileOK = "OK file hello.bin: size $fileBytes, sha256 ok"

    Assert-Case -Name 'all-good' -CheckArgs @('-Manifest', $mGood, '-MinFreeGB', '1') -WantCode 0 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, $fileOK, 'READY') -NewPath $tempRoot

    Assert-Case -Name 'no-fastboot' -CheckArgs @('-Manifest', $mGood, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, 'MISSING fastboot: not found in PATH', $spaceOK, $fileOK, 'NOT READY: 1 of 5') -NewPath $emptyPathDir

    Assert-Case -Name 'fastboot-fails' -CheckArgs @('-Manifest', $mGood, '-Fastboot', $failFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, 'BAD fastboot: --version failed (exit 1)', $spaceOK, $fileOK, 'NOT READY: 1 of 5')

    Assert-Case -Name 'file-missing' -CheckArgs @('-Manifest', $mMissingFile, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'MISSING file missing.bin: not found', 'NOT READY: 1 of 5')

    Assert-Case -Name 'wrong-size' -CheckArgs @('-Manifest', $mWrongSize, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, "BAD file hello.bin: size $fileBytes, expected 999", 'NOT READY: 1 of 5')

    Assert-Case -Name 'wrong-sum' -CheckArgs @('-Manifest', $mWrongSum, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD file hello.bin: sha256 mismatch', 'NOT READY: 1 of 5')

    Assert-Case -Name 'bad-name' -CheckArgs @('-Manifest', $mBadName, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD file ..\evil.bin: unsafe name', 'NOT READY: 1 of 5')

    $mDots = Join-Path $tempRoot 'dots.json'
    Write-ManifestFile -Path $mDots -Json ('{"example": false, "files": [{"name": "a..b", "bytes": 1, "sha256": "' + $fileSha + '"}]}')

    Assert-Case -Name 'dots-in-name' -CheckArgs @('-Manifest', $mDots, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD file a..b: unsafe name', 'NOT READY: 1 of 5')

    Assert-Case -Name 'broken-json' -CheckArgs @('-Manifest', $mBroken, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD manifest: not valid JSON', 'NOT READY: 1 of 5')

    Assert-Case -Name 'empty-list' -CheckArgs @('-Manifest', $mEmpty, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD manifest: file list is empty', 'NOT READY: 1 of 5')

    Assert-Case -Name 'manifest-field-missing' -CheckArgs @('-Manifest', $mNoFiles, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD manifest: missing files field', 'NOT READY: 1 of 5')

    Assert-Case -Name 'too-little-space' -CheckArgs @('-Manifest', $mGood, '-Fastboot', $goodFastboot, '-MinFreeGB', '999999999') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceHuge, $fileOK, 'NOT READY: 1 of 5')

    Assert-Case -Name 'example-manifest' -CheckArgs @('-Manifest', $exampleManifest, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceHere, 'BAD manifest: example is true (this is the example manifest, not a real one)', 'NOT READY: 1 of 5')

    Assert-Case -Name 'example-field-missing' -CheckArgs @('-Manifest', $mNoExample, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD manifest: example field must be true or false', 'NOT READY: 1 of 5')

    Assert-Case -Name 'control-chars-in-name' -CheckArgs @('-Manifest', $mBadChars, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD file a?READY: unsafe name', 'NOT READY: 1 of 5')

    Assert-Case -Name 'bytes-missing' -CheckArgs @('-Manifest', $mNoBytes, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD file hello.bin: bad bytes field', 'NOT READY: 1 of 5')

    $lock = [System.IO.File]::Open($hello, 'Open', 'ReadWrite', 'None')
    try {
        Assert-Case -Name 'file-locked' -CheckArgs @('-Manifest', $mGood, '-Fastboot', $goodFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, $fbGood, $spaceOK, 'BAD file hello.bin: cannot read', 'NOT READY: 1 of 5')
    } finally {
        $lock.Close()
    }

    Assert-Case -Name 'fastboot-not-a-program' -CheckArgs @('-Manifest', $mGood, '-Fastboot', $junkFastboot, '-MinFreeGB', '1') -WantCode 1 -WantAll @($winLine, $archLine, 'BAD fastboot: could not be run', $spaceOK, $fileOK, 'NOT READY: 1 of 5')

    Assert-Case -Name 'unknown-parameter' -CheckArgs @('-Bogus', '1') -WantCode 2 -WantAll @('check-host: unknown parameter: -Bogus')

    Assert-Case -Name 'min-free-not-a-number' -CheckArgs @('-MinFreeGB', 'abc') -WantCode 2 -WantAll @('check-host: -MinFreeGB must be a number greater than 0')

    # -Json: the JSON object must carry the same lines and verdict as the text output.
    $script:caseNum++
    $rJson = Run-Check -CheckArgs @('-Manifest', $mGood, '-Fastboot', $goodFastboot, '-MinFreeGB', '1', '-Json')
    $rText = Run-Check -CheckArgs @('-Manifest', $mGood, '-Fastboot', $goodFastboot, '-MinFreeGB', '1')
    $ok = ($rJson.Code -eq 0) -and ($rText.Code -eq 0)
    if ($ok) {
        try {
            $obj = ($rJson.Lines -join "`n") | ConvertFrom-Json
            $jsonLines = @($obj.lines)
            $body = @($rText.Lines[0..($rText.Lines.Count - 2)])
            $agree = (($jsonLines -join "`n") -eq ($body -join "`n")) -and ($obj.verdict -eq $rText.Lines[$rText.Lines.Count - 1]) -and ($obj.ready -eq $true)
            if (-not $agree) { $ok = $false }
        } catch {
            $ok = $false
        }
    }
    if ($ok) {
        Write-Host "PASS $($script:caseNum) json-agrees"
    } else {
        $script:failCount++
        Write-Host 'FAIL json-agrees: the JSON object did not match the text output'
    }
} finally {
    Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
}

if ($script:failCount -gt 0) {
    Write-Host "FAILED: $($script:failCount) case(s)"
    exit 1
}
Write-Host 'ALL PASS'
exit 0
