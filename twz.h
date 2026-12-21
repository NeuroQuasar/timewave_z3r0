/**
 * @file twz.h
 * @brief Shared Timewave Zero calculation core.
 *
 * All programs in this project use this one implementation of the
 * timewave function, so they produce identical values.
 *
 * Public domain (Unlicense). See LICENSE.
 */
#ifndef TWZ_H
#define TWZ_H

#include <stdint.h>

#define TWZ_VERSION        "2.1.0"

#define TWZ_NUM_SETS        4    /**< Number of built-in number sets      */
#define TWZ_NUM_DATA_POINTS 384  /**< Data points per number set          */
#define TWZ_WF_DEFAULT      64   /**< Default wave factor                 */
#define TWZ_WF_MIN          2
#define TWZ_WF_MAX          10000

/** Indices of the built-in number sets. */
enum twz_set {
	TWZ_SET_KELLEY  = 0,   /**< McKenna/Kelley original, with half-twist */
	TWZ_SET_WATKINS = 1,   /**< Watkins: half-twist removed              */
	TWZ_SET_SHELIAK = 2,   /**< Sheliak (John Sheliak's revision)        */
	TWZ_SET_HUANGTI = 3    /**< Huang Ti (no half-twist)                 */
};

/** The 384-point number sets (from DATA/DATA.TW1..4). */
extern const int64_t twz_data[TWZ_NUM_SETS][TWZ_NUM_DATA_POINTS];

/** Human readable set names ("Kelley", "Watkins", ...). */
extern const char *const twz_set_name[TWZ_NUM_SETS];

/** Short, lowercase set keys usable on the command line. */
extern const char *const twz_set_key[TWZ_NUM_SETS];

/** Calculation context. Initialise with twz_init(). Read-only afterwards,
 *  so one context may safely be shared between threads. */
typedef struct {
	long double wave_factor;
	long double max_w[TWZ_NUM_SETS];   /**< largest data value per set */
	int legacy_stop;  /**< 1 = original stopping rule (stops the fine-scale
	                       series at the first zero term); reproduces
	                       pre-2.0 output, but is less accurate */
} twz_ctx;

/** Initialise a context. Returns 0 on success, -1 on a bad wave factor. */
int twz_init(twz_ctx *ctx, int64_t wave_factor);

/** Piecewise-linear interpolation of a number set, periodic with
 *  period 384, defined for every real y (including negative values). */
long double twz_v(long double y, int set);

/**
 * Value of the timewave.
 * @param ctx context from twz_init()
 * @param x   days to the zero point; positive = before, negative = after.
 * @param set number set index (0..TWZ_NUM_SETS-1)
 */
long double twz_value(const twz_ctx *ctx, long double x, int set);

/* ---------- Helpers shared by the command line programs ---------- */

/** Parse a set list such as "kelley,watkins" or "k,w,s,h" or "all"
 *  into a bit mask. Returns 0 on error. */
unsigned twz_parse_sets(const char *s);

/** Parse a strict floating point number. Returns 0 on success. */
int twz_parse_ld(const char *s, long double *out);

/** Parse a strict integer. Returns 0 on success. */
int twz_parse_i64(const char *s, int64_t *out);

/** Parse an ISO-8601 UTC date/time: YYYY-MM-DD[(T| )HH:MM[:SS[.fff]]][Z]
 *  into days since 1970-01-01T00:00Z. Returns 0 on success. */
int twz_parse_date(const char *s, long double *days_since_epoch);

/** Format days since the Unix epoch as YYYY-MM-DDTHH:MM:SSZ. */
void twz_format_date(long double days_since_epoch, char *buf, unsigned len);

/** True if a command-line argument is an option ("-x", "--xyz") rather
 *  than a (possibly negative) number such as "-2" or "-.5". */
static inline int twz_is_option(const char *a)
{
	return a[0] == '-' && a[1] != 0 &&
	       !((a[1] >= '0' && a[1] <= '9') || a[1] == '.');
}

/** Significant digits that long double can faithfully print. */
int twz_default_digits(void);

/** The traditional zero date: 2012-12-21T11:11:00Z (days since epoch). */
long double twz_default_zero(void);

#endif /* TWZ_H */
