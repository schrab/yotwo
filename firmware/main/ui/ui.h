#pragma once
// The DSP module's minimal UI: a status line on the matrix, knobs adjusting the engine,
// the power button switching off. The purpose-built overlay UI arrives with the viz plan.
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

void ui_init(QueueHandle_t events);
