#pragma once
// Feeder: finds the first WAV in /sdcard/dsp, parses it, and loops its samples into
// the input ring (int16 stereo frames) forever. Exposes the ring the engine reads.
#include "ring.h"

ring_t *file_input_ring(void);   // NULL until a card with a WAV is found
void file_task_start(void);
