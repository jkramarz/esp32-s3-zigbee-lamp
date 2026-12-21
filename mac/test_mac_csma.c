/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mac_csma.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

struct fixture {
    uint32_t random_value;
    enum mac_csma_cca_result cca[8];
    enum mac_csma_tx_result tx[4];
    uint32_t delays[8];
    size_t random_count, cca_count, tx_count, delay_count;
    bool ack_requested;
};

static uint32_t random32(void *context)
{
    struct fixture *f = context;
    ++f->random_count;
    return f->random_value;
}

static void wait_symbols(void *context, uint32_t symbols)
{
    struct fixture *f = context;
    assert(f->delay_count < 8);
    assert(f->random_count == f->cca_count + 1);
    f->delays[f->delay_count++] = symbols;
}

static enum mac_csma_cca_result cca(void *context)
{
    struct fixture *f = context;
    assert(f->cca_count < 8);
    assert(f->random_count == f->cca_count + 1);
    return f->cca[f->cca_count++];
}

static enum mac_csma_tx_result tx_once(void *context, bool ack_requested)
{
    struct fixture *f = context;
    assert(f->tx_count < 4);
    assert(f->cca_count > 0 && f->cca[f->cca_count - 1] == MAC_CCA_CLEAR);
    assert(ack_requested == f->ack_requested);
    return f->tx[f->tx_count++];
}

static const struct mac_csma_ops ops = {
    .random32 = random32,
    .wait_symbols = wait_symbols,
    .cca = cca,
    .tx_once = tx_once,
};

static enum mac_csma_result send(struct fixture *f)
{
    return mac_csma_send(&mac_csma_default_config, &ops, f, f->ack_requested);
}

static void test_busy_limit(void)
{
    struct fixture f = {
        .random_value = UINT32_MAX,
        .cca = { MAC_CCA_BUSY, MAC_CCA_BUSY, MAC_CCA_BUSY, MAC_CCA_BUSY, MAC_CCA_BUSY },
        .ack_requested = true,
    };
    const uint32_t expected[] = { 140, 300, 620, 620, 620 };

    assert(send(&f) == MAC_CSMA_CHANNEL_ACCESS_FAILURE);
    assert(f.cca_count == 5 && f.tx_count == 0 && f.delay_count == 5);
    for (size_t i = 0; i < 5; ++i) {
        assert(f.delays[i] == expected[i]);
    }

    f.cca[4] = MAC_CCA_CLEAR;
    f.random_count = f.cca_count = f.delay_count = 0;
    assert(send(&f) == MAC_CSMA_OK);
    assert(f.cca_count == 5 && f.tx_count == 1);
}

static void test_ack_retries(void)
{
    struct fixture f = {
        .random_value = UINT32_MAX,
        .cca = { MAC_CCA_BUSY, MAC_CCA_CLEAR, MAC_CCA_CLEAR, MAC_CCA_CLEAR, MAC_CCA_CLEAR },
        .tx = { MAC_TX_NO_ACK, MAC_TX_NO_ACK, MAC_TX_NO_ACK, MAC_TX_NO_ACK },
        .ack_requested = true,
    };

    assert(send(&f) == MAC_CSMA_NO_ACK);
    assert(f.cca_count == 5 && f.tx_count == 4 && f.delay_count == 5);
    assert(f.delays[0] == 140 && f.delays[1] == 300);
    for (size_t i = 2; i < 5; ++i) {
        assert(f.delays[i] == 140);
    }

    f.tx[1] = MAC_TX_OK;
    f.random_count = f.cca_count = f.tx_count = f.delay_count = 0;
    assert(send(&f) == MAC_CSMA_OK);
    assert(f.cca_count == 3 && f.tx_count == 2);

    f = (struct fixture){
        .cca = { MAC_CCA_CLEAR, MAC_CCA_BUSY, MAC_CCA_BUSY, MAC_CCA_BUSY, MAC_CCA_BUSY, MAC_CCA_BUSY },
        .tx = { MAC_TX_NO_ACK },
        .ack_requested = true,
    };
    assert(send(&f) == MAC_CSMA_CHANNEL_ACCESS_FAILURE);
    assert(f.cca_count == 6 && f.tx_count == 1);
}

static void test_terminal_outcomes(void)
{
    struct fixture f = {0};
    assert(send(&f) == MAC_CSMA_OK);
    assert(f.cca_count == 1 && f.tx_count == 1 && f.delay_count == 0);

    f = (struct fixture){ .cca = { MAC_CCA_ERROR } };
    assert(send(&f) == MAC_CSMA_RADIO_ERROR);
    assert(f.cca_count == 1 && f.tx_count == 0);

    f = (struct fixture){ .tx = { MAC_TX_ERROR }, .ack_requested = true };
    assert(send(&f) == MAC_CSMA_RADIO_ERROR);
    assert(f.cca_count == 1 && f.tx_count == 1);

    f = (struct fixture){ .tx = { MAC_TX_NO_ACK } };
    assert(send(&f) == MAC_CSMA_RADIO_ERROR);
    assert(f.cca_count == 1 && f.tx_count == 1);
}

static void test_custom_limits(void)
{
    struct mac_csma_config config = { .min_be = 0, .max_be = 3 };
    struct fixture f = { .random_value = UINT32_MAX, .cca = { MAC_CCA_BUSY } };
    assert(mac_csma_send(&config, &ops, &f, false) == MAC_CSMA_CHANNEL_ACCESS_FAILURE);
    assert(f.cca_count == 1 && f.tx_count == 0 && f.delay_count == 0);

    f = (struct fixture){ .tx = { MAC_TX_NO_ACK }, .ack_requested = true };
    assert(mac_csma_send(&config, &ops, &f, true) == MAC_CSMA_NO_ACK);
    assert(f.cca_count == 1 && f.tx_count == 1);

    config.min_be = 4;
    f = (struct fixture){0};
    assert(mac_csma_send(&config, &ops, &f, false) == MAC_CSMA_INVALID);
    assert(f.random_count == 0);
    assert(mac_csma_send(&mac_csma_default_config, NULL, &f, false) == MAC_CSMA_INVALID);
}

int main(void)
{
    test_busy_limit();
    test_ack_retries();
    test_terminal_outcomes();
    test_custom_limits();
    puts("MAC CSMA vectors passed");
    return 0;
}
