/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_tx.h"

#include <string.h>

enum {
    MAX_MPDU_SIZE = 125,
    BROADCAST = 0xffff,
    UNASSIGNED_SHORT = 0xfffe,
    FCF_ACK_REQUEST = 1u << 5,
    FCF_PAN_COMPRESS = 1u << 6,
};

static size_t address_size(const struct mac_address *address)
{
    switch (address->mode) {
    case MAC_SHORT_ADDRESS:
        return address->value <= UINT16_MAX ? 2 : 0;
    case MAC_EXTENDED_ADDRESS:
        return 8;
    default:
        return 0;
    }
}

static uint8_t *write_le(uint8_t *out, uint64_t value, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        *out++ = (uint8_t)value;
        value >>= 8;
    }
    return out;
}

size_t mac_encode_tx(const struct mac_frame *frame, uint8_t *out, size_t capacity)
{
    if (!frame || !out || (frame->type != MAC_DATA && frame->type != MAC_COMMAND) ||
        frame->frame_pending || (frame->payload_size && !frame->payload) ||
        (frame->type == MAC_COMMAND && !frame->payload_size)) {
        return 0;
    }

    size_t dst_size = address_size(&frame->destination);
    size_t src_size = address_size(&frame->source);
    if (!dst_size || !src_size ||
        (frame->source.mode == MAC_SHORT_ADDRESS && frame->source.value >= UNASSIGNED_SHORT) ||
        (frame->destination.mode == MAC_SHORT_ADDRESS &&
         (frame->destination.value == UNASSIGNED_SHORT ||
          (frame->ack_requested && frame->destination.value == BROADCAST))) ||
        (frame->ack_requested && frame->destination.pan == BROADCAST)) {
        return 0;
    }

    bool compress_pan = frame->destination.pan == frame->source.pan;
    size_t header_size = 5 + dst_size + src_size + (compress_pan ? 0 : 2);
    size_t limit = capacity < MAX_MPDU_SIZE ? capacity : MAX_MPDU_SIZE;
    if (header_size > limit || frame->payload_size > limit - header_size) {
        return 0;
    }

    uint16_t control = (uint16_t)frame->type |
                       ((uint16_t)frame->destination.mode << 10) |
                       ((uint16_t)frame->source.mode << 14);
    if (frame->ack_requested) {
        control |= FCF_ACK_REQUEST;
    }
    if (compress_pan) {
        control |= FCF_PAN_COMPRESS;
    }
    if (frame->payload_size) {
        memmove(out + header_size, frame->payload, frame->payload_size);
    }
    uint8_t *p = write_le(out, control, 2);
    *p++ = frame->sequence;
    p = write_le(p, frame->destination.pan, 2);
    p = write_le(p, frame->destination.value, dst_size);
    if (!compress_pan) {
        p = write_le(p, frame->source.pan, 2);
    }
    write_le(p, frame->source.value, src_size);
    return header_size + frame->payload_size;
}
