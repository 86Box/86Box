/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the NEC uPD-765 and compatible floppy disk
 *          controller.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Toni Riikonen, <riikonen.toni@gmail.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2026 Miran Grca.
 *          Copyright 2025 Toni Riikonen.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include "cpu.h"
#include <86box/io.h>
#include <86box/dma.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/ui.h>
#include <86box/fdd.h>
#include <86box/fdc.h>
#include <86box/fdc_ext.h>
#include <86box/fdd_tape.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include <86box/fifo.h>

/* The drive and bitstream layers reach this controller through fdd_ctrl_t;
   the table itself lives in fdc_common_ctrl.c. */
extern const fdd_ctrl_t fdc_ctrl;

const uint8_t command_has_drivesel[32] = {
    0, 0,
    1, /* READ TRACK */
    0,
    1, /* SENSE DRIVE STATUS */
    1, /* WRITE DATA */
    1, /* READ DATA */
    1, /* RECALIBRATE */
    0,
    1, /* WRITE DELETED DATA */
    1, /* READ ID */
    0,
    1, /* READ DELETED DATA */
    1, /* FORMAT TRACK */
    0,
    1, /* SEEK, RELATIVE SEEK */
    0,
    1, /* SCAN EQUAL */
    0, 0, 0, 0,
    1, /* VERIFY */
    0, 0,
    1, /* SCAN LOW OR EQUAL */
    0, 0, 0,
    1, /* SCAN HIGH OR EQUAL */
    0, 0
};

static void fdc_callback(void *priv);
static void fdc_rate(fdc_t *fdc, int drive);
void        fdc_error(fdc_t *fdc, int st5, int st6);

/* Interrupt and DMA, through the host of a hosted FDC. */
static void
fdc_irq(fdc_t *fdc, int set)
{
    if (fdc->host != NULL) {
        if (fdc->host->irq != NULL)
            fdc->host->irq(fdc->host_priv, set);
    } else if (fdc->irq != 0xff) {
        if (set)
            picint(1 << fdc->irq);
        else
            picintc(1 << fdc->irq);
    }
}

static int
fdc_dma_read(fdc_t *fdc)
{
    if (fdc->host != NULL)
        return fdc->host->dma_read(fdc->host_priv);

    return dma_channel_read(fdc->dma_ch);
}

static int
fdc_dma_write(fdc_t *fdc, uint8_t val)
{
    if (fdc->host != NULL)
        return fdc->host->dma_write(fdc->host_priv, val);

    return dma_channel_write(fdc->dma_ch, val);
}

static void
fdc_dma_drq(fdc_t *fdc, int set)
{
    if (fdc->host != NULL) {
        if (fdc->host->drq != NULL)
            fdc->host->drq(fdc->host_priv, set);
    } else
        dma_set_drq(fdc->dma_ch, set);
}

static int
fdc_dma_get_drq(fdc_t *fdc)
{
    return (fdc->host == NULL) && dma_get_drq(fdc->dma_ch);
}

/* A read with the DMA channel in verify mode only checks the sectors. */
static int
fdc_dma_verify(fdc_t *fdc)
{
    return (fdc->host == NULL) && ((dma_mode(fdc->dma_ch) & 0x0C) == 0x00);
}

int            lastbyte             = 0;
volatile int   fdcinited            = 0;

static uint8_t current_drive        = 0;
int            fdc_current[FDC_MAX] = { FDC_INTERNAL, 0 };

static fdc_t  *bus_owner[FDD_NUM / 4];

#ifdef ENABLE_FDC_LOG
int fdc_do_log = ENABLE_FDC_LOG;

static void
fdc_log(const char *fmt, ...)
{
    va_list ap;

    if (fdc_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define fdc_log(fmt, ...)
#endif

typedef const struct {
    const device_t *device;
} fdc_cards_t;

static const device_t fdc_xt_nec_a_device;
static const device_t fdc_xt_nec_b_device;

static fdc_cards_t fdc_cards[] = {
    // clang-format off
    { &device_none               },
    { &device_internal           },
    { &fdc_b215_device           },
    { &fdc_pii151b_device        },
    { &fdc_pii158b_device        },
    { &fdc_compaticard_i_device  },
    { &fdc_compaticard_ii_device },
    { &fdc_compaticard_iv_device },
    { &fdc_monster_device        },
    { &fdc_at_device             },
    { &fdc_at_ali_device         }, /* No expansion cards use this chip but what if it's used for expansion cards as a standalone? */
    { &fdc_at_nsc_dp8473_device  },
    { &fdc_at_nsc_device         },
    { &fdc_at_nsc_pc87310_device }, /* TODO: PC87311/PC87312 SIO/floppy controller */
    { &fdc_at_smc_device         },
    { &fdc_at_smc_661_device     }, /* TODO: FDC37C66xGT SIO/floppy controller */
    { &fdc_at_winbond_device     },
    { &fdc_xt_device             },
    { &fdc_xt_umc_um8398_device  },
    { &fdc_qd6500_device         }, /* QDI VLB multifunction card FDC */
    { &fdc_xt_nec_a_device       },
    { &fdc_xt_nec_b_device       },
    { NULL                       }
    // clang-format on
};

int
fdc_card_available(int card)
{
    if (fdc_cards[card].device)
        return (device_available(fdc_cards[card].device));

    return 1;
}

const device_t *
fdc_card_getdevice(int card)
{
    return (fdc_cards[card].device);
}

int
fdc_card_has_config(int card)
{
    if (!fdc_cards[card].device)
        return 0;

    return (device_has_config(fdc_cards[card].device) ? 1 : 0);
}

const char *
fdc_card_get_internal_name(int card)
{
    return device_get_internal_name(fdc_cards[card].device);
}

int
fdc_card_get_from_internal_name(char *s)
{
    int c = 0;

    while (fdc_cards[c].device != NULL) {
        if (!strcmp(fdc_cards[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

void
fdc_card_init(void)
{
    /* PC-98 machines instantiate their native floppy controller in the
     * motherboard init path.  The selectable cards below are PC/XT/AT
     * controllers with IBM port decoders and no PC-98 firmware interface.
     * Ignore a stale generic-card selection on PC-98; the native controller
     * owns the first four drive objects. */
    if (IS_ARCH(machine, MACHINE_PC98)) {
        if ((fdc_current[0] > FDC_INTERNAL) && fdc_cards[fdc_current[0]].device) {
            fdc_log("[PC98] ignoring generic FDC card %s; native PC-98 FDC owns the floppy drives\n",
                    fdc_cards[fdc_current[0]].device->internal_name);
        }
        return;
    }

    if ((fdc_current[0] > FDC_INTERNAL) && fdc_cards[fdc_current[0]].device)
        device_add_inst(fdc_cards[fdc_current[0]].device, 0);
}

uint8_t
fdc_get_current_drive(void)
{
    return current_drive;
}

static void
fdc_ctrl_reset(void *priv, int reset_power_down)
{
    fdc_t *fdc = (fdc_t *) priv;

    if (fdc_is_nec765(fdc)) {
        /* RESET drops the outputs and execution state. SRT, HUT and HLT
           survive it (NEC uPD765A/B, RESET pin description). */
        for (int i = 0; i < 4; i++) {
            fdc_seek_slot_t *slot = &fdc->seek_slot[i];
            if (slot->active) {
                fdd_drive_t *drv = fdc->fdd[i];
                timer_disable(&slot->timer);
                fdd_cancel_seek(drv);
                slot->active = 0;
            }
        }
        fdc->seek_busy = fdc->seek_results = 0;
        memset(fdc->head_until, 0, sizeof(fdc->head_until));
        fdc->fintr = fdc->reset_sis_mask = fdc->data_ready = 0;
        fdc_irq(fdc, 0);
        fdc_dma_drq(fdc, 0);
    }

    fdc->stat             = 0x80;
    fdc->pnum = fdc->ptot = 0;
    /* A reset aborts the command and its result phase with it, so the result
       bytes the guest had not read are gone; fdc_write() refuses a command
       while paramstogo is set. */
    fdc->paramstogo       = 0;
    fdc->st0              = 0;
    fdc->head             = 0;
    fdc->step             = 0;
    fdc->ras_b            = 0;
    fdc->find_index       = 0;
    if (reset_power_down)
        fdc->power_down       = 0;

    if (!fdc->lock && !fdc->fifointest) {
        fdc->fifo  = 0;
        fdc->tfifo = 1;

        fifo_reset(fdc->fifo_p);
        fifo_set_len(fdc->fifo_p, fdc->tfifo + 1);
        fifo_set_trigger_len(fdc->fifo_p, fdc->tfifo + 1);
    }
}

/* The PC-98 board owns the external motor, density and IRQ/DMA wiring.
 * Reset the 765's execution state without changing those board outputs.
 * A command may address unit 1 while the internal IBM-style DOR selects 0,
 * so stopping only the DOR-selected decoder is insufficient here. */
static void
fdc_pc98_abort(fdc_t *fdc)
{
    timer_disable(&fdc->timer);
    if (fdc->irq != 0xff)
        picintc(1 << fdc->irq);
    dma_set_drq(fdc->dma_ch, 0);
    for (int i = 0; i < 4; i++)
        fdd_stop(fdc->fdd[i]);

    fdc_ctrl_reset(fdc, 1);
    fifo_reset(fdc->fifo_p);
    fdc->stat      = 0;
    fdc->interrupt = 0;
    fdc->command = fdc->processed_cmd = 0;
    fdc->fintr = fdc->data_ready = fdc->paramstogo = 0;
    fdc->tc = fdc->error = fdc->format_state = fdc->reset_sis_mask = 0;
}

static int
fdc_command_uses_media(uint8_t command)
{
    switch (command) {
        case 0x02:
        case 0x05:
        case 0x06:
        case 0x09:
        case 0x0a:
        case 0x0c:
        case 0x0d:
        case 0x11:
        case 0x16:
        case 0x19:
        case 0x1d:
            return 1;
        default:
            return 0;
    }
}

int
fdc_terminal_count(const fdc_t *fdc)
{
    return fdc->tc && (!fdc->fifo || fifo_get_empty(fdc->fifo_p));
}

int
fdc_get_compare_condition(fdc_t *fdc)
{
    switch (fdc->interrupt) {
        default:
        case 0x11:
            return 0;
        case 0x19:
            return 1;
        case 0x1D:
            return 2;
    }
}

int
fdc_is_deleted(fdc_t *fdc)
{
    return fdc->deleted & 1;
}

int
fdc_is_sk(fdc_t *fdc)
{
    return (fdc->deleted & 0x20) ? 1 : 0;
}

void
fdc_set_wrong_am(fdc_t *fdc)
{
    fdc->wrong_am = 1;
}

int
fdc_get_drive(fdc_t *fdc)
{
    return (int) fdc->drive;
}

int
fdc_get_perp(fdc_t *fdc)
{
    if (!(fdc->flags & FDC_FLAG_AT) || (fdc->flags & FDC_FLAG_PCJR))
        return 0;

    return (int) fdc->perp;
}

int
fdc_get_gap2(fdc_t *fdc, int drive)
{
    int auto_gap2 = 22;

    if (!fdc->mfm)
        return 11;

    if (!(fdc->flags & FDC_FLAG_AT) || (fdc->flags & FDC_FLAG_PCJR))
        return 22;

    if (fdc->perp & 3)
        return ((fdc->perp & 3) == 3) ? 41 : 22;
    else {
        auto_gap2 = (fdc_get_bit_rate(fdc) >= 3) ? 41 : 22;
        return (fdc->perp & (4 << drive)) ? auto_gap2 : 22;
    }
}

int
fdc_get_format_n(fdc_t *fdc)
{
    return (int) fdc->format_n;
}

int
fdc_is_mfm(fdc_t *fdc)
{
    return fdc->mfm ? 1 : 0;
}

int
fdc_is_dma(fdc_t *fdc)
{
    if ((fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) || !fdc->dma)
        return 0;
    else
        return 1;
}

void
fdc_request_next_sector_id(fdc_t *fdc)
{
    if ((fdc->flags & FDC_FLAG_PCJX) || (fdc->flags & FDC_FLAG_PCJR) ||
             !fdc->dma)
        fdc->stat = 0xb0;
    else {
        fdc_log("FDC command %02X: Raise DRQ on request next sector ID\n", fdc->processed_cmd);
        fdc_dma_drq(fdc, 1);
        fdc->stat = 0x10;
    }
}

int
fdc_data_available(const fdc_t *fdc)
{
    int ret = 1;

    if ((fdc->flags & FDC_FLAG_PCJX) || (fdc->flags & FDC_FLAG_PCJR) ||
        !fdc->dma)
        ret = !(fdc->stat & 0x80);

    return ret;
}

void
fdc_stop_id_request(fdc_t *fdc)
{
    if (!fdc->dma)
        fdc->stat &= 0x7f;
}

int
fdc_get_gap(fdc_t *fdc)
{
    return (int) fdc->gap;
}

int
fdc_get_dtl(fdc_t *fdc)
{
    return fdc->dtl;
}

int
fdc_get_format_sectors(fdc_t *fdc)
{
    return (int) fdc->format_sectors;
}

static int
fdc_track0(fdc_t *fdc, int drive)
{
    /* The Convertible isolates the controller's drive inputs as well as STEP.
     * TRK0 is asserted while isolated, allowing PCN reinitialization without
     * moving the head. The motherboard's position/DIR sense stays physical. */
    return ((fdc->flags & FDC_FLAG_IBM5140) && fdc->drive_interface_gated) ||
           fdd_track0(fdc->fdd[drive]);
}

static void
fdc_int(fdc_t *fdc, int set_fintr)
{
    int ienable = 0;

    if (fdc->flags & (FDC_FLAG_PS2_MCA | FDC_FLAG_TANDY2K))
        ienable = 1;
    else if (!(fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)))
        ienable = !!(fdc->dor & 8);

    /*
       DMA GATE in the DOR only gates the INT output pin, the interrupt
       itself is still pending and SENSE INTERRUPT STATUS still reports
       it. NetBSD 1.3 probes its drives with the gate closed, and reads
       the result of the RECALIBRATE through SENSE INTERRUPT STATUS.
     */
    if (ienable)
        fdc_irq(fdc, 1);

    if (set_fintr)
        fdc->fintr = 1;
    fdc_log("fdc_int(%i): fdc->fintr = %i\n", set_fintr, fdc->fintr);
}

static void
fdc_watchdog_poll(void *priv)
{
    fdc_t *fdc = (fdc_t *) priv;

    fdc->watchdog_count--;
    if (fdc->watchdog_count)
        timer_advance_u64(&fdc->watchdog_timer, 1000 * TIMER_USEC);
    else {
        if (fdc->dor & 0x20)
            fdc_irq(fdc, 1);
    }
}

/* fdc->rwc per Winbond W83877F datasheet:
    0 = normal;
    1 = 500 kbps, 360 rpm;
    2 = 500 kbps, 300 rpm;
    3 = 250 kbps

    Drive is only aware of selected rate and densel, so on real hardware, the rate expected by fdc_t and the rate actually being
    processed by drive can mismatch, in which case the fdc_t won't receive the correct data.
*/

void
fdc_update_rates(fdc_t *fdc)
{
    fdc_rate(fdc, 0);
    fdc_rate(fdc, 1);
    fdc_rate(fdc, 2);
    fdc_rate(fdc, 3);
}

void
fdc_set_power_down(fdc_t *fdc, uint8_t power_down)
{
    fdc->power_down = power_down;
}

void
fdc_toggle_flag(fdc_t *fdc, int flag, int on)
{
    if (on)
        fdc->flags |= flag;
    else
        fdc->flags &= ~flag;
}

void
fdc_update_max_track(fdc_t *fdc, int max_track)
{
    fdc->max_track = max_track;
}

void
fdc_update_enh_mode(fdc_t *fdc, int enh_mode)
{
    fdc->enh_mode = !!enh_mode;
    fdc_update_rates(fdc);
}

int
fdc_get_rwc(fdc_t *fdc, int drive)
{
    return fdc->rwc[drive];
}

void
fdc_update_rwc(fdc_t *fdc, int drive, int rwc)
{
    fdc_log("FDD %c: New RWC is %i\n", 0x41 + drive, rwc);
    fdc->rwc[drive] = rwc;
    fdc_rate(fdc, drive);
}

uint8_t
fdc_get_media_id(fdc_t *fdc, int id)
{
    uint8_t ret = fdc->media_id & (1 << id);

    return ret;
}

void
fdc_set_media_id(fdc_t *fdc, int id, int set)
{
    fdc->media_id = (fdc->media_id & ~(1 << id)) | (set << id);
}

void
fdc_set_flags(fdc_t *fdc, uint64_t flags)
{
    fdc->flags |= flags;
}

void
fdc_clear_flags(fdc_t *fdc, uint64_t flags)
{
    fdc->flags &= ~flags;
}

void
fdc_set_fdd_changed(fdc_t *fdc, int drive, int changed)
{
    fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive];

    if (changed)
        drv->changed = 1;
}

uint8_t
fdc_get_fdd_changed(fdc_t *fdc, int drive)
{
    fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive];

    uint8_t ret = drv->changed;

    return ret;
}

uint8_t
fdc_get_shadow(fdc_t *fdc)
{
    uint8_t ret = (fdc->rate & 0x03) |
        ((fdc->pretrk & 0x07) << 2) |
        (fdc->power_down ? 0x40 : 0x00) |
        ((fdc_read(0x03f2, fdc) & 0x04) ? 0x80 : 0x00);

    return ret;
}

int
fdc_get_boot_drive(fdc_t *fdc)
{
    return fdc->boot_drive;
}

void
fdc_update_boot_drive(fdc_t *fdc, int boot_drive)
{
    fdc->boot_drive = boot_drive;
}

void
fdc_update_densel_polarity(fdc_t *fdc, int densel_polarity)
{
    fdc_log("FDC: New DENSEL polarity is %i\n", densel_polarity);
    fdc->densel_polarity = densel_polarity;
    fdc_update_rates(fdc);
}

uint8_t
fdc_get_densel_polarity(fdc_t *fdc)
{
    return fdc->densel_polarity;
}

void
fdc_update_densel_force(fdc_t *fdc, int densel_force)
{
    fdc_log("FDC: New DENSEL force is %i\n", densel_force);
    fdc->densel_force = densel_force;
    fdc_update_rates(fdc);
}

void
fdc_update_drvrate(fdc_t *fdc, int drive, int drvrate)
{
    fdc_log("FDD %c: New drive rate is %i\n", 0x41 + drive, drvrate);
    fdc->drvrate[drive] = drvrate;
    fdc_rate(fdc, drive);
}

void
fdc_update_drv2en(fdc_t *fdc, int drv2en)
{
    fdc->drv2en = !!drv2en;
}

void
fdc_update_rate(fdc_t *fdc, int drive)
{
    if (((fdc->rwc[drive] == 1) || (fdc->rwc[drive] == 2)) &&
        fdc->enh_mode && !(fdc->flags & FDC_FLAG_SMC661) &&
        !(fdc->flags & FDC_FLAG_W83977))
        fdc->bit_rate = 500;
    else if ((fdc->rwc[drive] == 3) && fdc->enh_mode &&
             !(fdc->flags & FDC_FLAG_SMC661) &&
             !(fdc->flags & FDC_FLAG_W83977))
        fdc->bit_rate = 250;
    else  switch (fdc->rate) {
            default:
                break;
            case 0: /*High density*/
                fdc->bit_rate = 500;
                break;
            case 1: /*Double density (360 rpm)*/
                switch (fdc->drvrate[drive]) {
                    default:
                        break;
                    case 0:
                        fdc->bit_rate = 300;
                        break;
                    case 1:
                        fdc->bit_rate = 500;
                        break;
                    case 2:
                        fdc->bit_rate = 2000;
                        break;
                }
                break;
            case 2: /*Double density*/
                fdc->bit_rate = 250;
                break;
            case 3: /*Extended density*/
                fdc->bit_rate = 1000;
                break;
        }

    fdc->bitcell_period = (1000000 / fdc->bit_rate) * 2; /*Bitcell period in ns*/
}

int
fdc_get_bit_rate(fdc_t *fdc)
{
    switch (fdc->bit_rate) {
        case 500:
            return 0;
        case 300:
            return 1;
        case 2000:
            return 1 | 4;
        case 250:
            return 2;
        case 1000:
            return 3;

        default:
            break;
    }
    return 2;
}

int
fdc_get_bitcell_period(fdc_t *fdc)
{
    if (!fdc->mfm && (fdc->bit_rate > 1))
        return (2000000 / (fdc->bit_rate / 2));

    return fdc->bitcell_period;
}

static int
fdc_get_densel(fdc_t *fdc, int drive)
{
    if (fdc->flags & FDC_FLAG_W83977) {
        switch (fdc->rwc[drive]) {
            case 1:
                return 0;
            case 2:
                return 1;

            case 3:
                /*
                   The datasheet only documents what happens when the
                   rate is set to 01h, but not 00h, but the MSI MS-5156
                   BIOS relies on this behavior for its implicit 3-mode
                   floppy drive support to work.
                 */
                if (fdc->rate <= 1)
                    return 0;
                fallthrough;
            default:
                break;
        }
    } else if (fdc->enh_mode && !(fdc->flags & FDC_FLAG_SMC661)) {
        switch (fdc->rwc[drive]) {
            case 1:
            case 3:
                return 0;
            case 2:
                return 1;

            default:
                break;
        }
    }

    if (!(fdc->flags & FDC_FLAG_NSC)) {
        switch (fdc->densel_force) {
            case 2:
                return 1;
            case 3:
                return 0;

            default:
                break;
        }
    } else {
        switch (fdc->densel_force) {
            case 0:
                return 0;
            case 1:
                return 1;

            default:
                break;
        }
    }

    switch (fdc->rate) {
        case 0:
        case 3:
            return fdc->densel_polarity ? 1 : 0;
        case 1:
        case 2:
            return fdc->densel_polarity ? 0 : 1;

        default:
            break;
    }

    return 0;
}

/* The PS/1 2121 and 8525 gate arrays report a drive's type code in 3F3h keyed
   on the drive the DOR has selected, unlike the other PS/2 machines which use
   a single 2-bit type field. */
static int
fdc_ps2_tdr_per_slot(void)
{
    return (machines[machine].init == machine_ps1_m2121_init);
}

static void
fdc_rate(fdc_t *fdc, int drive)
{
    if (fdc->flags & FDC_FLAG_5550) {
        /* Follow the inserted media: the rate also comes from a board-level
           input (DR1), and the guest's bit 4 did not track the media here. */
        uint8_t dens = (uint8_t) fdd_hole(fdc->fdd[drive]);

        switch (dens) {
            case 1:
                fdc->rate = 0;
                break;
            case 2:
                fdc->rate = 3;
                break;
            default:
                fdc->rate = 2;
                break;
        }
    }

    fdc_update_rate(fdc, drive);
    fdc_log("FDD %c: [%i] Setting rate: %i, %i, %i (%i, %i, %i)\n", 0x41 + drive,
            fdc->enh_mode, fdc->drvrate[drive], fdc->rate, fdc_get_densel(fdc, drive),
            fdc->rwc[drive], fdc->densel_force, fdc->densel_polarity);
    if (fdc->no_drives == NULL)
        fdd_set_densel(fdc->bus, fdc_get_densel(fdc, drive));
    fdc_log("FDD %c: [%i] Densel: %i\n", 0x41 + drive, fdc->enh_mode,
            fdc_get_densel(fdc, drive));
}

int
real_drive(fdc_t *fdc, int drive)
{
    if (drive < 2)
        return drive ^ fdc->swap;
    else
        return drive;
}

/* IBM 5550 family: the board's DMA transfer latch holds the bytes still left to move. */
static void
fdc_xfer_count_down(fdc_t *fdc)
{
    if ((fdc->flags & FDC_FLAG_5550) && fdc->xfer_count)
        fdc->xfer_count--;
}

/* IBM 5550 family: detect a disk change through the drive's Ready line, and uPD765A will
   raise an interrupt whenever the state changes. Other PCs do not use the Ready line. */
void
fdc_diskchange_interrupt(fdc_t *fdc, int drive)
{
    if (fdc->flags & FDC_FLAG_5550) {
        fdc->st0 = 0xc0 | (drive & 3);
        fdc_int(fdc, 1);
        fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive & 3];
        drv->changed = 0;
    }
}

/* The Tandy 2000 has no AT disk-change register; MS-DOS 2.11 IO.SYS counts
   uPD765/8272 READY-change attentions (ST0 IC=11, C0h/C8h|unit) in its IRQ 4
   handler when the controller is idle. */
static uint8_t
fdc_tandy2k_ready_lines(fdc_t *fdc)
{
    uint8_t ready = 0;

    for (unsigned unit = 0; unit < 4; unit++) {
        fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[real_drive(fdc, unit)];

        if (drv && fdd_get_flags(drv) && !drv->empty && !drv->ready_spinup)
            ready |= (uint8_t) (1u << unit);
    }

    return ready;
}

static void
fdc_tandy2k_queue_sis(fdc_t *fdc, uint8_t st0)
{
    if (fdc->ready_sis_count >= sizeof(fdc->ready_sis_q))
        return;

    const uint8_t tail     = (uint8_t) ((fdc->ready_sis_head + fdc->ready_sis_count) & 7u);
    fdc->ready_sis_q[tail] = st0;
    fdc->ready_sis_count++;
}

static void
fdc_tandy2k_ready_poll(void *priv)
{
    fdc_t *fdc = (fdc_t *) priv;

    timer_advance_u64(&fdc->ready_poll_timer, 1000ULL * TIMER_USEC);

    /* Report changes only once the controller is completely idle. */
    if ((fdc->pnum != fdc->ptot) || fdc->paramstogo || (fdc->stat & 0x10u) || fdc->find_index)
        return;

    const uint8_t ready = fdc_tandy2k_ready_lines(fdc);
    uint8_t       fell  = 0;

    for (unsigned unit = 0; unit < 4; unit++) {
        if (fdc->ready_dropped & (1u << real_drive(fdc, unit)))
            fell |= (uint8_t) (1u << unit);
    }
    fell &= fdc->ready_seen;

    const uint8_t seen = (uint8_t) (fdc->ready_seen & ~fell);
    for (unsigned unit = 0; unit < 4; unit++) {
        const uint8_t bit = (uint8_t) (1u << unit);

        if (fell & bit)
            fdc_tandy2k_queue_sis(fdc, (uint8_t) (0xc8u | unit));
        if ((ready ^ seen) & bit)
            fdc_tandy2k_queue_sis(fdc, (uint8_t) (0xc0u | unit | ((ready & bit) ? 0u : 0x08u)));
    }
    fdc->ready_seen    = ready;
    fdc->ready_dropped = 0;

    if (fdc->ready_sis_count && !fdc->fintr && !fdc->reset_sis_mask) {
        fdc->st0            = fdc->ready_sis_q[fdc->ready_sis_head];
        fdc->ready_sis_head = (uint8_t) ((fdc->ready_sis_head + 1u) & 7u);
        fdc->ready_sis_count--;
        fdc_int(fdc, 1);
    }
}

/* Base 765: keep command registers available during mechanical execution.
   The drive callback supplies the physical slot, even after US or DOR has
   changed. Keep HD/US and PCN stable until this unit's SIS is serviced. */
static void
fdc_nec_seek_done(fdc_t *fdc, int drive, uint8_t error)
{
    fdc_seek_slot_t *slot = &fdc->seek_slot[drive];

    if (!slot->active)
        return;
    slot->active = 0;
    if (!error && slot->recal && !fdc_track0(fdc, drive))
        error = 0x50; /* IC=01, equipment check after 77 pulses */
    if (!error)
        fdc->pcn[slot->select & 3] = slot->target;
    /* Each logical unit can have only one unacknowledged completion. */
    fdc->seek_result[fdc->seek_results++] = 0x20 | slot->select | error;
    fdc_int(fdc, 0);
}

/* PC adapters tie READY active even without a selected drive. The 765
   continues counting steps, but no mechanism receives them or makes sound. */
static void
fdc_nec_unselected_step(void *priv)
{
    fdc_seek_slot_t *slot = priv;
    fdc_t           *fdc  = slot->controller;

    if (!slot->active)
        return;
    if (--slot->pulses)
        timer_advance_u64(&slot->timer, slot->step_period);
    else
        fdc_nec_seek_done(fdc, (int) (slot - fdc->seek_slot), slot->recal ? 0x50 : 0);
}

/* FDD notifies FDC when seek operation is complete */
void
fdc_seek_complete_interrupt(fdc_t *fdc, int drive)
{
    if (!fdc) {
        fdc_log("ERROR: fdc_seek_complete_interrupt called with NULL fdc!\n");
        return;
    }

    if (fdc_is_nec765(fdc) && !fdd_tape_present(fdc->fdd[drive])) {
        fdc_nec_seek_done(fdc, drive, 0);
        return;
    }

    if ((FDC_FLAG_PCJR | FDC_FLAG_PCJX) & fdc->flags) {
        fdc->fintr     = 1;
        fdc->interrupt = -4;
        fdc_callback(fdc);
        return;
    }

    fdc_log("FDD %c: Seek complete interrupt\n", 0x41 + drive);

    fdc->fintr = 1;
    fdc->interrupt = -3;
    /*
       ST0 reports the unit the command named, not the drive the pulses
       physically went to. The two only differ when the DOR selects one
       unit while the command's drive select field names another, which is
       what QIC-117 tape software does - and it also decides which PCN
       SENSE INTERRUPT STATUS hands back.

       Note by OBattler: Verified to be correct by the PC87306 Super I/O
       chip's datasheet - these two bits in ST0 are supposed to return the
       logical drive specified by the command, not the physical drive.
     */
    fdc->st0   = 0x20 | (fdc->rw_drive & 3);
    if (fdd_get_head(fdc->fdd[drive]))
        fdc->st0 |= 0x04;

    fdc_callback(fdc);
}

/* Hand the command parameters down to the drive. The controller owns them;
   the medium works from this copy instead of calling back up for them. */
static void
fdc_xfer_sync(fdc_t *fdc)
{
    fdd_drive_t *drv = fdc->fdd[real_drive(fdc, fdc->drive)];

    if (drv == NULL)
        return;

    drv->xfer.dtl            = fdc->dtl;
    drv->xfer.scan_result    = FDD_SCAN_EQUAL;
    drv->xfer.scan_mask      = !!(fdc->flags & FDC_FLAG_NEC);
    drv->xfer.dma            = (!(fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) &&
                                fdc->dma) ? 1 : 0;
    drv->xfer.sk             = (fdc->deleted & 0x20) ? 1 : 0;
    drv->xfer.verify         = ((fdc->deleted & 2) &&
                                (fdc->processed_cmd == 0x16)) ? 1 : 0;
    drv->xfer.deleted        = fdc->deleted & 1;
    drv->xfer.command        = fdc->command;
    drv->xfer.compare        = (uint8_t) fdc_get_compare_condition(fdc);
    drv->xfer.step_rate      = (uint8_t) (fdc->specify[0] >> 4);
    drv->xfer.format_n       = (uint8_t) fdc->format_n;
    drv->xfer.format_sectors = (uint8_t) fdc->format_sectors;
    drv->xfer.format_id      = (fdd_sector_id_t *) &fdc->format_sector_id;
}

void
fdc_seek(fdc_t *fdc, int drive, int params)
{
    /* A CCR write can immediately precede SEEK or RECALIBRATE. Refresh
       the selected drive's clock before the first STEP, even if there
       has been no media transfer since the rate change. */
    fdc_rate(fdc, drive);
    fdc_xfer_sync(fdc);
    fdd_seek(fdc->fdd[real_drive(fdc, drive)], params);
    fdc->stat = (fdc->stat & 0x0F) | 0x10 | (1 << fdc->drive);
}

static void
fdc_bad_command(fdc_t *fdc)
{
    fdc->stat      = 0x10;
    fdc->interrupt = 0xfc;
    timer_set_delay_u64(&fdc->timer, 100 * TIMER_USEC);
}

static void
fdc_nec_seek(fdc_t *fdc)
{
    const int        drive = real_drive(fdc, fdc->drive);
    const int        unit  = fdc->params[0] & 3;
    fdc_seek_slot_t *slot  = &fdc->seek_slot[drive];
    fdd_drive_t     *drv   = fdc->fdd[drive];

    /* A second seek must address a different unit and mechanism. */
    if (slot->active || (fdc->seek_busy & (1 << unit))) {
        fdc_bad_command(fdc);
        return;
    }
    fdc->stat      = 0x80;
    fdc->interrupt = 0;
    fdc->seek_busy |= 1 << unit;
    slot->active = 1;
    slot->recal  = fdc->processed_cmd == 0x07;
    slot->select = slot->recal ? unit : (fdc->params[0] & 7);
    slot->target = slot->recal ? 0 : fdc->params[1];
    if (slot->recal)
        fdc->pcn[unit] = 0;
    fdc->head = (slot->select >> 2) & 1;
    fdd_set_head(drv, fdc->head);
    fdc_rate(fdc, fdc->drive);
    fdc_xfer_sync(fdc);
    const int diff = slot->recal ? -77 : (int) slot->target - fdc->pcn[unit];
    const int selected = fdd_get_flags(drv) && drv->motoron && (drive != 1 || fdc->drv2en);
    fdc->seek_dir = diff < 0;
    fdc->step = 0;
    if (!diff || (slot->recal && (selected || (fdc->flags & FDC_FLAG_IBM5140)) &&
                  fdc_track0(fdc, drive))) {
        fdc_nec_seek_done(fdc, drive, 0);
        return;
    }
    fdc->step = 1;
    if (!selected) {
        slot->controller = fdc;
        slot->pulses = abs(diff);
        slot->step_period = (uint128_t) (16 - drv->xfer.step_rate) * 500000 * TIMER_USEC /
                            fdc->bit_rate;
        if (!slot->timer.callback)
            timer_add(&slot->timer, fdc_nec_unselected_step, slot, 0);
        timer_set_delay_u64(&slot->timer, slot->step_period);
        return;
    }
    fdd_seek(drv, diff);
    if (fdd_get_turbo(drv))
        fdc_nec_seek_done(fdc, drive, 0);
}

static int
fdc_is_scan(const fdc_t *fdc)
{
    return fdc->interrupt == 0x11 || fdc->interrupt == 0x19 || fdc->interrupt == 0x1d;
}

static int
fdc_is_sector_write(fdc_t *fdc)
{
    /* QIC-117 transfers do not pass through the floppy ID decoder. */
    return ((fdc->interrupt == 0x05) || (fdc->interrupt == 0x09)) &&
           !fdd_tape_present(fdc->fdd[real_drive(fdc, fdc->drive)]);
}

void
fdc_write_sector_ready(fdc_t *fdc)
{
    if (!fdc_is_dma(fdc) && (fdc_is_sector_write(fdc) || fdc_is_scan(fdc)) && !fdc->paramstogo) {
        /* An ID match may precede the first index pulse. Accept the requested
           byte as payload even when the index search has not timed out. */
        fdc->find_index = 0;
        fdc->dat        = 0;
        fdc->stat       = 0xb0;
        if (fdc_is_nec765(fdc))
            fdc_int(fdc, 0);
    }
}

static void
fdc_io_command_phase1(fdc_t *fdc, int out)
{
    fifo_reset(fdc->fifo_p);
    fdc_rate(fdc, fdc->drive);
    fdc->head = fdc->params[2];
    fdd_set_head(fdc->fdd[real_drive(fdc, fdc->drive)], (fdc->params[0] & 4) ? 1 : 0);
    fdc->sector          = fdc->params[3];
    fdc->eot[fdc->drive] = fdc->params[5];
    fdc->gap             = fdc->params[6];
    fdc->dtl             = fdc->params[7];
    fdc->rw_track        = fdc->params[1];
    fdc->find_index      = 1;

    int implied_seek = 0;
    /* Treat as an implied seek, unless it's a tape drive, which will treat it as a QIC-117 command. */
    if ((fdc->config & 0x40) && !fdd_tape_present(fdc->fdd[real_drive(fdc, fdc->drive)])) {
        if (fdc->rw_track != fdc->pcn[fdc->params[0] & 3]) {
            implied_seek = 1;
            fdc_seek(fdc, fdc->drive, ((int) fdc->rw_track) - ((int) fdc->pcn[fdc->params[0] & 3]));
            fdc->pcn[fdc->params[0] & 3] = fdc->rw_track;
        }
    }

    if ((fdc->processed_cmd == 0x05) || (fdc->processed_cmd == 0x09) ||
        (fdc->processed_cmd == 0x0d))
        ui_sb_update_icon_write(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 1);
    else
        ui_sb_update_icon(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 1);

    if (implied_seek && !fdd_get_turbo(fdc->fdd[real_drive(fdc, fdc->drive)])) {
        fdc->stat = (fdc->stat & 0x0F) | 0x10 | (1 << real_drive(fdc, fdc->drive)); /* CB=1, per-drive busy */
        return;
    }

    fdc->stat = out ? 0x10 : 0x50;
    if ((fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) || !fdc->dma) {
        fdc->stat |= 0x20;
        /* The media decoder requests the first PIO byte for writes and scans. */
        if (out && fdd_tape_present(fdc->fdd[real_drive(fdc, fdc->drive)]))
            fdc->stat |= 0x80;
    } else {
        fdc_log("FDC command %02X: Raise DRQ on command phase 1\n", fdc->processed_cmd);
        fdc_dma_drq(fdc, 1);
    }
}

static void
fdc_sis(fdc_t *fdc)
{
    fdc->stat = (fdc->stat & 0xf) | 0xd0;

    if (fdc_is_nec765(fdc))
        fdc_irq(fdc, 0);

    if (fdc->reset_sis_mask) {
        unsigned unit = 0;
        while (!(fdc->reset_sis_mask & (1u << unit)))
            unit++;
        fdc->reset_sis_mask &= ~(1u << unit);
        const int drive_num = real_drive(fdc, unit);
        if (fdd_get_flags(fdc->fdd[drive_num])) {
            /* Without a DOR latch nothing in the guest can start a motor again,
               so a reset must not stop one. */
            if (!(fdc->flags & FDC_FLAG_TANDY2K))
                fdd_stop(fdc->fdd[drive_num]);
            fdd_set_head(fdc->fdd[drive_num], 0);
        }
        fdc->res[9] = 0xc0 | unit;
    } else if (fdc->seek_results) {
        fdc->res[9] = fdc->seek_result[0];
        fdc->seek_busy &= ~(1 << (fdc->res[9] & 3));
        memmove(fdc->seek_result, fdc->seek_result + 1, --fdc->seek_results);
    } else {
        if (fdc->fintr) {
            fdc->res[9] = (fdc->st0 & ~0x04) | (fdd_get_head(fdc->fdd[real_drive(fdc, fdc->drive)]) ? 4 : 0);
            fdc->fintr  = 0;
        } else {
            fdc->res[10]    = 0x80;
            fdc->paramstogo = 1;
            return;
        }
    }

    fdc->res[10] = fdc->pcn[fdc->res[9] & 3];

    fdc_log("Sense interrupt status: 2 parameters to go\n");
    fdc->paramstogo = 2;
}

/* After a reset the 765 has forgotten every drive's READY state, and its
   READY poll reports each drive that it finds ready as a ready change: an
   interrupt, with SENSE INTERRUPT STATUS returning C0h + unit.  IBM PC
   adapters tie READY high, so all four drives "change" and the generic core
   raises the interrupt 8 us after any reset.  PC-98 wires the drives' real
   READY to the 765, so with no drive ready there is no interrupt at all.
   NEC's Windows 95 floppy driver (HSFLOP.PDR, the reset at its offset 7CFh in
   object 3) depends on both halves: it reads ST3 with SENSE DRIVE STATUS
   first, and
     - with the drive not ready it resets the FDC and sends SPECIFY straight
       away, expecting no interrupt.  An interrupt arriving then reached its
       handler without a request and it jumped through null (exception 0E
       at FD8008F0, the real-mode INT 2 vector), or, raised later, was taken
       for the completion of its next command and the driver stalled;
     - with the drive ready it releases the reset and polls SENSE INTERRUPT
       STATUS within microseconds, draining C0h + unit until 80h, so the ready
       change must already be pending when the reset ends. */
static uint8_t
fdc_pc98_ready_mask(fdc_t *fdc)
{
    uint8_t mask = 0;
    for (int unit = 0; unit < 4; unit++) {
        if (fdd_is_ready(fdc->fdd[real_drive(fdc, unit)]))
            mask |= 1u << unit;
    }
    return mask;
}

static void
fdc_soft_reset(fdc_t *fdc)
{
    /* Reset boot status to POST on controller soft reset */
    fdd_boot_status_reset();

    if (fdc->power_down) {
        timer_set_delay_u64(&fdc->timer, 1000 * TIMER_USEC);
        fdc->interrupt = -5;
    } else {
        if (fdc->flags & FDC_FLAG_PC98) {
            timer_disable(&fdc->timer);
            fdc->interrupt = 0;
        } else {
            /* The interrupt after a reset is raised by the first loop of the
               drive polling, not by the reset itself: the 82077AA datasheet
               (8.2) has software disable polling "within 250 us of the
               trailing edge of reset (@ 1 Mbps)" to get no interrupt, and the
               loop is slower at lower data rates. Linux 2.2 releases the
               BIOS's reset when it opens the controller and starts its own
               reset pulse some 40 us later; a reset interrupt arriving in
               between was taken for the completion of that second reset, so
               the second reset's own interrupt then found no handler waiting,
               the driver counted it as unexpected and gave up on the
               controller ("reset set in interrupt", "no floppy controllers
               found"). */
            const int kbps = (fdc->bit_rate > 0) ? fdc->bit_rate : 250;
            timer_set_delay_u64(&fdc->timer, (250000 / kbps) * TIMER_USEC);
            fdc->interrupt = -1;
        }

        fdc->perp &= 0xfc;

        for (int i = 0; i < 4; i++) {
            ui_sb_update_icon(SB_FLOPPY | (fdc->bus + i), 0);
            ui_sb_update_icon_write(SB_FLOPPY | (fdc->bus + i), 0);
        }

        fdc_ctrl_reset(fdc, 1);

        /* PC-98: the READY poll's ready changes, at once (see above). */
        if (fdc->flags & FDC_FLAG_PC98) {
            memset(fdc->pcn, 0x00, 4 * sizeof(uint16_t));
            fdc->reset_sis_mask = fdc_pc98_ready_mask(fdc);
            if (fdc->reset_sis_mask)
                fdc_int(fdc, 1);
            fdc->fintr = 0; /* fdc_int() sets it; the ready changes are not a seek end */
        }
    }
}

static int
fdc_pcjx_drive_enabled(fdc_t *fdc)
{
    const int drive = real_drive(fdc, fdc->drive);
    fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive];

    return fdd_get_flags(drv) && (fdc->dor & (1 << fdc->drive)) && drv->motoron;
}

static void
fdc_pcjx_dor(fdc_t *fdc, uint8_t val)
{
    /* F2 selects independent adapter paths; command unit selection is binary. */
    for (int unit = 0; unit < 4; unit++) {
        const int drive = real_drive(fdc, unit);
        fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive];
        fdd_set_motor_enable(drv, fdd_get_flags(drv) && !!(val & (1 << unit)));
    }

    if (!(val & 0x80)) {
        timer_disable(&fdc->timer);
        timer_disable(&fdc->watchdog_timer);
        fdc->watchdog_count = 0;
        fdc_irq(fdc, 0);
        for (int drive = 0; drive < 4; drive++)
            fdd_stop(fdc->fdd[drive]);
        fdc_ctrl_reset(fdc, 1);
        fdc->stat = 0;
        fdc->fintr = fdc->data_ready = fdc->paramstogo = 0;
        fdc->tc = fdc->error = fdc->format_state = fdc->reset_sis_mask = 0;
        fdc->interrupt = 0;
    } else {
        if (!(fdc->dor & 0x80))
            fdc_soft_reset(fdc);
        if (!(val & 0x20)) {
            timer_disable(&fdc->watchdog_timer);
            fdc->watchdog_count = 0;
        } else if ((fdc->dor & 0x40) && !(val & 0x40)) {
            fdc->watchdog_count = 1000;
            timer_set_delay_u64(&fdc->watchdog_timer, 1000 * TIMER_USEC);
            fdc_irq(fdc, 0);
        }
    }
    fdc->dor = val;
}

/* A write or format command turns the write gate on and sends write data,
   unless the diskette is write-protected. */
static void
fdc_ras_b_write(fdc_t *fdc)
{
    const fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[real_drive(fdc, fdc->drive)];

    if (!drv->writeprot)
        fdc->ras_b |= 0x14;
}

/* SPECIFY units are 2 ms (HLT) and 16 ms (HUT) at the 8 MHz
   controller clock. The PC adapter scales the clock with data rate.
   Return microseconds; a zero field requests zero delay. */
double
fdc_get_hlt(fdc_t *fdc)
{
    return (fdc->specify[1] >> 1) * 2000.0 * 500.0 / fdc->bit_rate;
}

double
fdc_get_hut(fdc_t *fdc)
{
    return (fdc->specify[0] & 15) * 16000.0 * 500.0 / fdc->bit_rate;
}

/* HUT starts at the end of execution, before the result is read.
   Use an absolute deadline: no periodic callback is needed while idle. */
static void
fdc_nec_unload_after(fdc_t *fdc)
{
    if (fdc_is_nec765(fdc) && fdc->bit_rate) {
        const int drive = real_drive(fdc, fdc->drive);
        fdc->head_until[drive] = tsc + (uint64_t) (fdc_get_hut(fdc) * TIMER_USEC / 4294967296.0);
    }
}

static void
fdc_begin_media(fdc_t *fdc)
{
    switch (fdc->processed_cmd) {
        case 0x02: /* Read a track */
            fdc_io_command_phase1(fdc, 0);
            fdc->sector = 1;
            if ((fdc->head & 0x01) &&
                !fdd_is_double_sided(fdc->fdd[real_drive(fdc, fdc->drive)])) {
                fdc_noidam(fdc);
                return;
            }
            fdc_xfer_sync(fdc);
            fdd_readsector(fdc->fdd[real_drive(fdc, fdc->drive)],
                           SECTOR_FIRST, fdc->params[1],
                           fdc->head, fdc->rate,
                           fdc->params[4]);
            break;
        case 0x05: /* Write data */
        case 0x09: /* Write deleted data */
            fdc_ras_b_write(fdc);
            fdc_io_command_phase1(fdc, 1);
            if ((fdc->head & 0x01) &&
                !fdd_is_double_sided(fdc->fdd[real_drive(fdc, fdc->drive)])) {
                fdc_noidam(fdc);
                return;
            }
            fdc_xfer_sync(fdc);
            fdd_writesector(fdc->fdd[real_drive(fdc, fdc->drive)],
                            fdc->sector, fdc->params[1],
                            fdc->head, fdc->rate,
                            fdc->params[4]);
            break;
        case 0x11: /* Scan equal */
        case 0x19: /* Scan low or equal */
        case 0x1d: /* Scan high or equal */
            fdc_io_command_phase1(fdc, 1);
            if ((fdc->head & 0x01) &&
                !fdd_is_double_sided(fdc->fdd[real_drive(fdc, fdc->drive)])) {
                fdc_noidam(fdc);
                return;
            }
            fdc_xfer_sync(fdc);
            fdd_comparesector(fdc->fdd[real_drive(fdc, fdc->drive)],
                              fdc->sector, fdc->params[1],
                              fdc->head, fdc->rate,
                              fdc->params[4]);
            break;
        case 0x16: /* Verify */
            if (fdc->params[0] & 0x80)
                fdc->sc = fdc->params[7];
            fallthrough;
        case 0x06: /* Read data */
        case 0x0c: /* Read deleted data */
            fdc_io_command_phase1(fdc, 0);
            fdc_log("Reading sector (drive %i) (%i) "
                    "(%i %i %i %i) (%i %i %i)\n", fdc->drive,
                    fdc->params[0], fdc->params[1],
                    fdc->params[2], fdc->params[3],
                    fdc->params[4], fdc->params[5],
                    fdc->params[6], fdc->params[7]);
            if ((fdc->head & 0x01) &&
                !fdd_is_double_sided(fdc->fdd[real_drive(fdc, fdc->drive)])) {
                fdc_noidam(fdc);
                return;
            }
            if (!(fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) && fdc->dma && fdc_dma_verify(fdc)) {
                /* DMA is in verify mode, treat this like a VERIFY command. */
                fdc_log("Verify-mode read!\n");
                fdc->deleted |= 2;
            }
            fdc_xfer_sync(fdc);
            fdd_readsector(fdc->fdd[real_drive(fdc, fdc->drive)],
                           fdc->sector, fdc->params[1],
                           fdc->head, fdc->rate,
                           fdc->params[4]);
            break;
        case 0x0a: /* Read sector ID */
            fdc_rate(fdc, fdc->drive);
            fdc->head = (fdc->params[0] & 4) ? 1 : 0;
            fdd_set_head(fdc->fdd[real_drive(fdc, fdc->drive)],
                         (fdc->params[0] & 4) ? 1 : 0);
            if ((real_drive(fdc, fdc->drive) != 1) || fdc->drv2en) {
                if ((fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) || !fdc->dma)
                    fdc->stat = 0x70;
                else
                    fdc->stat = 0x50;
                fdc_xfer_sync(fdc);
                fdd_readaddress(fdc->fdd[real_drive(fdc, fdc->drive)],
                                fdc->head, fdc->rate);
            } else
                fdc_noidam(fdc);
            break;
        case 0x0d: /* Format */
            fdc_ras_b_write(fdc);
            fdc_rate(fdc, fdc->drive);
            fdc->head = (fdc->params[0] & 4) ? 1 : 0;
            fdd_set_head(fdc->fdd[real_drive(fdc, fdc->drive)],
                         (fdc->params[0] & 4) ? 1 : 0);
            fdc->gap            = fdc->params[3];
            fdc->format_sectors = fdc->params[2];
            fdc->format_n       = fdc->params[1];
            fdc->format_state   = 1;
            fdc->stat           = fdc_is_dma(fdc) ? 0x10 : 0x30;
            break;
    }
}

static void
fdc_start_media(fdc_t *fdc)
{
    const int drive = real_drive(fdc, fdc->drive);

    if (fdc_is_nec765(fdc) && !fdd_get_turbo(fdc->fdd[drive]) &&
        !fdd_tape_present(fdc->fdd[drive]) && tsc >= fdc->head_until[drive]) {
        fdc_rate(fdc, fdc->drive);
        const double delay = fdc_get_hlt(fdc);
        if (delay > 0) {
            /* No ID search, data request or write gate before HDLD settles. */
            fdc->interrupt = -7;
            fdc->stat = 0x10;
            timer_set_delay_u64(&fdc->timer, (uint64_t) (delay * TIMER_USEC));
            return;
        }
    }
    fdc_begin_media(fdc);
}

/* NEC uPD765A/B command table. Only mask out bits assigned to options.
   The B also implements VERSION, without the later 82077 commands. */
static int
fdc_nec_decode(uint8_t command, int nec_b)
{
    const uint8_t code = command & 0x1f;
    switch (code) {
        case 0x02: /* Diagnostic: MF, SK */
            return (command & 0x80) ? -1 : code;
        case 0x05: case 0x09: /* Write (deleted): MT, MF */
            return (command & 0x20) ? -1 : code;
        case 0x0a: case 0x0d: /* Read ID, Format: MF */
            return (command & 0xa0) ? -1 : code;
        case 0x06: case 0x0c: /* Read (deleted): MT, MF, SK */
        case 0x11: case 0x19: case 0x1d: /* Scan */
            return code;
        case 0x10:
            if (!nec_b)
                return -1;
            fallthrough;
        case 0x03: case 0x04: case 0x07: case 0x08: case 0x0f:
            return (command == code) ? code : -1;
        default:
            return -1;
    }
}

void
fdc_write(uint16_t addr, uint8_t val, void *priv)
{
    fdc_t *fdc = (fdc_t *) priv;

    int drive;
    int drive_num;

    fdc_log("[%04X:%08X] Write FDC %04X %02X\n", CS, cpu_state.pc, addr, val);

    cycles -= ISA_CYCLES(8);

    if ((fdc->flags & FDC_FLAG_PCJX) &&
        (((addr & 7) != 2) && ((addr & 7) != 5)))
        return;

    /* The Tandy 2000 puts the status register on 30h and the
       command/data register on 32h, with the data register
       mirrored at the DMA acknowledge address 80h. */
    if (fdc->flags & FDC_FLAG_TANDY2K) {
        if (((addr >= 0x0030) && (addr <= 0x0033)) || (addr == 0x0080))
            addr = 0x03f5;
    }

    if (!fdc->power_down || ((addr & 7) == 2) || ((addr & 7) == 4))
        switch (addr & 7) {
            case 0:
                return;
            case 1:
                if (fdc->flags & FDC_FLAG_5550) {
                    /* The guest's drive select bits are not decoded: enable
                       every motor and let the loop below prune absent drives. */
                    val = 0x70;
                    /* Update the DOR because this emulation module depend on it */
                    fdc->dor &= 0x0c;
                    fdc->dor |= val;
                    /* We can now simplify this since each motor now spins separately. */
                    for (int i = 0; i < 4; i++) {
                        drive_num = real_drive(fdc, i);
                        fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive_num];
                        if (!fdd_get_flags(drv))
                            val &= ~(0x10 << drive_num);
                        else
                            fdd_set_motor_enable(drv,(val & (0x10 << drive_num)));
                    }
                    drive_num     = real_drive(fdc, val & 0x03);
                    current_drive = drive_num;
                    fdc->st0      = (fdc->st0 & 0xf8) | (val & 0x03) |
                                    (fdd_get_head(fdc->fdd[drive_num]) ? 4 : 0);
                    fdc_log("val:%x, dor=%x, drv=%x\n", val, fdc->dor, drive_num);
                }
                return;
            case 2: /*DOR*/
                if (fdc->flags & FDC_FLAG_PCJX) {
                    fdc_pcjx_dor(fdc, val);
                    return;
                }
                if (fdc->flags & FDC_FLAG_5550) {   /* Reset */
                    fdd_stop(fdc->fdd[fdc->drive]);
                    for (int i = 0; i < 4; i++) {
                        /* Need to restart fdd timer */
                        fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[i];
                        fdd_set_motor_enable(drv, 0);
                    }
                    fdc->stat = 0x00;
                    fdc->pnum = fdc->ptot = 0;
                    fdc_soft_reset(fdc);
                    fdc->dor = 0x0c;
                    return;
                }
                if (fdc->flags & FDC_FLAG_PCJR) {
                    if ((fdc->dor & 0x40) && !(val & 0x40)) {
                        timer_set_delay_u64(&fdc->watchdog_timer, 1000 * TIMER_USEC);
                        fdc->watchdog_count = 1000;
                        fdc_irq(fdc, 0);
                    }
                    if ((val & 0x80) && !(fdc->dor & 0x80)) {
                        timer_set_delay_u64(&fdc->timer, 8 * TIMER_USEC);
                        fdc->interrupt = -1;
                        ui_sb_update_icon(SB_FLOPPY | fdc->bus, 0);
                        ui_sb_update_icon_write(SB_FLOPPY | fdc->bus, 0);
                        fdc_ctrl_reset(fdc, 1);
                    }
                    if (!fdd_get_flags(fdc->fdd[0]))
                        val &= 0xfe;
                    fdd_set_motor_enable(fdc->fdd[0], val & 0x01);
                    fdc->st0 &= ~0x07;
                    fdc->st0 |= (fdd_get_head(fdc->fdd[0]) ? 4 : 0);
                } else {
                    /*
                       Writing this bit to logic "1" will enable the DRQ,
                       nDACK, TC and FINTR outputs. This bit being a
                       logic "0" will disable the nDACK and TC inputs, and
                       hold the DRQ and FINTR outputs in a high
                       impedance state.
                     */
                    if (!(val & 8) && (fdc->dor & 8) && !(fdc->flags & FDC_FLAG_PS2_MCA)) {
                        fdc->tc    = 1;
                        fdc->fintr = 0;
                        fdc_irq(fdc, 0);
                    }
                    if (!(val & 4)) {
                        if (fdc->flags & FDC_FLAG_PC98)
                            fdc_pc98_abort(fdc);
                        else {
                            fdd_stop(fdc->fdd[real_drive(fdc, val & 3)]);
                            if (fdc_is_nec765(fdc)) {
                                timer_disable(&fdc->timer);
                                fdc_ctrl_reset(fdc, 1);
                            }
                            fdc->stat = 0x00;
                            fdc->pnum = fdc->ptot = 0;
                        }
                    }
                    if ((val & 4) && !(fdc->dor & 4))
                        fdc_soft_reset(fdc);
                    /* We can now simplify this since each motor now spins separately. */
                    for (int i = 0; i < 4; i++) {
                        drive_num = real_drive(fdc, i);
                        fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive_num];
                        if (!fdd_get_flags(drv))
                            val &= ~(0x10 << i);
                        else
                            /* DOR bits address logical units. real_drive()
                               already applied the A/B swap to the cable. */
                            fdd_set_motor_enable(drv, !!(val & (0x10 << i)));
                    }
                    drive_num     = real_drive(fdc, val & 0x03);
                    current_drive = drive_num;
                    fdc->st0      = (fdc->st0 & 0xf8) | (val & 0x03) |
                                    (fdd_get_head(fdc->fdd[drive_num]) ? 4 : 0);
                }
                fdc->dor = val;
                return;
            case 3: /* TDR */
                if (fdc->enh_mode) {
                    if (fdc->flags & FDC_FLAG_SMC661) {
                        fdc_set_swap(fdc, !!(val & 0x20));
                        fdc_update_densel_force(fdc, (val & 0x18) >> 3);
                    } else {
                        drive = real_drive(fdc, fdc->dor & 3);
                        fdc_update_rwc(fdc, drive, (val & 0x30) >> 4);
                    }
                }
                /*
                   Bit 2: FIFO test mode (PS/55 5550-S,T only. Undocumented)

                   The Power-on Self Test of PS/55 writes and verifies 8 bytes of FIFO
                   buffer through I/O 3F5h.

                   If it fails, then floppy drives will be treated as DD drives.
                 */
                if (fdc->flags & FDC_FLAG_PS2_MCA) {
                    if (val & 0x04) {
                        fdc->tfifo      = 8;
                        fdc->fifointest = 1;
                    } else {
                        fdc->tfifo      = 1;
                        fdc->fifointest = 0;
                    }
                    fifo_reset(fdc->fifo_p);
                    fifo_set_len(fdc->fifo_p, fdc->tfifo + 1);
                    fifo_set_trigger_len(fdc->fifo_p, fdc->tfifo + 1);
                }
                return;
            case 4: /* DSR */
                if (fdc->flags & FDC_FLAG_5550)
                    fdc_irq(fdc, 0);
                if (!(fdc->flags & FDC_FLAG_NO_DSR_RESET)) {
                    if (!(val & 0x80)) {
                        timer_set_delay_u64(&fdc->timer, 8 * TIMER_USEC);
                        fdc->interrupt = -6;
                    }
                    /* The software reset bit clears itself on the NatSemi
                       controllers, so every write with it set resets them.
                       Linux relies on this to reset the controller again. */
                    if (fdc->power_down || ((val & 0x80) && ((fdc->flags & FDC_FLAG_NSC) || !(fdc->dsr & 0x80))))
                        fdc_soft_reset(fdc);
                }
                if (fdc->flags & FDC_FLAG_DSR_RATE) {
                    fdc->rate = val & 0x03;
                    fdc_rate(fdc, fdc->drive);
                }
                fdc->dsr = val;
                return;
            case 5: /*Command register*/
                if (fdc->flags & FDC_FLAG_5550)
                    fdc_irq(fdc, 0);
                /*
                   Abort with no ID address mark found when writing during the
                   search for the index hole, like the real controller does,
                   this is used to unhang the controller if it has stalled during
                   the index pulse watch when there is no disk in the drive.
                 */
                if (fdc->find_index) {
                    fdc_log("Write to command register during index find, command %02X\n",
                            fdc->command);
                    fdc_noidam(fdc);
                }
                /* The uPD765 does not accept a command until every result byte
                   has been read out, so writes arriving before that is neither
                   a command byte nor one of its parameters. */
                if (fdc->paramstogo)
                    return;
                if (fdc->fifointest) {
                    /* Write FIFO buffer in the test mode (PS/55) */
                    fdc_log("FIFO buffer position = %X\n", ((fifo_t *) fdc->fifo_p)->end);
                    fifo_write(val, fdc->fifo_p);
                    if (fifo_get_full(fdc->fifo_p))
                        fdc->stat &= ~0x80;
                    break;
                }
                if ((fdc->stat & 0xf0) == 0xb0) {
                    if (fdc_is_nec765(fdc))
                        fdc_irq(fdc, 0);
                    if ((fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) || !fdc->fifo) {
                        fdc->dat = val;
                        fdc->stat &= ~0x80;
                    } else {
                        fifo_write(val, fdc->fifo_p);
                        if (fifo_get_full(fdc->fifo_p))
                            fdc->stat &= ~0x80;
                    }
                    break;
                }
                if (fdc->pnum == fdc->ptot) {
                    if ((fdc->stat & 0xf0) != 0x80) {
                        /* If bit 4 of the MSR is set, or the MSR is 0x00,
                           the fdc_t is NOT in the command phase, therefore
                           do NOT accept commands. */
                        return;
                    }

                    fdc->stat &= 0xf;

                    fdc->tc         = 0;
                    fdc->data_ready = 0;

                    fdc->command = val;
                    fdc->stat |= 0x10;
#ifdef ENABLE_FDC_LOG
                    fdc_log("Starting FDC command %02X ", fdc->command);
                    switch (fdc->command & 0x1f) {
                        case 0x06:
                            fdc_log("READ DATA\n");
                            break;
                        case 0x0a:
                            fdc_log("READ ID\n");
                            break;
                        case 0x07:
                            fdc_log("RECALIB\n");
                            break;
                        case 0x08:
                            fdc_log("SENSE INTERRUPT\n");
                            break;
                        case 0x03:
                            fdc_log("SPECIFY\n");
                            break;
                        case 0x04:
                            fdc_log("SENSE DRIVE\n");
                            break;
                        case 0x0f:
                            fdc_log("SEEK\n");
                            break;
                        default:
                            fdc_log("\n");
                            break;
                    }
#endif
                    fdc->error = 0;

                    if (fdc_is_nec765(fdc)) {
                        const int code = fdc_nec_decode(val, fdc->nec_b);
                        if (code < 0) {
                            fdc_bad_command(fdc);
                            return;
                        }
                        fdc->processed_cmd = code;
                    } else if (fdc_command_uses_media(fdc->command & 0x1f))
                        fdc->processed_cmd = fdc->command & 0x1f;
                    else
                        fdc->processed_cmd = fdc->command;

                    switch (fdc->processed_cmd) {
                        case 0x01: /*Mode*/
                            if (fdc->flags & FDC_FLAG_NSC) {
                                fdc->pnum = 0;
                                fdc->ptot = 4;
                                fdc->stat |= 0x90;
                                fdc->format_state = 0;
                            } else
                                fdc_bad_command(fdc);
                            break;
                        case 0x02: /*Read track*/
                            fdc->track_errors       = 0;
                            fdc->deleted            = 0;
                            fdc->sc                 = 0;
                            fdc->wrong_am           = 0;
                            fdc->pnum               = 0;
                            fdc->ptot               = 8;
                            fdc->stat |= 0x90;
                            fdc->mfm = (fdc->command & 0x40) ? 1 : 0;
                            break;
                        case 0x03: /*Specify*/
                            fdc->pnum = 0;
                            fdc->ptot = 2;
                            fdc->stat |= 0x90;
                            break;
                        case 0x04: /*Sense drive status*/
                            fdc->pnum = 0;
                            fdc->ptot = 1;
                            fdc->stat |= 0x90;
                            break;
                        case 0x05: /*Write data*/
                        case 0x09: /*Write deleted data*/
                            fdc->sc                 = 0;
                            fdc->wrong_am           = 0;
                            fdc->deleted            = ((fdc->command & 0x1F) == 9) ? 1 : 0;
                            fdc->pnum               = 0;
                            fdc->ptot               = 8;
                            fdc->stat |= 0x90;
                            fdc->mfm = (fdc->command & 0x40) ? 1 : 0;
                            break;
                        case 0x16: /*Verify*/
                            if (fdc->flags & FDC_FLAG_NEC) {
                                fdc_bad_command(fdc);
                                break;
                            }
                            fallthrough;
                        case 0x06: /*Read data*/
                        case 0x0c: /*Read deleted data*/
                        case 0x11: /*Scan equal*/
                        case 0x19: /*Scan low or equal*/
                        case 0x1d: /*Scan high or equal*/
                            fdc->sc                 = 0;
                            fdc->wrong_am           = 0;
                            fdc->deleted            = ((fdc->command & 0x1F) == 0xC) ? 1 : 0;
                            if ((fdc->command & 0x1F) == 0x16)
                                fdc->deleted = 2;
                            fdc->deleted |= (fdc->command & 0x20);
                            fdc->pnum = 0;
                            fdc->ptot = 8;
                            fdc->stat |= 0x90;
                            fdc->mfm = (fdc->command & 0x40) ? 1 : 0;
                            break;
                        case 0x17: /*Powerdown mode*/
                            if (!(fdc->flags & FDC_FLAG_ALI)) {
                                fdc_bad_command(fdc);
                                break;
                            }
                            fallthrough;
                        case 0x07: /*Recalibrate*/
                            fdc->pnum = 0;
                            fdc->ptot = 1;
                            fdc->stat |= 0x90;
                            break;
                        case 0x08: /*Sense interrupt status*/
                            fdc_log("fdc->fintr = %i, fdc->reset_sis_mask = %i\n", fdc->fintr, fdc->reset_sis_mask);
                            fdc->lastdrive = fdc->drive;
                            fdc_sis(fdc);
                            break;
                        case 0x0a: /*Read sector ID*/
                            fdc->pnum = 0;
                            fdc->ptot = 1;
                            fdc->stat |= 0x90;
                            fdc->mfm = (fdc->command & 0x40) ? 1 : 0;
                            break;
                        case 0x0d: /*Format track*/
                            fdc->pnum = 0;
                            fdc->ptot = 5;
                            fdc->stat |= 0x90;
                            fdc->mfm          = (fdc->command & 0x40) ? 1 : 0;
                            fdc->format_state = 0;
                            break;
                        case 0x0e: /*Dump registers*/
                            if (fdc->flags & FDC_FLAG_NEC) {
                                fdc_bad_command(fdc);
                                break;
                            }
                            fdc->lastdrive = fdc->drive;
                            fdc->interrupt = 0x0e;
                            fdc_callback(fdc);
                            break;
                        case 0x0f: /*Seek*/
                            fdc->pnum = 0;
                            fdc->ptot = 2;
                            fdc->stat |= 0x90;
                            break;
                        case 0x18: /*NSC*/
                            if (!(fdc->flags & FDC_FLAG_NSC)) {
                                fdc_bad_command(fdc);
                                break;
                            }
                            fallthrough;
                        case 0x10: /*Get version*/
                        case 0x14: /*Unlock*/
                        case 0x94: /*Lock*/
                            if ((fdc->flags & FDC_FLAG_NEC) && !fdc->nec_b) {
                                fdc_bad_command(fdc);
                                break;
                            }
                            fdc->lastdrive = fdc->drive;
                            fdc->interrupt = fdc->command;
                            fdc_callback(fdc);
                            break;
                        case 0x12: /*Set perpendicular mode*/
                            if ((fdc->flags & FDC_FLAG_AT) && !(fdc->flags & FDC_FLAG_PCJR)) {
                                fdc->pnum = 0;
                                fdc->ptot = 1;
                                fdc->stat |= 0x90;
                            } else
                                fdc_bad_command(fdc);
                            break;
                        case 0x13: /*Configure*/
                            if (fdc->flags & FDC_FLAG_NEC) {
                                fdc_bad_command(fdc);
                                break;
                            }
                            fdc->pnum = 0;
                            fdc->ptot = 3;
                            fdc->stat |= 0x90;
                            break;
                        default:
                            fdc_bad_command(fdc);
                            break;
                    }
                } else {
                    fdc->stat                = 0x10 | (fdc->stat & 0xf);
                    fdc->params[fdc->pnum++] = val;
                    if (fdc->pnum == 1) {
                        if (command_has_drivesel[fdc->command & 0x1F]) {
                            if (fdc->flags & FDC_FLAG_PCJR)
                                fdc->drive = 0;
                            /* PC-98 has no IBM DOR drive-select bits; its
                             * uPD765 command byte is the physical unit select. */
                            else if (fdc->flags & (FDC_FLAG_5550 | FDC_FLAG_PCJX | FDC_FLAG_TANDY2K | FDC_FLAG_PC98))
                                fdc->drive = fdc->params[0] & 3;
                            else
                                fdc->drive = fdc->dor & 3;
                            fdc->rw_drive = fdc->params[0] & 3;
                            if (fdc->flags & (FDC_FLAG_PCJX | FDC_FLAG_TANDY2K))
                                current_drive = real_drive(fdc, fdc->drive);
                            if (fdc->flags & FDC_FLAG_TANDY2K) {
                                /* The motor lines are strapped on, and there is no
                                   DOR to spin the selected drive up with. */
                                fdd_set_motor_enable(fdc->fdd[real_drive(fdc, fdc->drive)], 1);
                            }
                            if (((fdc->command & 0x1F) == 7) || ((fdc->command & 0x1F) == 15))
                                fdc->stat |= (1 << real_drive(fdc, fdc->drive));
                        }
                    }
                    if (fdc->pnum == fdc->ptot) {
                        fdc_log("Got all params %02X\n", fdc->command);
                        for (int i = 0; i < fdc->ptot; i++)
                            fdc_log(" [%d] %02x\n", i, fdc->params[i]);
                        fifo_reset(fdc->fifo_p);
                        fdc->interrupt  = fdc->processed_cmd;
                        fdc->reset_sis_mask = 0;
                        /* Disable timer if enabled. */
                        timer_disable(&fdc->timer);
                        if (fdc_is_nec765(fdc) &&
                            (fdc->processed_cmd == 0x07 || fdc->processed_cmd == 0x0f) &&
                            !fdd_tape_present(fdc->fdd[real_drive(fdc, fdc->drive)])) {
                            fdc_nec_seek(fdc);
                            return;
                        }
                        /* Start timer if needed at this point. */
                        switch (fdc->interrupt & 0x1f) {
                            case 0x02: /* Read a track */
                            case 0x03: /* Specify */
                            case 0x0a: /* Read sector ID */
                            case 0x05: /* Write data */
                            case 0x06: /* Read data */
                            case 0x09: /* Write deleted data */
                            case 0x0c: /* Read deleted data */
                            case 0x11: /* Scan equal */
                            case 0x12: /* Perpendicular mode */
                            case 0x16: /* Verify */
                            case 0x19: /* Scan low or equal */
                            case 0x1d: /* Scan high or equal */
                                /* Do nothing. */
                                break;
                            case 0x07: /* Recalibrate */
                            case 0x0f: /* Seek */
                                if (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX))
                                    timer_set_delay_u64(&fdc->timer, 1000 * TIMER_USEC);
                                else
                                    timer_set_delay_u64(&fdc->timer, 256 * TIMER_USEC);
                                break;                                
                            case 0x13: /* Configure */
                                /*
                                   No execution phase: the controller is ready for the next
                                   command right away. The Windows 98 QIC-117 tape driver
                                   (DRVWQ117) gives it about 100 us before it resets the
                                   controller and tries again; each try nests on the 4 KB
                                   stack it probes from, and a hundred of them run into its
                                   own variables, corrupting the stack pointer it switches
                                   back to.
                                 */
                                timer_set_delay_u64(&fdc->timer, 8 * TIMER_USEC);
                                break;
                            default:
                                timer_set_delay_u64(&fdc->timer, 256 * TIMER_USEC);
                                break;
                        }
                        if ((fdc->flags & FDC_FLAG_PCJX) &&
                            command_has_drivesel[fdc->processed_cmd] &&
                            (fdc->processed_cmd != 0x04) && !fdc_pcjx_drive_enabled(fdc)) {
                            timer_disable(&fdc->timer);
                            if ((fdc->processed_cmd == 0x07) || (fdc->processed_cmd == 0x0f)) {
                                fdc->st0 = 0x70 | (fdc->params[0] & 7);
                                fdc->fintr = 1;
                                fdc->interrupt = -4;
                                fdc_callback(fdc);
                            } else {
                                fdc->rw_track = fdc->params[1];
                                fdc->head = (fdc->params[0] & 4) ? 1 : 0;
                                fdc->sector = fdc->params[3];
                                fdc_noidam(fdc);
                            }
                            return;
                        }
                        /* Unlike IBM PC adapters, PC-98 exposes READY. An
                         * absent mechanism has no poll timer to expire an ID
                         * search, so reject media access before starting it. */
                        if ((fdc->flags & FDC_FLAG_PC98) && fdc_command_uses_media(fdc->processed_cmd) && !fdd_is_ready(fdc->fdd[real_drive(fdc, fdc->drive)])) {
                            if (fdc->processed_cmd != 0x0a && fdc->processed_cmd != 0x0d) {
                                fdc->rw_track = fdc->params[1];
                                fdc->head     = fdc->params[2];
                                fdc->sector   = fdc->params[3];
                            }
                            fdc_error(fdc, 0, 0);
                            fdc->st0 = fdc->res[4] = 0x48 | (fdc->params[0] & 7);
                            return;
                        }
                        if (fdc_command_uses_media(fdc->processed_cmd)) {
                            fdc_start_media(fdc);
                            return;
                        }
                        /* Process the first phase of the command. */
                        switch (fdc->processed_cmd) {
                            case 0x03: /* Specify */
                                fdc->stat       = 0x80;
                                fdc->specify[0] = fdc->params[0];
                                fdc->specify[1] = fdc->params[1];
                                fdc->dma        = (fdc->specify[1] & 1) ^ 1;
                                if (fdc->flags & FDC_FLAG_PCJX)
                                    fdc->dma = 0;
                                if (!fdc->dma && !(fdc->flags & FDC_FLAG_PCJX)) {
                                    fdc_log("FDC command %02X: Lower DRQ on DMA mode disable\n", fdc->processed_cmd);
                                    fdc_dma_drq(fdc, 0);
                                }
                                break;
                            case 0x13: /* Configure */
                                /* No execution or result phase: the chip is
                                   ready for the next command at once. */
                                fdc->config = fdc->params[1];
                                fdc->pretrk = fdc->params[2];
                                fdc->fifo   = (fdc->params[1] & 0x20) ? 0 : 1;
                                fdc->tfifo  = (fdc->params[1] & 0xF);
                                fifo_reset(fdc->fifo_p);
                                fifo_set_len(fdc->fifo_p, fdc->tfifo + 1);
                                fifo_set_trigger_len(fdc->fifo_p, fdc->tfifo + 1);
                                fdc->stat = 0x80;
                                break;
                            case 0x04: /*Sense drive status*/
                                fdd_set_head(fdc->fdd[real_drive(fdc, fdc->drive)],
                                             (fdc->params[0] & 4) ? 1 : 0);
                                break;
                            case 0x07: {
                                /* Recalibrate */
                                fdc->rw_drive = fdc->params[0] & 3;
                                fdc->stat     = (1 << real_drive(fdc, fdc->drive));
                                if (!(fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)))
                                    fdc->stat |= 0x80;
                                fdc->st0 = fdc->params[0] & 3;
                                fdc->st0 |= fdd_get_head(fdc->fdd[real_drive(fdc, fdc->drive)]) ?
                                                0x04 : 0x00;
                                fdc->st0 |= 0x80;
                                drive_num = real_drive(fdc, fdc->drive);
                                /*
                                   Three conditions under which the command should fail. And if this
                                   is a QIC-117 tape drive, it will spin its own motor and use TRK0
                                   as a result line, so none of these apply.
                                 */
                                fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive_num];
                                if (!fdd_tape_present(drv) &&
                                    (!fdd_get_flags(drv) || !drv->motoron ||
                                     fdc_track0(fdc, drive_num))) {
                                    fdc_log("Failed recalibrate\n");
                                    if (!fdd_get_flags(drv) || !drv->motoron)
                                        fdc->st0 = 0x70 | (fdc->params[0] & 3);
                                    else
                                        fdc->st0 = 0x20 | (fdc->params[0] & 3);
                                    fdc->pcn[fdc->params[0] & 3] = 0;
                                    if (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) {
                                        fdc->fintr     = 1;
                                        fdc->interrupt = -4;
                                    } else {
                                        timer_disable(&fdc->timer);
                                        fdc->interrupt = -3;
                                        fdc_callback(fdc);
                                    }
                                    break;
                                }
                                if ((real_drive(fdc, fdc->drive) != 1) || fdc->drv2en)
                                    fdc_seek(fdc, fdc->drive, -fdc->max_track);
                                fdc_log("Recalibrating...\n");
                                fdc->seek_dir = fdc->step = 1;
                                break;
                            }
                            case 0x0f: {
                                /* Seek */
                                fdc->rw_drive = fdc->params[0] & 3;
                                fdc->stat     = (1 << fdc->drive);
                                if (!(fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)))
                                    fdc->stat |= 0x80;
                                fdc->head = 0; /* TODO: See if this is correct. */
                                fdc->st0  = fdc->params[0] & 0x03;
                                fdc->st0 |= (fdc->params[0] & 4);
                                fdc->st0 |= 0x80;
                                fdd_set_head(fdc->fdd[real_drive(fdc, fdc->drive)],
                                             (fdc->params[0] & 4) ? 1 : 0);
                                drive_num = real_drive(fdc, fdc->drive);
                                fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[drive_num];
                                /* Three conditions under which the command should fail. */
                                if (!fdd_get_flags(drv) ||
                                    (!drv->motoron && !fdd_tape_present(fdc->fdd[drive_num]))) {
                                    /* Yes, failed SEEK's still report success, unlike failed RECALIBRATE's. */
                                    fdc->st0 = 0x20 | (fdc->params[0] & 3);
                                    if (fdc->command & 0x80) {
                                        if (fdc->command & 0x40)
                                            fdc->pcn[fdc->params[0] & 3] += fdc->params[1];
                                        else
                                            fdc->pcn[fdc->params[0] & 3] -= fdc->params[1];
                                    } else
                                        fdc->pcn[fdc->params[0] & 3] = fdc->params[1];
                                    if (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) {
                                        fdc->fintr     = 1;
                                        fdc->interrupt = -4;
                                    } else {
                                        timer_disable(&fdc->timer);
                                        fdc->interrupt = -3;
                                        fdc_callback(fdc);
                                    }
                                    break;
                                    }
                                if (fdc->command & 0x80) {
                                    if (fdc->params[1]) {
                                        if (fdc->command & 0x40) {
                                            /* Relative seek inwards. */
                                            fdc->seek_dir = 0;
                                            fdc_seek(fdc, fdc->drive, fdc->params[1]);
                                            fdc->pcn[fdc->params[0] & 3] += fdc->params[1];
                                        } else {
                                            /* Relative seek outwards. */
                                            fdc->seek_dir = 1;
                                            fdc_seek(fdc, fdc->drive, -fdc->params[1]);
                                            fdc->pcn[fdc->params[0] & 3] -= fdc->params[1];
                                        }
                                        fdc->step = 1;
                                    } else {
                                        fdc->st0 = 0x20 | (fdc->params[0] & 3);
                                        fdc->fintr     = 1;
                                        fdc->interrupt = -4;
                                        break;
                                    }
                                } else {
                                    fdc_log("Seeking to track %i (PCN = %i)...\n", fdc->params[1], fdc->pcn[fdc->params[0] & 3]);
                                    if ((fdc->params[1] - fdc->pcn[fdc->params[0] & 3]) == 0) {
                                        fdc_log("Failed seek\n");
                                        fdc->st0 = 0x20 | (fdc->params[0] & 3);
                                        /* Default to polled completion for 386BSD and 1B/V3 compatibility. */
                                        fdc->fintr     = 1;
                                        fdc->interrupt = -4;
                                        if (fdc->flags & FDC_FLAG_IRQ_ON_NOOP_SEEK) {
                                            fdc->interrupt = -3;
                                            fdc_callback(fdc);
                                        }
                                        break;
                                    }
                                    if (fdc->params[1] > fdc->pcn[fdc->params[0] & 3])
                                        fdc->seek_dir = 0;
                                    else
                                        fdc->seek_dir = 1;
                                    fdc_seek(fdc, fdc->drive, fdc->params[1] - fdc->pcn[fdc->params[0] & 3]);
                                    fdc->pcn[fdc->params[0] & 3] = fdc->params[1];
                                    fdc->step                    = 1;
                                }
                                break;
                            } case 0x12: /* Perpendicular mode */
                                fdc->stat = 0x80;
                                if (fdc->params[0] & 0x80)
                                    fdc->perp = fdc->params[0] & 0x3f;
                                else {
                                    fdc->perp &= 0xfc;
                                    fdc->perp |= (fdc->params[0] & 0x03);
                                }
                                return;

                            default:
                                break;
                        }
                    } else
                        fdc->stat = 0x90 | (fdc->stat & 0xf);
                }
                return;
            case 6:
                if (fdc->flags & FDC_FLAG_5550)
                    fdc->xfer_count = (fdc->xfer_count & 0xff00) | val;
                return;
            case 7:
                if (fdc->flags & FDC_FLAG_5550) {
                    fdc->xfer_count = (fdc->xfer_count & 0x00ff) | (val << 8);
                    return;
                }
                if (!(fdc->flags & FDC_FLAG_TOSHIBA) && !(fdc->flags & FDC_FLAG_AT) && !(fdc->flags & FDC_FLAG_UMC))
                    return;
                if (fdc->flags & FDC_FLAG_PS2) {
                    /*
                     * On the Model 25/30 gate array, bit 1 alone selects
                     * 250 kbps; bit 0 is reserved and always reads as zero.
                     */
                    fdc->rate   = val & 0x02;
                    fdc->noprec = !!(val & 0x04);
                } else
                    fdc->rate = val & 0x03;
                /* Steps already follow the new rate, not only the next transfer. */
                fdc_rate(fdc, fdc->drive);
                return;

            default:
                break;
        }
}

static int
fdc_data_pending(const fdc_t *fdc)
{
    if ((fdc_is_nec765(fdc) && !fdc->dma) || (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)))
        return fdc->data_ready ? 1 : 0;
    else if (!fdc->dma)
        return !fifo_get_empty(fdc->fifo_p);

    return 0;
}

uint8_t
fdc_read(uint16_t addr, void *priv)
{
    fdc_t *      fdc   = (fdc_t *) priv;
    uint8_t      ret   = 0xff;
    int          drive = 0;
    fdd_drive_t *drv;

    cycles -= ISA_CYCLES(8);

    if ((fdc->flags & FDC_FLAG_PCJX) &&
        (((addr & 7) != 4) && ((addr & 7) != 5)))
        return 0xff;

    /* The Tandy 2000 puts the status register on 30h and the
       command/data register on 32h, with the data register
       mirrored at the DMA acknowledge address 80h. */
    if (fdc->flags & FDC_FLAG_TANDY2K) {
        if (((addr >= 0x0031) && (addr <= 0x0033)) || (addr == 0x0080))
            addr = 0x03f5;
        else if (addr == 0x0030)
            addr = 0x03f4;
    }

    if (!fdc->power_down || ((addr & 7) == 2))
        switch (addr & 7) {
            case 0: /* STA */
                drive = real_drive(fdc, fdc->dor & 3);
                drv = (fdd_drive_t *) fdc->fdd[drive];
                if (fdc->flags & FDC_FLAG_PS2) {
                    ret   = 0x00;
                    if (fdd_index(drv))                    /* INDEX */
                        ret |= 0x04;
                    if (fdc->seek_dir)                     /* nDIRECTION */
                        ret |= 0x01;
                    if (drv->writeprot)                   /* WRITEPROT */
                        ret |= 0x02;
                    if (!fdd_get_head(drv))                /* nHDSEL */
                        ret |= 0x08;
                    if (fdc_track0(fdc, drive))            /* TRK0 */
                        ret |= 0x10;
                    if (fdc->step)                         /* STEP */
                        ret |= 0x20;
                    if (fdc_dma_get_drq(fdc))              /* DRQ */
                        ret |= 0x40;
                    if (fdc->fintr || fdc->reset_sis_mask)     /* INTR */
                        ret |= 0x80;
                } else if (fdc->flags & FDC_FLAG_PS2_MCA) {
                    ret   = 0x04;
                    if (fdd_index(drv))                    /* nINDEX */
                        ret &= ~0x04;
                    if (!fdc->seek_dir)                    /* DIRECTION */
                        ret |= 0x01;
                    if (!drv->writeprot)                   /* nWRITEPROT */
                        ret |= 0x02;
                    if (fdd_get_head(drv))                 /* HDSEL */
                        ret |= 0x08;
                    if (!fdc_track0(fdc, drive))           /* nTRK0 */
                        ret |= 0x10;
                    if (fdc->step)                         /* STEP */
                        ret |= 0x20;
                    if (!fdd_get_type(fdc->fdd[1]))        /* -Drive 2 Installed */
                        ret |= 0x40;
                    if (fdc->fintr || fdc->reset_sis_mask)     /* INTR */
                        ret |= 0x80;
                } else
                    ret = 0xff;
                break;
            case 1: /* STB */
                if (fdc->flags & FDC_FLAG_PS2) {
                    drive = real_drive(fdc, fdc->dor & 3);
                    ret   = 0x00;
                    if (!fdd_get_type(fdc->fdd[1]))    /* -Drive 2 Installed */
                        ret |= 0x80;
                    /* Write Data, Read Data and Write Enable, latched until
                       the Digital Input register is read (Model 25
                       Technical Reference, 1-79). A turning diskette in
                       the selected drive sends read data all the time. */
                    drv = (fdd_drive_t *) fdc->fdd[drive];
                    if ((fdc->dor & (0x10 << drive)) && !drv->empty)
                        fdc->ras_b |= 0x08;
                    ret |= fdc->ras_b;
                    switch (drive) {                   /* -Drive Select 1,0 */
                        case 0:
                            ret |= 0x43;
                            break;
                        case 1:
                            ret |= 0x23;
                            break;
                        case 2:
                            ret |= 0x62;
                            break;
                        case 3:
                            ret |= 0x61;
                            break;

                        default:
                            break;
                    }
                } else if (fdc->flags & FDC_FLAG_PS2_MCA) {
                    drive = real_drive(fdc, fdc->dor & 3);
                    ret   = 0xc0;
                    ret  |= (fdc->dor & 0x01) << 5;    /* Drive Select 0 */
                    ret  |= (fdc->dor & 0x30) >> 4;    /* Motor Select 1, 0 */
                } else if (fdc->flags & FDC_FLAG_5550) {
                    /* Register mode's digital out register status: the drive
                       is always selected and its motor on, and IPL checks
                       exactly that after it has set up the drive. */
                    ret = 0x71;
                } else if (fdc->flags & FDC_FLAG_COMPAQ) {
                    /* Compaq 386 drive type sense: the BIOS takes bit 7
                       clear on an 80-track drive as a 3.5" 1.44 MB one, and
                       set as a 1.2 MB or 720 kB one. */
                    drive = real_drive(fdc, fdc->dor & 3);
                    drv   = (fdd_drive_t *) fdc->fdd[drive];
                    ret   = 0xff;
                    if (fdd_is_hd(drv) && !fdd_is_525(drv))
                        ret &= ~0x80;
                } else {
                    if (is486 || !fdc->enable_3f1)
                        ret = 0xff;
                    else {
                        if (fdc->flags & FDC_FLAG_UMC) {
                            drive = real_drive(fdc, fdc->dor & 1);
                            ret   = !fdd_is_dd(fdc->fdd[drive]) ? ((fdc->dor & 1) ? 2 : 1) : 0;
                        } else {
                            /* TODO: What is this and what is it used for?
                                     It's almost identical to the PS/2 MCA mode. */
                            drive = real_drive(fdc, fdc->dor & 3);
                            ret   = 0x70;
                            ret  &= ~(drive ? 0x40 : 0x20);
                            ret  |= (fdc->dor & 0x30) >> 4;    /* Motor Select 1, 0 */
                        }
                    }
                }
                break;
            case 2:
                ret = fdc->dor;
                break;
            case 3:
                drive = real_drive(fdc, fdc->dor & 3);
                drv = (fdd_drive_t *) fdc->fdd[drive];
                /* TODO: FDC_FLAG_PS2_TDR? */
                if ((fdc->flags & FDC_FLAG_PS2) || (fdc->flags & FDC_FLAG_PS2_MCA)) {
                    /* 2121/25sx: the gate array reports one type code per
                       selectable drive. Both ROMs decode bits 7-6 and 5-4
                       as the drive type, where only 0x80 (type 4, 1.44MB)
                       and 0x50 (type 6, 2.88MB) are valid and anything else 
                       reads as "no drive"; the same ROMs probe presence with
                       the DOR motor bits cleared. */
                    if (fdc_ps2_tdr_per_slot()) {
                        if (!fdd_get_type(drv))
                            ret = 0x00;
                        else if (!(fdc->dor & 0x30))
                            ret = 0xf0;
                        else if (fdd_is_ed(drv))
                            ret = 0x50;
                        else
                            ret = 0x80;
                    }
                    else if (fdd_is_525(drv))
                        ret = 0x20;
                    else if (fdd_is_ed(drv))
                        ret = 0x10;
                    else
                        ret = 0x00;
                }
                /* PS/55 POST throws an error and halt if ret = 1 or 2, somehow. */
                else if (!fdc->enh_mode)
                    ret = 0x20;
                else if (fdc->flags & FDC_FLAG_SMC661)
                    ret = (fdc->densel_force << 3) | ((!!fdc->swap) << 5) |
                          (fdc->media_id << 6);
                else
                    ret = (fdc->rwc[drive] << 4) | (fdc->media_id << 6);
                break;
            case 4: /*Status*/
                if (fdc->flags & FDC_FLAG_5550)
                    fdc_irq(fdc, 0);
                ret = fdc->stat;
                if (fdc_is_nec765(fdc))
                    ret = (ret & 0xf0) | fdc->seek_busy;
                break;
            case 5: /*Data*/
                if (fdc->flags & FDC_FLAG_5550)
                    fdc_irq(fdc, 0);
                if (fdc->fifointest) {
                    /* Read FIFO buffer in the test mode (PS/55) */
                    ret = fifo_read(fdc->fifo_p);
                    break;
                }
                if ((fdc->stat & 0xf0) == 0xf0) {
                    fdc->stat &= ~0x80;
                    if (fdc_is_nec765(fdc))
                        fdc_irq(fdc, 0);
                    if (fdc_is_nec765(fdc) || (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX))) {
                        ret             = fdc->dat;
                        fdc->data_ready = 0;
                        if (fdc->paramstogo)
                            fdc->stat = 0xd0;
                    } else if (!fdc->dma) {
                        ret = fifo_read(fdc->fifo_p);
                        if (fifo_get_empty(fdc->fifo_p)) {
                            fdc->stat       = fdc->paramstogo ? 0xd0 : 0x70;
                            fdc->data_ready = 0;
                        }
                    } else if (!fdc->fifo) {
                        fdc->data_ready = 0;
                        ret             = fdc->dat;
                    } else
                        ret = fifo_read(fdc->fifo_p);
                    break;
                }
                if (fdc->paramstogo) {
                    /* The result phase takes INT down. A host that latches
                       the line sees the level, and an 8259 drops a request
                       it has not acknowledged. */
                    if ((fdc->flags & (FDC_FLAG_HOSTED | FDC_FLAG_RESULT_CLEARS_INT)) || fdc_is_nec765(fdc))
                        fdc_irq(fdc, 0);
                    fdc->stat &= ~0x80;
                    fdc_log("%i parameters to go\n", fdc->paramstogo);
                    fdc->paramstogo--;
                    ret = fdc->res[10 - fdc->paramstogo];
                    if (!fdc->paramstogo) {
                        fdc->stat = 0x80;
                        if (fdc->seek_results)
                            fdc_int(fdc, 0);
                    } else
                        fdc->stat |= 0xC0;
                } else if (fdc->dma) {
                    ret       = fdc->dat;
                    break;
                } else {
                    fdc->stat &= ~0x80;
                    if (lastbyte)
                        fdc->stat = 0x80;
                    lastbyte        = 0;
                    ret             = fdc->dat;
                    fdc->data_ready = 0;
                }
                fdc->stat &= 0xf0;
                break;
            case 6:
                if (fdc->flags & FDC_FLAG_5550) {
                    /* No media: nothing will move, so the board's counter is
                       already idle and the ROS must not wait out its timeout. */
                    drive = real_drive(fdc, fdc->dor & 3);
                    drv = (fdd_drive_t *) fdc->fdd[drive];
                    ret = drv->empty ? 0 : (fdc->xfer_count & 0xff);
                }
                break;
            case 7: {
                if (fdc->flags & FDC_FLAG_5550) {
                    drive = real_drive(fdc, fdc->dor & 3);
                    drv = (fdd_drive_t *) fdc->fdd[drive];
                    ret = drv->empty ? 0 : (fdc->xfer_count >> 8);
                    break;
                }
                /*Disk change*/
                drive = real_drive(fdc, fdc->dor & 3);
                drv = (fdd_drive_t *) fdc->fdd[drive];

                if (fdc->flags & FDC_FLAG_PS2) {
                    if (fdc->dor & (0x10 << drive))
                        ret = fdd_disk_changed(drv) ? 0x00 : 0x80;
                    else
                        ret = 0x00;
                    /* DMA Enable, No Write Precomp and 250K bps Rate Select
                       read back from the gate array's own registers, with
                       or without a drive running (Model 25 Technical
                       Reference, 1-80). */
                    ret |= (fdc->dor & 0x08);
                    ret |= (fdc->noprec << 2);
                    ret |= (fdc->rate & 0x03);
                } else if (fdc->flags & FDC_FLAG_PS2_MCA) {
                    if (fdc->dor & (0x10 << drive)) {
                        ret = fdd_disk_changed(drv) ? 0x80 : 0x00;
                        ret |= ((fdc->rate & 0x03) << 1);
                        ret |= fdc_get_densel(fdc, drive);
                        ret |= 0x78;
                    } else
                        ret = 0xf9;
                } else {
                    /*
                       The drive only drives DSKCHG while it is selected,
                       and on IBM-compatible adapters the select line sent
                       to the drive is the DOR drive select ANDed with that
                       drive's motor enable bit (IBM 5160 Technical
                       Reference: the motor must be on for the drive to be
                       selected). With the motor off no drive is selected,
                       so the line reads inactive regardless of the media
                       state. OS/2 2.11 and later depend on this.
                    */
                    if (fdc->dor & (0x10 << drive)) {
                        if ((drive == 1) && (fdc->flags & FDC_FLAG_TOSHIBA))
                            ret = 0x00;
                        else
                            ret = fdd_disk_changed(drv) ? 0x80 : 0x00;
                    } else
                        ret = 0x00;

                    if (fdc->flags & FDC_FLAG_DISKCHG_ACTLOW) /*PC2086/3086 seem to reverse this bit*/
                        ret ^= 0x80;

                    /* 0 = ????, 1 = Ext. FDD off, 2 = Ext. FDD = FDD A, 3 = Ext. FDD = FDD B */
                    if (fdc->flags & FDC_FLAG_TOSHIBA) {
                        ret |= (3 << 5);
                        ret |= 0x01;
                    } else
                        ret |= 0x7F;
                }

                fdc->step  = 0;
                fdc->ras_b = 0;
                break;
            } default:
                ret = 0xff;
        }
    fdc_log("[%04X:%08X] Read FDC %04X %02X [%i:%02X]\n", CS, cpu_state.pc, addr, ret, drive, fdc->dor & (0x10 << drive));
    return ret;
}

static void
fdc_poll_common_finish(fdc_t *fdc, int compare, int st5)
{
    if (fdc->find_index)
        fdc->find_index = 0;

    fdc_int(fdc, 1);
    if (!(fdc->flags & FDC_FLAG_FINTR))
        fdc->fintr = 0;
    fdc->stat = 0xD0;
    fdc->st0 = fdc->res[4] = (fdd_get_head(fdc->fdd[real_drive(fdc, fdc->drive)]) ? 4 : 0) |
                             fdc->rw_drive;
    fdc->res[5]            = st5;
    fdc->res[6]            = 0;
    if (fdc->error) {
        fdc->error = 0;
        fdc->st0 |= 0x40;
        fdc->res[4] |= 0x40;
        fdc->res[5] |= fdc->st5;
        fdc->res[6] |= fdc->st6;
    }
    if (fdc->wrong_am) {
        fdc->res[6] |= 0x40;
        fdc->wrong_am = 0;
    }
    if (compare == 1) {
        if (fdc->scan_result == FDD_SCAN_MISS)
            fdc->res[6] |= 0x04; /* SN */
        else if (fdc->scan_result == FDD_SCAN_EQUAL)
            fdc->res[6] |= 0x08; /* SH */
    } else if (compare == 2) {
        if (fdc->track_errors & 1)
            fdc->res[5] |= 0x20;
        if (fdc->track_errors & 2) {
            fdc->res[5] |= 0x20;
            fdc->res[6] |= 0x20;
        }
        if (fdc->track_errors & 4)
            fdc->res[5] |= 0x04;
    }
    fdc->res[7]  = fdc->rw_track;
    fdc->res[8]  = fdc->head;
    fdc->res[9]  = fdc->sector;
    fdc->res[10] = fdc->params[4];
    fdc_log("Read/write finish (%02X %02X %02X %02X %02X %02X %02X)\n", fdc->res[4], fdc->res[5], fdc->res[6], fdc->res[7], fdc->res[8], fdc->res[9], fdc->res[10]);
    ui_sb_update_icon(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 0);
    ui_sb_update_icon_write(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 0);
    /* Turbo can finish before the CPU acknowledges the final PIO data byte. Hold the
       data phase until the host drains it; the read port then starts the result phase. */
    if (fdd_get_turbo(fdc->fdd[real_drive(fdc, fdc->drive)]) && !fdc->tc && fdc_data_pending(fdc))
        fdc->stat = 0xf0;
    fdc->paramstogo = 7;
    fdc_nec_unload_after(fdc);
    fdc_log("FDC command %02X: Lower DRQ on finish\n", fdc->processed_cmd);
    if (!(fdc->flags & FDC_FLAG_PCJX))
        fdc_dma_drq(fdc, 0);
}

static void
fdc_poll_readwrite_finish(fdc_t *fdc, int compare)
{
    if ((fdc->interrupt == 5) || (fdc->interrupt == 9))
        fdd_do_writeback(fdc->fdd[real_drive(fdc, fdc->drive)]);

    fdc->interrupt = -2;

    fdc_poll_common_finish(fdc, compare, 0);
}

static void
fdc_no_dma_end(fdc_t *fdc, int compare)
{
    timer_disable(&fdc->timer);

    fdc_poll_common_finish(fdc, compare, 0x80);
}

static void
fdc_callback(void *priv)
{
    fdc_t *fdc        = (fdc_t *) priv;
    int    drive_num  = 0;
    int    old_sector = 0;
    fdc_log("fdc_callback(): %i\n", fdc->interrupt);
    switch (fdc->interrupt) {
        case -7: /* End of head load time, start the pending media operation. */
            fdc->interrupt = fdc->processed_cmd;
            if (fdc->processed_cmd == 0x0d)
                timer_set_delay_u64(&fdc->timer, 256 * TIMER_USEC);
            fdc_begin_media(fdc);
            return;
        case -3: /* End of command with interrupt */
        case -4: /* Recalibrate/seek completion (PCjr/JX polled status) */
            fdc_int(fdc, fdc->interrupt & 1);
            /* The uPD765A/B main status register keeps CB (DB4, "a read or write
               command is in process") set while a result phase is still being read
               out, so a completion landing mid-transfer must not force idle here. */
            if (!fdc->paramstogo)
                fdc->stat = (fdc->stat & 0xf) | 0x80;
            return;
        case -2: /* End of command */
            fdc->stat = (fdc->stat & 0xf) | 0x80;
            return;
        case -5: /* Reset in power down mode */ 
            fdc->perp &= 0xfc;

            for (uint8_t i = 0; i < 4; i++) {
                ui_sb_update_icon(SB_FLOPPY | (fdc->bus + i), 0);
                ui_sb_update_icon_write(SB_FLOPPY | (fdc->bus + i), 0);
            }

            fdc_ctrl_reset(fdc, 1);

            fdc->fintr = 0;
            memset(fdc->pcn, 0x00, 4 * sizeof(uint16_t));
            return;
        case -1: /* Reset */
            fdc_int(fdc, 1);
            fdc->fintr = 0;
            memset(fdc->pcn, 0x00, 4 * sizeof(uint16_t));
            fdc->reset_sis_mask = 0x0f;
            return;
        case -6: /* DSR Reset clear */
            fdc->dsr |= 0x80;
            return;
        case 0x01: /* Mode */
            fdc->stat         = 0x80;
            if (!(fdc->flags & FDC_FLAG_IGNORE_DENSEL_FORCE))
                fdc->densel_force = (fdc->params[2] & 0xC0) >> 6;
            return;
        case 0x02: /* Read track */
            ui_sb_update_icon(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 1);
            fdc->eot[fdc->drive]--;
            fdc->sector++;
            if (!fdc->eot[fdc->drive] || fdc->tc) {
                fdc_poll_readwrite_finish(fdc, 2);
                return;
            } else {
                fdc_xfer_sync(fdc);
                fdd_readsector(fdc->fdd[real_drive(fdc, fdc->drive)], SECTOR_NEXT,
                               fdc->rw_track, fdc->head,
                               fdc->rate, fdc->params[4]);
                if ((fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) || !fdc->dma) {
                    if (fdd_get_turbo(fdc->fdd[real_drive(fdc, fdc->drive)]) &&
                        !fdc->tc && fdc_data_pending(fdc))
                        fdc->stat = 0xf0;
                    else
                        fdc->stat = 0x70;
                } else {
                    fdc_log("FDC command %02X: Raise DRQ on callback\n", fdc->processed_cmd);
                    fdc_dma_drq(fdc, 1);
                    fdc->stat = 0x50;
                }
            }
            return;
        case 0x04: { /* Sense drive status */
            fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[real_drive(fdc, fdc->drive)];

            fdc->res[10] = fdc->params[0] & 7;
            if (fdc->flags & FDC_FLAG_AT) {
                /* The AT-class controllers (82077AA and the Super I/O ones)
                   report the two-side and ready bits as always set. */
                fdc->res[10] |= 0x28;
            } else {
                /* The XT-class controllers pass the drive's pins through, so
                   a position with no drive has no ready signal to report. */
                if (fdd_is_double_sided(drv))
                    fdc->res[10] |= 0x08;
                if ((fdc->flags & FDC_FLAG_PC98) ? fdd_is_ready(drv) : fdd_get_flags(drv))
                    fdc->res[10] |= 0x20;
            }
            if ((real_drive(fdc, fdc->drive) != 1) || fdc->drv2en) {
                if (fdc_track0(fdc, real_drive(fdc, fdc->drive)))
                    fdc->res[10] |= 0x10;
            }
            if (drv->writeprot)
                fdc->res[10] |= 0x40;
            /* IBM 5550 */
            if ((fdc->flags & FDC_FLAG_5550) && drv->empty)
                fdc->res[10] &= 0xdf; /* Set Not Ready */
            if ((fdc->flags & FDC_FLAG_PCJX) && !fdc_pcjx_drive_enabled(fdc))
                fdc->res[10] = fdc->params[0] & 7;

            fdc->stat       = (fdc->stat & 0xf) | 0xd0;
            fdc->paramstogo = 1;
            fdc->interrupt  = 0;
            return;
        }
        case 0x05: /* Write data */
        case 0x09: /* Write deleted data */
        case 0x06: /* Read data */
        case 0x0c: /* Read deleted data */
        case 0x11: /* Scan equal */
        case 0x16: /* Verify */
        case 0x19: /* Scan low or equal */
        case 0x1d: { /* Scan high or equal */
            fdd_drive_t *drv       = fdc->fdd[real_drive(fdc, fdc->drive)];
            const int read_data    = (fdc->interrupt == 0x06) || (fdc->interrupt == 0x0c);
            const int write_data   = fdc_is_sector_write(fdc);
            const int sector_rw    = write_data || (read_data && !fdd_tape_present(drv));
            const int scan         = fdc_is_scan(fdc);
            const int stop_on_mark = (read_data || scan) && fdc->wrong_am && !(fdc->deleted & 0x20);

            /* Discard any surplus write bytes before the next sector or result. */
            if (write_data && !fdc_is_dma(fdc) && fdc->fifo)
                fifo_reset(fdc->fifo_p);

            /* Preserve the failing ID on an underrun. A mismatched data mark
               with SK clear also stops here (82077AA tables 5-4 and 5-5). */
            if ((sector_rw && stop_on_mark) || ((sector_rw || scan) && fdc->error)) {
                fdc_poll_readwrite_finish(fdc, 0);
                return;
            }
            if (scan) {
                const int step = (fdc->params[7] == 2) ? 2 : 1;

                if (stop_on_mark)
                    fdc->scan_result = FDD_SCAN_MISS;
                if (stop_on_mark || fdc->scan_result != FDD_SCAN_MISS || fdc->tc ||
                    (fdc->sector == fdc->params[5] && (!(fdc->command & 0x80) || (fdc->head & 1)))) {
                    fdc_poll_readwrite_finish(fdc, 1);
                    return;
                }
                if (fdc->sector == fdc->params[5]) {
                    fdc->sector = (fdc->sector & 1) ? 1 : step;
                    fdc->head ^= 1;
                    fdd_set_head(drv, !fdd_get_head(drv));
                    if (!fdd_is_double_sided(drv)) {
                        fdc_noidam(fdc);
                        return;
                    }
                } else
                    fdc->sector += step;
                fdc_xfer_sync(fdc);
                if (!fdc_is_dma(fdc))
                    fdc->stat = fdd_tape_present(drv) ? 0xb0 : 0x30;
                else if (fifo_get_empty(fdc->fifo_p))
                    fdc_dma_drq(fdc, 1);
                fdd_comparesector(drv, fdc->sector, fdc->rw_track, fdc->head, fdc->rate, fdc->params[4]);
                return;
            }
            if (stop_on_mark)
                fdc->tc = 1;
            old_sector = fdc->sector;
            if (fdc->tc) {
                /* This is needed so that the correct results are returned
                   in case of TC. */
                if (fdc->sector == fdc->params[5]) {
                    if (!(fdc->command & 0x80)) {
                        fdc->rw_track++;
                        fdc->sector = 1;
                    } else {
                        if (fdc->head & 1)
                            fdc->rw_track++;

                        fdc->head ^= 1;
                        /* At TC only the result ID advances. ST0.HD reports the
                           physical head at interrupt time. */
                        if (!sector_rw)
                            fdd_set_head(drv, fdc->head);
                        fdc->sector = 1;
                    }
                } else
                    fdc->sector++;
                fdc_poll_readwrite_finish(fdc, 0);
                return;
            }
            if ((fdc->interrupt == 0x16) && (fdc->params[0] & 0x80)) {
                /* VERIFY command, EC set */
                fdc->sc--;
                if (!fdc->sc) {
                    fdc->sector++;
                    fdc_poll_readwrite_finish(fdc, 0);
                    return;
                }
                /* The rest is processed normally per MT flag and EOT. */
            } else if ((fdc->interrupt == 0x16) && !(fdc->params[0] & 0x80)) {
                /* VERIFY command, EC clear */
                if ((fdc->sector == old_sector) && (fdc->head == (fdc->command & 0x80) ? 1 : 0)) {
                    fdc->sector++;
                    fdc_poll_readwrite_finish(fdc, 0);
                    return;
                }
            }
            if (fdc->sector == fdc->params[5]) {
                /* Without TC the last side ends abnormally at the current ID
                   (PC87306 sections 4.1.9 and 4.1.23). */
                if (sector_rw && (!(fdc->command & 0x80) || (fdc->head & 1))) {
                    fdc->error = 1;
                    fdc->st5   = 0x80; /* End of cylinder */
                    fdc->st6   = 0;
                    fdc_poll_readwrite_finish(fdc, 0);
                    return;
                }
                /* Reached end of track, MT bit is clear */
                if (!(fdc->command & 0x80)) {
                    if (fdc->dma) {
                        fdc->rw_track++;
                        fdc->sector = 1;
                    }
                    if (!(fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) && fdc->dma && (old_sector == 255))
                        fdc_no_dma_end(fdc, 0);
                    else
                        fdc_poll_readwrite_finish(fdc, 0);
                    return;
                }
                /* Reached end of track, MT bit is set, head is 1 */
                if (fdc->head & 1) {
                    if (fdc->dma) {
                        fdc->rw_track++;
                        fdc->sector = 1;
                        fdc->head &= 0xFE;
                        fdd_set_head(fdc->fdd[real_drive(fdc, fdc->drive)], 0);
                    }
                    if (!(fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) && fdc->dma && (old_sector == 255))
                        fdc_no_dma_end(fdc, 0);
                    else
                        fdc_poll_readwrite_finish(fdc, 0);
                    return;
                }
                fdc->sector = 1;
                fdc->head |= 1;
                fdd_set_head(drv, !fdd_get_head(drv));
                if (!fdd_is_double_sided(drv)) {
                    fdc_noidam(fdc);
                    return;
                }
            } else if (fdc->sector != fdc->params[5])
                /* EOT matches a sector ID; reads may start beyond it. */
                fdc->sector++;
            if (fdc->interrupt == 0x05 || fdc->interrupt == 0x09)
                ui_sb_update_icon_write(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 1);
            else
                ui_sb_update_icon(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 1);
            switch (fdc->interrupt) {
                case 5:
                case 9:
                    fdc_xfer_sync(fdc);
                    fdd_writesector(fdc->fdd[real_drive(fdc, fdc->drive)], fdc->sector,
                                    fdc->rw_track, fdc->head,
                                    fdc->rate, fdc->params[4]);
                    if ((fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) || !fdc->dma)
                        fdc->stat = write_data ? 0x30 : 0xb0;
                    else {
                        if (fifo_get_empty(fdc->fifo_p)) {
                            fdc_log("FDC command %02X: Raise DRQ on callback\n", fdc->processed_cmd);
                            fdc_dma_drq(fdc, 1);
                        }
                        fdc->stat = 0x10;
                    }
                    break;
                case 6:
                case 0xC:
                case 0x16:
                    fdc_xfer_sync(fdc);
                    fdd_readsector(fdc->fdd[real_drive(fdc, fdc->drive)], fdc->sector,
                                   fdc->rw_track, fdc->head,
                                   fdc->rate, fdc->params[4]);
                    if ((fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) || !fdc->dma) {
                        if (fdd_get_turbo(fdc->fdd[real_drive(fdc, fdc->drive)]) &&
                            !fdc->tc && fdc_data_pending(fdc))
                            fdc->stat = 0xf0;
                        else
                            fdc->stat = 0x70;
                    } else {
                        if (fifo_get_empty(fdc->fifo_p)) {
                            fdc_log("FDC command %02X: Raise DRQ on callback\n", fdc->processed_cmd);
                            fdc_dma_drq(fdc, 1);
                        }
                       fdc->stat = 0x50;
                    }
                    break;

                default:
                    break;
            }
            return;
        }
        case 0x07: /* Recalibrate */
        case 0x17: /*Powerdown mode*/
            fdc->pcn[fdc->params[0] & 3] = 0;
            drive_num                    = real_drive(fdc, fdc->rw_drive);
            fdc->st0                     = 0x20 | (fdc->params[0] & 3);
            fdd_set_head(fdc->fdd[fdc->rw_drive], 0);
            if (!fdc_track0(fdc, drive_num))
                fdc->st0 |= 0x50;
            fdc->stat = 0x10 | (1 << fdc->rw_drive);
            if (fdd_get_turbo(fdc->fdd[drive_num])) {
                if (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) {
                    fdc->fintr     = 1;
                    fdc->interrupt = -4;
                } else {
                    fdc->interrupt = -3;
                }
                timer_set_delay_u64(&fdc->timer, 2048 * TIMER_USEC);
            }
            /* Interrupts and callbacks in the fdd callback function (fdc_seek_complete_interrupt) */
            return;
        case 0x0d: /*Format track*/
            if (fdc->format_state == 1) {
                fdc->format_state = 2;
                timer_set_delay_u64(&fdc->timer, 8 * TIMER_USEC);
            } else if (fdc->format_state == 2) {
                fdc_xfer_sync(fdc);
                fdd_format(fdc->fdd[real_drive(fdc, fdc->drive)], fdc->head,
                           fdc->rate, fdc->params[4]);
                fdc->format_state = 3;
            } else {
                fdc->interrupt = -2;
                fdc_int(fdc, 1);
                if (!(fdc->flags & FDC_FLAG_FINTR))
                    fdc->fintr = 0;
                fdc->stat = 0xD0;
                fdc->st0 = fdc->res[4] = (fdd_get_head(fdc->fdd[real_drive(fdc, fdc->drive)]) ?
                                          4 : 0) | fdc->drive;
                fdc->res[5] = fdc->res[6] = 0;
                fdc->res[7]               = fdc->format_sector_id.id.c;
                fdc->res[8]               = fdc->format_sector_id.id.h;
                fdc->res[9]               = fdc->format_sector_id.id.r;
                fdc->res[10]              = fdc->format_sector_id.id.n;
                fdc->paramstogo           = 7;
                fdc_nec_unload_after(fdc);
                fdc->format_state         = 0;
                return;
            }
            return;
        case 0x0e: /*Dump registers*/
            fdc->stat       = (fdc->stat & 0xf) | 0xd0;
            fdc->res[1]     = fdc->pcn[0];
            fdc->res[2]     = fdc->pcn[1];
            fdc->res[3]     = fdc->pcn[2];
            fdc->res[4]     = fdc->pcn[3];
            fdc->res[5]     = fdc->specify[0];
            fdc->res[6]     = fdc->specify[1];
            fdc->res[7]     = fdc->eot[fdc->drive];
            fdc->res[8]     = (fdc->perp & 0x7f) | ((fdc->lock) ? 0x80 : 0);
            fdc->res[9]     = fdc->config;
            fdc->res[10]    = fdc->pretrk;
            fdc->paramstogo = 10;
            fdc->interrupt  = 0;
            return;
        case 0x0f: /*Seek*/
            fdc->st0  = 0x20 | (fdc->params[0] & 3);
            fdc->stat = 0x10 | (1 << fdc->rw_drive);
            fdd_set_head(fdc->fdd[fdc->rw_drive], 0);
            if (fdd_get_turbo(fdc->fdd[real_drive(fdc, fdc->rw_drive)])) {
                if (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) {
                    fdc->fintr     = 1;
                    fdc->interrupt = -4;
                    timer_set_delay_u64(&fdc->timer, 1024 * TIMER_USEC);
                } else {
                    fdc->interrupt = -3;
                    fdc_callback(fdc);
                }
            }
            // Interrupts and callbacks in the fdd callback function
            return;
        case 0x10: /*Version*/
        case 0x18: /*NSC*/
            fdc->stat       = (fdc->stat & 0xf) | 0xd0;
            fdc->res[10]    = (fdc->interrupt & 0x08) ? 0x73 : 0x90;
            fdc->paramstogo = 1;
            fdc->interrupt  = 0;
            return;
#if 0
        case 0x17: /*Powerdown mode*/
            fdc->stat       = (fdc->stat & 0xf) | 0xd0;
            fdc->res[10]    = fdc->params[0];
            fdc->paramstogo = 1;
            fdc->interrupt  = 0;
            return;
#endif
        case 0x13: /*Configure*/
            fdc->config = fdc->params[1];
            fdc->pretrk = fdc->params[2];
            fdc->fifo   = (fdc->params[1] & 0x20) ? 0 : 1;
            fdc->tfifo  = (fdc->params[1] & 0xF);
            fifo_reset(fdc->fifo_p);
            fifo_set_len(fdc->fifo_p, fdc->tfifo + 1);
            fifo_set_trigger_len(fdc->fifo_p, fdc->tfifo + 1);
            fdc->stat   = 0x80;
            return;
        case 0x14: /*Unlock*/
        case 0x94: /*Lock*/
            fdc->lock       = (fdc->interrupt & 0x80) ? 1 : 0;
            fdc->stat       = (fdc->stat & 0xf) | 0xd0;
            fdc->res[10]    = (fdc->interrupt & 0x80) ? 0x10 : 0x00;
            fdc->paramstogo = 1;
            fdc->interrupt  = 0;
            return;
        case 0xfc: /*Invalid*/
            fdc->dat = fdc->st0 = 0x80;
            fdc->stat           = (fdc->stat & 0xf) | 0xd0;
            fdc->res[10]        = fdc->st0;
            fdc->paramstogo     = 1;
            fdc->interrupt      = 0;
            return;

        default:
            break;
    }
}

void
fdc_error(fdc_t *fdc, int st5, int st6)
{
    fdc_log("FDC command %02X: Lower DRQ on error\n", fdc->processed_cmd);
    if (!(fdc->flags & FDC_FLAG_PCJX))
        fdc_dma_drq(fdc, 0);
    timer_disable(&fdc->timer);

    if (fdc->find_index)
        fdc->find_index = 0;

    fdc_int(fdc, 1);
    if (!(fdc->flags & FDC_FLAG_FINTR))
        fdc->fintr = 0;
    fdc->stat = 0xD0;
    fdc->st0 = fdc->res[4] = 0x40 | (fdd_get_head(fdc->fdd[real_drive(fdc, fdc->drive)]) ?
                                     4 : 0) | fdc->rw_drive;
    if (fdc->head && !fdd_is_double_sided(fdc->fdd[real_drive(fdc, fdc->drive)])) {
        fdc->st0 |= 0x08;
        if (fdc_is_nec765(fdc))
            fdc->res[4] = fdc->st0;
    }
    fdc->res[5] = st5;
    fdc->res[6] = st6;
    if (fdc->wrong_am) {
        fdc->res[6] |= 0x40;
        fdc->wrong_am = 0;
    }
    fdc_log("FDC Error: %02X %02X %02X\n", fdc->res[4], fdc->res[5], fdc->res[6]);
    switch (fdc->interrupt) {
        case 0x02:
        case 0x05:
        case 0x06:
        case 0x09:
        case 0x0C:
        case 0x11:
        case 0x16:
        case 0x19:
        case 0x1D:
            fdc->res[7]  = fdc->rw_track;
            fdc->res[8]  = fdc->head;
            fdc->res[9]  = fdc->sector;
            fdc->res[10] = fdc->params[4];
            break;
        default:
            fdc->res[7]  = 0;
            fdc->res[8]  = 0;
            fdc->res[9]  = 0;
            fdc->res[10] = 0;
            break;
    }
    ui_sb_update_icon(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 0);
    ui_sb_update_icon_write(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 0);
    fdc->paramstogo = 7;
    fdc_nec_unload_after(fdc);
    /* The error result must not displace an unread final data byte either. */
    if (fdd_get_turbo(fdc->fdd[real_drive(fdc, fdc->drive)]) && !fdc->tc &&
        fdc_data_pending(fdc))
        fdc->stat = 0xf0;
}

void
fdc_index_pulse(fdc_t *fdc)
{
    fdc_log("FDC: Index pulse\n");
    fdc->find_index = 0;
}

void
fdc_overrun(fdc_t *fdc)
{
    fdd_stop(fdc->fdd[fdc->drive]);

    fdc_log("FDC error: DMA overrun\n");
    fdc_error(fdc, 0x10, 0);
}

void
fdc_media_removed(fdc_t *fdc, int drive)
{
    /* PC-98 and Tandy 2000 wire the mechanism's READY input to the 765. IBM PC
     * adapters tie it active and still detect absent media by searching for IDs. */
    if (!(fdc->flags & (FDC_FLAG_PC98 | FDC_FLAG_TANDY2K)))
        return;
    fdc->ready_dropped |= 1 << (drive & 3);
    if (!(fdc->flags & FDC_FLAG_PC98))
        return;
    if (real_drive(fdc, fdc->drive) != drive || fdc->pnum != fdc->ptot || !(fdc->stat & 0x10) || (fdc->stat & 0xf0) == 0xd0 || (fdc->stat & 0xf0) == 0x90)
        return;

    if (fdc_command_uses_media(fdc->processed_cmd)) {
        fifo_reset(fdc->fifo_p);
        fdc->data_ready = 0;
        fdc_error(fdc, 0, 0);
        /* uPD765 ST0 IC=11: READY changed during execution; NR=1. */
        fdc->st0 = fdc->res[4] = 0xc8 | (fdc->params[0] & 7);
    }
}

int
fdc_is_verify(fdc_t *fdc)
{
    return ((fdc->deleted & 2) && (fdc->processed_cmd == 0x16)) ? 1 : 0;
}

int
fdc_data(fdc_t *fdc, uint8_t data, int last)
{
    int result = 0;

    if (fdc->find_index)
        fdc->find_index = 0;

    if ((fdc->deleted & 2) && (fdc->processed_cmd == 0x16)) {
        /* A native FDC VERIFY command has no host data transfer. */
        return 0;
    }

    if ((fdc_is_nec765(fdc) && !fdc->dma) || (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX))) {
        if (fdc->tc)
            return 0;

        if (fdc->data_ready) {
            fdc_overrun(fdc);
            return -1;
        }

        fdc->dat        = data;
        fdc->stat       = 0xf0;
        fdc->data_ready = 1;
        if (fdc_is_nec765(fdc))
            fdc_int(fdc, 0);
    } else if (!fdc->dma) {
        /* The controller carries its 16-byte FIFO whether or not the FIFO
           threshold is enabled: "FIFO disabled" only means a threshold of
           one byte, not a single holding register. An overrun is a full
           FIFO, not the second byte to arrive. */
        if (fdc->tc)
            return 0;

        if (fifo_get_full(fdc->fifo_p)) {
            fdc_overrun(fdc);
            return -1;
        }

        fifo_write(data, fdc->fifo_p);
        fdc->stat       = 0xf0;
        fdc->data_ready = 1;
    } else {
        if (fdc->tc)
            return -1;

        if (!fdc->fifo || (fdc->tfifo < 1)) {
            fdc->data_ready = 1;
            fdc->stat       = 0x50;
            fdc_log("FDC command %02X: Raise DRQ on data read from drive without FIFO\n", fdc->processed_cmd);
            fdc_dma_drq(fdc, 1);

            fdc->dat = data;
            fdc_xfer_count_down(fdc);
            result = fdc_dma_write(fdc, data);

            if (result & DMA_OVER) {
                fdc_log("FDC command %02X: Lower DRQ on data read from drive without FIFO #1\n", fdc->processed_cmd);
                fdc_dma_drq(fdc, 0);
                fdc->tc = 1;
                return -1;
            }
            fdc_log("FDC command %02X: Lower DRQ on data read from drive without FIFO #2\n", fdc->processed_cmd);
            fdc_dma_drq(fdc, 0);
        } else {
            /* FIFO enabled */
            fifo_write(data, fdc->fifo_p);
            if (last || fifo_get_full(fdc->fifo_p)) {
                /* We have wrapped around, means FIFO is over */
                fdc->data_ready = 1;
                fdc->stat       = 0x50;
                fdc_log("FDC command %02X: Raise DRQ on data read from drive with FIFO\n", fdc->processed_cmd);
                fdc_dma_drq(fdc, 1);

                while (!fifo_get_empty(fdc->fifo_p)) {
                    result = fdc_dma_write(fdc, fifo_read(fdc->fifo_p));
                    fdc_xfer_count_down(fdc);

                    if (result & DMA_OVER) {
                        fdc_log("FDC command %02X: Lower DRQ on data read from drive with FIFO #1\n", fdc->processed_cmd);
                        fdc_dma_drq(fdc, 0);
                        fdc->tc = 1;
                        return -1;
                    }
                }
                fdc_log("FDC command %02X: Lower DRQ on data read from drive with FIFO #2\n", fdc->processed_cmd);
                fdc_dma_drq(fdc, 0);
            }
        }
    }

    return 0;
}

void
fdc_track_finishread(fdc_t *fdc, int condition)
{
    fdc->stat = 0x10;
    fdc->track_errors |= condition;
    fdc_callback(fdc);
}

void
fdc_sector_finishcompare(fdc_t *fdc, int result)
{
    fdc->stat        = 0x10;
    fdc->scan_result = result;
    fdc_callback(fdc);
}

void
fdc_sector_finishread(fdc_t *fdc)
{
    /* With ND set, the last byte also has a service deadline. The A
       misses OR on that byte; the B reports it (NEC, p. 5-7). */
    if (fdc_is_nec765(fdc) && !fdc->dma && fdc->data_ready && !fdc->tc &&
        (fdc->interrupt == 0x06 || fdc->interrupt == 0x0c) &&
        !fdd_get_turbo(fdc->fdd[real_drive(fdc, fdc->drive)])) {
        fdc->data_ready = 0;
        fdc->error = 1;
        fdc->st5 = fdc->nec_b ? 0x10 : 0;
        fdc->st6 = 0;
        fdc_irq(fdc, 0);
    }
    fdc->stat   = 0x10;
    fdc_callback(fdc);
}

/* There is no sector ID. */
void
fdc_noidam(fdc_t *fdc)
{
    fdc_log("FDC error: No ID address mark\n");
    fdc_error(fdc, 1, 0);
}

/* Sector ID's are there, but there is no sector. */
void
fdc_nosector(fdc_t *fdc)
{
    fdc_log("FDC error: ID address marks found but not the specified sector\n");
    fdc_error(fdc, 4, 0);
}

/* There is no sector data. */
void
fdc_nodataam(fdc_t *fdc)
{
    fdc_log("FDC error: No data address mark\n");
    fdc_error(fdc, 1, 1);
}

/* Abnormal termination with both status 1 and 2 set to 0, used when abnormally
   terminating the fdc_t FORMAT TRACK command. */
void
fdc_cannotformat(fdc_t *fdc)
{
    fdc_log("FDC error: Abnormal termination during format\n");
    fdc_error(fdc, 0, 0);
}

void
fdc_datacrcerror(fdc_t *fdc)
{
    fdc_log("FDC error: Data CRC error\n");
    fdc_error(fdc, 0x20, 0x20);
}

void
fdc_headercrcerror(fdc_t *fdc)
{
    fdc_log("FDC error: Header CRC error\n");
    /* READ ID also sets No Data when the controller finds no valid ID. */
    fdc_error(fdc, ((fdc->processed_cmd & 0x1f) == 0x0a) ? 0x24 : 0x20, 0);
}

void
fdc_cylinder_error(fdc_t *fdc, int bad, int wrong)
{
    /* D765-003 sets BC separately. Interpret the 82077AA WC condition
       (any cylinder mismatch) as including C=FF on enhanced controllers. */
    if (bad && (fdc->flags & FDC_FLAG_AT) && !(fdc->flags & FDC_FLAG_NEC))
        wrong = 1;
    fdc_error(fdc, 0x04, (bad ? 0x02 : 0) | (wrong ? 0x10 : 0));
}

void
fdc_writeprotect(fdc_t *fdc)
{
    fdc_log("FDC error: Write protected\n");
    fdc_error(fdc, 0x02, 0);
}

int
fdc_getdata(fdc_t *fdc, int last)
{
    int data = 0;

    /* Drain prefetched bytes before padding the rest of the sector. */
    if (fdc_terminal_count(fdc)) {
        if (fdc_is_scan(fdc))
            return 0xff;
        if (fdc_is_sector_write(fdc))
            return 0;
    }

    if (fdc->find_index)
        fdc->find_index = 0;

    if ((fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) || !fdc->dma) {
        const int sector_write = fdc_is_sector_write(fdc) || fdc_is_scan(fdc);
        const int use_fifo     = !(fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) && fdc->fifo &&
                                 (sector_write || (fdc->tfifo >= 1));
        if (sector_write) {
            /* A PC-9821V200 still requests data after missing a byte. */
            const int resume = fdc->flags & FDC_FLAG_PC98;
            const int empty  = use_fifo ? fifo_get_empty(fdc->fifo_p) : (fdc->stat & 0x80);

            if (empty || (fdc->error && !resume)) {
                /* The 82077AA pads with zeros. The PC87306 repeats the last byte. */
                const int last_on_a = last && !fdc->error && fdc_is_nec765(fdc) && !fdc->nec_b;
                fdc->error = 1;
                fdc->st5   = last_on_a ? 0 : 0x10;
                fdc->st6   = 0;
                fdc->stat  = (!last && resume) ? 0xb0 : 0x30;
                return (fdc->flags & FDC_FLAG_NSC) ? fdc->dat : 0;
            }
        }
        if (!use_fifo) {
            data = fdc->dat;

            if (!last) {
                fdc->stat = 0xb0;
                if (fdc_is_nec765(fdc))
                    fdc_int(fdc, 0);
            }
        } else {
            data = fifo_read(fdc->fifo_p);
            if (sector_write)
                fdc->dat = data;

            if (!last && fifo_get_empty(fdc->fifo_p))
                fdc->stat = 0xb0;
        }
    } else {
        if (!fdc->fifo || (fdc->tfifo < 1)) {
            data = fdc_dma_read(fdc);
            fdc_log("FDC command %02X: Lower DRQ on data write to drive without FIFO\n", fdc->processed_cmd);
            fdc_dma_drq(fdc, 0);

            if (data != DMA_NODATA)
                fdc_xfer_count_down(fdc);

            if (data & DMA_OVER)
                fdc->tc = 1;

            if (!last && !fdc->tc) {
                fdc_log("FDC command %02X: Raise DRQ on data write to drive without FIFO\n", fdc->processed_cmd);
                fdc_dma_drq(fdc, 1);
                fdc->stat = 0x10;
            }
        } else {
            if (fifo_get_empty(fdc->fifo_p)) {
                while (!fifo_get_full(fdc->fifo_p)) {
                    data            = fdc_dma_read(fdc);
                    fifo_write(data, fdc->fifo_p);

                    if (data != DMA_NODATA)
                        fdc_xfer_count_down(fdc);

                    if (data == DMA_NODATA) {
                        fdc_log("FDC command %02X: DMA read with no data!\n", fdc->processed_cmd);
                    }

                    if (data & DMA_OVER) {
                        fdc_log("FDC command %02X: Lower DRQ on data write to drive with FIFO #1\n",
                                fdc->processed_cmd);
                        fdc_dma_drq(fdc, 0);
                        fdc->tc = 1;
                        break;
                    }
                }

                if (fdc_dma_get_drq(fdc)) {
                    fdc_log("FDC command %02X: Lower DRQ on data write to drive with FIFO #2\n", fdc->processed_cmd);
                    fdc_dma_drq(fdc, 0);
                }
            }

            fdc_log("FDC command %02X: Reading data at FIFO position: %i\n", fdc->processed_cmd, fifo_get_count(fdc->fifo_p));
            data = fifo_read(fdc->fifo_p);

            if (!last && !fdc->tc && fifo_get_empty(fdc->fifo_p)) {
                fdc_log("FDC command %02X: Raise DRQ on data write to drive with FIFO\n", fdc->processed_cmd);
                fdc_dma_drq(fdc, 1);
                fdc->stat = 0x10;
            }
        }
    }

    return data & 0xff;
}

void
fdc_sectorid(fdc_t *fdc, uint8_t track, uint8_t side, uint8_t sector, uint8_t size, UNUSED(uint8_t crc1), UNUSED(uint8_t crc2))
{
    fdc_int(fdc, 1);
    /* Like every other data command's completion: READ ID leaves no seek
       status behind, so a later SENSE INTERRUPT STATUS must not report one.
       A stale fintr here made the PC-98 Windows 98 floppy driver see a
       second ST0=00 after its next SEEK and reject 1.25 MB media. */
    if (!(fdc->flags & FDC_FLAG_FINTR))
        fdc->fintr = 0;
    fdc->stat = 0xD0;
    fdc->st0 = fdc->res[4] = (fdd_get_head(fdc->fdd[real_drive(fdc, fdc->drive)]) ? 4 : 0) |
                             fdc->drive;
    fdc->res[5]            = 0;
    fdc->res[6]            = 0;
    fdc->res[7]            = track;
    fdc->res[8]            = side;
    fdc->res[9]            = sector;
    fdc->res[10]           = size;
    ui_sb_update_icon(SB_FLOPPY | (fdc->bus + real_drive(fdc, fdc->drive)), 0);
    fdc->paramstogo = 7;
    fdc_nec_unload_after(fdc);
    fdc_log("FDC command %02X: Lower DRQ on returning sector ID\n", fdc->processed_cmd);
    if (!(fdc->flags & FDC_FLAG_PCJX))
        fdc_dma_drq(fdc, 0);
}

uint8_t
fdc_get_swwp(fdc_t *fdc)
{
    return fdc->swwp;
}

void
fdc_set_swwp(fdc_t *fdc, const uint8_t new_swwp)
{
    fdc->swwp = new_swwp;
}

uint8_t
fdc_get_diswr(fdc_t *fdc)
{
    if (!fdc)
        return 0;

    return fdc->disable_write;
}

void
fdc_set_diswr(fdc_t *fdc, uint8_t diswr)
{
    fdc->disable_write = diswr;
}

uint8_t
fdc_get_swap(fdc_t *fdc)
{
    return fdc->swap;
}

void
fdc_set_swap(fdc_t *fdc, uint8_t swap)
{
    fdc->swap = swap;
}

void
fdc_set_irq(fdc_t *fdc, int irq)
{
    fdc->irq = irq;
}

void
fdc_set_dma_ch(fdc_t *fdc, int dma_ch)
{
    fdc->dma_ch = dma_ch;
}

void
fdc_set_host(fdc_t *fdc, const fdc_host_t *host, void *priv)
{
    fdc->host      = host;
    fdc->host_priv = priv;
}

void
fdc_set_base(fdc_t *fdc, int base)
{
    int super_io = (fdc->flags & FDC_FLAG_SUPERIO);

    if ((base == 0x0000) && !(fdc->flags & FDC_FLAG_PCJX)) {
        fdc->base_address = base;
        return;
    }

    /* The Tandy 2000 decodes its host registers on the 16-bit bus at
       30h/32h, rather than at the address the caller passes. */
    if (fdc->flags & FDC_FLAG_TANDY2K)
        base = 0x0030;

    if (fdc->flags & FDC_FLAG_PCJX) {
        io_sethandler(base, 0x0008, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
    } else if (fdc->flags & FDC_FLAG_NSC) {
        if (fdc->flags & FDC_FLAG_NO_TDR) {
            io_sethandler(base + 2, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            io_sethandler(base + 4, 0x0002, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        } else
            io_sethandler(base + 2, 0x0004, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        io_sethandler(base + 7, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
    } else if (fdc->flags & FDC_FLAG_5550) {
        io_sethandler(base, 0x0003, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        io_sethandler(base + 0x0004, 0x0001, fdc_read, NULL, NULL, NULL, NULL, NULL, fdc);
        io_sethandler(base + 0x0005, 0x0003, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
    } else if (fdc->flags & FDC_FLAG_TANDY2K) {
        io_sethandler(base, 0x0004, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        io_sethandler(0x0080, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
    } else {
        if ((fdc->flags & FDC_FLAG_AT) || (fdc->flags & FDC_FLAG_AMSTRAD)) {
            if (super_io && (fdc->flags & FDC_FLAG_NO_TDR)) {
                io_sethandler(base + 2, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
                io_sethandler(base + 4, 0x0002, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            } else
                io_sethandler(base + (super_io ? 2 : 0), super_io ? 0x0004 : 0x0006, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            io_sethandler(base + 7, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        } else {
            if (fdc->flags & FDC_FLAG_PCJR)
                io_sethandler(base, 0x0010, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            else {
                if (fdc->flags & FDC_FLAG_UMC)
                    io_sethandler(base + 0x0001, 0x0001, fdc_read, NULL, NULL, NULL, NULL, NULL, fdc);
                io_sethandler(base + 0x0002, 0x0001, NULL, NULL, NULL, fdc_write, NULL, NULL, fdc);
                io_sethandler(base + 0x0004, 0x0001, fdc_read, NULL, NULL, NULL, NULL, NULL, fdc);
                io_sethandler(base + 0x0005, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
                if ((fdc->flags & FDC_FLAG_TOSHIBA) || (fdc->flags & FDC_FLAG_UMC))
                    io_sethandler(base + 0x0007, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            }
        }
    }
    fdc->base_address = base;
    fdc_log("FDC Base address set%s (%04X)\n", super_io ? " for Super I/O" : "", fdc->base_address);
}

void
fdc_remove(fdc_t *fdc)
{
    int super_io = (fdc->flags & FDC_FLAG_SUPERIO);

    if ((fdc->base_address == 0x0000) && !(fdc->flags & FDC_FLAG_PCJX))
        return;

    fdc_log("FDC Removed (%04X)\n", fdc->base_address);
    if (fdc->flags & FDC_FLAG_PCJX) {
        io_removehandler(fdc->base_address, 0x0008, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
    } else if (fdc->flags & FDC_FLAG_NSC) {
        if (fdc->flags & FDC_FLAG_NO_TDR) {
            io_removehandler(fdc->base_address + 2, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            io_removehandler(fdc->base_address + 4, 0x0002, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        } else
            io_removehandler(fdc->base_address + 2, 0x0004, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        io_removehandler(fdc->base_address + 7, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
    } else if (fdc->flags & FDC_FLAG_5550) {
        io_removehandler(fdc->base_address, 0x0003, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        io_removehandler(fdc->base_address + 4, 0x0001, fdc_read, NULL, NULL, NULL, NULL, NULL, fdc);
        io_removehandler(fdc->base_address + 5, 0x0003, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
    } else if (fdc->flags & FDC_FLAG_TANDY2K) {
        io_removehandler(0x0030, 0x0004, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        io_removehandler(0x0080, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
    } else {
        if ((fdc->flags & FDC_FLAG_AT) || (fdc->flags & FDC_FLAG_AMSTRAD)) {
            if (super_io && (fdc->flags & FDC_FLAG_NO_TDR)) {
                io_removehandler(fdc->base_address + 2, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
                io_removehandler(fdc->base_address + 4, 0x0002, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            } else
                io_removehandler(fdc->base_address + (super_io ? 2 : 0), super_io ? 0x0004 : 0x0006, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            io_removehandler(fdc->base_address + 7, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
        } else {
            if (fdc->flags & FDC_FLAG_PCJR)
                io_removehandler(fdc->base_address, 0x0010, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            else {
                if (fdc->flags & FDC_FLAG_UMC)
                    io_removehandler(fdc->base_address + 0x0001, 0x0001, fdc_read, NULL, NULL, NULL, NULL, NULL, fdc);
                io_removehandler(fdc->base_address + 0x0002, 0x0001, NULL, NULL, NULL, fdc_write, NULL, NULL, fdc);
                io_removehandler(fdc->base_address + 0x0004, 0x0001, fdc_read, NULL, NULL, NULL, NULL, NULL, fdc);
                io_removehandler(fdc->base_address + 0x0005, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
                if ((fdc->flags & FDC_FLAG_TOSHIBA) || (fdc->flags & FDC_FLAG_UMC))
                    io_removehandler(fdc->base_address + 0x0007, 0x0001, fdc_read, NULL, NULL, fdc_write, NULL, NULL, fdc);
            }
        }
    }
}

void
fdc_reset(void *priv)
{
    uint8_t default_rwc;

    fdc_t *fdc = (fdc_t *) priv;

    if (fdc->flags & FDC_FLAG_PC98)
        fdc_pc98_abort(fdc);

    /* Reset boot status to POST on controller reset */
    fdd_boot_status_reset();

    default_rwc = (fdc->flags & FDC_FLAG_START_RWC_1) ? 1 : 0;

    fdc->enable_3f1 = 1;

    fdc_update_enh_mode(fdc, 0);
    /* PC-98 DENSEL is driven by the motherboard, not a resettable AT CCR.
     * device_reset_all() visits that board before its nested FDC. */
    if (!(fdc->flags & FDC_FLAG_PC98))
        fdc_update_densel_polarity(fdc, !(fdc->flags & FDC_FLAG_DENSEL_INVERT));
    if (fdc->flags & FDC_FLAG_NSC)
        fdc_update_densel_force(fdc, 3);
    else
        fdc_update_densel_force(fdc, 0);
    fdc_update_rwc(fdc, 0, default_rwc);
    fdc_update_rwc(fdc, 1, default_rwc);
    fdc_update_rwc(fdc, 2, default_rwc);
    fdc_update_rwc(fdc, 3, default_rwc);
    /*
       The OKI IF386SX natively supports the Japanese 1.25 MB floppy format,
       since it can read such images just fine, it also attempts to use data
       rate 01 on a 3.5" MB drive (which is the only kind it can physically
       take, anyway), and rate 01 on a 3.5" MB drive is usually used by 3-mode
       drives to switch to 360 RPM. Hence why I'm switching DRVDEN to 1, so
       rate 01 becomes 500 kbps, so on a 3-mode 3.5" drive, 1.25 MB floppies
       can be read. The side effect is that to read 5.25" 360k drives, you
       need to use a dual-RPM 5.25" drive - but hey, that finally gets those
       drives some usage as well.
     */
    fdc_update_drvrate(fdc, 0, (machines[machine].init == machine_at_if386sx_init));
    fdc_update_drvrate(fdc, 1, (machines[machine].init == machine_at_if386sx_init));
    fdc_update_drvrate(fdc, 2, (machines[machine].init == machine_at_if386sx_init));
    fdc_update_drvrate(fdc, 3, (machines[machine].init == machine_at_if386sx_init));
    fdc_update_drv2en(fdc, 1);
    fdc_update_rates(fdc);

    fdc->fifo  = 0;
    fdc->tfifo = 1;
    fdc->fifointest = 0;

    fdc->xfer_count = 0;

    if (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX)) {
        fdc->dma        = 0;
        fdc->specify[1] = 1;
    } else {
        fdc->dma        = 1;
        fdc->specify[1] = fdc_is_nec765(fdc) ? (fdc->specify[1] & 0xfe) : 0;
    }
    fdc->config = 0x20;
    fdc->pretrk = 0;

    fdc->lock          = 0;
    fdc->find_index    = 0;

    fdc->swwp          = 0;
    fdc->disable_write = 0;

    fdc_ctrl_reset(fdc, !(fdc->flags & FDC_FLAG_PNP));

    /* The 5550's FDC reset port (3F2h) comes up asserted, so the MSR reads
       0x00 rather than the uPD765's idle 0x80 until the guest pulses it. */
    if (fdc->flags & FDC_FLAG_5550)
        fdc->stat = 0x00;

    if (!(fdc->flags & (FDC_FLAG_AT | FDC_FLAG_PC98)))
        fdc->rate = 2;

    if (fdc->flags & FDC_FLAG_PC98)
        fdc_update_rates(fdc);

    fdc->max_track = (fdc->flags & FDC_FLAG_MORE_TRACKS) ? 85 : 79;

    /* Native motherboard adapters own their port decoders.  A later reset
     * must not install a second, IBM-style controller at 3F0h on PC-98. */
    /* The JX motherboard owns every programmable decode alias. */
    if (!(fdc->flags & (FDC_FLAG_PCJX | FDC_FLAG_IBM5140 | FDC_FLAG_HOSTED | FDC_FLAG_PC98))) {
        if (!(fdc->flags & FDC_FLAG_PNP)) {
            fdc_remove(fdc);
            if (fdc->flags & FDC_FLAG_SEC)
                fdc_set_base(fdc, FDC_SECONDARY_ADDR);
            else if (fdc->flags & FDC_FLAG_TER)
                fdc_set_base(fdc, FDC_TERTIARY_ADDR);
            else if (fdc->flags & FDC_FLAG_QUA)
                fdc_set_base(fdc, FDC_QUATERNARY_ADDR);
            else
                fdc_set_base(fdc, (fdc->flags & FDC_FLAG_PCJR) ? FDC_PRIMARY_PCJR_ADDR : FDC_PRIMARY_ADDR);
        }
    } else if (fdc->flags & FDC_FLAG_PCJX) {
        fdc_pcjx_dor(fdc, 0);
    }

    current_drive = 0;

    for (uint8_t i = 0; i < 4; i++) {
        ui_sb_update_icon(SB_FLOPPY | (fdc->bus + i), 0);
        ui_sb_update_icon_write(SB_FLOPPY | (fdc->bus + i), 0);
    }

    if (!(fdc->flags & FDC_FLAG_PNP))
        fdc->power_down = 0;

    fdc->media_id   = 0;

    /* The board may have released RESET before this device's reset callback.
     * Recreate only the post-reset notification after cancelling old work. */
    if (fdc->flags & FDC_FLAG_PC98) {
        if (fdc->dor & 4)
            fdc_soft_reset(fdc);
        else
            fdc->stat = 0;
    }

    if (fdc->flags & FDC_FLAG_TANDY2K) {
        fdc->ready_seen      = fdc_tandy2k_ready_lines(fdc);
        fdc->ready_dropped   = 0;
        fdc->ready_sis_head  = 0;
        fdc->ready_sis_count = 0;
        if (fdc->ready_poll_timer.callback)
            timer_set_delay_u64(&fdc->ready_poll_timer, 1000ULL * TIMER_USEC);
    }
}

static void
fdc_close(void *priv)
{
    fdc_t *fdc = (fdc_t *) priv;

    /* Stop timers. */
    timer_disable(&fdc->watchdog_timer);
    timer_disable(&fdc->timer);
    if (fdc->flags & FDC_FLAG_TANDY2K)
        timer_disable(&fdc->ready_poll_timer);

    /* Detaching a native controller must also release its bus outputs. */
    if (fdc->flags & FDC_FLAG_PC98) {
        dma_set_drq(fdc->dma_ch, 0);
        if (fdc->irq != 0xff)
            picintc(1 << fdc->irq);
    }

    fifo_close(fdc->fifo_p);

    fdcinited = 0;

    if (fdc->no_drives == NULL)
        bus_owner[fdc->bus / 4] = NULL;

    for (int i = 0; i < 4; i++) {
        fdd_drive_t *drv = (fdd_drive_t *) fdc->fdd[i];
        /* A drive's decoder and deferred seek still reference this FDC.
         * Cancel them before detaching the controller, retaining the media. */
        timer_disable(&fdc->seek_slot[i].timer);
        fdd_stop(drv);
        fdd_set_motor_enable(drv, 0);
        timer_disable(&drv->seek_timer);
        timer_disable(&drv->ready_timer);
        drv->seek_in_progress = 0;
        memset(&drv->pending, 0, sizeof(drv->pending));
        drv->ctrl      = NULL;
        drv->ctrl_priv = NULL;
    }

    if (fdc->no_drives != NULL) {
        for (int i = 0; i < 4; i++)
            timer_disable(&((fdd_drive_t *) fdc->no_drives)[i].poll_time);
        free(fdc->no_drives);
    }

    free(fdc);
}

static void *
fdc_init(const device_t *info)
{
    fdc_t *fdc = (fdc_t *) calloc(1, sizeof(fdc_t));

    /* The drive table has room for FDD_NUM / 4 controllers; any further one gets
       four empty drives of its own. */
    while ((fdc->bus < FDD_NUM) && (bus_owner[fdc->bus / 4] != NULL))
        fdc->bus += 4;

    if (fdc->bus < FDD_NUM)
        bus_owner[fdc->bus / 4] = fdc;
    else
        fdc->no_drives = fdd_no_drives_init();

    for (int i = 0; i < 4; i++) {
        fdd_drive_t *drv = fdc->no_drives ? &((fdd_drive_t *) fdc->no_drives)[i] : &drives[fdc->bus + i];

        fdc->fdd[i]    = drv;
        drv->ctrl      = &fdc_ctrl;
        drv->ctrl_priv = fdc;
    }

    fdc->flags = (uint64_t) info->local;
    fdc->nec_b = info == &fdc_xt_nec_b_device;

    if (fdc->flags & (FDC_FLAG_5550 | FDC_FLAG_TANDY2K))
        fdc->irq = 4;
    else
        /* Always use IRQ 6. */
        fdc->irq = 6;

    if (fdc->flags & (FDC_FLAG_PCJR | FDC_FLAG_PCJX))
        timer_add(&fdc->watchdog_timer, fdc_watchdog_poll, fdc, 0);
    else
        /* Always use DMA 2. */
        fdc->dma_ch = FDC_PRIMARY_DMA;

    fdc_log("FDC added: %04X (flags: %08X)\n", fdc->base_address, fdc->flags);

    fdc->fifo_p = (void *) fifo16_init();

    timer_add(&fdc->timer, fdc_callback, fdc, 0);
    if (fdc->flags & FDC_FLAG_TANDY2K)
        timer_add(&fdc->ready_poll_timer, fdc_tandy2k_ready_poll, fdc, 0);

    fdc_reset(fdc);

    fdcinited = 1;

    return fdc;
}

void
fdc_3f1_enable(fdc_t *fdc, int enable)
{
    fdc->enable_3f1 = !!enable;
}

/* Explicit variants leave existing generic XT configurations unchanged. */
static const device_t fdc_xt_nec_a_device = {
    .name          = "PC/XT FDC (NEC uPD765A)",
    .internal_name = "fdc_xt_nec765a",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_NEC | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_NO_TDR,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset
};

static const device_t fdc_xt_nec_b_device = {
    .name          = "PC/XT FDC (NEC uPD765B)",
    .internal_name = "fdc_xt_nec765b",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_NEC | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_NO_TDR,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset
};

const device_t fdc_xt_device = {
    .name          = "PC/XT FDC",
    .internal_name = "fdc_xt",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* Native PC-98 on-board uPD765.  The motherboard owns its native decoders;
 * this device never installs a generic 3F0h decoder. */
const device_t fdc_pc98_device = {
    .name          = "NEC PC-98 uPD765 FDC",
    .internal_name = "fdc_pc98",
    .flags         = DEVICE_CBUS | DEVICE_ONBOARD,
    .local         = FDC_FLAG_NEC | FDC_FLAG_PC98,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_xt_sec_device = {
    .name          = "PC/XT FDC (Secondary)",
    .internal_name = "fdc_xt_sec",
    .flags         = FDC_FLAG_SEC,
    .local         = 0,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_xt_ter_device = {
    .name          = "PC/XT FDC (Tertiary)",
    .internal_name = "fdc_xt_ter",
    .flags         = FDC_FLAG_TER,
    .local         = 0,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_xt_qua_device = {
    .name          = "PC/XT FDC (Quaternary)",
    .internal_name = "fdc_xt_qua",
    .flags         = FDC_FLAG_QUA,
    .local         = 0,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_xt_t1x00_device = {
    .name          = "PC/XT FDC (Toshiba)",
    .internal_name = "fdc_xt_t1x00",
    .flags         = 0,
    .local         = FDC_FLAG_TOSHIBA,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_xt_amstrad_device = {
    .name          = "PC/XT FDC (Amstrad)",
    .internal_name = "fdc_xt_amstrad",
    .flags         = 0,
    .local         = FDC_FLAG_DISKCHG_ACTLOW | FDC_FLAG_AMSTRAD,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_xt_tandy_device = {
    .name          = "PC/XT FDC (Tandy)",
    .internal_name = "fdc_xt_tandy",
    .flags         = 0,
    .local         = FDC_FLAG_AMSTRAD,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_xt_umc_um8398_device = {
    .name          = "PC/XT FDC (UMC UM8398)",
    .internal_name = "fdc_xt_umc_um8398",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_UMC,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_xt_5550_device = {
    .name          = "IBM 5550 FDC",
    .internal_name = "fdc_xt_5550",
    .flags         = 0,
    .local         = FDC_FLAG_5550,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_pcjr_device = {
    .name          = "PCjr FDC",
    .internal_name = "fdc_pcjr",
    .flags         = 0,
    .local         = FDC_FLAG_PCJR,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_pcjx_device = {
    .name          = "IBM PC JX FDC",
    .internal_name = "fdc_pcjx",
    .flags         = 0,
    .local         = FDC_FLAG_PCJX | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_NO_TDR,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_ibm5140_device = {
    .name          = "IBM PC Convertible FDC",
    .internal_name = "fdc_ibm5140",
    .flags         = 0,
    .local         = FDC_FLAG_IBM5140 | FDC_FLAG_NEC | FDC_FLAG_NO_TDR | FDC_FLAG_IRQ_ON_NOOP_SEEK,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_tandy2k_device = {
    .name          = "Tandy 2000 FDC",
    .internal_name = "fdc_tandy2k",
    .flags         = 0,
    .local         = FDC_FLAG_TANDY2K | FDC_FLAG_NEC,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_device = {
    .name          = "PC/AT FDC",
    .internal_name = "fdc_at",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* An FDC behind another device, which attaches with fdc_set_host(). */
const device_t fdc_hosted_device = {
    .name          = "Hosted FDC",
    .internal_name = "fdc_hosted",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_HOSTED,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* Same as the hosted controller, but with the 8272A's own answers: the AT
   flag makes SENSE DRIVE STATUS report a ready double-sided drive whether or
   not one is there, which boards with a real 8272A do not. */
const device_t fdc_hosted_nec_device = {
    .name          = "Hosted FDC (NEC)",
    .internal_name = "fdc_hosted_nec",
    .flags         = 0,
    .local         = FDC_FLAG_NEC | FDC_FLAG_HOSTED,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_compaq_device = {
    .name          = "PC/AT FDC (Compaq)",
    .internal_name = "fdc_at_compaq",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_COMPAQ,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_sec_device = {
    .name          = "PC/AT FDC (Secondary)",
    .internal_name = "fdc_at_sec",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_SEC,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_ter_device = {
    .name          = "PC/AT FDC (Tertiary)",
    .internal_name = "fdc_at_ter",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_TER,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_qua_device = {
    .name          = "PC/AT FDC (Quaternary)",
    .internal_name = "fdc_at_qua",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_QUA,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_actlow_device = {
    .name          = "PC/AT FDC (Active low)",
    .internal_name = "fdc_at_actlow",
    .flags         = 0,
    .local         = FDC_FLAG_DISKCHG_ACTLOW | FDC_FLAG_AT,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_smc_661_device = {
    .name          = "PC/AT FDC (SM(s)C FDC37C66x)",
    .internal_name = "fdc_at_smc_661",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_SUPERIO | FDC_FLAG_SMC661,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_smc_device = {
    .name          = "PC/AT FDC (SM(s)C FDC37Cxxx)",
    .internal_name = "fdc_at_smc",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_SUPERIO,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_ali_device = {
    .name          = "PC/AT FDC (ALi M512x/M1543C)",
    .internal_name = "fdc_at_ali",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_SUPERIO | FDC_FLAG_ALI,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_winbond_device = {
    .name          = "PC/AT FDC (Winbond W83x77F)",
    .internal_name = "fdc_at_winbond",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_SUPERIO | FDC_FLAG_START_RWC_1 | FDC_FLAG_MORE_TRACKS,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_device = {
    .name          = "PC/AT FDC (NSC PC8730x)",
    .internal_name = "fdc_at_nsc",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_MORE_TRACKS | FDC_FLAG_NSC,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_ignore_densel_device = {
    .name          = "PC/AT FDC (NSC PC8730x, ignore DENSEL force)",
    .internal_name = "fdc_at_nsc_ignore_densel",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_MORE_TRACKS | FDC_FLAG_IGNORE_DENSEL_FORCE | FDC_FLAG_NSC,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_pc87310_device = {
    .name          = "PC/AT FDC (NSC PC8731x)",
    .internal_name = "fdc_at_nsc_pc87310",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_MORE_TRACKS | FDC_FLAG_NSC | FDC_FLAG_NO_TDR,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_dp8473_device = {
    .name          = "PC/AT FDC (NSC DP8473)",
    .internal_name = "fdc_at_nsc_dp8473",
    .flags         = DEVICE_ISA,
    .local         = FDC_FLAG_AT | FDC_FLAG_NEC | FDC_FLAG_NO_DSR_RESET,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_dp8473_sec_device = {
    .name          = "PC/AT Floppy Drive Controller (NSC DP8473) (Secondary)",
    .internal_name = "fdc_at_nsc_dp8473_sec",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_NEC | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_SEC,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_dp8473_ter_device = {
    .name          = "PC/AT Floppy Drive Controller (NSC DP8473) (Tertiary)",
    .internal_name = "fdc_at_nsc_dp8473_ter",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_NEC | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_TER,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_dp8473_qua_device = {
    .name          = "PC/AT Floppy Drive Controller (NSC DP8473) (Quaternary)",
    .internal_name = "fdc_at_nsc_dp8473_qua",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_NEC | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_QUA,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_dp8477_device = {
    .name          = "PC/AT Floppy Drive Controller (NSC DP8477)",
    .internal_name = "fdc_at_nsc_dp8477",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_SUPERIO | FDC_FLAG_NO_DSR_RESET,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_dp8477_sec_device = {
    .name          = "PC/AT Floppy Drive Controller (NSC DP8477) (Secondary)",
    .internal_name = "fdc_at_nsc_dp8477_sec",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_SUPERIO | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_SEC,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_dp8477_ter_device = {
    .name          = "PC/AT Floppy Drive Controller (NSC DP8477) (Tertiary)",
    .internal_name = "fdc_at_nsc_dp8477_ter",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_SUPERIO | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_TER,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_at_nsc_dp8477_qua_device = {
    .name          = "PC/AT Floppy Drive Controller (NSC DP8477) (Quaternary)",
    .internal_name = "fdc_at_nsc_dp8477_qua",
    .flags         = 0,
    .local         = FDC_FLAG_AT | FDC_FLAG_SUPERIO | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_QUA,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_ps2_device = {
    .name          = "PS/2 Model 25/30 FDC",
    .internal_name = "fdc_ps2",
    .flags         = 0,
    .local         = FDC_FLAG_FINTR | FDC_FLAG_DENSEL_INVERT | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_DISKCHG_ACTLOW |
                     FDC_FLAG_AT | FDC_FLAG_PS2,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fdc_ps2_mca_device = {
    .name          = "PS/2 MCA FDC",
    .internal_name = "fdc_ps2_mca",
    .flags         = 0,
    .local         = FDC_FLAG_FINTR | FDC_FLAG_DENSEL_INVERT | FDC_FLAG_NO_DSR_RESET | FDC_FLAG_AT |
                     FDC_FLAG_PS2_MCA,
    .init          = fdc_init,
    .close         = fdc_close,
    .reset         = fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
