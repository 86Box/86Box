/* NEC PC-98 floppy interface, density selection and interrupt routing. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/dma.h>
#include <86box/fdc.h>
#include <86box/fdc_ext.h>
#include <86box/fdd.h>
#include <86box/io.h>
#include <86box/m_pc98.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/pc98_log.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>

#define PC98_FDC_IRQ   11 /* slave 8259 IR3 */
#define PC98_FDC_DMA   2

/* Both control ports drive the same active-high uPD765 reset line. */
#define PC98_FDC_RST 0x80u

/* 1MB (2HD) interface control register, written at 94h.  Only two bits exist:
 * everything else reads back from the separate switch register. */
#define PC98_FDC_1MB_RDY 0x40u /* force READY */

/* 640KB (2DD) interface control register, written at CCh. */
#define PC98_FDC_640_FRY  0x40u /* force READY, latched only while AIE is set */
#define PC98_FDC_640_AIE  0x20u /* attention interrupt enable: FRY write enable */
#define PC98_FDC_640_DMAE 0x10u /* 0: DMA inhibited */
#define PC98_FDC_640_MTON 0x08u /* motor control */
#define PC98_FDC_640_TMSK 0x04u /* motor timer interrupt mask */
#define PC98_FDC_640_TTRG 0x01u /* start the motor timer */

/* Switch register read back at 94h / CCh. */
#define PC98_FDC_SW_FIXED 0x40u /* D6 reads as 1 on both interfaces */
#define PC98_FDC_SW_640   0x20u /* D5 reads as 1 on the 640KB interface */
#define PC98_FDC_SW_RDY   0x10u /* 640KB interface only: drive ready */
#define PC98_FDC_SW_TYP1  0x08u /* FDD #3,#4 type: 1 = 1MB/640KB dual */
#define PC98_FDC_SW_TYP0  0x04u /* FDD #1,#2 type: 1 = 1MB/640KB dual */

/* Mode register at BEh, both directions. */
#define PC98_FDC_MODE_SW32 0x08u /* read only: DIP SW3-2 */
#define PC98_FDC_MODE_SW31 0x04u /* read only: DIP SW3-1 */
#define PC98_FDC_MODE_FDE  0x02u /* drive switch:    0 = 640KB, 1 = 1MB */
#define PC98_FDC_MODE_PE   0x01u /* I/O port switch: 0 = 640KB, 1 = 1MB */

/* Depth of the buffered sense-interrupt queue: one entry per drive is what the
 * hardware can have outstanding, plus headroom for the post-reset reports. */
#define PC98_FDC_SIS_QUEUE 8

struct pc98_fdc_t {
    fdc_t       *fdc;
    pc98_model_t model;
    uint8_t      connected;       /* motherboard configurator 21h bit 0 */
    uint8_t      dsw3;            /* SW3-1 and SW3-2 only */
    uint8_t      startup_density; /* VX: what SW3-2 is set to */

    uint8_t fdc_ctrl_1mb;
    uint8_t fdc_ctrl_640;
    uint8_t fry_640; /* 640KB interface FRY latch */
    uint8_t fdc_mode;
    uint8_t motor_1mb;
    uint8_t motor_640;
    uint8_t motor_on;
    /* The generic 86Box uPD765 has one mutable IRQ/DMA route, while a PC-98
     * exposes that one controller through two identities.  Media commands are
     * asynchronous, so once one identity starts such a command its physical
     * route must stay pinned until the result phase is drained.  Otherwise a
     * later BEh/control/probe access through the other identity can move an
     * in-flight CAh transfer from DMA3/IRQ10 to DMA2/IRQ11 (or vice versa). */
    uint8_t  fdc_route_lock;
    uint8_t  fdc_route_lock_bank; /* 0=640KB/CAh, 1=1MB/92h */
    uint8_t  dmae_640;
#if PC98_LOG_ENABLED
    unsigned fdc_logged;
    unsigned dma_logged;
    int      firmware_memsize_logged;
    uint8_t  fdc_xfer_ch;
    uint8_t  fdc_xfer_pending;
    uint32_t fdc_xfer_addr;
#endif
    /* The VM/VX exposes one physical uPD765 through two I/O identities, but
     * the two identities terminate on different PIC inputs.  SEEK/RECALIBRATE
     * completions therefore have to remember which bank issued them; a single
     * shared queue/timer lets a later CAh command steal a 92h completion.
     *
     * Index 0 = 640KB (C8h/CAh/CCh, IRQ10)
     * Index 1 = 1MB   (90h/92h/94h, IRQ11) */
    uint8_t sis_q[2][PC98_FDC_SIS_QUEUE][2];
    uint8_t sis_q_n[2];
    uint8_t sis_res[2][2];
    uint8_t sis_res_n[2];
    uint8_t sis_res_i[2];

    pc_timer_t seek_irq_timer[2];

    uint8_t    ready_seen; /* READY per unit at the last poll */
    pc_timer_t ready_poll_timer;

    /* SEEK and RECALIBRATE are completed by the PC-98 board wrapper rather
     * than by the generic 86Box FDC.  The generic core has only one pending
     * seek interrupt slot; real uPD765 hardware can have one seek outstanding
     * per drive.  Keeping the commands out of that single slot also prevents
     * an asynchronous 92h seek completion from being delivered later on IRQ10
     * after firmware has switched to the CAh identity. */
    uint8_t    wrapper_seek_cmd;
    uint8_t    wrapper_seek_need;
    uint8_t    fdc_in_params;
    uint8_t    fdc_cmd;
    uint8_t    trace_cmd[10];
    uint8_t    trace_cmd_n;
#if PC98_LOG_ENABLED
    uint8_t    trace_res[8];
    uint8_t    trace_res_n;
#endif
    uint8_t    fdc_3mode_dev_sel;
    uint8_t    fdc_3mode_144[2];
};

extern void fdc_update_rates(fdc_t *fdc);

static void
pc98_fdc_density_for_drive(pc98_fdc_t *d, int is_2hd, unsigned drive)
{
    int densel_polarity = 1;

    if (!d || !d->fdc)
        return;

    /* The VX BIOS does not have to touch the later 04BEh 3-mode selector in
     * order to use an ordinary PC-98 1 MB/1.23 MB disk.  V11 derived DENSEL
     * only from fdc_3mode_dev_sel; that latch resets to "external/no drive",
     * so a configured 3.5-inch PC-98 drive inherited the 5.25-inch polarity.
     * At 500 kbit/s that leaves a 35_2hd_nec mechanism at 300 rpm instead of
     * the required 360 rpm.  READ ID then times out with ST1.MA and the result
     * CHRN bytes are the misleading 00/00/00/00 seen in the BIOS trace.
     *
     * Drive type and transfer mode are independent on PC-98.  Select DENSEL
     * from the physical drive actually addressed by the uPD765.  04BEh's
     * per-drive latch is still honoured when 1.44 MB access is explicitly
     * requested, but normal 1 MB access works even if firmware never probes
     * the 3-mode extension port. */
    /* On the VX the external pair always uses the 1 MB interface settings.
     * A 3.5-inch NEC drive needs the 360 rpm DENSEL polarity independently
     * of the internal FDE and 04BEh three-mode selection. */
    const int vx_external = d->model == PC98_MODEL_VX && drive >= 2u && drive < 4u;
    if (vx_external)
        is_2hd = 1;

    if (drive < 4u && fdd_get_flags(d->fdc->fdd[drive])) {
        void *drive_state = d->fdc->fdd[drive];
        if (fdd_is_525(drive_state)) {
            /* Select the drive's logical HD input after its wiring inversion. */
            if (d->model == PC98_MODEL_VX)
                densel_polarity = !fdd_type_invert_densel(fdd_get_type(drive_state));
        } else if (vx_external) {
            densel_polarity = 0;
        } else if (drive < 2u) {
            densel_polarity = !!d->fdc_3mode_144[drive];
        }
    }

    d->fdc->rate     = is_2hd ? 0 : 2; /* 500 kbit/s : 250 kbit/s */
    d->fdc->bit_rate = is_2hd ? 500 : 250;
    fdc_update_densel_polarity(d->fdc, densel_polarity);
}

static void
pc98_fdc_density(pc98_fdc_t *d, int is_2hd)
{
    unsigned drive;

    if (!d || !d->fdc)
        return;

    /* 04BEh explicitly selects an internal drive while programming 1.44 MB
     * mode.  Otherwise use the drive currently selected by the shared 765,
     * which is what old VX firmware does for normal 1 MB operation. */
    drive = (d->fdc_3mode_dev_sel < 2u && fdd_get_flags(d->fdc->fdd[d->fdc_3mode_dev_sel]))
        ? d->fdc_3mode_dev_sel
        : (unsigned) (d->fdc->drive & 3u);
    pc98_fdc_density_for_drive(d, is_2hd, drive);
}

static int
pc98_fdc_cmd_has_drivesel(uint8_t cmd)
{
    switch (cmd & 0x1fu) {
        case 0x02u: /* READ TRACK */
        case 0x04u: /* SENSE DRIVE STATUS */
        case 0x05u: /* WRITE DATA */
        case 0x06u: /* READ DATA */
        case 0x07u: /* RECALIBRATE */
        case 0x09u: /* WRITE DELETED DATA */
        case 0x0au: /* READ ID */
        case 0x0cu: /* READ DELETED DATA */
        case 0x0du: /* FORMAT TRACK */
        case 0x0fu: /* SEEK */
        case 0x11u: /* SCAN EQUAL */
        case 0x19u: /* SCAN LOW OR EQUAL */
        case 0x1du: /* SCAN HIGH OR EQUAL */
            return 1;
        default:
            return 0;
    }
}

/* NEC PC-9800 Hardware Technical Databook §8.3. In fixed mode, SW3-2
 * selects the address range. In automatic mode, BEh PORT EXC selects it. */
static unsigned
pc98_fdc_selected_bank(const pc98_fdc_t *d)
{
    const unsigned dip = (d->dsw3 & 3u) << 2;

    if (dip & PC98_FDC_MODE_SW31)
        return !!(dip & PC98_FDC_MODE_SW32);

    return !!(d->fdc_mode & PC98_FDC_MODE_PE);
}

static int
pc98_fdc_prefers_1mb(const fdc_t *fdc)
{
    int has_drive = 0;

    for (unsigned unit = 0; unit < 2; unit++) {
        if (fdd_is_hd(fdc->fdd[unit]))
            return 1;
        has_drive |= !!fdd_get_type(fdc->fdd[unit]);
    }

    return !has_drive;
}

/* PC-9801VM/VX normal-mode floppy routing, from NEC/ASCII PC-9800
 * hardware documentation: the 1 MB interface uses slave IR3 (IRQ 11 in
 * 86Box's flattened numbering) and DMA channel 2; the 640 KB interface uses
 * slave IR2 (IRQ 10) and DMA channel 3.  High-resolution machines use a
 * different routing and are not emulated by this VX motherboard.
 *
 * There is one shared uPD765, but there are two documented DMA request
 * routes.  Route strictly from the active normal-mode I/O identity.  Do not
 * infer the channel from whichever 8237 channel happens to contain a nonzero
 * address: the IPL legitimately programs/probes both interfaces during POST. */
static unsigned
pc98_fdc_core_bank(const pc98_fdc_t *d)
{
    return d->fdc_route_lock ? d->fdc_route_lock_bank : pc98_fdc_selected_bank(d);
}

static void
pc98_fdc_apply_core_route(pc98_fdc_t *d)
{
    const unsigned bank = pc98_fdc_core_bank(d);

    if (!d->fdc)
        return;
    fdc_set_irq(d->fdc, bank ? 11 : 10);
    fdc_set_dma_ch(d->fdc, bank ? 2 : 3);
}

/* Switch register read back at 94h (1MB) or CCh (640KB). TYP0/TYP1 describe
 * drive types, not presence. The VX's internal pair is 1MB/640KB dual-mode
 * and its external pair is fixed at 1MB. NEC documents reading CCh READY
 * after selecting the unit with SENSE DRIVE STATUS (Hardware Technical
 * Databook, §§8.2–8.3). */
static uint8_t
pc98_fdc_switch_value(pc98_fdc_t *d, int port_640)
{
    uint8_t v = PC98_FDC_SW_FIXED | PC98_FDC_SW_TYP0;

    if (port_640) {
        v |= PC98_FDC_SW_640;
        if (d->fdc) {
            const int drive = real_drive(d->fdc, d->fdc->drive);
            if (drive < (d->model == PC98_MODEL_VX ? 4 : 2) && fdd_is_ready(d->fdc->fdd[drive]))
                v |= PC98_FDC_SW_RDY;
        }
    }
    return v;
}

static void pc98_fdc_forget_results(pc98_fdc_t *d);

/* Motor state.
 *
 * The 1MB control register has no motor bit - the drive spins under uPD765
 * control - while the 640KB register drives it explicitly through MTON.  One
 * pair of physical drives is shared between the two banks here, so the motor
 * follows whichever bank is asking for it; otherwise a CCh write with MTON
 * clear would stop a drive the 1MB path is in the middle of using.
 *
 * Nothing enables the motor during machine initialisation.  86Box rebuilds the
 * per-drive media poll timers in fdd_reset(), which runs *after* machine_init()
 * and clears the timer objects, so a motor asserted during init would be left
 * marked on with no poll scheduled - and a READ DATA would then wait forever
 * for media polling that never happens.  The motor is therefore raised lazily,
 * from the first control-register write or command the firmware issues, both
 * of which happen long after fdd_reset(). */
/* DMA enable belongs to the interface, not to the chip.
 *
 * The 640KB control register at CCh has a DMAE bit; the 1MB register at 94h
 * has no such bit, because that interface always transfers through the 8237.
 * Both registers drive one shared uPD765 here, so applying CCh's DMAE to the
 * core unconditionally lets a 640KB-side write disable DMA for a transfer that
 * is about to run on the 1MB side.  The firmware does exactly that - it leaves
 * DMAE clear in CCh while the booted code reads through 92h - and every read
 * then came back with ST1 bit 4 set, overrun, having moved no bytes at all.
 *
 * The gate therefore follows the physical route which owns the active command.
 * When no asynchronous command is in flight this is just the currently
 * selected identity. */
static void
pc98_fdc_apply_dma_gate(pc98_fdc_t *d)
{
    if (d->fdc) {
        const unsigned bank = pc98_fdc_core_bank(d);
        /* The interface gate permits DMA; it cannot undo ND=1 programmed
         * by the uPD765 SPECIFY command. */
        d->fdc->dma = (bank || d->dmae_640) && !(d->fdc->specify[1] & 1u);
    }
}

static void
pc98_fdc_lock_route(pc98_fdc_t *d, unsigned bank)
{
    d->fdc_route_lock      = 1u;
    d->fdc_route_lock_bank = (uint8_t) !!bank;
    pc98_fdc_apply_core_route(d);
    pc98_fdc_apply_dma_gate(d);

#if PC98_LOG_ENABLED
    if (d->fdc_logged < 200u)
        pc98_log("[PC98] FDC route lock: %s -> IRQ%d/DMA%d\n",
              bank ? "1MB/92h" : "640KB/CAh",
              bank ? 11 : 10, bank ? 2 : 3);
#endif
}

static void
pc98_fdc_unlock_route(pc98_fdc_t *d)
{
    if (!d->fdc_route_lock)
        return;

    d->fdc_route_lock = 0u;
    pc98_fdc_apply_core_route(d);
    pc98_fdc_apply_dma_gate(d);

#if PC98_LOG_ENABLED
    const unsigned bank = pc98_fdc_core_bank(d);
    if (d->fdc_logged < 200u)
        pc98_log("[PC98] FDC route unlock: selected=%s -> IRQ%d/DMA%d\n",
              bank ? "1MB/92h" : "640KB/CAh", bank ? 11 : 10, bank ? 2 : 3);
#endif
}

static void
pc98_fdc_motor_update(pc98_fdc_t *d)
{
    const int on = d->motor_1mb || d->motor_640;

    /* fdd_reset() rebuilds the drive timers independently of this latch.
     * Reconcile the physical drives even if the requested level is unchanged;
     * fdd_set_motor_enable() itself only schedules on an actual transition. */
    d->motor_on = (uint8_t) on;
    for (unsigned drive = 0; drive < 2u; drive++)
        fdd_set_motor_enable(d->fdc->fdd[drive],
                             on && fdd_get_flags(d->fdc->fdd[drive]));

    /* The VX external pair has no 640KB MTON control. Reconcile its motors
     * here too, after fdd_reset() has installed the drive timers. */
    if (d->model == PC98_MODEL_VX)
        for (unsigned drive = 2; drive < 4u; drive++)
            fdd_set_motor_enable(d->fdc->fdd[drive], !!fdd_get_flags(d->fdc->fdd[drive]));
}

/* Both interfaces reset the uPD765 through bit 7 of their control register,
 * asserted HIGH.  The controller leaves reset on the falling edge and raises
 * its post-reset interrupt there, which is what the disk BIOS waits for, so
 * the transition has to be driven through the core's own DOR path (bit 2,
 * /RESET, asserted low) rather than by poking fdc->dor.
 *
 * The 1MB control register has no motor bit at all - the drive spins under
 * uPD765 control - so its motors are simply held enabled.  The 640KB register
 * drives the motor explicitly through MTON and can inhibit DMA through DMAE. */
static void
pc98_fdc_apply_ctrl(pc98_fdc_t *d, uint8_t val,
                    int port_640)
{
    const int in_reset = !!(val & PC98_FDC_RST);
    /* Both address identities drive one physical RESET input. Firmware may
     * assert it through one address, exchange the interface, then release it
     * through the other. Per-port write history is not the old pin level. */
    const int was_in_reset = !(d->fdc->dor & 0x04u);

    if (port_640) {
        d->motor_640 = !!(val & PC98_FDC_640_MTON);
        /* DMAE is a level-controlled permission bit, not part of the reset
         * edge: the firmware enables and disables DMA with plain CCh writes
         * between commands. */
        d->dmae_640 = !!(val & PC98_FDC_640_DMAE);
    } else {
        d->motor_1mb = 1; /* no motor bit: the drive spins under 765 control */
    }

    pc98_fdc_motor_update(d);

    uint8_t dor = 0x08u; /* DMA and interrupt requests enabled */
    if (d->motor_on)
        dor |= 0x30u;
    if (d->model == PC98_MODEL_VX)
        dor |= 0xc0u; /* The generic reset path also updates the external motor pins. */

    /* Cancel the physical command on its OLD IRQ/DMA route before dropping
     * the route pin.  Retargeting first leaves the old channel's DRQ asserted. */
    if (!was_in_reset && in_reset) {
        fdc_write(2, dor, d->fdc);
        pc98_fdc_forget_results(d);
        picintc((1u << 10) | (1u << 11));
    }

    /* Apply the selected route before touching /RESET: releasing it can schedule the
     * post-reset interrupt straight away, so routing afterwards is too late. */
    pc98_fdc_apply_core_route(d);
    pc98_fdc_apply_dma_gate(d);

    if (was_in_reset == in_reset)
        return;

    if (!in_reset) {
        /* Route is now established before the post-reset IRQ is scheduled. */
        fdc_write(2, dor | 0x04u, d->fdc);
        /* The core has already reported these READY lines at reset release. */
        d->ready_seen         = d->fdc->reset_sis_mask;
        d->fdc->ready_dropped = 0;
        pc98_fdc_density(d, !!(d->fdc_mode & PC98_FDC_MODE_FDE));
        pc98_fdc_apply_dma_gate(d);
    }
}

/* Concurrent seeks and the dual PC-98 FDC identities.
 *
 * A real uPD765 can have a seek/recalibrate outstanding for more than one
 * drive. Firmware can issue several commands before draining completions.
 *
 * The generic 86Box FDC has one pending seek status (`fintr` + ST0), and this
 * motherboard also used to have one *shared* delayed IRQ timer.  A following
 * CAh/640KB recalibrate therefore replaced the pending 92h/1MB timer and, when
 * it fired, used the now-current bank to raise IRQ10 instead of IRQ11.
 *
 * SEEK/RECALIBRATE are consequently owned by this board wrapper.  We apply the
 * mechanical position change synchronously and queue the two-byte SIS result
 * against the identity that issued the command.  Other uPD765 commands still
 * go through the generic core unchanged.
 */
static int
pc98_fdc_cmd_owns_interrupt(uint8_t cmd)
{
    switch (cmd) {
        case 0x02u: /* READ TRACK       */
        case 0x05u: /* WRITE DATA       */
        case 0x06u: /* READ DATA        */
        case 0x09u: /* WRITE DELETED    */
        case 0x0au: /* READ ID          */
        case 0x0cu: /* READ DELETED     */
        case 0x0du: /* FORMAT TRACK     */
        case 0x11u: /* SCAN EQUAL       */
        case 0x19u: /* SCAN LOW OR EQ   */
        case 0x1du: /* SCAN HIGH OR EQ  */
            return 1;
        default:
            return 0;
    }
}

static void
pc98_fdc_queue_sis(pc98_fdc_t *d, unsigned bank,
                   uint8_t st0, uint8_t pcn)
{
    if (bank > 1u)
        return;

    if (d->sis_q_n[bank] < PC98_FDC_SIS_QUEUE) {
        const unsigned n     = d->sis_q_n[bank]++;
        d->sis_q[bank][n][0] = st0;
        d->sis_q[bank][n][1] = pcn;
    }

    /* One level interrupt is sufficient: the NEC ROM handler drains SENSE
     * INTERRUPT STATUS until no completion remains.  Each identity gets an
     * independent timer so CAh activity cannot cancel/retarget a 92h IRQ. */
    timer_set_delay_u64(&d->seek_irq_timer[bank], 500ULL * TIMER_USEC);
}

static int
pc98_fdc_serve_sis(pc98_fdc_t *d, unsigned bank)
{
    if (bank > 1u || !d->sis_q_n[bank])
        return 0;

    d->sis_res[bank][0] = d->sis_q[bank][0][0];
    d->sis_res[bank][1] = d->sis_q[bank][0][1];
    memmove(d->sis_q[bank], d->sis_q[bank] + 1,
            (size_t) (d->sis_q_n[bank] - 1u) * sizeof(d->sis_q[bank][0]));
    d->sis_q_n[bank]--;
    d->sis_res_n[bank] = 2;
    d->sis_res_i[bank] = 0;

    /* Some firmware drains every completion in one ISR; other code senses
     * only one per interrupt.  Keep level-triggered progress for both. */
    if (d->sis_q_n[bank])
        timer_set_delay_u64(&d->seek_irq_timer[bank], 500ULL * TIMER_USEC);
    return 1;
}

/* MSR D3-D0 (DnB): a drive is busy in seek mode from the start of its SEEK or
 * RECALIBRATE until SENSE INTERRUPT STATUS has taken the seek end.  Here the
 * seek completes at once, so that is the time its result sits in a queue.  It
 * is one 765 behind both identities, so both queues count.  NEC's Windows 95
 * floppy driver (HSFLOP.PDR) reads the MSR in its interrupt handler and takes
 * a seek end as its own only with one of these bits set; otherwise it files
 * the status as a ready change and waits for the seek until its timeout,
 * forever retrying the recalibrate before its first READ ID.
 *
 * Only seek ends (ST0 SE set) count. A READY change (ST0 C0h + unit, queued by
 * pc98_fdc_ready_poll) leaves DnB clear, and HSFLOP relies on that: with DnB
 * set it takes the interrupt for a seek end, finds SE clear and drops it, so a
 * disk swap never reached its media-change flag and Windows 95 went on using
 * the previous disk's cached sectors. */
static uint8_t
pc98_fdc_seek_busy(const pc98_fdc_t *d)
{
    uint8_t busy = 0u;

    for (unsigned bank = 0; bank < 2u; bank++) {
        for (unsigned n = 0; n < d->sis_q_n[bank]; n++) {
            if (d->sis_q[bank][n][0] & 0x20u)
                busy |= (uint8_t) (1u << (d->sis_q[bank][n][0] & 3u));
        }
    }
    return busy;
}

static int
pc98_fdc_busy(const pc98_fdc_t *d)
{
    return d->fdc_in_params || d->wrapper_seek_need || d->fdc_route_lock || (d->fdc->stat & 0x10u);
}

static void
pc98_fdc_sis_irq(pc98_fdc_t *d, unsigned bank)
{
    /* A transfer may have discarded the queued completions. */
    if (!d || !d->sis_q_n[bank])
        return;

    /* A command may have started since the READY poll. If we interrupt
     * SENSE DRIVE STATUS, the PC-98 BIOS IRQ handler reads ST3 before the
     * caller can and misses the media change. Keep the attention queued. */
    if ((d->sis_q[bank][0][0] & 0xc0u) == 0xc0u && pc98_fdc_busy(d)) {
        timer_set_delay_u64(&d->seek_irq_timer[bank], 500ULL * TIMER_USEC);
        return;
    }

    picint(1u << (bank ? 11 : 10));
}

static void
pc98_seek_irq_640_tick(void *priv)
{
    pc98_fdc_sis_irq((pc98_fdc_t *) priv, 0);
}

static void
pc98_seek_irq_1mb_tick(void *priv)
{
    pc98_fdc_sis_irq((pc98_fdc_t *) priv, 1);
}

/* The uPD765 interrupts with ST0 IC=11 when a drive's READY changes (data
 * sheet, Table 5). PC-98 has no disk change line, so this is how the disk
 * BIOS sees a swap. FRY forces RDY, hiding changes. On the 640KB interface
 * FRY is a latch that CCh loads only when AIE is also set (Technical Data
 * Book, Hardware, pp. 208 and 218). */
static uint8_t
pc98_fdc_ready_lines(const pc98_fdc_t *d)
{
    uint8_t ready = 0u;

    for (unsigned unit = 0; unit < 4u; unit++) {
        if (fdd_is_ready(d->fdc->fdd[unit]))
            ready |= (uint8_t) (1u << unit);
    }
    return ready;
}

static void
pc98_fdc_ready_poll(void *priv)
{
    pc98_fdc_t *d = (pc98_fdc_t *) priv;

    timer_advance_u64(&d->ready_poll_timer, 1000ULL * TIMER_USEC);

    if (!d->fdc)
        return;

    const uint8_t ready = pc98_fdc_ready_lines(d);

    const unsigned bank    = pc98_fdc_selected_bank(d);
    const int      enabled = bank ? !(d->fdc_ctrl_1mb & PC98_FDC_1MB_RDY) : !d->fry_640;

    if (!(d->fdc->dor & 0x04u) || !enabled) {
        d->ready_seen         = ready;
        d->fdc->ready_dropped = 0u;
        return;
    }

    /* Changes during a command are reported once the controller is idle. */
    if (pc98_fdc_busy(d))
        return;

    /* A host swap ejects and inserts while paused, so READY may look
     * unchanged; the removal hook records the drop as a fall the poll did
     * not see. ST0 NR carries the new READY level, so software can tell a
     * removal from an insertion. */
    const uint8_t fell = d->fdc->ready_dropped & d->ready_seen;
    const uint8_t seen = d->ready_seen & ~fell;
    for (unsigned unit = 0; unit < 4u; unit++) {
        const uint8_t bit = (uint8_t) (1u << unit);
        const uint8_t pcn = (uint8_t) d->fdc->pcn[unit];

        if (fell & bit)
            pc98_fdc_queue_sis(d, bank, (uint8_t) (0xc8u | unit), pcn);
        if ((ready ^ seen) & bit)
            pc98_fdc_queue_sis(d, bank, (uint8_t) (0xc0u | unit | ((ready & bit) ? 0u : 0x08u)), pcn);
    }
    d->ready_seen         = ready;
    d->fdc->ready_dropped = 0u;
}

static void
pc98_fdc_complete_seek(pc98_fdc_t *d, unsigned bank)
{
    const uint8_t  cmd     = d->wrapper_seek_cmd;
    const uint8_t  drvsel  = d->trace_cmd[1];
    const unsigned drive   = drvsel & 3u;
    const uint8_t  head    = (drvsel >> 2) & 1u;
    const uint8_t  old_pcn = d->fdc->pcn[drive];
    const uint8_t  pcn     = (cmd == 0x07u) ? 0u : d->trace_cmd[2];
    /* RESET clears PCN but cannot move a mechanism's head. RECALIBRATE
     * steps to physical TRACK0, whereas SEEK uses the controller's PCN. */
    const int delta = (cmd == 0x07u) ? -fdd_current_track(d->fdc->fdd[drive]) : (int) pcn - (int) old_pcn;
    uint8_t   st0;

    /* Match the generic 86Box uPD765's failure semantics for a drive which
     * is not physically configured.  The old wrapper always returned SEEK
     * END / normal termination (20h|drive), so the NEC BIOS kept treating
     * nonexistent drives as candidates and then retried READ ID on them.
     * A real absent mechanism cannot step and reports equipment-check style
     * failure; 86Box's own recalibrate path uses 70h|drive for this case.
     * An installed but merely empty drive is different: it can recalibrate
     * normally because TRACK0 does not require a diskette. */
    /* ST0 after SEEK/RECALIBRATE carries no head address, even when the
     * command named head 1.  NEC's Windows 98 floppy driver (HSFLOP.PDR)
     * tests (ST0 & 3Ch) == 20h after its probe seek to cylinder 40 on head 1
     * and drops 1.25 MB media as unreadable otherwise. */
    if (!fdd_get_flags(d->fdc->fdd[drive])) {
        st0 = (uint8_t) (0x70u | drive);
    } else {
        st0 = (uint8_t) (0x20u | drive);
        fdd_forced_seek(d->fdc->fdd[drive], delta);
    }

    d->fdc->rw_drive   = (uint8_t) drive;
    d->fdc->head       = head;
    d->fdc->pcn[drive] = pcn;

    pc98_fdc_queue_sis(d, bank, st0, pcn);

    pc98_log("[PC98] %s completion queued on %s bank: "
          "ST0=%02X PCN=%u -> IRQ%d\n",
          (cmd == 0x07u) ? "RECALIBRATE" : "SEEK",
          bank ? "1MB/92h" : "640KB/CAh",
          st0, pcn, bank ? 11 : 10);
}

static void
pc98_fdc_forget_results(pc98_fdc_t *d)
{
    timer_disable(&d->seek_irq_timer[0]);
    timer_disable(&d->seek_irq_timer[1]);
    memset(d->sis_q, 0, sizeof(d->sis_q));
    memset(d->sis_q_n, 0, sizeof(d->sis_q_n));
    memset(d->sis_res, 0, sizeof(d->sis_res));
    memset(d->sis_res_n, 0, sizeof(d->sis_res_n));
    memset(d->sis_res_i, 0, sizeof(d->sis_res_i));
    d->wrapper_seek_cmd    = 0;
    d->wrapper_seek_need   = 0;
    d->fdc_in_params       = 0;
    d->fdc_cmd             = 0;
    d->fdc_route_lock      = 0;
    d->fdc_route_lock_bank = 0;
#if PC98_LOG_ENABLED
    d->fdc_xfer_ch         = 0;
    d->fdc_xfer_pending    = 0;
    d->fdc_xfer_addr       = 0;
    d->trace_res_n         = 0;
#endif
    d->trace_cmd_n         = 0;
}

/* Boot diagnostics.  The disk BIOS issues a command by polling the main status
 * register at 90h for CB=0 then RQM=1/DIO=0, writing the bytes to 92h, waiting
 * for its interrupt handler to set a flag in the BIOS work area, and reading
 * the result bytes back from 92h.  Tracing only the data register and the
 * control ports - never the status polls, which spin - shows exactly how far
 * that sequence gets: no command at all, a command with no result phase (the
 * interrupt never arrived), or a full exchange (in which case the problem is
 * DMA or the disk image, not the controller). */

/* Decoded command/result tracing.
 *
 * Byte-at-a-time tracing is unreadable: a uPD765 command is a command byte
 * plus up to eight parameters and up to seven result bytes, all through the
 * same port, and mistaking a parameter for a command byte - or reading ST0
 * bit 2, the head address, as a fault - sends you chasing the wrong thing.
 * Collect a whole phase and print it decoded. */
#if PC98_LOG_ENABLED
static const char *
pc98_fdc_cmd_name(uint8_t cmd)
{
    switch (cmd & 0x1fu) {
        case 0x02:
            return "READ TRACK";
        case 0x03:
            return "SPECIFY";
        case 0x04:
            return "SENSE DRIVE";
        case 0x05:
            return "WRITE DATA";
        case 0x06:
            return "READ DATA";
        case 0x07:
            return "RECALIBRATE";
        case 0x08:
            return "SENSE INT";
        case 0x09:
            return "WRITE DELETED";
        case 0x0a:
            return "READ ID";
        case 0x0c:
            return "READ DELETED";
        case 0x0d:
            return "FORMAT TRACK";
        case 0x0f:
            return "SEEK";
        default:
            return "?";
    }
}

static void
pc98_fdc_log_cmd(pc98_fdc_t *d, uint16_t port)
{
    const uint8_t  cmd = d->trace_cmd[0];
    const unsigned n   = d->trace_cmd_n;

    if (d->fdc_logged >= 600u)
        return;
    d->fdc_logged++;

    if ((cmd & 0x1fu) == 0x06u || (cmd & 0x1fu) == 0x05u || (cmd & 0x1fu) == 0x09u || (cmd & 0x1fu) == 0x0cu) {
        if (n >= 9u) {
            pc98_log("[PC98] %03X %-13s drive %u head %u  C=%u H=%u R=%u "
                  "N=%u (%u bytes) EOT=%u%s\n",
                  port, pc98_fdc_cmd_name(cmd),
                  d->trace_cmd[1] & 3u, (d->trace_cmd[1] >> 2) & 1u,
                  d->trace_cmd[2], d->trace_cmd[3], d->trace_cmd[4],
                  d->trace_cmd[5], 128u << (d->trace_cmd[5] & 7u),
                  d->trace_cmd[6], (cmd & 0x80u) ? " MT" : "");
            return;
        }
    } else if ((cmd & 0x1fu) == 0x0fu && n >= 3u) {
        pc98_log("[PC98] %03X %-13s drive %u -> cylinder %u\n",
              port, pc98_fdc_cmd_name(cmd), d->trace_cmd[1] & 3u,
              d->trace_cmd[2]);
        return;
    } else if (((cmd & 0x1fu) == 0x07u || (cmd & 0x1fu) == 0x04u || (cmd & 0x1fu) == 0x0au) && n >= 2u) {
        pc98_log("[PC98] %03X %-13s drive %u head %u\n",
              port, pc98_fdc_cmd_name(cmd), d->trace_cmd[1] & 3u,
              (d->trace_cmd[1] >> 2) & 1u);
        return;
    }

    pc98_log("[PC98] %03X %-13s (%u bytes)\n", port, pc98_fdc_cmd_name(cmd), n);
}

/* ST0 bit 2 is the head address, not an error.  Only bits 7:6 say whether the
 * command terminated normally. */
static void
pc98_fdc_log_result(pc98_fdc_t *d, uint16_t port)
{
    static const char *const ic[4] = { "ok", "ABNORMAL", "INVALID", "NOT READY" };
    const unsigned           n     = d->trace_res_n;

    if (d->fdc_logged >= 600u)
        return;
    d->fdc_logged++;

    if (n >= 7u) {
        const uint8_t st0 = d->trace_res[0];
        const uint8_t st1 = d->trace_res[1];
        const uint8_t st2 = d->trace_res[2];

        pc98_log("[PC98] %03X   -> %s  ST0=%02X ST1=%02X ST2=%02X  "
              "C=%u H=%u R=%u N=%u%s%s%s%s%s\n",
              port, ic[(st0 >> 6) & 3u], st0, st1, st2,
              d->trace_res[3], d->trace_res[4], d->trace_res[5],
              d->trace_res[6],
              (st1 & 0x01u) ? " MA" : "",  /* missing address mark   */
              (st1 & 0x04u) ? " ND" : "",  /* no data / not found    */
              (st1 & 0x10u) ? " OR" : "",  /* overrun - DMA starved  */
              (st1 & 0x20u) ? " DE" : "",  /* CRC error              */
              (st1 & 0x80u) ? " EN" : ""); /* end of cylinder        */
        return;
    }
    if (n == 2u) {
        pc98_log("[PC98] %03X   -> ST0=%02X PCN=%u%s\n", port,
              d->trace_res[0], d->trace_res[1],
              (d->trace_res[0] & 0x20u) ? " seek end" : "");
        return;
    }
    if (n == 1u) {
        pc98_log("[PC98] %03X   -> %02X%s\n", port, d->trace_res[0],
              (d->trace_res[0] == 0x80u) ? " (no interrupt pending)" : "");
        return;
    }
    pc98_log("[PC98] %03X   -> (%u result bytes)\n", port, n);
}

#else
#    define pc98_fdc_log_cmd(...) ((void) 0)
#endif

static void
pc98_fdc_trace_flush(pc98_fdc_t *d, uint16_t port)
{
    (void) port;
#if PC98_LOG_ENABLED
    if (d->trace_res_n) {
        pc98_fdc_log_result(d, port);
        d->trace_res_n = 0;
    }
#endif
    if (d->trace_cmd_n) {
        pc98_fdc_log_cmd(d, port);
        d->trace_cmd_n = 0;
    }
}

/* Record where a transfer is aimed, and dump what the previous one delivered.
 * A boot sector that reads back as all zeroes, or that lands nowhere near the
 * address the firmware programmed, says the data path is wrong even though the
 * controller reported success. */
static void pc98_fdc_report_transfer(pc98_fdc_t *d);

static void
pc98_fdc_trace(pc98_fdc_t *d, const char *what, uint16_t port, uint8_t val)
{
#if PC98_LOG_ENABLED
    if (d->fdc_logged >= 600u)
        return;
    d->fdc_logged++;
    pc98_log("[PC98] FDC %s %02X: %02X\n", what, port, val);
#else
    (void) d;
    (void) what;
    (void) port;
    (void) val;
#endif
}

static void
pc98_fdc_report_transfer(pc98_fdc_t *d)
{
#if PC98_LOG_ENABLED
    const int ch = pc98_fdc_core_bank(d) ? 2 : 3;

    /* By the time the IPL starts its first floppy transfer it has returned
     * from the protected-mode sizing pass and committed the result to the
     * BIOS work area.  Logging here avoids interpreting the temporary GDT
     * while the CPU-reset transition is still in progress. */
    if (!d->firmware_memsize_logged && ram != NULL) {
        const unsigned units = ram[0x401u];
        pc98_log("[PC98] firmware extended memory: byte 0401=%02X (%uKB)\n",
              units, units * 128u);
        d->firmware_memsize_logged = 1;
    }

    if (d->fdc_xfer_pending && d->dma_logged < 200u) {
        const uint32_t end = dma[d->fdc_xfer_ch].ac;

        /* The firmware reprograms the channel before the next command, so a
         * backwards "end" just means we are looking after that happened. */
        if (end >= d->fdc_xfer_addr)
            pc98_log("[PC98] DMA ch%u: %06X -> %06X (%u bytes)\n",
                  d->fdc_xfer_ch, d->fdc_xfer_addr, end,
                  (unsigned) (end - d->fdc_xfer_addr));
        else
            pc98_log("[PC98] DMA ch%u: transfer started at %06X\n",
                  d->fdc_xfer_ch, d->fdc_xfer_addr);
        if (d->fdc_xfer_addr < 0x000a0000u)
            pc98_hexdump("data", d->fdc_xfer_addr, 16u);
        d->dma_logged++;
    }

    d->fdc_xfer_ch      = (uint8_t) ch;
    d->fdc_xfer_addr    = dma[ch].ac;
    d->fdc_xfer_pending = 1;

    if (d->dma_logged < 200u)
        pc98_log("[PC98] DMA setup: ch2 addr %06X, ch3 addr %06X, using ch%d "
              "mode=%02X count=%04X masked=%u enabled=%u fdc_dma=%u "
              "writable=%u\n",
              (unsigned) dma[2].ac, (unsigned) dma[3].ac, ch,
              dma_mode(ch), (unsigned) dma[ch].cc,
              (unsigned) !!(dma_m & (1u << ch)),
              (unsigned) !!(dma_e & (1u << ch)),
              (unsigned) d->fdc->dma,
              (unsigned) dma_channel_writable(ch));
#else
    (void) d;
#endif
}

static int
pc98_fdc_port_selected(const pc98_fdc_t *d, uint16_t port)
{
    switch (port) {
        case 0x90:
        case 0x92:
        case 0x94:
            return pc98_fdc_selected_bank(d);
        case 0xc8:
        case 0xca:
        case 0xcc:
            return !pc98_fdc_selected_bank(d);
        default:
            return 1;
    }
}

static uint8_t
fdc_in(uint16_t port, void *priv)
{
    pc98_fdc_t *d = (pc98_fdc_t *) priv;
    if (!d->connected)
        return 0xff;
    if (!pc98_fdc_port_selected(d, port))
        return 0xff;

    switch (port) {
        case 0x90:
        case 0xc8:
            {
                const unsigned bank = (port == 0x90u) ? 1u : 0u;
                /* While this identity owns a buffered SIS result, report a result
                 * phase independently of the other identity. */
                if (d->sis_res_n[bank])
                    return 0xd0u | pc98_fdc_seek_busy(d);
                /* A wrapper-owned seek is parameter-driven even though the generic
                 * core is idle.  Expose CB while its parameters are being accepted. */
                if (d->wrapper_seek_need)
                    return 0x90u | pc98_fdc_seek_busy(d);
                return fdc_read(4, d->fdc) | pc98_fdc_seek_busy(d);
            }
        case 0x92:
        case 0xca:
            {
                const unsigned bank = (port == 0x92u) ? 1u : 0u;
                uint8_t        v;
                int            core_result_completed = 0;

                if (d->sis_res_n[bank]) {
                    v = d->sis_res[bank][d->sis_res_i[bank]++];
                    if (d->sis_res_i[bank] >= d->sis_res_n[bank]) {
                        d->sis_res_n[bank] = d->sis_res_i[bank] = 0;
#if PC98_LOG_ENABLED
                        if (d->trace_res_n < sizeof(d->trace_res))
                            d->trace_res[d->trace_res_n++] = v;
                        pc98_fdc_log_result(d, port);
                        d->trace_res_n = 0;
#endif
                        return v;
                    }
                } else {
                    const int      in_result_phase = (fdc_read(4, d->fdc) & 0xf0u) == 0xd0u;
                    const unsigned results_before  = d->fdc->paramstogo;
                    v                              = fdc_read(5, d->fdc);
                    core_result_completed          = in_result_phase && results_before && !d->fdc->paramstogo;
                }
#if PC98_LOG_ENABLED
                if (d->trace_res_n < sizeof(d->trace_res))
                    d->trace_res[d->trace_res_n++] = v;

                /* The phase is over once the controller leaves it. */
                if ((fdc_read(4, d->fdc) & 0xc0u) != 0xc0u && !d->sis_res_n[bank]) {
                    pc98_fdc_log_result(d, port);
                    d->trace_res_n = 0;
                }
#endif
                /* A programmed-I/O data byte also leaves RQM/DIO clear while the
                 * decoder supplies the next byte. Only draining the final actual
                 * 765 result byte completes the asynchronous command and releases
                 * its route; FIFO probes or private results from the other identity
                 * must not retarget the command's IRQ/DMA lines. */
                if (core_result_completed)
                    pc98_fdc_unlock_route(d);
                return v;
            }
        case 0x94:
            return pc98_fdc_switch_value(d, 0);
        case 0xcc:
            return pc98_fdc_switch_value(d, 1);
        case 0xbe:
            /* D7..D4 undefined, D3 = SW3-2, D2 = SW3-1, D1 = FDE, D0 = PE. */
            return (uint8_t) (0xf0u | ((d->dsw3 & 3u) << 2) | /* D3 = SW3-2, D2 = SW3-1 */
                              (d->fdc_mode & (PC98_FDC_MODE_FDE | PC98_FDC_MODE_PE)));
        case 0x04be:
            /* NEC 3-mode ID: only the two internal 3.5-inch drives respond.
             * D4 identifies the 1MB/1.44MB-capable drive and D0 reports the
             * currently selected 1.44MB access mode. */
            if (d->fdc_3mode_dev_sel >= 2 || !fdd_get_flags(d->fdc->fdd[d->fdc_3mode_dev_sel]) || fdd_is_525(d->fdc->fdd[d->fdc_3mode_dev_sel]))
                return 0x00;
            return (uint8_t) (0xeeu | (!!(d->fdc_mode & PC98_FDC_MODE_FDE) << 4) | !!d->fdc_3mode_144[d->fdc_3mode_dev_sel]);
        default:
            return 0xff;
    }
}

static void
pc98_fdc_ctrl_write(pc98_fdc_t *d, uint16_t port, uint8_t val)
{
    const int port_640 = (port == 0xccu);
    uint8_t  *slot     = port_640 ? &d->fdc_ctrl_640 : &d->fdc_ctrl_1mb;
    *slot              = val;
    if (port_640 && (val & PC98_FDC_640_AIE))
        d->fry_640 = !!(val & PC98_FDC_640_FRY);
    pc98_fdc_apply_ctrl(d, val, port_640);
}

static void
fdc_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_fdc_t *d = (pc98_fdc_t *) priv;
    if (!d->connected)
        return;
    if (!pc98_fdc_port_selected(d, port))
        return;

    switch (port) {
        case 0x92:
        case 0xca:
            {
                const unsigned bank = (port == 0x92u) ? 1u : 0u;

                /* RQM/NDM/CB with DIO clear is a programmed-I/O execution byte,
                 * not a new command. Sector data may have the same value as SEEK,
                 * READ ID or any other opcode; bypass wrapper command framing. */
                if ((fdc_read(4, d->fdc) & 0xf0u) == 0xb0u) {
                    fdc_write(5, val, d->fdc);
                    return;
                }
                /* A busy or reset 765 does not accept a new command. Apply that
                 * hardware rule before changing wrapper queues, command framing or
                 * routes; the generic core's own rejection happens too late for
                 * wrapper-owned SEEK/READ ID and their side effects. */
                if (!d->fdc_in_params && (fdc_read(4, d->fdc) & 0xf0u) != 0x80u)
                    return;

                if (!d->fdc_in_params)
                    pc98_fdc_trace_flush(d, port);
                if (d->trace_cmd_n < sizeof(d->trace_cmd))
                    d->trace_cmd[d->trace_cmd_n++] = val;

                if (!d->fdc_in_params) {
                    /* Start of a command.  Abandon only this identity's private
                     * wrapper result phase; the other identity may still be waiting
                     * for its own interrupt handler to drain it. */
                    d->sis_res_n[bank] = d->sis_res_i[bank] = 0;

                    if (pc98_fdc_cmd_owns_interrupt(val & 0x1fu)) {
                        /* Transfer/result commands own their completion.  If an old
                         * probe left synthetic seek completions undrained, discard
                         * both the queue and the delayed IRQ which advertises it. */
                        d->sis_q_n[bank] = 0;
                        timer_disable(&d->seek_irq_timer[bank]);
                        picintc(1u << (bank ? 11 : 10));
                    }

                    pc98_fdc_apply_dma_gate(d);
                    if (bank)
                        d->motor_1mb = 1;
                    pc98_fdc_motor_update(d);

                    d->fdc_cmd = val & 0x1fu;

                    /* Generic media commands finish asynchronously.  Pin the shared
                     * 765's physical IRQ/DMA route to the identity which issued the
                     * command until its result phase is completely drained.  Without
                     * this, a BEh switch or an opposite-bank control access can
                     * retarget a CAh command from DMA3/IRQ10 to DMA2/IRQ11 while
                     * the floppy image layer is still working. */
                    if (pc98_fdc_cmd_owns_interrupt(d->fdc_cmd))
                        pc98_fdc_lock_route(d, bank);

                    /* READ DATA / WRITE DATA / READ DELETED / WRITE DELETED all move
                     * bytes through the 8237.  The DMA channel is fixed by the active
                     * PC-98 FDD interface identity (1 MB -> DMA2, 640 KB -> DMA3);
                     * never infer it from whichever 8237 address register happens to
                     * look programmed. */
                    if (d->fdc_cmd == 0x06u || d->fdc_cmd == 0x05u || d->fdc_cmd == 0x0cu || d->fdc_cmd == 0x09u)
                        pc98_fdc_report_transfer(d);

                    if (d->fdc_cmd == 0x08u) {
                        const int irq = bank ? 11 : 10;
                        picintc(1u << irq);
                        timer_disable(&d->seek_irq_timer[bank]);
                    }

                    if (d->fdc_cmd == 0x08u && pc98_fdc_serve_sis(d, bank)) {
                        pc98_fdc_log_cmd(d, port);
                        d->trace_cmd_n = 0;
                        return; /* generic core remains idle */
                    }

                    /* The wrapper owns SEEK and RECALIBRATE.  Do not feed their
                     * command byte into the generic FDC, otherwise the asynchronous
                     * FDD completion later uses whatever IRQ route happens to be
                     * selected at that future instant. */
                    if (d->fdc_cmd == 0x07u || d->fdc_cmd == 0x0fu) {
                        d->wrapper_seek_cmd  = d->fdc_cmd;
                        d->wrapper_seek_need = (d->fdc_cmd == 0x07u) ? 1u : 2u;
                        d->fdc_in_params     = 1;
                        return;
                    }

                    d->wrapper_seek_cmd  = 0;
                    d->wrapper_seek_need = 0;
                } else if (d->wrapper_seek_need) {
                    /* Parameter byte for a wrapper-owned seek command.  The first
                     * parameter carries drive/head, so make the physical spindle mode
                     * follow that drive before any later media command uses it. */
                    if (d->trace_cmd_n == 2u) {
                        d->fdc->drive = val & 3u;
                        pc98_fdc_density_for_drive(
                            d, !!(d->fdc_mode & PC98_FDC_MODE_FDE), d->fdc->drive);
                    }
                    d->wrapper_seek_need--;
                    if (!d->wrapper_seek_need) {
                        d->fdc_in_params = 0;
                        pc98_fdc_complete_seek(d, bank);
                        pc98_fdc_log_cmd(d, port);
                        d->trace_cmd_n      = 0;
                        d->wrapper_seek_cmd = 0;
                    }
                    return;
                }

                /* All media commands carry drive/head in their first parameter.
                 * Refresh DENSEL at that point, not merely when BEh/04BEh changes, so
                 * a mixed 5.25/3.5 pair and old BIOSes that never use 04BEh get the
                 * correct spindle speed on every command. */
                if (d->trace_cmd_n == 2u && pc98_fdc_cmd_has_drivesel(d->fdc_cmd))
                    pc98_fdc_density_for_drive(
                        d, !!(d->fdc_mode & PC98_FDC_MODE_FDE), val & 3u);

                fdc_write(5, val, d->fdc);

                /* RQM/CB set with DIO/NDM clear means more command parameters.
                 * NDM distinguishes programmed-I/O execution bytes from parameters. */
                d->fdc_in_params = ((fdc_read(4, d->fdc) & 0xf0u) == 0x90u);
                if (!d->fdc_in_params) {
                    /* SPECIFY can update the controller's ND bit as its last
                     * parameter is accepted. Reconcile it with the interface gate. */
                    pc98_fdc_apply_dma_gate(d);
                    pc98_fdc_log_cmd(d, port);
                    d->trace_cmd_n = 0;
                }
                return;
            }
        case 0x94:
        case 0xcc:
            pc98_fdc_trace(d, "ctrl  ", port, val);
            pc98_fdc_ctrl_write(d, port, val);
            return;
        case 0xbe:
            {
                pc98_fdc_trace(d, "mode  ", port, val);
                /* D3:D2 are the SW3-2/SW3-1 DIP inputs and are read-only; only FDE
                 * and PE are writable.  Accepting D2 as well used to invent a
                 * "force motors on" mode out of a switch position. */
                const uint8_t new_mode = val & (PC98_FDC_MODE_FDE | PC98_FDC_MODE_PE);
                const int     old_1mb  = !!(d->fdc_mode & PC98_FDC_MODE_FDE);
                const int     new_1mb  = !!(new_mode & PC98_FDC_MODE_FDE);

                d->fdc_mode = new_mode;
                if (old_1mb != new_1mb)
                    pc98_fdc_density(d, new_1mb);
                pc98_fdc_apply_core_route(d);
                pc98_fdc_apply_dma_gate(d);
                return;
            }
        case 0x04be:
            d->fdc_3mode_dev_sel = (uint8_t) ((val & 0x60) >> 5);
            if ((val & 0x10) && d->fdc_3mode_dev_sel < 2 && fdd_get_flags(d->fdc->fdd[d->fdc_3mode_dev_sel]) && !fdd_is_525(d->fdc->fdd[d->fdc_3mode_dev_sel]))
                d->fdc_3mode_144[d->fdc_3mode_dev_sel] = val & 1;
            /* DENSEL means opposite spindle speeds to 5.25-inch and 3.5-inch
             * dual-RPM mechanisms.  Refresh it even for a select-only write so
             * mixed-form-factor drive pairs cannot inherit each other's RPM. */
            pc98_fdc_density(d, !!(d->fdc_mode & PC98_FDC_MODE_FDE));
            return;
        default:
            return;
    }
}

static uint32_t
pc98_fdd_ready_delay_us(const pc98_model_t model)
{
    /* Above 20 MHz, the PC-9801DA BIOS finishes its motor-on wait and polls
     * drive 1 READY before the 400 ms two-revolution spin-up delay expires,
     * falling through to drive 2. On real PC-9821Xe10 hardware the ready-change
     * interrupt arrives 95-534 us after motor-on (MiSTer_PC9821 probe
     * XAUTO*-XE10-FDPORT.TXT, row MC4). Keep other models on the default delay
     * until they are regression-tested. */
    if (model == PC98_MODEL_DA)
        return 500u;

    return 0u;
}

static void
pc98_fdc_install_io(pc98_fdc_t *d)
{
    io_sethandler(0x90, 1, fdc_in, NULL, NULL, NULL, NULL, NULL, d);
    io_sethandler(0x92, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0x94, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0xbe, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0xc8, 1, fdc_in, NULL, NULL, NULL, NULL, NULL, d);
    io_sethandler(0xca, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0xcc, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0x04be, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
}

/* SW3-2 selects the fixed bank or the firmware's startup density.  On the VX
 * the machine's settings position it, and the automatic preference follows the
 * configured internal drives. */
static void
pc98_fdc_apply_startup_density(pc98_fdc_t *d)
{
    if (d->model == PC98_MODEL_VX) {
        const int one_mb = d->startup_density == PC98_FLOPPY_DENSITY_HD ||
                           (d->startup_density != PC98_FLOPPY_DENSITY_DD && pc98_fdc_prefers_1mb(d->fdc));
        d->dsw3 = (uint8_t) ((d->dsw3 & ~2u) | (one_mb << 1));
    }
}

void
pc98_fdc_set_switches(pc98_fdc_t *d, uint8_t dsw3)
{
    const unsigned old_bank = pc98_fdc_selected_bank(d);

    d->dsw3 = dsw3 & 3u;
    pc98_fdc_apply_startup_density(d);
    if (pc98_fdc_selected_bank(d) != old_bank) {
        pc98_fdc_apply_core_route(d);
        pc98_fdc_apply_dma_gate(d);
    }
}

void
pc98_fdc_set_connected(pc98_fdc_t *d, int connected)
{
    d->connected = !!connected;
}

#if PC98_LOG_ENABLED
/* A CPU reset starts a new firmware pass without rebuilding the motherboard.
 * Reset the bounded trace counters so a warm boot still captures the command
 * and result phases which follow the reset. */
void
pc98_fdc_restart_trace(pc98_fdc_t *d)
{
    d->fdc_logged              = 0;
    d->dma_logged              = 0;
    d->firmware_memsize_logged = 0;
}
#endif

static void
pc98_fdc_reset(void *priv)
{
    pc98_fdc_t *d = (pc98_fdc_t *) priv;

    /* Abort on the old physical route before the wrapper loses its route pin.
     * Motors remain off until firmware starts them after fdd_reset(). */
    fdc_write(2, 0x08u, d->fdc);

    d->connected = 1;
    /* RESET is deasserted and the BEh mode latch starts at 00h
     * (NEC PC-9800 Hardware Technical Databook, p. 217). */
    d->fdc_ctrl_1mb = d->fdc_ctrl_640 = 0;
    /* The 640KB interface starts with attention interrupts off (Technical
     * Data Book, BIOS, p. 274), so the FRY latch starts set. */
    d->fry_640 = 1;
    /* Motors stay down until the firmware asks: see pc98_fdc_motor_update(). */
    d->motor_1mb = d->motor_640 = d->motor_on = 0;
    d->dmae_640                               = 1;
    pc98_fdc_forget_results(d);
    pc98_fdc_apply_startup_density(d);
    d->fdc_mode          = 0;
    d->fdc_3mode_dev_sel = 2;
    d->fdc_3mode_144[0]  = 0;
    d->fdc_3mode_144[1]  = 0;
    picintc((1u << 10) | (1u << 11));

    /* PC-98 has no IBM DOR at 3F2h: the DOR exists only as the core's
     * internal view of /RESET, the DMA/interrupt gate and the motors, all
     * of which the board drives from 94h/CCh.  Come up with reset released
     * and the motors off so the first command starts media polling even if
     * the firmware never pulses RESET. */
    pc98_fdc_apply_core_route(d);
    pc98_fdc_apply_dma_gate(d);
    pc98_fdc_density(d, 0);
    fdc_write(2, 0x0cu, d->fdc);
}

static void
pc98_fdc_init_timers(pc98_fdc_t *d)
{
    timer_add(&d->seek_irq_timer[0], pc98_seek_irq_640_tick, d, 0);
    timer_add(&d->seek_irq_timer[1], pc98_seek_irq_1mb_tick, d, 0);
    timer_add(&d->ready_poll_timer, pc98_fdc_ready_poll, d, 0);
    timer_set_delay_u64(&d->ready_poll_timer, 1000ULL * TIMER_USEC);
}

static void
pc98_fdc_close(void *priv)
{
    pc98_fdc_t *d = (pc98_fdc_t *) priv;

    timer_disable(&d->seek_irq_timer[0]);
    timer_disable(&d->seek_irq_timer[1]);
    timer_disable(&d->ready_poll_timer);
    free(d);
}

static void *
pc98_fdc_init(const device_t *info)
{
    pc98_fdc_t *d = (pc98_fdc_t *) calloc(1, sizeof(pc98_fdc_t));

    if (!d)
        return NULL;
    d->model = (pc98_model_t) info->local;
    if (d->model == PC98_MODEL_VX)
        d->startup_density = (uint8_t) machine_get_config_int("floppy_startup_density");
    pc98_fdc_init_timers(d);

    /* pc98_fdc_reset() establishes the DOR through the core's own path. */
    d->fdc = (fdc_t *) device_add(&fdc_pc98_device);
    fdc_set_irq(d->fdc, PC98_FDC_IRQ);
    fdc_set_dma_ch(d->fdc, PC98_FDC_DMA);
    const uint32_t ready_delay_us = pc98_fdd_ready_delay_us(d->model);
    for (int i = 0; i < 4; i++)
        fdd_set_ready_delay_us(d->fdc->fdd[i], ready_delay_us);

    pc98_fdc_install_io(d);
    pc98_fdc_reset(d);
    return d;
}

/* The uPD765 itself is fdc_pc98_device. */
const device_t pc98_fdc_interface_device = {
    .name          = "NEC PC-98 Floppy Interface",
    .internal_name = "pc98_fdc_interface",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_fdc_init,
    .close         = pc98_fdc_close,
    .reset         = pc98_fdc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
