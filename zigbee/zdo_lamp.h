/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_ZDO_LAMP_H
#define STICKS3_ZDO_LAMP_H

#include <stddef.h>
#include <stdint.h>

enum {
    ZDO_NODE_DESCRIPTOR = 0x0002,
    ZDO_SIMPLE_DESCRIPTOR = 0x0004,
    ZDO_ACTIVE_ENDPOINTS = 0x0005,
    ZDO_RESPONSE = 0x8000,
    LAMP_HA_PROFILE = 0x0104,
    LAMP_ENDPOINT = 1,
    LAMP_ONOFF_LIGHT = 0x0100,
    LAMP_MAC_CAPABILITIES = 0x8c,
    ZDO_MAX_REPLY = 17,
};

/* Returns the ZDO response payload length, or zero for an unrelated request. */
size_t lamp_zdo_reply(uint16_t address, uint16_t cluster, const uint8_t *request,
                      size_t size, uint8_t reply[static ZDO_MAX_REPLY]);

#endif
