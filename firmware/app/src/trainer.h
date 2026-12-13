/* SPDX-License-Identifier: MIT */
#ifndef WORKOUT_TRAINER_H
#define WORKOUT_TRAINER_H

#include "lesson.h"

/* MODE_COUNT selects the active editor, otherwise field selects its preset. */
int trainer_set(enum mode field, uint8_t value);
int trainer_tune(enum mode field, uint32_t requested, struct lesson *snapshot);
int trainer_get_lesson(struct lesson *lesson);
int trainer_set_oled_address(uint8_t address);
int trainer_set_led_timeout(uint8_t seconds);
int trainer_set_board_id(uint8_t id);

enum heartbeat_mode { HEARTBEAT_OFF, HEARTBEAT_ON, HEARTBEAT_QUERY, HEARTBEAT_FAULT };
/* A latched fault overrides both on and off until reset. */
int trainer_heartbeat(enum heartbeat_mode mode);

enum rainbow_action { RAINBOW_STATUS, RAINBOW_ON, RAINBOW_OFF, RAINBOW_TOGGLE };
/* Returns the current state (0 or 1) or a negative error. */
int trainer_rainbow(enum rainbow_action action);

#endif
