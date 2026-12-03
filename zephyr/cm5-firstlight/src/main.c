/*
 * AeroNode CM5 first light — Zephyr bring-up probe for a spare CM5.
 *
 * Proves, in order: the Pi firmware loaded zephyr.bin; the console UART works
 * (on the swd build that UART is on RP1, so RP1 is up over PCIe); the timer
 * runs; the ACT LED (led0) toggles. Leaves an interactive shell on the console
 * for `device list`, `pcie ls`, `kernel threads`, `gpio ...`.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/printk.h>

#if DT_NODE_EXISTS(DT_ALIAS(led0))
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
#define HAVE_LED 1
#else
#define HAVE_LED 0
#endif

#define CONSOLE_NODE DT_CHOSEN(zephyr_console)

int main(void)
{
	bool led_ok = false;

	printk("\n=== AeroNode CM5 first light ===\n");
	printk("board   : %s\n", CONFIG_BOARD_TARGET);
	printk("console : %s\n", DT_NODE_FULL_NAME(CONSOLE_NODE));
	printk("cpus    : %d (SMP %s)\n", arch_num_cpus(),
	       IS_ENABLED(CONFIG_SMP) ? "on" : "off");
	printk("timer   : %u Hz cycle counter\n", sys_clock_hw_cycles_per_sec());

#if HAVE_LED
	if (gpio_is_ready_dt(&led) &&
	    gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE) == 0) {
		led_ok = true;
	}
#endif
	printk("led0    : %s\n", led_ok ? "ok (ACT should blink 1 Hz)" : "not available");
	printk("shell   : try 'device list', 'pcie ls', 'kernel threads'\n\n");

	uint32_t n = 0;

	while (1) {
#if HAVE_LED
		if (led_ok) {
			gpio_pin_toggle_dt(&led);
		}
#endif
		/* Heartbeat every 5 s (10 × 500 ms) so a late-attached terminal still sees life. */
		if ((n++ % 10) == 0) {
			printk("[firstlight] up %lld s\n", k_uptime_get() / 1000);
		}
		k_msleep(500);
	}
	return 0;
}
