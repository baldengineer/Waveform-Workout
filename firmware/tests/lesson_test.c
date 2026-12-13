/* SPDX-License-Identifier: MIT */
#include "lesson.h"
#include "drift_sines.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_panel(void)
{
	struct lesson s = LESSON_DEFAULT;
	static const int pixels[] = {7, 8, 6, 5, 4, 3};
	static const int initial[] = {0, 2, 1, 0, 0, 0};
	for (int m = 0; m < MODE_COUNT; ++m) {
		unsigned int count = m == XY ? 6 : 3;
		assert((int)s.mode == m);
		assert(lesson_mode_pixel(&s) == (unsigned)pixels[m]);
		assert(lesson_value_count(m) == count);
		for (unsigned int i = 0; i < count; ++i) {
			unsigned int v = (initial[m] + i) % count;
			assert(s.value[m] == v);
			assert(lesson_is_xy_drift(&s) == (m == XY && v >= XY_DRIFT));
			assert(lesson_blue_value(&s) == (m == XY && v >= XY_DRIFT));
			assert(lesson_value_pixel(&s) == 2 - v % 3);
			lesson_next_value(&s);
		}
		lesson_next_value(&s);
		lesson_next_mode(&s);
	}
	assert(s.mode == SHAPE);
	for (int m = 0; m < MODE_COUNT; ++m) {
		assert(s.value[m] == (initial[m] + 1) % 3);
	}
}

static int expected_code(double volts, unsigned int vref_mv)
{
	return (int)lround(volts * 4096000.0 / vref_mv);
}

static void test_edits_during_playback(void)
{
	struct lesson before = LESSON_DEFAULT;
	for (enum mode m = SHAPE; m < MODE_COUNT; ++m) {
		before.mode = m;
		for (enum mode field = SHAPE; field < MODE_COUNT; ++field) {
			struct lesson next = before;
			next.mode = field;
			assert(lesson_output_changed(&before, &next) ==
			       (m != field && (m >= DC || field >= DC)));
			next = before;
			next.value[field] = (next.value[field] + 1) % lesson_value_count(field);
			bool used = (m < DC && field < DC) || field == m || (m == XY && field == AMP);
			assert(lesson_output_changed(&before, &next) == used);
		}
	}
}

static void check_drift_sine(const uint16_t *samples, unsigned int count, double vpp,
			     unsigned int vref_mv)
{
	/* Phase zero ends each circular table and primes the first conversion. */
	int previous = samples[count - 1];
	assert(previous == expected_code(0.75, vref_mv));
	for (unsigned int i = 0; i < count; ++i) {
		double angle = 2 * acos(-1) * (i + 1) / count;
		double volts = 0.75 + vpp * sin(angle) / 2;
		assert(abs(samples[i] - expected_code(volts, vref_mv)) <= 1);
		/* Include wraparound. Limit the blue presets to 5 mV at 1 Vpp. */
		assert(abs(samples[i] - previous) * vref_mv < (count >= 850 ? 5 : 8) * 4096);
		previous = samples[i];
	}
}

static void test_analog(unsigned int vref_mv)
{
	struct lesson s = LESSON_DEFAULT;
	union dac_table table;
	assert(sizeof(table) == 2000);
	static const double swing[] = {0.20, 0.50, 1.00};
	static const unsigned int hz[] = {100, 1000, 10000};
	static const unsigned int rates[] = {100000, 1000000, 1000000};
	for (int shape = 0; shape < 3; ++shape) {
		s.value[SHAPE] = shape;
		for (int amp = 0; amp < 3; ++amp) {
			s.value[AMP] = amp;
			for (int f = 0; f < 3; ++f) {
				s.value[FREQ] = f;
				unsigned int count = lesson_cycle_samples(&s);
				assert(count == rates[f] / hz[f] && count <= MONO_SAMPLES);
				assert(lesson_sample_ticks(&s) == 24000000 / rates[f]);
				assert(24000000 % rates[f] == 0 && rates[f] <= DAC_MAX_RATE);
				memset(&table, 0xff, sizeof(table));
				uint32_t first = lesson_fill_cycle(&s, &table, vref_mv);
				uint32_t last = table.mono[count - 1];
				assert(first == ((last << 16) | last));
				for (unsigned int i = count; i < MONO_SAMPLES; ++i) {
					assert(table.mono[i] == UINT16_MAX);
				}
				for (unsigned int i = 0; i < count; ++i) {
					double angle = 2 * acos(-1) * i / count;
					double wave[] = {sin(angle), i < count / 2 ? 1 : -1,
							 2 * asin(sin(angle)) / acos(-1)};
					int code = table.mono[i ? i - 1 : count - 1];
					double volts = 0.75 + swing[amp] * wave[shape] / 2;
					assert(abs(code - expected_code(volts, vref_mv)) <= 1);
				}
			}
		}
	}
	for (int v = 0; v < 3; ++v) {
		static const double dc[] = {0.25, 0.50, 1.00};
		s.mode = DC;
		s.value[DC] = v;
		assert(lesson_cycle_samples(&s) == 1 && lesson_sample_ticks(&s) == 0);
		uint32_t target = expected_code(dc[v], vref_mv);
		assert(lesson_fill_cycle(&s, NULL, vref_mv) == ((target << 16) | target));
		s.mode = XY; /* Shape and frequency were left at triangle and 10 kHz. */
		s.value[XY] = v;
		assert(lesson_sample_ticks(&s) == 48 && lesson_cycle_samples(&s) == 500);
		for (int amp = 0; amp < 3; ++amp) {
			s.value[AMP] = amp;
			uint32_t first = lesson_fill_cycle(&s, &table, vref_mv);
			assert(first == table.samples[XY_SAMPLES - 1]);
			for (int i = 0; i < XY_SAMPLES; ++i) {
				uint32_t pair = table.samples[i];
				double angle = 2 * acos(-1) * (i + 1) / XY_SAMPLES;
				double volts = 0.75 + swing[amp] * sin(angle) / 2;
				int b = (i + v * XY_SAMPLES / 4) % XY_SAMPLES;
				assert(abs((int)(pair >> 16) - expected_code(volts, vref_mv)) <= 1);
				assert((pair & 0xffff) == (table.samples[b] >> 16));
			}
		}
	}

	s.mode = XY;
	s.value[XY] = XY_DRIFT;
	/* The original one-turn-per-second waveform remains available via "drift 1". */
	assert(lesson_tune(&s, XY, 1000));
	assert(lesson_cycle_samples(&s) == 500 && lesson_sample_ticks(&s) == 48);
	assert(s.drift.samples == 444 && s.drift.ticks == 54 && s.drift.cycles == 1);
	/* In 999 ms at 24 MHz, A completes 999 cycles and B completes 1,000. */
	unsigned int beat_ticks = 24000 * 999;
	assert(999 * XY_SAMPLES * lesson_sample_ticks(&s) == beat_ticks);
	assert(1000 * s.drift.samples * s.drift.ticks == beat_ticks);
	for (int amp = 0; amp < 3; ++amp) {
		s.value[AMP] = amp;
		memset(&table, 0xff, sizeof(table));
		uint32_t first = lesson_fill_cycle(&s, &table, vref_mv);
		uint32_t center = expected_code(0.75, vref_mv);
		assert(first == ((center << 16) | center));
		check_drift_sine(table.drift.a, XY_SAMPLES, swing[amp], vref_mv);
		check_drift_sine(table.drift.b, s.drift.samples, swing[amp], vref_mv);
	}
}

static void test_frequency(void)
{
	struct lesson s = LESSON_DEFAULT;
	s.mode = FREQ;
	assert(FREQ_MAX_HZ == 250000);
	assert(!lesson_tune(&s, FREQ, 250001));
	assert(!lesson_tune(&s, AMP, 100));
	for (unsigned int hz = 1; hz <= FREQ_MAX_HZ; ++hz) {
		assert(lesson_tune(&s, FREQ, hz));
		assert(s.freq.requested == hz);
		unsigned int n = lesson_cycle_samples(&s);
		unsigned int ticks = lesson_sample_ticks(&s);
		unsigned int cycles = s.freq.cycles;
		assert(n % 2 == 0 && cycles % 2 == 1 && n >= 4 * cycles && n <= MONO_SAMPLES);
		if (hz <= 10000) {
			assert(cycles == 1 && n % 4 == 0 && n >= 32);
		}
		assert(ticks >= 24 && ticks <= 65535);
		double actual = 24000000.0 * cycles / (n * ticks);
		assert(fabs(actual - hz) < hz * 0.004);
		assert(lesson_nominal_millihz(&s.freq) == lround(1000 * actual));
	}
	assert(s.freq.samples == 4 && s.freq.ticks == 24 && s.freq.cycles == 1);
	assert(lesson_nominal_millihz(&s.freq) == 250000000);
	assert(lesson_tune(&s, FREQ, 1234));
	assert(lesson_nominal_millihz(&s.freq) == 1234060);
	assert(lesson_blue_value(&s) && lesson_value_pixel(&s) == 1);
	assert(s.freq.samples == 748 && s.freq.ticks == 26);
	struct lesson saved = s;
	assert(lesson_tune(&saved, FREQ, 0));
	assert(lesson_output_changed(&s, &saved));
	assert(saved.value[FREQ] == 1 && lesson_sample_ticks(&saved) == 24);
	lesson_next_value(&s);
	assert(!s.freq.requested && s.value[FREQ] == 2 && lesson_cycle_samples(&s) == 100);
}

static void test_tuned_samples(void)
{
	/* Whole quadrants, fractional quadrants, multiple cycles and the four-point limit. */
	static const unsigned int rates[] = {1234, 100000, 123456, 240000, 250000};
	struct lesson s = LESSON_DEFAULT;
	union dac_table table;
	for (size_t r = 0; r < sizeof(rates) / sizeof(rates[0]); ++r) {
		assert(lesson_tune(&s, FREQ, rates[r]));
		unsigned int n = s.freq.samples;
		if (rates[r] == 123456) {
			assert(s.freq.cycles > 1);
		}
		for (int shape = 0; shape < 3; ++shape) {
			s.value[SHAPE] = shape;
			memset(&table, 0xff, sizeof(table));
			uint32_t first = lesson_fill_cycle(&s, &table, 3447);
			assert(first == table.mono[n - 1] * 0x10001u);
			assert(n == MONO_SAMPLES || table.mono[n] == UINT16_MAX);
			for (unsigned int i = 1; i <= n; ++i) {
				unsigned int phase = i * s.freq.cycles % n;
				double angle = 2 * acos(-1) * phase / n;
				double wave[] = {sin(angle), phase < n / 2 ? 1 : -1,
						 2 * asin(sin(angle)) / acos(-1)};
				int code = expected_code(0.75 + 0.5 * wave[shape], 3447);
				assert(abs(table.mono[i - 1] - code) <= 1);
			}
		}
	}
}

static void test_drift_presets(void)
{
	static const unsigned int requested[] = {100, 300, 500};
	static const unsigned int nominal[] = {84, 251, 502};
	static const double swing[] = {0.20, 0.50, 1.00};
	struct lesson s = LESSON_DEFAULT;
	s.mode = XY;
	lesson_set_value(&s, XY, 2);
	for (unsigned int i = 0; i < 3; ++i) {
		struct lesson last = s;
		lesson_next_value(&s);
		assert(lesson_output_changed(&last, &s));
		assert(!s.drift.requested && lesson_is_xy_drift(&s));
		const struct tuning *preset = lesson_drift(&s);
		assert(preset->requested == requested[i]);
		assert(preset->flash_a && preset->cycles == 1);
		assert(lesson_cycle_samples(&s) == 998 && lesson_sample_ticks(&s) == 24);
		assert(preset->samples >= 850 && preset->samples <= MONO_SAMPLES);
		assert(preset->ticks >= 24 && preset->ticks <= 28);
		double a_hz = 24000000.0 / (lesson_cycle_samples(&s) * lesson_sample_ticks(&s));
		double b_hz = 24000000.0 / (preset->samples * preset->ticks);
		assert(lesson_beat_millihz(preset) == nominal[i]);
		assert(lround(1000 * (b_hz - a_hz)) == nominal[i]);
		for (unsigned int amp = 0; amp < VALUE_COUNT; ++amp) {
			s.value[AMP] = amp;
			union dac_table table;
			memset(&table, 0xff, sizeof(table));
			uint32_t first = lesson_fill_cycle(&s, &table, 3447);
			assert(first == expected_code(0.75, 3447) * 0x10001u);
			check_drift_sine(drift_sines[amp], DRIFT_A_SAMPLES, swing[amp], 3447);
			check_drift_sine(table.mono, preset->samples, swing[amp], 3447);
			assert(preset->samples == MONO_SAMPLES || table.mono[preset->samples] == UINT16_MAX);
		}
		struct lesson manual = s;
		assert(lesson_tune(&manual, XY, requested[i]));
		assert(!lesson_output_changed(&s, &manual));
		union dac_table a = {0}, b = {0};
		assert(lesson_fill_cycle(&s, &a, 3447) == lesson_fill_cycle(&manual, &b, 3447));
		assert(memcmp(&a, &b, sizeof(a)) == 0);
		assert(lesson_tune(&s, XY, 250));
		assert(lesson_tune(&s, XY, 0) && lesson_drift(&s) == preset);
		assert(lesson_tune(&s, XY, 250));
	}
	lesson_next_value(&s);
	assert(s.value[XY] == 0 && !s.drift.requested && !lesson_blue_value(&s));
}

static void test_drift_tuning(void)
{
	struct lesson s = LESSON_DEFAULT;
	assert(lesson_tune(&s, FREQ, 1234));
	s.mode = XY;
	struct lesson before = s;
	assert(!lesson_tune(&s, XY, 49) && !lesson_tune(&s, XY, 20001));
	assert(lesson_tune(&s, XY, 250));
	assert(!lesson_output_changed(&before, &s));
	s.value[XY] = before.value[XY] = XY_DRIFT;
	assert(lesson_output_changed(&before, &s));
	assert(lesson_nominal_millihz(&s.drift) == 1000250);
	struct lesson nearby = s;
	assert(lesson_tune(&nearby, XY, 251));
	assert(!lesson_output_changed(&s, &nearby));
	unsigned int seen = 0;
	for (unsigned int beat = 50; beat <= 20000; ++beat) {
		assert(lesson_tune(&s, XY, beat));
		unsigned int n = s.drift.samples;
		unsigned int k = s.drift.cycles;
		assert(abs((int)lesson_beat_millihz(&s.drift) - (int)beat) <= 86);
		if (s.drift.flash_a) {
			assert(beat == 100 || beat == 300 || beat == 500);
			continue; /* Covered with all amplitudes in test_drift_presets. */
		}
		assert(lesson_cycle_samples(&s) == 500 && lesson_sample_ticks(&s) == 48);
		assert(k >= 1 && k <= 3 && n <= XY_SAMPLES && n >= k * 128);
		assert(s.drift.ticks >= 24);
		double b = 24000000.0 * k / (n * s.drift.ticks);
		assert(b > 1000 && fabs((b - 1000) * 1000 - beat) < 86);
		assert(lesson_nominal_millihz(&s.drift) == lround(1000 * b));
		if (seen & (1u << k)) {
			continue;
		}
		seen |= 1u << k;
		union dac_table table;
		memset(&table, 0xff, sizeof(table));
		uint32_t first = lesson_fill_cycle(&s, &table, 3447);
		assert(first == expected_code(0.75, 3447) * 0x10001u);
		check_drift_sine(table.drift.a, XY_SAMPLES, 1.0, 3447);
		for (unsigned int i = 0; i < n; ++i) {
			double angle = 2 * acos(-1) * k * (i + 1) / n;
			int code = expected_code(0.75 + 0.5 * sin(angle), 3447);
			assert(abs(table.drift.b[i] - code) <= 1);
		}
		assert(n == XY_SAMPLES || table.drift.b[n] == UINT16_MAX);
	}
	assert(seen == 0x0e);
	assert(lesson_tune(&s, XY, 0));
	assert(!lesson_output_changed(&before, &s));
	assert(lesson_beat_millihz(lesson_drift(&s)) == 84);
	s.mode = AMP;
	assert(lesson_sample_ticks(&s) == 26 && lesson_cycle_samples(&s) == 748);
}

static void test_triggers(void)
{
	uint8_t a[RARE_PERIODS], b[RARE_PERIODS];
	for (int v = 0; v < 3; ++v) {
		unsigned int count = trigger_sequence(v, a, b);
		if (v == 1) {
			assert(count == 3 && a[0] == 10 && a[1] == 40 && a[2] == 80);
			assert(b[0] == 10 && b[1] == 0 && b[2] == 0);
		} else {
			assert(count == 1000);
			for (unsigned int i = 0; i < 999; ++i) {
				assert(a[i] == 50 && b[i] == 0);
			}
			assert(a[999] == (v == 0 ? 2 : 0) && b[999] == 10);
		}
	}
}

int main(void)
{
	test_panel();
	test_edits_during_playback();
	test_analog(3000);
	test_analog(3447);
	test_analog(3600);
	test_frequency();
	test_tuned_samples();
	test_drift_presets();
	test_drift_tuning();
	test_triggers();
	puts("Panel, presets, variable frequency, XY phase and drift, and triggers passed.");
	return 0;
}
