#!/bin/sh
# Desktop tests of the dsp/ core (ring, wav, fft, features, ps): plain C11, no ESP-IDF.
set -e
cd "$(dirname "$0")/../.."
OUT="${TMPDIR:-/tmp}/yotwo_dsp_units"
cc -std=c11 -w -O1 -Ifirmware/main/dsp -o "$OUT" \
   tools/tests/dsp_test_main.c \
   firmware/main/dsp/mem.c firmware/main/dsp/ring.c firmware/main/dsp/wav.c \
   firmware/main/dsp/fft.c firmware/main/dsp/fft_host.c -lm
"$OUT"
