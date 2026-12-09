#pragma once

#include <stdbool.h>
#include <stdint.h>

#define DISPLAY_CHIP_BLE 0xFF

typedef struct {
    uint8_t mac[6];
    uint8_t chip;       // esp_chip_model_t, or DISPLAY_CHIP_BLE for the BLE computer
    bool online;
} display_client_t;

void display_init(void);

// selected: index into clients, or -1 if none.
void display_show(const display_client_t *clients, int count, int selected);
