/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_MAC_TX_H
#define STICKS3_MAC_TX_H

#include "mac_rx.h"

/* Encode a legacy addressed data or command MPDU. Returns the encoded length
 * or zero on rejection. The driver appends the FCS. Payload may be in out. */
size_t mac_encode_tx(const struct mac_frame *frame, uint8_t *out, size_t capacity);

#endif
