/* NEC PC-98 DMA page registers and address masking. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/m_pc98.h>
#include <86box/pc98_dma.h>
#include <86box/pc98_log.h>

struct pc98_dma_t {
    pc98_model_t model;
    uint8_t      access_ctrl; /* 0439h */
    uint8_t      speed_ctrl;  /* 00F4h: DMA clock/speed select */
    uint8_t      ext_ctrl;    /* 0E0Fh */
    uint16_t     ext_0e00;
    uint16_t     ext_0e02;
#if PC98_LOG_ENABLED
    unsigned logged;
#endif
};

static pc98_model_t pc98_dma_model;

static uint32_t
pc98_dma_effective_page(const pc98_dma_t *d, unsigned ch)
{
    uint32_t page_addr = (uint32_t) dma[ch].page_l << 16;

    /* 0439h bit 2 gates DMA A23-A20 (and A31-A24) to 20-bit compatibility mode. */
    if (d->access_ctrl & 0x04u)
        return page_addr & 0x000f0000u;

    /* The 0E05h-0E0Bh high bank applies as soon as it is written, as in
     * NP2kai's dmac_oe05.  0E0Fh does not gate it: the Ap2 BIOS leaves 0E0Fh
     * at 00h and Windows NT 4.0 never writes it, yet NT's disk drivers use
     * 0E05h for buffers above 16 MiB. */
    if (pc98_has(d->model, PC98_FEAT_EXT_IO))
        page_addr |= (uint32_t) dma[ch].page_h << 24;

    return page_addr;
}

static void
pc98_dma_reapply_page(const pc98_dma_t *d, unsigned ch)
{
    const uint32_t page_addr = pc98_dma_effective_page(d, ch);

    /* 86Box folds the external page latch into AB/AC.  Rebuild both combined
     * addresses whenever 0439h, 0E05h-0E0Bh, or 0E0Fh changes so enabling the
     * upper address lines can restore bits that compatibility masks discarded. */
    dma_set_page_address((int) ch, page_addr);
}

static void
dma_page_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_dma_t *d   = (pc98_dma_t *) priv;
    unsigned    off = (port - 0x21u) >> 1;
    if (off < 4) {
        unsigned ch    = (off + 1) & 3;
        dma[ch].page_h = 0;
        dma[ch].page = dma[ch].page_l = val;
        const uint32_t page_addr      = pc98_dma_effective_page(d, ch);

        /* Preserve the full latch for changes to 0439h. Apply the board mask
         * before loading the combined address so it covers the first byte. */
#if PC98_LOG_ENABLED
        if (d->logged++ < 200u)
            pc98_log("[PC98] DMA page write: channel %u <- %02X (effective=%02X, %s)\n",
                  ch, val, (unsigned) ((page_addr >> 16) & 0xffu),
                  (d->access_ctrl & 0x04u) ? "20-bit" : "24/32-bit");
#endif
        dma_set_page_address((int) ch, page_addr);
    } else if (off == 4) {
        pc98_log("[PC98] DMA port 29h write: %02X (ch %u mode %u)\n", val, val & 3u, (val >> 2) & 3u);
        dma_set_pc98_autoinc((uint8_t) (val & 3u), (uint8_t) ((val >> 2) & 3u));
    }
}

/* 286-class PC-98 DMA access control, port 439h.  Bit 2 selects the
 * 20-bit compatibility mask; clear permits the full 8-bit page register. */
static uint8_t
dma_access_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    return ((pc98_dma_t *) priv)->access_ctrl;
}

static void
dma_access_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_dma_t *d = (pc98_dma_t *) priv;
    (void) port;
    d->access_ctrl = val;
    dma_set_mask((val & 0x04u) ? 0x000fffffu
                               : (pc98_has(d->model, PC98_FEAT_EXT_IO) ? 0xffffffffu : 0x00ffffffu));

    /* dma_set_mask() can only AND the combined addresses, so a 20->24/32-bit
     * transition cannot recover the high bits by itself.  The real board's
     * page latch never lost them.  Reconstitute AB/AC from page_l/page_h. */
    for (unsigned ch = 0; ch < 4; ch++)
        pc98_dma_reapply_page(d, ch);

#if PC98_LOG_ENABLED
    if (d->logged++ < 200u)
        pc98_log("[PC98] DMA access 439h <- %02X (A23-A20 %s)\n", val,
              (val & 0x04u) ? "masked" : "enabled");
#endif
}

/* PC-9821 >= 16 MB extended DMA high bank registers (0E05h/0E07h/0E09h/0E0Bh,
 * channels 0..3) and extended DMA channel enable (0E0Fh, bits 2..5 = 4<<ch). */
static uint8_t
dma_page_high_in(uint16_t port, void *priv)
{
    (void) priv;
    const unsigned ch = (unsigned) ((port - 0x0e05u) >> 1);
    return (ch < 4u) ? dma[ch].page_h : 0xffu;
}

static void
dma_page_high_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_dma_t    *d  = (pc98_dma_t *) priv;
    const unsigned ch = (unsigned) ((port - 0x0e05u) >> 1);
    if (ch < 4u) {
        dma[ch].page_h = val;
        pc98_dma_reapply_page(d, ch);
    }
}

static uint8_t
dma_ext_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_dma_t *) priv)->ext_ctrl;
}

static void
dma_ext_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_dma_t *d = (pc98_dma_t *) priv;
    (void) port;
    /* Kept as a read/write latch; see pc98_dma_effective_page(). */
    d->ext_ctrl = val;
}

static uint8_t
dma_ext_misc_inb(uint16_t port, void *priv)
{
    const pc98_dma_t *d   = (const pc98_dma_t *) priv;
    const uint16_t    reg = (port & 0x02u) ? d->ext_0e02 : d->ext_0e00;
    return (uint8_t) ((port & 1u) ? (reg >> 8) : (reg & 0xffu));
}

static uint16_t
dma_ext_misc_inw(uint16_t port, void *priv)
{
    const pc98_dma_t *d = (const pc98_dma_t *) priv;
    return (port & 0x02u) ? d->ext_0e02 : d->ext_0e00;
}

static void
dma_ext_misc_outb(uint16_t port, uint8_t val, void *priv)
{
    pc98_dma_t *d   = (pc98_dma_t *) priv;
    uint16_t   *reg = (port & 0x02u) ? &d->ext_0e02 : &d->ext_0e00;
    if (port & 1u)
        *reg = (uint16_t) ((*reg & 0x00ffu) | ((uint16_t) val << 8));
    else
        *reg = (uint16_t) ((*reg & 0xff00u) | val);
}

static void
dma_ext_misc_outw(uint16_t port, uint16_t val, void *priv)
{
    pc98_dma_t *d = (pc98_dma_t *) priv;
    if (port & 0x02u)
        d->ext_0e02 = val;
    else
        d->ext_0e00 = val;
}

static uint8_t
dma_speed_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_dma_t *) priv)->speed_ctrl;
}

static void
dma_speed_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_dma_t *) priv)->speed_ctrl = val;
}

static void
pc98_dma_reset(void *priv)
{
    pc98_dma_t *d = (pc98_dma_t *) priv;

    for (uint8_t ch = 0; ch < 4; ch++) {
        dma[ch].page_h = 0;
        dma_set_pc98_autoinc(ch, 0);
        /* 486 boards carry 64 KiB wraps into the 0E05h-0E0Bh high bank. */
        dma_set_pc98_ext_ctrl(ch, pc98_has(d->model, PC98_FEAT_EXT_IO));
    }
    d->speed_ctrl = 0x04;
    d->ext_ctrl   = 0;
    d->ext_0e00   = 0;
    d->ext_0e02   = 0;
#if PC98_LOG_ENABLED
    d->logged = 0;
#endif
    /* NEC's normal DMA mode masks A23-A20 (0439h MSK=1).  Legacy disk
     * ROMs form the page byte with ROL segment,4 and can leave unrelated
     * segment bits in its upper nibble; those bits must not reach memory.
     * Software can clear MSK explicitly when it needs DMA above 1 MiB.
     *
     * The BX4 powers up with 0439h at 00h: its ITF reads 0439h at every
     * reset (bank 4 offset 40D6h) and treats 00h as a cold start, which
     * it then marks by writing B4h (MSK set).  Any other value sends it
     * down the warm-start path, which trusts the CG backup RAM for the
     * display-mode flag (CG 5770h, line 0) and, with that erased, takes the
     * machine for a hi-res one: the power-on key flags then go to E4000h
     * instead of the CG RAM, so HELP never reaches the setup menu, and the
     * memory switches are read from the hi-res text RAM.  The ITF has set
     * MSK again before the first DMA transfer. */
    d->access_ctrl = pc98_has(d->model, PC98_FEAT_BX4_XE10_BOARD) ? 0x00 : 0x04;
    dma_set_mask(d->access_ctrl ? 0x000fffffu : 0xffffffffu);
}

#if PC98_LOG_ENABLED
/* A CPU reset starts a new firmware pass, so trace its writes too. */
void
pc98_dma_restart_trace(pc98_dma_t *d)
{
    d->logged = 0;
}
#endif

static void
pc98_dma_close(void *priv)
{
    free(priv);
}

static void *
pc98_dma_init(const device_t *info)
{
    pc98_dma_t *d = (pc98_dma_t *) calloc(1, sizeof(pc98_dma_t));

    if (!d)
        return NULL;
    d->model = (pc98_model_t) info->local;
    pc98_dma_model = d->model;

    for (uint16_t p = 0x21; p <= 0x29; p += 2)
        io_sethandler(p, 1, NULL, NULL, NULL, dma_page_out, NULL, NULL, d);
    if (d->model != PC98_MODEL_VX)
        io_sethandler(0xf4, 1, dma_speed_in, NULL, NULL, dma_speed_out, NULL, NULL, d);
    io_sethandler(0x0439, 1, dma_access_ctrl_in, NULL, NULL,
                  dma_access_ctrl_out, NULL, NULL, d);
    if (pc98_has(d->model, PC98_FEAT_EXT_IO)) {
        io_sethandler(0x0e00, 2, dma_ext_misc_inb, dma_ext_misc_inw, NULL,
                      dma_ext_misc_outb, dma_ext_misc_outw, NULL, d);
        io_sethandler(0x0e02, 2, dma_ext_misc_inb, dma_ext_misc_inw, NULL,
                      dma_ext_misc_outb, dma_ext_misc_outw, NULL, d);
        for (uint16_t p = 0x0e05; p <= 0x0e0b; p += 2)
            io_sethandler(p, 1, dma_page_high_in, NULL, NULL,
                          dma_page_high_out, NULL, NULL, d);
        io_sethandler(0x0e0f, 1, dma_ext_ctrl_in, NULL, NULL,
                      dma_ext_ctrl_out, NULL, NULL, d);
    }

    pc98_dma_reset(d);
    return d;
}

/* Time one byte takes on a DMA channel, in microseconds. A DMAC state lasts two
 * SCLK periods, and SCLK runs at four times the PIT clock (PC-9800 Technical Data
 * Book, Hardware 1993, p. 333). A byte takes S1-S4 and one wait state; outside
 * demand and block mode the bus is also given back and requested again (SI, S0,
 * S0). The DMA speed selected through 00F4h is not included. */
double
pc98_dma_byte_us(int channel)
{
    const double state_us = 1000000.0 / (2.0 * (double) pc98_pit_clock(pc98_dma_model));
    const int    mode     = dma[channel & 3].mode & 0xc0;

    return state_us * (((mode == 0x00) || (mode == 0x80)) ? 5.0 : 8.0);
}

const device_t pc98_dma_device = {
    .name          = "NEC PC-98 DMA page registers",
    .internal_name = "pc98_dma",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_dma_init,
    .close         = pc98_dma_close,
    .reset         = pc98_dma_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
