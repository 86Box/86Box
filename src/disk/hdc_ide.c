/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the IDE emulation for hard disks and ATAPI
 *          CD-ROM devices.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2020 Miran Grca.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/machine.h>
#include <86box/io.h>
#include <86box/mca.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/scsi_device.h>
#include <86box/isapnp.h>
#include <86box/cdrom.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#if defined(PHYSICAL_STORAGE) && !defined(TEST)
#    include <86box/storage_physics.h>
#endif
#include <86box/hdd.h>
#include <86box/hdd_audio.h>
#include <86box/ide_power.h>
#include <86box/lpt.h>
#include <86box/sound.h>
#include <86box/rdisk.h>
#include <86box/thread.h>
#include <86box/version.h>

/* Bits of 'atastat' */
#define ERR_STAT     0x01 /* Error */
#define IDX_STAT     0x02 /* Index */
#define CORR_STAT    0x04 /* Corrected data */
#define DRQ_STAT     0x08 /* Data request */
#define DSC_STAT     0x10 /* Drive seek complete */
#define SERVICE_STAT 0x10 /* ATAPI service */
#define DWF_STAT     0x20 /* Drive write fault */
#define DRDY_STAT    0x40 /* Ready */
#define BSY_STAT     0x80 /* Busy */

/* Bits of 'error' */
#define AMNF_ERR  0x01 /* Address mark not found */
#define TK0NF_ERR 0x02 /* Track 0 not found */
#define ABRT_ERR  0x04 /* Command aborted */
#define MCR_ERR   0x08 /* Media change request */
#define IDNF_ERR  0x10 /* Sector ID not found */
#define MC_ERR    0x20 /* Media change */
#define UNC_ERR   0x40 /* Uncorrectable data error */
#define BBK_ERR   0x80 /* Bad block mark detected */
/* Removable media (ATA-4 names), sharing bits with the ones above. */
#define NM_ERR    0x02 /* No media */
#define WP_ERR    0x40 /* Write protected */

/* ATA Commands */
#define WIN_NOP                        0x00
#define WIN_SRST                       0x08 /* ATAPI Device Reset */
#define WIN_RECAL                      0x10
#define WIN_READ                       0x20 /* 28-Bit Read */
#define WIN_READ_NORETRY               0x21 /* 28-Bit Read - no retry */
#define WIN_WRITE                      0x30 /* 28-Bit Write */
#define WIN_WRITE_NORETRY              0x31 /* 28-Bit Write - no retry */
#define WIN_VERIFY                     0x40 /* 28-Bit Verify */
#define WIN_VERIFY_ONCE                0x41 /* Added by OBattler - deprected older ATA command, according to the specification I found, it is identical to 0x40 */
#define WIN_FORMAT                     0x50
#define WIN_SEEK                       0x70
#define WIN_DRIVE_DIAGNOSTICS          0x90 /* Execute Drive Diagnostics */
#define WIN_SPECIFY                    0x91 /* Initialize Drive Parameters */
#define WIN_CFA_STANDBYNOW             0x94
#define WIN_CFA_IDLENOW                0x95
#define WIN_CFA_STANDBY                0x96
#define WIN_CFA_IDLE                   0x97
#define WIN_CFA_CHECKPOWERMODE         0x98
#define WIN_PACKETCMD                  0xa0 /* Send a packet command. */
#define WIN_PIDENTIFY                  0xa1 /* Identify ATAPI device */
#define WIN_READ_MULTIPLE              0xc4
#define WIN_WRITE_MULTIPLE             0xc5
#define WIN_SET_MULTIPLE_MODE          0xc6
#define WIN_READ_DMA                   0xc8
#define WIN_READ_DMA_ALT               0xc9
#define WIN_WRITE_DMA                  0xca
#define WIN_WRITE_DMA_ALT              0xcb
#define WIN_STANDBYNOW1                0xe0
#define WIN_IDLENOW1                   0xe1
#define WIN_STANDBY                    0xe2
#define WIN_SETIDLE1                   0xe3
#define WIN_CHECKPOWERMODE1            0xe5
#define WIN_SLEEP1                     0xe6
#define WIN_GET_MEDIA_STATUS           0xda
#define WIN_ACK_MEDIA_CHANGE           0xdb /* ATA-1 */
#define WIN_POST_BOOT                  0xdc /* ATA-1 */
#define WIN_PRE_BOOT                   0xdd /* ATA-1 */
#define WIN_DOOR_LOCK                  0xde
#define WIN_DOOR_UNLOCK                0xdf
#define WIN_MEDIA_EJECT                0xed
#define WIN_FLUSH_CACHE                0xe7
#define WIN_IDENTIFY                   0xec /* Ask drive to identify itself */
#define WIN_SET_FEATURES               0xef
#define WIN_READ_NATIVE_MAX            0xf8
#define WIN_SYQUEST_WRITE_PROTECT      0xc0 /* SyQuest; CFA ERASE elsewhere */
#define WIN_INVALID                    0xff

/* ATA-6 48-bit commands. */
#define WIN_READ_EXT                   0x24
#define WIN_READ_DMA_EXT               0x25
#define WIN_READ_NATIVE_MAX_EXT        0x27
#define WIN_READ_MULTIPLE_EXT          0x29
#define WIN_WRITE_EXT                  0x34
#define WIN_WRITE_DMA_EXT              0x35
#define WIN_WRITE_MULTIPLE_EXT         0x39
#define WIN_VERIFY_EXT                 0x42
#define WIN_FLUSH_CACHE_EXT            0xea

/* S.M.A.R.T. and its subcommands (Features register). */
#define WIN_SMART                      0xb0
#define SMART_READ_DATA                0xd0
#define SMART_READ_THRESHOLDS          0xd1
#define SMART_AUTOSAVE                 0xd2
#define SMART_SAVE_ATTRIBUTES          0xd3
#define SMART_EXECUTE_OFFLINE          0xd4
#define SMART_READ_LOG                 0xd5
#define SMART_WRITE_LOG                0xd6
#define SMART_ENABLE                   0xd8
#define SMART_DISABLE                  0xd9
#define SMART_RETURN_STATUS            0xda
#define SMART_AUTO_OFFLINE             0xdb

#define SMART_LCYL_KEY                 0x4f
#define SMART_HCYL_KEY                 0xc2

#define FEATURE_ENABLE_WRITE_CACHE     0x02
#define FEATURE_SET_TRANSFER_MODE      0x03
#define FEATURE_ENABLE_IRQ_OVERLAPPED  0x5d
#define FEATURE_ENABLE_IRQ_SERVICE     0x5e
#define FEATURE_DISABLE_REVERT         0x66
#define FEATURE_DISABLE_WRITE_CACHE    0x82
#define FEATURE_ENABLE_REVERT          0xcc
#define FEATURE_DISABLE_IRQ_OVERLAPPED 0xdd
#define FEATURE_DISABLE_IRQ_SERVICE    0xde

#define IDE_TIME                       10.0
#define IDE_TURBO_SPEED                10000.0
#define IDE_TURBO_MIN_TIME             10.0
/* Time an ATAPI device takes to execute a command with no data phase, from
   the last word of the packet to its completion interrupt. */
#define IDE_ATAPI_COMMAND_TIME         (50.0 * IDE_TIME)
#define IDE_CF_MAX_MULTIPLE            16

#define IDE_ATAPI_IS_EARLY             ide->sc->pad0

#define ROM_PATH_MCIDE                 "roms/hdd/xtide/ide_ps2 R1.1.bin"

typedef struct ide_bm_t {
    int (*dma)(uint8_t *data, int transfer_length, int total_length, int out, void *priv);
    void (*set_irq)(uint8_t status, void *priv);
    void *priv;
} ide_bm_t;

typedef struct ide_board_t {
    uint8_t    devctl;
    uint8_t    pad;
    uint16_t   base[2];
    int        bit32;
    int        cur_dev;
    int        irq;
    int        inited;
    int        diag;
    int        force_ata3;
    int        pdc20262_quirk;
    int        turbo_mapped;
    uint32_t   hdd_load_flags;

    /* Optional controller-local PIO data-port wait, in nanoseconds per 16-bit word. */
    double     pio_wait_ns;

    /* Optional controller-local gap for ordinary single-sector PIO commands. */
    double     single_sector_gap_ns;

    pc_timer_t timer;

    ide_t     *ide[2];
    ide_bm_t  *bm;

    /* A parallel port bridge: INTRQ goes to it instead of the PIC. */
    void     (*lpt_irq)(int set, void *priv);
    void      *lpt_priv;

    /* A controller that wires the INTRQs of several boards to one line
       (ide_board_set_intrq_callback()): INTRQ goes to it instead of the PIC. */
    void     (*intrq_cb)(int set, void *priv);
    void      *intrq_priv;
} ide_board_t;

struct ide_cf_t {
    ide_board_t board;
    ide_t       drive[2];
    ide_tf_t    taskfile[2];
    FILE       *image;
    uint32_t    sectors;
    int         wp;
    char        serial[13];
    void      (*irq)(int level, void *priv);
    void       *priv;
};

typedef struct mcide_t {
    uint8_t    pos_regs[8];
    uint32_t   bios_addr;
    rom_t bios_rom;
} mcide_t;

ide_board_t *ide_boards[IDE_BUS_MAX] = { 0 };
static int   ide_lpt_port[IDE_BUS_MAX]; /* LPT port + 1 of a parallel port bridge's board */

static inline ide_board_t *
ide_drive_board(const ide_t *ide)
{
    return ide->cf ? &ide->cf->board : ide_boards[ide->board];
}

/* CPU clock in Hz, maintained by the core. */
extern double cpuclock;

/* Convert controller-local nanosecond delays to CPU cycles, preserving
 * the rounding used by the calibrated QD6500A transfer timing. */
static inline void
ide_controller_wait_ns(double duration_ns)
{
    if ((duration_ns <= 0.0) || (cpuclock <= 0.0))
        return;

    const int wait_cycles = (int) (((duration_ns * cpuclock) / 1000000000.0) + 0.5);
    if (wait_cycles > 0)
        cycles -= wait_cycles;
}

static inline void
ide_controller_pio_wait(const ide_board_t *dev, int words)
{
    if ((dev == NULL) || (dev->pio_wait_ns <= 0.0) || (words <= 0))
        return;

    ide_controller_wait_ns(dev->pio_wait_ns * (double) words);
}

static inline void
ide_controller_single_sector_gap(const ide_t *ide)
{
    const ide_board_t *dev;

    if ((ide == NULL) || (ide->board < 0) || (ide->board >= IDE_BUS_MAX))
        return;

    dev = ide_drive_board(ide);
    if ((dev == NULL) || (dev->single_sector_gap_ns <= 0.0))
        return;

    /* READ/WRITE MULTIPLE amortise this controller setup over a block. */
    if ((ide->command == WIN_READ_MULTIPLE) || (ide->command == WIN_WRITE_MULTIPLE))
        return;

    if ((ide->command != WIN_READ) && (ide->command != WIN_READ_NORETRY) &&
        (ide->command != WIN_WRITE) && (ide->command != WIN_WRITE_NORETRY))
        return;

    ide_controller_wait_ns(dev->single_sector_gap_ns);
}


static uint8_t ide_ter_pnp_rom[] = {
    /* BOX0001, serial 0, dummy checksum (filled in by isapnp_add_card) */
    0x09, 0xf8, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
    /* PnP version 1.0, vendor version 1.0 */
    0x0a, 0x10, 0x10,
    /* ANSI identifier */
    0x82, 0x0e, 0x00, 'I', 'D', 'E', ' ', 'C', 'o', 'n', 't', 'r', 'o',
                      'l', 'l', 'e', 'r',

    /* Logical device BOX0001 */
    0x15, 0x09, 0xf8, 0x00, 0x01, 0x00,
    /* Compatible device PNP0600 */
    0x1c, 0x41, 0xd0, 0x06, 0x00,
    /* Start dependent functions, preferred */
    0x31, 0x00,
    /* IRQ 11 */
    0x22, 0x00, 0x08,
    /* I/O 0x1E8, decodes 16-bit, 1-byte alignment, 8 addresses */
    0x47, 0x01, 0xe8, 0x01, 0xe8, 0x01, 0x01, 0x08,
    /* I/O 0x3EE, decodes 16-bit, 1-byte alignment, 1 address */
    0x47, 0x01, 0xee, 0x03, 0xee, 0x03, 0x01, 0x01,
   /* Start dependent functions, acceptable */
    0x30,
    /* IRQ 3/4/5/7/9/10/11/12 */
    0x22, 0xb8, 0x1e,
    /* I/O 0x1E8, decodes 16-bit, 1-byte alignment, 8 addresses */
    0x47, 0x01, 0xe8, 0x01, 0xe8, 0x01, 0x01, 0x08,
    /* I/O 0x3EE, decodes 16-bit, 1-byte alignment, 1 address */
    0x47, 0x01, 0xee, 0x03, 0xee, 0x03, 0x01, 0x01,
    /* Start dependent functions, acceptable */
    0x30,
    /* IRQ 3/4/5/7/9/10/11/12 */
    0x22, 0xb8, 0x1e,
    /* I/O 0x100-0xFFF8, decodes 16-bit, 8-byte alignment, 8 addresses */
    0x47, 0x01, 0x00, 0x01, 0xf8, 0xff, 0x08, 0x08,
    /* I/O 0x100-0xFFFF, decodes 16-bit, 1-byte alignment, 1 address */
    0x47, 0x01, 0x00, 0x01, 0xff, 0xff, 0x01, 0x01,
    /* End dependent functions */
    0x38,

    /* End tag, dummy checksum (filled in by isapnp_add_card) */
    0x79, 0x00
};
static uint8_t ide_qua_pnp_rom[] = {
    /* BOX0001, serial 1, dummy checksum (filled in by isapnp_add_card) */
    0x09, 0xf8, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00,
    /* PnP version 1.0, vendor version 1.0 */
    0x0a, 0x10, 0x10,
    /* ANSI identifier */
    0x82, 0x0e, 0x00, 'I', 'D', 'E', ' ', 'C', 'o', 'n', 't', 'r', 'o',
                      'l', 'l', 'e', 'r',

    /* Logical device BOX0001 */
    0x15, 0x09, 0xf8, 0x00, 0x01, 0x00,
    /* Compatible device PNP0600 */
    0x1c, 0x41, 0xd0, 0x06, 0x00,
    /* Start dependent functions, preferred */
    0x31, 0x00,
    /* IRQ 10 */
    0x22, 0x00, 0x04,
    /* I/O 0x168, decodes 16-bit, 1-byte alignment, 8 addresses */
    0x47, 0x01, 0x68, 0x01, 0x68, 0x01, 0x01, 0x08,
    /* I/O 0x36E, decodes 16-bit, 1-byte alignment, 1 address */
    0x47, 0x01, 0x6e, 0x03, 0x6e, 0x03, 0x01, 0x01,
    /* Start dependent functions, acceptable */
    0x30,
    /* IRQ 3/4/5/7/9/10/11/12 */
    0x22, 0xb8, 0x1e,
    /* I/O 0x168, decodes 16-bit, 1-byte alignment, 8 addresses */
    0x47, 0x01, 0x68, 0x01, 0x68, 0x01, 0x01, 0x08,
    /* I/O 0x36E, decodes 16-bit, 1-byte alignment, 1 address */
    0x47, 0x01, 0x6e, 0x03, 0x6e, 0x03, 0x01, 0x01,
    /* Start dependent functions, acceptable */
    0x30,
    /* IRQ 3/4/5/7/9/10/11/12 */
    0x22, 0xb8, 0x1e,
    /* I/O 0x100-0xFFF8, decodes 16-bit, 8-byte alignment, 8 addresses */
    0x47, 0x01, 0x00, 0x01, 0xf8, 0xff, 0x08, 0x08,
    /* I/O 0x100-0xFFFF, decodes 16-bit, 1-byte alignment, 1 address */
    0x47, 0x01, 0x00, 0x01, 0xff, 0xff, 0x01, 0x01,
    /* End dependent functions */
    0x38,

    /* End tag, dummy checksum (filled in by isapnp_add_card) */
    0x79, 0x00
};

ide_t *ide_drives[IDE_NUM] = { 0 };
int    ide_turbo           = 0;

/*
 * Host image reads are independent of guest-visible IDE state until the
 * emulated command-completion callback consumes their result.  Starting the
 * read when the command is issued lets host I/O overlap the emulated seek and
 * transfer delay without changing task-file, DMA, or IRQ ordering.
 *
 * Keep this state outside ide_t: that structure is shared with controller and
 * chipset code, while the worker is an implementation detail of this module.
 */
typedef struct ide_async_read_s {
    ide_t    *ide;
    thread_t *thread;
    event_t  *request_event;
    event_t  *complete_event;
    volatile int running;
    int          pending;
    int          result;
    uint32_t     sector;
    uint32_t     count;
} ide_async_read_t;

static ide_async_read_t ide_async_reads[IDE_NUM];

/*
 * S.M.A.R.T. state of an IDE hard disk, by IDE channel. Like the read worker
 * above, it is private to this module, so it lives outside ide_t. It is not
 * saved: the drive comes up healthy, with empty logs, at every power on.
 */
#define IDE_SMART_SELFTEST_ENTRIES 21

typedef struct ide_smart_selftest_s {
    uint8_t  subcommand;
    uint8_t  status;
    uint16_t hours;
} ide_smart_selftest_t;

typedef struct ide_smart_s {
    uint8_t              enabled;
    uint8_t              autosave;
    uint8_t              auto_offline;
    uint8_t              offline_status;
    uint8_t              selftest_status;
    uint8_t              selftest_index; /* Most recent log entry, 1-based; 0 = none */
    ide_smart_selftest_t selftest[IDE_SMART_SELFTEST_ENTRIES];
    uint64_t             sectors_read;
    uint64_t             sectors_written;
} ide_smart_t;

static ide_smart_t ide_smart[IDE_NUM];

static void
ide_async_read_worker(void *priv)
{
    ide_async_read_t *state = (ide_async_read_t *) priv;

    while (state->running) {
        thread_wait_event(state->request_event, -1);
        thread_reset_event(state->request_event);

        if (!state->running)
            break;

        state->result = hdd_image_read_backend(state->ide->hdd_num, state->sector,
                                               state->count, state->ide->sector_buffer);
        thread_set_event(state->complete_event);
    }
}

static void
ide_async_read_init(ide_t *ide)
{
    ide_async_read_t *state;

    if ((ide == NULL) || ide->cf || (ide->channel < 0) || (ide->channel >= IDE_NUM))
        return;

    state = &ide_async_reads[ide->channel];
    if (state->thread != NULL)
        return;

    memset(state, 0, sizeof(*state));
    state->ide            = ide;
    state->request_event  = thread_create_event();
    state->complete_event = thread_create_event();
    state->running        = 1;
    state->thread         = thread_create_named(ide_async_read_worker, state, "ide-read");
}

static void
ide_async_read_start(ide_t *ide, uint32_t sector, uint32_t count)
{
    ide_async_read_t *state;

    if ((ide == NULL) || ide->cf || (ide->channel < 0) || (ide->channel >= IDE_NUM))
        return;

    state = &ide_async_reads[ide->channel];
    if ((state->thread == NULL) || state->pending || (count == 0))
        return;

    state->sector  = sector;
    state->count   = count;
    state->result  = -1;
    state->pending = 1;
    thread_reset_event(state->complete_event);
    thread_set_event(state->request_event);
}

/* Return non-zero when an asynchronous result was consumed. */
static int
ide_async_read_finish(ide_t *ide, int *result)
{
    ide_async_read_t *state;

    if ((ide == NULL) || ide->cf || (ide->channel < 0) || (ide->channel >= IDE_NUM))
        return 0;

    state = &ide_async_reads[ide->channel];
    if ((state->thread == NULL) || !state->pending)
        return 0;

    thread_wait_event(state->complete_event, -1);
    thread_reset_event(state->complete_event);
    state->pending = 0;
    if (result != NULL) {
        *result = state->result;
        if (*result == 0)
            *result = hdd_image_finish_read(ide->hdd_num, state->sector,
                                            state->count, ide->sector_buffer);
        if (*result >= 0)
            ide_smart[ide->channel].sectors_read += state->count;
    }

    return 1;
}

static void
ide_async_read_discard(ide_t *ide)
{
    (void) ide_async_read_finish(ide, NULL);
}

static void
ide_async_read_close(ide_t *ide)
{
    ide_async_read_t *state;

    if ((ide == NULL) || (ide->channel < 0) || (ide->channel >= IDE_NUM))
        return;

    state = &ide_async_reads[ide->channel];
    if (state->thread == NULL)
        return;

    ide_async_read_discard(ide);
    state->running = 0;
    thread_set_event(state->request_event);
    thread_wait(state->thread);
    thread_destroy_event(state->complete_event);
    thread_destroy_event(state->request_event);
    memset(state, 0, sizeof(*state));
}

void
ide_wait_for_async_reads(void)
{
    for (int channel = 0; channel < IDE_NUM; channel++) {
        ide_async_read_t *state = &ide_async_reads[channel];

        if ((state->thread != NULL) && state->pending)
            ide_async_read_discard(state->ide);
    }
}

static void ide_callback(void *priv);
static void ide_irq_timer(void *priv);
static void ide_atapi_callback(ide_t *ide);
static void ide_board_callback(void *priv);
static void ide_drive_setup(ide_t *dev);

#ifdef ENABLE_IDE_LOG
int ide_do_log = ENABLE_IDE_LOG;

static void
ide_log(const char *fmt, ...)
{
    va_list ap;

    if (ide_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ide_log(fmt, ...)
#endif

uint8_t
getstat(ide_t *ide)
{
    return ide->tf->atastat;
}

ide_t *
ide_get_drive(int ch)
{
    if (ch >= IDE_DRIVES_MAX)
        return NULL;

    return ide_drives[ch];
}

double
ide_get_xfer_time(ide_t *ide, int size)
{
    double period = (10.0 / 3.0);

    /* We assume that 1 MB = 1000000 B in this case, so we have as
       many B/us as there are MB/s because 1 s = 1000000 us. */
    switch (ide->mdma_mode & 0x300) {
        case 0x000: /* PIO */
            switch (ide->mdma_mode & 0xff) {
                case 0x01:
                    period = (10.0 / 3.0);
                    break;
                case 0x02:
                    period = (20.0 / 3.83);
                    break;
                case 0x04:
                    period = (25.0 / 3.0);
                    break;
                case 0x08:
                    period = (100.0 / 9.0);
                    break;
                case 0x10:
                    period = (50.0 / 3.0);
                    break;

                default:
                    break;
            }
            break;
        case 0x100: /* Single Word DMA */
            switch (ide->mdma_mode & 0xff) {
                case 0x01:
                    period = (25.0 / 12.0);
                    break;
                case 0x02:
                    period = (25.0 / 6.0);
                    break;
                case 0x04:
                    period = (25.0 / 3.0);
                    break;

                default:
                    break;
            }
            break;
        case 0x200: /* Multiword DMA */
            switch (ide->mdma_mode & 0xff) {
                case 0x01:
                    period = (25.0 / 6.0);
                    break;
                case 0x02:
                    period = (40.0 / 3.0);
                    break;
                case 0x04:
                    period = (50.0 / 3.0);
                    break;

                default:
                    break;
            }
            break;
        case 0x300: /* Ultra DMA */
            switch (ide->mdma_mode & 0xff) {
                case 0x01:
                    period = (50.0 / 3.0);
                    break;
                case 0x02:
                    period = 25.0;
                    break;
                case 0x04:
                    period = (100.0 / 3.0);
                    break;
                case 0x08:
                    period = (400.0 / 9.0);
                    break;
                case 0x10:
                    period = (200.0 / 3.0);
                    break;
                case 0x20:
                    period = 100.0;
                    break;
                case 0x40:
                    period = 133.0;
                    break;

                default:
                    break;
            }
            break;

        default:
            break;
    }

    /* Turbo ignores the transfer mode, but keeps the time non-zero. */
    if (ide_turbo)
        period = IDE_TURBO_SPEED;

    period = (1.0 / period);         /* get us for 1 byte */
    return period * ((double) size); /* multiply by bytes to get period for the entire transfer */
}

/* Turbo drops the fixed RAM Disk overhead. */
static double
ide_timing_read(hard_disk_t *hdd, uint32_t addr, uint32_t len)
{
    if (ide_turbo && !hdd->speed_preset)
        return 0.0;

    return hdd_timing_read(hdd, addr, len);
}

static double
ide_timing_write(hard_disk_t *hdd, uint32_t addr, uint32_t len)
{
    if (ide_turbo && !hdd->speed_preset)
        return 0.0;

    return hdd_timing_write(hdd, addr, len);
}

static double
ide_dma_wait_time(double seek_time, double xfer_time)
{
    double wait_time = (seek_time > xfer_time) ? seek_time : xfer_time;

    /* Leaves the guest some idle time, otherwise back-to-back commands slow down emulation. */
    if (ide_turbo && (wait_time < IDE_TURBO_MIN_TIME))
        wait_time = IDE_TURBO_MIN_TIME;

    return wait_time;
}

double
ide_atapi_get_period(uint8_t channel)
{
    ide_t *ide = ide_drives[channel];

    ide_log("ide_atapi_get_period(%i)\n", channel);

    if (ide == NULL) {
        ide_log("Get period failed\n");
        return -1.0;
    }

    return ide_get_xfer_time(ide, 1);
}

static void
ide_irq_update(ide_board_t *dev, UNUSED(int log))
{
    ide_t *ide;
    uint8_t set;

    if (dev == NULL)
        return;

#ifdef ENABLE_IDE_LOG
    if (log)
        ide_log("IDE %i: IRQ update (%i)\n", dev->cur_dev >> 1, dev->irq);
#endif

    ide = dev->ide[dev->cur_dev & 1];
    set = !(dev->devctl & 2) && ide->irqstat;

    if (ide->cf)
        ide->cf->irq(set, ide->cf->priv);
    else if (!dev->force_ata3 && dev->bm && dev->bm->set_irq)
        dev->bm->set_irq(set << 2, dev->bm->priv);
    else if (dev->lpt_irq != NULL)
        dev->lpt_irq(set, dev->lpt_priv);
    else if (dev->intrq_cb != NULL)
        dev->intrq_cb(set, dev->intrq_priv);
    else if (dev->irq != -1)
        picint_common(1 << dev->irq, PIC_IRQ_EDGE, set, NULL);
}

/* A command or data phase that the model finishes in no time at all should
   still keep the device busy for a while: real hardware sets BSY, prepares
   the block, and only then clears BSY, sets DRQ and asserts INTRQ (ATA-6
   9.5, Figure 26). Without the window, the host's status poll clears the
   request before the CPU can take it. */
#define IDE_COMPLETION_DELAY_US 10

static void
ide_irq_do(ide_t *ide, int set, int log, int set_service)
{
    ide_board_t *board = ide_drive_board(ide);

    if (board == NULL)
        return;

#if defined(ENABLE_IDE_LOG) && (ENABLE_IDE_LOG == 2)
    ide_log("IDE %i: IRQ %s\n", ide->channel, set ? "raise" : "lower");
#endif

    ide->irqstat = set;

    if (set && set_service)
        ide->service = 1;

    if (ide->selected)
        ide_irq_update(board, log);
}

static void
ide_irq_timer(void *priv)
{
    ide_t *ide = (ide_t *) priv;

    if (!ide->irq_pending)
        return;

    /* The device has finished preparing the block: publish the status
       that was held back (DRQ, error bits) and interrupt. */
    ide->tf->atastat = ide->irq_status;
    ide->irq_pending = 0;
    ide_irq_do(ide, 1, 1, 0);
}

void
ide_irq(ide_t *ide, int set, int log)
{
    ide_board_t *board = ide_drive_board(ide);

    if (board == NULL)
        return;

    if (set) {
        if (!ide->irq_pending && !(ide->tf->atastat & BSY_STAT)) {
            /* Keep the immediate service side effect of raising the IRQ so a
               caller can still override it before the deferred signal. */
            ide->service = 1;

            /* Hold the completion: busy, no data available yet, no interrupt. */
            ide->irq_status  = ide->tf->atastat;
            ide->irq_pending = 1;
            ide->tf->atastat = (ide->irq_status & ~DRQ_STAT) | BSY_STAT;
            timer_set_delay_u64(&ide->irq_timer, IDE_COMPLETION_DELAY_US * TIMER_USEC);
            return;
        }

        ide_irq_do(ide, set, log, 1);
        return;
    }

    /* A Status read while this device is still busy must not cancel the
       completion that has not been published yet. */
    if (ide->irq_pending)
        return;

    ide_irq_do(ide, set, log, 0);
}

/**
 * Copy a string into a buffer, padding with spaces, and placing characters as
 * if they were packed into 16-bit values, stored little-endian.
 *
 * @param str Destination buffer
 * @param src Source string
 * @param len Length of destination buffer to fill in. Strings shorter than
 *            this length will be padded with spaces.
 */
void
ide_padstr(char *str, const char *src, const int len)
{
    int v;

    for (int i = 0; i < len; i++) {
        if (*src != '\0')
            v = *src++;
        else
            v = ' ';
        str[i ^ 1] = v;
    }
}

/**
 * Copy a string into a buffer, padding with spaces. Does not add string
 * terminator.
 *
 * @param buf      Destination buffer
 * @param buf_size Size of destination buffer to fill in. Strings shorter than
 *                 this length will be padded with spaces.
 * @param src      Source string
 */
void
ide_padstr8(uint8_t *buf, int buf_size, const char *src)
{
    for (int i = 0; i < buf_size; i++) {
        if (*src != '\0')
            buf[i] = *src++;
        else
            buf[i] = ' ';
    }
}

static int
ide_is_ata4(const ide_board_t *board)
{
    const ide_bm_t *bm = board->bm;

    return (!board->force_ata3 && (bm != NULL));
}

static int
ide_get_max(const ide_t *ide, const int type)
{
    const int       ata_4     = ide_is_ata4(ide_drive_board(ide));
    const int       max[2][4] =
    // clang-format off
    {
        {
            [TYPE_PIO]  = 3,
            [TYPE_SDMA] = -1,
            [TYPE_MDMA] = -1,
            [TYPE_UDMA] = -1
        },
        {
            [TYPE_PIO]  = 4,
            [TYPE_SDMA] = -1,
            [TYPE_MDMA] = 2,
            [TYPE_UDMA] = 6
        }
    };
    // clang-format on
    int             ret;

    if (ide->type == IDE_ATAPI)
        ret = ide->get_max(ide, !IDE_ATAPI_IS_EARLY && ata_4, type);
    else
        ret = max[ata_4][type];

    return ret;
}

static int
ide_get_timings(const ide_t *ide, const int type)
{
    const int       ata_4         = ide_is_ata4(ide_drive_board(ide));
    const int       timings[2][3] = { { 0, 240, 180 }, { 120, 120, 120 } };
    int             ret;

    if (ide->type == IDE_ATAPI)
        ret = ide->get_timings(ide, !IDE_ATAPI_IS_EARLY && ata_4, type);
    else
        ret = timings[ata_4][type];

    return ret;
}

/* A fixed IDE hard disk, as opposed to an ATAPI device, a CompactFlash card or
   a removable cartridge drive: the drives the 48-bit and S.M.A.R.T. feature
   sets are emulated for. */
static int
ide_is_fixed_hdd(const ide_t *ide)
{
    return (ide->type == IDE_HDD) && !ide->cf && !ide->removable;
}

/* Fixed disks have a separate, normally disarmed guest-time timer. CHECK
   POWER MODE and register polling must never extend the inactivity period. */
enum ide_power_mode { IDE_ACTIVE, IDE_IDLE, IDE_STANDBY, IDE_SLEEP };

typedef struct {
    ide_power_profile_t profile;
    pc_timer_t          timer;
    enum ide_power_mode mode;
    uint32_t            standby_s;
    uint8_t             apm;
    uint8_t             starting;
    uint8_t             waking;
} ide_power_t;

static ide_power_t ide_power[IDE_NUM];
void (*ide_power_load_profile)(const char *, ide_power_profile_t *);

static void
ide_power_arm(ide_power_t *p)
{
    uint32_t seconds = p->standby_s;
    uint32_t apm = p->apm < 128 ? p->profile.apm[p->apm] : 0;
    if (apm && (!seconds || apm < seconds))
        seconds = apm;
    /* timer_on_auto splits long periods. Stop first to restart from now
       rather than advancing from the previous split's deadline. */
    timer_stop(&p->timer);
    if (seconds && p->mode < IDE_STANDBY && !p->waking)
        timer_on_auto(&p->timer, seconds * 1000000.0);
}

static void
ide_power_mode(ide_t *ide, enum ide_power_mode mode)
{
    ide_power_t *p = &ide_power[ide->channel];
    const int start = mode < IDE_STANDBY;
    if (start != (p->mode < IDE_STANDBY)) {
#if defined(PHYSICAL_STORAGE) && !defined(TEST)
        storage_physics_hdd_motor(ide->hdd_num, start);
        p->starting = start && hdd[ide->hdd_num].speed_preset;
#else
        if (start)
            hdd_audio_spinup_drive(ide->hdd_num);
        else
            hdd_audio_spindown_drive(ide->hdd_num);
#endif
    }
    p->mode = mode;
    ide_power_arm(p);
}

static void
ide_standby_expired(void *priv)
{
    ide_t *ide = priv;
    ide_power_t *p = &ide_power[ide->channel];
    if (p->mode >= IDE_STANDBY)
        return;
    if ((ide->tf->atastat & (BSY_STAT | DRQ_STAT)) || hdd_image_flush(ide->hdd_num) < 0) {
        ide_power_arm(p);
        return;
    }
    ide_power_mode(ide, IDE_STANDBY);
}

static void
ide_power_init(ide_t *ide)
{
    ide_power_t *p = &ide_power[ide->channel];
    memset(p, 0, sizeof(*p));
    timer_add(&p->timer, ide_standby_expired, ide, 0);

    /* ATA/ATAPI-6 table 30, also used without a frontend or resource pack. */
    ide_power_profile_t *profile = &p->profile;
    profile->idle_report = 0x80;
    for (unsigned i = 1; i <= 240; i++)
        profile->standby[i] = i * 5;
    for (unsigned i = 241; i <= 251; i++)
        profile->standby[i] = (i - 240) * 1800;
    profile->standby[252] = 1260;
    profile->standby[253] = 28800;
    profile->standby[254] = UINT32_MAX;
    profile->standby[255] = 1275;
    for (unsigned i = 1; i < 128; i++)
        profile->apm[i] = i < 32 ? 30 : i < 64 ? 60 : i < 96 ? 300 : 600;

    if (ide_power_load_profile) {
        const char *id = hdd_preset_get_internal_name(hdd[ide->hdd_num].speed_preset);
        ide_power_load_profile(id, profile);
    }
    profile->standard_timer = 1;
    for (unsigned i = 1; i <= 251; i++) {
        if (profile->standby[i] != (i <= 240 ? i * 5 : (i - 240) * 1800))
            profile->standard_timer = 0;
    }
    if (profile->standby[252] != 1260 || profile->standby[253] < 28800 ||
        profile->standby[253] > 43200 || profile->standby[255] != 1275)
        profile->standard_timer = 0;
    p->apm = ide_is_ata4(ide_drive_board(ide)) ? profile->initial_apm : 0;
    p->standby_s = profile->standby[profile->initial_timer];
    ide_power_arm(p);
}

static void
ide_power_reset(ide_t *ide)
{
    if (!ide_is_fixed_hdd(ide))
        return;
    ide_power_t *p = &ide_power[ide->channel];
    p->waking = 0;
    const int stopped = p->mode >= IDE_STANDBY && p->profile.sleep_to_standby;
    ide_power_mode(ide, stopped ? IDE_STANDBY : IDE_ACTIVE);
}

static int
ide_power_command(ide_t *ide, uint8_t command)
{
    ide_power_t *p = &ide_power[ide->channel];
    /* Earlier ATA drives also use the 94h..99h command set. */
    if (command >= 0x94 && command <= 0x99) {
        static const uint8_t legacy[] = { WIN_STANDBYNOW1, WIN_IDLENOW1, WIN_STANDBY,
                                          WIN_SETIDLE1, WIN_CHECKPOWERMODE1, WIN_SLEEP1 };
        command = legacy[command - 0x94];
    }

    uint32_t seconds = p->standby_s;
    if (command == WIN_STANDBY || command == WIN_SETIDLE1) {
        seconds = p->profile.standby[ide->tf->secount];
        if (seconds == UINT32_MAX)
            goto abort_command;
    }
    switch (command) {
        case WIN_CHECKPOWERMODE1:
            ide->tf->secount = p->mode == IDE_STANDBY ? 0 : p->mode == IDE_IDLE ? p->profile.idle_report : 0xff;
            break;
        case WIN_STANDBYNOW1:
        case WIN_STANDBY:
        case WIN_SLEEP1:
            if (p->mode < IDE_STANDBY && hdd_image_flush(ide->hdd_num) < 0)
                goto abort_command;
            p->standby_s = seconds;
            ide_power_mode(ide, command == WIN_SLEEP1 ? IDE_SLEEP : IDE_STANDBY);
            break;
        case WIN_IDLENOW1:
        case WIN_SETIDLE1:
            p->standby_s = seconds;
            ide_power_mode(ide, IDE_IDLE);
            break;
        default:
            return 0;
    }
    ide->tf->atastat = DRDY_STAT | DSC_STAT;
    ide_irq_raise(ide);
    return 1;

abort_command:
    ide->tf->atastat = DRDY_STAT | DSC_STAT | ERR_STAT;
    ide->tf->error = ABRT_ERR;
    ide_irq_raise(ide);
    return 1;
}

static int
ide_media_command(uint8_t command)
{
    switch (command) {
        case WIN_RECAL ... 0x1f:
        case WIN_SEEK ... 0x7f:
        case WIN_READ: case WIN_READ_NORETRY: case WIN_READ_MULTIPLE:
        case WIN_READ_DMA: case WIN_READ_DMA_ALT:
        case WIN_WRITE: case WIN_WRITE_NORETRY: case WIN_WRITE_MULTIPLE:
        case WIN_WRITE_DMA: case WIN_WRITE_DMA_ALT:
        case WIN_VERIFY: case WIN_VERIFY_ONCE: case WIN_FORMAT:
            return 1;
        default:
            return 0;
    }
}

static uint64_t
ide_hdd_sectors(const ide_t *ide)
{
    return ((uint64_t) hdd[ide->hdd_num].tracks) * hdd[ide->hdd_num].hpc * hdd[ide->hdd_num].spt;
}

/* The 48-bit Address feature set (ATA-6). A drive claims it with the rest of
   ATA-6, on a bus mastering controller, and always when it is too big for
   28-bit addressing, since 28-bit commands cannot reach the rest of it.

   Virtual PC's disks never claim it (they stop at 127 GB, the 28-bit limit),
   and its AMIBIOS 8.00.02 gets INT 13h AH=48h wrong for a drive that does: the
   48-bit branch stores EAX as the low dword of the sector count, but the count
   is in DX:AX from a 16-bit MUL, so a 4 GB disk came out as 0000007C0000FC20h
   and DOS FDISK saw 32 MB. */
static int
ide_lba48_supported(const ide_t *ide)
{
    if (!ide_is_fixed_hdd(ide))
        return 0;

    if (ide_hdd_sectors(ide) > 0x0fffffffULL)
        return 1;

    return ide_is_ata4(ide_drive_board(ide)) && !is_vpc;
}

/* The 28-bit command a 48-bit one runs as, or -1 if val is not a 48-bit command. */
static int
ide_lba48_base_command(const uint8_t val)
{
    switch (val) {
        case WIN_READ_EXT:
            return WIN_READ;
        case WIN_READ_DMA_EXT:
            return WIN_READ_DMA;
        case WIN_READ_NATIVE_MAX_EXT:
            return WIN_READ_NATIVE_MAX;
        case WIN_READ_MULTIPLE_EXT:
            return WIN_READ_MULTIPLE;
        case WIN_WRITE_EXT:
            return WIN_WRITE;
        case WIN_WRITE_DMA_EXT:
            return WIN_WRITE_DMA;
        case WIN_WRITE_MULTIPLE_EXT:
            return WIN_WRITE_MULTIPLE;
        case WIN_VERIFY_EXT:
            return WIN_VERIFY;
        case WIN_FLUSH_CACHE_EXT:
            return WIN_FLUSH_CACHE;
        default:
            return -1;
    }
}

/* Latch the 48-bit LBA from the current and previous (HOB) register contents. */
static void
ide_lba48_setup(ide_t *ide)
{
    const ide_tf_t *tf  = ide->tf;
    const uint64_t  lba = ((uint64_t) tf->hob_hcyl << 40) | ((uint64_t) tf->hob_lcyl << 32) |
                          ((uint64_t) tf->hob_sector << 24) | ((uint64_t) tf->cylinder << 8) |
                          tf->sector;

    ide->lba48     = 1;
    ide->lba_addr  = (uint32_t) lba;
    /* Images are addressed with 32 bits: anything above is past their end. */
    ide->lba48_oor = (lba >> 32) != 0;
}

/* Sectors the current command still has to transfer: 1 to 256, or 1 to 65536
   for a 48-bit command, whose count is the HOB and current Sector Count. */
static uint32_t
ide_sector_count(const ide_t *ide)
{
    if (ide->lba48) {
        const uint32_t count = (ide->tf->hob_secount << 8) | ide->tf->secount;
        return count ? count : 65536;
    }

    return ide->tf->secount ? ide->tf->secount : 256;
}

/* One sector done: returns how many are still to go. */
static uint32_t
ide_sector_count_dec(ide_t *ide)
{
    if (ide->lba48) {
        const uint16_t count = ((ide->tf->hob_secount << 8) | ide->tf->secount) - 1;

        ide->tf->hob_secount = count >> 8;
        ide->tf->secount     = count & 0xff;
        return count;
    }

    return --ide->tf->secount;
}

/* What fits in the 256-sector buffer of what the command still has to transfer. */
static uint32_t
ide_sector_chunk(const ide_t *ide)
{
    const uint32_t count = ide_sector_count(ide);

    return (count > 256) ? 256 : count;
}

/* Emulated power-on time of the drive, in hours. */
static uint16_t
ide_smart_hours(void)
{
    if (cpuclock <= 0.0)
        return 0;

    const double hours = ((double) tsc / cpuclock) / 3600.0;

    return (hours > 65535.0) ? 65535 : (uint16_t) hours;
}

static void
ide_smart_checksum(uint8_t *buf)
{
    uint8_t sum = 0;

    for (int i = 0; i < 511; i++)
        sum += buf[i];

    buf[511] = -sum;
}

static void
ide_smart_reset(ide_t *ide)
{
    ide_smart_t *smart = &ide_smart[ide->channel];

    memset(smart, 0, sizeof(ide_smart_t));
    smart->enabled  = 1;
    smart->autosave = 1;
}

typedef struct ide_smart_attr_s {
    uint8_t  id;
    uint16_t flags;
    uint8_t  value;
    uint8_t  threshold;
} ide_smart_attr_t;

/* Flags: bit 0 = pre-failure, 1 = updated on line, 2 = performance,
   3 = error rate, 4 = event count, 5 = self-preserving. */
static const ide_smart_attr_t ide_smart_attrs[] = {
    { 0x01, 0x000f, 100, 16 }, /* Raw Read Error Rate */
    { 0x03, 0x0003, 100, 21 }, /* Spin-Up Time */
    { 0x04, 0x0032, 100,  0 }, /* Start/Stop Count */
    { 0x05, 0x0033, 100, 10 }, /* Reallocated Sectors Count */
    { 0x07, 0x000f, 100, 30 }, /* Seek Error Rate */
    { 0x09, 0x0032, 100,  0 }, /* Power-On Hours */
    { 0x0a, 0x0013, 100, 51 }, /* Spin Retry Count */
    { 0x0c, 0x0032, 100,  0 }, /* Power Cycle Count */
    { 0xc2, 0x0022, 100,  0 }, /* Temperature */
    { 0xc5, 0x0012, 100,  0 }, /* Current Pending Sector Count */
    { 0xc6, 0x0010, 100,  0 }, /* Offline Uncorrectable */
    { 0xc7, 0x003e, 200,  0 }, /* UltraDMA CRC Error Count */
    { 0xf1, 0x0032, 100,  0 }, /* Total LBAs Written */
    { 0xf2, 0x0032, 100,  0 }, /* Total LBAs Read */
};

#define IDE_SMART_ATTR_NUM (sizeof(ide_smart_attrs) / sizeof(ide_smart_attrs[0]))

static uint64_t
ide_smart_raw(const ide_smart_t *smart, const uint8_t id)
{
    switch (id) {
        case 0x04: /* Start/Stop Count */
        case 0x0c: /* Power Cycle Count */
            return 1;
        case 0x09:
            return ide_smart_hours();
        case 0xc2: /* 34 degrees Celsius */
            return 34;
        case 0xf1:
            return smart->sectors_written;
        case 0xf2:
            return smart->sectors_read;
        default:
            return 0;
    }
}

/* SMART READ DATA: the attribute values and the off-line and self-test status. */
static void
ide_smart_read_data(const ide_t *ide, uint8_t *buf)
{
    const ide_smart_t *smart = &ide_smart[ide->channel];

    memset(buf, 0, 512);

    buf[0] = 0x10; /* Data structure revision */
    for (uint32_t i = 0; i < IDE_SMART_ATTR_NUM; i++) {
        uint8_t       *attr = &buf[2 + (i * 12)];
        const uint64_t raw  = ide_smart_raw(smart, ide_smart_attrs[i].id);

        attr[0] = ide_smart_attrs[i].id;
        attr[1] = ide_smart_attrs[i].flags & 0xff;
        attr[2] = ide_smart_attrs[i].flags >> 8;
        attr[3] = ide_smart_attrs[i].value; /* Current */
        attr[4] = ide_smart_attrs[i].value; /* Worst */
        for (int j = 0; j < 6; j++)
            attr[5 + j] = (raw >> (j * 8)) & 0xff;
    }

    buf[362] = smart->offline_status | (smart->auto_offline ? 0x80 : 0x00);
    buf[363] = smart->selftest_status;
    buf[364] = 30;   /* Seconds to complete off-line data collection */
    /* Off-line capability: EXECUTE OFF-LINE IMMEDIATE, off-line read
       scanning, short and extended self-tests. */
    buf[367] = 0x19;
    buf[368] = 0x03; /* Saves data before power saving; attribute autosave */
    buf[370] = 0x01; /* Error logging */
    buf[372] = 1;    /* Short self-test polling time, in minutes */
    buf[373] = 10;   /* Extended self-test polling time, in minutes */

    ide_smart_checksum(buf);
}

/* SMART READ ATTRIBUTE THRESHOLDS. */
static void
ide_smart_read_thresholds(uint8_t *buf)
{
    memset(buf, 0, 512);

    buf[0] = 0x10;
    for (uint32_t i = 0; i < IDE_SMART_ATTR_NUM; i++) {
        buf[2 + (i * 12)] = ide_smart_attrs[i].id;
        buf[3 + (i * 12)] = ide_smart_attrs[i].threshold;
    }

    ide_smart_checksum(buf);
}

/* SMART READ LOG of one sector: returns 0 for a log the drive does not keep. */
static int
ide_smart_read_log(const ide_t *ide, const uint8_t log, uint8_t *buf)
{
    const ide_smart_t *smart = &ide_smart[ide->channel];

    memset(buf, 0, 512);

    switch (log) {
        case 0x00: /* Log directory */
            buf[0]        = 0x01;
            buf[0x01 * 2] = 1; /* Summary SMART error log, one sector */
            buf[0x06 * 2] = 1; /* SMART self-test log, one sector */
            return 1;

        case 0x01: /* Summary SMART error log: no errors */
            buf[0] = 0x01;
            break;

        case 0x06: /* SMART self-test log */
            buf[0] = 0x01;
            for (int i = 0; i < IDE_SMART_SELFTEST_ENTRIES; i++) {
                const ide_smart_selftest_t *entry = &smart->selftest[i];
                uint8_t                    *desc  = &buf[2 + (i * 24)];

                if (!entry->subcommand && !entry->status && !entry->hours)
                    continue;

                desc[0] = entry->subcommand;
                desc[1] = entry->status;
                desc[2] = entry->hours & 0xff;
                desc[3] = entry->hours >> 8;
            }
            buf[508] = smart->selftest_index;
            break;

        default:
            return 0;
    }

    ide_smart_checksum(buf);
    return 1;
}

/* SMART EXECUTE OFF-LINE IMMEDIATE: the emulated medium has nothing to find,
   so every test completes at once, without error. Returns 0 to abort. */
static int
ide_smart_execute_offline(const ide_t *ide, const uint8_t subcommand)
{
    ide_smart_t *smart = &ide_smart[ide->channel];

    switch (subcommand) {
        case 0x00: /* Off-line data collection */
            smart->offline_status = 0x02; /* Completed without error */
            return 1;

        case 0x01: /* Short self-test, off-line */
        case 0x02: /* Extended self-test, off-line */
        case 0x81: /* Short self-test, captive */
        case 0x82: /* Extended self-test, captive */
            smart->selftest_status = 0x00; /* Completed without error */
            smart->selftest_index  = (smart->selftest_index % IDE_SMART_SELFTEST_ENTRIES) + 1;

            ide_smart_selftest_t *entry = &smart->selftest[smart->selftest_index - 1];
            entry->subcommand = subcommand;
            entry->status     = smart->selftest_status;
            entry->hours      = ide_smart_hours();
            return 1;

        case 0x7f: /* Abort: nothing is ever running */
            return 1;

        default: /* Conveyance and selective self-tests are not supported. */
            return 0;
    }
}

/* The S.M.A.R.T. command: returns the error to report, or 0 when done. */
static uint8_t
ide_smart_command(ide_t *ide)
{
    ide_smart_t  *smart = &ide_smart[ide->channel];
    uint8_t      *buf   = (uint8_t *) ide->buffer;
    const uint8_t sub   = ide->tf->features;
    int           data  = 0;

    ide_log("IDE %i: SMART %02X\n", ide->channel, sub);

    if (!ide_is_fixed_hdd(ide) ||
        (ide->tf->cylinder != ((SMART_HCYL_KEY << 8) | SMART_LCYL_KEY)))
        return ABRT_ERR;

    if (!smart->enabled && (sub != SMART_ENABLE))
        return ABRT_ERR;

    switch (sub) {
        case SMART_READ_DATA:
            ide_smart_read_data(ide, buf);
            data = 1;
            break;

        case SMART_READ_THRESHOLDS:
            ide_smart_read_thresholds(buf);
            data = 1;
            break;

        case SMART_AUTOSAVE:
            if (ide->tf->secount == 0xf1)
                smart->autosave = 1;
            else if (ide->tf->secount == 0x00)
                smart->autosave = 0;
            else
                return ABRT_ERR;
            break;

        case SMART_SAVE_ATTRIBUTES:
            break;

        case SMART_EXECUTE_OFFLINE:
            if (!ide_smart_execute_offline(ide, ide->tf->sector))
                return ABRT_ERR;
            break;

        case SMART_READ_LOG:
            if ((ide->tf->secount != 1) || !ide_smart_read_log(ide, ide->tf->sector, buf))
                return ABRT_ERR;
            data = 1;
            break;

        case SMART_ENABLE:
            smart->enabled = 1;
            break;

        case SMART_DISABLE:
            smart->enabled = 0;
            break;

        case SMART_RETURN_STATUS:
            /* No threshold exceeded: leave the key in LBA Mid and High.
               A failing drive would return F4h and 2Ch there. */
            ide->tf->cylinder = (SMART_HCYL_KEY << 8) | SMART_LCYL_KEY;
            break;

        case SMART_AUTO_OFFLINE:
            if (ide->tf->secount == 0xf8)
                smart->auto_offline = 1;
            else if (ide->tf->secount == 0x00)
                smart->auto_offline = 0;
            else
                return ABRT_ERR;
            break;

        default: /* Including SMART WRITE LOG: no log here is writable. */
            return ABRT_ERR;
    }

    ide->tf->pos = 0;
    if (data)
        ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
    else {
        ide->tf->atastat = DRDY_STAT | DSC_STAT;
        ide->command     = WIN_INVALID;
    }
    ide_irq_raise(ide);

    return 0;
}

/**
 * Fill in ide->buffer with the output of the "IDENTIFY DEVICE" command
 */
static void
ide_hd_identify(const ide_t *ide)
{
    char device_identify[9] = { '8', '6', 'B', '_', 'H', 'D', '0', '0', 0 };
    char model[41];
    const ide_bm_t *bm      = ide_boards[ide->board]->bm;
    uint64_t full_size      = (((uint64_t) hdd[ide->hdd_num].tracks) *
                              hdd[ide->hdd_num].hpc * hdd[ide->hdd_num].spt);

    device_identify[6] = (ide->hdd_num / 10) + 0x30;
    device_identify[7] = (ide->hdd_num % 10) + 0x30;
    ide_log("IDE Identify: %s\n", device_identify);

    uint32_t d_hpc    = ide->hpc;
    uint32_t d_spt    = ide->spt;
    uint32_t d_tracks;

    if ((ide->hpc <= 16) && (ide->spt <= 63)) {
        /* HPC <= 16, report as needed. */
        d_tracks = ide->tracks;
    } else {
        /* HPC > 16, convert to 16 HPC. */
        if (ide->hpc > 16)
            d_hpc = 16;
        if (ide->spt > 63)
            d_spt = 63;
        d_tracks = (ide->tracks * ide->hpc * ide->spt) / (16 * 63);
        if (d_tracks > 16383)
            d_tracks = 16383;
    }

    /* A disk too big for CHS reports 16383 cylinders, 63 sectors and 16 heads,
       or 15 on some real drives (IBM IC25N020ATDA04), so keep a configured 15. */
    const uint32_t big_hpc = ((ide->hpc == 15) && (ide->spt == 63)) ? 15 : 16;
    const uint32_t big_chs = 16383 * big_hpc * 63;

    /* Specify default CHS translation */
    if (full_size <= 16514064) {
        ide->buffer[1] = d_tracks; /* Tracks in default CHS translation. */
        ide->buffer[3] = d_hpc;    /* Heads in default CHS translation. */
        ide->buffer[6] = d_spt;    /* Heads in default CHS translation. */
    } else {
        ide->buffer[1] = 16383;   /* Tracks in default CHS translation. */
        ide->buffer[3] = big_hpc; /* Heads in default CHS translation. */
        ide->buffer[6] = 63;      /* Sectors in default CHS translation. */
    }
    ide_log("Default CHS translation: %i, %i, %i\n", ide->buffer[1], ide->buffer[3], ide->buffer[6]);

    /* Serial Number */
    ide_padstr((char *) (ide->buffer + 10), "", 20);
    /* Firmware */
    if (hdd[ide->hdd_num].version)
        ide_padstr((char *) (ide->buffer + 23), hdd[ide->hdd_num].version, 8);
    else
        ide_padstr((char *) (ide->buffer + 23), EMU_VERSION_EX, 8);
    /* Model */
    if (hdd[ide->hdd_num].vendor || hdd[ide->hdd_num].model) {
        if (hdd[ide->hdd_num].vendor && hdd[ide->hdd_num].model)
            snprintf(model, sizeof(model), "%s %s", hdd[ide->hdd_num].vendor, hdd[ide->hdd_num].model);
        else if (hdd[ide->hdd_num].vendor)
            snprintf(model, sizeof(model), "%s %s", hdd[ide->hdd_num].vendor, device_identify);
        else
            snprintf(model, sizeof(model), "%s", hdd[ide->hdd_num].model);
        ide_padstr((char *) (ide->buffer + 27), model, 40);
    } else
        ide_padstr((char *) (ide->buffer + 27), device_identify, 40);
    /* Fixed drive, or removable cartridge drive */
    ide->buffer[0]  = ide->removable ? (1 << 7) : (1 << 6);
    /* Buffer type */
    ide->buffer[20] = 3;
    /* Buffer size */
    ide->buffer[21] = hdd[ide->hdd_num].cache.num_segments * hdd[ide->hdd_num].cache.segment_size;
    /* Capabilities */
    ide->buffer[50] = 0x4000;
    ide->buffer[59] = ide->blocksize ? (ide->blocksize | 0x100) : 0;

    /* A drive that claims ATA-4 or later (word 80 below, on a bus mastering
       controller) must support LBA and report its size in words 60-61,
       whatever its geometry: the standard makes LBA mandatory from there on,
       and later firmware sizes drives from those words alone. The Promise
       Ultra133 TX2 BIOS showed a 256-cylinder disc as 0MB and would not boot
       from it. */
    int ata4 = !ide_boards[ide->board]->force_ata3 && (bm != NULL);

    if (ata4 || ide->is_jride || (ide->tracks >= 1024) || (ide->hpc > 16) || (ide->spt > 63)) {
        /* JR-IDE requires IDENTIFY word 49 bit 9 even for small CHS-only geometries. */
        ide->buffer[49] = (1 << 9);
        ide_log("LBA supported\n");

        /* Total addressable sectors (LBA); a drive bigger than 28-bit
           addressing reaches reports 0FFFFFFFh and its real size in
           words 100-103. */
        const uint32_t lba28_size = (full_size > 0x0fffffffULL) ? 0x0fffffff : (uint32_t) full_size;
        ide->buffer[60] = lba28_size & 0xFFFF;
        ide->buffer[61] = lba28_size >> 16;
        ide_log("Full size: %" PRIu64 "\n", full_size);

        /*
           Bit 0 = The fields reported in words 54-58 are valid;
           Bit 1 = The fields reported in words 64-70 are valid;
           Bit 2 = The fields reported in word 88 are valid.
         */
        ide->buffer[53] = 1;

        if (ide->params_specified) {
            if (full_size <= 16514064)
                ide->buffer[54] = (full_size / ide->cfg_hpc) / ide->cfg_spt;
            else
                ide->buffer[54] = (big_chs / ide->cfg_hpc) / ide->cfg_spt;
            ide->buffer[55] = ide->cfg_hpc;
            ide->buffer[56] = ide->cfg_spt;
        } else {
            ide->buffer[54] = ide->buffer[1];
            ide->buffer[55] = ide->buffer[3];
            ide->buffer[56] = ide->buffer[6];
        }

        full_size = ((uint64_t) ide->buffer[54]) * ((uint64_t) ide->buffer[55]) *
                    ((uint64_t) ide->buffer[56]);

        /* Total addressable sectors (LBA) */
        ide->buffer[57] = full_size & 0xFFFF;
        ide->buffer[58] = (full_size >> 16) & 0x0FFF;

        ide_log("Current CHS translation: %i, %i, %i\n", ide->buffer[54], ide->buffer[55], ide->buffer[56]);
    }

    /* Max sectors on multiple transfer command */
    ide->buffer[47] = hdd[ide->hdd_num].max_multiple_block | 0x8000;
    if (ata4) {
        ide->buffer[80] = 0x7e; /*ATA-1 to ATA-6 supported*/
        ide->buffer[81] = 0x19; /*ATA-6 revision 3a supported*/
    } else
        ide->buffer[80] = 0x0e; /*ATA-1 to ATA-3 supported*/

    ide->buffer[83] = ide->buffer[84] = 0x4000;
    ide->buffer[86] = 0x0000;
    ide->buffer[87] = 0x4000;

    /* FLUSH CACHE supported and enabled (ATA-6). */
    if (ata4) {
        ide->buffer[83] |= 0x1000;
        ide->buffer[86] |= 0x1000;
    }

    if (ide_lba48_supported(ide)) {
        const uint64_t sectors = ide_hdd_sectors(ide);

        /* 48-bit Address and FLUSH CACHE EXT supported and enabled. */
        ide->buffer[83] |= 0x2400;
        ide->buffer[86] |= 0x2400;

        /* Maximum user LBA for the 48-bit Address feature set. */
        ide->buffer[100] = sectors & 0xffff;
        ide->buffer[101] = (sectors >> 16) & 0xffff;
        ide->buffer[102] = (sectors >> 32) & 0xffff;
        ide->buffer[103] = (sectors >> 48) & 0xffff;
    }

    if (ide_is_fixed_hdd(ide)) {
        const ide_power_t *p = &ide_power[ide->channel];
        if (p->profile.standard_timer)
            ide->buffer[49] |= 1 << 13;
        ide->buffer[82] |= 1 << 3; /* Power Management */
        ide->buffer[85] |= 1 << 3;
        if (ata4) {
            ide->buffer[83] |= 1 << 3; /* Advanced Power Management */
            if (p->apm) {
                ide->buffer[86] |= 1 << 3;
                ide->buffer[91] = p->apm;
            }
        }
        /* S.M.A.R.T. feature set supported, and enabled if so, with error
           logging and self-tests. */
        ide->buffer[82] |= 0x0001;
        if (ide_smart[ide->channel].enabled)
            ide->buffer[85] |= 0x0001;
        ide->buffer[84] |= 0x0003;
        ide->buffer[87] |= 0x0003;
    }
}

static void
ide_cf_identify(const ide_t *ide)
{
    const uint32_t sectors = ide->cf->sectors;
    const uint32_t cyl = sectors / (ide->cfg_hpc * ide->cfg_spt);
    const uint32_t chs = (cyl > 16383 ? 16383 : cyl) * ide->cfg_hpc * ide->cfg_spt;

    ide->buffer[0]  = 0x848a;
    ide->buffer[1]  = ide->tracks;
    ide->buffer[3]  = ide->hpc;
    ide->buffer[6]  = ide->spt;
    ide_padstr((char *) (ide->buffer + 10), ide->cf->serial, 20);
    ide_padstr((char *) (ide->buffer + 23), "1.0", 8);
    ide_padstr((char *) (ide->buffer + 27), "86Box CompactFlash", 40);
    ide->buffer[47] = 0x8000 | IDE_CF_MAX_MULTIPLE;
    ide->buffer[49] = 0x0200; /* LBA */
    ide->buffer[53] = 1;      /* current CHS is valid */
    ide->buffer[54] = cyl > 16383 ? 16383 : cyl;
    ide->buffer[55] = ide->cfg_hpc;
    ide->buffer[56] = ide->cfg_spt;
    ide->buffer[57] = chs & 0xffff;
    ide->buffer[58] = chs >> 16;
    ide->buffer[59] = ide->blocksize | 0x100;
    ide->buffer[60] = sectors & 0xffff;
    ide->buffer[61] = sectors >> 16;
}

static void
ide_identify(ide_t *ide)
{
    int          d;
    int          i;
    int          max_pio;
    int          max_sdma;
    int          max_mdma;
    int          max_udma;
    const ide_board_t *board = ide_drive_board(ide);
    const ide_t *ide_other = board->ide[(ide->channel ^ 1) & 1];
    ide_bm_t *bm = board->bm;

    ide_log("IDE IDENTIFY or IDENTIFY PACKET DEVICE on board %i (channel %i)\n", ide->board, ide->channel);

    memset(ide->buffer, 0, 512);

    if (ide->type == IDE_ATAPI) {
        ide->identify((const ide_t *) ide, !IDE_ATAPI_IS_EARLY && !board->force_ata3 && (bm != NULL));
        if (ide->legacy_atapi)
            return;
    } else if (ide->cf)
        ide_cf_identify(ide);
    else if (ide->type == IDE_HDD)
        ide_hd_identify(ide);
    else {
        fatal("IDE IDENTIFY or IDENTIFY PACKET DEVICE on non-attached IDE device\n");
        return;
    }

    max_pio  = ide_get_max(ide, TYPE_PIO);
#ifdef REPORT_SDMA
    max_sdma = ide_get_max(ide, TYPE_SDMA);
#else
    max_sdma = -1;
#endif
    max_mdma = ide_get_max(ide, TYPE_MDMA);
    max_udma = ide_get_max(ide, TYPE_UDMA);
    ide_log("IDE %i: max_pio = %i, max_sdma = %i, max_mdma = %i, max_udma = %i\n",
            ide->channel, max_pio, max_sdma, max_mdma, max_udma);

    if (board->bit32)
        ide->buffer[48] |= 1; /*Dword transfers supported*/
    ide->buffer[51] = ((max_pio > 2) ? 2 : max_pio) << 8;
    ide->buffer[53] &= 0xfff9;
    ide->buffer[52] = ide->buffer[62] = ide->buffer[63] = ide->buffer[64] = 0x0000;
    ide->buffer[65] = ide->buffer[66] = ide_get_timings(ide, TIMINGS_DMA);
    ide->buffer[67] = ide->buffer[68] = 0x0000;
    ide->buffer[88]                   = 0x0000;

    if (max_pio >= 3) {
        ide->buffer[49] |= 0x0c00;
        ide->buffer[53] |= 0x0002;
        ide->buffer[67] = ide_get_timings(ide, TIMINGS_PIO_FC);
        ide->buffer[68] = ide_get_timings(ide, TIMINGS_PIO_FC);
        for (i = 3; i <= max_pio; i++)
            ide->buffer[64] |= (1 << (i - 3));
    }
    if (max_sdma != -1) {
        for (i = 0; i <= max_sdma; i++)
            ide->buffer[62] |= (1 << i);
    }
    if (max_mdma != -1) {
        for (i = 0; i <= max_mdma; i++)
            ide->buffer[63] |= (1 << i);
    }
    if (max_udma != -1) {
        ide->buffer[53] |= 0x0004;
        for (i = 0; i <= max_udma; i++)
            ide->buffer[88] |= (1 << i);
        if (max_udma >= 4)
            ide->buffer[93] = 0x6000; /* Drive reports 80-conductor cable */

        if (ide->channel & 1)
            ide->buffer[93] |= 0x0b00;
        else {
            ide->buffer[93] |= 0x000b;
            /* PDIAG- is assered by device 1, so the bit should be 1 if there's a device 1,
               so it should be |= 0x001b if device 1 is present. */
            if (ide_other != NULL)
                ide->buffer[93] |= 0x0010;
        }
    }

    if ((max_sdma != -1) || (max_mdma != -1) || (max_udma != -1)) {
        /* DMA supported */
        ide->buffer[49] |= 0x100;
        ide->buffer[52] = ide_get_timings(ide, TIMINGS_DMA);
    }

    if ((max_mdma != -1) || (max_udma != -1)) {
        ide->buffer[65] = ide_get_timings(ide, TIMINGS_DMA);
        ide->buffer[66] = ide_get_timings(ide, TIMINGS_DMA);
    }

    if (ide->mdma_mode != -1) {
        d = (ide->mdma_mode & 0xff) << 8;
        if ((ide->mdma_mode & 0x300) == 0x100)
            ide->buffer[62] |= d;
        else if ((ide->mdma_mode & 0x300) == 0x200)
            ide->buffer[63] |= d;
        else if ((ide->mdma_mode & 0x300) == 0x300)
            ide->buffer[88] |= d;
        ide_log("PIDENTIFY DMA Mode: %04X, %04X\n", ide->buffer[62], ide->buffer[63]);
    }
}

/*
 * Return the sector offset for the current register values
 */
static off64_t
ide_get_sector(ide_t *ide)
{
    uint32_t heads;
    uint32_t sectors;

    if (ide->tf->lba || ide->lba48)
        return (off64_t) ide->lba_addr;
    else {
        heads   = ide->cfg_hpc;
        sectors = ide->cfg_spt;

        uint8_t sector = ide->tf->sector ? (ide->tf->sector - 1) : 0;

        return ((((off64_t) ide->tf->cylinder * heads) + (off64_t) ide->tf->head) * sectors) +
               (off64_t) sector;
    }
}

/*
 * Return the last sector offset for the current register values
 */
static off64_t
ide_get_last_sector(ide_t *ide)
{
    uint32_t heads;
    uint32_t sectors;
    uint32_t add     = ide_sector_count(ide) - 1;

    if (ide->tf->lba || ide->lba48)
        return (off64_t) ide->lba_addr + (off64_t) add;
    else {
        heads   = ide->cfg_hpc;
        sectors = ide->cfg_spt;

        uint8_t sector = ide->tf->sector ? (ide->tf->sector - 1) : 0;

        return (((((off64_t) ide->tf->cylinder * heads) + (off64_t) ide->tf->head) * sectors) +
                (off64_t) sector) + (off64_t) add;
    }
}

static int
ide_sector_range_invalid(ide_t *ide)
{
    if (ide->lba48 && ide->lba48_oor)
        return 1;

    if (ide->cf && !ide->tf->lba &&
        (!ide->tf->sector || (ide->tf->sector > ide->cfg_spt) || (ide->tf->head >= ide->cfg_hpc)))
        return 1;

    if (!ide->tf->lba && !ide->lba48 && (ide->cfg_spt == 0))
        return 1;

    if (!ide->cf)
        return (ide_get_sector(ide) > hdd_image_get_last_sector(ide->hdd_num)) ||
               (ide_get_last_sector(ide) > hdd_image_get_last_sector(ide->hdd_num));

    return (ide_get_sector(ide) >= ide->cf->sectors) || (ide_get_last_sector(ide) >= ide->cf->sectors);
}

static int
ide_read_sectors(ide_t *ide, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    if (!ide->cf) {
        const int ret = hdd_image_read(ide->hdd_num, sector, count, buffer);

        if (ret >= 0)
            ide_smart[ide->channel].sectors_read += count;
        return ret;
    }

    return hdd_file_pread(ide->cf->image, buffer, (size_t) count * 512, (uint64_t) sector * 512);
}

static int
ide_write_sectors(ide_t *ide, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    if (!ide->cf) {
        const int ret = hdd_image_write(ide->hdd_num, sector, count, buffer);

        if (ret >= 0)
            ide_smart[ide->channel].sectors_written += count;
        return ret;
    }

    if (ide->cf->wp)
        return -1;
    return hdd_file_pwrite(ide->cf->image, buffer, (size_t) count * 512, (uint64_t) sector * 512);
}

static void
ide_disk_activity(const ide_t *ide, int write, int active)
{
    if (ide->cf)
        return;
    if (write)
        ui_sb_update_icon_write(SB_HDD | hdd[ide->hdd_num].bus_type, active);
    else
        ui_sb_update_icon(SB_HDD | hdd[ide->hdd_num].bus_type, active);
}

static void
ide_async_read_start_current(ide_t *ide)
{
    uint32_t count;
    off64_t  sector;

    if ((ide == NULL) || ide->cf || (ide->type != IDE_HDD) ||
        ((!ide->tf->lba) && !ide->lba48 && (ide->cfg_spt == 0)) ||
        ((ide->command == WIN_READ_MULTIPLE) && (ide->blocksize == 0)))
        return;

    /* Only what the command will read: a read started for a command that
       fails would be taken by the next one. */
    sector = ide_get_sector(ide);
    if ((sector < 0) || ide_sector_range_invalid(ide))
        return;

    count = ide_sector_chunk(ide);
    ide_async_read_start(ide, (uint32_t) sector, count);
}

static off64_t
ide_get_sector_format(ide_t *ide)
{
    uint32_t heads;
    uint32_t sectors;

    if (ide->tf->lba)
        return (off64_t) ide->lba_addr;
    else {
        heads   = ide->cfg_hpc;
        sectors = ide->cfg_spt;

        return ((((off64_t) ide->tf->cylinder * heads) + (off64_t) ide->tf->head) * sectors);
    }
}

/**
 * Move to the next sector using CHS addressing
 */
static void
ide_next_sector(ide_t *ide)
{
    uint32_t sector = ide->tf->sector;
    uint32_t head   = ide->tf->head;

    if (ide->tf->lba || ide->lba48)
        ide->lba_addr++;
    else {
        sector++;
        if ((sector == 0) || (sector == (ide->cfg_spt + 1))) {
            sector = 1;
            head++;
            if (head == ide->cfg_hpc) {
                head = 0;
                ide->tf->cylinder++;
            }
        }
    }

    ide->tf->sector = sector & 0xff;
    ide->tf->head   = head & 0x0f;
}

static void
loadhd(ide_t *ide, int d, UNUSED(const char *fn))
{
    const ide_board_t *board      = ide_drive_board(ide);
    const uint32_t     load_flags = board ? board->hdd_load_flags : 0;

    if (!hdd_image_load_ex(d, load_flags)) {
        ide->type = IDE_NONE;
        return;
    }

    hdd_preset_apply(d);

    ide->spt = ide->cfg_spt = hdd[d].spt;
    ide->hpc = ide->cfg_hpc = hdd[d].hpc;
    ide->tracks             = hdd[d].tracks;
    ide->type               = IDE_HDD;
    ide->hdd_num            = d;

    ide_smart_reset(ide);
    ide_power_init(ide);
}

void
ide_set_signature(ide_t *ide)
{
    uint16_t ide_signatures[4] = { 0x7f7f, 0x0000, 0xeb14, 0x7f7f };

    ide->tf->sector   = 1;
    ide->tf->head     = 0;
    ide->tf->secount  = 1;
    ide->tf->cylinder = (ide->legacy_atapi && (ide->type == IDE_ATAPI)) ?
                        0x0000 : ide_signatures[ide->type & ~IDE_SHADOW];

    if (ide->type == IDE_HDD)
        ide->drive = 0;
}

static int
ide_set_features(ide_t *ide)
{
    uint8_t features;
    uint8_t features_data;
    int     mode;
    int     submode;
    int     max;
    int     max_pio_submode;

    features      = ide->tf->cylprecomp;
    features_data = ide->tf->secount;

    ide_log("IDE %02X: Set features: %02X, %02X\n", ide->channel, features, features_data);

    /* CF accepts byte-wide PIO and always writes through to the image. */
    if (ide->cf && ((features == 0x01) || (features == 0x81) ||
                    (features == 0x02) || (features == 0x82)))
        return 1;

    switch (features) {
        case 0x05: /* Enable Advanced Power Management */
        case 0x85: /* Disable Advanced Power Management */
            if (!ide_is_fixed_hdd(ide) || !ide_is_ata4(ide_drive_board(ide)) ||
                (features == 0x05 && (!features_data || features_data == 0xff)))
                return 0;
            ide_power[ide->channel].apm = features == 0x05 ? features_data : 0;
            ide_power_arm(&ide_power[ide->channel]);
            return 1;

        case FEATURE_SET_TRANSFER_MODE: /* Set transfer mode. */
            ide_log("Transfer mode %02X\n", features_data >> 3);

            mode    = (features_data >> 3);
            submode = features_data & 7;

            switch (mode) {
                case 0x00: /* PIO default */
                    max             = ide_get_max(ide, TYPE_PIO);
                    max_pio_submode = (max >= 3) ? 1 : 0;
                    if (submode > max_pio_submode)
                        return 0;
                    ide->mdma_mode = (1 << max);
                    ide_log("IDE %02X: Setting DPIO mode: %02X, %08X\n", ide->channel,
                            submode, ide->mdma_mode);
                    break;

                case 0x01: /* PIO mode */
                    max = ide_get_max(ide, TYPE_PIO);
                    if (submode > max)
                        return 0;
                    ide->mdma_mode = (1 << submode);
                    ide_log("IDE %02X: Setting  PIO mode: %02X, %08X\n", ide->channel,
                            submode, ide->mdma_mode);
                    break;

                case 0x02: /* Singleword DMA mode */
                    max = ide_get_max(ide, TYPE_SDMA);
                    if (submode > max)
                        return 0;
                    ide->mdma_mode = (1 << submode) | 0x100;
                    ide_log("IDE %02X: Setting SDMA mode: %02X, %08X\n", ide->channel,
                            submode, ide->mdma_mode);
                    break;

                case 0x04: /* Multiword DMA mode */
                    max = ide_get_max(ide, TYPE_MDMA);
                    if (submode > max)
                        return 0;
                    ide->mdma_mode = (1 << submode) | 0x200;
                    ide_log("IDE %02X: Setting MDMA mode: %02X, %08X\n", ide->channel,
                            submode, ide->mdma_mode);
                    break;

                case 0x08: /* Ultra DMA mode */
                    max = ide_get_max(ide, TYPE_UDMA);
                    if (submode > max)
                        return 0;
                    ide->mdma_mode = (1 << submode) | 0x300;
                    ide_log("IDE %02X: Setting UDMA mode: %02X, %08X\n", ide->channel,
                            submode, ide->mdma_mode);
                    break;

                default:
                    return 0;
            }
            break;

        case FEATURE_ENABLE_WRITE_CACHE:
        case FEATURE_DISABLE_WRITE_CACHE:
            /* The disk images are written through, so there is no cache to toggle. */
            ide_log("IDE %02X: Write cache %s\n", ide->channel,
                    (features == FEATURE_ENABLE_WRITE_CACHE) ? "enabled" : "disabled");
            return 1;

        case FEATURE_ENABLE_IRQ_OVERLAPPED:
        case FEATURE_ENABLE_IRQ_SERVICE:
        case FEATURE_DISABLE_IRQ_OVERLAPPED:
        case FEATURE_DISABLE_IRQ_SERVICE:
            max = ide_get_max(ide, TYPE_MDMA);
            if (max == -1)
                return 0;
            else
                return 1;

        case FEATURE_DISABLE_REVERT: /* Disable reverting to power on defaults. */
        case FEATURE_ENABLE_REVERT:  /* Enable reverting to power on defaults. */
            return 1;

        default:
            return 0;
    }

    return 1;
}

void
ide_set_sector(ide_t *ide, int64_t sector_num)
{
    unsigned int cyl;
    unsigned int r;
    if (ide->tf->lba) {
        ide->tf->head     = (sector_num >> 24) & 0xff;
        ide->tf->cylinder = (sector_num >> 8) & 0xffff;
        ide->tf->sector   = sector_num & 0xff;
    } else {
        cyl               = sector_num / (hdd[ide->hdd_num].hpc * hdd[ide->hdd_num].spt);
        r                 = sector_num % (hdd[ide->hdd_num].hpc * hdd[ide->hdd_num].spt);
        ide->tf->cylinder = cyl & 0xffff;
        ide->tf->head      = ((r / hdd[ide->hdd_num].spt) & 0x0f) & 0xff;
        ide->tf->sector   = ((r % hdd[ide->hdd_num].spt) + 1) & 0xff;
    }
}

static void
ide_zero(int d)
{
    ide_t *dev;

    if (ide_drives[d] == NULL)
        ide_drives[d] = (ide_t *) calloc(1, sizeof(ide_t));

    dev                                = ide_drives[d];
    dev->tf                            = (ide_tf_t *) calloc(1, sizeof(ide_tf_t));
    dev->channel                       = d;
    dev->type                          = IDE_NONE;
    dev->hdd_num                       = -1;
    dev->is_jride                      = 0;
    dev->removable                     = 0;
    dev->tf->atastat                   = DRDY_STAT | DSC_STAT;
    dev->service                       = 0;
    dev->board                         = d >> 1;
    dev->selected                      = !(d & 1);
    ide_boards[dev->board]->ide[d & 1] = dev;
    timer_add(&dev->timer, ide_callback, dev, 0);
    timer_add(&dev->irq_timer, ide_irq_timer, dev, 0);
}

void
ide_allocate_buffer(ide_t *dev)
{
    if (dev->buffer == NULL)
        dev->buffer = (uint16_t *) calloc(1, 65536 * sizeof(uint16_t));
}

void
ide_atapi_attach(ide_t *ide)
{
    ide_bm_t *bm = ide_boards[ide->board]->bm;

    if (ide->type != IDE_NONE)
        return;

    ide->type = IDE_ATAPI;
    ide_allocate_buffer(ide);
    ide_set_signature(ide);
    ide->mdma_mode = (1 << ide->get_max((const ide_t *) ide, !IDE_ATAPI_IS_EARLY &&
                      !ide_boards[ide->board]->force_ata3 && (bm != NULL), TYPE_PIO));
    ide->tf->error = 1;
    ide->cfg_spt = ide->cfg_hpc = 0;
    if (!IDE_ATAPI_IS_EARLY)
        ide->tf->atastat = 0;
}

/*
   Attach an ATA removable cartridge drive (see rdisk.c) to channel ch, using
   the reserved hard disk slot hdd_num for its geometry. Returns 0 if the
   channel does not exist or is taken.
 */
int
ide_ata_removable_attach(int ch, int hdd_num)
{
    ide_t *ide = ide_get_drive(ch);

    if ((ide == NULL) || (ide->type != IDE_NONE) || !HDD_IS_RDISK_SLOT(hdd_num))
        return 0;

    ide->spt       = ide->cfg_spt = hdd[hdd_num].spt;
    ide->hpc       = ide->cfg_hpc = hdd[hdd_num].hpc;
    ide->tracks    = hdd[hdd_num].tracks;
    ide->type      = IDE_HDD;
    ide->hdd_num   = hdd_num;
    ide->removable = 1;
    if (ide->sector_buffer == NULL)
        ide->sector_buffer = (uint8_t *) calloc(1, 256 * 512);

    ide_drive_setup(ide);
    return 1;
}

void
ide_set_callback(ide_t *ide, double callback)
{
    if (ide == NULL) {
        ide_log("ide_set_callback(NULL): Set callback failed\n");
        return;
    }

    ide_log("ide_set_callback(%i)\n", ide->channel);

    if (callback == 0.0)
        timer_stop(&ide->timer);
    else {
        /* Turbo can shrink delays to a fraction of a microsecond, which raises the
           IRQ before the guest has finished issuing the command or its handler. */
        if (ide_turbo && (callback < IDE_TURBO_MIN_TIME))
            callback = IDE_TURBO_MIN_TIME;
        timer_on_auto(&ide->timer, callback);
    }
}

static void
ide_board_schedule(ide_board_t *dev, double callback)
{
    if (dev == NULL) {
        ide_log("Set board callback failed\n");
        return;
    }

    if (callback == 0.0)
        timer_stop(&dev->timer);
    else
        timer_on_auto(&dev->timer, callback);
}

void
ide_set_board_callback(uint8_t board, double callback)
{
    ide_board_schedule(ide_boards[board], callback);
}

static void
ide_atapi_command_bus(ide_t *ide)
{
    ide->tf->atastat  = BUSY_STAT;
    ide->tf->phase    = 1;
    ide->tf->pos      = 0;
    ide->sc->callback = 1.0 * IDE_TIME;
    ide_set_callback(ide, ide->sc->callback);
}

static void
ide_atapi_callback(ide_t *ide)
{
    static int  ret = 0;
    ide_bm_t   *bm  = ide_boards[ide->board]->bm;
#ifdef ENABLE_IDE_LOG
    char *phases[7] = { "Idle", "Command", "Data in", "Data out", "Data in DMA", "Data out DMA",
                     "Complete" };
    char *phase;

    switch (ide->sc->packet_status) {
        default:
            phase = "Unknown";
            break;
        case PHASE_IDLE ... PHASE_COMPLETE:
            phase = phases[ide->sc->packet_status];
            break;
        case PHASE_ERROR:
            phase = "Error";
            break;
        case PHASE_NONE:
            phase = "None";
            break;
    }

    ide_log("Phase: %02X (%s)\n", ide->sc->packet_status, phase);
#endif

    switch (ide->sc->packet_status) {
        default:
            ret              = 0;
            break;

        case PHASE_IDLE:
            ret              = 0;
            ide->tf->pos     = 0;
            ide->tf->phase   = 1;
            ide->tf->atastat = READY_STAT | DRQ_STAT | (ide->tf->atastat & ERR_STAT);
            break;
        case PHASE_COMMAND:
            ret              = 1;
            ide->tf->atastat = BUSY_STAT | (ide->tf->atastat & ERR_STAT);
            if (ide->packet_command) {
                ide->packet_command(ide->sc, ide->sc->atapi_cdb);
                /* A command with no data phase completes after the device has
                   executed it, not in the middle of the host's write of the
                   last packet word: raising the interrupt from inside that
                   OUT reaches the host's handler before its own issuing code
                   has finished. DaniS506 sharing a channel with IBMATAPI
                   then reruns its state machine and takes the next disk
                   command for done while it is still transferring. */
                if ((ide->sc->packet_status == PHASE_COMPLETE) && (ide->sc->callback == 0.0)) {
                    ide->sc->callback = IDE_ATAPI_COMMAND_TIME;
                    ide_set_callback(ide, ide->sc->callback);
                }
            }
            break;
        case PHASE_COMPLETE:
        case PHASE_ERROR:
            ret              = 0;
            ide->tf->atastat = READY_STAT;
            if (ide->sc->packet_status == PHASE_ERROR)
                ide->tf->atastat       |= ERR_STAT;
            ide->tf->phase         = ide->legacy_atapi ? 0 : 3;
            ide->sc->packet_status = PHASE_NONE;
            ide_irq_raise(ide);
            break;
        case PHASE_DATA_IN:
        case PHASE_DATA_OUT:
            ret              = 0;
            ide->tf->atastat = READY_STAT | DRQ_STAT | (ide->tf->atastat & ERR_STAT);
            ide->tf->phase   = !(ide->sc->packet_status & 0x01) << 1;
            ide_irq_raise(ide);
            break;
        case PHASE_DATA_IN_DMA:
            if (!IDE_ATAPI_IS_EARLY && !ide_boards[ide->board]->force_ata3 &&
                (bm != NULL) && bm->dma) {
                if (ide->sc->block_len == 0) {
                    ret = bm->dma(ide->sc->temp_buffer, ide->sc->packet_len, 0, 0, bm->priv);

                    /* Underrun. */
                    if (ret == 1)
                        ret = 3;
                } else {
                    ret = bm->dma(ide->sc->temp_buffer + ide->sc->buffer_pos -
                                  ide->sc->block_len, ide->sc->block_len,
                                  ide->sc->sector_len * ide->sc->block_len,
                                  0, bm->priv);

                    if (ret == 1) {
                        if (ide->sc->sector_len == 0)
                            ret = 3;
                        else if (ide->read != NULL)
                            ide->read(ide->sc);
                    }
                }
            } else
                ret = 0;

            switch (ret) {
                default:
                    break;
                case 0:
                    if (ide->bus_master_error)
                        ide->bus_master_error(ide->sc);
                    break;
                case 2:
                    ide_atapi_command_bus(ide);
                    break;
                case 3:
                    /* Reached EOT - terminate the command as there's nothing
                       more to transfer. */
                    ide->sc->packet_status = PHASE_COMPLETE;
                    ide->sc->callback      = 0.0;

                    if (ide->command_stop != NULL)
                        ide->command_stop(ide->sc);
                    fallthrough;
                case 1:
                    if ((ide->sc->packet_status == PHASE_COMPLETE) &&
                        (ide->sc->callback == 0.0))
                        ide_atapi_callback(ide);
                    break;
            }
            break;
        case PHASE_DATA_OUT_DMA:
            if (!IDE_ATAPI_IS_EARLY && !ide_boards[ide->board]->force_ata3 &&
                (bm != NULL) && bm->dma) {
                if (ide->sc->block_len == 0) {
                    ret = bm->dma(ide->sc->temp_buffer, ide->sc->packet_len, 0, 1, bm->priv);

                    /* Underrun. */
                    if (ret == 1)
                        ret = 3;
                } else {
                    ret = bm->dma(ide->sc->temp_buffer + ide->sc->buffer_pos,
                                  ide->sc->block_len,
                                  ide->sc->sector_len * ide->sc->block_len,
                                  1, bm->priv);

                    ide_log("PHASE_DATA_OUT_DMA: ret = %i (%08X, %i, %i)\n", ret, ide->sc->buffer_pos, ide->sc->block_len, ide->sc->sector_len);

                    if (ret & 1) {
                        if (ide->write != NULL)
                            ide->write(ide->sc);

                        if ((ret == 1) && (ide->sc->sector_len == 0))
                            ret = 3;
                    }
                }
            } else
                ret = 0;

            switch (ret) {
                default:
                    break;
                case 0:
                    if (ide->bus_master_error)
                        ide->bus_master_error(ide->sc);
                    break;
                case 2:
                    ide_atapi_command_bus(ide);
                    break;
                case 3:
                    /* Reached EOT - terminate the command as there's nothing
                       more to transfer. */
                    ide->sc->packet_status = PHASE_COMPLETE;
                    ide->sc->callback      = 0.0;

                    if (ide->phase_data_out != NULL)
                        (void) ide->phase_data_out(ide->sc);
                    fallthrough;
                case 1:
                    if ((ide->sc->packet_status == PHASE_COMPLETE) &&
                        (ide->sc->callback == 0.0))
                        ide_atapi_callback(ide);
                    break;
            }
            break;
    }
}

/* This is the general ATAPI PIO request function. */
static void
ide_atapi_pio_request(ide_t *ide, uint8_t out)
{
    scsi_common_t *dev  = ide->sc;
    int            left = 0;

    ide_irq_lower(ide);

    ide->tf->atastat   = BSY_STAT;

    if (ide->tf->pos >= dev->packet_len) {
        // ide_log("%i bytes %s, command done\n", ide->tf->pos, out ? "written" : "read");
        ide_log("%i bytes %s, command done, %i sectors left\n", ide->tf->pos, out ? "written" : "read",
                dev->sector_len);

        ide->tf->pos = dev->request_pos = 0;

        if (dev->block_len == 0) {
            if (out && (ide->phase_data_out != NULL))
                ide->phase_data_out(dev);
            else if (!out && (ide->command_stop != NULL))
                ide->command_stop(dev);

            if ((ide->sc->packet_status == PHASE_COMPLETE) && (ide->sc->callback == 0.0))
                ide_atapi_callback(ide);
        }
    } else {
        ide_log("%i bytes %s, %i bytes are still left\n", ide->tf->pos,
                out ? "written" : "read", dev->packet_len - ide->tf->pos);

        left = 1;

        /*
           If less than (packet length) bytes are remaining, update packet length
           accordingly.
         */
        if ((dev->packet_len - ide->tf->pos) < (dev->max_transfer_len)) {
            dev->max_transfer_len = dev->packet_len - ide->tf->pos;
            /*
               Also update the request length so the host knows how many bytes to
               transfer.
             */
            ide->tf->request_length = dev->max_transfer_len;
        }
        ide_log("CD-ROM %i: Packet length %i, request length %i\n", dev->id, dev->packet_len,
                dev->max_transfer_len);

        dev->packet_status = PHASE_DATA_IN | out;

        if (dev->block_len == 0) {
            ide_atapi_callback(ide);
            ide_set_callback(ide, 0.0);
        }

        dev->request_pos  = 0;
    }

    if (dev->block_len != 0) {
        if (out) {
            if (ide->write != NULL)
                ide->write(dev);

            if (dev->sector_len == 0) {
                if (left) {
                    ide_atapi_callback(ide);
                    ide_set_callback(ide, 0.0);
                } else {
                    if (ide->phase_data_out != NULL)
                        (void) ide->phase_data_out(dev);

                    if ((ide->sc->packet_status == PHASE_COMPLETE) &&
                        (ide->sc->callback == 0.0))
                        ide_atapi_callback(ide);
                }
            }
        } else {
            if (dev->sector_len == 0) {
                if (left) {
                    ide_atapi_callback(ide);
                    ide_set_callback(ide, 0.0);
                } else {
                    if (ide->command_stop != NULL)
                        ide->command_stop(dev);

                    if ((ide->sc->packet_status == PHASE_COMPLETE) &&
                        (ide->sc->callback == 0.0))
                        ide_atapi_callback(ide);
                }
            } else if (ide->read != NULL)
                ide->read(dev);
        }
    }
}

static uint16_t
ide_atapi_packet_read(ide_t *ide)
{
    scsi_common_t *dev = ide->sc;
    const uint16_t *bufferw;
    uint16_t ret = 0;

    if (dev && dev->temp_buffer && (dev->packet_status == PHASE_DATA_IN)) {
        /* ide_log("PHASE_DATA_IN read: %i, %i, %i, %i\n",
                dev->request_pos, dev->max_transfer_len, ide->tf->pos, dev->packet_len); */

        bufferw = (uint16_t *) dev->temp_buffer;

        /*
           Make sure we return a 0 and don't attempt to read from the buffer if
           we're transferring bytes beyond it, which can happen when issuing media
           access commands with an allocated length below minimum request length
           (which is 1 sector = 2048 bytes).
         */
        ret = (ide->tf->pos < dev->packet_len) ? bufferw[ide->tf->pos >> 1] : 0;
        ide->tf->pos += 2;

        dev->request_pos += 2;

        if ((dev->request_pos >= dev->max_transfer_len) ||
            (ide->tf->pos >= dev->packet_len)) {
            /* Time for a DRQ. */
            ide_atapi_pio_request(ide, 0);
        }
    }

    return ret;
}

static void
ide_atapi_packet_write(ide_t *ide, const uint16_t val)
{
    scsi_common_t *dev = ide->sc;

    uint8_t  *bufferb = NULL;
    uint16_t *bufferw = NULL;

    if (dev) {
        if (dev->packet_status == PHASE_IDLE)
            bufferb = dev->atapi_cdb;
        else if (dev->temp_buffer)
            bufferb = dev->temp_buffer;

        bufferw = (uint16_t *) bufferb;
    }

    if ((bufferb != NULL) && (dev->packet_status != PHASE_DATA_IN)) {
        bufferw[ide->tf->pos >> 1] = val & 0xffff;

        ide->tf->pos += 2;
        dev->request_pos += 2;

        if (dev->packet_status == PHASE_DATA_OUT) {
            if ((dev->request_pos >= dev->max_transfer_len) ||
                (ide->tf->pos >= dev->packet_len)) {
                /* Time for a DRQ. */
                ide_atapi_pio_request(ide, 1);
            }
        } else if (dev->packet_status == PHASE_IDLE) {
            if (ide->tf->pos >= 12) {
                ide->tf->pos       = 0;
                ide->tf->atastat   = BSY_STAT;
                dev->packet_status = PHASE_COMMAND;
                ide_atapi_callback(ide);
            }
        }
    }
}

static void
ide_write_data_width(ide_t *ide, const uint16_t val, unsigned width)
{
    uint16_t *idebufferw = ide->buffer;

    if (ide->cf && (!(ide->tf->atastat & DRQ_STAT) ||
        ((ide->command != WIN_WRITE) && (ide->command != WIN_WRITE_NORETRY) &&
         (ide->command != WIN_WRITE_MULTIPLE))))
        return;

    if ((ide->type != IDE_NONE) && !(ide->type & IDE_SHADOW) &&
        ide->buffer && (ide->command != WIN_INVALID)) {
        if (ide->command == WIN_PACKETCMD) {
            if (ide->type == IDE_ATAPI)
                ide_atapi_packet_write(ide, val);
            else
                ide->tf->pos = 0;
        } else {
            if (width == 1) {
                const unsigned shift = (ide->tf->pos & 1) * 8;
                const uint16_t mask  = 0xff << shift;
                uint16_t      *word  = &idebufferw[ide->tf->pos >> 1];
                *word = (*word & ~mask) | ((val << shift) & mask);
            } else
                idebufferw[ide->tf->pos >> 1] = val;
            ide->tf->pos += width;

            if (ide->tf->pos >= 512) {
                ide_controller_single_sector_gap(ide);
                ide->tf->pos     = 0;
                ide->tf->atastat = BSY_STAT;
                if (ide->cf) {
                    ide_callback(ide);
                    return;
                }
                const double seek_time =
#ifdef PHYSICAL_STORAGE
                    ide->command == WIN_FORMAT && (ide->tf->lba || ide->cfg_spt) ?
                    hdd_timing_surface(&hdd[ide->hdd_num],ide_get_sector_format(ide),ide->tf->secount,1) :
#endif
                    ide_timing_write(&hdd[ide->hdd_num], ide_get_sector(ide), 1);
                const double xfer_time = ide_get_xfer_time(ide, 512);
                const double wait_time = seek_time + xfer_time;
                if (ide->command == WIN_WRITE_MULTIPLE) {
                    if (hdd[ide->hdd_num].speed_preset == 0) {
                        ide->pending_delay = 0;
                        ide_callback(ide);
                    } else if ((ide->blockcount + 1) >= ide->blocksize || ide_sector_count(ide) == 1) {
                        ide_set_callback(ide, seek_time + xfer_time + ide->pending_delay);
                        ide->pending_delay = 0;
                    } else {
                        ide->pending_delay += wait_time;
                        ide_callback(ide);
                    }
                } else
                    ide_set_callback(ide, wait_time);
            }
        }
    }
}

static void
ide_write_data(ide_t *ide, uint16_t val)
{
    if (ide->cf && (ide->tf->pos & 1)) {
        ide_write_data_width(ide, val, 1);
        ide_write_data_width(ide, val >> 8, 1);
    } else
        ide_write_data_width(ide, val, 2);
}

static ide_t *
ide_get_current_device(void *priv)
{
    const ide_board_t *dev = (const ide_board_t *) priv;

    if (dev == NULL)
        return NULL;

    return dev->ide[dev->cur_dev & 1];
}

uint8_t *
ide_get_pio_buffer(void *priv)
{
    ide_t *ide = ide_get_current_device(priv);

    if ((ide == NULL) || (ide->type == IDE_NONE) || (ide->type & IDE_SHADOW) || (ide->buffer == NULL))
        return NULL;

    return (uint8_t *) ide->buffer;
}

void
ide_complete_pio_buffer_write(void *priv)
{
    ide_t    *ide    = ide_get_current_device(priv);
    uint8_t  *buffer = NULL;
    uint16_t  value;

    if ((ide == NULL) || !(ide->tf->atastat & DRQ_STAT) ||
        ((buffer = ide_get_pio_buffer(priv)) == NULL))
        return;

    ide->tf->pos = 510;
    value        = (uint16_t) buffer[510] | ((uint16_t) buffer[511] << 8);
    ide_write_data(ide, value);
}

void
ide_writew(uint16_t addr, uint16_t val, void *priv)
{
    const ide_board_t *dev = (ide_board_t *) priv;

    ide_t *ide;
    int    ch;

    ch  = dev->cur_dev;
    ide = dev->ide[ch & 1];

#if defined(ENABLE_IDE_LOG) && (ENABLE_IDE_LOG == 2)
    ide_log("[%04X:%08X] ide_writew(%04X, %04X, %08X)\n", CS, cpu_state.pc, addr, val, priv);
#endif

    addr &= 0x7;

    if ((ide->type == IDE_NONE) && ((addr == 0x0) || (addr == 0x7)))
        return;

    switch (addr) {
        case 0x0: /* Data */
            ide_controller_pio_wait(dev, 1);
            ide_write_data(ide, val);
            break;
        case 0x7:
            ide_writeb(addr, val & 0xff, priv);
            break;
        default:
            ide_writeb(addr, val & 0xff, priv);
            ide_writeb(addr + 1, (val >> 8) & 0xff, priv);
            break;
    }
}

static void
ide_writel(uint16_t addr, uint32_t val, void *priv)
{
    const ide_board_t *dev = (ide_board_t *) priv;

    ide_t *ide;
    int    ch;

    ch  = dev->cur_dev;
    ide = dev->ide[ch & 1];

#if defined(ENABLE_IDE_LOG) && (ENABLE_IDE_LOG == 2)
    ide_log("[%04X:%08X] ide_writel(%04X, %08X, %08X)\n", CS, cpu_state.pc, addr, val, priv);
#endif

    addr &= 0x7;

    if ((ide->type == IDE_NONE) && ((addr == 0x0) || (addr == 0x7)))
        return;

    switch (addr) {
        case 0x0: /* Data */
            ide_controller_pio_wait(dev, dev->bit32 ? 2 : 1);
            ide_write_data(ide, val & 0xffff);
            if (dev->bit32)
                ide_write_data(ide, val >> 16);
            else
                ide_writew(addr + 2, (val >> 16) & 0xffff, priv);
            break;
        case 0x6:
        case 0x7:
            ide_writew(addr, val & 0xffff, priv);
            break;
        default:
            ide_writew(addr, val & 0xffff, priv);
            ide_writew(addr + 2, (val >> 16) & 0xffff, priv);
            break;
    }
}

static void
dev_reset(ide_t *ide)
{
    ide_async_read_discard(ide);
    ide_power_reset(ide);
    ide_set_signature(ide);

    if (ide->cf) {
        ide->tf->pos = 0;
        ide->tf->drvsel = 0;
        ide->lba_addr = 0;
        ide->command = WIN_INVALID;
        ide_irq_lower(ide);
    }

    if ((ide->type == IDE_ATAPI) && ide->stop)
        ide->stop(ide->sc);
}

void
ide_write_devctl(UNUSED(uint16_t addr), uint8_t val, void *priv)
{
    ide_board_t *dev = (ide_board_t *) priv;

    ide_t  *ide;
    ide_t  *ide_other;
    int     ch;
    uint8_t old;

    ch        = dev->cur_dev;
    ide       = dev->ide[ch & 1];
    ide_other = dev->ide[(ch ^ 1) & 1];

    ide_log("[%04X:%08X] ide_write_devctl(%04X, %02X, %08X)\n", CS, cpu_state.pc, addr, val, priv);

    if ((addr & 0x0001) || ((ide->type == IDE_NONE) && (ide_other->type == IDE_NONE)))
        return;

    dev->diag = 0;

    if ((val & 4) && !(dev->devctl & 4)) {
        /* Reset toggled from 0 to 1, initiate reset procedure. */
        if (ide->type == IDE_ATAPI)
            ide->sc->callback = 0.0;
        ide_set_callback(ide, 0.0);
        ide_set_callback(ide_other, 0.0);

        /*
           Both devices set BSY within 400 ns and post diagnostic results
           in the Error Register.
         */
        if (ide->type != IDE_NONE) {
            ide->tf->atastat = BSY_STAT;
            ide->tf->error   = 1;
        }

        if (ide_other->type != IDE_NONE) {
            ide_other->tf->atastat = BSY_STAT;
            ide_other->tf->error   = 1;
        }
    } else if (!(val & 4) && (dev->devctl & 4)) {
        /* Reset toggled from 1 to 0. */

        /* Actually reset the devices. */
        dev_reset(ide);

        /* Device 0. */
        dev_reset(ide);
        ide->tf->atastat = BSY_STAT;
        ide->tf->error   = 1;

        /* Device 1. */
        dev_reset(ide_other);
        ide_other->tf->atastat = BSY_STAT;
        ide_other->tf->error   = 1;

        /* Fire the timer. */
        dev->diag  = 0;
        ide->reset = 1;
        ide_set_callback(ide, 0.0);
        ide_set_callback(ide_other, 0.0);

        if (ide->cf)
            ide_board_callback(dev);
        else
            ide_board_schedule(dev, 1000.4); /* 1 ms + 400 ns, per the specification */

        dev->cur_dev &= ~1;
        ch = dev->cur_dev;

        ide           = dev->ide[ch & 1];
        ide->selected = 1;

        ide_other           = dev->ide[(ch ^ 1) & 1];
        ide_other->selected = 0;
    }

    old         = dev->devctl;
    dev->devctl = val;
    if ((dev->ide[0]->cf && ((val ^ old) & 0x02)) || (!(val & 0x02) && (old & 0x02)))
        ide_irq_update(dev, 1);
}

static void
ide_reset_registers(ide_t *ide)
{
    uint16_t ide_signatures[4] = { 0x7f7f, 0x0000, 0xeb14, 0x7f7f };

    /* A reset drops a command that was still running. */
    timer_stop(&ide->irq_timer);
    ide->irq_pending = 0;
    ide->irq_status  = 0;

    ide->tf->atastat  = DRDY_STAT | DSC_STAT;
    ide->tf->error    = 1;
    ide->tf->secount  = 1;
    ide->tf->cylinder = (ide->legacy_atapi && (ide->type == IDE_ATAPI)) ?
                        0x0000 : ide_signatures[ide->type & ~IDE_SHADOW];
    ide->tf->sector   = 1;
    ide->tf->head     = 0;

    ide->reset        = 0;

    if (ide->type == IDE_ATAPI)
        ide->sc->callback       = 0.0;

    ide_set_callback(ide, 0.0);
}

/*
   The removable-media part of an ATA cartridge drive (SyQuest EZ135,
   EZFlyer): the ATA-1 door lock, unlock, media change acknowledge and boot
   hints, the later media eject and media status, and the errors of the
   commands that touch the medium. Returns 1 when the command is complete
   here.
 */
static int
ide_ata_removable_command(ide_t *ide, const uint8_t val)
{
    const int slot  = ide->hdd_num - HDD_NUM;
    uint8_t   err   = 0x00;
    int       write = 0;

    switch (val) {
        case WIN_DOOR_LOCK:
        case WIN_DOOR_UNLOCK:
            if (!rdisk_ata_media_present(slot))
                err = NM_ERR;
            else
                rdisk_ata_lock(slot, val == WIN_DOOR_LOCK);
            break;

        case WIN_MEDIA_EJECT:
            if (rdisk_ata_eject(slot) < 0)
                err = ABRT_ERR;
            break;

        case WIN_GET_MEDIA_STATUS:
            if (!rdisk_ata_media_present(slot))
                err = NM_ERR;
            else {
                if (rdisk_ata_take_media_change(slot))
                    err |= MC_ERR;
                if (rdisk_ata_write_protected(slot))
                    err |= WP_ERR;
            }
            break;

        case WIN_ACK_MEDIA_CHANGE:
            (void) rdisk_ata_take_media_change(slot);
            break;

        case WIN_SYQUEST_WRITE_PROTECT:
            if (!rdisk_ata_media_present(slot))
                err = NM_ERR;
            else if (rdisk_ata_soft_protect(slot, ide->tf->cylprecomp) < 0)
                err = ABRT_ERR;
            break;

        /* ATA-1 boot hints; SQATDRVR.SYS sends post-boot once it is loaded. */
        case WIN_POST_BOOT:
        case WIN_PRE_BOOT:
            break;

        case WIN_WRITE:
        case WIN_WRITE_NORETRY:
        case WIN_WRITE_MULTIPLE:
        case WIN_WRITE_DMA:
        case WIN_WRITE_DMA_ALT:
        case WIN_FORMAT:
            write = 1;
            fallthrough;
        case WIN_RECAL ... 0x1f:
        case WIN_READ:
        case WIN_READ_NORETRY:
        case WIN_READ_MULTIPLE:
        case WIN_READ_DMA:
        case WIN_READ_DMA_ALT:
        case WIN_VERIFY:
        case WIN_VERIFY_ONCE:
        case WIN_SEEK ... 0x7f:
            if (!rdisk_ata_media_present(slot))
                err = NM_ERR;
            else if (rdisk_ata_take_media_change(slot))
                err = MC_ERR;
            else if (write && rdisk_ata_write_protected(slot))
                err = WP_ERR | ABRT_ERR;
            else
                return 0;
            break;

        default:
            return 0;
    }

    ide->tf->atastat = DRDY_STAT | DSC_STAT | (err ? ERR_STAT : 0x00);
    ide->tf->error   = err;
    ide_irq_raise(ide);
    return 1;
}

/* Before a write to Features, Sector Count or LBA Low/Mid/High, keep what the
   register held as its high order byte, for 48-bit commands. */
static void
ide_hob_latch(ide_t *ide, const uint16_t reg)
{
    ide_tf_t *tf = ide->tf;

    if (tf->atastat & (BSY_STAT | DRQ_STAT))
        return;

    switch (reg) {
        case 0x1:
            tf->hob_features = tf->features;
            break;
        case 0x2:
            tf->hob_secount = tf->secount;
            break;
        case 0x3:
            tf->hob_sector = tf->sector;
            break;
        case 0x4:
            tf->hob_lcyl = tf->cylinder & 0xff;
            break;
        case 0x5:
            tf->hob_hcyl = tf->cylinder >> 8;
            break;
        default:
            break;
    }
}

static void
ide_write_register(ide_board_t *dev, int ch, uint16_t addr, uint8_t val)
{
    ide_t *ide;
    ide_t *ide_other;
    int    bad = 0;
    int    reset = 0;
    int    prev;

    ide       = dev->ide[ch & 1];
    ide_other = dev->ide[(ch ^ 1) & 1];
    prev      = ide->command;

    ide_log("[%04X:%08X] ide_writeb(%04X, %02X, %08X)\n", CS, cpu_state.pc, addr, val, dev);

    addr &= 0x7;

    if (addr != 0x0) {
        /* A write to any Command Block register clears HOB in Device Control. */
        dev->devctl &= ~0x80;

        if (addr <= 0x5) {
            ide_hob_latch(ide, addr);
            /* A shadow drive shares the task file of the present one. */
            if (ide_other->tf != ide->tf)
                ide_hob_latch(ide_other, addr);
        }
    }

    if ((ide->type != IDE_NONE) || ((addr != 0x0) && (addr != 0x7)))  switch (addr) {
        case 0x0: /* Data */
            if (ide->cf)
                ide_write_data_width(ide, val, 1);
            else
                ide_write_data(ide, val | (val << 8));
            break;

        /* Note to self: for ATAPI, bit 0 of this is DMA if set, PIO if clear. */
        case 0x1: /* Features */
            if (!(ide->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                ide->tf->cylprecomp = val;
                if (ide->type == IDE_ATAPI)
                    ide_log("ATAPI transfer mode: %s\n", (val & 1) ? "DMA" : "PIO");
            }

            if (!(ide_other->tf->atastat & (BSY_STAT | DRQ_STAT)))
                ide_other->tf->cylprecomp = val;
            break;

        case 0x2: /* Sector count */
            if (!(ide->tf->atastat & (BSY_STAT | DRQ_STAT)))
                ide->tf->secount       = val;
            if (!(ide_other->tf->atastat & (BSY_STAT | DRQ_STAT)))
                ide_other->tf->secount = val;
            break;

        case 0x3: /* Sector */
            if (!(ide->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                ide->tf->sector        = val;
                ide->lba_addr          = (ide->lba_addr & 0xfffff00) | val;
            }

            if (!(ide_other->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                ide_other->tf->sector  = val;
                ide_other->lba_addr    = (ide_other->lba_addr & 0xfffff00) | val;
            }
            break;

        case 0x4: /* Cylinder low */
            if (!(ide->type & IDE_SHADOW) && !(ide->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                ide->tf->cylinder = (ide->tf->cylinder & 0xff00) | val;
                ide->lba_addr     = (ide->lba_addr & 0xfff00ff) | (val << 8);
            }

            if (!(ide_other->type & IDE_SHADOW) && !(ide_other->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                ide_other->tf->cylinder = (ide_other->tf->cylinder & 0xff00) | val;
                ide_other->lba_addr     = (ide_other->lba_addr & 0xfff00ff) | (val << 8);
            }
            break;

        case 0x5: /* Cylinder high */
            if (!(ide->type & IDE_SHADOW) && !(ide->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                ide->tf->cylinder = (ide->tf->cylinder & 0xff) | (val << 8);
                ide->lba_addr     = (ide->lba_addr & 0xf00ffff) | (val << 16);
            }

            if (!(ide_other->type & IDE_SHADOW) && !(ide_other->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                ide_other->tf->cylinder = (ide_other->tf->cylinder & 0xff) | (val << 8);
                ide_other->lba_addr     = (ide_other->lba_addr & 0xf00ffff) | (val << 16);
            }
            break;

        case 0x6: /* Drive/Head */
            if (ch != (((val >> 4) & 1) + (ide->board << 1))) {
                if (!ide->reset && !ide_other->reset && ide->irqstat) {
                    ide_irq_lower(ide);
                    ide->irqstat = 1;
                }

                dev->cur_dev = ((val >> 4) & 1) + (ide->board << 1);
                ch           = dev->cur_dev;

                ide           = dev->ide[ch & 1];
                ide->selected = 1;

                ide_other           = dev->ide[(ch ^ 1) & 1];
                ide_other->selected = 0;

                if (ide->reset || ide_other->reset) {
                    ide_reset_registers(ide);
                    ide_reset_registers(ide_other);

                    ide_board_schedule(dev, 0.0);
                    reset = 1;
                } else
                    ide_irq_update(dev, 1);
            }

            if (!reset) {
                if (!(ide->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                    ide->tf->drvsel     = val & 0xef;
                    ide->lba_addr       = (ide->lba_addr & 0x0ffffff) |
                                          (ide->tf->head << 24);
                }

                if (!(ide_other->tf->atastat & (BSY_STAT | DRQ_STAT))) {
                    ide_other->tf->drvsel = val & 0xef;
                    ide_other->lba_addr = (ide_other->lba_addr & 0x0ffffff) |
                                          (ide->tf->head << 24);
                }
            }
            break;

        case 0x7: /* Command register */
            if (ide_is_fixed_hdd(ide) && ide_power[ch].mode == IDE_SLEEP && val != WIN_SRST)
                break;
            /* Workaround for Cobalt Qube 3 BIOS issuing IDENTIFY but only reading 2 words,
               resulting in the next command (IDENTIFY by Linux kernel) reading bogus data
               from the partial transfer. Needs to be validated against relevant ATA specs. */
            if ((ide->type == IDE_HDD) && (ide->tf->atastat & DRQ_STAT) &&
                !(ide->tf->atastat & BSY_STAT)) {
                ide->tf->atastat &= ~DRQ_STAT;
                ide->tf->pos      = 0;
            }

            /* A write while the device is busy is dropped: ATA-6 7.4.3 leaves
               the result indeterminate, and dropping the command leaves the
               completion that is still being deferred untouched. */
            if ((ide->tf->atastat & (BSY_STAT | DRQ_STAT)) &&
                ((val != WIN_SRST) || (ide->type != IDE_ATAPI)) &&
                ((val != WIN_VERIFY) || (prev != WIN_IDENTIFY)))
                break;

            if ((ide->type == IDE_NONE) || ((ide->type & IDE_SHADOW) && (val != WIN_DRIVE_DIAGNOSTICS)))
                break;

            ide_irq_lower(ide);
            ide->command = val;

            ide->tf->error = 0;

            if (ide_is_fixed_hdd(ide)) {
                if (ide_power_command(ide, val))
                    break;
                if (val == WIN_SRST)
                    ide_power_reset(ide);
            }

            if (ide->removable && ide_ata_removable_command(ide, val))
                break;

#if defined(PHYSICAL_STORAGE) && !defined(TEST)
            const uint8_t opcode = val;
#endif
            ide->lba48     = 0;
            ide->lba48_oor = 0;
            if (ide_lba48_base_command(val) != -1) {
                if (ide_lba48_supported(ide)) {
                    /* Run a 48-bit command as its 28-bit counterpart, with
                       the 48-bit address and count. */
                    ide_lba48_setup(ide);
                    val          = ide_lba48_base_command(val);
                    ide->command = val;
                } else
                    val = WIN_INVALID;
            }

            if (ide_is_fixed_hdd(ide) && ide_media_command(val)) {
                ide_power_t *p = &ide_power[ch];
                if (p->mode != IDE_ACTIVE)
                    ide_power_mode(ide, IDE_ACTIVE);
                else if (p->standby_s || p->apm)
                    ide_power_arm(p);
#if defined(PHYSICAL_STORAGE) && !defined(TEST)
                /* Never expose DRQ, start DMA or issue a host read while the
                   disk is coming back up. Keep the original EXT opcode. */
                if (p->starting && !(storage_physics_hdd_lines(ide->hdd_num) & STORAGE_DRDY)) {
                    p->waking = 1;
                    timer_stop(&p->timer);
                    ide->command = opcode;
                    ide->tf->atastat = BSY_STAT;
                    ide_set_callback(ide, 10000.0);
                    break;
                }
                p->starting = 0;
#endif
            }

            switch (val) {
                case WIN_RECAL ... 0x1f:
                case WIN_SEEK ... 0x7f:
                    if (ide->type == IDE_ATAPI)
                        ide->tf->atastat = DRDY_STAT;
                    else
                        ide->tf->atastat = READY_STAT | BSY_STAT;

                    if (ide->type == IDE_ATAPI) {
                        ide->sc->callback = 100.0 * IDE_TIME;
                        ide_set_callback(ide, 100.0 * IDE_TIME);
                    } else if (ide->cf)
                        ide_callback(ide);
                    else {
                        if (hdd[ide->hdd_num].speed_preset == 0)
                            ide_set_callback(ide, 100.0 * IDE_TIME);
                        else {
                            double seek_time = hdd_seek_get_time(&hdd[ide->hdd_num], (val & 0x60) ?
                                                                 ide_get_sector(ide) : 0, HDD_OP_SEEK, 0, 0.0);
                            ide_set_callback(ide, seek_time);
                        }
                    }
                    break;

                case WIN_SRST: /* ATAPI Device Reset */
                    if (ide->cf) {
                        ide_callback(ide);
                        break;
                    }
                    if (ide->type == IDE_ATAPI) {
                        ide->tf->atastat  = BSY_STAT;
                        ide->sc->callback = 100.0 * IDE_TIME;
                    } else
                        ide->tf->atastat  = DRDY_STAT;

                    ide_set_callback(ide, 100.0 * IDE_TIME);
                    break;

                case WIN_READ_MULTIPLE:
                    /* Fatal removed in accordance with the official ATAPI reference:
                       If the Read Multiple command is attempted before the Set Multiple Mode
                       command  has  been  executed  or  when  Read  Multiple  commands  are
                       disabled, the Read Multiple operation is rejected with an Aborted Com-
                       mand error. */
                    ide->blockcount = 0;
                    fallthrough;

                case WIN_READ:
                case WIN_READ_NORETRY:
                case WIN_READ_DMA:
                case WIN_READ_DMA_ALT:
                    ide->tf->atastat = BSY_STAT;

                    if (ide->type == IDE_ATAPI)
                        ide->sc->callback = 200.0 * IDE_TIME;

                    if (ide->cf) {
                        ide->do_initial_read = 1;
                        ide_callback(ide);
                        break;
                    }
                    if (ide->type == IDE_HDD) {
                        ide_disk_activity(ide, 0, 1);
                        uint32_t sec_count;
                        double   wait_time;
                        if ((val == WIN_READ) && (prev == WIN_SETIDLE1) && !ide->lba48) {
                            /* Do the callback instantly - this happens on the Intel Monsoon. */
                            (void) ide_timing_read(&hdd[ide->hdd_num], ide_get_sector(ide), 1);
                            ide->do_initial_read = 1;
                            ide_callback(ide);
                            break;
                        } else if ((val == WIN_READ_DMA) || (val == WIN_READ_DMA_ALT)) {
                            /* TODO: Make DMA timing more accurate. */
                            sec_count        = ide_sector_count(ide);
                            double seek_time = ide_timing_read(&hdd[ide->hdd_num],
                                                               ide_get_sector(ide), sec_count);
                            double xfer_time = ide_get_xfer_time(ide, 512 * sec_count);
                            wait_time        = ide_dma_wait_time(seek_time, xfer_time);
                        } else if ((val == WIN_READ_MULTIPLE) && (hdd[ide->hdd_num].speed_preset == 0) && !ide_turbo) {
                            ide_set_callback(ide, 200.0 * IDE_TIME);
                            ide->do_initial_read = 1;
                            ide_async_read_start_current(ide);
                            break;
                        } else if ((val == WIN_READ_MULTIPLE) && (ide->blocksize > 0)) {
                            sec_count = ide_sector_count(ide);
                            if (sec_count > ide->blocksize)
                                sec_count = ide->blocksize;
                            double seek_time = ide_timing_read(&hdd[ide->hdd_num],
                                                               ide_get_sector(ide), sec_count);
                            double xfer_time = ide_get_xfer_time(ide, 512 * sec_count);
                            wait_time        = seek_time + xfer_time;
                        } else if ((val == WIN_READ_MULTIPLE) && (ide->blocksize == 0))
                            wait_time = 200.0;
                        else {
                            sec_count        = 1;
                            double seek_time = ide_timing_read(&hdd[ide->hdd_num],
                                                               ide_get_sector(ide), sec_count);
                            double xfer_time = ide_get_xfer_time(ide, 512 * sec_count);
                            wait_time        = seek_time + xfer_time;
                        }
                        ide_set_callback(ide, wait_time);
                    } else
                        ide_set_callback(ide, 200.0 * IDE_TIME);
                    ide->do_initial_read = 1;
                    ide_async_read_start_current(ide);
                    break;

                case WIN_WRITE_MULTIPLE:
                    /* Fatal removed for the same reason as for WIN_READ_MULTIPLE. */
                    ide->blockcount = 0;
                    /* Turn on the activity indicator *here* so that it gets turned on
                       less times. */
                    ide_disk_activity(ide, 1, 1);
                    fallthrough;

                case WIN_WRITE:
                case WIN_WRITE_NORETRY:
                    if (ide->cf) {
                        if (ide->cf->wp || ((val == WIN_WRITE_MULTIPLE) && !ide->blocksize)) {
                            bad = 1;
                            break;
                        }
                        if (ide_sector_range_invalid(ide)) {
                            ide->tf->atastat = DRDY_STAT | ERR_STAT | DSC_STAT;
                            ide->tf->error   = IDNF_ERR;
                            ide_irq_raise(ide);
                            break;
                        }
                    }
                    ide->tf->atastat = DRQ_STAT | DSC_STAT | DRDY_STAT;
                    ide->tf->pos    = 0;
                    break;

                case WIN_SMART:
                    if (!ide_is_fixed_hdd(ide)) {
                        bad = 1;
                        break;
                    }
                    ide->tf->atastat = BSY_STAT;
                    ide_callback(ide);
                    break;

                case WIN_WRITE_DMA:
                case WIN_WRITE_DMA_ALT:
                case WIN_VERIFY:
                case WIN_VERIFY_ONCE:
                case WIN_IDENTIFY:     /* Identify Device */
                case WIN_SET_FEATURES: /* Set Features */
                case WIN_READ_NATIVE_MAX:
                    ide->tf->atastat = BSY_STAT;

                    if (ide->type == IDE_ATAPI)
                        ide->sc->callback = 200.0 * IDE_TIME;

                    if (ide->cf)
                        ide_callback(ide);
                    else if ((ide->type == IDE_HDD) && ((val == WIN_WRITE_DMA) || (val == WIN_WRITE_DMA_ALT))) {
                        uint32_t sec_count = ide_sector_count(ide);
                        double   seek_time = ide_timing_write(&hdd[ide->hdd_num],
                                                             ide_get_sector(ide), sec_count);
                        double   xfer_time = ide_get_xfer_time(ide, 512 * sec_count);
                        ide_set_callback(ide, ide_dma_wait_time(seek_time, xfer_time));
                    } else if ((ide->type == IDE_HDD) && ((val == WIN_VERIFY) ||
                               (val == WIN_VERIFY_ONCE))) {
                        uint32_t sec_count = ide_sector_count(ide);
#ifdef PHYSICAL_STORAGE
                        double seek_time = hdd_timing_surface(&hdd[ide->hdd_num],ide_get_sector(ide),sec_count,0);
#else
                        double   seek_time = ide_timing_read(&hdd[ide->hdd_num],
                                                             ide_get_sector(ide), sec_count);
#endif
                        ide_set_callback(ide, seek_time + ide_get_xfer_time(ide, 2));
                    } else if ((val == WIN_IDENTIFY) || (val == WIN_SET_FEATURES))
                        ide_callback(ide);
                    else
                        ide_set_callback(ide, 200.0 * IDE_TIME);
                    break;

                case WIN_FORMAT:
                    if ((ide->type == IDE_ATAPI) || ide->cf)
                        bad = 1;
                    else {
                        ide->tf->atastat = DRQ_STAT;
                        ide->tf->pos     = 0;
                    }
                    break;

                case WIN_SPECIFY: /* Initialize Drive Parameters */
                    ide->tf->atastat = BSY_STAT;

                    if (ide->type == IDE_ATAPI)
                        ide->sc->callback = 30.0 * IDE_TIME;

                    if (ide->cf)
                        ide_callback(ide);
                    else
                        ide_set_callback(ide, 30.0 * IDE_TIME);
                    break;

                case WIN_DRIVE_DIAGNOSTICS: /* Execute Drive Diagnostics */
                    dev->cur_dev &= ~1;
                    ide                 = dev->ide[0];
                    ide->selected       = 1;
                    ide_other           = dev->ide[1];
                    ide_other->selected = 0;

                    /* Device 0. */
                    dev_reset(ide);
                    ide->tf->atastat = BSY_STAT;
                    ide->tf->error   = 1;

                    /* Device 1. */
                    dev_reset(ide_other);
                    ide_other->tf->atastat = BSY_STAT;
                    ide_other->tf->error   = 1;

                    /* Fire the timer. */
                    dev->diag  = 1;
                    ide->reset = 1;
                    ide_set_callback(ide, 0.0);
                    ide_set_callback(ide_other, 0.0);
                    if (ide->cf)
                        ide_board_callback(dev);
                    else
                        ide_board_schedule(dev, 200.0 * IDE_TIME);
                    break;

                case WIN_CFA_STANDBYNOW:
                case WIN_CFA_IDLENOW:
                case WIN_CFA_STANDBY:
                case WIN_CFA_IDLE:
                case WIN_CFA_CHECKPOWERMODE:
                case WIN_STANDBY:
                    if (!ide->cf) {
                        bad = 1;
                        break;
                    }
                    ide->command = (val == WIN_CFA_CHECKPOWERMODE) ? WIN_CHECKPOWERMODE1 : WIN_STANDBYNOW1;
                    fallthrough;
                case WIN_PIDENTIFY:         /* Identify Packet Device */
                case WIN_SET_MULTIPLE_MODE: /* Set Multiple Mode */
                case WIN_NOP:
                case WIN_STANDBYNOW1:
                case WIN_IDLENOW1:
                case WIN_SETIDLE1:          /* Idle */
                case WIN_CHECKPOWERMODE1:
                case WIN_SLEEP1:
                case WIN_FLUSH_CACHE:
                    ide->tf->atastat = BSY_STAT;
                    ide_callback(ide);
                    break;

                case WIN_PACKETCMD: /* ATAPI Packet */
                    /* Skip the command callback wait, and process immediately. */
                    ide->tf->pos           = 0;
                    if (ide->type == IDE_ATAPI) {
                        ide->sc->packet_status = PHASE_IDLE;
                        ide->tf->secount       = 1;
                        ide->tf->atastat       = DRDY_STAT | DRQ_STAT;
                        if (ide->interrupt_drq)
                            ide_irq_raise(ide); /* Interrupt DRQ, requires IRQ on any DRQ. */
                    } else {
                        ide->tf->atastat       = BSY_STAT;
                        if (ide->cf)
                            ide_callback(ide);
                        else
                            ide_set_callback(ide, 200.0 * IDE_TIME);
                    }
                    break;

                case 0xf0:
                default:
                    bad = 1;
                    break;
            }

            if (bad) {
                ide->tf->atastat = DRDY_STAT | ERR_STAT | DSC_STAT;
                ide->tf->error   = ABRT_ERR;
                ide_irq_raise(ide);
            }
            break;

        default:
            break;
    }
}

void
ide_writeb(uint16_t addr, uint8_t val, void *priv)
{
    ide_board_t *dev = priv;
    ide_write_register(dev, dev->cur_dev, addr, val);
}

static uint16_t
ide_read_data_width(ide_t *ide, unsigned width)
{
    const uint16_t *idebufferw = ide->buffer;
    uint16_t ret = 0x0000;

#if defined(ENABLE_IDE_LOG) && (ENABLE_IDE_LOG == 3)
    ide_log("ide_read_data(): ch = %i, board = %i, type = %i\n", ide->channel,
            ide->board, ide->type);
#endif

    if (ide->cf && (!(ide->tf->atastat & DRQ_STAT) ||
        ((ide->command != WIN_IDENTIFY) && (ide->command != WIN_READ) &&
         (ide->command != WIN_READ_NORETRY) && (ide->command != WIN_READ_MULTIPLE))))
        return 0xffff;

    if ((ide->type == IDE_NONE) || (ide->type & IDE_SHADOW) || (ide->buffer == NULL))
        ret = 0xff7f;
    else if (ide->command == WIN_INVALID)
        ret = 0x0000;
    else if (ide->command == WIN_PACKETCMD) {
        if (ide->type == IDE_ATAPI)
            ret = ide_atapi_packet_read(ide);
        else {
            ide_log("Drive not ATAPI (position: %i)\n", ide->tf->pos);
            ide->tf->pos = 0;
        }
    } else {
        ret = idebufferw[ide->tf->pos >> 1];
        if (width == 1)
            ret = (ret >> ((ide->tf->pos & 1) * 8)) & 0xff;
        ide->tf->pos += width;

        if (ide->tf->pos >= 512) {
            ide_controller_single_sector_gap(ide);
            ide->tf->pos     = 0;
            ide->tf->atastat = DRDY_STAT | DSC_STAT;
            if (ide->type == IDE_ATAPI)
                ide->sc->packet_status = PHASE_IDLE;

            if ((ide->command == WIN_READ) ||
                (ide->command == WIN_READ_NORETRY) ||
                (ide->command == WIN_READ_MULTIPLE)) {

                if (ide_sector_count_dec(ide)) {
                    ide_next_sector(ide);
                    ide->tf->atastat = BSY_STAT | READY_STAT | DSC_STAT;
                    if (ide->cf)
                        ide_callback(ide);
                    else if (ide->command == WIN_READ_MULTIPLE) {
                        if (hdd[ide->hdd_num].speed_preset == 0)
                            ide_callback(ide);
                        else if (!ide->blockcount) {
                            uint32_t cnt = ide_sector_count(ide);
                            if (cnt > ide->blocksize)
                                cnt = ide->blocksize;
                            const double seek_us = ide_timing_read(&hdd[ide->hdd_num],
                                                                   ide_get_sector(ide), cnt);
                            const double xfer_us = ide_get_xfer_time(ide, 512 * cnt);
                            ide_set_callback(ide, seek_us + xfer_us);
                        } else
                            ide_callback(ide);
                    } else {
                        const double seek_us = ide_timing_read(&hdd[ide->hdd_num],
                                                               ide_get_sector(ide), 1);
                        const double xfer_us = ide_get_xfer_time(ide, 512);
                        ide_set_callback(ide, seek_us + xfer_us);
                    }
                } else {
                    ide_disk_activity(ide, 0, 0);
                    if (ide_is_fixed_hdd(ide)) {
                        ide_power_t *p = &ide_power[ide->channel];
                        if (p->standby_s || p->apm)
                            ide_power_arm(p);
                    }
                    ide->command = WIN_INVALID;
                }
            } else {
                /* A legacy drive treats IDENTIFY PACKET DEVICE as a packet command:
                   a second interrupt signals completion. */
                if ((ide->type == IDE_ATAPI) && ide->legacy_atapi && (ide->command == WIN_PIDENTIFY)) {
                    ide->command   = WIN_INVALID;
                    ide->tf->phase = 0;
                    ide_irq_raise(ide);
                } else
                    ide->command = WIN_INVALID;
            }
        }
    }

    return ret;
}

static uint16_t
ide_read_data(ide_t *ide)
{
    if (ide->cf && (ide->tf->pos & 1)) {
        const uint8_t lo = ide_read_data_width(ide, 1);
        return lo | ((ide_read_data_width(ide, 1) & 0xff) << 8);
    }
    return ide_read_data_width(ide, 2);
}

void
ide_complete_pio_buffer_read(void *priv)
{
    ide_t *ide = ide_get_current_device(priv);

    if ((ide == NULL) || !(ide->tf->atastat & DRQ_STAT) || (ide_get_pio_buffer(priv) == NULL))
        return;

    ide->tf->pos = 510;
    (void) ide_read_data(ide);
}

static uint8_t
ide_status(ide_t *ide, UNUSED(ide_t *ide_other), UNUSED(int ch))
{
    uint8_t ret;

    /* Absent and is master or both are absent. */
    if (ide->type == IDE_NONE) {
        /* Bit 7 pulled down, all other bits pulled up, per the spec. */
        ret = (machines[machine].init == machine_at_lgibmx61_init) ? 0xff : 0x7f;
    /* Absent and is slave and master is present. */
    } else if (ide->type & IDE_SHADOW) {
        /* On real hardware, a slave with a present master always
           returns a status of 0x00.
           Confirmed by the ATA-3 and ATA-4 specifications. */
        ret = 0x00;
    } else {
        ret = ide->tf->atastat;
#if defined(PHYSICAL_STORAGE) && !defined(TEST)
        if (ide_is_fixed_hdd(ide) && ide_power[ide->channel].mode < IDE_STANDBY &&
            hdd[ide->hdd_num].speed_preset) {
            const uint8_t pins = storage_physics_hdd_lines(ide->hdd_num);
            /* ATA reports command status, not the raw ST-506 pins. A cache
             * hit can finish while read-ahead is moving the actuator.
             * Clearing DSC then makes some BIOSes reject a valid sector. */
            if (!(ret & (ERR_STAT | DRQ_STAT))) {
                if (!(pins & STORAGE_DRDY))
                    ret = (ret & ~STORAGE_BOTH) | BSY_STAT;
                else if ((ide->command & 0xf0) == WIN_SEEK || (ide->command & 0xf0) == WIN_RECAL)
                    ret &= ~STORAGE_DSC | pins;
            }
        }
#endif
        if (ide->type == IDE_ATAPI)
            ret = (ret & ~DSC_STAT) | (ide->service << 4);
    }

    return ret;
}

uint8_t
ide_readb(uint16_t addr, void *priv)
{
    const ide_board_t *dev = (ide_board_t *) priv;
    int    ch;
    ide_t *ide;
    uint8_t  ret = 0xff;

    ch  = dev->cur_dev;
    ide = dev->ide[ch & 1];

    /* Device Control HOB: read back the high order bytes of a 48-bit drive. */
    const int hob = (dev->devctl & 0x80) && ide_lba48_supported(ide);

    switch (addr & 0x7) {
        case 0x0: /* Data */
            ret = ide_read_data_width(ide, ide->cf ? 1 : 2) & 0xff;
            break;

        /* For ATAPI: Bits 7-4 = sense key, bit 3 = MCR (media change requested),
                      Bit 2 = ABRT (aborted command), Bit 1 = EOM (end of media),
                      and Bit 0 = ILI (illegal length indication). */
        case 0x1: /* Error */
            if (ide->type == IDE_NONE)
                ret = 0x7f;
            else
                ret = ide->tf->error;
            break;

        /* For ATAPI:
                Bit 0: Command or Data:
                        Data if clear, Command if set;
                Bit 1: I/OB
                        Direction:
                                To device if set;
                                From device if clear.
                IO      DRQ     CoD
                0       1       1       Ready to accept command packet
                1       1       1       Message - ready to send message to host
                1       1       0       Data to host
                0       1       0       Data from host
                1       0       1       Status. */
        case 0x2: /* Sector count */
            if (ide->type == IDE_NONE)
                ret = 0x7f;
            else if (hob)
                ret = ide->tf->hob_secount;
            else
                ret = ide->tf->secount;
            break;

        case 0x3: /* Sector */
            if (ide->type == IDE_NONE)
                ret = 0x7f;
            else if (hob)
                ret = ide->tf->hob_sector;
            else
                ret = (uint8_t) ide->tf->sector;
            break;

        case 0x4: /* Cylinder low */
            if (ide->type == IDE_NONE)
                ret = 0x7f;
            else if (ide->type == IDE_ATAPI_SHADOW)
                ret = 0x00;
            else if (hob)
                ret = ide->tf->hob_lcyl;
            else
                ret = ide->tf->cylinder & 0xff;
#if defined(ENABLE_IDE_LOG) && (ENABLE_IDE_LOG == 2)
            ide_log("Cylinder low  @ board %i, channel %i: ide->type = %i, "
                    "ret = %02X\n", ide->board, ide->channel, ide->type, ret);
#endif
            break;

        case 0x5: /* Cylinder high */
            if (ide->type == IDE_NONE)
                ret = 0x7f;
            else if (ide->type == IDE_ATAPI_SHADOW)
                ret = 0x00;
            else if (hob)
                ret = ide->tf->hob_hcyl;
            else
                ret = ide->tf->cylinder >> 8;
#if defined(ENABLE_IDE_LOG) && (ENABLE_IDE_LOG == 2)
            ide_log("Cylinder high @ board %i, channel %i: ide->type = %i, "
                    "ret = %02X\n", ide->board, ide->channel, ide->type, ret);
#endif
            break;

        case 0x6: /* Drive/Head */
            if (ide->type == IDE_NONE)
                ret = 0x7f;
            else {
                ret = ide->tf->drvsel | ((ch & 1) ? 0xb0 : 0xa0);
                if (dev->pdc20262_quirk)
                    ret ^= 0x10;
            }
            break;

        /* For ATAPI: Bit 5 is DMA ready, but without overlapped or interlaved DMA, it is
                      DF (drive fault). */
        case 0x7: /* Status */
            ide_irq(ide, 0, 0);
            ret = ide_status(ide, dev->ide[(ch ^ 1) & 1], ch);
            break;

        default:
            break;
    }

    ide_log("[%04X:%08X] ide_readb(%04X, %08X) = %02X\n", CS, cpu_state.pc, addr, priv, ret);

    return ret;
}

uint8_t
ide_read_alt_status(UNUSED(const uint16_t addr), void *priv)
{
    const ide_board_t *dev = (ide_board_t *) priv;

    const int     ch  = dev->cur_dev;
    ide_t *       ide = dev->ide[ch & 1];
    uint8_t       ret = 0xff;

    /* Per the Seagate ATA-3 specification:
       Reading the alternate status does *NOT* clear the IRQ. */
    if (!(addr & 0x0001))
        ret = ide_status(ide, dev->ide[(ch ^ 1) & 1], ch);

    // ide_log("[%04X:%08X] ide_read_alt_status(%04X, %08X) = %02X\n", CS, cpu_state.pc, addr, priv, ret);
    // ide_log("ide_read_alt_status(%04X, %08X) = %02X\n", CS, cpu_state.pc, addr, priv, ret);

    return ret;
}

uint16_t
ide_readw(uint16_t addr, void *priv)
{
    const ide_board_t *dev = (ide_board_t *) priv;
    const int          ch  = dev->cur_dev;
    ide_t *            ide = dev->ide[ch & 1];
    uint16_t           ret;

    switch (addr & 0x7) {
        default:
            ret = ide_readb(addr, priv) | (ide_readb(addr + 1, priv) << 8);
            break;
        case 0x0: /* Data */
            ide_controller_pio_wait(dev, 1);
            ret = ide_read_data(ide);
            break;
        case 0x7:
            ret = ide_readb(addr, priv) | 0xff00;
            break;
    }

#if defined(ENABLE_IDE_LOG) && (ENABLE_IDE_LOG == 2)
    ide_log("[%04X:%08X] ide_readw(%04X, %08X) = %04X\n", CS, cpu_state.pc, addr, priv, ret);
#endif
    return ret;
}

static uint32_t
ide_readl(uint16_t addr, void *priv)
{
    const ide_board_t *dev = (ide_board_t *) priv;
    const int          ch  = dev->cur_dev;
    ide_t *            ide = dev->ide[ch & 1];
    uint32_t           ret;

    switch (addr & 0x7) {
        case 0x0: /* Data */
            ide_controller_pio_wait(dev, dev->bit32 ? 2 : 1);
            ret = ide_read_data(ide);
            if (dev->bit32)
                ret |= (ide_read_data(ide) << 16);
            else
                ret |= (ide_readw(addr + 2, priv) << 16);
            break;
        case 0x6:
        case 0x7:
            ret = ide_readw(addr, priv) | 0xffff0000;
            break;
        default:
            ret = ide_readw(addr, priv) | (ide_readw(addr + 2, priv) << 16);
            break;
    }

#if defined(ENABLE_IDE_LOG) && (ENABLE_IDE_LOG == 2)
    ide_log("[%04X:%08X] ide_readl(%04X, %08X) = %04X\n", CS, cpu_state.pc, addr, priv, ret);
#endif
    return ret;
}

static void
ide_board_callback(void *priv)
{
    ide_board_t *dev = (ide_board_t *) priv;
    ide_t *ide;

    ide_log("ide_board_callback(%i)\n", dev->cur_dev >> 1);

    dev->cur_dev &= ~1;

    /* Reset the devices in reverse so if there's a slave without a master,
       its copy of the master's task file gets reset first. */
    for (int8_t i = 1; i >= 0; i--) {
        ide = dev->ide[i];
        if (ide->type == IDE_ATAPI) {
            ide->tf->atastat = 0;
            if (IDE_ATAPI_IS_EARLY)
                ide->tf->atastat |= DRDY_STAT | DSC_STAT;
        } else
            ide->tf->atastat = DRDY_STAT | DSC_STAT;

        ide->reset = 0;
    }

    ide = dev->ide[0];
    if (dev->diag) {
        dev->diag = 0;
        if ((ide->type != IDE_ATAPI) || IDE_ATAPI_IS_EARLY)
            ide_irq_raise(ide);
    }
}

static void
atapi_error_no_ready(ide_t *ide)
{
    ide->command = 0;
    ide->tf->atastat = ERR_STAT | DSC_STAT;
    ide->tf->error   = ABRT_ERR;
    ide->tf->pos     = 0;

    ide_irq_raise(ide);
}

static void
ide_callback(void *priv)
{
    ide_t *         ide = (ide_t *) priv;
    const ide_bm_t *bm  = ide_drive_board(ide)->bm;
    int             chk_chs;
    int             ret;
    uint8_t         err = 0x00;

    ide_log("ide_callback(%i): %02X\n", ide->channel, ide->command);

#if defined(PHYSICAL_STORAGE) && !defined(TEST)
    if (ide_is_fixed_hdd(ide) && ide_power[ide->channel].waking) {
        if (!(storage_physics_hdd_lines(ide->hdd_num) & STORAGE_DRDY)) {
            ide_set_callback(ide, 10000.0);
            return;
        }
        ide_power[ide->channel].waking = 0;
        ide_power[ide->channel].starting = 0;
        ide->tf->atastat = DRDY_STAT | DSC_STAT;
        ide_write_register(ide_drive_board(ide), ide->channel, 7, ide->command);
        return;
    }
#endif

    const uint8_t issued = ide->command;
    switch (ide->command) {
        case WIN_SEEK ... 0x7f:
            chk_chs = !ide->tf->lba;
            if (ide->type == IDE_ATAPI)
                atapi_error_no_ready(ide);
            else {
                /* The J-Bond PCI400C-A Phoenix BIOS implies that this command is supposed to
                   ignore the sector number. */
                if (chk_chs && ((ide->tf->cylinder >= ide->tracks) || (ide->tf->head >= ide->hpc)))
                    err = IDNF_ERR;
                else {
                    ide->tf->atastat = DRDY_STAT | DSC_STAT;
                    ide_irq_raise(ide);
                }
            }
            break;

        case WIN_RECAL ... 0x1f:
            if (ide->type == IDE_ATAPI)
                atapi_error_no_ready(ide);
            else {
                ide->tf->atastat = DRDY_STAT | DSC_STAT;
                ide_irq_raise(ide);
            }
            break;

        /* Initialize the Task File Registers as follows:
           Status = 00h, Error = 01h, Sector Count = 01h, Sector Number = 01h,
           Cylinder Low = 14h, Cylinder High = EBh and Drive/Head = 00h. */
        case WIN_SRST: /*ATAPI Device Reset */
            if (ide->type == IDE_ATAPI) {
                /* Reset the packet transfer flags as well as the signature.
                   NT 3.5 does not rewrite Features before its first INQUIRY;
                   a BIOS write-precompensation value must not select DMA. */
                ide->tf->features  = 0;
                ide->tf->error     = 1; /*Device passed*/

                ide->tf->secount   = 1;
                ide->tf->sector    = 1;

                ide_set_signature(ide);

                ide->tf->atastat = DRDY_STAT | DSC_STAT;

                if (ide->device_reset)
                    ide->device_reset(ide->sc);
                if (!IDE_ATAPI_IS_EARLY)
                    ide->tf->atastat = 0;

                ide_irq_raise(ide);

                if ((ide->type == IDE_ATAPI) && !IDE_ATAPI_IS_EARLY)
                    ide->service = 0;
            } else
                err = ABRT_ERR;
            break;

        case WIN_NOP:
        case WIN_STANDBYNOW1:
        case WIN_IDLENOW1:
        case WIN_SETIDLE1:
            ide->tf->atastat = DRDY_STAT | DSC_STAT;
            ide_irq_raise(ide);
            break;

        case WIN_FLUSH_CACHE:
            /* Also FLUSH CACHE EXT: the image reaches stable storage first.
               A failed host flush is logged but never aborts the command. */
            if (ide->type == IDE_ATAPI)
                err = ABRT_ERR;
            else {
                if ((ide->type == IDE_HDD) && (hdd_image_flush(ide->hdd_num) < 0))
                    ide_log("IDE %i: host flush of hard disk %i failed, ignored\n", ide->channel, ide->hdd_num);
                ide->tf->atastat = DRDY_STAT | DSC_STAT;
                ide_irq_raise(ide);
            }
            break;

        case WIN_CHECKPOWERMODE1:
        case WIN_SLEEP1:
            ide->tf->secount = 0xff;
            ide->tf->atastat = DRDY_STAT | DSC_STAT;
            ide_irq_raise(ide);
            break;

        case WIN_READ:
        case WIN_READ_NORETRY:
            ide_log("IDE(%d) read(%d,%d,%d)\n", ide->channel, ide->tf->cylinder, ide->tf->head, ide->tf->sector);
            if (ide->type == IDE_ATAPI) {
                ide_set_signature(ide);
                err = ABRT_ERR;
            } else if (ide_sector_range_invalid(ide))
                err = IDNF_ERR;
            else {
                if (ide->do_initial_read) {
                    ide->do_initial_read = 0;
                    ide->sector_pos      = 0;
                    if (!ide_async_read_finish(ide, &ret))
                        ret = ide_read_sectors(ide, ide_get_sector(ide),
                                             ide_sector_chunk(ide), ide->sector_buffer);
                } else if (ide->sector_pos >= 256) {
                    /* A 48-bit command past the 256 sectors the buffer holds. */
                    ide->sector_pos = 0;
                    ret = ide_read_sectors(ide, ide_get_sector(ide),
                                           ide_sector_chunk(ide), ide->sector_buffer);
                } else
                    ret = 0;

                memcpy(ide->buffer, &ide->sector_buffer[ide->sector_pos * 512], 512);

                ide->sector_pos++;

                ide->tf->pos = 0;
                ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
                if (ret < 0) {
                    ide_log("IDE %i: Read aborted (image read error)\n", ide->channel);
                    err = UNC_ERR;
                }

                ide_irq_raise(ide);

                ide_disk_activity(ide, 0, 1);
            }
            break;

        case WIN_READ_DMA:
        case WIN_READ_DMA_ALT:
            if ((ide->type == IDE_ATAPI) || ide_drive_board(ide)->force_ata3 || (bm == NULL)) {
                ide_log("IDE %i: DMA read aborted (bad device or board)\n", ide->channel);
                err = ABRT_ERR;
            } else if (ide_sector_range_invalid(ide)) {
                ide_log("IDE %i: DMA read aborted (SPECIFY failed)\n", ide->channel);
                err = IDNF_ERR;
            } else if (!bm->dma) {
                ide_log("IDE %i: DMA read aborted (no bus master)\n", ide->channel);
                err = ABRT_ERR;
            } else {
                /* Up to 256 sectors at a time through the buffer: a 48-bit
                   command can ask for 65536. */
                uint32_t remaining = ide_sector_count(ide);
                uint32_t sector    = (uint32_t) ide_get_sector(ide);
                int      first     = 1;

                ide->tf->pos = 0;

                while (remaining) {
                    const uint32_t n = (remaining > 256) ? 256 : remaining;

                    ide->sector_pos = n;

                    if (!first)
                        ret = ide_read_sectors(ide, sector, n, ide->sector_buffer);
                    else if (ide->do_initial_read) {
                        ide->do_initial_read = 0;
                        if (!ide_async_read_finish(ide, &ret))
                            ret = ide_read_sectors(ide, sector, n, ide->sector_buffer);
                    } else
                        ret = 0; /* Read before the host started the bus master. */

                    if (ret < 0) {
                        ide_log("IDE %i: DMA read aborted (image read error)\n", ide->channel);
                        err = UNC_ERR;
                        break;
                    }

                    ret = bm->dma(ide->sector_buffer, n * 512, (remaining - n) * 512, 0, bm->priv);
                    if ((ret == 2) && first) {
                        /* Bus master DMA disabled, simply wait for the host to enable DMA. */
                        ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
                        ide_set_callback(ide, 6.0 * IDE_TIME);
                        return;
                    } else if (!(ret & 1) || ((ret == 3) && (remaining > n))) {
                        /* Bus master DMA error, or the PRD table ended early: abort the command. */
                        ide_log("IDE %i: DMA read aborted (failed)\n", ide->channel);
                        err = ABRT_ERR;
                        break;
                    }

                    sector    += n;
                    remaining -= n;
                    first      = 0;
                }

                if (!err) {
                    /* DMA successful */
                    ide_log("IDE %i: DMA read successful\n", ide->channel);

                    ide->tf->atastat = DRDY_STAT | DSC_STAT;

                    ide_irq_raise(ide);
                    ide_disk_activity(ide, 0, 0);
                }
            }
            break;

        case WIN_READ_MULTIPLE:
            /* According to the official ATA reference:

               If the Read Multiple command is attempted before the Set Multiple Mode
               command  has  been  executed  or  when  Read  Multiple  commands  are
               disabled, the Read Multiple operation is rejected with an Aborted Com-
               mand error. */
            if ((ide->type == IDE_ATAPI) || !ide->blocksize)
                err = ABRT_ERR;
            else if (ide_sector_range_invalid(ide))
                err = IDNF_ERR;
            else {
                if (ide->do_initial_read) {
                    ide->do_initial_read = 0;
                    ide->sector_pos      = 0;
                    if (!ide_async_read_finish(ide, &ret))
                        ret = ide_read_sectors(ide, ide_get_sector(ide),
                                             ide_sector_chunk(ide), ide->sector_buffer);
                } else if (ide->sector_pos >= 256) {
                    /* A 48-bit command past the 256 sectors the buffer holds. */
                    ide->sector_pos = 0;
                    ret = ide_read_sectors(ide, ide_get_sector(ide),
                                           ide_sector_chunk(ide), ide->sector_buffer);
                } else {
                    ret = 0;
                }

                memcpy(ide->buffer, &ide->sector_buffer[ide->sector_pos * 512], 512);

                ide->sector_pos++;
                ide->tf->pos     = 0;

                ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
                if (ret < 0) {
                    ide_log("IDE %i: Read aborted (image read error)\n", ide->channel);
                    err = UNC_ERR;
                }
                if (!ide->blockcount)
                    ide_irq_raise(ide);
                ide->blockcount++;
                if (ide->blockcount >= ide->blocksize)
                    ide->blockcount = 0;
            }
            break;

        case WIN_WRITE:
        case WIN_WRITE_NORETRY:
#ifdef ENABLE_IDE_LOG
            off64_t sector = ide_get_sector(ide);
#endif
            if (ide->type == IDE_ATAPI)
                err = ABRT_ERR;
            else if (ide_sector_range_invalid(ide))
                err = IDNF_ERR;
            else {
                ide_disk_activity(ide, 1, 1);
                ret = ide_write_sectors(ide, ide_get_sector(ide), 1, (uint8_t *) ide->buffer);
                if (ide_sector_count_dec(ide)) {
                    ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
                    ide->tf->pos     = 0;
                    ide_next_sector(ide);
                } else {
                    ide->tf->atastat = DRDY_STAT | DSC_STAT;
                    ide_disk_activity(ide, 1, 0);
                    ide->command = WIN_INVALID;
                }
                if (ret < 0)
                    err = UNC_ERR;
                if (!err)
                    ide_irq_raise(ide);
            }
            ide_log("Write: %02X, %i, %08X, %" PRIi64 "\n", err, ide->hdd_num, ide->lba_addr, sector);
            break;

        case WIN_WRITE_DMA:
        case WIN_WRITE_DMA_ALT:
            if ((ide->type == IDE_ATAPI) || ide_drive_board(ide)->force_ata3 || (bm == NULL)) {
                ide_log("IDE %i: DMA write aborted (bad device type or board)\n", ide->channel);
                err = ABRT_ERR;
            } else if (ide_sector_range_invalid(ide)) {
                ide_log("IDE %i: DMA write aborted (SPECIFY failed)\n", ide->channel);
                err = IDNF_ERR;
            } else if (!bm->dma) {
                ide_log("IDE %i: DMA write aborted (no bus master)\n", ide->channel);
                err = ABRT_ERR;
            } else {
                /* Up to 256 sectors at a time through the buffer: a 48-bit
                   command can ask for 65536. */
                uint32_t remaining = ide_sector_count(ide);
                uint32_t sector    = (uint32_t) ide_get_sector(ide);
                int      first     = 1;

                while (remaining) {
                    const uint32_t n = (remaining > 256) ? 256 : remaining;

                    ide->sector_pos = n;

                    ret = bm->dma(ide->sector_buffer, n * 512, (remaining - n) * 512, 1, bm->priv);
                    if ((ret == 2) && first) {
                        /* Bus master DMA disabled, simply wait for the host to enable DMA. */
                        ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
                        ide_set_callback(ide, 6.0 * IDE_TIME);
                        return;
                    } else if (!(ret & 1) || ((ret == 3) && (remaining > n))) {
                        /* Bus master DMA error, or the PRD table ended early: abort the command. */
                        ide_log("IDE %i: DMA write aborted (failed)\n", ide->channel);
                        err = ABRT_ERR;
                        break;
                    }

                    ide_disk_activity(ide, 1, 1);
                    ret = ide_write_sectors(ide, sector, n, ide->sector_buffer);
                    if (ret < 0) {
                        ide_log("IDE %i: DMA write unsuccessful\n", ide->channel);
                        err = UNC_ERR;
                        break;
                    }

                    sector    += n;
                    remaining -= n;
                    first      = 0;
                }

                if (!err) {
                    ide_log("IDE %i: DMA write successful\n", ide->channel);

                    ide->tf->atastat = DRDY_STAT | DSC_STAT;

                    ide_irq_raise(ide);
                }
            }
            break;

        case WIN_WRITE_MULTIPLE:
            /* According to the official ATA reference:

               If the Read Multiple command is attempted before the Set Multiple Mode
               command  has  been  executed  or  when  Read  Multiple  commands  are
               disabled, the Read Multiple operation is rejected with an Aborted Com-
               mand error. */
            if ((ide->type == IDE_ATAPI) || !ide->blocksize)
                err = ABRT_ERR;
            else if (ide_sector_range_invalid(ide))
                err = IDNF_ERR;
            else {
                int raise_irq = 0;

                ret = ide_write_sectors(ide, ide_get_sector(ide), 1, (uint8_t *) ide->buffer);
                ide->blockcount++;
                if (ide->blockcount >= ide->blocksize || ide_sector_count(ide) == 1) {
                    ide->blockcount = 0;
                    raise_irq       = 1;
                }
                if (ide_sector_count_dec(ide)) {
                    ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
                    ide->tf->pos     = 0;
                    ide_next_sector(ide);
                } else {
                    ide->tf->atastat = DRDY_STAT | DSC_STAT;
                    ide_disk_activity(ide, 1, 0);
                    ide->command = WIN_INVALID;
                }
                if (ret < 0)
                    err = UNC_ERR;
                if (raise_irq && !err)
                    ide_irq_raise(ide);
            }
            break;

        case WIN_VERIFY:
        case WIN_VERIFY_ONCE:
            if (ide->type == IDE_ATAPI)
                err = ABRT_ERR;
            else if ((ide->cf || ide->lba48) ? ide_sector_range_invalid(ide) :
                     (!ide->tf->lba && (ide->cfg_spt == 0)))
                err = IDNF_ERR;
            else if (ide->cf && (ide_read_sectors(ide, ide_get_sector(ide),
                      ide->tf->secount ? ide->tf->secount : 256, ide->sector_buffer) < 0))
                err = UNC_ERR;
            else {
                ide->tf->pos     = 0;
                ide->tf->atastat = DRDY_STAT | DSC_STAT;
                ide_irq_raise(ide);
                ide_disk_activity(ide, 0, 1);
            }
            break;

        case WIN_FORMAT:
            if ((ide->type == IDE_ATAPI) || ide->cf)
                err = ABRT_ERR;
            else if (!ide->tf->lba && (ide->cfg_spt == 0))
                err = IDNF_ERR;
            else {
                ret = hdd_image_zero(ide->hdd_num, ide_get_sector_format(ide), ide->tf->secount);

                ide->tf->atastat = DRDY_STAT | DSC_STAT;
                if (ret < 0)
                    err = UNC_ERR;
                ide_irq_raise(ide);

                ide_disk_activity(ide, 1, 1);
            }
            break;

        case WIN_SPECIFY: /* Initialize Drive Parameters */
            if ((ide->type == IDE_ATAPI) || (ide->cf && !ide->tf->secount))
                err = ABRT_ERR;
            else {
                ide->cfg_spt = (ide->tf->secount == 0) ? 256 : ide->tf->secount;
                ide->cfg_hpc = ide->tf->head + 1;

                ide->params_specified = 1;

                ide->command = 0x00;
                ide->tf->atastat = DRDY_STAT | DSC_STAT;
                ide->tf->error   = 1;
                ide_irq_raise(ide);
            }
            break;

        case WIN_PIDENTIFY: /* Identify Packet Device */
            if (ide->type == IDE_ATAPI) {
                ide_identify(ide);
                ide->tf->pos     = 0;
                ide->tf->phase   = 2;
                ide->tf->error   = 0;
                ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
                ide_irq_raise(ide);
            } else
                err = ABRT_ERR;
            break;

        case WIN_SET_MULTIPLE_MODE:
            /* A sector count of 0 disables READ/WRITE MULTIPLE (ATA-2). */
            if (ide->cf ? (ide->tf->secount > IDE_CF_MAX_MULTIPLE ||
                          (ide->tf->secount & (ide->tf->secount - 1))) :
                         ((ide->type == IDE_ATAPI) || (ide->tf->secount == 1) ||
                          (ide->tf->secount > hdd[ide->hdd_num].max_multiple_block)))
                err = ABRT_ERR;
            else {
                ide->blocksize     = ide->tf->secount;
                ide->tf->atastat   = DRDY_STAT | DSC_STAT;

                ide_irq_raise(ide);
            }
            break;

        case WIN_SET_FEATURES:
            if ((ide->type == IDE_NONE) || !ide_set_features(ide))
                err = ABRT_ERR;
            else {
                ide->tf->atastat = DRDY_STAT | DSC_STAT;

                if (ide->type == IDE_ATAPI)
                    ide->tf->pos     = 0;

                ide_irq_raise(ide);
            }
            break;

        case WIN_READ_NATIVE_MAX:
            if (ide->cf) {
                ide->tf->lba = 1;
                ide->lba_addr = ide->cf->sectors - 1;
                ide_set_sector(ide, ide->cf->sectors - 1);
                ide->tf->atastat = DRDY_STAT | DSC_STAT;
                ide_irq_raise(ide);
            } else if ((ide->type == IDE_HDD) && ide->lba48) {
                /* READ NATIVE MAX ADDRESS EXT: the address in the current
                   and the HOB registers. */
                const uint64_t max = ide_hdd_sectors(ide) - 1;

                ide->tf->sector     = max & 0xff;
                ide->tf->cylinder   = (max >> 8) & 0xffff;
                ide->tf->hob_sector = (max >> 24) & 0xff;
                ide->tf->hob_lcyl   = (max >> 32) & 0xff;
                ide->tf->hob_hcyl   = (max >> 40) & 0xff;
                ide->tf->atastat    = DRDY_STAT | DSC_STAT;
                ide_irq_raise(ide);
            } else if (ide->type == IDE_HDD) {
                uint64_t snum = ide_hdd_sectors(ide);
                /* 28 bits reach no further, however big the drive. */
                if (ide->tf->lba && (snum > 0x10000000ULL))
                    snum = 0x10000000ULL;
                ide_set_sector(ide, (int64_t) snum - 1);
                ide->tf->atastat = DRDY_STAT | DSC_STAT;
                ide_irq_raise(ide);
            } else
                err = ABRT_ERR;
            break;

        case WIN_IDENTIFY: /* Identify Device */
            if (ide->type == IDE_HDD) {
                ide_identify(ide);
                ide->tf->pos     = 0;
                ide->tf->atastat = DRQ_STAT | DRDY_STAT | DSC_STAT;
                ide_irq_raise(ide);
            } else {
                ide_set_signature(ide);
                err = ABRT_ERR;
            }
            break;

        case WIN_PACKETCMD: /* ATAPI Packet */
#if defined(PHYSICAL_STORAGE) && !defined(TEST)
            /* Leave BSY asserted while the worker advances the disc.
             * This timer is in guest microseconds. Never sleep the CPU. */
            if (ide->type == IDE_ATAPI && storage_physics_atapi_pending(ide)) {
                ide_set_callback(ide, 5000.0);
                break;
            }
#endif
            if (ide->type == IDE_ATAPI)
                ide_atapi_callback(ide);
            else
                err = ABRT_ERR;
            break;

        case WIN_SMART:
            err = ide_smart_command(ide);
            break;

        default:
        case 0xff:
            err = ABRT_ERR;
            break;
    }

    if (err != 0x00) {
        if (ide->cf)
            ide->command = WIN_INVALID;
        ide->tf->atastat = DRDY_STAT | ERR_STAT | DSC_STAT;
        ide->tf->error   = err;

        ide->tf->pos    = 0;

        ide_irq_raise(ide);
    }
    if (ide_is_fixed_hdd(ide) && !(ide->tf->atastat & (BSY_STAT | DRQ_STAT)) && ide_media_command(issued)) {
        ide_power_t *p = &ide_power[ide->channel];
        if (p->standby_s || p->apm)
            ide_power_arm(p);
    }
}

uint8_t
ide_read_ali_75(void)
{
    const ide_t *ide0;
    const ide_t *ide1;
    int          ch0;
    int          ch1;
    uint8_t      ret = 0x00;

    ch0  = ide_boards[0]->cur_dev;
    ch1  = ide_boards[1]->cur_dev;
    ide0 = ide_drives[ch0];
    ide1 = ide_drives[ch1];

    if (ch1)
        ret |= 0x08;
    if (ch0)
        ret |= 0x04;
    if (ide1->irqstat)
        ret |= 0x02;
    if (ide0->irqstat)
        ret |= 0x01;

    return ret;
}

uint8_t
ide_read_ali_76(void)
{
    const ide_t  *ide0;
    const ide_t  *ide1;
    int           ch0;
    int           ch1;
    uint8_t       ret = 0x00;

    ch0  = ide_boards[0]->cur_dev;
    ch1  = ide_boards[1]->cur_dev;
    ide0 = ide_drives[ch0];
    ide1 = ide_drives[ch1];

    if (ide1->tf->atastat & BSY_STAT)
        ret |= 0x40;
    if (ide1->tf->atastat & DRQ_STAT)
        ret |= 0x20;
    if (ide1->tf->atastat & ERR_STAT)
        ret |= 0x10;
    if (ide0->tf->atastat & BSY_STAT)
        ret |= 0x04;
    if (ide0->tf->atastat & DRQ_STAT)
        ret |= 0x02;
    if (ide0->tf->atastat & ERR_STAT)
        ret |= 0x01;

    return ret;
}

void
ide_handlers(uint8_t board, int set)
{
    if (ide_boards[board] != NULL) {
        if (ide_boards[board]->base[0]) {
            io_handler(set, ide_boards[board]->base[0], 8,
                       ide_readb, ide_readw, ide_readl,
                       ide_writeb, ide_writew, ide_writel,
                       ide_boards[board]);
            ide_boards[board]->turbo_mapped = set;
            io_set_turbo(ide_boards[board]->base[0], set && ide_turbo);
        }

        if (ide_boards[board]->base[1]) {
            io_handler(set, ide_boards[board]->base[1], 2,
                       ide_read_alt_status, NULL, NULL,
                       ide_write_devctl, NULL, NULL,
                       ide_boards[board]);
       }
    }
}

void
ide_turbo_update(void)
{
    for (uint8_t board = 0; board < IDE_BUS_MAX; board++) {
        if ((ide_boards[board] != NULL) && ide_boards[board]->base[0] && ide_boards[board]->turbo_mapped)
            io_set_turbo(ide_boards[board]->base[0], ide_turbo);
    }
}

void
ide_set_base_addr(int board, int base, uint16_t port)
{
    ide_log("ide_set_base_addr(%i, %i, %04X)\n", board, base, port);

    if (ide_boards[board] != NULL)
        ide_boards[board]->base[base] = port;
}

void
ide_set_irq(int board, int irq)
{
    ide_log("ide_set_irq(%i, %i)\n", board, irq);

    if (ide_boards[board] != NULL)
        ide_boards[board]->irq = irq;
}

void
ide_set_pio_wait_ns(int board, double ns_per_word)
{
    if ((board >= 0) && (board < IDE_BUS_MAX) && (ide_boards[board] != NULL))
        ide_boards[board]->pio_wait_ns = (ns_per_word > 0.0) ? ns_per_word : 0.0;
}

void
ide_set_single_sector_gap_ns(int board, double ns_per_sector)
{
    if ((board >= 0) && (board < IDE_BUS_MAX) && (ide_boards[board] != NULL))
        ide_boards[board]->single_sector_gap_ns = (ns_per_sector > 0.0) ? ns_per_sector : 0.0;
}

static void
ide_clear_bus_master(int board)
{
    ide_bm_t *bm = ide_boards[board]->bm;

    if (bm != NULL) {
        free(bm);
        ide_boards[board]->bm = NULL;
    }
}

/* Whether an IDE board is already in use, so that an add-in controller can
   take the primary and secondary channels only where nothing else has. */
int
ide_board_claimed(int board)
{
    return (board >= 0) && (board < IDE_BUS_MAX) && (ide_boards[board] != NULL) && ide_boards[board]->inited;
}

/* The boards for the two channels of a PCI IDE card, given the mask of the
   boards already taken: the primary and secondary where neither is taken,
   as the machine's IDE, and otherwise the first pair from the tertiary and
   quaternary up with both boards free, so the card's channels stay
   together and share no board with another device. Where nothing else has
   the tertiary or quaternary this is those two, as such cards always had;
   where a sound card's IDE has the quaternary, the card takes the pair
   above it and the tertiary stays free. Returns 0 when no pair is free. */
int
ide_pci_card_boards(uint32_t taken, int boards[2])
{
    const int first = (taken & ((1 << 0) | (1 << 1))) ? 2 : 0;

    for (int board = first; board < IDE_BUS_MAX; board += 2) {
        if (!(taken & (3 << board))) {
            boards[0] = board;
            boards[1] = board + 1;
            return 1;
        }
    }

    return 0;
}

/*
   This so drives can be forced to ATA-3 (no DMA) for machines that hide the
   on-board PCI IDE controller (eg. Packard Bell PB640 and ASUS P/I-P54TP4XE),
   breaking DMA drivers unless this is done.
 */
extern void
ide_board_set_force_ata3(int board, int force_ata3)
{
    ide_log("ide_board_set_force_ata3(%i, %i)\n", board, force_ata3);

    if ((ide_boards[board] != NULL) && ide_boards[board]->inited)
        ide_boards[board]->force_ata3 = force_ata3;
}

/* The Promise Ultra66 (PDC20262) BIOS 2.00b18 interrupt handler ends by
   toggling the device-select bit of the drive/head register and reading
   the other device's status (FUN_15fd in U66 2.00b18), a workaround for
   the 20262's interrupt-clear erratum. On the real chip the toggle is
   harmless in context; in an emulator the interrupt lands between the
   IDENTIFY wait loop's status polls, the toggle selects the other
   (absent) device, and every following status read misses the drive
   that just asserted DRQ. Modelling the 20262 drive/head readback with
   the select bit inverted makes the handler's toggle write back the
   device that was already selected, which is the observed net effect
   on hardware. Only the 20262 boards get this. */
void
ide_board_set_pdc20262_quirk(int board, int on)
{
    ide_log("ide_board_set_pdc20262_quirk(%i, %i)\n", board, on);

    if ((ide_boards[board] != NULL) && ide_boards[board]->inited)
        ide_boards[board]->pdc20262_quirk = on;
}

static void ide_board_reset(int board);

static void
ide_board_close(int board)
{
    ide_t *dev;
    int    c;

    ide_log("ide_board_close(%i)\n", board);

    if (ide_boards[board] == NULL)
        return;

    ide_log("IDE: Closing board %i...\n", board);

    /* The ports must not reach the board after it is freed. */
    ide_handlers(board, 0);

    if (ide_boards[board]->inited) {
        timer_stop(&ide_boards[board]->timer);

        ide_clear_bus_master(board);
    }

    /* Close hard disk image files (if previously open) */
    for (uint8_t d = 0; d < 2; d++) {
        c = (board << 1) + d;

        if (ide_boards[board]->inited)
            ide_boards[board]->ide[d] = NULL;

        dev = ide_drives[c];

        if (dev != NULL) {
            timer_stop(&dev->timer);
            timer_stop(&ide_power[c].timer);
            ide_async_read_close(dev);

            if ((dev->type == IDE_HDD) && (dev->hdd_num != -1))
                hdd_image_close(dev->hdd_num);

            if (dev->type == IDE_ATAPI)
                dev->tf->atastat = DRDY_STAT | DSC_STAT;
            else if (!(dev->type & IDE_SHADOW) && (dev->tf != NULL)) {
                free(dev->tf);
                dev->tf = NULL;
            }

            if (dev->buffer) {
                free(dev->buffer);
                dev->buffer = NULL;
            }

            if (dev->sector_buffer) {
                free(dev->sector_buffer);
                dev->buffer = NULL;
            }

            free(dev);
            ide_drives[c] = NULL;
        }
    }

    free(ide_boards[board]);
    ide_boards[board] = NULL;
}

/* Power-on state of an attached drive. */
static void
ide_drive_setup(ide_t *dev)
{
    ide_allocate_buffer(dev);

    ide_set_signature(dev);

    dev->mdma_mode = (1 << ide_get_max(dev, TYPE_PIO));
    dev->tf->error = 1;
    if (dev->type != IDE_HDD)
        dev->cfg_spt = dev->cfg_hpc = 0;
    if (dev->type == IDE_HDD) {
        dev->blocksize = hdd[dev->hdd_num].max_multiple_block;

        /* Calculate the default heads and sectors. */
        uint32_t d_hpc    = dev->hpc;
        uint32_t d_spt    = dev->spt;

        if ((dev->hpc > 16) || (dev->spt > 63)) {
            /* HPC > 16, convert to 16 HPC. */
            if (dev->hpc > 16)
                d_hpc = 16;
            if (dev->spt > 63)
                d_spt = 63;
        }

        dev->cfg_spt = d_spt;
        dev->cfg_hpc = d_hpc;
    }

    dev->params_specified = 0;
}

static FILE *
ide_cf_open_image(const char *fn, int *wp, uint32_t *sectors)
{
    FILE *image = *wp ? NULL : plat_fopen64(fn, "rb+");

    if (!image) {
        image = plat_fopen64(fn, "rb");
        *wp = 1;
    }
    if (!image)
        return NULL;

    const off64_t size = fseeko64(image, 0, SEEK_END) == 0 ? ftello64(image) : -1;
    if ((size < 512) || (size / 512 > (1u << 28))) {
        fclose(image);
        return NULL;
    }
    *sectors = (uint32_t) (size / 512);
    return image;
}

int
ide_cf_image_valid(const char *fn)
{
    uint32_t sectors;
    int wp = 1;
    FILE *image = ide_cf_open_image(fn, &wp, &sectors);

    if (!image)
        return 0;
    fclose(image);
    return 1;
}

/*
 * Pick the default CHS geometry of a CompactFlash image: the one whose
 * whole cylinders cover the most of the image, so that a guest going by
 * cylinders, heads and sectors can reach every sector it can. An image
 * whose size divides into cylinders gets a geometry that covers all of it;
 * on a tie the geometry with the most heads, then sectors, wins, which
 * keeps 16 heads and 63 sectors for an image that is a multiple of them.
 */
static void
ide_cf_geometry(uint32_t sectors, uint32_t *tracks, uint32_t *hpc, uint32_t *spt)
{
    uint64_t best = 0;

    *tracks = 0;
    *hpc = *spt = 1;
    for (uint32_t h = 16; h >= 1; h--) {
        for (uint32_t s = 63; s >= 1; s--) {
            uint32_t c = sectors / (h * s);

            if (c > 16383)
                c = 16383;
            if (((uint64_t) c * h * s) > best) {
                best    = (uint64_t) c * h * s;
                *tracks = c;
                *hpc    = h;
                *spt    = s;
            }
        }
    }
}

/*
 * Heads and sectors per track from a FAT boot sector, if the sector is one.
 */
static int
ide_cf_bpb_geometry(const uint8_t *b, uint32_t *hpc, uint32_t *spt)
{
    const uint32_t bps = b[11] | (b[12] << 8);
    const uint32_t spc = b[13];

    if ((b[510] != 0x55) || (b[511] != 0xaa) || ((b[0] != 0xeb) && (b[0] != 0xe9)) ||
        (bps != 512) || !spc || (spc & (spc - 1)) || !b[16])
        return 0;
    *spt = b[24] | (b[25] << 8);
    *hpc = b[26] | (b[27] << 8);
    return 1;
}

/*
 * Pick the CHS geometry of a CompactFlash image. Its data was laid out by
 * the geometry the guest saw, so an image that holds a FAT volume or a
 * partition table keeps the geometry these record. A blank image gets one
 * that divides it, see ide_cf_geometry(); any other image, or one whose
 * recorded geometry is not one an ATA device can report, gets 16 heads and
 * 63 sectors per track, as before ide_cf_geometry() was added.
 */
static void
ide_cf_image_geometry(ide_cf_t *cf, ide_t *ide)
{
    const uint32_t sectors = cf->sectors;
    uint8_t        b[512];
    uint8_t        v[512];
    uint32_t       hpc  = 0;
    uint32_t       spt  = 0;
    int            used = 0;

    if (hdd_file_pread(cf->image, b, sizeof(b), 0) != 0)
        used = 1;
    else {
        for (int i = 0; i < 512; i++)
            used |= b[i];
    }

    if (!used) {
        ide_cf_geometry(sectors, &ide->tracks, &ide->hpc, &ide->spt);
        return;
    }

    if ((b[510] == 0x55) && (b[511] == 0xaa) && !ide_cf_bpb_geometry(b, &hpc, &spt)) {
        /* A partition table: the first partition's boot sector, or failing
           that, where the partition ends, which is on a cylinder boundary. */
        for (int i = 0; i < 4; i++) {
            const uint8_t *e     = b + 0x1be + (i * 16);
            const uint32_t start = e[8] | (e[9] << 8) | (e[10] << 16) | ((uint32_t) e[11] << 24);
            const uint32_t len   = e[12] | (e[13] << 8) | (e[14] << 16) | ((uint32_t) e[15] << 24);

            if ((e[0] & 0x7f) || !e[4] || !len || (start >= sectors))
                continue;
            if ((hdd_file_pread(cf->image, v, sizeof(v), (uint64_t) start * 512) == 0) &&
                ide_cf_bpb_geometry(v, &hpc, &spt))
                break;
            if (!hpc) {
                hpc = e[5] + 1;
                spt = e[6] & 0x3f;
            }
        }
    }

    if (!hpc || (hpc > 16) || !spt || (spt > 63) || (sectors < (hpc * spt))) {
        spt = sectors < 63 ? sectors : 63;
        hpc = sectors / spt;
        if (hpc > 16)
            hpc = 16;
    }

    const uint32_t cylinders = sectors / (hpc * spt);

    ide->tracks = cylinders > 16383 ? 16383 : cylinders;
    ide->hpc    = hpc;
    ide->spt    = spt;
}

ide_cf_t *
ide_cf_open(const char *fn, int wp, void (*irq)(int, void *), void *priv)
{
    ide_cf_t *cf = calloc(1, sizeof(*cf));

    if (!cf)
        return NULL;
    cf->image = ide_cf_open_image(fn, &wp, &cf->sectors);
    if (!cf->image) {
        free(cf);
        return NULL;
    }
    cf->wp = wp;
    cf->irq = irq;
    cf->priv = priv;
    cf->board.irq = -1;
    cf->board.force_ata3 = 1;
    timer_add(&cf->board.timer, ide_board_callback, &cf->board, 0);

    for (int i = 0; i < 2; i++) {
        ide_t *ide = &cf->drive[i];
        cf->board.ide[i] = ide;
        ide->cf = cf;
        ide->tf = &cf->taskfile[i];
        ide->channel = i;
        ide->hdd_num = -1;
        timer_add(&ide->timer, ide_callback, ide, 0);
        timer_add(&ide->irq_timer, ide_irq_timer, ide, 0);
    }

    ide_t *ide = &cf->drive[0];
    ide->type = IDE_HDD;
    ide_cf_image_geometry(cf, ide);
    ide_allocate_buffer(ide);
    ide->sector_buffer = calloc(256, 512);
    if (!ide->buffer || !ide->sector_buffer) {
        ide_cf_close(cf);
        return NULL;
    }

    uint32_t hash = 0x811c9dc5;
    for (const char *p = fn; *p; p++)
        hash = (hash ^ (uint8_t) *p) * 0x01000193;
    snprintf(cf->serial, sizeof(cf->serial), "86B0%08X", hash);
    ide_cf_reset(cf);
    return cf;
}

void
ide_cf_close(ide_cf_t *cf)
{
    timer_stop(&cf->board.timer);
    for (int i = 0; i < 2; i++)
        timer_stop(&cf->drive[i].timer);
    cf->irq(0, cf->priv);
    fclose(cf->image);
    free(cf->drive[0].buffer);
    free(cf->drive[0].sector_buffer);
    free(cf);
}

void
ide_cf_reset(ide_cf_t *cf)
{
    ide_board_t *board = &cf->board;
    ide_t *ide = &cf->drive[0];

    timer_stop(&board->timer);
    board->cur_dev = board->devctl = board->diag = 0;
    for (int i = 0; i < 2; i++) {
        ide_t *drive = &cf->drive[i];
        memset(drive->tf, 0, sizeof(*drive->tf));
        drive->selected = !i;
        dev_reset(drive);
        ide_reset_registers(drive);
    }
    ide->cfg_hpc = ide->hpc;
    ide->cfg_spt = ide->spt;
    ide->params_specified = ide->blocksize = ide->blockcount = 0;
    ide->mdma_mode = 1 << ide_get_max(ide, TYPE_PIO);
}

uint8_t
ide_cf_read(ide_cf_t *cf, int reg)
{
    ide_board_t *board = &cf->board;
    const ide_t *ide = board->ide[board->cur_dev];

    if ((reg < 0) || (board->cur_dev != 0))
        return 0xff;
    if ((ide->tf->atastat & BSY_STAT) && (reg != 7) && (reg != 14))
        return ide->tf->atastat;

    switch (reg) {
        case 8: case 9: return ide_readb(0, board);
        case 13: return ide_readb(1, board);
        case 14: return ide_read_alt_status(0, board);
        case 15: return 0xc2 | ((~ide->tf->head & 0x0f) << 2);
        default: return reg < 8 ? ide_readb(reg, board) : 0xff;
    }
}

void
ide_cf_write(ide_cf_t *cf, int reg, uint8_t val)
{
    ide_board_t *board = &cf->board;
    const ide_t *ide = board->ide[board->cur_dev];

    if (reg == 14) {
        if (val & 4)
            ide_irq_lower(&cf->drive[0]);
        ide_write_devctl(0, val, board);
    } else if (!(ide->tf->atastat & BSY_STAT) && (reg >= 0)) {
        switch (reg) {
            case 8: case 9: ide_writeb(0, val, board); break;
            case 13: ide_writeb(1, val, board); break;
            default:
                if (reg < 8)
                    ide_writeb(reg, val, board);
                break;
        }
    }
}

uint16_t
ide_cf_read_data(ide_cf_t *cf)
{
    return cf->board.cur_dev ? 0xffff : ide_readw(0, &cf->board);
}

void
ide_cf_write_data(ide_cf_t *cf, uint16_t val)
{
    if (!cf->board.cur_dev)
        ide_writew(0, val, &cf->board);
}

static void
ide_board_setup(const int board)
{
    const int min_ch = (board << 1);
    const int max_ch = min_ch + 1;
    int       c;
    int       d;

    ide_log("IDE: board %i: loading disks...\n", board);
    for (d = 0; d < 2; d++) {
        c = (board << 1) + d;
        ide_zero(c);
    }

    c = 0;
    for (d = 0; d < HDD_NUM; d++) {
        const int lpt      = ide_lpt_port[board];
        const int is_ide   = lpt ? (hdd[d].bus_type == HDD_BUS_LPT) : (hdd[d].bus_type == HDD_BUS_IDE);
        const int ch       = lpt ? min_ch : hdd[d].ide_channel;

        const int valid_ch = lpt ? (hdd[d].channel == (lpt - 1)) : ((ch >= min_ch) && (ch <= max_ch));

        if (is_ide && valid_ch) {
            ide_log("Found IDE hard disk on channel %i\n", ch);
            loadhd(ide_drives[ch], d, hdd[d].fn);
            if (ide_drives[ch]->sector_buffer == NULL)
                ide_drives[ch]->sector_buffer = (uint8_t *) calloc(1, 256 * 512);
            if (ide_drives[ch]->type == IDE_HDD)
                ide_async_read_init(ide_drives[ch]);
            if (++c >= 2)
                break;
        }
    }
    ide_log("IDE: board %i: done, loaded %d disks.\n", board, c);

    for (d = 0; d < 2; d++) {
        c          = (board << 1) + d;
        ide_t *dev = ide_drives[c];

        if (dev->type == IDE_NONE)
            continue;

        ide_drive_setup(dev);
    }
}

static void
ide_board_init_ex(int board, int irq, int base_main, int side_main, int type, int bus, uint32_t hdd_load_flags)
{
    ide_log("ide_board_init(%i, %i, %04X, %04X, %i, %i)\n", board, irq, base_main, side_main, type, bus);

    if ((ide_boards[board] != NULL) && ide_boards[board]->inited)
        return;

    ide_log("IDE: Initializing board %i...\n", board);

    if (ide_boards[board] == NULL)
        ide_boards[board] = (ide_board_t *) calloc(1, sizeof(ide_board_t));

    ide_boards[board]->irq            = irq;
    ide_boards[board]->cur_dev        = board << 1;
    ide_boards[board]->hdd_load_flags = hdd_load_flags;
    if (type & 6)
        ide_boards[board]->bit32 = 1;
    ide_boards[board]->base[0] = base_main;
    ide_boards[board]->base[1] = side_main;

    if (!(bus & DEVICE_MCA))
        ide_set_handlers(board);

    timer_add(&ide_boards[board]->timer, ide_board_callback, ide_boards[board], 0);

    ide_board_setup(board);

    ide_boards[board]->inited = 1;
}

static void
ide_board_init(int board, int irq, int base_main, int side_main, int type, int bus)
{
    ide_board_init_ex(board, irq, base_main, side_main, type, bus, 0);
}

/* Needed for ESS ES1688/968 PnP. */
void
ide_pnp_config_changed_1addr(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    intptr_t board = (intptr_t) priv;

    if (ld)
        return;

    if (ide_boards[board]->base[0] || ide_boards[board]->base[1]) {
        ide_remove_handlers(board);
        ide_boards[board]->base[0] = ide_boards[board]->base[1] = 0;
    }

    ide_boards[board]->irq = -1;

    if (config->activate) {
        ide_boards[board]->base[0] = (config->io[0].base != ISAPNP_IO_DISABLED) ?
                                     config->io[0].base : 0x0000;
        ide_boards[board]->base[1] = (config->io[0].base != ISAPNP_IO_DISABLED) ?
                                     (config->io[0].base + 0x0206) : 0x0000;

        if (ide_boards[board]->base[0] && ide_boards[board]->base[1])
            ide_set_handlers(board);

        if (config->irq[0].irq != ISAPNP_IRQ_DISABLED)
            ide_boards[board]->irq = config->irq[0].irq;
    }
}

/* OPTi 931 PnP ROM flips the main and side IDE I/O port ranges */
void
ide_pnp_config_changed_opti931(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    intptr_t board = (intptr_t) priv;

    if (ld)
        return;

    if (ide_boards[board]->base[0] || ide_boards[board]->base[1]) {
        ide_remove_handlers(board);
        ide_boards[board]->base[0] = ide_boards[board]->base[1] = 0;
    }

    ide_boards[board]->irq = -1;

    if (config->activate) {
        ide_boards[board]->base[1] = (config->io[0].base != ISAPNP_IO_DISABLED) ?
                                     config->io[0].base : 0x0000;
        ide_boards[board]->base[0] = (config->io[1].base != ISAPNP_IO_DISABLED) ?
                                     config->io[1].base : 0x0000;

        if (ide_boards[board]->base[0] && ide_boards[board]->base[1])
            ide_set_handlers(board);

        if (config->irq[0].irq != ISAPNP_IRQ_DISABLED)
            ide_boards[board]->irq = config->irq[0].irq;
    }
}

void
ide_pnp_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    intptr_t board = (intptr_t) priv;

    if (ld)
        return;

    if (ide_boards[board]->base[0] || ide_boards[board]->base[1]) {
        ide_remove_handlers(board);
        ide_boards[board]->base[0] = ide_boards[board]->base[1] = 0;
    }

    ide_boards[board]->irq = -1;

    if (config->activate) {
        ide_boards[board]->base[0] = (config->io[0].base != ISAPNP_IO_DISABLED) ?
                                     config->io[0].base : 0x0000;
        ide_boards[board]->base[1] = (config->io[1].base != ISAPNP_IO_DISABLED) ?
                                     config->io[1].base : 0x0000;

        if (ide_boards[board]->base[0] && ide_boards[board]->base[1])
            ide_set_handlers(board);

        if (config->irq[0].irq != ISAPNP_IRQ_DISABLED)
            ide_boards[board]->irq = config->irq[0].irq;
    }
}

static void *
ide_sec_init(const device_t *info)
{
    /* Don't claim this channel again if it was already claimed. */
    if (ide_boards[1])
        return (NULL);

    ide_board_init(1, HDC_SECONDARY_IRQ, HDC_SECONDARY_BASE, HDC_SECONDARY_SIDE, info->local, info->flags);

    return (ide_boards[1]);
}

/* Reset a standalone IDE unit. */
static void
ide_sec_reset(UNUSED(void *priv))
{
    if (ide_boards[1] != NULL)
        ide_board_reset(1);
}

/* Close a standalone IDE unit. */
static void
ide_sec_close(UNUSED(void *priv))
{
    ide_board_close(1);
}

static void *
ide_ter_init(const device_t *info)
{
    /* Don't claim this channel again if it was already claimed. */
    if (ide_boards[2])
        return (NULL);

    int irq;
    if (info->local)
        irq = -2;
    else
        irq = device_get_config_int("irq");

    if (irq < 0) {
        ide_board_init(2, -1, 0, 0, 0, 0);
        if (irq == -1)
            isapnp_add_card(ide_ter_pnp_rom, sizeof(ide_ter_pnp_rom),
                            ide_pnp_config_changed, NULL, NULL, NULL, (void *) 2);
    } else
        ide_board_init(2, irq, HDC_TERTIARY_BASE, HDC_TERTIARY_SIDE, 0, 0);

    return (ide_boards[2]);
}

/* Reset a standalone IDE unit. */
static void
ide_ter_reset(UNUSED(void *priv))
{
    if (ide_boards[2] != NULL)
        ide_board_reset(2);
}

/* Close a standalone IDE unit. */
static void
ide_ter_close(UNUSED(void *priv))
{
    ide_board_close(2);
}

static void *
ide_qua_init(const device_t *info)
{
    /* Don't claim this channel again if it was already claimed. */
    if (ide_boards[3])
        return (NULL);

    int irq;
    if (info->local)
        irq = -2;
    else
        irq = device_get_config_int("irq");

    if (irq < 0) {
        ide_board_init(3, -1, 0, 0, 0, 0);
        if (irq == -1)
            isapnp_add_card(ide_qua_pnp_rom, sizeof(ide_qua_pnp_rom),
                            ide_pnp_config_changed, NULL, NULL, NULL, (void *) 3);
    } else
        ide_board_init(3, irq, HDC_QUATERNARY_BASE, HDC_QUATERNARY_SIDE, 0, 0);

    return (ide_boards[3]);
}

/* Reset a standalone IDE unit. */
static void
ide_qua_reset(UNUSED(void *priv))
{
    if (ide_boards[3] != NULL)
        ide_board_reset(3);
}

/* Close a standalone IDE unit. */
static void
ide_qua_close(UNUSED(void *priv))
{
    ide_board_close(3);
}

void *
ide_xtide_init(void)
{
    ide_board_init(0, -1, 0, 0, 0, 0);
    ide_xtide_set_is_jride(0);

    return ide_boards[0];
}

void
ide_xtide_close(void)
{
    ide_board_close(0);
}

/* A board of the NEC PC-98 onboard IDE interface (hdc_ide_pc98.c): no I/O
   ports of its own (the interface decodes its banked task file and calls
   ide_readb() and the others) and no IRQ of its own (both banks share one
   line, which the interface drives from ide_board_set_intrq_callback()). The
   interface is PIO only, so force_ata3 only makes sure nothing reports DMA. */
void *
ide_pc98_init(int board, uint32_t flags)
{
    if ((board < 0) || (board >= 2) || ide_board_claimed(board))
        return NULL;

    const uint32_t hdd_load_flags = (flags & IDE_PC98_256B_MODE) ? HDD_LOAD_PC98_IDE_256B : 0;

    ide_board_init_ex(board, -1, 0, 0, 0, 0, hdd_load_flags);
    ide_board_set_force_ata3(board, 1);

    return ide_boards[board];
}

/* A hardware reset of a PC-98 onboard IDE bank's drives, at power-on or on a
   restart (hdc_ide_pc98.c): beyond ide_board_reset(), the drives post the
   power-on diagnostic code (error register 01h), which the IDE BIOS checks
   before it takes a drive, and drop the geometry and READ/WRITE MULTIPLE
   block size the last program set. */
void
ide_pc98_reset(int board)
{
    if ((board < 0) || (board >= 2) || (ide_boards[board] == NULL))
        return;

    ide_board_reset(board);

    for (int d = board << 1; d < ((board << 1) + 2); d++) {
        ide_t *ide = ide_drives[d];

        if ((ide == NULL) || (ide->type == IDE_NONE) || (ide->type & IDE_SHADOW))
            continue;

        ide_reset_registers(ide);
        if (ide->type == IDE_HDD) {
            ide->cfg_hpc          = ide->hpc;
            ide->cfg_spt          = ide->spt;
            ide->params_specified = 0;
            ide->blocksize        = 0;
            ide->blockcount       = 0;
        }
    }
}

void
ide_pc98_close(int board)
{
    if ((board >= 0) && (board < 2))
        ide_board_close(board);
}


/* The board of the parallel port to IDE bridge on LPT port (0-based),
   counted down from the last: no I/O ports and no IRQ, and the bridge calls
   ide_readb() and the others on it. Its master is the hard disk the user
   put on that port (bus LPT). */
static int
ide_lpt_board(int port)
{
    return IDE_BUS_MAX - 1 - port;
}

void *
ide_lpt_init(int port)
{
    const int board = ide_lpt_board(port);

    if ((port < 0) || (port >= PARALLEL_MAX) || ide_board_claimed(board))
        return NULL;

    ide_lpt_port[board] = port + 1;
    ide_board_init(board, -1, 0, 0, 0, 0);

    return ide_boards[board];
}

/* The IDE channel of the master on the LPT board of the port: where an
   ATAPI CD-ROM drive behind a bridge on that port attaches. */
int
ide_lpt_channel(int port)
{
    return ide_lpt_board(port) << 1;
}

/* The bridge's handler of INTRQ changes on the LPT board of the port. */
void
ide_lpt_set_irq(int port, void (*lpt_irq)(int set, void *priv), void *priv)
{
    ide_board_t *dev;

    if ((port < 0) || (port >= PARALLEL_MAX))
        return;

    dev = ide_boards[ide_lpt_board(port)];
    if (dev != NULL) {
        dev->lpt_irq  = lpt_irq;
        dev->lpt_priv = priv;
    }
}

/* The INTRQ line of the drive selected on the LPT board, as nIEN gates it. */
int
ide_lpt_intrq(int port)
{
    const ide_board_t *dev;
    const ide_t       *ide;

    if ((port < 0) || (port >= PARALLEL_MAX))
        return 0;

    dev = ide_boards[ide_lpt_board(port)];
    if (dev == NULL)
        return 0;

    ide = ide_drives[dev->cur_dev];
    return (ide != NULL) && !(dev->devctl & 2) && ide->irqstat;
}

void
ide_lpt_close(int port)
{
    if ((port >= 0) && (port < PARALLEL_MAX)) {
        ide_board_close(ide_lpt_board(port));
        ide_lpt_port[ide_lpt_board(port)] = 0;
    }
}

void
ide_xtide_set_is_jride(int is_jride)
{
    for (int channel = 0; channel < 2; channel++) {
        ide_t *ide = ide_drives[channel];

        if (ide != NULL)
            ide->is_jride = is_jride;
    }
}

void
ide_set_bus_master(int board,
                   int (*dma)(uint8_t *data, int transfer_length, int total_length, int out, void *priv),
                   void (*set_irq)(uint8_t status, void *priv), void *priv)
{
    ide_bm_t *bm;

    if (ide_boards[board]->bm == NULL) {
        bm = (ide_bm_t *) calloc(1, sizeof(ide_bm_t));
        ide_boards[board]->bm = bm;
    } else
        bm = ide_boards[board]->bm;

    bm->dma     = dma;
    bm->set_irq = set_irq;
    bm->priv    = priv;
}

/* The boards one generic IDE unit brought up, so that it resets and closes
   those and no others: another controller may have claimed one first. */
typedef struct ide_unit_t {
    uint32_t boards; /* mask */
} ide_unit_t;

/* A generic unit whose boards are given in bits 16-27 of local. */
#define IDE_UNIT_BOARD_MASK 0x100

/* The boards of a generic unit: local 0-5 the primary (and secondary),
   8-0x0d the tertiary (and quaternary), bit 0 being the second board; or
   the mask in bits 16-27, for a PCI card's boards (ide_pci_boards_init()). */
static uint32_t
ide_unit_boards(const device_t *info)
{
    if (info->local & IDE_UNIT_BOARD_MASK)
        return (info->local >> 16) & 0xfff;

    const int first = (int) (((info->local & 0xff) >> 3) << 1);

    return (1 << first) | ((info->local & 1) ? (1 << (first + 1)) : 0);
}

static void *
ide_init(const device_t *info)
{
    ide_unit_t    *unit   = (ide_unit_t *) calloc(1, sizeof(ide_unit_t));
    const uint32_t boards = ide_unit_boards(info);

    ide_log("Initializing IDE...\n");

    for (int board = 0; board < IDE_BUS_MAX; board++) {
        if (!(boards & (1 << board)) || ide_board_claimed(board))
            continue;

        if (board == 0)
            ide_board_init(0, HDC_PRIMARY_IRQ, HDC_PRIMARY_BASE, HDC_PRIMARY_SIDE, info->local, info->flags);
        else if (board == 1)
            ide_board_init(1, HDC_SECONDARY_IRQ, HDC_SECONDARY_BASE, HDC_SECONDARY_SIDE, info->local, info->flags);
        else
            ide_board_init(board, -1, 0, 0, info->local, info->flags);

        unit->boards |= 1 << board;
    }

    return unit;
}

static void ide_reset(void *priv);
static void ide_close(void *priv);

static const device_t ide_pci_boards_device = {
    .name          = "PCI IDE Controller (Card Channels)",
    .internal_name = "ide_pci_boards",
    .flags         = DEVICE_PCI,
    .local         = IDE_UNIT_BOARD_MASK | 0x05,
    .init          = ide_init,
    .close         = ide_close,
    .reset         = ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* Boards with no legacy resources, for a PCI card's channels: boards is a
   mask of those above the secondary. */
void
ide_pci_boards_init(uint32_t boards)
{
    if (boards != 0)
        device_add_params(&ide_pci_boards_device, (void *) (uintptr_t) ((boards & 0xffc) << 16));
}

static void
ide_drive_reset(int d)
{
    ide_log("Resetting IDE drive %i...\n", d);

    ide_async_read_discard(ide_drives[d]);

    if ((d & 1) && (ide_drives[d]->type == IDE_NONE) && (ide_drives[d ^ 1]->type != IDE_NONE)) {
        ide_drives[d]->type = ide_drives[d ^ 1]->type | IDE_SHADOW;
        free(ide_drives[d]->tf);
        ide_drives[d]->tf = ide_drives[d ^ 1]->tf;
    } else
        ide_drives[d]->tf->atastat  = DRDY_STAT | DSC_STAT;

    ide_drives[d]->channel      = d;
    ide_drives[d]->service      = 0;
    ide_drives[d]->lba48        = 0;
    ide_drives[d]->lba48_oor    = 0;
    ide_drives[d]->board        = d >> 1;
    ide_drives[d]->selected     = !(d & 1);
    timer_stop(&ide_drives[d]->timer);
    ide_power_reset(ide_drives[d]);

    if (ide_boards[d >> 1]) {
        ide_boards[d >> 1]->cur_dev = d & ~1;
        timer_stop(&ide_boards[d >> 1]->timer);
    }

    ide_set_signature(ide_drives[d]);

    if (ide_drives[d]->sector_buffer)
        memset(ide_drives[d]->sector_buffer, 0, 256 * 512);

    if (ide_drives[d]->buffer)
        memset(ide_drives[d]->buffer, 0, 65536 * sizeof(uint16_t));
}

/* The board's INTRQ, as nIEN gates it, goes to this callback instead of the
   PIC (NULL restores the PIC). For a controller that wires several boards'
   INTRQs to one edge-triggered IRQ line: it must OR them itself, since the
   PIC's edge path clears the request when any one source lowers it. */
void
ide_board_set_intrq_callback(int board, void (*cb)(int set, void *priv), void *priv)
{
    if ((board >= 0) && (board < IDE_BUS_MAX) && (ide_boards[board] != NULL)) {
        ide_boards[board]->intrq_cb   = cb;
        ide_boards[board]->intrq_priv = priv;
    }
}

static void
ide_board_reset(int board)
{
    int min;
    int max;

    ide_log("Resetting IDE board %i...\n", board);

    timer_stop(&ide_boards[board]->timer);

    min = (board << 1);
    max = min + 2;

    for (int d = min; d < max; d++)
        ide_drive_reset(d);
}

void
ide_drives_set_shadow(void)
{
    for (uint8_t d = 0; d < IDE_NUM; d++) {
        if (ide_drives[d] == NULL)
            continue;

        if ((d & 1) && (ide_drives[d]->type == IDE_NONE) && (ide_drives[d ^ 1]->type != IDE_NONE)) {
            ide_drives[d]->type = ide_drives[d ^ 1]->type | IDE_SHADOW;
            if (ide_drives[d]->tf != NULL)
                free(ide_drives[d]->tf);
            ide_drives[d]->tf = ide_drives[d ^ 1]->tf;
        }
    }
}

/* Reset a standalone IDE unit. */
static void
ide_reset(void *priv)
{
    const ide_unit_t *unit = (ide_unit_t *) priv;

    ide_log("Resetting IDE...\n");

    for (int i = 0; i < IDE_BUS_MAX; i++) {
        if ((unit->boards & (1 << i)) && (ide_boards[i] != NULL))
            ide_board_reset(i);
    }
}

/* Close a standalone IDE unit. */
static void
ide_close(void *priv)
{
    ide_unit_t *unit = (ide_unit_t *) priv;

    ide_log("Closing IDE...\n");

    for (int i = 0; i < IDE_BUS_MAX; i++) {
        if ((unit->boards & (1 << i)) && (ide_boards[i] != NULL)) {
            ide_board_close(i);
            ide_boards[i] = NULL;
        }
    }

    free(unit);
}

/* The boards a generic IDE unit claims. */
uint32_t
ide_boards_generic(const device_t *dev)
{
    if (dev->init == ide_sec_init)
        return 1 << 1;
    else if (dev->init == ide_ter_init)
        return 1 << 2;
    else if (dev->init == ide_qua_init)
        return 1 << 3;
    else if (dev->init == ide_init)
        return ide_unit_boards(dev);

    return 0;
}

uint32_t
ide_boards_primary(UNUSED(const device_t *dev))
{
    return 1 << 0;
}

uint32_t
ide_boards_pri_sec(UNUSED(const device_t *dev))
{
    return (1 << 0) | (1 << 1);
}

uint32_t
ide_boards_ter_qua(UNUSED(const device_t *dev))
{
    return (1 << 2) | (1 << 3);
}

uint32_t
ide_boards_quaternary(UNUSED(const device_t *dev))
{
    return 1 << 3;
}

uint32_t
ide_boards_pci_card(UNUSED(const device_t *dev))
{
    return IDE_BOARDS_PCI_CARD;
}

/* The boards a device claims, read with its instance's configuration. */
static uint32_t
ide_plan_boards(const device_t *dev, int inst)
{
    uint32_t boards = 0;

    if ((dev != NULL) && (dev->ide_boards != NULL)) {
        device_context_inst(dev, inst);
        boards = dev->ide_boards(dev);
        device_context_restore();
    }

    return boards;
}

typedef struct ide_plan_t {
    ide_owner_t    *owners;
    bool            taken[IDE_BUS_MAX];
    ide_conflict_t *conflicts;
    int            *conflict_count;
} ide_plan_t;

/* The first to claim a board has it: a later claim on it gets nothing, and
   is noted as a conflict. The chipset's own IDE (dev NULL) losing a board
   to a chip on the same board is no conflict: they are one onboard IDE. */
static void
ide_plan_claim(ide_plan_t *plan, uint32_t boards, const device_t *dev, int inst, int onboard)
{
    uint32_t lost = 0;
    int      none = 0;

    if (boards & IDE_BOARDS_PCI_CARD) {
        uint32_t mask = 0;
        int      card[2];

        for (int board = 0; board < IDE_BUS_MAX; board++)
            mask |= plan->taken[board] ? (1 << board) : 0;
        boards = ide_pci_card_boards(mask, card) ? ((1 << card[0]) | (1 << card[1])) : 0;
        none   = (boards == 0);
    }

    for (int board = 0; board < IDE_BUS_MAX; board++) {
        if (!(boards & (1 << board)))
            continue;

        if (plan->taken[board])
            lost |= 1 << board;
        else {
            plan->taken[board]           = true;
            plan->owners[board].device   = dev;
            plan->owners[board].instance = inst;
            plan->owners[board].onboard  = onboard;
        }
    }

    if ((lost || none) && (dev != NULL) && (plan->conflicts != NULL) && (*plan->conflict_count < IDE_CONFLICTS_MAX)) {
        ide_conflict_t *c = &plan->conflicts[(*plan->conflict_count)++];

        c->device   = dev;
        c->instance = inst;
        c->onboard  = onboard;
        c->lost     = lost;
    }
}

int
ide_plan(ide_owner_t owners[IDE_BUS_MAX], int mach, const int hdc[], const int snd[],
         ide_conflict_t conflicts[IDE_CONFLICTS_MAX], int *conflict_count)
{
    const machine_t *m     = &machines[mach];
    int              shown = IDE_BUS_SHOWN_MIN;
    int              none  = 0;
    ide_plan_t       plan  = { .owners = owners, .conflicts = conflicts,
                               .conflict_count = (conflict_count != NULL) ? conflict_count : &none };

    memset(owners, 0, IDE_BUS_MAX * sizeof(ide_owner_t));
    *plan.conflict_count = 0;

    /* The machine starts first: a chip of its own, then the chipset's IDE on
       the boards the machine has. Some old machines bring theirs up only
       with the Internal controller selected. A non-QUAD machine still has
       its primary/secondary IDE brought up by its chipset device (e.g. the
       UMC UM8886AF on the PCChips M919/M915i, which adds its own IDE unit
       during machine init), so the plan must claim those boards for the
       machine too; otherwise a PCI IDE card is planned onto the very
       primary/secondary pair the chipset already owns, and the card's
       channels end up wired to the onboard drives. */
    if ((m->flags & MACHINE_IDE_QUAD) &&
        (!(m->flags & MACHINE_IDE_INTERNAL) || (hdc[0] == HDC_INTERNAL))) {
        ide_plan_claim(&plan, ide_plan_boards(m->hdc_device, 1), m->hdc_device, 1, 1);
        for (int board = 0; board < 4; board++) {
            if (m->flags & (MACHINE_IDE_PRI << board))
                ide_plan_claim(&plan, 1 << board, NULL, 0, 1);
        }
    } else if ((m->flags & MACHINE_IDE_DUAL) &&
               (!(m->flags & MACHINE_IDE_INTERNAL) || (hdc[0] == HDC_INTERNAL))) {
        for (int board = 0; board < 2; board++) {
            if (m->flags & (MACHINE_IDE_PRI << board))
                ide_plan_claim(&plan, 1 << board, NULL, 0, 1);
        }
    }
    if ((snd[0] == SOUND_INTERNAL) && (m->snd_device != NULL))
        ide_plan_claim(&plan, ide_plan_boards(m->snd_device, 1), m->snd_device, 1, 1);

    /* Then the sound cards, and the disk controllers with boards of their
       own; a PCI card that can take any pair (IDE_BOARDS_PCI_CARD) comes
       last, so a card that can only use the legacy ports has them. */
    for (int i = 0; i < SOUND_CARD_MAX; i++) {
        if (snd[i] > SOUND_INTERNAL) {
            const device_t *dev = sound_card_getdevice(snd[i]);

            ide_plan_claim(&plan, ide_plan_boards(dev, i + 1), dev, i + 1, 0);
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < HDC_MAX; i++) {
            if (hdc[i] > HDC_INTERNAL) {
                const device_t *dev    = hdc_get_device(hdc[i]);
                const uint32_t  boards = ide_plan_boards(dev, i + 1);

                if (!!(boards & IDE_BOARDS_PCI_CARD) == pass)
                    ide_plan_claim(&plan, boards, dev, i + 1, 0);
            }
        }
    }

    for (int board = 0; board < IDE_BUS_MAX; board++) {
        if (plan.taken[board] && (board >= shown))
            shown = board + 1;
    }

    /* Last, the bridge of each hard disk on a parallel port, on a board of
       its own that is not offered for IDE drives. */
    for (int i = 0; i < PARALLEL_MAX; i++) {
        for (int c = 0; c < HDD_NUM; c++) {
            if (lpt_ports[i].enabled && hdd_is_valid(c) &&
                (hdd[c].bus_type == HDD_BUS_LPT) && (hdd[c].channel == i)) {
                ide_plan_claim(&plan, 1 << ide_lpt_board(i),
                               hdd_lpt_bridge_device(hdd[c].lpt_bridge),
                               i + 1, 0);
                break;
            }
        }
        for (int c = 0; c < RDISK_NUM; c++) {
            if (lpt_ports[i].enabled && (rdisk_drives[c].bus_type == RDISK_BUS_LPT) &&
                (rdisk_drives[c].res == i) && (rdisk_drives[c].lpt_bridge != HDD_LPT_EPAT)) {
                ide_plan_claim(&plan, 1 << ide_lpt_board(i),
                               hdd_lpt_bridge_device(rdisk_drives[c].lpt_bridge),
                               i + 1, 0);
                break;
            }
        }
        for (int c = 0; c < CDROM_NUM; c++) {
            if (lpt_ports[i].enabled && (cdrom[c].bus_type == CDROM_BUS_LPT) &&
                (cdrom[c].res == i) && (cdrom[c].lpt_bridge != HDD_LPT_BPCK)) {
                ide_plan_claim(&plan, 1 << ide_lpt_board(i),
                               hdd_lpt_bridge_device(cdrom[c].lpt_bridge),
                               i + 1, 0);
                break;
            }
        }
    }

    return shown;
}

/* Whether an IDE channel (board << 1 | dev) is usable on the controller that
   owns its board. Unowned boards are not usable; a device without
   ide_channels() allows both channels on every board it owns. */
int
ide_channel_usable(const ide_owner_t owners[IDE_BUS_MAX], int count, int channel)
{
    const int board = channel >> 1;

    if ((channel < 0) || (board >= count) || (board >= IDE_BUS_MAX))
        return 0;

    const ide_owner_t *owner = &owners[board];
    if (!owner->onboard && (owner->device == NULL))
        return 0;

    if ((owner->device != NULL) && (owner->device->ide_channels != NULL)) {
        device_context_inst(owner->device, owner->instance);
        const uint32_t mask = owner->device->ide_channels(owner->device);
        device_context_restore();
        return (mask & (1u << channel)) != 0;
    }

    return 1;
}

/* Whether the boards the machine brought up are the ones the plan gives,
   which the settings show: a device that claims a board without saying
   so in its ide_boards() turns up here. */
void
ide_plan_check(void)
{
    ide_owner_t owners[IDE_BUS_MAX];

    ide_plan(owners, machine, hdc_current, sound_card_current, NULL, NULL);

    for (int board = 0; board < IDE_BUS_MAX; board++) {
        const int planned = owners[board].onboard || (owners[board].device != NULL);
        const int claimed = ide_board_claimed(board);

        if (planned != claimed) {
            const char *owner = (owners[board].device != NULL) ? owners[board].device->name : "the machine";

            warning("IDE: board %i is %s, but the settings show it %s%s\n", board,
                    claimed ? "in use" : "free", planned ? "taken by " : "free",
                    planned ? owner : "");
        }
    }
}

/* The boards the plan gives a PCI card's two channels, for the card to take
   as it starts: it can know what the cards after it need only from the
   plan. Returns 0 when it has none. */
int
ide_plan_card_boards(const device_t *dev, int inst, int boards[2])
{
    ide_owner_t owners[IDE_BUS_MAX];
    int         found = 0;

    ide_plan(owners, machine, hdc_current, sound_card_current, NULL, NULL);
    for (int board = 0; (board < IDE_BUS_MAX) && (found < 2); board++) {
        if ((owners[board].device == dev) && (owners[board].instance == inst))
            boards[found++] = board;
    }

    return found == 2;
}

void
ide_hard_reset(void)
{
    for (int i = 0; i < IDE_BUS_MAX; i++)
        ide_boards[i] = NULL;

    for (int i = 0; i < IDE_NUM; i++)
        ide_drives[i] = NULL;
}

static uint8_t
mcide_mca_read(const uint16_t port, void *priv)
{
    const mcide_t *dev = (mcide_t *) priv;

    ide_log("IDE: mcard(%04x)\n", port);

    return (dev->pos_regs[port & 7]);
}

static void
mcide_mca_write(const uint16_t port, const uint8_t val, void *priv)
{
    mcide_t *dev      = (mcide_t *) priv;
    uint16_t bases[4] = { HDC_PRIMARY_BASE, HDC_SECONDARY_BASE, HDC_TERTIARY_BASE, HDC_QUATERNARY_BASE };
    int irqs[4]       = { HDC_QUATERNARY_IRQ, HDC_TERTIARY_IRQ, HDC_PRIMARY_IRQ, HDC_SECONDARY_IRQ };

    if ((port >= 0x102) && (dev->pos_regs[port & 7] != val)) {
        ide_log("IDE: mcawr(%04x, %02x)  pos[2]=%02x pos[3]=%02x\n",
                port, val, dev->pos_regs[2], dev->pos_regs[3]);

        /* Save the new value. */
        dev->pos_regs[port & 7] = val;

        mem_mapping_disable(&dev->bios_rom.mapping);
        dev->bios_addr          = 0x00000000;

        ide_remove_handlers(0);
        ide_boards[0]->base[0]  = ide_boards[0]->base[1] = 0x0000;

        ide_boards[0]->irq      = -1;

        ide_remove_handlers(1);
        ide_boards[1]->base[0]  = ide_boards[1]->base[1] = 0x0000;

        ide_boards[1]->irq      = -1;

        if (dev->pos_regs[2] & 1) {
            if (dev->pos_regs[2] & 0x80)
                dev->bios_addr = 0x000c0000 + (0x00004000 * (uint32_t) ((dev->pos_regs[2] >> 4) & 0x07));

            if (dev->pos_regs[3] & 0x08) {
                ide_boards[0]->base[0] = bases[dev->pos_regs[3] & 0x03];
                ide_boards[0]->base[1] = bases[dev->pos_regs[3] & 0x03] + 0x0206;
            }

            if (dev->pos_regs[3] & 0x80)
                ide_boards[0]->irq = irqs[(dev->pos_regs[3] >> 4) & 0x03];

            if (dev->pos_regs[4] & 0x08) {
                ide_boards[1]->base[0] = bases[dev->pos_regs[4] & 0x03];
                ide_boards[1]->base[1] = bases[dev->pos_regs[4] & 0x03] + 0x0206;
            }

            if (dev->pos_regs[4] & 0x80)
                ide_boards[1]->irq = irqs[(dev->pos_regs[4] >> 4) & 0x03];

            ide_set_handlers(0);

            ide_set_handlers(1);

            if (dev->bios_addr)
                mem_mapping_set_addr(&dev->bios_rom.mapping, dev->bios_addr, 0x00004000);

            /* Say hello. */
            ide_log("McIDE: Primary Master I/O=%03X, Primary IRQ=%02i, "
                    "Secondary Master I/O=%03X, Secondary IRQ=%02i, "
                    "BIOS @%05X\n",
                    ide_boards[0]->base[0], ide_boards[0]->irq,
                    ide_boards[1]->base[0], ide_boards[1]->irq,
                    dev->bios_addr);
        }
    }
}

static uint8_t
mcide_mca_feedb(void *priv)
{
    const mcide_t *dev = (mcide_t *) priv;

    return (dev->pos_regs[2] & 1);
}

static void
mcide_mca_reset(void *priv)
{
    mcide_t *dev = (mcide_t *) priv;

    for (uint8_t i = 0; i < 2; i++) {
        if (ide_boards[i] != NULL)
            ide_board_reset(i);
    }

    ide_log("McIDE: MCA Reset.\n");
    mem_mapping_disable(&dev->bios_rom.mapping);
    mcide_mca_write(0x102, 0, dev);
}

static void
mcide_reset(UNUSED(void *priv))
{
    for (uint8_t i = 0; i < 2; i++) {
        if (ide_boards[i] != NULL)
            ide_board_reset(i);
    }

    ide_log("McIDE: Reset.\n");
}

static void *
mcide_init(const device_t *info)
{
    ide_log("Initializing McIDE...\n");
    mcide_t *dev = (mcide_t *) calloc(1, sizeof(mcide_t));

    ide_board_init(0, -1, 0, 0, info->local, info->flags);
    ide_board_init(1, -1, 0, 0, info->local, info->flags);

    rom_init(&dev->bios_rom, ROM_PATH_MCIDE,
                         0xc8000, 0x4000, 0x3fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);

    /* Set the MCA ID for this controller, 0xF171. */
    dev->pos_regs[0] = 0xf1;
    dev->pos_regs[1] = 0x71;

    /* Enable the device. */
    mca_add(mcide_mca_read, mcide_mca_write, mcide_mca_feedb, mcide_mca_reset, dev);

    return dev;
}

static int
mcide_available(void)
{
    return (rom_present(ROM_PATH_MCIDE));
}

static void
mcide_close(void *priv)
{
    mcide_t *dev = (mcide_t *) priv;

    for (uint8_t i = 0; i < 2; i++) {
        if (ide_boards[i] != NULL) {
            ide_board_close(i);
            ide_boards[i] = NULL;
        }
    }

    free(dev);
}

const device_t ide_isa_device = {
    .name          = "ISA PC/AT IDE controller",
    .internal_name = "ide_isa",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = ide_init,
    .close         = ide_close,
    .reset         = ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "ISA IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_isa_sec_device = {
    .name          = "ISA PC/AT IDE controller (secondary)",
    .internal_name = "ide_isa_sec",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = ide_sec_init,
    .close         = ide_sec_close,
    .reset         = ide_sec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "ISA IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_isa_2ch_device = {
    .name          = "ISA PC/AT IDE controller (dual-channel)",
    .internal_name = "ide_isa_2ch",
    .flags         = DEVICE_ISA16,
    .local         = 1,
    .init          = ide_init,
    .close         = ide_close,
    .reset         = ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "ISA IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_vlb_device = {
    .name          = "VLB IDE controller",
    .internal_name = "ide_vlb",
    .flags         = DEVICE_VLB,
    .local         = 2,
    .init          = ide_init,
    .close         = ide_close,
    .reset         = ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "VLB IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_vlb_sec_device = {
    .name          = "VLB IDE controller (secondary)",
    .internal_name = "ide_vlb_sec",
    .flags         = DEVICE_VLB,
    .local         = 2,
    .init          = ide_sec_init,
    .close         = ide_sec_close,
    .reset         = ide_sec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "VLB IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_vlb_2ch_device = {
    .name          = "VLB IDE controller (dual-channel)",
    .internal_name = "ide_vlb_2ch",
    .flags         = DEVICE_VLB,
    .local         = 3,
    .init          = ide_init,
    .close         = ide_close,
    .reset         = ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "VLB IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_pci_device = {
    .name          = "PCI IDE controller",
    .internal_name = "ide_pci",
    .flags         = DEVICE_PCI,
    .local         = 4,
    .init          = ide_init,
    .close         = ide_close,
    .reset         = ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "PCI IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_pci_sec_device = {
    .name          = "PCI IDE controller (secondary)",
    .internal_name = "ide_pci_sec",
    .flags         = DEVICE_PCI,
    .local         = 4,
    .init          = ide_sec_init,
    .close         = ide_sec_close,
    .reset         = ide_sec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "PCI IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_pci_2ch_device = {
    .name          = "PCI IDE controller (dual-channel)",
    .internal_name = "ide_pci_2ch",
    .flags         = DEVICE_PCI,
    .local         = 5,
    .init          = ide_init,
    .close         = ide_close,
    .reset         = ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "PCI IDE",
    .ide_boards    = ide_boards_generic
};

const device_t mcide_device = {
    .name          = "MCA McIDE controller",
    .internal_name = "ide_mcide",
    .flags         = DEVICE_MCA,
    .local         = 1,
    .init          = mcide_init,
    .close         = mcide_close,
    .reset         = mcide_reset,
    .available     = mcide_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "MCA IDE",
    .ide_boards    = ide_boards_pri_sec
};

// clang-format off
static const device_config_t ide_ter_config[] = {
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = HDC_TERTIARY_IRQ,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Plug and Play", .value = -1 },
            { .description = "IRQ 2",         .value =  2 },
            { .description = "IRQ 3",         .value =  3 },
            { .description = "IRQ 4",         .value =  4 },
            { .description = "IRQ 5",         .value =  5 },
            { .description = "IRQ 7",         .value =  7 },
            { .description = "IRQ 9",         .value =  9 },
            { .description = "IRQ 10",        .value = 10 },
            { .description = "IRQ 11",        .value = 11 },
            { .description = "IRQ 12",        .value = 12 },
            { .description = ""                           }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t ide_qua_config[] = {
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = HDC_QUATERNARY_IRQ,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Plug and Play", .value = -1 },
            { .description = "IRQ 2",         .value =  2 },
            { .description = "IRQ 3",         .value =  3 },
            { .description = "IRQ 4",         .value =  4 },
            { .description = "IRQ 5",         .value =  5 },
            { .description = "IRQ 7",         .value =  7 },
            { .description = "IRQ 9",         .value =  9 },
            { .description = "IRQ 10",        .value = 10 },
            { .description = "IRQ 11",        .value = 11 },
            { .description = "IRQ 12",        .value = 12 },
            { .description = ""                           }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t ide_ter_device = {
    .name          = "Tertiary IDE controller",
    .internal_name = "ide_ter",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = ide_ter_init,
    .close         = ide_ter_close,
    .reset         = ide_ter_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ide_ter_config,
    .short_name    = "ISA IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_ter_pnp_device = {
    .name          = "Tertiary IDE controller (Plug and Play only)",
    .internal_name = "ide_ter_pnp",
    .flags         = DEVICE_ISA16,
    .local         = 1,
    .init          = ide_ter_init,
    .close         = ide_ter_close,
    .reset         = ide_ter_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "ISA IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_qua_device = {
    .name          = "Quaternary IDE controller",
    .internal_name = "ide_qua",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = ide_qua_init,
    .close         = ide_qua_close,
    .reset         = ide_qua_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ide_qua_config,
    .short_name    = "ISA IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_qua_pnp_device = {
    .name          = "Quaternary IDE controller (Plug and Play only)",
    .internal_name = "ide_qua_pnp",
    .flags         = DEVICE_ISA16,
    .local         = 1,
    .init          = ide_qua_init,
    .close         = ide_qua_close,
    .reset         = ide_qua_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "ISA IDE",
    .ide_boards    = ide_boards_generic
};

const device_t ide_pci_ter_qua_2ch_device = {
    .name          = "PCI IDE controller (dual-channel tertiary/quaternary)",
    .internal_name = "ide_pci_ter_qua_2ch",
    .flags         = DEVICE_PCI,
    .local         = 0x0d,
    .init          = ide_init,
    .close         = ide_close,
    .reset         = ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "PCI IDE",
    .ide_boards    = ide_boards_generic
};
