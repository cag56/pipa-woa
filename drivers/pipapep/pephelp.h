// SPDX-License-Identifier: MIT
/* pephelp.h -- two small helpers without state, usable at any IRQL.  Host test: test/helptest.c.
 * Written on 28 Dec 2026 from the behaviour the driver needs and from the documentation of InterlockedCompareExchange. */
#ifndef PEPHELP_H
#define PEPHELP_H

/* High-water mark: afterwards *Mark is at least Seen, and it never goes down, whoever else writes higher values at the same time.
 * A sample that is not above the mark costs one plain read and no bus traffic: most calls end there. */
static VOID PepMaxL(_Inout_ volatile LONG *Mark, _In_ LONG Seen)
{
    LONG have;

    do {
        have = *Mark;
        if (Seen <= have) return;
    } while (InterlockedCompareExchange(Mark, Seen, have) != have);
}

/* Upper case for the 26 ASCII letters only.  Device IDs are plain ASCII, and RtlUpcaseUnicodeChar is for PASSIVE_LEVEL.
 * Everything else, letters of other scripts too, comes back as it is. */
static WCHAR PepUp(_In_ WCHAR Ch)
{
    ULONG letter = (ULONG)Ch - 0x61u;               /* 0..25 for a..z, everything else wraps or is larger */

    return letter < 26u ? (WCHAR)(0x41u + letter) : Ch;
}

#endif
