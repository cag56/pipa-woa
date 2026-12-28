// SPDX-License-Identifier: MIT
/*
 * touch.h - decisions of the touch part that need no WDK (1.0.0.54); the driver and tests/touch_test.c compile the same file.
 */
#ifndef PIPA_TOUCH_H
#define PIPA_TOUCH_H

/* Parameters\OffPollMs: 0 = no slow poll (exactly 1.0.0.53), else 10..200 ms. Not longer: a short tap would be lost as a whole,
 * and D0Exit and the watchdog expect a thread that wakes often. */
#define TCH_OFF_MIN  10UL
#define TCH_OFF_MAX  200UL
static ULONG TchOffPoll(ULONG v)
{
    if (v == 0) return 0;
    return (v < TCH_OFF_MIN) ? TCH_OFF_MIN : (v > TCH_OFF_MAX) ? TCH_OFF_MAX : v;
}

/* Byte 5 of a contact is its width; 255 means that the firmware sees a palm (known from the Xiaomi nt36xxx driver).
 * Windows drops a contact with confidence = 0. Bits: 0 tip, 1 in range, 2 confidence. palmOn = Parameters\PalmReject. */
#define TCH_W_PALM   255
static UCHAR TchFlags(ULONG down, ULONG palmOn, ULONG palmMask, ULONG cid)
{
    UCHAR f = (UCHAR)(down ? 0x03 : 0x00);
    return (UCHAR)((palmOn && (palmMask & (1UL << cid))) ? f : (f | 0x04));
}

#endif
