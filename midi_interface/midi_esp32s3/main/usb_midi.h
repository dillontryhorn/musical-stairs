#pragma once

// System Headers
#include <stdbool.h>
#include <stdint.h>

// Dillon Tryhorn 2026

// Called from usb_midi_poll for each channel message the keyboard sends, such as a key's Note On
typedef void (*usb_midi_receiver_t)(uint8_t status, uint8_t data1, uint8_t data2);

// Pass NULL to leave the keyboard's MIDI IN endpoint unread
void usb_midi_init(usb_midi_receiver_t receiver);
void usb_midi_poll(void);
bool usb_midi_ready(void);

// Submit one MIDI channel message (including Note On/Off and Program Change)
bool usb_midi_send(uint8_t status, uint8_t data1, uint8_t data2);
