/* SPDX-License-Identifier: MIT */
#ifndef WORKOUT_LESSON_H
#define WORKOUT_LESSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum mode { SHAPE, AMP, FREQ, DC, XY, TRIG, MODE_COUNT };
enum { VALUE_COUNT = 3, XY_DRIFT = VALUE_COUNT };
enum {
	DAC_MAX_RATE = 1000000,
	MONO_SAMPLES = 1000,
	XY_SAMPLES = MONO_SAMPLES / 2,
	DRIFT_SINE_SAMPLES = 48,
	XY_DRIFT_CYCLE_SAMPLES = DRIFT_SINE_SAMPLES / 2,
	XY_BASE_HZ = 1000,
	TRIGGER_PERIOD_US = 100,
	RARE_PERIODS = 1000,
};

struct lesson {
	enum mode mode;
	uint8_t value[MODE_COUNT]; /* zero-based front-panel positions */
};

#define LESSON_DEFAULT { .mode = SHAPE, .value = { [AMP] = 2, [FREQ] = 1 } }

extern const char *const lesson_mode_names[MODE_COUNT];
extern const char *const lesson_value_names[MODE_COUNT][VALUE_COUNT + 1];
/* Wire indices in printed panel order, from SHAPE through VAL 3. */
extern const uint8_t lesson_pixels[MODE_COUNT + VALUE_COUNT];

struct xy_drift {
	uint16_t sine[DRIFT_SINE_SAMPLES];
	unsigned int phase_a;
	unsigned int phase_b;
	unsigned int fraction_b;
};

union dac_table {
	uint16_t mono[MONO_SAMPLES];
	uint32_t samples[XY_SAMPLES];
};

static inline bool lesson_is_xy_drift(const struct lesson *lesson)
{
	return lesson->mode == XY && lesson->value[XY] == XY_DRIFT;
}

void lesson_next_mode(struct lesson *lesson);
unsigned int lesson_value_count(enum mode mode);
void lesson_next_value(struct lesson *lesson);
bool lesson_output_changed(const struct lesson *previous, const struct lesson *next);
unsigned int lesson_mode_pixel(const struct lesson *lesson);
unsigned int lesson_value_pixel(const struct lesson *lesson);
unsigned int lesson_cycle_samples(const struct lesson *lesson);
unsigned int lesson_sample_rate(const struct lesson *lesson);
/* Static analog presets only. Return the packed phase-zero pair for priming.
 * DMA plays phases 1 through N-1, then 0. DC needs no DMA table.
 */
uint32_t lesson_fill_cycle(const struct lesson *lesson, union dac_table *table, unsigned int vref_mv);
void xy_drift_init(struct xy_drift *drift, const struct lesson *lesson, unsigned int vref_mv);
void xy_drift_fill(struct xy_drift *drift, uint32_t *samples, size_t count);
unsigned int trigger_sequence(uint8_t value, uint8_t *pulse_us, uint8_t *marker_us);

#endif
