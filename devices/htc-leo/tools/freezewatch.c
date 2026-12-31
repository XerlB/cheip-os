// SPDX-License-Identifier: GPL-2.0-only
/*
 * freezewatch: a heartbeat for the HTC HD2 when something may freeze it
 * (see ../FREEZE.md). It writes NOTHING to the modem, the shared memory or any
 * register: it only reads /proc files, /dev/kmsg and (with --smem) the shared
 * memory read only, and sends one line per second to the PC over UDP.
 *
 * What it is made for. Three times the phone froze with this signature: ping
 * answered, new ssh logins stalled in the banner exchange, user space dead.
 * Afterwards nothing was left to read. This program runs BEFORE a risky step
 * and answers, from the PC side, the questions that tell the causes apart:
 *   - is the kernel still scheduling at all? (the heartbeat thread runs at a
 *     real-time priority with --rt, its lateness is printed: "late=")
 *   - are normal tasks stuck, and in what? Four small "canary" threads run at
 *     normal priority: "sched" (sleep and count: pure scheduling), "read"
 *     (an O_DIRECT read of the root device: the SD card), "exec" (fork and exec
 *     of /bin/true: what sshd needs), "write" (append + fdatasync of a file).
 *     A canary that did not finish for a while is shown as STUCK(seconds).
 *   - interrupt storm? per-second deltas of /proc/interrupts, STORM flag.
 *   - memory or I/O pressure? /proc/meminfo, PSI (the files of /proc/pressure).
 *   - did the modem stop answering proc_comm, or crash? the proc_comm words,
 *     the SMSM words (SMSM_RESET = "the modem says it crashed") and the
 *     DIAG error text, read from the shared memory (--smem).
 *   - did the CPU or the memory bus slow down? --speed times two fixed loops.
 *   - what did the kernel say? /dev/kmsg is forwarded as "K ..." lines (a
 *     poor man's netconsole that works as long as this thread is scheduled).
 * When a canary is stuck, --sysrq asks the kernel (through a file opened at
 * start, so no new process is needed) to print the blocked tasks (SysRq w);
 * the kernel messages come out through the same UDP stream.
 *
 * Everything the program needs is opened at the start (files, socket, memory
 * map, sysrq) and locked in RAM (--rt): when the root file system is stuck the
 * program does not need it. Run it from /run (tmpfs), not from the SD card.
 *
 * Usage:  freezewatch -d PC_IP:PORT [options]
 *   -d IP:PORT       send every line as a UDP datagram to the PC (receiver:
 *                    freezewatch-recv.py)
 *   -o FILE          also append every line to FILE (use a tmpfs: /run/fw.log)
 *   --stdout         also print every line on stdout (through an ssh session
 *                    that is already open; printed by a separate thread so a
 *                    stuck terminal never stops the heartbeat)
 *   -i SEC           seconds between lines (default 1)
 *   --rt             SCHED_FIFO priority 20 for the heartbeat and mlockall
 *   --smem           read the shared memory read only (/dev/mem): proc_comm,
 *                    SMSM, DIAG text, state of the DS and RPCCALL channels
 *   --smem-file F    same, from a file (tests on the PC, fakemodem)
 *   --wdt-regs       also read 6 words of the CSR page (offsets 0x38..0x5c,
 *                    where the mainline qcom-wdt driver expects the watchdog of
 *                    this timer block): GUESS, not checked on the QSD8250
 *   --speed          time two fixed loops each line (CPU and memory bus)
 *   --canary-read DEV    O_DIRECT read of 4 KiB from DEV every 2 s (the SD
 *                        card root partition, e.g. /dev/mmcblk1p2); no wear
 *   --canary-exec PATH   fork + exec PATH (e.g. /bin/true) every 5 s
 *   --canary-write FILE  append a line and fdatasync every 10 s (writes the SD)
 *   --stuck SEC      a canary is STUCK after its period + SEC (default 8)
 *   --sysrq          write "w" to /proc/sysrq-trigger when a canary is STUCK
 *                    (once per 60 s); needs root
 *   --no-kmsg        do not forward /dev/kmsg
 *   -n COUNT         stop after COUNT lines (default: run until killed)
 *
 * Build (static ARM): arm-linux-gnueabihf-gcc -Os -Wall -Wextra -static -pthread -I. -o freezewatch freezewatch.c
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include <stdarg.h>
#include <ctype.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* smdchan.h has helpers this program does not call */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "smdchan.h"

#define LINE 1400
#define NCAN 4

/* ---- options ------------------------------------------------------------ */

static int interval_s = 1, opt_rt, opt_smem, opt_speed, opt_sysrq, opt_kmsg = 1, opt_stdout, opt_wdt;
static long stuck_s = 8, max_lines = -1;
static const char *smem_file, *out_file, *can_read_dev, *can_exec_path, *can_write_file;
static volatile sig_atomic_t quit;

static long ms_now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* ---- output: UDP, file, stdout ring -------------------------------------- */

static int sock = -1, outfd = -1, kfd = -1, sysrq_fd = -1;
static struct sockaddr_in dst;
static pthread_mutex_t ring_mx;
static char ring[64][LINE];
static unsigned ring_w, ring_r;
static pthread_cond_t ring_cv = PTHREAD_COND_INITIALIZER;

static void emit(const char *fmt, ...)
{
	char line[LINE];
	va_list ap;
	int n;
	static long t0;

	if (!t0)
		t0 = ms_now();
	n = snprintf(line, sizeof line, "[%8.3f] ", (ms_now() - t0) / 1000.0);
	va_start(ap, fmt);
	n += vsnprintf(line + n, sizeof line - n - 2, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof line - 2)
		n = sizeof line - 2;
	line[n++] = '\n';
	if (sock >= 0)
		(void)sendto(sock, line, n, MSG_DONTWAIT, (struct sockaddr *)&dst, sizeof dst);
	if (outfd >= 0)
		(void)!write(outfd, line, n);
	if (opt_stdout) {
		pthread_mutex_lock(&ring_mx);
		memcpy(ring[ring_w % 64], line, n);
		ring[ring_w % 64][n] = 0;
		ring_w++;
		if (ring_w - ring_r > 64)
			ring_r = ring_w - 64;
		pthread_mutex_unlock(&ring_mx);
		pthread_cond_signal(&ring_cv);
	}
}

static void *printer(void *arg)
{
	char line[LINE];

	(void)arg;
	for (;;) {
		pthread_mutex_lock(&ring_mx);
		while (ring_r == ring_w)
			pthread_cond_wait(&ring_cv, &ring_mx);
		strcpy(line, ring[ring_r % 64]);
		ring_r++;
		pthread_mutex_unlock(&ring_mx);
		fputs(line, stdout);
		fflush(stdout);	/* may block for ever on a dead terminal: only this thread */
	}
	return NULL;
}

/* ---- canaries: normal-priority threads that do something ordinary --------- */

struct canary {
	const char *name;
	long period_ms;
	volatile long last_ok;		/* ms_now() of the last completed round */
	volatile long rounds;
	void (*round)(struct canary *);
	int active;
};
static struct canary can[NCAN];

static void round_sched(struct canary *c) { (void)c; }	/* only sleeping and being woken */

static void round_read(struct canary *c)
{
	(void)c;
	static int fd = -2;
	static void *buf;
	static long n;

	if (fd == -2) {
		fd = open(can_read_dev, O_RDONLY | O_DIRECT);
		if (fd < 0)
			emit("CANARY read: cannot open %s: %s", can_read_dev, strerror(errno));
		if (posix_memalign(&buf, 4096, 4096))
			buf = NULL;
	}
	if (fd < 0 || !buf)
		return;
	if (pread(fd, buf, 4096, (off_t)(n++ % 8192) * 4096) < 0 && errno != EINVAL)
		emit("CANARY read: %s", strerror(errno));
}

static void round_exec(struct canary *c)
{
	pid_t p;
	int st;

	(void)c;
	p = fork();
	if (p == 0) {
		execl(can_exec_path, can_exec_path, (char *)NULL);
		_exit(127);
	}
	if (p > 0)
		waitpid(p, &st, 0);
}

static void round_write(struct canary *c)
{
	static int fd = -2;
	char b[48];
	int n;

	if (fd == -2) {
		fd = open(can_write_file, O_WRONLY | O_CREAT | O_APPEND, 0600);
		if (fd < 0)
			emit("CANARY write: cannot open %s: %s", can_write_file, strerror(errno));
	}
	if (fd < 0)
		return;
	n = snprintf(b, sizeof b, "fw %ld\n", c->rounds);
	if (write(fd, b, n) < 0 || fdatasync(fd) < 0)
		emit("CANARY write: %s", strerror(errno));
}

static void *canary_main(void *arg)
{
	struct canary *c = arg;

	for (;;) {
		c->round(c);
		c->last_ok = ms_now();
		c->rounds++;
		usleep(c->period_ms * 1000);
	}
	return NULL;
}

static void add_canary(int i, const char *name, long period_ms, void (*fn)(struct canary *))
{
	can[i] = (struct canary){ .name = name, .period_ms = period_ms, .round = fn, .active = 1 };
	can[i].last_ok = ms_now();
}

static int start_canaries(void)
{
	pthread_attr_t at;
	pthread_t th;
	int i, started = 0;

	pthread_attr_init(&at);
	pthread_attr_setstacksize(&at, 128 * 1024);	/* mlockall counts the whole stack: keep it small */
	for (i = 0; i < NCAN; i++) {
		if (!can[i].active)
			continue;
		if (pthread_create(&th, &at, canary_main, &can[i]))
			emit("cannot start canary %s", can[i].name);
		else
			started++;
	}
	return started;
}

/* ---- /proc samples ------------------------------------------------------- */

struct pf { const char *path; int fd; char buf[4096]; };
#define PF(p) { .path = p, .fd = -1 }
static struct pf f_load = PF("/proc/loadavg"), f_stat = PF("/proc/stat"), f_mem = PF("/proc/meminfo"),
		 f_irq = PF("/proc/interrupts"), f_sirq = PF("/proc/softirqs"), f_pcpu = PF("/proc/pressure/cpu"),
		 f_pio = PF("/proc/pressure/io"), f_pmem = PF("/proc/pressure/memory");

static void pf_open(struct pf *f) { f->fd = open(f->path, O_RDONLY); }

static char *pf_read(struct pf *f)
{
	ssize_t n;

	if (f->fd < 0)
		return NULL;
	n = pread(f->fd, f->buf, sizeof f->buf - 1, 0);
	if (n <= 0)
		return NULL;
	f->buf[n] = 0;
	return f->buf;
}

static long kv_kb(const char *buf, const char *key)
{
	const char *p = strstr(buf, key);

	return p ? atol(p + strlen(key)) : -1;
}

/* "some avg10=0.00 avg60=... total=123" -> avg10 and total */
static int psi(char *buf, const char *kind, double *avg10, unsigned long long *total)
{
	char *p = buf ? strstr(buf, kind) : NULL;

	if (!p)
		return 0;
	p = strstr(p, "avg10=");
	if (!p)
		return 0;
	*avg10 = atof(p + 6);
	p = strstr(p, "total=");
	*total = p ? strtoull(p + 6, NULL, 10) : 0;
	return 1;
}

static void cat_small(const char *path, char *out, size_t n)
{
	int fd = open(path, O_RDONLY);
	ssize_t r;

	out[0] = 0;
	if (fd < 0)
		return;
	r = read(fd, out, n - 1);
	close(fd);
	if (r < 0)
		r = 0;
	out[r] = 0;
	while (r > 0 && (out[r - 1] == '\n' || out[r - 1] == ' '))
		out[--r] = 0;
}

/* per-interrupt deltas */
struct irqrec { char label[48]; unsigned long long prev; };
static struct irqrec irqs[200];
static int nirq;

static void irq_deltas(char *buf, char *out, size_t outn, int secs, int *storm)
{
	struct { char name[40]; unsigned long long d; } top[4] = { { "", 0 } };
	char *line, *save = NULL;
	size_t len = 0;
	int i;

	*storm = 0;
	out[0] = 0;
	if (!buf)
		return;
	for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *colon = strchr(line, ':'), *p, *last;
		unsigned long long sum = 0, d;
		char lab[32], name[40];
		struct irqrec *r = NULL;

		if (!colon || colon == line)
			continue;
		while (*line == ' ')
			line++;
		snprintf(lab, sizeof lab, "%.*s", (int)(colon - line), line);
		p = colon + 1;
		for (;;) {
			char *e;
			unsigned long long v;

			while (*p == ' ')
				p++;
			if (!isdigit((unsigned char)*p))
				break;
			v = strtoull(p, &e, 10);
			sum += v;
			p = e;
		}
		last = p + strlen(p);
		while (last > p && last[-1] == ' ')
			last--;
		while (last > p && last[-1] != ' ')
			last--;
		snprintf(name, sizeof name, "%s:%s", lab, last);
		for (i = 0; i < nirq; i++)
			if (!strcmp(irqs[i].label, name)) { r = &irqs[i]; break; }
		if (!r && nirq < 200) {
			r = &irqs[nirq++];
			snprintf(r->label, sizeof r->label, "%s", name);
			r->prev = sum;
		}
		if (!r)
			continue;
		d = sum - r->prev;
		r->prev = sum;
		if (!d)
			continue;
		if (d / secs > 20000)
			*storm = 1;
		for (i = 0; i < 4; i++)
			if (d > top[i].d) {
				memmove(&top[i + 1], &top[i], (3 - i) * sizeof top[0]);
				snprintf(top[i].name, sizeof top[i].name, "%s", name);
				top[i].d = d;
				break;
			}
	}
	for (i = 0; i < 4 && top[i].d; i++)
		len += snprintf(out + len, outn - len, "%s%s=%llu", i ? "," : "", top[i].name, top[i].d);
}

static void sirq_deltas(char *buf, char *out, size_t outn)
{
	static unsigned long long prev[16];
	char *line, *save = NULL;
	size_t len = 0;
	int k = 0;

	out[0] = 0;
	if (!buf)
		return;
	for (line = strtok_r(buf, "\n", &save); line && k < 16; line = strtok_r(NULL, "\n", &save)) {
		char *colon = strchr(line, ':'), *name = line;
		unsigned long long v, d;

		if (!colon)
			continue;			/* the CPU0 header line */
		while (*name == ' ')
			name++;
		v = strtoull(colon + 1, NULL, 10);	/* one CPU: the first column is the total */
		d = v - prev[k];
		prev[k] = v;
		if (d)
			len += snprintf(out + len, outn - len, "%s%.*s=%llu", len ? "," : "", (int)(colon - name), name, d);
		k++;
	}
}

/* ---- shared memory (read only) -------------------------------------------- */

static int have_smem;
static struct chan ds, rpc;
static int have_ds, have_rpc;
static volatile uint32_t *wdt;

static void smem_setup(void)
{
	const char *e;

	dry_run = 1;		/* smdchan.h: read only mapping, no doorbell page */
	if (smd_map(smem_file))
		return;
	have_smem = 1;
	e = smd_find(&ds, "DS");
	have_ds = !e;
	e = smd_find(&rpc, "RPCCALL");
	have_rpc = !e;
}

static void wdt_setup(void)
{
	int fd = open("/dev/mem", O_RDONLY | O_SYNC);
	void *m;

	if (fd < 0) {
		emit("CFG wdt-regs: cannot open /dev/mem: %s", strerror(errno));
		return;
	}
	m = mmap(0, 0x1000, PROT_READ, MAP_SHARED, fd, CSR_PHYS_BASE);
	if (m != MAP_FAILED)
		wdt = (volatile uint32_t *)((volatile uint8_t *)m + 0x38);
}

static void smem_line(char *out, size_t n)
{
	volatile struct smem_shared *s = (volatile void *)smem;
	unsigned sz;
	size_t len = 0;
	static char lastdiag[80];
	volatile void *p;

	out[0] = 0;
	if (!have_smem)
		return;
	BARRIER();
	len += snprintf(out + len, n - len, " heap=%u pcom=app[%08x %08x] mdm[%08x %08x]", s->heap_info.initialized,
			s->proc_comm[0].command, s->proc_comm[0].status, s->proc_comm[1].command, s->proc_comm[1].status);
	if ((p = item(SMEM_SMSM_SHARED_STATE, &sz)) && sz >= 8) {
		uint32_t a = R32((volatile uint8_t *)p), m = R32((volatile uint8_t *)p + 4);

		len += snprintf(out + len, n - len, " smsm=%08x/%08x%s", a, m, (m & SMSM_RESET) ? " MODEM-RESET!" : "");
	}
	if (have_ds)
		len += snprintf(out + len, n - len, " ds=a%u/m%u", ds.snd->state, ds.rcv->state);
	if (have_rpc)
		len += snprintf(out + len, n - len, " rpc=a%u/m%u", rpc.snd->state, rpc.rcv->state);
	if ((p = item(SMEM_DIAG_ERR_MESSAGE, &sz)) && *(volatile uint8_t *)p) {
		char t[80];
		unsigned i;

		for (i = 0; i < sizeof t - 1 && i < sz && ((volatile uint8_t *)p)[i]; i++)
			t[i] = isprint(((volatile uint8_t *)p)[i]) ? ((volatile uint8_t *)p)[i] : '.';
		t[i] = 0;
		if (strcmp(t, lastdiag)) {
			snprintf(lastdiag, sizeof lastdiag, "%s", t);
			emit("DIAG the modem left an error text: \"%s\"", t);
		}
		len += snprintf(out + len, n - len, " diag=yes");
	}
	if (wdt)
		len += snprintf(out + len, n - len, " wdt[rst=%x en=%x sts=%x bark=%x bite=%x]", wdt[0], wdt[2], wdt[3], wdt[5], wdt[9]);
}

/* ---- speed probe ---------------------------------------------------------- */

static void speed_probe(long *cpu_us, long *mem_us)
{
	static volatile uint32_t *arr;
	struct timespec a, b;
	uint32_t x = 12345, i, acc = 0;

	if (!arr) {
		arr = malloc(1 << 20);
		if (!arr)
			return;
		memset((void *)arr, 1, 1 << 20);
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (i = 0; i < 200000; i++)
		x = x * 1664525u + 1013904223u;
	clock_gettime(CLOCK_MONOTONIC, &b);
	*cpu_us = (b.tv_sec - a.tv_sec) * 1000000L + (b.tv_nsec - a.tv_nsec) / 1000 + (x == 0);
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (i = 0; i < (1 << 20) / 4; i += 16)
		acc += arr[i];
	clock_gettime(CLOCK_MONOTONIC, &b);
	*mem_us = (b.tv_sec - a.tv_sec) * 1000000L + (b.tv_nsec - a.tv_nsec) / 1000 + (acc == 1);
}

/* ---- kernel messages -------------------------------------------------------- */

static void forward_kmsg(int max)
{
	char r[1024];
	int k;

	if (kfd < 0)
		return;
	for (k = 0; k < max; k++) {
		ssize_t n = read(kfd, r, sizeof r - 1);
		char *nl;

		if (n < 0 && errno == EPIPE)
			continue;	/* records were overwritten: go on with the next one */
		if (n <= 0)
			break;
		r[n] = 0;
		nl = strchr(r, '\n');
		if (nl)
			*nl = 0;
		emit("K %s", r);
	}
}

/* ---- main loop ---------------------------------------------------------------- */

static void on_sig(int s) { (void)s; quit = 1; }

static int usage(void)
{
	fprintf(stderr, "usage: freezewatch -d IP:PORT [-o FILE] [--stdout] [-i SEC] [--rt] [--smem|--smem-file F] [--wdt-regs]\n"
		"       [--speed] [--canary-read DEV] [--canary-exec PATH] [--canary-write FILE] [--stuck SEC] [--sysrq] [--no-kmsg] [-n COUNT]\n"
		"reads only; see the comment at the top of the source and ../FREEZE.md\n");
	return 2;
}

int main(int argc, char **argv)
{
	int i, ncan_started;
	long seq = 0, next_ms, last_sysrq = -100000, prev_ctxt = 0;
	unsigned long long prev_cpu[8] = { 0 };
	char cfg[160];
	const char *host = NULL;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-d") && i + 1 < argc) host = argv[++i];
		else if (!strcmp(argv[i], "-o") && i + 1 < argc) out_file = argv[++i];
		else if (!strcmp(argv[i], "--stdout")) opt_stdout = 1;
		else if (!strcmp(argv[i], "-i") && i + 1 < argc) interval_s = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--rt")) opt_rt = 1;
		else if (!strcmp(argv[i], "--smem")) opt_smem = 1;
		else if (!strcmp(argv[i], "--smem-file") && i + 1 < argc) { opt_smem = 1; smem_file = argv[++i]; }
		else if (!strcmp(argv[i], "--wdt-regs")) opt_wdt = 1;
		else if (!strcmp(argv[i], "--speed")) opt_speed = 1;
		else if (!strcmp(argv[i], "--canary-read") && i + 1 < argc) can_read_dev = argv[++i];
		else if (!strcmp(argv[i], "--canary-exec") && i + 1 < argc) can_exec_path = argv[++i];
		else if (!strcmp(argv[i], "--canary-write") && i + 1 < argc) can_write_file = argv[++i];
		else if (!strcmp(argv[i], "--stuck") && i + 1 < argc) stuck_s = atol(argv[++i]);
		else if (!strcmp(argv[i], "--sysrq")) opt_sysrq = 1;
		else if (!strcmp(argv[i], "--no-kmsg")) opt_kmsg = 0;
		else if (!strcmp(argv[i], "-n") && i + 1 < argc) max_lines = atol(argv[++i]);
		else return usage();
	}
	if (interval_s < 1 || stuck_s < 1)
		return usage();
	if (!host && !out_file && !opt_stdout) {
		fprintf(stderr, "nothing to write to: give -d, -o or --stdout\n");
		return usage();
	}
	pthread_mutexattr_t ma;
	pthread_mutexattr_init(&ma);
	pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
	pthread_mutex_init(&ring_mx, &ma);

	if (host) {
		char ip[64];
		const char *c = strrchr(host, ':');

		if (!c || (size_t)(c - host) >= sizeof ip)
			return usage();
		memcpy(ip, host, c - host);
		ip[c - host] = 0;
		dst.sin_family = AF_INET;
		dst.sin_port = htons(atoi(c + 1));
		if (inet_pton(AF_INET, ip, &dst.sin_addr) != 1)
			return usage();
		sock = socket(AF_INET, SOCK_DGRAM, 0);
		if (sock < 0) { perror("socket"); return 1; }
	}
	if (out_file && (outfd = open(out_file, O_WRONLY | O_CREAT | O_APPEND, 0644)) < 0) { perror(out_file); return 1; }
	if (opt_stdout) {
		pthread_t th;
		pthread_attr_t at;

		pthread_attr_init(&at);
		pthread_attr_setstacksize(&at, 128 * 1024);
		pthread_create(&th, &at, printer, NULL);
	}

	pf_open(&f_load); pf_open(&f_stat); pf_open(&f_mem); pf_open(&f_irq); pf_open(&f_sirq);
	pf_open(&f_pcpu); pf_open(&f_pio); pf_open(&f_pmem);
	if (opt_kmsg && (kfd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK)) >= 0)
		lseek(kfd, 0, SEEK_END);			/* only what comes after the start */
	if (opt_sysrq && (sysrq_fd = open("/proc/sysrq-trigger", O_WRONLY)) < 0)
		fprintf(stderr, "--sysrq: cannot open /proc/sysrq-trigger (%s), going on without\n", strerror(errno));
	if (opt_smem)
		smem_setup();
	if (opt_wdt && !smem_file)
		wdt_setup();

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGPIPE, SIG_IGN);

	add_canary(0, "sched", 200, round_sched);
	if (can_read_dev)
		add_canary(1, "read", 2000, round_read);
	if (can_exec_path)
		add_canary(2, "exec", 5000, round_exec);
	if (can_write_file)
		add_canary(3, "write", 10000, round_write);
	ncan_started = start_canaries();

	if (opt_rt) {
		struct sched_param sp = { .sched_priority = 20 };

		if (mlockall(MCL_CURRENT | MCL_FUTURE))
			emit("CFG mlockall failed: %s", strerror(errno));
		if (sched_setscheduler(0, SCHED_FIFO, &sp))
			emit("CFG SCHED_FIFO failed: %s", strerror(errno));
	}

	cat_small("/proc/sys/kernel/sysrq", cfg, 16);
	emit("START pid=%d rt=%d smem=%d canaries=%d interval=%ds sysrq_value=%s", getpid(), opt_rt, have_smem, ncan_started, interval_s, cfg);
	cat_small("/proc/sys/kernel/panic", cfg, 16);
	emit("CFG kernel.panic=%s", cfg);
	cat_small("/proc/sys/kernel/printk", cfg, sizeof cfg);
	emit("CFG kernel.printk=%s", cfg);
	cat_small("/sys/module/cpuidle_qsd8250/parameters/clk_sleep_mask", cfg, 16);
	emit("CFG clk_sleep_mask=%s", cfg[0] ? cfg : "(no such parameter)");
	cat_small("/proc/cmdline", cfg, sizeof cfg);
	emit("CFG cmdline=%s", cfg);

	next_ms = ms_now() + interval_s * 1000L;
	while (!quit && (max_lines < 0 || seq < max_lines)) {
		struct timespec ts = { .tv_sec = next_ms / 1000, .tv_nsec = (next_ms % 1000) * 1000000L };
		char line[LINE], irqs_s[300], sirq_s[200], *b;
		long late, now, cpu_us = 0, mem_us = 0, ctxt = 0, running = 0, blocked = 0;
		unsigned long long cpu[8] = { 0 };
		size_t len = 0;
		int storm = 0, stuck = 0;
		double a10, a10f;
		unsigned long long tot, totf;

		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR && !quit)
			;
		if (quit)
			break;
		now = ms_now();
		late = now - next_ms;
		next_ms += interval_s * 1000L;
		if (next_ms < now)
			next_ms = now + interval_s * 1000L;	/* do not try to catch up after a long stall */
		seq++;

		len += snprintf(line, sizeof line, "HB %ld late=%ldms", seq, late);
		if ((b = pf_read(&f_load))) {
			char *nl = strchr(b, '\n'), *sp;

			if (nl) *nl = 0;
			sp = strrchr(b, ' ');
			if (sp) *sp = 0;		/* drop the last pid */
			len += snprintf(line + len, sizeof line - len, " load=%s", b);
		}
		if ((b = pf_read(&f_stat))) {
			char *p;

			sscanf(b, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &cpu[0], &cpu[1], &cpu[2], &cpu[3], &cpu[4], &cpu[5], &cpu[6], &cpu[7]);
			if ((p = strstr(b, "\nctxt ")))
				ctxt = atol(p + 6);
			if ((p = strstr(b, "\nprocs_running ")))
				running = atol(p + 15);
			if ((p = strstr(b, "\nprocs_blocked ")))
				blocked = atol(p + 15);
			len += snprintf(line + len, sizeof line - len, " cpu[us%llu ni%llu sy%llu id%llu io%llu hi%llu si%llu] run=%ld blk=%ld ctxt=%ld",
					cpu[0] - prev_cpu[0], cpu[1] - prev_cpu[1], cpu[2] - prev_cpu[2], cpu[3] - prev_cpu[3],
					cpu[4] - prev_cpu[4], cpu[5] - prev_cpu[5], cpu[6] - prev_cpu[6], running, blocked, ctxt - prev_ctxt);
			memcpy(prev_cpu, cpu, sizeof prev_cpu);
			prev_ctxt = ctxt;
		}
		if ((b = pf_read(&f_mem))) {
			len += snprintf(line + len, sizeof line - len, " mem[free=%ldM avail=%ldM dirty=%ldk wb=%ldk]",
					kv_kb(b, "MemFree:") / 1024, kv_kb(b, "MemAvailable:") / 1024, kv_kb(b, "Dirty:"), kv_kb(b, "Writeback:"));
		}
		if ((b = pf_read(&f_pio)) && psi(b, "some", &a10, &tot) && psi(b, "full", &a10f, &totf))
			len += snprintf(line + len, sizeof line - len, " psi_io[some%.2f full%.2f]", a10, a10f);
		if ((b = pf_read(&f_pmem)) && psi(b, "some", &a10, &tot) && psi(b, "full", &a10f, &totf))
			len += snprintf(line + len, sizeof line - len, " psi_mem[some%.2f full%.2f]", a10, a10f);
		if ((b = pf_read(&f_pcpu)) && psi(b, "some", &a10, &tot))
			len += snprintf(line + len, sizeof line - len, " psi_cpu[some%.2f]", a10);
		irq_deltas(pf_read(&f_irq), irqs_s, sizeof irqs_s, interval_s, &storm);
		sirq_deltas(pf_read(&f_sirq), sirq_s, sizeof sirq_s);
		len += snprintf(line + len, sizeof line - len, " irq{%s}%s sirq{%s}", irqs_s, storm ? " STORM!" : "", sirq_s);
		if (opt_speed) {
			speed_probe(&cpu_us, &mem_us);
			len += snprintf(line + len, sizeof line - len, " speed[cpu=%ldus mem=%ldus]", cpu_us, mem_us);
		}
		{
			char sm[360];

			smem_line(sm, sizeof sm);
			len += snprintf(line + len, sizeof line - len, "%s", sm);
		}
		len += snprintf(line + len, sizeof line - len, " can[");
		for (i = 0; i < NCAN; i++) {
			long age;

			if (!can[i].active)
				continue;
			age = now - can[i].last_ok;
			if (age > can[i].period_ms + stuck_s * 1000) {
				len += snprintf(line + len, sizeof line - len, "%s%s=STUCK(%lds)", i ? " " : "", can[i].name, age / 1000);
				stuck = 1;
			} else {
				len += snprintf(line + len, sizeof line - len, "%s%s=ok", i ? " " : "", can[i].name);
			}
		}
		snprintf(line + len, sizeof line - len, "]");
		emit("%s", line);

		if (stuck && sysrq_fd >= 0 && now - last_sysrq > 60000) {
			last_sysrq = now;
			emit("SYSRQ asking the kernel for the blocked tasks (SysRq w); the answer follows as K lines");
			(void)!write(sysrq_fd, "w", 1);
		}
		forward_kmsg(stuck ? 100 : 30);
	}
	emit("STOP after %ld lines", seq);
	return 0;
}
