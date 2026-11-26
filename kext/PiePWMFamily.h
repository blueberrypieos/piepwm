/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 *
 * piepwm.kext's classes: the PWM family (PiePWMController, one per PWM
 * block; its user client, <PiePWMUserClient.h>) and its drivers: PiePWMRP1
 * (the Pi 5's, RP1's raspberrypi,rp1-pwm) and PiePWMBCM2835 (the Pi 4's,
 * brcm,bcm2835-pwm).
 *
 * A controller does all of its work on its IOWorkLoop, through its
 * IOCommandGate. A driver subclass supplies the hardware: hwStart (the
 * registers mapped, the counter's clock set: fClockHz, fChannels,
 * fMaxTicks) and hwGet/hwSet, a channel's state in ticks, on that work
 * loop.
 */

#ifndef _PIEPWM_FAMILY_H
#define _PIEPWM_FAMILY_H

#include <IOKit/IOCommandGate.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOWorkLoop.h>

#include "PiePWMUserClient.h"

/* A device tree property's 32-bit cell, big-endian. */
bool PiePWMCell(IORegistryEntry *node, const char *key, unsigned i, uint32_t *value);
/* A device tree node's "status" is okay (or absent). */
bool PiePWMNodeOkay(IORegistryEntry *node);
/* The nub IOKit published for the node with that phandle, waited for (retained), or NULL. */
IOService *PiePWMNubForPHandle(uint32_t phandle);

class PiePWMController : public IOService
{
	OSDeclareAbstractStructors(PiePWMController);

public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual IOWorkLoop *getWorkLoop(void) const APPLE_KEXT_OVERRIDE;
	virtual IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
	    IOUserClient **handler) APPLE_KEXT_OVERRIDE;

	/* A channel's state, as the hardware has it (state->channel says which). */
	IOReturn getState(PiePWMState *state);
	/* A channel's new state: its period and duty rounded to whole ticks. */
	IOReturn setState(const PiePWMState *state);

protected:
	virtual bool hwStart(IOService *provider) = 0;
	virtual void hwGet(unsigned ch, uint32_t *period, uint32_t *duty, bool *enabled, bool *inversed) = 0;
	virtual void hwSet(unsigned ch, uint32_t period, uint32_t duty, bool enabled, bool inversed) = 0;
	virtual const char *hwDescription(void) = 0;
	/* The compatible string of this driver's blocks, for numbering them. */
	virtual const char *hwCompatible(void) = 0;

	uint32_t fClockHz;
	unsigned fChannels;
	uint32_t fMaxTicks;
	char fConsumer[16];

private:
	IOWorkLoop *fWorkLoop;
	IOCommandGate *fGate;
	uint32_t fGroupID;
	bool fPinctrl, fStopping, fGateAdded;

	bool usedByFan(IOService *provider);
	int chipNumber(IOService *provider);
};

class PiePWMUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(PiePWMUserClient);

public:
	bool initWith(PiePWMController *controller, task_t task, void *securityID, UInt32 type);
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
	    IOExternalMethodDispatch *dispatch, OSObject *target, void *reference) APPLE_KEXT_OVERRIDE;

private:
	PiePWMController *fController;

	static const IOExternalMethodDispatch sMethods[kPiePWMMethodCount];
	static IOReturn sGetState(OSObject *target, void *ref, IOExternalMethodArguments *args);
	static IOReturn sSetState(OSObject *target, void *ref, IOExternalMethodArguments *args);
};

#endif /* _PIEPWM_FAMILY_H */
