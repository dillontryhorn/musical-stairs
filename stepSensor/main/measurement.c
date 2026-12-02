#include "measurement.h"
#include "analyze.h"
#include "transmit.h"
#include "ir_config.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "IR_CURTAIN";
/* Bit N = stair N, kept for the periodic debug log. */
static uint32_t last_baseline_mask = 0;
static uint32_t last_saw_ir_mask = 0;

/* ============================================================
 * PERFORM ONE COMPLETE MEASUREMENT
 * ============================================================ */

/*
 * One burst lights every stair's IR LEDs together, so one
 * measurement checks all stairs at once.
 */
static void perform_measurement(void)
{
    /*
     * ========================================================
     * STEP 1:
     *
     * Leave transmitter OFF for 500 us.
     * ========================================================
     */

    esp_rom_delay_us(
        IR_OFF_TIME_US
    );


    /*
     * ========================================================
     * STEP 2:
     *
     * Read every stair's baseline while OUR transmitter is
     * definitely off.
     * ========================================================
     */

    uint32_t baseline_high = 0;

    for (unsigned stair = 0; stair < IR_STAIR_COUNT; stair++)
    {
        if (gpio_get_level(ir_receiver_gpios[stair]) == 1)
        {
            baseline_high |= 1u << stair;
        }
    }


    last_baseline_mask = baseline_high;


    /*
     * ========================================================
     * STEP 3:
     *
     * Send exactly 19 cycles of ~38 kHz.
     * ========================================================
     */

    bool tx_success = transmit_ir_burst();


    /*
     * Don't classify a failed RMT transaction.
     */
    if (!tx_success)
    {
        /*
         * Fail safe: no stair has a valid reading.
         */
        for (unsigned stair = 0; stair < IR_STAIR_COUNT; stair++)
        {
            set_curtain_status(
                stair,
                CURTAIN_INVALID
            );
        }


        return;
    }


    /*
     * ========================================================
     * STEP 4:
     *
     * Record which receivers responded during our exact
     * transmit window.
     * ========================================================
     */

    uint32_t saw_ir =
        ir_detected_mask();


    /*
     * Extra safety:
     *
     * If a receiver is still LOW immediately after the
     * burst, count that as seeing IR.
     */
    for (unsigned stair = 0; stair < IR_STAIR_COUNT; stair++)
    {
        if (gpio_get_level(ir_receiver_gpios[stair]) == 0)
        {
            saw_ir |= 1u << stair;
        }
    }


    last_saw_ir_mask = saw_ir;


    /*
     * ========================================================
     * STEP 5:
     *
     * Compare each stair's baseline to its response.
     * ========================================================
     */

    for (unsigned stair = 0; stair < IR_STAIR_COUNT; stair++)
    {
        process_measurement(
            stair,
            (baseline_high >> stair) & 1u,
            ((saw_ir >> stair) & 1u) != 0
        );
    }
}


static const char *status_name(curtain_status_t status)
{
    switch (status)
    {
        case CURTAIN_CLEAR:

            return "CLEAR";


        case CURTAIN_BLOCKED:

            return "BLOCKED";


        case CURTAIN_INVALID:

            return "INVALID";


        default:

            return "STARTING";
    }
}


/* ============================================================
 * MEASUREMENT TASK
 * ============================================================ */

void ir_measurement_task(void *arg)
{
    uint32_t debug_counter = 0;


    while (1)
    {
        /*
         * One cycle takes approximately:
         *
         * 500 us OFF
         *
         * +
         *
         * 494 us transmitting
         *
         * ~994 us total
         *
         * plus RMT scheduling and the one-tick task delay below.
         */
        perform_measurement();

        // Yield to Wi-Fi and idle tasks; a busy polling loop can trip the watchdog.
        vTaskDelay(1);


        /*
         * Don't spam the serial monitor.
         */
        debug_counter++;


        if (debug_counter >= 250)
        {
            debug_counter = 0;


            for (unsigned stair = 0; stair < IR_STAIR_COUNT; stair++)
            {
                ESP_LOGI(
                    TAG,
                    "stair=%u  baseline=%lu  saw_IR=%lu  state=%s  timeouts=%lu",
                    stair,
                    (unsigned long)((last_baseline_mask >> stair) & 1u),
                    (unsigned long)((last_saw_ir_mask >> stair) & 1u),
                    status_name(get_curtain_status(stair)),
                    (unsigned long)get_rmt_timeout_count()
                );
            }
        }
    }
}
