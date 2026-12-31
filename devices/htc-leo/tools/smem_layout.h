/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Layout of the shared memory (SMEM) between the Linux side ("apps", ARM11)
 * and the radio processor ("modem", ARM9) of the QSD8250, as the old HTC and
 * Code Aurora kernels (2.6.32 / 3.0, mach-msm/smd_private.h) used it.
 * Rewritten here from the layout only, for two small user-space tools.
 *
 * Physical addresses on the HTC HD2:
 *   SMEM       0x00100000, 1 MiB  (reserved-memory "smem_mem" in the DTS)
 *   CSR block  0xac100000         (apps -> modem doorbells: +0x400 + n * 4)
 *     n = 0  "SMD" doorbell  (modem reads the channels again)
 *     n = 5  "SMSM" doorbell (modem reads the state words again)
 *     n = 6  proc_comm doorbell (already used by the kernel)
 *     n = 8  audio DSP doorbell (smd.c of the old kernels, CONFIG_QDSP6 on QSD8x50: notify_dsp_smd)
 */
#ifndef SMEM_LAYOUT_H
#define SMEM_LAYOUT_H

#include <stdint.h>

#define SMEM_PHYS_BASE	0x00100000u
#define SMEM_SIZE	0x00100000u
#define CSR_PHYS_BASE	0xac100000u
#define CSR_A2M_INT(n)	(0x400u + (n) * 4u)

struct smem_proc_comm { uint32_t command, status, data1, data2; };
struct smem_heap_info { uint32_t initialized, free_offset, heap_remaining, reserved; };
struct smem_heap_entry { uint32_t allocated, offset, size, reserved; };

#define SMD_HEAP_SIZE 512
struct smem_shared {
	struct smem_proc_comm proc_comm[4];
	uint32_t version[32];
	struct smem_heap_info heap_info;
	struct smem_heap_entry heap_toc[SMD_HEAP_SIZE];
};

#define SMEM_NUM_SMD_CHANNELS 64

/* item numbers of the heap table (the order is the ABI: do not reorder) */
enum smem_item {
	SMEM_PROC_COMM = 0, SMEM_HEAP_INFO, SMEM_ALLOCATION_TABLE, SMEM_VERSION_INFO,
	SMEM_HW_RESET_DETECT, SMEM_AARM_WARM_BOOT, SMEM_DIAG_ERR_MESSAGE,
	SMEM_SPINLOCK_ARRAY, SMEM_MEMORY_BARRIER_LOCATION,
	SMEM_AARM_PARTITION_TABLE, SMEM_AARM_BAD_BLOCK_TABLE, SMEM_RESERVE_BAD_BLOCKS,
	SMEM_WM_UUID, SMEM_CHANNEL_ALLOC_TBL,
	SMEM_SMD_BASE_ID,					/* 14 .. 77 */
	SMEM_SMEM_LOG_IDX = SMEM_SMD_BASE_ID + SMEM_NUM_SMD_CHANNELS,
	SMEM_SMEM_LOG_EVENTS, SMEM_SMEM_STATIC_LOG_IDX, SMEM_SMEM_STATIC_LOG_EVENTS,
	SMEM_SMEM_SLOW_CLOCK_SYNC, SMEM_SMEM_SLOW_CLOCK_VALUE, SMEM_BIO_LED_BUF,
	SMEM_SMSM_SHARED_STATE, SMEM_SMSM_INT_INFO, SMEM_SMSM_SLEEP_DELAY,
	SMEM_SMSM_LIMIT_SLEEP, SMEM_SLEEP_POWER_COLLAPSE_DISABLED,
	SMEM_KEYPAD_KEYS_PRESSED, SMEM_KEYPAD_STATE_UPDATED, SMEM_KEYPAD_STATE_IDX,
	SMEM_GPIO_INT, SMEM_MDDI_LCD_IDX, SMEM_MDDI_HOST_DRIVER_STATE,
	SMEM_MDDI_LCD_DISP_STATE, SMEM_LCD_CUR_PANEL, SMEM_MARM_BOOT_SEGMENT_INFO,
	SMEM_AARM_BOOT_SEGMENT_INFO, SMEM_SLEEP_STATIC, SMEM_SCORPION_FREQUENCY,
	SMEM_SMD_PROFILES, SMEM_TSSC_BUSY, SMEM_HS_SUSPEND_FILTER_INFO,
	SMEM_BATT_INFO, SMEM_APPS_BOOT_MODE,
	SMEM_VERSION_FIRST,
	SMEM_VERSION_LAST = SMEM_VERSION_FIRST + 24,
	SMEM_OSS_RRCASN1_BUF1, SMEM_OSS_RRCASN1_BUF2,
	SMEM_ID_VENDOR0, SMEM_ID_VENDOR1, SMEM_ID_VENDOR2, SMEM_HW_SW_BUILD_ID,
	/*
	 * Two variants follow in the old kernels. The HD2 radio uses the
	 * "N-way" one (CONFIG_MSM_N_WAY_SMD in the 2.6.32 HD2 kernels): the
	 * FIFO items start at 338, not 138. This was checked on a real dump
	 * of the phone (items 338..401 are 16 or 64 KiB, item 334 is 56 bytes).
	 */
	SMEM_SMD_FIFO_BASE_ID_OLD,			/* 138, not used on the HD2 */
};

#define SMEM_SMD_FIFO_BASE_ID_NWAY	338
#define SMEM_I2C_MUTEX			330
#define SMEM_SMD_SMSM_INTR_MUX		332
#define SMEM_SMSM_CPU_INTR_MASK		333
#define SMEM_APPS_DEM_SLAVE_DATA	334
#define SMEM_QDSP6_DEM_SLAVE_DATA	335
#define SMEM_USABLE_RAM_PARTITION_TABLE	402
#define SMEM_POWER_ON_STATUS_INFO	403
#define SMEM_NUM_ITEMS			512

/*
 * SMSM state words. N-way layout (the HD2 radio): word 0 = apps, word 1 = modem,
 * word 2 = DSP, words 3..7 = "DEM" (power management) states.
 * Old two-processor layout: word 1 = apps, word 3 = modem.
 */
#define SMSM_STATE_APPS		0
#define SMSM_STATE_MODEM	1
#define SMSM_V1_SIZE		32
#define SMSM_V2_SIZE		16

#define SMSM_INIT	0x00000001
#define SMSM_OSENTERED	0x00000002
#define SMSM_SMDWAIT	0x00000004
#define SMSM_SMDINIT	0x00000008
#define SMSM_RPCWAIT	0x00000010
#define SMSM_RPCINIT	0x00000020
#define SMSM_RESET	0x00000040
#define SMSM_RSA	0x00000080
#define SMSM_RUN	0x00000100
#define SMSM_PWRC	0x00000200
#define SMSM_TIMEWAIT	0x00000400
#define SMSM_TIMEINIT	0x00000800
#define SMSM_PWRC_EARLY_EXIT 0x00001000
#define SMSM_WFPI	0x00002000
#define SMSM_SLEEP	0x00004000
#define SMSM_SLEEPEXIT	0x00008000
#define SMSM_OEMSBL_RELEASE 0x00010000
#define SMSM_APPS_REBOOT 0x00020000
#define SMSM_SYSTEM_POWER_DOWN 0x00040000
#define SMSM_SYSTEM_REBOOT 0x00080000
#define SMSM_SYSTEM_DOWNLOAD 0x00100000
#define SMSM_PWRC_SUSPEND 0x00200000
#define SMSM_APPS_SHUTDOWN 0x00400000
#define SMSM_SMD_LOOPBACK 0x00800000
#define SMSM_RUN_QUIET	0x01000000
#define SMSM_MODEM_WAIT	0x02000000
#define SMSM_MODEM_BREAK 0x04000000
#define SMSM_MODEM_CONTINUE 0x08000000

/*
 * Power handshake words (N-way layout), from pm.c of the Code Aurora
 * android-msm-2.6.35 kernel (read, never run on this phone):
 *   word 3 = SMSM_STATE_APPS_DEM          written by Linux ("power slave")
 *   word 6 = SMSM_STATE_POWER_MASTER_DEM  written by the modem ("power master")
 * Linux asks the modem for permission to sleep by clearing DEM_SLAVE_RUN and
 * setting DEM_SLAVE_PWRC (or _SLEEP), then waits for DEM_MASTER_RSA.
 * The master bits of the apps processor are the low 6 bits of word 6.
 */
#define SMSM_STATE_APPS_DEM		3
#define SMSM_STATE_POWER_MASTER_DEM	6

#define DEM_SLAVE_RUN			0x0001
#define DEM_SLAVE_PWRC			0x0002
#define DEM_SLAVE_PWRC_DELAY		0x0004
#define DEM_SLAVE_PWRC_EARLY_EXIT	0x0008
#define DEM_SLAVE_WFPI			0x0010
#define DEM_SLAVE_SLEEP			0x0020
#define DEM_SLAVE_SLEEP_EXIT		0x0040
#define DEM_SLAVE_MSGS_REDUCED		0x0080
#define DEM_SLAVE_RESET			0x0100
#define DEM_SLAVE_PWRC_SUSPEND		0x0200

#define DEM_MASTER_RUN			0x01
#define DEM_MASTER_RSA			0x02
#define DEM_MASTER_PWRC_EARLY_EXIT	0x04
#define DEM_MASTER_SLEEP_EXIT		0x08
#define DEM_MASTER_READY		0x10
#define DEM_MASTER_SLEEP		0x20

/* item SMEM_APPS_DEM_SLAVE_DATA (334, 56 bytes on this phone): what Linux tells the modem */
struct smem_dem_slave_data {
	uint32_t sleep_time;		/* 32768 Hz ticks, at most 0x6DDD000 (about 59 minutes) */
	uint32_t interrupt_mask;	/* which wake-up interrupts the modem must watch for Linux */
	uint32_t resources_used;
	uint32_t reserved1;
	uint32_t wakeup_reason;		/* set by the modem: RPC, INT, GPIO, TIMER, ALARM, RESET */
	uint32_t pending_interrupts;	/* set by the modem: which of interrupt_mask fired */
	uint32_t rpc_prog;
	uint32_t rpc_proc;
	char     smd_port_name[20];
	uint32_t reserved2;
};

/* channel allocation table (item SMEM_CHANNEL_ALLOC_TBL): 64 entries */
struct smd_alloc_elm {
	char name[20];
	uint32_t cid;
	uint32_t ctype;
	uint32_t ref_count;
};

/* one side of a channel, 20 bytes */
struct smd_half_channel {
	uint32_t state;
	uint8_t fDSR, fCTS, fCD, fRI, fHEAD, fTAIL, fSTATE, fUNUSED;
	uint32_t tail;
	uint32_t head;
};

#define SMD_SS_CLOSED		0
#define SMD_SS_OPENING		1
#define SMD_SS_OPENED		2
#define SMD_SS_FLUSHING		3
#define SMD_SS_CLOSING		4
#define SMD_SS_RESET		5
#define SMD_SS_RESET_OPENING	6

#define SMD_TYPE_MASK		0x0ff
#define SMD_TYPE_APPS_MODEM	0x000
#define SMD_TYPE_APPS_DSP	0x001	/* the "DSP_*" channels, doorbell 8 (CSR + 0x400 + 8 * 4) */
#define SMD_TYPE_MODEM_DSP	0x002
#define SMD_KIND_MASK		0xf00
#define SMD_KIND_STREAM		0x100
#define SMD_KIND_PACKET		0x200
#define SMD_BUF_SIZE		8192	/* v1 layout only */

#endif
