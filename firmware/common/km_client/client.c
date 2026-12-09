// Client: USB keyboard + mouse dongle. Receives HID reports from the host over ESP-NOW
// and replays them to the computer it is plugged into. Same code for ESP32-S2 and ESP32-S3.
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "driver/gpio.h"
#include "tinyusb.h"
#include "class/hid/hid_device.h"
#include "km_link.h"

#define HOST_TIMEOUT_MS 1500

// LED on while this client is the host's selected target.
#if CONFIG_IDF_TARGET_ESP32S2
#define PIN_LED 17      // nanoUART-W1 board, active high
#endif

typedef struct {
    uint8_t type;
    uint8_t data[8];
} report_t;

static const char *TAG = "km_client";
static QueueHandle_t report_queue;
static uint8_t host_mac[6];
static bool host_known;

static const uint8_t kbd_report_desc[] = { TUD_HID_REPORT_DESC_KEYBOARD() };
static const uint8_t mouse_report_desc[] = { TUD_HID_REPORT_DESC_MOUSE() };
static const uint8_t consumer_report_desc[] = { TUD_HID_REPORT_DESC_CONSUMER() };

// Two boot-protocol interfaces (keyboard, mouse) so the dongle also works in BIOS/UEFI,
// plus one for media keys.
#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + 3 * TUD_HID_DESC_LEN)
static const uint8_t config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, 3, 0, CONFIG_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_HID_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_KEYBOARD, sizeof(kbd_report_desc), 0x81, 8, 10),
    TUD_HID_DESCRIPTOR(1, 0, HID_ITF_PROTOCOL_MOUSE, sizeof(mouse_report_desc), 0x82, 8, 10),
    TUD_HID_DESCRIPTOR(2, 0, HID_ITF_PROTOCOL_NONE, sizeof(consumer_report_desc), 0x83, 8, 10),
};

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    return instance == 0 ? kbd_report_desc : instance == 1 ? mouse_report_desc : consumer_report_desc;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    return 0;
}

// Keyboard LED output reports (Caps Lock etc.) are ignored.
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize)
{
}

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

static bool wait_ready(uint8_t instance)
{
    for (int i = 0; i < 20; i++) {
        if (tud_hid_n_ready(instance)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return false;
}

static void send_report(const report_t *r)
{
    if (tud_suspended()) {
        tud_remote_wakeup();
        return;
    }
    if (r->type == KM_MSG_KEYBOARD && wait_ready(0)) {
        tud_hid_n_keyboard_report(0, 0, r->data[0], &r->data[2]);
    } else if (r->type == KM_MSG_MOUSE && wait_ready(1)) {
        tud_hid_n_mouse_report(1, 0, r->data[0], (int8_t)r->data[1], (int8_t)r->data[2], (int8_t)r->data[3], 0);
    } else if (r->type == KM_MSG_CONSUMER && wait_ready(2)) {
        tud_hid_n_report(2, 0, r->data, 2);
    }
}

void app_main(void)
{
    const tinyusb_config_t tusb_cfg = {
        .configuration_descriptor = config_desc,
    };
    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));

#ifdef PIN_LED
    const gpio_config_t led = { .pin_bit_mask = 1ULL << PIN_LED, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&led));
    gpio_set_level(PIN_LED, 0);
#endif

    report_queue = xQueueCreate(32, sizeof(report_t));
    km_link_init(KM_ROLE_CLIENT, rx_cb);

    // The host sends ALIVE only to the selected client, so silence also means "not selected".
    // Release everything if the host goes quiet (host reset or out of range) while a key is held.
    static const uint8_t zero[8] = { 0 };
    bool kbd_held = false, mouse_held = false, consumer_held = false;
    report_t r;
    while (true) {
        bool active = xQueueReceive(report_queue, &r, pdMS_TO_TICKS(HOST_TIMEOUT_MS));
#ifdef PIN_LED
        gpio_set_level(PIN_LED, active);
#endif
        if (active) {
            if (r.type == KM_MSG_ALIVE) {
                continue;   // only resets the timeout; must not wake a suspended computer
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
