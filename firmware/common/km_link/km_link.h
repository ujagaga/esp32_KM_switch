#pragma once

#include <stdint.h>
#include <stddef.h>

// ESP-NOW link between the host (USB keyboard/mouse side) and the clients (USB dongles).
//
// Both sides broadcast a beacon every second, authenticated with an HMAC of the shared key
// (km_key.h). A valid beacon adds its sender as an encrypted ESP-NOW peer (LMK = shared key),
// so HID data only goes over encrypted unicast.

#define KM_ROLE_HOST    1
#define KM_ROLE_CLIENT  2
#define KM_ROLE_LOG     3   // receives the host's log

#define KM_MSG_BEACON   1   // data: role, chip model (esp_chip_model_t)
#define KM_MSG_KEYBOARD 2   // data: 8-byte boot keyboard report
#define KM_MSG_MOUSE    3   // data: buttons, dx, dy, wheel
#define KM_MSG_ALIVE    4   // host -> selected client, every 500 ms
#define KM_MSG_CONSUMER 5   // data: 16-bit Consumer Control usage (media key), little endian; 0 = released
#define KM_MSG_LOG      6   // host -> log receiver: log text

#define KM_MAX_DATA     200

#define KM_WIFI_CHANNEL 1

// Called from the Wi-Fi task: keep it short.
typedef void (*km_link_rx_cb_t)(const uint8_t mac[6], uint8_t type, const uint8_t *data, size_t len);

// Initialises NVS, Wi-Fi (STA, fixed channel) and ESP-NOW, and starts the beacon task.
void km_link_init(uint8_t role, km_link_rx_cb_t cb);

// Encrypted unicast to a peer that has sent a valid beacon. len <= KM_MAX_DATA.
void km_link_send(const uint8_t mac[6], uint8_t type, const void *data, size_t len);
