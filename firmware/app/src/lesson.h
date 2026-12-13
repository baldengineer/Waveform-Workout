/* SPDX-License-Identifier: MIT */
#ifndef WORKOUT_LESSON_H
#define WORKOUT_LESSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum mode { SHAPE, AMP, FREQ, DC, XY, TRIG, MODE_COUNT };
enum { VALUE_COUNT = 3, XY_DRIFT = VALUE_COUNT, XY_VALUE_COUNT = 2 * VALUE_COUNT };
enum {
	WAVE_TIMER_HZ = 24000000,
	DAC_MAX_RATE = 1000000,
	MONO_SAMPLES = 1000,
	FREQ_MAX_HZ = DAC_MAX_RATE / 4,
	DRIFT_MIN_MILLIHZ = 50,
	DRIFT_MAX_MILLIHZ = 20000,
	XY_SAMPLES = MONO_SAMPLES / 2,
	XY_BASE_HZ = 1000,
	DRIFT_A_SAMPLES = 998,
	DRIFT_A_TICKS = WAVE_TIMER_HZ / DAC_MAX_RATE,
	TRIGGER_PERIOD_US = 100,
	RARE_PERIODS = 1000,
};

/* One circular DMA buffer. Requested units are Hz for mono, mHz for the XY beat. */
struct tuning {
	uint32_t requested;
	uint16_t samples;
	uint16_t ticks;
	uint8_t cycles;
	bool flash_a; /* A plays from flash, leaving the entire RAM table for B. */
};

struct lesson {
	enum mode mode;
	uint8_t value[MODE_COUNT]; /* zero-based front-panel positions */
	struct tuning freq;
	struct tuning drift;
};

#define LESSON_DEFAULT { .mode = SHAPE, .value = { [AMP] = 2, [FREQ] = 1 } }

extern const char *const lesson_mode_names[MODE_COUNT];
extern const char *const lesson_value_names[MODE_COUNT][XY_VALUE_COUNT];
/* Wire indices in printed panel order, from SHAPE through VAL 3. */
extern const uint8_t lesson_pixels[MODE_COUNT + VALUE_COUNT];

union dac_table {
	uint16_t mono[MONO_SAMPLES];
	uint32_t samples[XY_SAMPLES];
	struct {
		uint16_t a[XY_SAMPLES];
		uint16_t b[XY_SAMPLES];
	} drift;
};

static inline uint16_t *lesson_drift_buffer(union dac_table *table, const struct tuning *drift)
{
	return drift->flash_a ? table->mono : table->drift.b;
}

static inline bool lesson_is_xy_drift(const struct lesson *lesson)
{
	return lesson->mode == XY && lesson->value[XY] >= XY_DRIFT;
}

static inline bool lesson_blue_value(const struct lesson *lesson)
{
	return lesson_is_xy_drift(lesson) || (lesson->mode == FREQ && lesson->freq.requested);
}

void lesson_next_mode(struct lesson *lesson);
unsigned int lesson_value_count(enum mode mode);
void lesson_set_value(struct lesson *lesson, enum mode field, uint8_t value);
void lesson_next_value(struct lesson *lesson);
const struct tuning *lesson_drift(const struct lesson *lesson);
/* Zero restores the preset. Only FREQ and XY have temporary tuning. */
bool lesson_tune(struct lesson *lesson, enum mode field, unsigned int requested);
unsigned int lesson_nominal_millihz(const struct tuning *tuning);
unsigned int lesson_beat_millihz(const struct tuning *drift);
bool lesson_output_changed(const struct lesson *previous, const struct lesson *next);
unsigned int lesson_mode_pixel(const struct lesson *lesson);
unsigned int lesson_value_pixel(const struct lesson *lesson);
/* One DMA table can contain several cycles. In drift mode these describe A. */
unsigned int lesson_cycle_samples(const struct lesson *lesson);
unsigned int lesson_sample_ticks(const struct lesson *lesson);
/* Return the packed phase-zero pair for priming.
 * DMA plays phases 1 through N-1, then 0. DC needs no DMA table.
 */
uint32_t lesson_fill_cycle(const struct lesson *lesson, union dac_table *table, unsigned int vref_mv);
unsigned int trigger_sequence(uint8_t value, uint8_t *pulse_us, uint8_t *marker_us);

#endif
