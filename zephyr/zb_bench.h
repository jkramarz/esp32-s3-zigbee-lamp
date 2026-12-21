/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_ZB_BENCH_H
#define STICKS3_ZB_BENCH_H
#include <stddef.h>
#include <stdint.h>
void zb_bench_receive(const uint8_t *bytes, size_t size);
void zb_bench_boot(void);
#endif
