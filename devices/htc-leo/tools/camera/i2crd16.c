/*
 * i2crd16 BUS ADDR REG [COUNT]
 *
 * Read-only: reads COUNT bytes (default 1) starting at the 16-bit register
 * REG of a device with 16-bit register addresses, with ONE combined I2C
 * transfer (write the two address bytes, repeated start, read). Nothing is
 * ever written to the device's registers. Written for the HD2 camera sensor
 * (Samsung S5K3E2FX, 7-bit address 0x10, model id 0x3E2F at register 0x0000,
 * module version at 0x0002); see devices/htc-leo/CAMERA.md.
 *
 *   i2crd16 0 0x10 0x0000 2     -> expected "3e 2f" when the sensor is awake
 *
 * The address is forced (I2C_RDWR does not need the kernel to know a client).
 * If nothing acknowledges, the tool says so and exits 1; with the HD2 kernel
 * patch 0006 a single missing acknowledge does not wedge the bus any more.
 * Do not call it in a loop over addresses.
 *
 * Build: arm-linux-gnueabihf-gcc -Os -Wall -static -o i2crd16 i2crd16.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

int main(int argc, char **argv)
{
	char path[64];
	unsigned char addr[2], buf[64];
	struct i2c_msg msgs[2];
	struct i2c_rdwr_ioctl_data xfer;
	int fd, a, n = 1, i;
	long reg;

	if (argc < 4) {
		fprintf(stderr, "usage: %s BUS ADDR REG16 [COUNT<=64]\n", argv[0]);
		return 2;
	}
	a = (int)strtol(argv[2], NULL, 0);
	reg = strtol(argv[3], NULL, 0);
	if (argc > 4)
		n = atoi(argv[4]);
	if (a < 0x03 || a > 0x77 || reg < 0 || reg > 0xffff || n < 1 || n > 64) {
		fprintf(stderr, "bad argument\n");
		return 2;
	}
	snprintf(path, sizeof(path), "/dev/i2c-%s", argv[1]);
	fd = open(path, O_RDWR);
	if (fd < 0) {
		perror(path);
		return 1;
	}

	addr[0] = (reg >> 8) & 0xff;
	addr[1] = reg & 0xff;
	memset(msgs, 0, sizeof(msgs));
	msgs[0].addr = a;
	msgs[0].flags = 0;
	msgs[0].len = 2;
	msgs[0].buf = addr;
	msgs[1].addr = a;
	msgs[1].flags = I2C_M_RD;
	msgs[1].len = n;
	msgs[1].buf = buf;
	xfer.msgs = msgs;
	xfer.nmsgs = 2;

	if (ioctl(fd, I2C_RDWR, &xfer) < 0) {
		perror("I2C_RDWR (no acknowledge, or bus error)");
		close(fd);
		return 1;
	}
	printf("0x%04lx:", reg);
	for (i = 0; i < n; i++)
		printf(" %02x", buf[i]);
	printf("\n");
	close(fd);
	return 0;
}
