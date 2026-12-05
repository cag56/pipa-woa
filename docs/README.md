# Documentation index

Start with the [project README](../README.md), then read [SAFETY.md](SAFETY.md) before touching anything.

| Document | What it is |
|---|---|
| [SAFETY.md](SAFETY.md) | Rules for experimenting: never flash, one risky change per boot, rollback |
| [BUILDING.md](BUILDING.md) | How to build the UEFI modules and drivers, and where each third-party piece comes from |
| [ROADMAP.md](ROADMAP.md) | What is done, what is next, and what would count as done |
| [STATUS_LOG.md](STATUS_LOG.md) | Dated chronology of the work |
| [../CHANGELOG.md](../CHANGELOG.md) | Release history in Keep a Changelog format |
| [boot-reports/](boot-reports/) | One report per hardware test boot, with PASS/FAIL criteria and evidence |
| [findings/](findings/) | Technical write-ups: SMMU under the hypervisor, BDF-to-SID table, PEP, charging, Wi-Fi, Bluetooth, CPU frequencies |

Other entry points: [drivers/](../drivers/README.md) (one README per driver, same layout),
[uefi/](../uefi/README.md), [tools/](../tools/README.md), [CONTRIBUTING.md](../CONTRIBUTING.md),
[SECURITY.md](../SECURITY.md).

## Boot reports

| Report | Topic |
|---|---|
| [d2a](boot-reports/d2a.md), [d2b](boot-reports/d2b.md) | PEP baseline and first start of PEP 3.0.0.25 |
| [install-25](boot-reports/install-25.md), [p27a](boot-reports/p27a.md), [epss-a](boot-reports/epss-a.md) | PEP 3.0.0.25 / .27 install and read-only modules |
| [boot6](boot-reports/boot6.md), [boot7](boot-reports/boot7.md) | Wi-Fi 60-minute stability and one-step enable |
| [a3](boot-reports/a3.md) | Charging filter `pipachg` |
| [radio-autostart](boot-reports/radio-autostart.md) | Wi-Fi and Bluetooth autostart |

## Jargon

Older reports and scripts use short internal names. They mean:

- **k1, k2, k3, k4, ...**: numbered Windows-side helper scripts of the maintainer's boot kit. In the autostart tools,
  `k1` = install, `k2` = guard check, `k3` = cold-start check (see
  [tools/windows/autostart](../tools/windows/autostart/README.md)). In other reports "k1 and k2 values" means the
  read-only check scripts run right after Windows starts and again about 700 s later.
- **s9**: the folder of the maintainer's helper scripts (`common.cmd`, `guard.cmd`); not published.
- **D2, win-r13**: UEFI images. `D2` is the daily image, `win-r13` the image that brings up the Wi-Fi PCIe device.
- **Terms** (PEP, QHEE, SMMU, BDF to SID, DRIPS, ESP, fastboot boot): see the [glossary](../README.md#glossary).

Versioning: tagged releases follow [Semantic Versioning](https://semver.org/); tags are set by the maintainer.
