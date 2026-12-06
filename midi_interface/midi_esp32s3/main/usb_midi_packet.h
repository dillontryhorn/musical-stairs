#pragma once

// System Headers
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Dillon Tryhorn 2026

// Encode one cable-0 USB MIDI event
// Packet/CIN reference: USB-MIDI 1.0, section 4, table 4-1
// https://www.usb.org/sites/default/files/midi10.pdf
static inline bool usb_midi_encode_packet(uint8_t status, uint8_t data1,
                                         uint8_t data2, uint8_t packet[4])
{
    const uint8_t type = status >> 4;
    // Reject missing output buffers, unsupported messages, and invalid data bytes
    if (packet == NULL || type < 8 || type > 14 || type == 13 ||
        data1 > 127 || data2 > 127 || (type == 12 && data2 != 0))
    {
        return false;
    }

    // Write the USB MIDI header and channel message with its required padding
    packet[0] = type; // Cable 0 and the message's USB MIDI Code Index Number
    packet[1] = status;
    packet[2] = data1;
    packet[3] = data2;
    return true;
}

// Decode one received USB MIDI event into a channel message (Note Off through Pitch Bend)
// Padding, system, and SysEx packets return false; the stairs only use channel messages
// Packet/CIN reference: USB-MIDI 1.0, section 4, table 4-1
static inline bool usb_midi_decode_packet(const uint8_t packet[4], uint8_t *status,
                                         uint8_t *data1, uint8_t *data2)
{
    if (packet == NULL || status == NULL || data1 == NULL || data2 == NULL)
    {
        return false;
    }
    const uint8_t type = packet[0] & 0x0F; // Code Index Number; the upper nibble is the cable
    // A channel message's Code Index Number matches the upper nibble of its status byte
    if (type < 8 || type > 14 || (packet[1] >> 4) != type || packet[2] > 127 || packet[3] > 127)
    {
        return false;
    }
    *status = packet[1];
    *data1 = packet[2];
    *data2 = packet[3];
    return true;
}
