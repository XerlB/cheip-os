#!/usr/bin/env python3
"""Make msm_serial_bt.c (a test copy of the kernel's msm_serial.c) from the
kernel tree: python3 mk-msm-serial-bt.py <linux-tree> > msm_serial_bt.c

The copy differs from msm_serial.c only here (the kernel file is GPL, the copy
is not stored in git):
  - platform driver "msm_serial_bt", tty "ttyBTM0", no console, matches the
    plain "qcom,msm-uartdm" node of the default device tree and forces
    UARTDM v1.3 and one clock;
  - the clock rate is chosen and set by the UART1DM "speed" table through
    PCOM_CLK_REGIME_SEC_SEL_SPEED, the same table and calls as kernel patch
    0074 (clks-qsd8250.c), instead of clk_round_rate() / dev_pm_opp_set_rate().
"""
import sys

s = open(sys.argv[1] + "/drivers/tty/serial/msm_serial.c").read()


def sub(old, new, count=1):
    global s
    assert old in s, old
    s = s.replace(old, new, count)


sub('#include <linux/of_device.h>\n', r'''#include <linux/of_device.h>
#include <linux/mach-msm/msm-proc_comm.h>

/* test copy: no console, no early console, no poll */
#undef CONFIG_SERIAL_MSM_CONSOLE
#undef CONFIG_CONSOLE_POLL

static const unsigned long hd2_uart_rates[] = {
	3840000, 7372800, 7680000, 14745600, 15360000, 16000000, 24000000, 32000000,
	40000000, 48000000, 51200000, 56000000, 58982400, 61440000, 64000000,
};
#define HD2_UART_CLK_ID 78

static unsigned int hd2_pick(unsigned long rate)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(hd2_uart_rates) - 1; i++)
		if (rate <= hd2_uart_rates[i])
			break;
	return i;
}

static unsigned long hd2_round(unsigned long rate)
{
	return hd2_uart_rates[hd2_pick(rate)];
}

static void hd2_set_rate(unsigned long rate)
{
	unsigned int id = HD2_UART_CLK_ID, speed;
	int r;

	if (!rate)
		return;
	speed = hd2_pick(rate) + 1;
	r = msm_proc_comm(PCOM_CLK_REGIME_SEC_SEL_SPEED, &id, &speed);
	pr_info("msm_serial_bt: uart clock speed %u (%lu Hz) -> %d\n", speed,
		hd2_uart_rates[speed - 1], r);
}
''')
sub('clk_round_rate(msm_port->clk, 16 * baud)', 'hd2_round(16 * baud)')
sub('clk_round_rate(msm_port->clk, old + 1)', 'hd2_round(old + 1)')
s = s.replace('dev_pm_opp_set_rate(port->dev, rate);', 'hd2_set_rate(rate);')
s = s.replace('dev_pm_opp_set_rate(port->dev, port->uartclk);', 'hd2_set_rate(port->uartclk);')
s = s.replace('dev_pm_opp_set_rate(port->dev, 0);', '')
sub('''	id = of_match_device(msm_uartdm_table, &pdev->dev);
	if (id)
		msm_port->is_uartdm = (unsigned long)id->data;
	else
		msm_port->is_uartdm = 0;
''', '	msm_port->is_uartdm = UARTDM_1P3;\n')
sub('''	if (msm_port->is_uartdm) {
		msm_port->pclk = devm_clk_get(&pdev->dev, "iface");
		if (IS_ERR(msm_port->pclk))
			return PTR_ERR(msm_port->pclk);
	}

	ret = devm_pm_opp_set_clkname(&pdev->dev, "core");
	if (ret)
		return ret;

	/* OPP table is optional */
	ret = devm_pm_opp_of_add_table(&pdev->dev);
	if (ret && ret != -ENODEV)
		return dev_err_probe(&pdev->dev, ret, "invalid OPP table\\n");

	port->uartclk = clk_get_rate(msm_port->clk);
''', '	msm_port->pclk = NULL;\n	port->uartclk = 7372800;\n')
sub('.driver_name = "msm_serial",', '.driver_name = "msm_serial_bt",')
sub('.dev_name = "ttyMSM",', '.dev_name = "ttyBTM",')
sub('''		.name = "msm_serial",
		.pm =''', '''		.name = "msm_serial_bt",
		.pm =''')
sub('''	{ .compatible = "qcom,msm-uart" },
	{ .compatible = "qcom,msm-uartdm" },''', '	{ .compatible = "qcom,msm-uartdm" },')
sub('static const struct of_device_id msm_uartdm_table[]', 'static const struct of_device_id __maybe_unused msm_uartdm_table[]')
sys.stdout.write(s)
