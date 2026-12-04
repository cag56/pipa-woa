<#
.SYNOPSIS
  brightness.ps1 -- pipa backlight control (KTZ8866) through the pipabl.sys driver (\\.\PipaBacklight).
  Windows PowerShell 5.1 and PowerShell 7. No WMI/CIM (a battery WMI query bugchecks this tablet): only DeviceIoControl, registry, pnputil.

.EXAMPLES
  .\brightness.ps1                      # state: level, %, decoded KTZ8866 registers
  .\brightness.ps1 -Percent 60          # 60 % (scale from MinLevel to 2047)
  .\brightness.ps1 -Level 1500 -Save    # raw code 0..2047, also stored as BootLevel (applied at every start)
  .\brightness.ps1 -Up  /  -Down        # +/- 10 %
  .\brightness.ps1 -Off / -On           # BL_EN (bit 6 of register 0x08); panel and LCD bias are not touched
  .\brightness.ps1 -Reg 0x0F            # read one register (0x0F = FLAG: OVP/OCP/short; reading clears the latches)
  .\brightness.ps1 -Tray                # tray icon: click = slider, menu 10..100 %
  .\brightness.ps1 -Diag                # whether \\.\LCD exists (monitor.sys brightness), state of PBL0 and the display adapter (pnputil)
  .\brightness.ps1 -SetParam DispOffCtl=1,BlinkTest=0 -Restart   # driver parameters (admin) + device restart
  .\brightness.ps1 -Log C:\pipa\out\bl.txt   # append the result to a file (for one-pass log collection)
#>
[CmdletBinding(DefaultParameterSetName = 'Info')]
param(
    [Parameter(ParameterSetName = 'Level')]   [ValidateRange(0, 2047)] [int]$Level = -1,
    [Parameter(ParameterSetName = 'Percent')] [ValidateRange(0, 100)]  [int]$Percent = -1,
    [Parameter(ParameterSetName = 'Up')]      [switch]$Up,
    [Parameter(ParameterSetName = 'Down')]    [switch]$Down,
    [Parameter(ParameterSetName = 'Off')]     [switch]$Off,
    [Parameter(ParameterSetName = 'On')]      [switch]$On,
    [Parameter(ParameterSetName = 'Reg')]     [string]$Reg,
    [Parameter(ParameterSetName = 'Tray')]    [switch]$Tray,
    [Parameter(ParameterSetName = 'Diag')]    [switch]$Diag,
    [Parameter(ParameterSetName = 'Param')]   [string[]]$SetParam,
    [switch]$Save,
    [switch]$Force,
    [switch]$Restart,
    [string]$Log
)
$ErrorActionPreference = 'Stop'

# ---- contract with pipabl_ioctl.h ----
$IOCTL_GET_INFO  = [uint32]'0x8A112400'
$IOCTL_SET_LEVEL = [uint32]'0x8A112404'
$IOCTL_READ_REG  = [uint32]'0x8A112408'
$IOCTL_SET_POWER = [uint32]'0x8A11240C'
$SETF_PERSIST = 1; $SETF_BELOWMIN = 2
$INFO_SIZE = 60

if (-not ('PipaBl' -as [type])) {
Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

public static class PipaBl {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(SafeFileHandle h, uint code, byte[] inBuf, int inLen, byte[] outBuf, int outLen, out int ret, IntPtr ov);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern uint QueryDosDeviceW(string name, StringBuilder buf, int max);

    public static byte[] Ioctl(uint code, byte[] inBuf, int outLen) {
        SafeFileHandle h = CreateFileW("\\\\.\\PipaBacklight", 0xC0000000u, 3u, IntPtr.Zero, 3u, 0u, IntPtr.Zero);
        if (h.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error(), "open \\\\.\\PipaBacklight");
        using (h) {
            byte[] o = new byte[outLen];
            int r = 0;
            if (!DeviceIoControl(h, code, inBuf, inBuf == null ? 0 : inBuf.Length, outLen == 0 ? null : o, outLen, out r, IntPtr.Zero))
                throw new Win32Exception(Marshal.GetLastWin32Error(), string.Format("IOCTL 0x{0:X8}", code));
            Array.Resize(ref o, r);
            return o;
        }
    }
    public static string DosDevice(string name) {
        StringBuilder sb = new StringBuilder(1024);
        return QueryDosDeviceW(name, sb, sb.Capacity) == 0 ? null : sb.ToString();
    }
}
'@
}

function Out-Line([string]$s) {
    Write-Output $s
    if ($Log) { Add-Content -Path $Log -Value ("{0:yyyy-MM-dd HH:mm:ss} {1}" -f (Get-Date), $s) }
}

function Get-BlInfo {
    $b = [PipaBl]::Ioctl($IOCTL_GET_INFO, $null, $INFO_SIZE)
    if ($b.Length -lt $INFO_SIZE) { throw "short GET_INFO ($($b.Length) B)" }
    $u = { param($i) [BitConverter]::ToUInt32($b, 4 * $i) }
    [pscustomobject]@{
        Version = & $u 0; State = & $u 1; Level = & $u 2; MaxLevel = & $u 3; MinLevel = & $u 4
        LastError = & $u 5; Xfers = & $u 6; Errors = & $u 7; SclHz = & $u 8
        Regs = $b[36..59]
    }
}

function Pct2Code([int]$p, $i) { [int][math]::Round($i.MinLevel + ($i.MaxLevel - $i.MinLevel) * $p / 100.0) }
function Code2Pct([int]$c, $i) { if ($c -le $i.MinLevel) { 0 } else { [int][math]::Round(100.0 * ($c - $i.MinLevel) / ($i.MaxLevel - $i.MinLevel)) } }

function Set-BlLevel([int]$code, [switch]$persist, [switch]$force) {
    $f = 0; if ($persist) { $f = $f -bor $SETF_PERSIST }; if ($force) { $f = $f -bor $SETF_BELOWMIN }
    $in = [byte[]]::new(8)
    [BitConverter]::GetBytes([uint32]$code).CopyTo($in, 0)
    [BitConverter]::GetBytes([uint32]$f).CopyTo($in, 4)
    [void][PipaBl]::Ioctl($IOCTL_SET_LEVEL, $in, 0)
}

function Show-BlInfo($i) {
    $st = $i.State
    $names = @{1='MAPPED';2='CLOCKS';4='SE_I2C';8='SE_READY';0x10='CHIP_OK';0x20='WRITES';0x40='BL_EN';0x80='DISPCTL';0x100='BLANKED'}
    $flags = ($names.Keys | Sort-Object | Where-Object { $st -band $_ } | ForEach-Object { $names[$_] }) -join ','
    Out-Line ("pipabl v{0}  state=0x{1:X} [{2}]" -f $i.Version, $st, $flags)
    Out-Line ("level={0}/{1} (~{2}%, min {3})  SCL~{4} Hz  xfers={5} errors={6} lastErr={7}" -f `
        $i.Level, $i.MaxLevel, (Code2Pct $i.Level $i), $i.MinLevel, $i.SclHz, $i.Xfers, $i.Errors, $i.LastError)
    $r = $i.Regs
    if ($st -band 8) {
        $ovp = @('21.4','26.4','31.5','36.5','23.9','29.0','34.0','40.0')[($r[2] -shr 5) -band 7]
        $ifs = 5.2 + 0.8 * (($r[0x15] -shr 3) -band 0x1F)
        Out-Line ("ID 0x{0:X2} (bits5:3={1}, KTZ8866=4)  BL_CFG1 0x{2:X2}: OVP {3} V, map {4}, PWM {5}  BL_CFG2 0x{6:X2}" -f `
            $r[1], (($r[1] -shr 3) -band 7), $r[2], $ovp, $(if ($r[2] -band 8) {'linear'} else {'exponential'}), `
            $(if ($r[2] -band 1) {'on (I2C x PWM)'} else {'off'}), $r[3])
        Out-Line ("BL_EN 0x{0:X2} (enable={1}, sinks 0x{2:X2})  IFS {3:N1} mA/ch  bias 0x09=0x{4:X2} OUTP 0x{5:X2} OUTN 0x{6:X2}  FLAG 0x{7:X2}" -f `
            $r[8], (($r[8] -shr 6) -band 1), ($r[8] -band 0x3F), $ifs, $r[9], $r[0xD], $r[0xE], $r[0xF])
        Out-Line ("regs 01..15: " + (($r[1..0x15] | ForEach-Object { '{0:X2}' -f $_ }) -join ' '))
    }
}

function Set-BlParams([string[]]$pairs) {
    $base = 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0005'
    $inst = Get-ChildItem $base -ErrorAction Stop | Select-Object -First 1
    $dp = Join-Path $inst.PSPath 'Device Parameters'
    foreach ($p in ($pairs -join ',').Split(',')) {
        if ($p -notmatch '^\s*(\w+)\s*=\s*(0x[0-9a-fA-F]+|\d+)\s*$') { throw "bad pair '$p'" }
        $v = [uint32]$Matches[2]
        New-ItemProperty -Path $dp -Name $Matches[1] -Value ([int32]$v) -PropertyType DWord -Force | Out-Null
        Out-Line ("param {0} = {1}" -f $Matches[1], $v)
    }
}

function Restart-Bl {
    $id = (Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0005' | Select-Object -First 1).PSChildName
    & pnputil.exe /restart-device "ACPI\PIPA0005\$id" | ForEach-Object { Out-Line $_ }
}

function Start-Tray {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    $i = Get-BlInfo
    $ni = New-Object System.Windows.Forms.NotifyIcon
    $ni.Icon = [System.Drawing.SystemIcons]::Information
    $ni.Text = "pipa: $(Code2Pct $i.Level $i)%"
    $ni.Visible = $true
    $form = New-Object System.Windows.Forms.Form
    $form.FormBorderStyle = 'FixedToolWindow'; $form.StartPosition = 'Manual'; $form.TopMost = $true
    $form.Size = New-Object System.Drawing.Size(420, 110); $form.Text = 'Brightness'; $form.ShowInTaskbar = $false
    $tb = New-Object System.Windows.Forms.TrackBar
    $tb.Minimum = 0; $tb.Maximum = 100; $tb.TickFrequency = 10; $tb.Dock = 'Fill'; $tb.Value = (Code2Pct $i.Level $i)
    $form.Controls.Add($tb)
    $tb.add_ValueChanged({
        try { Set-BlLevel (Pct2Code $tb.Value $i); $ni.Text = "pipa: $($tb.Value)%" } catch { $ni.Text = "pipa: error" }
    })
    $form.add_Deactivate({ $form.Hide() })
    $form.add_FormClosing({ param($s, $e) if ($e.CloseReason -eq 'UserClosing') { $e.Cancel = $true; $form.Hide() } })
    $ni.add_MouseClick({ param($s, $e)
        if ($e.Button -eq 'Left') {
            $wa = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
            $form.Location = New-Object System.Drawing.Point(($wa.Right - $form.Width - 8), ($wa.Bottom - $form.Height - 8))
            $form.Show(); $form.Activate()
        } })
    $menu = New-Object System.Windows.Forms.ContextMenuStrip
    foreach ($p in 10, 25, 40, 55, 70, 85, 100) {
        $it = $menu.Items.Add("$p %"); $it.Tag = $p
        $it.add_Click({ param($s, $e) Set-BlLevel (Pct2Code $s.Tag $i); $tb.Value = $s.Tag })
    }
    [void]$menu.Items.Add('-')
    $sv = $menu.Items.Add('Save as startup level'); $sv.add_Click({ Set-BlLevel (Pct2Code $tb.Value $i) -persist })
    $ex = $menu.Items.Add('Exit'); $ex.add_Click({ $ni.Visible = $false; [System.Windows.Forms.Application]::Exit() })
    $ni.ContextMenuStrip = $menu
    [System.Windows.Forms.Application]::Run()
}

# ---- main ----
switch ($PSCmdlet.ParameterSetName) {
    'Info'    { Show-BlInfo (Get-BlInfo) }
    'Level'   { Set-BlLevel $Level -persist:$Save -force:$Force; Show-BlInfo (Get-BlInfo) }
    'Percent' { $i = Get-BlInfo; Set-BlLevel (Pct2Code $Percent $i) -persist:$Save -force:$Force; Show-BlInfo (Get-BlInfo) }
    'Up'      { $i = Get-BlInfo; $p = [math]::Min(100, (Code2Pct $i.Level $i) + 10); Set-BlLevel (Pct2Code $p $i) -persist:$Save; Show-BlInfo (Get-BlInfo) }
    'Down'    { $i = Get-BlInfo; $p = [math]::Max(0, (Code2Pct $i.Level $i) - 10); Set-BlLevel (Pct2Code $p $i) -persist:$Save; Show-BlInfo (Get-BlInfo) }
    'Off'     { [void][PipaBl]::Ioctl($IOCTL_SET_POWER, [BitConverter]::GetBytes([uint32]0), 0); Out-Line 'BL_EN=0' }
    'On'      { [void][PipaBl]::Ioctl($IOCTL_SET_POWER, [BitConverter]::GetBytes([uint32]1), 0); Out-Line 'BL_EN=1' }
    'Reg'     { $n = [uint32]$Reg; $o = [PipaBl]::Ioctl($IOCTL_READ_REG, [BitConverter]::GetBytes($n), 4)
                Out-Line ("reg 0x{0:X2} = 0x{1:X2}" -f $n, [BitConverter]::ToUInt32($o, 0)) }
    'Tray'    { Start-Tray }
    'Diag'    {
        Out-Line ("\\.\LCD -> " + $(if ($d = [PipaBl]::DosDevice('LCD')) { $d } else { '(none: monitor.sys exposed no brightness interface)' }))
        Out-Line ("\\.\PipaBacklight -> " + $(if ($d = [PipaBl]::DosDevice('PipaBacklight')) { $d } else { '(none: pipabl did not start)' }))
        & pnputil.exe /enum-devices /class Display | ForEach-Object { Out-Line $_ }
        & pnputil.exe /enum-devices /class Monitor | ForEach-Object { Out-Line $_ }
        & pnputil.exe /enum-devices /deviceid 'ACPI\PIPA0005' | ForEach-Object { Out-Line $_ }
        try { Show-BlInfo (Get-BlInfo) } catch { Out-Line "GET_INFO: $($_.Exception.Message)" }
    }
    'Param'   { Set-BlParams $SetParam; if ($Restart) { Restart-Bl } }
}
if ($Restart -and $PSCmdlet.ParameterSetName -ne 'Param') { Restart-Bl }
