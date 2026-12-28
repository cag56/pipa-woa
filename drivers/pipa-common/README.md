# pipa-common

`pipa_soclock.h` is the lock that `pipa-audio` and `pipa-sensors` share: both start a DSP and write the same SoC state (SMEM, SMMU, AOSS
QMP). It is a named kernel mutex plus the hardware mutex of the SoC. `tests/soclock_test.c` tests the order and the time-outs on a PC.
BSD-2-Clause-Patent, see [LICENSE](LICENSE).
