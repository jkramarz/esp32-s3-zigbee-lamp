/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_S2_ADAPTER_H
#define STICKS3_S2_ADAPTER_H

#include <stddef.h>
#include <stdint.h>
#include "mac_csma.h"

void s2_receive(const uint8_t *bytes, size_t size, uint16_t pan, uint16_t short_address);
void s2_cca_threshold_dbfs(int dbfs);
int s2_cca_get_threshold_dbfs(void);
int s2_cca_last_dbfs(void);
enum mac_csma_result s2_transmit(const uint8_t *bytes, size_t size, bool ack);

#endif
