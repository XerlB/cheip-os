// SPDX-License-Identifier: GPL-2.0-only
/*
 * rpcprobe: first look at the RPC router channel ("RPCCALL") of the HTC HD2
 * radio, from user space through the shared memory (/dev/mem, smdchan.h, the
 * same library as smdat and smdd), see AUDIO.md step B. Like them it opens the
 * channel once and never closes it: on exit it leaves it OPENED.
 *
 * The router speaks frames: a 32-byte header of eight little-endian words
 *   version, type, src_pid, src_cid, confirm_rx, size, dst_pid, dst_cid
 * followed by `size` bytes. Control frames carry a control message (cmd and
 * up to four words). Data frames carry an ONC RPC message (big-endian).
 *
 * SAFETY (read ../FREEZE.md first). The phone froze after the first NULL call
 * of the first version. Reading the Android kernel's smd_rpcrouter.c showed why
 * that frame was not a valid one: a DATA frame carries a 4-byte "pacmark"
 * (length | message id << 16 | first << 30 | last << 31) in front of the ONC RPC
 * message and the header size counts it. The first version sent the RPC message
 * without it, so the modem read the transaction id as a pacmark. This version
 * adds the pacmark (and strips it from replies). That is believed, from the
 * source, and not tested on the phone.
 *
 * Nothing is written to the modem unless --send is on the command line:
 *   rpcprobe --dry-frame PROG VERS  print the frame that would be sent, touch
 *                              nothing (no /dev/mem, works on a PC)
 *   rpcprobe -t SEC            listen only. If the channel is free this still
 *                              opens it (the handshake writes our own half);
 *                              --attach-only refuses to open: it only attaches
 *                              to a channel that is already OPENED
 *   rpcprobe -t SEC -H [--send]    answer the modem's HELLO with ours
 *   rpcprobe -t SEC -N PROG VERS [--send]   (handshake done earlier) call
 *   rpcprobe -t SEC -H -n PROG VERS [--send]  or after our HELLO, call the NULL
 *                              procedure (proc 0) of one announced server
 * (PROG and VERS in hex.) Without --send the HELLO and the call are only
 * printed ("WOULD SEND"). Nothing else is ever sent: no other procedure.
 * Before and after every write the clocks are printed (monotonic, realtime,
 * boottime) and stdout is flushed, so the last line on the PC tells where it
 * stopped. Run freezewatch next to it (../FREEZE.md).
 *
 * Build (static ARM): arm-linux-gnueabihf-gcc -Os -static -o rpcprobe rpcprobe.c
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

#define HDR 32
#define MAXFRAME 2048

enum { CMD_DATA = 1, CMD_HELLO, CMD_BYE, CMD_NEW_SERVER, CMD_REMOVE_SERVER,
       CMD_REMOVE_CLIENT, CMD_RESUME_TX, CMD_EXIT, CMD_PING };

static const char *cmdname(uint32_t c)
{
	static const char *n[] = { "?", "DATA", "HELLO", "BYE", "NEW_SERVER", "REMOVE_SERVER",
				   "REMOVE_CLIENT", "RESUME_TX", "EXIT", "PING" };
	return c < 10 ? n[c] : "unknown";
}

static uint32_t le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be(const uint8_t *p) { return p[3] | p[2] << 8 | p[1] << 16 | (uint32_t)p[0] << 24; }
static void put_le(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put_be(uint8_t *p, uint32_t v) { p[3] = v; p[2] = v >> 8; p[1] = v >> 16; p[0] = v >> 24; }

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static double t0;
static int do_send;

static void stamp(const char *what)
{
	struct timespec m, r, b;

	clock_gettime(CLOCK_MONOTONIC, &m);
	clock_gettime(CLOCK_REALTIME, &r);
	clock_gettime(CLOCK_BOOTTIME, &b);
	printf("[%6.2f] CLOCK %s: mono=%ld.%03ld real=%ld.%03ld boot=%ld.%03ld\n", now() - t0, what,
	       (long)m.tv_sec, m.tv_nsec / 1000000, (long)r.tv_sec, r.tv_nsec / 1000000,
	       (long)b.tv_sec, b.tv_nsec / 1000000);
	fflush(stdout);
}

static void hex(const char *tag, const uint8_t *p, size_t n)
{
	size_t i;

	printf("      %s", tag);
	for (i = 0; i < n && i < 64; i++)
		printf("%s%02x", i % 4 ? "" : " ", p[i]);
	if (n > 64)
		printf(" ...(%zu bytes)", n);
	printf("\n");
}

struct server { uint32_t prog, vers, pid, cid; };
static struct server servers[64];
static int nservers;

static struct chan ch;
static uint8_t rbuf[8 * MAXFRAME];
static size_t rlen;

/* a DATA frame body is [pacmark][ONC RPC message]; control frames have no pacmark */
static uint32_t pacmark(uint32_t len, uint32_t mid)
{
	return (len & 0xffff) | ((mid & 0xff) << 16) | (1u << 30) | (1u << 31);	/* one fragment: first and last */
}

static size_t build_frame(uint8_t *f, uint32_t type, uint32_t src_cid, uint32_t dst_pid, uint32_t dst_cid,
			  const uint8_t *body, uint32_t n)
{
	uint32_t extra = type == CMD_DATA ? 4 : 0;

	put_le(f + 0, 1);		/* router version */
	put_le(f + 4, type);
	put_le(f + 8, 1);		/* src_pid: apps */
	put_le(f + 12, src_cid);
	put_le(f + 16, 0);		/* confirm_rx */
	put_le(f + 20, n + extra);	/* size counts the pacmark */
	put_le(f + 24, dst_pid);
	put_le(f + 28, dst_cid);
	if (extra)
		put_le(f + HDR, pacmark(n, 1));
	memcpy(f + HDR + extra, body, n);
	return HDR + extra + n;
}

static void send_frame(uint32_t type, uint32_t src_cid, uint32_t dst_pid, uint32_t dst_cid,
		       const uint8_t *body, uint32_t n)
{
	uint8_t f[HDR + 4 + MAXFRAME];
	size_t total = build_frame(f, type, src_cid, dst_pid, dst_cid, body, n);

	printf("[%6.2f] %s type=%s(%u) src_cid=%08x dst=%u/%08x size=%u (frame %zu bytes)\n", now() - t0,
	       do_send ? "SEND" : "WOULD SEND (no --send)", cmdname(type), type, src_cid, dst_pid, dst_cid,
	       (unsigned)le(f + 20), total);
	hex("frame", f, total);
	if (!do_send) {
		fflush(stdout);
		return;
	}
	stamp("before write");
	for (int k = 0; k < 200 && ch_write(&ch, f, total) < 0; k++)
		usleep(5000);
	stamp("after write");
}

static uint32_t want_prog, want_vers, xid = 0x5a5a0001, client_cid = 0x00000040;
static int do_null, did_null, got_reply, saw_hello, sent_hello;

static void frame(const uint8_t *h, const uint8_t *b, uint32_t n)
{
	uint32_t type = le(h + 4);

	printf("[%6.2f] RECV ver=%u type=%s(%u) src=%u/%08x dst=%u/%08x confirm=%u size=%u\n", now() - t0,
	       le(h), cmdname(type), type, le(h + 8), le(h + 12), le(h + 24), le(h + 28), le(h + 16), n);
	if (type == CMD_HELLO) {
		saw_hello = 1;
		hex("body", b, n);
	} else if (type == CMD_NEW_SERVER && n >= 20) {
		struct server s = { le(b + 4), le(b + 8), le(b + 12), le(b + 16) };

		printf("      NEW_SERVER prog=%08x vers=%08x at %u/%u\n", s.prog, s.vers, s.pid, s.cid);
		if (nservers < 64)
			servers[nservers++] = s;
	} else if (type == CMD_DATA && n >= 16 && (le(b) & 0xffff) + 4 == n && be(b + 8) == 1) {
		/* [pacmark][xid][type = reply][reply_stat]... (the RPC part is big endian) */
		printf("      RPC REPLY xid=%08x reply_stat=%u (pacmark %08x)\n", be(b + 4), be(b + 12), le(b));
		if (be(b + 4) == xid)
			got_reply = 1;
		hex("rpc", b + 4, n - 4);
	} else {
		hex("body", b, n);
	}
}

static void pump(int ms)
{
	int r = ch_read(&ch, rbuf + rlen, sizeof(rbuf) - rlen);

	if (r > 0)
		rlen += r;
	else
		usleep(ms * 1000);
	if (mstate(&ch) != SMD_SS_OPENED) {
		printf("[%6.2f] the modem half is %s: nothing more is written\n", now() - t0, sname(ch.rcv->state));
		exit(3);
	}
	while (rlen >= HDR) {
		uint32_t n = le(rbuf + 20);

		if (n > MAXFRAME) {
			printf("[%6.2f] bad frame size %u: stop reading\n", now() - t0, n);
			hex("head", rbuf, rlen);
			rlen = 0;
			return;
		}
		if (rlen < HDR + n)
			break;
		frame(rbuf, rbuf + HDR, n);
		memmove(rbuf, rbuf + HDR + n, rlen - HDR - n);
		rlen -= HDR + n;
	}
}

static void build_null_call(uint8_t *rpc, uint32_t prog, uint32_t vers)
{
	memset(rpc, 0, 40);
	put_be(rpc, xid);
	put_be(rpc + 4, 0);	/* call */
	put_be(rpc + 8, 2);	/* rpc version */
	put_be(rpc + 12, prog);
	put_be(rpc + 16, vers);
	put_be(rpc + 20, 0);	/* procedure 0: NULL; credentials and verifier: flavor 0, length 0 */
}

int main(int argc, char **argv)
{
	int secs = 10, hello = 0, i, attach_only = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-H")) hello = 1;
		else if (!strcmp(argv[i], "--send")) do_send = 1;
		else if (!strcmp(argv[i], "--attach-only")) attach_only = 1;
		else if (!strcmp(argv[i], "--dry-frame") && i + 2 < argc) {
			uint8_t rpc[40], f[HDR + 4 + 40];
			uint32_t prog = strtoul(argv[i + 1], 0, 16), vers = strtoul(argv[i + 2], 0, 16);

			build_null_call(rpc, prog, vers);
			hex("frame that would be sent to 0/1 (nothing is sent):", f, build_frame(f, CMD_DATA, client_cid, 0, 1, rpc, sizeof rpc));
			return 0;
		}
		else if (!strcmp(argv[i], "-N") && i + 2 < argc) {	/* handshake already done by an earlier run */
			want_prog = strtoul(argv[++i], 0, 16);
			want_vers = strtoul(argv[++i], 0, 16);
			do_null = 1;
			sent_hello = 1;
			servers[nservers++] = (struct server){ want_prog, want_vers, 0, 1 };
		} else if (!strcmp(argv[i], "-n") && i + 2 < argc) {
			want_prog = strtoul(argv[++i], 0, 16);
			want_vers = strtoul(argv[++i], 0, 16);
			do_null = 1;
		} else {
			fprintf(stderr, "usage: %s [-t SEC] [--attach-only] [-H] [-n PROG VERS | -N PROG VERS] [--send] | --dry-frame PROG VERS\n", argv[0]);
			return 2;
		}
	}
	if (do_null && !hello && !sent_hello) {
		fprintf(stderr, "-n needs -H (the router handshake comes first)\n");
		return 2;
	}
	if (smd_map(NULL) || smd_lock("/run/smd-rpc.lock"))
		return 1;
	{
		const char *err = smd_find(&ch, "RPCCALL"), *why;
		int attached;

		if (err) {
			fprintf(stderr, "RPCCALL: %s\n", err);
			return 1;
		}
		printf("RPCCALL cid %u ctype %#x fifo %u: apps=%s modem=%s\n", ch.cid, ch.ctype, ch.fifo,
		       sname(ch.snd->state), sname(ch.rcv->state));
		if (attach_only && ch.snd->state != SMD_SS_OPENED) {
			fprintf(stderr, "--attach-only: the channel is not OPENED by an earlier run, nothing written\n");
			return 1;
		}
		if (smd_open(&ch, 3000, &why, &attached)) {
			fprintf(stderr, "cannot use the channel: %s\n", why);
			return 1;
		}
		printf("channel %s: apps=%s modem=%s\n", attached ? "attached" : "opened",
		       sname(ch.snd->state), sname(ch.rcv->state));
	}
	t0 = now();
	printf("%s\n", !do_send ? "no --send: nothing will be written to the channel" :
	       hello ? "will send HELLO" : "listening only, writing nothing");
	stamp("start");
	while (now() - t0 < secs) {
		pump(100);
		/* our HELLO goes out after the modem's, or after 5 s of silence (said on the log) */
		if (hello && !sent_hello && (saw_hello || now() - t0 > 5)) {
			uint8_t body[20] = { 0 };

			if (!saw_hello)
				printf("[%6.2f] no HELLO from the modem after 5 s: sending ours first\n", now() - t0);
			put_le(body, CMD_HELLO);
			send_frame(CMD_HELLO, 0xfffffffe, 0, 0xfffffffe, body, sizeof(body));
			sent_hello = 1;
		}
		if (do_null && sent_hello && !did_null) {
			for (i = 0; i < nservers; i++) {
				if (servers[i].prog == want_prog && servers[i].vers == want_vers) {
					uint8_t rpc[40];

					build_null_call(rpc, want_prog, want_vers);
					send_frame(CMD_DATA, client_cid, servers[i].pid, servers[i].cid, rpc, sizeof(rpc));
					did_null = 1;
					break;
				}
			}
		}
		if (got_reply || (did_null && !do_send))
			break;
		if (did_null && now() - t0 > 1 && (int)(now() - t0) != (int)(now() - t0 - 0.1))
			stamp("waiting for the reply");
	}
	stamp("end");
	printf("done: %d servers announced, null call %s\n", nservers,
	       !do_null ? "not asked" : got_reply ? "answered" : did_null ? "NOT answered" : "not sent (server not announced)");
	return 0;
}
