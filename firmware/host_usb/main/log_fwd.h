#pragma once

#include <stdint.h>

// Copies the log (still printed on UART0) to a log receiver over ESP-NOW (firmware/log_receiver).
// Up to 4 KB is kept while no receiver is around, so the startup log is not lost.
void log_fwd_init(void);

// Called when a log receiver's beacon arrives.
void log_fwd_set_receiver(const uint8_t mac[6]);
