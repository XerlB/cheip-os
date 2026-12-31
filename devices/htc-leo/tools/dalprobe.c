// SPDX-License-Identifier: GPL-2.0-only
/*
 * dalprobe: first look at the DAL channels of the HTC HD2 (audio DSP and
 * modem), from user space through the shared memory (/dev/mem, smdchan.h, the
 * same library as smdat, smdd and rpcprobe). See AUDIO.md, "DAL protocol facts".
 *
 * What it does, one step per option, nothing by default but the first:
 *
 *   dalprobe                       list the DAL channels of the SMEM table with
 *                                  the state of both halves, and the SMSM words.
 *                                  Reads only: no write, no doorbell.
 *   dalprobe -d audio -o           open the channel (or attach to it when it is
 *                                  already open), write our half state only,
 *   dalprobe -d audio -o -l SEC    ...and print for SEC seconds whatever the
 *                                  other side sends. No message is sent.
 *   dalprobe -d audio -a           open, then ONE DAL ATTACH message, then ONE
 *                                  DDI call "get info" (DAL_OP_INFO, prototype 9,
 *                                  it reads the service name and version), then
 *                                  DETACH. No other message exists in this tool:
 *                                  no OPEN, no INIT, no audio command, no
 *                                  calibration, no codec call, no volume.
 *
 * -d NAME is a preset: audio = DAL_AQ_AUD on the DSP (device 0x02000028),
 * adie = DAL00 on the modem (device 0x02000029), acdb = DAL00 on the modem
 * (device 0x02000069). Or give -C CHANNEL -T dsp|modem -D HEXID by hand.
 *
 * The rules of smdchan.h hold: a free channel (other side OPENING) is opened,
 * an OPENED one is attached to, anything else is refused with nothing written,
 * and the channel is NEVER closed. Run only one probe at a time (lock file).
 * --dry-run maps and reads without writing or ringing, even with -o/-a.
 *
 * Wire format (taken from the old GPL kernel, dal.c, not yet seen on this
 * phone): header of 16 bytes, little endian words
 *   w0 = length(16) | version(8) << 16 | priority(7) << 24 | async << 31
 *   w1 = ddi(16) | prototype(8) << 16 | msgid(8) << 24
 *   w2 = from (opaque 32 bit handle of the sender), w3 = to
 * then length - 16 bytes of payload (at most 512). msgid 1 ATTACH, 2 DETACH,
 * 0 DDI call, 0x80 | msgid reply, 0xC0 asynchronous event.
 *
 * Build (static ARM): arm-linux-gnueabihf-gcc -Os -static -o dalprobe dalprobe.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/file.h>
#include "smdchan.h"

#define HDR		16
#define DATA_MAX	512
#define DAL_VERSION	0x11
#define MSG_DDI		0x00
#define MSG_ATTACH	0x01
#define MSG_DETACH	0x02
#define MSG_REPLY	0x80
#define MSG_ASYNC	0xC0
#define DAL_OP_INFO	6		/* common DDI method "get info" */
#define PROTO_INFO	9		/* "f9": one output buffer, [status, length, bytes] */
#define MY_HANDLE	0x6d79a5e1u	/* our opaque handle (the old kernel used a pointer) */

static uint32_t le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put_le(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void hex(const char *tag, const uint8_t *p, size_t n)
{
	size_t i;

	printf("      %s", tag);
	for (i = 0; i < n && i < 96; i++)
		printf("%s%02x", i % 4 ? "" : " ", p[i]);
	if (n > 96)
		printf(" ...(%zu bytes)", n);
	printf("\n");
}

static struct chan ch;
static double t0;
static uint8_t rbuf[4 * (HDR + DATA_MAX)];
static size_t rlen;
static uint32_t remote_handle;		/* "from" of the first reply: the far side's handle for us */
static int got_reply, reply_msgid, reply_ok;
static uint8_t reply_data[DATA_MAX];
static unsigned reply_len;

static int send_msg(uint32_t ddi, uint32_t proto, uint32_t msgid, const uint8_t *data, unsigned n)
{
	uint8_t f[HDR + DATA_MAX];

	if (n > DATA_MAX)
		return -1;
	put_le(f, (HDR + n) | DAL_VERSION << 16);
	put_le(f + 4, ddi | proto << 16 | msgid << 24);
	put_le(f + 8, MY_HANDLE);
	put_le(f + 12, remote_handle);
	memcpy(f + HDR, data, n);
	printf("[%6.2f] SEND msgid=%#x ddi=%u proto=%u from=%08x to=%08x payload=%u\n", now() - t0, msgid, ddi, proto,
	       MY_HANDLE, remote_handle, n);
	hex("payload", data, n);
	/* the header and the payload go in one write: all or nothing (the old kernel wrote them in two) */
	for (int k = 0; k < 200; k++) {
		if (ch_write(&ch, f, HDR + n) >= 0)
			return 0;
		usleep(5000);
	}
	printf("      FIFO full for 1 s: nothing was written\n");
	return -1;
}

static void frame(const uint8_t *h, const uint8_t *b, unsigned n)
{
	uint32_t w0 = le(h), w1 = le(h + 4), from = le(h + 8), to = le(h + 12);
	unsigned msgid = w1 >> 24, ddi = w1 & 0xffff, proto = (w1 >> 16) & 0xff;

	printf("[%6.2f] RECV len=%u ver=%#x async=%u msgid=%#x ddi=%u proto=%u from=%08x to=%08x payload=%u\n",
	       now() - t0, w0 & 0xffff, (w0 >> 16) & 0xff, w0 >> 31, msgid, ddi, proto, from, to, n);
	hex("payload", b, n);
	if (msgid == MSG_ASYNC) {
		if (n >= 12)
			printf("      async event: first words %08x %08x %08x (the audio client expects cb cookie 0xC00CE13E first)\n",
			       le(b), le(b + 4), le(b + 8));
		return;
	}
	if (msgid & MSG_REPLY) {
		if (!remote_handle)
			remote_handle = from;
		got_reply = 1;
		reply_msgid = msgid & ~MSG_REPLY;
		reply_len = n > DATA_MAX ? DATA_MAX : n;
		memcpy(reply_data, b, reply_len);
		if (reply_msgid == MSG_ATTACH && n >= 68) {
			printf("      ATTACH reply: status=%u service name '%.63s'\n", le(b), (const char *)b + 4);
			reply_ok = le(b) == 0;
		} else if (reply_msgid == MSG_DDI && ddi == DAL_OP_INFO && n >= 8) {
			printf("      INFO reply: status=%u length=%u", le(b), le(b + 4));
			if (n >= 8 + 40)
				printf(" size=%u version=%#x name '%.31s'", le(b + 8), le(b + 12), (const char *)b + 16);
			printf("\n");
			reply_ok = le(b) == 0;
		} else if (n >= 4) {
			printf("      reply status=%u\n", le(b));
			reply_ok = le(b) == 0;
		}
	}
}

/* read what is there; stop the program the moment the other side leaves OPENED */
static void pump(int ms)
{
	int r = ch_read(&ch, rbuf + rlen, sizeof(rbuf) - rlen);

	if (r > 0)
		rlen += r;
	else
		usleep(ms * 1000);
	if (mstate(&ch) != SMD_SS_OPENED) {
		printf("[%6.2f] the far half is %s: nothing more is written\n", now() - t0, sname(ch.rcv->state));
		exit(3);
	}
	while (rlen >= HDR) {
		uint32_t len = le(rbuf) & 0xffff;

		if (len < HDR || len > HDR + DATA_MAX) {
			printf("[%6.2f] bad message length %u: this is not the DAL framing as assumed; stop reading\n",
			       now() - t0, len);
			hex("head", rbuf, rlen);
			rlen = 0;
			return;
		}
		if (rlen < len)
			break;
		frame(rbuf, rbuf + HDR, len - HDR);
		memmove(rbuf, rbuf + len, rlen - len);
		rlen -= len;
	}
}

/* wait for a reply to the message just sent */
static int wait_reply(int secs)
{
	double end = now() + secs;

	got_reply = 0;
	reply_ok = 0;
	while (now() < end && !got_reply)
		pump(5);
	if (!got_reply)
		printf("[%6.2f] no reply within %d s (the old kernel waited 5 s, then declared the DSP dead): stop, nothing more is sent\n",
		       now() - t0, secs);
	return got_reply && reply_ok ? 0 : -1;
}

/* --- listing (read only) --------------------------------------------------- */

static void list_channels(void)
{
	unsigned sz, n;
	volatile struct smd_alloc_elm *tbl = item(SMEM_CHANNEL_ALLOC_TBL, &sz);
	volatile uint32_t *smsm = item(SMEM_SMSM_SHARED_STATE, &sz);
	unsigned fifo_base = nway ? SMEM_SMD_FIFO_BASE_ID_NWAY : SMEM_SMD_FIFO_BASE_ID_OLD;
	int found = 0;

	if (!tbl) {
		printf("no channel allocation table\n");
		return;
	}
	printf("%-22s %3s  %-6s %-7s %-8s  %-9s %-9s  %s\n", "table name", "cid", "type", "kind", "fifo/dir", "apps", "far side", "head/tail apps | far");
	for (n = 0; n < 64; n++) {
		const char *name = (const char *)tbl[n].name;
		unsigned t = tbl[n].ctype & SMD_TYPE_MASK, k = tbl[n].ctype & SMD_KIND_MASK, cs, fs;
		volatile struct smd_half_channel *h;

		if (!tbl[n].ref_count || !name[0])
			continue;
		if (strncmp(name, "DAL", 3) && strncmp(name, "CS_", 3) && !strstr(name, "DSP") && t != SMD_TYPE_APPS_DSP)
			continue;
		found++;
		h = item(SMEM_SMD_BASE_ID + tbl[n].cid, &cs);
		item(fifo_base + tbl[n].cid, &fs);
		printf("%-22.20s %3u  %-6s %-7s ", name, tbl[n].cid,
		       t == SMD_TYPE_APPS_MODEM ? "modem" : t == SMD_TYPE_APPS_DSP ? "dsp" : t == SMD_TYPE_MODEM_DSP ? "m<->d" : "?",
		       k == SMD_KIND_STREAM ? "stream" : k == SMD_KIND_PACKET ? "packet" : "unknown");
		if (!h || cs < 40)
			printf("(no channel memory)\n");
		else
			printf("%-8u  %-9s %-9s  %u/%u | %u/%u\n", fs / 2, sname(h[0].state), sname(h[1].state), h[0].head,
			       h[0].tail, h[1].head, h[1].tail);
	}
	if (!found)
		printf("(no DAL, CS_ or DSP channel in the table)\n");
	if (smsm)
		printf("SMSM words (N-way layout: 0 apps, 1 modem, 2 DSP): %08x %08x %08x\n", smsm[0], smsm[1], smsm[2]);
	printf("DAL channels are streams although the table may say otherwise (the old kernel forces it).\n");
}

static __attribute__((noreturn)) void usage(void)
{
	fprintf(stderr,
		"usage: dalprobe [-d audio|adie|acdb | -C CHANNEL -T dsp|modem -D HEXID] [-o] [-l SEC] [-a] [--no-detach]\n"
		"                [--dry-run] [--fake FILE] [-v]\n"
		"  (no option)   list the DAL/CS/DSP channels and the SMSM words. Reads only.\n"
		"  -o            open the channel (write our half state only) and stay OPENED\n"
		"  -l SEC        with -o: print what the far side sends for SEC seconds (sends nothing)\n"
		"  -a            with -o: ATTACH, one INFO call, DETACH. Nothing else is ever sent.\n"
		"  --no-detach   skip the DETACH (the far side keeps the client)\n"
		"  --dry-run     read only, even with -o or -a\n");
	exit(2);
}

int main(int argc, char **argv)
{
	const char *chname = NULL, *fake = NULL, *aname = "";
	unsigned type = SMD_TYPE_APPS_DSP;
	uint32_t devid = 0;
	int do_open = 0, do_attach = 0, no_detach = 0, listen_s = 0, i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-d") && i + 1 < argc) {
			const char *p = argv[++i];

			if (!strcmp(p, "audio")) { chname = "DAL_AQ_AUD"; type = SMD_TYPE_APPS_DSP; devid = 0x02000028; aname = "AudioQdsp"; }
			else if (!strcmp(p, "adie")) { chname = "DAL00"; type = SMD_TYPE_APPS_MODEM; devid = 0x02000029; }
			else if (!strcmp(p, "acdb")) { chname = "DAL00"; type = SMD_TYPE_APPS_MODEM; devid = 0x02000069; }
			else usage();
		}
		else if (!strcmp(argv[i], "-C") && i + 1 < argc) chname = argv[++i];
		else if (!strcmp(argv[i], "-T") && i + 1 < argc) {
			i++;
			type = !strcmp(argv[i], "dsp") ? SMD_TYPE_APPS_DSP : !strcmp(argv[i], "modem") ? SMD_TYPE_APPS_MODEM : 99;
			if (type == 99) usage();
		}
		else if (!strcmp(argv[i], "-D") && i + 1 < argc) devid = strtoul(argv[++i], 0, 16);
		else if (!strcmp(argv[i], "-o")) do_open = 1;
		else if (!strcmp(argv[i], "-l") && i + 1 < argc) listen_s = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-a")) do_attach = 1;
		else if (!strcmp(argv[i], "--no-detach")) no_detach = 1;
		else if (!strcmp(argv[i], "--dry-run")) dry_run = 1;
		else if (!strcmp(argv[i], "--fake") && i + 1 < argc) fake = argv[++i];	/* test only */
		else if (!strcmp(argv[i], "-v")) verbose = 1;
		else usage();
	}
	if (chname && (!strncmp(chname, "DSP_", 4) || !strncmp(chname, "SMD_", 4)))
		chname += 4;		/* the kernel adds this prefix to the table name */
	if ((do_open || do_attach || listen_s) && !chname)
		usage();
	if (do_attach && !devid) {
		fprintf(stderr, "-a needs a device id (-d preset or -D)\n");
		return 2;
	}
	if (do_attach || listen_s)
		do_open = 1;

	if (!do_open)
		dry_run = 1;		/* listing: map read only, no doorbell page */
	if (smd_map(fake))
		return 1;
	if (!do_open) {
		if (!((volatile struct smem_shared *)smem)->heap_info.initialized) {
			printf("SMEM heap not initialized: the modem is not running\n");
			return 1;
		}
		nway = toc(SMEM_APPS_DEM_SLAVE_DATA) || toc(SMEM_SMD_FIFO_BASE_ID_NWAY);
		list_channels();
		return 0;
	}
	if (!dry_run) {
		char lk[300];

		snprintf(lk, sizeof lk, "%s.lock", fake ? fake : "/run/smd-dal");
		if (smd_lock(lk))
			return 1;
	}
	{
		const char *err = smd_find_type(&ch, chname, type, 1), *why;
		int attached;

		if (err) {
			fprintf(stderr, "%s (%s): %s\n", chname, type == SMD_TYPE_APPS_DSP ? "dsp" : "modem", err);
			return 1;
		}
		printf("%s cid %u ctype %#x fifo %u doorbell %u: apps=%s far=%s\n", chname, ch.cid, ch.ctype, ch.fifo, ch.bell,
		       sname(ch.snd->state), sname(ch.rcv->state));
		if (dry_run) {
			printf("--dry-run: nothing written\n");
			return 0;
		}
		if (smd_open(&ch, 3000, &why, &attached)) {
			fprintf(stderr, "cannot use the channel: %s\n", why);
			return 1;
		}
		printf("channel %s: apps=%s far=%s\n", attached ? "attached" : "opened", sname(ch.snd->state), sname(ch.rcv->state));
	}
	t0 = now();
	if (listen_s)
		printf("listening for %d s, sending nothing\n", listen_s);
	while (now() - t0 < listen_s)
		pump(50);

	if (do_attach) {
		uint8_t msg[100] = { 0 };	/* device_id (4), attach name (64), service name (32) */
		uint8_t info[4];

		put_le(msg, devid);
		strncpy((char *)msg + 4, aname, 63);
		if (send_msg(0, 0, MSG_ATTACH, msg, sizeof(msg)) || wait_reply(5)) {
			printf("attach failed: stop here\n");
			return 4;
		}
		printf("attached; far handle %08x\n", remote_handle);
		put_le(info, 40);		/* ask for up to 40 bytes: struct dal_info {size, version, name[32]} */
		if (send_msg(DAL_OP_INFO, PROTO_INFO, MSG_DDI, info, sizeof(info)) || wait_reply(5))
			printf("INFO failed (the old audio client did not stop on it either)\n");
		if (!no_detach) {
			uint8_t d[4];

			put_le(d, MY_HANDLE);
			if (send_msg(0, 0, MSG_DETACH, d, sizeof(d)) == 0)
				wait_reply(3);
		}
	}
	printf("done. The channel is left OPENED, never closed.\n");
	return 0;
}
