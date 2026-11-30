#pragma once
// End-of-chain reverb: a small Dattorro/Griesinger allpass network. The 24 KB
// packed delay ring (12288 x uint16) and the small hot state both live in
// internal RAM: PSRAM contention with the 1x feeder caused on-target
// micro-dropouts. Fix round 5 scaled the whole delay network by 3/4 so the
// ring fits alongside the n4096 engine; the owner accepted the shorter tail
// (~1.1 s RT60 instead of ~1.5 s). Engine, I2S and pitch precision untouched.
#include <stddef.h>

typedef struct reverb reverb_t;

reverb_t *reverb_new(void);          // NULL-safe; returns NULL if either allocation fails
void reverb_free(reverb_t *rb);
void reverb_clear(reverb_t *rb);     // zero the ring, LFO phases and allpass/decay state
// Host-test seam: highest offset the AP1 smear interpolation can touch
// (i+1 at the LFO positive peak). Must stay <= AP1_LEN-1, the last slot of AP1.
int reverb_smear_last_index(void);
// Host-test geometry of the scaled network: ring size, highest absolute slot
// used, AP1/delay lengths and the worst-case modulated-delay tap offset.
typedef struct {
    int ring_slots;      // RB_RING
    int last_slot;       // highest ring slot any delay slice uses
    int ap1_len;         // AP1_LEN
    int delay_len;       // DEL_LEN
    int delay_tap_last;  // worst-case i+1 inside a long delay, relative to its base
    int delay2_base;     // DEL2_BASE, the largest tap base
} reverb_geometry_t;
reverb_geometry_t reverb_geometry(void);
// Host-test seam for the exact ring index rb_slot() computes. 12288 is not a
// power of two, so the wrap must be checked, not assumed from a bitmask.
int reverb_slot_index(int wp, int base, int off);
// stereo-interleaved float buffer, frames * 2 samples, processed in 32-sample
// sub-blocks with the two LFOs advanced once per sub-block. amount 0 is a true
// bypass (the buffer is untouched); a 0->>0 edge clears the ring first so no
// stale samples are dumped as a ghost tail. NULL rb is a no-op.
void reverb_process(reverb_t *rb, float *interleaved, int frames, float amount);
