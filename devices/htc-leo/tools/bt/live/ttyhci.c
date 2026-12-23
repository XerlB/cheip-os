/*
 * HCI over a tty, no Bluetooth stack: tests the serial driver path (baud rate
 * selection, hardware flow control, RX) with the BCM4329 on the HD2.
 *   ttyhci /dev/ttyBTM0 [baud ...]
 * Starts at 115200, then for each baud: sends the Broadcom "update UART baud
 * rate" command (0xfc18), switches the tty, sends HCI reset and Read Local
 * Version, prints what came back. The chip must be freshly powered (115200).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <poll.h>
#include <stdint.h>

static speed_t spd(int b)
{
	switch (b) {
	case 115200: return B115200;
	case 230400: return B230400;
	case 460800: return B460800;
	case 921600: return B921600;
	case 1000000: return B1000000;
	case 1500000: return B1500000;
	case 2000000: return B2000000;
	case 3000000: return B3000000;
	case 4000000: return B4000000;
	}
	return 0;
}

static int setup(int fd, int baud)
{
	struct termios t;

	if (tcgetattr(fd, &t))
		return -1;
	cfmakeraw(&t);
	t.c_cflag |= CRTSCTS | CLOCAL | CREAD;
	cfsetispeed(&t, spd(baud));
	cfsetospeed(&t, spd(baud));
	t.c_cc[VMIN] = 0;
	t.c_cc[VTIME] = 0;
	return tcsetattr(fd, TCSANOW, &t);
}

static int xfer(int fd, const uint8_t *cmd, int n, int wait_ms)
{
	uint8_t buf[64];
	int got = 0;
	struct pollfd p = { fd, POLLIN, 0 };

	tcflush(fd, TCIFLUSH);
	if (write(fd, cmd, n) != n)
		return -1;
	tcdrain(fd);
	while (poll(&p, 1, wait_ms) > 0) {
		int r = read(fd, buf + got, sizeof(buf) - got);

		if (r <= 0)
			break;
		got += r;
		wait_ms = 100;
	}
	for (int i = 0; i < got; i++)
		printf(" %02x", buf[i]);
	printf("  (%d bytes)\n", got);
	return got;
}

int main(int argc, char **argv)
{
	static const uint8_t reset[] = { 1, 3, 0x0c, 0 }, ver[] = { 1, 1, 0x10, 0 };
	int fd = open(argv[1], O_RDWR | O_NOCTTY);

	if (fd < 0) {
		perror("open");
		return 1;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (setup(fd, 115200)) {
		perror("tcsetattr");
		return 1;
	}
	if (getenv("FC18FIRST")) {
		static const uint8_t c[] = { 1, 0x18, 0xfc, 6, 0, 0, 0x00, 0xc2, 0x01, 0x00 };

		printf("115200 baud command first:");
		xfer(fd, c, 10, 1000);
	}
	printf("115200 reset:");
	xfer(fd, reset, 4, 500);
	printf("115200 version:");
	xfer(fd, ver, 4, 500);
	for (int i = 2; i < argc; i++) {
		int b = atoi(argv[i]);
		uint8_t c[10] = { 1, 0x18, 0xfc, 6, 0, 0, b & 0xff, (b >> 8) & 0xff, (b >> 16) & 0xff, (b >> 24) & 0xff };

		printf("chip -> %d baud:", b);
		xfer(fd, c, 10, 500);
		usleep(50000);
		if (setup(fd, b)) {
			perror("tcsetattr");
			return 1;
		}
		printf("%d reset:", b);
		xfer(fd, reset, 4, 500);
		printf("%d version:", b);
		xfer(fd, ver, 4, 500);
	}
	close(fd);
	return 0;
}
