#!/bin/sh
# Regression tests for the Timewave Zero tools.  Run with: make test
cd "$(dirname "$0")/.." || exit 1

pass=0
fail=0
tmp=${TMPDIR:-/tmp}/twz-tests.$$
mkdir -p "$tmp" || exit 1
trap 'rm -rf "$tmp"' EXIT INT TERM

ok()   { pass=$((pass + 1)); printf '  ok    %s\n' "$1"; }
bad()  { fail=$((fail + 1)); printf '  FAIL  %s\n' "$1"; }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }

# Compare two CSV files numerically, field by field, with a relative
# tolerance (long double is 80-bit on x86 but 64-bit on Apple Silicon).
csv_close() {
	awk -F, -v tol="${3:-1e-12}" '
	NR == FNR { a[FNR] = $0; n = FNR; next }
	{
		if (!(FNR in a)) exit 1
		split(a[FNR], x, ","); m = split($0, y, ",")
		for (i = 1; i <= m; i++) {
			if (x[i] == y[i]) continue
			if (x[i] !~ /^-?[0-9.e+-]+$/) exit 1
			d = x[i] - y[i]; if (d < 0) d = -d
			s = x[i] < 0 ? -x[i] : x[i]
			if (d > tol * s && d > 1e-300) exit 1
		}
		seen = FNR
	}
	END { exit seen != n }' "$1" "$2"
}

echo "datapoints-watkins"
check "formula without half twist reproduces the Watkins set exactly" \
	"./datapoints-watkins --no-half-twist --check >/dev/null"
./datapoints-watkins --check > "$tmp/kelley.txt"
check "formula with half twist matches Kelley at 383/384 points" \
	"grep -q '^383 of 384' '$tmp/kelley.txt' && grep -q '^index 119:' '$tmp/kelley.txt'"
./datapoints-watkins -n > "$tmp/tw2.txt"
check "printed values equal DATA/DATA.TW2 (ignoring layout)" \
	"[ \"\$(tr -d ' \n\r' < '$tmp/tw2.txt')\" = \"\$(tr -d ' \n\r' < DATA/DATA.TW2)\" ]"

echo "twz-point"
./twz-point -c -p 17 1 100 0.5 3650 -20.5 1e-6 > "$tmp/golden.csv"
check "values match golden reference (wave factor 64)" \
	"csv_close tests/golden-wf64.csv '$tmp/golden.csv'"
check "value at the zero point is 0" \
	"./twz-point -c 0 | tail -1 | grep -q '^0,2012-12-21T11:11:00Z,0,0,0,0$'"
check "a date is converted to days-to-zero" \
	"./twz-point -c 2012-12-20T11:11 | tail -1 | grep -q '^1,2012-12-20T11:11:00Z,'"
check "--zero moves the zero point" \
	"./twz-point -c -z 2000-01-02 2000-01-01 | tail -1 | grep -q '^1,2000-01-01T00:00:00Z,'"
check "legacy 'wf=' syntax still works" \
	"./twz-point 1 wf=6 | grep -q 'Wave factor = 6'"
check "--sets selects columns" \
	"[ \"\$(./twz-point -c -s k,h 1 | head -1)\" = 'dtz,date,Kelley,Huang Ti' ]"
check "--legacy reproduces values printed by the original program" \
	"./twz-point --legacy -p 11 1 | grep -q '^3.6160151164e-06 (Kelley)$' && \
	 ./twz-point --legacy -p 14 3650 | grep -q '^0.0072126842680432 (Kelley)$'"
check "rejects wave factor out of range" "! ./twz-point 1 wf=1 2>/dev/null"
check "rejects garbage points" "! ./twz-point 1 abc >/dev/null 2>&1"
./twz-point -c -0.001 -1 -20.5 -1e6 > "$tmp/after.csv"
check "values after the zero point are computed and finite" \
	"[ \$(wc -l < '$tmp/after.csv') -eq 5 ] && ! grep -qi 'nan\|inf' '$tmp/after.csv'"

echo "twz-generator"
./twz-generator 30 1 60 64 > "$tmp/serial.csv"
./twz-generator-threaded -j 4 30 1 60 64 > "$tmp/threaded.csv"
check "threaded output is identical to serial output" \
	"cmp -s '$tmp/serial.csv' '$tmp/threaded.csv'"
check "row count is (start-end)/step + 1" \
	"[ \$(wc -l < '$tmp/serial.csv') -eq \$((1 + 31 * 24 + 1)) ]"
check "time column has no accumulated drift" \
	"tail -1 '$tmp/serial.csv' | grep -q '^-1,'"
check "rows agree with twz-point" \
	"[ \"\$(sed -n 2p '$tmp/serial.csv' | cut -d, -f2-)\" = \"\$(./twz-point -c 30 | tail -1 | cut -d, -f3-)\" ]"
check "no NaN or infinity in output" "! grep -qi 'nan\|inf' '$tmp/serial.csv'"
check "zero step is rejected" "! ./twz-generator 1 1 0 2>/dev/null"
check "--from/--to date window" \
	"[ \$(./twz-generator --from 2012-12-20T11:11 --to 2012-12-21T11:11 --step 360 | wc -l) -eq 6 ]"
check "--dates adds a date column" \
	"./twz-generator -d 0 0 1 | tail -1 | grep -q '^0,2012-12-21T11:11:00Z,'"
check "tsv format" "./twz-generator -f tsv 1 0 720 | head -1 | grep -q '	Kelley'"
check "legacy format keeps the old layout" \
	"./twz-generator -f legacy 1 0 720 | sed -n 2p | grep -q '^Days to Zero (DTZ), Kelley, Watkins, Sheliak, Huang Ti$'"
./twz-generator -f svg 10 1 60 > "$tmp/plot.svg"
check "svg output is a complete SVG document" \
	"head -2 '$tmp/plot.svg' | grep -q '<svg' && tail -1 '$tmp/plot.svg' | grep -q '</svg>'"

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
