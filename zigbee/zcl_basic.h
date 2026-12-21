/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_ZCL_BASIC_H
#define STICKS3_ZCL_BASIC_H

#include <stddef.h>
#include <stdint.h>

enum { LAMP_ZCL_BASIC_CLUSTER = 0 };

size_t lamp_basic_read(const uint8_t *request, size_t size, uint8_t *reply, size_t capacity);

#endif
