// SPDX-License-Identifier: GPL-2.0-only
/*
 * smdat: talk AT commands to the HTC HD2 radio processor through the "DS"
 * shared memory channel, from user space, with no kernel driver. One shot:
 * open, send, print, close. For a long-lived connection use smdd.
 *
 * WARNING: unlike smemdump this program WRITES: to the channel half that
 * belongs to Linux (apps.state/flags/head, modem.tail), optionally to the SMSM
 * apps state word, and it rings the modem doorbell (physical 0xac100400). It
 * does not touch NAND, flash, the radio firmware or any NV item. Read the
 * header of smdchan.h for the open/close protocol and why it changed.
 *
 * Safety rules built in:
 *   - read-only AT commands only (atfilter.h), ATD and vendor commands never;
 *   - ONE command per run unless --multi (a hang of the phone after a batch
 *     of seven queries cannot be traced to one of them);
 *   - the channel is opened only when the modem half is OPENING (a free
 *     channel), or attached to when both halves are OPENED (an earlier run
 *     left it so). At exit the tool DETACHES: it leaves the channel OPENED
 *     and writes nothing. It never closes unless --close, because a close
 *     leaves the modem in CLOSING with no known way back (measured).
 *
 * Build: arm-linux-gnueabihf-gcc -Os -static -o smdat smdat.c   (see build.sh)
 * Run (root):  smdat -v AT ATI
 *              smdat --dry-run          (map read-only, report, write nothing)
 *              smdat --listen 20        (open, print what the modem says by itself)
 */
#include <ctype.h>
#include <signal.h>
#include "smdchan.h"
#include "atfilter.h"

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

static void show_text(const uint8_t *p, int n)
{
	for (int i = 0; i < n; i++) {
		if (p[i] == '\r') printf("\\r");
		else if (p[i] == '\n') printf("\\n\n      ");
		else if (isprint(p[i])) putchar(p[i]);
		else printf("\\x%02x", p[i]);
	}
}

/* the modem answers in numeric form ("0\r" = OK, "4\r" = ERROR: V0); text form is accepted too */
static int final_result(const char *all)
{
	if (strstr(all, "OK\r") || strstr(all, "ERROR") || strstr(all, "NO CARRIER") || strstr(all, "NO ANSWER"))
		return 1;
	for (const char *p = all; *p; ) {
		const char *e = p;
		while (*e && *e != '\r' && *e != '\n') e++;
		if (e - p == 1 && strchr("03478", *p) && *e == '\r')	/* a whole line that is one result digit */
			return 1;
		p = *e ? e + 1 : e;
	}
	return 0;
}

/* read what comes during 'ms' milliseconds; stop early on a final result */
static int collect(struct chan *c, int ms, int stop_on_final)
{
	uint8_t buf[256];
	char all[4096];
	int total = 0, final = 0;
	long end = now_ms() + ms;

	all[0] = 0;
	while (now_ms() < end && !stop) {
		if (c->rcv->state != SMD_SS_OPENED) {
			printf("   (the modem left OPENED: %s)\n", sname(c->rcv->state));
			break;
		}
		int n = ch_read(c, buf, sizeof buf);
		if (n > 0) {
			printf("   <- ");
			show_text(buf, n);
			printf("\n");
			fflush(stdout);
			if (total + n < (int)sizeof all - 1) {
				memcpy(all + total, buf, n);
				total += n;
				all[total] = 0;
			}
			if (stop_on_final && final_result(all))
				final = 1;
			if (final) {
				end = now_ms() + 150;	/* short grace for trailing bytes */
				stop_on_final = 0;
			}
		} else {
			usleep(2000);
		}
	}
	return total;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: smdat [--close] [--smsm] [--unsafe] [--multi] [--dry-run] [--channel NAME] [--listen SECONDS] [--timeout SECONDS] [-v] [COMMAND...]\n"
		"  COMMAND   an AT command (read-only ones only, unless --unsafe); \"AT\" is the default\n"
		"  --multi   allow more than one command in this run (default: one)\n"
		"  --close   at the end CLOSE the channel (apps CLOSED). The modem then stays CLOSING: the channel is\n"
		"            unusable until the next reboot. Default: leave it OPENED for the next run.\n"
		"  --smsm    first set INIT|SMDINIT|RPCINIT|RUN in the apps SMSM word (not undone before reboot)\n"
		"  --listen  after opening, just print what the modem sends for that many seconds\n"
		"  --dry-run map and read everything, write nothing, ring no doorbell\n"
		"  --watch S read-only: for S seconds print every change of the channel halves, the SMSM words\n"
		"            and the proc_comm slots, with a millisecond clock (implies --dry-run)\n"
		"  -v        print the channel state timeline on stderr\n");
}

int main(int argc, char **argv)
{
	const char *chname = "DS", *fake = NULL;
	int do_close = 0, do_smsm = 0, unsafe = 0, multi = 0, listen_s = 0, timeout_s = 5, watch_s = 0, first_cmd = argc;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--smsm")) do_smsm = 1;
		else if (!strcmp(argv[i], "--close")) do_close = 1;
		else if (!strcmp(argv[i], "--unsafe")) unsafe = 1;
		else if (!strcmp(argv[i], "--multi")) multi = 1;
		else if (!strcmp(argv[i], "--dry-run")) dry_run = 1;
		else if (!strcmp(argv[i], "-v")) verbose = 1;
		else if (!strcmp(argv[i], "--fake") && i + 1 < argc) fake = argv[++i];	/* test only */
		else if (!strcmp(argv[i], "--channel") && i + 1 < argc) chname = argv[++i];
		else if (!strcmp(argv[i], "--listen") && i + 1 < argc) listen_s = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--watch") && i + 1 < argc) { watch_s = atoi(argv[++i]); dry_run = 1; }
		else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) timeout_s = atoi(argv[++i]);
		else if (argv[i][0] == '-' && argv[i][1] == '-') { usage(); return 2; }
		else { first_cmd = i; break; }
	}
	/* check every command before touching the phone */
	if (argc - first_cmd > 1 && !multi) {
		fprintf(stderr, "refused: %d commands in one run; send one per run (or --multi if you accept not knowing which one hurt)\n",
			argc - first_cmd);
		return 2;
	}
	for (int i = first_cmd; i < argc; i++) {
		if (is_forbidden(argv[i])) {
			fprintf(stderr, "refused (never sent): %s\n", argv[i]);
			return 2;
		}
		if (!unsafe && !is_safe(argv[i])) {
			fprintf(stderr, "refused (not a read-only command, use --unsafe if you mean it): %s\n", argv[i]);
			return 2;
		}
	}

	if (smd_map(fake))
		return 1;
	if (!dry_run) {
		char lk[300];
		snprintf(lk, sizeof lk, "%s.lock", fake ? fake : "/run/smd-ds");
		if (smd_lock(lk))
			return 1;
	}
	struct chan c;
	const char *err = smd_find(&c, chname);
	if (err) { fprintf(stderr, "%s\n", err); return 1; }

	printf("channel '%s' cid=%u ctype=0x%x fifo=%u  apps=%s modem=%s  %s\n", chname, c.cid, c.ctype, c.fifo,
	       sname(c.snd->state), sname(c.rcv->state), dry_run ? "(dry run)" : "");
	if (c.snd->state == SMD_SS_OPENED && c.rcv->state == SMD_SS_OPENED)
		printf("the channel is OPENED on both sides (an earlier run or smdd left it so): a real run attaches\n");
	else if (c.snd->state != SMD_SS_CLOSED || c.rcv->state != SMD_SS_OPENING)
		fprintf(stderr, "note: apps %s / modem %s is neither a free channel (CLOSED/OPENING) nor an open one "
			"(OPENED/OPENED). %s\n", sname(c.snd->state), sname(c.rcv->state),
			dry_run ? "A real run would wait up to 3 s, then refuse and write nothing." :
			"Waiting up to 3 s; if it does not change, nothing is written and the run refuses.");
	if (watch_s) {
		volatile struct smem_shared *sh = (volatile void *)smem;
		unsigned ss;
		volatile uint32_t *st = item(SMEM_SMSM_SHARED_STATE, &ss);
		long end = now_ms() + watch_s * 1000L, t00 = now_ms();
		uint32_t last[16];
		memset(last, 0xff, sizeof last);
		while (now_ms() < end) {
			uint32_t cur[16] = {
				c.snd->state, c.rcv->state,
				c.snd->head, c.snd->tail, c.rcv->head, c.rcv->tail,
				(c.rcv->fDSR << 0) | (c.rcv->fCTS << 1) | (c.rcv->fCD << 2),
				st ? st[0] : 0, st ? st[1] : 0,
				sh->proc_comm[0].command, sh->proc_comm[0].status,	/* apps -> modem */
				sh->proc_comm[1].command, sh->proc_comm[1].status,	/* modem state (READY?) */
			};
			if (memcmp(cur, last, sizeof cur)) {
				printf("[+%6ld ms] apps=%s modem=%s  apps.head=%u tail=%u modem.head=%u tail=%u modem.DSR/CTS/CD=%x  "
				       "SMSM apps=%08x modem=%08x  pcom[0]=%x/%x pcom[1]=%x/%x\n", now_ms() - t00,
				       sname(cur[0]), sname(cur[1]), cur[2], cur[3], cur[4], cur[5], cur[6], cur[7], cur[8],
				       cur[9], cur[10], cur[11], cur[12]);
				fflush(stdout);
				memcpy(last, cur, sizeof last);
			}
			usleep(2000);
		}
		return 0;
	}
	if (dry_run) {
		printf("dry run: would %sopen the channel and send %d command(s); nothing written\n",
		       do_smsm ? "set the SMSM apps word, " : "", argc > first_cmd ? argc - first_cmd : (listen_s ? 0 : 1));
		return 0;
	}

	/* a clean close even on ^C / kill: the worst thing is to leave the channel half open */
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGHUP, on_sig);

	if (do_smsm) {
		unsigned ss;
		volatile uint32_t *st = item(SMEM_SMSM_SHARED_STATE, &ss);
		if (!st || ss < 8) { fprintf(stderr, "no SMSM state\n"); return 1; }
		volatile uint32_t *apps = st + (nway ? 0 : 1);
		uint32_t v = R32(apps) | SMSM_INIT | SMSM_SMDINIT | SMSM_RPCINIT | SMSM_RUN;
		printf("SMSM apps word 0x%08x -> 0x%08x\n", R32(apps), v);
		W32(apps, v);
		doorbell(5);
		usleep(300000);
	}

	const char *why = NULL;
	int attached;
	if (smd_open(&c, 3000, &why, &attached)) {
		fprintf(stderr, "open failed: %s\n", why);
		printf("after: apps=%s modem=%s\n", sname(c.snd->state), sname(c.rcv->state));
		return 1;
	}
	printf("%s: apps=%s modem=%s\n", attached ? "attached" : "opened", sname(c.snd->state), sname(c.rcv->state));
	/* the modem may have text for us at once */
	collect(&c, 300, 0);

	static const char *const dflt[] = { "AT" };
	const char *const *cmds = (const char *const *)&argv[first_cmd];
	int ncmd = argc - first_cmd;
	if (ncmd == 0 && !listen_s) {
		cmds = dflt;
		ncmd = 1;
	}
	for (int i = 0; i < ncmd && !stop; i++) {
		char line[140];
		int n = snprintf(line, sizeof line, "%s\r", cmds[i]);
		printf("-> %s\n", cmds[i]);
		if (c.rcv->state != SMD_SS_OPENED) {
			printf("   not sent: the modem half is %s\n", sname(c.rcv->state));
			break;
		}
		if (ch_write(&c, (const uint8_t *)line, n) < 0)
			printf("   write failed: FIFO full\n");
		else
			collect(&c, timeout_s * 1000, 1);
	}
	if (listen_s && !stop) {
		printf("listening for %d s (incoming call, SMS and signal reports show up here)\n", listen_s);
		collect(&c, listen_s * 1000, 0);
	}
	/* anything the modem still says is read before we close, so no half message is left in the FIFO */
	collect(&c, 200, 0);

	if (!do_close) {
		printf("detached: apps=%s modem=%s (channel left OPENED for the next run; nothing written)\n",
		       sname(c.snd->state), sname(c.rcv->state));
		return 0;
	}
	unsigned m = smd_close(&c, 3000);
	printf("closed: apps=%s modem=%s\n", sname(c.snd->state), sname(m));
	if (m != SMD_SS_OPENING) {
		fprintf(stderr, "NOTE: the modem is %s, not OPENING: the channel is unusable until the next reboot "
			"(a later run refuses on its own).\n", sname(m));
		return 3;
	}
	return 0;
}
