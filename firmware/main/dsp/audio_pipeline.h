#pragma once
// The audio task: drives the engine from the input ring into the I2S output ring,
// logs its cycle budget. Engines for now: a tone fallback when no WAV is on the card,
// and passthrough (1× playback) proving the SD → speaker chain.
void audio_pipeline_start(void);
