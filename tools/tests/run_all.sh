#!/bin/sh
# Every desktop test. None needs the player or the ESP-IDF toolchain; a C compiler and
# python3 are enough.
cd "$(dirname "$0")/../.."
status=0
tools/tests/small_units.sh || status=1
# dsp/ tests are added by Task 4 onwards as dsp_units.sh.
[ $status = 0 ] && echo "ALL PASSED" || echo "SOME FAILED"
exit $status
