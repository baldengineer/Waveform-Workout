/* SPDX-License-Identifier: MIT */
#include "lesson.h"

const char *const lesson_mode_names[MODE_COUNT] = {
	[SHAPE] = "shape", [AMP] = "amp", [FREQ] = "freq",
	[DC] = "dc", [XY] = "xy", [TRIG] = "trig",
};

const char *const lesson_value_names[MODE_COUNT][VALUE_COUNT + 1] = {
	[SHAPE] = {"sine", "square", "triangle"},
	[AMP] = {"200mVpp", "500mVpp", "1Vpp"},
	[FREQ] = {"100Hz", "1kHz", "10kHz"},
	[DC] = {"250mV", "500mV", "1V"},
	[XY] = {"0deg", "90deg", "180deg", [XY_DRIFT] = "drift"},
	[TRIG] = {"rare-pulse", "pulse-width", "missing"},
};

void lesson_next_mode(struct lesson *lesson)
{
	lesson->mode = (lesson->mode + 1) % MODE_COUNT;
}

unsigned int lesson_value_count(enum mode mode)
{
	return mode == XY ? VALUE_COUNT + 1 : VALUE_COUNT;
}

void lesson_next_value(struct lesson *lesson)
{
	uint8_t *value = &lesson->value[lesson->mode];
	*value = (*value + 1) % lesson_value_count(lesson->mode);
}

unsigned int lesson_mode_pixel(const struct lesson *lesson)
{
	static const uint8_t pixels[] = {7, 8, 6, 5, 4, 3};
	return pixels[lesson->mode];
}

bool lesson_output_changed(const struct lesson *previous, const struct lesson *next)
{
	/* SHAPE, AMP and FREQ are three editors for the same running waveform. */
	if (previous->mode < DC && next->mode < DC) {
		return previous->value[SHAPE] != next->value[SHAPE] ||
		       previous->value[AMP] != next->value[AMP] ||
		       previous->value[FREQ] != next->value[FREQ];
	}
	return previous->mode != next->mode ||
	       previous->value[next->mode] != next->value[next->mode] ||
	       (next->mode == XY && previous->value[AMP] != next->value[AMP]);
}

unsigned int lesson_value_pixel(const struct lesson *lesson)
{
	return lesson_is_xy_drift(lesson) ? 1 : 2 - lesson->value[lesson->mode];
}

unsigned int lesson_sample_rate(const struct lesson *lesson)
{
	static const unsigned int hz[] = {100, 1000, 10000};
	if (lesson_is_xy_drift(lesson)) {
		return XY_DRIFT_CYCLE_SAMPLES * XY_BASE_HZ;
	}
	return CYCLE_SAMPLES * (lesson->mode == XY ? XY_BASE_HZ : hz[lesson->value[FREQ]]);
}

/* Signed shape in thousandths of peak amplitude, starting at the rising
 * center crossing for the sine and triangle.
 */
static int shape_level(uint8_t shape, unsigned int phase)
{
	static const int16_t quarter_sine[] = {
		0, 131, 259, 383, 500, 609, 707, 793, 866, 924, 966, 991, 1000
	};
	unsigned int quarter = CYCLE_SAMPLES / 4;
	unsigned int quadrant = phase / quarter;
	unsigned int step = phase % quarter;

	if (shape == 1) {
		return quadrant < 2 ? 1000 : -1000;
	}
	if (quadrant & 1) {
		step = quarter - step;
	}
	int level = shape == 2 ? (int)(1000 * step / quarter) : quarter_sine[step];
	return quadrant < 2 ? level : -level;
}

static uint32_t dac_code(unsigned int microvolts, unsigned int vref_mv)
{
	/* Use 64 bits before scaling the 1.25 V peak by 4096. Only used when
	 * preparing the table, never on the sample clock.
	 */
	unsigned int reference = 1000 * vref_mv;
	return ((uint64_t)microvolts * 4096 + reference / 2) / reference;
}

uint32_t lesson_sample(const struct lesson *lesson, unsigned int phase, unsigned int vref_mv)
{
	static const int vpp_mv[] = {200, 500, 1000};
	static const unsigned int dc_uv[] = {250000, 500000, 1000000};
	uint32_t a, b;

	if (lesson->mode == DC) {
		a = b = dac_code(dc_uv[lesson->value[DC]], vref_mv);
	} else {
		int peak_mv = vpp_mv[lesson->value[AMP]] / 2;
		unsigned int shape = lesson->mode == XY ? 0 : lesson->value[SHAPE];
		unsigned int offset = lesson->mode == XY && !lesson_is_xy_drift(lesson) ?
				      lesson->value[XY] * CYCLE_SAMPLES / 4 : 0;
		a = dac_code(750000 + peak_mv * shape_level(shape, phase), vref_mv);
		b = dac_code(750000 + peak_mv * shape_level(shape, (phase + offset) % CYCLE_SAMPLES),
			     vref_mv);
	}
	return (a << 16) | b; /* DAC2 = J2 (A), DAC1 = TP3 (B). */
}

void xy_drift_init(struct xy_drift *drift, const struct lesson *lesson, unsigned int vref_mv)
{
	drift->phase_a = 0;
	drift->phase_b = 0;
	drift->fraction_b = 0;
	for (unsigned int i = 0; i < CYCLE_SAMPLES; ++i) {
		drift->sine[i] = lesson_sample(lesson, i, vref_mv) >> 16;
	}
}

static unsigned int advance_sine(unsigned int phase, unsigned int steps)
{
	phase += steps;
	return phase >= CYCLE_SAMPLES ? phase - CYCLE_SAMPLES : phase;
}

void xy_drift_fill(struct xy_drift *drift, uint32_t *samples, size_t count)
{
	enum {
		STEPS_PER_TICK = CYCLE_SAMPLES / XY_DRIFT_CYCLE_SAMPLES,
		WEIGHT_BITS = 10,
		WEIGHT_SCALE = 1 << WEIGHT_BITS,
		FRACTION_TO_WEIGHT = (WEIGHT_SCALE * WEIGHT_SCALE + XY_BASE_HZ / 2) / XY_BASE_HZ,
	};
	unsigned int a = drift->phase_a;
	unsigned int b = drift->phase_b;
	unsigned int fraction = drift->fraction_b;

	for (size_t i = 0; i < count; ++i) {
		unsigned int next_b = advance_sine(b, 1);
		/* Convert the exact phase fraction to a binary interpolation weight. */
		unsigned int weight = (fraction * FRACTION_TO_WEIGHT + WEIGHT_SCALE / 2) >>
				      WEIGHT_BITS;
		unsigned int code_b = (drift->sine[b] * (WEIGHT_SCALE - weight) +
				       drift->sine[next_b] * weight + WEIGHT_SCALE / 2) >>
				      WEIGHT_BITS;
		samples[i] = ((uint32_t)drift->sine[a] << 16) | code_b;
		a = advance_sine(a, STEPS_PER_TICK);
		b = advance_sine(b, STEPS_PER_TICK);
		/* B advances 1001/1000 as far as A per tick. */
		fraction += STEPS_PER_TICK;
		if (fraction >= XY_BASE_HZ) {
			fraction -= XY_BASE_HZ;
			b = advance_sine(b, 1);
		}
	}
	drift->phase_a = a;
	drift->phase_b = b;
	drift->fraction_b = fraction;
}

unsigned int trigger_sequence(uint8_t value, uint8_t *pulse_us, uint8_t *marker_us)
{
	if (value == 1) {
		static const uint8_t widths[] = {10, 40, 80};
		for (unsigned int i = 0; i < 3; ++i) {
			pulse_us[i] = widths[i];
			marker_us[i] = i == 0 ? 10 : 0;
		}
		return 3;
	}
	for (unsigned int i = 0; i < RARE_PERIODS - 1; ++i) {
		pulse_us[i] = 50;
		marker_us[i] = 0;
	}
	pulse_us[RARE_PERIODS - 1] = value == 0 ? 2 : 0;
	marker_us[RARE_PERIODS - 1] = 10;
	return RARE_PERIODS;
}
