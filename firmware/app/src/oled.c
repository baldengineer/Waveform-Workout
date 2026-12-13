/* SPDX-License-Identifier: MIT */
#include "oled.h"
#include "preset_store.h"
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#define PANEL DT_CHOSEN(zephyr_display)
#define ALT_PANEL DT_NODELABEL(trainer_oled_alt)
BUILD_ASSERT(DT_REG_ADDR(PANEL) == OLED_ADDRESS_DEFAULT);
BUILD_ASSERT(DT_REG_ADDR(ALT_PANEL) == OLED_ADDRESS_LOW);
static const struct device *panel;
static const struct device *const rail = DEVICE_DT_GET(DT_NODELABEL(qt_vdd));
static bool available;
static uint8_t font_height;
static uint8_t shown_mode;
static uint8_t shown_value;
static uint32_t shown_tuning;

void oled_wake(uint8_t address)
{
	if (available || !device_is_ready(rail) || regulator_enable(rail)) {
		return;
	}
	panel = address == OLED_ADDRESS_LOW ? DEVICE_DT_GET(ALT_PANEL) : DEVICE_DT_GET(PANEL);
	k_sleep(K_MSEC(MAX(DT_PROP(PANEL, ready_time_ms), DT_PROP(ALT_PANEL, ready_time_ms))));
	/* Cutting J6 resets the controller. Zephyr 4.5's SSD1306 has no
	 * deinit hook, so replay its driver init on subsequent power cycles.
	 * Only the trainer thread accesses this deferred display instance.
	 */
	int rc = device_is_ready(panel) ? panel->ops.init(panel) : device_init(panel);
	if (rc || cfb_framebuffer_init(panel)) {
		regulator_disable(rail);
		return;
	}
	/* Use the 10x16 font, independent of linker order. */
	for (int i = 0; i < cfb_get_numof_fonts(panel); ++i) {
		uint8_t width;
		if (!cfb_get_font_size(panel, i, &width, &font_height) &&
		    width == 10 && font_height == 16) {
			cfb_framebuffer_set_font(panel, i);
			shown_mode = MODE_COUNT; /* J6 power loss discards the last frame. */
			available = true;
			return;
		}
	}
	cfb_framebuffer_deinit(panel);
	regulator_disable(rail);
}

void oled_sleep(void)
{
	if (available) {
		/* Blank even if a concurrent J6 scan still holds the regulator. */
		display_blanking_on(panel);
		cfb_framebuffer_deinit(panel);
		regulator_disable(rail);
		available = false;
	}
}

void oled_show(const struct lesson *lesson)
{
	if (!available) {
		return;
	}
	enum mode mode = lesson->mode;
	uint8_t value = lesson->value[mode];
	unsigned int tuning = mode == FREQ ? lesson->freq.requested :
			      lesson_is_xy_drift(lesson) ? lesson->drift.requested : 0;
	/* Finalizing sends the entire framebuffer, even for edits to hidden rows. */
	if (mode == shown_mode && value == shown_value && tuning == shown_tuning) {
		return;
	}
	int height = cfb_get_display_parameter(panel, CFB_DISPLAY_HEIGHT);
	cfb_framebuffer_clear(panel, false);
	cfb_draw_text(panel, lesson_mode_names[mode], 0, 0);
	if (height >= 3 * font_height) {
		struct cfb_position start = {0, font_height + 2};
		struct cfb_position end = {cfb_get_display_parameter(panel, CFB_DISPLAY_WIDTH) - 1,
					   start.y};
		cfb_draw_line(panel, &start, &end);
	}
	const char *label = lesson_value_names[mode][value];
	char text[16];
	if (lesson_is_xy_drift(lesson) && !tuning) {
		unsigned int tenths = lesson_drift(lesson)->requested / 100u % 10u;
		snprintk(text, sizeof(text), "drift 0.%u Hz", tenths);
		label = text;
	} else if (tuning) {
		if (mode == FREQ) {
			unsigned int rate = lesson_nominal_millihz(&lesson->freq);
			/* The display fits twelve 10-pixel characters. */
			if (rate >= 100000u * 1000) {
				unsigned int hz = (rate + 500) / 1000;
				snprintk(text, sizeof(text), "%u.%03u kHz", hz / 1000, hz % 1000);
			} else {
				snprintk(text, sizeof(text), "%u.%03u Hz", rate / 1000, rate % 1000);
			}
		} else {
			unsigned int beat = lesson_beat_millihz(&lesson->drift);
			snprintk(text, sizeof(text), "+%u.%03u Hz", beat / 1000, beat % 1000);
		}
		label = text;
	}
	cfb_draw_text(panel, label, 0, height - font_height);
	if (cfb_framebuffer_finalize(panel)) {
		oled_sleep();
		return;
	}
	shown_mode = mode;
	shown_value = value;
	shown_tuning = tuning;
}
