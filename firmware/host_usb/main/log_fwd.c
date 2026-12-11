#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "km_link.h"
#include "log_fwd.h"

static StreamBufferHandle_t buf;
static SemaphoreHandle_t write_lock;   // a stream buffer allows only one writer at a time
static vprintf_like_t uart_vprintf;
static uint8_t receiver[6];
static volatile bool have_receiver;

static int log_vprintf(const char *fmt, va_list args)
{
    char line[256];
    va_list copy;

    va_copy(copy, args);
    int n = vsnprintf(line, sizeof(line), fmt, copy);
    va_end(copy);
    if (n > 0 && xSemaphoreTake(write_lock, pdMS_TO_TICKS(10))) {
        xStreamBufferSend(buf, line, n < sizeof(line) ? n : sizeof(line) - 1, 0);   // drops when full
        xSemaphoreGive(write_lock);
    }
    return uart_vprintf(fmt, args);
}

static void send_task(void *arg)
{
    uint8_t chunk[KM_MAX_DATA];

    while (true) {
        if (!have_receiver) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        size_t n = xStreamBufferReceive(buf, chunk, sizeof(chunk), portMAX_DELAY);
        if (n > 0) {
            km_link_send(receiver, KM_MSG_LOG, chunk, n);
            vTaskDelay(pdMS_TO_TICKS(5));   // don't overrun the ESP-NOW send queue
        }
    }
}

void log_fwd_init(void)
{
    buf = xStreamBufferCreate(4096, 1);
    write_lock = xSemaphoreCreateMutex();
    xTaskCreate(send_task, "log_fwd", 3072, NULL, 2, NULL);
    uart_vprintf = esp_log_set_vprintf(log_vprintf);
}

void log_fwd_set_receiver(const uint8_t mac[6])
{
    if (!have_receiver) {
        memcpy(receiver, mac, 6);
        have_receiver = true;
        ESP_LOGI("log_fwd", "log receiver " MACSTR, MAC2STR(mac));
    }
}
