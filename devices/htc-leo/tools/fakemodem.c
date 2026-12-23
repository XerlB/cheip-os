// SPDX-License-Identifier: GPL-2.0-only
/*
 * fakemodem: a stand-in for the HD2 radio processor, to test smdat and smdd
 * on a PC without the phone. It owns a file that is the "SMEM" (create it
 * with --init, then run the modem on it) and plays the modem half of the DS
 * channel like the real one was observed (free channel = OPENING; answers
 * OPENED when the apps half says OPENING; CLOSING/CLOSED/OPENING after the
 * apps half goes CLOSED), plus a few canned AT answers. No real data, no
 * IMEI: the strings are made up.
 *
 * It is also a referee: it keeps a shadow copy of every field the MODEM owns
 * (modem.state, modem.flags, modem.head) and of every apps-owned field it can
 * validate, and prints "VIOLATION" when the apps side writes where it must
 * not (see the table in smdchan.h) or does an illegal state change. Exit code
 * = number of violations (on SIGTERM/SIGINT).
 *
 * usage: fakemodem FILE --init
 *        fakemodem FILE [--stale] [--no-answer] [--returns] [--slow MS]
 *                       [--reset-after MS] [--numeric]
 *   --stale          the modem starts OPENED and ignores everything (a channel
 *                    left half open by an earlier run)
 *   --no-answer      the modem stays OPENING when the apps half opens
 *   --returns        after the apps half closes, the modem goes CLOSING, CLOSED, OPENING again
 *                    (what we hoped for). Default = what the real modem does: CLOSING,
 *                    and it stays there (measured on the HD2, 23 Dec 2026)
 *   --slow MS        extra delay (ms) before every modem reaction (default 5)
 *   --reset-after MS some ms after OPENED the modem goes RESET (a crash)
 *   --numeric        results as "0\r" (V0, what the real modem does) not "\r\nOK\r\n"
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <ctype.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "smem_layout.h"

#define FIFO 16384			/* both directions, as the real DS: 8 KiB each */
static uint8_t *m;
static volatile int quit;
static int violations;

static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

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

static void init_file(const char *path)
{
	FILE *f = fopen(path, "wb");
	if (!f) { perror(path); exit(1); }
	static uint8_t z[SMEM_SIZE];
	fwrite(z, 1, SMEM_SIZE, f);
	fclose(f);
	int fd = open(path, O_RDWR);
	m = mmap(0, SMEM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct smem_shared *s = S();
	s->heap_info.initialized = 1;
	s->heap_info.free_offset = 0;
	s->heap_info.heap_remaining = SMEM_SIZE - 0x8000;
	alloc_item(SMEM_CHANNEL_ALLOC_TBL, 64 * sizeof(struct smd_alloc_elm));
	alloc_item(SMEM_SMD_BASE_ID + 0, 2 * sizeof(struct smd_half_channel));
	alloc_item(SMEM_SMD_FIFO_BASE_ID_NWAY + 0, FIFO);
	alloc_item(SMEM_SMD_BASE_ID + 1, 2 * sizeof(struct smd_half_channel));
	alloc_item(SMEM_SMD_FIFO_BASE_ID_NWAY + 1, FIFO * 2);
	alloc_item(SMEM_APPS_DEM_SLAVE_DATA, 64);	/* marks the N-way layout */
	alloc_item(SMEM_SMSM_SHARED_STATE, 32);
	struct smd_alloc_elm *t = item_ptr(SMEM_CHANNEL_ALLOC_TBL);
	strcpy(t[0].name, "DS");   t[0].cid = 0; t[0].ctype = SMD_KIND_STREAM | SMD_TYPE_APPS_MODEM; t[0].ref_count = 2;
	strcpy(t[1].name, "DIAG"); t[1].cid = 1; t[1].ctype = SMD_KIND_STREAM | SMD_TYPE_APPS_MODEM; t[1].ref_count = 2;
	struct smd_half_channel *h = item_ptr(SMEM_SMD_BASE_ID + 0);
	h[1].state = SMD_SS_OPENING; h[1].fCTS = h[1].fCD = 1; h[1].fSTATE = 1;
	uint32_t *smsm = item_ptr(SMEM_SMSM_SHARED_STATE);
	smsm[1] = SMSM_INIT | SMSM_SMDINIT | SMSM_RPCINIT | SMSM_OEMSBL_RELEASE | SMSM_MODEM_CONTINUE;
	msync(m, SMEM_SIZE, MS_SYNC);
	printf("fake SMEM written to %s\n", path);
}

#define VIOL(...) do { violations++; printf("VIOLATION: " __VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

int main(int argc, char **argv)
{
	int stale = 0, noans = 0, returns = 0, slow = 5, reset_after = 0, numeric = 0;
	if (argc < 2) { fprintf(stderr, "usage: fakemodem FILE [--init|options]\n"); return 2; }
	if (argc > 2 && !strcmp(argv[2], "--init")) { init_file(argv[1]); return 0; }
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--stale")) stale = 1;
		else if (!strcmp(argv[i], "--no-answer")) noans = 1;
		else if (!strcmp(argv[i], "--returns")) returns = 1;
		else if (!strcmp(argv[i], "--numeric")) numeric = 1;
		else if (!strcmp(argv[i], "--slow") && i + 1 < argc) slow = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--reset-after") && i + 1 < argc) reset_after = atoi(argv[++i]);
		else { fprintf(stderr, "bad option %s\n", argv[i]); return 2; }
	}
	int fd = open(argv[1], O_RDWR);
	if (fd < 0) { perror(argv[1]); return 1; }
	m = mmap(0, SMEM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);

	volatile struct smd_half_channel *a = (void *)item_ptr(SMEM_SMD_BASE_ID + 0);
	volatile struct smd_half_channel *md = a + 1;
	volatile uint8_t *fifo = item_ptr(SMEM_SMD_FIFO_BASE_ID_NWAY + 0);
	const unsigned half = FIFO / 2;
	volatile uint8_t *a2m = fifo, *m2a = fifo + half;	/* apps->modem data, modem->apps data */

	md->state = stale ? SMD_SS_OPENED : SMD_SS_OPENING;
	md->head = 0; a->tail = 0;

	/* shadows of what the modem owns / what apps last wrote */
	uint32_t sh_state = md->state, sh_head = md->head, sh_flags;
	memcpy(&sh_flags, (const void *)&md->fDSR, 4);
	unsigned apps_last = a->state;
	uint32_t apps_head_last = a->head;
	long react_at = 0, reset_at = 0;
	unsigned pending = 0;			/* next modem state after react_at */
	unsigned rd = 0;			/* modem's read pointer = apps half tail (modem writes it) */
	char line[256]; int ll = 0;
	long last_urc = 0;

	printf("fakemodem up: DS modem=%u apps=%u%s\n", md->state, a->state, stale ? " (stale)" : "");
	fflush(stdout);
	while (!quit) {
		usleep(1000);
		long t = now_ms();
		__sync_synchronize();

		/* referee: did apps change a field the modem owns? */
		uint32_t fl; memcpy(&fl, (const void *)&md->fDSR, 4);
		if (md->state != sh_state) { VIOL("modem.state changed by someone else (%u -> %u)", sh_state, md->state); sh_state = md->state; }
		if (md->head != sh_head) { VIOL("modem.head changed by someone else (%u -> %u)", sh_head, md->head); sh_head = md->head; }
		if (fl != sh_flags) {
			/* flags: DSR CTS CD RI HEAD TAIL STATE UNUSED. HEAD/TAIL/STATE are set by the owner only too */
			VIOL("modem.flags changed by someone else (0x%08x -> 0x%08x)", sh_flags, fl); sh_flags = fl;
		}
		if (a->head != apps_head_last) {
			if (apps_last != SMD_SS_OPENED && a->head != 0)
				VIOL("apps wrote data (head %u) while its half was %u", a->head, apps_last);
			if (a->head >= half) VIOL("apps head %u outside the FIFO", a->head);
			apps_head_last = a->head;
		}

		/* referee: apps transitions */
		if (a->state != apps_last) {
			unsigned from = apps_last, to = a->state;
			int ok = (from == SMD_SS_CLOSED && to == SMD_SS_OPENING) || (from == SMD_SS_OPENING && to == SMD_SS_OPENED) ||
				 (from == SMD_SS_OPENING && to == SMD_SS_CLOSED) || (from == SMD_SS_OPENED && to == SMD_SS_CLOSED);
			if (!ok) VIOL("apps state %u -> %u is not a legal step", from, to);
			if (to == SMD_SS_OPENING && md->state != SMD_SS_OPENING)
				VIOL("apps went OPENING while the modem half was %u (not a free channel)", md->state);
			if (to == SMD_SS_OPENED && md->state != SMD_SS_OPENED)
				VIOL("apps went OPENED while the modem half was %u (before the modem said OPENED)", md->state);
			printf("apps %u -> %u (modem %u)\n", from, to, md->state);
			fflush(stdout);
			apps_last = to;
		}
		if (stale)
			continue;

		/* state machine of the modem half */
		unsigned ms_ = md->state;
		if (!pending) {
			if (ms_ == SMD_SS_OPENING && a->state == SMD_SS_OPENING && !noans) {
				pending = SMD_SS_OPENED + 1; react_at = t + slow;
			} else if (ms_ == SMD_SS_OPENED && a->state == SMD_SS_CLOSED) {
				pending = SMD_SS_CLOSING + 1; react_at = t + slow;
			} else if (ms_ == SMD_SS_CLOSING && a->state == SMD_SS_CLOSED && returns) {
				pending = SMD_SS_CLOSED + 1; react_at = t + slow * 2;
			} else if (ms_ == SMD_SS_CLOSED && returns) {
				pending = SMD_SS_OPENING + 1; react_at = t + slow * 4;
			} else if (ms_ == SMD_SS_OPENED && reset_after && reset_at && t >= reset_at) {
				pending = SMD_SS_RESET + 1; react_at = t;
			}
		}
		if (pending && t >= react_at) {
			unsigned to = pending - 1;
			pending = 0;
			if (to == SMD_SS_OPENED) {
				md->head = 0; a->tail = 0; rd = 0; ll = 0;
				md->fDSR = md->fCTS = md->fCD = 1;
				if (reset_after) reset_at = t + reset_after;
				last_urc = t;
			} else if (to == SMD_SS_OPENING) {
				md->head = 0; a->tail = 0; rd = 0; ll = 0;
				md->fDSR = 0; md->fCTS = 1; md->fCD = 1;
			} else {
				md->fDSR = md->fCTS = md->fCD = 0;
			}
			__sync_synchronize();
			md->state = to;
			md->fSTATE = 1;
			sh_state = to; sh_head = md->head;
			memcpy(&sh_flags, (const void *)&md->fDSR, 4);
			printf("modem -> %u\n", to);
			fflush(stdout);
		}

		/* serve data while both halves are OPENED */
		if (md->state == SMD_SS_OPENED && a->state == SMD_SS_OPENED) {
			unsigned avail = (a->head - rd) & (half - 1);
			while (avail--) {
				char ch = a2m[rd];
				rd = (rd + 1) & (half - 1);
				a->tail = rd;			/* modem's read pointer lives in the apps half */
				if (ch == '\r' || ch == '\n') {
					if (ll) {
						line[ll] = 0;
						const char *body = NULL;
						for (int k = 0; line[k]; k++) line[k] = toupper((unsigned char)line[k]);
						if (!strcmp(line, "AT")) body = "";
						else if (!strcmp(line, "ATI")) body = "HTC\rFAKE-MODEM\r";
						else if (!strcmp(line, "AT+CGMI")) body = "FAKE-MFR\r";
						else if (!strcmp(line, "AT+CGMM")) body = "FAKE-MODEL\r";
						else if (!strcmp(line, "AT+CGMR")) body = "FAKE-1.0\r";
						else if (!strcmp(line, "AT+CPIN?")) body = "+CME ERROR: 10\r";
						else if (!strcmp(line, "AT+CSQ")) body = "+CSQ: 99,99\r";
						char out[300];
						int n;
						if (body && strstr(body, "ERROR"))
							n = snprintf(out, sizeof out, "\r\n%s\n", body);
						else if (body)
							n = numeric ? snprintf(out, sizeof out, "%s0\r", body)
								    : snprintf(out, sizeof out, "\r\n%s\r\nOK\r\n", *body ? body : "");
						else
							n = numeric ? snprintf(out, sizeof out, "4\r") : snprintf(out, sizeof out, "\r\nERROR\r\n");
						unsigned h = md->head;
						for (int k = 0; k < n; k++) { m2a[h] = out[k]; h = (h + 1) & (half - 1); }
						__sync_synchronize();
						md->head = h; sh_head = h; md->fHEAD = 1;
						ll = 0;
					}
				} else if (ll < (int)sizeof line - 1) {
					line[ll++] = ch;
				}
			}
			if (t - last_urc > 700) {	/* unsolicited report every 700 ms, like @HTCCSQ */
				static const char u[] = "\r\n@HTCCSQ: 0\r\n";
				unsigned h = md->head;
				for (unsigned k = 0; k < sizeof u - 1; k++) { m2a[h] = u[k]; h = (h + 1) & (half - 1); }
				__sync_synchronize();
				md->head = h; sh_head = h; md->fHEAD = 1;
				last_urc = t;
			}
		}
	}
	printf("fakemodem down, %d violation(s)\n", violations);
	return violations ? 1 : 0;
}
