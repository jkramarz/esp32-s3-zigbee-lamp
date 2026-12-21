/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef STICKS3_LAMP_DISPLAY_H
#define STICKS3_LAMP_DISPLAY_H
#include <stdbool.h>
enum lamp_display_phase {
    LAMP_DISPLAY_OFF,
    LAMP_DISPLAY_SOLID,
    LAMP_DISPLAY_SCAN,
    LAMP_DISPLAY_JOIN,
    LAMP_DISPLAY_SUCCESS
};
void lamp_display_set(bool on);
void lamp_display_pattern(enum lamp_display_phase phase);
int lamp_display_applied(void);
int lamp_display_error(void);
unsigned lamp_display_writes(void);
#endif
