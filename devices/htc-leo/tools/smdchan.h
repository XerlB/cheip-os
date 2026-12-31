/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * smdchan.h: one SMD stream channel (the "DS" AT channel) of the HTC HD2
 * radio, driven from user space through /dev/mem. Shared by smdat (one-shot
 * AT commands) and smdd (daemon that bridges the channel to a pty).
 *
 * Who may write what (this is the whole point of the rewrite). A channel is
 * two "half channels", one per CPU, 20 bytes each: { state, flags, tail, head }.
 *   - the OWNER of a half writes its state, its flags and its HEAD (write
 *     pointer of the data it sends);
 *   - the OTHER CPU writes that half's TAIL (read pointer of what it received).
 * So Linux ("apps") may write: apps.state, apps.flags, apps.head, modem.tail.
 * Linux must NEVER write modem.state, modem.flags or modem.head. The first
 * smdat did write modem.head on close (it zeroed it behind the modem's back);
 * that is removed. fake modem (fakemodem.c) checks every field it owns after
 * each poll and complains if somebody else changed it.
 *
 * Protocol (measured on the phone, 23 Dec 2026; see TELEPHONY.md):
 *   - A free channel is: apps CLOSED, modem OPENING. smd_open() goes
 *     apps OPENING; the modem answers OPENED (within 1 ms); apps OPENED.
 *   - A channel that is OPENED on both sides can simply be ATTACHED to (all
 *     state lives in shared memory; a program that starts later picks up the
 *     pointers where the earlier one left them). This is what smdat/smdd do
 *     on exit: DETACH, leave the channel OPENED, write nothing.
 *   - Do NOT close. After apps CLOSED the modem goes CLOSING and stays there
 *     (>= 12 s measured, no change with the doorbell). Nobody knows the way
 *     back to OPENING; the first smdat's second run most probably started from
 *     exactly this state (modem CLOSING, apps CLOSED) by writing apps OPENING
 *     for 5 s, and the phone froze (inferred, not proven). smd_open() therefore refuses unless the modem is OPENING
 *     (free) or OPENED (attach). smd_close() exists only for --close.
 *   - One user at a time: smd_lock().
 */
#ifndef SMDCHAN_H
#define SMDCHAN_H

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/file.h>
#include "smem_layout.h"

#define BARRIER() __sync_synchronize()

static volatile uint8_t *smem;		/* mapped SMEM */
static volatile uint8_t *csr;		/* mapped CSR page (doorbells) */
static int nway = 1, dry_run, verbose;
static long t0_ms;

static __attribute__((unused)) uint32_t R32(volatile void *p) { return *(volatile uint32_t *)p; }
static __attribute__((unused)) void W32(volatile void *p, uint32_t v) { *(volatile uint32_t *)p = v; }

static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* timeline line, only with -v: "[+  123 ms] text" */
static void tl(const char *fmt, ...)
{
	va_list ap;
	if (!verbose)
		return;
	if (!t0_ms)
		t0_ms = now_ms();
	fprintf(stderr, "[+%5ld ms] ", now_ms() - t0_ms);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static void doorbell(int n)
{
	if (dry_run)
		return;
	BARRIER();
	W32(csr + CSR_A2M_INT(n), 1);
}

static const char *sname(unsigned s)
{
	static const char *n[] = { "CLOSED", "OPENING", "OPENED", "FLUSHING", "CLOSING", "RESET", "RESET_OPENING" };
	return s < 7 ? n[s] : "??";
}

/* --- mapping ---------------------------------------------------------- */

/* fake != NULL: SMEM is a plain file (fakemodem shares it), CSR private memory */
static int smd_map(const char *fake)
{
	int prot = dry_run ? PROT_READ : PROT_READ | PROT_WRITE;
	if (fake) {
		int ffd = open(fake, dry_run ? O_RDONLY : O_RDWR);
		if (ffd < 0) { perror(fake); return -1; }
		smem = mmap(0, SMEM_SIZE, prot, MAP_SHARED, ffd, 0);
		csr = mmap(0, 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	} else {
		int fd = open("/dev/mem", (dry_run ? O_RDONLY : O_RDWR) | O_SYNC);
		if (fd < 0) { perror("open /dev/mem (need root)"); return -1; }
		smem = mmap(0, SMEM_SIZE, prot, MAP_SHARED, fd, SMEM_PHYS_BASE);
		/* the doorbell page is mapped only when we will ring it */
		csr = dry_run ? NULL : mmap(0, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, CSR_PHYS_BASE);
	}
	if (smem == MAP_FAILED || csr == MAP_FAILED) { perror("mmap"); return -1; }
	return 0;
}

static volatile struct smem_heap_entry *toc(unsigned id)
{
	volatile struct smem_shared *s = (volatile void *)smem;
	return id < SMD_HEAP_SIZE && s->heap_toc[id].allocated ? &s->heap_toc[id] : NULL;
}

static volatile void *item(unsigned id, unsigned *sz)
{
	volatile struct smem_heap_entry *e = toc(id);
	if (!e || e->offset + e->size > SMEM_SIZE)
		return NULL;
	if (sz)
		*sz = e->size;
	return smem + e->offset;
}

/* one program at a time on the channel (two writers would corrupt the pointers) */
static int smd_lock(const char *path)
{
	int fd = open(path, O_RDWR | O_CREAT, 0600);
	if (fd < 0) { perror(path); return -1; }
	if (flock(fd, LOCK_EX | LOCK_NB)) {
		fprintf(stderr, "%s: another smdat/smdd has the channel\n", path);
		return -1;
	}
	return 0;			/* the fd stays open: the lock lives as long as the process */
}

/* --- one channel, seen from Linux (the "apps" side) --------------------- */

struct chan {
	volatile struct smd_half_channel *snd, *rcv;	/* snd = apps half, rcv = modem half */
	volatile uint8_t *sdat, *rdat;
	unsigned fifo;			/* bytes per direction, power of two */
	unsigned cid, ctype;
	unsigned bell;			/* apps -> remote doorbell number: 0 modem (SMD), 8 audio DSP */
	int is_open;
};

/*
 * returns NULL when found, else a message.
 * type: SMD_TYPE_APPS_MODEM (the default of smd_find) or SMD_TYPE_APPS_DSP (the "DSP_*"
 * channels of the audio DSP, doorbell 8). Several channels can share a name with a different
 * type (DAL00 exists for the modem and for the DSP). force_stream: the DAL channels are
 * streams although neither the modem nor the DSP say so in the table (smd.c of the old
 * kernels fixes it up by hand the same way).
 */
static const char *smd_find_type(struct chan *c, const char *name, unsigned type, int force_stream)
{
	volatile struct smem_shared *s = (volatile void *)smem;
	unsigned sz, cs, fs;

	if (!s->heap_info.initialized)
		return "SMEM heap not initialized: the modem is not running";
	nway = toc(SMEM_APPS_DEM_SLAVE_DATA) || toc(SMEM_SMD_FIFO_BASE_ID_NWAY);
	unsigned fifo_base = nway ? SMEM_SMD_FIFO_BASE_ID_NWAY : SMEM_SMD_FIFO_BASE_ID_OLD;

	volatile struct smd_alloc_elm *tbl = item(SMEM_CHANNEL_ALLOC_TBL, &sz);
	if (!tbl)
		return "no channel allocation table";
	int found = -1;
	for (unsigned n = 0; n < 64 && (n + 1) * sizeof *tbl <= sz; n++)
		if (tbl[n].ref_count && !strncmp((const char *)tbl[n].name, name, 20) &&
		    (tbl[n].ctype & SMD_TYPE_MASK) == type) { found = n; break; }
	if (found < 0)
		return "channel not in the table";
	c->cid = tbl[found].cid;
	c->ctype = tbl[found].ctype;
	volatile void *cp = item(SMEM_SMD_BASE_ID + c->cid, &cs);
	volatile void *fp = item(fifo_base + c->cid, &fs);
	if (!cp || !fp || cs < 40 || (fs & (fs - 1)))
		return "channel memory not found or not the v2 layout";
	if (!force_stream && (c->ctype & SMD_KIND_MASK) == SMD_KIND_PACKET)
		return "this is a packet channel; only stream channels like DS are handled";
	c->bell = type == SMD_TYPE_APPS_DSP ? 8 : 0;
	c->snd = cp;
	c->rcv = c->snd + 1;
	c->fifo = fs / 2;
	c->sdat = fp;
	c->rdat = (volatile uint8_t *)fp + c->fifo;
	c->is_open = 0;
	return NULL;
}

static __attribute__((unused)) const char *smd_find(struct chan *c, const char *name)
{
	return smd_find_type(c, name, SMD_TYPE_APPS_MODEM, 0);
}

static unsigned mstate(struct chan *c) { BARRIER(); return c->rcv->state; }

/* our half: state + the three modem-control lines, then tell the modem */
static void ch_set_state(struct chan *c, unsigned n)
{
	int on = (n == SMD_SS_OPENED);
	c->snd->fDSR = on; c->snd->fCTS = on; c->snd->fCD = on;
	BARRIER();
	c->snd->state = n;
	c->snd->fSTATE = 1;
	doorbell(c->bell);
	tl("apps -> %s", sname(n));
}

/* sleep in 2 ms steps until the modem half shows 'want' (bit mask of states) */
static unsigned wait_modem(struct chan *c, unsigned want_mask, int ms, const char *what)
{
	long end = now_ms() + ms;
	unsigned last = mstate(c), s = last;
	tl("waiting for modem %s, now %s", what, sname(last));
	while (!((want_mask >> s) & 1) && now_ms() < end) {
		usleep(2000);
		s = mstate(c);
		if (s != last) {
			tl("modem %s -> %s", sname(last), sname(s));
			last = s;
		}
	}
	return s;
}

/*
 * Open or attach. wait_ms: how long to wait for a free channel (modem OPENING).
 * Returns 0 (*attached = 1 if the channel was already OPENED on both sides)
 * or -1 with a message in *why and nothing left half done.
 */
static int smd_open(struct chan *c, int wait_ms, const char **why, int *attached)
{
	*attached = 0;
	if (c->snd->state == SMD_SS_OPENED) {
		/* an earlier program left it open: attach, write nothing */
		unsigned s = wait_modem(c, 1u << SMD_SS_OPENED, 100, "OPENED");
		if (s != SMD_SS_OPENED) {
			*why = "apps half is OPENED but the modem half is not: the modem closed or reset; "
			       "nothing was written";
			return -1;
		}
		if ((c->rcv->head & ~(c->fifo - 1)) || (c->rcv->tail & ~(c->fifo - 1)) ||
		    (c->snd->head & ~(c->fifo - 1)) || (c->snd->tail & ~(c->fifo - 1))) {
			*why = "FIFO pointers outside the FIFO: the channel state is not trustworthy; nothing was written";
			return -1;
		}
		tl("attached to an OPENED channel (apps head %u tail %u, modem head %u tail %u)",
		   c->snd->head, c->snd->tail, c->rcv->head, c->rcv->tail);
		*attached = 1;
		c->is_open = 1;
		return 0;
	}
	if (c->snd->state != SMD_SS_CLOSED) {
		*why = "apps half is neither CLOSED nor OPENED: another program or an unclean earlier run has it";
		return -1;
	}
	unsigned s = wait_modem(c, 1u << SMD_SS_OPENING, wait_ms, "OPENING (free channel)");
	if (s != SMD_SS_OPENING) {
		*why = "the modem half is not OPENING (not a free channel: after a close the modem stays CLOSING and "
		       "nobody knows the way back; or it is not ready); nothing was written. Reboot the phone";
		return -1;
	}
	usleep(20000);			/* must be stable, not a transient */
	if (mstate(c) != SMD_SS_OPENING) {
		*why = "the modem half did not stay OPENING; nothing was written";
		return -1;
	}
	/* own pointers only: our read pointer of the modem's data, our write pointer */
	c->rcv->tail = 0;
	c->snd->head = 0;
	c->snd->fHEAD = c->snd->fTAIL = 0;
	ch_set_state(c, SMD_SS_OPENING);

	s = wait_modem(c, (1u << SMD_SS_OPENED), 5000, "OPENED");
	if (s != SMD_SS_OPENED) {
		ch_set_state(c, SMD_SS_CLOSED);
		*why = "the modem did not answer OPENED within 5 s (apps put back to CLOSED)";
		return -1;
	}
	ch_set_state(c, SMD_SS_OPENED);
	usleep(20000);
	if (mstate(c) != SMD_SS_OPENED) {
		*why = "the modem left OPENED right after the handshake (apps left OPENED, nothing more written)";
		return -1;
	}
	c->is_open = 1;
	return 0;
}

/*
 * Close: apps CLOSED, then wait to see if the modem is a free channel again.
 * Only writes our half. Measured on the HD2: the modem goes CLOSING and stays
 * there, so after this the channel is unusable until reboot. Only for --close.
 */
static __attribute__((unused)) unsigned smd_close(struct chan *c, int wait_ms)
{
	if (c->snd->state != SMD_SS_CLOSED)
		ch_set_state(c, SMD_SS_CLOSED);
	c->is_open = 0;
	unsigned s = wait_modem(c, 1u << SMD_SS_OPENING, wait_ms, "OPENING again (channel free)");
	tl("closed: apps=%s modem=%s", sname(c->snd->state), sname(s));
	return s;
}

/* --- data -------------------------------------------------------------- */

static unsigned rd_avail(struct chan *c) { BARRIER(); return (c->rcv->head - c->rcv->tail) & (c->fifo - 1); }
static unsigned wr_avail(struct chan *c) { BARRIER(); return (c->fifo - 1) - ((c->snd->head - c->snd->tail) & (c->fifo - 1)); }

static int ch_read(struct chan *c, uint8_t *buf, unsigned len)
{
	unsigned n = rd_avail(c), tail = c->rcv->tail & (c->fifo - 1), i;
	if (n > len) n = len;
	for (i = 0; i < n; i++)
		buf[i] = c->rdat[(tail + i) & (c->fifo - 1)];
	if (n) {
		BARRIER();
		c->rcv->tail = (tail + n) & (c->fifo - 1);	/* our write pointer of the modem's half */
		c->snd->fTAIL = 1;
		doorbell(c->bell);
	}
	return n;
}

/* all or nothing; -1 when the FIFO has not room */
static int ch_write(struct chan *c, const uint8_t *buf, unsigned len)
{
	unsigned n = wr_avail(c), head = c->snd->head & (c->fifo - 1), i;
	if (n < len)
		return -1;
	for (i = 0; i < len; i++)
		c->sdat[(head + i) & (c->fifo - 1)] = buf[i];
	BARRIER();
	c->snd->head = (head + len) & (c->fifo - 1);
	c->snd->fHEAD = 1;
	doorbell(c->bell);
	return len;
}

#endif
