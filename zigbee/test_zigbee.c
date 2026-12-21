/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "association.h"
#include "onoff.h"
#include "parent_watch.h"
#include "zdo_lamp.h"
#include "zcl_basic.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check_association(void)
{
    const uint64_t lamp = UINT64_C(0x1020304050607080);
    const uint64_t parent = UINT64_C(0x8877665544332211);
    struct association join;
    uint8_t bytes[125];
    struct mac_frame frame;
    association_start(&join, lamp, 0x5d71, 0, parent, UINT32_MAX - 10);
    assert(join.state == ASSOC_WAITING);
    size_t size = association_request(&join, 9, bytes, sizeof bytes);
    const uint8_t expected[] = {0x23, 0xc8, 9, 0x71, 0x5d, 0, 0, 0xff, 0xff,
                                0x80, 0x70, 0x60, 0x50, 0x40, 0x30, 0x20, 0x10,
                                1, 0x8c};
    assert(size == sizeof expected && memcmp(bytes, expected, size) == 0);

    size = association_poll(&join, 10, bytes, sizeof bytes);
    assert(size == 16 && mac_parse_rx(bytes, size, &frame) == MAC_RX_OK);
    assert(frame.type == MAC_COMMAND && frame.source.pan == 0x5d71 &&
           frame.ack_requested && frame.payload_size == 1 && frame.payload[0] == 4);

    const uint8_t reply[] = {2, 0x34, 0x12, 0};
    frame = (struct mac_frame){
        .type = MAC_COMMAND, .source = {MAC_EXTENDED_ADDRESS, 0x5d71, parent + 1},
        .destination = {MAC_EXTENDED_ADDRESS, 0x5d71, lamp},
        .payload = reply, .payload_size = sizeof reply,
    };
    assert(!association_response(&join, &frame));
    assert(join.state == ASSOC_WAITING);
    frame.source.value = parent;
    assert(association_response(&join, &frame) && join.state == ASSOC_MAC_JOINED);
    assert(join.assigned_short == 0x1234 && !association_response(&join, &frame));

    association_start(&join, lamp, 0x5d71, 0, parent, UINT32_MAX - 10);
    association_check_timeout(&join, 8, 20);
    assert(join.state == ASSOC_WAITING);
    association_check_timeout(&join, 9, 20);
    assert(join.state == ASSOC_EXPIRED && !association_response(&join, &frame));

    association_start(&join, lamp, 0x5d71, 0, parent, 0);
    const uint8_t refusal[] = {2, 0xff, 0xff, 2};
    frame.payload = refusal;
    assert(association_response(&join, &frame));
    assert(join.state == ASSOC_REFUSED && join.assigned_short == 0xfffe);
}

static void check_onoff(void)
{
    bool on = false;
    uint8_t response[16];
    const uint8_t turn_on[] = {1, 0x33, 1};
    const uint8_t success[] = {0x18, 0x33, 0x0b, 1, 0};
    assert(lamp_onoff_command(&on, turn_on, sizeof turn_on, response, sizeof response) ==
           sizeof success && on && memcmp(response, success, sizeof success) == 0);
    const uint8_t read[] = {0x10, 0x34, 0, 0, 0, 1, 0};
    const uint8_t attr[] = {0x18, 0x34, 1, 0, 0, 0, 0x10, 1, 1, 0, 0x86};
    assert(lamp_onoff_command(&on, read, sizeof read, response, sizeof response) ==
           sizeof attr && memcmp(response, attr, sizeof attr) == 0);
    assert(!lamp_onoff_command(&on, read, sizeof read, response, sizeof attr - 1));
    const uint8_t toggle[] = {0x11, 0x35, 2};
    assert(!lamp_onoff_command(&on, toggle, sizeof toggle, response, sizeof response) && !on);
    const uint8_t malformed[] = {1, 0x36, 1, 0xff};
    assert(lamp_onoff_command(&on, malformed, sizeof malformed, response, sizeof response) ==
           5 && response[4] == 0x80 && !on);
    const uint8_t off[] = {1, 0x37, 0};
    on = true;
    assert(lamp_onoff_command(&on, off, sizeof off, response, sizeof response) == 5 && !on);
}

static void check_discovery(void)
{
    uint8_t reply[ZDO_MAX_REPLY];
    const uint8_t request[] = {7, 0x34, 0x12, LAMP_ENDPOINT};
    const uint8_t active[] = {7, 0, 0x34, 0x12, 1, LAMP_ENDPOINT};
    const uint8_t simple[] = {7, 0, 0x34, 0x12, 10, 1, 4, 1, 0, 1, 0, 1, 6, 0, 0};
    const uint8_t wrong_endpoint[] = {7, 0x34, 0x12, 2};
    const uint8_t invalid[] = {7, 0x82, 0x34, 0x12, 0};

    assert(!lamp_zdo_reply(0x1234, ZDO_ACTIVE_ENDPOINTS, request, 2, reply));
    assert(!lamp_zdo_reply(0x1034, ZDO_ACTIVE_ENDPOINTS, request, 3, reply));
    assert(lamp_zdo_reply(0x1234, ZDO_ACTIVE_ENDPOINTS, request, 3, reply) ==
           sizeof active && memcmp(reply, active, sizeof active) == 0);
    assert(lamp_zdo_reply(0x1234, ZDO_SIMPLE_DESCRIPTOR, request, sizeof request, reply) ==
           sizeof simple && memcmp(reply, simple, sizeof simple) == 0);
    assert(lamp_zdo_reply(0x1234, ZDO_SIMPLE_DESCRIPTOR, wrong_endpoint,
                          sizeof wrong_endpoint, reply) ==
           sizeof invalid && memcmp(reply, invalid, sizeof invalid) == 0);
}

static void check_basic(void)
{
    const uint8_t request[] = {0, 0x42, 0, 4, 0, 5, 0, 7, 0, 1, 0xff};
    uint8_t reply[64];
    const uint8_t expected[] = {
        0x18, 0x42, 1, 4, 0, 0, 0x42, 7, 'S', 't', 'i', 'c', 'k', 'S', '3',
        5, 0, 0, 0x42, 10, 'O', 'n', 'O', 'f', 'f', ' ', 'L', 'a', 'm', 'p',
        7, 0, 0, 0x30, 1, 1, 0xff, 0x86,
    };
    assert(lamp_basic_read(request, sizeof request, reply, sizeof reply) == sizeof expected);
    assert(memcmp(reply, expected, sizeof expected) == 0);
    assert(!lamp_basic_read(request, sizeof request, reply, sizeof expected - 1));
    assert(!lamp_basic_read(request, sizeof request - 1, reply, sizeof reply));
}

static void check_parent_watch(void)
{
    struct parent_watch watch = {0};
    /* One or two missing ACKs keep the parent declared reachable. */
    parent_watch_poll(&watch, false, 1000);
    parent_watch_poll(&watch, false, 2000);
    assert(!watch.lost && !parent_watch_due(&watch, 2000));
    parent_watch_poll(&watch, true, 3000);
    assert(watch.failures == 0 && !watch.lost);
    parent_watch_poll(&watch, false, 4000);
    parent_watch_poll(&watch, false, 5000);
    parent_watch_poll(&watch, false, 6000);
    assert(watch.lost && watch.failures == PARENT_WATCH_FAIL_LIMIT);
    /* The first attempt starts immediately after the loss declaration. */
    assert(parent_watch_due(&watch, 6000));
    parent_watch_begin(&watch, 6000);
    assert(watch.attempts == 1 && watch.attempting && !parent_watch_due(&watch, 6000));
    /* A successful poll or an authenticated frame clears the loss. */
    assert(!parent_watch_expired(&watch, 6000 + PARENT_WATCH_ATTEMPT_MS - 1));
    parent_watch_poll(&watch, true, 6000 + PARENT_WATCH_ATTEMPT_MS - 1);
    assert(!watch.lost && !watch.attempting && !watch.exhausted);
    assert(!parent_watch_due(&watch, 6000 + PARENT_WATCH_ATTEMPT_MS - 1));

    /* A failed attempt expires only once, then waits for the retry interval. */
    parent_watch_poll(&watch, false, 20000);
    parent_watch_poll(&watch, false, 21000);
    parent_watch_poll(&watch, false, 22000);
    assert(watch.lost && watch.since == (uint32_t)(22000 - PARENT_WATCH_RETRY_MS));
    assert(parent_watch_due(&watch, 22000));
    parent_watch_begin(&watch, 22000);
    assert(!parent_watch_expired(&watch, 22000 + PARENT_WATCH_ATTEMPT_MS - 1));
    assert(parent_watch_expired(&watch, 22000 + PARENT_WATCH_ATTEMPT_MS));
    assert(!parent_watch_expired(&watch, 22000 + PARENT_WATCH_ATTEMPT_MS));
    assert(!parent_watch_due(&watch, 22000 + PARENT_WATCH_ATTEMPT_MS +
                                   PARENT_WATCH_RETRY_MS - 1));
    assert(parent_watch_due(&watch, 22000 + PARENT_WATCH_ATTEMPT_MS + PARENT_WATCH_RETRY_MS));

    /* The attempt budget bounds the retries until the lamp is rebooted. */
    struct parent_watch budget = {0};
    for (unsigned i = 0; i < PARENT_WATCH_FAIL_LIMIT; ++i) {
        parent_watch_poll(&budget, false, 1000 + i * 1000);
    }
    uint32_t due = 1000 + (PARENT_WATCH_FAIL_LIMIT - 1) * 1000;
    for (unsigned i = 1; i <= PARENT_WATCH_LIMIT; ++i) {
        if (i > 1) {
            due += PARENT_WATCH_ATTEMPT_MS + PARENT_WATCH_RETRY_MS;
            assert(!parent_watch_due(&budget, due - 1));
        }
        assert(parent_watch_due(&budget, due));
        parent_watch_begin(&budget, due);
        assert(budget.attempts == i);
        assert(parent_watch_expired(&budget, due + PARENT_WATCH_ATTEMPT_MS));
    }
    assert(budget.exhausted && !parent_watch_due(&budget, UINT32_MAX));
    /* A late recovery clears the loss, and the exhausted budget keeps the
     * retries suppressed even if the parent disappears again. */
    parent_watch_alive(&budget, UINT32_MAX - 10);
    assert(!budget.lost && !budget.attempting && budget.exhausted);
    assert(!parent_watch_due(&budget, UINT32_MAX - 10));
    for (unsigned i = 0; i < PARENT_WATCH_FAIL_LIMIT; ++i) {
        parent_watch_poll(&budget, false, i * 1000);
    }
    assert(budget.lost && !parent_watch_due(&budget, 2000));
    /* On a non-exhausted watch a loss near the time wrap still retries. */
    parent_watch_poll(&watch, true, UINT32_MAX - 10);
    parent_watch_poll(&watch, false, UINT32_MAX - 5);
    parent_watch_poll(&watch, false, 4); /* wraps past UINT32_MAX */
    parent_watch_poll(&watch, false, 9);
    assert(watch.lost && parent_watch_due(&watch, 9));
}

int main(void)
{
    check_association();
    check_onoff();
    check_discovery();
    check_basic();
    check_parent_watch();
    puts("Association, On/Off, ZDO discovery, ZCL Basic and parent-watch vectors passed");
}
