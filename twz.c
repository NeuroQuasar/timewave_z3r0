/**
 * @file twz.c
 * @brief Shared Timewave Zero calculation core.
 *
 * Based on the timewave program by Peter Meyer (1998), as ported to
 * Linux by John A Phelps. Reworked into a single shared, thread-safe
 * implementation.
 *
 * Fixes relative to the earlier per-program copies:
 *  - after the zero point (negative x) the data index went negative and
 *    read outside the number-set arrays; the number sets are now
 *    treated as periodic over all reals;
 *  - the fixed 64-entry powers[] table was indexed past its end by the
 *    fine-scale loop (it ran up to 1,000,002); powers are now computed
 *    on the fly;
 *  - fmod()/floor() (double precision) were applied to long double
 *    values, discarding the extra precision; fmodl()/floorl() are used;
 *  - the fine-scale series stopped at the first zero-valued term rather
 *    than when the remaining terms can no longer change the result.
 *
 * Public domain (Unlicense). See LICENSE.
 */
#include "twz.h"

#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const int64_t twz_data[TWZ_NUM_SETS][TWZ_NUM_DATA_POINTS] = {
	{
#include "DATA/DATA.TW1"   /* Kelley: half-twist */
	},
	{
#include "DATA/DATA.TW2"   /* Watkins: no half-twist */
	},
	{
#include "DATA/DATA.TW3"   /* Sheliak */
	},
	{
#include "DATA/DATA.TW4"   /* Huang Ti: no half-twist */
	}
};

const char *const twz_set_name[TWZ_NUM_SETS] = {
	"Kelley", "Watkins", "Sheliak", "Huang Ti"
};

const char *const twz_set_key[TWZ_NUM_SETS] = {
	"kelley", "watkins", "sheliak", "huangti"
};

int twz_init(twz_ctx *ctx, int64_t wave_factor)
{
	int s, i;

	if (wave_factor < TWZ_WF_MIN || wave_factor > TWZ_WF_MAX)
		return -1;

	ctx->wave_factor = (long double)wave_factor;
	ctx->legacy_stop = 0;
	for (s = 0; s < TWZ_NUM_SETS; s++) {
		int64_t m = 0;
		for (i = 0; i < TWZ_NUM_DATA_POINTS; i++)
			if (twz_data[s][i] > m)
				m = twz_data[s][i];
		ctx->max_w[s] = (long double)m;
	}
	return 0;
}

long double twz_v(long double y, int set)
{
	const int64_t *w = twz_data[set];
	long double fl = floorl(y);
	long double z  = y - fl;
	long double m  = fmodl(fl, (long double)TWZ_NUM_DATA_POINTS);
	int i, j;

	if (m < 0)
		m += TWZ_NUM_DATA_POINTS;
	i = (int)m;
	if (i >= TWZ_NUM_DATA_POINTS) /* guard against rounding at the edge */
		i = 0;
	j = (i + 1) % TWZ_NUM_DATA_POINTS;

	if (z == 0.0L)
		return (long double)w[i];
	return (long double)(w[j] - w[i]) * z + (long double)w[i];
}

long double twz_value(const twz_ctx *ctx, long double x, int set)
{
	const long double wf = ctx->wave_factor;
	long double sum = 0.0L, p, ax, tail;
	long double wf3 = wf * wf * wf;

	if (x == 0.0L || !isfinite(x))
		return x == 0.0L ? 0.0L : NAN;

	ax = fabsl(x);

	/* Coarse scales: sum over i >= 0 with wf^i <= |x| of wf^i * v(x / wf^i) */
	for (p = 1.0L; ax >= p && isfinite(p); p *= wf)
		sum += twz_v(x / p, set) * p;

	/* Fine scales: sum over i >= 1 of v(x * wf^i) / wf^i.
	 * Every v() lies in [0, max_w], so after adding the term for wf^i the
	 * remaining tail is at most max_w / (wf^i * (wf - 1)). Stop once that
	 * bound cannot change the sum, or x * wf^i is no longer finite. */
	for (p = wf; ; p *= wf) {
		long double xp = x * p, last = sum;
		if (!isfinite(xp) || !isfinite(p))
			break;
		sum += twz_v(xp, set) / p;
		if (ctx->legacy_stop) {
			/* Meyer's original rule: keep going while the sum is
			 * still zero or still growing. */
			if (sum != 0.0L && !(sum > last))
				break;
			continue;
		}
		tail = ctx->max_w[set] / (p * (wf - 1.0L));
		if (tail == 0.0L || tail < sum * (LDBL_EPSILON / 8.0L))
			break;
	}

	/* Dividing by wf^3 gives values consistent with the Apple ][
	 * version and provides more convenient y-axis labels. */
	return sum / wf3;
}

/* ------------------------------------------------------------------ */

unsigned twz_parse_sets(const char *s)
{
	unsigned mask = 0;
	char buf[256], *tok, *save = NULL;
	int i;

	if (!s || strlen(s) >= sizeof buf)
		return 0;
	strcpy(buf, s);
	for (i = 0; buf[i]; i++)
		buf[i] = (char)tolower((unsigned char)buf[i]);

	for (tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
		int found = 0;
		if (!strcmp(tok, "all")) {
			mask |= (1u << TWZ_NUM_SETS) - 1;
			continue;
		}
		for (i = 0; i < TWZ_NUM_SETS; i++) {
			if (!strcmp(tok, twz_set_key[i]) ||
			    (tok[0] == twz_set_key[i][0] && tok[1] == 0) ||
			    (tok[0] - '1' == i && tok[1] == 0) ||
			    (i == TWZ_SET_HUANGTI && !strcmp(tok, "huang-ti"))) {
				mask |= 1u << i;
				found = 1;
			}
		}
		if (!found)
			return 0;
	}
	return mask;
}

int twz_parse_ld(const char *s, long double *out)
{
	char *end;
	long double v;

	if (!s || !*s)
		return -1;
	errno = 0;
	v = strtold(s, &end);
	if (errno || end == s || *end || !isfinite(v))
		return -1;
	*out = v;
	return 0;
}

int twz_parse_i64(const char *s, int64_t *out)
{
	char *end;
	long long v;

	if (!s || !*s)
		return -1;
	errno = 0;
	v = strtoll(s, &end, 10);
	if (errno || end == s || *end)
		return -1;
	*out = (int64_t)v;
	return 0;
}

/* Days since 1970-01-01 for a proleptic Gregorian date
 * (H. Hinnant's days_from_civil algorithm). */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
	int64_t era;
	unsigned yoe, doy, doe;

	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = (unsigned)(y - era * 400);
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int64_t *y, unsigned *m, unsigned *d)
{
	int64_t era;
	unsigned doe, yoe, doy, mp;

	z += 719468;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = (unsigned)(z - era * 146097);
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp  = (5 * doy + 2) / 153;
	*d  = doy - (153 * mp + 2) / 5 + 1;
	*m  = mp < 10 ? mp + 3 : mp - 9;
	*y  = (int64_t)yoe + era * 400 + (*m <= 2);
}

int twz_parse_date(const char *s, long double *out)
{
	int y, mo, d, h = 0, mi = 0, n = 0, consumed = 0;
	double sec = 0.0;
	static const int mdays[] = {31,29,31,30,31,30,31,31,30,31,30,31};
	const char *p;

	if (!s)
		return -1;
	if (sscanf(s, "%d-%d-%d%n", &y, &mo, &d, &consumed) != 3)
		return -1;
	p = s + consumed;
	if (*p == 'T' || *p == 't' || *p == ' ') {
		n = 0;
		if (sscanf(p + 1, "%d:%d%n", &h, &mi, &n) != 2)
			return -1;
		p += 1 + n;
		if (*p == ':') {
			n = 0;
			if (sscanf(p + 1, "%lf%n", &sec, &n) != 1)
				return -1;
			p += 1 + n;
		}
	}
	if (*p == 'Z' || *p == 'z')
		p++;
	if (*p)
		return -1;
	if (mo < 1 || mo > 12 || d < 1 || d > mdays[mo - 1] ||
	    h < 0 || h > 23 || mi < 0 || mi > 59 || sec < 0 || sec >= 61)
		return -1;
	/* Feb 29 in a non-leap year */
	if (mo == 2 && d == 29 && !((y % 4 == 0 && y % 100 != 0) || y % 400 == 0))
		return -1;

	*out = (long double)days_from_civil(y, (unsigned)mo, (unsigned)d)
	     + ((long double)h * 3600.0L + (long double)mi * 60.0L + (long double)sec) / 86400.0L;
	return 0;
}

void twz_format_date(long double days, char *buf, unsigned len)
{
	int64_t y, whole;
	unsigned m, d;
	long double secs;
	int64_t s;

	/* Round to the nearest second first so 23:59:59.9999 rolls over. */
	secs  = roundl(days * 86400.0L);
	whole = (int64_t)floorl(secs / 86400.0L);
	s     = (int64_t)(secs - (long double)whole * 86400.0L);
	civil_from_days(whole, &y, &m, &d);
	snprintf(buf, len, "%04lld-%02u-%02uT%02d:%02d:%02dZ",
	         (long long)y, m, d, (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
}

long double twz_default_zero(void)
{
	long double z = 0;
	twz_parse_date("2012-12-21T11:11:00Z", &z);
	return z;
}

int twz_default_digits(void)
{
	return LDBL_DIG;
}
