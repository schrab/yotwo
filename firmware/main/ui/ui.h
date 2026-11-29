#pragma once
// The DSP module's minimal UI: a status line on the matrix, knobs adjusting the engine,
// the power button switching off. The purpose-built overlay UI arrives with the viz plan.
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

void ui_init(QueueHandle_t events);
// What the knobs currently say (for runtime.h to push into the engine, Task 14).
int ui_stretch(void);
int ui_window(void);
bool ui_frozen(void);
bool ui_paused(void);
