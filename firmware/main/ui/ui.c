#include "ui.h"

#include <stdio.h>
#include <string.h>
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "board.h"
#include "battery.h"
#include "display.h"
#include "file_task.h"
#include "gfx.h"
#include "input.h"
#include "runtime.h"

static const char *TAG = "ui";

// Flip to 1 to bring back the R40/R41 draw breadcrumbs and the 5 s idle trace
// used to find the wedged display path. Shipped 0: they are pure diagnostics.
#define UI_DRAW_DEBUG 0

// What the knobs currently say. Turn/press requests go to the engine through
// runtime.h; the right knob's active parameter (R47) drives the status line.
static int s_stretch_idx = 6;  // index into the stretch table
static int s_window_idx = 1;   // index into the window table

// The right knob's active parameter: click cycles, turn adjusts (R47, R56).
// Freeze selects PITC and restores the saved entry on exit (Task 1); SCRB is the
// right-encoder scrub entry (R4). PITC turns are live in both freeze states (R5),
// and REVB adjusts the end-of-chain reverb amount (Task 4).
enum { P_STRE, P_WIND, P_SPRD, P_TONE, P_VOLU, P_TRAC, P_PITC, P_REVB, P_SCRB, P_N };
static const char *const P_NAME[P_N] = { "SLOW", "WIND", "SPRD", "TONE", "VOLU", "TRAC", "PITC", "REVB", "SCRB" };
static int s_param = P_STRE;
static int s_saved_param = P_STRE; // the active entry before freeze, restored on exit
static float s_spread = 0.5f;  // engine-neutral, matches ps_new's defaults
static float s_tone;           // engine default: no magnitude floor
static int s_volume = 60;      // matches pipeline_task's boot level
static int s_track = 1;        // 1-based track number, shown and handed to the feeder
static int s_pitch;            // semitones, UI mirror of the live engine pitch (R5)
static int s_scrub;            // frames, UI mirror of the frozen playhead (Task 2)
static float s_reverb;         // 0..1, UI mirror of the end-of-chain reverb amount
static bool s_battery_view;    // the power press's overlay; any knob event clears it (R58)

static const int STRETCH[] = { 1, 2, 3, 5, 8, 12, 16, 20, 26, 32, 40 };
#define STRETCH_N (sizeof(STRETCH) / sizeof(STRETCH[0]))
// The last entry is the shared bound that sizes the engine's hop buffers
// (runtime.h); a bigger window needs those buffers grown in the same change.
static const int WINDOW[] = { 2048, 4096, RUNTIME_MAX_N };
#define WINDOW_N (sizeof(WINDOW) / sizeof(WINDOW[0]))

// clockwise must increase; the PCNT counts each unit differently — the two
// encoders' A/B phases run opposite (R52/R53). One constant per encoder flips it.
#define L_SIGN (-1)   // left encoder: PCNT counts clockwise negative
#define R_SIGN (+1)   // right encoder: the opposite phase to the left's

#if UI_DRAW_DEBUG
static int s_draws;   // breadcrumb counter for the display-path diagnosis
#endif
static void draw(void)
{
#if UI_DRAW_DEBUG
    const int n = ++s_draws;
    const bool trace = n <= 6 || (n % 50) == 0;
    if (trace) ESP_LOGI(TAG, "draw %d enter", n);
#endif
    gfx_clear();
    char line[24];   // roomy: gcc's format-truncation check sizes "%d/%d" pessimistically
    if (s_battery_view) {
        // the power press's battery screen (R58): transient — a knob event or
        // another press clears it, and ui_task times it out after 3 s (R61)
        battery_status_t bs;
        battery_get(&bs);
        gfx_text_centered("BAT", 2, GFX_WHITE);
        if (bs.present) snprintf(line, sizeof(line), "%d", bs.percent);
        else snprintf(line, sizeof(line), "--");
    } else {
        // Two rows, the original X16/N4096 geometry (R55): no F/P suffixes — they
        // were the clipping-flicker source; pause/freeze stay visible in the log.
        gfx_text_centered(P_NAME[s_param], 2, GFX_WHITE);
        if (s_param == P_STRE) {
            snprintf(line, sizeof(line), "%d", STRETCH[s_stretch_idx]);
        } else if (s_param == P_WIND) {
            snprintf(line, sizeof(line), "%d", WINDOW[s_window_idx]);
        } else if (s_param == P_VOLU) {
            snprintf(line, sizeof(line), "%d", s_volume);
        } else if (s_param == P_TRAC) {
            const int cnt = file_track_count();
            if (cnt > 9) snprintf(line, sizeof(line), "9+");   // "1/2" would not fit
            else snprintf(line, sizeof(line), "%d/%d", s_track, cnt);
        } else if (s_param == P_PITC) {
            // semitones, zero-signed: 0 / +12 / -7, always within 4 chars
            if (s_pitch > 0) snprintf(line, sizeof(line), "+%d", s_pitch);
            else snprintf(line, sizeof(line), "%d", s_pitch);
        } else if (s_param == P_SCRB) {
            // scrub frames, 0..n (max 8192 — four characters), no suffix
            snprintf(line, sizeof(line), "%d", s_scrub);
        } else {
            // spread/tone/reverb as ".dd" — leading zero dropped for a stable
            // width; integer split, so no float printf dependency
            const float v = s_param == P_SPRD ? s_spread :
                            (s_param == P_REVB ? s_reverb : s_tone);
            snprintf(line, sizeof(line), "%d.%02d", (int)v, (int)(v * 100.0f + 0.5f) % 100);
            if (line[0] == '0') memmove(line, line + 1, strlen(line));
        }
    }
    gfx_text_centered(line, 9, GFX_ORANGE);
#if UI_DRAW_DEBUG
    if (trace) ESP_LOGI(TAG, "draw %d text", n);
#endif
    gfx_flush();
#if UI_DRAW_DEBUG
    if (trace) ESP_LOGI(TAG, "draw %d flushed", n);
#endif
}

static void ui_task(void *arg)
{
    TickType_t shown_at = 0;   // when the battery view toggled on, for its 3 s timeout
    // Worn-switch suppression (R4): discard a phantom press/hold inside 150 ms
    // of the last left twist. The seen flag keeps the very first press after boot
    // live even though the tick count starts at 0.
    TickType_t last_l_turn = 0;
    bool l_turn_seen = false;
    const TickType_t l_glitch = pdMS_TO_TICKS(150);
    for (;;) {
        // the battery readout is transient (R61): the owner wants it gone after
        // 3 s, so the queue wait shrinks to the time the view has left
        TickType_t wait = pdMS_TO_TICKS(5000);
        if (s_battery_view) {
            const TickType_t elapsed = xTaskGetTickCount() - shown_at;
            wait = elapsed < pdMS_TO_TICKS(3000) ? pdMS_TO_TICKS(3000) - elapsed : 1;
        }
        ui_event_t ev;
        if (xQueueReceive((QueueHandle_t)arg, &ev, wait) != pdTRUE) {
            if (s_battery_view) {
                s_battery_view = false;   // the readout's 3 s are up: back to the params
                draw();
                continue;
            }
#if UI_DRAW_DEBUG
            ESP_LOGI(TAG, "ui idle 5s");   // proves this task is alive when the matrix is not
#endif
            continue;
        }
        // clockwise must increase; the PCNT counts each unit differently — the two
        // encoders' A/B phases run opposite (R52/R53). One constant per encoder flips it.
        switch (ev.type) {
        case UI_EV_L_TURN: {
            s_battery_view = false;   // any knob event returns to the param screen
            last_l_turn = xTaskGetTickCount();   // arm the phantom-press gate (R4)
            l_turn_seen = true;
            const int d = L_SIGN * ev.delta;
            if (runtime_frozen()) {
                // Frozen: the left encoder controls pitch (R4), ±1 semitone per
                // detent, live in the engine in both freeze states (R5); scrub
                // lives under right-press SCRB.
                int p = s_pitch + d;
                if (p < -24) p = -24;
                if (p > 24) p = 24;
                s_pitch = p;
                runtime_set_pitch(p);
            } else {
                int i = s_stretch_idx + d;
                if (i < 0) i = 0;
                if (i >= (int)STRETCH_N) i = STRETCH_N - 1;
                s_stretch_idx = i;
                runtime_set_stretch((float)STRETCH[s_stretch_idx]);
            }
            break;
        }
        case UI_EV_R_TURN: {
            s_battery_view = false;
            const int d = R_SIGN * ev.delta;
            switch (s_param) {
            case P_STRE: {
                int i = s_stretch_idx + d;
                if (i < 0) i = 0;
                if (i >= (int)STRETCH_N) i = STRETCH_N - 1;
                s_stretch_idx = i;
                runtime_set_stretch((float)STRETCH[s_stretch_idx]);
                break;
            }
            case P_WIND: {
                int i = (s_window_idx + d) % (int)WINDOW_N;
                if (i < 0) i += WINDOW_N;
                s_window_idx = i;
                runtime_set_window(WINDOW[s_window_idx]);
                break;
            }
            case P_SPRD:
                s_spread += 0.05f * d;
                if (s_spread < 0) s_spread = 0;
                if (s_spread > 1) s_spread = 1;
                runtime_set_spread(s_spread);
                break;
            case P_TONE:
                s_tone += 0.05f * d;
                if (s_tone < 0) s_tone = 0;
                if (s_tone > 1) s_tone = 1;
                runtime_set_tone(s_tone);
                break;
            case P_VOLU:
                s_volume += 5 * d;
                if (s_volume < 0) s_volume = 0;
                if (s_volume > 100) s_volume = 100;
                board_audio_set_volume(s_volume);   // rare; the I2C driver serialises
                break;
            case P_TRAC: {
                const int cnt = file_track_count();
                s_track += d;
                if (s_track < 1) s_track = cnt;     // cycle 1..count with wrap
                if (s_track > cnt) s_track = 1;
                file_track_select(s_track - 1);
                break;
            }
            case P_PITC: {
                // Live pitch (R5): the right encoder adjusts the same persistent
                // setting the frozen left turn uses, ±1 semitone per detent.
                // Clamped here as well as in the engine, and mirrored so the
                // 4-character readout and the engine never disagree.
                int p = s_pitch + d;
                if (p < -24) p = -24;
                if (p > 24) p = 24;
                s_pitch = p;
                runtime_set_pitch(p);
                break;
            }
            case P_SCRB: {
                // Right-encoder scrub (R4): 128 frames per detent, clamped to the
                // current window; the engine tightens to hist_w - n on early freeze.
                const int n = WINDOW[s_window_idx];
                int v = s_scrub + 128 * d;
                if (v < 0) v = 0;
                if (v > n) v = n;
                s_scrub = v;
                runtime_set_scrub(v);
                break;
            }
            case P_REVB:
                // End-of-chain reverb amount (Task 4): 0 is a true bypass, 1
                // fully wet. The engine clamps too; mirroring keeps the
                // 4-character readout and the audio path in step.
                s_reverb += 0.05f * d;
                if (s_reverb < 0) s_reverb = 0;
                if (s_reverb > 1) s_reverb = 1;
                runtime_set_reverb(s_reverb);
                break;
            }
            break;
        }
        case UI_EV_R_PRESS: {
            s_battery_view = false;
            int p = s_param;
            for (;;) {
                p = (p + 1) % P_N;
                if (p != P_TRAC || file_track_count() > 0) break;   // TRAC needs tracks
            }
            s_param = p;
            break;
        }
        case UI_EV_L_PRESS: {
            if (l_turn_seen && xTaskGetTickCount() - last_l_turn < l_glitch) break;  // R4
            s_battery_view = false;
            runtime_toggle_freeze();
            // Freeze side effects are UI-local (builder resolution 2): entering
            // selects PITC (pitch on the left turn, scrub under right-press SCRB
            // — R4); leaving restores the saved entry and zeroes scrub only.
            // R5: pitch persists across unfreeze for non-frozen playback (Task 3
            // wires the engine), so neither the mirror nor the runtime slot is
            // cleared here. Reverb is independent of freeze and survives.
            if (runtime_frozen()) {
                s_saved_param = s_param;
                s_param = P_PITC;
            } else {
                s_param = s_saved_param;
                s_scrub = 0;
                runtime_set_scrub(0);
            }
            break;
        }
        case UI_EV_L_HOLD:
            if (l_turn_seen && xTaskGetTickCount() - last_l_turn < l_glitch) break;  // R4
            s_battery_view = false; runtime_set_pause(!runtime_pause()); break;
        case UI_EV_POWER_PRESS:
            s_battery_view = !s_battery_view;   // R58
            if (s_battery_view) shown_at = xTaskGetTickCount();   // the 3 s clock starts
            break;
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
        // R68: core 1 belongs to the prio-23 audio task, which no longer sleeps
        // per analysis hop — a UI there would be starved whenever it runs flat
        // out. Core 0 only has the feeder and input at prio 3/4 and stays idle.
        xTaskCreatePinnedToCore(ui_task, "ui", 4096, events, 3, NULL, 0);
    } else {
        ESP_LOGW(TAG, "no controls: the UI will not respond");
    }
    ESP_LOGI(TAG, "ui up");
}
