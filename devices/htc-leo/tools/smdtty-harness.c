// SPDX-License-Identifier: GPL-2.0-only
/*
 * smdtty-harness: runs the protocol code of the htcleo-smd-tty kernel module
 * (htcleo-smd-core.h, the very same file, extracted from the patch by
 * smdtty-test.sh) on a PC against fakemodem, through a file that plays the
 * SMEM. It tests the open / attach / never-close rules and the data path of
 * the module. It does NOT test the tty layer, the workqueue or the device
 * tree: those only exist in the kernel.
 *
 *   smdtty-harness FILE connect [FREE_MS OPEN_MS]   open or attach, print which
 *   smdtty-harness FILE late                         connect that gives up, then once more (modem answers late)
 *   smdtty-harness FILE state                        print both halves (read only)
 *   smdtty-harness FILE send TEXT [MS]               tx TEXT + CR, print the answer for MS (default 300)
 *   smdtty-harness FILE stress N                     N times "AT" with concurrent reading, count the answers
 *   smdtty-harness FILE watch MS                     smdc_check every 10 ms; exit 3 when the channel is lost
 *   smdtty-harness FILE poke-closed                  somebody else writes apps CLOSED (a rogue close)
 *   smdtty-harness FILE bad-ptr                      make an OPENED/OPENED channel with a wild pointer (no modem needed)
 *
 * Exit codes: 0 ok, 1 refused (message on stderr), 2 usage, 3 lost.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>

typedef uint8_t u8;
typedef uint32_t u32;
#define SMDC_MB()		__sync_synchronize()
#define SMDC_STATIC_ASSERT(c)	_Static_assert(c, #c)
#include "htcleo-smd-core.h"

static volatile u8 *smem;
static unsigned long bells;

static void hb_doorbell(void *ctx) { (void)ctx; bells++; }
static void hb_sleep(void *ctx, unsigned int ms) { (void)ctx; usleep(ms * 1000); }
static u32 hb_now(void *ctx)
{
	struct timespec t;

	(void)ctx;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000u + t.tv_nsec / 1000000u;
}
static const struct smdc_env env = { 0, hb_doorbell, hb_sleep, hb_now };

static void show(struct smdc *c, const char *what)
{
	printf("%s: apps=%s modem=%s\n", what, smdc_sname(smdc_astate(c)), smdc_sname(smdc_mstate(c)));
}

static void print_clean(const u8 *b, unsigned int n)
{
	for (unsigned int i = 0; i < n; i++)
		putchar(b[i] == '\r' ? '|' : (b[i] >= 32 && b[i] < 127) ? b[i] : b[i] == '\n' ? '/' : '.');
}

static void recv_ms(struct smdc *c, int ms)
{
	u32 t0 = hb_now(0);
	u8 b[128];

	while ((int)(hb_now(0) - t0) < ms) {
		u32 n = smdc_rx_peek(c, b, sizeof b);

		if (n) {
			print_clean(b, n);
			smdc_rx_consume(c, n);
		}
		usleep(2000);
	}
	putchar('\n');
}

static void send_all(struct smdc *c, const u8 *p, u32 n)
{
	while (n) {
		u32 w = smdc_tx(c, p, n);

		p += w;
		n -= w;
		if (!w)
			usleep(1000);
	}
}

int main(int argc, char **argv)
{
	struct smdc c;
	const char *err, *why = "";
	int fd, attached;

	if (argc < 3) {
		fprintf(stderr, "usage: smdtty-harness FILE connect|late|state|send|stress|watch|poke-closed|bad-ptr ...\n");
		return 2;
	}
	fd = open(argv[1], O_RDWR);
	if (fd < 0) {
		perror(argv[1]);
		return 1;
	}
	smem = mmap(0, SMDC_SMEM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (smem == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	if (!strcmp(argv[2], "bad-ptr")) {	/* hand-made channel, no modem process: find it first */
		err = smdc_find(&c, smem, "DS", &env);
		if (err) {
			fprintf(stderr, "%s\n", err);
			return 1;
		}
		c.snd->state = SMDC_OPENED;
		c.rcv->state = SMDC_OPENED;
		c.rcv->head = 0xdead;
		printf("bad-ptr set\n");
		return 0;
	}
	err = smdc_find(&c, smem, "DS", &env);
	if (err) {
		fprintf(stderr, "find: %s\n", err);
		return 1;
	}
	if (!strcmp(argv[2], "state")) {
		show(&c, "state");
		return 0;
	}
	if (!strcmp(argv[2], "poke-closed")) {
		c.snd->state = SMDC_CLOSED;
		c.snd->fSTATE = 1;
		show(&c, "poked");
		return 0;
	}
	if (!strcmp(argv[2], "connect") || !strcmp(argv[2], "late")) {
		int late = !strcmp(argv[2], "late");
		unsigned int fr = argc > 3 ? atoi(argv[3]) : 1000, op = argc > 4 ? atoi(argv[4]) : 5000;

		if (late) {
			fr = 1000;
			op = 300;
		}
		if (smdc_connect(&c, fr, op, &why, &attached)) {
			fprintf(stderr, "refused: %s\n", why);
			show(&c, "after");
			if (!late)
				return 1;
			printf("first try gave up, apps left OPENING\n");
			if (smdc_connect(&c, 1000, 5000, &why, &attached)) {
				fprintf(stderr, "refused again: %s\n", why);
				show(&c, "after");
				return 1;
			}
		}
		printf("%s\n", attached ? "attached" : "opened");
		show(&c, "now");
		return 0;
	}
	/* every other command works on a channel that is already OPENED on both sides */
	if (smdc_connect(&c, 1000, 5000, &why, &attached)) {
		fprintf(stderr, "refused: %s\n", why);
		return 1;
	}
	if (!strcmp(argv[2], "send") && argc > 3) {
		char line[300];
		int n = snprintf(line, sizeof line, "%s\r", argv[3]);

		send_all(&c, (const u8 *)line, n);
		recv_ms(&c, argc > 4 ? atoi(argv[4]) : 300);
		return 0;
	}
	if (!strcmp(argv[2], "stress") && argc > 3) {
		int n = atoi(argv[3]), sent = 0, zeros = 0;
		u8 p1 = 0, p2 = 0;		/* the two bytes before: "0\r" not after a space is an answer */
		u32 t0 = hb_now(0);
		static const u8 at[] = "AT\r";

		while ((sent < n || zeros < n) && hb_now(0) - t0 < 20000) {
			u8 b[128];
			u32 got = smdc_rx_peek(&c, b, sizeof b), i;

			for (i = 0; i < got; i++) {
				if (b[i] == '\r' && p1 == '0' && p2 != ' ')
					zeros++;
				p2 = p1;
				p1 = b[i];
			}
			smdc_rx_consume(&c, got);
			if (sent < n && smdc_tx_room(&c) >= 3 && smdc_tx(&c, at, 3) == 3)
				sent++;
			else
				usleep(300);
		}
		printf("sent %d, answers %d\n", sent, zeros);
		return sent == n && zeros == n ? 0 : 1;
	}
	if (!strcmp(argv[2], "watch") && argc > 3) {
		int ms = atoi(argv[3]);
		u32 t0 = hb_now(0);

		while ((int)(hb_now(0) - t0) < ms) {
			if (smdc_check(&c, &why)) {
				printf("lost after %u ms: %s\n", hb_now(0) - t0, why);
				show(&c, "at loss");
				return 3;
			}
			usleep(10000);
		}
		printf("still fine after %d ms\n", ms);
		return 0;
	}
	fprintf(stderr, "bad command\n");
	return 2;
}
