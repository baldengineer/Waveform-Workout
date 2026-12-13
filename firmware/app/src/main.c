/* SPDX-License-Identifier: MIT */
#include "outputs.h"
#include "oled.h"
#include "preset_store.h"
#include "trainer.h"
#include "usb_console.h"
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device_runtime.h>

#define PIXELS DT_ALIAS(led_strip)
BUILD_ASSERT(DT_PROP(PIXELS, chain_length) == ARRAY_SIZE(lesson_pixels));
static const struct device *const pixels = DEVICE_DT_GET(PIXELS);
static const struct device *const buttons = DEVICE_DT_GET(DT_PATH(buttons));
static const struct gpio_dt_spec diagnostic = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static const struct device *const pixel_spi = DEVICE_DT_GET(DT_BUS(PIXELS));

static enum heartbeat_mode heartbeat_mode;
static bool heartbeat_lit;

static void heartbeat(struct k_timer *timer)
{
	heartbeat_lit = !heartbeat_lit;
	gpio_pin_set_dt(&diagnostic, heartbeat_lit);
	k_timer_start(timer, heartbeat_lit ? K_MSEC(20) : K_MSEC(4980), K_NO_WAIT);
}
K_TIMER_DEFINE(heartbeat_timer, heartbeat, NULL);

/* Only the trainer thread changes the mode. Stop the timer before ending a pulse. */
static int control_heartbeat(enum heartbeat_mode mode)
{
	if (mode == HEARTBEAT_QUERY || mode == heartbeat_mode || heartbeat_mode == HEARTBEAT_FAULT) {
		return heartbeat_mode;
	}
	if (mode == HEARTBEAT_ON) {
		k_timer_start(&heartbeat_timer, K_SECONDS(5), K_NO_WAIT);
	} else {
		k_timer_stop(&heartbeat_timer);
		heartbeat_lit = false;
		gpio_pin_set_dt(&diagnostic, mode == HEARTBEAT_FAULT);
	}
	heartbeat_mode = mode;
	return mode;
}

static void indicate_fault(void)
{
	control_heartbeat(HEARTBEAT_FAULT);
}

struct reply {
	struct k_sem done;
	int rc;
};

enum panel_action {
	MODE_PRESS, MODE_RELEASE, NEXT_VALUE, SET_MODE, SET_VALUE, SET_OLED_ADDRESS,
	SET_LED_TIMEOUT, SET_BOARD_ID, HEARTBEAT, RAINBOW, TUNE, GET_LESSON
};
struct panel_event {
	enum panel_action action;
	uint8_t field;
	uint32_t value;
	int64_t time_ms;
	struct reply *reply;
	struct lesson *snapshot;
};
K_MSGQ_DEFINE(events, sizeof(struct panel_event), 8, 4);
static atomic_t accepting_edits;

static int submit_edit(struct panel_event event)
{
	if (!atomic_get(&accepting_edits)) {
		return -EAGAIN;
	}
	struct reply reply;
	event.reply = &reply;
	k_sem_init(&reply.done, 0, 1);
	event.time_ms = k_uptime_get();
	k_msgq_put(&events, &event, K_FOREVER);
	k_sem_take(&reply.done, K_FOREVER);
	return reply.rc;
}

int trainer_set(enum mode field, uint8_t value)
{
	if ((unsigned int)field > MODE_COUNT ||
	    value >= (field == MODE_COUNT ? MODE_COUNT : lesson_value_count(field))) {
		return -EINVAL;
	}
	return submit_edit((struct panel_event){
		.action = field == MODE_COUNT ? SET_MODE : SET_VALUE, .field = field, .value = value,
	});
}

int trainer_tune(enum mode field, uint32_t requested, struct lesson *snapshot)
{
	return submit_edit((struct panel_event){
		.action = TUNE, .field = field, .value = requested, .snapshot = snapshot,
	});
}

int trainer_get_lesson(struct lesson *lesson)
{
	return submit_edit((struct panel_event){ .action = GET_LESSON, .snapshot = lesson });
}

int trainer_set_oled_address(uint8_t address)
{
	if (!oled_address_valid(address)) {
		return -EINVAL;
	}
	return submit_edit((struct panel_event){ .action = SET_OLED_ADDRESS, .value = address });
}

int trainer_set_led_timeout(uint8_t seconds)
{
	return submit_edit((struct panel_event){ .action = SET_LED_TIMEOUT, .value = seconds });
}

int trainer_set_board_id(uint8_t id)
{
	return submit_edit((struct panel_event){ .action = SET_BOARD_ID, .value = id });
}

int trainer_heartbeat(enum heartbeat_mode mode)
{
	return submit_edit((struct panel_event){ .action = HEARTBEAT, .value = mode });
}

int trainer_rainbow(enum rainbow_action action)
{
	return submit_edit((struct panel_event){ .action = RAINBOW, .value = action });
}

static void on_key(struct input_event *event, void *context)
{
	ARG_UNUSED(context);
	if (event->type != INPUT_EV_KEY) {
		return;
	}
	/* gpio-keys debounces both edges. Only MODE needs the release. */
	struct panel_event key = { .time_ms = k_uptime_get() };
	if (event->code == INPUT_KEY_0) {
		key.action = event->value ? MODE_PRESS : MODE_RELEASE;
	} else if (event->code == INPUT_KEY_1 && event->value == 1) {
		key.action = NEXT_VALUE;
	} else {
		return;
	}
	k_msgq_put(&events, &key, K_NO_WAIT);
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_PATH(buttons)), on_key, NULL);

static int send_frame(struct led_rgb *frame)
{
	int rc = pm_device_runtime_get(pixel_spi);
	if (rc) {
		return rc;
	}
	rc = led_strip_update_rgb(pixels, frame, ARRAY_SIZE(lesson_pixels));
	int power_rc = pm_device_runtime_put(pixel_spi);
	return rc ? rc : power_rc;
}

static int display(const struct lesson *lesson)
{
	struct led_rgb frame[ARRAY_SIZE(lesson_pixels)] = {0};
	if (lesson) {
		frame[lesson_mode_pixel(lesson)].g = 4;
		struct led_rgb *value = &frame[lesson_value_pixel(lesson)];
		if (lesson_blue_value(lesson)) {
			value->b = 4;
		} else {
			value->g = 4;
		}
	}
	return send_frame(frame);
}

#define RAINBOW_LEVEL 12
#define RAINBOW_STEPS (6 * RAINBOW_LEVEL)
#define RAINBOW_FRAME_MS 60

/* One channel of a saturated hue wheel. Offset the others by a third of a turn. */
static uint8_t rainbow_channel(unsigned int hue)
{
	hue %= RAINBOW_STEPS;
	if (hue < RAINBOW_LEVEL) {
		return hue;
	}
	if (hue < 3 * RAINBOW_LEVEL) {
		return RAINBOW_LEVEL;
	}
	return hue < 4 * RAINBOW_LEVEL ? 4 * RAINBOW_LEVEL - hue : 0;
}

static int display_rainbow(unsigned int phase)
{
	struct led_rgb frame[ARRAY_SIZE(lesson_pixels)];
	for (size_t i = 0; i < ARRAY_SIZE(frame); ++i) {
		unsigned int hue = phase + i * RAINBOW_STEPS / ARRAY_SIZE(frame);
		frame[lesson_pixels[i]] = (struct led_rgb){
			.r = rainbow_channel(hue + RAINBOW_STEPS / 3),
			.g = rainbow_channel(hue),
			.b = rainbow_channel(hue + 2 * RAINBOW_STEPS / 3),
		};
	}
	return send_frame(frame);
}

/* Zero means inactive. Always-on LEDs have no scheduled wakeup. */
#define LED_ALWAYS_ON INT64_MAX
#define OLED_TIMEOUT_MS 2000
#define MODE_HOLD_MS 3000

struct panel_state {
	int64_t led_until;
	int64_t oled_until;
	int64_t hold_at;
	int64_t frame_at;
	uint8_t phase;
	bool mode_edit; /* A short release may edit only if MODE was pressed while awake. */
};

static int64_t led_deadline(int64_t start, uint8_t seconds)
{
	return seconds ? start + seconds * MSEC_PER_SEC : LED_ALWAYS_ON;
}

static k_timeout_t panel_timeout(const struct panel_state *state)
{
	int64_t next = INT64_MAX;
	const int64_t deadlines[] = {
		state->led_until, state->oled_until, state->hold_at, state->frame_at
	};
	for (size_t i = 0; i < ARRAY_SIZE(deadlines); ++i) {
		if (deadlines[i] && deadlines[i] < next) {
			next = deadlines[i];
		}
	}
	return next == INT64_MAX ? K_FOREVER : K_TIMEOUT_ABS_MS(next);
}

static int advance_rainbow(struct panel_state *state, int64_t now)
{
	int rc = display_rainbow(state->phase);
	state->frame_at = rc ? 0 : now + RAINBOW_FRAME_MS;
	state->phase = (state->phase + 1) % RAINBOW_STEPS;
	return rc;
}

static int control_rainbow(struct panel_state *state, enum rainbow_action action,
			   const struct lesson *lesson)
{
	bool active = state->frame_at != 0;
	bool enable = action == RAINBOW_TOGGLE ? !active : action == RAINBOW_ON;
	if (action == RAINBOW_STATUS || enable == active) {
		return active;
	}
	int64_t now = k_uptime_get();
	if (!enable) {
		int rc = display(now < state->led_until ? lesson : NULL);
		if (!rc) {
			state->frame_at = 0;
		}
		return rc;
	}
	state->phase = 0;
	int rc = advance_rainbow(state, now);
	return rc ? rc : 1;
}

static void finish_event(const struct panel_event *event, int rc)
{
	if (rc < 0) {
		indicate_fault();
	}
	if (event->reply) {
		event->reply->rc = rc;
		k_sem_give(&event->reply->done);
	}
}

/* Keep the regular indicator and OLED timers running underneath the animation. */
static void service_timers(struct panel_state *state, int64_t now, const struct lesson *lesson)
{
	if (state->hold_at && now >= state->hold_at) {
		state->hold_at = 0;
		if (control_rainbow(state, RAINBOW_TOGGLE, lesson) < 0) {
			indicate_fault();
		}
	}
	if (state->led_until && now >= state->led_until) {
		if (!state->frame_at && display(NULL)) {
			indicate_fault();
		}
		state->led_until = 0;
	}
	if (IS_ENABLED(CONFIG_WORKOUT_OLED) && state->oled_until && now >= state->oled_until) {
		oled_sleep();
		state->oled_until = 0;
	}
	if (state->frame_at && now >= state->frame_at && advance_rainbow(state, now)) {
		indicate_fault();
	}
}

static int run_trainer(void)
{
	struct lesson lesson = LESSON_DEFAULT;
	if (IS_ENABLED(CONFIG_WORKOUT_FILTER_TEST)) {
		return outputs_apply(&lesson);
	}
	struct panel_settings panel = PANEL_SETTINGS_DEFAULT;
	int load_rc = preset_load(&lesson, &panel);
	if (load_rc && load_rc != -ENOENT) {
		indicate_fault();
	}
	int rc = outputs_apply(&lesson);
	if (rc) {
		return rc;
	}
	const uint8_t boot_oled_address = panel.oled_address;
	struct panel_state state = { .led_until = panel.led_timeout_s ? 0 : LED_ALWAYS_ON };
	if (state.led_until == LED_ALWAYS_ON && display(&lesson)) {
		indicate_fault();
	}
	bool outputs_running = true;
	atomic_set(&accepting_edits, 1);
	for (;;) {
		struct panel_event event;
		bool received = k_msgq_get(&events, &event, panel_timeout(&state)) == 0;
		/* Process deadlines in event order even if an OLED update delayed the loop. */
		int64_t at = received ? event.time_ms : k_uptime_get();
		service_timers(&state, at, &lesson);
		if (!received) {
			continue;
		}
		if (event.action == GET_LESSON) {
			*event.snapshot = lesson;
			finish_event(&event, 0);
			continue;
		}
		if (event.action == HEARTBEAT) {
			finish_event(&event, control_heartbeat(event.value));
			continue;
		}
		if (event.action == RAINBOW) {
			finish_event(&event, control_rainbow(&state, event.value, &lesson));
			continue;
		}
		if (event.action == MODE_RELEASE) {
			if (!state.hold_at) {
				continue; /* The hold already toggled the animation. */
			}
			state.hold_at = 0;
			if (!state.mode_edit) {
				continue;
			}
		}
		bool press = event.action == MODE_PRESS || event.action == NEXT_VALUE;
		bool wake_only = press && at >= state.led_until;
		bool wake_oled = press && at >= state.oled_until;
		uint8_t previous_timeout = panel.led_timeout_s;
		if (event.action == MODE_PRESS) {
			/* Wake immediately, but defer the row edit until a short release. */
			state.hold_at = at + MODE_HOLD_MS;
			state.mode_edit = !wake_only;
		}
		if (press) {
			state.led_until = led_deadline(at, panel.led_timeout_s);
			if (IS_ENABLED(CONFIG_WORKOUT_OLED)) {
				state.oled_until = at + OLED_TIMEOUT_MS;
			}
		}
		rc = 0;
		if (!wake_only && event.action != MODE_PRESS) {
			struct lesson next = lesson;
			struct panel_settings next_panel = panel;
			switch (event.action) {
			case MODE_RELEASE: lesson_next_mode(&next); break;
			case NEXT_VALUE: lesson_next_value(&next); break;
			case SET_MODE: next.mode = event.value; break;
			case SET_VALUE: lesson_set_value(&next, event.field, event.value); break;
			case TUNE:
				if (!lesson_tune(&next, event.field, event.value)) {
					finish_event(&event, -EINVAL);
					continue;
				}
				break;
			case SET_OLED_ADDRESS: next_panel.oled_address = event.value; break;
			case SET_LED_TIMEOUT: next_panel.led_timeout_s = event.value; break;
			case SET_BOARD_ID: next_panel.board_id = event.value; break;
			case MODE_PRESS:
			case GET_LESSON:
			case HEARTBEAT:
			case RAINBOW: break; /* Handled above. */
			}
			if (!outputs_running || lesson_output_changed(&lesson, &next)) {
				rc = outputs_apply(&next);
				outputs_running = rc == 0;
			}
			if (!rc) {
				lesson = next;
				if (event.action == TUNE) {
					*event.snapshot = lesson;
				} else {
					rc = preset_save(&lesson, &next_panel);
					if (!rc) {
						panel = next_panel;
					}
				}
			}
		}
		/* A timed setting restarts the countdown only if the LEDs are lit. */
		int64_t now = k_uptime_get();
		if (panel.led_timeout_s != previous_timeout &&
		    (!panel.led_timeout_s || now < state.led_until)) {
			state.led_until = led_deadline(now, panel.led_timeout_s);
		}
		if (!state.frame_at && now < state.led_until &&
		    (event.action != MODE_PRESS || wake_only)) {
			int led_rc = display(&lesson);
			if (!rc) {
				rc = led_rc;
			}
		}
		if (IS_ENABLED(CONFIG_WORKOUT_OLED) && now < state.oled_until) {
			if (wake_oled) {
				oled_wake(boot_oled_address);
			}
			oled_show(&lesson);
		}
		finish_event(&event, rc);
	}
}

int main(void)
{
	if (!gpio_is_ready_dt(&diagnostic) ||
	    gpio_pin_configure_dt(&diagnostic, GPIO_OUTPUT_INACTIVE)) {
		return -ENODEV;
	}
	if (usb_console_init()) {
		/* A console fault must not prevent standalone waveform playback. */
		indicate_fault();
	} else if (!IS_ENABLED(CONFIG_WORKOUT_FILTER_TEST)) {
		control_heartbeat(HEARTBEAT_ON);
	}
	int rc = outputs_init();
	if (!rc) {
		if (!device_is_ready(pixels) || !device_is_ready(buttons)) {
			rc = -ENODEV;
		} else {
			/* Keep both debounced GPIO interrupts armed during CPU Sleep. */
			rc = pm_device_runtime_get(buttons);
			if (!rc) {
				rc = display(NULL);
			}
			if (!rc) {
				rc = run_trainer();
			}
		}
		if (rc) {
			outputs_idle();
		}
	}
	if (rc) {
		indicate_fault();
	}
	return rc;
}
