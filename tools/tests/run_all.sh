#!/bin/sh
# Every desktop test. None needs the player or the ESP-IDF toolchain; a C compiler and
# python3 are enough.
cd "$(dirname "$0")/../.."
status=0
tools/tests/small_units.sh || status=1
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh || status=1
[ $status = 0 ] && echo "ALL PASSED" || echo "SOME FAILED"
exit $status
