/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 * Supported BCM PWM shared clock: stable integer oscillator division.
 */
#ifndef _PIEPWM_CLOCK_H
#define _PIEPWM_CLOCK_H
#include <stdint.h>
static inline uint32_t
PiePWMBCMClockHz(uint32_t control, uint32_t divider, uint32_t oscillatorHz)
{
    const uint32_t source = 0xf, enabled = 1U << 4, kill = 1U << 5;
    const uint32_t busy = 1U << 7, mash = 3U << 9;
    uint32_t integer = (divider >> 12) & 0xfff;
    if ((control & source) != 1 || !(control & enabled) || !(control & busy) ||
        (control & (kill | mash)) || (divider & 0xfff) || integer == 0) {
        return 0;
    }
    return oscillatorHz / integer;
}
#endif
