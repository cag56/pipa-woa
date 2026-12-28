# Status log

Dated chronology of the Windows 11 ARM64 port to the Xiaomi Pad 6 (`pipa`, SM8250-AC), oldest first, up to 2026-12-28. For
a short version read the [journey](JOURNEY.md).

Markers used below:

- **[hw]** observed on the tablet: a log, a register dump, or a screen reading.
- **[maintainer]** reported by the maintainer from the device; no machine log behind it.
- **[build]** code written and built (usually CI green); not run on hardware unless stated.
- **[analysis]** reading, disassembly or log analysis; no new hardware event.

Where an older claim was later withdrawn by the independent review of 2026-12-02, the withdrawn form is not repeated here.

---

## 2026-11-07

- **[build]** First KMDF skeleton of the NT36532 touch driver and a GitHub Actions workflow with the WDK (SPB headers, Inf2Cat for `10_CO_ARM64`). Every driver since then is built in CI; nothing is built on the tablet.

## 2026-11-08

- **[hw]** Touch bring-up, `pipaprobe` v3 to v17: QUP wrap0 / SE4 clock votes, SPI4 pins GPIO 8 to 11 muxed to QUP4, GENI SPI in FIFO mode, NT36532 chip ID read back, memory map of the controller (trim at 0x1FB104, firmware info, PID) read only.
- **[hw]** Firmware load into the controller SRAM streamed through the GENI TX FIFO, made idempotent; touch polling.
- **[hw]** Input path moved from VHF to a proper HID miniport (hidclass + mshidkmdf).

## 2026-11-09

- **[hw]** `pipaprobe` v18 to v26: always reflash at start (the chip may be left in deep sleep by Linux); v21 drops power policy ownership, which removed the bugchecks 0x10D and 0xD; v22 adds a chip health watchdog; v24 reads the full 80-byte report on the interrupt edge as Linux does; v25 latches the rising edge in the TLMM status register so no frame is missed; v26 reports lifted contacts with tip=0, which fixed tap and double tap. Multi-touch works.

## 2026-11-10 to 2026-11-12

- **[hw]** `pipapep` v2: a minimal platform extension plug-in (PEP) for the Type-C node.
- **[hw]** USB host: `pipaxhci` (OTG), `pipausb` / `pipahid` (inbox USB stack IDs), `pipanet` (inbox RNDIS/NCM IDs). OTG hub, USB keyboard and phone USB tethering work.
- **[analysis]** Charging diagnosis: the stock stack programs a wrong float-voltage code.

## 2026-11-13 to 2026-11-28

- The Windows partitions were removed (the exact date, 13 or 16 November, is not settled by the sources) and the project was paused.
- 2026-11-28: work resumed with a new recovery kit.

## 2026-11-29

- **[hw]** Float voltage set through the registry is confirmed in the charger: register 0x1070 = 0x48, that is 4320 mV.
- **[hw]** Internet over phone USB tethering (RNDIS via `pipanet`).
- **[hw]** `pipaprobe` v27 adds a touch watchdog (`WdMode`); two boots without a bugcheck.
- **[hw]** `pipapep` v3 (3.0.0.2 to 3.0.0.13): staged bring-up controlled by mode bits, fail-safe and BSOD-loop guard, persistent diagnostics. EPSS lookup tables match for all three CPU clusters; TSENS reads 39 to 43 °C.

## 2026-11-30

- **[hw]** `pipapep` 3.0.0.14 to 3.0.0.18: boot-start driver with the full processor power management (PPM) performance chain. From 3.0.0.16 CPU frequency scaling works: `PerfImpl=4`, silver 1804, gold 2419, prime 3187 MHz (from project logs; the 2026-12-02 review did not reopen them). Thermal test: Tmax 86.8 °C, no hard trip.
- **[hw]** BSOD 0x1000007E ("trap 8"): a WMI query to the battery (`BatteryFullChargedCapacity`) ends in an access violation in `WMILIB!WmiCompleteRequest` called from a `BATTC` worker. Mitigation: deny QUERY on the battery WMI GUIDs and disable automatic maintenance. No WMI/CIM battery queries are allowed in any payload since then.
- **[hw]** `pipabl` 1.0.0.1 and 1.0.0.2, KTZ8866 backlight over I2C: chip ID 0x21 answers, 0 errors, the level survives a reboot.
- **[hw]** UEFI images A (adds MCFG) and B (adds `PipaRtcInfoDxe`) as binary patches of the community base image; image C = B + `PipaRtcTimeDxe` (`GetTime` from the PM8150 RTC over SPMI, plus RTCInfo, UTC). [maintainer] The clock matched after boot on one or two boots; there is no long test.
- **[analysis]** The stock `qcpep8250` package turned out to be an SC8180X build; reusing the vendor PEP was closed and the decision was to write our own PEP.
- **[hw]** `pipapep` 3.0.0.19 to 3.0.0.21: a UART service for QUP0 SE6 (Bluetooth UART), off by default.
- **[hw]** DSDT v26 (UartSerialBus `RevisionId` 1, required by `qcuart`) gives BSOD 0x124: `qcgpio` touches a non-existent TLMM tile at 0x0FD00000 for a `GpioIo` on pin 21. DSDT v27 removes it and boots cleanly.

## 2026-12-01

- **[hw]** Bluetooth works (~00:25): `SWInBandSleepEnabled=1` plus a device restart makes `qcbtfmuart` create the radio child device. At 115200 baud audio stutters; at 3 Mbaud (~01:20) A2DP headphones play without dropouts.
- **[hw]** `chkdsk /spotfix` repaired cross-linked clusters caused by an offline NTFS write after the BSOD; `chkdsk /scan` then reported no problems.
- **[hw]** `pipapep` 3.0.0.22 r2 becomes the working PEP (`Pep_Build` 0x30016).
- **[hw]** UEFI D1 (MADT with a GIC MSI frame) and D2 (`PipaVregDxe`: RPMh vote for rail L16A). [maintainer] Bluetooth range grows from about 1 m (image C, L16A off) to more than 5 m on D2. L16A survives ExitBootServices.
- **[hw]** PCIe0 bring-up ladder in UEFI (`PipaPcieDxe`, halt images): D3a GDSC, rails and clocks OK; D3b PARF and PHY OK, PHY ready in 801 µs; D3c link Gen2 x1 in L0, root port `17cb:010b`.
- **[hw]** DSDT v28 becomes the active table.
- **[hw]** Session 4: touch had died during sleep; `pipaprobe` v29 revived it from its watchdog while the device was still asleep, with zero dead time after wake. Root cause (strong hypothesis, not proven): the bootloader reset 0x69 was sent to 0x3F0FE (older chips) instead of 0x1FB43E (the Xiaomi NT36532 address).
- **[hw]** Session 5: `pipaprobe` 1.0.0.30 installed; it is the touch build in use.
- **[hw]** Modern Standby enters and resumes. Hardware DRIPS is not reached.
- **[analysis]** Cold-boot Bluetooth race: the UART driver starts before the PEP has the SE6 clocks ready; a restart workaround (`bt-coldfix`) is used. Three cold successes in a row have not been recorded yet.
- **[build]** `pipadod` (display-only driver, KMDOD sample fork), `B19p1` (one-instruction patch of the battery miniclass) and the first pen code: none run.

## 2026-12-02

- **[hw]** Boot U1, image D3f-halt r7: link L0 in 13 ms, Wi-Fi card `17cb:1101` (QCA6390) visible, 32 MSI vectors. **S11 rejected:** writing `0x80011C00` to SMR[86] left it 0, and S2CR[86] went from 0x000200FF (bypass) to 0x00020000 (fault). Everything was rolled back. That attempt changed the index, the mask and the write order at once, so the cause was not isolated.
- **[analysis]** Independent review of the whole project: 40 findings (1 critical, closed; 18 important; 21 minor). Unproven sleep metrics were withdrawn.
- **[build]** UEFI r8 and r9 built, not booted after U1. `pipasmmu` 1.0.0.1 (reads the apps SMMU from Windows). `gpuprobe` 1a and the PEP RPMh draft written; none run.

## 2026-12-03

- **[maintainer]** Wi-Fi boot 1, r11-halt: S0 to S10 OK, hung at S11 on a diagnostic read before any write. Lesson: one change per boot.
- **[maintainer]** Boot 2, r12-halt: **S11 CREATED.** SMR[10] = 0x80001C00 and SMR[11] = 0x80001C01 (exact stream IDs, mask 0), S2CR → translation context bank 4, CB4 SCTLR 0xE0 (M=0). The PCIe BDF→SID table was not initialised by firmware.
- **[maintainer]** Boot 3, win-r12: Windows starts without a bugcheck; the SMMU mapping survives ExitBootServices (read back from Windows).
- **[maintainer]** Boot 4, win-r13: the UEFI writes the BDF→SID table at step S9b (257 writes, two read-backs, 0 mismatches); the table survives Windows start (`bdfread` three times: BDF_OK).
- **[hw]** Boot 5, win-r13 plus the WHQL `qcwlan6800` 1.0.2160 driver: **Wi-Fi works in Windows.** The driver ran 7 min 20 s, connected for 4 min 27 s, Windows gave the card 16 MSI (not INTx), WHEA 0, no bugcheck, no new dumps. Not persistent: r13 must be booted every time.
- **[maintainer]** Power and volume buttons work in Windows.
- **[build]** `pipapep` 3.0.0.25 (command DB and RPMh, read only), 3.0.0.26 (+ TSENS cap) and 3.0.0.27 (direct EPSS): CI green, not installed. `pipaaw` 0.1.0.1 (read-only probe of the four AW88261 amplifiers) and `pipaprobe` pen mode 1.0.0.51 built.
- **[maintainer]** A Xiaomi Smart Pen 2 is available for testing; no keyboard cover.

## 2026-12-04

- **[hw]** **Boot 6, win-r13: 60-minute Wi-Fi stability test PASS (11 of 11 criteria).** Heartbeat 1933 lines with a largest gap of 2.27 s; 127 of 127 HTTP probes succeeded over 1 h 03 min; WHEA 0; no new dumps; driver RUNNING in all checks; clean shutdown with the `qcwlan` service back at Start=4. See [boot-reports/boot6.md](boot-reports/boot6.md).
- **[hw]** **Boot D2-a, image D2: PASS.** PEP 3.0.0.22 values verified, read-only charger snapshot (A0) taken in three cable states, no WHEA or crash events, clean shutdown. See [boot-reports/d2a.md](boot-reports/d2a.md).
- **[analysis]** A0 result: the 900 mA charge ceiling in Windows is the USB3 input current override programmed by `qcbattmngr` (0x1342 = 01, 0x1366 = 06); the adapter is detected as a DCP, HVDCP is off, float 4320 mV, FCC 1600 mA.
- **[analysis]** A PowerShell 5.1 bug in the session helpers: `[Environment]::TickCount64` does not exist in .NET Framework; replaced with `[long][Environment]::TickCount -band 0xFFFFFFFF`.
- **[build]** `pipadsp` 0.1.0.1 and 0.1.0.2 (ADSP/SLPI skeleton; mode 2 is a read-only SCM availability probe) and `pipaprobe` pen mode 1.0.0.52 built; not run.
- **[hw]** **Boot 7, win-r13: Wi-Fi enabled by hand in one step (`wifi-on`), PASS by maintainer decision.** Both gates OK (`BDF_OK`, SMMU CB 4), one attempt, 11 steps in order, Start=3 window 7.9 s, guard RC0, Start back to 4; heartbeat largest gap 2.22 s; network 39 of 40 probes (97.5 %) over 19 min; WHEA 0, no new dumps, clean shutdown (1074/6006). The analyser reported FAIL on duration only (21 min against 30 required) and INCOMPLETE network coverage for the same reason; the run was shortened on purpose because 60 minutes of Wi-Fi had been proven in boot 6. **[maintainer]** BT A2DP headphones worked together with Wi-Fi and video from 18:53 to 19:05. See [boot-reports/boot7.md](boot-reports/boot7.md).
- **[hw]** **Install 25, image D2: PASS.** k1 on `pipapep` 3.0.0.22 PASS, read-only charger snapshot again, then 3.0.0.25 installed by the reviewed script: exit 0, `pnputil` 3010 (reboot needed), proven by the install log; no WHEA / 41 / 1001 / 6008, no new dumps; Wi-Fi service stays disabled (Start=4); clean shutdown. See [boot-reports/install-25.md](boot-reports/install-25.md).
- **[hw]** **Boot D2-b, image D2: PASS.** First start of `pipapep` 3.0.0.25 (build `0x30019`) with all new modes 0; k1 and k2 (after 703 s) PASS, values same as .22, health same as D2-a; **[maintainer]** touch, scrolling and BT headphones OK; no WHEA / 41 / 1001 / 6008, no dumps; Start=4; clean shutdown. Note: the kit's final summary line wrongly printed "next start 22" (a reporting bug in the kit; the install status script confirmed the next start is 3.0.0.25); being fixed before the next boot. See [boot-reports/d2b.md](boot-reports/d2b.md).
- **[hw]** **Boot .27 A, image D2: PASS.** Part 1: second start of `pipapep` 3.0.0.25 (k1 PASS, thermal conditions met), 3.0.0.27 installed: exit 0, `pnputil` 3010. Part 2: first start of 3.0.0.27 (build `0x3001b`); EPSS module and TSENS-cap module present but off (Epss_Mode 0 / Why 1, TsCap_Mode 0 / Why 1); k3 and k4 (after 705 s) PASS, values same as .22, health same as D2-a; **[maintainer]** touch, scrolling and BT headphones OK; no WHEA / 41 / 1001 / 6008, no dumps; Start=4; two clean shutdowns. The kit's "next start" line, fixed after D2-b, printed correctly on hardware (see [findings/cmd-set-errorlevel.md](findings/cmd-set-errorlevel.md)). See [boot-reports/p27a.md](boot-reports/p27a.md).
- **[hw]** **Boot EPSS A, image D2: PASS.** Part 1: `pipapep` 3.0.0.27 with all modes 0; gates PASS; read-only charger snapshot (Xiaomi charger plugged before boot) equals the earlier D2-a snapshot (USB3 900 mA software override, DCP, Rp-3.0A, float 4.32 V); SMB5 JEITA and battery-interface temperature protection enabled in hardware with non-zero thresholds (read-only); battery temperature through the Windows Battery class IOCTL (no WMI) 31 °C, equal to the fuel gauge; then the only change of the boot: `EpssMode=1` (log-only EPSS module, no hardware writes). Part 2: the driver runs EPSS mode 1 (Why 2, no writes, no pending marker); at least 5 min of load (browser, scrolling, local video) smooth, no hangs (**[maintainer]**); module tick counter 308 to 772; `EpssMode` set back to 0 live and confirmed. No WHEA / 41 / 1001 / 6008 / dumps; Start=4; two clean shutdowns. Frequency analysis to be published after the analysis. See [boot-reports/epss-a.md](boot-reports/epss-a.md).
- **[hw]** **Boot A3, image D2: FAIL by our own rule (mechanism works).** Start 1 PASS: `pipachg` 1.0.0.3 installed (`pnputil` 3010), filter on the PMIC extension device only, stock charger snapshot unchanged. Start 2: one raise (ICL 2000 mA, high-current on), about 5.9 W into the battery at 32 C against about 1.46 W on stock (factor about 4). The 30-minute supervised monitor stopped after 66 s because of a monitor bug (it did not see the charger snapshot file); the safety path worked, the filter was disabled live and the charger returned to stock 900 mA. 30 minutes not observed and heat not checked, so FAIL. No WHEA / 41 / 1001 / 6008 / dumps; Start=4; clean shutdown. Next: fixed monitor and a repeat. See [boot-reports/a3.md](boot-reports/a3.md).
- **[hw]** **Boot A3, start 3, image D2: HC verified for about 4 minutes.** The monitor bug from start 2 is fixed; the self-check saw data within 15 s (HC on, ICL 2000 mA, charge current setting at its 2000 mA cap). Checkpoint: about 6.3 W into the battery, fuel gauge 1377 mA at 4216 mV, battery 31 C; measured average 5.8 W. The monitor stopped after about 3 minutes because the background snapshot ran only 180 s (a second monitor-script bug, not the filter); the safety path lowered the charger back to stock. Enabled permanently by maintainer decision, protected by the filter's 1 s watchdog and the hardware JEITA; 30-minute soak pending. Next filter version (1.0.0.4, in progress): enabled by default, also raises when the cable is plugged in later (once per plug, same gates). See [boot-reports/a3.md](boot-reports/a3.md).
- **[hw]** **Boot A3, filter 1.0.0.5: permanent mode verified for 5 minutes.** High-current charging is enabled by default (**[maintainer]** decision; owner switch `UserOff`); one raise per cable plug session (debounce 5 s, at least 30 s between attempts, at most 10 per boot), unplug lowers back to stock, same gates as before, 1 s watchdog only lowers. After plugging in, the raise happened by itself (ICL 2000 mA, high-current on); unplug returned to stock and replug raised again. 5 minutes under the monitor without stop conditions: 61 samples, average 1462 mA at 4078 mV, about 6.0 W into the battery (5963 mW average), charge current setting at its 2000 mA cap, battery 31 C. Two kit-script issues (not the filter) were worked around by hand and are being fixed. 30-minute soak pending. Next: about 14 W step (input limit 2800 mA, charge current up to 2400 mA), then Wi-Fi/BT autostart. See [boot-reports/a3.md](boot-reports/a3.md).
- **[hw]** **Boot A3, filter 1.0.0.6: 14 W step verified.** Owner-selectable 3 A mode (`IclMa=3000`, `FccMa=2500`; effective input limit 2800 mA, charge current 2400 mA); temperature steps from the Battery class (40 C or lower 3 A, 40-43 C 2 A, 43-45 C stock, above 45 C emergency trip until replug); step up only after 60 s at threshold minus 2 C, step down immediately. 2 A on plug and replug OK; 5 min at 2 A about 6.05 W; 10 min at 3 A: 121 samples, average 2322 mA at 4232 mV, about 9.8 W into the battery, battery 31 C, no step-downs, no trips; clean shutdown, no crash events. **[maintainer]** decision: keep 3 A permanently. Pending: long soak from low charge, passive logging of the constant-voltage phase. See [boot-reports/a3.md](boot-reports/a3.md).
- **[hw]** **Wi-Fi and Bluetooth autostart, image `win-r13`: 3 of 3 cold starts PASS (Wi-Fi: 2 of 2 armed).** A scheduled task starts Bluetooth after the PEP of the boot is ready, and Wi-Fi only with the BDF-to-SID marker and SMMU readback OK; failure counter (by design; not yet exercised in tests) disables it after an unclean boot; one-file off switch; Wi-Fi service stays Disabled on disk; 30-minute safety timer on first runs. Start 1: Bluetooth only, about 52 s, Wi-Fi off on purpose (off-switch set); start 2: Wi-Fi up by the autostart, Bluetooth about 22 s (the task uses a boot trigger, system start + 20 s, not logon); no crash or WHEA events. Headphones waited about a minute for HFP (not working yet); with the Audio Gateway service disabled the audio endpoint appeared in 11 s. Start 3 then passed with Bluetooth and Wi-Fi up. See [boot-reports/radio-autostart.md](boot-reports/radio-autostart.md).
- **[maintainer]** **RTC offline clock correct, image `win-r13`.** After the RTC offset file (`RTCInfo.bin`, GPS-epoch offset) was written to the ESP from Linux, the Windows time read from the RTC matched NTP exactly (the first NTP sync changed the clock by 0 s). Caveat: the file must be refreshed if the PMIC counter resets (full discharge); the Linux side is not automated yet.

## 2026-12-05

- **[hw]** **S1-A (`pipadsp`, read-only): PASS.** Device node PIPA0008 appears and the firmware is read; nothing is written to hardware.
- **[hw]** **A2 (`pipadsp`, read-only): PASS.** SMEM is readable from Windows; SocId 356.
- **[hw]** **B (`pipadsp`, read-only): PASS.** TrustZone answers SCM calls.
- **[hw]** **D (`pipadsp` 0.1.0.5, read-only SMEM stage): PASS.** The SMEM TOC is read with the new host filter (entries of other hosts, including the TOC page itself, are skipped before the bounds check): `Dsp_TocBad` 0, `Dsp_TocSkipHost` 4, `Dsp_SmemParts` 6, `Dsp_SocId` 0x164, `Dsp_RdErr` 0. The SMEM item 429 (ADSP) is not there yet: the next stage creates it, and the code for that stage has not been verified on hardware yet. The ADSP was not started; there is no sound.
- **[hw]** **`pipapep` 3.0.0.28 dry run: PASS.** Read-only build; no hardware writes, no crash.
- **[hw]** **Install of `pipapep` 3.0.0.29: first attempt BAD, then OK.** The driver installed, but the check in the installer script tested the wrong predicate, so the BAD verdict came from the script itself. The maintainer rolled back to 3.0.0.28 (rollback-28); the predicate was fixed, tested on synthetic data, and the second attempt passed.
- **[hw]** **C (`pipapep` 3.0.0.29, AOP QMP): PASS.** `load_state adsp` on and off with ack in 2 ms; the LCX/LMX voltage votes were raised and reset to 0; no errors. The ADSP itself was not started and there is no sound. The ADSP QMP and voltage-vote part is off by default in the build.
- **[analysis]** The code of `pipapep` 3.0.0.28/3.0.0.29 is not published yet. The `pipadsp` 0.1.0.5 source (read-only stages and the SCM probe) is in [drivers/pipadsp](../drivers/pipadsp/).

## 2026-12-06 to 2026-12-10

- **[build]** `pipadsp` 0.2 (creates the shared-memory item 429 that the ADSP needs) and 0.3 (starts the ADSP through TrustZone) written, reviewed and tested on a PC.
- **[hw]** 2026-12-10, dry run of `pipadsp` 0.2.0.0: PASS_DRY. The driver computed the item it would create without writing it; the image matched one computed independently from the Linux structures.

## 2026-12-11

- **[hw]** `pipadsp` 0.2.0.1 creates item 429 in shared memory: PASS_CREATED. First write of this project into memory shared with the DSP.
- **[hw]** `pipapep` 3.0.0.30: the interface that lets the audio driver ask the PEP for the DSP's power is registered and enabled: PASS. An earlier FAIL verdict of the same day was withdrawn: the check used a registry mark that this Windows build does not write.
- **[hw]** One sleep of 73 minutes with `pipapep` 3.0.0.30: 70 % of the time counted as deep idle, 2.31 W on average. Later analysis (2026-12-20) showed about 50 million idle entries of roughly 60 microseconds each: a loop, not real deep sleep.

## 2026-12-12

- **[hw]** Start of the ADSP with our own loader (`pipadsp` 0.3.0.2): FAIL. Every durable registry write early in the start returned an error, so the driver stopped at its own gate; the DSP was not started and nothing was written. The cause was in our code.
- **[hw]** Memory benchmark in Linux as the reference for later: read 20.5, write 34.5, copy 13.4 GB/s on the prime core.
- **[analysis]** Nobody votes for memory or L3 speed in Windows on this device, so memory stays slow.

## 2026-12-14 and 2026-12-15

- **[maintainer]** Change of direction: our own DSP loader is frozen; the audio driver of `woa-pipa-v2` and the sensor driver of `windows_oem_xiaomi_elish` are adapted instead.
- **[build]** `pipa-audio`, `pipa-sensors`, a flashlight driver and a camera power driver built. The flashlight and the camera have not been shown to work on the tablet to this day.

## 2026-12-16

- **[hw]** Boot 1, image `D2`: pen mode installed, no pen data (the pen was probably discharged).
- **[maintainer]** Boot 2, image `r13a`: **the pen draws, with pressure and buttons.** **[hw]** The ADSP starts with `pipa-audio` 1.0.6.4.
- **[hw]** Boot 3: all four amplifiers start, Wi-Fi comes up by itself, 9522 pen reports counted. **[maintainer]** **First sound**: right side clean, left side crackles at 30 % volume.
- **[hw]** Boot 4: no sound, because the new audio package was not signed.

## 2026-12-17

- **[maintainer]** Boot 5: with TDM data delay 0 both sides crackle at 10 %.
- **[maintainer]** Boot 6: **`pipa-audio` 1.0.6.6 (TDM clock attribute 4 instead of 1) is clean at all levels up to 100 %, both sides.** See [boot-reports/sound.md](boot-reports/sound.md).
- **[hw]** Boot 7: `pipapep` 3.0.0.35 runs with clean music; the clock equals real time at start. (The clock chip had lost its count on 2026-12-06; the offset file was rewritten before this boot.) Every shutdown now ends in bugcheck 0xA0.
- **[hw]** Boot 8: `pipa-audio` 1.0.7.6 and `pipa-sensors` installed. **[maintainer]** The touch keyboard appears when a text field is tapped, after a Windows setting was changed.
- **[hw]** Boot 9: **accelerometer and gyroscope deliver live data**; magnetometer and proximity give none. The microphone passes an internal hardware check on both channels. The first pen-charging stage passes (hall sensor events, no power switched on).
- **[hw]** Windows reports the ordinary display as type "other", not as a built-in panel; automatic rotation is not available with it.

## 2026-12-18

- **[maintainer]** Battery percentage in Linux and Windows about 14 points apart. **[analysis]** Both read the same register and their formulas differ by about 1 point at most; the gap was not reproduced and its cause is unknown.

## 2026-12-19

- **[hw]** Boot 10, image `r13a-kep-ge80-p1`: **bugcheck 0xA0 at shutdown is gone.** The kernel patch stage of the UEFI image now finds its place in this Windows build. Audio, sensors, touch, battery and Wi-Fi autostart pass the check. The Bluetooth radio was off at this check.
- **[hw]** Pen charging, stage 2: FAIL. The charging chip answers, but its firmware version reads 0.
- **[analysis]** Safety finding outside Windows: the charger driver of the Linux kernel used on this tablet computes the float voltage with a wrong formula. Its register value, read on 2026-11-28, means 4780 mV instead of about 4370 mV. A separate guard service stops charging earlier. See [SAFETY.md](SAFETY.md#8-battery-and-charging).

## 2026-12-20

- **[hw]** Pen charging, stage 2 repeated: PASS after sending the same check command as Linux. The coil was not switched on.
- **[hw]** **Fast memory**, `pipapep` 3.0.0.40: first live vote. Memory writes about 1.6 times faster, copies 1.16 times, reads within noise. **[maintainer]** Screen, touch and sound fine. The vote ends with the session.
- **[maintainer]** **First microphone recording**, `pipa-audio` 1.0.7.8: 10 seconds, audible and normal; switched off again afterwards. See [boot-reports/microphone.md](boot-reports/microphone.md).
- **[hw]** GPU: a read-only probe passes; the first GPU driver fails to load (device code 31), the GPU is not touched.
- **[maintainer]** Eight clean shutdowns with the image `r13a-kep-ge80-p1` so far.

## 2026-12-21

- **[hw]** The GPU driver loads. In the evening: the GPU power controller runs under Windows for the first time, then the GPU core has power at 305 MHz; the start sequence passes up to stage 9 of 12.
- **[hw]** Quiet UEFI image (no text on the screen): 3 of 3 clean starts.

## 2026-12-22

- **[hw]** Second fast-memory start: PASS. Memory latency far from the caches improves, latency at 3 to 6 MB gets worse; cause open. A third run held fast memory for 47 minutes; at 77 to 79 °C the driver stepped the memory down and up again by itself.
- **[hw]** **GPU: all 12 start stages pass**, secure mode is left. **First programs on the GPU**: Vulkan and Direct3D 11, 12 of 12 test programs.
- **[hw]** First desktop through our display path, drawn by the CPU: 234 frames in about 94 seconds; the desktop compositor ended twice.
- **[hw]** **First desktop drawn by the GPU**, about 1 minute. It froze when the picture was turned; the watchdog returned the screen to the old driver without a restart.

## 2026-12-23

- **[hw]** 15 minutes of desktop on the GPU; 18 of 18 test programs. First frame copied by the GPU. Several starts stopped by their own limits (temperature, time).

## 2026-12-24

- **[hw]** GPU desktop with GPU frame copies and four orientations: PASS. Average copy 6.3 ms, by the CPU 16.8 ms.
- **[hw]** The panel refresh rate is measured at 119.999 Hz.
- **[maintainer]** A page-flip test counts as passed by decision; the test squares were not seen on the screen.
- **[maintainer]** Change of direction: the GPU driver published by nishant713 and JopangJovan (from SharkyWoA's Adreno 740 driver) becomes the main path; our first driver is kept as a reserve.

## 2026-12-25

- **[hw]** First tests of the new GPU driver at 305 MHz: PASS, the longest 5 minutes. Then 30 minutes of desktop with four orientations, 0 hangs: PASS.
- **[hw]** `pipabl` 1.0.0.5 with the GPU driver: **the Windows brightness slider changes the real backlight**, range 600 to 1500, floor 200 readable. **[maintainer]** Confirmed by eye.
- **[hw]** `pipaprobe` 1.0.0.54, `pipa-audio` 1.0.8.0 and `pipa-sensors` 1.0.3.2 installed, checks PASS. **[maintainer]** Touch, tone and music fine. Music stops a few seconds after the power button is pressed; this is older than these drivers.
- **[hw]** Remote access after a start is ready after about 155 s instead of about 250 s (a service no longer starts delayed).

## 2026-12-26

- **[hw]** GPU at 305 MHz for 32 minutes, frames copied by the GPU: PASS. Highest temperature 84.1 °C, from the processor.
- **[hw]** Light sensor: 0 to 4361 lux, 135 readings.
- **[hw]** GPU at 525 MHz for 30 minutes, 8043 frames, 0 hangs, highest 79.0 °C: PASS.
- **[hw]** Wi-Fi autostart with fewer waits: connection ready after 140 s instead of 162 s. The Bluetooth radio also comes up.

## 2026-12-27

- **[hw]** GPU at 525 MHz for 10 minutes, then a clean shutdown with the GPU driver still on screen: PASS.
- **[hw]** GPU at 525 MHz together with memory at 2736 MHz, 11 of 32 minutes: PASS, 0 hangs.

## 2026-12-28

- **[hw]** First GPU try of the day: STOP after about 3 minutes. A shared-surface test failed because of a fault in our Direct3D 11 library; the screen returned cleanly.
- **[hw]** **GPU for 73 minutes: 20,501 frames, 0 hangs, up to 670 MHz, memory at 2736 MHz for the last 26 minutes, highest 70.5 °C: PASS.** GPU package 1.0.108.1. Start menu, touch keyboard, Explorer, Edge and one x64 test program drawn by the GPU. Started by hand. See [boot-reports/gpu.md](boot-reports/gpu.md).
- **[maintainer]** **Automatic rotation works while the GPU driver runs, and only then.** The log of the start shows the first turn; the four sides are the maintainer's observation. What turns the picture is not proven. See [boot-reports/sensors.md](boot-reports/sensors.md).
- **[maintainer]** Mobile hotspot in Windows works.
- **[hw]** Palm counter over two days: 4 palms reported by the touch chip in 199 minutes; palm rejection is off.
- **[hw]** First read-only probe of the video decoder block: PASS, 270 steps. It decodes nothing yet.
- **[hw]** **Newer GPU package 1.0.118.1 for 41 minutes: 17,331 frames, 0 hangs, 305 and 525 MHz, highest 74.8 °C: PASS.** The shared-surface fault of the first try is repaired. Test programs for x64, x86, Vulkan (ARM64, x64, x86) and Direct3D 9 (ARM64, x64, x86) pass. In the last minutes every program was allowed on the GPU: Store, Settings, Clock, Edge, Notepad and others ran, 0 crashes. The taskbar's flyout host restarted by itself once; the cause is not known. The brightness and display-off steps were skipped. See [boot-reports/gpu.md](boot-reports/gpu.md).
- **[maintainer]** Desktop, Start menu, Explorer, Edge and Notepad fine on the GPU; a video in Edge (decoded by the processor) looked smooth.
- **[hw]** New UEFI image without the slot-switch function on Volume Down: first start PASS. **[maintainer]** Desktop, touch, sound and Wi-Fi fine. The key itself was not tested.
- **[build]** Direct3D 12 and OpenGL files are ready; they have not run on the tablet.
