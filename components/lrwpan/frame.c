/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "lrwpan.h"

unsigned wpan_mhz(unsigned channel)
{
    return channel >= 11 && channel <= 26 ? 2405 + 5 * (channel - 11) : 0;
}

unsigned wpan_air_us(unsigned n)
{
    return n >= WPAN_FCS && n <= WPAN_MAX_PSDU ? (WPAN_PHY_HEADER + n) * WPAN_OCTET_US : 0;
}

uint16_t wpan_fcs(const uint8_t *bytes, size_t count)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < count; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0x8408u : 0u);
        }
    }
    return crc;
}

bool wpan_valid_fcs(const wpan_psdu_t *frame)
{
    if (!frame || frame->len <= WPAN_FCS || frame->len > WPAN_MAX_PSDU) return false;
    size_t n = frame->len - WPAN_FCS;
    uint16_t crc = wpan_fcs(frame->bytes, n);
    return frame->bytes[n] == (uint8_t)crc && frame->bytes[n + 1] == (crc >> 8);
}

bool wpan_selftest(void)
{
    wpan_psdu_t ack = {.bytes = {0x02, 0x00, 0x2a, 0xe0, 0x3b}, .len = 5};
    if (!wpan_valid_fcs(&ack)) return false;
    ack.bytes[2] ^= 1;
    return !wpan_valid_fcs(&ack) && wpan_mhz(15) == 2425 &&
           wpan_air_us(5) == 352 && wpan_air_us(127) == 4256 &&
           wpan_fcs((const uint8_t *)"123456789", 9) == 0x2189;
}
