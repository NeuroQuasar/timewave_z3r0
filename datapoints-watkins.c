/**
 * @file datapoints-watkins.c
 * @brief Generate the 384 timewave data points from the King Wen sequence
 *        using Matthew Watkins' closed-form formula.
 *
 * Original author: Peter Meyer, conversion to C of Matthew Watkins'
 * Maple code (last mod. 1996-05-27). Ported to Linux by John A Phelps.
 *
 * 2.0:
 *  - Fixed a misplaced comma in the second abs() term. C parsed it as
 *    the comma operator, silently dropping the "6 * (9 - ...)" part, so
 *    347 of the 384 values printed were wrong.
 *  - The first-order differences h[] are now derived from the King Wen
 *    sequence itself instead of being typed in by hand.
 *  - --no-half-twist removes the (-1)^trunc(...) sign terms (the
 *    "half twist"); this reproduces the Watkins number set exactly.
 *  - --check compares the generated values against the built-in data.
 *
 * With the half twist the formula reproduces DATA/DATA.TW1 (Kelley)
 * exactly; without it, DATA/DATA.TW2 (Watkins) exactly. (Index 119 of
 * DATA.TW1 used to read 22; the formula gives 32, and the file now
 * holds 32.)
 *
 * Public domain (Unlicense). See LICENSE.
 */
#include "twz.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* King Wen sequence, hexagrams 1..64, lines bottom to top (1 = yang). */
static const char *const king_wen[64] = {
	"111111","000000","100010","010001","111010","010111","010000","000010",
	"111011","110111","111000","000111","101111","111101","001000","000100",
	"100110","011001","110000","000011","100101","101001","000001","100000",
	"100111","111001","100001","011110","010010","101101","001110","011100",
	"001111","111100","000101","101000","101011","110101","001010","010100",
	"110001","100011","111110","011111","000110","011000","010110","011010",
	"101110","011101","100100","001001","001011","110100","101100","001101",
	"011011","110110","010011","110010","110011","001100","101010","010101"
};

static int h[64];
static int half_twist = 1;

/* h[i] = number of lines that change between hexagram i and i+1
 * (h[0] == h[64] is the change from hexagram 64 back to 1). */
static void initialize_h(void)
{
	int i, l;
	for (i = 1; i <= 64; i++) {
		const char *a = king_wen[i - 1], *b = king_wen[i % 64];
		int n = 0;
		for (l = 0; l < 6; l++)
			n += a[l] != b[l];
		h[i % 64] = n;
	}
}

static int H(int i)          /* h[i mod 64], for any integer i */
{
	return h[((i % 64) + 64) % 64];
}

static int sign(int i)       /* (-1)^|i|, or 1 with the half twist removed */
{
	if (!half_twist)
		return 1;
	return (abs(i) % 2) ? -1 : 1;
}

static int watkins(int k)
{
	/* C integer division truncates toward zero, matching Maple's trunc. */
	int k3 = k / 3, k6 = k / 6;
	int a =     sign((k - 1) / 32)  * (H(k - 1)  - H(k - 2)  + H(-k)  - H(1 - k))
	      + 3 * sign((k - 3) / 96)  * (H(k3 - 1) - H(k3 - 2) + H(-k3) - H(1 - k3))
	      + 6 * sign((k - 6) / 192) * (H(k6 - 1) - H(k6 - 2) + H(-k6) - H(1 - k6));
	int b =     (9 - H(-k)  - H(k - 1))
	      + 3 * (9 - H(-k3) - H(k3 - 1))
	      + 6 * (9 - H(-k6) - H(k6 - 1));
	return abs(a) + abs(b);
}

static void usage(FILE *o)
{
	fprintf(o,
"Usage: datapoints-watkins [options]\n"
"\n"
"Print the 384 timewave data points produced by Matthew Watkins' formula.\n"
"\n"
"Options:\n"
"  -n, --no-half-twist   omit the half twist (gives the Watkins number set)\n"
"  -c, --check           compare with the built-in data set and report\n"
"                        differences (exit status 1 if any)\n"
"  -1, --one-per-line    print one value per line\n"
"  -h, --help            show this help\n");
}

int main(int argc, char *argv[])
{
	int w[TWZ_NUM_DATA_POINTS];
	int k, i, check = 0, one = 0;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-n") || !strcmp(argv[i], "--no-half-twist"))
			half_twist = 0;
		else if (!strcmp(argv[i], "-c") || !strcmp(argv[i], "--check"))
			check = 1;
		else if (!strcmp(argv[i], "-1") || !strcmp(argv[i], "--one-per-line"))
			one = 1;
		else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
			usage(stdout);
			return 0;
		} else {
			fprintf(stderr, "datapoints-watkins: unknown option: %s\n", argv[i]);
			usage(stderr);
			return 2;
		}
	}

	initialize_h();
	for (k = 0; k < TWZ_NUM_DATA_POINTS; k++)
		w[k] = watkins(k);

	if (check) {
		int set = half_twist ? TWZ_SET_KELLEY : TWZ_SET_WATKINS, diff = 0;
		for (k = 0; k < TWZ_NUM_DATA_POINTS; k++) {
			if (w[k] != twz_data[set][k]) {
				printf("index %3d: formula %3d, %s data set %3lld\n",
				       k, w[k], twz_set_name[set], (long long)twz_data[set][k]);
				diff++;
			}
		}
		printf("%d of %d points match the %s data set.\n",
		       TWZ_NUM_DATA_POINTS - diff, TWZ_NUM_DATA_POINTS, twz_set_name[set]);
		return diff ? 1 : 0;
	}

	if (one) {
		for (k = 0; k < TWZ_NUM_DATA_POINTS; k++)
			printf("%d\n", w[k]);
		return 0;
	}

	/* Same layout as the DATA/DATA.TW* include files. */
	for (k = 0; k < TWZ_NUM_DATA_POINTS; k++) {
		printf("%3d", w[k]);
		if (k < TWZ_NUM_DATA_POINTS - 1)
			printf(",");
		if (!((k + 1) % 10) || k == TWZ_NUM_DATA_POINTS - 1)
			printf("\n");
	}
	return 0;
}
