/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* WPAN bench glue. The portable MAC remains independent of Zephyr. */
#include "s2_adapter.h"
#include "mac_csma.h"
#include "mac_dedup.h"
#include "mac_tx.h"

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/net/ieee802154_radio.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/random/random.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/byteorder.h>

#include "app_shell.h"
#include "zb_bench.h"

#define MPDU_MAX 125U
#define BENCH_MAGIC 0x34353158U /* X154 */
#define AUTO_ACK_DUPLICATE_WINDOW_MS 1000U

static K_MUTEX_DEFINE(s2_tx_lock);
static struct k_spinlock s2_rx_lock;
static struct mac_dedup duplicate_cache;
static uint32_t incoming, delivered, duplicates;
static uint16_t current_pan, current_address;
static uint8_t next_sequence;
NET_BUF_POOL_DEFINE(s2_tx_pool, 1, MPDU_MAX, 0, NULL);

void s2_receive(const uint8_t *bytes, size_t size, uint16_t pan, uint16_t short_address)
{
    zb_bench_receive(bytes, size);
    struct mac_frame frame;
    const struct mac_identity lamp = {.pan = pan, .short_address = short_address};
    if (mac_parse_rx(bytes, size, &frame) != MAC_RX_OK ||
        frame.destination.mode != MAC_SHORT_ADDRESS || !mac_accepts_addressed(&frame, &lamp)) {
        return;
    }
    k_spinlock_key_t key = k_spin_lock(&s2_rx_lock);
    if (current_pan != pan || current_address != short_address) {
        current_pan = pan;
        current_address = short_address;
        duplicate_cache = (struct mac_dedup){0};
    }
    ++incoming;
    if (mac_dedup_seen(&duplicate_cache, &frame, k_uptime_get_32(), AUTO_ACK_DUPLICATE_WINDOW_MS)) {
        ++duplicates;
    } else {
        /* S2 records delivery. S3/S4 will consume it in the protocol thread. */
        ++delivered;
    }
    k_spin_unlock(&s2_rx_lock, key);
}

struct send_context {
    const struct device *radio;
    const struct ieee802154_radio_api *api;
    struct net_pkt *packet;
    struct net_buf *buffer;
    unsigned cca_clear, cca_busy, attempts, missed_ack;
};

static uint32_t random_value(void *context)
{
    ARG_UNUSED(context);
    return sys_rand32_get();
}

static void wait_symbols(void *context, uint32_t symbols)
{
    ARG_UNUSED(context);
    k_usleep(symbols * 16U);
}

static enum mac_csma_cca_result check_channel(void *context)
{
    struct send_context *send = context;
    int result = send->api->cca(send->radio);
    if (!result) {
        ++send->cca_clear;
        return MAC_CCA_CLEAR;
    }
    if (result == -EBUSY) {
        ++send->cca_busy;
        return MAC_CCA_BUSY;
    }
    return MAC_CCA_ERROR;
}

static enum mac_csma_tx_result send_once(void *context, bool ack_requested)
{
    struct send_context *send = context;
    ++send->attempts;
    int result = send->api->tx(send->radio, IEEE802154_TX_MODE_DIRECT,
                               send->packet, send->buffer);
    if (!result) {
        return MAC_TX_OK;
    }
    if (result == -ENOMSG && ack_requested) {
        ++send->missed_ack;
        return MAC_TX_NO_ACK;
    }
    return MAC_TX_ERROR;
}

static const struct mac_csma_ops radio_ops = {
    .random32 = random_value, .wait_symbols = wait_symbols,
    .cca = check_channel, .tx_once = send_once,
};

enum mac_csma_result s2_transmit(const uint8_t *bytes, size_t size, bool ack)
{
    struct send_context send = {.radio = device_get_binding("zsdr_154")};
    if (!send.radio || !bytes || !size || size > MPDU_MAX) {
        return MAC_CSMA_INVALID;
    }
    send.api = send.radio->api;
    k_mutex_lock(&s2_tx_lock, K_FOREVER);
    send.buffer = net_buf_alloc(&s2_tx_pool, K_MSEC(100));
    send.packet = net_pkt_alloc(K_MSEC(100));
    enum mac_csma_result result = MAC_CSMA_RADIO_ERROR;
    if (send.buffer && send.packet) {
        net_buf_add_mem(send.buffer, bytes, size);
        result = mac_csma_send(&mac_csma_default_config, &radio_ops, &send, ack);
    }
    if (send.packet) {
        net_pkt_unref(send.packet);
    }
    if (send.buffer) {
        net_buf_unref(send.buffer);
    }
    k_mutex_unlock(&s2_tx_lock);
    return result;
}

static int s2_send(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    uint32_t pan, source, destination, counter;
    if (app_shell_u32(shell, argv[1], 0xfffe, &pan) ||
        app_shell_u32(shell, argv[2], 0xfffd, &source) ||
        app_shell_u32(shell, argv[3], 0xfffd, &destination) ||
        app_shell_u32(shell, argv[4], UINT32_MAX, &counter)) {
        return -EINVAL;
    }
    struct send_context send = {.radio = device_get_binding("zsdr_154")};
    if (!send.radio) {
        return -ENODEV;
    }
    send.api = send.radio->api;
    uint8_t payload[16];
    sys_put_le32(BENCH_MAGIC, payload);
    sys_put_le32(counter, payload + 4);
    for (size_t i = 8; i < sizeof payload; ++i) {
        payload[i] = (uint8_t)(counter * 31U + (9U + i) * 7U + 1U);
    }

    k_mutex_lock(&s2_tx_lock, K_FOREVER);
    const struct mac_frame frame = {
        .type = MAC_DATA, .sequence = next_sequence++, .ack_requested = true,
        .destination = {MAC_SHORT_ADDRESS, (uint16_t)pan, destination},
        .source = {MAC_SHORT_ADDRESS, (uint16_t)pan, source},
        .payload = payload, .payload_size = sizeof payload,
    };
    uint8_t bytes[MPDU_MAX];
    size_t size = mac_encode_tx(&frame, bytes, sizeof bytes);
    send.buffer = net_buf_alloc(&s2_tx_pool, K_MSEC(100));
    send.packet = net_pkt_alloc(K_MSEC(100));
    enum mac_csma_result result = MAC_CSMA_RADIO_ERROR;
    if (send.buffer && send.packet && size) {
        net_buf_add_mem(send.buffer, bytes, size);
        result = mac_csma_send(&mac_csma_default_config, &radio_ops, &send, true);
    }
    if (send.packet) {
        net_pkt_unref(send.packet);
    }
    if (send.buffer) {
        net_buf_unref(send.buffer);
    }
    k_mutex_unlock(&s2_tx_lock);
    shell_print(shell, "s2 send result=%d seq=%u attempts=%u missed_ack=%u clear=%u busy=%u",
                result, frame.sequence, send.attempts, send.missed_ack,
                send.cca_clear, send.cca_busy);
    return result == MAC_CSMA_OK ? 0 : -EIO;
}

static int s2_probe(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    uint32_t n;
    if (app_shell_u32(shell, argv[1], 256, &n) || !n) {
        return -EINVAL;
    }
    const struct device *radio = device_get_binding("zsdr_154");
    if (!radio) {
        return -ENODEV;
    }
    const struct ieee802154_radio_api *api = radio->api;
    unsigned clear = 0, busy = 0, errors = 0;
    int min = 127, max = -200;
    int64_t start = k_uptime_get();
    for (unsigned i = 0; i < n; ++i) {
        int result = api->cca(radio);
        if (result == 0 || result == -EBUSY) {
            int dbfs = s2_cca_last_dbfs();
            min = MIN(min, dbfs);
            max = MAX(max, dbfs);
            clear += result == 0;
            busy += result == -EBUSY;
        } else {
            ++errors;
        }
        k_sleep(K_MSEC(1));
    }
    shell_print(shell, "s2 cca clear=%u busy=%u errors=%u min_dbfs=%d max_dbfs=%d elapsed_ms=%lld",
                clear, busy, errors, min, max, (long long)(k_uptime_get() - start));
    return errors ? -EIO : 0;
}

static int s2_threshold(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    long dbfs;
    if (app_shell_long(shell, argv[1], -100, 0, &dbfs)) {
        return -EINVAL;
    }
    s2_cca_threshold_dbfs((int)dbfs);
    shell_print(shell, "s2 CCA threshold %ld dBFS", dbfs);
    return 0;
}

static int s2_status(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    k_spinlock_key_t key = k_spin_lock(&s2_rx_lock);
    uint32_t seen = incoming, passed = delivered, repeated = duplicates;
    k_spin_unlock(&s2_rx_lock, key);
    shell_print(shell, "s2 rx accepted=%u delivered=%u duplicate=%u", seen, passed, repeated);
    return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(s2_commands,
    SHELL_CMD_ARG(send, NULL, "<pan> <source> <destination> <counter>", s2_send, 5, 0),
    SHELL_CMD_ARG(probe, NULL, "<count> channel energy observations", s2_probe, 2, 0),
    SHELL_CMD_ARG(threshold, NULL, "<dBFS> CCA energy threshold", s2_threshold, 2, 0),
    SHELL_CMD(status, NULL, "MAC receive counts", s2_status),
    SHELL_SUBCMD_SET_END
);
SHELL_CMD_REGISTER(s2, &s2_commands, "S2 MAC and channel assessment", NULL);
