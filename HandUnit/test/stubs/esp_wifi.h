#pragma once
#include <cstdint>
typedef int esp_err_t;
#define ESP_OK 0
typedef enum { WIFI_SECOND_CHAN_NONE = 0 } wifi_second_chan_t;
#define WIFI_PS_NONE 0
#define WIFI_IF_STA 0
esp_err_t esp_wifi_set_channel(uint8_t primary, wifi_second_chan_t second);
inline esp_err_t esp_wifi_set_ps(int) { return ESP_OK; }
