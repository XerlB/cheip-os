// SPDX-License-Identifier: GPL-2.0-only
/*
 * smdd: bridge the HTC HD2 modem's "DS" SMD channel (an AT interpreter) to a
 * pty, from user space. Plain AT clients (picocom, chat, socat, a script) use
 * the pty like a serial port:
 *
 *      smdd --link /run/smd/DS &        picocom /run/smd/DS
 *
 * The channel is opened ONCE per boot and is never closed: on
 * SIGTERM/SIGINT/SIGHUP smdd DETACHES and leaves it OPENED, a later smdd or
 * smdat attaches to it. Closing leaves the modem in CLOSING with no known
 * way back (measured, see TELEPHONY.md). While nothing reads, the modem's
 * output piles up in its 8 KiB FIFO, so keep smdd running. See smdchan.h
 * for the protocol and the rules about who may write which field.
 *
 * Reading is by polling (the modem's interrupt is VIC irq 0, which Linux
 * cannot take, see TELEPHONY.md): 2 ms steps for 300 ms after any traffic,
 * then --idle-ms (default 20). Cost on the phone: negligible (CPU spends
 * ~0.1 % reading 20 words per second of uncached SMEM).
 *
 * Policy. Everything a client sends passes line by line (CR or LF ends a
 * line) through atfilter.h: commands that are never sent (ATD, AT@, AT$,
 * AT+HTC*, chains with ';') and, unless --raw, everything that is not a
 * read-only query. A refused line is answered "ERROR" to the client and not
 * sent. --raw lifts the second rule only (radio on/off, SMS, PIN etc. are then
 * the client's responsibility: ModemManager needs --raw, and a SIM, and the
 * user's agreement).
 *
 * Build: see build.sh (static ARM). Test on a PC: fakemodem + test.sh.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <termios.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "smdchan.h"
#include "atfilter.h"

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

static int raw_policy;
static const char *link_path;

static void say(const char *fmt, ...)
{
	va_list ap;
	char ts[32];
	time_t t = time(NULL);
	strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
	fprintf(stderr, "smdd %s: ", ts);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/* client -> modem line assembly and policy */
struct lbuf { char b[200]; int n; int over; };

static const char *const ERR = "\r\nERROR\r\n";

/* returns 1 and fills 'out' (line + CR) when the finished line may be sent */
static int line_done(struct lbuf *l, char *out, int outsz, int *client_reply)
{
	int ok;
	*client_reply = 0;
	if (l->over) {
		l->n = l->over = 0;
		*client_reply = 1;
		return 0;
	}
	l->b[l->n] = 0;
	/* trim */
	char *s = l->b;
	while (*s == ' ' || *s == '\t') s++;
	int n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
	l->n = 0;
	if (!n)
		return 0;			/* empty line: nothing to send */
	ok = !is_forbidden(s) && (raw_policy || is_safe(s));
	if (!ok) {
		say("refused: %s", s);
		*client_reply = 1;
		return 0;
	}
	return snprintf(out, outsz, "%s\r", s);
}

static int open_pty(int *slave_keep)
{
	int m = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (m < 0 || grantpt(m) || unlockpt(m)) { perror("pty"); return -1; }
	const char *sn = ptsname(m);
	int s = open(sn, O_RDWR | O_NOCTTY);	/* kept open so the pty never reports hangup to a late client */
	if (s < 0) { perror(sn); return -1; }
	struct termios t;
	tcgetattr(s, &t);
	cfmakeraw(&t);
	tcsetattr(s, TCSANOW, &t);
	*slave_keep = s;
	if (link_path) {
		char dir[200];
		snprintf(dir, sizeof dir, "%s", link_path);
		char *sl = strrchr(dir, '/');
		if (sl && sl != dir) { *sl = 0; mkdir(dir, 0755); }
		unlink(link_path);
		if (symlink(sn, link_path)) { perror(link_path); return -1; }
	}
	say("pty %s%s%s", sn, link_path ? " <- " : "", link_path ? link_path : "");
	return m;
}

int main(int argc, char **argv)
{
	const char *chname = "DS", *fake = NULL;
	int idle_ms = 20, do_close = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-v")) verbose = 1;
		else if (!strcmp(argv[i], "--close")) do_close = 1;
		else if (!strcmp(argv[i], "--raw")) raw_policy = 1;
		else if (!strcmp(argv[i], "--link") && i + 1 < argc) link_path = argv[++i];
		else if (!strcmp(argv[i], "--channel") && i + 1 < argc) chname = argv[++i];
		else if (!strcmp(argv[i], "--idle-ms") && i + 1 < argc) idle_ms = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--fake") && i + 1 < argc) fake = argv[++i];	/* test only */
		else {
			fprintf(stderr, "usage: smdd [-v] [--close] [--raw] [--link PATH] [--channel NAME] [--idle-ms N]\n"
				"  --close      on exit CLOSE the channel (the modem then stays CLOSING until reboot); default: detach\n"
				"  --link PATH  symlink to the pty (default: only the printed /dev/pts/N)\n"
				"  --raw        also pass non read-only commands (ATD & vendor commands stay refused)\n");
			return 2;
		}
	}
	if (idle_ms < 2 || idle_ms > 1000)
		idle_ms = 20;
	if (smd_map(fake))
		return 1;
	{
		char lk[300];
		snprintf(lk, sizeof lk, "%s.lock", fake ? fake : "/run/smd-ds");
		if (smd_lock(lk))
			return 1;
	}
	struct chan c;
	const char *err = smd_find(&c, chname);
	if (err) { fprintf(stderr, "%s\n", err); return 1; }

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGHUP, on_sig);
	signal(SIGPIPE, SIG_IGN);

	const char *why;
	int attached;
	if (smd_open(&c, 3000, &why, &attached)) {
		say("open failed: %s (apps=%s modem=%s)", why, sname(c.snd->state), sname(c.rcv->state));
		return 1;
	}
	say("channel %s %s (apps=%s modem=%s), policy %s", chname, attached ? "attached" : "opened", sname(c.snd->state), sname(c.rcv->state),
	    raw_policy ? "raw (all but forbidden)" : "read-only queries");

	int slave = -1;
	int pm = open_pty(&slave);
	if (pm < 0) {
		return 1;
	}

	struct lbuf lb = { .n = 0 };
	uint8_t outq[4096];			/* to the modem, waiting for FIFO room */
	int outn = 0;
	long busy_until = 0;
	int rc = 0;

	while (!stop) {
		/* the modem left OPENED on its own (crash, reset): do not keep poking, close and stop */
		if (mstate(&c) != SMD_SS_OPENED) {
			say("the modem half is %s: leaving the channel alone (nothing written)", sname(c.rcv->state));
			rc = 3;
			break;
		}
		struct pollfd p = { .fd = pm, .events = POLLIN };
		int ready = poll(&p, 1, (now_ms() < busy_until) ? 2 : idle_ms);
		if (ready < 0 && errno != EINTR)
			break;

		/* client -> modem */
		if (ready > 0 && (p.revents & POLLIN) && outn + 256 <= (int)sizeof outq) {
			char in[256];
			int n = read(pm, in, sizeof in);
			for (int i = 0; i < n; i++) {
				char ch = in[i], out[210];
				if (ch == '\r' || ch == '\n') {
					int cr, k = line_done(&lb, out, sizeof out, &cr);
					if (k > 0 && outn + k <= (int)sizeof outq) {
						memcpy(outq + outn, out, k);
						outn += k;
						busy_until = now_ms() + 300;
					}
					if (cr)
						(void)!write(pm, ERR, strlen(ERR));
				} else if (lb.n < (int)sizeof lb.b - 1) {
					lb.b[lb.n++] = ch;
				} else {
					lb.over = 1;
				}
			}
		}
		if (outn) {
			int k = outn > 256 ? 256 : outn;
			if (ch_write(&c, outq, k) > 0) {
				outn -= k;
				memmove(outq, outq + k, outn);
				tl("sent %d bytes to the modem", k);
			}
		}
		/* modem -> client; if nobody reads the pty the write fails with EAGAIN and the data is dropped */
		uint8_t buf[256];
		int n;
		while ((n = ch_read(&c, buf, sizeof buf)) > 0) {
			(void)!write(pm, buf, n);
			busy_until = now_ms() + 300;
		}
	}

	say("%s: stopping", stop ? "signal" : "channel lost");
	if (link_path)
		unlink(link_path);
	close(pm);
	close(slave);
	if (!do_close || rc) {
		say("detached: apps=%s modem=%s (channel left as it is, nothing written)", sname(c.snd->state), sname(c.rcv->state));
		return rc;
	}
	unsigned m = smd_close(&c, 3000);
	say("closed: apps=%s modem=%s%s", sname(c.snd->state), sname(m),
	    m == SMD_SS_OPENING ? "" : " (the modem stays there: unusable until reboot)");
	return m == SMD_SS_OPENING ? 0 : 3;
}
