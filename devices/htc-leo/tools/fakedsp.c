// SPDX-License-Identifier: GPL-2.0-only
/*
 * fakedsp: a stand-in for the audio DSP side of the DAL channel, to test
 * dalprobe on a PC. It plays what the old GPL kernel's dal.c expects (a 16 byte
 * header, ATTACH / INFO / DETACH replies, a made-up service name), so it only
 * proves that dalprobe sends and parses its own idea of the protocol, not what
 * the real DSP does. Exit code = number of messages that are not ATTACH,
 * INFO (ddi 6, prototype 9) or DETACH (anything else would be a bug of dalprobe).
 *
 *   fakedsp FILE --init     write the fake SMEM (channel table with DS, DAL_AQ_AUD
 *                           (DSP, kind left "unknown" as on the real table), DAL00 (modem), DAL00 (DSP))
 *   fakedsp FILE [--quiet]  play the DSP half of DAL_AQ_AUD until SIGTERM
 *     --quiet               never answer (to see dalprobe's 5 s timeout)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/mman.h>
#include "smem_layout.h"

#define FIFO 16384
static uint8_t *m;
static volatile int quit;
static void on_sig(int s) { (void)s; quit = 1; }
static struct smem_shared *S(void) { return (void *)m; }

static void alloc_item(unsigned id, unsigned size)
{
	struct smem_shared *s = S();

	size = (size + 7) & ~7u;
	s->heap_toc[id].allocated = 1;
	s->heap_toc[id].offset = 0x8000 + s->heap_info.free_offset;
	s->heap_toc[id].size = size;
	s->heap_info.free_offset += size;
	s->heap_info.heap_remaining -= size;
}
static void *item_ptr(unsigned id) { return m + S()->heap_toc[id].offset; }
static uint32_t le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put_le(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static void add_chan(unsigned slot, const char *name, unsigned cid, unsigned ctype)
{
	struct smd_alloc_elm *t = item_ptr(SMEM_CHANNEL_ALLOC_TBL);
	struct smd_half_channel *h;

	alloc_item(SMEM_SMD_BASE_ID + cid, 2 * sizeof(struct smd_half_channel));
	alloc_item(SMEM_SMD_FIFO_BASE_ID_NWAY + cid, FIFO);
	t = item_ptr(SMEM_CHANNEL_ALLOC_TBL);
	strcpy(t[slot].name, name); t[slot].cid = cid; t[slot].ctype = ctype; t[slot].ref_count = 2;
	h = item_ptr(SMEM_SMD_BASE_ID + cid);
	h[1].state = SMD_SS_OPENING; h[1].fCTS = h[1].fCD = 1; h[1].fSTATE = 1;
}

static void init_file(const char *path)
{
	static uint8_t z[SMEM_SIZE];
	FILE *f = fopen(path, "wb");
	int fd;
	struct smem_shared *s;

	if (!f) { perror(path); exit(1); }
	fwrite(z, 1, SMEM_SIZE, f);
	fclose(f);
	fd = open(path, O_RDWR);
	m = mmap(0, SMEM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	s = S();
	s->heap_info.initialized = 1;
	s->heap_info.heap_remaining = SMEM_SIZE - 0x8000;
	alloc_item(SMEM_CHANNEL_ALLOC_TBL, 64 * sizeof(struct smd_alloc_elm));
	alloc_item(SMEM_APPS_DEM_SLAVE_DATA, 64);
	alloc_item(SMEM_SMSM_SHARED_STATE, 32);
	add_chan(0, "DS", 0, SMD_KIND_STREAM | SMD_TYPE_APPS_MODEM);
	add_chan(1, "DAL_AQ_AUD", 43, SMD_TYPE_APPS_DSP);		/* kind unknown, as the real table */
	add_chan(2, "DAL00", 46, SMD_TYPE_APPS_DSP);
	add_chan(3, "DAL00", 48, SMD_TYPE_APPS_MODEM);
	((uint32_t *)item_ptr(SMEM_SMSM_SHARED_STATE))[2] = 0x1;
	msync(m, SMEM_SIZE, MS_SYNC);
	printf("fake SMEM written to %s\n", path);
}

int main(int argc, char **argv)
{
	int quiet = 0, bad = 0, fd;
	volatile struct smd_half_channel *a, *d;
	volatile uint8_t *fifo, *a2d, *d2a;
	unsigned half = FIFO / 2, rd = 0, wr = 0;
	uint8_t buf[600];
	unsigned have = 0;

	if (argc < 2) { fprintf(stderr, "usage: fakedsp FILE [--init|--quiet]\n"); return 2; }
	if (argc > 2 && !strcmp(argv[2], "--init")) { init_file(argv[1]); return 0; }
	if (argc > 2 && !strcmp(argv[2], "--quiet")) quiet = 1;
	fd = open(argv[1], O_RDWR);
	if (fd < 0) { perror(argv[1]); return 1; }
	m = mmap(0, SMEM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);
	a = item_ptr(SMEM_SMD_BASE_ID + 43);
	d = a + 1;
	fifo = item_ptr(SMEM_SMD_FIFO_BASE_ID_NWAY + 43);
	a2d = fifo;
	d2a = fifo + half;
	d->state = SMD_SS_OPENING;
	while (!quit) {
		usleep(2000);
		if (a->state == SMD_SS_OPENING && d->state == SMD_SS_OPENING) {
			d->state = SMD_SS_OPENED;
			printf("fakedsp: apps OPENING -> DSP OPENED\n");
		}
		while (((a->head - rd) & (half - 1)) && have < sizeof(buf))
			buf[have++] = a2d[rd++ & (half - 1)], rd &= half - 1;
		a->tail = rd;		/* the DSP is the OTHER cpu for the apps half: it writes that half's tail */
		while (have >= 16 && have >= (le(buf) & 0xffff)) {
			unsigned len = le(buf) & 0xffff, msgid = le(buf + 4) >> 24, ddi = le(buf + 4) & 0xffff,
				 proto = (le(buf + 4) >> 16) & 0xff;
			uint8_t r[16 + 80] = { 0 };
			unsigned rl = 0;
			uint32_t from = le(buf + 8);

			printf("fakedsp: msgid=%#x ddi=%u proto=%u len=%u\n", msgid, ddi, proto, len);
			if (msgid == 1) {		/* ATTACH: status 0 + name[64] */
				rl = 68;
				strcpy((char *)r + 16 + 4, "DAL_AQ_AUD");
			} else if (msgid == 0 && ddi == 6 && proto == 9) {	/* INFO */
				rl = 48;
				put_le(r + 16 + 4, 40);
				put_le(r + 16 + 8, 40);
				put_le(r + 16 + 12, 0x10001);
				strcpy((char *)r + 16 + 16, "FAKEAUD");
			} else if (msgid == 2) {	/* DETACH */
				rl = 4;
			} else {
				bad++;
				printf("fakedsp: UNEXPECTED message\n");
			}
			memmove(buf, buf + len, have - len);
			have -= len;
			if (rl && !quiet) {
				unsigned k;

				put_le(r, (16 + rl) | 0x11 << 16);
				put_le(r + 4, (ddi) | proto << 16 | (msgid | 0x80) << 24);
				put_le(r + 8, 0xD5A10001);
				put_le(r + 12, from);
				for (k = 0; k < 16 + rl; k++)
					d2a[(wr + k) & (half - 1)] = r[k];
				wr = (wr + 16 + rl) & (half - 1);
				d->head = wr;
			}
		}
	}
	printf("fakedsp down, %d unexpected messages\n", bad);
	return bad;
}
