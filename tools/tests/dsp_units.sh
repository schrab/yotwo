#!/bin/sh
# Desktop tests of the dsp/ core (ring, wav, fft, features, ps, decor, reverb): plain C11, no ESP-IDF.
set -e
cd "$(dirname "$0")/../.."
OUT="${TMPDIR:-/tmp}/yotwo_dsp_units"
# -iquote, not -I: our features.h would otherwise shadow glibc's <features.h> in
# every libc include and the whole TU fails to compile.
cc -std=c11 -w -O1 -iquote firmware/main/dsp -o "$OUT" \
   tools/tests/dsp_test_main.c \
   firmware/main/dsp/mem.c firmware/main/dsp/ring.c firmware/main/dsp/wav.c \
   firmware/main/dsp/fft.c firmware/main/dsp/fft_host.c \
   firmware/main/dsp/features.c firmware/main/dsp/ps.c \
   firmware/main/dsp/runtime.c firmware/main/dsp/decor.c \
   firmware/main/dsp/reverb.c -lm
"$OUT" "$(dirname "$0")/testdata"
