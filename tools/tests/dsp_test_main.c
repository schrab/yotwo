// Desktop tests for firmware/main/dsp: pure C, no ESP-IDF. Run by tools/tests/dsp_units.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int pass, fail;
#define CHECK(what, cond) do { if (cond) pass++; else { fail++; printf("FAIL: %s\n", what); } } while (0)

#include "ring.h"

static void test_ring(void)
{
    ring_t *r = ring_new(8, 4, malloc);   // 8 frames of 4 bytes
    CHECK("ring allocs", r != NULL);
    CHECK("new ring is empty", ring_count(r) == 0 && ring_space(r) == 8);

    const uint8_t in[6 * 4] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24 };
    CHECK("write more than space is clipped to space", ring_write(r, in, 6) == 6);
    CHECK("count reflects the clip", ring_count(r) == 6);
    uint8_t out[6 * 4];
    CHECK("read what was written", ring_read(r, out, 6) == 6);
    CHECK("first bytes survive", memcmp(out, in, 6 * 4) == 0);

    // Wraparound integrity: push a known LCG stream through far past the capacity.
    ring_reset(r);
    uint32_t s = 1, bad = 0;
    long total = 0;
    for (int i = 0; i < 100000; i++) {
        uint8_t w[4] = { s >> 24, s >> 16, s >> 8, s };
        const int n = 1 + (s % 5);
        const int wrote = ring_write(r, w, n > 3 ? 3 : n);
        if (wrote) {
            uint8_t rb[4];
            if (ring_read(r, rb, wrote) == wrote && memcmp(rb, w, wrote) != 0) bad++;
            total += wrote;
        }
        s = s * 1664525u + 1013904223u;
    }
    CHECK("100k frames survive wraparound", bad == 0 && total > 50000);
    CHECK("count never exceeded capacity", ring_count(r) <= 8);

    ring_free(r);
}

int main(void)
{
    test_ring();
    printf("dsp units: %d passed, %d failed\n", pass, fail);
    return fail != 0;
}
