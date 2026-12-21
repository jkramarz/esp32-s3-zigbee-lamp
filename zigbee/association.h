/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_ASSOCIATION_H
#define STICKS3_ASSOCIATION_H

#include "mac_rx.h"

enum association_state {
    ASSOC_IDLE, ASSOC_WAITING, ASSOC_MAC_JOINED, ASSOC_REFUSED, ASSOC_EXPIRED
};

struct association {
    enum association_state state;
    uint64_t device_eui;
    uint64_t parent_eui;
    uint16_t pan;
    uint16_t parent_short;
    uint16_t assigned_short;
    uint32_t started;
};

void association_start(struct association *join, uint64_t device_eui, uint16_t pan,
                       uint16_t parent_short, uint64_t parent_eui, uint32_t now);
size_t association_request(const struct association *join, uint8_t sequence,
                           uint8_t *bytes, size_t capacity);
size_t association_poll(const struct association *join, uint8_t sequence,
                        uint8_t *bytes, size_t capacity);
/* Accept only a legacy association response to this EUI from the selected parent.
 * MAC association leaves Zigbee authentication and network keys pending. */
bool association_response(struct association *join, const struct mac_frame *response);
void association_check_timeout(struct association *join, uint32_t now, uint32_t timeout);

#endif
