// SPDX-License-Identifier: GPL-2.0-only
/*
 * smemdump: READ-ONLY look at the shared memory the Linux side shares with
 * the radio processor (modem) of the HTC HD2 (QSD8250).
 *
 * It maps the 1 MiB of SMEM (0x00100000) through /dev/mem with PROT_READ
 * only, copies it word by word into a private buffer, and prints:
 *   - the proc_comm slots and the version words,
 *   - the heap table (which items the modem and the bootloader allocated),
 *   - the SMSM state words of both sides (is the modem up? did anyone tell it
 *     that Linux is running?),
 *   - the channel table (names such as DS, DIAG, RPCCALL, DATA5...), with the
 *     state of both halves of every channel and the bytes waiting to be read.
 * It never writes to the phone's memory, never rings a doorbell and never
 * consumes data from a channel (--peek only looks at the FIFO, it does not
 * move the read pointer).
 *
 * Build (static, ARM):  arm-linux-gnueabihf-gcc -Os -static -o smemdump smemdump.c
 * Run on the phone (root needed for /dev/mem):
 *   smemdump             human readable report
 *   smemdump --peek      also show the first bytes waiting in each channel
 *   smemdump --save f    also keep a raw copy of the 1 MiB in file f
 *   smemdump --file f    read a saved copy instead of /dev/mem (works on a PC)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <ctype.h>
#include <sys/mman.h>
#include "smem_layout.h"

static uint8_t *snap;	/* private copy of the SMEM */
static int nway = 1;	/* HD2: FIFO items start at 338, SMSM apps = word 0 */

static const char *state_name(uint32_t s)
{
	static const char *n[] = { "CLOSED", "OPENING", "OPENED", "FLUSHING",
				   "CLOSING", "RESET", "RESET_OPENING" };
	return s < 7 ? n[s] : "??";
}

static const char *item_name(unsigned id)
{
	static char buf[32];
	switch (id) {
	case SMEM_PROC_COMM: return "PROC_COMM";
	case SMEM_HEAP_INFO: return "HEAP_INFO";
	case SMEM_ALLOCATION_TABLE: return "ALLOCATION_TABLE";
	case SMEM_VERSION_INFO: return "VERSION_INFO";
	case SMEM_HW_RESET_DETECT: return "HW_RESET_DETECT";
	case SMEM_AARM_WARM_BOOT: return "AARM_WARM_BOOT";
	case SMEM_DIAG_ERR_MESSAGE: return "DIAG_ERR_MESSAGE";
	case SMEM_SPINLOCK_ARRAY: return "SPINLOCK_ARRAY";
	case SMEM_MEMORY_BARRIER_LOCATION: return "MEMORY_BARRIER";
	case SMEM_AARM_PARTITION_TABLE: return "AARM_PARTITION_TABLE";
	case SMEM_WM_UUID: return "WM_UUID";
	case SMEM_CHANNEL_ALLOC_TBL: return "CHANNEL_ALLOC_TBL";
	case SMEM_SMSM_SHARED_STATE: return "SMSM_SHARED_STATE";
	case SMEM_SMSM_INT_INFO: return "SMSM_INT_INFO";
	case SMEM_SMSM_SLEEP_DELAY: return "SMSM_SLEEP_DELAY";
	case SMEM_BATT_INFO: return "BATT_INFO";
	case SMEM_APPS_BOOT_MODE: return "APPS_BOOT_MODE";
	case SMEM_HW_SW_BUILD_ID: return "HW_SW_BUILD_ID";
	case SMEM_SCORPION_FREQUENCY: return "SCORPION_FREQUENCY";
	}
	if (id >= SMEM_SMD_BASE_ID && id < SMEM_SMD_BASE_ID + 64) {
		snprintf(buf, sizeof buf, "SMD_CH[%u]", id - SMEM_SMD_BASE_ID);
		return buf;
	}
	if (id >= SMEM_SMD_FIFO_BASE_ID_NWAY && id < SMEM_SMD_FIFO_BASE_ID_NWAY + 64) {
		snprintf(buf, sizeof buf, "SMD_FIFO[%u]", id - SMEM_SMD_FIFO_BASE_ID_NWAY);
		return buf;
	}
	switch (id) {
	case SMEM_I2C_MUTEX: return "I2C_MUTEX";
	case SMEM_SMD_SMSM_INTR_MUX: return "SMD_SMSM_INTR_MUX";
	case SMEM_SMSM_CPU_INTR_MASK: return "SMSM_CPU_INTR_MASK";
	case SMEM_APPS_DEM_SLAVE_DATA: return "APPS_DEM_SLAVE_DATA";
	case SMEM_QDSP6_DEM_SLAVE_DATA: return "QDSP6_DEM_SLAVE_DATA";
	case SMEM_USABLE_RAM_PARTITION_TABLE: return "USABLE_RAM_PARTITION";
	case SMEM_POWER_ON_STATUS_INFO: return "POWER_ON_STATUS_INFO";
	}
	snprintf(buf, sizeof buf, "item_%u", id);
	return buf;
}

static uint32_t rd32(unsigned off)
{
	uint32_t v;
	if (off + 4 > SMEM_SIZE)
		return 0;
	memcpy(&v, snap + off, 4);
	return v;
}

/* returns the offset of heap item id (0 if not allocated), size in *sz */
static unsigned item_off(unsigned id, unsigned *sz)
{
	const struct smem_shared *s = (const void *)snap;
	if (id >= SMD_HEAP_SIZE || !s->heap_toc[id].allocated)
		return 0;
	if (s->heap_toc[id].offset + s->heap_toc[id].size > SMEM_SIZE)
		return 0;
	if (sz)
		*sz = s->heap_toc[id].size;
	return s->heap_toc[id].offset;
}

static void print_flags(uint32_t v)
{
	static const struct { uint32_t m; const char *n; } f[] = {
		{ SMSM_INIT, "INIT" }, { SMSM_OSENTERED, "OSENTERED" },
		{ SMSM_SMDWAIT, "SMDWAIT" }, { SMSM_SMDINIT, "SMDINIT" },
		{ SMSM_RPCWAIT, "RPCWAIT" }, { SMSM_RPCINIT, "RPCINIT" },
		{ SMSM_RESET, "RESET" }, { SMSM_RSA, "RSA" }, { SMSM_RUN, "RUN" },
		{ SMSM_PWRC, "PWRC" }, { SMSM_TIMEWAIT, "TIMEWAIT" },
		{ SMSM_TIMEINIT, "TIMEINIT" }, { SMSM_WFPI, "WFPI" },
		{ SMSM_SLEEP, "SLEEP" }, { SMSM_SLEEPEXIT, "SLEEPEXIT" },
		{ SMSM_OEMSBL_RELEASE, "OEMSBL_RELEASE" },
		{ SMSM_APPS_REBOOT, "APPS_REBOOT" },
		{ SMSM_SYSTEM_POWER_DOWN, "SYS_POWER_DOWN" },
		{ SMSM_SYSTEM_REBOOT, "SYS_REBOOT" },
		{ SMSM_SMD_LOOPBACK, "SMD_LOOPBACK" }, { SMSM_RUN_QUIET, "RUN_QUIET" },
		{ SMSM_MODEM_WAIT, "MODEM_WAIT" }, { SMSM_MODEM_BREAK, "MODEM_BREAK" },
		{ SMSM_MODEM_CONTINUE, "MODEM_CONTINUE" },
	};
	for (unsigned i = 0; i < sizeof f / sizeof f[0]; i++)
		if (v & f[i].m)
			printf(" %s", f[i].n);
}

static void print_text(const uint8_t *p, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		putchar(p[i] == '\r' ? '~' : p[i] == '\n' ? '|' :
			isprint(p[i]) ? p[i] : '.');
}

static void show_half(const char *who, const struct smd_half_channel *h)
{
	printf("    %-5s state=%u/%-13s DSR=%u CTS=%u CD=%u RI=%u  head=%u tail=%u  flags H%u T%u S%u\n",
	       who, h->state, state_name(h->state), h->fDSR, h->fCTS, h->fCD, h->fRI,
	       h->head, h->tail, h->fHEAD, h->fTAIL, h->fSTATE);
}

int main(int argc, char **argv)
{
	const char *file = NULL, *save = NULL;
	int peek = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--peek")) peek = 1;
		else if (!strcmp(argv[i], "--file") && i + 1 < argc) file = argv[++i];
		else if (!strcmp(argv[i], "--save") && i + 1 < argc) save = argv[++i];
		else { fprintf(stderr, "usage: %s [--peek] [--save f] [--file f]\n", argv[0]); return 2; }
	}

	snap = malloc(SMEM_SIZE);
	if (!snap) return 1;
	if (file) {
		FILE *f = fopen(file, "rb");
		if (!f || fread(snap, 1, SMEM_SIZE, f) != SMEM_SIZE) { perror(file); return 1; }
		fclose(f);
	} else {
		/* PROT_READ and O_RDONLY: this program cannot change anything */
		int fd = open("/dev/mem", O_RDONLY | O_SYNC);
		if (fd < 0) { perror("open /dev/mem (need root)"); return 1; }
		volatile uint32_t *m = mmap(0, SMEM_SIZE, PROT_READ, MAP_SHARED, fd, SMEM_PHYS_BASE);
		if (m == MAP_FAILED) { perror("mmap"); return 1; }
		for (unsigned i = 0; i < SMEM_SIZE / 4; i++)	/* 32 bit reads only */
			((uint32_t *)snap)[i] = m[i];
		munmap((void *)m, SMEM_SIZE);
		close(fd);
	}
	if (save) {
		FILE *f = fopen(save, "wb");
		if (!f || fwrite(snap, 1, SMEM_SIZE, f) != SMEM_SIZE) { perror(save); return 1; }
		fclose(f);
		printf("raw copy kept in %s\n", save);
	}

	const struct smem_shared *s = (const void *)snap;

	/* which variant is this modem firmware? the N-way one has item 334 */
	nway = s->heap_toc[SMEM_APPS_DEM_SLAVE_DATA].allocated ||
	       s->heap_toc[SMEM_SMD_FIFO_BASE_ID_NWAY].allocated;
	if (!nway)
		printf("note: old (non N-way) layout detected; apps/modem SMSM words are 1/3\n");

	printf("== proc_comm slots (0 = apps->modem command, 1 = modem state) ==\n");
	for (int i = 0; i < 4; i++)
		printf("  [%d] command=%08x status=%08x data1=%08x data2=%08x\n", i,
		       s->proc_comm[i].command, s->proc_comm[i].status,
		       s->proc_comm[i].data1, s->proc_comm[i].data2);

	printf("== version words (non zero) ==\n");
	for (int i = 0; i < 32; i++)
		if (s->version[i])
			printf("  version[%d] = 0x%08x\n", i, s->version[i]);

	printf("== heap: initialized=%u free_offset=0x%x remaining=0x%x ==\n",
	       s->heap_info.initialized, s->heap_info.free_offset, s->heap_info.heap_remaining);
	if (!s->heap_info.initialized)
		printf("  !! heap not initialized: the modem has not set up SMEM (not running?)\n");
	int nalloc = 0;
	for (unsigned id = 0; id < SMD_HEAP_SIZE; id++) {
		if (!s->heap_toc[id].allocated)
			continue;
		nalloc++;
		printf("  item %3u %-22s off=0x%05x size=%u\n", id, item_name(id),
		       s->heap_toc[id].offset, s->heap_toc[id].size);
	}
	printf("  %d items allocated\n", nalloc);

	unsigned sz, off;
	if ((off = item_off(SMEM_DIAG_ERR_MESSAGE, &sz)) && snap[off]) {
		printf("== DIAG error message from the modem ==\n  ");
		print_text(snap + off, sz > 200 ? 200 : sz);
		printf("\n");
	}
	if ((off = item_off(SMEM_HW_SW_BUILD_ID, &sz))) {
		printf("== HW_SW_BUILD_ID (%u bytes) ==\n  ", sz);
		print_text(snap + off, sz > 64 ? 64 : sz);
		printf("\n");
	}

	printf("== SMSM state words ==\n");
	if ((off = item_off(SMEM_SMSM_SHARED_STATE, &sz))) {
		printf("  shared state: %u bytes (%s)\n", sz,
		       sz == SMSM_V1_SIZE ? "v1" : sz == SMSM_V2_SIZE ? "v2" : "unknown size");
		for (unsigned i = 0; i < sz / 4; i++)
			printf("  word %u = 0x%08x\n", i, rd32(off + i * 4));
		uint32_t a = rd32(off + (nway ? 0 : 1) * 4), m = rd32(off + (nway ? 1 : 3) * 4);
		printf("  apps  (word %d) = 0x%08x:", nway ? 0 : 1, a); print_flags(a); printf("\n");
		printf("  modem (word %d) = 0x%08x:", nway ? 1 : 3, m); print_flags(m); printf("\n");
		if (m & SMSM_RESET)
			printf("  !! the modem says it has crashed (SMSM_RESET)\n");
		if (!(a & SMSM_RUN))
			printf("  note: nobody has told the modem that Linux is running (apps SMSM_RUN not set)\n");
	} else {
		printf("  SMSM_SHARED_STATE not allocated\n");
	}

	/* the power handshake words (read only; names from pm.c of the CAF 2.6.35 kernel) */
	if (nway && (off = item_off(SMEM_SMSM_SHARED_STATE, &sz)) && sz >= 7 * 4) {
		static const struct { uint32_t bit; const char *name; } slave[] = {
			{ DEM_SLAVE_RUN, "RUN" }, { DEM_SLAVE_PWRC, "PWRC" },
			{ DEM_SLAVE_PWRC_DELAY, "PWRC_DELAY" },
			{ DEM_SLAVE_PWRC_EARLY_EXIT, "PWRC_EARLY_EXIT" },
			{ DEM_SLAVE_WFPI, "WFPI" }, { DEM_SLAVE_SLEEP, "SLEEP" },
			{ DEM_SLAVE_SLEEP_EXIT, "SLEEP_EXIT" },
			{ DEM_SLAVE_MSGS_REDUCED, "MSGS_REDUCED" }, { DEM_SLAVE_RESET, "RESET" },
			{ DEM_SLAVE_PWRC_SUSPEND, "PWRC_SUSPEND" },
		};
		static const struct { uint32_t bit; const char *name; } master[] = {
			{ DEM_MASTER_RUN, "RUN" }, { DEM_MASTER_RSA, "RSA" },
			{ DEM_MASTER_PWRC_EARLY_EXIT, "PWRC_EARLY_EXIT" },
			{ DEM_MASTER_SLEEP_EXIT, "SLEEP_EXIT" }, { DEM_MASTER_READY, "READY" },
			{ DEM_MASTER_SLEEP, "SLEEP" },
		};
		uint32_t w3 = rd32(off + SMSM_STATE_APPS_DEM * 4);
		uint32_t w6 = rd32(off + SMSM_STATE_POWER_MASTER_DEM * 4);
		printf("== power handshake (read only; names from the CAF 2.6.35 pm.c) ==\n");
		printf("  apps DEM slave word 3 = 0x%08x:", w3);
		for (unsigned i = 0; i < sizeof slave / sizeof *slave; i++)
			if (w3 & slave[i].bit)
				printf(" %s", slave[i].name);
		printf("\n  power master word 6   = 0x%08x, apps part (low 6 bits):", w6);
		for (unsigned i = 0; i < sizeof master / sizeof *master; i++)
			if (w6 & master[i].bit)
				printf(" %s", master[i].name);
		printf("\n");
		if ((off = item_off(SMEM_APPS_DEM_SLAVE_DATA, &sz))) {
			struct smem_dem_slave_data d;
			memcpy(&d, snap + off, sz < sizeof d ? sz : sizeof d);
			printf("  APPS_DEM_SLAVE_DATA (%u bytes): sleep_time %u interrupt_mask 0x%08x "
			       "resources_used 0x%08x wakeup_reason 0x%08x pending_interrupts 0x%08x\n",
			       sz, d.sleep_time, d.interrupt_mask, d.resources_used,
			       d.wakeup_reason, d.pending_interrupts);
		} else {
			printf("  APPS_DEM_SLAVE_DATA (item 334) not allocated\n");
		}
	}

	printf("== channel table ==\n");
	if (!(off = item_off(SMEM_CHANNEL_ALLOC_TBL, &sz))) {
		printf("  CHANNEL_ALLOC_TBL not allocated: the modem has created no channel\n");
		return 0;
	}
	const struct smd_alloc_elm *tbl = (const void *)(snap + off);
	int nch = 0;
	for (int n = 0; n < 64 && (n + 1) * sizeof *tbl <= sz; n++) {
		if (!tbl[n].ref_count && !tbl[n].name[0])
			continue;
		nch++;
		char name[21];
		memcpy(name, tbl[n].name, 20);
		name[20] = 0;
		unsigned kind = tbl[n].ctype & SMD_KIND_MASK;
		printf("  ch %2u '%s' ctype=0x%03x (%s, %s) ref_count=%u\n", tbl[n].cid, name,
		       tbl[n].ctype, (tbl[n].ctype & SMD_TYPE_MASK) == SMD_TYPE_APPS_MODEM ? "apps<->modem" : "other",
		       kind == SMD_KIND_STREAM ? "stream" : kind == SMD_KIND_PACKET ? "packet" : "kind unknown",
		       tbl[n].ref_count);

		/* where are the two halves and the FIFOs? "v2" = separate items */
		unsigned cs, fs;
		unsigned co = item_off(SMEM_SMD_BASE_ID + tbl[n].cid, &cs);
		unsigned fo = item_off((nway ? SMEM_SMD_FIFO_BASE_ID_NWAY : SMEM_SMD_FIFO_BASE_ID_OLD) + tbl[n].cid, &fs);
		const struct smd_half_channel *snd, *rcv;
		const uint8_t *sdat, *rdat;
		unsigned fifo;
		if (co && fo && cs >= 40 && !(fs & (fs - 1))) {
			snd = (const void *)(snap + co);	/* apps -> modem */
			rcv = snd + 1;			/* modem -> apps */
			fifo = fs / 2;
			sdat = snap + fo;
			rdat = snap + fo + fifo;
			printf("    layout v2, fifo %u bytes each way\n", fifo);
		} else if (co && cs >= 2 * (20 + SMD_BUF_SIZE)) {
			snd = (const void *)(snap + co);
			sdat = (const uint8_t *)(snd + 1);
			rcv = (const void *)(sdat + SMD_BUF_SIZE);
			rdat = (const uint8_t *)(rcv + 1);
			fifo = SMD_BUF_SIZE;
			printf("    layout v1, fifo %u bytes each way\n", fifo);
		} else {
			printf("    (channel memory not found: item size %u / fifo %u)\n", co ? cs : 0, fo ? fs : 0);
			continue;
		}
		show_half("apps", snd);
		show_half("modem", rcv);
		(void)sdat;
		unsigned avail = (rcv->head - rcv->tail) & (fifo - 1);
		if (avail && rcv->tail < fifo && rcv->head < fifo) {
			printf("    %u bytes waiting for Linux to read", avail);
			if (peek) {
				printf(": \"");
				unsigned shown = avail > 120 ? 120 : avail;
				for (unsigned i = 0; i < shown; i++) {
					uint8_t c = rdat[(rcv->tail + i) & (fifo - 1)];
					print_text(&c, 1);
				}
				printf("\"");
			}
			printf("\n");
		}
	}
	printf("  %d channels\n", nch);
	return 0;
}
