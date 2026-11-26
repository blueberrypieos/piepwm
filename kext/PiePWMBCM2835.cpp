/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 *
 * PiePWMBCM2835: the Raspberry Pi 4's PWM blocks (brcm,bcm2835-pwm): pwm0
 * at 0x7e20c000 (channel 0 on GPIO12 or 18, channel 1 on GPIO13 or 19) and
 * pwm1 at 0x7e20c800 (the analog audio's GPIO40 and 41). Two channels, as
 * the BCM2711 peripherals datasheet describes them:
 * - CTL 0x00, a byte per channel (channel 1's from bit 8): PWEN (bit 0,
 *   on), MODE (1, the serialiser: kept 0), RPTL (2), SBIT (3, the output
 *   while off: kept 0), POLA (4, inverted), USEF (5, the FIFO: kept 0),
 *   CLRF (6, channel 0's byte only), MSEN (7: mark/space, high for DAT of
 *   every RNG ticks);
 * - RNG1 0x10, DAT1 0x14; RNG2 0x20, DAT2 0x24.
 * The block's clock is the clock manager's PWM clock (the cprman node its
 * "clocks" names): CM_PWMCTL 0xa0 (SRC, bits 3:0, 1: the oscillator; ENAB
 * bit 4; KILL bit 5; BUSY bit 7) and CM_PWMDIV 0xa4 (DIVI, bits 23:12),
 * each written with the password 0x5a000000. It runs from the oscillator
 * (the cprman's first parent clock's clock-frequency, 54 MHz) divided by
 * the whole number nearest to reaching the node's assigned-clock-rates
 * (50 MHz: so undivided, 54 MHz); a clock already running from the
 * oscillator (the other block set it) is taken as it is, at its divider's
 * rate. A state's range and duty are written one after the other while the
 * channel runs, so a change can make one mixed period (RP1 has no such
 * gap: SET_UPDATE). Nothing else here uses that clock: the
 * firmware's analog audio would, through VCHIQ, which Blueberry Pie OS
 * does not have.
 */

#include <IOKit/IOLib.h>

#include "PiePWMFamily.h"
#include <pie/PieGPIOKernel.h>
#include "PiePWMClock.h"

enum {
	PWM_CTL = 0x00,
	PWM_PWEN = 1U << 0, PWM_MODE = 1U << 1, PWM_SBIT = 1U << 3, PWM_POLA = 1U << 4, PWM_USEF = 1U << 5,
	PWM_MSEN = 1U << 7,
	CM_PASSWORD = 0x5a000000,
	CM_PWMCTL = 0xa0, CM_SRC = 0xf, CM_SRC_OSC = 1, CM_ENAB = 1U << 4, CM_KILL = 1U << 5, CM_BUSY = 1U << 7,
	CM_PWMDIV = 0xa4, CM_DIVI_SHIFT = 12, CM_DIVI_MAX = 0xfff,
};

static inline unsigned PWM_RNG(unsigned ch) { return 0x10 + 0x10 * ch; }
static inline unsigned PWM_DAT(unsigned ch) { return 0x14 + 0x10 * ch; }
static inline uint32_t PWM_BITS(unsigned ch, uint32_t bits) { return bits << (8 * ch); }

class PiePWMBCM2835 : public PiePWMController
{
	OSDeclareDefaultStructors(PiePWMBCM2835);

public:
	virtual void free(void) APPLE_KEXT_OVERRIDE;

protected:
	virtual bool hwStart(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void hwGet(unsigned ch, uint32_t *period, uint32_t *duty, bool *enabled, bool *inversed) APPLE_KEXT_OVERRIDE;
	virtual void hwSet(unsigned ch, uint32_t period, uint32_t duty, bool enabled, bool inversed) APPLE_KEXT_OVERRIDE;
	virtual const char *hwDescription(void) APPLE_KEXT_OVERRIDE { return "bcm2835-pwm"; }
	virtual const char *hwCompatible(void) APPLE_KEXT_OVERRIDE { return "brcm,bcm2835-pwm"; }

private:
	IOMemoryMap *fMap;
	volatile uint32_t *fRegs;

	uint32_t rd(unsigned off) { return fRegs[off / 4]; }
	void wr(unsigned off, uint32_t v) { fRegs[off / 4] = v; }
	bool setClock(IOService *provider);
};

OSDefineMetaClassAndStructors(PiePWMBCM2835, PiePWMController);

/* The clock manager's PWM clock is both blocks': one sets it at a time (a short spin: no allocation). */
static volatile UInt32 sClockBusy;

/* The clock manager's PWM clock: off (killed if it will not stop), the oscillator divided, on. */
bool
PiePWMBCM2835::setClock(IOService *provider)
{
	uint32_t cprman = 0, osc = 0, oscHz = 0, wantHz = 50000000;
	if (!PiePWMCell(provider, "clocks", 0, &cprman)) {
		IOLog("%s: no clock in the device tree\n", getName());
		return false;
	}
	PiePWMCell(provider, "assigned-clock-rates", 0, &wantHz);
	IORegistryEntry *cprmanNode = PieGPIOCopyNodeForPHandle(cprman);
	IORegistryEntry *oscNode = cprmanNode != NULL && PiePWMCell(cprmanNode, "clocks", 0, &osc) ?
	    PieGPIOCopyNodeForPHandle(osc) : NULL;
	if (oscNode != NULL) {
		PiePWMCell(oscNode, "clock-frequency", 0, &oscHz);
	}
	OSSafeReleaseNULL(oscNode);
	OSSafeReleaseNULL(cprmanNode);
	IOService *nub = PiePWMNubForPHandle(cprman);
	IOMemoryMap *map = nub != NULL ? nub->mapDeviceMemoryWithIndex(0, kIOMapInhibitCache) : NULL;
	OSSafeReleaseNULL(nub);
	if (oscHz == 0 || wantHz == 0 || map == NULL || map->getLength() < CM_PWMDIV + 4) {
		IOLog("%s: cannot find its clock (the oscillator's rate %u, the clock manager %s)\n", getName(), oscHz,
		    map != NULL ? "mapped" : "not mapped");
		OSSafeReleaseNULL(map);
		return false;
	}
	volatile uint32_t *cm = (volatile uint32_t *)map->getVirtualAddress();
	/* Both blocks run from this one clock: set once, the other block takes it as it is. */
	while (!OSCompareAndSwap(0, 1, &sClockBusy)) {
		IODelay(10);
	}
	uint32_t ctl = cm[CM_PWMCTL / 4], divider = cm[CM_PWMDIV / 4];
	if (ctl & CM_ENAB) {
		uint32_t rate = PiePWMBCMClockHz(ctl, divider, oscHz);
		OSCompareAndSwap(1, 0, &sClockBusy);
		map->release();
		if (rate == 0) {
			IOLog("%s: unsupported live shared PWM clock; left unchanged\n", getName());
			return false;
		}
		fClockHz = rate;
		return true;
	}
	uint32_t divi = (oscHz + wantHz / 2) / wantHz;
	divi = divi < 1 ? 1 : divi > CM_DIVI_MAX ? CM_DIVI_MAX : divi;
	cm[CM_PWMCTL / 4] = CM_PASSWORD | (cm[CM_PWMCTL / 4] & ~(0xff000000U | CM_ENAB));
	for (unsigned i = 0; i < 100 && (cm[CM_PWMCTL / 4] & CM_BUSY); i++) {
		IODelay(10);
	}
	if (cm[CM_PWMCTL / 4] & CM_BUSY) {
		cm[CM_PWMCTL / 4] = CM_PASSWORD | CM_KILL;
		for (unsigned i = 0; i < 100 && (cm[CM_PWMCTL / 4] & CM_BUSY); i++) {
			IODelay(10);
		}
	}
	if (cm[CM_PWMCTL / 4] & CM_BUSY) {
		OSCompareAndSwap(1, 0, &sClockBusy);
		map->release();
		IOLog("%s: shared PWM clock did not stop; divider left unchanged\n", getName());
		return false;
	}
	cm[CM_PWMDIV / 4] = CM_PASSWORD | divi << CM_DIVI_SHIFT;
	cm[CM_PWMCTL / 4] = CM_PASSWORD | CM_SRC_OSC;
	cm[CM_PWMCTL / 4] = CM_PASSWORD | CM_SRC_OSC | CM_ENAB;
	for (unsigned i = 0; i < 100 && !(cm[CM_PWMCTL / 4] & CM_BUSY); i++) {
		IODelay(10);
	}
	bool started = (cm[CM_PWMCTL / 4] & CM_BUSY) != 0;
	if (!started) {
		cm[CM_PWMCTL / 4] = CM_PASSWORD | CM_SRC_OSC;
	}
	OSCompareAndSwap(1, 0, &sClockBusy);
	map->release();
	fClockHz = started ? oscHz / divi : 0;
	return started;
}

bool
PiePWMBCM2835::hwStart(IOService *provider)
{
	fMap = provider->mapDeviceMemoryWithIndex(0, kIOMapInhibitCache);
	if (fMap == NULL || fMap->getLength() < PWM_DAT(1) + 4) {
		IOLog("%s: cannot map its registers\n", getName());
		return false;
	}
	fRegs = (volatile uint32_t *)fMap->getVirtualAddress();
	if (!setClock(provider)) {
		return false;
	}
	fChannels = 2;
	fMaxTicks = UINT32_MAX;
	return true;
}

void
PiePWMBCM2835::free(void)
{
	OSSafeReleaseNULL(fMap);
	PiePWMController::free();
}

void
PiePWMBCM2835::hwGet(unsigned ch, uint32_t *period, uint32_t *duty, bool *enabled, bool *inversed)
{
	uint32_t ctl = rd(PWM_CTL);
	*period = rd(PWM_RNG(ch));
	*duty = rd(PWM_DAT(ch));
	*enabled = (ctl & PWM_BITS(ch, PWM_PWEN)) != 0;
	*inversed = (ctl & PWM_BITS(ch, PWM_POLA)) != 0;
}

void
PiePWMBCM2835::hwSet(unsigned ch, uint32_t period, uint32_t duty, bool enabled, bool inversed)
{
	wr(PWM_RNG(ch), period);
	wr(PWM_DAT(ch), duty);
	uint32_t ctl = rd(PWM_CTL) & ~PWM_BITS(ch, 0xff);
	ctl |= PWM_BITS(ch, PWM_MSEN | (inversed ? PWM_POLA : 0) | (enabled ? PWM_PWEN : 0));
	wr(PWM_CTL, ctl);
}
