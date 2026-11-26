/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 */
/*
 * <PiePWMUserClient.h>: piepwm's interface between piepwm.kext and its clients
 * (libpiepwm, <piepwm.h>), by IOKit's conventions:
 *
 * - Each PWM block is a PiePWMController service, registered with what
 *   does not change as properties: kPiePWMChipNameKey ("pwmchipN", N its
 *   place among the board's PWM blocks in address order), kPiePWMNodeKey
 *   (its device tree node, "pwm@7e20c000"), kPiePWMDescriptionKey,
 *   kPiePWMChannelsKey and kPiePWMClockKey (its counter's rate, Hz: a
 *   period and a duty are whole ticks of it).
 *
 * - A process opens one (IOServiceOpen, type 0) if it is root or in the
 *   group the personality names (PWMGroupID: pwm); anyone else gets
 *   kIOReturnNotPrivileged.
 *
 * - Methods (IOConnectCallMethod): kPiePWMGetState (scalar: the channel;
 *   out: PiePWMState) and kPiePWMSetState (in: PiePWMState). A state is
 *   Linux's (its sysfs's period, duty_cycle, polarity, enable): in
 *   nanoseconds, each rounded to the nearest tick; what GetState gives
 *   back is what the hardware has, so a rounded value reads back rounded.
 *   On RP1 a new state takes whole, at the end of the period running; on
 *   the Pi 4's block its range and duty are written one after the other,
 *   so a change can make one period of the two mixed.
 *
 * Errors: kIOReturnBadArgument, a channel it does not have, a duty longer
 * than the period, a period shorter than 2 ticks or longer than the
 * counter holds; kIOReturnNotReady, the block stopping.
 */

#ifndef _PIEPWM_USERCLIENT_H_
#define _PIEPWM_USERCLIENT_H_

#include <stdint.h>

#define kPiePWMControllerClass          "PiePWMController"
#define kPiePWMChipNameKey              "IOPWMChipName"
#define kPiePWMNodeKey                  "IOPWMNode"
#define kPiePWMDescriptionKey           "IOPWMDescription"
#define kPiePWMChannelsKey              "IOPWMChannels"
#define kPiePWMClockKey                 "IOPWMClock"

#define kPiePWMABIVersion               1
#define kPiePWMMaxChannels              4

enum {
	kPiePWMClient                   = 0,    /* IOServiceOpen's type */
};

enum {
	kPiePWMGetState                 = 0,    /* scalar: channel -> PiePWMState */
	kPiePWMSetState                 = 1,    /* PiePWMState */
	kPiePWMMethodCount
};

/* State flags. */
#define kPiePWMEnabled                  0x01
#define kPiePWMInversed                 0x02    /* low for the duty, high for the rest */

typedef struct {
	uint32_t version;
	uint32_t size;                  /* sizeof(PiePWMState) */
	uint32_t channel;
	uint32_t flags;                 /* kPiePWM* */
	uint64_t periodNs;
	uint64_t dutyNs;
} PiePWMState;

#endif /* _PIEPWM_USERCLIENT_H_ */
