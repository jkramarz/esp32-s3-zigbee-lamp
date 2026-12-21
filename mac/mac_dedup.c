/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_dedup.h"

static bool same_sender(const struct mac_address *a, const struct mac_address *b)
{
    return a->mode == b->mode && a->pan == b->pan && a->value == b->value;
}

bool mac_dedup_seen(struct mac_dedup *cache, const struct mac_frame *frame,
                    uint32_t now, uint32_t lifetime)
{
    if (!cache || !frame || !lifetime || lifetime > INT32_MAX ||
        (frame->type != MAC_DATA && frame->type != MAC_COMMAND) ||
        (frame->source.mode != MAC_SHORT_ADDRESS && frame->source.mode != MAC_EXTENDED_ADDRESS)) {
        return false;
    }

    struct mac_dedup_entry *replacement = NULL;
    uint32_t replacement_age = 0;
    for (size_t i = 0; i < MAC_DEDUP_SENDERS; ++i) {
        struct mac_dedup_entry *entry = &cache->entries[i];
        uint32_t age = now - entry->first_seen;
        if (same_sender(&entry->source, &frame->source)) {
            if (entry->sequence == frame->sequence && age < lifetime) {
                return true;
            }
            replacement = entry;
            break;
        }
        if (entry->source.mode == MAC_NO_ADDRESS) {
            age = UINT32_MAX;
        }
        if (!replacement || age > replacement_age) {
            replacement = entry;
            replacement_age = age;
        }
    }
    *replacement = (struct mac_dedup_entry){
        .source = frame->source, .first_seen = now, .sequence = frame->sequence,
    };
    return false;
}
