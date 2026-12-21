/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_MAC_CSMA_H
#define STICKS3_MAC_CSMA_H

#include <stdbool.h>
#include <stdint.h>

enum { MAC_CSMA_BACKOFF_SYMBOLS = 20 };

struct mac_csma_config {
    uint8_t min_be;
    uint8_t max_be;
    uint8_t max_backoffs;
    uint8_t max_retries;
};

extern const struct mac_csma_config mac_csma_default_config;

enum mac_csma_cca_result { MAC_CCA_CLEAR, MAC_CCA_BUSY, MAC_CCA_ERROR };
enum mac_csma_tx_result { MAC_TX_OK, MAC_TX_NO_ACK, MAC_TX_ERROR };
enum mac_csma_result {
    MAC_CSMA_OK,
    MAC_CSMA_CHANNEL_ACCESS_FAILURE,
    MAC_CSMA_NO_ACK,
    MAC_CSMA_RADIO_ERROR,
    MAC_CSMA_INVALID,
};

struct mac_csma_ops {
    /* Supply a uniform sample across all 32 bits. */
    uint32_t (*random32)(void *context);
    /* Return after at least the requested PHY symbols have elapsed. */
    void (*wait_symbols)(void *context, uint32_t symbols);
    enum mac_csma_cca_result (*cca)(void *context);
    /* Send once using the caller-owned MPDU. Reuse its contents and sequence
     * on every attempt. For ACK-requesting frames, OK requires a matching ACK
     * and NO_ACK means the driver's ACK wait expired. */
    enum mac_csma_tx_result (*tx_once)(void *context, bool ack_requested);
};

/* Run unslotted CSMA-CA for one frame. Callbacks run synchronously. The caller
 * serializes radio operations and keeps the MPDU alive until this returns.
 * The driver owns the PHY framing and ACK timing. */
enum mac_csma_result mac_csma_send(const struct mac_csma_config *config,
                                   const struct mac_csma_ops *ops, void *context,
                                   bool ack_requested);

#endif
