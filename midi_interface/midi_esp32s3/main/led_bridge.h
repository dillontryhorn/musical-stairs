#pragma once

// System Headers
#include <stdint.h>

// Dillon Tryhorn 2026

// Initialize LED strip forwarding after ESP-NOW starts and before sensor callbacks
// Invalid or missing receiver configuration disables this bridge without stopping USB MIDI
void led_bridge_init(void);

// Queue a validated stair sensor message for the LED ESP32 without blocking; safe from the ESP-NOW receive callback
void led_bridge_forward(uint8_t stair, uint8_t velocity);

// Queue a Casio key press (velocity 1-127) or release (0) for the stair that plays that key's note
// A stair stays lit while either its sensor or its key is held
void led_bridge_forward_key(uint8_t stair, uint8_t velocity);
