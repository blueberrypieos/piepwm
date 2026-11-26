/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 *
 * PiePWMRP1: the Raspberry Pi 5's PWM blocks, RP1's (raspberrypi,rp1-pwm):
 * pwm0 (the header's GPIO12, 13, 18 and 19: channels 0-3) and pwm1 (the
 * fan's, GPIO45, which PIEThermal drives). Four channels, as the RP1
 * peripherals datasheet describes them and PIEThermal drives them:
 * - GLOBAL_CTRL 0x000: bit n enables channel n; bit 31 (SET_UPDATE) makes
 *   what was written take, together, at the end of each channel's period;
 * - per channel, 16 bytes apart from 0x014: CTRL (mode, bits 2:0, 1:
 *   trailing-edge mark/space; bit 3 inverts the output; bit 8 keeps the
 *   last value where the FIFO would pop), RANGE 0x018 (the period, in
 *   ticks) and DUTY 0x020 (the ticks high).
 * The block's clock (clk_pwm0 or clk_pwm1, in RP1's clock block: CTRL,
 * DIV_INT, DIV_FRAC) runs from the 50 MHz crystal undivided: 20 ns ticks.
 */

#include <IOKit/IOLib.h>

#include "PiePWMFamily.h"

enum {
	PWM_GLOBAL_CTRL = 0x000, PWM_SET_UPDATE = 1U << 31,
	PWM_CTRL_MODE = 7U << 0, PWM_CTRL_MODE_MS = 1U << 0, PWM_CTRL_INVERT = 1U << 3, PWM_CTRL_FIFO_POP_MASK = 1U << 8,
	CLK_CTRL_ENABLE = 1U << 11, CLK_CTRL_AUXSRC = 0x1fU << 5, CLK_AUXSRC_XOSC = 2,
	CLK_XOSC_HZ = 50000000,
};

static inline unsigned PWM_CTRL(unsigned ch) { return 0x14 + 16 * ch; }
static inline unsigned PWM_RANGE(unsigned ch) { return 0x18 + 16 * ch; }
static inline unsigned PWM_DUTY(unsigned ch) { return 0x20 + 16 * ch; }

/* RP1's PWM blocks and their clocks' registers in its clock block, by the blocks' distance apart. */
static const struct {
	uint64_t pwmFromClocks;
	unsigned clockRegs;
	const char *name;
} sClocks[] = {
	{ 0x98000 - 0x18000, 0x74, "pwm0" },    /* clk_pwm0 */
	{ 0x9c000 - 0x18000, 0x84, "pwm1" },    /* clk_pwm1 */
};

class PiePWMRP1 : public PiePWMController
{
	OSDeclareDefaultStructors(PiePWMRP1);

public:
	virtual void free(void) APPLE_KEXT_OVERRIDE;

protected:
	virtual bool hwStart(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void hwGet(unsigned ch, uint32_t *period, uint32_t *duty, bool *enabled, bool *inversed) APPLE_KEXT_OVERRIDE;
	virtual void hwSet(unsigned ch, uint32_t period, uint32_t duty, bool enabled, bool inversed) APPLE_KEXT_OVERRIDE;
	virtual const char *hwDescription(void) APPLE_KEXT_OVERRIDE { return fDescription; }
	virtual const char *hwCompatible(void) APPLE_KEXT_OVERRIDE { return "raspberrypi,rp1-pwm"; }

private:
	IOMemoryMap *fMap;
	volatile uint32_t *fRegs;
	char fDescription[16];

	uint32_t rd(unsigned off) { return fRegs[off / 4]; }
	void wr(unsigned off, uint32_t v) { fRegs[off / 4] = v; }
};

OSDefineMetaClassAndStructors(PiePWMRP1, PiePWMController);

bool
PiePWMRP1::hwStart(IOService *provider)
{
	fMap = provider->mapDeviceMemoryWithIndex(0, kIOMapInhibitCache);
	if (fMap == NULL || fMap->getLength() < PWM_DUTY(3) + 4) {
		IOLog("%s: cannot map its registers\n", getName());
		return false;
	}
	fRegs = (volatile uint32_t *)fMap->getVirtualAddress();

	/* Its clock: the crystal, undivided. */
	uint32_t clockPHandle = 0;
	IOService *clockNub = PiePWMCell(provider, "clocks", 0, &clockPHandle) ? PiePWMNubForPHandle(clockPHandle) : NULL;
	IOMemoryMap *clockMap = clockNub != NULL ? clockNub->mapDeviceMemoryWithIndex(0, kIOMapInhibitCache) : NULL;
	int which = -1;
	if (clockMap != NULL) {
		uint64_t distance = fMap->getPhysicalAddress() - clockMap->getPhysicalAddress();
		for (unsigned i = 0; i < sizeof(sClocks) / sizeof(sClocks[0]); i++) {
			if (sClocks[i].pwmFromClocks == distance) {
				which = (int)i;
			}
		}
	}
	if (which >= 0 && clockMap->getLength() < sClocks[which].clockRegs + 3 * sizeof(uint32_t)) {
		which = -1;
	}
	if (which >= 0) {
		volatile uint32_t *clk = (volatile uint32_t *)(clockMap->getVirtualAddress() + sClocks[which].clockRegs);
		clk[0] &= ~CLK_CTRL_ENABLE;
		clk[0] = (clk[0] & ~CLK_CTRL_AUXSRC) | CLK_AUXSRC_XOSC << 5;
		clk[1] = 1;     /* DIV_INT */
		clk[2] = 0;     /* DIV_FRAC */
		clk[0] |= CLK_CTRL_ENABLE;
		snprintf(fDescription, sizeof(fDescription), "rp1 %s", sClocks[which].name);
	}
	OSSafeReleaseNULL(clockMap);
	OSSafeReleaseNULL(clockNub);
	if (which < 0) {
		IOLog("%s: its clock is not one it knows (RP1's clk_pwm0 or clk_pwm1); not driven\n", getName());
		return false;
	}
	fClockHz = CLK_XOSC_HZ;
	fChannels = 4;
	fMaxTicks = UINT32_MAX;
	return true;
}

void
PiePWMRP1::free(void)
{
	OSSafeReleaseNULL(fMap);
	PiePWMController::free();
}

void
PiePWMRP1::hwGet(unsigned ch, uint32_t *period, uint32_t *duty, bool *enabled, bool *inversed)
{
	*period = rd(PWM_RANGE(ch));
	*duty = rd(PWM_DUTY(ch));
	*enabled = (rd(PWM_GLOBAL_CTRL) & (1U << ch)) != 0;
	*inversed = (rd(PWM_CTRL(ch)) & PWM_CTRL_INVERT) != 0;
}

void
PiePWMRP1::hwSet(unsigned ch, uint32_t period, uint32_t duty, bool enabled, bool inversed)
{
	uint32_t ctrl = rd(PWM_CTRL(ch)) & ~(PWM_CTRL_MODE | PWM_CTRL_INVERT);
	wr(PWM_CTRL(ch), ctrl | PWM_CTRL_FIFO_POP_MASK | PWM_CTRL_MODE_MS | (inversed ? PWM_CTRL_INVERT : 0));
	wr(PWM_RANGE(ch), period);
	wr(PWM_DUTY(ch), duty);
	uint32_t global = rd(PWM_GLOBAL_CTRL) & ~PWM_SET_UPDATE;
	global = enabled ? global | 1U << ch : global & ~(1U << ch);
	wr(PWM_GLOBAL_CTRL, global);
	wr(PWM_GLOBAL_CTRL, global | PWM_SET_UPDATE);
}
