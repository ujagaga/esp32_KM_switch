#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_hidd.h"
#include "esp_hidd_gatts.h"
#include "ble_hid.h"

#define REPORT_ID_KBD   1
#define REPORT_ID_MOUSE 2
#define REPORT_ID_CONSUMER 3
#define MOUSE_PERIOD_MS 8   // USB mice report up to every 1 ms; BLE sends one report per connection event

static const char *TAG = "ble_hid";

static const char *device_name;
static esp_hidd_dev_t *hid_dev;
static volatile bool connected;

static const uint8_t report_map[] = {
    // Keyboard, report ID 1: modifiers, reserved, 6 key codes (same layout as USB boot report)
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, REPORT_ID_KBD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x05, 0x07, 0x19, 0x00, 0x29, 0xFF, 0x81, 0x00,
    0xC0,
    // Mouse, report ID 2: 5 buttons, X, Y, wheel
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, REPORT_ID_MOUSE, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0,
    // Consumer Control (media keys), report ID 3: one 16-bit usage
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, REPORT_ID_CONSUMER,
    0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
    0xC0,
};

static esp_hid_raw_report_map_t report_maps[] = {
    { .data = report_map, .len = sizeof(report_map) },
};

static esp_hid_device_config_t hid_config = {
    .vendor_id         = 0x16C0,
    .product_id        = 0x05DF,
    .version           = 0x0100,
    .manufacturer_name = "Espressif",
    .serial_number     = "0001",
    .report_maps       = report_maps,
    .report_maps_len   = 1,
};

static esp_bd_addr_t peer_addr;
static void mouse_task(void *arg);

// Open to any computer. Advertising stops while one is connected and restarts when it disconnects.
static void adv_start(void)
{
    esp_ble_adv_params_t adv_params = {
        .adv_int_min       = 0x20,
        .adv_int_max       = 0x30,
        .adv_type          = ADV_TYPE_IND,
        .own_addr_type     = BLE_ADDR_TYPE_PUBLIC,
        .channel_map       = ADV_CHNL_ALL,
        .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ble_gap_start_advertising(&adv_params));
}

static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_SEC_REQ_EVT:
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
        break;
    case ESP_GAP_BLE_UPDATE_CONN_PARAMS_EVT:
        ESP_LOGI(TAG, "connection interval %.2f ms", param->update_conn_params.conn_int * 1.25);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        if (param->ble_security.auth_cmpl.success) {
            ESP_LOGI(TAG, "paired/encrypted");
            memcpy(peer_addr, param->ble_security.auth_cmpl.bd_addr, sizeof(peer_addr));
            // Ask for a short connection interval (7.5-15 ms); the computer may refuse.
            esp_ble_conn_update_params_t conn = { .min_int = 6, .max_int = 12, .latency = 0, .timeout = 400 };
            memcpy(conn.bda, peer_addr, sizeof(conn.bda));
            esp_ble_gap_update_conn_params(&conn);
        } else {
            ESP_LOGE(TAG, "pairing failed: 0x%x", param->ble_security.auth_cmpl.fail_reason);
        }
        break;
    default:
        break;
    }
}

static void hidd_event_handler(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    switch ((esp_hidd_event_t)id) {
    case ESP_HIDD_START_EVENT:
        ESP_LOGI(TAG, "advertising as \"%s\"", device_name);
        adv_start();
        break;
    case ESP_HIDD_CONNECT_EVENT:
        ESP_LOGI(TAG, "host connected");
        connected = true;
        break;
    case ESP_HIDD_DISCONNECT_EVENT:
        ESP_LOGI(TAG, "host disconnected");
        connected = false;
        adv_start();
        break;
    default:
        break;
    }
}

static void gap_init(void)
{
    // No display/keypad on the device: "Just Works" pairing with Secure Connections + bonding.
    esp_ble_auth_req_t auth_req = ESP_LE_AUTH_REQ_SC_BOND;
    esp_ble_io_cap_t iocap = ESP_IO_CAP_NONE;
    uint8_t key_size = 16;
    uint8_t keys = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;

    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth_req, 1));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &iocap, 1));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, 1));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &keys, 1));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &keys, 1));

    static uint8_t hid_service_uuid128[] = {
        0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, 0x12, 0x18, 0x00, 0x00,
    };
    esp_ble_adv_data_t adv_data = {
        .include_name     = true,
        .appearance       = ESP_HID_APPEARANCE_KEYBOARD,
        .service_uuid_len = sizeof(hid_service_uuid128),
        .p_service_uuid   = hid_service_uuid128,
        .flag             = ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT,
    };
    ESP_ERROR_CHECK(esp_ble_gap_set_device_name(device_name));
    ESP_ERROR_CHECK(esp_ble_gap_config_adv_data(&adv_data));
}

void ble_hid_init(const char *name)
{
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();

    device_name = name;
    hid_config.device_name = name;
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT));
    ESP_ERROR_CHECK(esp_bt_controller_init(&bt_cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_BLE));
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    ESP_ERROR_CHECK(esp_ble_gap_register_callback(gap_event_handler));
    gap_init();
    ESP_ERROR_CHECK(esp_ble_gatts_register_callback(esp_hidd_gatts_event_handler));
    ESP_ERROR_CHECK(esp_hidd_dev_init(&hid_config, ESP_HID_TRANSPORT_BLE, hidd_event_handler, &hid_dev));
    xTaskCreate(mouse_task, "ble_mouse", 3072, NULL, 5, NULL);
}

void ble_hid_send_keyboard(const uint8_t report[8])
{
    if (connected) {
        esp_hidd_dev_input_set(hid_dev, 0, REPORT_ID_KBD, (uint8_t *)report, 8);
    }
}

// Movement is accumulated and sent every MOUSE_PERIOD_MS, so reports don't queue up in the
// BLE stack (that backlog is felt as lag). Button changes are sent at once.
static portMUX_TYPE mouse_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t mouse_buttons;
static int mouse_dx, mouse_dy, mouse_wheel;

static int take(int *acc)
{
    int v = *acc < -127 ? -127 : *acc > 127 ? 127 : *acc;
    *acc -= v;
    return v;
}

static void mouse_flush(bool force)
{
    uint8_t report[4];

    portENTER_CRITICAL(&mouse_lock);
    bool moved = mouse_dx || mouse_dy || mouse_wheel;
    report[0] = mouse_buttons;
    report[1] = (uint8_t)take(&mouse_dx);
    report[2] = (uint8_t)take(&mouse_dy);
    report[3] = (uint8_t)take(&mouse_wheel);
    portEXIT_CRITICAL(&mouse_lock);

    if ((moved || force) && connected) {
        esp_hidd_dev_input_set(hid_dev, 0, REPORT_ID_MOUSE, report, sizeof(report));
    }
}

static void mouse_task(void *arg)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(MOUSE_PERIOD_MS));
        mouse_flush(false);
    }
}

void ble_hid_send_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel)
{
    portENTER_CRITICAL(&mouse_lock);
    bool changed = (buttons & 0x1F) != mouse_buttons;
    mouse_buttons = buttons & 0x1F;
    mouse_dx += dx;
    mouse_dy += dy;
    mouse_wheel += wheel;
    portEXIT_CRITICAL(&mouse_lock);

    if (changed) {
        mouse_flush(true);
    }
}

void ble_hid_send_consumer(uint16_t usage)
{
    uint8_t report[2] = { usage & 0xFF, usage >> 8 };

    if (connected) {
        esp_hidd_dev_input_set(hid_dev, 0, REPORT_ID_CONSUMER, report, sizeof(report));
    }
}

bool ble_hid_connected(void)
{
    return connected;
}

void ble_hid_forget(void)
{
    int num = esp_ble_get_bond_device_num();
    esp_ble_bond_dev_t *list = calloc(num > 0 ? num : 1, sizeof(*list));

    ESP_LOGI(TAG, "forgetting %d bonded host(s)", num);
    if (list && esp_ble_get_bond_device_list(&num, list) == ESP_OK) {
        for (int i = 0; i < num; i++) {
            esp_ble_remove_bond_device(list[i].bd_addr);
        }
    }
    free(list);
    if (connected) {
        esp_ble_gap_disconnect(peer_addr);
    }
}
