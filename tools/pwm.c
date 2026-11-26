/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 *
 * pwm: a hardware PWM channel's state (libpiepwm, <piepwm.h>).
 *
 *   pwm list                           the chips: name, channels, clock
 *   pwm get CHIP CHANNEL               period, duty (ns), polarity, on or off
 *   pwm set CHIP CHANNEL [-p NS] [-d NS] [-i | -n] [-e | -E]
 *
 * set changes what it is given and keeps the rest: -p the period, -d the
 * duty (ns), -i inversed, -n normal polarity, -e on, -E off; then prints
 * the state as the hardware has it (rounded to its clock's ticks). CHIP is
 * pwmchipN or N. Exits 0, 1 on an error, 2 on a usage error.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "piepwm.h"

static void __attribute__((noreturn))
usage(void)
{
	fprintf(stderr, "usage: pwm list\n"
	    "       pwm get CHIP CHANNEL\n"
	    "       pwm set CHIP CHANNEL [-p NS] [-d NS] [-i | -n] [-e | -E]\n");
	exit(2);
}

static int
number(const char *s, unsigned long long *v)
{
	char *end;
	errno = 0;
	*v = strtoull(s, &end, 10);
	return *s != '\0' && *end == '\0' && errno == 0 && s[0] != '-';
}

static int
list_one(const char *name, const char *description, unsigned int channels, void *ctx)
{
	(void)ctx;
	struct pie_pwm_chip *chip = pie_pwm_open(name);
	if (chip != NULL) {
		printf("%s\t%u channels\t%u Hz\t%s\n", name, channels, pie_pwm_clock(chip), description);
		pie_pwm_close(chip);
	} else {
		printf("%s\t%u channels\t%s (%s)\n", name, channels, description, strerror(errno));
	}
	return 0;
}

static void
print(const char *chip, unsigned int ch, const struct pie_pwm_state *s)
{
	printf("%s channel %u: period %llu ns, duty %llu ns, %s, %s\n", chip, ch, (unsigned long long)s->period_ns,
	    (unsigned long long)s->duty_ns, s->inversed ? "inversed" : "normal", s->enabled ? "on" : "off");
}

int
main(int argc, char **argv)
{
	if (argc < 2) {
		usage();
	}
	if (strcmp(argv[1], "list") == 0 && argc == 2) {
		return pie_pwm_foreach(list_one, NULL) == 0 ? 0 : 1;
	}
	int set = strcmp(argv[1], "set") == 0;
	if ((!set && strcmp(argv[1], "get") != 0) || argc < 4) {
		usage();
	}
	unsigned long long ch, v;
	if (!number(argv[3], &ch) || ch > 255) {
		usage();
	}
	struct pie_pwm_chip *chip = pie_pwm_open(argv[2]);
	if (chip == NULL) {
		fprintf(stderr, "pwm: %s: %s\n", argv[2], strerror(errno));
		return 1;
	}
	struct pie_pwm_state s;
	if (pie_pwm_get(chip, (unsigned int)ch, &s) != 0) {
		fprintf(stderr, "pwm: %s channel %llu: %s\n", argv[2], ch, strerror(errno));
		return 1;
	}
	if (set) {
		int opt;
		optind = 4;
		while ((opt = getopt(argc, argv, "p:d:ineE")) != -1) {
			switch (opt) {
			case 'p':
			case 'd':
				if (!number(optarg, &v)) {
					usage();
				}
				*(opt == 'p' ? &s.period_ns : &s.duty_ns) = v;
				break;
			case 'i':
			case 'n':
				s.inversed = opt == 'i';
				break;
			case 'e':
			case 'E':
				s.enabled = opt == 'e';
				break;
			default:
				usage();
			}
		}
		if (optind != argc) {
			usage();
		}
		if (pie_pwm_set(chip, (unsigned int)ch, &s) != 0 || pie_pwm_get(chip, (unsigned int)ch, &s) != 0) {
			fprintf(stderr, "pwm: %s channel %llu: %s\n", argv[2], ch, strerror(errno));
			return 1;
		}
	} else if (argc != 4) {
		usage();
	}
	print(pie_pwm_name(chip), (unsigned int)ch, &s);
	pie_pwm_close(chip);
	return 0;
}
