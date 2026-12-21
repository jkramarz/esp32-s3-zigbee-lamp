/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "parent_watch.h"

void parent_watch_poll(struct parent_watch *watch, bool acked, uint32_t now)
{
    if (acked) {
        parent_watch_alive(watch, now);
        return;
    }
    if (watch->lost) {
        return;
    }
    if (++watch->failures >= PARENT_WATCH_FAIL_LIMIT) {
        /* Count the loss as already overdue so the first attempt starts at
         * once, and later retries keep the same interval arithmetic. */
        watch->lost = true;
        watch->since = now - PARENT_WATCH_RETRY_MS;
    }
}

void parent_watch_alive(struct parent_watch *watch, uint32_t now)
{
    (void)now;
    watch->failures = 0;
    watch->lost = false;
    watch->attempting = false;
}

bool parent_watch_due(struct parent_watch *watch, uint32_t now)
{
    return watch->lost && !watch->attempting && !watch->exhausted &&
           (int32_t)(now - watch->since) >= PARENT_WATCH_RETRY_MS;
}

void parent_watch_begin(struct parent_watch *watch, uint32_t now)
{
    watch->attempting = true;
    watch->since = now;
    ++watch->attempts;
}

bool parent_watch_expired(struct parent_watch *watch, uint32_t now)
{
    if (!watch->attempting || (int32_t)(now - watch->since) < PARENT_WATCH_ATTEMPT_MS) {
        return false;
    }
    watch->attempting = false;
    watch->since = now;
    if (watch->attempts >= PARENT_WATCH_LIMIT) {
        watch->exhausted = true;
    }
    return true;
}