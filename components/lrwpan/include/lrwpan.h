/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LRWPAN_H
#define LRWPAN_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    WPAN_MAX_PSDU = 127, WPAN_PHY_HEADER = 6, WPAN_FCS = 2,
    WPAN_OCTET_US = 32, WPAN_TURN_US = 192, WPAN_ACK_WAIT_US = 864,
    WPAN_RX_MSPS = 16, WPAN_TX_MSPS = 40, WPAN_DSP_MSPS = 4,
    WPAN_UNIT_SAMPLES = 1024
};

/* PSDU contains the MAC header, payload and both FCS octets. */
typedef struct {
    uint8_t bytes[WPAN_MAX_PSDU];
    uint8_t len;
} wpan_psdu_t;

/* Each block belongs to a continuous RX epoch. first is in 16 MHz input ticks.
 * IQ is signed, normalized to I + jQ at 4 MS/s. No bank pointers cross cores. */
typedef struct {
    uint64_t first;
    uint32_t epoch;
    int16_t iq[WPAN_UNIT_SAMPLES / (WPAN_RX_MSPS / WPAN_DSP_MSPS)][2];
} wpan_block_t;

typedef struct {
    wpan_psdu_t psdu;
    uint32_t epoch;
    uint64_t sfd;  /* start of SFD in input ticks */
    uint64_t end;  /* exclusive end of final FCS symbol, before filter tail */
    uint8_t channel;
    uint8_t lqi;
} wpan_rx_t;

unsigned wpan_mhz(unsigned channel); /* 0 on invalid channel */
unsigned wpan_air_us(unsigned psdu_octets); /* nominal, excludes analog ramp */
uint16_t wpan_fcs(const uint8_t *bytes, size_t count);
bool wpan_valid_fcs(const wpan_psdu_t *frame);
bool wpan_selftest(void);
#endif
