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

static void print_tuning(const struct shell *sh, const struct lesson *live, enum mode field)
{
	if (field == FREQ) {
		if (!live->freq.requested) {
			shell_print(sh, "freq %s", lesson_value_names[FREQ][live->value[FREQ]]);
			return;
		}
		unsigned int mhz = lesson_nominal_millihz(&live->freq);
		shell_print(sh, "freq_hz %u (nominal %u.%03u Hz, temporary)",
			    (unsigned int)live->freq.requested, mhz / 1000, mhz % 1000);
	} else {
		const struct tuning *drift = lesson_drift(live);
		unsigned int beat = lesson_beat_millihz(drift);
		unsigned int requested = drift->requested;
		shell_print(sh, "drift %u.%03u Hz (nominal %u.%03u Hz, %s)",
			    requested / 1000, requested % 1000, beat / 1000, beat % 1000,
			    live->drift.requested ? "temporary" : "preset");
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
	if (!field) {
		struct lesson live;
		rc = trainer_get_lesson(&live);
		if (rc) {
			shell_error(sh, "Live settings unavailable (%d)", rc);
			return rc;
		}
		if (live.freq.requested) {
			print_tuning(sh, &live, FREQ);
		}
		if (live.drift.requested) {
			print_tuning(sh, &live, XY);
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
	/* Existing scripts and EEPROM records use the first drift position. */
	if (field == XY && (ignore_case ? strcasecmp(arg, "drift") : strcmp(arg, "drift")) == 0) {
		arg = names[XY_DRIFT];
	}
	int value = lookup(arg, names, count, ignore_case);
	if (value < 0) {
		shell_error(sh, "Valid values for %s:", key);
		if (field == FREQ && ignore_case) {
			shell_print(sh, "  1-%u (temporary Hz) or preset", (unsigned int)FREQ_MAX_HZ);
		}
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

/* Parse Hz without floating point. Drift accepts up to three decimal places. */
static unsigned int parse_frequency(const char *arg, enum mode field)
{
	unsigned int whole = 0;
	while (*arg >= '0' && *arg <= '9') {
		whole = whole * 10 + (*arg++ - '0');
		if (whole > FREQ_MAX_HZ) {
			return 0;
		}
	}
	if (field == FREQ) {
		return *arg ? 0 : whole;
	}
	unsigned int beat = whole * 1000;
	if (*arg == '.' && arg[1]) {
		++arg;
		for (unsigned int place = 100; place && *arg >= '0' && *arg <= '9'; place /= 10) {
			beat += (*arg++ - '0') * place;
		}
	}
	return !*arg && beat >= DRIFT_MIN_MILLIHZ && beat <= DRIFT_MAX_MILLIHZ ? beat : 0;
}

static int cmd_tune(const struct shell *sh, size_t argc, char **argv)
{
	enum mode field = strcmp(argv[0], "freq") == 0 ? FREQ : XY;
	struct lesson live;
	int rc;
	if (argc == 1) {
		rc = trainer_get_lesson(&live);
	} else {
		unsigned int requested = 0;
		if (strcasecmp(argv[1], "preset") != 0) {
			requested = parse_frequency(argv[1], field);
			if (!requested && field == FREQ) {
				/* Named presets keep their original EEPROM semantics. */
				return set_setting(sh, "freq", argv[1], true);
			}
			if (!requested) {
				shell_error(sh, "Use drift 0.05-20 Hz (up to 3 decimals) or drift preset");
				return -EINVAL;
			}
		}
		rc = trainer_tune(field, requested, &live);
	}
	if (rc) {
		shell_error(sh, "Tuning failed (%d)", rc);
	} else {
		print_tuning(sh, &live, field);
	}
	return rc;
}

static int cmd_heartbeat(const struct shell *sh, size_t argc, char **argv)
{
	enum heartbeat_mode mode = HEARTBEAT_QUERY;
	if (argc == 2) {
		if (strcasecmp(argv[1], "on") == 0) {
			mode = HEARTBEAT_ON;
		} else if (strcasecmp(argv[1], "off") == 0) {
			mode = HEARTBEAT_OFF;
		} else {
			shell_error(sh, "Use heartbeat [on|off]");
			return -EINVAL;
		}
	}
	int state = trainer_heartbeat(mode);
	if (state < 0) {
		shell_error(sh, "Heartbeat command failed (%d)", state);
		return state;
	}
	if (state == HEARTBEAT_FAULT) {
		shell_print(sh, "heartbeat off (D12 held on by fault)");
	} else {
		shell_print(sh, "heartbeat %s", state == HEARTBEAT_ON ? "on" : "off");
	}
	return 0;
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
SHELL_CMD_ARG_REGISTER(show, NULL, "Read saved settings and temporary tuning.", cmd_show, 1, 0);
SHELL_CMD_ARG_REGISTER(mode, NULL, "Active row [shape|amp|freq|dc|xy|trig]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(shape, NULL, "Waveform [sine|square|triangle]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(amp, NULL, "Amplitude [200mVpp|500mVpp|1Vpp]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(freq, NULL, "Temporary Hz [1-250000|preset] or save [100Hz|1kHz|10kHz]",
		       cmd_tune, 1, 1);
SHELL_CMD_ARG_REGISTER(drift, NULL, "Temporary XY beat in Hz [0.05-20|preset]", cmd_tune, 1, 1);
SHELL_CMD_ARG_REGISTER(dc, NULL, "DC level [250mV|500mV|1V]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(xy, NULL, "XY [0deg|90deg|180deg|drift0.1|drift0.3|drift0.5]",
		       cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(trig, NULL, "Trigger [rare-pulse|pulse-width|missing]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(oled_addr, NULL, "OLED on next boot [0x3C|0x3D]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(led_timeout, NULL,
		       "MODE/VALUE LED sleep [1-255 seconds|off or 0 for always on]", cmd_field, 1, 1);
SHELL_CMD_ARG_REGISTER(heartbeat, NULL, "D12 keep-alive blink until reset [on|off]", cmd_heartbeat, 1, 1);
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
