# Documentation index

Start with the [project README](../README.md), then read [SAFETY.md](SAFETY.md) before touching anything.

| Document | What it is |
|---|---|
| [STATUS.md](STATUS.md) | What works, partly works and does not work, with the date of the test for each line |
| [ARCHITECTURE.md](ARCHITECTURE.md) | How the parts fit together, repository layout, glossary, licences in detail |
| [THANKS.md](THANKS.md) | Everyone whose work this builds on, and for what |
| [JOURNEY.md](JOURNEY.md) | The whole story by date, from the first touch to the GPU |
| [SAFETY.md](SAFETY.md) | Rules for experimenting: never flash, one risky change per boot, rollback |
| [FAQ.md](FAQ.md) | Newcomer questions, answered briefly and each linked to the file that shows the fact |
| [INSTALLER-DESIGN.md](INSTALLER-DESIGN.md) | Design only: what a future installer would do, and what it must never do |
| [BUILDING.md](BUILDING.md) | How to build the UEFI modules and drivers, and where each third-party piece comes from |
| [ROADMAP.md](ROADMAP.md) | What is done, what is next, and what would count as done |
| [STATUS_LOG.md](STATUS_LOG.md) | Dated chronology of the work |
| [../CHANGELOG.md](../CHANGELOG.md) | Release history in Keep a Changelog format |
| [boot-reports/](boot-reports/README.md) | Test reports, by topic and by boot, with evidence |
| [../THIRD_PARTY.md](../THIRD_PARTY.md) | Where every part comes from, and its licence |
| [findings/](findings/) | Technical write-ups: SMMU under the hypervisor, BDF-to-SID table, MSI frame, PEP, charging, Wi-Fi, Bluetooth, CPU frequencies, PowerShell 5.1 and cmd pitfalls |

Other entry points: [drivers/](../drivers/README.md) (one README per driver, same layout),
[uefi/](../uefi/README.md), [tools/](../tools/README.md), [CONTRIBUTING.md](../CONTRIBUTING.md),
[SECURITY.md](../SECURITY.md).

## Boot reports

| Report | Topic |
|---|---|
| [sound](boot-reports/sound.md), [microphone](boot-reports/microphone.md) | Speakers and the first recording |
| [pen](boot-reports/pen.md) | Xiaomi Smart Pen 2 |
| [sensors](boot-reports/sensors.md) | Motion and light sensors, automatic rotation |
| [gpu](boot-reports/gpu.md) | Adreno 650, from the first probe to 73 minutes |
| [d2a](boot-reports/d2a.md), [d2b](boot-reports/d2b.md) | PEP baseline and first start of PEP 3.0.0.25 |
| [install-25](boot-reports/install-25.md), [p27a](boot-reports/p27a.md), [epss-a](boot-reports/epss-a.md) | PEP 3.0.0.25 / .27 install and read-only modules |
| [boot6](boot-reports/boot6.md), [boot7](boot-reports/boot7.md) | Wi-Fi 60-minute stability and one-step enable |
| [a3](boot-reports/a3.md) | Charging filter `pipachg` |
| [radio-autostart](boot-reports/radio-autostart.md) | Wi-Fi and Bluetooth autostart |

## Jargon

Older reports and scripts use short internal names. They mean:

- **k1, k2, k3, k4, ...**: numbered Windows-side helper scripts of the maintainer's boot kit. In the autostart tools,
  `k1` = install, `k2` = guard check, `k3` = cold-start check (see
  [tools/windows/autostart](../tools/windows/autostart/README.md)). In other reports, "k1 and k2 values" means the
  values from the read-only check scripts run right after Windows starts and again about 700 s later.
- **s9**: the folder of the maintainer's helper scripts (`common.cmd`, `guard.cmd`); not published.
- **D2, win-r13**: UEFI images. `D2` is the daily image, `win-r13` the image that brings up the Wi-Fi PCIe device.
  `r13a` and `r13a-kep-ge80-p1` follow `win-r13`; the second one also fixes the blue screen at shutdown.
- **Terms** (PEP, QHEE, SMMU, BDF to SID, DRIPS, ESP, fastboot boot): see the [glossary](ARCHITECTURE.md#glossary).

Versioning: tagged releases follow [Semantic Versioning](https://semver.org/); tags are set by the maintainer.
