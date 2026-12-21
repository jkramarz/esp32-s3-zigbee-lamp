/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_MAC_ACK_H
#define STICKS3_MAC_ACK_H

#include "mac_rx.h"

/* Timestamps and timeout use the caller's monotonic, wrapping tick counter.
 * timeout_ticks must be nonzero and less than 2^31 ticks. */
struct mac_ack_wait {
    uint8_t sequence;
    uint32_t sent_at;
    uint32_t timeout_ticks;
};

enum mac_ack_result {
    MAC_ACK_IGNORED, /* Not a valid immediate legacy ACK. */
    MAC_ACK_UNMATCHED, /* Valid ACK, but wrong sequence or outside the window. */
    MAC_ACK_MATCHED,
};

/* sent_at is the end of the transmitted frame on the same timebase as completed_at. */
bool mac_ack_wait_begin(struct mac_ack_wait *wait, uint8_t sequence,
                        uint32_t sent_at, uint32_t timeout_ticks);
enum mac_ack_result mac_ack_correlate(const struct mac_ack_wait *wait,
                                      const struct mac_frame *frame,
                                      uint32_t completed_at,
                                      bool *frame_pending);

#endif
