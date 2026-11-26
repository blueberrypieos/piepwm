# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The Blueberry Pie OS Authors
#
# make [KERNEL_DEV=DIR] [PIE_SDK=DIR] [O=DIR] [CFLAGS=FLAGS] [LDFLAGS=FLAGS]
# make install DESTDIR=DIR [O=DIR]
#
# Builds in O:
#   O/kext/piepwm.kext       the PWM family and the BCM2835 and RP1 drivers
#   O/lib/libpiepwm.1.dylib  the library, <piepwm.h>
#   O/tools/pwm              the tool
# KERNEL_DEV is the root blueberry-pie-os-kernel-dev is unpacked in, from
# a kernel that has <pie/rpi.h> and <pie/PieGPIOKernel.h>; PIE_SDK is
# pietoolchain's SDK and O the build directory. CFLAGS and LDFLAGS are
# the target flags for the library and the tool.

PIETOOLCHAIN ?= /usr/lib/pietoolchain
PIE_SDK ?= $(PIETOOLCHAIN)/toolchain/sdk/MacOSX.platform/Developer/SDKs/MacOSX.sdk
KERNEL_DEV ?= /var/lib/pietoolchain/cross-root
O ?= build
override O := $(abspath $(O))
override KERNEL_DEV := $(abspath $(KERNEL_DEV))
override PIE_SDK := $(abspath $(PIE_SDK))

PIE_CC ?= $(PIETOOLCHAIN)/toolchain/bin/cc
TARGET := -arch arm64 -mcpu=generic -mmacosx-version-min=26.5
CFLAGS ?= $(TARGET) -Os -g
LDFLAGS ?= $(TARGET)
SDKDIR := $(O)/sdk
PWM_CFLAGS = $(CFLAGS) -isysroot $(SDKDIR) -std=gnu11 -Wall -Wextra -Werror -I$(CURDIR)/include
PWM_LDFLAGS = $(LDFLAGS) -isysroot $(SDKDIR)
HEADERS := include/piepwm.h include/PiePWMUserClient.h
KEXT_WARNINGS := -Wall -Wextra -Werror -Wno-inconsistent-missing-override -Wno-unused-parameter
DYLIB := $(O)/lib/libpiepwm.1.dylib

all: $(DYLIB) $(O)/tools/pwm kext

$(SDKDIR)/.stamp:
	rm -rf $(SDKDIR)
	mkdir -p $(SDKDIR)
	cp -a $(PIE_SDK)/. $(SDKDIR)/
	set -e; for d in System usr/include usr/lib; do \
		[ -d $(KERNEL_DEV)/$$d ] || continue; \
		mkdir -p $(SDKDIR)/$$d; \
		cp -a $(KERNEL_DEV)/$$d/. $(SDKDIR)/$$d/; \
	done
	touch $@

$(O)/lib/pwm.o: lib/pwm.c $(HEADERS) | $(SDKDIR)/.stamp
	@mkdir -p $(@D)
	PIE_SDKROOT=$(SDKDIR) $(PIE_CC) $(PWM_CFLAGS) -fvisibility=hidden -c lib/pwm.c -o $@

$(DYLIB): $(O)/lib/pwm.o
	PIE_SDKROOT=$(SDKDIR) $(PIE_CC) $(PWM_LDFLAGS) -dynamiclib -install_name /usr/lib/libpiepwm.1.dylib \
		-compatibility_version 1 -current_version 1.0 $< -framework IOKit -framework CoreFoundation -o $@

$(O)/tools/pwm.o: tools/pwm.c $(HEADERS) | $(SDKDIR)/.stamp
	@mkdir -p $(@D)
	PIE_SDKROOT=$(SDKDIR) $(PIE_CC) $(PWM_CFLAGS) -c tools/pwm.c -o $@

$(O)/tools/pwm: $(O)/tools/pwm.o $(DYLIB)
	PIE_SDKROOT=$(SDKDIR) $(PIE_CC) $(PWM_LDFLAGS) $^ -o $@

kext: | $(SDKDIR)/.stamp
	$(MAKE) -C kext -f $(PIETOOLCHAIN)/toolchain/kernel/kext.mk KEXT=piepwm \
		KEXT_SOURCES='PiePWMController.cpp PiePWMRP1.cpp PiePWMBCM2835.cpp' \
		KEXT_OBJ=$(O)/kext KEXT_SDK=$(SDKDIR) \
		KEXT_SYSTEM_DIR=$(KERNEL_DEV)/usr/lib/blueberry-pie-os/kernel \
		KEXT_LDFLAGS='-Wl,-oso_prefix,$(CURDIR)/' \
		KEXT_CXXFLAGS='$(KEXT_WARNINGS) -I$(CURDIR)/include' all

install: all
	install -d $(DESTDIR)/usr/lib/pkgconfig $(DESTDIR)/usr/include $(DESTDIR)/usr/bin \
		$(DESTDIR)/Library/Extensions
	install -m 755 $(DYLIB) $(DESTDIR)/usr/lib/
	ln -sf libpiepwm.1.dylib $(DESTDIR)/usr/lib/libpiepwm.dylib
	install -m 644 $(HEADERS) $(DESTDIR)/usr/include/
	install -m 644 piepwm.pc $(DESTDIR)/usr/lib/pkgconfig/
	install -m 755 $(O)/tools/pwm $(DESTDIR)/usr/bin/
	rm -rf $(DESTDIR)/Library/Extensions/piepwm.kext
	cp -R $(O)/kext/piepwm.kext $(DESTDIR)/Library/Extensions/

clean:
	rm -rf $(O)

.PHONY: all kext install clean
