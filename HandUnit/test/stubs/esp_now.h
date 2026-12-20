#pragma once
#include "esp_wifi.h"
typedef enum { ESP_NOW_SEND_SUCCESS = 0, ESP_NOW_SEND_FAIL } esp_now_send_status_t;
typedef struct { int dummy; } esp_now_send_info_t;
typedef void (*esp_now_send_cb_t)(const esp_now_send_info_t*, esp_now_send_status_t);
typedef struct { uint8_t peer_addr[6]; uint8_t channel; bool encrypt; int ifidx; } esp_now_peer_info_t;
esp_err_t esp_now_init();
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t cb);
esp_err_t esp_now_add_peer(const esp_now_peer_info_t* p);
esp_err_t esp_now_send(const uint8_t* mac, const uint8_t* data, size_t len);
