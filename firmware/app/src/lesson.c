/* SPDX-License-Identifier: MIT */
#include "lesson.h"

const char *const lesson_mode_names[MODE_COUNT] = {
	[SHAPE] = "shape", [AMP] = "amp", [FREQ] = "freq",
	[DC] = "dc", [XY] = "xy", [TRIG] = "trig",
};

const char *const lesson_value_names[MODE_COUNT][XY_VALUE_COUNT] = {
	[SHAPE] = {"sine", "square", "triangle"},
	[AMP] = {"200mVpp", "500mVpp", "1Vpp"},
	[FREQ] = {"100Hz", "1kHz", "10kHz"},
	[DC] = {"250mV", "500mV", "1V"},
	[XY] = {"0deg", "90deg", "180deg", "drift0.1", "drift0.3", "drift0.5"},
	[TRIG] = {"rare-pulse", "pulse-width", "missing"},
};

void lesson_next_mode(struct lesson *lesson)
{
	lesson->mode = (lesson->mode + 1) % MODE_COUNT;
}

unsigned int lesson_value_count(enum mode mode)
{
	return mode == XY ? XY_VALUE_COUNT : VALUE_COUNT;
}

void lesson_set_value(struct lesson *lesson, enum mode field, uint8_t value)
{
	lesson->value[field] = value;
	if (field == FREQ) {
		lesson->freq = (struct tuning){0};
	} else if (field == XY) {
		lesson->drift = (struct tuning){0};
	}
}

void lesson_next_value(struct lesson *lesson)
{
	enum mode mode = lesson->mode;
	lesson_set_value(lesson, mode, (lesson->value[mode] + 1) % lesson_value_count(mode));
}

/* A takes 998 x 24 = 23952 ticks. Shorten B by 2, 6 or 12 ticks per
 * turn, keeping both DACs above 850 kS/s with no table refills.
 */
static const struct tuning drift_presets[VALUE_COUNT] = {
	{ .requested = 100, .samples = 958, .ticks = 25, .cycles = 1, .flash_a = true },
	{ .requested = 300, .samples = 921, .ticks = 26, .cycles = 1, .flash_a = true },
	{ .requested = 500, .samples = 855, .ticks = 28, .cycles = 1, .flash_a = true },
};

const struct tuning *lesson_drift(const struct lesson *lesson)
{
	unsigned int xy = lesson->value[XY];
	if (lesson->drift.requested) {
		return &lesson->drift;
	}
	return &drift_presets[xy >= XY_DRIFT ? xy - XY_DRIFT : 0];
}

const uint8_t lesson_pixels[MODE_COUNT + VALUE_COUNT] = {7, 8, 6, 5, 4, 3, 2, 1, 0};

unsigned int lesson_mode_pixel(const struct lesson *lesson)
{
	return lesson_pixels[lesson->mode];
}

static bool timing_changed(const struct tuning *a, const struct tuning *b)
{
	/* Adjacent requests can land on the same timer setting. Keep phase in that case. */
	return a->samples != b->samples || a->ticks != b->ticks || a->cycles != b->cycles ||
	       a->flash_a != b->flash_a;
}

bool lesson_output_changed(const struct lesson *previous, const struct lesson *next)
{
	/* SHAPE, AMP and FREQ are three editors for the same running waveform. */
	if (previous->mode < DC && next->mode < DC) {
		return previous->value[SHAPE] != next->value[SHAPE] ||
		       previous->value[AMP] != next->value[AMP] ||
		       previous->value[FREQ] != next->value[FREQ] ||
		       timing_changed(&previous->freq, &next->freq);
	}
	return previous->mode != next->mode ||
	       previous->value[next->mode] != next->value[next->mode] ||
	       (next->mode == XY && previous->value[AMP] != next->value[AMP]) ||
	       (lesson_is_xy_drift(next) && timing_changed(lesson_drift(previous), lesson_drift(next)));
}

unsigned int lesson_value_pixel(const struct lesson *lesson)
{
	unsigned int position = lesson->value[lesson->mode];
	if (lesson_is_xy_drift(lesson)) {
		position -= XY_DRIFT;
	} else if (lesson->mode == FREQ && lesson->freq.requested) {
		position = 1;
	}
	return lesson_pixels[MODE_COUNT + position];
}

static const unsigned int hz[] = {100, 1000, 10000};
/* Microvolts per shape unit for 200, 500 and 1000 mV peak-to-peak. */
static const int scale_uv[] = {10, 25, 50};

/* Find an integer timer divider and a table length before stopping playback.
 * Keep the original whole quadrants through 10 kHz. For very slow beats, even
 * one tick per cycle matters, so allow up to three sines in B's half-table.
 */
static struct tuning choose_timing(unsigned int requested, bool drift)
{
	if (drift) {
		for (unsigned int i = 0; i < VALUE_COUNT; ++i) {
			if (requested == drift_presets[i].requested) {
				return drift_presets[i];
			}
		}
	}
	struct tuning best = { .requested = requested };
	unsigned int target = drift ? XY_BASE_HZ * 1000 + requested : requested;
	bool fast = !drift && requested > hz[VALUE_COUNT - 1];
	unsigned int step = drift ? 1 : fast ? 2 : 4;
	unsigned int max_samples = drift ? XY_SAMPLES : MONO_SAMPLES;
	uint64_t best_error = 0;
	unsigned int best_period = 0;

	for (unsigned int cycles = 1; cycles <= (drift ? 3 : 1); ++cycles) {
		uint64_t clock = (uint64_t)WAVE_TIMER_HZ * cycles * (drift ? 1000 : 1);
		/* Half-tick units keep rounding exact with one wide division per cycle count. */
		unsigned int twice_period = 2 * clock / target;
		unsigned int min_samples = drift ? 128 * cycles : fast ? 4 : 32;
		for (unsigned int n = max_samples; n >= min_samples; n -= step) {
			unsigned int ticks = (twice_period + n) / (2 * n);
			unsigned int period = n * ticks;
			if (ticks < WAVE_TIMER_HZ / DAC_MAX_RATE || ticks > UINT16_MAX ||
			    (drift && period >= cycles * (WAVE_TIMER_HZ / XY_BASE_HZ))) {
				continue;
			}
			/* Compare frequency errors as fractions. Prefer finer sampling on ties. */
			uint64_t product = (uint64_t)period * target;
			uint64_t error = product > clock ? product - clock : clock - product;
			if (!best_period || error * best_period < best_error * period ||
			    (error * best_period == best_error * period &&
			     n * best.cycles > best.samples * cycles)) {
				best = (struct tuning){ requested, n, ticks, cycles, false };
				best_period = period;
				best_error = error;
				if (!error) {
					return best;
				}
			}
		}
	}
	/* At high frequencies one timer tick can be a large frequency step.
	 * Also try several cycles at 1 MS/s. Odd cycle counts and even lengths
	 * pair every phase with its opposite, keeping square duty at 50%.
	 */
	if (fast) {
		for (unsigned int cycles = 3; cycles <= MONO_SAMPLES / 4; cycles += 2) {
			unsigned int clock = DAC_MAX_RATE * cycles;
			unsigned int n = 2 * ((clock + target) / (2 * target));
			if (n > MONO_SAMPLES) {
				break;
			}
			unsigned int product = n * target;
			unsigned int error = product > clock ? product - clock : clock - product;
			/* The single-cycle error above is in timer ticks. */
			unsigned int ticks = WAVE_TIMER_HZ / DAC_MAX_RATE;
			if ((uint64_t)error * best_period < best_error * n) {
				best = (struct tuning){ requested, n, ticks, cycles, false };
				best_period = n * ticks;
				best_error = error * ticks;
				if (!error) {
					break;
				}
			}
		}
	}
	return best;
}

bool lesson_tune(struct lesson *lesson, enum mode field, unsigned int requested)
{
	if (field == FREQ && requested <= FREQ_MAX_HZ) {
		lesson->freq = requested ? choose_timing(requested, false) : (struct tuning){0};
		return true;
	}
	if (field == XY && (!requested || (requested >= DRIFT_MIN_MILLIHZ &&
					   requested <= DRIFT_MAX_MILLIHZ))) {
		lesson->drift = requested ? choose_timing(requested, true) : (struct tuning){0};
		return true;
	}
	return false;
}

unsigned int lesson_nominal_millihz(const struct tuning *tuning)
{
	unsigned int period = (unsigned int)tuning->samples * tuning->ticks;
	if (!period) {
		return 0;
	}
	return (WAVE_TIMER_HZ * 1000ULL * tuning->cycles + period / 2) / period;
}

unsigned int lesson_beat_millihz(const struct tuning *drift)
{
	if (!drift->flash_a) {
		return lesson_nominal_millihz(drift) - XY_BASE_HZ * 1000;
	}
	/* Round B minus A once. Neither frequency is an integer here. */
	unsigned int a = DRIFT_A_SAMPLES * DRIFT_A_TICKS;
	unsigned int b = drift->samples * drift->ticks;
	return (WAVE_TIMER_HZ * 1000ULL * (a - b) + a * b / 2) / (a * b);
}

unsigned int lesson_cycle_samples(const struct lesson *lesson)
{
	if (lesson->mode == XY) {
		return lesson_is_xy_drift(lesson) && lesson_drift(lesson)->flash_a ?
		       DRIFT_A_SAMPLES : XY_SAMPLES;
	}
	if (lesson->mode == DC) {
		return 1;
	}
	if (lesson->freq.requested) {
		return lesson->freq.samples;
	}
	/* A cycle must fit in RAM and play at an exact timer divisor. */
	unsigned int limit = DAC_MAX_RATE / hz[lesson->value[FREQ]];
	return limit < MONO_SAMPLES ? limit : MONO_SAMPLES;
}

unsigned int lesson_sample_ticks(const struct lesson *lesson)
{
	if (lesson->mode == DC) {
		return 0;
	}
	if (lesson->mode == XY) {
		return lesson_is_xy_drift(lesson) && lesson_drift(lesson)->flash_a ?
		       DRIFT_A_TICKS : WAVE_TIMER_HZ / (XY_BASE_HZ * XY_SAMPLES);
	}
	if (lesson->freq.requested) {
		return lesson->freq.ticks;
	}
	return WAVE_TIMER_HZ / (lesson_cycle_samples(lesson) * hz[lesson->value[FREQ]]);
}

/* First quadrant, in ten-thousandths of peak amplitude. */
static int sine_level(unsigned int step, unsigned int quarter)
{
	enum { INTERVALS = 50 };
	static const int16_t quarter_sine[INTERVALS + 1] = {
		0, 314, 628, 941, 1253, 1564, 1874, 2181, 2487, 2790,
		3090, 3387, 3681, 3971, 4258, 4540, 4818, 5090, 5358, 5621,
		5878, 6129, 6374, 6613, 6845, 7071, 7290, 7501, 7705, 7902,
		8090, 8271, 8443, 8607, 8763, 8910, 9048, 9178, 9298, 9409,
		9511, 9603, 9686, 9759, 9823, 9877, 9921, 9956, 9980, 9995, 10000
	};
	unsigned int index = step * INTERVALS / quarter;
	unsigned int fraction = step * INTERVALS % quarter;
	int level = quarter_sine[index];
	if (fraction) {
		level += (quarter_sine[index + 1] - level) * fraction / quarter;
	}
	return level;
}

static uint32_t dac_code(unsigned int microvolts, unsigned int vref_mv)
{
	/* Cancel 8 from 4096/1000 so the 1.25 V peak fits in 32 bits. */
	unsigned int reference = 125 * vref_mv;
	return (microvolts * 512 + reference / 2) / reference;
}

/* All cycles have four equal quadrants. Phase zero goes last for DMA. */
static void fill_wave(uint16_t *wave, unsigned int count, uint8_t shape, int scale,
		      unsigned int vref_mv)
{
	unsigned int half = count / 2;
	unsigned int quarter = count / 4;

	if (shape == 1) {
		uint16_t high = dac_code(750000 + scale * 10000, vref_mv);
		uint16_t low = dac_code(750000 - scale * 10000, vref_mv);
		for (unsigned int i = 1; i < half; ++i) {
			wave[i - 1] = high;
			wave[half + i - 1] = low;
		}
		wave[half - 1] = low;
		wave[count - 1] = high;
		return;
	}

	/* Mirror each quarter. Round the two polarities independently since
	 * the 750 mV center need not fall exactly on a DAC code.
	 */
	wave[count - 1] = wave[half - 1] = dac_code(750000, vref_mv);
	for (unsigned int i = 1; i <= quarter; ++i) {
		int level = shape == 2 ? (int)(10000 * i / quarter) : sine_level(i, quarter);
		wave[i - 1] = dac_code(750000 + scale * level, vref_mv);
		wave[half + i - 1] = dac_code(750000 - scale * level, vref_mv);
		wave[half - i - 1] = wave[i - 1];
		wave[count - i - 1] = wave[half + i - 1];
	}
}

static void fill_tuned_wave(uint16_t *wave, const struct tuning *tuning, uint8_t shape,
			    int scale, unsigned int vref_mv)
{
	unsigned int n = tuning->samples;
	if (tuning->cycles == 1 && n % 4 == 0) {
		fill_wave(wave, n, shape, scale, vref_mv);
		return;
	}
	/* Fold fractional phases into the first quadrant.
	 * The last sample is phase zero even for an odd length or multiple turns.
	 */
	unsigned int phase = 0;
	for (unsigned int i = 0; i < n; ++i) {
		phase += 4 * tuning->cycles;
		if (phase >= 4 * n) {
			phase -= 4 * n;
		}
		unsigned int half = phase >= 2 * n ? phase - 2 * n : phase;
		unsigned int step = half <= n ? half : 2 * n - half;
		int level;
		switch (shape) {
		case 1: level = 10000; break;
		case 2: level = 10000 * step / n; break;
		default: level = sine_level(step, n); break;
		}
		wave[i] = dac_code(750000 + (phase >= 2 * n ? -scale : scale) * level, vref_mv);
	}
}

uint32_t lesson_fill_cycle(const struct lesson *lesson, union dac_table *table, unsigned int vref_mv)
{
	static const unsigned int dc_uv[] = {250000, 500000, 1000000};
	if (lesson->mode == DC) {
		uint32_t code = dac_code(dc_uv[lesson->value[DC]], vref_mv);
		return (code << 16) | code;
	}

	unsigned int count = lesson_cycle_samples(lesson);
	uint8_t shape = lesson->mode == XY ? 0 : lesson->value[SHAPE];
	int scale = scale_uv[lesson->value[AMP]];
	if (lesson_is_xy_drift(lesson)) {
		const struct tuning *drift = lesson_drift(lesson);
		uint16_t *b = lesson_drift_buffer(table, drift);
		if (!drift->flash_a) {
			fill_wave(table->drift.a, XY_SAMPLES, 0, scale, vref_mv);
		}
		fill_tuned_wave(b, drift, 0, scale, vref_mv);
		/* Both channels start at the same 750 mV center code. */
		return b[drift->samples - 1] * 0x10001u;
	}
	if (lesson->mode != XY && lesson->freq.requested) {
		fill_tuned_wave(table->mono, &lesson->freq, shape, scale, vref_mv);
	} else {
		fill_wave(table->mono, count, shape, scale, vref_mv);
	}
	if (lesson->mode != XY) {
		uint32_t code = table->mono[count - 1];
		return (code << 16) | code;
	}

	/* Expand backwards in place so no unread halfword gets overwritten.
	 * DAC2 (A) occupies the high half. DAC1 (B) leads by whole quadrants.
	 */
	for (unsigned int i = count; i > 0; --i) {
		table->samples[i - 1] = (uint32_t)table->mono[i - 1] << 16;
	}
	unsigned int b = lesson->value[XY] * count / 4;
	for (unsigned int i = 0; i < count; ++i) {
		table->samples[i] |= table->samples[b] >> 16;
		if (++b == count) {
			b = 0;
		}
	}
	return table->samples[count - 1];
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
