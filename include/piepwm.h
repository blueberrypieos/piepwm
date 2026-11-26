/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 */
/*
 * <piepwm.h>: hardware PWM from user space on Blueberry Pie OS (libpiepwm),
 * on piepwm.kext's user clients (<PiePWMUserClient.h>). Chips have Linux's
 * names, "pwmchipN" (also "N"); there are no device nodes. A channel's
 * state is Linux's (its sysfs's period, duty_cycle, polarity and enable),
 * in nanoseconds; the hardware counts whole ticks of its clock
 * (pie_pwm_clock), so a state reads back rounded to them. Opening a chip
 * needs root or the group pwm.
 *
 * Every function that can fail returns -1 (NULL for the open) with errno
 * set: ENODEV, no such chip; EACCES, not root or in the group; EINVAL, a
 * channel it does not have, a duty longer than the period, a period of
 * fewer than 2 ticks or more than the counter holds.
 */

#ifndef _PIEPWM_LIB_H_
#define _PIEPWM_LIB_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct pie_pwm_chip;

struct pie_pwm_state {
	uint64_t period_ns;
	uint64_t duty_ns;       /* high for this long in each period (low, inversed) */
	int inversed;
	int enabled;
};

struct pie_pwm_chip *pie_pwm_open(const char *name);
void pie_pwm_close(struct pie_pwm_chip *chip);
/* "pwmchipN" */
const char *pie_pwm_name(struct pie_pwm_chip *chip);
unsigned int pie_pwm_channels(struct pie_pwm_chip *chip);
/* Its counter's rate, Hz: a tick is 1e9 / it ns. */
uint32_t pie_pwm_clock(struct pie_pwm_chip *chip);
int pie_pwm_get(struct pie_pwm_chip *chip, unsigned int channel, struct pie_pwm_state *state);
/* The whole state at once; it takes at the end of the period running. */
int pie_pwm_set(struct pie_pwm_chip *chip, unsigned int channel, const struct pie_pwm_state *state);
/* Calls fn with each chip's name, description and channels, in chip order; fn's nonzero stops. */
int pie_pwm_foreach(int (*fn)(const char *name, const char *description, unsigned int channels, void *ctx),
    void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* _PIEPWM_LIB_H_ */
