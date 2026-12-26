/* NEC PC-98 motherboard configurator at 0411h (index) / 0413h (data).
 *
 * It switches the onboard peripherals on and off.  UNDOCUMENTED 9801/9821
 * (io_mbcfg.txt) lists it on about 28 later models, among them the Xa, Xt,
 * Xv, V, Cx2, Cb2 and Na; of the machines emulated here, the PC-9801BX4 and
 * the PC-9821Xe10 have it. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/m_pc98.h>
#include <86box/serial.h>

struct pc98_mbcfg_t {
    pc98_model_t   model;
    pc98_fdc_t    *fdc;
    pc98_serial_t *serial;
    pc98_rtc_t    *rtc;
    serial_t      *ccu2;      /* Xe10: the 2nd CCU (COM4), or NULL */
    uint8_t        index;     /* 0411h */
    uint8_t        id_seq;    /* 0413h[00h]: 4-step probe sequence */
    uint8_t        regs[256]; /* 0413h */
};

/* Register 91h bit 0 enables the PC-9821Xe10's 2nd CCU, as bit 0 of 81h does
 * the RS-232C.  The ITF clears it (F800:4A00) when the setup program's "2nd
 * CCU" item is set to not use it (CG 5620h line 0Ch bit 3); the UART then
 * answers no port and drives no interrupt.  F800:0E91h still reports the CCU
 * as fitted: the ITF takes that from the 063Dh strap alone. */
static void
pc98_mbcfg_ccu2_update(pc98_mbcfg_t *d)
{
    if (d->ccu2 == NULL)
        return;
    if (d->regs[0x91] & 1u)
        serial_setup(d->ccu2, 0x0238, 5);
    else
        serial_setup(d->ccu2, 0x0000, 0xff);
}

static uint8_t
pc98_mbcfg_in(uint16_t port, void *priv)
{
    pc98_mbcfg_t *d = (pc98_mbcfg_t *) priv;

    if (port == 0x0411)
        return d->index;
    if (d->index == 0x00u)
        return (uint8_t) (0x10u | ((d->id_seq++ & 3u) << 6));
    return d->regs[d->index];
}

static void
pc98_mbcfg_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mbcfg_t *d = (pc98_mbcfg_t *) priv;

    if (port == 0x0411) {
        d->index = val;
        if (val == 0x00u)
            d->id_seq = 0;
        return;
    }
    if (d->index == 0x91u)
        val &= (uint8_t) ~0x08u; /* bit 3: self-clearing 2nd CCU reset */
    d->regs[d->index] = val;
    if (d->index == 0x21u)
        pc98_fdc_set_connected(d->fdc, val & 1u);
    else if (d->index == 0x81u)
        pc98_serial_set_connected(d->serial, val & 1u);
    else if (d->index == 0x91u)
        pc98_mbcfg_ccu2_update(d);
    else if (d->index == 0xb1u)
        pc98_rtc_set_cal_enabled(d->rtc, val & 1u);
}

void
pc98_mbcfg_attach(pc98_mbcfg_t *d, pc98_fdc_t *fdc, pc98_serial_t *serial, pc98_rtc_t *rtc)
{
    d->fdc    = fdc;
    d->serial = serial;
    d->rtc    = rtc;
}

/* The devices switched here come out of their own resets enabled, as these
 * defaults have them. */
static void
pc98_mbcfg_reset(void *priv)
{
    pc98_mbcfg_t *d = (pc98_mbcfg_t *) priv;

    d->index  = 0;
    d->id_seq = 0;
    memset(d->regs, 0, sizeof(d->regs));
    d->regs[0x21] = 0x01;
    d->regs[0x31] = 0x01;
    d->regs[0x81] = 0x01;
    d->regs[0x82] = 0x01;
    d->regs[0x91] = (d->model == PC98_MODEL_XE10) ? 0x01u : 0x00u;
    d->regs[0x92] = 0x02;
    d->regs[0xa1] = 0x01;
    d->regs[0xa2] = 0x01;
    d->regs[0xb1] = 0x01;
    d->regs[0xb2] = 0x01;
    pc98_mbcfg_ccu2_update(d);
}

static void
pc98_mbcfg_close(void *priv)
{
    free(priv);
}

static void *
pc98_mbcfg_init(const device_t *info)
{
    pc98_mbcfg_t *d = (pc98_mbcfg_t *) calloc(1, sizeof(pc98_mbcfg_t));

    if (!d)
        return NULL;
    d->model = (pc98_model_t) info->local;

    /* The PC-9821Xe10's 2nd CCU, on the COM4 slot: a 16550 at 238h-23Fh on
     * INT1 (IRQ 5).  Its ITF programs that UART (F800:42BB: LCR 80h, divisor
     * 0060h, LCR, MCR, IER), and SETUP refuses the 2nd CCU while the built-in
     * sound uses INT1 (MiSTer PC-9821 core, docs/bios-setup.md, BANK3@206Fh).
     * The BX4's strap hides it, so the BX4 has none, and so does the Xe10's
     * when COM4 is disabled (pc98_bx4_strap_in()). */
    if (pc98_has_ccu2(d->model)) {
        serial_set_next_inst(3); /* the COM4 slot, not the 8251's COM1 */
        d->ccu2 = device_add_inst(&ns16550_device, 4); /* the reset below maps it */
    }

    io_sethandler(0x0411, 1, pc98_mbcfg_in, NULL, NULL, pc98_mbcfg_out, NULL, NULL, d);
    io_sethandler(0x0413, 1, pc98_mbcfg_in, NULL, NULL, pc98_mbcfg_out, NULL, NULL, d);

    pc98_mbcfg_reset(d);
    return d;
}

const device_t pc98_mbcfg_device = {
    .name          = "NEC PC-98 Motherboard Configurator",
    .internal_name = "pc98_mbcfg",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_mbcfg_init,
    .close         = pc98_mbcfg_close,
    .reset         = pc98_mbcfg_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
