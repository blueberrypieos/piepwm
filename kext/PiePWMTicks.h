/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 *
 * Nanoseconds to a PWM counter's ticks and back, each to the nearest:
 * piepwm.kext's conversion. Plain C, integers only (a kext has no
 * floating point).
 */

#ifndef _PIEPWM_TICKS_H
#define _PIEPWM_TICKS_H

#include <stdint.h>

/* The nearest whole number of ticks of a clockHz counter to ns; 0 if it overflows 32 bits. */
static inline uint32_t
PiePWMTicks(uint64_t ns, uint32_t clockHz)
{
	if (clockHz == 0 || ns > UINT64_MAX / clockHz) {
		return 0;
	}
	uint64_t t = (ns * clockHz + 500000000ULL) / 1000000000ULL;
	return t > UINT32_MAX ? 0 : (uint32_t)t;
}

/* The nanoseconds of ticks of a clockHz counter, to the nearest. */
static inline uint64_t
PiePWMNs(uint32_t ticks, uint32_t clockHz)
{
	return clockHz == 0 ? 0 : ((uint64_t)ticks * 1000000000ULL + clockHz / 2) / clockHz;
}

/*
 * A period and duty (ns) as ticks of a clockHz counter holding up to
 * maxTicks: 0, or -1 if the period comes to fewer than 2 ticks or more
 * than maxTicks, or the duty is longer than the period.
 */
static inline int
PiePWMToTicks(uint64_t periodNs, uint64_t dutyNs, uint32_t clockHz, uint32_t maxTicks, uint32_t *period,
    uint32_t *duty)
{
	if (dutyNs > periodNs) {
		return -1;
	}
	uint32_t p = PiePWMTicks(periodNs, clockHz);
	if (p < 2 || p > maxTicks) {
		return -1;
	}
	uint32_t d = dutyNs == periodNs ? p : PiePWMTicks(dutyNs, clockHz);
	if (d > p) {
		d = p;
	}
	*period = p;
	*duty = d;
	return 0;
}

#endif /* _PIEPWM_TICKS_H */
