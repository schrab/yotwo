#include "mem.h"
#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"

void *dsp_malloc_internal(size_t bytes)
{
    // MALLOC_CAP_8BIT keeps the rev-1.0 aligned-access IRAM corner out of play.
    return heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void *dsp_malloc_psram(size_t bytes)
{
    return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void dsp_free(void *p) { free(p); }  // heap_caps memory is freed by free()

#else

void *dsp_malloc_internal(size_t bytes) { return malloc(bytes); }
void *dsp_malloc_psram(size_t bytes) { return malloc(bytes); }
void dsp_free(void *p) { free(p); }

#endif
