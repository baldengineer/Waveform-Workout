/* SPDX-License-Identifier: MIT */
#include "outputs.h"
#include <zephyr/drivers/dac.h>
#include <zephyr/drivers/dma.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <stm32_ll_bus.h>
#include <stm32_ll_dac.h>
#include <stm32_ll_dma.h>
#include <stm32_ll_tim.h>

#define USER DT_PATH(zephyr_user)
#define DAC_NODE DT_NODELABEL(dac1)
#define DAC_DMA ((DMA_TypeDef *)DT_REG_ADDR(DT_DMAS_CTLR_BY_NAME(DAC_NODE, dual)))
#define MARKER_TIMER DT_NODELABEL(timers2)
#define TIMER_HZ DT_PROP(DT_NODELABEL(rcc), clock_frequency)
BUILD_ASSERT(DT_PROP(DT_NODELABEL(rcc), apb1_prescaler) == 1 &&
	     DT_PROP(DT_NODELABEL(rcc), apb2_prescaler) == 1);
BUILD_ASSERT(TIMER_HZ % DAC_MAX_RATE == 0 && TIMER_HZ % (100 * MONO_SAMPLES) == 0);
BUILD_ASSERT(TIMER_HZ % (XY_BASE_HZ * XY_SAMPLES) == 0);
BUILD_ASSERT(TIMER_HZ % (XY_BASE_HZ * XY_DRIFT_CYCLE_SAMPLES) == 0);

static const struct gpio_dt_spec selectors[] = {
	GPIO_DT_SPEC_GET(USER, a_select_gpios), GPIO_DT_SPEC_GET(USER, b_select_gpios)
};
static const struct dac_dt_spec dac_a = DAC_DT_SPEC_GET_BY_NAME(USER, dac_a);
static const struct dac_dt_spec dac_b = DAC_DT_SPEC_GET_BY_NAME(USER, dac_b);
PINCTRL_DT_DEFINE(DT_NODELABEL(pwm_a));
PINCTRL_DT_DEFINE(DT_NODELABEL(pwm_b));

struct dma_stream {
	const struct device *device;
	uint8_t channel;
	uint8_t slot;
};
#define DMA_STREAM(node, name) { DEVICE_DT_GET(DT_DMAS_CTLR_BY_NAME(node, name)), \
	DT_DMAS_CELL_BY_NAME(node, name, channel), DT_DMAS_CELL_BY_NAME(node, name, slot) }
static const struct dma_stream analog = DMA_STREAM(DAC_NODE, dual);
static const struct dma_stream output_a = DMA_STREAM(DAC_NODE, output_a);
static const struct dma_stream pulse = DMA_STREAM(MARKER_TIMER, pulse);
static const struct dma_stream marker = DMA_STREAM(MARKER_TIMER, marker);
/* TRIG and analog playback are mutually exclusive. outputs_idle stops
 * their shared DMA channel once, via marker.
 */
BUILD_ASSERT(DT_DMAS_CELL_BY_NAME(DAC_NODE, output_a, channel) ==
	     DT_DMAS_CELL_BY_NAME(MARKER_TIMER, marker, channel));

/* outputs_idle() stops DMA before a new lesson reuses this storage. */
BUILD_ASSERT(TRIGGER_PERIOD_US <= UINT8_MAX);
/* Two 10 ms halves at 24 ksample/s leave 80 bytes for drift state. */
enum { DRIFT_HALF_SAMPLES = XY_DRIFT_CYCLE_SAMPLES * 10 };
static union {
	union dac_table dac;
	struct {
		uint32_t samples[2 * DRIFT_HALF_SAMPLES];
		struct xy_drift state;
	} drift;
	struct {
		uint8_t pulse_us[RARE_PERIODS];
		uint8_t marker_us[RARE_PERIODS];
	} trigger;
} tables;
BUILD_ASSERT(sizeof(tables.drift.samples) <= sizeof(tables.dac));

static int start_dma(const struct dma_stream *stream, const void *table, unsigned int count,
		     size_t memory_width, size_t peripheral_width, volatile uint32_t *destination,
		     dma_callback_t callback)
{
	struct dma_block_config block = {
		.source_address = (uintptr_t)table, .dest_address = (uintptr_t)destination,
		.source_addr_adj = DMA_ADDR_ADJ_INCREMENT, .dest_addr_adj = DMA_ADDR_ADJ_NO_CHANGE,
		.source_reload_en = true, .dest_reload_en = true,
		/* Zephyr's STM32 driver divides the TX block size by the peripheral width
		 * to obtain CNDTR, the number of timer or DAC transfers.
		 */
		.block_size = count * peripheral_width,
	};
	struct dma_config config = {
		.dma_slot = stream->slot, .channel_direction = MEMORY_TO_PERIPHERAL,
		.channel_priority = 2, .cyclic = true, .block_count = 1, .head_block = &block,
		.source_data_size = memory_width, .dest_data_size = peripheral_width,
		.source_burst_length = 1, .dest_burst_length = 1,
		.dma_callback = callback,
	};
	int rc = dma_config(stream->device, stream->channel, &config);
	return rc ? rc : dma_start(stream->device, stream->channel);
}

static int select_analog(bool enable)
{
	for (size_t i = 0; i < ARRAY_SIZE(selectors); ++i) {
		int rc = gpio_pin_set_dt(&selectors[i], enable);
		if (rc) {
			return rc;
		}
	}
	return 0;
}

void outputs_idle(void)
{
	/* A previous lesson may have gated either timer bank or the DAC. */
	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM6 | LL_APB1_GRP1_PERIPH_TIM2 |
				 LL_APB1_GRP1_PERIPH_DAC1);
	LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_TIM21);
	TIM6->CR1 = 0;
	DAC1->CR &= ~(DAC_CR_DMAEN1 | DAC_CR_DMAEN2);
	TIM2->DIER = 0;
	TIM2->CR1 = 0;
	TIM21->CR1 = 0;
	/* Zephyr's STM32 stop path leaves the half-transfer enable bit set. */
	LL_DMA_DisableIT_HT(DAC_DMA, analog.channel);
	dma_stop(analog.device, analog.channel);
	dma_stop(pulse.device, pulse.channel);
	dma_stop(marker.device, marker.channel);

	/* Latch zero duty on both digital paths before routing to them. */
	TIM2->CCR2 = 0;
	TIM21->CCR1 = 0;
	TIM2->EGR = TIM_EGR_UG;
	TIM21->EGR = TIM_EGR_UG;
	select_analog(false);
	DAC1->CR &= ~(DAC_CR_EN1 | DAC_CR_EN2);
	LL_APB1_GRP1_DisableClock(LL_APB1_GRP1_PERIPH_TIM6 | LL_APB1_GRP1_PERIPH_TIM2 |
				  LL_APB1_GRP1_PERIPH_DAC1);
	LL_APB2_GRP1_DisableClock(LL_APB2_GRP1_PERIPH_TIM21);
}

int outputs_init(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(selectors); ++i) {
		if (!gpio_is_ready_dt(&selectors[i])) {
			return -ENODEV;
		}
		int rc = gpio_pin_configure_dt(&selectors[i], GPIO_OUTPUT_INACTIVE);
		if (rc) {
			return rc;
		}
	}
	if (!dac_is_ready_dt(&dac_a) || !dac_is_ready_dt(&dac_b) ||
	    !device_is_ready(analog.device)) {
		return -ENODEV;
	}
	int rc = dac_channel_setup_dt(&dac_a);
	if (rc) {
		return rc;
	}
	rc = dac_channel_setup_dt(&dac_b);
	if (rc) {
		return rc;
	}

	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM6 | LL_APB1_GRP1_PERIPH_TIM2);
	LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_TIM21);
	LL_TIM_SetTriggerOutput(TIM6, LL_TIM_TRGO_UPDATE);
	DAC1->CR |= DAC_CR_TEN1 | DAC_CR_TEN2; /* TSEL = 0 on both: TIM6 TRGO */

	/* 1 us ticks on both counters. TIM2 CEN starts TIM21 through ITR0
	 * (RM0376 table 95). PWM edges are generated by the compare units.
	 */
	TIM2->PSC = TIM21->PSC = TIMER_HZ / 1000000 - 1;
	TIM2->ARR = TIM21->ARR = TRIGGER_PERIOD_US - 1;
	LL_TIM_SetTriggerOutput(TIM2, LL_TIM_TRGO_ENABLE);
	LL_TIM_SetTriggerInput(TIM21, LL_TIM_TS_ITR0);
	LL_TIM_SetSlaveMode(TIM21, LL_TIM_SLAVEMODE_TRIGGER);
	LL_TIM_OC_SetMode(TIM2, LL_TIM_CHANNEL_CH2, LL_TIM_OCMODE_PWM1);
	LL_TIM_OC_SetMode(TIM21, LL_TIM_CHANNEL_CH1, LL_TIM_OCMODE_PWM1);
	LL_TIM_OC_EnablePreload(TIM2, LL_TIM_CHANNEL_CH2);
	LL_TIM_OC_EnablePreload(TIM21, LL_TIM_CHANNEL_CH1);
	TIM2->CCR3 = TIM2->CCR4 = TRIGGER_PERIOD_US / 2;
	/* Only CH2 is muxed to a pad. CH3 and CH4 are internal DMA clocks. */
	TIM2->CCER = TIM_CCER_CC2E | TIM_CCER_CC3E | TIM_CCER_CC4E;
	TIM21->CCER = TIM_CCER_CC1E;
	outputs_idle();
	rc = pinctrl_apply_state(PINCTRL_DT_DEV_CONFIG_GET(DT_NODELABEL(pwm_a)),
				 PINCTRL_STATE_DEFAULT);
	if (rc) {
		return rc;
	}
	return pinctrl_apply_state(PINCTRL_DT_DEV_CONFIG_GET(DT_NODELABEL(pwm_b)),
				   PINCTRL_STATE_DEFAULT);
}

static int start_trigger(uint8_t value)
{
	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM2);
	LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_TIM21);
	uint8_t *pulse_us = tables.trigger.pulse_us;
	uint8_t *marker_us = tables.trigger.marker_us;
	unsigned int count = trigger_sequence(value, pulse_us, marker_us);
	/* DMA zero-extends each byte to a timer compare halfword. */
	int rc = start_dma(&pulse, pulse_us, count, sizeof(*pulse_us), sizeof(uint16_t),
			   &TIM21->CCR1, NULL);
	if (rc) {
		return rc;
	}
	rc = start_dma(&marker, marker_us, count, sizeof(*marker_us), sizeof(uint16_t),
		       &TIM2->CCR2, NULL);
	if (rc) {
		return rc;
	}
	/* Begin with one quiet period. Two internal compares preload the next
	 * widths 50 us before both PWM counters roll over. No per-edge ISR.
	 */
	TIM2->SR = 0;
	TIM2->DIER = TIM_DIER_CC3DE | TIM_DIER_CC4DE;
	LL_TIM_EnableCounter(TIM2);
	return 0;
}

static void refill_drift(const struct device *dev, void *user_data, uint32_t channel, int status)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);
	ARG_UNUSED(channel);

	/* Zephyr's STM32 driver reports the half-transfer interrupt as BLOCK. */
	switch (status) {
	case DMA_STATUS_BLOCK:
		xy_drift_fill(&tables.drift.state, tables.drift.samples, DRIFT_HALF_SAMPLES);
		break;
	case DMA_STATUS_COMPLETE:
		xy_drift_fill(&tables.drift.state, tables.drift.samples + DRIFT_HALF_SAMPLES,
			      DRIFT_HALF_SAMPLES);
		break;
	default:
		TIM6->CR1 = 0;
		DAC1->CR &= ~DAC_CR_DMAEN1;
		break;
	}
}

static int start_analog(const struct lesson *lesson)
{
	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM6 | LL_APB1_GRP1_PERIPH_DAC1);
	DAC1->CR |= DAC_CR_EN1 | DAC_CR_EN2;
	uint32_t *samples = tables.dac.samples;
	unsigned int count, rate;
	bool playback = lesson->mode != DC;
	bool mono = lesson->mode < DC && !IS_ENABLED(CONFIG_WORKOUT_FILTER_TEST);
	dma_callback_t callback = NULL;
	uint32_t first;
	if (IS_ENABLED(CONFIG_WORKOUT_FILTER_TEST)) {
		/* The diagnostic needs only four words of DMA storage. */
		static const uint16_t codes[] = {1457, 1457, 324, 324};
		static uint32_t filter_samples[ARRAY_SIZE(codes)];
		samples = filter_samples;
		count = ARRAY_SIZE(codes);
		rate = DAC_MAX_RATE;
		/* The DMA table starts with phase 1. Phase 0 is primed below. */
		for (unsigned int i = 0; i < count; ++i) {
			uint32_t code = codes[(i + 1) % count];
			samples[i] = (code << 16) | code;
		}
		first = samples[count - 1];
	} else if (lesson_is_xy_drift(lesson)) {
		count = ARRAY_SIZE(tables.drift.samples);
		rate = lesson_sample_rate(lesson);
		samples = tables.drift.samples;
		xy_drift_init(&tables.drift.state, lesson, dac_a.vref_mv);
		xy_drift_fill(&tables.drift.state, &first, 1);
		xy_drift_fill(&tables.drift.state, samples, count);
		callback = refill_drift;
	} else {
		count = lesson_cycle_samples(lesson);
		rate = lesson_sample_rate(lesson);
		first = lesson_fill_cycle(lesson, &tables.dac, dac_a.vref_mv);
	}
	TIM6->ARR = playback ? TIMER_HZ / rate - 1 : 0;
	DAC1->SR = DAC_SR_DMAUDR1 | DAC_SR_DMAUDR2;
	DAC1->DHR12RD = first;
	if (mono) {
		/* Both DACs latch on the same TIM6 event. Each DMA request
		 * zero-extends the same halfword to a full DAC register write.
		 */
		int rc = start_dma(&analog, tables.dac.mono, count, sizeof(uint16_t),
				   sizeof(uint32_t), &DAC1->DHR12R1, NULL);
		if (!rc) {
			rc = start_dma(&output_a, tables.dac.mono, count, sizeof(uint16_t),
				       sizeof(uint32_t), &DAC1->DHR12R2, NULL);
		}
		if (rc) {
			return rc;
		}
		DAC1->CR |= DAC_CR_DMAEN1 | DAC_CR_DMAEN2;
	} else if (playback) {
		int rc = start_dma(&analog, samples, count, sizeof(*samples), sizeof(uint32_t),
				   &DAC1->DHR12RD, callback);
		if (rc) {
			return rc;
		}
		DAC1->CR |= DAC_CR_DMAEN1;
	}
	TIM6->EGR = TIM_EGR_UG; /* Latch phase 0; DMA stages phase 1. */
	k_busy_wait(50); /* DAC startup and external filter settling, verify at TP22/23. */
	int rc = select_analog(true);
	if (!rc && playback) {
		LL_TIM_EnableCounter(TIM6);
	} else {
		LL_APB1_GRP1_DisableClock(LL_APB1_GRP1_PERIPH_TIM6);
	}
	return rc;
}

int outputs_apply(const struct lesson *lesson)
{
	outputs_idle();
	bool trigger = !IS_ENABLED(CONFIG_WORKOUT_FILTER_TEST) && lesson->mode == TRIG;
	int rc = trigger ? start_trigger(lesson->value[TRIG]) : start_analog(lesson);
	if (rc) {
		outputs_idle();
	}
	return rc;
}
