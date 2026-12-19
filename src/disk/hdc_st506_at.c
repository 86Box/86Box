/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Driver for the IBM PC-AT MFM/RLL Fixed Disk controller.
 *
 *          This controller was a 16bit ISA card, and it used a WD1003
 *          based design. Most cards were WD1003-WA2 or -WAH, where the
 *          -WA2 cards had a floppy controller as well (to save space.)
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2017-2019 Fred N. van Kempen.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/pic.h>
#include "cpu.h"
#include <86box/machine.h>
#include <86box/timer.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include <86box/hdc.h>
#include <86box/hdd.h>
#ifdef PHYSICAL_STORAGE
#    include <86box/storage_physics.h>
#endif

#define MFM_TIME (TIMER_USEC * 10)

/*Rough estimate - MFM drives spin at 3600 RPM, with 17 sectors per track,
  meaning (3600/60)*17 = 1020 sectors per second, or 980us per sector.

  This is required for OS/2 on slow 286 systems, as the hard drive formatter
  will crash with 'internal processing error' if write sector interrupts are too
  close in time*/
#define SECTOR_TIME        (TIMER_USEC * 980)

#define STAT_ERR           0x01
#define STAT_INDEX         0x02
#define STAT_ECC           0x04
#define STAT_DRQ           0x08 /* data request */
#define STAT_DSC           0x10
#define STAT_WRFLT         0x20
#define STAT_READY         0x40
#define STAT_BUSY          0x80

#define ERR_DAM_NOT_FOUND  0x01 /* Data Address Mark not found */
#define ERR_TR000          0x02 /* track 0 not found */
#define ERR_ABRT           0x04 /* command aborted */
#define ERR_ID_NOT_FOUND   0x10 /* ID not found */
#define ERR_DATA_CRC       0x40 /* data CRC error */
#define ERR_BAD_BLOCK      0x80 /* bad block detected */

#define CMD_RESTORE        0x10
#define CMD_READ           0x20
#define CMD_WRITE          0x30
#define CMD_VERIFY         0x40
#define CMD_FORMAT         0x50
#define CMD_SEEK           0x70
#define CMD_DIAGNOSE       0x90
#define CMD_SET_PARAMETERS 0x91

typedef struct drive_t {
    int8_t  present;  /* drive is present */
    int8_t  hdd_num;  /* drive number in system */
    int8_t  steprate; /* current servo step rate */
    int8_t  spt;      /* physical #sectors per track */
    int8_t  hpc;      /* physical #heads per cylinder */
    int8_t  pad;
    int16_t tracks;   /* physical #tracks per cylinder */

    int8_t cfg_spt;   /* configured #sectors per track */
    int8_t cfg_hpc;   /* configured #heads per track */

    int16_t curcyl;   /* current track number */
} drive_t;

typedef struct mfm_t {
    uint8_t  precomp;  /* 1: precomp/error register */
    uint8_t  error;
    uint8_t  secount;  /* 2: sector count register */
    uint8_t  sector;   /* 3: sector number */
    uint8_t  head;     /* 6: head number + drive select */
    uint8_t  command;  /* 7: command/status */
    uint8_t  status;
    uint8_t  fdisk;    /* 8: control register */
    uint8_t  hs3en;    /* 3F6 bit 3: SDH bit 3 selects a head */
    uint8_t  longmode; /* READ/WRITE LONG: four ECC bytes follow the data */
    uint8_t  ecc_count;/* ECC bytes of a long transfer transferred so far */
    uint8_t  ecc[4];   /* ECC bytes in PIO transfer order */
#ifdef PHYSICAL_STORAGE
    uint8_t  no_retry; /* T bit of the command before normalization */
    uint8_t  attempts; /* completed media attempts for the current CHS */
    uint8_t  invalid_chs; /* controller rejected address before head motion */
#endif
    uint16_t cylinder; /* 4/5: cylinder LOW and HIGH */

    int8_t reset;      /* controller in reset */
    int8_t irqstat;    /* current IRQ status */
    int8_t drvsel;     /* current selected drive */
    int8_t pad;

    int        pos;            /* offset within data buffer */
    pc_timer_t callback_timer; /* callback delay timer */

    uint16_t buffer[256]; /* data buffer (16b wide) */

    drive_t drives[MFM_NUM]; /* attached drives */
} mfm_t;

static uint8_t mfm_read(uint16_t port, void *priv);
static void    mfm_write(uint16_t port, uint8_t val, void *priv);

#ifdef ENABLE_ST506_AT_LOG
int st506_at_do_log = ENABLE_ST506_AT_LOG;

static void
st506_at_log(const char *fmt, ...)
{
    va_list ap;

    if (st506_at_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define st506_at_log(fmt, ...)
#endif

static __inline void
irq_raise(mfm_t *mfm)
{
    mfm->irqstat = 1;
    if (!(mfm->fdisk & 2))
        picint_common(1 << 14, PIC_IRQ_EDGE, 1, NULL);
}

static __inline void
irq_lower(mfm_t *mfm)
{
    mfm->irqstat = 0;
    if (!(mfm->fdisk & 2))
        picint_common(1 << 14, PIC_IRQ_EDGE, 0, NULL);
}

static __inline void
irq_update(mfm_t *mfm)
{
    uint8_t set = !(mfm->fdisk & 2) && mfm->irqstat;
    picint_common(1 << 14, PIC_IRQ_EDGE, set, NULL);
}

/* SET PARAMETERS only affects multi-sector operations (WD1003 manual).
   Single-sector commands use the drive's real geometry; a multi-sector
   command without SET PARAMETERS has no geometry, so get_sector()
   rejects it (the configured values are zero). */
static int
drive_spt(const drive_t *drive, int multi)
{
    return multi ? drive->cfg_spt : drive->spt;
}

static int
drive_hpc(const drive_t *drive, int multi)
{
    return multi ? drive->cfg_hpc : drive->hpc;
}

#ifdef PHYSICAL_STORAGE
/* IBM AT Fixed Disk and Diskette Drive Adapter, pp. 8-9. A buffered
   seek may outlast its command pulse train, never finish before it. */
static double
mfm_step_train(const drive_t *drive, unsigned cylinder)
{
    double period = drive->steprate ? 500.0 * drive->steprate : 35.0;
    return abs((int) cylinder - drive->curcyl) * period;
}

/* The AT task file addresses the selected surface directly. SET PARAMETERS
   only determines when to carry from sector to head and head to cylinder.
   Never let an invalid C/H/S alias a valid sector on an adjacent track. */
static int
mfm_track_address(const mfm_t *mfm, uint32_t *lba)
{
    const drive_t *drive = &mfm->drives[mfm->drvsel];
    int            head  = mfm->head & (mfm->hs3en ? 0x0f : 0x07);
    int            fmt   = mfm->command == CMD_FORMAT;

    if (mfm->cylinder >= drive->tracks || head >= drive->hpc || drive->spt <= 0)
        return 0;
    if (fmt) {
        if (mfm->secount != drive->spt)
            return 0;
    } else {
        if (!mfm->sector || mfm->sector > drive->spt)
            return 0;
        if (mfm->secount != 1 && (head >= drive->cfg_hpc || mfm->sector > drive->cfg_spt))
            return 0;
    }
    *lba = ((uint32_t) mfm->cylinder * drive->hpc + head) * drive->spt
           + (fmt ? 0 : mfm->sector - 1);
    return 1;
}

/* A track command has up to three consecutive intervals: actuator travel,
   rotation to the selected ID (or INDEX for FORMAT), then serialization.
   hdd_seek_get_time(READ/WRITE) already charges average rotation, which
   would count the second interval twice and lose the actual interleave. */
static int
mfm_schedule_track(mfm_t *mfm)
{
    const drive_t *drive = &mfm->drives[mfm->drvsel];
    uint8_t        id    = drive->hdd_num;
    uint32_t       lba;

    if (!hdd_image_track_active(id))
        return 0;
    if (!mfm_track_address(mfm, &lba)) {
        /* There is no address to scan. In particular S=0 must not turn
           into an LBA on the preceding surface or trigger a retry. */
        mfm->invalid_chs = 1;
        timer_set_delay_u64(&mfm->callback_timer, 200 * MFM_TIME);
        return 1;
    }

    int    fmt      = mfm->command == CMD_FORMAT;
    int    writing  = fmt || mfm->command == CMD_WRITE;
    double position = drive->tracks > 1 ? (double) mfm->cylinder / (drive->tracks - 1) : 0.0;
    double seek_us  = 0.0;
    if (!mfm->attempts) {
        double pulses = mfm_step_train(drive, mfm->cylinder);
        seek_us = storage_physics_seek(id, position, writing ? 2 : 1, 0.0, 0.0);
        if (seek_us < 0.0)
            seek_us = hdd_seek_get_time(&hdd[id], lba, HDD_OP_SEEK, 0, 0.0);
        if (seek_us < pulses)
            seek_us = pulses;
    }

    /* Select one separator pass before looking up the physical ID. A
       missing ID consumes the complete search turn returned by the port.
       A marked ID ends at its CRC. Neither case transfers a data field. */
    hdd_image_track_attempt(id, mfm->attempts);
    double wait_us = hdd_image_index_delay(id, fmt ? UINT32_MAX : lba, seek_us);
    double transfer_us;
    int    rll = drive->spt == 26;
    if (fmt)
        transfer_us = 60000000.0 / (hdd[id].rpm ? hdd[id].rpm : 3600);
    else if (wait_us < 0.0) {
        wait_us = -wait_us;
        transfer_us = 0.0;
    } else if (hdd_image_track_bad_id(id))
        transfer_us = rll ? (18 + 8) * 16 / 15.0 : (14 + 7) * 16 / 10.0;
    else
        /* Record start through the check field. The MFM track uses four
           ECC bytes, RLL uses two CRC bytes. The tail gap is excluded. */
        transfer_us = rll ? (832 + 514 * 16) / 15.0 : (672 + 516 * 16) / 10.0;
    double us = seek_us + wait_us + transfer_us;
    if (getenv("86BOX_STORAGE_TRACE"))
        always_log("WD1003 timing HDD %u LBA %u pass=%u seek=%.3f wait=%.3f transfer=%.3f total=%.3f\n",
                   id, lba, mfm->attempts, seek_us, wait_us, transfer_us, us);
    /* A 7.5 ms step train can exceed the 32.32 single-timer range. */
    timer_on_auto(&mfm->callback_timer, us);
    return 1;
}

/* Reread on the next pass of the same physical ID. A bad-block marker
   is terminal. Retry a WRITE only if no matching ID was found, never
   replay an already-opened write gate on an ambiguous backend failure. */
static int
mfm_retry(mfm_t *mfm, uint8_t error)
{
    if (error != ERR_ID_NOT_FOUND &&
        (mfm->command == CMD_WRITE || (error != ERR_DATA_CRC && error != ERR_DAM_NOT_FOUND)))
        return 0;
    if (++mfm->attempts >= (mfm->no_retry ? 2 : 16))
        return 0;
    return mfm_schedule_track(mfm);
}
#endif

/* A single-sector access needs no geometry: the controller seeks to
   the given cylinder, selects the head and scans the track for an ID field
   matching C/H/S. SET PARAMETERS only matters for multi-sector transfers. */
static int
get_sector(mfm_t *mfm, off64_t *addr)
{
    const drive_t *drive = &mfm->drives[mfm->drvsel];
    int            multi = (mfm->secount != 1);
    int            head  = mfm->head & (mfm->hs3en ? 0x0f : 0x07);

#ifdef PHYSICAL_STORAGE
    if (hdd_image_track_active(drive->hdd_num)) {
        uint32_t lba;
        if (!mfm_track_address(mfm, &lba))
            return 1;
        *addr = lba;
        return 0;
    }
#endif

    /* FIXME: See if this is even needed - if the code is present, IBM AT
              diagnostics v2.07 will error with: ERROR 152 - SYSTEM BOARD. */
    if (drive->curcyl != mfm->cylinder) {
        st506_at_log("WD1003(%d) sector: wrong cylinder\n", mfm->drvsel);
        return 1;
    }

    if (head > drive_hpc(drive, multi)) {
        st506_at_log("WD1003(%d) get_sector: past end of configured heads\n",
                     mfm->drvsel);
        return 1;
    }

    if (mfm->sector >= (drive_spt(drive, multi) + 1)) {
        st506_at_log("WD1003(%d) get_sector: past end of configured sectors\n",
                     mfm->drvsel);
        return 1;
    }

    /* We should check this in the SET_DRIVE_PARAMETERS command!  --FvK */
    if (head > drive->hpc) {
        st506_at_log("WD1003(%d) get_sector: past end of heads\n", mfm->drvsel);
        return 1;
    }

    if (mfm->sector >= (drive->spt + 1)) {
        st506_at_log("WD1003(%d) get_sector: past end of sectors\n", mfm->drvsel);
        return 1;
    }

    *addr = ((((off64_t) mfm->cylinder * drive_hpc(drive, multi)) + head) * drive_spt(drive, multi)) + (mfm->sector - 1);

    return 0;
}

static int
get_sector_format(mfm_t *mfm, off64_t *addr)
{
    const drive_t *drive = &mfm->drives[mfm->drvsel];

    int            head  = mfm->head & (mfm->hs3en ? 0x0f : 0x07);

    /* FIXME: See if this is even needed - if the code is present, IBM AT
              diagnostics v2.07 will error with: ERROR 152 - SYSTEM BOARD. */
    if (drive->curcyl != mfm->cylinder) {
        st506_at_log("WD1003(%d) sector: wrong cylinder\n", mfm->drvsel);
        return 1;
    }

    if (head >= drive_hpc(drive, 0)) {
        st506_at_log("WD1003(%d) get_sector: past end of configured heads\n",
                     mfm->drvsel);
        return 1;
    }

    *addr = ((((off64_t) mfm->cylinder * drive_hpc(drive, 0)) + head) * drive_spt(drive, 0));

    return 0;
}

/* Move to the next sector using CHS addressing. */
static void
next_sector(mfm_t *mfm)
{
    drive_t *drive = &mfm->drives[mfm->drvsel];

    int      head  = mfm->head & (mfm->hs3en ? 0x0f : 0x07);

    if (++mfm->sector == (drive_spt(drive, 1) + 1)) {
        mfm->sector = 1;
        if (++head == drive_hpc(drive, 1)) {
            head = 0;
            mfm->cylinder++;
            if (drive->curcyl < drive->tracks)
                drive->curcyl++;
        }
    }

    int old_b3 = mfm->head & 0x08;
    mfm->head = head | (mfm->hs3en ? 0x00 : old_b3);
}

static void
mfm_schedule_position(mfm_t *mfm)
{
    double delay = 2000.0;
#ifdef PHYSICAL_STORAGE
    const drive_t *drive = &mfm->drives[mfm->drvsel];
    if (drive->tracks > 0) {
        int cyl = mfm->command == CMD_RESTORE ? 0 : mfm->cylinder;
        if (cyl >= drive->tracks)
            cyl = drive->tracks - 1;
        uint32_t addr = (uint32_t) cyl * drive->hpc * drive->spt;
        double us = hdd_seek_get_time(&hdd[drive->hdd_num], addr,
                                      mfm->command == CMD_VERIFY ? HDD_OP_READ : HDD_OP_SEEK, 0, 0.0);
        if (mfm->command == CMD_SEEK && hdd_image_track_active(drive->hdd_num)) {
            double pulses = mfm_step_train(drive, cyl);
            if (us < pulses)
                us = pulses;
        }
        if (us > delay)
            delay = us;
    }
#endif
    timer_on_auto(&mfm->callback_timer, delay);
}

static void
mfm_cmd(mfm_t *mfm, uint8_t val)
{
    drive_t *drive = &mfm->drives[mfm->drvsel];

#ifdef PHYSICAL_STORAGE
    if (getenv("86BOX_STORAGE_TRACE"))
        always_log("WD1003 command=%02x drive=%d present=%d CHS=%u/%u/%u count=%u WPC=%u\n",
                   val, mfm->drvsel, drive->present, mfm->cylinder, mfm->head,
                   mfm->sector, mfm->secount, mfm->precomp);
#endif

    if (!drive->present) {
        /* This happens if sofware polls all drives. */
        st506_at_log("WD1003(%d) command %02x on non-present drive\n",
                     mfm->drvsel, val);
        mfm->command = 0xff;
        mfm->status  = STAT_BUSY;
        timer_set_delay_u64(&mfm->callback_timer, 200 * MFM_TIME);
        return;
    }

    irq_lower(mfm);
    mfm->command  = val;
    mfm->error    = 0;
    mfm->longmode = 0;
#ifdef PHYSICAL_STORAGE
    mfm->no_retry = val & 1;
    mfm->attempts = 0;
    mfm->invalid_chs = 0;
#endif

    switch (val & 0xf0) {
        case CMD_RESTORE:
        case CMD_SEEK:
            drive->steprate = (val & 0x0f);
            mfm->command &= 0xf0;
            mfm->status = STAT_BUSY;
            mfm_schedule_position(mfm);
            break;

        default:
            mfm->command = val;
            switch (val) {
                case CMD_READ:
                case CMD_READ + 1:
                case CMD_READ + 2:
                case CMD_READ + 3:
                    st506_at_log("WD1003(%d) read, opt=%d\n",
                                 mfm->drvsel, val & 0x03);
                    mfm->command &= 0xfc;
                    mfm->longmode = !!(val & 2);
                    mfm->status = STAT_BUSY;
#ifdef PHYSICAL_STORAGE
                    if (mfm_schedule_track(mfm))
                        break;
#endif
                    {
                        /* Calculate seek time based on CHS position */
                        int     head      = mfm->head & (mfm->hs3en ? 0x0f : 0x07);
                        off64_t seek_addr = ((((off64_t) mfm->cylinder * drive_hpc(drive, mfm->secount != 1)) + head) * drive_spt(drive, mfm->secount != 1)) + (mfm->sector - 1);
                        double  seek_us   = hdd_seek_get_time(&hdd[drive->hdd_num], (uint32_t) seek_addr, HDD_OP_READ, 0, 0.0);
                        uint64_t delay    = (seek_us > (200.0 * MFM_TIME / (double) TIMER_USEC))
                                            ? (uint64_t)(seek_us * TIMER_USEC) : 200 * MFM_TIME;
                        timer_set_delay_u64(&mfm->callback_timer, delay);
                    }
                    break;

                case CMD_WRITE:
                case CMD_WRITE + 1:
                case CMD_WRITE + 2:
                case CMD_WRITE + 3:
                    st506_at_log("WD1003(%d) write, opt=%d\n",
                                 mfm->drvsel, val & 0x03);
                    mfm->command &= 0xfc;
                    mfm->longmode = !!(val & 2);
                    mfm->status = STAT_READY | STAT_DRQ | STAT_DSC;
                    mfm->pos    = 0;
                    break;

                case CMD_VERIFY:
                case CMD_VERIFY + 1:
                    mfm->command &= 0xfe;
                    mfm->status = STAT_BUSY;
#ifdef PHYSICAL_STORAGE
                    if (mfm_schedule_track(mfm))
                        break;
#endif
                    mfm_schedule_position(mfm);
                    break;

                case CMD_FORMAT:
                    /* Host transfers one 512-byte interleave table before
                       the controller becomes busy formatting the track. */
                    mfm->status = STAT_READY | STAT_DRQ | STAT_DSC;
                    mfm->pos    = 0;
                    break;

                case CMD_DIAGNOSE:
                    mfm->status = STAT_BUSY;
                    timer_set_delay_u64(&mfm->callback_timer, 200 * MFM_TIME);
                    break;

                case CMD_SET_PARAMETERS:
                    mfm->status = STAT_BUSY;
                    timer_set_delay_u64(&mfm->callback_timer, 200 * MFM_TIME);
                    break;

                default:
                    st506_at_log("WD1003: bad command %02X\n", val);
                    mfm->status = STAT_BUSY;
                    timer_set_delay_u64(&mfm->callback_timer, 200 * MFM_TIME);
                    break;
            }
    }
}

/* The data field is in; hand the sector to the callback timer. */
static void
mfm_write_data_done(mfm_t *mfm)
{
    mfm->pos    = 0;
    mfm->status = STAT_BUSY;
#ifdef PHYSICAL_STORAGE
    if (mfm_schedule_track(mfm))
        return;
#endif
    {
        drive_t *wr_drive = &mfm->drives[mfm->drvsel];
        int      head     = mfm->head & (mfm->hs3en ? 0x0f : 0x07);
        off64_t  wr_addr  = ((((off64_t) mfm->cylinder * drive_hpc(wr_drive, mfm->secount != 1)) + head) * drive_spt(wr_drive, mfm->secount != 1)) + (mfm->sector - 1);
#ifdef PHYSICAL_STORAGE
        if (mfm->command == CMD_FORMAT)
            wr_addr = ((off64_t) mfm->cylinder * wr_drive->hpc + head) * wr_drive->spt;
#endif
        double   seek_us  = hdd_seek_get_time(&hdd[wr_drive->hdd_num], (uint32_t) wr_addr, HDD_OP_WRITE, 1, 0.0);
        uint64_t delay    = (seek_us > (double)(SECTOR_TIME / TIMER_USEC))
                            ? (uint64_t)(seek_us * TIMER_USEC) : SECTOR_TIME;
        timer_set_delay_u64(&mfm->callback_timer, delay);
    }
}

static void
mfm_writew(uint16_t port, uint16_t val, void *priv)
{
    mfm_t *mfm = (mfm_t *) priv;

    if (port > 0x01f0) {
        mfm_write(port, val & 0xff, priv);
        if (port != 0x01f7)
            mfm_write(port + 1, (val >> 8) & 0xff, priv);
    } else if (!(mfm->status & STAT_DRQ) ||
               (mfm->command != CMD_WRITE && mfm->command != CMD_FORMAT)) {
        return;
    } else if (mfm->longmode && (mfm->pos >= 512)) {
        /* A long transfer has four ECC bytes after the data. */
        mfm->ecc[mfm->ecc_count++] = val & 0xff;
        if (mfm->ecc_count < 4)
            mfm->ecc[mfm->ecc_count++] = val >> 8;
        if (mfm->ecc_count >= 4)
            mfm_write_data_done(mfm);
    } else {
        mfm->buffer[mfm->pos >> 1] = val;
        mfm->pos += 2;

        if (mfm->pos >= 512) {
            if (mfm->longmode) {
                /* Wait for the ECC bytes before completing the sector. */
                mfm->ecc_count = 0;
                mfm->status    = STAT_READY | STAT_DRQ | STAT_DSC;
            } else
                mfm_write_data_done(mfm);
        }
    }
}

static void
mfm_write(uint16_t port, uint8_t val, void *priv)
{
    mfm_t *mfm = (mfm_t *) priv;
    uint8_t old;

    st506_at_log("WD1003 write(%04x, %02x)\n", port, val);

    /* The task file must remain stable throughout timed transfers.
       Device control, including reset, remains accessible. */
    if ((mfm->status & STAT_BUSY) && port != 0x03f6)
        return;

    switch (port) {
        case 0x01f0: /* data */
            if (!(mfm->status & STAT_DRQ) ||
                (mfm->command != CMD_WRITE && mfm->command != CMD_FORMAT))
                return;
            if (mfm->longmode && (mfm->pos >= 512)) {
                mfm->ecc[mfm->ecc_count++] = val;
                if (mfm->ecc_count >= 4)
                    mfm_write_data_done(mfm);
                return;
            }
            mfm_writew(port, val | (val << 8), priv);
            return;

        case 0x01f1: /* write precompenstation */
            mfm->precomp = val;
            return;

        case 0x01f2: /* sector count */
            mfm->secount = val;
            return;

        case 0x01f3: /* sector */
            mfm->sector = val;
            return;

        case 0x01f4: /* cylinder low */
            mfm->cylinder = (mfm->cylinder & 0xff00) | val;
            return;

        case 0x01f5: /* cylinder high */
            /* The task file carries a 10-bit cylinder number. */
            mfm->cylinder = (mfm->cylinder & 0xff) | ((val & 0x03) << 8);
            return;

        case 0x01f6: /* drive/head */
            /* SDH bit 3 only reaches the drive when 3F6 bit 3 enables it. */
            mfm->head   = val & 0x0f;
            mfm->drvsel = !!(val & 0x10);
            if (mfm->drives[mfm->drvsel].present)
                mfm->status = STAT_READY | STAT_DSC;
            else
                mfm->status = 0;
            return;

        case 0x01f7: /* command register */
            mfm_cmd(mfm, val);
            break;

        case 0x03f6: /* device control */
            val &= 0x0f;
            mfm->hs3en = !!(val & 0x08);
            if ((mfm->fdisk & 0x04) && !(val & 0x04)) {
                timer_set_delay_u64(&mfm->callback_timer, 500 * MFM_TIME);
                mfm->reset  = 1;
                mfm->status = STAT_BUSY;
            } else if (!(mfm->fdisk & 0x04) && (val & 0x04)) {
                /* Drive held in reset. */
                timer_stop(&mfm->callback_timer);
                mfm->status = STAT_BUSY;
            }
            old        = mfm->fdisk;
            mfm->fdisk = val;
            if (!(val & 0x02) && (old & 0x02))
                irq_update(mfm);
            break;

        default:
            break;
    }
}

/* The data field is out; finish the sector or continue with the next one. */
static void
mfm_read_data_done(mfm_t *mfm)
{
    mfm->pos    = 0;
    mfm->status = STAT_READY | STAT_DSC | (mfm->status & STAT_ECC);
    if (mfm->command == CMD_READ) {
        mfm->secount = (mfm->secount - 1) & 0xff;
        if (mfm->secount) {
            next_sector(mfm);
            mfm->status = STAT_BUSY | STAT_READY | STAT_DSC;
#ifdef PHYSICAL_STORAGE
            if (mfm_schedule_track(mfm))
                return;
#endif
            {
                drive_t *rd_drive = &mfm->drives[mfm->drvsel];
                int      head     = mfm->head & (mfm->hs3en ? 0x0f : 0x07);
                off64_t  rd_addr  = ((((off64_t) mfm->cylinder * drive_hpc(rd_drive, 1)) + head) * drive_spt(rd_drive, 1)) + (mfm->sector - 1);
                double   seek_us  = hdd_seek_get_time(&hdd[rd_drive->hdd_num], (uint32_t) rd_addr, HDD_OP_READ, 1, 0.0);
                uint64_t delay    = (seek_us > (double)(SECTOR_TIME / TIMER_USEC))
                                    ? (uint64_t)(seek_us * TIMER_USEC) : SECTOR_TIME;
                timer_set_delay_u64(&mfm->callback_timer, delay);
            }
        } else
            ui_sb_update_icon(SB_HDD | HDD_BUS_MFM, 0);
    }
}

static uint16_t
mfm_readw(uint16_t port, void *priv)
{
    mfm_t   *mfm = (mfm_t *) priv;
    uint16_t ret = 0x0000;

    if (port > 0x01f0) {
        ret = mfm_read(port, priv);
        if (port == 0x01f7)
            ret |= 0xff00;
        else
            ret |= (mfm_read(port + 1, priv) << 8);
    } else if (!(mfm->status & STAT_DRQ) || mfm->command != CMD_READ) {
        return 0xffff;
    } else if (mfm->longmode && (mfm->pos >= 512)) {
        ret = mfm->ecc[mfm->ecc_count++];
        if (mfm->ecc_count < 4)
            ret |= mfm->ecc[mfm->ecc_count++] << 8;
        if (mfm->ecc_count >= 4)
            mfm_read_data_done(mfm);
    } else {
        ret = mfm->buffer[mfm->pos >> 1];
        mfm->pos += 2;
        if (mfm->pos >= 512) {
            if (mfm->longmode) {
                /* The host reads the ECC bytes before the next sector. */
                mfm->ecc_count = 0;
                mfm->status    = STAT_READY | STAT_DRQ | STAT_DSC;
            } else
                mfm_read_data_done(mfm);
        }
    }

    return ret;
}

static uint8_t
mfm_read(uint16_t port, void *priv)
{
    mfm_t  *mfm = (mfm_t *) priv;
    uint8_t ret = 0xff;

    switch (port) {
        case 0x01f0: /* data */
            if (!(mfm->status & STAT_DRQ) || mfm->command != CMD_READ)
                break;
            if (mfm->longmode && (mfm->pos >= 512)) {
                /* The ECC bytes are transferred one at a time. */
                ret = mfm->ecc[mfm->ecc_count++];
                if (mfm->ecc_count >= 4)
                    mfm_read_data_done(mfm);
                break;
            }
            ret = mfm_readw(port, mfm) & 0xff;
            break;

        case 0x01f1: /* error */
            ret = mfm->error;
            break;

        case 0x01f2: /* sector count */
            ret = mfm->secount;
            break;

        case 0x01f3: /* sector */
            ret = mfm->sector;
            break;

        case 0x01f4: /* CYlinder low */
            ret = (uint8_t) (mfm->cylinder & 0xff);
            break;

        case 0x01f5: /* Cylinder high */
            ret = (uint8_t) ((mfm->cylinder >> 8) & 0x03);
            break;

        case 0x01f6:
            /* drive/head */
            ret      = (uint8_t) (0xa0 | mfm->head | (mfm->drvsel ? 0x10 : 0));
            break;

        case 0x01f7: /* Status */
            irq_lower(mfm);
            fallthrough;
        case 0x03f6: /* Alternate status does not acknowledge the IRQ. */
            ret = mfm->status;
#ifdef PHYSICAL_STORAGE
            if (mfm->drives[mfm->drvsel].present && hdd[mfm->drives[mfm->drvsel].hdd_num].speed_preset)
                ret = storage_physics_hdd_status(mfm->drives[mfm->drvsel].hdd_num, ret);
#endif
            break;

        default:
            break;
    }

    st506_at_log("WD1003 read(%04x) = %02x\n", port, ret);

    return ret;
}

static void
do_seek(mfm_t *mfm)
{
    drive_t *drive = &mfm->drives[mfm->drvsel];

    st506_at_log("WD1003(%d) seek(%d) max=%d\n",
                 mfm->drvsel, mfm->cylinder, drive->tracks);

    if (mfm->cylinder < drive->tracks)
        drive->curcyl = mfm->cylinder;
    else
        drive->curcyl = drive->tracks - 1;
}

static void
mfm_transfer_error(mfm_t *mfm, uint8_t error, int writing)
{
#ifdef PHYSICAL_STORAGE
    if (getenv("86BOX_STORAGE_TRACE"))
        always_log("WD1003 error=%02x drive=%d CHS=%u/%u/%u remaining=%u\n",
                   error, mfm->drvsel, mfm->cylinder, mfm->head, mfm->sector, mfm->secount);
#endif
    mfm->error  = error;
    mfm->status = STAT_READY | STAT_DSC | STAT_ERR;
    if (writing)
        ui_sb_update_icon_write(SB_HDD | HDD_BUS_MFM, 0);
    else
        ui_sb_update_icon(SB_HDD | HDD_BUS_MFM, 0);
    irq_raise(mfm);
}

static uint8_t
mfm_media_error(const drive_t *drive)
{
#ifdef PHYSICAL_STORAGE
    if (hdd_image_track_active(drive->hdd_num))
        return hdd_image_track_error(drive->hdd_num);
#else
    (void) drive;
#endif
    return ERR_BAD_BLOCK;
}

#ifdef PHYSICAL_STORAGE
/* The WPC register contains the first compensated cylinder divided by 4.
   The all-ones BIOS sentinel inhibits precompensation. Latch it at WRITE
   GATE, including FORMAT, rather than while a different unit is selected. */
static void
mfm_precomp(const mfm_t *mfm)
{
    hdd_image_track_precomp(mfm->drives[mfm->drvsel].hdd_num,
                            mfm->precomp == 0xff ? -1 : 4 * mfm->precomp);
}
#endif

static void
do_callback(void *priv)
{
    mfm_t   *mfm   = (mfm_t *) priv;
    drive_t *drive = &mfm->drives[mfm->drvsel];
    off64_t  addr;

    if (mfm->reset) {
        st506_at_log("WD1003(%d) reset\n", mfm->drvsel);

        mfm->status   = STAT_READY | STAT_DSC;
        mfm->error    = 1;
        mfm->secount  = 1;
        mfm->sector   = 1;
        mfm->head     = 0;
        mfm->cylinder = 0;

        drive->steprate = 0x0f; /* default steprate */
        drive->cfg_spt  = 0;    /* need new parameters */

        mfm->reset = 0;
#ifdef PHYSICAL_STORAGE
        mfm->invalid_chs = 0;
#endif

        ui_sb_update_icon(SB_HDD | HDD_BUS_MFM, 0);
        ui_sb_update_icon_write(SB_HDD | HDD_BUS_MFM, 0);

        return;
    }

#ifdef PHYSICAL_STORAGE
    if (mfm->invalid_chs) {
        mfm->invalid_chs = 0;
        mfm_transfer_error(mfm, ERR_ID_NOT_FOUND, mfm->command == CMD_WRITE || mfm->command == CMD_FORMAT);
        return;
    }
#endif
    switch (mfm->command) {
        case CMD_RESTORE:
            st506_at_log("WD1003(%d) restore, step=%d\n",
                         mfm->drvsel, drive->steprate);
            drive->curcyl = 0;
            mfm->cylinder = 0;
            mfm->status   = STAT_READY | STAT_DSC;
            irq_raise(mfm);
            break;

        case CMD_SEEK:
            st506_at_log("WD1003(%d) seek, step=%d\n",
                         mfm->drvsel, drive->steprate);
            do_seek(mfm);
            mfm->status = STAT_READY | STAT_DSC;
            irq_raise(mfm);
            break;

        case CMD_VERIFY:
        case CMD_READ: {
#ifdef ENABLE_ST506_AT_LOG
            int head = mfm->head & (mfm->hs3en ? 0x0f : 0x07);
            st506_at_log("WD1003(%d) read(%d,%d,%d)\n",
                         mfm->drvsel, mfm->cylinder, head, mfm->sector);
#endif
            do_seek(mfm);
            if (get_sector(mfm, &addr)) {
                mfm_transfer_error(mfm, ERR_ID_NOT_FOUND, 0);
                break;
            }

            if (mfm->longmode) {
                memset(mfm->ecc, 0, sizeof(mfm->ecc));
#ifdef PHYSICAL_STORAGE
                if (hdd_image_track_active(drive->hdd_num))
                    hdd_image_track_long(drive->hdd_num, mfm->ecc, 0);
#endif
            }
            if (hdd_image_read(drive->hdd_num, addr, 1, (uint8_t *) mfm->buffer) < 0) {
                uint8_t error = mfm_media_error(drive);
#ifdef PHYSICAL_STORAGE
                if (mfm_retry(mfm, error))
                    break;
#endif
                mfm_transfer_error(mfm, error, 0);
                break;
            }

#ifdef PHYSICAL_STORAGE
            mfm->attempts  = 0;
            if (!mfm->longmode && hdd_image_track_active(drive->hdd_num) &&
                hdd_image_track_corrected(drive->hdd_num))
                mfm->status |= STAT_ECC;
#endif
            mfm->pos       = 0;
            mfm->ecc_count = 0;
            if (mfm->command == CMD_VERIFY) {
                /* Read and check every record without host data transfer.
                   On failure CHS and sector count identify the first
                   unfinished sector. Only the final sector raises IRQ. */
                if (--mfm->secount) {
                    next_sector(mfm);
                    ui_sb_update_icon(SB_HDD | HDD_BUS_MFM, 1);
#ifdef PHYSICAL_STORAGE
                    if (mfm_schedule_track(mfm))
                        break;
#endif
                    timer_set_delay_u64(&mfm->callback_timer, SECTOR_TIME);
                } else {
                    ui_sb_update_icon(SB_HDD | HDD_BUS_MFM, 0);
                    mfm->status = STAT_READY | STAT_DSC | (mfm->status & STAT_ECC);
                    irq_raise(mfm);
                }
                break;
            }
            mfm->status = STAT_DRQ | STAT_READY | STAT_DSC | (mfm->status & STAT_ECC);
            irq_raise(mfm);
            ui_sb_update_icon(SB_HDD | HDD_BUS_MFM, 1);
            break;
        }
        case CMD_WRITE: {
#ifdef ENABLE_ST506_AT_LOG
            int head = mfm->head & (mfm->hs3en ? 0x0f : 0x07);
            st506_at_log("WD1003(%d) write(%d,%d,%d)\n",
                         mfm->drvsel, mfm->cylinder, head, mfm->sector);
#endif
            do_seek(mfm);
            if (get_sector(mfm, &addr)) {
                mfm_transfer_error(mfm, ERR_ID_NOT_FOUND, 1);
                break;
            }

#ifdef PHYSICAL_STORAGE
            mfm_precomp(mfm);
            if (mfm->longmode && hdd_image_track_active(drive->hdd_num))
                hdd_image_track_long(drive->hdd_num, mfm->ecc, 1);
#endif
            if (hdd_image_write(drive->hdd_num, addr, 1, (uint8_t *) mfm->buffer) < 0) {
                uint8_t error = mfm_media_error(drive);
#ifdef PHYSICAL_STORAGE
                if (mfm_retry(mfm, error))
                    break;
#endif
                mfm_transfer_error(mfm, error, 1);
                break;
            }
#ifdef PHYSICAL_STORAGE
            mfm->attempts = 0;
#endif
            irq_raise(mfm);
            mfm->secount = (mfm->secount - 1) & 0xff;

            mfm->status = STAT_READY | STAT_DSC;
            if (mfm->secount) {
                /* More sectors to do.. */
                mfm->status |= STAT_DRQ;
                mfm->pos = 0;
                next_sector(mfm);
                ui_sb_update_icon_write(SB_HDD | HDD_BUS_MFM, 1);
            } else
                ui_sb_update_icon_write(SB_HDD | HDD_BUS_MFM, 0);
            break;
        }
        case CMD_FORMAT: {
#ifdef ENABLE_ST506_AT_LOG
            int head = mfm->head & (mfm->hs3en ? 0x0f : 0x07);
            st506_at_log("WD1003(%d) format(%d,%d)\n",
                         mfm->drvsel, mfm->cylinder, head);
#endif
            do_seek(mfm);
            if (get_sector_format(mfm, &addr) || !mfm->secount || mfm->secount > drive->spt) {
                mfm_transfer_error(mfm, ERR_ID_NOT_FOUND, 1);
                break;
            }

#ifdef PHYSICAL_STORAGE
            /* WD interleave table in physical order. The low byte marks
               a bad sector, the high byte is the sector ID to write. */
            uint8_t table[sizeof(mfm->buffer)];
            for (unsigned i = 0; i < mfm->secount; ++i) {
                table[2 * i]     = mfm->buffer[i] & 0x80;
                table[2 * i + 1] = mfm->buffer[i] >> 8;
            }
            mfm_precomp(mfm);
            if (hdd_image_format_track(drive->hdd_num, addr, mfm->secount, table) < 0) {
                mfm_transfer_error(mfm, ERR_ABRT, 1);
                break;
            }
#else
            hdd_image_zero(drive->hdd_num, addr, mfm->secount);
#endif
            mfm->secount = 0;
            mfm->status = STAT_READY | STAT_DSC;
            irq_raise(mfm);
            ui_sb_update_icon_write(SB_HDD | HDD_BUS_MFM, 0);
            break;
        }
        case CMD_DIAGNOSE:
            st506_at_log("WD1003(%d) diag\n", mfm->drvsel);

            /* This is basically controller diagnostics - it resets drive select to 0,
               and resets error and status to ready, DSC, and no error detected. */
            mfm->drvsel = 0;
            drive       = &mfm->drives[mfm->drvsel];

            drive->steprate = 0x0f;
            mfm->error      = 1;
            mfm->status     = STAT_READY | STAT_DSC;
            irq_raise(mfm);
            break;

        case CMD_SET_PARAMETERS:
            /*
             * NOTE:
             *
             * We currently just set these parameters, and
             * never bother to check if they "fit within"
             * the actual parameters, as determined by the
             * image loader.
             *
             * The difference in parameters is OK, and
             * occurs when the BIOS or operating system
             * decides to use a different translation
             * scheme, but either way, it SHOULD always
             * fit within the actual parameters!
             *
             * We SHOULD check that here!! --FvK
             */
            drive->cfg_spt = mfm->secount;
            drive->cfg_hpc = mfm->head + 1;

            st506_at_log("WD1003(%d) parameters: tracks=%d, spt=%i, hpc=%i\n",
                         mfm->drvsel, drive->tracks,
                         drive->cfg_spt, drive->cfg_hpc);

            mfm->command = 0x00;
            mfm->status  = STAT_READY | STAT_DSC;
            mfm->error   = 1;
            irq_raise(mfm);
            break;

        default:
            st506_at_log("WD1003(%d) callback on unknown command %02x\n",
                         mfm->drvsel, mfm->command);
            mfm->status = STAT_READY | STAT_ERR | STAT_DSC;
            mfm->error  = ERR_ABRT;
            irq_raise(mfm);
            break;
    }
}

static void
loadhd(mfm_t *mfm, int c, int d, UNUSED(const char *fn))
{
    drive_t *drive = &mfm->drives[c];

    if (!hdd_image_load(d)) {
        drive->present = 0;

        return;
    }

#ifdef PHYSICAL_STORAGE
    hdd_preset_apply(d);
#endif
    drive->spt     = hdd[d].spt;
    drive->hpc     = hdd[d].hpc;
    drive->tracks  = hdd[d].tracks;
    drive->hdd_num = d;
    drive->present = 1;
}

static void *
mfm_init(UNUSED(const device_t *info))
{
    mfm_t *mfm;
    int    c;

    st506_at_log("WD1003: ISA MFM/RLL Fixed Disk Adapter initializing ...\n");
    mfm = calloc(1, sizeof(mfm_t));

    c = 0;
    for (uint8_t d = 0; d < HDD_NUM; d++) {
        if ((hdd[d].bus_type == HDD_BUS_MFM) && (hdd[d].mfm_channel < MFM_NUM)) {
            loadhd(mfm, hdd[d].mfm_channel, d, hdd[d].fn);

            st506_at_log("WD1003(%d): (%s) geometry %d/%d/%d\n", c, hdd[d].fn,
                         (int) hdd[d].tracks, (int) hdd[d].hpc, (int) hdd[d].spt);

            if (++c >= MFM_NUM)
                break;
        }
    }

    mfm->status = STAT_READY | STAT_DSC; /* drive is ready */
    mfm->error  = 1;                     /* no errors */

    io_sethandler(0x01f0, 1,
                  mfm_read, mfm_readw, NULL, mfm_write, mfm_writew, NULL, mfm);
    io_sethandler(0x01f1, 7,
                  mfm_read, mfm_readw, NULL, mfm_write, mfm_writew, NULL, mfm);
    io_sethandler(0x03f6, 1,
                  mfm_read, NULL, NULL, mfm_write, NULL, NULL, mfm);

    timer_add(&mfm->callback_timer, do_callback, mfm, 0);

    ui_sb_update_icon(SB_HDD | HDD_BUS_MFM, 0);
    ui_sb_update_icon_write(SB_HDD | HDD_BUS_MFM, 0);

    return mfm;
}

static void
mfm_close(void *priv)
{
    mfm_t *mfm = (mfm_t *) priv;

    for (uint8_t d = 0; d < 2; d++) {
        const drive_t *drive = &mfm->drives[d];

        hdd_image_close(drive->hdd_num);
    }

    free(mfm);

    ui_sb_update_icon(SB_HDD | HDD_BUS_MFM, 0);
    ui_sb_update_icon_write(SB_HDD | HDD_BUS_MFM, 0);
}

const device_t st506_at_wd1003_device = {
    .name          = "WD1003-WAH (MFM/RLL)",
    .internal_name = "st506_at",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = mfm_init,
    .close         = mfm_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "WD1003-WAH"
};
