# Charging under Windows: why it is stuck at USB3 900 mA

> **Update 2026-12-28.** The plan on this page was carried out. `pipachg` 1.0.0.6 has been in use since 2026-12-05: input limit
> 2.8 A at 5 V, 9.8 W measured into the battery. Results: [boot-reports/a3.md](../boot-reports/a3.md). The text below is the
> state before the first write.

Status (2026-12-04): cause proven by a read-only register snapshot (A0) and static disassembly (A1). The fix (A3, ~2 A at 5 V) is planned and reviewed; **nothing has been written to the PMIC**.

## Summary

- Under Windows pipa charges at about 1.5-2.2 W into the battery. The input is ~5 V x 0.9 A; the rest is eaten by the running system.
- The 0.9 A ceiling is not the charger, the cable or a missing USB-PD contract. The Qualcomm battery manager `qcbattmngr8250` puts the PM8150B charger (SMB5 block) into the software **USB3 900 mA** input-current mode as a constant, because no Type-C/UCM layer ever tells it the source can do more.
- The same tablet on the same port under Linux draws ~3 A into the battery (~11.7 W) at 5 V without PD, so PD is not required: the charger only needs to be switched to "high current" input mode with an input current limit (ICL) set.
- Plan A3: a small upper filter on the PMIC extension device that rewrites two existing `qcbattmngr` requests to select HC mode with ICL <= 2000 mA, at 5 V only, float voltage left at 4320 mV (ceiling 4350 mV), with temperature and source gates and a watchdog. Estimated chance of >= 5 W into the battery: 60-70 % (judgement).

## Background: who controls charging on Windows/SM8250

- On SM8250 charging is driven directly by the application processor over SPMI (SMB5 in PM8150B; the PD PHY is in PM8150B too, at 0x1700). The ADSP is not involved; `pmic_glink`/battmgr exists only on SM8350 and later. Verified on Linux of this tablet: the charger is `pm8150b-charger` on SPMI SID 2, no `battmgr`/`ucsi` modules, ADSP comes up after the charger and serves audio only.
- Windows driver roles (from the stock driver package and disassembly):

| Driver | ACPI device | Role |
|---|---|---|
| `qcbattmngr8250` | PMBT | policy (JEITA, float, FCC, ICL); sends 0x801Bxxxx requests |
| `qcpmicext8250` | PEXT `QCOM25CE` | the only driver that decodes 0x801B/0x802A requests and performs the PM8150B writes |
| `qcpmictcc8250` | PTCC | Type-C in the PMIC; also sends 0x801B and 0x802A requests |
| `qcpmic8250` | `\\.\QCOMPMIC` | raw access: read IOCTL 0x80110FAC, write IOCTL 0x802B0FA0 |
| `qcusbctcpm8250` | UCP0 | UCM-TCPM (PD). **Disabled on purpose** (Start=4): with it enabled the OTG hub fails with Code 43 |
| `qcbattminiclass8250` | PMBM | battery reporting only (and the WMI 0x7E trap, see [pep.md](./pep.md)) |

- Encoding bug in `qcpmicext`: register byte = `(UINT8)(value x 1000)` = value x 232 mod 256. "ICL 900" becomes 0x1370 = 0xA0, "FCC 2100" becomes 0x1061 = 0x20 (1600 mA). The UsbNabu author found the same bug independently and works around it by sending a pre-image: only codes that are multiples of 8 are reachable this way (ICL code 0x28 = 2000 mA needs value 9; float 0x48 = 4320 mV needs 29 or 4349).

## Evidence: A0 read-only snapshot (2026-12-04, D2-a boot)

Method: `\\.\QCOMPMIC` read IOCTL 0x80110FAC only (the write IOCTL is forbidden in our payloads), 47 registers, 36 samples per state, three cable states: 1 = no cable, 2 = no cable again (repeatability control: all 14 configuration registers identical to state 1), 3 = Xiaomi charger connected. Return code 0 throughout, no alarm, PMIC revision check OK. Register names and bit meanings are from the Xiaomi SM8250 kernel `smb5-reg.h`/`smb5-lib.c`.

| Address | State 1 (=2) | State 3 | Meaning |
|---|---|---|---|
| 0x1342 CMD_ICL_OVERRIDE | 01 | 01 | software ICL override on |
| 0x1366 USBIN_ICL_OPTIONS | 06 | 06 | HC=0, USB51=1, USB3P0=1 -> **USB3 900 mA mode** |
| 0x1370 USBIN_CURRENT_LIMIT_CFG | A0 | A0 | 8000 mA = `(UINT8)(900 x 232)`; ignored in USB mode |
| 0x1365 USBIN_LOAD_CFG | B5 | B5 | ICL_OVERRIDE_AFTER_APSD=1: detection result does not change ICL |
| 0x1106 ICL_MAX_STATUS | 00 | **12** | 900 mA hardware input ceiling |
| 0x1107 ICL_STATUS | 00 | **12** | 900 mA |
| 0x1108 AICL_ICL_STATUS | 00 | **12** | AICL settled at the ceiling, did **not** cut |
| 0x110A AICL_STATUS | 00 | 41 | AICL_DONE, SOFT_ILIMIT: input is at its limit |
| 0x110B POWER_PATH | 02/22 | 95 | USBIN in use, valid source, not suspended |
| 0x1307 APSD_STATUS | 00 | 01 | detection done, not a QC charger |
| 0x1308 APSD_RESULT | 00 | **08** | **DCP** (not QC2/QC3) |
| 0x1309 QC_CHANGE_STATUS | 00 | 01 | 5 V input |
| 0x1310 USBIN_INT_RT | 26 | 10 | plug-in; no OV/UV/collapse |
| 0x1506 TYPE_C_SNK_STATUS | 00 | **02** | **Rp 3.0 A** advertised by the source |
| 0x150B TYPE_C_MISC | 00 | 39 | CC attached, debounce done |
| 0x1362 USBIN_OPTIONS_1 | 18 | 18 | **HVDCP disabled**, BC1.2 detection on |
| 0x1360 ADAPTER_ALLOW | 08 | 08 | 5-9 V allowed |
| 0x1380 AICL_OPTIONS | D4 | D4 | AICL on, periodic rerun, suspend on collapse |
| 0x1006 CHG_STATUS_1 | 47 | 03 | charging disabled / full-on charging |
| 0x1061 FCC | 20 | 20 | 1600 mA |
| 0x1070 FV | 48 | 48 | **4320 mV** float |
| Fuel gauge Ibat / Vbat / Tbat | -626 mA / 3950 mV / 31-32 C | **+366 mA** / 3996 mV / 31 C | ~1.46 W into the battery |

Balance (judgement): system ~2.47 W (states 1/2) + 1.46 W into the battery ~ 3.9 W ~ 5 V x 0.9 A x 0.87 conversion efficiency.

Earlier, cruder measurements (2026-12-01): 1751-2203 mW into the battery; an early note that blamed a "500 mA limit" was wrong (0.5 A was battery current, not input current).

## Evidence: A1 static disassembly

- `qcbattmngr8250` sends a combined charge-parameter request (0x801B0FA0: FCC, float, ICL, DC ICL) and an ICL-mode request (0x801B0FD0) **only when a value changes**, i.e. effectively once at start. ICL mode comes from a constant path when its registry value `ListentoBattC=0`.
- `qcpmicext8250` touches exactly {0x1061, 0x1070, 0x1370, 0x118C, 0x1342, 0x1366} in those two requests.
- All ten 0x802A codes sent by `qcpmictcc8250` were decoded: they write only Type-C/OTG configuration {0x1153, 0x1544, 0x1546, 0x1550, 0x1552, 0x155E, 0x1560, 0x1562}; none of them touch ICL, ICL mode, HVDCP or adapter-voltage registers. HVDCP/9 V therefore cannot be enabled by anyone in the current Windows stack.

## What we plan (A3), nothing executed yet

- **Mechanism:** upper filter `pipachg` on the PEXT device instance (not the class: PEXT is in the System class and a class filter would hit every system device). It rewrites only fields of the two existing `qcbattmngr` requests; it does **not** use the raw write IOCTL and does not write any new address.
  1. Charge-parameter request: ICL field -> pre-image 9 (0x1370 = 0x28 = 2000 mA). FCC and float pass through unchanged (0x1061 = 0x20, 0x1070 = 0x48 = 4320 mV; a compile-time assertion keeps float <= 4350 mV).
  2. Read back 0x1370 through the read IOCTL; require 0 < value <= 0x28.
  3. ICL-mode request from `qcbattmngr` only: set HC (0x1366 bits 1:0 = 11b) if all gates pass. Requests from PTCC pass untouched.
  - Order up: ICL, readback, mode. Order down: mode back to USB 900, then ICL.
- **Gates (all by read IOCTL before raising):** cable plugged and CC attached; source is Rp 3.0 A and APSD says DCP; no 9 V path (HVDCP disabled, no QC bits, 5 V status); battery temperature from the Battery class IOCTL (not WMI) in 10-40 C; no PD (UCP0 stays disabled).
- **Watchdog:** while HC is on, a <= 1 s timer re-reads 0x1366, 0x1370, 0x1107, 0x1070, 0x1310 and temperature. Any violation (ICL above 0x28, float not 0x48, cable gone, temperature > 40 C or missing > 60 s, read error) -> drop to USB 900 mA; if that does not stick after two tries, suspend USB input; latch "tripped" until reboot.
- **Rollback:** registry `Enabled=0` (drops to USB 900 first, then pass-through); a boot counter makes the filter passive after 3 unfinished boots; offline removal of the `UpperFilters` value from Linux (tested on a copy of the SYSTEM hive only).
- **Measurement and success criterion:** the same snapshot tool for 30 minutes with the same charger: expect 0x1366 = 07, 0x1370 = 28, ICL status 0x28, Ibat >= +1000 mA; success = >= 5 W into the battery or ICL status = 2000 mA. Stop conditions: Vbat > 4350 mV, Tbat > 45 C, float not 4320 mV, ICL above 0x28, any QC bit.
- **Later stage B** (PD 9 V / 2 A = 18 W via UCM on PTCC+UCP0) was reviewed **NO-GO** for now: it re-enables UCP0 and USB role switching, which breaks the USB modem and hub.

## What failed / what we do not take

- **UsbNabu (GPL-2.0, Xiaomi Pad 5 "nabu")** is almost the same platform (same PMIC interface, IOCTLs and register bases; HIDs differ: 05xx vs 25xx, so it would not even bind). Its nabu tables write float 4.45 V and FCC up to 5.9 A directly through the raw write IOCTL; our rule is float <= 4.35 V and no direct writes, so only the approach is reused, no code.
- The 2:1 charge pump (bq2597x) is absent from our DSDT and is not attempted; the OEM 33 W mode is out of reach without it.
- There is no Windows counterpart of the Linux-side charge guard; the only hard ceiling under Windows is the 4320 mV float, which A3 never changes (accepted risk).

## Open questions

- Does `qcbattmngr` resend its requests when a cable is plugged in later? A0 only shows the input-suspend command toggling without a cable. Until proven, the A3 boot starts with the charger already connected and allows one raise per boot.
- HC mode flavour (no-CC as stock vs hardware-auto as UsbNabu) to be confirmed via 0x1107 on the first A3 boot.
- Meaning of 0x150B bit 4 (VBUS_ERROR, set while charging) and 0x1362 bit 4; neither affected charging in A0.
- Fuel-gauge calibration: capacity shows design value and 0 cycles under Windows.

Related: [pep.md](./pep.md), [bt-cold-boot-race.md](./bt-cold-boot-race.md).
