#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "ble_hid.h"

#define REPORT_ID_KBD   1
#define REPORT_ID_MOUSE 2
#define REPORT_ID_CONSUMER 3
#define MOUSE_PERIOD_MS 8   // USB mice report up to every 1 ms; BLE sends one report per connection event
#define MAX_LINKS       4   // CONFIG_BT_ACL_CONNECTIONS default

static const char *TAG = "ble_hid";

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

// GATT database: Battery, Device Information and HID services (HID over GATT profile).
// Values are answered by the stack (auto response). Notifications are sent to one connection
// only, so each computer sees input only while it is selected.
static const uint16_t uuid_primary = ESP_GATT_UUID_PRI_SERVICE;
static const uint16_t uuid_char = ESP_GATT_UUID_CHAR_DECLARE;
static const uint16_t uuid_cccd = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;
static const uint16_t uuid_bas = ESP_GATT_UUID_BATTERY_SERVICE_SVC;
static const uint16_t uuid_bat_level = ESP_GATT_UUID_BATTERY_LEVEL;
static const uint16_t uuid_dis = ESP_GATT_UUID_DEVICE_INFO_SVC;
static const uint16_t uuid_pnp_id = ESP_GATT_UUID_PNP_ID;
static const uint16_t uuid_hid = ESP_GATT_UUID_HID_SVC;
static const uint16_t uuid_hid_info = ESP_GATT_UUID_HID_INFORMATION;
static const uint16_t uuid_hid_ctrl = ESP_GATT_UUID_HID_CONTROL_POINT;
static const uint16_t uuid_proto_mode = ESP_GATT_UUID_HID_PROTO_MODE;
static const uint16_t uuid_report_map = ESP_GATT_UUID_HID_REPORT_MAP;
static const uint16_t uuid_report = ESP_GATT_UUID_HID_REPORT;
static const uint16_t uuid_report_ref = ESP_GATT_UUID_RPT_REF_DESCR;

static const uint8_t prop_read = ESP_GATT_CHAR_PROP_BIT_READ;
static const uint8_t prop_read_notify = ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_NOTIFY;
static const uint8_t prop_write_nr = ESP_GATT_CHAR_PROP_BIT_WRITE_NR;
static const uint8_t prop_read_write_nr = ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_WRITE_NR;

static uint8_t bat_level = 100;
static const uint8_t pnp_id[7] = { 0x02, 0xC0, 0x16, 0xDF, 0x05, 0x00, 0x01 };   // USB VID 0x16C0, PID 0x05DF, version 0x0100
static const uint8_t hid_info[4] = { 0x11, 0x01, 0x00, 0x03 };   // HID 1.11, no country, remote wake + normally connectable
static uint8_t proto_mode = 1;   // report protocol
static const uint8_t ref_kbd[2] = { REPORT_ID_KBD, 1 };   // report ID, input
static const uint8_t ref_mouse[2] = { REPORT_ID_MOUSE, 1 };
static const uint8_t ref_consumer[2] = { REPORT_ID_CONSUMER, 1 };

#define ATTR(uuid, perm, max_len, len, value) \
    { { ESP_GATT_AUTO_RSP }, { ESP_UUID_LEN_16, (uint8_t *)&(uuid), (perm), (max_len), (len), (uint8_t *)(value) } }
#define CHAR_DECL(prop) ATTR(uuid_char, ESP_GATT_PERM_READ, 1, 1, &(prop))
#define CCCD            ATTR(uuid_cccd, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE_ENCRYPTED, 2, 0, NULL)

static const esp_gatts_attr_db_t bas_db[] = {
    ATTR(uuid_primary, ESP_GATT_PERM_READ, 2, 2, &uuid_bas),
    CHAR_DECL(prop_read_notify),
    ATTR(uuid_bat_level, ESP_GATT_PERM_READ, 1, 1, &bat_level),
    CCCD,
};

static const esp_gatts_attr_db_t dis_db[] = {
    ATTR(uuid_primary, ESP_GATT_PERM_READ, 2, 2, &uuid_dis),
    CHAR_DECL(prop_read),
    ATTR(uuid_pnp_id, ESP_GATT_PERM_READ, sizeof(pnp_id), sizeof(pnp_id), pnp_id),
};

enum {
    HID_SVC,
    HID_INFO_CHAR, HID_INFO_VAL,
    HID_CTRL_CHAR, HID_CTRL_VAL,
    HID_PROTO_CHAR, HID_PROTO_VAL,
    HID_MAP_CHAR, HID_MAP_VAL,
    HID_KBD_CHAR, HID_KBD_VAL, HID_KBD_CCCD, HID_KBD_REF,
    HID_MOUSE_CHAR, HID_MOUSE_VAL, HID_MOUSE_CCCD, HID_MOUSE_REF,
    HID_CONSUMER_CHAR, HID_CONSUMER_VAL, HID_CONSUMER_CCCD, HID_CONSUMER_REF,
    HID_NB,
};

static const esp_gatts_attr_db_t hid_db[HID_NB] = {
    [HID_SVC]           = ATTR(uuid_primary, ESP_GATT_PERM_READ_ENCRYPTED, 2, 2, &uuid_hid),
    [HID_INFO_CHAR]     = CHAR_DECL(prop_read),
    [HID_INFO_VAL]      = ATTR(uuid_hid_info, ESP_GATT_PERM_READ, sizeof(hid_info), sizeof(hid_info), hid_info),
    [HID_CTRL_CHAR]     = CHAR_DECL(prop_write_nr),
    [HID_CTRL_VAL]      = ATTR(uuid_hid_ctrl, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, 1, 0, NULL),
    [HID_PROTO_CHAR]    = CHAR_DECL(prop_read_write_nr),
    [HID_PROTO_VAL]     = ATTR(uuid_proto_mode, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, 1, 1, &proto_mode),
    [HID_MAP_CHAR]      = CHAR_DECL(prop_read),
    [HID_MAP_VAL]       = ATTR(uuid_report_map, ESP_GATT_PERM_READ, sizeof(report_map), sizeof(report_map), report_map),
    [HID_KBD_CHAR]      = CHAR_DECL(prop_read_notify),
    [HID_KBD_VAL]       = ATTR(uuid_report, ESP_GATT_PERM_READ, 8, 0, NULL),
    [HID_KBD_CCCD]      = CCCD,
    [HID_KBD_REF]       = ATTR(uuid_report_ref, ESP_GATT_PERM_READ, 2, 2, ref_kbd),
    [HID_MOUSE_CHAR]    = CHAR_DECL(prop_read_notify),
    [HID_MOUSE_VAL]     = ATTR(uuid_report, ESP_GATT_PERM_READ, 4, 0, NULL),
    [HID_MOUSE_CCCD]    = CCCD,
    [HID_MOUSE_REF]     = ATTR(uuid_report_ref, ESP_GATT_PERM_READ, 2, 2, ref_mouse),
    [HID_CONSUMER_CHAR] = CHAR_DECL(prop_read_notify),
    [HID_CONSUMER_VAL]  = ATTR(uuid_report, ESP_GATT_PERM_READ, 2, 0, NULL),
    [HID_CONSUMER_CCCD] = CCCD,
    [HID_CONSUMER_REF]  = ATTR(uuid_report_ref, ESP_GATT_PERM_READ, 2, 2, ref_consumer),
};

enum { SVC_BAS, SVC_DIS, SVC_HID };   // created in this order, one after the other

// One per connected computer. Reports are sent only once the link is encrypted (paired).
typedef struct {
    bool used;
    bool encrypted;
    uint16_t conn_id;
    esp_bd_addr_t addr;
} link_t;

static const char *device_name;
static int max_links;
static esp_gatt_if_t gatt_if;
static uint16_t hid_handles[HID_NB];
static portMUX_TYPE links_lock = portMUX_INITIALIZER_UNLOCKED;
static link_t links[MAX_LINKS];
static esp_bd_addr_t selected;
static void mouse_task(void *arg);

// Open to any computer. Advertising runs while fewer than max_links computers are connected.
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

static link_t *find_link(const esp_bd_addr_t addr)
{
    for (int i = 0; i < max_links; i++) {
        if (links[i].used && memcmp(links[i].addr, addr, sizeof(esp_bd_addr_t)) == 0) {
            return &links[i];
        }
    }
    return NULL;
}

static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_SEC_REQ_EVT:
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
        break;
    case ESP_GAP_BLE_UPDATE_CONN_PARAMS_EVT:
        ESP_LOGI(TAG, ESP_BD_ADDR_STR " connection interval %.2f ms",
                 ESP_BD_ADDR_HEX(param->update_conn_params.bda), param->update_conn_params.conn_int * 1.25);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT: {
        const uint8_t *addr = param->ble_security.auth_cmpl.bd_addr;
        if (!param->ble_security.auth_cmpl.success) {
            ESP_LOGE(TAG, ESP_BD_ADDR_STR " pairing failed: 0x%x", ESP_BD_ADDR_HEX(addr), param->ble_security.auth_cmpl.fail_reason);
            break;
        }
        portENTER_CRITICAL(&links_lock);
        link_t *link = find_link(addr);
        if (link) {
            link->encrypted = true;
        }
        portEXIT_CRITICAL(&links_lock);
        if (!link) {
            ESP_LOGW(TAG, ESP_BD_ADDR_STR " paired, but no link has this address", ESP_BD_ADDR_HEX(addr));
            break;
        }
        ESP_LOGI(TAG, ESP_BD_ADDR_STR " paired/encrypted", ESP_BD_ADDR_HEX(addr));
        // Ask for a short connection interval (7.5-15 ms); the computer may refuse.
        esp_ble_conn_update_params_t conn = { .min_int = 6, .max_int = 12, .latency = 0, .timeout = 400 };
        memcpy(conn.bda, addr, sizeof(conn.bda));
        esp_ble_gap_update_conn_params(&conn);
        break;
    }
    default:
        break;
    }
}

static void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param)
{
    switch (event) {
    case ESP_GATTS_REG_EVT:
        gatt_if = gatts_if;
        esp_ble_gatts_create_attr_tab(bas_db, gatts_if, sizeof(bas_db) / sizeof(bas_db[0]), SVC_BAS);
        break;
    case ESP_GATTS_CREAT_ATTR_TAB_EVT:
        if (param->add_attr_tab.status != ESP_GATT_OK) {
            ESP_LOGE(TAG, "creating service %d failed: 0x%x", param->add_attr_tab.svc_inst_id, param->add_attr_tab.status);
            break;
        }
        if (param->add_attr_tab.svc_inst_id == SVC_BAS) {
            esp_ble_gatts_create_attr_tab(dis_db, gatts_if, sizeof(dis_db) / sizeof(dis_db[0]), SVC_DIS);
        } else if (param->add_attr_tab.svc_inst_id == SVC_DIS) {
            esp_ble_gatts_create_attr_tab(hid_db, gatts_if, HID_NB, SVC_HID);
        } else {
            memcpy(hid_handles, param->add_attr_tab.handles, sizeof(hid_handles));
        }
        esp_ble_gatts_start_service(param->add_attr_tab.handles[0]);
        break;
    case ESP_GATTS_START_EVT:
        if (param->start.service_handle == hid_handles[HID_SVC]) {
            ESP_LOGI(TAG, "advertising as \"%s\", up to %d computers", device_name, max_links);
            adv_start();
        }
        break;
    case ESP_GATTS_CONNECT_EVT: {
        int n = 1;
        link_t *link = NULL;
        portENTER_CRITICAL(&links_lock);
        for (int i = 0; i < max_links; i++) {
            if (links[i].used) {
                n++;
            } else if (!link) {
                link = &links[i];
            }
        }
        // A free link exists: advertising stops once max_links computers are connected.
        *link = (link_t){ .used = true, .conn_id = param->connect.conn_id };
        memcpy(link->addr, param->connect.remote_bda, sizeof(link->addr));
        portEXIT_CRITICAL(&links_lock);
        ESP_LOGI(TAG, ESP_BD_ADDR_STR " connected (%d/%d)", ESP_BD_ADDR_HEX(param->connect.remote_bda), n, max_links);
        esp_ble_set_encryption(param->connect.remote_bda, ESP_BLE_SEC_ENCRYPT_NO_MITM);
        if (n < max_links) {
            adv_start();
        }
        break;
    }
    case ESP_GATTS_DISCONNECT_EVT: {
        int n = 0;
        portENTER_CRITICAL(&links_lock);
        for (int i = 0; i < max_links; i++) {
            if (links[i].used) {
                n++;
                if (links[i].conn_id == param->disconnect.conn_id) {
                    links[i].used = false;
                }
            }
        }
        portEXIT_CRITICAL(&links_lock);
        ESP_LOGI(TAG, ESP_BD_ADDR_STR " disconnected: 0x%x", ESP_BD_ADDR_HEX(param->disconnect.remote_bda), param->disconnect.reason);
        if (n == max_links) {
            adv_start();
        }
        break;
    }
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
        .appearance       = ESP_BLE_APPEARANCE_HID_KEYBOARD,
        .service_uuid_len = sizeof(hid_service_uuid128),
        .p_service_uuid   = hid_service_uuid128,
        .flag             = ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT,
    };
    ESP_ERROR_CHECK(esp_ble_gap_set_device_name(device_name));
    ESP_ERROR_CHECK(esp_ble_gap_config_adv_data(&adv_data));
}

void ble_hid_init(const char *name, int links_max)
{
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();

    device_name = name;
    max_links = links_max;
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT));
    ESP_ERROR_CHECK(esp_bt_controller_init(&bt_cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_BLE));
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    ESP_ERROR_CHECK(esp_ble_gap_register_callback(gap_event_handler));
    gap_init();
    ESP_ERROR_CHECK(esp_ble_gatts_register_callback(gatts_event_handler));
    ESP_ERROR_CHECK(esp_ble_gatts_app_register(0));
    xTaskCreate(mouse_task, "ble_mouse", 3072, NULL, 5, NULL);
}

void ble_hid_select(const uint8_t addr[6])
{
    portENTER_CRITICAL(&links_lock);
    memcpy(selected, addr, sizeof(selected));
    portEXIT_CRITICAL(&links_lock);
}

// Sends an input report to the selected computer, if it is connected and paired.
static void send_report(int handle_idx, const uint8_t *data, uint16_t len)
{
    int conn_id = -1;

    portENTER_CRITICAL(&links_lock);
    for (int i = 0; i < max_links && conn_id < 0; i++) {
        if (links[i].used && links[i].encrypted && memcmp(links[i].addr, selected, sizeof(selected)) == 0) {
            conn_id = links[i].conn_id;
        }
    }
    portEXIT_CRITICAL(&links_lock);
    if (conn_id >= 0) {
        esp_ble_gatts_send_indicate(gatt_if, conn_id, hid_handles[handle_idx], len, (uint8_t *)data, false);
    }
}

void ble_hid_send_keyboard(const uint8_t report[8])
{
    send_report(HID_KBD_VAL, report, 8);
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

    if (moved || force) {
        send_report(HID_MOUSE_VAL, report, sizeof(report));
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

    send_report(HID_CONSUMER_VAL, report, sizeof(report));
}

static int addr_cmp(const void *a, const void *b)
{
    return memcmp(((const esp_ble_bond_dev_t *)a)->bd_addr, ((const esp_ble_bond_dev_t *)b)->bd_addr, sizeof(esp_bd_addr_t));
}

int ble_hid_peers(ble_hid_peer_t *peers, int max)
{
    int num = esp_ble_get_bond_device_num();
    esp_ble_bond_dev_t *list = calloc(num > 0 ? num : 1, sizeof(*list));
    int n = 0;

    if (list && esp_ble_get_bond_device_list(&num, list) == ESP_OK) {
        qsort(list, num, sizeof(*list), addr_cmp);
        portENTER_CRITICAL(&links_lock);
        for (; n < num && n < max; n++) {
            const link_t *link = find_link(list[n].bd_addr);
            memcpy(peers[n].addr, list[n].bd_addr, sizeof(peers[n].addr));
            peers[n].connected = link && link->encrypted;
        }
        portEXIT_CRITICAL(&links_lock);
    }
    free(list);
    return n;
}

void ble_hid_forget(void)
{
    int num = esp_ble_get_bond_device_num();
    esp_ble_bond_dev_t *list = calloc(num > 0 ? num : 1, sizeof(*list));
    esp_bd_addr_t connected[MAX_LINKS];
    int n = 0;

    ESP_LOGI(TAG, "forgetting %d bonded computer(s)", num);
    if (list && esp_ble_get_bond_device_list(&num, list) == ESP_OK) {
        for (int i = 0; i < num; i++) {
            esp_ble_remove_bond_device(list[i].bd_addr);
        }
    }
    free(list);
    portENTER_CRITICAL(&links_lock);
    for (int i = 0; i < max_links; i++) {
        if (links[i].used) {
            memcpy(connected[n++], links[i].addr, sizeof(esp_bd_addr_t));
        }
    }
    portEXIT_CRITICAL(&links_lock);
    for (int i = 0; i < n; i++) {
        esp_ble_gap_disconnect(connected[i]);
    }
}
