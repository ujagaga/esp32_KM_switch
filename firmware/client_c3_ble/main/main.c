// BLE client (ESP32-C3): receives HID reports from the host over ESP-NOW and sends them to a
// computer over BLE. To the host it is one more client; to the computer a BLE keyboard + mouse.
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "km_link.h"
#include "ble_hid.h"

#define HOST_TIMEOUT_MS 1500

typedef struct {
    uint8_t type;
    uint8_t data[8];
} report_t;

static const char *TAG = "km_c3_ble";
static QueueHandle_t report_queue;
static uint8_t host_mac[6];
static bool host_known;

// Runs in the Wi-Fi task: only queue here, send over BLE in app_main.
static void rx_cb(const uint8_t mac[6], uint8_t type, const uint8_t *data, size_t len)
{
    if (type == KM_MSG_BEACON) {
        if (data[0] != KM_ROLE_HOST) {
            return;
        }
        if (!host_known || memcmp(mac, host_mac, 6) != 0) {
            ESP_LOGI(TAG, "host " MACSTR, MAC2STR(mac));
            memcpy(host_mac, mac, 6);
            host_known = true;
        }
        return;
    }
    if (!host_known || memcmp(mac, host_mac, 6) != 0 || len > sizeof(((report_t *)0)->data)) {
        return;
    }
    report_t r = { .type = type };
    memcpy(r.data, data, len);
    xQueueSend(report_queue, &r, 0);
}

static void send_report(const report_t *r)
{
    if (r->type == KM_MSG_KEYBOARD) {
        ble_hid_send_keyboard(r->data);
    } else if (r->type == KM_MSG_MOUSE) {
        ble_hid_send_mouse(r->data[0], (int8_t)r->data[1], (int8_t)r->data[2], (int8_t)r->data[3]);
    } else if (r->type == KM_MSG_CONSUMER) {
        ble_hid_send_consumer(r->data[0] | r->data[1] << 8);
    }
}

void app_main(void)
{
    report_queue = xQueueCreate(32, sizeof(report_t));
    km_link_init(KM_ROLE_CLIENT, rx_cb);   // also initialises NVS, needed for BLE bonds
    ble_hid_init("ESP32 KM Switch C3");

    // The host sends ALIVE only to the selected client, so silence also means "not selected".
    // Release everything if the host goes quiet (host reset or out of range) while a key is held.
    static const uint8_t zero[8] = { 0 };
    bool kbd_held = false, mouse_held = false, consumer_held = false;
    report_t r;
    while (true) {
        if (xQueueReceive(report_queue, &r, pdMS_TO_TICKS(HOST_TIMEOUT_MS))) {
            if (r.type == KM_MSG_ALIVE) {
                continue;
            }
            if (r.type == KM_MSG_KEYBOARD) {
                kbd_held = memcmp(r.data, zero, 8) != 0;
            } else if (r.type == KM_MSG_MOUSE) {
                mouse_held = r.data[0] != 0;
            } else if (r.type == KM_MSG_CONSUMER) {
                consumer_held = r.data[0] || r.data[1];
            }
            send_report(&r);
        } else if (kbd_held || mouse_held || consumer_held) {
            ESP_LOGW(TAG, "host silent, releasing keys and buttons");
            report_t release = { .type = KM_MSG_KEYBOARD };
            send_report(&release);
            release.type = KM_MSG_MOUSE;
            send_report(&release);
            release.type = KM_MSG_CONSUMER;
            send_report(&release);
            kbd_held = mouse_held = consumer_held = false;
        }
    }
}
