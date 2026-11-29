#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

uint8_t receiverAddress[] = {
  0xB0, 0xA7, 0x32, 0xDE, 0x95, 0xD8
};

unsigned int counter = 0;
bool ready = false;

void setup() {
  Serial.begin(115200);

  WiFi.mode(WIFI_STA);
  esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW initialization failed!");
    return;
  }

  esp_now_peer_info_t peerInfo = {};

  memcpy(peerInfo.peer_addr, receiverAddress, 6);

  peerInfo.channel = 1;
  peerInfo.ifidx = WIFI_IF_STA;
  peerInfo.encrypt = false;

  if (esp_now_add_peer(&peerInfo) != ESP_OK) {
    Serial.println("Failed to add receiver!");
    return;
  }

  ready = true;
  Serial.println("Sender is ready!");
}

void loop() {
  if (!ready) {
    delay(1000);
    return;
  }

  counter++;

  char message[40];

  snprintf(message, sizeof(message),
           "PUZZLE_SOLVED #%u", counter);

  esp_err_t result = esp_now_send(
    receiverAddress,
    (uint8_t *)message,
    strlen(message)
  );

  if (result == ESP_OK) {
    Serial.print("Submitted: ");
    Serial.println(message);
  } else {
    Serial.println("Send request failed!");
  }

  delay(2000);
}
