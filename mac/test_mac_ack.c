/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_ack.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    struct mac_ack_wait wait;
    struct mac_frame ack = {.type = MAC_ACK, .sequence = 255, .frame_pending = true};
    bool pending = false;
    assert(!mac_ack_wait_begin(NULL, 1, 0, 1));
    assert(!mac_ack_wait_begin(&wait, 1, 0, 0));
    assert(mac_ack_wait_begin(&wait, 255, UINT32_MAX - 4, 10));
    assert(mac_ack_correlate(&wait, &ack, UINT32_MAX - 5, &pending) ==
           MAC_ACK_UNMATCHED && !pending); /* Stale ACK before TX end. */
    assert(mac_ack_correlate(&wait, &ack, 5, &pending) == MAC_ACK_MATCHED && pending);
    pending = true;
    assert(mac_ack_correlate(&wait, &ack, 6, &pending) == MAC_ACK_UNMATCHED && !pending);
    ack.sequence = 0;
    assert(mac_ack_correlate(&wait, &ack, 4, &pending) == MAC_ACK_UNMATCHED);
    ack.sequence = 255;
    ack.type = MAC_DATA;
    assert(mac_ack_correlate(&wait, &ack, 4, &pending) == MAC_ACK_IGNORED);
    assert(mac_ack_correlate(NULL, &ack, 4, &pending) == MAC_ACK_IGNORED);
    assert(!mac_ack_wait_begin(&wait, 1, 0, UINT32_C(0x80000000)));
    ack.type = MAC_ACK;
    ack.sequence = 7;
    assert(mac_ack_wait_begin(&wait, 7, 1000, 864));
    assert(mac_ack_correlate(&wait, &ack, 999, &pending) == MAC_ACK_UNMATCHED);
    assert(mac_ack_correlate(&wait, &ack, 1864, &pending) == MAC_ACK_MATCHED);
    assert(mac_ack_correlate(&wait, &ack, 1865, &pending) == MAC_ACK_UNMATCHED);
    puts("MAC ACK correlation vectors passed");
    return 0;
}
