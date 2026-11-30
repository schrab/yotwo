#pragma once
// End-of-chain reverb: a small Dattorro/Griesinger allpass network. The 32 KB
// packed delay ring and the small hot state both live in internal RAM: PSRAM
// contention with the 1x feeder caused on-target micro-dropouts.
#include <stddef.h>

typedef struct reverb reverb_t;

reverb_t *reverb_new(void);          // NULL-safe; returns NULL if either allocation fails
void reverb_free(reverb_t *rb);
void reverb_clear(reverb_t *rb);     // zero the ring, LFO phases and allpass/decay state
// Host-test seam: highest ring index the AP1 smear interpolation can touch
// (i+1 at the LFO positive peak). Must stay <= AP1_LEN-1, the last slot of AP1.
int reverb_smear_last_index(void);
// stereo-interleaved float buffer, frames * 2 samples, processed in 32-sample
// sub-blocks with the two LFOs advanced once per sub-block. amount 0 is a true
// bypass (the buffer is untouched); a 0->>0 edge clears the ring first so no
// stale samples are dumped as a ghost tail. NULL rb is a no-op.
void reverb_process(reverb_t *rb, float *interleaved, int frames, float amount);
