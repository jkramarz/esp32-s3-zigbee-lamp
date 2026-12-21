/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_ack.h"

bool mac_ack_wait_begin(struct mac_ack_wait *wait, uint8_t sequence,
                        uint32_t sent_at, uint32_t timeout_ticks)
{
    if (!wait || !timeout_ticks || timeout_ticks > INT32_MAX) {
        return false;
    }
    wait->sequence = sequence;
    wait->sent_at = sent_at;
    wait->timeout_ticks = timeout_ticks;
    return true;
}

enum mac_ack_result mac_ack_correlate(const struct mac_ack_wait *wait,
                                      const struct mac_frame *frame,
                                      uint32_t completed_at,
                                      bool *frame_pending)
{
    if (frame_pending) {
        *frame_pending = false;
    }
    if (!wait || !frame || frame->type != MAC_ACK) {
        return MAC_ACK_IGNORED;
    }
    /* Earlier ACKs have a large unsigned elapsed time, even across wrap. */
    if (completed_at - wait->sent_at > wait->timeout_ticks ||
        frame->sequence != wait->sequence) {
        return MAC_ACK_UNMATCHED;
    }
    if (frame_pending) {
        *frame_pending = frame->frame_pending;
    }
    return MAC_ACK_MATCHED;
}
