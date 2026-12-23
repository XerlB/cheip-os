// SPDX-License-Identifier: GPL-2.0
/*
 * Throw-away test module for the HTC HD2 Bluetooth UART (UART1DM).
 * It does by hand what the missing device tree nodes would do:
 *  - TLMM function 2 on GPIO 43..46 (RTS, CTS, RX, TX) through the modem,
 *  - enable the UART1DM clock regime (78),
 *  - optional read-only queries of the clock state.
 * rmmod puts the four pins back to GPIO inputs (clock stays on).
 */
#include <linux/module.h>
#include <linux/delay.h>
#include <linux/mach-msm/msm-proc_comm.h>

static int clkid = 78;
module_param(clkid, int, 0444);
static int do_pins = 1;
module_param(do_pins, int, 0444);
static int do_clk = 1;
module_param(do_clk, int, 0444);
static int allin;
module_param(allin, int, 0444);
static int query = 1;
module_param(query, int, 0444);

static int speed_set(const char *val, const struct kernel_param *kp)
{
	unsigned d1 = clkid, d2;
	int r, sp;

	if (kstrtoint(val, 0, &sp))
		return -EINVAL;
	d2 = sp;
	r = msm_proc_comm(PCOM_CLK_REGIME_SEC_SEL_SPEED, &d1, &d2);
	pr_info("hd2bt: SEL_SPEED(%d, %d) -> %d d1=%u d2=%u\n", clkid, sp, r, d1, d2);
	return r ? -EIO : 0;
}
static const struct kernel_param_ops speed_ops = { .set = speed_set };
module_param_cb(speed, &speed_ops, NULL, 0200);

static int cycle_set(const char *val, const struct kernel_param *kp)
{
	int r1 = pcom_clock_disable(clkid), r2;

	msleep(50);
	r2 = pcom_clock_enable(clkid);
	pr_info("hd2bt: regime %d disable -> %d, enable -> %d\n", clkid, r1, r2);
	return 0;
}
static const struct kernel_param_ops cycle_ops = { .set = cycle_set };
module_param_cb(cycle, &cycle_ops, NULL, 0200);

static const struct { unsigned gpio, dir; } pin[] = {
	{ 43, GPIO_OUTPUT }, /* RTS */
	{ 44, GPIO_INPUT },  /* CTS */
	{ 45, GPIO_INPUT },  /* RX  */
	{ 46, GPIO_OUTPUT }, /* TX  */
};

static int __init init(void)
{
	int i, r;
	unsigned d1, d2;

	if (!is_pcom_probed())
		return -ENODEV;

	if (do_pins)
		for (i = 0; i < 4; i++) {
			r = pcom_gpio_tlmm_config(PCOM_GPIO_CFG(pin[i].gpio, 2, allin ? GPIO_INPUT : pin[i].dir,
						GPIO_PULL_UP, GPIO_8MA), GPIO_ENABLE);
			pr_info("hd2bt: gpio %u func2 -> %d\n", pin[i].gpio, r);
		}
	if (do_clk) {
		r = pcom_clock_enable(clkid);
		pr_info("hd2bt: clock regime %d enable -> %d\n", clkid, r);
	}
	if (query) {
		d1 = clkid; d2 = 0;
		r = msm_proc_comm(PCOM_CLK_REGIME_SEC_IS_ON, &d1, &d2);
		pr_info("hd2bt: SEC_IS_ON(%d) -> %d d1=%u d2=%u\n", clkid, r, d1, d2);
		d1 = clkid; d2 = 0;
		r = msm_proc_comm(PCOM_CLK_REGIME_SEC_MSM_GET_CLK_FREQ_KHZ, &d1, &d2);
		pr_info("hd2bt: SEC_GET_FREQ_KHZ(%d) -> %d d1=%u d2=%u\n", clkid, r, d1, d2);
		d1 = 34; d2 = 0;
		r = msm_proc_comm(PCOM_CLKCTL_RPC_RATE, &d1, &d2);
		pr_info("hd2bt: RPC_RATE(34) -> %d d1=%u d2=%u\n", r, d1, d2);
	}
	return 0;
}

static void __exit fini(void)
{
	int i;

	if (do_pins)
		for (i = 0; i < 4; i++)
			pcom_gpio_tlmm_config(PCOM_GPIO_CFG(pin[i].gpio, 0, GPIO_INPUT,
						GPIO_NO_PULL, GPIO_2MA), GPIO_ENABLE);
	pr_info("hd2bt: pins released\n");
}

module_init(init);
module_exit(fini);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("HD2 BT UART bring-up test");
