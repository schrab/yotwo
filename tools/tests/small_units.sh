#!/bin/sh
# Desktop test of small self-contained firmware functions: the battery curve.
set -e
cd "$(dirname "$0")/../.."
OUT="${TMPDIR:-/tmp}/yotwo_small_units"
{
  printf '%s\n' '#include <stdio.h>' '#include <stdbool.h>'
  sed -n '/^static int percent_from/,/^}/p' firmware/main/hardware/battery.c
  cat <<'C'
static int pass, fail;
#define CHECK(what, cond) do { if (cond) pass++; else { fail++; printf("FAIL: %s\n", what); } } while (0)
int main(void)
{
    CHECK("empty at 3.30 V and below", percent_from(3300) == 0 && percent_from(2900) == 0);
    CHECK("full at 4.10 V and above", percent_from(4100) == 100 && percent_from(4250) == 100);
    CHECK("3.70 V is 38 %", percent_from(3700) == 38);
    int last = 0, ok = 1;
    for (int mv = 3000; mv <= 4300; mv++) { const int p = percent_from(mv); if (p < last || p < 0 || p > 100) ok = 0; last = p; }
    CHECK("never falls as the voltage rises, and stays within 0..100", ok);
    printf("small units: %d passed, %d failed\n", pass, fail);
    return fail != 0;
}
C
} > "$OUT.c"
cc -w -o "$OUT" "$OUT.c"
"$OUT"
