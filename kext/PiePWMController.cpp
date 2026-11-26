/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 *
 * PiePWMController: the PWM family (see PiePWMFamily.h and
 * <PiePWMUserClient.h>).
 *
 * A block is driven only if:
 * - the firmware is the VideoCore's: QEMU's raspi4b models no PWM, and a
 *   read where it would be aborts. QEMU's mailbox gives its firmware
 *   revision as 346337 on every machine; the VideoCore's is its build
 *   time, 2019 or later on the BCM2711 and BCM2712;
 * - no fan uses it: PIEThermal drives the first okay pwm-fan whose "pwms"
 *   names an RP1 block (the Pi 5's fan, RP1's pwm1).
 * Its pins (pinctrl-0, which the pwm and pwm-2chan overlays give it) get
 * their function through piegpio, used by "pwmchipN" until the driver
 * stops; stopping turns every channel off. Blocks are numbered pwmchipN by
 * their place among the board's blocks that are okay, in address order.
 */

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <libkern/OSByteOrder.h>
#include <sys/kauth.h>
#include <sys/proc.h>

#include <pie/rpi.h>

#include "PiePWMFamily.h"
#include "PiePWMTicks.h"
#include <pie/PieGPIOKernel.h>

enum {
	FW_GET_FIRMWARE_REVISION = 0x00000001,
	FW_VIDEOCORE_SINCE = 1546300800,        /* 2019-01-01 UTC: older than any BCM2711 or BCM2712 firmware */
};

bool
PiePWMCell(IORegistryEntry *node, const char *key, unsigned i, uint32_t *value)
{
	OSData *d = OSDynamicCast(OSData, node->getProperty(key));
	if (d == NULL || d->getLength() < 4 * (i + 1)) {
		return false;
	}
	*value = OSReadBigInt32(d->getBytesNoCopy(), 4 * i);
	return true;
}

bool
PiePWMNodeOkay(IORegistryEntry *node)
{
	OSData *status = OSDynamicCast(OSData, node->getProperty("status"));
	if (status == NULL) {
		return true;
	}
	const char *s = (const char *)status->getBytesNoCopy();
	size_t len = strnlen(s, status->getLength());
	return (len == 4 && !strncmp(s, "okay", 4)) || (len == 2 && !strncmp(s, "ok", 2));
}

IOService *
PiePWMNubForPHandle(uint32_t phandle)
{
	IORegistryEntry *node = PieGPIOCopyNodeForPHandle(phandle);
	const char *property = node != NULL && node->getProperty("AAPL,phandle") != NULL ? "AAPL,phandle" : "phandle";
	OSData *value = node != NULL ? OSDynamicCast(OSData, node->getProperty(property)) : NULL;
	const OSSymbol *key = OSSymbol::withCStringNoCopy(property);
	OSDictionary *match = value != NULL && key != NULL ? IOService::propertyMatching(key, value) : NULL;
	IOService *nub = match != NULL ? IOService::waitForMatchingService(match, kPieGPIOWaitNs) : NULL;
	OSSafeReleaseNULL(match);
	OSSafeReleaseNULL(key);
	OSSafeReleaseNULL(node);
	return nub;
}

/* Root, or a member of the group gid: the caller's (IOServiceOpen runs on its thread). */
static bool
mayUse(task_t task, uint32_t gid)
{
	if (IOUserClient::clientHasPrivilege(task, kIOClientPrivilegeAdministrator) == kIOReturnSuccess) {
		return true;
	}
	if (gid == 0) {
		return false;
	}
	proc_t p = proc_self();
	if (p == NULL) {
		return false;
	}
	kauth_cred_t cred = kauth_cred_proc_ref(p);
	int member = 0;
	bool ok = kauth_cred_ismember_gid(cred, gid, &member) == 0 && member;
	kauth_cred_unref(&cred);
	proc_rele(p);
	return ok;
}

OSDefineMetaClassAndAbstractStructors(PiePWMController, IOService);
#define super IOService

/* Whether node's "compatible" list has value. */
static bool
compatibleWith(IORegistryEntry *node, const char *value)
{
	OSData *d = OSDynamicCast(OSData, node->getProperty("compatible"));
	if (d == NULL) {
		return false;
	}
	const char *p = (const char *)d->getBytesNoCopy(), *end = p + d->getLength();
	for (; p < end; p += strnlen(p, (size_t)(end - p)) + 1) {
		if (strncmp(p, value, (size_t)(end - p)) == 0) {
			return true;
		}
	}
	return false;
}

bool
PiePWMController::usedByFan(IOService *provider)
{
	uint32_t self = 0, pwm = 0;
	if (!PieGPIOReadPHandle(provider, &self)) {
		return false;
	}
	if (strcmp(hwCompatible(), "raspberrypi,rp1-pwm") != 0) {
		return false;
	}
	/* PIEThermal drives the first okay pwm-fan whose PWM is RP1's. */
	OSArray *fans = RPiDTFindCompatible("pwm-fan");
	bool used = false, found = false;
	for (unsigned i = 0; fans != NULL && i < fans->getCount() && !found; i++) {
		IORegistryEntry *fan = OSDynamicCast(IORegistryEntry, fans->getObject(i));
		if (fan == NULL || !PiePWMNodeOkay(fan) || !PiePWMCell(fan, "pwms", 0, &pwm)) {
			continue;
		}
		IORegistryEntry *node = PieGPIOCopyNodeForPHandle(pwm);
		found = node != NULL && compatibleWith(node, "raspberrypi,rp1-pwm");
		OSSafeReleaseNULL(node);
		used = found && pwm == self;
	}
	OSSafeReleaseNULL(fans);
	return used;
}

/* Its place among the okay blocks of its kind, by unit address. */
int
PiePWMController::chipNumber(IOService *provider)
{
	const char *loc = provider->getLocation(gIODTPlane);
	uint64_t self = loc != NULL ? strtoul(loc, NULL, 16) : 0;
	OSArray *blocks = RPiDTFindCompatible(hwCompatible());
	int n = 0;
	for (unsigned i = 0; blocks != NULL && i < blocks->getCount(); i++) {
		IORegistryEntry *b = OSDynamicCast(IORegistryEntry, blocks->getObject(i));
		const char *l = b != NULL ? b->getLocation(gIODTPlane) : NULL;
		if (l != NULL && PiePWMNodeOkay(b) && strtoul(l, NULL, 16) < self) {
			n++;
		}
	}
	OSSafeReleaseNULL(blocks);
	return n;
}

bool
PiePWMController::start(IOService *provider)
{
	if (!super::start(provider)) {
		return false;
	}
	uint32_t revision = 0;
	if (RPiFirmwareProperty(FW_GET_FIRMWARE_REVISION, &revision, sizeof(revision)) != kIOReturnSuccess ||
	    revision < FW_VIDEOCORE_SINCE) {
		IOLog("%s: %s: firmware revision %u is not the VideoCore's (QEMU's: 346337, which models no PWM); "
		    "not driven\n", getName(), provider->getName(), revision);
		return false;
	}
	if (!PiePWMNodeOkay(provider)) {
		return false;
	}
	if (usedByFan(provider)) {
		IOLog("%s: %s is the fan's (PIEThermal); not driven\n", getName(), provider->getName());
		return false;
	}
	int chip = chipNumber(provider);
	snprintf(fConsumer, sizeof(fConsumer), "pwmchip%d", chip);
	OSNumber *gid = OSDynamicCast(OSNumber, getProperty("PWMGroupID"));
	fGroupID = gid != NULL ? gid->unsigned32BitValue() : 0;

	fWorkLoop = IOWorkLoop::workLoop();
	fGate = fWorkLoop != NULL ? IOCommandGate::commandGate(this) : NULL;
	if (fGate == NULL || fWorkLoop->addEventSource(fGate) != kIOReturnSuccess) {
		return false;
	}
	fGateAdded = true;
	OSData *pins = OSDynamicCast(OSData, provider->getProperty("pinctrl-0"));
	if (pins == NULL || pins->getLength() == 0 || pins->getLength() % sizeof(uint32_t) != 0) {
		IOLog("%s: %s: no pin configuration; not driven\n", getName(), fConsumer);
		return false;
	}
	/* Release partial groups on failure, and claim pins before touching clocks/MMIO. */
	fPinctrl = true;
	IOReturn ret = PieGPIOApplyPinctrl(provider, fConsumer, kPieGPIOWaitNs);
	if (ret != kIOReturnSuccess) {
		IOLog("%s: %s: cannot reserve/configure pins (0x%x); not driven\n", getName(), fConsumer, ret);
		return false;
	}
	if (!hwStart(provider)) {
		return false;
	}
	char node[64];
	const char *loc = provider->getLocation(gIODTPlane);
	snprintf(node, sizeof(node), "%s%s%s", provider->getName(gIODTPlane), loc != NULL ? "@" : "",
	    loc != NULL ? loc : "");
	setProperty(kPiePWMChipNameKey, fConsumer);
	setProperty(kPiePWMNodeKey, node);
	setProperty(kPiePWMDescriptionKey, hwDescription());
	setProperty(kPiePWMChannelsKey, fChannels, 32);
	setProperty(kPiePWMClockKey, fClockHz, 32);
	registerService();
	IOLog("%s: %s [%s, %s], %u channels, %u Hz\n", getName(), fConsumer, hwDescription(), node, fChannels,
	    fClockHz);
	return true;
}

void
PiePWMController::stop(IOService *provider)
{
	if (fGate != NULL) {
		fGate->runActionBlock(^IOReturn {
			fStopping = true;
			for (unsigned ch = 0; ch < fChannels; ch++) {
				uint32_t period, duty;
				bool enabled, inversed;
				hwGet(ch, &period, &duty, &enabled, &inversed);
				hwSet(ch, period, duty, false, inversed);
			}
			return kIOReturnSuccess;
		});
		fWorkLoop->removeEventSource(fGate);
		fGateAdded = false;
	}
	if (fPinctrl) {
		PieGPIOReleaseAll(fConsumer);
		fPinctrl = false;
	}
	super::stop(provider);
}

void
PiePWMController::free(void)
{
	/* Also release resources when start fails before IOService calls stop. */
	if (fPinctrl) {
		PieGPIOReleaseAll(fConsumer);
		fPinctrl = false;
	}
	if (fGateAdded) {
		fWorkLoop->removeEventSource(fGate);
		fGateAdded = false;
	}
	OSSafeReleaseNULL(fGate);
	OSSafeReleaseNULL(fWorkLoop);
	super::free();
}

IOWorkLoop *
PiePWMController::getWorkLoop(void) const
{
	return fWorkLoop;
}

IOReturn
PiePWMController::getState(PiePWMState *state)
{
	if (state->channel >= fChannels) {
		return kIOReturnBadArgument;
	}
	return fGate->runActionBlock(^IOReturn {
		if (fStopping) {
			return kIOReturnNotReady;
		}
		uint32_t period, duty;
		bool enabled, inversed;
		hwGet(state->channel, &period, &duty, &enabled, &inversed);
		state->version = kPiePWMABIVersion;
		state->size = sizeof(*state);
		state->flags = (enabled ? kPiePWMEnabled : 0) | (inversed ? kPiePWMInversed : 0);
		state->periodNs = PiePWMNs(period, fClockHz);
		state->dutyNs = PiePWMNs(duty, fClockHz);
		return kIOReturnSuccess;
	});
}

IOReturn
PiePWMController::setState(const PiePWMState *state)
{
	uint32_t period, duty;
	if (state->version != kPiePWMABIVersion || state->size != sizeof(*state) || state->channel >= fChannels ||
	    (state->flags & ~(uint32_t)(kPiePWMEnabled | kPiePWMInversed)) != 0 ||
	    PiePWMToTicks(state->periodNs, state->dutyNs, fClockHz, fMaxTicks, &period, &duty) != 0) {
		return kIOReturnBadArgument;
	}
	return fGate->runActionBlock(^IOReturn {
		if (fStopping) {
			return kIOReturnNotReady;
		}
		hwSet(state->channel, period, duty, (state->flags & kPiePWMEnabled) != 0,
		    (state->flags & kPiePWMInversed) != 0);
		return kIOReturnSuccess;
	});
}

IOReturn
PiePWMController::newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *,
    IOUserClient **handler)
{
	if (type != kPiePWMClient) {
		return kIOReturnBadArgument;
	}
	if (!mayUse(owningTask, fGroupID)) {
		return kIOReturnNotPrivileged;
	}
	PiePWMUserClient *client = OSTypeAlloc(PiePWMUserClient);
	if (client != NULL && !client->initWith(this, owningTask, securityID, type)) {
		OSSafeReleaseNULL(client);
	}
	if (client == NULL) {
		return kIOReturnNoMemory;
	}
	if (!client->attach(this)) {
		client->release();
		return kIOReturnError;
	}
	if (!client->start(this)) {
		client->detach(this);
		client->release();
		return kIOReturnError;
	}
	*handler = client;
	return kIOReturnSuccess;
}

#pragma mark PiePWMUserClient

OSDefineMetaClassAndStructors(PiePWMUserClient, IOUserClient);

const IOExternalMethodDispatch PiePWMUserClient::sMethods[kPiePWMMethodCount] = {
	[kPiePWMGetState] = { &sGetState, 1, 0, 0, sizeof(PiePWMState) },
	[kPiePWMSetState] = { &sSetState, 0, sizeof(PiePWMState), 0, 0 },
};

bool
PiePWMUserClient::initWith(PiePWMController *controller, task_t task, void *securityID, UInt32 type)
{
	if (!IOUserClient::initWithTask(task, securityID, type)) {
		return false;
	}
	fController = controller;
	fController->retain();
	return true;
}

IOReturn
PiePWMUserClient::clientClose(void)
{
	terminate();
	return kIOReturnSuccess;
}

void
PiePWMUserClient::free(void)
{
	OSSafeReleaseNULL(fController);
	IOUserClient::free();
}

IOReturn
PiePWMUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *,
    OSObject *, void *)
{
	if (selector >= kPiePWMMethodCount) {
		return kIOReturnUnsupported;
	}
	return IOUserClient::externalMethod(selector, args, (IOExternalMethodDispatch *)&sMethods[selector], this,
	           NULL);
}

IOReturn
PiePWMUserClient::sGetState(OSObject *target, void *, IOExternalMethodArguments *args)
{
	PiePWMUserClient *self = (PiePWMUserClient *)target;
	if (args->scalarInput[0] >= kPiePWMMaxChannels) {
		return kIOReturnBadArgument;
	}
	PiePWMState state = {};
	state.channel = (uint32_t)args->scalarInput[0];
	IOReturn ret = self->fController->getState(&state);
	if (ret == kIOReturnSuccess) {
		memcpy(args->structureOutput, &state, sizeof(state));
	}
	return ret;
}

IOReturn
PiePWMUserClient::sSetState(OSObject *target, void *, IOExternalMethodArguments *args)
{
	PiePWMUserClient *self = (PiePWMUserClient *)target;
	PiePWMState state;
	memcpy(&state, args->structureInput, sizeof(state));
	return self->fController->setState(&state);
}
