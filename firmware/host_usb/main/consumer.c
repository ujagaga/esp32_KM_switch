#include <string.h>
#include "consumer.h"

#define PAGE_CONSUMER 0x0C

static uint32_t item_u(const uint8_t *p, int size)
{
    uint32_t v = 0;
    for (int i = 0; i < size; i++) {
        v |= (uint32_t)p[i] << (8 * i);
    }
    return v;
}

static int32_t item_s(const uint8_t *p, int size)
{
    uint32_t v = item_u(p, size);
    return size == 1 ? (int8_t)v : size == 2 ? (int16_t)v : (int32_t)v;
}

bool consumer_parse(const uint8_t *desc, size_t len, consumer_map_t *map)
{
    static uint16_t offsets[256];   // bit position per report ID; called from one task only
    uint16_t page = 0;
    uint8_t report_id = 0, size = 0, count = 0;
    int32_t logical_min = 0;
    uint16_t usage_min = 0, usages[CONSUMER_MAX_USAGES];
    uint8_t usage_count = 0;

    memset(map, 0, sizeof(*map));
    memset(offsets, 0, sizeof(offsets));
    for (size_t i = 0; i < len;) {
        uint8_t prefix = desc[i];
        int dsize = (prefix & 3) == 3 ? 4 : prefix & 3;
        if (prefix == 0xFE || i + 1 + dsize > len) {
            break;   // long items are not used by keyboards
        }
        const uint8_t *d = &desc[i + 1];
        uint32_t v = item_u(d, dsize);

        switch (prefix & 0xFC) {
        case 0x04: page = v; break;                       // Usage Page
        case 0x14: logical_min = item_s(d, dsize); break; // Logical Minimum
        case 0x74: size = v; break;                       // Report Size
        case 0x84: report_id = v; map->has_report_ids = true; break;
        case 0x94: count = v; break;                      // Report Count
        case 0x08:                                        // Usage
            if (usage_count < CONSUMER_MAX_USAGES) {
                usages[usage_count++] = v;
            }
            break;
        case 0x18: usage_min = v; break;                  // Usage Minimum
        case 0x80:                                        // Input
            if (page == PAGE_CONSUMER && !(v & 0x01) && map->field_count < CONSUMER_MAX_FIELDS) {
                consumer_field_t *f = &map->fields[map->field_count++];
                f->report_id = report_id;
                f->bit_offset = offsets[report_id];
                f->size = size;
                f->count = count;
                f->array = !(v & 0x02);
                f->logical_min = logical_min;
                f->usage_min = usage_count && f->array && !usage_min ? usages[0] : usage_min;
                f->usage_count = usage_count;
                memcpy(f->usages, usages, usage_count * sizeof(usages[0]));
            }
            offsets[report_id] += size * count;
            usage_count = usage_min = 0;
            break;
        case 0x90: case 0xB0: case 0xA0: case 0xC0:       // Output, Feature, Collection, End Collection
            usage_count = usage_min = 0;
            break;
        }
        i += 1 + dsize;
    }
    return map->field_count > 0;
}

static uint32_t read_bits(const uint8_t *data, size_t len, unsigned pos, unsigned n)
{
    uint32_t v = 0;
    for (unsigned b = 0; b < n; b++, pos++) {
        if (pos / 8 < len && (data[pos / 8] >> (pos % 8)) & 1) {
            v |= 1u << b;
        }
    }
    return v;
}

bool consumer_decode(const consumer_map_t *map, const uint8_t *report, size_t len, uint16_t *usage)
{
    uint8_t id = 0;
    bool matched = false;

    if (map->has_report_ids) {
        if (len < 1) {
            return false;
        }
        id = report[0];
        report++;
        len--;
    }
    *usage = 0;
    for (int i = 0; i < map->field_count; i++) {
        const consumer_field_t *f = &map->fields[i];
        if (f->report_id != id) {
            continue;
        }
        matched = true;
        for (int n = 0; n < f->count && !*usage; n++) {
            uint32_t v = read_bits(report, len, f->bit_offset + n * f->size, f->size);
            if (f->array && v != 0 && (int32_t)v >= f->logical_min) {
                *usage = f->usage_min + v - f->logical_min;
            } else if (!f->array && v) {
                *usage = n < f->usage_count ? f->usages[n] : f->usage_min + n;
            }
        }
    }
    return matched;
}
