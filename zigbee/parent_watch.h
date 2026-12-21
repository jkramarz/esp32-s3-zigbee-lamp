/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_PARENT_WATCH_H
#define STICKS3_PARENT_WATCH_H

#include <stdbool.h>
#include <stdint.h>

/* Loss detection and bounded rejoin scheduling for a joined, keyed lamp.
 * The caller drives it with the MAC result of each periodic data request
 * poll, any frame authenticated from the parent, and a periodic tick. */
enum {
    /* Consecutive unacknowledged polls that declare the parent lost. */
    PARENT_WATCH_FAIL_LIMIT = 3,
    /* Duration of one rejoin attempt window. */
    PARENT_WATCH_ATTEMPT_MS = 15000,
    /* Wait between the loss declaration, expired attempts and retries. */
    PARENT_WATCH_RETRY_MS = 45000,
    /* Rejoin attempts before the watch gives up until the next reboot. */
    PARENT_WATCH_LIMIT = 5,
};

struct parent_watch {
    uint8_t failures;   /* consecutive unacknowledged polls */
    uint8_t attempts;   /* started rejoin attempts, including any running one */
    uint32_t since;     /* loss declaration or attempt/ retry window start */
    bool lost;          /* parent considered unreachable */
    bool attempting;    /* a rejoin attempt window is open */
    bool exhausted;     /* the attempt budget is used up */
};

/* Record the MAC result of one data request poll to the parent. A missing
 * ACK counts as a failure; three in a row declare the parent lost. */
void parent_watch_poll(struct parent_watch *watch, bool acked, uint32_t now);
/* Record that the parent is reachable again: a fresh association response
 * or any frame that passed network security checks. */
void parent_watch_alive(struct parent_watch *watch, uint32_t now);
/* True when the watch declares the parent lost and a rejoin attempt should
 * begin now. The caller starts its association exchange and then calls
 * parent_watch_begin(). */
bool parent_watch_due(struct parent_watch *watch, uint32_t now);
/* Open a rejoin attempt window and spend one attempt. */
void parent_watch_begin(struct parent_watch *watch, uint32_t now);
/* True once while the open attempt window expires without the parent
 * becoming reachable; ends the window and gives up when the budget runs out.
 * Call from the periodic tick; the result is only true on the first call
 * after the window elapsed. */
bool parent_watch_expired(struct parent_watch *watch, uint32_t now);

#endif