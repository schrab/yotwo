#include "ui.h"

#include <stdio.h>
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "board.h"
#include "display.h"
#include "gfx.h"
#include "input.h"

static const char *TAG = "ui";

// What the knobs currently say. The engine (Task 14) reads these through runtime.h;
// until then they are displayed only, so the controls can be proven on hardware.
static int s_stretch_idx = 6;  // index into the stretch table
static int s_window_idx = 1;   // index into the window table
static bool s_frozen, s_paused;

static const int STRETCH[] = { 1, 2, 3, 5, 8, 12, 16, 20, 26, 32, 40 };
#define STRETCH_N (sizeof(STRETCH) / sizeof(STRETCH[0]))
static const int WINDOW[] = { 2048, 4096, 8192 };
#define WINDOW_N (sizeof(WINDOW) / sizeof(WINDOW[0]))

int ui_stretch(void) { return STRETCH[s_stretch_idx]; }
int ui_window(void) { return WINDOW[s_window_idx]; }
bool ui_frozen(void) { return s_frozen; }
bool ui_paused(void) { return s_paused; }

static void draw(void)
{
    gfx_clear();
    char line[24];
    snprintf(line, sizeof(line), "X%d", STRETCH[s_stretch_idx]);
    gfx_text_centered(line, 3, GFX_WHITE);
    snprintf(line, sizeof(line), "N%d%s%s", WINDOW[s_window_idx],
             s_frozen ? " F" : "", s_paused ? " P" : "");
    gfx_text_centered(line, 9, GFX_ORANGE);
    gfx_flush();
}

static void ui_task(void *arg)
{
    for (;;) {
        ui_event_t ev;
        if (xQueueReceive((QueueHandle_t)arg, &ev, portMAX_DELAY) != pdTRUE) continue;
        switch (ev.type) {
        case UI_EV_L_TURN: {
            int i = s_stretch_idx + ev.delta;
            if (i < 0) i = 0;
            if (i >= (int)STRETCH_N) i = STRETCH_N - 1;
            s_stretch_idx = i;
            break;
        }
        case UI_EV_R_TURN: {
            int i = (s_window_idx + ev.delta) % (int)WINDOW_N;
            if (i < 0) i += WINDOW_N;
            s_window_idx = i;
            break;
        }
        case UI_EV_L_PRESS: s_frozen = !s_frozen; break;
        case UI_EV_L_HOLD:  s_paused = !s_paused; break;
        case UI_EV_POWER_HOLD:
            ESP_LOGI(TAG, "power off");
            gfx_clear();
            gfx_text_centered("BYE", 5, GFX_WHITE);
            gfx_flush();
            vTaskDelay(pdMS_TO_TICKS(1000));
            gfx_clear();
            gfx_flush();
            board_power_off();
            // On USB power the board stays up: wait for the button, then start afresh.
            vTaskDelay(pdMS_TO_TICKS(500));
            while (board_power_button_pressed()) vTaskDelay(pdMS_TO_TICKS(50));
            while (!board_power_button_pressed()) vTaskDelay(pdMS_TO_TICKS(50));
            esp_restart();
            break;
        default: break;  // card in/out, plug events: nothing to do in this UI yet
        }
        draw();
    }
}

void ui_init(QueueHandle_t events)
{
    draw();
    if (events) {
        xTaskCreatePinnedToCore(ui_task, "ui", 4096, events, 3, NULL, 1);
    } else {
        ESP_LOGW(TAG, "no controls: the UI will not respond");
    }
    ESP_LOGI(TAG, "ui up");
}
