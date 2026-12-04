$out = 'C:\pipa\out\batt.txt'
function W($s) { $s | Out-File -Append $out }
try {
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class PB {
  [StructLayout(LayoutKind.Sequential)]
  public struct SPDID { public int cbSize; public Guid g; public int flags; public IntPtr r; }
  [DllImport("setupapi.dll", SetLastError=true)]
  public static extern IntPtr SetupDiGetClassDevsW(ref Guid g, IntPtr e, IntPtr p, int f);
  [DllImport("setupapi.dll", SetLastError=true)]
  public static extern bool SetupDiEnumDeviceInterfaces(IntPtr h, IntPtr d, ref Guid g, int i, ref SPDID x);
  [DllImport("setupapi.dll", SetLastError=true)]
  public static extern bool SetupDiGetDeviceInterfaceDetailW(IntPtr h, ref SPDID x, IntPtr b, int n, out int req, IntPtr d);
  [DllImport("setupapi.dll")]
  public static extern bool SetupDiDestroyDeviceInfoList(IntPtr h);
  [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
  public static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr sa, uint c, uint f, IntPtr t);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern bool DeviceIoControl(IntPtr h, uint code, byte[] i, int ni, byte[] o, int no, out int got, IntPtr ov);
  [DllImport("kernel32.dll")]
  public static extern bool CloseHandle(IntPtr h);
  public static IntPtr H = IntPtr.Zero;
  public static uint Tag = 0;
  public static string Open() {
    Guid g = new Guid("72631e54-78a4-11d0-bcf7-00aa00b7b32a");
    IntPtr hd = SetupDiGetClassDevsW(ref g, IntPtr.Zero, IntPtr.Zero, 0x12);
    SPDID x = new SPDID(); x.cbSize = Marshal.SizeOf(typeof(SPDID));
    if (!SetupDiEnumDeviceInterfaces(hd, IntPtr.Zero, ref g, 0, ref x)) { int e = Marshal.GetLastWin32Error(); SetupDiDestroyDeviceInfoList(hd); return "no battery interface, err " + e; }
    int req; SetupDiGetDeviceInterfaceDetailW(hd, ref x, IntPtr.Zero, 0, out req, IntPtr.Zero);
    IntPtr b = Marshal.AllocHGlobal(req);
    Marshal.WriteInt32(b, IntPtr.Size == 8 ? 8 : 6);
    string path = null;
    if (SetupDiGetDeviceInterfaceDetailW(hd, ref x, b, req, out req, IntPtr.Zero)) path = Marshal.PtrToStringUni(new IntPtr(b.ToInt64() + 4));
    Marshal.FreeHGlobal(b); SetupDiDestroyDeviceInfoList(hd);
    if (path == null) return "detail failed, err " + Marshal.GetLastWin32Error();
    H = CreateFileW(path, 0xC0000000, 3, IntPtr.Zero, 3, 0x80, IntPtr.Zero);
    if (H.ToInt64() == -1) return "CreateFile failed, err " + Marshal.GetLastWin32Error() + " " + path;
    byte[] o = new byte[4]; int got;
    if (!DeviceIoControl(H, 0x294040, new byte[4], 4, o, 4, out got, IntPtr.Zero)) return "QUERY_TAG failed, err " + Marshal.GetLastWin32Error();
    Tag = BitConverter.ToUInt32(o, 0);
    return "path " + path + " tag " + Tag;
  }
  public static byte[] Info(int level, int size) {
    byte[] i = new byte[12];
    BitConverter.GetBytes(Tag).CopyTo(i, 0); BitConverter.GetBytes(level).CopyTo(i, 4);
    byte[] o = new byte[size]; int got;
    if (!DeviceIoControl(H, 0x294044, i, 12, o, size, out got, IntPtr.Zero)) return null;
    byte[] r = new byte[got]; Array.Copy(o, r, got); return r;
  }
  public static byte[] Status() {
    byte[] i = new byte[20]; BitConverter.GetBytes(Tag).CopyTo(i, 0);
    byte[] o = new byte[16]; int got;
    if (!DeviceIoControl(H, 0x29404C, i, 20, o, 16, out got, IntPtr.Zero)) return null;
    return o;
  }
  public static int Err() { return Marshal.GetLastWin32Error(); }
}
"@
  W ('open: ' + [PB]::Open())
  if ([PB]::Tag -ne 0) {
    $b = [PB]::Info(0, 36)
    if ($b -and $b.Length -ge 36) { W ('info: caps=0x{0:X} tech={1} chem={2} design={3} full={4} alert1={5} alert2={6} crit={7} cycles={8}' -f [BitConverter]::ToUInt32($b,0), $b[4], [Text.Encoding]::ASCII.GetString($b,8,4), [BitConverter]::ToUInt32($b,12), [BitConverter]::ToUInt32($b,16), [BitConverter]::ToUInt32($b,20), [BitConverter]::ToUInt32($b,24), [BitConverter]::ToUInt32($b,28), [BitConverter]::ToUInt32($b,32)) } else { W ('info: ERR ' + [PB]::Err()) }
    foreach ($lv in 4, 6) { $s = [PB]::Info($lv, 256); if ($s) { W ('str' + $lv + ': ' + [Text.Encoding]::Unicode.GetString($s).Trim([char]0)) } else { W ('str' + $lv + ': ERR ' + [PB]::Err()) } }
    W 'cols: time state capacity_mWh voltage_mV rate_mW temp_C'
    for ($n = 0; $n -lt 20; $n++) {
      $st = [PB]::Status()
      if ($st) { $line = '{0} 0x{1:X} {2} {3} {4}' -f (Get-Date -Format s), [BitConverter]::ToUInt32($st,0), [BitConverter]::ToUInt32($st,4), [BitConverter]::ToUInt32($st,8), [BitConverter]::ToInt32($st,12) } else { $line = (Get-Date -Format s) + ' status ERR ' + [PB]::Err() }
      $t = [PB]::Info(2, 4)
      if ($t) { $line += ' ' + [Math]::Round([BitConverter]::ToUInt32($t,0) / 10.0 - 273.15, 1) } else { $line += ' tempERR' + [PB]::Err() }
      W $line
      Start-Sleep 60
    }
  }
} catch { W ('EXC: ' + $_) }
