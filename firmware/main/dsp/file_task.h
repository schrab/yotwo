#pragma once
// Feeder: finds the WAVs in /sdcard/dsp, parses the selected one, and loops its
// samples into the input ring (int16 stereo frames) forever. Exposes the ring the
// engine reads.
#include "ring.h"

ring_t *file_input_ring(void);   // NULL until a card with a WAV is found
void file_task_start(void);

// How many tracks were found at boot (0 = the tone path; the feeder plays the
// first one until file_track_select says otherwise).
int file_track_count(void);
// Selects a track for the feed loop to hot-swap to at its next chunk boundary;
// idx wraps into [0, count) and the call is a no-op when there are no tracks.
void file_track_select(int idx);
