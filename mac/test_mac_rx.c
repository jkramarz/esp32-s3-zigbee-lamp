/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_rx.h"
#include "lrwpan.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_addressing(void)
{
    struct mac_identity lamp = {.pan = 0xc849, .short_address = 0x35b9,
                                .extended_address = 0x54ef4410011c82aaULL};
    struct mac_frame frame;
    uint8_t poll[] = {0x63, 0x88, 0xe5, 0x49, 0xc8, 0xb9, 0x35, 0xdd, 0xb0, 0x04};
    assert(mac_parse_rx(poll, sizeof poll, &frame) == MAC_RX_OK);
    assert(frame.type == MAC_COMMAND && frame.sequence == 0xe5);
    assert(frame.destination.pan == lamp.pan && frame.source.pan == lamp.pan);
    assert(frame.source.value == 0xb0dd && frame.payload_size == 1 && *frame.payload == 4);
    assert(mac_accepts_addressed(&frame, &lamp) && mac_expects_immediate_ack(&frame, &lamp));
    lamp.pan ^= 1u;
    assert(!mac_accepts_addressed(&frame, &lamp));
    lamp.pan ^= 1u;

    poll[5] = poll[6] = 0xff;
    assert(mac_parse_rx(poll, sizeof poll, &frame) == MAC_RX_OK);
    assert(mac_accepts_addressed(&frame, &lamp) && !mac_expects_immediate_ack(&frame, &lamp));

    uint8_t extended[] = {0x61, 0x8c, 1, 0x49, 0xc8,
                         0xaa, 0x82, 0x1c, 1, 0x10, 0x44, 0xef, 0x54, 2, 0, 0x5a};
    assert(mac_parse_rx(extended, sizeof extended, &frame) == MAC_RX_OK);
    assert(frame.destination.value == lamp.extended_address && frame.source.value == 2);
    assert(mac_expects_immediate_ack(&frame, &lamp));
    for (size_t truncated = 0; truncated < sizeof extended - 1; ++truncated) {
        assert(mac_parse_rx(extended, truncated, &frame) == MAC_RX_MALFORMED);
        assert(!frame.payload);
    }

    uint8_t beacon[] = {0, 0x80, 2, 0x49, 0xc8, 0xb9, 0x35, 0xff};
    assert(mac_parse_rx(beacon, sizeof beacon, &frame) == MAC_RX_OK);
    assert(frame.type == MAC_BEACON && frame.source.pan == lamp.pan);
    assert(!mac_accepts_addressed(&frame, &lamp));
    beacon[0] = 0x40; /* Legacy compression requires both addresses. */
    assert(mac_parse_rx(beacon, sizeof beacon, &frame) == MAC_RX_MALFORMED);

    uint8_t ack[] = {0x12, 0, 0xe5, 0};
    assert(mac_parse_rx(ack, 3, &frame) == MAC_RX_OK);
    assert(frame.type == MAC_ACK && frame.frame_pending && frame.sequence == 0xe5);
    assert(!mac_expects_immediate_ack(&frame, &lamp));
    assert(mac_parse_rx(ack, 4, &frame) == MAC_RX_MALFORMED);
    ack[1] = 0x20;
    assert(mac_parse_rx(ack, 3, &frame) == MAC_RX_UNSUPPORTED);

    extended[0] |= 8;
    assert(mac_parse_rx(extended, sizeof extended, &frame) == MAC_RX_UNSUPPORTED);
    uint8_t largest[126] = {0x41, 0x88, 1, 0x49, 0xc8, 0xb9, 0x35, 2, 0};
    assert(mac_parse_rx(largest, 125, &frame) == MAC_RX_OK && frame.payload_size == 116);
    assert(mac_parse_rx(largest, 126, &frame) == MAC_RX_MALFORMED);
}

static void test_capture(void)
{
    unsigned counts[4] = {0};
    int len;
    while ((len = getchar()) != EOF) {
        wpan_psdu_t psdu = {.len = (uint8_t)len};
        struct mac_frame frame;
        assert(len >= 5 && len <= WPAN_MAX_PSDU);
        assert(fread(psdu.bytes, 1, psdu.len, stdin) == psdu.len);
        assert(wpan_valid_fcs(&psdu));
        assert(mac_parse_rx(psdu.bytes, psdu.len - WPAN_FCS, &frame) == MAC_RX_OK);
        if (frame.type != MAC_ACK) {
            assert(frame.destination.pan == 0xc849);
        }
        ++counts[frame.type];
    }
    assert(counts[MAC_BEACON] == 0 && counts[MAC_DATA] == 34);
    assert(counts[MAC_ACK] == 148 && counts[MAC_COMMAND] == 45);
    printf("Capture replay passed: %u data, %u ACK, %u command\n",
           counts[MAC_DATA], counts[MAC_ACK], counts[MAC_COMMAND]);
}

int main(int argc, char **argv)
{
    test_addressing();
    puts("Legacy MAC vectors passed");
    if (argc == 2 && !strcmp(argv[1], "--captured-pan-c849")) {
        test_capture();
    }
    return 0;
}
