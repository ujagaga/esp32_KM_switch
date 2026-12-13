#pragma once

#include <stdbool.h>
#include <stdint.h>

// BLE HID (HID over GATT) keyboard + mouse. Up to max_links computers stay connected at once;
// reports go to the selected one.
// name: advertised device name (must stay valid). max_links: 1..4.
void ble_hid_init(const char *name, int max_links);

// Selects the computer that gets the reports.
void ble_hid_select(const uint8_t addr[6]);

// 8-byte keyboard report: modifiers, reserved, 6 key codes (USB boot layout).
void ble_hid_send_keyboard(const uint8_t report[8]);

void ble_hid_send_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel);

// 16-bit Consumer Control usage (media key); 0 = released.
void ble_hid_send_consumer(uint16_t usage);

typedef struct {
    uint8_t addr[6];
    bool connected;
} ble_hid_peer_t;

// Bonded computers sorted by address (stable numbering), at most max. Returns the count.
int ble_hid_peers(ble_hid_peer_t *peers, int max);

// Removes all bonds and disconnects all computers.
void ble_hid_forget(void);
