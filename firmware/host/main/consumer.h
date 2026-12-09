#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Finds the Consumer Control (media key) fields in a HID report descriptor and decodes them.
// Handles both layouts keyboards use: an array of usage codes, or one bit per key.

#define CONSUMER_MAX_FIELDS 4
#define CONSUMER_MAX_USAGES 32

typedef struct {
    uint8_t report_id;      // 0 = descriptor has no report IDs
    uint16_t bit_offset;    // after the report ID byte
    uint8_t size;           // bits per value
    uint8_t count;
    bool array;
    int32_t logical_min;
    uint16_t usage_min;     // array: code = usage_min + value - logical_min
    uint8_t usage_count;    // bitmap: bit i = usages[i]
    uint16_t usages[CONSUMER_MAX_USAGES];
} consumer_field_t;

typedef struct {
    bool has_report_ids;
    uint8_t field_count;
    consumer_field_t fields[CONSUMER_MAX_FIELDS];
} consumer_map_t;

// Returns true if the descriptor has at least one Consumer Control input field.
bool consumer_parse(const uint8_t *desc, size_t len, consumer_map_t *map);

// Returns true if the report belongs to the consumer fields; *usage = first pressed key, 0 = none.
bool consumer_decode(const consumer_map_t *map, const uint8_t *report, size_t len, uint16_t *usage);
