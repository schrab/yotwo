#pragma once
// Pseudo-stereo: feeds one mono signal through two different Schroeder allpass chains,
// so L and R share the spectrum but not the fine structure. The fallback for when the
// chip cannot afford two full paulstretch channels (see the spec's fallback ladder).
#include <stddef.h>

typedef struct decor decor_t;

decor_t *decor_new(void *(*alloc)(size_t bytes));
void decor_free(decor_t *d);
// width 0 = both outputs are the mono signal; 1 = fully decorrelated.
// out_l may alias mono: each index is read before it is written, so in-place
// processing (out_l == mono) is legal.
void decor_process(decor_t *d, const float *mono, float *out_l, float *out_r, int frames, float width);
