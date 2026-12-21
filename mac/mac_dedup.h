/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_MAC_DEDUP_H
#define STICKS3_MAC_DEDUP_H

#include "mac_rx.h"

enum { MAC_DEDUP_SENDERS = 8 };

struct mac_dedup_entry {
    struct mac_address source;
    uint32_t first_seen;
    uint8_t sequence;
};

struct mac_dedup {
    struct mac_dedup_entry entries[MAC_DEDUP_SENDERS];
};

/* Zero-initialize the cache and clear it when joining or changing networks.
 * Call from one MAC context, after validation and once the frame can be
 * delivered. now and lifetime use the same wrapping tick counter, with
 * a lifetime in [1, 2^31 - 1]. Returns true for an already delivered frame.
 * ACK processing belongs to the radio and is independent of this decision. */
bool mac_dedup_seen(struct mac_dedup *cache, const struct mac_frame *frame,
                    uint32_t now, uint32_t lifetime);

#endif
