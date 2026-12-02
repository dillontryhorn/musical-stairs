#include "analyze.h"
#include "ir_config.h"
#include "step_sender.h"
#include <stdint.h>
#include "esp_log.h"

static const char *TAG = "IR_CURTAIN";

/*
 * Every stair keeps its own filter counts and press state.
 * Zero-initialized, so each stair starts as CURTAIN_STARTING.
 */
typedef struct
{
    curtain_status_t status;
    uint32_t clear_count;
    uint32_t blocked_count;
    uint32_t invalid_count;
    bool pressed;

} stair_curtain_t;

static stair_curtain_t curtains[IR_STAIR_COUNT];

/* ============================================================
 * STATUS HANDLING
 * ============================================================ */

/*
 * The one status LED is off only when every stair is clear.
 */
static void update_status_led(void)
{
    bool all_clear = true;

    for (unsigned stair = 0; stair < IR_STAIR_COUNT; stair++)
    {
        if (curtains[stair].status != CURTAIN_CLEAR)
        {
            all_clear = false;
        }
    }

    gpio_set_level(
        STATUS_LED_GPIO,
        all_clear ? 0 : 1
    );
}


void set_curtain_status(
    unsigned stair,
    curtain_status_t new_status)
{
    stair_curtain_t *curtain = &curtains[stair];

    /*
     * Don't repeat logs / GPIO writes unless the state
     * actually changed.
     */
    if (new_status == curtain->status)
    {
        return;
    }


    curtain->status = new_status;

    // Faults do not trigger notes or rearm a held step.
    if (new_status == CURTAIN_BLOCKED && !curtain->pressed) {
        step_sender_set_pressed(stair, true);
        curtain->pressed = true;
    } else if (new_status == CURTAIN_CLEAR && curtain->pressed) {
        step_sender_set_pressed(stair, false);
        curtain->pressed = false;
    }


    update_status_led();


    switch (new_status)
    {
        case CURTAIN_CLEAR:

            ESP_LOGI(
                TAG,
                "Stair %u CURTAIN CLEAR",
                stair
            );

            break;


        case CURTAIN_BLOCKED:

            ESP_LOGW(
                TAG,
                "Stair %u CURTAIN BLOCKED",
                stair
            );

            break;


        case CURTAIN_INVALID:

            ESP_LOGE(
                TAG,
                "Stair %u DETECTOR INVALID",
                stair
            );

            break;


        case CURTAIN_STARTING:

        default:

            break;
    }
}


/* ============================================================
 * PROCESS A COMPLETE MEASUREMENT
 * ============================================================ */

void process_measurement(
    unsigned stair,
    int baseline,
    bool saw_ir)
{
    stair_curtain_t *curtain = &curtains[stair];

    /*
     * ========================================================
     * CLEAR
     * ========================================================
     *
     * Before transmitting:
     *
     * receiver HIGH
     *
     * During our burst:
     *
     * receiver goes LOW
     *
     *
     * HIGH -> LOW
     *
     * This is our desired response.
     */

    if ((baseline == 1) && saw_ir)
    {
        curtain->blocked_count = 0;

        curtain->invalid_count = 0;


        if (curtain->clear_count < CLEAR_CONFIRM_COUNT)
        {
            curtain->clear_count++;
        }


        if (curtain->clear_count >= CLEAR_CONFIRM_COUNT)
        {
            set_curtain_status(
                stair,
                CURTAIN_CLEAR
            );
        }
    }


    /*
     * ========================================================
     * BLOCKED
     * ========================================================
     *
     * Receiver starts HIGH.
     *
     * We transmit our burst.
     *
     * Receiver never goes LOW.
     *
     * Therefore the receiver didn't see our IR.
     */

    else if ((baseline == 1) && !saw_ir)
    {
        curtain->clear_count = 0;

        curtain->invalid_count = 0;


        if (curtain->blocked_count < BLOCK_CONFIRM_COUNT)
        {
            curtain->blocked_count++;
        }


        if (curtain->blocked_count >= BLOCK_CONFIRM_COUNT)
        {
            set_curtain_status(
                stair,
                CURTAIN_BLOCKED
            );
        }
    }


    /*
     * ========================================================
     * INVALID
     * ========================================================
     *
     * Receiver was already LOW before we transmitted.
     *
     * We therefore don't have a valid baseline.
     */

    else
    {
        curtain->clear_count = 0;

        curtain->blocked_count = 0;


        if (curtain->invalid_count < INVALID_CONFIRM_COUNT)
        {
            curtain->invalid_count++;
        }


        if (curtain->invalid_count >= INVALID_CONFIRM_COUNT)
        {
            set_curtain_status(
                stair,
                CURTAIN_INVALID
            );
        }
    }
}


curtain_status_t get_curtain_status(unsigned stair)
{
    return curtains[stair].status;
}
