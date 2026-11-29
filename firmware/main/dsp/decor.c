#include "decor.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define D_L1 75
#define D_L2 128
#define D_L3 137
#define D_R1 101
#define D_R2 163
#define D_R3 190
#define FB 0.7f

struct decor {
    // Two three-stage allpass chains. One delay line per stage, circular.
    float buf[6][192];
    int pos[6];
};

decor_t *decor_new(void *(*alloc)(size_t bytes))
{
    // one block carries all six delay lines (192 floats each, the pre-flight
    // ceiling; every real delay is shorter) so the caller's allocator — internal
    // RAM on target, hot-path adjacent — homes the whole state; zeroed so the
    // chains start silent
    decor_t *d = alloc(sizeof(*d));
    if (d) memset(d, 0, sizeof(*d));
    return d;
}

void decor_free(decor_t *d) { free(d); }   // heap_caps memory is freed by free() (mem.c)

// One Schroeder allpass stage, in place.
static float allpass(float *buf, int len, int *pos, float in)
{
    const float delayed = buf[*pos];
    buf[*pos] = in + delayed * FB;
    if (++*pos == len) *pos = 0;
    return delayed - in * FB;
}

void decor_process(decor_t *d, const float *mono, float *out_l, float *out_r, int frames, float width)
{
    for (int i = 0; i < frames; i++) {
        const float x = mono[i];
        float l = x, r = x;
        l = allpass(d->buf[0], D_L1, &d->pos[0], l);
        l = allpass(d->buf[1], D_L2, &d->pos[1], l);
        l = allpass(d->buf[2], D_L3, &d->pos[2], l);
        r = allpass(d->buf[3], D_R1, &d->pos[3], r);
        r = allpass(d->buf[4], D_R2, &d->pos[4], r);
        r = allpass(d->buf[5], D_R3, &d->pos[5], r);
        out_l[i] = x + width * (l - x);
        out_r[i] = x + width * (r - x);
    }
}
