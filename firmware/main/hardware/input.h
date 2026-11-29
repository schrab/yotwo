#pragma once
// The two rotary encoders, their push buttons and the power button, turned into UI events.
//
// Not yet established on hardware, so set by the constants at the top of input.c: which
// encoder is the left knob, how many quadrature counts make one detent, and that the knob
// buttons read low when pressed (as the power button does).
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_err.h"

typedef enum {
    UI_EV_L_TURN,      // left knob, delta = detents (+ clockwise)
    UI_EV_L_PRESS,
    UI_EV_L_HOLD,
    UI_EV_R_TURN,      // right knob
    UI_EV_R_PRESS,
    UI_EV_R_HOLD,
    UI_EV_BOTH,        // both knobs pressed together
    UI_EV_POWER_HOLD,
    UI_EV_CARD_IN,     // a card was put in the slot
    UI_EV_CARD_OUT,    // ...and taken out
    UI_EV_POWER_PRESS, // the power button pressed briefly
    UI_EV_PLUGGED,     // external power connected
    UI_EV_UNPLUGGED,   // ...and disconnected
} ui_event_type_t;

typedef struct {
    ui_event_type_t type;
    int delta;
} ui_event_t;

// Starts polling. Events (ui_event_t) are posted to the returned queue.
esp_err_t input_init(QueueHandle_t *events);
// Both knob buttons are down now. Works from board_init() on, before input_init().
bool input_knobs_held(void);
