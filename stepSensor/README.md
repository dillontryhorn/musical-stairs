# IR step sensor

ESP-IDF 6.1 firmware ported from StepNote, with ESP-NOW initialization based on
the test sender. One ESP32 reads the IR beams of every stair (up to 8) and
reports each stair separately. The sensor board need not match the MIDI
receiver's ESP32-S3 chip.

## Wiring and configuration

Pins are set in [main/ir_config.h](main/ir_config.h):

| Signal | GPIO | Behavior |
| --- | --- | --- |
| IR transmitter | 18 | Every stair's IR LEDs, each with its own 220-ohm series resistor |
| Stair 0 IR receiver | 21 | Active low when it detects IR |
| Stair 1 IR receiver | 22 | Active low when it detects IR |
| Stairs 2–7 IR receivers | 23, 19, 25, 26, 27, 32 | Suggested; add them to `IR_RECEIVER_GPIOS` as stairs are connected |
| Status LED | 2 | Off when every stair is clear; on when any stair is blocked, starting, or invalid |

`IR_RECEIVER_GPIOS` lists one receiver per stair, in stair order: the first GPIO is
stair 0 (middle C on the MIDI receiver), the second is stair 1, and so on. List
only connected receivers; unlisted stairs are never reported. The default lists
two stairs.

All IR LEDs fire together from GPIO18. Each LED draws about 9 mA, so more than
two LEDs exceed what one GPIO should supply: with several stairs, have GPIO18
switch the LEDs through a transistor.

The default pins are for the ESP32. GPIO 22–25 do not exist on the ESP32-S3,
so choose other receiver pins before building for it. The GPIO2 output expects
a conventional active-high LED, not an addressable RGB LED.

Set the MIDI receiver's printed station MAC in `STEP_RECEIVER_MAC` in
[main/step_config.h](main/step_config.h). Its default matches the test sender:
`28:84:85:44:80:88`. `STEP_VELOCITY` sets the press velocity, 1 to 127
(default 100), for every stair.

The build includes the receiver's [stair_message.h](../midi_interface/midi_esp32s3/main/stair_message.h)
directly. Both boards therefore use its two-byte `stair_message_t` and Wi-Fi
channel (default 1). No access point or Wi-Fi credentials are needed.

## Behavior

The RMT transmitter sends 19 cycles at approximately 38.46 kHz after 500 us
of quiet time. Every receiver's baseline is read before the burst, and a
falling-edge ISR records which receivers responded during it. Each stair needs
three consecutive measurements to confirm clear, blocked, or invalid status,
independently of the other stairs. The measurement loop yields one RTOS tick
per measurement; actual response time includes that tick and RMT scheduling.

A confirmed blockage sends `{stair, 100}` by default. A confirmed clear beam
sends `{stair, 0}`, rearming the receiver. Holding a step does not repeat notes.
Invalid readings keep the diagnostic LED on but do not send a press or rearm
a held step. Startup sends a release for every stair to clear the receiver's
previous state; a beam already blocked at startup then triggers once.

A separate task sends transitions in order as they happen and repeats every
stair's state every 250 ms to recover a lost final update or receiver restart.
A receiver restart while a stair is blocked can consequently play that step
once. ESP-NOW radio delivery does not confirm USB MIDI playback. Very short transitions can still be lost
over radio; there is no application-level acknowledgment. A full 32-update
queue is logged. A missing send callback suspends radio sending until reset to
avoid confusing late callbacks; IR sensing and the LED continue running.

## Build and check

From this directory in an ESP-IDF PowerShell prompt:

```powershell
idf.py set-target esp32
# For an ESP32-S3 sensor instead: idf.py set-target esp32s3
idf.py build
idf.py -p COM5 flash monitor
```

With the MIDI receiver running, verify:

1. Align every beam: LED turns off and serial status reports CLEAR for each stair.
2. Block one stair: LED turns on and sender logs positive velocity for that stair only.
   If another stair also reports BLOCKED or never does, check its wiring and its
   position in `IR_RECEIVER_GPIOS`.
3. Keep it blocked: only one timed note plays.
4. Clear and block again: release velocity 0 rearms a new note.
5. Block two stairs together: each plays its own note.
6. Force a receiver output low before a burst: INVALID lights the LED without a new press.
7. Power off the MIDI board: send failures are logged while the sensor LED still responds.

Audio requires the receiver's USB MIDI device to be connected and ready.
