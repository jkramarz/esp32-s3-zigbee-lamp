/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "zdo_lamp.h"
#include "onoff.h"
#include "zcl_basic.h"

#include <string.h>

size_t lamp_zdo_reply(uint16_t address, uint16_t cluster, const uint8_t *request,
                      size_t size, uint8_t reply[static ZDO_MAX_REPLY])
{
    enum { SUCCESS = 0, INVALID_EP = 0x82 };
    if (size != (cluster == ZDO_SIMPLE_DESCRIPTOR ? 4u : 3u) ||
        request[1] != (uint8_t)address || request[2] != (uint8_t)(address >> 8)) {
        return 0;
    }

    reply[0] = request[0];
    reply[1] = SUCCESS;
    reply[2] = request[1];
    reply[3] = request[2];
    switch (cluster) {
    case ZDO_NODE_DESCRIPTOR: {
        static const uint8_t descriptor[] = {
            2, 0x40, LAMP_MAC_CAPABILITIES, /* End device, 2.4 GHz, mains/RX idle */
            0, 0, 82, 82, 0, 0, 0x2c, 82, 0, 0, /* Revision 22, no server roles */
        };
        memcpy(reply + 4, descriptor, sizeof descriptor);
        return 4 + sizeof descriptor;
    }
    case ZDO_ACTIVE_ENDPOINTS:
        reply[4] = 1;
        reply[5] = LAMP_ENDPOINT;
        return 6;
    case ZDO_SIMPLE_DESCRIPTOR: {
        static const uint8_t descriptor[] = {
            LAMP_ENDPOINT, LAMP_HA_PROFILE & 0xff, LAMP_HA_PROFILE >> 8,
            LAMP_ONOFF_LIGHT & 0xff, LAMP_ONOFF_LIGHT >> 8,
#ifdef STICKS3_HOME_LAMP
            0, 2, LAMP_ZCL_BASIC_CLUSTER, 0, LAMP_ZCL_ONOFF_CLUSTER, 0, 0,
#else
            0, 1, LAMP_ZCL_ONOFF_CLUSTER, 0, 0,
#endif
        };
        if (request[3] != LAMP_ENDPOINT) {
            reply[1] = INVALID_EP;
            reply[4] = 0;
            return 5;
        }
        reply[4] = sizeof descriptor;
        memcpy(reply + 5, descriptor, sizeof descriptor);
        return 5 + sizeof descriptor;
    }
    default:
        return 0;
    }
}
