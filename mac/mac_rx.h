/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_MAC_RX_H
#define STICKS3_MAC_RX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum mac_rx_result { MAC_RX_OK, MAC_RX_MALFORMED, MAC_RX_UNSUPPORTED };
enum mac_frame_type { MAC_BEACON, MAC_DATA, MAC_ACK, MAC_COMMAND };
enum mac_address_mode { MAC_NO_ADDRESS = 0, MAC_SHORT_ADDRESS = 2, MAC_EXTENDED_ADDRESS = 3 };

struct mac_address {
    enum mac_address_mode mode;
    uint16_t pan;
    uint64_t value; /* Numeric address, decoded from least-significant octet first. */
};

struct mac_frame {
    enum mac_frame_type type;
    uint8_t sequence;
    bool ack_requested;
    bool frame_pending;
    struct mac_address destination;
    struct mac_address source;
    const uint8_t *payload; /* Borrows the caller's buffer. */
    size_t payload_size;
};

struct mac_identity {
    uint16_t pan;
    uint16_t short_address; /* 0xfffe before a short address is assigned. */
    uint64_t extended_address;
};

/* Parse a CRC-validated MPDU after the driver removes the two FCS octets.
 * Handles the legacy frame formats used by the initial Zigbee profile. */
enum mac_rx_result mac_parse_rx(const uint8_t *bytes, size_t size, struct mac_frame *frame);

/* Destination filter for data and commands. Scanning and ACK handling are separate. */
bool mac_accepts_addressed(const struct mac_frame *frame, const struct mac_identity *local);

/* Model whether a validated frame should get a legacy ACK. zsdr owns timing and TX. */
bool mac_expects_immediate_ack(const struct mac_frame *frame, const struct mac_identity *local);

#endif
