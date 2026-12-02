#ifndef IR_CONFIG_H
#define IR_CONFIG_H

#include "driver/gpio.h"

/* ============================================================
 * PIN CONFIGURATION
 * ============================================================ */

/*
 * GPIO18 drives the IR LEDs of every stair, so all beams
 * fire in the same burst.
 *
 * Wire each LED with its own resistor:
 *
 * GPIO18 ---- 220 ohm ---- IR LED ---- GND
 *        |
 *        +---- 220 ohm ---- IR LED ---- GND
 *
 * Each LED draws about 9 mA, more than one GPIO should supply
 * once a second stair is added. With several stairs, let GPIO18
 * switch the LEDs through a transistor.
 */
#define IR_TX_GPIO             GPIO_NUM_18

/*
 * IR receiver outputs, one per stair.
 *
 * The first GPIO is stair 0 (middle C on the receiver), the
 * second is stair 1, and so on. List only connected receivers,
 * up to 8. Suggested ESP32 pins for all eight stairs:
 *
 * 21, 22, 23, 19, 25, 26, 27, 32
 *
 * Expected receiver behavior:
 *
 * No 38 kHz IR  -> HIGH
 * 38 kHz IR     -> LOW
 */
#define IR_RECEIVER_GPIOS      { GPIO_NUM_21, GPIO_NUM_22 }

#define IR_STAIR_COUNT \
    (sizeof((gpio_num_t[])IR_RECEIVER_GPIOS) / sizeof(gpio_num_t))

_Static_assert(IR_STAIR_COUNT >= 1 && IR_STAIR_COUNT <= 8,
               "The MIDI receiver supports 1 through 8 stairs");

/* Defined in transmit.c from IR_RECEIVER_GPIOS; index = stair. */
extern const gpio_num_t ir_receiver_gpios[IR_STAIR_COUNT];

/*
 * Onboard status LED.
 *
 * Every stair CLEAR            -> LED OFF
 * Any stair BLOCKED or INVALID -> LED ON
 */
#define STATUS_LED_GPIO        GPIO_NUM_2


/* ============================================================
 * RMT / IR CONFIGURATION
 * ============================================================ */

/*
 * 1 MHz RMT resolution:
 *
 * 1 tick = 1 microsecond
 */
#define RMT_RESOLUTION_HZ      1000000


/*
 * Approximate 38 kHz carrier:
 *
 * HIGH = 13 us
 * LOW  = 13 us
 *
 * Period = 26 us
 *
 * 1 / 26 us = 38.46 kHz
 */
#define IR_HIGH_US             13
#define IR_LOW_US              13


/*
 * Number of 38 kHz cycles in one burst.
 *
 * 19 * 26 us = 494 us
 */
#define IR_CARRIER_CYCLES      19


/*
 * Quiet time between bursts.
 */
#define IR_OFF_TIME_US         500


/*
 * How long we'll allow RMT to finish a ~494 us transmission.
 *
 * This is intentionally generous.
 */
#define RMT_TIMEOUT_MS         20


/* ============================================================
 * FILTERING
 * ============================================================ */

/*
 * Require several consecutive measurements before changing
 * the reported state.
 */
#define CLEAR_CONFIRM_COUNT      3
#define BLOCK_CONFIRM_COUNT      3
#define INVALID_CONFIRM_COUNT    3



#endif /* IR_CONFIG_H */
