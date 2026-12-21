/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "onoff.h"

enum {
    ZCL_GLOBAL = 0, ZCL_CLUSTER = 1, ZCL_DIRECTION_TO_CLIENT = 8,
    ZCL_MANUFACTURER = 4, ZCL_DISABLE_DEFAULT = 16,
    ZCL_READ = 0x00, ZCL_READ_RESPONSE = 0x01, ZCL_DEFAULT_RESPONSE = 0x0b,
    ZCL_SUCCESS = 0x00, ZCL_MALFORMED = 0x80, ZCL_UNSUPPORTED_CLUSTER_CMD = 0x81,
    ZCL_UNSUPPORTED_GENERAL_CMD = 0x82, ZCL_UNSUPPORTED_ATTRIBUTE = 0x86,
    ZCL_BOOLEAN = 0x10,
};

static size_t default_response(uint8_t control, uint8_t sequence, uint8_t command,
                               uint8_t status, uint8_t *out, size_t capacity)
{
    if (capacity < 5 || !out || (status == ZCL_SUCCESS && (control & ZCL_DISABLE_DEFAULT))) {
        return 0;
    }
    out[0] = ZCL_DIRECTION_TO_CLIENT | ZCL_DISABLE_DEFAULT;
    out[1] = sequence;
    out[2] = ZCL_DEFAULT_RESPONSE;
    out[3] = command;
    out[4] = status;
    return 5;
}

static size_t read_onoff(bool on, const uint8_t *in, size_t size, uint8_t *out, size_t capacity)
{
    if (size == 3 || ((size - 3) & 1u)) {
        return default_response(in[0], in[1], in[2], ZCL_MALFORMED, out, capacity);
    }
    size_t need = 3;
    for (size_t i = 3; i < size; i += 2) {
        size_t record = in[i] == 0 && in[i + 1] == 0 ? 5 : 3;
        if (need > capacity || record > capacity - need) {
            return 0;
        }
        need += record;
    }
    if (!out) {
        return 0;
    }
    size_t offset = 3;
    out[0] = ZCL_DIRECTION_TO_CLIENT | ZCL_DISABLE_DEFAULT;
    out[1] = in[1];
    out[2] = ZCL_READ_RESPONSE;
    for (size_t i = 3; i < size; i += 2) {
        bool known = in[i] == 0 && in[i + 1] == 0;
        out[offset++] = in[i];
        out[offset++] = in[i + 1];
        out[offset++] = known ? ZCL_SUCCESS : ZCL_UNSUPPORTED_ATTRIBUTE;
        if (known) {
            out[offset++] = ZCL_BOOLEAN;
            out[offset++] = on;
        }
    }
    return need;
}

size_t lamp_onoff_command(bool *on, const uint8_t *in, size_t size, uint8_t *out, size_t capacity)
{
    if (!on || !in || size < 3 || (in[0] & (ZCL_MANUFACTURER | ZCL_DIRECTION_TO_CLIENT | 0xe0))) {
        return 0;
    }
    unsigned type = in[0] & 3u;
    uint8_t command = in[2];
    if (type == ZCL_GLOBAL && command == ZCL_READ) {
        return read_onoff(*on, in, size, out, capacity);
    }
    if (type == ZCL_GLOBAL && command == ZCL_DEFAULT_RESPONSE) {
        return 0;
    }
    uint8_t status;
    if (type == ZCL_CLUSTER && command <= 2u) {
        if (size != 3) {
            status = ZCL_MALFORMED;
        } else {
            *on = command == 2 ? !*on : command != 0;
            status = ZCL_SUCCESS;
        }
    } else if (type == ZCL_CLUSTER || type == ZCL_GLOBAL) {
        status = type == ZCL_CLUSTER ? ZCL_UNSUPPORTED_CLUSTER_CMD : ZCL_UNSUPPORTED_GENERAL_CMD;
    } else {
        return 0;
    }
    return default_response(in[0], in[1], command, status, out, capacity);
}
