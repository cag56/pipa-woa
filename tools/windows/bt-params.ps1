<#
.SYNOPSIS
  Registry knobs for the pipa BT bring-up WITHOUT touching signed INFs (registry only, no management-instrumentation APIs).

.DESCRIPTION
  -ComPort On|Off   qcuart8180 Instance\<uid>\DeleteComPort = 0|1 (device hardware key, "Device Parameters").
                    On  -> \DosDevices\COM<_UID> exists (B3 manual HCI test).
                    Off -> reference setting for the BT port (B4+).
  -BtProfile Safe115k|Fast3M|Mid1M5|Stock
                    qcbtfmuart_hst8180 Parameters (driver software key, Control\Class\{e0cbf06c-...}\NNNN\Parameters,
                    written there by the INF's HKR,Parameters lines):
                      Safe115k : BaudRate=115200 (no SE clock switch; strings "HighBaudRate == DefaultBaudRate")
                      Mid1M5   : BaudRate=1500000 (48 MHz, idx 6)
                      Fast3M   : BaudRate=3000000 (96 MHz, idx 9; highest rate in Linux SE6 table)
                      Stock    : BaudRate=3200000 (102.4 MHz, idx 10 -- needs pipapep AllowHighRates=1; not advised)
                    all profiles except Stock also set BtSnoopHciEnabled=1, FwLogToFileEnabled=1, BtLogEnabled=1
                    (logs: C:\Data\ProgramData\btsnoopHCI.log, QcFwLog.log, btlog.log -- folder is created here).
                    A115k    : (wave 3e) BaudRate=DefaultBaudRate=115200, SSREnabled=0, HandleOffWipower=0*, SWInBandSleepEnabled=0,
                      RadioRtD2Enabled=0, BtLogEnabled=1, FWLogEnabled=1*, FwLogToFileEnabled=1, BtSnoopHciEnabled=1
                      (* = written only if the value already exists in the class key); values are printed before and after.
  -BtRead "A,B"     (wave 3f) print BTSET cur NAME=value|absent for the listed class-key values (read-only).
  -BtSet "A=0,B=1"  (wave 3f) write DWORDs to the class key Parameters (NAME=del removes the value); prints BTSET before/after NAME=value|absent.
                    Names are written even if absent (unlike the A115k optional ones). Not combined with -Show (then nothing is written).
  -Se6Enable 0|1    pipapep Parameters\Se6Enable (read by pipapep at driver load = NEXT boot only). Needs pipapep >= 3.0.0.19.
  -Restart          pnputil /restart-device for the touched device(s).
  -Show             print current values only.
  Writing under HKLM\SYSTEM\CurrentControlSet\Enum may need SYSTEM rights on some builds; if "access denied",
  run the same command from a SYSTEM shell (e.g. a one-shot scheduled task) or edit the offline SYSTEM hive.
#>
[CmdletBinding()]
param(
    [ValidateSet("", "On", "Off")][string]$ComPort = "",
    [ValidateSet("", "Safe115k", "A115k", "Mid1M5", "Fast3M", "Stock")][string]$BtProfile = "",
    [string]$UartHwId = "QCOM0418",
    [string]$BtHwId = "QCOM0471",
    [ValidateSet("", "0", "1")][string]$Se6Enable = "",
    [ValidatePattern('^$|^[A-Za-z0-9_]+(,[A-Za-z0-9_]+)*$')][string]$BtRead = "",
    [ValidatePattern('^$|^[A-Za-z0-9_]+=(\d{1,9}|del)(,[A-Za-z0-9_]+=(\d{1,9}|del))*$')][string]$BtSet = "",
    [switch]$NoSleep,                    # with -BtProfile: also RadioRtD2Enabled=0 and SWInBandSleepEnabled=0 (wave 3d)
    [switch]$Restart,
    [switch]$Show
)
$ErrorActionPreference = "Stop"
$enum = "HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI"

if ($Se6Enable -ne "" -and -not $Show) {
    $pp = "HKLM:\SYSTEM\CurrentControlSet\Services\pipapep\Parameters"
    if (-not (Test-Path $pp)) { New-Item -Path $pp -Force | Out-Null }
    Set-ItemProperty -Path $pp -Name Se6Enable -Value ([int]$Se6Enable) -Type DWord
    Write-Host ("pipapep Parameters\Se6Enable = {0} (effective from the next boot)" -f $Se6Enable)
}

function Instances([string]$hw) {
    $r = @()
    foreach ($k in Get-ChildItem $enum -ErrorAction SilentlyContinue) {
        if ($k.PSChildName -eq $hw -or $k.PSChildName -like "*DEV_$($hw.Substring(4))*") {
            foreach ($i in Get-ChildItem $k.PSPath) { $r += $i }
        }
    }
    return $r
}

# ---------------- qcuart8180 ----------------
foreach ($inst in Instances $UartHwId) {
    $iid = "ACPI\{0}\{1}" -f $inst.PSParentPath.Split('\')[-1], $inst.PSChildName
    $base = Join-Path $inst.PSPath "Device Parameters\Instance"
    Write-Host "UART $iid"
    foreach ($ik in Get-ChildItem $base -ErrorAction SilentlyContinue) {
        $v = Get-ItemProperty $ik.PSPath
        Write-Host ("  Instance\{0}: UartClass={1} EnableGsi={2} GpiiId={3} DeleteComPort={4}" -f $ik.PSChildName, $v.UartClass, $v.EnableGsi, $v.GpiiId, $v.DeleteComPort)
        if (-not $Show -and $ComPort -and ($ik.PSChildName -eq $inst.PSChildName -or $ik.PSChildName -in "7", "18")) {
            $val = if ($ComPort -eq "On") { 0 } else { 1 }
            Set-ItemProperty -Path $ik.PSPath -Name DeleteComPort -Value $val -Type DWord
            Write-Host ("  -> Instance\{0}\DeleteComPort = {1}" -f $ik.PSChildName, $val)
        }
    }
    if ($Restart -and $ComPort) { & pnputil /restart-device $iid }
}

# ---------------- qcbtfmuart_hst8180 ----------------
$profiles = @{
    "Safe115k" = @{ BaudRate = 115200 };  "Mid1M5" = @{ BaudRate = 1500000 }
    "Fast3M"   = @{ BaudRate = 3000000 }; "Stock"  = @{ BaudRate = 3200000 }
}
foreach ($inst in Instances $BtHwId) {
    $p = Get-ItemProperty $inst.PSPath
    $iid = "ACPI\{0}\{1}" -f $inst.PSParentPath.Split('\')[-1], $inst.PSChildName
    Write-Host "BT   $iid  Driver=$($p.Driver)  Service=$($p.Service)"
    if (-not $p.Driver) { Write-Host "  (no driver installed yet)"; continue }
    $par = "HKLM:\SYSTEM\CurrentControlSet\Control\Class\$($p.Driver)\Parameters"
    if (-not (Test-Path $par)) { Write-Host "  Parameters key missing: $par"; continue }
    $cur = Get-ItemProperty $par
    $shown = "BaudRate", "DefaultBaudRate", "RadioGPIOControled", "SWInBandSleepEnabled", "RadioRtD2Enabled", "SSREnabled", "BtSnoopHciEnabled", "FwLogToFileEnabled", "BtLogEnabled", "HandleOffWipower", "FWLogEnabled"
    foreach ($n in $shown) {
        Write-Host ("  {0,-22} = {1}" -f $n, $cur.$n)
    }
    if ($BtRead) {
        foreach ($n in $BtRead.Split(',')) { $pv = $cur.PSObject.Properties[$n]; Write-Host ("BTSET cur {0}={1}" -f $n, $(if ($pv) { $pv.Value } else { 'absent' })) }
    }
    if ($BtSet -and -not $Show) {
        $pairs = @(); foreach ($pr in $BtSet.Split(',')) { $kv = $pr.Split('='); $pairs += , @($kv[0], $kv[1]) }
        foreach ($kv in $pairs) { $pv = $cur.PSObject.Properties[$kv[0]]; Write-Host ("BTSET before {0}={1}" -f $kv[0], $(if ($pv) { $pv.Value } else { 'absent' })) }
        foreach ($kv in $pairs) {
            if ($kv[1] -eq 'del') { Remove-ItemProperty -Path $par -Name $kv[0] -ErrorAction SilentlyContinue }
            else { Set-ItemProperty -Path $par -Name $kv[0] -Value ([int]$kv[1]) -Type DWord }
        }
        $aft = Get-ItemProperty $par
        foreach ($kv in $pairs) { $pv = $aft.PSObject.Properties[$kv[0]]; Write-Host ("BTSET after {0}={1}" -f $kv[0], $(if ($pv) { $pv.Value } else { 'absent' })) }
    }
    if (-not $Show -and $BtProfile) {
        if ($BtProfile -eq "A115k") {
            $set = @{ BaudRate = 115200; DefaultBaudRate = 115200; SSREnabled = 0; SWInBandSleepEnabled = 0; RadioRtD2Enabled = 0; BtLogEnabled = 1; FwLogToFileEnabled = 1; BtSnoopHciEnabled = 1 }
            foreach ($opt in @{ HandleOffWipower = 0; FWLogEnabled = 1 }.GetEnumerator()) { if ($cur.PSObject.Properties.Name -contains $opt.Key) { $set[$opt.Key] = $opt.Value } else { Write-Host ("  ({0} is absent in the class key: not written)" -f $opt.Key) } }
        } else { $set = $profiles[$BtProfile].Clone() }
        if ($BtProfile -eq "A115k") { }   # all values are in the profile itself
        elseif ($BtProfile -ne "Stock") { $set.BtSnoopHciEnabled = 1; $set.FwLogToFileEnabled = 1; $set.BtLogEnabled = 1 }
        else { $set.BtSnoopHciEnabled = 0; $set.FwLogToFileEnabled = 0; $set.BtLogEnabled = 0 }
        if ($NoSleep) { $set.RadioRtD2Enabled = 0; $set.SWInBandSleepEnabled = 0 }
        foreach ($k in $set.Keys) { Set-ItemProperty -Path $par -Name $k -Value $set[$k] -Type DWord; Write-Host "  -> $k = $($set[$k])" }
        if ($BtProfile -eq "A115k") { $aft = Get-ItemProperty $par; foreach ($n in $shown) { Write-Host ("  after {0,-22} = {1}" -f $n, $aft.$n) } }
        New-Item -ItemType Directory -Force -Path "C:\Data\ProgramData" | Out-Null
        if ($Restart) { & pnputil /restart-device $iid }
    }
}
