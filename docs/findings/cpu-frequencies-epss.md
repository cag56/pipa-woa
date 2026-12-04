# CPU frequencies and EPSS (log-only analysis)

Source: boot "EPSS A" ([report](../boot-reports/epss-a.md)), `pipapep` 3.0.0.27, EPSS mode 1 (log only), 772 one-second samples. Windows requests a performance state, the PEP writes the matching LUT index.

## Facts

- LUT rows: silver 4x A55 has 17 rows (300 - 1804.8 MHz), gold 3x A77 has 18 (710.4 - 2419.2), prime 1x A77 has 21 (844.8 - 3187.2; row 20 is the boost row, 1080 mV). Windows sees all of them as P-states.
- Real frequencies have two levels per cluster: a "low" one (silver 1516.8 or 403.2 MHz, gold 1171.2, prime 1516.8) and the maximum. Middle rows never occurred.
- All clusters reach their maximum.
- The low level is requested by Windows policy, not by the hardware limiter (which policy exactly: [guess]).
- The PEP carries out requests as they are (no ceiling, no fail-safe).
- The hardware limiter (LMh) only cut the prime boost, 3187.2 to 2841.6 MHz, for 108 s; it was not temperature (lowest temperature under LMh 45.9 C).
- Thermal limiting never acted: maximum 78.3 C, 0 activations.

## Conclusion

EPSS modes B2 and C will not speed anything up: their target is below the peaks already reached. Next step, read-only: the Windows power scheme and a log of the desired states. Expected peak-speed gain is about 0; the potential is in idle energy [guess].

## What to collect next time

1. 10 minutes of real idle (screen on, nothing running), with the per-row time counters read before and after.
2. A load on all 8 cores (5 to 10 minutes), to see sustained maximum, temperatures of 80 C and above, and LMh on gold and silver.
3. A single-thread load on CPU7 (2 to 3 minutes), to see the prime boost share.
4. The active Windows power scheme (processor sub-group, read-only) and a histogram of desired states per domain.
