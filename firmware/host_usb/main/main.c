// Host: USB host for a keyboard + mouse (through a hub). Forwards their reports to the selected
// target: one of the BLE computers, or a client dongle over ESP-NOW. The LCD shows the selection.
// BOOT short press or Scroll Lock: next online target. BOOT held 3 s: forget BLE bonds and drop the BLE computers.
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs.h"
#include "driver/gpio.h"
#include "usb/usb_host.h"
#include "usb/hid_host.h"
#include "usb/hid_usage_keyboard.h"
#include "usb/hid_usage_mouse.h"
#include "km_link.h"
#include "display.h"
#include "ble_hid.h"
#include "consumer.h"
#include "log_fwd.h"

#define PIN_BOOT          0
#define MAX_CLIENTS       8
#define ONLINE_TIMEOUT_MS 3000
#define ALIVE_PERIOD_MS   500
#define LONG_PRESS_MS     3000
#define MAX_CONSUMER_IFS  4
#define MAX_BLE_LINKS     3   // computers connected over BLE at once
#define MAX_BLE_PEERS     CONFIG_BT_SMP_MAX_BONDS
#define MAX_TARGETS       (MAX_BLE_PEERS + MAX_CLIENTS)

typedef struct {
    hid_host_device_handle_t handle;
    hid_host_driver_event_t event;
} hid_device_event_t;

typedef struct {
    uint8_t mac[6];
    uint8_t chip;
    TickType_t last_seen;
} client_t;

static const char *TAG = "km_host";
static QueueHandle_t hid_device_queue;

static void hid_interface_callback(hid_host_device_handle_t handle, const hid_host_interface_event_t event, void *arg);

// Non-boot HID interfaces that carry media keys.
typedef struct {
    bool used;
    consumer_map_t map;
    uint16_t usage;     // last sent
} consumer_if_t;
static consumer_if_t consumer_ifs[MAX_CONSUMER_IFS];

// Targets: the bonded BLE computers, then the clients, each sorted by address so the numbering
// is stable across reboots. selected_ble tells which kind selected_mac is.
static SemaphoreHandle_t clients_lock;
static client_t clients[MAX_CLIENTS];
static int client_count;
static uint8_t selected_mac[6];
static bool selected_ble;

static bool is_online(const client_t *c, TickType_t now)
{
    return now - c->last_seen < pdMS_TO_TICKS(ONLINE_TIMEOUT_MS);
}

static void save_selected(void)
{
    nvs_handle_t nvs;
    if (nvs_open("km_host", NVS_READWRITE, &nvs) == ESP_OK) {
        nvs_set_blob(nvs, "selected", selected_mac, 6);
        nvs_set_u8(nvs, "sel_ble", selected_ble);
        nvs_commit(nvs);
        nvs_close(nvs);
    }
}

static void load_selected(void)
{
    nvs_handle_t nvs;
    size_t len = 6;
    uint8_t ble = 0;
    if (nvs_open("km_host", NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_blob(nvs, "selected", selected_mac, &len);
        nvs_get_u8(nvs, "sel_ble", &ble);
        nvs_close(nvs);
    }
    selected_ble = ble;
    if (selected_ble) {
        ble_hid_select(selected_mac);
    }
}

static void send_selected(uint8_t type, const void *data, size_t len)
{
    uint8_t mac[6];

    xSemaphoreTake(clients_lock, portMAX_DELAY);
    memcpy(mac, selected_mac, 6);
    bool ble = selected_ble;
    xSemaphoreGive(clients_lock);
    if (!ble) {
        km_link_send(mac, type, data, len);
    } else if (type == KM_MSG_KEYBOARD) {
        ble_hid_send_keyboard(data);
    } else if (type == KM_MSG_MOUSE) {
        const int8_t *m = data;
        ble_hid_send_mouse(m[0], m[1], m[2], m[3]);
    } else if (type == KM_MSG_CONSUMER) {
        const uint8_t *u = data;
        ble_hid_send_consumer(u[0] | u[1] << 8);
    }
}

static void rx_cb(const uint8_t mac[6], uint8_t type, const uint8_t *data, size_t len)
{
    if (type != KM_MSG_BEACON || len < 2) {
        return;
    }
    if (data[0] == KM_ROLE_LOG) {
        log_fwd_set_receiver(mac);
        return;
    }
    xSemaphoreTake(clients_lock, portMAX_DELAY);
    int i = 0;
    while (i < client_count && memcmp(clients[i].mac, mac, 6) < 0) {
        i++;
    }
    if (i == client_count || memcmp(clients[i].mac, mac, 6) != 0) {
        if (client_count == MAX_CLIENTS) {
            xSemaphoreGive(clients_lock);
            return;
        }
        memmove(&clients[i + 1], &clients[i], (client_count - i) * sizeof(client_t));
        memcpy(clients[i].mac, mac, 6);
        client_count++;
        ESP_LOGI(TAG, "client " MACSTR " found", MAC2STR(mac));
    }
    clients[i].chip = data[1];
    clients[i].last_seen = xTaskGetTickCount();
    xSemaphoreGive(clients_lock);
}

// Moves the selection to the next online target, releasing everything on the old one first.
static void select_next(void)
{
    static const uint8_t zero[8] = { 0 };
    static ble_hid_peer_t peers[MAX_BLE_PEERS];
    TickType_t now = xTaskGetTickCount();

    send_selected(KM_MSG_KEYBOARD, zero, 8);
    send_selected(KM_MSG_MOUSE, zero, 4);
    send_selected(KM_MSG_CONSUMER, zero, 2);

    int ble_count = ble_hid_peers(peers, MAX_BLE_PEERS);
    xSemaphoreTake(clients_lock, portMAX_DELAY);
    int targets = ble_count + client_count;
    int cur = -1;
    for (int i = 0; i < ble_count; i++) {
        if (selected_ble && memcmp(peers[i].addr, selected_mac, 6) == 0) {
            cur = i;
        }
    }
    for (int i = 0; i < client_count; i++) {
        if (!selected_ble && memcmp(clients[i].mac, selected_mac, 6) == 0) {
            cur = ble_count + i;
        }
    }
    for (int n = 1; n <= targets; n++) {
        int t = (cur + n) % targets;
        bool ble = t < ble_count;
        if (ble ? peers[t].connected : is_online(&clients[t - ble_count], now)) {
            memcpy(selected_mac, ble ? peers[t].addr : clients[t - ble_count].mac, 6);
            selected_ble = ble;
            if (ble) {
                ble_hid_select(selected_mac);
            }
            ESP_LOGI(TAG, "selected target %d", t + 1);
            save_selected();
            break;
        }
    }
    xSemaphoreGive(clients_lock);
}

// Returns the selected target's index, or -1 if the selection is none of the known targets.
static int refresh_display(void)
{
    static display_client_t shown[MAX_TARGETS];
    static int shown_count = -1, shown_sel = -2;
    static display_client_t list[MAX_TARGETS];
    static ble_hid_peer_t peers[MAX_BLE_PEERS];
    TickType_t now = xTaskGetTickCount();
    int sel = -1;

    int ble_count = ble_hid_peers(peers, MAX_BLE_PEERS);
    memset(list, 0, sizeof(list));
    xSemaphoreTake(clients_lock, portMAX_DELAY);
    for (int i = 0; i < ble_count; i++) {
        memcpy(list[i].mac, peers[i].addr, 6);
        list[i].chip = DISPLAY_CHIP_BLE;
        list[i].online = peers[i].connected;
        if (selected_ble && memcmp(peers[i].addr, selected_mac, 6) == 0) {
            sel = i;
        }
    }
    int count = ble_count + client_count;
    for (int i = ble_count; i < count; i++) {
        const client_t *c = &clients[i - ble_count];
        memcpy(list[i].mac, c->mac, 6);
        list[i].chip = c->chip;
        list[i].online = is_online(c, now);
        if (!selected_ble && memcmp(c->mac, selected_mac, 6) == 0) {
            sel = i;
        }
    }
    xSemaphoreGive(clients_lock);

    if (count != shown_count || sel != shown_sel || memcmp(list, shown, count * sizeof(list[0])) != 0) {
        display_show(list, count, sel);
        memcpy(shown, list, sizeof(shown));
        shown_count = count;
        shown_sel = sel;
    }
    return sel;
}

// BOOT button, keep-alive to the selected client, display refresh.
static void control_task(void *arg)
{
    const gpio_config_t btn = {
        .pin_bit_mask = 1ULL << PIN_BOOT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn));

    TickType_t pressed_at = 0, last_alive = 0;
    bool was_pressed = false, long_done = false;
    while (true) {
        TickType_t now = xTaskGetTickCount();
        bool pressed = gpio_get_level(PIN_BOOT) == 0;
        if (pressed && !was_pressed) {
            pressed_at = now;
            long_done = false;
        } else if (pressed && !long_done && now - pressed_at >= pdMS_TO_TICKS(LONG_PRESS_MS)) {
            ble_hid_forget();
            long_done = true;
        } else if (!pressed && was_pressed && !long_done) {
            select_next();
        }
        was_pressed = pressed;

        if (now - last_alive >= pdMS_TO_TICKS(ALIVE_PERIOD_MS)) {
            last_alive = now;
            send_selected(KM_MSG_ALIVE, NULL, 0);
            // Nothing selected (first start, or its BLE bond was removed): take the first online target.
            if (refresh_display() < 0) {
                select_next();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(30));   // also debounces the button
    }
}

static void keyboard_report(const uint8_t *data, size_t len)
{
    static bool scroll_lock_down;
    uint8_t report[8];
    bool scroll_lock = false;

    if (len < sizeof(hid_keyboard_input_report_boot_t)) {
        return;
    }
    // Scroll Lock switches target and is not forwarded.
    memcpy(report, data, 8);
    for (int i = 2; i < 8; i++) {
        if (report[i] == HID_KEY_SCROLL_LOCK) {
            report[i] = 0;
            scroll_lock = true;
        }
    }
    if (scroll_lock && !scroll_lock_down) {
        select_next();
    }
    scroll_lock_down = scroll_lock;
    send_selected(KM_MSG_KEYBOARD, report, 8);
}

static void mouse_report(const uint8_t *data, size_t len)
{
    if (len < sizeof(hid_mouse_input_report_boot_t)) {
        return;
    }
    // Byte 3 (wheel) is optional in boot protocol; many mice send it anyway.
    const uint8_t report[4] = { data[0] & 0x1F, data[1], data[2], len > 3 ? data[3] : 0 };
    send_selected(KM_MSG_MOUSE, report, sizeof(report));
}

static void consumer_report(consumer_if_t *cif, const uint8_t *data, size_t len)
{
    uint16_t usage;

    if (consumer_decode(&cif->map, data, len, &usage) && usage != cif->usage) {
        cif->usage = usage;
        const uint8_t msg[2] = { usage & 0xFF, usage >> 8 };
        send_selected(KM_MSG_CONSUMER, msg, sizeof(msg));
    }
}

// Opens a non-boot HID interface and keeps it if its report descriptor has media keys.
static void consumer_interface_connected(hid_host_device_handle_t handle, const hid_host_dev_params_t *params)
{
    consumer_if_t *cif = NULL;
    for (int i = 0; i < MAX_CONSUMER_IFS && !cif; i++) {
        if (!consumer_ifs[i].used) {
            cif = &consumer_ifs[i];
        }
    }
    if (!cif) {
        ESP_LOGW(TAG, "HID addr %d iface %d ignored (too many media-key interfaces)", params->addr, params->iface_num);
        return;
    }

    const hid_host_device_config_t dev_config = {
        .callback = hid_interface_callback,
        .callback_arg = cif,
    };
    ESP_ERROR_CHECK(hid_host_device_open(handle, &dev_config));
    size_t len = 0;
    const uint8_t *desc = hid_host_get_report_descriptor(handle, &len);
    if (!desc || !consumer_parse(desc, len, &cif->map)) {
        ESP_LOGI(TAG, "HID addr %d iface %d ignored (no media keys)", params->addr, params->iface_num);
        ESP_ERROR_CHECK_WITHOUT_ABORT(hid_host_device_close(handle));
        return;
    }
    ESP_LOGI(TAG, "HID addr %d iface %d connected: media keys", params->addr, params->iface_num);
    cif->used = true;
    cif->usage = 0;
    // Linux sends SET_IDLE to every HID interface; some keyboards stay silent without it. May STALL.
    ESP_ERROR_CHECK_WITHOUT_ABORT(hid_class_request_set_idle(handle, 0, 0));
    ESP_ERROR_CHECK(hid_host_device_start(handle));
}

static void hid_interface_callback(hid_host_device_handle_t handle, const hid_host_interface_event_t event, void *arg)
{
    uint8_t data[64];
    size_t len = 0;
    hid_host_dev_params_t params;

    ESP_ERROR_CHECK(hid_host_device_get_params(handle, &params));

    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT:
        ESP_ERROR_CHECK(hid_host_device_get_raw_input_report_data(handle, data, sizeof(data), &len));
        if (params.proto == HID_PROTOCOL_KEYBOARD) {
            keyboard_report(data, len);
        } else if (params.proto == HID_PROTOCOL_MOUSE) {
            mouse_report(data, len);
        } else {
            consumer_report(arg, data, len);
        }
        break;
    case HID_HOST_INTERFACE_EVENT_DISCONNECTED: {
        ESP_LOGI(TAG, "HID addr %d iface %d disconnected", params.addr, params.iface_num);
        // Release anything held at unplug so it doesn't stay stuck on the client.
        static const uint8_t zero[8] = { 0 };
        if (params.proto == HID_PROTOCOL_KEYBOARD) {
            send_selected(KM_MSG_KEYBOARD, zero, 8);
        } else if (params.proto == HID_PROTOCOL_MOUSE) {
            send_selected(KM_MSG_MOUSE, zero, 4);
        } else {
            send_selected(KM_MSG_CONSUMER, zero, 2);
            ((consumer_if_t *)arg)->used = false;
        }
        ESP_ERROR_CHECK(hid_host_device_close(handle));
        break;
    }
    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "HID addr %d iface %d transfer error", params.addr, params.iface_num);
        break;
    default:
        break;
    }
}

static void hid_device_connected(hid_host_device_handle_t handle)
{
    hid_host_dev_params_t params;
    ESP_ERROR_CHECK(hid_host_device_get_params(handle, &params));

    // Boot-protocol keyboard/mouse interfaces carry keys and pointer; media keys are on other interfaces.
    if (params.sub_class != HID_SUBCLASS_BOOT_INTERFACE) {
        consumer_interface_connected(handle, &params);
        return;
    }
    if (
            (params.proto != HID_PROTOCOL_KEYBOARD && params.proto != HID_PROTOCOL_MOUSE)) {
        ESP_LOGI(TAG, "HID addr %d iface %d ignored (subclass %d proto %d)",
                 params.addr, params.iface_num, params.sub_class, params.proto);
        return;
    }
    ESP_LOGI(TAG, "HID addr %d iface %d connected: %s", params.addr, params.iface_num,
             params.proto == HID_PROTOCOL_KEYBOARD ? "keyboard" : "mouse");

    const hid_host_device_config_t dev_config = {
        .callback = hid_interface_callback,
    };
    ESP_ERROR_CHECK(hid_host_device_open(handle, &dev_config));
    // Some devices STALL these class requests; not fatal.
    // Keyboards stay in report protocol (as on Linux): some disable their media-key interface in
    // boot protocol. Their report protocol uses the same 8-byte layout unless they do N-key rollover.
    if (params.proto == HID_PROTOCOL_KEYBOARD) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(hid_class_request_set_idle(handle, 0, 0));
    } else {
        ESP_ERROR_CHECK_WITHOUT_ABORT(hid_class_request_set_protocol(handle, HID_REPORT_PROTOCOL_BOOT));
    }
    ESP_ERROR_CHECK(hid_host_device_start(handle));
}

// Called from the HID driver task; defer work to app_main via queue.
static void hid_device_callback(hid_host_device_handle_t handle, const hid_host_driver_event_t event, void *arg)
{
    const hid_device_event_t evt = { .handle = handle, .event = event };
    xQueueSend(hid_device_queue, &evt, 0);
}

static void usb_lib_task(void *arg)
{
    const usb_host_config_t host_config = {
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    ESP_ERROR_CHECK(usb_host_install(&host_config));
    xTaskNotifyGive((TaskHandle_t)arg);

    while (true) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

void app_main(void)
{
    log_fwd_init();   // first, so the startup log is kept until a log receiver appears
    ESP_LOGI(TAG, "KM switch host starting");

    clients_lock = xSemaphoreCreateMutex();
    display_init();
    km_link_init(KM_ROLE_HOST, rx_cb);   // also initialises NVS, needed for BLE bonds
    load_selected();
    ble_hid_init("ESP32 KM Switch", MAX_BLE_LINKS);
    xTaskCreate(control_task, "control", 4096, NULL, 4, NULL);

    hid_device_queue = xQueueCreate(10, sizeof(hid_device_event_t));

    xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 4096, xTaskGetCurrentTaskHandle(), 2, NULL, 0);
    ulTaskNotifyTake(pdFALSE, portMAX_DELAY);

    const hid_host_driver_config_t hid_config = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = 0,
        .callback = hid_device_callback,
    };
    ESP_ERROR_CHECK(hid_host_install(&hid_config));

    ESP_LOGI(TAG, "Waiting for keyboard/mouse (direct or via hub)");

    hid_device_event_t evt;
    while (true) {
        if (xQueueReceive(hid_device_queue, &evt, portMAX_DELAY) &&
                evt.event == HID_HOST_DRIVER_EVENT_CONNECTED) {
            hid_device_connected(evt.handle);
        }
    }
}
