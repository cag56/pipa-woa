# pciestatus.ps1 - READ-ONLY reader/decoder of the UEFI variable PipaPcieStatus for pipa (Windows 11 ARM64, PowerShell 5.1, admin/SYSTEM).
# Written by PipaPcieDxe (UEFI-D3, r3) at ReadyToBoot, updated before and after every step S0..S11.
# Variable: name PipaPcieStatus, GUID {7c3a9e52-1d4b-4f6a-8e21-5b9c0d73a416}, attrs BS|RT (volatile), packed struct, 768 bytes, little endian.
# Only exists in the same boot as the D3 image that wrote it (boot-through images D3d / D3dsmmu). HALT images never reach Windows.
# Decoder mirrors tools/pciestatus.py (branch uefi-d3); all large hex constants (top bit set) live in the C# part only.
# Win32 API only (GetFirmwareEnvironmentVariableExW), no management-instrumentation queries. Never writes any firmware variable.
# Output: screen + C:\pipa\out\pcie-<yyyyMMdd-HHmmss>.txt (flat) + same name .bin (raw bytes for pciestatus.py).
# Usage:  powershell -NoProfile -ExecutionPolicy Bypass -File C:\pipa\pciestatus.ps1
# ASCII only.
param(
  [string]$OutDir = 'C:\pipa\out'
)
$ErrorActionPreference = 'Continue'
try { New-Item -ItemType Directory -Force -Path $OutDir | Out-Null } catch { }
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$log = Join-Path $OutDir ("pcie-$stamp.txt")
$binf = Join-Path $OutDir ("pcie-$stamp.bin")

function W([string]$s) {
  Write-Host $s
  try { Add-Content -Path $log -Value $s -Encoding ASCII } catch { }
}

$cs = @'
using System; using System.Runtime.InteropServices; using System.Text; using System.Collections.Generic;
public static class PipaPcie {
  [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
  static extern uint GetFirmwareEnvironmentVariableExW(string name, string guid, byte[] buf, uint size, out uint attrs);
  [DllImport("advapi32.dll", SetLastError=true)] static extern bool OpenProcessToken(IntPtr h, uint acc, out IntPtr tok);
  [DllImport("advapi32.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool LookupPrivilegeValueW(string sys, string name, out long luid);
  [StructLayout(LayoutKind.Sequential, Pack=4)] struct TP { public uint Count; public long Luid; public uint Attr; }
  [DllImport("advapi32.dll", SetLastError=true)] static extern bool AdjustTokenPrivileges(IntPtr tok, bool dis, ref TP n, uint len, IntPtr p, IntPtr r);
  [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
  public static int LastErr = 0;
  public static uint LastAttrs = 0;
  public static int EnablePriv(string name) {
    IntPtr t; if (!OpenProcessToken(GetCurrentProcess(), 0x28, out t)) return Marshal.GetLastWin32Error();
    TP tp = new TP(); tp.Count = 1; tp.Attr = 2;
    if (!LookupPrivilegeValueW(null, name, out tp.Luid)) return Marshal.GetLastWin32Error();
    AdjustTokenPrivileges(t, false, ref tp, 0, IntPtr.Zero, IntPtr.Zero); return Marshal.GetLastWin32Error(); }
  // returns the raw bytes, or null (then LastErr holds the Win32 error: 203 = variable absent, 1314 = no privilege)
  public static byte[] Read(string name, string guid) {
    byte[] b = new byte[4096]; uint a = 0; LastErr = 0; LastAttrs = 0;
    uint n = GetFirmwareEnvironmentVariableExW(name, guid, b, (uint)b.Length, out a);
    if (n == 0) { LastErr = Marshal.GetLastWin32Error(); return null; }
    LastAttrs = a; byte[] r = new byte[n]; Array.Copy(b, r, (int)n); return r; }

  // ---------------- decoder (layout = tools/pciestatus.py FMT, 768 bytes) ----------------
  public const int Size = 768;
  static byte[] R; static int P;
  static uint U8() { uint v = R[P]; P += 1; return v; }
  static uint U16() { uint v = BitConverter.ToUInt16(R, P); P += 2; return v; }
  static uint U32() { uint v = BitConverter.ToUInt32(R, P); P += 4; return v; }
  static ulong U64() { ulong v = BitConverter.ToUInt64(R, P); P += 8; return v; }
  static uint[] A8(int n) { uint[] a = new uint[n]; for (int i = 0; i < n; i++) a[i] = U8(); return a; }
  static uint[] A32(int n) { uint[] a = new uint[n]; for (int i = 0; i < n; i++) a[i] = U32(); return a; }
  static string H(uint x) { return x == 0xFFFFFFFFu ? "n/a" : "0x" + x.ToString("x8"); }

  static readonly string[] STEPS = { "S0 map+snapshot", "S1 rails (RPMh)", "S2 TLMM PERST#/CLKREQ#/WAKE#", "S3 GDSC+clocks",
    "S4 BCR+PARF", "S5 QMP PHY", "S6 WLAN_EN", "S7 PERST# off + RC DBI", "S8 LTSSM/link", "S9 iATU bus1 + cfg read + blocker" };
  static string Res(uint r) {
    switch (r) {
      case 0: return "not run"; case 1: return "OK"; case 2: return "disabled (max step)"; case 3: return "skipped (earlier failure)";
      case 4: return "IN PROGRESS (hung or reset here)"; case 0x10: return "no MMIO"; case 0x11: return "TIMEOUT";
      case 0x12: return "no protocol"; case 0x13: return "bad protocol revision"; case 0x14: return "bad cmd-db address";
      case 0x15: return "RPMh error"; case 0x16: return "NO LINK"; case 0x17: return "unexpected ID"; case 0x18: return "iATU error";
      case 0x19: return "clock stuck off"; case 0x1A: return "SMMU bypass quirk (BYPASS reads back as non-bypass, restored)";
      default: return "0x" + r.ToString("x2");
    }
  }
  static readonly string[] FLAGS = { "pcie-off", "pcie-max", "pcie-halt", "pcie-noblk", "log file", "log file too short", "L16A voted",
    "blocker programmed", "blocker bit26 reads 1", "ATU shift mode reads 1", "ATU 4K fallback",
    "GDSC was already on", "mirror probe", "RPMh redundant (req 0)", "halt reboot",
    "pcie-smmu-bypass", "SMMU bypass quirk", "MEM iATU enabled", "pcie-nosmmu", "pcie-blk",
    "SMMU sCR0.EXIDENABLE (S11 refused)", "SMMU SMR outside 0x1C00..0x1C7F (S11 skips it)",
    "SMMU SMR covers priority SID 0x1C00" };
  static readonly string[] SNAP = { "GDSCR", "PCIE_0_BCR", "PCIE_0_PHY_BCR", "AUX_RCG_CMD", "AUX_RCG_CFG", "REFGEN_RCG_CMD",
    "REFGEN_RCG_CFG", "BRANCH_VOTE_1", "slv_axi", "mstr_axi", "cfg_ahb", "aux", "pipe", "slv_q2a",
    "aggre_noc_tbu", "ddrss_sf_tbu", "phy_aux", "wifi_clkref", "phy_refgen",
    "gpio20 cfg", "gpio21 cfg", "gpio79 cfg", "gpio80 cfg", "gpio81 cfg",
    "gpio20 io", "gpio21 io", "gpio79 io", "gpio80 io", "gpio81 io" };
  static readonly string[] RESN = { "ldoa5", "ldoa9", "smpa4", "smpa5", "smpa6", "smpc8", "ldoa16" };
  static string Gcd(uint t) { switch (t) { case 0: return "NonExistent"; case 1: return "Reserved"; case 2: return "SystemMemory"; case 3: return "MMIO"; case 0xFF: return "?"; default: return t.ToString(); } }
  static string GcdAct(uint a) { switch (a) { case 0: return "as is"; case 1: return "added+UC"; case 2: return "UC set"; case 0xFF: return "FAILED"; default: return a.ToString(); } }
  static readonly string[] LTSSM = { "DETECT_QUIET", "DETECT_ACT", "POLL_ACTIVE", "POLL_COMPLIANCE", "POLL_CONFIG", "PRE_DETECT_QUIET",
    "DETECT_WAIT", "CFG_LINKWD_START", "CFG_LINKWD_ACEPT", "CFG_LANENUM_WAI", "CFG_LANENUM_ACEPT", "CFG_COMPLETE", "CFG_IDLE",
    "RCVRY_LOCK", "RCVRY_SPEED", "RCVRY_RCVRCFG", "RCVRY_IDLE", "L0", "L0S", "L123_SEND_EIDLE", "L1_IDLE", "L2_IDLE", "L2_WAKE",
    "DISABLED_ENTRY", "DISABLED_IDLE", "DISABLED", "LPBK_ENTRY", "LPBK_ACTIVE", "LPBK_EXIT", "LPBK_EXIT_TIMEOUT",
    "HOT_RESET_ENTRY", "HOT_RESET", "RCVRY_EQ0", "RCVRY_EQ1", "RCVRY_EQ2", "RCVRY_EQ3" };

  public static string[] Decode(byte[] raw) {
    List<string> o = new List<string>();
    if (raw == null || raw.Length < Size) { o.Add("short record: " + (raw == null ? 0 : raw.Length) + " < " + Size); return o.ToArray(); }
    R = raw; P = 0;
    uint magic = U32(), version = U16(), size = U16(), run = U32(), buildMax = U32(), max = U32(), flags = U32(), cur = U32();
    uint[] result = A8(10), gcdB = A8(4), gcdA = A8(4); uint wlanPerst = U16();
    uint[] stepUs = A32(10), pre = A32(29), clk = A32(29), fin = A32(29), cmddb = A32(7);
    ulong stIssue = U64(), stChurn = U64(); uint reqId = U32(), ncmds = U32();
    uint gdscPoll = U32(), clkStuck = U32(); uint[] parf = A32(10);
    uint phyS1 = U32(), phyPoll = U32(), phyPwrdn = U32(), phyStart = U32();
    uint perstMs = U32(), rpId = U32(), rpClass = U32(), rpBus = U32(), cap = U32(), lnkcap = U32(), dwcVer = U32(), dwcType = U32();
    uint linkMs = U32(), lnkctlsta = U32(), debug0 = U32(), debug1 = U32(), parfLtssm = U32();
    uint atu1 = U32(), atu2 = U32(), atuLim = U32();
    uint[] ep = A32(4), blk = A32(4); uint rpIdBlk = U32(), epIdBlk = U32(); uint[] probe = A32(2);
    uint[] result2 = A8(2); uint smmuPrio = U8(), smmuGuard = U8(); uint[] msi = A32(3), atuMem = A32(3);
    uint scr0 = U32(), id0 = U32(), nsmr = U32();
    uint[] match = A32(4), smr = A32(4), s2cr = A32(4), s2crAfter = A32(4);
    if (P != Size) { o.Add("internal: parsed " + P + " bytes, expected " + Size); return o.ToArray(); }

    if (magic != 0x49435050u) { o.Add("bad magic 0x" + magic.ToString("x8") + " (not written by PipaPcieDxe?)"); return o.ToArray(); }
    string curS = cur == 0xFEu ? "entry only (ReadyToBoot never ran)" : (cur == 0xFFu ? "finished" : "S" + cur);
    o.Add(String.Format("PipaPcieStatus v{0} size {1} run #{2}  build max S{3}, effective max S{4}, state: {5}", version, size, run, buildMax, max, curS));
    string[] names = (string[])FLAGS.Clone();
    if (version >= 3) { names[0] = "-"; names[1] = "-"; names[2] = "HALT build"; names[3] = "-"; names[4] = "console (ConOut) present";
      names[5] = "-"; names[14] = "halted (summary on screen)"; names[15] = "SMMU_BYPASS build"; names[18] = "-"; names[19] = "-"; }
    List<string> fl = new List<string>();
    for (int i = 0; i < names.Length; i++) if (((flags >> i) & 1u) != 0) fl.Add(names[i]);
    o.Add("flags 0x" + flags.ToString("x") + ": " + (fl.Count == 0 ? "-" : String.Join(", ", fl.ToArray())));
    for (int i = 0; i < 10; i++) o.Add(String.Format("  {0,-36} {1,-34} {2,8} us", STEPS[i], Res(result[i]), stepUs[i]));
    string[] gn = { "GCC", "PCIe ctl", "PCIe space", "TLMM N" }; List<string> g = new List<string>();
    for (int i = 0; i < 4; i++) g.Add(gn[i] + " " + Gcd(gcdB[i]) + "/" + GcdAct(gcdA[i]));
    o.Add("GCD: " + String.Join(", ", g.ToArray()));
    o.Add("snapshot            pre         after S3    final");
    for (int i = 0; i < 29; i++) {
      string line = String.Format("  {0,-16} {1}  {2}  {3}", SNAP[i], H(pre[i]), H(clk[i]), H(fin[i]));
      if (i == 0) line += "   (bit31 PWR_ON, bit0 SW_COLLAPSE)"; else if (i >= 8 && i <= 18) line += "   (bit31 CLK_OFF)";
      o.Add(line);
    }
    List<string> c = new List<string>(); for (int i = 0; i < 7; i++) c.Add(RESN[i] + "=" + (cmddb[i] != 0 ? H(cmddb[i]) : "0"));
    o.Add("cmd-db: " + String.Join(", ", c.ToArray()));
    o.Add(String.Format("RPMh: {0} cmds, issue 0x{1:x}, req {2}, churn 0x{3:x}", ncmds, stIssue, reqId, stChurn));
    o.Add(String.Format("GDSC poll {0} us, clocks stuck mask 0x{1:x}", gdscPoll, clkStuck));
    List<string> pf = new List<string>(); for (int i = 0; i < 10; i++) pf.Add(H(parf[i]));
    o.Add("PARF: " + String.Join(" ", pf.ToArray()) + "  (SYS PM PHY MHI AXI LTSSM DBI ATU SLV_HI DEVTYPE)");
    o.Add(String.Format("PHY: PCS_STATUS1 {0} (bit6 PHYSTATUS must be 0), poll {1} us, PWRDN {2}, START {3}", H(phyS1), phyPoll, H(phyPwrdn), H(phyStart)));
    if (version >= 2) o.Add(String.Format("timing: WLAN_EN high -> PERST# deassert {0} ms (Linux: 60 pwup + 100 T_PVPERL = >= 160)", wlanPerst));
    o.Add(String.Format("RC: PERST# {0} ms, ID {1}, class/rev {2}, bus {3}, PCIe cap @0x{4:x}, LNKCAP {5}, DWC ver {6} type {7}",
      perstMs, H(rpId), H(rpClass), H(rpBus), cap, H(lnkcap), H(dwcVer), H(dwcType)));
    uint sta = lnkctlsta != 0xFFFFFFFFu ? lnkctlsta >> 16 : 0u; uint lt = debug0 & 0x3Fu;
    string ltn = lt < LTSSM.Length ? LTSSM[lt] : "0x" + lt.ToString("x");
    o.Add(String.Format("link: {0} ms, LNKSTA 0x{1:x4} (Gen{2} x{3}, DLLLA {4}), LTSSM {5}, DEBUG1 {6}, PARF_LTSSM {7}",
      linkMs, sta, sta & 0xFu, (sta >> 4) & 0x3Fu, (sta >> 13) & 1u, ltn, H(debug1), H(parfLtssm)));
    o.Add(String.Format("iATU0: CTRL1 {0} CTRL2 {1} LIMIT {2}", H(atu1), H(atu2), H(atuLim)));
    o.Add(String.Format("bus1 dev0: ID {0} {1}, class/rev {2}, hdr {3}, BAR0 {4}", H(ep[0]), ep[0] == 0x110117CBu ? "<- QCA6390 17cb:1101 OK" : "",
      H(ep[1]), H(ep[2]), H(ep[3])));
    o.Add(String.Format("blocker readback: SYS_CTRL {0} ECAM_BASE {1} RD {2}..{3}; RP after {4}, EP after {5}",
      H(blk[0]), H(blk[1]), H(blk[2]), H(blk[3]), H(rpIdBlk), H(epIdBlk)));
    o.Add(String.Format("mirror probe: bus0 dev1 {0}, bus1 dev1 {1}", H(probe[0]), H(probe[1])));
    o.Add(String.Format("iMSI-RX (read only, must stay unused): ADDR_LO {0} ADDR_HI {1} INTR0_ENABLE {2}", H(msi[0]), H(msi[1]), H(msi[2])));
    o.Add(String.Format("iATU1 MEM 0x60300000+0x3D00000: CTRL1 {0} CTRL2 {1} LIMIT {2}", H(atuMem[0]), H(atuMem[1]), H(atuMem[2])));
    string[] n2 = { "S10 SMMU read", "S11 SMMU bypass" };
    for (int i = 0; i < 2; i++) o.Add(String.Format("  {0,-36} {1}", n2[i], Res(result2[i])));
    o.Add(String.Format("SMMU sCR0 {0} (CLIENTPD {1}, USFCFG {2}), ID0 {3}, NUMSMRG {4}", H(scr0), scr0 & 1u, (scr0 >> 10) & 1u, H(id0), nsmr));
    string[] typ = { "TRANS", "BYPASS", "FAULT", "?" };
    bool any = false;
    for (int k = 0; k < 4; k++) {
      uint m = match[k]; if (m == 0) continue; any = true;
      string tag = "";
      if (version >= 2) tag = " [" + ((((smmuGuard >> k) & 1u) != 0) ? "guard OK" : "WIDE: S11 skips") + (smmuPrio == (0x80u | (uint)k) ? ", PRIORITY 0x1C00" : "") + "]";
      o.Add(String.Format("  SMR[{0}] {1} id 0x{2:x4} mask 0x{3:x4} -> S2CR {4} {5} cb {6}; after S11 {7}{8}",
        m & 0xFFu, H(smr[k]), smr[k] & 0xFFFFu, (smr[k] >> 16) & 0x7FFFu, H(s2cr[k]), typ[(s2cr[k] >> 16) & 3u], s2cr[k] & 0xFFu, H(s2crAfter[k]), tag));
    }
    if (version >= 2) o.Add("  priority SID 0x1C00 (no config_sid_1_9_0: endpoint DMA is emitted as 0x1C00): " +
      (smmuPrio != 0 ? "SMR[" + (match[smmuPrio & 3u] & 0xFFu) + "]" : "no SMR"));
    if (!any) o.Add("  no SMR matches SID 0x1C00/0x1C01 (unmatched streams follow sCR0.USFCFG: 0 bypass, 1 fault)");
    return o.ToArray();
  }
}
'@

W ("pciestatus.ps1  " + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + "  host " + $env:COMPUTERNAME)
W 'READ-ONLY: GetFirmwareEnvironmentVariableExW only. Variable PipaPcieStatus {7c3a9e52-1d4b-4f6a-8e21-5b9c0d73a416}'

try {
  if (-not ('PipaPcie' -as [type])) { Add-Type -TypeDefinition $cs -ErrorAction Stop }
} catch {
  W ("FAIL: Add-Type: " + $_.Exception.Message)
  exit 1
}
W ("SeSystemEnvironmentPrivilege enable -> lastErr " + [PipaPcie]::EnablePriv('SeSystemEnvironmentPrivilege') + " (0 = ok, 1300 = not all assigned)")

$raw = [PipaPcie]::Read('PipaPcieStatus', '{7c3a9e52-1d4b-4f6a-8e21-5b9c0d73a416}')
if ($raw -eq $null) {
  $e = [PipaPcie]::LastErr
  if ($e -eq 203) {
    W 'PipaPcieStatus not present: this boot did not run a D3 image (or it was a HALT image, which never boots Windows)'
    W ("(Win32 error 203 = ERROR_ENVVAR_NOT_FOUND; log: $log)")
    exit 0
  }
  W ("PipaPcieStatus read FAILED: Win32 error $e (1314 = no SeSystemEnvironmentPrivilege, 1 = not a UEFI boot, 122 = buffer too small)")
  exit 1
}

$n = $raw.Length
W ("PipaPcieStatus present: len=$n attrs=0x" + ('{0:x}' -f [PipaPcie]::LastAttrs) + " (6 = BS|RT; 7 would mean NON_VOLATILE - not expected)")
try { [System.IO.File]::WriteAllBytes($binf, $raw); W ("raw bytes saved: $binf  (Linux: python3 -I pciestatus.py <file>.bin)") } catch { W ("raw save failed: " + $_.Exception.Message) }

W ''
W '===== raw hex dump ====='
for ($o = 0; $o -lt $n; $o += 16) {
  $m = [Math]::Min(16, $n - $o)
  $hex = (($raw[$o..($o + $m - 1)] | ForEach-Object { '{0:x2}' -f $_ }) -join ' ')
  W (('{0:x4}: ' -f $o) + $hex)
}
W ('single line (for: python3 -I pciestatus.py --hex "..."):')
W (($raw | ForEach-Object { '{0:x2}' -f $_ }) -join ' ')

W ''
W '===== decoded ====='
foreach ($line in [PipaPcie]::Decode($raw)) { W $line }
W ''
W ("log: $log")
exit 0
