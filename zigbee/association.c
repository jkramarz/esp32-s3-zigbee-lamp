/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "association.h"
#include "mac_tx.h"

enum {
    ASSOC_REQUEST = 1, ASSOC_RESPONSE = 2, DATA_REQUEST = 4,
    BROADCAST_PAN = 0xffff, UNASSIGNED_SHORT = 0xfffe,
    CAP_MAINS = 1u << 2, CAP_RECEIVER_ON = 1u << 3, CAP_ALLOCATE_SHORT = 1u << 7,
};

void association_start(struct association *join, uint64_t device_eui, uint16_t pan,
                       uint16_t parent_short, uint64_t parent_eui, uint32_t now)
{
    *join = (struct association){
        .state = pan != BROADCAST_PAN && parent_short != 0xffff ? ASSOC_WAITING : ASSOC_IDLE,
        .device_eui = device_eui, .parent_eui = parent_eui,
        .pan = pan, .parent_short = parent_short, .assigned_short = UNASSIGNED_SHORT,
        .started = now,
    };
}

static size_t encode_command(const struct association *join, uint8_t sequence,
                             const uint8_t *command, size_t size, uint16_t source_pan,
                             uint8_t *bytes, size_t capacity)
{
    const struct mac_frame frame = {
        .type = MAC_COMMAND, .sequence = sequence, .ack_requested = true,
        .source = {MAC_EXTENDED_ADDRESS, source_pan, join->device_eui},
        .destination = join->parent_short < UNASSIGNED_SHORT ?
            (struct mac_address){MAC_SHORT_ADDRESS, join->pan, join->parent_short} :
            (struct mac_address){MAC_EXTENDED_ADDRESS, join->pan, join->parent_eui},
        .payload = command, .payload_size = size,
    };
    return mac_encode_tx(&frame, bytes, capacity);
}

size_t association_request(const struct association *join, uint8_t sequence,
                           uint8_t *bytes, size_t capacity)
{
    const uint8_t request[] = {ASSOC_REQUEST, CAP_MAINS | CAP_RECEIVER_ON | CAP_ALLOCATE_SHORT};
    return join->state == ASSOC_WAITING ?
        encode_command(join, sequence, request, sizeof request, BROADCAST_PAN, bytes, capacity) : 0;
}

size_t association_poll(const struct association *join, uint8_t sequence,
                        uint8_t *bytes, size_t capacity)
{
    const uint8_t request[] = {DATA_REQUEST};
    return join->state == ASSOC_WAITING ?
        encode_command(join, sequence, request, sizeof request, join->pan, bytes, capacity) : 0;
}

bool association_response(struct association *join, const struct mac_frame *response)
{
    if (join->state != ASSOC_WAITING || response->type != MAC_COMMAND ||
        response->destination.mode != MAC_EXTENDED_ADDRESS ||
        response->destination.value != join->device_eui ||
        response->destination.pan != join->pan ||
        response->source.mode != MAC_EXTENDED_ADDRESS ||
        response->source.value != join->parent_eui || response->source.pan != join->pan ||
        response->payload_size != 4 || response->payload[0] != ASSOC_RESPONSE) {
        return false;
    }
    const uint8_t *p = response->payload;
    uint16_t assigned = (uint16_t)p[1] | (uint16_t)((uint16_t)p[2] << 8);
    if (p[3] || assigned >= UNASSIGNED_SHORT) {
        join->state = ASSOC_REFUSED;
    } else {
        join->assigned_short = assigned;
        join->state = ASSOC_MAC_JOINED;
    }
    return true;
}

void association_check_timeout(struct association *join, uint32_t now, uint32_t timeout)
{
    if (join->state == ASSOC_WAITING && now - join->started >= timeout) {
        join->state = ASSOC_EXPIRED;
    }
}
