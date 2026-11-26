/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 *
 * libpiepwm: <piepwm.h> on piepwm.kext's PiePWMController services and
 * their user clients (<PiePWMUserClient.h>).
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

#include "PiePWMUserClient.h"
#include "piepwm.h"

#define EXPORT __attribute__((visibility("default")))

struct pie_pwm_chip {
	io_connect_t conn;
	char name[16];
	unsigned int channels;
	uint32_t clock;
};

static int
errno_for(kern_return_t kr)
{
	switch (kr) {
	case kIOReturnSuccess:
		return 0;
	case kIOReturnBadArgument:
		return EINVAL;
	case kIOReturnNotPrivileged:
		return EACCES;
	case kIOReturnNotReady:
	case kIOReturnNotFound:
	case kIOReturnNoDevice:
		return ENODEV;
	case kIOReturnNoMemory:
		return ENOMEM;
	default:
		return EIO;
	}
}

static int
number_property(io_service_t service, CFStringRef key, long long *value)
{
	CFTypeRef v = IORegistryEntryCreateCFProperty(service, key, NULL, 0);
	int ok = v != NULL && CFGetTypeID(v) == CFNumberGetTypeID() &&
	    CFNumberGetValue((CFNumberRef)v, kCFNumberLongLongType, value);
	if (v != NULL) {
		CFRelease(v);
	}
	return ok;
}

static int
string_property(io_service_t service, CFStringRef key, char *buf, size_t size)
{
	CFTypeRef v = IORegistryEntryCreateCFProperty(service, key, NULL, 0);
	int ok = v != NULL && CFGetTypeID(v) == CFStringGetTypeID() &&
	    CFStringGetCString((CFStringRef)v, buf, (CFIndex)size, kCFStringEncodingUTF8);
	if (v != NULL) {
		CFRelease(v);
	}
	return ok;
}

/* "pwmchipN", or "N". */
static int
chip_name(const char *name, char *buf, size_t size)
{
	const char *n = strncmp(name, "pwmchip", 7) == 0 ? name + 7 : name;
	char *end;
	unsigned long v = strtoul(n, &end, 10);
	if (*n == '\0' || *end != '\0' || v > 99) {
		return 0;
	}
	snprintf(buf, size, "pwmchip%lu", v);
	return 1;
}

EXPORT struct pie_pwm_chip *
pie_pwm_open(const char *name)
{
	char want[16];
	if (name == NULL || !chip_name(name, want, sizeof(want))) {
		errno = ENODEV;
		return NULL;
	}
	io_iterator_t it;
	if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(kPiePWMControllerClass), &it) !=
	    kIOReturnSuccess) {
		errno = ENODEV;
		return NULL;
	}
	io_service_t service, found = IO_OBJECT_NULL;
	char n[16];
	while (found == IO_OBJECT_NULL && (service = IOIteratorNext(it)) != IO_OBJECT_NULL) {
		if (string_property(service, CFSTR(kPiePWMChipNameKey), n, sizeof(n)) && strcmp(n, want) == 0) {
			found = service;
		} else {
			IOObjectRelease(service);
		}
	}
	IOObjectRelease(it);
	if (found == IO_OBJECT_NULL) {
		errno = ENODEV;
		return NULL;
	}
	struct pie_pwm_chip *chip = calloc(1, sizeof(*chip));
	long long channels = 0, clock = 0;
	kern_return_t kr = chip != NULL ? IOServiceOpen(found, mach_task_self(), kPiePWMClient, &chip->conn) :
	    kIOReturnNoMemory;
	number_property(found, CFSTR(kPiePWMChannelsKey), &channels);
	number_property(found, CFSTR(kPiePWMClockKey), &clock);
	IOObjectRelease(found);
	if (kr != kIOReturnSuccess) {
		free(chip);
		errno = errno_for(kr);
		return NULL;
	}
	strlcpy(chip->name, want, sizeof(chip->name));
	chip->channels = (unsigned int)channels;
	chip->clock = (uint32_t)clock;
	return chip;
}

EXPORT void
pie_pwm_close(struct pie_pwm_chip *chip)
{
	if (chip != NULL) {
		IOServiceClose(chip->conn);
		free(chip);
	}
}

EXPORT const char *
pie_pwm_name(struct pie_pwm_chip *chip)
{
	return chip->name;
}

EXPORT unsigned int
pie_pwm_channels(struct pie_pwm_chip *chip)
{
	return chip->channels;
}

EXPORT uint32_t
pie_pwm_clock(struct pie_pwm_chip *chip)
{
	return chip->clock;
}

EXPORT int
pie_pwm_get(struct pie_pwm_chip *chip, unsigned int channel, struct pie_pwm_state *state)
{
	uint64_t ch = channel;
	PiePWMState s;
	size_t size = sizeof(s);
	kern_return_t kr = IOConnectCallMethod(chip->conn, kPiePWMGetState, &ch, 1, NULL, 0, NULL, NULL, &s, &size);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	state->period_ns = s.periodNs;
	state->duty_ns = s.dutyNs;
	state->inversed = (s.flags & kPiePWMInversed) != 0;
	state->enabled = (s.flags & kPiePWMEnabled) != 0;
	return 0;
}

EXPORT int
pie_pwm_set(struct pie_pwm_chip *chip, unsigned int channel, const struct pie_pwm_state *state)
{
	PiePWMState s = {
		.version = kPiePWMABIVersion,
		.size = sizeof(s),
		.channel = channel,
		.flags = (state->enabled ? kPiePWMEnabled : 0) | (state->inversed ? kPiePWMInversed : 0),
		.periodNs = state->period_ns,
		.dutyNs = state->duty_ns,
	};
	kern_return_t kr = IOConnectCallMethod(chip->conn, kPiePWMSetState, NULL, 0, &s, sizeof(s), NULL, NULL, NULL,
	    NULL);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	return 0;
}

struct entry {
	char name[16];
	char description[64];
	unsigned int channels;
	unsigned long number;
};

static int
by_number(const void *a, const void *b)
{
	const struct entry *x = a, *y = b;
	return x->number < y->number ? -1 : x->number > y->number;
}

EXPORT int
pie_pwm_foreach(int (*fn)(const char *name, const char *description, unsigned int channels, void *ctx), void *ctx)
{
	io_iterator_t it;
	kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(kPiePWMControllerClass), &it);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	struct entry chips[16];
	unsigned int count = 0;
	io_service_t service;
	while ((service = IOIteratorNext(it)) != IO_OBJECT_NULL) {
		struct entry *e = &chips[count];
		long long channels = 0;
		if (count < 16 && string_property(service, CFSTR(kPiePWMChipNameKey), e->name, sizeof(e->name))) {
			if (!string_property(service, CFSTR(kPiePWMDescriptionKey), e->description, sizeof(e->description))) {
				e->description[0] = '\0';
			}
			number_property(service, CFSTR(kPiePWMChannelsKey), &channels);
			e->channels = (unsigned int)channels;
			e->number = strtoul(e->name + 7, NULL, 10);
			count++;
		}
		IOObjectRelease(service);
	}
	IOObjectRelease(it);
	qsort(chips, count, sizeof(chips[0]), by_number);
	for (unsigned int i = 0; i < count; i++) {
		int r = fn(chips[i].name, chips[i].description, chips[i].channels, ctx);
		if (r != 0) {
			return r;
		}
	}
	return 0;
}
