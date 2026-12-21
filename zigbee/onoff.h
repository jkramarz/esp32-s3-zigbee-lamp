/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_ZCL_ONOFF_H
#define STICKS3_ZCL_ONOFF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { LAMP_ZCL_ONOFF_CLUSTER = 0x0006 };

/* Processes a client-to-server On/Off ZCL payload already authenticated and
 * address-filtered by Zigbee. Returns the response length, zero for silence.
 * OnOff state changes only for complete supported commands. */
size_t lamp_onoff_command(bool *on, const uint8_t *request, size_t request_size,
                          uint8_t *response, size_t capacity);

#endif
