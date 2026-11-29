#pragma once
// Memory with a stated home. The FFT hot path must stay in internal RAM (PSRAM is
// cache-mapped SPI and misses deadlines); file buffers belong in PSRAM. On the desktop
// both are plain malloc, so the dsp core is host-testable.
#include <stddef.h>

void *dsp_malloc_internal(size_t bytes);
void *dsp_malloc_psram(size_t bytes);
void dsp_free(void *p);
