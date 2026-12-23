/*
 * HD2 Bluetooth bring-up test, run on the phone as root.
 * Drives UART1DM (0xa0200000) directly through /dev/mem in PIO mode, exactly
 * as drivers/tty/serial/msm_serial.c does for UARTDM v1.3, and the BCM4329
 * power pins through /dev/gpiochip0.  Needs hd2btprobe.ko first (pin mux and
 * clock regime 78).  Nothing is written outside the UART1DM block.
 *
 *   bttest status
 *   bttest measure            time 256 bytes at each CSR divider (no chip needed)
 *   bttest power on|off|cycle hold GPIO 128/146/57, stays running until killed
 *   bttest hci [-h] [-p] code...   HCI reset at the given CSR codes (hex)
 *       -h hardware flow control, -p do the power-on sequence first
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/gpio.h>

#define UART_PHYS 0xa0200000UL
#define MR1 0x00
#define MR2 0x04
#define CSR 0x08
#define SR  0x08
#define CR  0x10
#define MISR 0x10
#define IMR 0x14
#define ISR 0x14
#define IPR 0x18
#define TFWR 0x1c
#define RFWR 0x20
#define HCR 0x24
#define DMRX 0x34
#define RX_TOTAL_SNAP 0x38
#define DMEN 0x3c
#define NCF_TX 0x40
#define RXFS 0x50
#define TF 0x70
#define RF 0x70

#define SR_RX_READY 1
#define SR_TX_READY 4
#define SR_TX_EMPTY 8
#define SR_OVERRUN 16

static volatile uint32_t *u;
static inline uint32_t rd(int off) { return u[off / 4]; }
static inline void wr(int off, uint32_t v) { u[off / 4] = v; }

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void msleep(int ms) { usleep(ms * 1000); }

static void uart_reset(void)
{
	wr(CR, 1 << 4);  /* reset rx */
	wr(CR, 2 << 4);  /* reset tx */
	wr(CR, 3 << 4);  /* reset error */
	wr(CR, 4 << 4);  /* reset break int */
	wr(CR, 7 << 4);  /* reset cts */
	wr(CR, 14 << 4); /* reset rfr */
}

static void uart_setup(uint32_t csr, int flow)
{
	uint32_t mr;

	wr(IMR, 0);
	wr(DMEN, 0);
	wr(CSR, csr);
	wr(IPR, 0x1f /* stale lsb = rxstale code */ | (0 << 7));
	wr(RFWR, 48);
	wr(TFWR, 10);
	wr(CR, 16 << 4); /* protection enable */
	uart_reset();
	/* MR1: auto RFR level, flow control */
	mr = rd(MR1);
	mr &= ~0xFFFFFFFFu;
	mr |= (64 - 12);
	if (flow)
		mr |= (1 << 7) | (1 << 6);
	wr(MR1, mr);
	/* MR2: 8 bits, 1 stop, no parity */
	wr(MR2, (3 << 4) | (1 << 2));
	wr(CR, 1 | 4); /* rx + tx enable */
	wr(IMR, 0x10 | 0x08); /* RXLEV | RXSTALE (status only, irq 44 is not requested) */
	wr(CR, 8 << 4);       /* reset stale int */
	wr(DMRX, 0xFFFFFF);
	wr(CR, 80 << 4);      /* stale event enable */
}

static int tx(const uint8_t *b, int n, int timeout_ms)
{
	int i = 0;
	double t0 = now();

	/* wait for previous data out */
	while (!(rd(SR) & SR_TX_EMPTY))
		if ((now() - t0) * 1000 > timeout_ms)
			return -1;
	wr(CR, 3 << 8); /* reset tx ready */
	wr(NCF_TX, n);
	(void)rd(NCF_TX);
	while (i < n) {
		uint8_t w[4] = { 0 };
		int k = n - i < 4 ? n - i : 4;

		while (!(rd(SR) & SR_TX_READY))
			if ((now() - t0) * 1000 > timeout_ms)
				return -2;
		memcpy(w, b + i, k);
		wr(TF, w[0] | w[1] << 8 | w[2] << 16 | (uint32_t)w[3] << 24);
		i += k;
	}
	return 0;
}

/* returns number of bytes read in ms window */
static int rx(uint8_t *out, int max, int ms)
{
	int got = 0;
	double t0 = now();

	while ((now() - t0) * 1000 < ms && got < max) {
		uint32_t isr = rd(MISR);

		if (rd(SR) & SR_OVERRUN)
			wr(CR, 3 << 4);
		if (isr & 0x08) { /* stale: data of the last burst */
			int n = rd(RX_TOTAL_SNAP);

			while (n > 0) {
				uint32_t w;

				if (!(rd(SR) & SR_RX_READY))
					break;
				w = rd(RF);
				for (int k = 0; k < 4 && n > 0; k++, n--)
					if (got < max)
						out[got++] = (w >> (8 * k)) & 0xff;
			}
			wr(CR, 8 << 4);
			wr(DMRX, 0xFFFFFF);
			wr(CR, 80 << 4);
		} else if (isr & 0x10) { /* rx level: 4 * RFWR bytes */
			int n = 4 * rd(RFWR);
			(void)n;
			usleep(2000);
		} else {
			usleep(500);
		}
	}
	return got;
}

static void hex(const char *tag, const uint8_t *b, int n)
{
	printf("%s", tag);
	for (int i = 0; i < n; i++)
		printf(" %02x", b[i]);
	printf("\n");
}

static void status(void)
{
	printf("SR=%08x ISR=%08x MR1=%08x MR2=%08x IPR=%08x HCR=%08x DMEN=%08x RXFS=%08x\n",
	       rd(SR), rd(ISR), rd(MR1), rd(MR2), rd(IPR), rd(HCR), rd(DMEN), rd(RXFS));
}

static const struct { uint8_t code; int div; } codes[] = {
	{ 0xff, 1 }, { 0xee, 2 }, { 0xdd, 3 }, { 0xcc, 4 }, { 0xbb, 6 }, { 0xaa, 8 },
	{ 0x99, 12 }, { 0x88, 16 }, { 0x77, 24 }, { 0x66, 32 }, { 0x55, 48 },
	{ 0x44, 96 }, { 0x33, 192 }, { 0x22, 384 }, { 0x11, 768 }, { 0x00, 1536 },
};

static void measure(void)
{
	static uint8_t buf[256];

	memset(buf, 0x55, sizeof buf);
	for (unsigned i = 0; i < sizeof codes / sizeof codes[0]; i++) {
		double t0, dt;
		int n = 256, r;

		/* the slow dividers take too long, 64 bytes there */
		if (codes[i].div >= 48)
			n = 16;
		if (codes[i].div >= 192)
			n = 4;
		uart_setup(codes[i].code, 0);
		t0 = now();
		r = tx(buf, n, 5000);
		while (!(rd(SR) & SR_TX_EMPTY) && now() - t0 < 5)
			;
		dt = now() - t0;
		/* 10 bits per byte; baud = 10*n/dt (includes start-up, so a little low) */
		printf("code %02x (div %4d): tx=%d %d bytes in %.4f s -> %.0f baud => uart clock/16 = %.0f => clock ~ %.0f Hz\n",
		       codes[i].code, codes[i].div, r, n, dt, 10.0 * n / dt,
		       10.0 * n / dt * codes[i].div, 16 * 10.0 * n / dt * codes[i].div);
	}
}

static int gpio_fd = -1;
static int lines_fd[3];

static int gpio_open(int n, int initial)
{
	struct gpiohandle_request rq;

	memset(&rq, 0, sizeof rq);
	if (gpio_fd < 0)
		gpio_fd = open("/dev/gpiochip0", O_RDWR);
	if (gpio_fd < 0) {
		perror("gpiochip0");
		return -1;
	}
	rq.lineoffsets[0] = n;
	rq.flags = GPIOHANDLE_REQUEST_OUTPUT;
	rq.default_values[0] = initial;
	rq.lines = 1;
	strcpy(rq.consumer_label, "bttest");
	if (ioctl(gpio_fd, GPIO_GET_LINEHANDLE_IOCTL, &rq) < 0) {
		fprintf(stderr, "gpio %d: %s\n", n, strerror(errno));
		return -1;
	}
	return rq.fd;
}

static void gpio_set(int fd, int v)
{
	struct gpiohandle_data d;

	memset(&d, 0, sizeof d);
	d.values[0] = v;
	ioctl(fd, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &d);
}

enum { G_RST, G_REG, G_WAKE };

static void power_lines_open(void)
{
	lines_fd[G_RST] = gpio_open(146, 0);
	lines_fd[G_REG] = gpio_open(128, 0);
	lines_fd[G_WAKE] = gpio_open(57, 1);
}

static void power_on(void)
{
	gpio_set(lines_fd[G_RST], 0);
	gpio_set(lines_fd[G_REG], 0);
	gpio_set(lines_fd[G_WAKE], 1);
	msleep(200);
	if (getenv("FAST")) {
		/* what hci_bcm does: both lines at once, then 100 ms */
		gpio_set(lines_fd[G_RST], 1);
		gpio_set(lines_fd[G_REG], 1);
		msleep(100);
		return;
	}
	gpio_set(lines_fd[G_REG], 1);
	msleep(20);
	gpio_set(lines_fd[G_RST], 1);
	msleep(300);
}

static void power_off(void)
{
	gpio_set(lines_fd[G_RST], 0);
	gpio_set(lines_fd[G_REG], 0);
}

int main(int argc, char **argv)
{
	int fd, i, flow = 0, pw = 0, wait_s = 0;
	uint8_t reset[4] = { 1, 3, 0x0c, 0 };

	if (argc < 2) {
		fprintf(stderr, "usage: see source\n");
		return 1;
	}
	fd = open("/dev/mem", O_RDWR | O_SYNC);
	if (fd < 0) {
		perror("/dev/mem");
		return 1;
	}
	u = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, UART_PHYS);
	if (u == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (!strcmp(argv[1], "status")) {
		status();
	} else if (!strcmp(argv[1], "measure")) {
		status();
		measure();
		status();
	} else if (!strcmp(argv[1], "loop")) {
		uint8_t buf[64], msg[8] = { 1, 2, 3, 4, 5, 0xaa, 0x55, 0xf0 };
		int n, r;

		uart_setup(0xcc, 0);
		wr(MR2, rd(MR2) | 0x80); /* loopback */
		r = tx(msg, 8, 1000);
		n = rx(buf, sizeof buf, 300);
		printf("loopback tx=%d rx=%d", r, n);
		hex("", buf, n);
		status();
	} else if (!strcmp(argv[1], "sniff")) {
		/* sample the pad levels of GPIO 43..46 (bank IN register) while sending 0x55 */
		int g = open("/dev/mem", O_RDONLY | O_SYNC);
		volatile uint32_t *gp = mmap(0, 4096, PROT_READ, MAP_SHARED, g, 0xa9000000UL);
		static uint8_t msg[16];
		static uint8_t smp[200000];
		int N = 200000, i2, tr[4] = { 0 }, ones[4] = { 0 };
		uint8_t last;

		memset(msg, 0x55, sizeof msg);
		uart_setup(0xcc, 0);
		tx(msg, 16, 1000);
		for (i2 = 0; i2 < N; i2++)
			smp[i2] = (gp[0x854 / 4] & 0xf);
		last = smp[0];
		for (i2 = 0; i2 < N; i2++) {
			for (int b = 0; b < 4; b++) {
				if (((smp[i2] ^ last) >> b) & 1)
					tr[b]++;
				if ((smp[i2] >> b) & 1)
					ones[b]++;
			}
			last = smp[i2];
		}
		printf("transitions: rts(43)=%d cts(44)=%d rx(45)=%d tx(46)=%d ; ones: %d %d %d %d of %d\n",
		       tr[0], tr[1], tr[2], tr[3], ones[0], ones[1], ones[2], ones[3], N);
	} else if (!strcmp(argv[1], "raw")) {
		/* raw -h [-p] "01030c00" "01011000" ...: one H4 packet per argument, reply printed.
		 * The reply to Read_BD_ADDR (0x1009) has its address bytes hidden on purpose. */
		int first = 1;

		for (i = 2; i < argc; i++) {
			uint8_t pkt[256], buf[256];
			int n = 0, got, k;

			if (!strcmp(argv[i], "-p")) {
				power_lines_open();
				power_on();
				continue;
			}
			if (!strcmp(argv[i], "-h")) {
				flow = 1;
				continue;
			}
			if (first) {
				uart_setup(getenv("CSR") ? strtoul(getenv("CSR"), 0, 16) : 0xcc, flow);
				rx(buf, sizeof buf, 20);
				first = 0;
			}
			for (k = 0; argv[i][k] && argv[i][k + 1]; k += 2) {
				char t[3] = { argv[i][k], argv[i][k + 1], 0 };

				pkt[n++] = strtoul(t, 0, 16);
			}
			hex(">", pkt, n);
			if (tx(pkt, n, 1000))
				printf("tx failed\n");
			got = rx(buf, sizeof buf, getenv("RXMS") ? atoi(getenv("RXMS")) : 1500);
			if (got >= 13 && buf[0] == 4 && buf[3] == 1 && buf[4] == 9 && buf[5] == 0x10) {
				int zero = 1, k2;

				for (k2 = 7; k2 < 13; k2++)
					if (buf[k2])
						zero = 0;
				printf("bd_addr class: %s\n", zero ? "all zero" :
				       (buf[12] == 0x43 && buf[11] == 0x29) ? "Broadcom 4329 default prefix (43:29:..)" : "other");
				memset(buf + 7, 0xee, 6);
			}
			hex("<", buf, got);
		}
	} else if (!strcmp(argv[1], "power")) {
		power_lines_open();
		if (argc > 2 && !strcmp(argv[2], "off"))
			power_off();
		else
			power_on();
		printf("power %s, holding (kill me to release)\n", argc > 2 ? argv[2] : "on");
		pause();
	} else if (!strcmp(argv[1], "hci")) {
		for (i = 2; i < argc; i++)
			if (!strcmp(argv[i], "-h"))
				flow = 1;
			else if (!strcmp(argv[i], "-p"))
				pw = 1;
			else if (!strcmp(argv[i], "-w"))
				wait_s = 1;
		if (pw) {
			power_lines_open();
			power_on();
			printf("chip powered\n");
		}
		(void)wait_s;
		for (i = 2; i < argc; i++) {
			uint8_t buf[64];
			uint32_t code;
			int n, r;

			if (argv[i][0] == '-')
				continue;
			code = strtoul(argv[i], 0, 16);
			uart_setup(code, flow);
			rx(buf, sizeof buf, 20); /* flush */
			r = tx(reset, 4, 1000);
			n = rx(buf, sizeof buf, 600);
			printf("csr %02x flow=%d tx=%d rx=%d", code, flow, r, n);
			hex("", buf, n);
			status();
		}
		if (pw)
			pause();
	}
	return 0;
}
