#pragma once
// The audio task: drives the engine from the input ring into the I2S output ring,
// logs its cycle budget and rebuilds it when the window knob moves. Paulstretch
// reads WAVs from the card; a soft tone is the only fallback (there is no
// passthrough engine in this build).
void audio_pipeline_start(void);
