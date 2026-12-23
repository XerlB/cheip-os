// SPDX-License-Identifier: GPL-2.0-only
/*
 * smdtty-filter: a read-only AT filter in front of /dev/ttyHTCLEO0.
 *
 * The htcleo-smd-tty driver filters nothing. For the first live tests,
 * and whenever a person or a script (not ModemManager) talks to the modem,
 * put this between: it makes a pty, and every line a client sends goes through
 * atfilter.h (the policy of smdd): read-only queries pass, everything else is
 * answered "ERROR" to the client and NOT sent; ATD, AT@, AT$, AT+HTC* and
 * chains with ';' are never sent, even with --raw.
 *
 *      smdtty-filter --link /run/smd/DS &        picocom /run/smd/DS
 *
 * Closing the tty at exit does not close the SMD channel (that is the
 * driver's rule). ModemManager cannot be put behind this filter: a pty has no
 * udev event, so it never sees it. See TELEPHONY.md.
 *
 * Build: gcc -O1 -Wall -Wextra -I. -o smdtty-filter smdtty-filter.c
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "atfilter.h"

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

static void say(const char *fmt, ...)
{
	va_list ap;
	char ts[32];
	time_t t = time(NULL);

	strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
	fprintf(stderr, "smdtty-filter %s: ", ts);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static int raw_tty(int fd)
{
	struct termios t;

	if (tcgetattr(fd, &t))
		return -1;
	cfmakeraw(&t);
	return tcsetattr(fd, TCSANOW, &t);
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/ttyHTCLEO0", *link_path = NULL;
	int raw_policy = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--raw")) raw_policy = 1;
		else if (!strcmp(argv[i], "--tty") && i + 1 < argc) dev = argv[++i];
		else if (!strcmp(argv[i], "--link") && i + 1 < argc) link_path = argv[++i];
		else {
			fprintf(stderr, "usage: smdtty-filter [--tty DEV] [--link PATH] [--raw]\n"
				"  --raw  also pass non read-only commands (ATD, AT@, AT$, AT+HTC*, ';' stay refused)\n");
			return 2;
		}
	}
	int tf = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (tf < 0) { perror(dev); return 1; }
	raw_tty(tf);

	int m = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (m < 0 || grantpt(m) || unlockpt(m)) { perror("pty"); return 1; }
	const char *sn = ptsname(m);
	int keep = open(sn, O_RDWR | O_NOCTTY);	/* so the pty never reports hangup to a late client */
	if (keep < 0) { perror(sn); return 1; }
	raw_tty(keep);
	if (link_path) {
		char dir[200], *sl;

		snprintf(dir, sizeof dir, "%s", link_path);
		sl = strrchr(dir, '/');
		if (sl && sl != dir) { *sl = 0; mkdir(dir, 0755); }
		unlink(link_path);
		if (symlink(sn, link_path)) { perror(link_path); return 1; }
	}
	say("%s <-> pty %s%s%s, policy %s", dev, sn, link_path ? " <- " : "", link_path ? link_path : "",
	    raw_policy ? "raw (all but forbidden)" : "read-only queries");
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGHUP, on_sig);
	signal(SIGPIPE, SIG_IGN);

	char line[200];
	int ln = 0, over = 0;
	static const char ERR[] = "\r\nERROR\r\n";

	while (!stop) {
		struct pollfd p[2] = { { .fd = m, .events = POLLIN }, { .fd = tf, .events = POLLIN } };
		int r = poll(p, 2, 200);

		if (r < 0 && errno != EINTR)
			break;
		if (r <= 0)
			continue;
		if (p[1].revents & (POLLHUP | POLLERR)) {
			say("the tty hung up (the driver lost the modem?): stopping, nothing more written");
			break;
		}
		if (p[1].revents & POLLIN) {		/* modem -> client */
			char b[256];
			int n = read(tf, b, sizeof b);

			if (n > 0)
				(void)!write(m, b, n);
		}
		if (p[0].revents & POLLIN) {		/* client -> modem, line by line */
			char in[256];
			int n = read(m, in, sizeof in);

			for (int i = 0; i < n; i++) {
				char ch = in[i];

				if (ch != '\r' && ch != '\n') {
					if (ln < (int)sizeof line - 1) line[ln++] = ch; else over = 1;
					continue;
				}
				line[ln] = 0;
				char *s = line;
				while (*s == ' ' || *s == '\t') s++;
				int k = strlen(s);
				while (k && (s[k - 1] == ' ' || s[k - 1] == '\t')) s[--k] = 0;
				int bad = over;
				if (k && !over) {
					if (is_forbidden(s) || (!raw_policy && !is_safe(s))) {
						say("refused: %s", s);
						bad = 1;
					} else {
						char out[210];
						int o = snprintf(out, sizeof out, "%s\r", s);

						if (write(tf, out, o) != o)
							say("short write to the tty (%s)", strerror(errno));
					}
				}
				if (bad)
					(void)!write(m, ERR, sizeof ERR - 1);
				ln = over = 0;
			}
		}
	}
	say("stopping (the SMD channel is not closed by this)");
	if (link_path)
		unlink(link_path);
	return 0;
}
