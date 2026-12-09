// Log receiver: prints the host's log, received over ESP-NOW, on the USB Serial/JTAG console.
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "km_link.h"

static StreamBufferHandle_t buf;

// Runs in the Wi-Fi task: only buffer here, print in app_main (USB output can block).
static void rx_cb(const uint8_t mac[6], uint8_t type, const uint8_t *data, size_t len)
{
    if (type == KM_MSG_LOG) {
        xStreamBufferSend(buf, data, len, 0);
    }
}

void app_main(void)
{
    char chunk[KM_MAX_DATA];

    buf = xStreamBufferCreate(8192, 1);
    km_link_init(KM_ROLE_LOG, rx_cb);
    printf("log receiver: waiting for the host\n");

    while (true) {
        size_t n = xStreamBufferReceive(buf, chunk, sizeof(chunk), portMAX_DELAY);
        fwrite(chunk, 1, n, stdout);
        fflush(stdout);
    }
}
