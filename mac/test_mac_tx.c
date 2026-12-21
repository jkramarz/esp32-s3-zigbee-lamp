/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_tx.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    uint8_t out[125];
    static const uint8_t poll[] = {0x04};
    struct mac_frame tx = {
        .type = MAC_COMMAND, .sequence = 0xe5, .ack_requested = true,
        .destination = {.mode = MAC_SHORT_ADDRESS, .pan = 0xc849, .value = 0x35b9},
        .source = {.mode = MAC_SHORT_ADDRESS, .pan = 0xc849, .value = 0xb0dd},
        .payload = poll, .payload_size = sizeof poll,
    };
    /* Frame bytes from the local capture, excluding FCS. */
    const uint8_t expected[] = {0x63, 0x88, 0xe5, 0x49, 0xc8, 0xb9, 0x35, 0xdd, 0xb0, 0x04};
    assert(mac_encode_tx(&tx, out, sizeof out) == sizeof expected);
    assert(memcmp(out, expected, sizeof expected) == 0);

    const uint8_t association[] = {0x01, 0x88};
    tx.source = (struct mac_address){MAC_EXTENDED_ADDRESS, 0xffff, 0x1020304050607080ULL};
    tx.payload = association;
    tx.payload_size = sizeof association;
    size_t n = mac_encode_tx(&tx, out, sizeof out);
    struct mac_frame decoded;
    assert(n == 19 && mac_parse_rx(out, n, &decoded) == MAC_RX_OK);
    assert(decoded.source.pan == 0xffff && decoded.destination.pan == 0xc849);
    assert(decoded.source.value == tx.source.value && decoded.ack_requested);
    assert(decoded.payload_size == sizeof association &&
           memcmp(decoded.payload, association, sizeof association) == 0);
    assert(!mac_encode_tx(&tx, out, n - 1));

    /* In-place staging of the maximum payload with compressed short addresses. */
    tx.type = MAC_DATA;
    tx.source = (struct mac_address){MAC_SHORT_ADDRESS, 0xc849, 0xb0dd};
    memset(out, 0xaa, sizeof out);
    tx.payload = out;
    tx.payload_size = 116;
    assert(mac_encode_tx(&tx, out, sizeof out) == sizeof out);
    assert(mac_parse_rx(out, sizeof out, &decoded) == MAC_RX_OK);
    for (size_t i = 0; i < decoded.payload_size; ++i) {
        assert(decoded.payload[i] == 0xaa);
    }
    tx.payload_size++;
    assert(!mac_encode_tx(&tx, out, sizeof out));

    tx.payload_size = 0;
    tx.destination.value = 0xffff;
    assert(!mac_encode_tx(&tx, out, sizeof out));
    tx.ack_requested = false;
    assert(mac_encode_tx(&tx, out, sizeof out) == 9);
    tx.source.value = 0xfffe;
    assert(!mac_encode_tx(&tx, out, sizeof out));
}
