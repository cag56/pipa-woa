# Boot reports

One page per test boot or per topic. Older pages describe a single boot with its written criteria. The pages from
mid-December cover one component over several starts, because each start tested several things.

"PASS" means that the criteria written before the start were met. It does not mean that a component is finished; the
current state is in the [README](../../README.md#status).

## By topic (December 2026)

| Report | Topic | State on 2026-12-28 |
|---|---|---|
| [sound](sound.md) | Audio DSP, amplifiers, the crackle and its cause | works |
| [pen](pen.md) | Writing, palm rejection, pen charging | writing works, charging does not |
| [sensors](sensors.md) | Accelerometer, gyroscope, light, automatic rotation | partly |
| [microphone](microphone.md) | One short recording | partly |
| [gpu](gpu.md) | Adreno 650, from the first probe to 73 minutes | partly, started by hand |

## By boot (4 and 5 December 2026)

| Date | Run | Image | Result | Report |
|---|---|---|---|---|
| 2026-12-04 | D2-a: PEP baseline and charger snapshot | `D2` | PASS | [d2a](d2a.md) |
| 2026-12-04 | Boot 6: Wi-Fi for 60 minutes. 127 of 127 network probes, no hardware errors | `win-r13` | PASS, 11 of 11 criteria | [boot6](boot6.md) |
| 2026-12-04 | Boot 7: Wi-Fi in one step. 39 of 40 probes in 19 minutes | `win-r13` | PASS by maintainer decision; the analyser said FAIL on duration only | [boot7](boot7.md) |
| 2026-12-04 | Install 25: `pipapep` 3.0.0.25 | `D2` | PASS | [install-25](install-25.md) |
| 2026-12-04 | D2-b: first start of 3.0.0.25 | `D2` | PASS | [d2b](d2b.md) |
| 2026-12-04 | Boot .27 A: first start of 3.0.0.27 | `D2` | PASS | [p27a](p27a.md) |
| 2026-12-04 | EPSS A: log-only frequency module | `D2` | PASS | [epss-a](epss-a.md) |
| 2026-12-04 | A3: charging filter `pipachg`, 6 W and then 14 W from the charger | `D2` | first run FAIL by our own rule, later runs PASS | [a3](a3.md) |
| 2026-12-05 | Wi-Fi and Bluetooth autostart | `win-r13` | 3 of 3 cold starts PASS (Wi-Fi armed in 2) | [radio-autostart](radio-autostart.md) |

Starts without a page of their own are in the [status log](../STATUS_LOG.md).
