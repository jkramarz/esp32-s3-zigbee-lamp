/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "zcl_basic.h"

#include <string.h>

struct basic_attribute {
    uint8_t id, type, length, value[12];
};

static const struct basic_attribute attributes[] = {
    {0x00, 0x20, 1, {3}}, /* ZCLVersion */
    {0x01, 0x20, 1, {1}}, /* ApplicationVersion */
    {0x04, 0x42, 8, {7, 'S', 't', 'i', 'c', 'k', 'S', '3'}},
    {0x05, 0x42, 11, {10, 'O', 'n', 'O', 'f', 'f', ' ', 'L', 'a', 'm', 'p'}},
    {0x07, 0x30, 1, {1}}, /* Mains, single phase */
};

size_t lamp_basic_read(const uint8_t *request, size_t size, uint8_t *reply, size_t capacity)
{
    if (size < 5 || ((size - 3) & 1u) || (request[0] & ~0x10u) || request[2] ||
        capacity < 3) {
        return 0;
    }
    reply[0] = 0x18;
    reply[1] = request[1];
    reply[2] = 0x01;
    size_t written = 3;
    for (size_t offset = 3; offset < size; offset += 2) {
        const struct basic_attribute *match = NULL;
        if (!request[offset + 1]) {
            for (size_t i = 0; i < sizeof attributes / sizeof attributes[0]; ++i) {
                if (attributes[i].id == request[offset]) {
                    match = &attributes[i];
                    break;
                }
            }
        }
        if (capacity - written < (match ? 4u + match->length : 3u)) {
            return 0;
        }
        reply[written++] = request[offset];
        reply[written++] = request[offset + 1];
        reply[written++] = match ? 0 : 0x86;
        if (match) {
            reply[written++] = match->type;
            memcpy(reply + written, match->value, match->length);
            written += match->length;
        }
    }
    return written;
}
