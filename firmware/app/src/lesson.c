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

const uint8_t lesson_pixels[MODE_COUNT + VALUE_COUNT] = {7, 8, 6, 5, 4, 3, 2, 1, 0};

unsigned int lesson_mode_pixel(const struct lesson *lesson)
{
	return lesson_pixels[lesson->mode];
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
	unsigned int position = lesson_is_xy_drift(lesson) ? 1 : lesson->value[lesson->mode];
	return lesson_pixels[MODE_COUNT + position];
}

static const unsigned int hz[] = {100, 1000, 10000};
/* Microvolts per shape unit for 200, 500 and 1000 mV peak-to-peak. */
static const int scale_uv[] = {10, 25, 50};

unsigned int lesson_cycle_samples(const struct lesson *lesson)
{
	if (lesson->mode == XY) {
		return lesson_is_xy_drift(lesson) ? XY_DRIFT_CYCLE_SAMPLES : XY_SAMPLES;
	}
	if (lesson->mode == DC) {
		return 1;
	}
	/* A cycle must fit in RAM and play at an exact timer divisor. */
	unsigned int limit = DAC_MAX_RATE / hz[lesson->value[FREQ]];
	return limit < MONO_SAMPLES ? limit : MONO_SAMPLES;
}

unsigned int lesson_sample_rate(const struct lesson *lesson)
{
	if (lesson->mode == DC) {
		return 0;
	}
	unsigned int frequency = lesson->mode == XY ? XY_BASE_HZ : hz[lesson->value[FREQ]];
	return lesson_cycle_samples(lesson) * frequency;
}

/* Signed shape in ten-thousandths of peak amplitude. Interpolate the
 * quarter sine only while preparing a table, never in the DMA callback.
 */
static int shape_level(uint8_t shape, unsigned int phase, unsigned int count)
{
	enum { INTERVALS = 50 };
	static const int16_t quarter_sine[INTERVALS + 1] = {
		0, 314, 628, 941, 1253, 1564, 1874, 2181, 2487, 2790,
		3090, 3387, 3681, 3971, 4258, 4540, 4818, 5090, 5358, 5621,
		5878, 6129, 6374, 6613, 6845, 7071, 7290, 7501, 7705, 7902,
		8090, 8271, 8443, 8607, 8763, 8910, 9048, 9178, 9298, 9409,
		9511, 9603, 9686, 9759, 9823, 9877, 9921, 9956, 9980, 9995, 10000
	};
	unsigned int quarter = count / 4;
	unsigned int quadrant = phase / quarter;
	unsigned int step = phase % quarter;

	if (shape == 1) {
		return quadrant < 2 ? 10000 : -10000;
	}
	if (quadrant & 1) {
		step = quarter - step;
	}
	int level;
	if (shape == 2) {
		level = 10000 * step / quarter;
	} else {
		unsigned int index = step * INTERVALS / quarter;
		unsigned int fraction = step * INTERVALS % quarter;
		level = quarter_sine[index];
		if (fraction) {
			level += (quarter_sine[index + 1] - level) * fraction / quarter;
		}
	}
	return quadrant < 2 ? level : -level;
}

static uint32_t dac_code(unsigned int microvolts, unsigned int vref_mv)
{
	/* Cancel 8 from 4096/1000 so the 1.25 V peak fits in 32 bits. */
	unsigned int reference = 125 * vref_mv;
	return (microvolts * 512 + reference / 2) / reference;
}

uint32_t lesson_sample(const struct lesson *lesson, unsigned int phase, unsigned int vref_mv)
{
	static const unsigned int dc_uv[] = {250000, 500000, 1000000};
	uint32_t a, b;

	if (lesson->mode == DC) {
		a = b = dac_code(dc_uv[lesson->value[DC]], vref_mv);
	} else {
		int scale = scale_uv[lesson->value[AMP]];
		unsigned int shape = lesson->mode == XY ? 0 : lesson->value[SHAPE];
		unsigned int count = lesson_cycle_samples(lesson);
		unsigned int offset = lesson->mode == XY && !lesson_is_xy_drift(lesson) ?
				      lesson->value[XY] * count / 4 : 0;
		a = dac_code(750000 + scale * shape_level(shape, phase, count), vref_mv);
		b = a;
		if (offset) {
			int level = shape_level(shape, (phase + offset) % count, count);
			b = dac_code(750000 + scale * level, vref_mv);
		}
	}
	return (a << 16) | b; /* DAC2 = J2 (A), DAC1 = TP3 (B). */
}

void xy_drift_init(struct xy_drift *drift, const struct lesson *lesson, unsigned int vref_mv)
{
	drift->phase_a = 0;
	drift->phase_b = 0;
	drift->fraction_b = 0;
	for (unsigned int i = 0; i < DRIFT_SINE_SAMPLES; ++i) {
		int level = shape_level(0, i, DRIFT_SINE_SAMPLES);
		drift->sine[i] = dac_code(750000 + scale_uv[lesson->value[AMP]] * level, vref_mv);
	}
}

static unsigned int advance_sine(unsigned int phase, unsigned int steps)
{
	phase += steps;
	return phase >= DRIFT_SINE_SAMPLES ? phase - DRIFT_SINE_SAMPLES : phase;
}

void xy_drift_fill(struct xy_drift *drift, uint32_t *samples, size_t count)
{
	enum {
		STEPS_PER_TICK = DRIFT_SINE_SAMPLES / XY_DRIFT_CYCLE_SAMPLES,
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
