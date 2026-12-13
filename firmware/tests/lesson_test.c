/* SPDX-License-Identifier: MIT */
#include "lesson.h"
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
		unsigned int count = m == XY ? 4 : 3;
		assert((int)s.mode == m);
		assert(lesson_mode_pixel(&s) == (unsigned)pixels[m]);
		assert(lesson_value_count(m) == count);
		for (unsigned int i = 0; i < count; ++i) {
			unsigned int v = (initial[m] + i) % count;
			assert(s.value[m] == v);
			assert(lesson_is_xy_drift(&s) == (m == XY && v == XY_DRIFT));
			assert(lesson_value_pixel(&s) == (v == XY_DRIFT ? 1 : 2 - v));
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
		/* Even at 1 Vpp, keep each step below 8 mV including wraparound. */
		assert(abs(samples[i] - previous) * vref_mv < 8 * 4096);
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
				assert(lesson_sample_rate(&s) == rates[f]);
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
		assert(lesson_cycle_samples(&s) == 1 && lesson_sample_rate(&s) == 0);
		uint32_t target = expected_code(dc[v], vref_mv);
		assert(lesson_fill_cycle(&s, NULL, vref_mv) == ((target << 16) | target));
		s.mode = XY; /* Shape and frequency were left at triangle and 10 kHz. */
		s.value[XY] = v;
		assert(lesson_sample_rate(&s) == 500000 && lesson_cycle_samples(&s) == 500);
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
	assert(lesson_cycle_samples(&s) == 500 && lesson_sample_rate(&s) == 500000);
	assert(XY_DRIFT_B_SAMPLES == 444 && XY_DRIFT_B_TICKS == 54);
	/* In 999 ms at 24 MHz, A completes 999 cycles and B completes 1,000. */
	unsigned int beat_ticks = 24000 * 999;
	assert(999 * XY_SAMPLES * (24000000 / lesson_sample_rate(&s)) == beat_ticks);
	assert(1000 * XY_DRIFT_B_SAMPLES * XY_DRIFT_B_TICKS == beat_ticks);
	for (int amp = 0; amp < 3; ++amp) {
		s.value[AMP] = amp;
		memset(&table, 0xff, sizeof(table));
		uint32_t first = lesson_fill_cycle(&s, &table, vref_mv);
		uint32_t center = expected_code(0.75, vref_mv);
		assert(first == ((center << 16) | center));
		check_drift_sine(table.drift.a, XY_SAMPLES, swing[amp], vref_mv);
		check_drift_sine(table.drift.b, XY_DRIFT_B_SAMPLES, swing[amp], vref_mv);
	}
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
	test_triggers();
	puts("Front panel, analog presets, XY phase and drift, and trigger sequences passed.");
	return 0;
}
