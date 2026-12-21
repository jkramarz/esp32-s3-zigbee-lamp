/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_dedup.h"

#include <assert.h>

int main(void)
{
    struct mac_dedup cache = {0};
    struct mac_frame frame = {
        .type = MAC_DATA,
        .source = {MAC_SHORT_ADDRESS, 0x5d71, 2},
        .sequence = 255,
    };
    assert(!mac_dedup_seen(&cache, &frame, UINT32_MAX - 2, 10));
    assert(mac_dedup_seen(&cache, &frame, 2, 10));
    assert(!mac_dedup_seen(&cache, &frame, 7, 10));
    frame.sequence = 0;
    assert(!mac_dedup_seen(&cache, &frame, 8, 10));
    assert(mac_dedup_seen(&cache, &frame, 9, 10));
    frame.source.pan++;
    assert(!mac_dedup_seen(&cache, &frame, 9, 10));
    frame.source.mode = MAC_EXTENDED_ADDRESS;
    assert(!mac_dedup_seen(&cache, &frame, 9, 10));
    frame.type = MAC_ACK;
    assert(!mac_dedup_seen(&cache, &frame, 9, 10));

    cache = (struct mac_dedup){0};
    frame.type = MAC_COMMAND;
    for (uint32_t i = 0; i <= MAC_DEDUP_SENDERS; ++i) {
        frame.source.value = i;
        assert(!mac_dedup_seen(&cache, &frame, i, 100));
    }
    assert(mac_dedup_seen(&cache, &frame, 10, 100));
    frame.source.value = 0;
    assert(!mac_dedup_seen(&cache, &frame, 10, 100));
}
