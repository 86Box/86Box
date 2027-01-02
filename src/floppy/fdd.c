/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the floppy drive emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *          Toni Riikonen, <riikonen.toni@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2018-2019 Fred N. van Kempen.
 *          Copyright 2025 Toni Riikonen.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <stdlib.h>

#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/machine.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/ui.h>
#include <86box/fdd.h>
#include <86box/media.h>

#include <86box/fdd_86f.h>
#include <86box/fdd_fdi.h>
#include <86box/fdd_d88.h>
#include <86box/fdd_nfd.h>
#include <86box/fdd_imd.h>
#include <86box/fdd_img.h>
#include <86box/fdd_kryoflux.h>
#include <86box/fdd_pcjs.h>
#include <86box/fdd_pfi.h>
#include <86box/fdd_pri.h>
#include <86box/fdd_psi.h>
#include <86box/fdd_scp.h>
#include <86box/fdd_mfm.h>
#include <86box/fdd_td0.h>
#include <86box/fdd_tape.h>
#include <86box/fdd_audio.h>
#ifdef PHYSICAL_STORAGE
#    include <86box/storage_physics.h>
#endif
#include <86box/disksizes.h>
#include <86box/fat_image.h>
#include <86box/plat_floppy_ioctl.h>

/* Flags:
   Bit  0:  300 rpm supported;
   Bit  1:  360 rpm supported;
   Bit  2:  size (0 = 3.5", 1 = 5.25");
   Bit  3:  sides (0 = 1, 1 = 2);
   Bit  4:  double density supported;
   Bit  5:  high density supported;
   Bit  6:  extended density supported;
   Bit  7:  double step for 40-track media;
   Bit  8:  invert DENSEL polarity;
   Bit  9:  ignore DENSEL;
   Bit 10:  drive is a PS/2 drive;
*/
#define FLAG_RPM_300       1
#define FLAG_RPM_360       2
#define FLAG_525           4
#define FLAG_DS            8
#define FLAG_HOLE0         16
#define FLAG_HOLE1         32
#define FLAG_HOLE2         64
#define FLAG_DOUBLE_STEP   128
#define FLAG_INVERT_DENSEL 256
#define FLAG_IGNORE_DENSEL 512
#define FLAG_PS2           1024

enum {
    FDD_OP_NONE = 0,
    FDD_OP_READ,
    FDD_OP_WRITE,
    FDD_OP_COMPARE,
    FDD_OP_READADDR,
    FDD_OP_FORMAT
};

/* BIOS boot status tracking */
static bios_boot_status_t bios_boot_status = BIOS_BOOT_POST;

fdd_drive_t drives[FDD_NUM];

#ifdef PHYSICAL_STORAGE
/* Keep the selected image open across a live insertion. The UI sees its
   path immediately, but the controller has no format callbacks until the
   disk is seated. A swap can have both sensor transitions outstanding. */
static struct {
    pc_timer_t   eject_timer, insert_timer;
    fdd_format_t format;
    int          ejecting, inserting, loaded_track;
} transport[FDD_NUM];
#endif

int
fdd_disk_changed(const fdd_drive_t *drv)
{
#ifdef PHYSICAL_STORAGE
    /* Unclamping drops READY and INDEX before the disk clears the sensor. */
    if (transport[drv->id].ejecting)
        return drv->changed;
#endif
    return drv->changed || drv->empty;
}

static void
fdd_ready_spinup_complete(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    drv->ready_spinup = 0;
}

static void
fdd_ready_cancel(fdd_drive_t *drv)
{
    timer_disable(&drv->ready_timer);
    drv->ready_spinup = 0;
}

void
fdd_set_ready_delay_us(void *priv, uint32_t us)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv != NULL)
        drv->ready_delay_us = us;
}

static void
fdd_ready_start_spinup(fdd_drive_t *drv)
{
    if (!drv->motoron || drv->empty || !fdd_get_flags(drv)) {
        fdd_ready_cancel(drv);
        return;
    }
    uint64_t spinup_us = drv->ready_delay_us;
    if (spinup_us == 0) {
        const int rpm = fdd_getrpm(drv);
        spinup_us     = rpm > 0 ? 120000000ULL / (uint64_t) rpm : 400000ULL;
    }
    if (!drv->ready_timer.callback)
        timer_add(&drv->ready_timer, fdd_ready_spinup_complete, drv, 0);
    drv->ready_spinup = 1;
    timer_set_delay_u64(&drv->ready_timer, spinup_us * TIMER_USEC);
}

int
fdd_is_ready(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    return drv && fdd_get_flags(drv) && drv->motoron && !drv->empty && !drv->ready_spinup;
}

static const struct
{
    const char *ext;
    void (*load)(void *priv, char *fn);
    void (*close)(void *priv);
    int size;
} loaders[] = {
    { "001",  img_load,  img_close,  -1 },
    { "002",  img_load,  img_close,  -1 },
    { "003",  img_load,  img_close,  -1 },
    { "004",  img_load,  img_close,  -1 },
    { "005",  img_load,  img_close,  -1 },
    { "006",  img_load,  img_close,  -1 },
    { "007",  img_load,  img_close,  -1 },
    { "008",  img_load,  img_close,  -1 },
    { "009",  img_load,  img_close,  -1 },
    { "010",  img_load,  img_close,  -1 },
    { "12",   img_load,  img_close,  -1 },
    { "144",  img_load,  img_close,  -1 },
    { "360",  img_load,  img_close,  -1 },
    { "720",  img_load,  img_close,  -1 },
    { "86F",  d86f_load, d86f_close, -1 },
    { "BIN",  img_load,  img_close,  -1 },
    { "CQ",   img_load,  img_close,  -1 },
    { "CQM",  img_load,  img_close,  -1 },
    { "D88",  d88_load,  d88_close,  -1 },
    { "DDI",  img_load,  img_close,  -1 },
    { "DSK",  img_load,  img_close,  -1 },
    { "FDI",  fdi_load,  fdi_close,  -1 },
    { "FDF",  img_load,  img_close,  -1 },
    { "FLP",  img_load,  img_close,  -1 },
    { "HDM",  img_load,  img_close,  -1 },
    { "IMA",  img_load,  img_close,  -1 },
    { "IMD",  imd_load,  imd_close,  -1 },
    { "IMG",  img_load,  img_close,  -1 },
    { "JSON", pcjs_load, pcjs_close, -1 },
    { "MFM",  mfm_load,  mfm_close,  -1 },
    { "NFD",  nfd_load,  nfd_close,  -1 },
    { "PFI",  pfi_load,  pfi_close,  -1 },
    { "PRI",  pri_load,  pri_close,  -1 },
    { "PSI",  psi_load,  psi_close,  -1 },
    { "RAW",  kryoflux_load, kryoflux_close, -1 },
    { "SCP",  scp_load,  scp_close,  -1 },
    { "TD0",  td0_load,  td0_close,  -1 },
    { "VFD",  img_load,  img_close,  -1 },
    { "XDF",  img_load,  img_close,  -1 },
    { 0,      0,         0,          0  }
};

static const struct {
    int         max_track;
    int         flags;
    const char *name;
    const char *internal_name;
} drive_types[] = {
    /* None */
    { 0,  0,                                                                                                       "None",                    "none"            },
    /* 5.25" 1DD */
    { 43, FLAG_RPM_300 | FLAG_525 | FLAG_HOLE0,                                                                    "5.25\" 180k",             "525_1dd"         },
    /* 5.25" DD */
    { 43, FLAG_RPM_300 | FLAG_525 | FLAG_DS | FLAG_HOLE0,                                                          "5.25\" 360k",             "525_2dd"         },
    /* 5.25" QD */
    { 86, FLAG_RPM_300 | FLAG_525 | FLAG_DS | FLAG_HOLE0 | FLAG_DOUBLE_STEP,                                       "5.25\" 720k",             "525_2qd"         },
    /* 5.25" HD */
    { 86, FLAG_RPM_360 | FLAG_525 | FLAG_DS | FLAG_HOLE0 | FLAG_HOLE1 | FLAG_DOUBLE_STEP | FLAG_PS2,               "5.25\" 1.2M",             "525_2hd"         },
    /* 5.25" HD Dual RPM */
    { 86, FLAG_RPM_300 | FLAG_RPM_360 | FLAG_525 | FLAG_DS | FLAG_HOLE0 | FLAG_HOLE1 | FLAG_DOUBLE_STEP,           "5.25\" 1.2M 300/360 RPM", "525_2hd_dualrpm" },
    /* 3.5" 1DD */
    { 86, FLAG_RPM_300 | FLAG_HOLE0 | FLAG_DOUBLE_STEP,                                                            "3.5\" 360k",              "35_1dd"          },
    /* 3.5" DD, Equivalent to TEAC FD-235F */
    { 86, FLAG_RPM_300 | FLAG_DS | FLAG_HOLE0 | FLAG_DOUBLE_STEP,                                                  "3.5\" 720k",              "35_2dd"          },
    /* 3.5" HD, Equivalent to TEAC FD-235HF */
    { 86, FLAG_RPM_300 | FLAG_DS | FLAG_HOLE0 | FLAG_HOLE1 | FLAG_DOUBLE_STEP | FLAG_PS2,                          "3.5\" 1.44M",             "35_2hd"          },
    /* TODO: 3.5" DD, Equivalent to TEAC FD-235GF */
    //    { 86, FLAG_RPM_300 | FLAG_RPM_360 | FLAG_DS | FLAG_HOLE0 | FLAG_HOLE1 | FLAG_DOUBLE_STEP, "3.5\" 1.25M", "35_2hd_2mode" },
    /* 3.5" HD 3-Mode, Equivalent to TEAC FD-235HG */
    { 86, FLAG_RPM_300 | FLAG_RPM_360 | FLAG_DS | FLAG_HOLE0 | FLAG_HOLE1 | FLAG_DOUBLE_STEP | FLAG_PS2,           "3.5\" 1.44M/1.25M 300/360 RPM", "35_2hd_3mode"    },
    /* 3.5" ED, Equivalent to TEAC FD-235J */
    { 86, FLAG_RPM_300 | FLAG_DS | FLAG_HOLE0 | FLAG_HOLE1 | FLAG_HOLE2 | FLAG_DOUBLE_STEP,                        "3.5\" 2.88M",             "35_2ed"          },
    /* 3.5" ED Dual RPM, Equivalent to TEAC FD-335J */
    { 86, FLAG_RPM_300 | FLAG_RPM_360 | FLAG_DS | FLAG_HOLE0 | FLAG_HOLE1 | FLAG_HOLE2 | FLAG_DOUBLE_STEP,         "3.5\" 2.88M 300/360 RPM", "35_2ed_dualrpm"  },
    /* End of list */
    { -1, -1,                                                                                                      "",                        ""                }
};

#ifdef ENABLE_FDD_LOG
int fdd_do_log = ENABLE_FDD_LOG;

static void
fdd_log(const char *fmt, ...)
{
    va_list ap;
    char    timebuf[32];
    char    fullbuf[1056]; /* 32 + 1024 bytes for timestamp + message */

    if (fdd_do_log) {
        uint32_t ticks        = plat_get_ticks();
        uint32_t seconds      = ticks / 1000;
        uint32_t milliseconds = ticks % 1000;

        snprintf(timebuf, sizeof(timebuf), "[%07u.%03u] ", seconds, milliseconds);

        va_start(ap, fmt);
        strcpy(fullbuf, timebuf);
        vsnprintf(fullbuf + strlen(timebuf), sizeof(fullbuf) - strlen(timebuf), fmt, ap);
        va_end(ap);

        pclog("%s", fullbuf);
    }
}
#else
#    define fdd_log(fmt, ...)
#endif

/*
 * BIOS boot status functions
 *
 * These functions track whether the system is in BIOS POST (Power-On Self Test)
 * or has transitioned to normal operation. The POST state is set on:
 *   - System hard reset (fdd_reset)
 *   - FDC soft reset (fdd_boot_status_reset)
 *
 * POST is considered complete when the first floppy read operation occurs,
 * indicating that BIOS has finished POST and is attempting to boot.
 */
bios_boot_status_t
fdd_get_boot_status(void)
{
    return bios_boot_status;
}

void
fdd_set_boot_status(bios_boot_status_t status)
{
    if (bios_boot_status != status) {
        fdd_log("BIOS boot status changed: %s -> %s\n",
                bios_boot_status == BIOS_BOOT_POST ? "POST" : "NORMAL",
                status == BIOS_BOOT_POST ? "POST" : "NORMAL");
        bios_boot_status = status;
    }
}

void
fdd_boot_status_reset(void)
{
    fdd_log("BIOS boot status reset to POST\n");
    bios_boot_status = BIOS_BOOT_POST;
}

int
fdd_is_post_complete(void)
{
    return (bios_boot_status == BIOS_BOOT_NORMAL);
}

void
fdd_set_audio_profile(void *priv, int profile)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;
    if ((profile < 0) || (profile >= FDD_AUDIO_PROFILE_MAX))
        profile = 0;
    drv->audio_profile = profile;
}

int
fdd_get_audio_profile(void *priv)
{
    const fdd_drive_t *drv = (fdd_drive_t *) priv;
    int                ret = 0;

    if (drv != NULL)
        ret = drv->audio_profile;

    return ret;
}

char *
fdd_getname(const int type)
{
    return (char *) drive_types[type].name;
}

char *
fdd_get_internal_name(const int type)
{
    return (char *) drive_types[type].internal_name;
}

int
fdd_get_from_internal_name(char *s)
{
    int c   = 0;
    int ret = 0;

    while (strlen(drive_types[c].internal_name)) {
        if (!strcmp((char *) drive_types[c].internal_name, s)) {
            ret = c;
            break;
        }
        c++;
    }

    return ret;
}

/* This is needed for the dump as 86F feature. */
void
fdd_do_seek(void *priv, const int track)
{
    const fdd_drive_t *drv = (fdd_drive_t *) priv;

    if ((drv != NULL) && (drv->fmt.seek != NULL))
        drv->fmt.seek(priv, track);
}

static void
fdd_do_seek_ex(const void *priv, const int track)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

    if (fdd_tape_present(drv))
        fdd_do_seek(drv, track);
    else {
        const int      head = fdd_get_head(drv);
        uint32_t       pos  = d86f_get_track_pos(drv);
        const uint32_t old  = d86f_get_raw_size(drv, head);

        fdd_do_seek(drv, track);

        const uint32_t new  = d86f_get_raw_size(drv, head);
        pos                 = (uint32_t) round((((double) pos) / ((double) old)) * ((double) new));
        d86f_set_track_pos(drv, pos);
    }
}

void
fdd_forced_seek(void *priv, const int track_diff)
{
    fdd_drive_t *drv     = (fdd_drive_t *) priv;

    drv->track += track_diff;

    if (drv->track < 0)
        drv->track = 0;

    if (drv->track > drive_types[drv->type].max_track)
        drv->track = drive_types[drv->type].max_track;

    fdd_do_seek_ex(drv, drv->track);
}

void
fdd_cancel_seek(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (!drv)
        return;
    if (drv->seek_timer.callback)
        timer_disable(&drv->seek_timer);
    if (drv->seek_in_progress && !fdd_tape_present(drv))
        fdd_do_seek_ex(drv, drv->track);
    drv->seek_in_progress = drv->pending.pending = drv->step_remaining = 0;
    drv->pending.op = FDD_OP_NONE;
}

/* Advance the carriage on STEP, not when the command byte is accepted.
   An end stop blocks motion but the driver still receives the pulse. */
static void
fdd_step_pulse(fdd_drive_t *drv)
{
#ifdef PHYSICAL_STORAGE
    storage_physics_pulse(drv->id, drv->step_direction);
#endif
    drv->track += drv->step_direction;
    if (drv->track < 0)
        drv->track = 0;
    if (drv->track > drive_types[drv->type].max_track)
        drv->track = drive_types[drv->type].max_track;
    --drv->step_remaining;
    if (drv->step_recal && fdd_track0(drv))
        drv->step_remaining = 0;
}

static void
fdd_seek_complete_callback(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv->step_remaining > 0) {
        fdd_step_pulse(drv);
        timer_advance_u64(&drv->seek_timer, drv->step_ticks);
        return;
    }
    drv->seek_in_progress = 0;

    fdd_log("fdd_seek_complete_callback(drive=%d) - TIMER FIRED! seek_in_progress=1\n",
            drv->id);
    fdd_log("Notifying FDC of seek completion\n");
    fdd_do_seek_ex(drv, drv->track);

    int had_pending = drv->pending.pending;
    if (had_pending) {
        fdd_pending_op_t *po = &drv->pending;
        fdd_log("Starting deferred op %d after seek on drive %d (trk=%d, side=%d, sec=%d)\n",
                po->op, drv->id, po->track, po->side, po->sector);

        switch (po->op) {
            case FDD_OP_READ:
                if (drv->fmt.readsector)
                    drv->fmt.readsector(drv, po->sector, po->track, po->side, po->density, po->sector_size);
                break;
            case FDD_OP_WRITE:
                if (drv->fmt.writesector)
                    drv->fmt.writesector(drv, po->sector, po->track, po->side, po->density, po->sector_size);
                break;
            case FDD_OP_COMPARE:
                if (drv->fmt.comparesector)
                    drv->fmt.comparesector(drv, po->sector, po->track, po->side, po->density, po->sector_size);
                break;
            case FDD_OP_READADDR:
                if (drv->fmt.readaddress)
                    drv->fmt.readaddress(drv, po->side, po->density);
                break;
            case FDD_OP_FORMAT:
                if (drv->fmt.format)
                    drv->fmt.format(drv, po->side, po->density, po->fill);
                break;
            default:
                break;
        }

        po->pending = 0;
        po->op      = FDD_OP_NONE;
    }

    if (drv->ctrl && (!had_pending || fdd_tape_present(drv) ||
                      (drv->ctrl->needs_seek_irq && drv->ctrl->needs_seek_irq(drv->ctrl_priv))))
        drv->ctrl->seek_complete_interrupt(drv->ctrl_priv, drv->id & 3);
}

/*
   Whether an I/O request has to wait for a seek to finish first.
   Applies only if this is not a tape drive.
 */
static int
fdd_defer_op(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return drv->seek_in_progress && !fdd_tape_present(drv);
}

void
fdd_seek(void *priv, const int track_diff)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    fdd_log("fdd_seek(drive=%d, track_diff=%d)\n", drv->id, track_diff);
    if (track_diff == 0)
        return;

    if (drv->seek_in_progress) {
        fdd_log("Seek already in progress for drive %d, ignoring new seek request\n",
                drv->id);
        return;
    }

    if (fdd_tape_present(drv)) {
        /*
           A floppy tape drive has no cylinders and no head to position: it
           counts the step pulses in each burst and reads them as a QIC-117
           command. So hand it the pulse count directly and leave the track
           position alone - tracking an absolute head position would clamp
           at the end of travel and leave the drive permanently deaf, since
           the host zeroes the controller's cylinder counter between
           commands while the pulses keep coming in the same direction.

           The seek must also complete promptly: the host sends one command
           per seek and waits for the interrupt each time.
         */
        const int step_time_us = fdd_tape_step(drv, abs(track_diff));

        drv->seek_in_progress = 1;

        if (!drv->seek_timer.callback)
            timer_add(&drv->seek_timer, fdd_seek_complete_callback, drv, 0);

        timer_set_delay_u64(&drv->seek_timer, (uint64_t) step_time_us * TIMER_USEC);
        return;
    }

    int old_track = drv->track;
    const int ibm5140 = (drv->ctrl != NULL) &&
                        drv->ctrl->is_ibm5140(drv->ctrl_priv);
    const int degated = ibm5140 &&
                        drv->ctrl->is_interface_gated(drv->ctrl_priv);

    if (!degated)
        drv->track += track_diff;

    if (drv->track < 0)
        drv->track = 0;

    if (drv->track > drive_types[drv->type].max_track)
        drv->track = drive_types[drv->type].max_track;


    if (!degated && (!ibm5140 || !drv->empty))
        drv->changed = 0;

    if (drv->turbo) {
        fdd_do_seek_ex(drv, drv->track);
    } else {
#ifndef PHYSICAL_STORAGE
        /* Trigger appropriate audio for track movements */
        int actual_track_diff = abs(old_track - drv->track);
        if (actual_track_diff > 0) {
            /* Multi-track seek */
            fdd_audio_play_multi_track_seek(drv, old_track,
                                            drv->track);
        }

#endif
        drv->seek_in_progress = 1;
        if (!drv->seek_timer.callback)
            timer_add(&drv->seek_timer, fdd_seek_complete_callback, drv, 0);

        drv->step_remaining = 0;
#ifdef PHYSICAL_STORAGE
        const int timed_steps = 1;
        storage_physics_fdd(drv->id, fdd_is_525(drv), drive_types[drv->type].max_track,
                            drv->motoron, fdd_getrpm(drv), old_track, 0);
#else
        const int timed_steps = drv->ctrl && drv->ctrl->needs_seek_irq && drv->ctrl->needs_seek_irq(drv->ctrl_priv);
#endif
        if (timed_steps && !degated) {
            static const unsigned rates[] = {500, 300, 250, 1000, 500, 2000};
            const int rate = drv->ctrl && drv->ctrl->get_bit_rate ? drv->ctrl->get_bit_rate(drv->ctrl_priv) : 0;
            const unsigned kbps = (rate >= 0 && rate < 6) ? rates[rate] : 500;
            const double us = ibm5140 ? 6000.0 : (16 - (drv->xfer.step_rate & 15)) * 500000.0 / kbps;
            drv->step_ticks = (uint64_t) (us * TIMER_USEC);
            drv->step_recal = (drv->xfer.command & 0x1f) == 0x07;
            drv->step_direction = track_diff > 0 ? 1 : -1;
            drv->step_remaining = abs(track_diff);
            drv->track = old_track;
            if (drv->step_recal && fdd_track0(drv))
                drv->step_remaining = 0;
            else
                fdd_step_pulse(drv);
            timer_set_delay_u64(&drv->seek_timer, drv->step_ticks);
            return;
        }
#ifdef PHYSICAL_STORAGE
        double seek_time_us = 6000.0 * abs(track_diff);
#else
        /* Determine seek direction - seeking down means moving toward track 0 */
        const int is_seek_down = (drv->track < old_track);

        /* Get seek timings from audio profile configuration with direction awareness */
        const int step_count = ibm5140 && !degated &&
                               ((drv->xfer.command & 0x1f) == 0x07) ?
                               actual_track_diff : abs(track_diff);
        double seek_time_us = ibm5140 ? 6000.0 * step_count :
                              fdd_audio_get_seek_time(drv, actual_track_diff,
                                                      is_seek_down);
#endif
        if (seek_time_us < 1) {
            seek_time_us = DEFAULT_SEEK_TIME_MS * 1000;
        }

        fdd_log("Seek timing for drive %d: %.2f µs (%s)\n",
                drv->id, seek_time_us, (drv->track < old_track) ? "DOWN" : "UP");
        const uint64_t seek_delay_us = (uint64_t) (seek_time_us * (double) TIMER_USEC);
        timer_set_delay_u64(&drv->seek_timer, seek_delay_us);
    }
}

int
fdd_track0(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return 0;

    fdd_log("fdd_track0(drive=%d)\n", drv->id);

    /* On a floppy tape drive, TRK0 is the drive's result line. */
    if (fdd_tape_present(drv))
        return fdd_tape_track0(drv);

    /* If drive is disabled, TRK0 never gets set. */
    if (!drive_types[drv->type].max_track)
        return 0;

    return !drv->track;
}

int
fdd_get_type_max_track(int type)
{
    if (type < 0 || type >= (int) (sizeof(drive_types) / sizeof(drive_types[0])))
        return 0;

    return drive_types[type].max_track;
}

int
fdd_current_track(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return drv->track;
}

int
fdd_type_invert_densel(int type)
{
    int ret;

    if (drive_types[type].flags & FLAG_PS2) {
        /* The Model 25/30 planar also belongs to the 7690, whose display
           name does not contain "PS/2". Its drive wiring is unchanged. */
        ret = (machines[machine].init == machine_ps2_8086_init) ||
              (!!strstr(machine_getname(machine), "PS/1")) ||
              (!!strstr(machine_getname(machine), "PS/2")) ||
              (!!strstr(machine_getname(machine), "PS/55")) ||
              (!!strstr(machine_getname(machine), "PC-98"));
    } else
        ret = drive_types[type].flags & FLAG_INVERT_DENSEL;

    return ret;
}

void
fdd_set_densel(const int bus, const int densel)
{
    for (uint8_t i = 0; i < 4; i++) {
        fdd_drive_t *drv = &(drives[bus + i]);

#ifdef PHYSICAL_STORAGE
        const int old_rpm = drv->motoron ? fdd_getrpm(drv) : 0;
#endif
        if (fdd_type_invert_densel(drv->type))
            drv->densel = densel ^ 1;
        else
            drv->densel = densel;
#ifdef PHYSICAL_STORAGE
        if (old_rpm && old_rpm != fdd_getrpm(drv))
            storage_physics_fdd(drv->id, fdd_is_525(drv), drive_types[drv->type].max_track,
                                1, fdd_getrpm(drv), drv->track, 0);
#endif
    }
}

int
fdd_getrpm(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    int densel = 0;
    int hole;

    hole   = fdd_hole(drv);
    densel = drv->densel;

    if (fdd_type_invert_densel(drv->type))
        densel ^= 1;

    if (!(drive_types[drv->type].flags & FLAG_RPM_360))
        return 300;
    if (!(drive_types[drv->type].flags & FLAG_RPM_300))
        return 360;

    if (drive_types[drv->type].flags & FLAG_525)
        return densel ? 360 : 300;
    else {
        /* fdd_hole(drive) returns 0 for double density media, 1 for high density, and 2 for extended density. */
        if (hole == 1)
            return densel ? 300 : 360;
        else
            return 300;
    }
}

int
fdd_can_read_medium(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    int hole = fdd_hole(drv);

    hole = 1 << (hole + 4);

    return !!(fdd_get_flags(drv) & hole);
}

int
fdd_doublestep_40(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return !!(drive_types[drv->type].flags & FLAG_DOUBLE_STEP);
}

int
fdd_is_pcjx_360(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if ((drv == NULL) || !machine_is_pcjx(machine))
        return 0;

    const int flags = fdd_get_flags(drv);
    return (drive_types[drv->type].max_track >= 80) &&
           !(flags & FLAG_525) && ((flags & (FLAG_DS | FLAG_HOLE0)) == (FLAG_DS | FLAG_HOLE0));
}

void
fdd_set_type(void *priv, int type)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv->folder_image && drv->type != type)
        fdd_close(drv);
    if (fdd_type_invert_densel(drv->type) != fdd_type_invert_densel(type))
        drv->densel ^= 1;
    drv->type = type;
}

int
fdd_get_type(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return drv->type;
}

int
fdd_get_flags(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    /* A floppy tape drive answers on this drive select line instead of
       whatever floppy drive may be configured on it. */
    if (fdd_tape_present(drv))
        return fdd_tape_get_flags(drv);

    return drive_types[drv->type].flags;
}

int
fdd_type_is_525(int type)
{
    if (type <= 0 || type >= ((int) (sizeof(drive_types) / sizeof(drive_types[0])) - 1))
        return 0;

    return !!(drive_types[type].flags & FLAG_525);
}

int
fdd_is_525(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return fdd_get_flags(drv) & FLAG_525;
}

int
fdd_supports_360_rpm(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return fdd_get_flags(drv) & FLAG_RPM_360;
}

int
fdd_is_dd(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return (fdd_get_flags(drv) & 0x70) == 0x10;
}

int
fdd_is_hd(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return fdd_get_flags(drv) & FLAG_HOLE1;
}

int
fdd_is_ed(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return fdd_get_flags(drv) & FLAG_HOLE2;
}

int
fdd_is_double_sided(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return fdd_get_flags(drv) & FLAG_DS;
}

void
fdd_set_head(void *priv, int head)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    fdd_log("fdd_set_head(%d, %d)\n", drv->id, head);
    if (head && !fdd_is_double_sided(drv))
        drv->head = 0;
    else
        drv->head = head;
}

int
fdd_get_head(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    int          ret = 0;

    if (fdd_is_double_sided(drv))
        ret = drv->head;

    return ret;
}

void
fdd_set_turbo(void *priv, const int turbo)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    drv->turbo = turbo;
}

int
fdd_get_turbo(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return drv->turbo;
}

void
fdd_set_check_bpb(void *priv, int check_bpb)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    drv->check_bpb = check_bpb;
}

int
fdd_get_check_bpb(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return drv->check_bpb;
}

int
fdd_get_densel(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    return drv->densel;
}

static __inline uint64_t fdd_byteperiod(void *priv);

static void
fdd_seat_media(fdd_drive_t *drv, int seek)
{
    drv->empty = 0;
    fdd_ready_start_spinup(drv);
    if (seek)
        fdd_forced_seek(drv, 0);
    drv->changed = 1;
    /* A drive with its motor already running may have no poll timer. */
    if (drv->motoron)
        timer_set_delay_u64(&drv->poll_time, fdd_byteperiod(drv));
}

static void
fdd_media_inserted(fdd_drive_t *drv)
{
    fdd_seat_media(drv, 1);
    ui_sb_update_icon_wp(SB_FLOPPY | drv->id, drv->writeprot);
}

#ifdef PHYSICAL_STORAGE
static void
fdd_eject_complete(void *priv)
{
    fdd_drive_t *drv = priv;
    transport[drv->id].ejecting = 0;
    drv->changed = 1;
}

static void
fdd_insert_complete(void *priv)
{
    fdd_drive_t *drv = priv;
    const unsigned id = drv->id;
    if (!transport[id].inserting)
        return;
    transport[id].inserting = 0;
    drv->fmt = transport[id].format;
    /* The carriage and motor may have moved during loading. */
    fdd_seat_media(drv, drv->track != transport[id].loaded_track);
}

static int
fdd_transport_timer(fdd_drive_t *drv, int insert, int rpm)
{
    const unsigned id = drv->id;
    pc_timer_t *timer = insert ? &transport[id].insert_timer : &transport[id].eject_timer;
    const uint32_t us = storage_physics_fdd_media(id, fdd_is_525(drv),
                                                 drive_types[drv->type].max_track,
                                                 drv->motoron, rpm, drv->track, insert);
    timer_stop(timer);
    if (!us)
        return 0;
    timer_add(timer, insert ? fdd_insert_complete : fdd_eject_complete, drv, 0);
    timer_on_auto(timer, us);
    return timer_is_enabled(timer);
}

/* Called only by live media operations, under runctl_sync_pause(). The
   engine includes the remainder of an eject in the next insert deadline.
   Startup loads and physical host devices bypass the simulated transport. */
static int
fdd_image_rpm(fdd_drive_t *drv)
{
    return drv->type && drv->image_path[0] && !fdd_tape_present(drv) &&
           !strstr(drv->image_path, "ioctl://") ? fdd_getrpm(drv) : 0;
}

static void
fdd_transport_change(fdd_drive_t *drv, int old_rpm, int old_changed)
{
    const unsigned id = drv->id;
    if (old_rpm)
        transport[id].ejecting = fdd_transport_timer(drv, 0, old_rpm);

    if (!drv->empty) {
        const int rpm = fdd_image_rpm(drv);
        if (rpm && fdd_transport_timer(drv, 1, rpm)) {
            transport[id].format = drv->fmt;
            transport[id].loaded_track = drv->track;
            transport[id].inserting = 1;
            fdd_format_clear(drv);
            drv->empty = 1;
            drv->changed = old_changed;
            fdd_ready_cancel(drv);
        }
    }
}
#endif

/* Mounts a folder or an archive as a FAT12 disk in the drive's own format, built in memory.
   Writes go to that copy and are lost when it is ejected. */
int
fdd_mount_folder(void *priv, const char *path, int read_only, int *left_out)
{
    fdd_drive_t *drv   = (fdd_drive_t *) priv;
    int          flags = fdd_get_flags(drv);
    char         mounted_path[sizeof(drv->image_path)];

    if (left_out)
        *left_out = 0;

    if (fdd_tape_present(drv) || (drive_types[drv->type].max_track <= 0))
        return FAT_IMAGE_UNSUPPORTED;
    const int path_length = snprintf(mounted_path, sizeof(mounted_path), "%s%s", read_only ? "wp://" : "", path);
    if ((path_length < 0) || ((size_t) path_length >= sizeof(mounted_path)))
        return FAT_IMAGE_READ_ERROR;

    disk_size_t format;
    if (flags & FLAG_525) {
        if (flags & FLAG_HOLE1)
            format = disk_sizes[6]; /* 1.2M */
        else if (!(flags & FLAG_DS))
            format = disk_sizes[1]; /* 180K */
        else
            format = disk_sizes[(flags & FLAG_DOUBLE_STEP) ? 5 : 3]; /* 720K or 360K */
    } else if (flags & FLAG_HOLE2)
        format = disk_sizes[11]; /* 2.88M */
    else if (flags & FLAG_HOLE1)
        format = disk_sizes[(flags & FLAG_INVERT_DENSEL) ? 7 : 8]; /* PC-98 1.25M or 1.44M */
    else if (fdd_is_pcjx_360(drv))
        format = disk_sizes[3]; /* PC JX 40-cylinder, double-sided 360K */
    else {
        format = disk_sizes[5]; /* 720K */
        if (!(flags & FLAG_DS)) {
            /* 80-cylinder, single-sided 360K. */
            format.sides = 1;
            format.spfat = 2;
        }
    }

    fat_image_params_t params = {
        .sectors           = (uint64_t) format.tracks * format.sides * format.sectors,
        .sector_size       = 128 << format.sector_len,
        .sectors_per_track = format.sectors,
        .heads             = format.sides,
        .pc98              = format.sector_len == 3,
        .media_desc        = format.media_desc,
        .spc               = format.spc,
        .num_fats          = format.num_fats,
        .spfat             = format.spfat,
        .root_entries      = format.root_dir_entries
    };
    uint8_t           *image  = NULL;
    fat_image_result_t result = fat_image_create_mem(path, &params, &image, left_out);
    if (result != FAT_IMAGE_OK)
        return result;

    if (drv->d86f_priv)
        fdd_close(drv);
    d86f_setup(drv);
    drv->read_only = !!read_only;
    if (!img_load_ram(drv, image, &format)) {
        free(image);
        fdd_close(drv);
        return FAT_IMAGE_NO_MEMORY;
    }
    memcpy(drv->image_path, mounted_path, (size_t) path_length + 1);
    fdd_media_inserted(drv);
    ui_sb_update_icon_state(SB_FLOPPY | drv->id, 0);
    return FAT_IMAGE_OK;
}

void
fdd_load(void *priv, char *fn)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    fdd_log("fdd_load(%d, %s)\n", drv->id, fn);
    int         offs = 0;

    if (!fn)
        return;

    /* This drive select line belongs to the tape drive, not to a floppy. */
    if (fdd_tape_present(drv))
        return;

    if (strstr(fn, "wp://") == fn) {
        offs           = 5;
        drv->read_only = 1;
    }
    fn += offs;

    /* Check for physical floppy device (ioctl://) prefix */
    if (strstr(fn, "ioctl://") == fn) {
        const char *device_path = fn + 8;

        if (drv->image_path != (fn - offs)) {
            strncpy(drv->image_path, fn - offs, sizeof(drv->image_path) - 1);
            drv->image_path[sizeof(drv->image_path) - 1] = '\0';
        }

        d86f_setup(drv);

        img_load_raw_device(drv, device_path);

        if (drv->image_path[0] == '\0') {
            drv->empty = 1;
            fdd_ready_cancel(drv);
            fdd_set_head(drv, 0);
            ui_sb_update_icon_state(SB_FLOPPY | drv->id, 1);
            return;
        }

        drv->empty = 0;
        fdd_ready_start_spinup(drv);

        fdd_forced_seek(drv, 0);
        drv->changed = 1;
        ui_sb_update_icon_wp(SB_FLOPPY | drv->id, drv->writeprot);
        return;
    }

    if (fat_image_is_source(fn)) {
        if (fdd_mount_folder(drv, fn, drv->read_only, NULL) == FAT_IMAGE_OK)
            return;
        goto load_failed;
    }

    const char *p = path_get_extension(fn);
    if (p == NULL)
        return;
    FILE *fp = plat_fopen(fn, "rb");
    if (fp) {
        if (fseek(fp, -1, SEEK_END) == -1)
            fatal("fdd_load(): Error seeking to the end of the file\n");
        const int size = ftell(fp) + 1;
        fclose(fp);
        int c = 0;
        while (loaders[c].ext) {
            if (!strcasecmp(p, (char *) loaders[c].ext) && (size == loaders[c].size || loaders[c].size == -1)) {
                drv->image_close = loaders[c].close;
                if (drv->image_path != (fn - offs)) {
                    strncpy(drv->image_path, fn - offs,
                           sizeof(drv->image_path) - 1);
                    drv->image_path[sizeof(drv->image_path) - 1] = '\0';
                }
                d86f_setup(drv);
                loaders[c].load(drv, drv->image_path + offs);
                if (!drv->image_path[0])
                    goto load_failed;
#ifdef PHYSICAL_STORAGE
                /* Only transition-native formats. A sector image using
                 * the same FDC decoder is still an ideal sector source. */
                if (loaders[c].load == d86f_load || loaders[c].load == pfi_load ||
                    loaders[c].load == scp_load || loaders[c].load == kryoflux_load ||
                    loaders[c].load == pri_load || loaders[c].load == mfm_load ||
                    loaders[c].load == fdi_load)
                    d86f_flux_attach(drv);
#endif
                fdd_media_inserted(drv);
                return;
            }
            c++;
        }
    }
load_failed:
    drv->empty = 1;
    fdd_ready_cancel(drv);
    fdd_set_head(drv, 0);
    memset(drv->image_path, 0, sizeof(drv->image_path));
    ui_sb_update_icon_state(SB_FLOPPY | drv->id, 1);
}

void
fdd_format_set(fdd_drive_t *drv, const fdd_format_t *fmt)
{
    if ((drv == NULL) || (fmt == NULL))
        return;

    if (fmt->seek != NULL)
        drv->fmt.seek = fmt->seek;
    if (fmt->readsector != NULL)
        drv->fmt.readsector = fmt->readsector;
    if (fmt->writesector != NULL)
        drv->fmt.writesector = fmt->writesector;
    if (fmt->comparesector != NULL)
        drv->fmt.comparesector = fmt->comparesector;
    if (fmt->readaddress != NULL)
        drv->fmt.readaddress = fmt->readaddress;
    if (fmt->format != NULL)
        drv->fmt.format = fmt->format;
    if (fmt->hole != NULL)
        drv->fmt.hole = fmt->hole;
    if (fmt->byteperiod != NULL)
        drv->fmt.byteperiod = fmt->byteperiod;
    if (fmt->stop != NULL)
        drv->fmt.stop = fmt->stop;
    if (fmt->poll != NULL)
        drv->fmt.poll = fmt->poll;
}

void
fdd_format_clear(fdd_drive_t *drv)
{
    if (drv != NULL)
        memset(&drv->fmt, 0x00, sizeof(drv->fmt));
}

void
fdd_close(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    /* Closing a tape drive ejects the cartridge; the drive stays on the cable. */
    if (fdd_tape_present(drv)) {
        fdd_tape_eject();
        return;
    }

#ifdef PHYSICAL_STORAGE
    /* A second swap must never reinstall handlers for a closed image. */
    timer_stop(&transport[drv->id].insert_timer);
    transport[drv->id].inserting = 0;
    /* Do not dispatch a seek's deferred write into the next disk. */
    if (drv->pending.pending)
        fdd_cancel_seek(drv);
#endif

    const int pc98 = drv->ctrl && drv->ctrl->is_pc98 && drv->ctrl->is_pc98(drv->ctrl_priv);
    /* A standalone mechanical seek can finish without a disk. A deferred
     * media command must stop before its image is closed. */
    const int keep_seek = pc98 && drv->seek_in_progress && !drv->pending.pending;
    if (pc98 && !keep_seek) {
        timer_disable(&drv->seek_timer);
        memset(&drv->pending, 0, sizeof(drv->pending));
    }
    if (!keep_seek)
        drv->seek_in_progress = 0;

    d86f_stop(drv);
    if (!drv->empty && drv->ctrl && drv->ctrl->media_removed)
        drv->ctrl->media_removed(drv->ctrl_priv, drv->id & 3);

    fdd_format_clear(drv);

    if (drv->folder_image) {
        img_close(drv);
        drv->folder_image = 0;
    } else if (strstr(drv->image_path, "ioctl://") != NULL) {
        floppy_ioctl_close(drv);
        img_close(drv);
    } else if (drv->image_close)
        drv->image_close(drv);

    drv->image_close = NULL;
    drv->empty = 1;
    fdd_ready_cancel(drv);
    drv->read_only = 0;
    fdd_set_head(drv, 0);
    drv->image_path[0] = 0;
    d86f_destroy(drv);
    ui_sb_update_icon_wp(SB_FLOPPY | drv->id, 0);
    ui_sb_update_icon_state(SB_FLOPPY | drv->id, 1);
}

int
fdd_mount(const uint8_t id, const char *path, int wp, int *left_out)
{
    fdd_drive_t *drv = &drives[id];
    int          ret = FAT_IMAGE_OK;
    char         bare[MAX_IMAGE_PATH_LEN];
    char         fn[MAX_IMAGE_PATH_LEN + 8];

    if (left_out)
        *left_out = 0;

    if ((path == NULL) || (path[0] == 0x00)) {
        fdd_eject(id);
        return FAT_IMAGE_OK;
    }

    if (strstr(path, "wp://") == path) {
        path += 5;
        wp = 1;
    }

    /* Copy the path first: it may be the drive's own image_path. */
    snprintf(bare, sizeof(bare), "%s", path);
    snprintf(fn, sizeof(fn), "%s%s", wp ? "wp://" : "", bare);

    /* The CPU thread can poll any disk image while it is mounted. */
    runctl_sync_pause();
#ifdef PHYSICAL_STORAGE
    const int old_rpm = fdd_image_rpm(drv);
    const int old_changed = drv->changed;
#endif
    if (fat_image_is_source(bare)) {
        /* If the folder can't be built, the disk in the drive stays. */
        ret = fdd_mount_folder(drv, bare, wp, left_out);
    } else {
        fdd_close(drv);
        drv->read_only = !!wp;
        fdd_load(drv, fn);
    }
#ifdef PHYSICAL_STORAGE
    /* A rejected folder build can leave the old disk in place. */
    if (ret == FAT_IMAGE_OK || !drv->image_path[0])
        fdd_transport_change(drv, old_rpm, old_changed);
#endif
    runctl_sync_resume();

    media_changed(MEDIA_FLOPPY, id);

    return ret;
}

void
fdd_eject(const uint8_t id)
{
    runctl_sync_pause();
#ifdef PHYSICAL_STORAGE
    const int old_rpm = fdd_image_rpm(&drives[id]);
#endif
    fdd_close(&drives[id]);
#ifdef PHYSICAL_STORAGE
    if (old_rpm)
        fdd_transport_change(&drives[id], old_rpm, drives[id].changed);
#endif
    runctl_sync_resume();

    media_changed(MEDIA_FLOPPY, id);
}

static int
fdd_media_is_present(const uint8_t id)
{
    return drives[id].type != 0;
}

static int
fdd_media_is_empty(const uint8_t id)
{
    return drives[id].image_path[0] == 0x00;
}

static int
fdd_media_is_write_protected(const uint8_t id)
{
    return drives[id].writeprot;
}

static const char *
fdd_media_get_path(const uint8_t id)
{
    return drives[id].image_path;
}

const media_ops_t fdd_media_ops = {
    .count              = FDD_NUM,
    .is_present         = fdd_media_is_present,
    .is_empty           = fdd_media_is_empty,
    .is_write_protected = fdd_media_is_write_protected,
    .get_path           = fdd_media_get_path,
    .mount              = fdd_mount,
    .eject              = fdd_eject,
    .reload             = NULL,
};

int
fdd_hole(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    int          ret = 0;

    if ((drv != NULL) && (drv->fmt.hole != NULL))
        ret = drv->fmt.hole(drv);

    return ret;
}

int
fdd_index(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if ((drv == NULL) || !drv->motoron || drv->empty)
        return 0;

    /* The revolution phase belongs to the bitstream engine; the mechanical
       layer only asks whether the pulse is active right now. */
    return d86f_index(drv);
}

static __inline uint64_t
fdd_byteperiod(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    uint64_t     ret = 32ULL * TIMER_USEC;

    if ((drv != NULL) && (drv->fmt.byteperiod != NULL))
        ret = drv->fmt.byteperiod(drv);
#ifdef PHYSICAL_STORAGE
    /* Apply the shaft ratio after any format-specific clock events. */
    if (drv && drv->fmt.poll == d86f_poll)
        ret = d86f_flux_period(drv, ret);
#endif

    return ret;
}

void
fdd_set_motor_enable(void *priv, int motor_enable)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    motor_enable = !!motor_enable;
    fdd_log("fdd_set_motor_enable(%d, %d)\n", drv->id, motor_enable);
#ifdef PHYSICAL_STORAGE
    /* Rewriting drive select, reset or DMA with MOTOR unchanged is
       not a new mechanical command. Preserve the active read and STEP. */
    if (motor_enable != !!drv->motoron)
        storage_physics_fdd(drv->id, fdd_is_525(drv), drive_types[drv->type].max_track,
                            motor_enable, fdd_getrpm(drv), drv->track, 0);
#else
    fdd_audio_set_motor_enable(drv, motor_enable);
#endif

    if (motor_enable && !drv->motoron) {
        timer_set_delay_u64(&drv->poll_time, fdd_byteperiod(drv));
        drv->motoron = 1;
        fdd_ready_start_spinup(drv);
    } else if (!motor_enable && drv->motoron) {
        timer_disable(&drv->poll_time);
        drv->motoron = 0;
        fdd_ready_cancel(drv);
        /* An empty drive produces no index pulses. The BIOS can time out
           and stop the motor without a command completion to clear activity. */
        ui_sb_update_icon(SB_FLOPPY | drv->id, 0);
        ui_sb_update_icon_write(SB_FLOPPY | drv->id, 0);
    } else
        drv->motoron = motor_enable;
}

static void
fdd_poll(void *priv)
{
    fdd_drive_t *drv   = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

    timer_advance_u64(&drv->poll_time, fdd_byteperiod((void *) drv));

    if (drv->fmt.poll)
        drv->fmt.poll((void *) drv);

    if (drv->changed)
        drv->ctrl->diskchange_interrupt(drv->ctrl_priv, drv->id);
}

int
fdd_get_bitcell_period(int rate)
{
    int bit_rate = 250;

    switch (rate) {
        case 0: /*High density*/
            bit_rate = 500;
            break;
        case 1: /*Double density (360 rpm)*/
            bit_rate = 300;
            break;
        case 2: /*Double density*/
            bit_rate = 250;
            break;
        case 3: /*Extended density*/
            bit_rate = 1000;
            break;

        default:
            break;
    }

    return 1000000 / bit_rate * 2; /*Bitcell period in ns*/
}

void
fdd_reset(void)
{
    /* Reset boot status to POST on system reset */
    fdd_boot_status_reset();

    for (uint8_t i = 0; i < FDD_NUM; i++) {
        fdd_drive_t *drv = &drives[i];

        drives[i].id = i;
        /* timer_add() only clears the struct, so re-adding a timer that is still
           armed leaves the timer list pointing at a node whose links have just
           been zeroed; the list is then truncated when that node is popped
           and every other timer stops. Take the timer out first. */
        timer_disable(&drv->poll_time);
        timer_add(&drv->poll_time, fdd_poll, &drives[i], 0);
#ifdef PHYSICAL_STORAGE
        /* A hard reset can tear down the timer queue while retaining the
           image. Finish those strokes instead of stranding the disk. */
        if (transport[i].ejecting && !timer_is_enabled(&transport[i].eject_timer))
            fdd_eject_complete(drv);
        if (transport[i].inserting && !timer_is_enabled(&transport[i].insert_timer))
            fdd_insert_complete(drv);
#endif
        /* The poll timer is the flux engine's clock: without it the drive never
           advances and every command stalls. A system reset does not stop a spinning
           motor - boards like the Tandy 2000 strap the motor lines on and have no DOR
           to clear - so the 0 -> 1 edge never comes again in fdd_set_motor_enable().
           Restart the engine for a drive that is still turning. */
        if (drv->motoron)
            timer_set_delay_u64(&drv->poll_time, fdd_byteperiod(drv));

        /* Clear any pending seek state */
        drv->seek_in_progress = 0;
    }

    /* The tape drive keeps its own timer, which the reset has just torn down. */
    fdd_tape_init();
}

/* Four select lines with no drive on them, for a controller that finds the drive
   table full. The ids lie past the table's: no media or tape uses them. */
fdd_drive_t *
fdd_no_drives_init(void)
{
    fdd_drive_t *drv = calloc(4, sizeof(fdd_drive_t));

    for (uint8_t i = 0; i < 4; i++) {
        drv[i].id    = FDD_NUM + i;
        drv[i].empty = 1;
        timer_add(&drv[i].poll_time, fdd_poll, &drv[i], 0);
    }

    return drv;
}

void
fdd_readsector(void *priv, const int sector, const int track, const int side,
               const int density, const int sector_size)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

#ifdef PHYSICAL_STORAGE
    if (!drv->empty)
        storage_physics_fdd(drv->id, fdd_is_525(drv), drive_types[drv->type].max_track, drv->motoron, fdd_getrpm(drv), drv->track, 1);
#endif
    fdd_log("fdd_readsector(%d, %d, %d, %d, %d, %d)\n", drv->id, sector, track, side,
                                                        density, sector_size);

    /* First floppy read operation marks POST as complete */
    if (bios_boot_status == BIOS_BOOT_POST)
        fdd_set_boot_status(BIOS_BOOT_NORMAL);

    if (fdd_defer_op(drv)) {
        fdd_log("Seek in progress on drive %d, deferring READ (trk=%d->%d, side=%d, sec=%d)\n",
                drv->id, drv->track, track, side, sector);
        drv->pending = (fdd_pending_op_t) {
            .pending     = 1,
            .op          = FDD_OP_READ,
            .sector      = sector,
            .track       = track,
            .side        = side,
            .density     = density,
            .sector_size = sector_size
        };
        return;
    }

    /* No diskette (or no drive): nothing passes the head, so there are no index
       pulses, and the controller, which gives up on a sector only after two of
       them, never ends the command. The BIOS times it out (80h, not ready).
       Ending it with a missing address mark (02h) instead stopped BIOSes that
       go on to the hard disk only after a timeout (Phoenix 386 1.10) when the
       empty drive has no change line to check first (360K). */
    if (drv->fmt.readsector != NULL)
        drv->fmt.readsector(drv, sector, track, side, density, sector_size);
}

void
fdd_writesector(void *priv, const int sector, const int track, const int side,
                const int density, const int sector_size)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

#ifdef PHYSICAL_STORAGE
    if (!drv->empty)
        storage_physics_fdd(drv->id, fdd_is_525(drv), drive_types[drv->type].max_track, drv->motoron, fdd_getrpm(drv), drv->track, 2);
#endif
    fdd_log("fdd_writesector(%d, %d, %d, %d, %d, %d)\n", drv->id, sector, track, side,
            density, sector_size);

    if (fdd_defer_op(drv)) {
        fdd_log("Seek in progress on drive %d, deferring WRITE (trk=%d->%d, side=%d, sec=%d)\n",
                drv->id, drv->track, track, side, sector);
        drv->pending = (fdd_pending_op_t) {
            .pending     = 1,
            .op          = FDD_OP_WRITE,
            .sector      = sector,
            .track       = track,
            .side        = side,
            .density     = density,
            .sector_size = sector_size
        };
        return;
    }

    /* No diskette: no index pulses, the command never ends (see fdd_readsector()). */
    if (drv->fmt.writesector != NULL)
        drv->fmt.writesector(drv, sector, track, side, density, sector_size);
}

void
fdd_comparesector(void *priv, const int sector, const int track,const  int side,
                  const int density, const int sector_size)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

    if (fdd_defer_op(drv)) {
        fdd_log("Seek in progress on drive %d, deferring COMPARE (trk=%d->%d, side=%d, sec=%d)\n",
                drv->id, drv->track, track, side, sector);
        drv->pending = (fdd_pending_op_t) {
            .pending     = 1,
            .op          = FDD_OP_COMPARE,
            .sector      = sector,
            .track       = track,
            .side        = side,
            .density     = density,
            .sector_size = sector_size
        };
        return;
    }

    /* No diskette: no index pulses, the command never ends (see fdd_readsector()). */
    if (drv->fmt.comparesector != NULL)
        drv->fmt.comparesector(drv, sector, track, side, density, sector_size);
}

void
fdd_readaddress(void *priv, const int side, const int density)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

    if (fdd_defer_op(drv)) {
        fdd_log("Seek in progress on drive %d, deferring READADDRESS (trk=%d, side=%d)\n",
                drv->id, drv->track, side);
        drv->pending = (fdd_pending_op_t) {
            .pending = 1,
            .op      = FDD_OP_READADDR,
            .track   = drv->track,
            .side    = side,
            .density = density
        };
        return;
    }

    if (drv->fmt.readaddress != NULL)
        drv->fmt.readaddress(drv, side, density);
}

void
fdd_format(void *priv, int side, int density, uint8_t fill)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

    if (fdd_defer_op(drv)) {
        fdd_log("Seek in progress on drive %d, deferring FORMAT (trk=%d, side=%d)\n",
                drv->id, drv->track, side);
        drv->pending = (fdd_pending_op_t) {
            .pending = 1,
            .op      = FDD_OP_FORMAT,
            .track   = drv->track,
            .side    = side,
            .density = density,
            .fill    = fill
        };
        return;
    }

    /* No diskette: no index pulses, the command never ends (see fdd_readsector()). */
    if (drv->fmt.format != NULL)
        drv->fmt.format(drv, side, density, fill);
}

void
fdd_stop(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

    if ((drv->ctrl != NULL) && (drv->ctrl->is_pc98(drv->ctrl_priv) ||
                                drv->ctrl->is_pcjx(drv->ctrl_priv))) {
        /* Abort the pending operation, not the physical head position. */
        const int was_seeking = drv->seek_in_progress;
        timer_disable(&drv->seek_timer);
        drv->seek_in_progress = 0;
        drv->pending.pending = 0;
        drv->pending.op = FDD_OP_NONE;
        if (was_seeking)
            fdd_do_seek(drv, drv->track);
    }

    if (drv->fmt.stop != NULL)
        drv->fmt.stop(drv);
}

void
fdd_init(void)
{
    int i;

    for (i = 0; i < FDD_NUM; i++) {
        fdd_format_clear(&drives[i]);
        drives[i].id = i;
    }

    d86f_init();
    fdd_tape_init();

    for (i = 0; i < FDD_NUM; i++) {
        fdd_drive_t *drv = &drives[i];

        if (fdd_tape_present(drv))
            continue;

        fdd_load(drv, drv->image_path);
    }

    if (fdd_sounds_enabled)
        fdd_audio_init();
}

void
fdd_do_writeback(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;

    if (drv == NULL)
        return;

    /* A floppy tape drive commits each sector to its image as the transfer
       runs, and has no d86f handler behind it to flush. */
    if (fdd_tape_present(drv))
        return;

    if (drv->d86f_handler.writeback != NULL)
        drv->d86f_handler.writeback(drv);
}
