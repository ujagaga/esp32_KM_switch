#include <stddef.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_event.h"
#include "esp_chip_info.h"
#include "nvs_flash.h"
#include "mbedtls/md.h"
#include "km_link.h"
#include "km_key.h"

#define MAGIC    0x4B   // 'K'
#define HMAC_LEN 8

// Only the header and the used part of data go on air.
typedef struct __attribute__((packed)) {
    uint8_t magic;
    uint8_t type;
    uint8_t len;
    uint8_t data[KM_MAX_DATA];
} km_msg_t;

#define HDR_LEN 3

typedef struct __attribute__((packed)) {
    uint8_t magic;
    uint8_t type;
    uint8_t len;        // 2
    uint8_t role;
    uint8_t chip;
    uint8_t hmac[HMAC_LEN];
} km_beacon_t;

#define BEACON_SIGNED_LEN offsetof(km_beacon_t, hmac)

static const char *TAG = "km_link";
static const uint8_t key[16] = KM_KEY;
static const uint8_t broadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static uint8_t my_role;
static km_link_rx_cb_t rx_cb;

// HMAC-SHA256(key, sender MAC || beacon without hmac), truncated.
static void beacon_hmac(const uint8_t mac[6], const km_beacon_t *b, uint8_t out[HMAC_LEN])
{
    uint8_t buf[6 + BEACON_SIGNED_LEN];
    uint8_t full[32];

    memcpy(buf, mac, 6);
    memcpy(buf + 6, b, BEACON_SIGNED_LEN);
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, sizeof(key), buf, sizeof(buf), full);
    memcpy(out, full, HMAC_LEN);
}

static void add_peer(const uint8_t mac[6], bool encrypt)
{
    if (esp_now_is_peer_exist(mac)) {
        return;
    }
    esp_now_peer_info_t peer = {
        .channel = KM_WIFI_CHANNEL,
        .ifidx = WIFI_IF_STA,
        .encrypt = encrypt,
    };
    memcpy(peer.peer_addr, mac, 6);
    memcpy(peer.lmk, key, sizeof(key));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_now_add_peer(&peer));
}

static void recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    const km_msg_t *msg = (const km_msg_t *)data;

    if (len < HDR_LEN || msg->magic != MAGIC || HDR_LEN + msg->len > len) {
        return;
    }
    if (msg->type == KM_MSG_BEACON) {
        const km_beacon_t *b = (const km_beacon_t *)data;
        uint8_t expect[HMAC_LEN];
        if (len != sizeof(km_beacon_t) || b->role == my_role) {
            return;
        }
        beacon_hmac(info->src_addr, b, expect);
        if (memcmp(expect, b->hmac, HMAC_LEN) != 0) {
            ESP_LOGW(TAG, "beacon with bad HMAC from " MACSTR " (different key?)", MAC2STR(info->src_addr));
            return;
        }
        add_peer(info->src_addr, true);
    } else if (!esp_now_is_peer_exist(info->src_addr)) {
        return;
    }
    rx_cb(info->src_addr, msg->type, msg->data, msg->len);
}

static void beacon_task(void *arg)
{
    esp_chip_info_t chip;
    uint8_t mac[6];
    km_beacon_t b = { .magic = MAGIC, .type = KM_MSG_BEACON, .len = 2, .role = my_role };

    esp_chip_info(&chip);
    ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_STA, mac));
    b.chip = chip.model;
    beacon_hmac(mac, &b, b.hmac);
    ESP_LOGI(TAG, "my MAC " MACSTR, MAC2STR(mac));

    while (true) {
        esp_now_send(broadcast, (const uint8_t *)&b, sizeof(b));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void km_link_init(uint8_t role, km_link_rx_cb_t cb)
{
    my_role = role;
    rx_cb = cb;

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(KM_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE));
    // No power save: it delays ESP-NOW frames by up to a beacon interval.
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_set_pmk(key));
    ESP_ERROR_CHECK(esp_now_register_recv_cb(recv_cb));
    add_peer(broadcast, false);

    xTaskCreate(beacon_task, "km_beacon", 3072, NULL, 3, NULL);
}

void km_link_send(const uint8_t mac[6], uint8_t type, const void *data, size_t len)
{
    km_msg_t msg = { .magic = MAGIC, .type = type, .len = len };

    memcpy(msg.data, data, len);
    esp_now_send(mac, (const uint8_t *)&msg, HDR_LEN + len);
}
