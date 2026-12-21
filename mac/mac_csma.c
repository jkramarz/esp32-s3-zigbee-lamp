/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_csma.h"

#include <stddef.h>

const struct mac_csma_config mac_csma_default_config = {
    .min_be = 3,
    .max_be = 5,
    .max_backoffs = 4,
    .max_retries = 3,
};

static enum mac_csma_result channel_access(const struct mac_csma_config *config,
                                           const struct mac_csma_ops *ops, void *context)
{
    uint8_t be = config->min_be;

    for (unsigned int backoffs = 0; backoffs <= config->max_backoffs; ++backoffs) {
        uint32_t mask = (UINT32_C(1) << be) - 1;
        uint32_t slots = ops->random32(context) & mask;
        if (slots != 0) {
            ops->wait_symbols(context, slots * MAC_CSMA_BACKOFF_SYMBOLS);
        }

        switch (ops->cca(context)) {
        case MAC_CCA_CLEAR:
            return MAC_CSMA_OK;
        case MAC_CCA_BUSY:
            if (be < config->max_be) {
                ++be;
            }
            break;
        default:
            return MAC_CSMA_RADIO_ERROR;
        }
    }

    return MAC_CSMA_CHANNEL_ACCESS_FAILURE;
}

enum mac_csma_result mac_csma_send(const struct mac_csma_config *config,
                                   const struct mac_csma_ops *ops, void *context,
                                   bool ack_requested)
{
    if (config == NULL || ops == NULL ||
        ops->random32 == NULL || ops->wait_symbols == NULL ||
        ops->cca == NULL || ops->tx_once == NULL ||
        config->min_be > config->max_be || config->max_be < 3 || config->max_be > 8 ||
        config->max_backoffs > 5 || config->max_retries > 7) {
        return MAC_CSMA_INVALID;
    }

    for (unsigned int retries = 0; retries <= config->max_retries; ++retries) {
        enum mac_csma_result access = channel_access(config, ops, context);
        if (access != MAC_CSMA_OK) {
            return access;
        }

        switch (ops->tx_once(context, ack_requested)) {
        case MAC_TX_OK:
            return MAC_CSMA_OK;
        case MAC_TX_NO_ACK:
            if (!ack_requested) {
                return MAC_CSMA_RADIO_ERROR;
            }
            break;
        default:
            return MAC_CSMA_RADIO_ERROR;
        }
    }

    return MAC_CSMA_NO_ACK;
}
