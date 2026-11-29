// yotwo DSP module: a generative-audio engine on the Yoto Player Gen 2 hardware.
// This main only brings the board up and starts the tasks; the audio pipeline lives
// in dsp/ (Task 8 onwards), the UI in ui/.
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "accel.h"
#include "audio_pipeline.h"
#include "board.h"
#include "battery.h"
#include "display.h"
#include "input.h"
#include "power.h"
// the LED ring in hardware/; dsp/ring.h (the frame ring) would otherwise shadow it.
#include "hardware/ring.h"
#include "storage.h"
#include "ui.h"

static const char *TAG = "main";

// On the original ESP32 a 20 KB corner of instruction RAM is offered as heap. It only
// supports aligned 32-bit access, yet it is the first place heap_caps_malloc() looks for
// a plain MALLOC_CAP_INTERNAL request; copying bytes into such a block raises
// LoadStoreError. Uses the region up at start-up so nothing else can fall into it.
static void reserve_iram_heap(void)
{
    size_t taken = 0;
    for (size_t size = 16384; size >= 16; size /= 2) {
        for (;;) {
            void *p = heap_caps_malloc(size, MALLOC_CAP_EXEC | MALLOC_CAP_32BIT);
            if (!p) break;
            if ((uintptr_t)p >= 0x400A0000) {
                heap_caps_free(p);
                break;
            }
            taken += size;
        }
    }
    ESP_LOGI(TAG, "reserved %u bytes of IRAM heap", (unsigned)taken);
}

void app_main(void)
{
    reserve_iram_heap();
    // The power latch first: on battery, releasing the button before this runs switches off.
    const esp_err_t board_err = board_init();
    ESP_ERROR_CHECK(board_err);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    ESP_LOGI(TAG, "PSRAM %u KB, internal free %u",
             (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    ESP_ERROR_CHECK(display_init());
    ring_init();
    accel_init(board_i2c_bus());  // carries on without the face-down nightlight if missing
    QueueHandle_t events = NULL;
    if (input_init(&events) != ESP_OK) {
        ESP_LOGE(TAG, "no controls");
        events = NULL;
    }
    ui_init(events);
    ESP_ERROR_CHECK(board_audio_init());
    storage_init();
    battery_init();
    power_init();
    audio_pipeline_start();

    // The audio pipeline (dsp/) starts here from Task 8 on. Until then the player
    // boots to the status screen and the knobs are proven by the log.
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}
