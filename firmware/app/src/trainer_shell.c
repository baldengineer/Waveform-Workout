/* SPDX-License-Identifier: MIT */
#include "preset_store.h"
#include "trainer.h"
#include <string.h>
#include <strings.h>
#include <zephyr/app_version.h>
#include <zephyr/devicetree.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_string_conv.h>
#include <zephyr/version.h>

static int cmd_version(const struct shell *sh, size_t argc, char **argv)
{
	struct lesson saved;
	struct panel_settings panel = PANEL_SETTINGS_DEFAULT;
	int rc = preset_load(&saved, &panel);

	shell_print(sh, "Waveform Workout v" APP_VERSION_STRING);
	shell_print(sh, "Build " WORKOUT_BUILD_SUMMARY);
#if defined(CONFIG_SHELL_BACKEND_RTT)
	shell_print(sh, "Console RTT");
#elif DT_NODE_HAS_COMPAT(DT_CHOSEN(zephyr_shell_uart), zephyr_cdc_acm_uart)
	shell_print(sh, "Console USB");
#else
	shell_print(sh, "Console UART");
#endif
	if (rc && rc != -ENOENT) {
		shell_error(sh, "Board ID unavailable (EEPROM read failed %d)", rc);
	} else {
		shell_print(sh, "Board ID %u", (unsigned int)panel.board_id);
	}
	shell_print(sh, "Zephyr " KERNEL_VERSION_STRING);
	return rc == -ENOENT ? 0 : rc;
}

static void print_led_timeout(const struct shell *sh, const char *prefix, uint8_t seconds)
{
	if (seconds) {
		shell_print(sh, "%sled_timeout %u", prefix, (unsigned int)seconds);
	} else {
		shell_print(sh, "%sled_timeout off", prefix);
	}
}

static int print_settings(const struct shell *sh, const char *field)
{
	struct lesson saved = LESSON_DEFAULT;
	struct panel_settings panel = PANEL_SETTINGS_DEFAULT;
	int rc = preset_load(&saved, &panel);
	if (rc == -ENOENT) {
		if (!field) {
			shell_print(sh, "No valid EEPROM preset. Boot defaults:");
		}
	} else if (rc) {
		shell_error(sh, "EEPROM read failed (%d)", rc);
		return rc;
	}
	if (!field || strcmp(field, "mode") == 0) {
		shell_print(sh, "mode %s", lesson_mode_names[saved.mode]);
	}
	if (!field || strcmp(field, "oled_addr") == 0) {
		shell_print(sh, "oled_addr 0x%02X", (unsigned int)panel.oled_address);
	}
	if (!field || strcmp(field, "led_timeout") == 0) {
		print_led_timeout(sh, "", panel.led_timeout_s);
	}
	if (!field || strcmp(field, "board_id") == 0) {
		shell_print(sh, "board_id %u", (unsigned int)panel.board_id);
	}
	for (int i = 0; i < MODE_COUNT; ++i) {
		if (!field || strcmp(field, lesson_mode_names[i]) == 0) {
			shell_print(sh, "%s %s", lesson_mode_names[i],
				    lesson_value_names[i][saved.value[i]]);
		}
	}
	return 0;
}

static int cmd_show(const struct shell *sh, size_t argc, char **argv)
{
	return print_settings(sh, NULL);
}

static int lookup(const char *name, const char *const names[], int count, bool ignore_case)
{
	for (int i = 0; i < count; ++i) {
		if ((ignore_case ? strcasecmp(name, names[i]) : strcmp(name, names[i])) == 0) {
			return i;
		}
	}
	return -1;
}

static bool decimal_byte(const char *arg, uint8_t *value)
{
	int err = 0;
	unsigned long number = shell_strtoul(arg, 10, &err);
	if (err || *arg < '0' || *arg > '9' || number > UINT8_MAX) {
		return false;
	}
	*value = number;
	return true;
}

static int set_setting(const struct shell *sh, const char *key, const char *arg, bool ignore_case)
{
	if (strcmp(key, "board_id") == 0) {
		uint8_t id;
		if (!decimal_byte(arg, &id)) {
			shell_error(sh, "Use board_id 1-255 (decimal) or 0 for unassigned");
			return -EINVAL;
		}
		int err = trainer_set_board_id(id);
		if (err) {
			shell_error(sh, "Update failed (%d). Use trainer settings show to read EEPROM.", err);
		} else {
			shell_print(sh, "Saved board_id %u", (unsigned int)id);
		}
		return err;
	}
	if (strcmp(key, "led_timeout") == 0) {
		uint8_t seconds = 0;
		if (strcasecmp(arg, "off") != 0 && !decimal_byte(arg, &seconds)) {
			shell_error(sh, "Use led_timeout 1-255 (seconds) or off (0)");
			return -EINVAL;
		}
		int err = trainer_set_led_timeout(seconds);
		if (err) {
			shell_error(sh, "Update failed (%d). Use trainer settings show to read EEPROM.", err);
		} else {
			print_led_timeout(sh, "Saved ", seconds);
		}
		return err;
	}
	if (strcmp(key, "oled_addr") == 0) {
		int err = 0;
		unsigned long address = shell_strtoul(arg, 0, &err);
		if (err || address > UINT8_MAX || !oled_address_valid(address)) {
			shell_error(sh, "Use 7-bit SSD1306 address 0x3C or 0x3D");
			return -EINVAL;
		}
		err = trainer_set_oled_address(address);
		if (err) {
			shell_error(sh, "Update failed (%d). Use trainer settings show to read EEPROM.", err);
		} else {
			shell_print(sh, "Saved oled_addr 0x%02X for next boot", (unsigned int)address);
		}
		return err;
	}
	int field = MODE_COUNT;
	int count = MODE_COUNT;
	const char *const *names = lesson_mode_names;
	if (strcmp(key, "mode") != 0) {
		field = lookup(key, lesson_mode_names, MODE_COUNT, false);
		if (field < 0) {
			shell_error(sh, "Use mode, shape, amp, freq, dc, xy, trig, "
				    "oled_addr, led_timeout or board_id");
			return -EINVAL;
		}
		names = lesson_value_names[field];
		count = lesson_value_count(field);
	}
	int value = lookup(arg, names, count, ignore_case);
	if (value < 0) {
		shell_error(sh, "Valid values for %s:", key);
		for (int i = 0; i < count; ++i) {
			shell_print(sh, "  %s", names[i]);
		}
		return -EINVAL;
	}
	int rc = trainer_set(field, value);
	if (rc) {
		shell_error(sh, "Update failed (%d). Use trainer settings show to read EEPROM.", rc);
	} else {
		shell_print(sh, "Saved %s %s", key, names[value]);
	}
	return rc;
}

static int cmd_set(const struct shell *sh, size_t argc, char **argv)
{
	return set_setting(sh, argv[1], argv[2], false);
}

static int cmd_field(const struct shell *sh, size_t argc, char **argv)
{
	if (argc == 1) {
		return print_settings(sh, argv[0]);
	}
	return set_setting(sh, argv[0], argv[1], true);
}

static int cmd_rainbow(const struct shell *sh, size_t argc, char **argv)
{
	enum rainbow_action action = RAINBOW_STATUS;
	if (argc == 2) {
		if (strcasecmp(argv[1], "on") == 0) {
			action = RAINBOW_ON;
		} else if (strcasecmp(argv[1], "off") == 0) {
			action = RAINBOW_OFF;
		} else if (strcasecmp(argv[1], "toggle") == 0) {
			action = RAINBOW_TOGGLE;
		} else {
			shell_error(sh, "Use rainbow [on|off|toggle]");
			return -EINVAL;
		}
	}
	int state = trainer_rainbow(action);
	if (state < 0) {
		shell_error(sh, "Rainbow command failed (%d)", state);
		return state;
	}
	shell_print(sh, "rainbow %s", state ? "on" : "off");
	return 0;
}

SHELL_CMD_ARG_REGISTER(version, NULL, "Show firmware build, console, board ID and Zephyr version.",
		       cmd_version, 1, 0);
SHELL_CMD_ARG_REGISTER(show, NULL, "Read all saved settings.", cmd_show, 1, 0);
SHELL_CMD_ARG_REGISTER(mode, NULL, "Active row [shape|amp|freq|dc|xy|trig]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(shape, NULL, "Waveform [sine|square|triangle]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(amp, NULL, "Amplitude [200mVpp|500mVpp|1Vpp]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(freq, NULL, "Frequency [100Hz|1kHz|10kHz]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(dc, NULL, "DC level [250mV|500mV|1V]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(xy, NULL, "XY phase [0deg|90deg|180deg|drift]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(trig, NULL, "Trigger [rare-pulse|pulse-width|missing]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(oled_addr, NULL, "OLED on next boot [0x3C|0x3D]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(led_timeout, NULL,
		       "MODE/VALUE LED sleep [1-255 seconds|off or 0 for always on]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(rainbow, NULL, "Cycle the panel LEDs [on|off|toggle]", cmd_rainbow, 1, 1);
SHELL_CMD_ARG_REGISTER(board_id, NULL, "Board ID [1-255 decimal|0 for unassigned]", cmd_field, 1, 1);

SHELL_STATIC_SUBCMD_SET_CREATE(settings_commands,
	SHELL_CMD_ARG(show, NULL, "Read the saved EEPROM preset.", cmd_show, 1, 0),
	SHELL_CMD_ARG(set, NULL, "Apply and save: set <field> <value>", cmd_set, 3, 0),
	SHELL_SUBCMD_SET_END);
SHELL_STATIC_SUBCMD_SET_CREATE(trainer_commands,
	SHELL_CMD(settings, &settings_commands, "Persistent trainer settings.", NULL),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(trainer, &trainer_commands, "Waveform Workout controls.", NULL);
