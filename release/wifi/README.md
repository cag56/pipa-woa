# Wi-Fi autostart scripts (source only) - DRAFT, private

These are our own `.cmd` scripts and two scheduled-task XML files. They are the version in use on our tablet (kit `session-auto`; `radio-auto.cmd` sha256 30134840200f8b6afda5078ac9de98b770c3abbc23dde7d40474876bf6241171). **They do not contain, and cannot replace, any Wi-Fi driver, firmware, board data file or other vendor binary.** Without the items in "You must supply" below, nothing here works: the scripts refuse to run (SHA checks) and the Wi-Fi never starts.

## You must supply yourself (not in this repository, never will be)
1. The Qualcomm `qcwlan` driver package for the WCN/QCA6390 Wi-Fi, installed in Windows with its service `qcwlan` (taken from your own tablet / your own legal source), plus the board data it needs.
2. A UEFI image with the PCIe0 / SMMU route (r13 or r13a, built with `uefi/patcher`). On D2 (no PCIe) the Wi-Fi branch does nothing by design.
3. Our own helper scripts that these files call but that are NOT in this draft: `C:\pipa\s9\common.cmd` (+ the `wlan` installer it hashes), `C:\pipa\smmu\smmu-run.cmd` (SMMU/BDF checks that write `bdf-last.txt` and `smmu-ok.txt`), `C:\pipa\ssh\netpriv.ps1` (network profile setup after Wi-Fi is up) and `C:\pipa\live\taskbat.cmd`. Without `smmu-run.cmd` the gates `BDF_OK` and `RESULT=OK` can never pass, so Wi-Fi stays off.
4. Your own network credentials: set them with Windows itself. Nothing here stores an SSID or a key.

## Pinned hashes and paths (why they only fit our tablet)
- Paths are fixed: `C:\pipa\auto`, `C:\pipa\s9`, `C:\pipa\smmu`, `C:\pipa\ssh`. `radio-auto.cmd` exits at once if it does not run from `C:\pipa\auto\`.
- `radio-auto.cmd` pins sha256 of `s9\common.cmd` (COMSHA), `guard-wifi.cmd` (GUASHA), `off-wifi.cmd` (OFFSHA) and `netpriv.ps1` (NETSHA). They are the hashes of OUR files; if you use your own copies you must recompute and edit these lines. Editing `radio-auto.cmd` changes its own sha, which `k1.cmd` and `net-auto.cmd` pin (RASHA); update those too. This is deliberate: a changed file stops instead of running unreviewed.
- Comments in the scripts contain internal message ids ("TG nnnn"); they were left untouched so the pinned hashes stay valid. They are not secrets.

## Safety behaviour (what users should expect)
- **`qcwlan` is Start=4 (disabled) on disk at all times.** The task sets Start=3 only for a few seconds under the guard (`guard-wifi.cmd`), starts the driver, then writes Start=4 again (`off-wifi.cmd`, read back twice). So after any normal start, crash or power loss the next boot loads no Wi-Fi driver before the task decides.
- Gates before Wi-Fi is switched on (all in the same boot): PCIe present (not D2), battery >= 15 %, `BDF_OK` and SMMU `RESULT=OK` with this boot's BootId, qcwlan stopped with Start=4, the 30 min shutdown timer on the first 3 runs (cancel with `radio-ok`).
- **After a crash, hang or long power press:** the next start is the next one with the task; the task sees `Fails=1` or an unclean end of the previous boot (events 41/6008/1001, WHEA, new dump, or no 6006) and writes `C:\pipa\auto\DISABLED` with the reason; it does not turn Wi-Fi on, and it puts `WIFI_OFF` back. Start the next boot from the rescue UEFI image (D2) and run `C:\pipa\s9\off.cmd` (Start=4) first.
- **Back on (rearm):** `rearm REARM` removes `DISABLED`; then `wifi-arm` (Y) removes `WIFI_OFF`; it only takes effect from the next start. Off switches: file `OFF` = everything, `WIFI_OFF` = Wi-Fi only, `wifi-disarm`, full removal `koff`.
- Windows is shut down only with `shutdown /s /t 0`.

## Known gap (not fixed in these files)
If the crash happened inside the few seconds when Start=3, the next run takes the `OFF` / `DISABLED` / `Fails` branches and exits WITHOUT writing Start=4, so Start=3 can stay on disk and the next boot would load the driver early (source: private review `plans/wifi-like-sound-review-20261221.md` section 3, found in the simulator; whether 3 reaches the disk in that window is not proven). The rule until fixed: after any crash boot D2 and run `s9\off.cmd` first. A fix (kit `session-radiofix`: the three branches call the reviewed `off-wifi.cmd`) exists on the laptop with its simulator tests (216 + 8 crash cases + 7 install tests) but has NOT been tested on a tablet and is not in this directory.

## Status
- Proven on our tablet: Wi-Fi came up by itself at boot 10 on 19.12 (`WIFI=DONE`, SSH worked) - see `docs/STATUS.md`.
- Not done: a second person has never installed these from this repository.
- Bluetooth/HFP helpers (`hfp-on`, `hfp-off`) are here only because `k1`/`radio-auto` call them; `kchg` (charge log) is not included.
