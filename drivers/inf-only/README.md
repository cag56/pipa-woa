# inf-only: USB host packages over inbox drivers

## Summary

| | |
|---|---|
| **What it does** | INF-only packages (no code) that bind inbox Windows drivers to USB device IDs that the image does not index: xHCI without the Qualcomm filter, hubs and composite devices, mass storage (driver there, not tested), HID, RNDIS/NCM tethering |
| **Status** | ✅ in daily use (1.0.0.1): OTG hub, keyboard, phone tethering. Mass storage: the driver is there, not tested |
| **Hardware ID** | `URS\QCOM0497&HOST` (`pipaxhci`); USB class IDs such as `USB\ROOT_HUB30`, `USB\Class_08...`, `USB\Class_03`, RNDIS/NCM class IDs (`pipausb`, `pipahid`, `pipanet`) |
| **License** | MIT |

## Install and uninstall

Test-signed (or self-signed) catalogs are needed; no binaries here. `pnputil /add-driver <name>.inf /install`
(`pipaxhci`, `pipausb`, `pipahid`, `pipanet`). Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall`.

## Registry parameters

None.

## Rollback

Uninstall the package; the device falls back to the inbox binding. The USB-C PD controller is intentionally disabled
by the PEP whitelist, not by these packages.

## Evidence

[docs/STATUS_LOG.md](../../docs/STATUS_LOG.md) (2026-11-10 to 2026-11-12 and 2026-11-29).
