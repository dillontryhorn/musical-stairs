// This C File's Header
#include "led_bridge.h"

// System Headers
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// 3rd Party Headers
#include "esp_log.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

// Project Headers
#include "midi_config.h"
#include "stair_audio_protocol.h" // stair_audio_parse_mac
#include "stair_message.h"

// Dillon Tryhorn 2026

#if STAIR_LED_BRIDGE_ENABLED

#include "stair_player.h" // STAIR_COUNT

#define LED_BRIDGE_QUEUE_LENGTH 32
#define LED_BRIDGE_SEND_ATTEMPTS 3
#define LED_BRIDGE_RETRY_MS 2
// Keys send one Note On/Off, so repeat their state like sensors repeat theirs:
// every 250 ms while held and for 1 s after release
#define LED_BRIDGE_KEY_REPEAT_US 250000
#define LED_BRIDGE_KEY_RELEASE_REPEAT_US 1000000

typedef enum
{
    LED_SOURCE_SENSOR,
    LED_SOURCE_KEY,
    LED_SOURCE_COUNT,
} led_source_t;

typedef struct
{
    uint8_t stair;
    uint8_t velocity;
    uint8_t source; // led_source_t
} led_input_t;

static const char *TAG = "led_bridge";
static QueueHandle_t led_inputs;
static uint8_t receiver_mac[6];

// Report send errors without flooding the log at the sensors' repeat rate
static void log_send_failure(esp_err_t err)
{
    static int64_t next_failure_log;
    int64_t now = esp_timer_get_time();
    if (now >= next_failure_log)
    {
        ESP_LOGW(TAG, "LED stair message not sent: %s; later sensor updates will resend state",
                 esp_err_to_name(err));
        next_failure_log = now + 5000000;
    }
}

// Send one stair state to the LED ESP32 in the same two-byte format the sensors use
// The audio bridge owns the single ESP-NOW send callback and ignores other destinations,
// so LED sends do not wait for completion
// Unicast still gets MAC-layer retries, and repeated sensor and key states repair any lost LED update
static void send_stair(uint8_t stair, uint8_t velocity)
{
    const stair_message_t message = {stair, velocity};
    esp_err_t err = ESP_FAIL;
    for (unsigned attempt = 0; attempt < LED_BRIDGE_SEND_ATTEMPTS; ++attempt)
    {
        err = esp_now_send(receiver_mac, (const uint8_t *)&message, sizeof(message));
        // Out of send buffers: wait briefly, as the ESP-NOW API recommends, then retry
        if (err != ESP_ERR_ESPNOW_NO_MEM)
        {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(LED_BRIDGE_RETRY_MS));
    }
    if (err != ESP_OK)
    {
        log_send_failure(err);
    }
}

// Latest velocity from each input, per stair; only led_bridge_task touches it, so no locking is needed
static uint8_t input_velocity[LED_SOURCE_COUNT][STAIR_COUNT];

// Send a stair as pressed while either its sensor or its key is held
static void send_merged_stair(size_t stair)
{
    const uint8_t sensor = input_velocity[LED_SOURCE_SENSOR][stair];
    send_stair(stair, sensor ? sensor : input_velocity[LED_SOURCE_KEY][stair]);
}

// Merge sensor and key input so a sensor's 250 ms "released" repeat cannot turn off a held key,
// and send the merged state of each stair whenever either input reports it
static void led_bridge_task(void *arg)
{
    (void)arg;
    int64_t key_repeat_until[STAIR_COUNT] = {0};
    int64_t next_key_repeat = esp_timer_get_time() + LED_BRIDGE_KEY_REPEAT_US;
    while (true)
    {
        int64_t now = esp_timer_get_time();
        if (now >= next_key_repeat)
        {
            for (size_t stair = 0; stair < STAIR_COUNT; ++stair)
            {
                if (now < key_repeat_until[stair])
                {
                    send_merged_stair(stair);
                }
            }
            next_key_repeat = now + LED_BRIDGE_KEY_REPEAT_US;
        }

        led_input_t input;
        // Round up so the wait never ends just before the next repeat is due
        const TickType_t wait = pdMS_TO_TICKS((next_key_repeat - now) / 1000) + 1;
        if (xQueueReceive(led_inputs, &input, wait) != pdTRUE)
        {
            continue;
        }
        input_velocity[input.source][input.stair] = input.velocity;
        if (input.source == LED_SOURCE_KEY)
        {
            key_repeat_until[input.stair] = input.velocity > 0
                                            ? INT64_MAX
                                            : esp_timer_get_time() + LED_BRIDGE_KEY_RELEASE_REPEAT_US;
        }
        send_merged_stair(input.stair);
    }
}

// Add the LED peer to the existing ESP-NOW radio and start its forwarding worker
// Peer setup API: https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32/api-reference/network/esp_now.html#add-paired-device
void led_bridge_init(void)
{
    // Leave the shared radio untouched if the optional destination is missing or invalid
    if (!stair_audio_parse_mac(STAIR_LED_RECEIVER_MAC, receiver_mac))
    {
        ESP_LOGW(TAG, "Configure a nonzero unicast LED receiver STA MAC to enable ESP-NOW LED forwarding");
        return;
    }
    esp_now_peer_info_t peer =
    {
        .channel = STAIR_WIFI_CHANNEL,
        .ifidx = WIFI_IF_STA,
        .encrypt = false,
    };
    memcpy(peer.peer_addr, receiver_mac, sizeof(receiver_mac));
    esp_err_t err = esp_now_add_peer(&peer);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Add LED receiver peer: %s; LED bridge disabled", esp_err_to_name(err));
        return;
    }

    // Runs before the receive callback is registered, so forwarding sees a complete setup
    led_inputs = xQueueCreate(LED_BRIDGE_QUEUE_LENGTH, sizeof(led_input_t));
    if (led_inputs == NULL)
    {
        esp_now_del_peer(receiver_mac);
        ESP_LOGE(TAG, "Allocate LED message queue failed; LED bridge disabled");
        return;
    }
    if (xTaskCreate(led_bridge_task, "led_bridge", 3072, NULL, 3, NULL) != pdPASS)
    {
        vQueueDelete(led_inputs);
        led_inputs = NULL;
        esp_now_del_peer(receiver_mac);
        ESP_LOGE(TAG, "Create LED forwarding worker failed; LED bridge disabled");
        return;
    }
    ESP_LOGI(TAG, "ESP-NOW LED receiver %s, shared sensor channel %d",
             STAIR_LED_RECEIVER_MAC, STAIR_WIFI_CHANNEL);
}

// Queue the message without waiting in the sensor receive callback
void led_bridge_forward(uint8_t stair, uint8_t velocity)
{
    if (led_inputs == NULL || stair >= STAIR_COUNT || velocity > 127)
    {
        return;
    }
    const led_input_t input = {stair, velocity, LED_SOURCE_SENSOR};
    // Drop on a full queue; the sensor's next state repeat restores the LEDs
    xQueueSend(led_inputs, &input, 0);
}

// Called from the main task, which can wait briefly: unlike a sensor, a key reports each change only once
void led_bridge_forward_key(uint8_t stair, uint8_t velocity)
{
    if (led_inputs == NULL || stair >= STAIR_COUNT || velocity > 127)
    {
        return;
    }
    const led_input_t input = {stair, velocity, LED_SOURCE_KEY};
    if (xQueueSend(led_inputs, &input, pdMS_TO_TICKS(10)) != pdTRUE)
    {
        ESP_LOGW(TAG, "LED queue full; key %s for stair %u lost",
                 velocity > 0 ? "press" : "release", (unsigned)stair);
    }
}

#else

// Leave the existing ESP-NOW receiver unchanged when LED forwarding is disabled
void led_bridge_init(void)
{
}

// Drop sensor messages when LED forwarding is disabled
void led_bridge_forward(uint8_t stair, uint8_t velocity)
{
    (void)stair;
    (void)velocity;
}

// Drop Casio key changes when LED forwarding is disabled
void led_bridge_forward_key(uint8_t stair, uint8_t velocity)
{
    (void)stair;
    (void)velocity;
}

#endif
