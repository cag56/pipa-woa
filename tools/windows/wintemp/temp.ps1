# temp.ps1 - CPU temperature from pipapep TSENS values in the registry. READ ONLY. No WMI.
# Usage: powershell -ExecutionPolicy Bypass -File temp.ps1 [-Interval 5] [-Count 0] [-Log C:\temp.log] [-FromFile test.json]
param(
  [int]$Interval = 5,
  [int]$Count = 0,
  [string]$Log = "",
  [string]$FromFile = "",
  [string]$Key = "HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0002\0\Device Parameters"
)
$names = @("aoss","cpu0","cpu1","cpu2","cpu3","cl0","g0","g1","g2","g3","prime0","g4","g5","g6","prime1","gpu")
$dom   = @("silver","gold","prime")

function Get-Vals {
  if ($FromFile -ne "") {
    $j = Get-Content -Raw -Path $FromFile | ConvertFrom-Json
    $o = @{}
    foreach ($p in $j.PSObject.Properties) {
      if ($p.Value -is [string]) { $o[$p.Name] = [byte[]]($p.Value -split "," | ForEach-Object { [Convert]::ToByte($_.Trim(), 16) }) }
      else { $o[$p.Name] = [int]$p.Value }
    }
    return $o
  }
  $r = Get-ItemProperty -Path $Key -ErrorAction SilentlyContinue
  if ($null -eq $r) { return $null }
  $o = @{}
  foreach ($n in @("Pep_Ts0Raw","Pep_TsDom","Pep_Tlast","Pep_TmaxDC","Pep_TsBad","TsCap_T","Pep_Build")) {
    if ($null -ne $r.$n) { $o[$n] = $r.$n }
  }
  return $o
}

# TSENS v2 status: bits 11:0 = degC*10 signed, bit 21 = valid
function Decode-Raw([uint32]$raw) {
  if (($raw -band 0x200000) -eq 0) { return $null }
  $t = [int]($raw -band 0xFFF)
  if (($t -band 0x800) -ne 0) { $t = $t - 4096 }
  if ($t -lt -200 -or $t -gt 1250) { return $null }
  return $t / 10.0
}
function Fmt-Raw($v, $k) {
  if ($null -eq $v -or $null -eq $v[$k]) { return "--" }
  $x = $v[$k]
  if ($x -is [byte[]]) { return (($x | ForEach-Object { "{0:x2}" -f $_ }) -join "") }
  return [string]$x
}
function Fmt($v) { if ($null -eq $v) { return "  --" } else { return ("{0,5:N1}" -f $v) } }

$i = 0
while ($true) {
  $v = Get-Vals
  $stamp = Get-Date -Format "HH:mm:ss"
  if ($null -eq $v -or $null -eq $v["Pep_Ts0Raw"]) {
    $line = "$stamp no Pep_Ts0Raw (driver mode without R2 or key missing)"
  } else {
    $b = [byte[]]$v["Pep_Ts0Raw"]
    $parts = @()
    $max = $null
    for ($n = 0; $n -lt 16 -and ($n * 4 + 3) -lt $b.Length; $n++) {
      $t = Decode-Raw ([BitConverter]::ToUInt32($b, $n * 4))
      $parts += ("{0}={1}" -f $names[$n], (Fmt $t).Trim())
      if ($null -ne $t -and $n -ge 1 -and $n -le 14) { if ($null -eq $max -or $t -gt $max) { $max = $t } }
    }
    $line = "$stamp cpu max " + (Fmt $max).Trim() + " C | " + ($parts -join " ")
    if ($null -ne $v["Pep_TsDom"]) {
      $d = [byte[]]$v["Pep_TsDom"]
      $dp = @()
      for ($n = 0; $n -lt 3 -and ($n * 4 + 3) -lt $d.Length; $n++) {
        $x = [BitConverter]::ToInt32($d, $n * 4)
        if ($x -gt -1000 -and $x -lt 2000) { $dp += ("{0}={1}" -f $dom[$n], ($x / 10.0)) } else { $dp += ("{0}=--" -f $dom[$n]) }
      }
      $line += " | dom " + ($dp -join " ")
    }
  }
  $sum = "$stamp raw Pep_Tlast=" + (Fmt-Raw $v "Pep_Tlast") + " Pep_TmaxDC=" + (Fmt-Raw $v "Pep_TmaxDC") + " Pep_TsBad=" + (Fmt-Raw $v "Pep_TsBad") + " TsCap_T=" + (Fmt-Raw $v "TsCap_T") + " Pep_Build=" + (Fmt-Raw $v "Pep_Build")
  Write-Host $line
  Write-Host $sum
  if ($Log -ne "") { Add-Content -Path $Log -Value $line; Add-Content -Path $Log -Value $sum }
  $i++
  if ($Count -gt 0 -and $i -ge $Count) { break }
  Start-Sleep -Seconds $Interval
}
