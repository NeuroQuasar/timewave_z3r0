/**
 * @file twz-point.c
 * @brief Calculate the value of the timewave at one or more points.
 *
 * Original author: Peter Meyer (last mod. 1998-01-05).
 * Ported to Linux by John A Phelps (2009, 2019).
 * Rewritten on the shared twz core (2.0): dates, set selection,
 * CSV output, correct values after the zero point.
 *
 * Public domain (Unlicense). See LICENSE.
 */
#include "twz.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(FILE *o)
{
	fprintf(o,
"Usage: twz-point [options] POINT [POINT ...]\n"
"\n"
"Calculate the value of the timewave at each POINT. A POINT is either\n"
"  a number of days to the zero point (positive = before, negative = after),\n"
"  or a UTC date/time: YYYY-MM-DD[THH:MM[:SS]][Z]\n"
"\n"
"Options:\n"
"  -w, --wave-factor N   wave factor, %d-%d (default %d); 'wf=N' also accepted\n"
"  -s, --sets LIST       number sets: kelley,watkins,sheliak,huangti | k,w,s,h | all\n"
"  -z, --zero DATE       zero point date (default 2012-12-21T11:11:00Z)\n"
"  -p, --precision N     significant digits to print (default %d)\n"
"  -c, --csv             print CSV rows instead of text\n"
"      --legacy          use the original (pre-2.0) series stopping rule\n"
"  -h, --help            show this help\n"
"  -V, --version         show version\n"
"\n"
"Examples:\n"
"  twz-point 2 1e-12 -20.5 wf=6\n"
"  twz-point -s kelley,watkins 1945-08-06T08:15\n",
	TWZ_WF_MIN, TWZ_WF_MAX, TWZ_WF_DEFAULT, twz_default_digits());
}

static void die(const char *msg, const char *arg)
{
	fprintf(stderr, "twz-point: %s%s%s\n", msg, arg ? ": " : "", arg ? arg : "");
	fprintf(stderr, "Try 'twz-point --help'.\n");
	exit(2);
}

static const char *need_arg(int argc, char **argv, int *i)
{
	if (*i + 1 >= argc)
		die("missing argument for option", argv[*i]);
	return argv[++*i];
}

int main(int argc, char *argv[])
{
	twz_ctx ctx;
	int64_t wf = TWZ_WF_DEFAULT;
	unsigned sets = (1u << TWZ_NUM_SETS) - 1;
	long double zero = twz_default_zero();
	int digits = twz_default_digits(), csv = 0, legacy = 0;
	int i, s, npoints = 0;
	char **points = calloc((size_t)argc, sizeof *points);

	if (!points)
		return 1;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		int64_t n;

		if (!strncmp(a, "wf=", 3) || !strncmp(a, "WF=", 3)) {
			if (twz_parse_i64(a + 3, &wf))
				die("invalid wave factor", a);
		} else if (!twz_is_option(a)) {
			points[npoints++] = argv[i];
		} else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
			usage(stdout);
			return 0;
		} else if (!strcmp(a, "-V") || !strcmp(a, "--version")) {
			printf("twz-point %s\n", TWZ_VERSION);
			return 0;
		} else if (!strcmp(a, "-w") || !strcmp(a, "--wave-factor")) {
			if (twz_parse_i64(need_arg(argc, argv, &i), &wf))
				die("invalid wave factor", argv[i]);
		} else if (!strcmp(a, "-s") || !strcmp(a, "--sets")) {
			if (!(sets = twz_parse_sets(need_arg(argc, argv, &i))))
				die("invalid set list", argv[i]);
		} else if (!strcmp(a, "-z") || !strcmp(a, "--zero")) {
			if (twz_parse_date(need_arg(argc, argv, &i), &zero))
				die("invalid zero date", argv[i]);
		} else if (!strcmp(a, "-p") || !strcmp(a, "--precision")) {
			if (twz_parse_i64(need_arg(argc, argv, &i), &n) || n < 1 || n > 40)
				die("invalid precision", argv[i]);
			digits = (int)n;
		} else if (!strcmp(a, "-c") || !strcmp(a, "--csv")) {
			csv = 1;
		} else if (!strcmp(a, "--legacy")) {
			legacy = 1;
		} else {
			die("unknown option", a);
		}
	}

	if (npoints == 0) {
		usage(stderr);
		return 1;
	}
	if (twz_init(&ctx, wf))
		die("wave factor out of range (2-10000)", NULL);
	ctx.legacy_stop = legacy;

	/* validate every point before printing anything */
	for (i = 0; i < npoints; i++) {
		long double tmp;
		if (twz_parse_ld(points[i], &tmp) && twz_parse_date(points[i], &tmp))
			die("not a number or date", points[i]);
	}

	if (csv) {
		printf("dtz,date");
		for (s = 0; s < TWZ_NUM_SETS; s++)
			if (sets & (1u << s))
				printf(",%s", twz_set_name[s]);
		printf("\n");
	} else {
		printf("\nWave factor = %lld\n", (long long)wf);
	}

	for (i = 0; i < npoints; i++) {
		long double dtz, date;
		char datebuf[64];

		if (twz_parse_ld(points[i], &dtz) == 0) {
			date = zero - dtz;
		} else if (twz_parse_date(points[i], &date) == 0) {
			dtz = zero - date;
		} else {
			die("not a number or date", points[i]);
		}
		twz_format_date(date, datebuf, sizeof datebuf);

		if (csv) {
			printf("%.*Lg,%s", digits, dtz, datebuf);
		} else if (dtz >= 0) {
			printf("\nThe value of the timewave %.*Lg days BEFORE the zero point (%s) is\n",
			       digits, dtz, datebuf);
		} else {
			printf("\nThe value of the timewave %.*Lg days AFTER the zero point (%s) is\n",
			       digits, -dtz, datebuf);
		}

		for (s = 0; s < TWZ_NUM_SETS; s++) {
			long double v;
			if (!(sets & (1u << s)))
				continue;
			v = twz_value(&ctx, dtz, s);
			if (csv)
				printf(",%.*Lg", digits, v);
			else
				printf("%.*Lg (%s)\n", digits, v, twz_set_name[s]);
		}
		if (csv)
			printf("\n");
	}

	free(points);
	return 0;
}
