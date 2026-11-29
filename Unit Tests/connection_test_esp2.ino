#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_arduino_version.h>

struct Message {
  char text[40];
};

QueueHandle_t inbox;

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onReceive(const esp_now_recv_info_t *info,
               const uint8_t *data, int len) {
#else
void onReceive(const uint8_t *mac,
               const uint8_t *data, int len) {
#endif
  Message msg = {};

  if (len > 0 && len < sizeof(msg.text)) {
    memcpy(msg.text, data, len);
    xQueueSend(inbox, &msg, 0);
  }
}

void setup() {
  Serial.begin(115200);

  WiFi.mode(WIFI_STA);
  esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);

  inbox = xQueueCreate(10, sizeof(Message));

  if (inbox == NULL || esp_now_init() != ESP_OK) {
    Serial.println("Initialization failed!");
    return;
  }

  esp_now_register_recv_cb(onReceive);

  Serial.println("Receiver is ready!");
  Serial.println(WiFi.macAddress());
}

void loop() {
  Message msg;

  if (inbox != NULL &&
      xQueueReceive(inbox, &msg, 0) == pdTRUE) {
    Serial.print("Received: ");
    Serial.println(msg.text);
  }

  delay(10);
}
