/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_rx.h"

enum {
    FRAME_CONTROL_SIZE = 2,
    LEGACY_MIN_SIZE = FRAME_CONTROL_SIZE + 1,
    LEGACY_MAX_SIZE = 125,
    PAN_BROADCAST = 0xffff,
    SHORT_UNASSIGNED = 0xfffe,
    FCF_MAC_SECURITY = 1u << 3,
    FCF_PENDING = 1u << 4,
    FCF_ACK_REQUEST = 1u << 5,
    FCF_PAN_COMPRESS = 1u << 6,
    FCF_LEGACY_RESERVED = 7u << 7,
};

static uint64_t read_le(const uint8_t *p, size_t n)
{
    uint64_t value = 0;
    for (size_t i = 0; i < n; ++i) {
        value |= (uint64_t)p[i] << (8 * i);
    }
    return value;
}

static bool parse_address(const uint8_t **cursor, size_t *left, bool has_pan,
                          struct mac_address *address)
{
    if (address->mode == MAC_NO_ADDRESS) {
        return true;
    }
    size_t address_size = address->mode == MAC_SHORT_ADDRESS ? 2 : 8;
    size_t pan_size = has_pan ? 2 : 0;
    if (*left < address_size + pan_size) {
        return false;
    }
    if (has_pan) {
        address->pan = (uint16_t)read_le(*cursor, pan_size);
    }
    address->value = read_le(*cursor + pan_size, address_size);
    *cursor += address_size + pan_size;
    *left -= address_size + pan_size;
    return true;
}

enum mac_rx_result mac_parse_rx(const uint8_t *bytes, size_t size, struct mac_frame *frame)
{
    if (!frame) {
        return MAC_RX_MALFORMED;
    }
    *frame = (struct mac_frame){0};
    if (!bytes || size < LEGACY_MIN_SIZE || size > LEGACY_MAX_SIZE) {
        return MAC_RX_MALFORMED;
    }

    uint16_t control = (uint16_t)read_le(bytes, FRAME_CONTROL_SIZE);
    unsigned version = (control >> 12) & 3u;
    unsigned type = control & 7u;
    unsigned dst = (control >> 10) & 3u;
    unsigned src = (control >> 14) & 3u;
    bool compress = (control & FCF_PAN_COMPRESS) != 0;
    if (type > MAC_COMMAND || version > 1 || (control & FCF_MAC_SECURITY)) {
        return MAC_RX_UNSUPPORTED;
    }
    if (dst == 1 || src == 1 || (control & FCF_LEGACY_RESERVED) ||
        (compress && (src == MAC_NO_ADDRESS || dst == MAC_NO_ADDRESS))) {
        return MAC_RX_MALFORMED;
    }
    if (type == MAC_ACK &&
        (size != LEGACY_MIN_SIZE || dst || src || (control & FCF_ACK_REQUEST))) {
        return MAC_RX_MALFORMED;
    }

    struct mac_frame decoded = {
        .type = (enum mac_frame_type)type,
        .sequence = bytes[FRAME_CONTROL_SIZE],
        .ack_requested = (control & FCF_ACK_REQUEST) != 0,
        .frame_pending = (control & FCF_PENDING) != 0,
        .destination.mode = (enum mac_address_mode)dst,
        .source.mode = (enum mac_address_mode)src,
    };
    const uint8_t *cursor = bytes + LEGACY_MIN_SIZE;
    size_t left = size - LEGACY_MIN_SIZE;
    if (!parse_address(&cursor, &left, true, &decoded.destination) ||
        !parse_address(&cursor, &left, !compress, &decoded.source) ||
        (type == MAC_COMMAND && !left)) {
        return MAC_RX_MALFORMED;
    }
    if (compress) {
        decoded.source.pan = decoded.destination.pan;
    }
    decoded.payload = cursor;
    decoded.payload_size = left;
    *frame = decoded;
    return MAC_RX_OK;
}

static bool local_unicast(const struct mac_address *address, const struct mac_identity *local)
{
    if (address->mode == MAC_SHORT_ADDRESS) {
        return local->short_address < SHORT_UNASSIGNED && address->value == local->short_address;
    }
    return address->mode == MAC_EXTENDED_ADDRESS && address->value == local->extended_address;
}

bool mac_accepts_addressed(const struct mac_frame *frame, const struct mac_identity *local)
{
    if (!frame || !local || (frame->type != MAC_DATA && frame->type != MAC_COMMAND)) {
        return false;
    }
    const struct mac_address *address = &frame->destination;
    return (address->pan == local->pan || address->pan == PAN_BROADCAST) &&
           (local_unicast(address, local) ||
            (address->mode == MAC_SHORT_ADDRESS && address->value == PAN_BROADCAST));
}

bool mac_expects_immediate_ack(const struct mac_frame *frame, const struct mac_identity *local)
{
    return mac_accepts_addressed(frame, local) && frame->ack_requested &&
           local->pan != PAN_BROADCAST && frame->destination.pan == local->pan &&
           local_unicast(&frame->destination, local) && frame->source.mode != MAC_NO_ADDRESS;
}
