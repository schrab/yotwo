#pragma once
// Knob/UI side writes requests here; the audio task applies them between engine steps.
// Plain atomics and one aligned float — no locks on the audio path.
#include <stdbool.h>

// Largest window the UI offers and the pipeline can rebuild. audio_pipeline.c
// sizes its per-hop buffers from this bound; raising it there means resizing
// those buffers too, or a window turn silently corrupts bss (R34/R67).
#define RUNTIME_MAX_N 8192

void runtime_set_stretch(float s);     // clamped 1..40
void runtime_set_window(int n);        // 2048/4096/8192: rebuild request
void runtime_toggle_freeze(void);
void runtime_set_pause(bool on);
bool runtime_pause(void);
void runtime_set_spread(float v);      // clamped 0..1
void runtime_set_tone(float v);        // clamped 0..1
bool runtime_frozen(void);             // the freeze state, for the status draw
// Frozen-grain controls (inert in Task 1). Scrub uses the seq-counter pattern;
// pitch is a plain atomic int (applied every frozen step, no edge needed).
void runtime_set_scrub(int frames);
void runtime_set_pitch(int semi);      // clamped -24..24 by the UI
int runtime_pitch(void);
void runtime_set_reverb(float v);      // clamped 0..1

// Audio task only:
float runtime_take_stretch(void);
int runtime_take_window(void);         // returns and clears the request (0 = none)
bool runtime_take_freeze(void);        // returns and clears the request
float runtime_take_spread(bool *changed);   // *changed when a set landed since the last take
float runtime_take_tone(bool *changed);
int runtime_take_scrub(bool *changed);     // seq-counter; *changed on a new set
float runtime_take_reverb(bool *changed);  // seq-counter; *changed on a new set
