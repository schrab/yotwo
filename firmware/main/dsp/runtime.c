#include "runtime.h"

#include <stdatomic.h>

static atomic_int s_window_req;      // 0 = none, else the n to rebuild with
static atomic_int s_freeze_req;
static atomic_int s_frozen;          // the state mirror; the status draw reads it
static atomic_int s_pause;
static volatile float s_stretch_req = 16.0f;
// spread/tone follow s_stretch_req's pattern plus a seq bumped on every set: the
// audio side diffs the seq so the tilt table is recomputed only when a knob moved
static atomic_int s_spread_seq, s_spread_taken;
static volatile float s_spread_req = 0.5f;
static atomic_int s_tone_seq, s_tone_taken;
static volatile float s_tone_req;
// Frozen-grain slots (inert in Task 1): scrub/reverb reuse the seq+value pattern
// above so a knob detent is applied once; pitch is read every frozen step, so a
// plain atomic is enough. Zero-initialised like every other slot here.
static atomic_int s_scrub_seq, s_scrub_taken;
static volatile int s_scrub_req;
static atomic_int s_pitch;
static atomic_int s_reverb_seq, s_reverb_taken;
static volatile float s_reverb_req;

void runtime_set_stretch(float s)
{
    if (s < 1) s = 1;
    if (s > 40) s = 40;
    s_stretch_req = s;
}

void runtime_set_window(int n) { atomic_store(&s_window_req, n); }
void runtime_toggle_freeze(void)
{
    atomic_fetch_xor(&s_freeze_req, 1);
    atomic_fetch_xor(&s_frozen, 1);   // keep the state mirror in step
}
void runtime_set_pause(bool on) { atomic_store(&s_pause, on ? 1 : 0); }
bool runtime_pause(void) { return atomic_load(&s_pause) != 0; }
bool runtime_frozen(void) { return atomic_load(&s_frozen) != 0; }

void runtime_set_spread(float v)
{
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    s_spread_req = v;
    atomic_fetch_add(&s_spread_seq, 1);
}

void runtime_set_tone(float v)
{
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    s_tone_req = v;
    atomic_fetch_add(&s_tone_seq, 1);
}

float runtime_take_stretch(void) { return s_stretch_req; }
int runtime_take_window(void) { return atomic_exchange(&s_window_req, 0); }
bool runtime_take_freeze(void) { return atomic_exchange(&s_freeze_req, 0) != 0; }
float runtime_take_spread(bool *changed)
{
    const int seq = atomic_load(&s_spread_seq);
    *changed = atomic_exchange(&s_spread_taken, seq) != seq;
    return s_spread_req;
}
float runtime_take_tone(bool *changed)
{
    const int seq = atomic_load(&s_tone_seq);
    *changed = atomic_exchange(&s_tone_taken, seq) != seq;
    return s_tone_req;
}

void runtime_set_scrub(int frames)
{
    s_scrub_req = frames;
    atomic_fetch_add(&s_scrub_seq, 1);
}
int runtime_take_scrub(bool *changed)
{
    const int seq = atomic_load(&s_scrub_seq);
    *changed = atomic_exchange(&s_scrub_taken, seq) != seq;
    return s_scrub_req;
}

void runtime_set_pitch(int semi) { atomic_store(&s_pitch, semi); }
int runtime_pitch(void) { return atomic_load(&s_pitch); }

void runtime_set_reverb(float v)
{
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    s_reverb_req = v;
    atomic_fetch_add(&s_reverb_seq, 1);
}
float runtime_take_reverb(bool *changed)
{
    const int seq = atomic_load(&s_reverb_seq);
    *changed = atomic_exchange(&s_reverb_taken, seq) != seq;
    return s_reverb_req;
}
