/* SPDX-License-Identifier: MIT */
#ifndef WORKOUT_PRESET_STORE_H
#define WORKOUT_PRESET_STORE_H

#include "lesson.h"

enum { OLED_ADDRESS_LOW = 0x3c, OLED_ADDRESS_DEFAULT = 0x3d, LED_TIMEOUT_DEFAULT_S = 2 };

struct panel_settings {
	uint8_t oled_address;
	uint8_t led_timeout_s; /* Zero keeps the mode and value LEDs on. */
	uint8_t board_id; /* Zero means unassigned. */
};

#define PANEL_SETTINGS_DEFAULT \
	{ .oled_address = OLED_ADDRESS_DEFAULT, .led_timeout_s = LED_TIMEOUT_DEFAULT_S, .board_id = 0 }

static inline bool oled_address_valid(uint8_t address)
{
	return address == OLED_ADDRESS_LOW || address == OLED_ADDRESS_DEFAULT;
}

/* The trainer loop is the sole writer. Readers take one EEPROM snapshot.
 * A failed read leaves the destination unchanged. -ENOENT means no valid preset.
 */
int preset_load(struct lesson *lesson, struct panel_settings *panel);
int preset_save(const struct lesson *lesson, const struct panel_settings *panel);

#endif
