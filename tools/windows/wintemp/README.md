# wintemp - CPU temperature in Windows (read only)

Reads the pipapep (3.0.0.26+) registry values and prints degC per TSENS0 sensor every N seconds. No WMI, no writes.

Source: `HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0002\0\Device Parameters`
- `Pep_Ts0Raw` (REG_BINARY, 16 x DWORD): raw Sn_STATUS of TSENS0. Bits 11:0 = degC*10 signed, bit 21 = valid. Sensors: 0 aoss, 1-5 silver (cpu0-3, cl0), 6-9 and 11-13 gold, 10 and 14 prime, 15 gpu-top. "cpu max" = max of sensors 1..14.
- `Pep_TsDom` (3 x DWORD): max per domain silver/gold/prime, degC*10.
Only present when PepMode has R2 (thermal sampling) on. Values are refreshed by the driver, not by this tool; if the numbers never change, the driver publishes rarely (check Pep_Build and whether Pep_Tlast changes).

Run (cmd or PowerShell, any user that can read HKLM):
    temp.cmd
    temp.cmd -Interval 10 -Count 60 -Log C:\pipa\temp.log
    temp.ps1 -FromFile sample.json   (offline test; json with hex bytes "xx,xx,...")

Linux test: `python3 test-stub.py` (no pwsh on the host: the ps1 itself is NOT executed there; only the decode spec and hygiene are checked). First real run is the first Windows boot after copying; copy only, no install.
Key path (Enum\ACPI\PIPA0002\0\Device Parameters): confirmed against the pipapep source (written only when PepMode has R2). If the key is elsewhere, override it with `-Key`.
