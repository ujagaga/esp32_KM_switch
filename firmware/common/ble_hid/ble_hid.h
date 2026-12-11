#pragma once

#include <stdbool.h>
#include <stdint.h>

// BLE HID (HID over GATT) keyboard + mouse. Any computer can connect; one at a time.
// name: advertised device name (must stay valid).
void ble_hid_init(const char *name);

// 8-byte keyboard report: modifiers, reserved, 6 key codes (USB boot layout).
void ble_hid_send_keyboard(const uint8_t report[8]);

void ble_hid_send_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel);

// 16-bit Consumer Control usage (media key); 0 = released.
void ble_hid_send_consumer(uint16_t usage);

bool ble_hid_connected(void);

// Removes all bonds and disconnects the current computer, if any.
void ble_hid_forget(void);
