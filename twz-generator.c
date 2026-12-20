/**
 * @file twz-generator.c
 * @brief Calculate a running timewave over a window, for graphing.
 *
 * Original author: Peter Meyer (last mod. 1998-01-05).
 * Ported to Linux and multithreaded by John A Phelps (2009, 2012, 2019).
 * Rewritten on the shared twz core (2.0):
 *  - one source for twz-generator and twz-generator-threaded
 *    (the threaded build just defaults to using every CPU);
 *  - threads split the rows of the window between them instead of
 *    busy-waiting on one thread per number set, so they scale to any
 *    number of cores and no longer spin at 100% CPU while idle;
 *  - rows are computed as start - k*step (k*step taken in minutes), so the time column no longer
 *    drifts from accumulated rounding error;
 *  - a zero or negative step is rejected (it used to loop forever);
 *  - CSV / TSV / SVG output, set selection, date column, date windows.
 *
 * Public domain (Unlicense). See LICENSE.
 */
#include "twz.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef TWZ_THREADED
#define PROG "twz-generator-threaded"
#define DEFAULT_THREADS 0      /* 0 = one per online CPU */
#else
#define PROG "twz-generator"
#define DEFAULT_THREADS 1
#endif

#define BLOCK_ROWS 4096
#define SVG_MAX_ROWS 5000000

/* Days between row 0 and row k for a step given in minutes. Multiplying
 * k by the step in minutes first is exact for whole-minute steps, so row
 * times don't depend on how a pre-divided step in days rounds (or on
 * whether the compiler fuses the multiply-add). */
#define ROW_DAYS(k, step_min) (((long double)(k) * (step_min)) / 1440.0L)

enum fmt { FMT_CSV, FMT_TSV, FMT_SVG, FMT_LEGACY };

typedef struct {
	const twz_ctx *ctx;
	long double start, step;   /* step in minutes */
	unsigned sets;
	int64_t first, count;      /* row range of the current block   */
	long double *out;          /* count * TWZ_NUM_SETS values       */
	int tid, nthreads;
} job_t;

static void usage(FILE *o)
{
	fprintf(o,
"Usage: " PROG " [options] START AFTER STEP [WF]\n"
"       " PROG " [options] --from DATE --to DATE --step STEP\n"
"       " PROG "                 (no arguments: interactive prompts)\n"
"\n"
"Calculate the running value of the timewave within a window.\n"
"  START  days before the zero point to start at (negative = after)\n"
"  AFTER  days after the zero point to stop at (negative = before)\n"
"  STEP   time step in minutes (> 0)\n"
"  WF     wave factor, %d-%d (default %d)\n"
"\n"
"Options:\n"
"  -w, --wave-factor N   wave factor (alternative to the WF argument)\n"
"  -s, --sets LIST       number sets: kelley,watkins,sheliak,huangti | k,w,s,h | all\n"
"  -f, --format FMT      csv (default), tsv, svg (a plotted graph), legacy\n"
"  -d, --dates           add a UTC date/time column\n"
"  -z, --zero DATE       zero point (default 2012-12-21T11:11:00Z)\n"
"      --from DATE       window start as a date (instead of START)\n"
"      --to DATE         window end as a date (instead of AFTER)\n"
"      --step MINUTES    time step (instead of STEP)\n"
"  -j, --threads N       calculation threads, 0 = all CPUs (default %d)\n"
"  -p, --precision N     significant digits (default %d)\n"
"  -o, --output FILE     write to FILE instead of standard output\n"
"      --title TEXT      SVG graph title\n"
"      --legacy          use the original (pre-2.0) series stopping rule\n"
"  -h, --help            show this help\n"
"  -V, --version         show version\n"
"\n"
"Examples:\n"
"  " PROG " 100 0 0.1 2 > timewave.csv\n"
"  " PROG " -f svg -s kelley,watkins 3650 0 1440 > last-decade.svg\n"
"  " PROG " -d --from 1999-01-01 --to 2001-01-01 --step 720\n",
	TWZ_WF_MIN, TWZ_WF_MAX, TWZ_WF_DEFAULT, DEFAULT_THREADS,
	twz_default_digits());
}

static void die(const char *msg, const char *arg)
{
	fprintf(stderr, PROG ": %s%s%s\n", msg, arg ? ": " : "", arg ? arg : "");
	fprintf(stderr, "Try '" PROG " --help'.\n");
	exit(2);
}

static const char *need_arg(int argc, char **argv, int *i)
{
	if (*i + 1 >= argc)
		die("missing argument for option", argv[*i]);
	return argv[++*i];
}

static long double prompt_ld(const char *q)
{
	long double v;
	fprintf(stderr, "%s", q);
	if (scanf("%Lf", &v) != 1)
		die("invalid input", NULL);
	return v;
}

/* ---------------- calculation ---------------- */

static void *worker(void *arg)
{
	job_t *j = arg;
	int64_t r;
	int s;

	/* Interleave rows so every thread gets a similar mix of cheap
	 * (near zero) and expensive (far from zero) points. */
	for (r = j->tid; r < j->count; r += j->nthreads) {
		long double x = j->start - ROW_DAYS(j->first + r, j->step);
		for (s = 0; s < TWZ_NUM_SETS; s++)
			if (j->sets & (1u << s))
				j->out[r * TWZ_NUM_SETS + s] = twz_value(j->ctx, x, s);
	}
	return NULL;
}

typedef struct {
	pthread_t th[256];
	job_t jobs[256];
	int created[256];
	int n;
} batch_t;

/* Start computing rows [first, first+count) into out. With async set,
 * every share runs on its own thread and this returns immediately;
 * otherwise the last share runs on the calling thread. Any share whose
 * thread cannot be created runs synchronously. Finish with batch_join(). */
static void batch_start(batch_t *b, const twz_ctx *ctx, long double start,
                        long double step, unsigned sets, int64_t first,
                        int64_t count, long double *out, int nthreads, int async)
{
	int t;

	if (nthreads > count)
		nthreads = (int)count;
	if (nthreads < 1)
		nthreads = 1;
	b->n = nthreads;

	for (t = 0; t < nthreads; t++) {
		b->jobs[t] = (job_t){ ctx, start, step, sets, first, count, out, t, nthreads };
		b->created[t] = 0;
		if ((async || t < nthreads - 1) &&
		    pthread_create(&b->th[t], NULL, worker, &b->jobs[t]) == 0)
			b->created[t] = 1;
		else
			worker(&b->jobs[t]);
	}
}

static void batch_join(batch_t *b)
{
	int t;
	for (t = 0; t < b->n; t++)
		if (b->created[t])
			pthread_join(b->th[t], NULL);
	b->n = 0;
}

static void compute_block(const twz_ctx *ctx, long double start, long double step,
                          unsigned sets, int64_t first, int64_t count,
                          long double *out, int nthreads)
{
	batch_t b;
	batch_start(&b, ctx, start, step, sets, first, count, out, nthreads, 0);
	batch_join(&b);
}

/* ---------------- SVG output ---------------- */

static const char *const set_color[TWZ_NUM_SETS] = {
	"#2563eb", "#dc2626", "#059669", "#d97706"
};

static long double nice_step(long double range, int target)
{
	long double raw = range / target, mag, f;
	if (!(raw > 0))
		return 1;
	mag = powl(10.0L, floorl(log10l(raw)));
	f = raw / mag;
	return (f < 1.5L ? 1 : f < 3.5L ? 2 : f < 7.5L ? 5 : 10) * mag;
}

static void xml_escape(FILE *o, const char *s)
{
	for (; *s; s++) {
		switch (*s) {
		case '<': fputs("&lt;", o); break;
		case '>': fputs("&gt;", o); break;
		case '&': fputs("&amp;", o); break;
		case '"': fputs("&quot;", o); break;
		default:  fputc(*s, o);
		}
	}
}

static void write_svg(FILE *o, const long double *vals, int64_t n,
                      long double start, long double step, unsigned sets,
                      int64_t wf, const char *title)
{
	const double W = 1200, H = 640, L = 90, R = 30, T = 60, B = 70;
	const double pw = W - L - R, ph = H - T - B;
	long double end = start - ROW_DAYS(n - 1, step);
	long double ymax = 0, ystep, xstep, t, xlo, xhi;
	int64_t r;
	int s, legend = 0;
	char buf[128];

	for (r = 0; r < n; r++)
		for (s = 0; s < TWZ_NUM_SETS; s++)
			if ((sets & (1u << s)) && vals[r * TWZ_NUM_SETS + s] > ymax)
				ymax = vals[r * TWZ_NUM_SETS + s];
	if (!(ymax > 0))
		ymax = 1;
	ystep = nice_step(ymax, 6);
	ymax  = ceill(ymax / ystep) * ystep;

	/* x axis runs left (earlier, larger DTZ) to right (later). */
	xlo = start; xhi = end;
	if (xlo == xhi)
		xhi = xlo - 1;
#define XPOS(d) (L + (double)(((xlo - (d)) / (xlo - xhi)) * pw))
#define YPOS(v) (T + ph - (double)((v) / ymax * ph))

	fprintf(o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%g\" height=\"%g\" "
	        "viewBox=\"0 0 %g %g\" font-family=\"Helvetica, Arial, sans-serif\" font-size=\"13\">\n"
	        "<rect width=\"100%%\" height=\"100%%\" fill=\"#ffffff\"/>\n", W, H, W, H);

	fprintf(o, "<text x=\"%g\" y=\"32\" font-size=\"18\" font-weight=\"600\" fill=\"#111827\">", L);
	if (title) {
		xml_escape(o, title);
	} else {
		fprintf(o, "Timewave Zero, wave factor %lld", (long long)wf);
	}
	fprintf(o, "</text>\n");

	/* grid + y labels */
	fprintf(o, "<g stroke=\"#e5e7eb\" stroke-width=\"1\">\n");
	for (t = 0; t <= ymax + ystep / 2; t += ystep)
		fprintf(o, "<line x1=\"%g\" y1=\"%.2f\" x2=\"%g\" y2=\"%.2f\"/>\n",
		        L, YPOS(t), L + pw, YPOS(t));
	fprintf(o, "</g>\n<g fill=\"#4b5563\" text-anchor=\"end\">\n");
	for (t = 0; t <= ymax + ystep / 2; t += ystep)
		fprintf(o, "<text x=\"%g\" y=\"%.2f\">%.6Lg</text>\n", L - 8, YPOS(t) + 4, t);
	fprintf(o, "</g>\n");

	/* x ticks */
	xstep = nice_step(fabsl(xlo - xhi), 10);
	fprintf(o, "<g fill=\"#4b5563\" text-anchor=\"middle\">\n");
	{
		long double a = xlo > xhi ? xhi : xlo, b = xlo > xhi ? xlo : xhi;
		for (t = ceill(a / xstep) * xstep; t <= b + xstep * 1e-9L; t += xstep) {
			long double tv = fabsl(t) < xstep * 1e-9L ? 0 : t;
			fprintf(o, "<line x1=\"%.2f\" y1=\"%g\" x2=\"%.2f\" y2=\"%g\" stroke=\"#9ca3af\"/>\n",
			        XPOS(tv), T + ph, XPOS(tv), T + ph + 5);
			fprintf(o, "<text x=\"%.2f\" y=\"%g\">%.6Lg</text>\n", XPOS(tv), T + ph + 20, tv);
		}
	}
	fprintf(o, "</g>\n");
	fprintf(o, "<text x=\"%g\" y=\"%g\" text-anchor=\"middle\" fill=\"#111827\">"
	        "Days to zero point (negative = after)</text>\n", L + pw / 2, H - 18);
	if (xlo >= 0 && xhi <= 0)
		fprintf(o, "<line x1=\"%.2f\" y1=\"%g\" x2=\"%.2f\" y2=\"%g\" stroke=\"#6b7280\" "
		        "stroke-dasharray=\"4 4\"/>\n", XPOS(0.0L), T, XPOS(0.0L), T + ph);
	fprintf(o, "<rect x=\"%g\" y=\"%g\" width=\"%g\" height=\"%g\" fill=\"none\" stroke=\"#9ca3af\"/>\n",
	        L, T, pw, ph);

	/* series: when there are more rows than pixels, keep the min and max
	 * of each pixel column so peaks are not lost. */
	for (s = 0; s < TWZ_NUM_SETS; s++) {
		int64_t cols = (int64_t)pw * 2;
		if (!(sets & (1u << s)))
			continue;
		fprintf(o, "<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"1.5\" "
		        "stroke-linejoin=\"round\" points=\"", set_color[s]);
		if (n <= cols * 2) {
			for (r = 0; r < n; r++) {
				long double x = start - ROW_DAYS(r, step);
				fprintf(o, "%.2f,%.2f ", XPOS(x), YPOS(vals[r * TWZ_NUM_SETS + s]));
			}
		} else {
			int64_t c;
			for (c = 0; c < cols; c++) {
				int64_t a = c * n / cols, b = (c + 1) * n / cols, imin = a, imax = a;
				for (r = a; r < b; r++) {
					if (vals[r * TWZ_NUM_SETS + s] < vals[imin * TWZ_NUM_SETS + s]) imin = r;
					if (vals[r * TWZ_NUM_SETS + s] > vals[imax * TWZ_NUM_SETS + s]) imax = r;
				}
				if (imin > imax) { int64_t k = imin; imin = imax; imax = k; }
				fprintf(o, "%.2f,%.2f ", XPOS(start - ROW_DAYS(imin, step)),
				        YPOS(vals[imin * TWZ_NUM_SETS + s]));
				if (imax != imin)
					fprintf(o, "%.2f,%.2f ", XPOS(start - ROW_DAYS(imax, step)),
					        YPOS(vals[imax * TWZ_NUM_SETS + s]));
			}
		}
		fprintf(o, "\"/>\n");
	}

	/* legend */
	for (s = 0; s < TWZ_NUM_SETS; s++) {
		double lx;
		if (!(sets & (1u << s)))
			continue;
		lx = L + pw - 150 * (double)(__builtin_popcount(sets) - legend);
		fprintf(o, "<rect x=\"%g\" y=\"22\" width=\"14\" height=\"4\" fill=\"%s\"/>"
		        "<text x=\"%g\" y=\"29\" fill=\"#111827\">%s</text>\n",
		        lx, set_color[s], lx + 20, twz_set_name[s]);
		legend++;
	}
	snprintf(buf, sizeof buf, "%lld points", (long long)n);
	fprintf(o, "<text x=\"%g\" y=\"%g\" text-anchor=\"end\" fill=\"#9ca3af\" font-size=\"11\">%s</text>\n",
	        W - R, H - 18, buf);
	fprintf(o, "</svg>\n");
#undef XPOS
#undef YPOS
}

/* ---------------- main ---------------- */

int main(int argc, char *argv[])
{
	twz_ctx ctx;
	int64_t wf = TWZ_WF_DEFAULT, n, first, nthreads = DEFAULT_THREADS, k;
	unsigned sets = (1u << TWZ_NUM_SETS) - 1;
	long double zero = twz_default_zero(), start = 0, end = 0, step = 0, minutes = 0, d;
	int digits = twz_default_digits(), dates = 0, legacy = 0, i, s, npos = 0;
	int have_from = 0, have_to = 0, have_step = 0, have_wf_opt = 0;
	enum fmt fmt = FMT_CSV;
	const char *pos[8], *outfile = NULL, *title = NULL;
	char sep = ',';
	FILE *o = stdout;
	long double *vals;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!twz_is_option(a)) {
			if (npos == 8)
				die("too many arguments", a);
			pos[npos++] = a;
		} else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
			usage(stdout);
			return 0;
		} else if (!strcmp(a, "-V") || !strcmp(a, "--version")) {
			printf(PROG " %s\n", TWZ_VERSION);
			return 0;
		} else if (!strcmp(a, "-w") || !strcmp(a, "--wave-factor")) {
			if (twz_parse_i64(need_arg(argc, argv, &i), &wf))
				die("invalid wave factor", argv[i]);
			have_wf_opt = 1;
		} else if (!strcmp(a, "-s") || !strcmp(a, "--sets")) {
			if (!(sets = twz_parse_sets(need_arg(argc, argv, &i))))
				die("invalid set list", argv[i]);
		} else if (!strcmp(a, "-f") || !strcmp(a, "--format")) {
			const char *f = need_arg(argc, argv, &i);
			if (!strcmp(f, "csv")) fmt = FMT_CSV;
			else if (!strcmp(f, "tsv")) fmt = FMT_TSV;
			else if (!strcmp(f, "svg")) fmt = FMT_SVG;
			else if (!strcmp(f, "legacy")) fmt = FMT_LEGACY;
			else die("unknown format", f);
		} else if (!strcmp(a, "-d") || !strcmp(a, "--dates")) {
			dates = 1;
		} else if (!strcmp(a, "-z") || !strcmp(a, "--zero")) {
			if (twz_parse_date(need_arg(argc, argv, &i), &zero))
				die("invalid zero date", argv[i]);
		} else if (!strcmp(a, "--from")) {
			if (twz_parse_date(need_arg(argc, argv, &i), &start))
				die("invalid date", argv[i]);
			have_from = 1;
		} else if (!strcmp(a, "--to")) {
			if (twz_parse_date(need_arg(argc, argv, &i), &end))
				die("invalid date", argv[i]);
			have_to = 1;
		} else if (!strcmp(a, "--step")) {
			if (twz_parse_ld(need_arg(argc, argv, &i), &minutes))
				die("invalid step", argv[i]);
			have_step = 1;
		} else if (!strcmp(a, "-j") || !strcmp(a, "--threads")) {
			if (twz_parse_i64(need_arg(argc, argv, &i), &nthreads) ||
			    nthreads < 0 || nthreads > 256)
				die("invalid thread count (0-256)", argv[i]);
		} else if (!strcmp(a, "-p") || !strcmp(a, "--precision")) {
			int64_t p;
			if (twz_parse_i64(need_arg(argc, argv, &i), &p) || p < 1 || p > 40)
				die("invalid precision", argv[i]);
			digits = (int)p;
		} else if (!strcmp(a, "-o") || !strcmp(a, "--output")) {
			outfile = need_arg(argc, argv, &i);
		} else if (!strcmp(a, "--title")) {
			title = need_arg(argc, argv, &i);
		} else if (!strcmp(a, "--legacy")) {
			legacy = 1;
		} else {
			die("unknown option", a);
		}
	}

	if (have_from != have_to)
		die("--from and --to must be used together", NULL);

	if (have_from) {
		if (npos)
			die("positional arguments cannot be combined with --from/--to", NULL);
		if (!have_step)
			die("--step is required with --from/--to", NULL);
		/* convert dates to days-to-zero */
		start = zero - start;
		end = zero - end;
	} else if (npos == 0 && argc == 1) {
		/* interactive mode, as in the original programs */
		long double after, w;
		start   = prompt_ld("Enter the number of days before zero point:  ");
		after   = prompt_ld("Enter the number of days to calculate after zero point:  ");
		minutes = prompt_ld("Enter the time step in minutes ( > 0 ):  ");
		w       = prompt_ld("Enter the wave factor (2-10000) (default 64): ");
		end = -after;
		wf = (int64_t)w;
		if ((long double)wf != w)
			die("wave factor must be a whole number", NULL);
	} else if (npos == 3 || npos == 4) {
		long double after;
		if (twz_parse_ld(pos[0], &start))
			die("invalid START", pos[0]);
		if (twz_parse_ld(pos[1], &after))
			die("invalid AFTER", pos[1]);
		if (!have_step && twz_parse_ld(pos[2], &minutes))
			die("invalid STEP", pos[2]);
		if (npos == 4) {
			if (have_wf_opt)
				die("wave factor given twice", pos[3]);
			if (twz_parse_i64(pos[3], &wf))
				die("invalid wave factor", pos[3]);
		}
		end = -after;
	} else {
		usage(stderr);
		return 1;
	}

	if (!(minutes > 0))
		die("STEP must be greater than zero", NULL);
	step = minutes;   /* rows use ROW_DAYS() to convert to days */

	if (twz_init(&ctx, wf))
		die("wave factor out of range (2-10000)", NULL);
	ctx.legacy_stop = legacy;

	if (start < end)
		n = 0;
	else {
		long double rows = floorl((start - end) * 1440.0L / step * (1.0L + 1e-12L)) + 1.0L;
		if (rows > 9e15L)
			die("window/step combination produces too many rows", NULL);
		n = (int64_t)rows;
	}

	if (nthreads == 0) {
		long c = sysconf(_SC_NPROCESSORS_ONLN);
		nthreads = c > 0 ? (c > 256 ? 256 : c) : 1;
	}

	if (outfile && !(o = fopen(outfile, "w"))) {
		perror(outfile);
		return 1;
	}

	if (fmt == FMT_SVG) {
		if (n > SVG_MAX_ROWS)
			die("too many points for SVG output; use a larger step", NULL);
		if (n < 1)
			die("empty window", NULL);
		vals = malloc((size_t)n * TWZ_NUM_SETS * sizeof *vals);
		if (!vals)
			die("out of memory", NULL);
		for (first = 0; first < n; first += BLOCK_ROWS) {
			int64_t cnt = n - first < BLOCK_ROWS ? n - first : BLOCK_ROWS;
			compute_block(&ctx, start, step, sets, first, cnt,
			              vals + first * TWZ_NUM_SETS, (int)nthreads);
		}
		write_svg(o, vals, n, start, step, sets, wf, title);
		free(vals);
		return fclose(o) ? 1 : 0;
	}

	/* header */
	if (fmt == FMT_TSV)
		sep = '\t';
	if (fmt == FMT_LEGACY) {
		fprintf(o, "\nDays to Zero (DTZ), Kelley, Watkins, Sheliak, Huang Ti\n");
		sets = (1u << TWZ_NUM_SETS) - 1;
	} else {
		fprintf(o, "DTZ");
		if (dates)
			fprintf(o, "%cDate (UTC)", sep);
		for (s = 0; s < TWZ_NUM_SETS; s++)
			if (sets & (1u << s))
				fprintf(o, "%c%s", sep, twz_set_name[s]);
		fprintf(o, "\n");
	}

	/* Two buffers: with several threads, the next block is computed in
	 * the background while the current one is being printed. */
	vals = malloc((size_t)2 * BLOCK_ROWS * TWZ_NUM_SETS * sizeof *vals);
	if (!vals)
		die("out of memory", NULL);

	{
		static batch_t batch;
		int async = nthreads > 1, cur = 0;

		if (n > 0)
			batch_start(&batch, &ctx, start, step, sets, 0,
			            n < BLOCK_ROWS ? n : BLOCK_ROWS, vals, (int)nthreads, async);

		for (first = 0; first < n; first += BLOCK_ROWS) {
			int64_t cnt = n - first < BLOCK_ROWS ? n - first : BLOCK_ROWS;
			int64_t next = first + BLOCK_ROWS;
			long double *v = vals + (size_t)cur * BLOCK_ROWS * TWZ_NUM_SETS;

			batch_join(&batch);
			if (next < n)
				batch_start(&batch, &ctx, start, step, sets, next,
				            n - next < BLOCK_ROWS ? n - next : BLOCK_ROWS,
				            vals + (size_t)(1 - cur) * BLOCK_ROWS * TWZ_NUM_SETS,
				            (int)nthreads, async);

			for (k = 0; k < cnt; k++) {
				d = start - ROW_DAYS(first + k, step);
				if (fmt == FMT_LEGACY) {
					fprintf(o, "%.16Lf ,", d);
					for (s = 0; s < TWZ_NUM_SETS; s++)
						fprintf(o, "%.16Lf ,", v[k * TWZ_NUM_SETS + s]);
					fprintf(o, "\n");
					continue;
				}
				fprintf(o, "%.*Lg", digits, d);
				if (dates) {
					char buf[64];
					twz_format_date(zero - d, buf, sizeof buf);
					fprintf(o, "%c%s", sep, buf);
				}
				for (s = 0; s < TWZ_NUM_SETS; s++)
					if (sets & (1u << s))
						fprintf(o, "%c%.*Lg", sep, digits, v[k * TWZ_NUM_SETS + s]);
				fprintf(o, "\n");
			}
			cur = 1 - cur;
		}
	}
	free(vals);
	if (ferror(o) | (o != stdout ? fclose(o) : fflush(o)))
		return 1;
	return 0;
}
