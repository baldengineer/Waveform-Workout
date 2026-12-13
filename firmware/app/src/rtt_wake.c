/* SPDX-License-Identifier: MIT */
#include <SEGGER_RTT.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/interrupt_controller/intc_exti_stm32.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell_rtt.h>

#define RX_IDLE K_SECONDS(1)
#define RX_PERIOD K_MSEC(CONFIG_SHELL_RTT_RX_POLL_PERIOD)

static const struct gpio_dt_spec swdio =
	GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), swdio_gpios);
static struct gpio_callback swdio_cb;
static struct k_timer *rx_timer;
static shell_transport_handler_t shell_event;
static uint32_t stopped_at;
static struct rtt_wake_stats {
	uint32_t wakes;
	uint32_t last_idle_ms;
	uint32_t idle_polls;
	int error;
} stats;

static void stop_polling(struct k_timer *timer);
static K_TIMER_DEFINE(idle_timer, stop_polling, NULL);

static void disarm_swdio(void)
{
	/* Disable the trigger, not the shared EXTI4_15 IRQ. Discard any
	 * additional edge latched before we could disable the trigger.
	 */
	gpio_pin_interrupt_configure_dt(&swdio, GPIO_INT_DISABLE);
	stm32_exti_clear_pending(swdio.pin);
}

static void swdio_activity(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	disarm_swdio();
	stats.wakes++;
	stats.last_idle_ms = k_uptime_get_32() - stopped_at;
	stats.idle_polls += k_timer_status_get(rx_timer);
	k_timer_start(rx_timer, RX_PERIOD, RX_PERIOD);
	k_timer_start(&idle_timer, RX_IDLE, K_NO_WAIT);
}

static void stop_polling(struct k_timer *timer)
{
	/* A probe can write RAM even with CPU interrupts locked. Arm EXTI
	 * before checking the ring so an incoming command cannot be stranded.
	 * Never change the pin mode or pull on the live debug interface.
	 */
	unsigned int key = irq_lock();

	stats.error = gpio_pin_interrupt_configure_dt(&swdio, GPIO_INT_EDGE_FALLING);
	if (!stats.error) {
		if (SEGGER_RTT_HasData(CONFIG_SHELL_BACKEND_RTT_BUFFER)) {
			disarm_swdio();
			k_timer_start(timer, RX_IDLE, K_NO_WAIT);
		} else {
			k_timer_stop(rx_timer);
			/* Clear the active poll count. The next read is just before restart. */
			(void)k_timer_status_get(rx_timer);
			stopped_at = k_uptime_get_32();
		}
	}
	irq_unlock(key);
}

static void rtt_event(enum shell_transport_evt event, void *context)
{
	if (event == SHELL_TRANSPORT_EVT_RX_RDY && !stats.error) {
		k_timer_start(&idle_timer, RX_IDLE, K_NO_WAIT);
	}
	shell_event(event, context);
}

static int rtt_wake_init(void)
{
	/* Zephyr 4.5 initializes the RTT transport at POST_KERNEL. Keep its
	 * receiver and forward its events, extending the window on input.
	 * If EXTI is unavailable, leave normal polling in place.
	 */
	struct shell_rtt *rtt = shell_backend_rtt_get_ptr()->iface->ctx;

	gpio_init_callback(&swdio_cb, swdio_activity, BIT(swdio.pin));
	stats.error = gpio_is_ready_dt(&swdio) ? gpio_add_callback(swdio.port, &swdio_cb) : -ENODEV;
	if (!stats.error) {
		unsigned int key = irq_lock();

		rx_timer = &rtt->timer;
		shell_event = rtt->handler;
		rtt->handler = rtt_event;
		k_timer_start(&idle_timer, RX_IDLE, K_NO_WAIT);
		irq_unlock(key);
	}
	return 0;
}
SYS_INIT(rtt_wake_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

static int cmd_rtt_status(const struct shell *sh, size_t argc, char **argv)
{
	unsigned int key = irq_lock();
	struct rtt_wake_stats snapshot = stats;

	irq_unlock(key);
	shell_print(sh, "SWDIO wakes %u, last idle %u ms, idle polls %u, EXTI error %d",
		    snapshot.wakes, snapshot.last_idle_ms, snapshot.idle_polls, snapshot.error);
	return 0;
}
SHELL_CMD_ARG_REGISTER(rtt_status, NULL, "Show RTT polling and SWDIO wake statistics.",
		       cmd_rtt_status, 1, 0);
