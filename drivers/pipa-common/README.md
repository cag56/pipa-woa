# pipa-common

`pipa_soclock.h` is the lock that `pipa-audio` and `pipa-sensors` share: both start a DSP and write the same SoC state (SMEM, SMMU, AOSS
QMP). It is a named kernel mutex plus the hardware mutex of the SoC. `tests/soclock_test.c` tests the order and the time-outs on a PC.
BSD-2-Clause-Patent, see [LICENSE](LICENSE).

**Known limit.** If a remote processor takes and frees the hardware mutex in the moment between our write and our read-back, the code
answers "writes do not act" (`PSL_NOTAKE`) and does not try again. Nothing is written then; the caller, only `pipa-sensors`, does without
that SMEM item until its next start. The race test shows it about once in tens of thousands of attempts with a remote that never rests; our
test log of the tablet has no record of it.
