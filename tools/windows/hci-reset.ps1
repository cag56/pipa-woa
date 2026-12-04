<#
.SYNOPSIS
  B3 test: talk raw HCI (H4/UART) to the QCA6390 through qcuart8180's COM port on pipa.

.DESCRIPTION
  Finds the qcuart8180 device (ACPI\QCOM0418, or -HwId) in the REGISTRY ONLY (no management-instrumentation APIs, no PnP cmdlets), derives the COM name (qcuart8180 creates \DosDevices\COM<_UID>; _UID 0x12 -> COM18),
  opens it 115200 8N1 with RTS/CTS, and sends:
     1. HCI_Reset                01 03 0C 00      expect 04 0E 04 01 03 0C 00
     2. HCI_Read_Local_Version   01 01 10 00      expect 04 0E 0C 01 01 10 00 ...  (manufacturer 0x001D = Qualcomm)
     3. QCA EDL version (VSC)    01 00 FC 01 19   expect 04 0E 12 01 00 FC 00 19 xx + product_id(4) patch(2) rom(2) soc_id(4)
        (QCA6390 >= WCN3991 answers with Command Complete: Linux btqca.c:29-37,65-66; struct btqca.h:109-114)
        Linux on this tablet reported product 0x10, SOC 0x400a0200 -> the same values here = same chip state.
  Prints a hex dump of everything received (incl. stray IBS bytes FD/FC/FE: hci_qca.c:44-46) and writes a log.
  Requires: DeleteComPort=0 for the instance (scripts/bt-params.ps1 -ComPort On, then disable/enable device),
            BT_EN (GPIO21) high (pipapep BtEnMode=1) and qcuart started (Code 0).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File .\hci-reset.ps1
  powershell -ExecutionPolicy Bypass -File .\hci-reset.ps1 -Port COM18 -NoFlow
#>
[CmdletBinding()]
param(
    [string]$Port = "",                 # e.g. COM18; empty = auto
    [string]$HwId = "QCOM0418",         # Enum\ACPI\<HwId>\<instance>
    [int]$Baud = 115200,
    [switch]$NoFlow,                    # disable RTS/CTS (only if CTS looks stuck)
    [int]$TimeoutMs = 1500,
    [switch]$SkipVendor,                # do not send the EDL version VSC
    [string]$LogDir = "C:\pipa\out",
    [int]$MaxSeconds = 120             # overall watchdog (also enforced by the caller)
)

$ErrorActionPreference = "Stop"
try { New-Item -ItemType Directory -Force -Path $LogDir | Out-Null } catch { }
$script:T0 = [Diagnostics.Stopwatch]::StartNew()
$log = Join-Path $LogDir "w3-hci.txt"
$resf = Join-Path $LogDir "w3-hci-result.txt"
function Result([string]$s) { try { Set-Content -Path $resf -Value $s -Encoding ASCII } catch { } ; Say ("RESULT-FILE: " + $s) }

# CSHARP-BEGIN (the grep guard in firstboot-plan ignores everything between the markers; CI extracts exactly this block)
$PipaHciSrc = @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO.Ports;
using System.Runtime.InteropServices;
using System.Threading;
public static class PipaHci {
    [StructLayout(LayoutKind.Sequential)]
    struct DCB {
        public uint DCBlength; public uint BaudRate; public uint Flags; public ushort wReserved;
        public ushort XonLim; public ushort XoffLim; public byte ByteSize; public byte Parity; public byte StopBits;
        public sbyte XonChar; public sbyte XoffChar; public sbyte ErrorChar; public sbyte EofChar; public sbyte EvtChar;
        public ushort wReserved1;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct COMMTIMEOUTS { public uint RI, RTM, RTC, WTM, WTC; }
    [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
    static extern IntPtr CreateFileW(string n, uint acc, uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetCommState(IntPtr h, ref DCB d);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool SetCommState(IntPtr h, ref DCB d);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool SetCommTimeouts(IntPtr h, ref COMMTIMEOUTS t);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool PurgeComm(IntPtr h, uint f);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetCommModemStatus(IntPtr h, out uint s);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool WriteFile(IntPtr h, byte[] b, uint n, out uint w, IntPtr o);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool ReadFile(IntPtr h, byte[] b, uint n, out uint r, IntPtr o);
    [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
    static extern uint QueryDosDeviceW(string name, char[] buf, uint max);

    const uint GENERIC_READ = 0x80000000u;
    const uint GENERIC_WRITE = 0x40000000u;
    const uint OPEN_EXISTING = 3u;

    public static string StructSizes() { return "DCB=" + Marshal.SizeOf(typeof(DCB)) + " COMMTIMEOUTS=" + Marshal.SizeOf(typeof(COMMTIMEOUTS)); }
    public static string[] DosNames() {
        char[] b = new char[65536]; uint n = QueryDosDeviceW(null, b, (uint)b.Length);
        if (n == 0) return new string[0];
        return new string(b, 0, (int)n).Split(new char[]{'\0'}, StringSplitOptions.RemoveEmptyEntries);
    }
    public static string Target(string name) {
        char[] b = new char[1024]; uint n = QueryDosDeviceW(name, b, (uint)b.Length);
        return n == 0 ? "" : new string(b, 0, (int)n).Split('\0')[0];
    }

    static string Hex(byte[] b, int n) {
        System.Text.StringBuilder s = new System.Text.StringBuilder();
        for (int i = 0; i < n; i++) { if (i > 0) s.Append(' '); s.Append(b[i].ToString("X2")); }
        return s.ToString();
    }
    static bool Has(List<byte> a, byte[] pat) {
        for (int i = 0; i + pat.Length <= a.Count; i++) {
            bool m = true; for (int k = 0; k < pat.Length; k++) if (a[i + k] != pat[k]) { m = false; break; }
            if (m) return true;
        }
        return false;
    }
    static readonly byte[] ResetCmd = new byte[] { 0x01, 0x03, 0x0C, 0x00 };
    // HCI_Reset Command Complete: 04 0E 04 <Num_HCI_Command_Packets: any> 03 0C 00
    static bool HasReset(List<byte> a) {
        for (int i = 0; i + 7 <= a.Count; i++)
            if (a[i] == 0x04 && a[i + 1] == 0x0E && a[i + 2] == 0x04 && a[i + 4] == 0x03 && a[i + 5] == 0x0C && a[i + 6] == 0x00) return true;
        return false;
    }
    // complete Command Complete event (04 0E len ...) present?
    static bool HasFullEvent(List<byte> a) {
        for (int i = 0; i + 3 <= a.Count; i++)
            if (a[i] == 0x04 && a[i + 1] == 0x0E && a.Count >= i + 3 + a[i + 2]) return true;
        return false;
    }
    // overall deadline (the MaxSeconds parameter of the script), shared by all methods
    static Stopwatch clock = null; static int limitMs = int.MaxValue;
    public static void SetDeadline(int ms) { clock = Stopwatch.StartNew(); limitMs = ms; }
    public static bool IsExpired() { return Expired(); }
    static bool Expired() { return clock != null && clock.ElapsedMilliseconds >= limitMs; }

    static string Modem(IntPtr h) {
        uint m; bool ok = GetCommModemStatus(h, out m); int e = Marshal.GetLastWin32Error();
        return string.Format("modem ok={0} err={1} 0x{2:X2} CTS={3} DSR={4} RING={5} RLSD={6}", ok, e, m,
            (m & 0x10u) != 0 ? 1 : 0, (m & 0x20u) != 0 ? 1 : 0, (m & 0x40u) != 0 ? 1 : 0, (m & 0x80u) != 0 ? 1 : 0);
    }
    static List<byte> Xfer(IntPtr h, List<string> log, string name, byte[] cmd, int timeoutMs) {
        byte[] junk = new byte[256]; uint r = 0;
        bool okj = ReadFile(h, junk, 256u, out r, IntPtr.Zero); int ej = Marshal.GetLastWin32Error();
        log.Add(string.Format("  drain ReadFile ok={0} err={1} bytes={2}{3}", okj, ej, r, r > 0 ? " : " + Hex(junk, (int)r) : ""));
        uint w = 0; bool okw = WriteFile(h, cmd, (uint)cmd.Length, out w, IntPtr.Zero); int ew = Marshal.GetLastWin32Error();
        log.Add(string.Format("-> {0}: {1} (written {2} of {3}, ok={4}, err={5})", name, Hex(cmd, cmd.Length), w, cmd.Length, okw, ew));
        if (!okw || w == 0) log.Add("WRITEFAIL " + name);
        log.Add("  " + Modem(h));
        List<byte> acc = new List<byte>(); byte[] buf = new byte[256];
        Stopwatch sw = Stopwatch.StartNew();
        while (sw.ElapsedMilliseconds < timeoutMs && !Expired()) {
            uint n = 0; bool ok = ReadFile(h, buf, 256u, out n, IntPtr.Zero); int e = Marshal.GetLastWin32Error();
            if (!ok) { log.Add(string.Format("  ReadFile failed err={0}", e)); break; }
            for (uint i = 0; i < n; i++) acc.Add(buf[i]);
            if (name.StartsWith("HCI_Reset")) { if (HasReset(acc)) break; }
            else if (HasFullEvent(acc)) break;
        }
        if (acc.Count == 0) { log.Add(string.Format("<- {0}: nothing in {1} ms (TIMEOUT)", name, timeoutMs)); log.Add("  " + Modem(h)); }
        else log.Add(string.Format("<- {0}: {1}", name, Hex(acc.ToArray(), acc.Count)));
        return acc;
    }

    // result: last element is RESULT:GO | RESULT:NOGO | RESULT:OPENFAIL err=N | RESULT:SETSTATEFAIL | RESULT:EXCEPTION
    public static string[] RunNative(string port, int baud, int timeoutMs, bool noFlow) {
        List<string> log = new List<string>();
        IntPtr h = new IntPtr(-1);
        try {
            string name = @"\\.\" + port;
            h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0u, IntPtr.Zero, OPEN_EXISTING, 0u, IntPtr.Zero);
            int e = Marshal.GetLastWin32Error();
            for (int tries = 0; tries < 3 && (h == new IntPtr(-1) || h == IntPtr.Zero) && e == 5 && !Expired(); tries++) {
                log.Add(string.Format("[native] CreateFileW err=5 (access denied: the port may still be held after the previous attempt), retry {0}/3 in 500 ms", tries + 1));
                Thread.Sleep(500);
                h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0u, IntPtr.Zero, OPEN_EXISTING, 0u, IntPtr.Zero);
                e = Marshal.GetLastWin32Error();
            }
            log.Add(string.Format("[native] CreateFileW({0}, GENERIC_READ|WRITE 0x{1:X8}, share 0, OPEN_EXISTING): handle={2} err={3}", name, GENERIC_READ | GENERIC_WRITE, h.ToInt64(), e));
            if (h == new IntPtr(-1) || h == IntPtr.Zero) { log.Add("open failed, err=" + e); log.Add("RESULT:OPENFAIL err=" + e); return log.ToArray(); }
            DCB d = new DCB(); d.DCBlength = (uint)Marshal.SizeOf(typeof(DCB));
            bool okg = GetCommState(h, ref d); e = Marshal.GetLastWin32Error();
            log.Add(string.Format("[native] DCB size {0}; GetCommState ok={1} err={2} baud={3} flags=0x{4:X8}", d.DCBlength, okg, e, d.BaudRate, d.Flags));
            d.BaudRate = (uint)baud; d.ByteSize = 8; d.Parity = 0; d.StopBits = 0;
            // fBinary (bit 0) | fOutxCtsFlow (bit 2) | fRtsControl = HANDSHAKE (2 << 12); no-flow: RTS_CONTROL_ENABLE (1 << 12); DTR disabled
            d.Flags = noFlow ? 0x1001u : 0x2005u;
            bool oks = SetCommState(h, ref d); e = Marshal.GetLastWin32Error();
            log.Add(string.Format("[native] SetCommState ok={0} err={1} baud={2} 8N1 flags=0x{3:X8}", oks, e, d.BaudRate, d.Flags));
            if (!oks) { log.Add("RESULT:SETSTATEFAIL err=" + e); return log.ToArray(); }
            COMMTIMEOUTS t = new COMMTIMEOUTS(); t.RI = 50; t.RTM = 0; t.RTC = 100; t.WTM = 0; t.WTC = 1000;
            bool okt = SetCommTimeouts(h, ref t); e = Marshal.GetLastWin32Error();
            log.Add(string.Format("[native] SetCommTimeouts ok={0} err={1}", okt, e));
            if (!okt) { log.Add("RESULT:SETTIMEOUTSFAIL err=" + e); return log.ToArray(); }   // the handle is closed in finally; the caller goes on to the next method
            bool okp = PurgeComm(h, 0x0Fu); e = Marshal.GetLastWin32Error();
            log.Add(string.Format("[native] PurgeComm ok={0} err={1}", okp, e));
            log.Add("[native] " + Modem(h));
            List<byte> r = Xfer(h, log, "HCI_Reset", ResetCmd, timeoutMs);
            if (!HasReset(r) && !Expired()) { log.Add("  retry HCI_Reset once"); Thread.Sleep(500); r = Xfer(h, log, "HCI_Reset (retry)", ResetCmd, timeoutMs); }
            bool go = HasReset(r);
            if (go && !Expired()) {
                Xfer(h, log, "Read_Local_Version", new byte[] { 0x01, 0x01, 0x10, 0x00 }, timeoutMs);
                Xfer(h, log, "QCA_EDL_version", new byte[] { 0x01, 0x00, 0xFC, 0x01, 0x19 }, timeoutMs);
            }
            log.Add("[native] after the answer (port still open): " + Modem(h));
            log.Add(go ? "RESULT:GO" : "RESULT:NOGO");
        } catch (Exception ex) {
            log.Add("EXCEPTION " + ex.GetType().Name + ": " + ex.Message); log.Add("RESULT:EXCEPTION");
        } finally {
            if (h != new IntPtr(-1) && h != IntPtr.Zero) {
                CloseHandle(h);
                // modem lines right after the close: a short second open (the lines are those of the idle UART)
                try {
                    IntPtr h2 = CreateFileW(@"\\.\" + port, GENERIC_READ | GENERIC_WRITE, 0u, IntPtr.Zero, OPEN_EXISTING, 0u, IntPtr.Zero);
                    int e2 = Marshal.GetLastWin32Error();
                    if (h2 == new IntPtr(-1) || h2 == IntPtr.Zero) log.Add("[native] after close: reopen failed err=" + e2);
                    else { log.Add("[native] after close (reopened): " + Modem(h2)); CloseHandle(h2); }
                } catch (Exception ex2) { log.Add("[native] after close: " + ex2.Message); }
            }
        }
        return log.ToArray();
    }

    // second, independent way: .NET SerialPort (CreateFile/DCB done by the framework)
    public static string[] RunSerial(string port, int baud, int timeoutMs) {
        List<string> log = new List<string>();
        SerialPort sp = null;
        try {
            sp = new SerialPort(port, baud, Parity.None, 8, StopBits.One);
            sp.Handshake = Handshake.RequestToSend; sp.ReadTimeout = 100; sp.WriteTimeout = 1000; sp.DtrEnable = false;
            try { sp.Open(); }
            catch (Exception ex) {
                int err = Marshal.GetLastWin32Error();
                log.Add("[serial] open failed: " + ex.GetType().Name + ": " + ex.Message + " (lastWin32=" + err + ")");
                log.Add("RESULT:OPENFAIL err=" + err); return log.ToArray();
            }
            log.Add(string.Format("[serial] opened {0} {1} 8N1 Handshake=RequestToSend CTS={2} DSR={3} CD={4}", port, baud, sp.CtsHolding, sp.DsrHolding, sp.CDHolding));
            sp.DiscardInBuffer(); sp.DiscardOutBuffer();
            for (int attempt = 0; attempt < 2; attempt++) {
                if (Expired()) { log.Add("[serial] overall deadline reached"); break; }
                try { sp.Write(ResetCmd, 0, ResetCmd.Length); }
                catch (TimeoutException) { log.Add("WRITEFAIL HCI_Reset (write timeout, CTS stuck?)"); log.Add(string.Format("[serial] CTS={0} DSR={1} CD={2}", sp.CtsHolding, sp.DsrHolding, sp.CDHolding)); break; }
                log.Add(string.Format("-> HCI_Reset{0}: {1}", attempt == 0 ? "" : " (retry)", Hex(ResetCmd, ResetCmd.Length)));
                List<byte> acc = new List<byte>(); byte[] buf = new byte[256];
                Stopwatch sw = Stopwatch.StartNew();
                while (sw.ElapsedMilliseconds < timeoutMs && !Expired()) {
                    try { int n = sp.Read(buf, 0, buf.Length); for (int i = 0; i < n; i++) acc.Add(buf[i]); }
                    catch (TimeoutException) { }
                    if (HasReset(acc)) break;
                }
                log.Add(string.Format("[serial] CTS={0} DSR={1} CD={2}", sp.CtsHolding, sp.DsrHolding, sp.CDHolding));
                if (acc.Count == 0) log.Add(string.Format("<- HCI_Reset: nothing in {0} ms (TIMEOUT)", timeoutMs));
                else log.Add("<- HCI_Reset: " + Hex(acc.ToArray(), acc.Count));
                if (HasReset(acc)) { log.Add("RESULT:GO"); return log.ToArray(); }
                Thread.Sleep(500);
            }
            log.Add("RESULT:NOGO");
        } catch (Exception ex) {
            log.Add("EXCEPTION " + ex.GetType().Name + ": " + ex.Message); log.Add("RESULT:EXCEPTION");
        } finally {
            try { if (sp != null && sp.IsOpen) sp.Close(); } catch (Exception) { }
        }
        return log.ToArray();
    }
}
'@
# CSHARP-END
Add-Type -TypeDefinition $PipaHciSrc
function Say([string]$s) { Write-Host $s; try { Add-Content -Path $log -Value $s -Encoding ASCII } catch { } }

Say "== pipa BT B3 HCI test  $(Get-Date -Format s)  log: $log"

# ---------- 1. find the qcuart8180 instance in the registry ----------
$uid = $null
$enumRoot = "HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\$HwId"
if (Test-Path $enumRoot) {
    foreach ($inst in Get-ChildItem $enumRoot) {
        $p = Get-ItemProperty $inst.PSPath
        Say ("device  : ACPI\{0}\{1}  Service={2}  Driver={3}" -f $HwId, $inst.PSChildName, $p.Service, $p.Driver)
        $dp = Join-Path $inst.PSPath "Device Parameters"
        if (Test-Path $dp) {
            foreach ($ik in Get-ChildItem (Join-Path $dp "Instance") -ErrorAction SilentlyContinue) {
                $v = Get-ItemProperty $ik.PSPath
                Say ("  Instance\{0}: UartClass={1} EnableGsi={2} GpiiId={3} DeleteComPort={4}" -f $ik.PSChildName, $v.UartClass, $v.EnableGsi, $v.GpiiId, $v.DeleteComPort)
            }
        }
        if ($inst.PSChildName -match '^\d+$') { $uid = [int]$inst.PSChildName }
    }
    try {
        $pnp = & pnputil /enum-devices /instanceid ("ACPI\{0}\{1}" -f $HwId, ((Get-ChildItem $enumRoot | Select-Object -First 1).PSChildName)) 2>&1
        $pnp | ForEach-Object { Say "  pnputil: $_" }
    } catch { Say ("  pnputil failed: " + $_.Exception.Message) }
} else {
    Say "WARNING: $enumRoot not found -> UAR7 not enumerated (ACPI graft / _STA / _DEP?)."
}

# ---------- 2. COM name ----------
$coms = [PipaHci]::DosNames() | Where-Object { $_ -match '^COM\d+$' }
foreach ($c in $coms) { Say ("dos     : {0} -> {1}" -f $c, [PipaHci]::Target($c)) }
if (-not $Port) {
    if ($uid -ne $null -and ($coms -contains "COM$uid")) { $Port = "COM$uid" }
    elseif ($coms -contains "COM18") { $Port = "COM18" }
    elseif ($coms -contains "COM7")  { $Port = "COM7" }
}
if (-not $Port) { Say "ERROR: no COM symlink. Set DeleteComPort=0 (bt-params.ps1 -ComPort On) and restart the device."; Result "NOPORT"; exit 2 }
Say "port    : $Port"

# ---------- 3. talk HCI: the whole port work is inside the C# class PipaHci (no uint literals in PowerShell) ----------
# Baud sweep (QUP 2.5 may double the real speed on the wire): the requested rate first (115200), then 57600, then 230400; for each rate native, then SerialPort.
# The no-flow-control probe comes only after all rates, and only if the write itself never went through.
[PipaHci]::SetDeadline([int]$MaxSeconds * 1000)
$rates = @($Baud) + @(57600, 230400 | Where-Object { $_ -ne $Baud })
$goBaud = 0; $goMethod = ''; $allOpenFail = $true; $allLines = @(); $sweepLog = @()
foreach ($rate in $rates) {
    if ([PipaHci]::IsExpired()) { Say "deadline reached before rate ${rate}: stopping the sweep (deadline)"; break }
    Say ("---- rate {0}: native" -f $rate)
    $lines = @([PipaHci]::RunNative($Port, $rate, $TimeoutMs, [bool]$NoFlow)); $allLines += $lines
    foreach ($l in $lines) { Say $l }
    $openFailN = [bool]($lines | Where-Object { $_ -like 'RESULT:OPENFAIL*' })
    if ($lines -contains 'RESULT:GO') { $goBaud = $rate; $goMethod = 'native'; break }
    Say ("---- rate {0}: System.IO.Ports.SerialPort" -f $rate)
    $lines2 = @([PipaHci]::RunSerial($Port, $rate, $TimeoutMs)); $allLines += $lines2
    foreach ($l in $lines2) { Say $l }
    Start-Sleep -Milliseconds 1000   # let the framework release the port before the next open
    $openFailS = [bool]($lines2 | Where-Object { $_ -like 'RESULT:OPENFAIL*' })
    if (-not ($openFailN -and $openFailS)) { $allOpenFail = $false }
    $resN = [string]($lines | Where-Object { $_ -like 'RESULT:*' } | Select-Object -Last 1); $resS = [string]($lines2 | Where-Object { $_ -like 'RESULT:*' } | Select-Object -Last 1)
    $sweepLog += ("{0}: native={1} serial={2}" -f $rate, $resN, $resS)
    if ($lines2 -contains 'RESULT:GO') { $goBaud = $rate; $goMethod = 'serialport'; break }
    if ($openFailN -and $openFailS) { Say "port cannot be opened by either method: no point in other rates"; break }
}
$noflowOk = $false
if ($goBaud -eq 0 -and -not $NoFlow -and ($allLines | Where-Object { $_ -like 'WRITEFAIL*' })) {
    # the write did not go through (CTS stuck?) -> native without RTS/CTS flow control at the requested rate. Diagnostic only: the result stays NOGO.
    Say ("---- rate {0}: native WITHOUT flow control (method=native-noflow; diagnostic only, the BT stage is NOT started)" -f $Baud)
    $lines3 = @([PipaHci]::RunNative($Port, $Baud, $TimeoutMs, $true)); $allLines += $lines3
    foreach ($l in $lines3) { Say $l }
    if ($lines3 -contains 'RESULT:GO') {
        $noflowOk = $true
        Say "RESULT: HCI_Reset answered ONLY without flow control (method=native-noflow) -> marker hci-noflow-ok; result stays NOGO"
        try { Set-Content -Path (Join-Path $LogDir "hci-noflow-ok.txt") -Value "HCI_Reset Command Complete without RTS/CTS flow control at $Baud" -Encoding ASCII } catch { }
    }
    if (-not ($lines3 | Where-Object { $_ -like 'RESULT:OPENFAIL*' })) { $allOpenFail = $false }
}
foreach ($s in $sweepLog) { Say ("sweep   : " + $s) }
$method = if ($goBaud -ne 0) { $goMethod } elseif ($noflowOk) { 'native-noflow' } else { 'none' }
try { Set-Content -Path (Join-Path $LogDir "w3-hci-method.txt") -Value $method -Encoding ASCII } catch { }
try { Set-Content -Path (Join-Path $LogDir "w3-hci-baud.txt") -Value $(if ($goBaud -ne 0) { "$goBaud $goMethod" } else { 'none' }) -Encoding ASCII } catch { }
if ($goBaud -eq $Baud) { Say ("RESULT: HCI_Reset Command Complete at $goBaud ==> B3 GO (method: $goMethod)"); Result "GO"; exit 0 }
if ($goBaud -ne 0) { Say ("RESULT: HCI_Reset Command Complete only at $goBaud baud (requested $Baud, method: $goMethod) ==> hci-baud=$goBaud; the BT stage must NOT start"); Result ("GO_AT_" + $goBaud); exit 4 }
if ($allOpenFail) { Say "RESULT: port could not be opened by any method"; Result "OPENFAIL"; exit 3 }
Say "RESULT: no valid Command Complete for HCI_Reset (any rate, any method)"; Result "NOGO"; exit 1
