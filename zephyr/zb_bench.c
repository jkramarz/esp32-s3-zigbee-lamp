/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* StickS3 lamp and optional private test Trust Center. */
#include "zb_bench.h"
#include "association.h"
#include "onoff.h"
#include "parent_watch.h"
#include "lamp_display.h"
#include "mac_tx.h"
#include "s2_adapter.h"
#include "zdo_lamp.h"
#include "zcl_basic.h"

#include <errno.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/kvss/nvs.h>
#include <zephyr/net/ieee802154_radio.h>
#include <zephyr/random/random.h>
#include <zephyr/shell/shell.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include <zigbee/zb_frame.h>
#include <zigbee/zb_mac_frame.h>
#include "app_shell.h"
#include "wpan.h"

enum {
    BENCH_PAN = 0x5d72, CHILD_ADDR = 2, TC_ADDR = 0, NO_SHORT = 0xfffe,
    ZDO_ANNOUNCE = 0x0013, MAX_MPDU = 125,
    JOIN_DEADLINE_MS = 20000, JOIN_INTERVAL_MS = 250, KEY_INTERVAL_MS = 1000,
    ANNOUNCE_ATTEMPTS = 24,
    AUTO_JOIN_DELAY_MS = 1000, AUTO_JOIN_INTERVAL_MS = 15000, LONG_PRESS_MS = 1500,
    HOME_POLL_MS = 60000, HOME_FAST_POLL_MS = 1000, HOME_FAST_POLL_WINDOW_MS = 90000,
    BENCH_SESSION_ID = 1, RETIRED_INSTALL_CODE_ID = 2, HOME_SESSION_ID = 3,
    HOME_COUNTER_ID = 4, HOME_TARGET_ID = 5, HOME_TARGET_SIZE = 11,
    SESSION_VERSION = 3, TX_RESERVATION = 256,
    SCAN_DWELL_MS = 220, SCAN_PASSES = 2, TARGET_FAIL_LIMIT = 3,
};
enum role { ROLE_IDLE, ROLE_TC, ROLE_LAMP };
enum link_phase { LINK_IDLE, LINK_REQUEST, LINK_VERIFY, LINK_DONE };
static const bool home_firmware = IS_ENABLED(STICKS3_HOME_LAMP);
static const uint8_t standard_join_key[ZB_KEY_LEN] = "ZigBeeAlliance09";

struct bench_frame {
    uint8_t bytes[MAX_MPDU];
    uint8_t size;
};

struct bench_state {
    enum role role;
    struct association association;
    uint8_t eui[8], peer_eui[8], link_key[ZB_KEY_LEN], network_key[ZB_KEY_LEN];
    uint8_t mac_sequence, nwk_sequence, aps_sequence, zcl_sequence, key_sequence;
    uint16_t address, peer, pan;
    uint32_t tx_counter, tx_limit, rx_counter, transport_counter;
    uint32_t key_sent, mic_errors, replay_errors, commands, announce_sent;
    uint32_t rx_zdo, rx_drop_nwk, rx_drop_unsec, rx_drop_sec, rx_drop_aps;
    uint32_t join_start, next_job, requests, fast_poll_until;
    uint32_t response_count;
    uint8_t last_response_sequence, last_response_status;
    uint8_t zdo_sequence, zdo_reply_size, zdo_reply[ZDO_MAX_REPLY];
    uint16_t zdo_cluster;
    int last_attribute;
    bool associated, keyed, confirmed, on, rx_counter_valid, peer_poll;
    bool restored, armed;
    unsigned button_samples;
    uint8_t scan_channel, scan_pass, home_button_samples, link_attempts;
    uint32_t scan_next, link_due, report_last, parent_poll_due;
    uint32_t auto_join_due, join_attempts, button_pressed_at;
    uint8_t target_fails;
    bool last_attempt_scan;
    uint16_t report_min, report_max;
    uint8_t report_endpoint;
    bool report_pending, report_retry;
    enum link_phase link_phase;
    uint8_t next_link_key[ZB_KEY_LEN];
    struct {
        uint32_t expires;
        uint8_t seq;
    } aps_recent[8];
    bool scanning, button_latched, button_held;
    bool rejoining;
    struct parent_watch parent;
};

struct saved_session {
    uint32_t tx_limit, rx_counter;
    uint16_t pan, address, report_min, report_max;
    uint8_t report_endpoint;
    uint8_t version, role, channel, key_sequence, rx_present;
    int8_t cca_threshold;
    uint8_t eui[8], peer_eui[8], network_key[ZB_KEY_LEN], link_key[ZB_KEY_LEN];
};

static struct bench_state state;
static struct nvs_fs journal;
static int storage_status = -ENODEV;
static int storage_error;
static uint8_t device_eui[8];
static uint32_t home_tx_limit;
static bool commissioning_ready;
static struct {
    uint8_t channel, eui[8];
    uint16_t pan;
} home_target;
static unsigned scan_sent, scan_failed, scan_beacons, scan_rejected;
static uint16_t scan_candidate_pan;
/* Ciphertext of the last valid control command for the bench's replay test. */
static struct bench_frame replay_frame;
static K_MUTEX_DEFINE(bench_lock);
K_MSGQ_DEFINE(bench_queue, sizeof(struct bench_frame), 6, 4);
static atomic_t enabled, queue_drops;
static atomic_t boot_stage, worker_stage, journal_stage, worker_at;
static const struct gpio_dt_spec join_button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static bool join_button_ready;

static uint16_t session_id(void)
{
    return home_firmware ? HOME_SESSION_ID : BENCH_SESSION_ID;
}

static int init_home_commissioning(void)
{
    uint8_t mac[6];
    if (hwinfo_get_device_id(mac, sizeof mac) != sizeof mac) {
        return -ENODEV;
    }
    const uint8_t eui[8] = {mac[5], mac[4], mac[3], 0xfe, 0xff, mac[2], mac[1], mac[0]};
    memcpy(device_eui, eui, sizeof device_eui);
    int ret = nvs_delete(&journal, RETIRED_INSTALL_CODE_ID);
    if (ret) {
        return ret;
    }
    uint8_t target[HOME_TARGET_SIZE];
    ssize_t n = nvs_read(&journal, HOME_TARGET_ID, target, sizeof target);
    if (n == -ENOENT) {
        return 0;
    }
    if (n != sizeof target || target[0] < 11 || target[0] > 26 ||
        sys_get_le16(target + 1) == 0xffff) {
        return n < 0 ? (int)n : -EINVAL;
    }
    home_target.channel = target[0];
    home_target.pan = sys_get_le16(target + 1);
    memcpy(home_target.eui, target + 3, sizeof home_target.eui);
    return 0;
}

/* Best-effort refresh of the saved target after a trusted scan discovery. */
static void refresh_home_target(uint8_t channel, uint16_t pan, const uint8_t eui[8])
{
    uint8_t target[HOME_TARGET_SIZE];
    target[0] = channel;
    sys_put_le16(pan, target + 1);
    memcpy(target + 3, eui, sizeof home_target.eui);
    home_target.channel = channel;
    home_target.pan = pan;
    memcpy(home_target.eui, eui, sizeof home_target.eui);
    ssize_t n = nvs_write(&journal, HOME_TARGET_ID, target, sizeof target);
    (void)n; /* A failed target write must not fail the join. */
}

static int mount_session(void)
{
    struct flash_pages_info page;
    journal.flash_device = PARTITION_DEVICE(zigbee_session_partition);
    journal.offset = PARTITION_OFFSET(zigbee_session_partition);
    if (!device_is_ready(journal.flash_device)) {
        return -ENODEV;
    }
    int ret = flash_get_page_info_by_offs(journal.flash_device, journal.offset, &page);
    if (ret) {
        return ret;
    }
    journal.sector_size = page.size;
    journal.sector_count = PARTITION_SIZE(zigbee_session_partition) / page.size;
    return nvs_mount(&journal);
}

static int save_session(uint32_t tx_limit, uint32_t rx_counter, bool rx_present)
{
    if (storage_status) {
        return storage_status;
    }
    struct saved_session saved = {
        .version = SESSION_VERSION, .role = state.role, .channel = wpan_get_channel(),
        .pan = state.pan, .address = state.address,
        .report_min = state.report_min, .report_max = state.report_max,
        .report_endpoint = state.report_endpoint,
        .key_sequence = state.key_sequence, .tx_limit = tx_limit, .rx_counter = rx_counter,
        .rx_present = rx_present, .cca_threshold = s2_cca_get_threshold_dbfs(),
    };
    memcpy(saved.eui, state.eui, sizeof saved.eui);
    memcpy(saved.peer_eui, state.peer_eui, sizeof saved.peer_eui);
    memcpy(saved.network_key, state.network_key, sizeof saved.network_key);
    if (home_firmware) {
        memcpy(saved.link_key, state.link_key, sizeof saved.link_key);
    }
    atomic_set(&journal_stage, 2);
    ssize_t written = nvs_write(&journal, session_id(), &saved, sizeof saved);
    atomic_clear(&journal_stage);
    memset(&saved, 0, sizeof saved);
    storage_error = written == 0 || written == sizeof saved ? 0 :
                    written < 0 ? (int)written : -EIO;
    return storage_error;
}

void zb_bench_receive(const uint8_t *bytes, size_t size)
{
    if (!atomic_get(&enabled) || size < 3 || size > MAX_MPDU) {
        return;
    }
    struct bench_frame packet = {.size = (uint8_t)size};
    memcpy(packet.bytes, bytes, size);
    if (k_msgq_put(&bench_queue, &packet, K_NO_WAIT)) {
        atomic_inc(&queue_drops);
    }
}

static int radio_ids(void)
{
    const struct device *radio = device_get_binding("zsdr_154");
    if (!radio) {
        return -ENODEV;
    }
    const struct ieee802154_radio_api *api = radio->api;
    struct ieee802154_filter filter = {.pan_id = state.pan};
    int ret = api->filter(radio, true, IEEE802154_FILTER_TYPE_PAN_ID, &filter);
    if (!ret) {
        filter.short_addr = state.address;
        ret = api->filter(radio, true, IEEE802154_FILTER_TYPE_SHORT_ADDR, &filter);
    }
    if (!ret) {
        filter.ieee_addr = state.eui;
        ret = api->filter(radio, true, IEEE802154_FILTER_TYPE_IEEE_ADDR, &filter);
    }
    return ret;
}

static int reserve_tx_counters(void);

void zb_bench_boot(void)
{
    k_mutex_lock(&bench_lock, K_FOREVER);
    join_button_ready = gpio_is_ready_dt(&join_button) &&
                        gpio_pin_configure_dt(&join_button, GPIO_INPUT) == 0;
    atomic_set(&boot_stage, 1);
    storage_status = mount_session();
    storage_error = storage_status;
    struct saved_session saved;
    if (storage_status) {
        goto out;
    }
    atomic_set(&boot_stage, 2);
    if (home_firmware) {
        storage_error = init_home_commissioning();
        if (storage_error) {
            goto out;
        }
        ssize_t counter_size = nvs_read(&journal, HOME_COUNTER_ID, &home_tx_limit,
                                        sizeof home_tx_limit);
        if (counter_size != -ENOENT && counter_size != sizeof home_tx_limit) {
            storage_error = counter_size < 0 ? (int)counter_size : -EINVAL;
            goto out;
        }
        commissioning_ready = true;
    }
    atomic_set(&boot_stage, 3);
    ssize_t n = nvs_read(&journal, session_id(), &saved, sizeof saved);
    if (n == -ENOENT) {
        goto out;
    }
    if (n != sizeof saved || saved.version != SESSION_VERSION ||
        (saved.role != ROLE_LAMP && (saved.role != ROLE_TC || home_firmware)) ||
        saved.channel < 11 || saved.channel > 26 ||
        saved.pan == 0xffff || saved.address >= ZB_BCAST_ROUTERS ||
        (home_firmware && (!saved.address || memcmp(saved.eui, device_eui, sizeof device_eui))) ||
        saved.cca_threshold < -100 || saved.cca_threshold > 0) {
        storage_error = n < 0 ? (int)n : -EINVAL;
        goto out;
    }
    state = (struct bench_state){
        .role = saved.role, .address = saved.address, .pan = saved.pan,
        .peer = saved.role == ROLE_TC ? CHILD_ADDR : TC_ADDR, .last_attribute = -1,
        .associated = true, .keyed = true, .confirmed = true, .restored = true,
        .key_sequence = saved.key_sequence, .tx_limit = MAX(saved.tx_limit, home_tx_limit),
        .tx_counter = MAX(saved.tx_limit, home_tx_limit), .rx_counter = saved.rx_counter,
        .rx_counter_valid = saved.rx_present,
        .report_min = saved.report_min, .report_max = saved.report_max,
        .report_endpoint = saved.report_endpoint, .report_pending = saved.report_endpoint != 0,
        .parent_poll_due = k_uptime_get_32() + (home_firmware ? HOME_FAST_POLL_MS : HOME_POLL_MS),
    };
    memcpy(state.eui, saved.eui, sizeof state.eui);
    memcpy(state.peer_eui, saved.peer_eui, sizeof state.peer_eui);
    memcpy(state.network_key, saved.network_key, sizeof state.network_key);
    memcpy(state.link_key, saved.link_key, sizeof state.link_key);
    s2_cca_threshold_dbfs(saved.cca_threshold);
    atomic_set(&boot_stage, 4);
    storage_error = wpan_set_channel(saved.channel);
    if (!storage_error) {
        storage_error = radio_ids();
    }
    if (!storage_error) {
        const struct device *radio = device_get_binding("zsdr_154");
        const struct ieee802154_radio_api *api = radio->api;
        storage_error = api->set_txpower(radio, -10);
    }
    if (!storage_error) {
        /* Reserve before the RX ring starts: the initial report can otherwise
         * trigger a flash write as soon as the restored session is enabled. */
        if (home_firmware && state.report_pending && state.report_max != 0xffff) {
            atomic_set(&boot_stage, 5);
            storage_error = reserve_tx_counters();
        }
    }
    if (!storage_error) {
        atomic_set(&boot_stage, 6);
        storage_error = wpan_radio_on();
    }
    if (!storage_error) {
        atomic_set(&enabled, 1);
        if (state.role == ROLE_LAMP) {
            lamp_display_set(false);
        }
    } else {
        memset(&state, 0, sizeof state);
    }
out:
    atomic_set(&boot_stage, storage_error ? storage_error : 7);
    memset(&saved, 0, sizeof saved);
    if (home_firmware && commissioning_ready && !state.associated) {
        /* Join automatically shortly after boot when no session restored. */
        state.auto_join_due = k_uptime_get_32() + AUTO_JOIN_DELAY_MS;
    }
    k_mutex_unlock(&bench_lock);
}

static enum mac_csma_result mac_send(enum mac_frame_type type,
                                    struct mac_address destination,
                                    struct mac_address source,
                                    const uint8_t *payload, size_t size, bool ack)
{
    struct mac_frame frame = {
        .type = type, .sequence = state.mac_sequence++,
        .destination = destination, .source = source,
        .payload = payload, .payload_size = size, .ack_requested = ack,
    };
    uint8_t bytes[MAX_MPDU];
    size_t n = mac_encode_tx(&frame, bytes, sizeof bytes);
    return n ? s2_transmit(bytes, n, ack) : MAC_CSMA_INVALID;
}

static enum mac_csma_result nwk_to_mac(uint16_t dst, const uint8_t *bytes, size_t size)
{
    uint16_t mac_dst = dst >= ZB_BCAST_ROUTERS ? 0xffff : dst;
    struct mac_address d = {MAC_SHORT_ADDRESS, state.pan, mac_dst};
    struct mac_address s = {MAC_SHORT_ADDRESS, state.pan, state.address};
    return mac_send(MAC_DATA, d, s, bytes, size, mac_dst != 0xffff);
}

static enum mac_csma_result send_association_response(void)
{
    uint8_t response[] = {2, CHILD_ADDR, 0, 0};
    struct mac_address d = {MAC_EXTENDED_ADDRESS, BENCH_PAN, sys_get_le64(state.peer_eui)};
    struct mac_address s = {MAC_EXTENDED_ADDRESS, BENCH_PAN, sys_get_le64(state.eui)};
    return mac_send(MAC_COMMAND, d, s, response, sizeof response, true);
}

static enum mac_csma_result transport_key(void)
{
    uint8_t bytes[96], derived[ZB_KEY_LEN];
    struct zb_nwk_hdr nwk = {.type = ZB_NWK_DATA, .proto_ver = 2, .dst = CHILD_ADDR,
                             .src = TC_ADDR, .radius = 1, .seq = state.nwk_sequence++};
    struct zb_aps_hdr aps = {.type = ZB_APS_COMMAND, .security = true,
                             .counter = state.aps_sequence++};
    size_t n = zb_nwk_build(&nwk, bytes);
    size_t a = zb_aps_build(&aps, bytes + n);
    size_t p = zb_aps_transport_key_payload(bytes + n + a, state.network_key,
                                             state.key_sequence, state.peer_eui, state.eui);
    zb_key_transport_key(state.link_key, derived);
    size_t sealed = zb_sec_protect(bytes + n, sizeof bytes - n, a, p, derived,
                                   ZB_KEYID_TRANSPORT, 0, ++state.transport_counter, state.eui);
    memset(derived, 0, sizeof derived);
    if (!sealed) {
        return MAC_CSMA_INVALID;
    }
    ++state.key_sent;
    return nwk_to_mac(CHILD_ADDR, bytes, n + sealed);
}

static int reserve_tx_counters(void)
{
    if (state.tx_limit == UINT32_MAX) {
        return -EOVERFLOW;
    }
    /* Commit the next reservation before using any counter from it. On boot
     * the entire previous reservation is skipped, including unsent counters.
     */
    uint32_t limit = state.tx_limit + MIN(UINT32_MAX - state.tx_limit, TX_RESERVATION);
    if (home_firmware) {
        /* Keep this monotonic across local forget and rejoining the same NWK key. */
        atomic_set(&journal_stage, 1);
        ssize_t n = nvs_write(&journal, HOME_COUNTER_ID, &limit, sizeof limit);
        atomic_clear(&journal_stage);
        if (n != sizeof limit && n != 0) {
            storage_error = n < 0 ? (int)n : -EIO;
            return storage_error;
        }
        home_tx_limit = limit;
    }
    if (save_session(limit, state.rx_counter, state.rx_counter_valid)) {
        return storage_error;
    }
    state.tx_limit = limit;
    return 0;
}

static int next_tx_counter(void)
{
    if (state.tx_counter == state.tx_limit) {
        int ret = reserve_tx_counters();
        if (ret) {
            return ret;
        }
    }
    ++state.tx_counter;
    return 0;
}

static enum mac_csma_result secured_nwk(uint16_t dst, uint8_t type,
                                        const uint8_t *payload, size_t size,
                                        bool bad_mic, bool record_replay)
{
    uint8_t buffer[112];
    struct zb_nwk_hdr nwk = {.type = type, .proto_ver = 2, .dst = dst,
                             .src = state.address, .security = true,
                             .radius = home_firmware ? ZB_NWK_RADIUS : 1,
                             .seq = state.nwk_sequence++};
    size_t n = zb_nwk_build(&nwk, buffer);
    if (size > sizeof buffer - n - ZB_SEC_MAX_LEN - ZB_MIC_LEN || next_tx_counter()) {
        return MAC_CSMA_INVALID;
    }
    memcpy(buffer + n, payload, size);
    size_t sealed = zb_sec_protect(buffer, sizeof buffer, n, size, state.network_key,
                                  ZB_KEYID_NETWORK, state.key_sequence, state.tx_counter, state.eui);
    if (!sealed) {
        return MAC_CSMA_INVALID;
    }
    if (bad_mic) {
        buffer[sealed - 1] ^= 1U;
    }
    if (record_replay) {
        memcpy(replay_frame.bytes, buffer, sealed);
        replay_frame.size = (uint8_t)sealed;
    }
    return nwk_to_mac(dst, buffer, sealed);
}

static enum mac_csma_result secured_aps(uint16_t dst, uint16_t profile, uint16_t cluster,
                                        uint8_t src_ep, uint8_t dst_ep,
                                        const uint8_t *payload, size_t size, bool bad_mic,
                                        bool record_replay)
{
    uint8_t frame[80];
    struct zb_aps_hdr aps = {
        .type = ZB_APS_DATA, .delivery = dst >= ZB_BCAST_ROUTERS ? ZB_APS_BROADCAST : ZB_APS_UNICAST,
        .src_ep = src_ep, .dst_ep = dst_ep, .profile = profile,
        .cluster = cluster, .counter = state.aps_sequence++,
    };
    size_t len = zb_aps_build(&aps, frame);
    if (size > sizeof frame - len) {
        return MAC_CSMA_INVALID;
    }
    memcpy(frame + len, payload, size);
    return secured_nwk(dst, ZB_NWK_DATA, frame, len + size, bad_mic, record_replay);
}

static void send_aps_ack(const struct zb_aps_hdr *request)
{
    uint8_t frame[8];
    struct zb_aps_hdr ack = {
        .type = ZB_APS_ACK, .ack_format = request->type == ZB_APS_COMMAND,
        .dst_ep = request->src_ep, .src_ep = request->dst_ep,
        .cluster = request->cluster, .profile = request->profile, .counter = request->counter,
    };
    size_t n = zb_aps_build(&ack, frame);
    (void)secured_nwk(state.peer, ZB_NWK_DATA, frame, n, false, false);
}

static void home_link_tick(uint32_t now)
{
    if ((state.link_phase != LINK_REQUEST && state.link_phase != LINK_VERIFY) ||
        state.link_attempts >= 3 || (int32_t)(now - state.link_due) < 0) {
        return;
    }
    state.link_due = now + 2500;
    ++state.link_attempts;
    bool requesting = state.link_phase == LINK_REQUEST;
    struct zb_aps_hdr aps = {
        .type = ZB_APS_COMMAND, .security = requesting, .ack_req = true,
        .counter = state.aps_sequence++,
    };
    uint8_t frame[44];
    size_t n = zb_aps_build(&aps, frame);
    if (requesting) {
        frame[n] = ZB_APSC_REQUEST_KEY;
        frame[n + 1] = 4;
        if (next_tx_counter()) {
            return;
        }
        n = zb_sec_protect(frame, sizeof frame, n, 2, state.link_key, ZB_KEYID_DATA,
                           0, state.tx_counter, state.eui);
        if (!n) {
            return;
        }
    } else {
        const uint8_t verify_hash = 0x03;
        frame[n++] = 0x0f; /* Verify Key */
        frame[n++] = 4;
        memcpy(frame + n, state.eui, sizeof state.eui);
        n += sizeof state.eui;
        zb_keyed_hash(state.next_link_key, &verify_hash, 1, frame + n);
        n += ZB_KEY_LEN;
    }
    (void)secured_nwk(state.peer, ZB_NWK_DATA, frame, n, false, false);
}

static void home_key_command(const struct zb_aps_hdr *aps, uint8_t *frame, size_t size)
{
    struct zb_sec_hdr sec;
    if (!aps->security || aps->type != ZB_APS_COMMAND || zb_sec_parse(frame, size, aps->len, &sec) ||
        memcmp(sec.src, state.peer_eui, sizeof state.peer_eui)) {
        return;
    }
    uint8_t key[ZB_KEY_LEN];
    size_t len;
    if (state.link_phase == LINK_REQUEST &&
        (sec.key_id == ZB_KEYID_LOAD || sec.key_id == ZB_KEYID_TRANSPORT)) {
        const uint8_t load_key = sec.key_id == ZB_KEYID_LOAD ? 0x02 : 0x00;
        zb_keyed_hash(state.link_key, &load_key, 1, key);
        int error = zb_sec_open(frame, size, aps->len, key, &sec, &len);
        memset(key, 0, sizeof key);
        if (error) {
            return;
        }
        const uint8_t *p = frame + aps->len + sec.len;
        if (len < 34 || p[0] != ZB_APSC_TRANSPORT_KEY || p[1] != 4 ||
            memcmp(p + 18, state.eui, 8) || memcmp(p + 26, state.peer_eui, 8)) {
            return;
        }
        memcpy(state.next_link_key, p + 2, ZB_KEY_LEN);
        state.link_phase = LINK_VERIFY;
        state.link_attempts = 0;
        state.link_due = k_uptime_get_32() + 200;
    } else if (state.link_phase == LINK_VERIFY && sec.key_id == ZB_KEYID_DATA) {
        if (zb_sec_open(frame, size, aps->len, state.next_link_key, &sec, &len)) {
            return;
        }
        const uint8_t *p = frame + aps->len + sec.len;
        if (len != 11 || p[0] != 0x10 || p[1] || p[2] != 4 || memcmp(p + 3, state.eui, 8)) {
            return;
        }
        memcpy(state.link_key, state.next_link_key, ZB_KEY_LEN);
        state.link_phase = LINK_DONE;
        memset(state.next_link_key, 0, sizeof state.next_link_key);
        (void)save_session(state.tx_limit, state.rx_counter, true);
    } else {
        return;
    }
    if (aps->ack_req) {
        send_aps_ack(aps);
    }
}

static bool accept_transport(uint8_t *bytes, size_t size, const struct zb_nwk_hdr *nwk)
{
    struct zb_aps_hdr aps;
    struct zb_sec_hdr sec;
    const size_t a = nwk->len;
    uint8_t derived[ZB_KEY_LEN];
    size_t plain = 0;
    if (state.role != ROLE_LAMP || !state.associated || (state.keyed && !state.rejoining) ||
        nwk->security || nwk->dst != state.address || nwk->src != state.peer ||
        zb_aps_parse(bytes + a, size - a, &aps) || aps.type != ZB_APS_COMMAND ||
        !aps.security || aps.delivery != ZB_APS_UNICAST || aps.ext_hdr ||
        zb_sec_parse(bytes + a, size - a, aps.len, &sec) ||
        sec.key_id != ZB_KEYID_TRANSPORT || memcmp(sec.src, state.peer_eui, 8)) {
        return false;
    }
    zb_key_transport_key(state.link_key, derived);
    int ret = zb_sec_open(bytes + a, size - a, aps.len, derived, &sec, &plain);
    memset(derived, 0, sizeof derived);
    if (ret) {
        ++state.mic_errors;
        return false;
    }
    const uint8_t *p = bytes + a + aps.len + sec.len;
    if (plain != 35 || p[0] != ZB_APSC_TRANSPORT_KEY || p[1] != 1 ||
        memcmp(p + 19, state.eui, 8) || memcmp(p + 27, state.peer_eui, 8)) {
        return false;
    }
    if (state.keyed && p[18] < state.key_sequence) {
        /* A rejoin must not roll the network key back under a stale frame. */
        return false;
    }
    bool first_key = !state.keyed;
    memcpy(state.network_key, p + 2, ZB_KEY_LEN);
    state.key_sequence = p[18];
    /* Keep the receive high-water mark across a rejoin key transport. */
    if (save_session(state.tx_limit, state.rx_counter, state.rx_counter_valid)) {
        if (first_key) {
            memset(state.network_key, 0, sizeof state.network_key);
        }
        return false;
    }
    state.keyed = true;
    if (home_firmware) {
        if (first_key) {
            uint32_t now = k_uptime_get_32();
            /* Poll often right after the first key so buffered interview
             * unicast arrives inside the coordinator's retry window. */
            state.parent_poll_due = now + HOME_FAST_POLL_MS;
            state.fast_poll_until = now + HOME_FAST_POLL_WINDOW_MS;
            state.link_phase = LINK_REQUEST;
            state.link_due = now + 1200;
            lamp_display_pattern(LAMP_DISPLAY_SUCCESS);
            state.auto_join_due = 0;
            state.target_fails = 0;
            if (state.last_attempt_scan && home_target.channel) {
                /* A trusted scan discovery refreshes the saved target. */
                refresh_home_target((uint8_t)wpan_get_channel(), state.pan, state.peer_eui);
            }
        }
        if (aps.ack_req) {
            send_aps_ack(&aps);
        }
    } else {
        memset(state.link_key, 0, sizeof state.link_key);
    }
    return true;
}

static void home_bind(uint16_t cluster, const uint8_t *p, size_t size)
{
    bool binding = cluster == 0x0021;
    uint8_t reply[2] = {p[0], 0x84}; /* NOT_SUPPORTED */
    if (size == 22 && !memcmp(p + 1, state.eui, 8) && p[9] == LAMP_ENDPOINT &&
        sys_get_le16(p + 10) == LAMP_ZCL_ONOFF_CLUSTER && p[12] == 3 &&
        !memcmp(p + 13, state.peer_eui, 8) && p[21] && p[21] != 0xff) {
        uint8_t previous = state.report_endpoint;
        state.report_endpoint = binding ? p[21] : 0;
        if (save_session(state.tx_limit, state.rx_counter, true)) {
            state.report_endpoint = previous;
            reply[1] = 0x89; /* INSUFFICIENT_SPACE */
        } else {
            state.report_pending = binding;
            reply[1] = 0;
        }
    }
    (void)secured_aps(state.peer, 0, cluster | ZDO_RESPONSE, 0, 0,
                      reply, sizeof reply, false, false);
}

static void home_configure_report(uint8_t source_endpoint, const uint8_t *p, size_t size)
{
    uint8_t reply[] = {0x18, p[1], 0x07, 0x80, 0, 0, 0};
    if (size == 11 && p[3] == 0 && sys_get_le16(p + 4) == 0 && p[6] == 0x10) {
        uint16_t min = sys_get_le16(p + 7);
        uint16_t max = sys_get_le16(p + 9);
        if (!max || max == 0xffff || min <= max) {
            uint16_t prev_min = state.report_min, prev_max = state.report_max;
            state.report_min = min;
            state.report_max = max;
            if (save_session(state.tx_limit, state.rx_counter, true)) {
                state.report_min = prev_min;
                state.report_max = prev_max;
                reply[3] = 0x89;
            } else {
                state.report_pending = true;
                reply[3] = 0;
            }
        } else {
            reply[3] = 0x87; /* INVALID_VALUE */
        }
    }
    if (size >= 6) {
        memcpy(reply + 4, p + 3, 3);
    }
    (void)secured_aps(state.peer, LAMP_HA_PROFILE, LAMP_ZCL_ONOFF_CLUSTER,
                      LAMP_ENDPOINT, source_endpoint, reply, reply[3] ? sizeof reply : 4,
                      false, false);
}

static void handle_aps(const struct zb_aps_hdr *aps, const uint8_t *p, size_t size)
{
    if (state.role == ROLE_TC && aps->profile == 0 && aps->cluster == ZDO_ANNOUNCE &&
        aps->src_ep == 0 && aps->dst_ep == 0 && size == 12 &&
        sys_get_le16(p + 1) == CHILD_ADDR && !memcmp(p + 3, state.peer_eui, 8)) {
        state.confirmed = true;
        memset(state.link_key, 0, sizeof state.link_key);
        return;
    }
    if (aps->profile == 0 && aps->src_ep == 0 && aps->dst_ep == 0 &&
        aps->delivery == ZB_APS_UNICAST) {
        if (state.role == ROLE_LAMP) {
            if (home_firmware && size && (aps->cluster == 0x0021 || aps->cluster == 0x0022)) {
                home_bind(aps->cluster, p, size);
                return;
            }
            uint8_t reply[ZDO_MAX_REPLY];
            size_t n = lamp_zdo_reply(state.address, aps->cluster, p, size, reply);
            if (n) {
                ++state.rx_zdo;
                (void)secured_aps(state.peer, 0, aps->cluster | ZDO_RESPONSE,
                                  0, 0, reply, n, false, false);
            }
        } else if (aps->cluster == state.zdo_cluster && size >= 4 &&
                   size <= sizeof state.zdo_reply && p[0] == state.zdo_sequence &&
                   sys_get_le16(p + 2) == state.peer) {
            memcpy(state.zdo_reply, p, size);
            state.zdo_reply_size = size;
        }
        return;
    }
    if (aps->profile != LAMP_HA_PROFILE || aps->delivery != ZB_APS_UNICAST ||
        (!home_firmware && aps->src_ep != LAMP_ENDPOINT) ||
        aps->dst_ep != LAMP_ENDPOINT ||
        size < 3) {
        return;
    }
    if (home_firmware && aps->cluster == LAMP_ZCL_BASIC_CLUSTER) {
        uint8_t reply[64];
        size_t n = lamp_basic_read(p, size, reply, sizeof reply);
        if (n) {
            (void)secured_aps(state.peer, LAMP_HA_PROFILE, aps->cluster,
                              LAMP_ENDPOINT, aps->src_ep, reply, n, false, false);
        }
        return;
    }
    if (aps->cluster != LAMP_ZCL_ONOFF_CLUSTER) {
        return;
    }
    if (state.role == ROLE_LAMP) {
        if (home_firmware && (p[0] & ~0x10u) == 0 && p[2] == 0x06) {
            home_configure_report(aps->src_ep, p, size);
            return;
        }
        uint8_t reply[32];
        bool was_on = state.on;
        size_t n = lamp_onoff_command(&state.on, p, size, reply, sizeof reply);
        if (state.on != was_on) {
            lamp_display_set(state.on);
            state.report_pending = true;
        }
        if ((p[0] & 0x0f) == 1 && p[2] <= 2 && size == 3) {
            ++state.commands;
        }
        if (n) {
            (void)secured_aps(TC_ADDR, LAMP_HA_PROFILE, LAMP_ZCL_ONOFF_CLUSTER,
                              LAMP_ENDPOINT, aps->src_ep, reply, n, false, false);
        }
    } else if (p[0] == 0x18 && p[2] == 0x0b && size == 5) {
        state.last_response_sequence = p[1];
        state.last_response_status = p[4];
        ++state.response_count;
    } else if (p[0] == 0x18 && p[2] == 1 && size == 8 &&
               p[3] == 0 && p[4] == 0 && p[5] == 0 && p[6] == 0x10 && p[7] <= 1) {
        state.last_response_sequence = p[1];
        state.last_response_status = 0;
        state.last_attribute = p[7];
        ++state.response_count;
    }
}

static void handle_network(uint8_t *bytes, size_t size)
{
    struct zb_nwk_hdr nwk;
    struct zb_sec_hdr sec;
    struct zb_aps_hdr aps;
    size_t plain;
    if (zb_nwk_parse(bytes, size, &nwk) || nwk.proto_ver != 2 || nwk.type != ZB_NWK_DATA ||
        (nwk.has_ext_dst && memcmp(nwk.ext_dst, state.eui, sizeof state.eui)) ||
        nwk.src != state.peer || (nwk.dst != state.address &&
          !(state.role == ROLE_TC && nwk.dst == ZB_BCAST_RX_ON_IDLE))) {
        ++state.rx_drop_nwk;
        return;
    }
    if (!nwk.security) {
        if (!accept_transport(bytes, size, &nwk)) {
            ++state.rx_drop_unsec;
        }
        return;
    }
    if (!state.keyed || zb_sec_parse(bytes, size, nwk.len, &sec) ||
        sec.key_id != ZB_KEYID_NETWORK || sec.key_seq != state.key_sequence ||
        memcmp(sec.src, state.peer_eui, 8)) {
        ++state.rx_drop_sec;
        return;
    }
    if (zb_sec_open(bytes, size, nwk.len, state.network_key, &sec, &plain)) {
        ++state.mic_errors;
        return;
    }
    if (state.rx_counter_valid && sec.counter <= state.rx_counter) {
        ++state.replay_errors;
        return;
    }
    const uint8_t *payload = bytes + nwk.len + sec.len;
    if (zb_aps_parse(payload, plain, &aps) || aps.ext_hdr ||
        (aps.type != ZB_APS_DATA && !(home_firmware && aps.type == ZB_APS_COMMAND)) ||
        (aps.security && !(home_firmware && aps.type == ZB_APS_COMMAND))) {
        ++state.rx_drop_aps;
        return;
    }
    const uint8_t *p = payload + aps.len;
    size_t size_aps = plain - aps.len;
    /* The test Trust Center persists only once it authenticates the joining lamp. */
    if (state.role == ROLE_TC && !state.confirmed &&
        (aps.profile || aps.cluster != ZDO_ANNOUNCE || aps.src_ep || aps.dst_ep ||
         size_aps != 12 || sys_get_le16(p + 1) != CHILD_ADDR ||
         memcmp(p + 3, state.peer_eui, 8))) {
        return;
    }
    /* Record receive progress before delivering any authenticated command. */
    if (save_session(state.tx_limit, sec.counter, true)) {
        return;
    }
    state.rx_counter_valid = true;
    state.rx_counter = sec.counter;
    if (home_firmware && state.rejoining && state.associated) {
        /* Authenticated traffic from the parent ends the rejoin. */
        parent_watch_alive(&state.parent, k_uptime_get_32());
        state.rejoining = false;
    }
    if (home_firmware && aps.type == ZB_APS_COMMAND) {
        home_key_command(&aps, bytes + nwk.len + sec.len, plain);
        return;
    }
    if (home_firmware && aps.ack_req && aps.delivery == ZB_APS_UNICAST) {
        send_aps_ack(&aps);
    }
    if (home_firmware) {
        uint32_t now = k_uptime_get_32();
        unsigned slot = 0;
        for (unsigned i = 0; i < ARRAY_SIZE(state.aps_recent); ++i) {
            if ((int32_t)(state.aps_recent[i].expires - now) > 0) {
                if (state.aps_recent[i].seq == aps.counter) {
                    return;
                }
            } else {
                slot = i;
            }
        }
        state.aps_recent[slot].seq = aps.counter;
        state.aps_recent[slot].expires = now + 4000;
    }
    if (state.role == ROLE_LAMP) {
        state.confirmed = true;
    }
    handle_aps(&aps, p, size_aps);
}

static void abandon_home_join(uint32_t now);

static void receive_frame(struct bench_frame *packet)
{
    struct mac_frame f;
    if (mac_parse_rx(packet->bytes, packet->size, &f) != MAC_RX_OK) {
        return;
    }
    if (home_firmware && state.scanning) {
        if (f.type != MAC_BEACON) {
            return;
        }
        ++scan_beacons;
        struct zb_mac_hdr hdr;
        struct zb_beacon_info beacon;
        if (zb_mac_parse(packet->bytes, packet->size, &hdr) ||
            zb_mac_parse_beacon(&hdr, f.payload, f.payload_size, &beacon) ||
            !beacon.permit || !beacon.pan_coord || !beacon.ed_cap ||
            beacon.src_short != TC_ADDR || beacon.pan == 0xffff ||
            beacon.proto_ver != 2 || beacon.stack_profile != 2) {
            ++scan_rejected;
            return;
        }
        state.pan = beacon.pan;
        if (radio_ids()) {
            return;
        }
        uint32_t now = k_uptime_get_32();
        association_start(&state.association, sys_get_le64(state.eui), state.pan,
                          TC_ADDR, 0, now);
        state.join_start = now;
        state.next_job = now;
        state.scanning = false;
        lamp_display_pattern(LAMP_DISPLAY_JOIN);
        return;
    }
    if (f.destination.pan != state.pan) {
        return;
    }
    if (f.type == MAC_COMMAND) {
        if (home_firmware && !state.associated && f.source.mode == MAC_EXTENDED_ADDRESS &&
            f.source.pan == state.pan && f.destination.mode == MAC_EXTENDED_ADDRESS &&
            f.destination.value == sys_get_le64(state.eui) && f.payload_size == 4 &&
            f.payload[0] == 2) {
            if (home_target.channel && f.source.value != sys_get_le64(home_target.eui)) {
                if (state.last_attempt_scan) {
                    /* A scan found a foreign coordinator: report it as a
                     * candidate and return to direct targeting so the user
                     * can confirm it with zb target.
                     */
                    uint16_t candidate = state.pan;
                    abandon_home_join(k_uptime_get_32());
                    state.target_fails = 0;
                    scan_candidate_pan = candidate;
                }
                return;
            }
            /* A coordinator beacon carries its short address. The association
             * response supplies the EUI needed to check the Trust Center frames.
             */
            state.association.parent_eui = f.source.value;
            sys_put_le64(f.source.value, state.peer_eui);
            ++state.response_count;
        }
        if (state.role == ROLE_LAMP && association_response(&state.association, &f) &&
            state.association.state == ASSOC_MAC_JOINED) {
            state.address = state.association.assigned_short;
            state.associated = radio_ids() == 0;
            if (home_firmware && state.rejoining) {
                parent_watch_alive(&state.parent, k_uptime_get_32());
            }
        } else if (state.role == ROLE_TC && f.destination.mode == MAC_SHORT_ADDRESS &&
                   f.destination.value == TC_ADDR && f.source.mode == MAC_EXTENDED_ADDRESS &&
                   f.source.value == sys_get_le64(state.peer_eui)) {
            if (f.source.pan == 0xffff && f.payload_size == 2 && f.payload[0] == 1 &&
                !state.associated) {
                if (!state.requests) {
                    state.join_start = k_uptime_get_32();
                }
                ++state.requests;
            }
            if (state.requests && f.source.pan == state.pan &&
                f.payload_size == 1 && f.payload[0] == 4 && !state.confirmed) {
                state.peer_poll = true;
            }
        }
        return;
    }
    bool short_dest = f.destination.mode == MAC_SHORT_ADDRESS &&
                      (f.destination.value == state.address || f.destination.value == 0xffff);
    bool ext_dest = home_firmware && f.destination.mode == MAC_EXTENDED_ADDRESS &&
                    f.destination.value == sys_get_le64(state.eui);
    if (f.type != MAC_DATA || f.source.mode != MAC_SHORT_ADDRESS || f.source.pan != state.pan ||
        f.source.value != state.peer || (!short_dest && !ext_dest)) {
        return;
    }
    /* The view points into our owned queue item, so opening the frame in place is safe. */
    handle_network(packet->bytes + (f.payload - packet->bytes), f.payload_size);
}

static void begin_home_scan(uint32_t now, bool use_scan)
{
    state.role = ROLE_LAMP;
    state.address = NO_SHORT;
    state.peer = TC_ADDR;
    state.pan = 0xffff;
    state.tx_counter = home_tx_limit;
    state.tx_limit = home_tx_limit;
    state.mac_sequence = (uint8_t)sys_rand32_get();
    state.nwk_sequence = (uint8_t)sys_rand32_get();
    state.aps_sequence = (uint8_t)sys_rand32_get();
    memcpy(state.eui, device_eui, sizeof state.eui);
    memcpy(state.link_key, standard_join_key, sizeof state.link_key);
    state.parent = (struct parent_watch){0};
    state.rejoining = false;
    state.scanning = true;
    state.scan_channel = 11;
    state.scan_pass = 0;
    state.scan_next = now;
    use_scan = use_scan || !home_target.channel;
    state.last_attempt_scan = use_scan;
    scan_sent = scan_failed = scan_beacons = scan_rejected = 0;
    s2_cca_threshold_dbfs(-22);
    if (radio_ids()) {
        state.role = ROLE_IDLE;
        state.scanning = false;
        return;
    }
    atomic_set(&enabled, 1);
    lamp_display_set(false);
    lamp_display_pattern(use_scan ? LAMP_DISPLAY_SCAN : LAMP_DISPLAY_JOIN);
    if (!use_scan) {
        state.pan = home_target.pan;
        memcpy(state.peer_eui, home_target.eui, sizeof state.peer_eui);
        if (wpan_set_channel(home_target.channel) || radio_ids() ||
            (!wpan_radio_is_on() && wpan_radio_on())) {
            state.scanning = false;
            state.role = ROLE_IDLE;
            atomic_clear(&enabled);
            lamp_display_pattern(LAMP_DISPLAY_OFF);
            lamp_display_set(state.on);
            return;
        }
        association_start(&state.association, sys_get_le64(state.eui), state.pan,
                          TC_ADDR, sys_get_le64(state.peer_eui), now);
        state.join_start = now;
        state.next_job = now;
        state.scanning = false;
    } else if (home_target.channel) {
        /* Fallback scan: the saved target stays the trust reference. */
        memcpy(state.peer_eui, home_target.eui, sizeof state.peer_eui);
    }
}

static void abandon_home_join(uint32_t now)
{
    bool on = state.on;
    uint32_t attempts = state.join_attempts;
    bool last_scan = state.last_attempt_scan;
    uint32_t responses = state.response_count;
    atomic_clear(&enabled);
    k_msgq_purge(&bench_queue);
    (void)wpan_radio_off();
    memset(&state, 0, sizeof state);
    /* A failed join must not erase the lamp state or the attempt count. */
    state.on = on;
    state.join_attempts = attempts;
    if (!last_scan) {
        /* Only total silence on the direct target counts as a failure. */
        if (responses) {
            state.target_fails = 0;
        } else if (state.target_fails < 255) {
            ++state.target_fails;
        }
    }
    state.auto_join_due = now + AUTO_JOIN_INTERVAL_MS;
    /* The retry runs on its own even if the previous press is held. */
    state.button_latched = true;
    if (join_button_ready && gpio_pin_get_dt(&join_button) > 0) {
        /* Carry the held press over so its release cannot toggle the lamp. */
        state.button_held = true;
        state.button_pressed_at = now;
    }
    lamp_display_pattern(LAMP_DISPLAY_OFF);
    lamp_display_set(state.on);
}

static void home_button_tick(uint32_t now)
{
    if (!join_button_ready || !commissioning_ready) {
        return;
    }
    /* gpio_pin_get_dt() applies GPIO_ACTIVE_LOW. */
    int level = gpio_pin_get_dt(&join_button);
    if (level < 0) {
        state.home_button_samples = 0;
        return;
    }
    bool pressed = level > 0;
    if (pressed != state.button_held) {
        if (++state.home_button_samples < 2) {
            return;
        }
        state.button_held = pressed;
        if (pressed) {
            state.button_pressed_at = now;
            state.button_latched = state.associated;
        }
        /* Time unassociated presses through release to allow a join hold. */
        if ((pressed && state.associated) || (!pressed && !state.button_latched)) {
            state.on = !state.on;
            lamp_display_set(state.on);
            state.report_pending = true;
        }
    } else if (pressed && !state.button_latched &&
               now - state.button_pressed_at >= LONG_PRESS_MS) {
        state.button_latched = true;
        if (!state.associated && state.role == ROLE_IDLE) {
            ++state.join_attempts;
            begin_home_scan(now, state.target_fails >= TARGET_FAIL_LIMIT);
        }
    }
    state.home_button_samples = 0;
}

static void home_tick(uint32_t now)
{
    home_button_tick(now);
    if (commissioning_ready && state.role == ROLE_IDLE && !state.associated &&
        state.auto_join_due != 0 && (int32_t)(now - state.auto_join_due) >= 0) {
        state.auto_join_due = 0;
        ++state.join_attempts;
        begin_home_scan(now, state.target_fails >= TARGET_FAIL_LIMIT);
        if (state.role == ROLE_IDLE) {
            /* The attempt could not start; retry on the normal cadence. */
            state.auto_join_due = now + AUTO_JOIN_INTERVAL_MS;
        }
    }
    if (home_firmware && state.rejoining) {
        (void)parent_watch_expired(&state.parent, now);
        if (parent_watch_due(&state.parent, now)) {
            /* Re-run association to the saved parent with the saved session.
             * Re-announce so the coordinator re-registers the device. */
            state.confirmed = false;
            state.announce_sent = 0;
            association_start(&state.association, sys_get_le64(state.eui), state.pan,
                              TC_ADDR, sys_get_le64(state.peer_eui), now);
            state.next_job = now;
            parent_watch_begin(&state.parent, now);
        }
    }
    if (state.scanning && (int32_t)(now - state.scan_next) >= 0) {
        if (state.scan_pass >= SCAN_PASSES || wpan_set_channel(state.scan_channel) ||
            (!wpan_radio_is_on() && wpan_radio_on())) {
            abandon_home_join(now);
            return;
        }
        uint8_t request[8];
        size_t n = zb_mac_build_beacon_req(request, state.mac_sequence++);
        if (s2_transmit(request, n, false) == MAC_CSMA_OK) {
            ++scan_sent;
        } else {
            ++scan_failed;
        }
        state.scan_next = k_uptime_get_32() + SCAN_DWELL_MS;
        if (++state.scan_channel > 26) {
            state.scan_channel = 11;
            ++state.scan_pass;
        }
    } else if (state.role == ROLE_LAMP && !state.scanning && !state.keyed &&
               now - state.join_start >= JOIN_DEADLINE_MS) {
        abandon_home_join(now);
    }
}

static void home_service(uint32_t now)
{
    if (!state.keyed) {
        return;
    }
    /* While a home rejoin runs, the association exchange owns liveness. */
    if ((!home_firmware || state.associated) &&
        (int32_t)(now - state.parent_poll_due) >= 0) {
        uint8_t bytes[24];
        size_t n = zb_mac_build_data_req(bytes, state.mac_sequence++, state.pan,
                                         state.peer, NULL, &state.address);
        enum mac_csma_result result = s2_transmit(bytes, n, true);
        if (home_firmware) {
            /* A missing MAC ACK means the parent did not answer the poll. */
            parent_watch_poll(&state.parent, result == MAC_CSMA_OK, now);
            if (state.parent.lost && !state.rejoining) {
                /* Keep the session and let join_tick re-run association. */
                state.rejoining = true;
                state.restored = false;
            }
        }
        bool fast_poll = state.fast_poll_until && (int32_t)(state.fast_poll_until - now) > 0;
        if (!fast_poll) {
            state.fast_poll_until = 0;
        }
        state.parent_poll_due = now + (fast_poll ? HOME_FAST_POLL_MS : HOME_POLL_MS);
    }
    uint32_t elapsed = now - state.report_last;
    bool periodic = state.report_max && state.report_max != 0xffff &&
                    elapsed >= (uint32_t)state.report_max * 1000;
    uint32_t report_min_ms = (uint32_t)state.report_min * 1000;
    if (state.report_retry) {
        report_min_ms = MAX(report_min_ms, 1000U);
    }
    bool changed = state.report_pending && elapsed >= report_min_ms;
    if (state.report_endpoint && state.report_max != 0xffff && (periodic || changed)) {
        uint8_t report[] = {0x18, ++state.zcl_sequence, 0x0a, 0, 0, 0x10, state.on};
        enum mac_csma_result result = secured_aps(state.peer, LAMP_HA_PROFILE, LAMP_ZCL_ONOFF_CLUSTER,
                                                  LAMP_ENDPOINT, state.report_endpoint, report,
                                                  sizeof report, false, false);
        state.report_retry = result != MAC_CSMA_OK;
        state.report_pending = state.report_retry;
        state.report_last = now;
    }
}

static void join_tick(uint32_t now)
{
    if (state.armed) {
        if (gpio_pin_get_dt(&join_button) > 0) {
            if (++state.button_samples >= 2) {
                state.armed = false;
                state.join_start = now;
            }
        } else {
            state.button_samples = 0;
        }
        return;
    }
    if (state.restored || state.scanning || state.role == ROLE_IDLE ||
        (state.role == ROLE_TC && !state.requests)) {
        return;
    }
    if (now - state.join_start >= JOIN_DEADLINE_MS || (int32_t)(now - state.next_job) < 0) {
        return;
    }
    state.next_job = now + JOIN_INTERVAL_MS + sys_rand32_get() % JOIN_INTERVAL_MS;
    if (state.role == ROLE_LAMP && !state.associated &&
        !(state.rejoining && !state.parent.attempting)) {
        uint8_t bytes[MAX_MPDU];
        size_t n = (state.requests++ % 5 == 0) ?
            association_request(&state.association, state.mac_sequence++, bytes, sizeof bytes) :
            association_poll(&state.association, state.mac_sequence++, bytes, sizeof bytes);
        if (n) {
            (void)s2_transmit(bytes, n, true);
        }
    } else if (home_firmware && state.associated && !state.keyed) {
        uint8_t bytes[24];
        size_t n = zb_mac_build_data_req(bytes, state.mac_sequence++, state.pan,
                                         state.peer, NULL, &state.address);
        (void)s2_transmit(bytes, n, true);
    } else if (state.role == ROLE_TC && state.peer_poll) {
        state.peer_poll = false;
        /* A missed MAC ACK can leave the lamp joined, so still try key transport. */
        (void)send_association_response();
        state.associated = true;
        k_msleep(50);
        (void)transport_key();
        state.next_job = k_uptime_get_32() + KEY_INTERVAL_MS;
    } else if (state.role == ROLE_TC && state.associated && !state.confirmed) {
        (void)transport_key();
        state.next_job = k_uptime_get_32() + KEY_INTERVAL_MS;
    } else if (state.role == ROLE_LAMP && state.keyed && !state.confirmed &&
               state.announce_sent < ANNOUNCE_ATTEMPTS) {
        uint8_t announcement[12] = {(uint8_t)state.announce_sent};
        sys_put_le16(state.address, announcement + 1);
        memcpy(announcement + 3, state.eui, 8);
        announcement[11] = LAMP_MAC_CAPABILITIES;
        ++state.announce_sent;
        (void)secured_aps(ZB_BCAST_RX_ON_IDLE, 0, ZDO_ANNOUNCE, 0, 0,
                          announcement, sizeof announcement, false, false);
    }
}

static void bench_worker(void *a, void *b, void *c)
{
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);
    struct bench_frame packet;
    for (;;) {
        int got = k_msgq_get(&bench_queue, &packet, K_MSEC(25));
        if (home_firmware || atomic_get(&enabled)) {
            k_mutex_lock(&bench_lock, K_FOREVER);
            atomic_set(&worker_at, k_uptime_get_32());
            if (!got && atomic_get(&enabled)) {
                atomic_set(&worker_stage, 1);
                receive_frame(&packet);
            }
            if (home_firmware) {
                const uint32_t now = k_uptime_get_32();
                atomic_set(&worker_stage, 2);
                home_tick(now);
                atomic_set(&worker_stage, 3);
                home_link_tick(now);
                atomic_set(&worker_stage, 4);
                home_service(now);
            }
            atomic_set(&worker_stage, 5);
            join_tick(k_uptime_get_32());
            atomic_clear(&worker_stage);
            k_mutex_unlock(&bench_lock);
        }
    }
}

K_THREAD_DEFINE(zb_bench_worker, 4096, bench_worker, NULL, NULL, NULL, 7, 0, 0);

static int start_bench(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    if (home_firmware) {
        return -ENOTSUP;
    }
    enum role role = !strcmp(argv[1], "tc") ? ROLE_TC :
                     !strcmp(argv[1], "lamp") ? ROLE_LAMP : ROLE_IDLE;
    size_t secret_len = strlen(argv[4]);
    bool armed = !strcmp(argv[0], "arm");
    uint8_t local[8], peer[8], secret[ZB_KEY_LEN];
    bool valid = role && (!armed || (role == ROLE_LAMP && join_button_ready)) &&
                 strlen(argv[2]) == 16 && strlen(argv[3]) == 16 &&
                 secret_len == 32 && hex2bin(argv[2], 16, local, 8) == 8 &&
                 hex2bin(argv[3], 16, peer, 8) == 8 && memcmp(local, peer, 8) &&
                 hex2bin(argv[4], 32, secret, sizeof secret) == sizeof secret;
    memset(argv[4], 0, secret_len);
    if (!valid) {
        memset(secret, 0, sizeof secret);
        return -EINVAL;
    }
    k_mutex_lock(&bench_lock, K_FOREVER);
    if (state.role != ROLE_IDLE || storage_error) {
        int error = storage_error ? storage_error : -EALREADY;
        k_mutex_unlock(&bench_lock);
        memset(secret, 0, sizeof secret);
        return error;
    }
    state = (struct bench_state){
        .role = role, .address = role == ROLE_TC ? TC_ADDR : NO_SHORT, .pan = BENCH_PAN,
        .peer = role == ROLE_TC ? CHILD_ADDR : TC_ADDR, .last_attribute = -1,
        .join_start = k_uptime_get_32(),
        .next_job = k_uptime_get_32(),
        .armed = armed,
    };
    memcpy(state.eui, local, 8);
    memcpy(state.peer_eui, peer, 8);
    memcpy(state.link_key, secret, sizeof secret);
    memset(secret, 0, sizeof secret);
    int ret = radio_ids();
    if (!ret && role == ROLE_TC) {
        ret = sys_csrand_get(state.network_key, sizeof state.network_key);
        state.keyed = ret == 0;
    } else if (!ret) {
        association_start(&state.association, sys_get_le64(local), BENCH_PAN,
                          TC_ADDR, sys_get_le64(peer), state.join_start);
    }
    if (!ret) {
        atomic_set(&enabled, 1);
        if (role == ROLE_LAMP) {
            lamp_display_set(false);
        }
        shell_print(shell, "zb started role=%u", role);
    } else {
        memset(&state, 0, sizeof state);
    }
    k_mutex_unlock(&bench_lock);
    return ret;
}

static int trace(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    shell_print(shell, "zb trace boot=%d worker=%d journal=%d age_ms=%u enabled=%d",
                (int)atomic_get(&boot_stage), (int)atomic_get(&worker_stage),
                (int)atomic_get(&journal_stage), k_uptime_get_32() - (uint32_t)atomic_get(&worker_at),
                (int)atomic_get(&enabled));
    return 0;
}

static int status(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    if (k_mutex_lock(&bench_lock, K_NO_WAIT)) {
        return trace(shell, argc, argv);
    }
    shell_print(shell, "zb role=%u associated=%d keyed=%d confirmed=%d addr=%04x "
                "requests=%u key_sent=%u announce=%u commands=%u on=%d",
                state.role, state.associated, state.keyed, state.confirmed, state.address,
                state.requests, state.key_sent, state.announce_sent, state.commands, state.on);
    shell_print(shell, "zb security mic_error=%u replay=%u queue_drop=%u rx_counter=%u "
                "responses=%u last_seq=%u last_status=%u attribute=%d",
                state.mic_errors, state.replay_errors, (unsigned)atomic_get(&queue_drops),
                state.rx_counter, state.response_count, state.last_response_sequence,
                state.last_response_status, state.last_attribute);
    shell_print(shell, "zb rx zdo=%u drop_nwk=%u drop_unsec=%u drop_sec=%u drop_aps=%u",
                state.rx_zdo, state.rx_drop_nwk, state.rx_drop_unsec, state.rx_drop_sec,
                state.rx_drop_aps);
    shell_print(shell, "zb display applied=%d error=%d writes=%u",
                lamp_display_applied(), lamp_display_error(), lamp_display_writes());
    shell_print(shell, "zb session restored=%d storage_error=%d tx=%u limit=%u armed=%d",
                state.restored, storage_error, state.tx_counter, state.tx_limit, state.armed);
    if (home_firmware) {
        shell_print(shell, "zb home scan=%d channel=%u pan=%04x pairing_ready=%d link_update=%u "
                    "auto_join=%u attempts=%u target_fail=%u scan=%d",
                    state.scanning, wpan_get_channel(), state.pan,
                    commissioning_ready && join_button_ready && state.role == ROLE_IDLE,
                    state.link_phase, state.auto_join_due, state.join_attempts,
                    (unsigned)state.target_fails, state.target_fails >= TARGET_FAIL_LIMIT);
        shell_print(shell, "zb discovery sent=%u failed=%u beacons=%u rejected=%u target_channel=%u "
                    "candidate=%04x",
                    scan_sent, scan_failed, scan_beacons, scan_rejected, home_target.channel,
                    scan_candidate_pan);
        shell_print(shell, "zb parent fail=%u lost=%d rejoin=%d attempts=%u exhausted=%d",
                    state.parent.failures, state.parent.lost, state.rejoining,
                    state.parent.attempts, state.parent.exhausted);
    }
    if (state.zdo_reply_size) {
        char hex[2 * ZDO_MAX_REPLY + 1];
        bin2hex(state.zdo_reply, state.zdo_reply_size, hex, sizeof hex);
        shell_print(shell, "zb descriptor cluster=%04x data=%s", state.zdo_cluster, hex);
    }
    k_mutex_unlock(&bench_lock);
    return 0;
}

static int set_home_target(const struct shell *shell, size_t argc, char **argv)
{
    uint32_t channel = 0, pan = 0;
    uint8_t target[HOME_TARGET_SIZE] = {0};
    if (!home_firmware) {
        return -ENOTSUP;
    }
    bool clear = argc == 2 && !strcmp(argv[1], "clear");
    if (!clear && (argc != 4 || app_shell_u32(shell, argv[1], 26, &channel) || channel < 11 ||
        app_shell_u32(shell, argv[2], 0xfffe, &pan) || strlen(argv[3]) != 16 ||
        hex2bin(argv[3], 16, target + 3, sizeof home_target.eui) != sizeof home_target.eui)) {
        return -EINVAL;
    }
    target[0] = channel;
    sys_put_le16(pan, target + 1);
    k_mutex_lock(&bench_lock, K_FOREVER);
    if (state.role != ROLE_IDLE) {
        k_mutex_unlock(&bench_lock);
        return -EBUSY;
    }
    ssize_t n = clear ? nvs_delete(&journal, HOME_TARGET_ID) :
                        nvs_write(&journal, HOME_TARGET_ID, target, sizeof target);
    if (n < 0 || (n != 0 && n != sizeof target)) {
        k_mutex_unlock(&bench_lock);
        return n < 0 ? (int)n : -EIO;
    }
    home_target.channel = target[0];
    home_target.pan = sys_get_le16(target + 1);
    memcpy(home_target.eui, target + 3, sizeof home_target.eui);
    /* A new target is new evidence: restart direct targeting. */
    state.target_fails = 0;
    scan_candidate_pan = 0;
    k_mutex_unlock(&bench_lock);
    shell_print(shell, "zb target channel=%u pan=%04x", (unsigned)channel, (unsigned)pan);
    return 0;
}

static int forget(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    k_mutex_lock(&bench_lock, K_FOREVER);
    int ret = storage_status;
    if (!ret) {
        ret = nvs_delete(&journal, session_id());
    }
    if (!ret) {
        atomic_clear(&enabled);
        k_msgq_purge(&bench_queue);
        if (state.role == ROLE_LAMP) {
            lamp_display_set(false);
        }
        memset(&state, 0, sizeof state);
        memset(&replay_frame, 0, sizeof replay_frame);
        scan_candidate_pan = 0;
        storage_error = 0;
        if (home_firmware && commissioning_ready) {
            /* A forgotten session starts the automatic join again. */
            state.auto_join_due = k_uptime_get_32() + AUTO_JOIN_DELAY_MS;
        }
        shell_print(shell, "zb session forgotten");
    } else {
        shell_error(shell, "zb forget failed: %d", ret);
    }
    k_mutex_unlock(&bench_lock);
    return ret;
}

static int send_control(const struct shell *shell, size_t argc, char **argv)
{
    bool read = !strcmp(argv[1], "read");
    uint32_t operation = 0;
    if ((!read && app_shell_u32(shell, argv[1], 2, &operation)) ||
        (argc == 3 && strcmp(argv[2], "badmic"))) {
        return -EINVAL;
    }
    bool bad_mic = argc == 3;
    k_mutex_lock(&bench_lock, K_FOREVER);
    if (state.role != ROLE_TC || !state.confirmed) {
        k_mutex_unlock(&bench_lock);
        return -ENOTCONN;
    }
    uint8_t seq = ++state.zcl_sequence;
    uint8_t zcl[5] = {read ? 0 : 1, seq, (uint8_t)operation, 0, 0};
    enum mac_csma_result result = secured_aps(CHILD_ADDR, LAMP_HA_PROFILE, LAMP_ZCL_ONOFF_CLUSTER,
                                              LAMP_ENDPOINT, LAMP_ENDPOINT, zcl, read ? 5 : 3, bad_mic,
                                              !read && !bad_mic);
    shell_print(shell, "zb control seq=%u send_result=%d", seq, result);
    k_mutex_unlock(&bench_lock);
    return result == MAC_CSMA_OK ? 0 : -EIO;
}

static int discover(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    uint16_t cluster;
    if (!strcmp(argv[1], "node")) {
        cluster = ZDO_NODE_DESCRIPTOR;
    } else if (!strcmp(argv[1], "active")) {
        cluster = ZDO_ACTIVE_ENDPOINTS;
    } else if (!strcmp(argv[1], "simple") || !strcmp(argv[1], "invalid")) {
        cluster = ZDO_SIMPLE_DESCRIPTOR;
    } else {
        return -EINVAL;
    }
    k_mutex_lock(&bench_lock, K_FOREVER);
    if (state.role != ROLE_TC || !state.confirmed) {
        k_mutex_unlock(&bench_lock);
        return -ENOTCONN;
    }
    state.zdo_cluster = cluster | ZDO_RESPONSE;
    state.zdo_reply_size = 0;
    uint8_t request[4] = {++state.zdo_sequence, 0, 0,
                          !strcmp(argv[1], "invalid") ? 2 : LAMP_ENDPOINT};
    sys_put_le16(state.peer, request + 1);
    enum mac_csma_result result = secured_aps(state.peer, 0, cluster, 0, 0, request,
                                             cluster == ZDO_SIMPLE_DESCRIPTOR ? 4 : 3,
                                             false, false);
    shell_print(shell, "zb discover seq=%u send_result=%d", state.zdo_sequence, result);
    k_mutex_unlock(&bench_lock);
    return result == MAC_CSMA_OK ? 0 : -EIO;
}

static int send_replay(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    k_mutex_lock(&bench_lock, K_FOREVER);
    if (state.role != ROLE_TC || !state.confirmed || !replay_frame.size) {
        k_mutex_unlock(&bench_lock);
        return -ENOENT;
    }
    /* A fresh MAC header carries the same old NWK counter and authenticated data. */
    enum mac_csma_result result = nwk_to_mac(CHILD_ADDR, replay_frame.bytes, replay_frame.size);
    k_mutex_unlock(&bench_lock);
    shell_print(shell, "zb replay send_result=%d", result);
    return result == MAC_CSMA_OK ? 0 : -EIO;
}

SHELL_STATIC_SUBCMD_SET_CREATE(zb_commands,
    SHELL_CMD_ARG(start, NULL, "<tc|lamp> <local EUI wire hex> <peer EUI wire hex> <ephemeral key>", start_bench, 5, 0),
    SHELL_CMD_ARG(arm, NULL, "lamp <local EUI> <peer EUI> <ephemeral key>; join on KEY1", start_bench, 5, 0),
    SHELL_CMD_ARG(forget, NULL, "Forget this device's stored network session", forget, 1, 0),
    SHELL_CMD_ARG(target, NULL, "clear | <channel> <PAN> <coordinator EUI in wire order>", set_home_target, 2, 2),
    SHELL_CMD_ARG(status, NULL, "Private bench protocol state", status, 1, 0),
    SHELL_CMD_ARG(trace, NULL, "Show startup and worker progress without waiting", trace, 1, 0),
    SHELL_CMD_ARG(control, NULL, "<0|1|2|read> [badmic]", send_control, 2, 1),
    SHELL_CMD_ARG(discover, NULL, "<node|active|simple|invalid>", discover, 2, 0),
    SHELL_CMD_ARG(replay, NULL, "Replay the last valid On/Off command over the bench PAN", send_replay, 1, 0),
    SHELL_SUBCMD_SET_END
);
SHELL_CMD_REGISTER(zb, &zb_commands, "Single-lamp secure Zigbee bench", NULL);
