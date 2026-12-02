// Lights each stair's LED segment from the musical stairs ESP-NOW stair messages
// Arduino sketch for an ESP32 driving a NeoPixel strip (Adafruit NeoPixel library)
// The MIDI ESP32-S3 relays the sensors' messages here once STAIR_LED_RECEIVER_MAC in
// midi_interface/midi_esp32s3/main/midi_config.h is set to the MAC this sketch prints

#include <Adafruit_NeoPixel.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#define LED_PIN 18
#define NUM_LEDS 300
#define NUM_STAIRS 8

// Keep a stair lit this long after it is released, so a quick tap is still visible
#define LIGHT_TIME 500

// Must match STAIR_WIFI_CHANNEL in stair_message.h on the sensors and receivers
#define STAIR_WIFI_CHANNEL 1

// Same two-byte layout as stair_message_t in midi_interface/midi_esp32s3/main/stair_message.h
typedef struct
{
  uint8_t stair;    // stair index, 0 to NUM_STAIRS - 1
  uint8_t velocity; // 1-127 = pressed, 0 = released
} stair_message_t;

static_assert(sizeof(stair_message_t) == 2, "Expected two-byte stair message");

Adafruit_NeoPixel strip(NUM_LEDS, LED_PIN, NEO_GRB + NEO_KHZ800);
QueueHandle_t stairMessages;

bool held[NUM_STAIRS];
bool fading[NUM_STAIRS]; // Released but still inside LIGHT_TIME
bool lit[NUM_STAIRS];
unsigned long releaseTime[NUM_STAIRS];

// Runs in the Wi-Fi task: only queue the message and let loop() update the LEDs
void queueStairMessage(const uint8_t *data, int length)
{
  // Other packet types, such as 3-byte instrument changes, are not for the lights
  if (data == NULL || length != sizeof(stair_message_t))
  {
    return;
  }
  stair_message_t message;
  memcpy(&message, data, sizeof(message));
  xQueueSend(stairMessages, &message, 0);
}

// Arduino-ESP32 3.x passes receive info; 2.x passes the sender MAC
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onStairMessage(const esp_now_recv_info_t *, const uint8_t *data, int length)
#else
void onStairMessage(const uint8_t *, const uint8_t *data, int length)
#endif
{
  queueStairMessage(data, length);
}

void setup()
{
  Serial.begin(115200);

  strip.begin();
  strip.setBrightness(30);
  strip.clear();
  strip.show();

  stairMessages = xQueueCreate(32, sizeof(stair_message_t));

  // Same radio setup as the other boards: station mode, no access point, fixed channel
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.setSleep(false);
  esp_wifi_set_channel(STAIR_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);

  if (stairMessages == NULL || esp_now_init() != ESP_OK)
  {
    Serial.println("ESP-NOW setup failed; reset the board");
    while (true)
    {
      delay(1000);
    }
  }
  esp_now_register_recv_cb(onStairMessage);

  // Copy this address into STAIR_LED_RECEIVER_MAC on the MIDI ESP32-S3
  uint8_t mac[6];
  esp_wifi_get_mac(WIFI_IF_STA, mac);
  Serial.printf("LED receiver MAC: %02X:%02X:%02X:%02X:%02X:%02X, Wi-Fi channel %d\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], STAIR_WIFI_CHANNEL);
}

void loop()
{
  unsigned long now = millis();

  stair_message_t message;
  while (xQueueReceive(stairMessages, &message, 0) == pdTRUE)
  {
    if (message.stair >= NUM_STAIRS || message.velocity > 127)
    {
      Serial.printf("Rejected stair=%u velocity=%u\n", message.stair, message.velocity);
      continue;
    }
    bool pressed = message.velocity > 0;
    // Sensors repeat their state every 250 ms, so act only on changes
    if (pressed != held[message.stair])
    {
      held[message.stair] = pressed;
      fading[message.stair] = !pressed;
      releaseTime[message.stair] = now;
      Serial.printf("stair=%u %s\n", message.stair, pressed ? "pressed" : "released");
    }
  }

  // Redraw only the stairs that changed, since showing 300 LEDs takes about 9 ms
  bool changed = false;
  for (int stair = 0; stair < NUM_STAIRS; stair++)
  {
    if (fading[stair] && now - releaseTime[stair] >= LIGHT_TIME)
    {
      fading[stair] = false;
    }
    bool on = held[stair] || fading[stair];
    if (on != lit[stair])
    {
      lit[stair] = on;
      changed = true;
      int startLED = stair * NUM_LEDS / NUM_STAIRS;
      int endLED = (stair + 1) * NUM_LEDS / NUM_STAIRS;
      strip.fill(on ? strip.Color(255, 0, 0) : 0, startLED, endLED - startLED);
    }
  }
  if (changed)
  {
    strip.show();
  }

  delay(1);
}
