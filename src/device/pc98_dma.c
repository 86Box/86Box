/* NEC PC-98 DMA page registers, address masking and memory hole. */

#include "pc98_board.h"
#include "cpu.h"
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/plat_unused.h>

static uint32_t
pc98_dma_effective_page(const pc98_mb_t *d, unsigned ch)
{
    uint32_t page_addr = (uint32_t) dma[ch].page_l << 16;

    /* 0439h bit 2 gates DMA A23-A20 (and A31-A24) to 20-bit compatibility mode. */
    if (d->dma_access_ctrl & 0x04u)
        return page_addr & 0x000f0000u;

    /* The 0E05h-0E0Bh high bank applies as soon as it is written, as in
     * NP2kai's dmac_oe05.  0E0Fh does not gate it: the Ap2 BIOS leaves 0E0Fh
     * at 00h and Windows NT 4.0 never writes it, yet NT's disk drivers use
     * 0E05h for buffers above 16 MiB. */
    if (PC98_MODEL_IS_486(d->model))
        page_addr |= (uint32_t) dma[ch].page_h << 24;

    return page_addr;
}

static void
pc98_dma_reapply_page(pc98_mb_t *d, unsigned ch)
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
    pc98_mb_t *d   = (pc98_mb_t *) priv;
    unsigned   off = (port - 0x21u) >> 1;
    if (off < 4) {
        unsigned ch    = (off + 1) & 3;
        dma[ch].page_h = 0;
        dma[ch].page = dma[ch].page_l = val;
        const uint32_t page_addr      = pc98_dma_effective_page(d, ch);

        /* Preserve the full latch for changes to 0439h. Apply the board mask
         * before loading the combined address so it covers the first byte. */
#if PC98_LOG_ENABLED
        if (d->dma_logged < 200u)
            pc98_log("[PC98] DMA page write: channel %u <- %02X (effective=%02X, %s)\n",
                  ch, val, (unsigned) ((page_addr >> 16) & 0xffu),
                  (d->dma_access_ctrl & 0x04u) ? "20-bit" : "24/32-bit");
#endif
        dma_set_page_address((int) ch, page_addr);
    } else if (off == 4) {
        pc98_log("[PC98] DMA port 29h write: %02X (ch %u mode %u)\n", val, val & 3u, (val >> 2) & 3u);
        dma_set_pc98_autoinc((uint8_t) (val & 3u), (uint8_t) ((val >> 2) & 3u));
    }
}

/* PC-9821 15-16 MB memory hole control, port 043Bh.
 * Bit 2 (0x04) = 1 maps RAM at 00F00000h-00FFFFFFh; 0 opens the hole to
 * external devices (PEGC linear VRAM and high IPL). */
static void
pc98_apply_15m_hole(const pc98_mb_t *d)
{
    const uint32_t ram_top = ((uint32_t) mem_size << 10) +
                             (ram_remapped_mapping.enable ? ram_remapped_mapping.size : 0u);

    if (d->hole_15m_ctrl & 0x04u) {
        if (ram_top > 0x00f00000u) {
            const uint32_t ram_end = (ram_top < 0x01000000u) ? ram_top : 0x01000000u;
            mem_set_mem_state(0x00f00000u, ram_end - 0x00f00000u,
                              MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
            if (ram_end < 0x01000000u)
                mem_set_mem_state(ram_end, 0x01000000u - ram_end,
                                  MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        } else {
            mem_set_mem_state(0x00f00000u, 0x00100000u,
                              MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        }
    } else {
        mem_set_mem_state(0x00f00000u, 0x00100000u,
                          MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
    }
    flushmmucache();
}

static uint8_t
pc98_hole_15m_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->hole_15m_ctrl & 0x04u;
}

static void
pc98_hole_15m_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->hole_15m_ctrl = val & 0x04u;
    pc98_apply_15m_hole(d);
}

/* 286-class PC-98 DMA access control, port 439h.  Bit 2 selects the
 * 20-bit compatibility mask; clear permits the full 8-bit page register. */
static uint8_t
dma_access_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    return ((pc98_mb_t *) priv)->dma_access_ctrl;
}

static void
dma_access_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->dma_access_ctrl = val;
    dma_set_mask((val & 0x04u) ? 0x000fffffu
                               : (PC98_MODEL_IS_486(d->model) ? 0xffffffffu : 0x00ffffffu));

    /* dma_set_mask() can only AND the combined addresses, so a 20->24/32-bit
     * transition cannot recover the high bits by itself.  The real board's
     * page latch never lost them.  Reconstitute AB/AC from page_l/page_h. */
    for (unsigned ch = 0; ch < 4; ch++)
        pc98_dma_reapply_page(d, ch);

#if PC98_LOG_ENABLED
    if (d->dma_logged < 200u)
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
    pc98_mb_t     *d  = (pc98_mb_t *) priv;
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
    return ((const pc98_mb_t *) priv)->dma_ext_ctrl;
}

static void
dma_ext_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    /* Kept as a read/write latch; see pc98_dma_effective_page(). */
    d->dma_ext_ctrl = val;
}

static uint8_t
dma_ext_misc_inb(uint16_t port, void *priv)
{
    const pc98_mb_t *d   = (const pc98_mb_t *) priv;
    const uint16_t   reg = (port & 0x02u) ? d->dma_ext_0e02 : d->dma_ext_0e00;
    return (uint8_t) ((port & 1u) ? (reg >> 8) : (reg & 0xffu));
}

static uint16_t
dma_ext_misc_inw(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;
    return (port & 0x02u) ? d->dma_ext_0e02 : d->dma_ext_0e00;
}

static void
dma_ext_misc_outb(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d   = (pc98_mb_t *) priv;
    uint16_t  *reg = (port & 0x02u) ? &d->dma_ext_0e02 : &d->dma_ext_0e00;
    if (port & 1u)
        *reg = (uint16_t) ((*reg & 0x00ffu) | ((uint16_t) val << 8));
    else
        *reg = (uint16_t) ((*reg & 0xff00u) | val);
}

static void
dma_ext_misc_outw(uint16_t port, uint16_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (port & 0x02u)
        d->dma_ext_0e02 = val;
    else
        d->dma_ext_0e00 = val;
}

uint8_t
pc98_dma_speed_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->dma_speed_ctrl;
}

void
pc98_dma_speed_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_mb_t *) priv)->dma_speed_ctrl = val;
}

void
pc98_dma_install_io(pc98_mb_t *d)
{
    for (uint16_t p = 0x21; p <= 0x29; p += 2)
        io_sethandler(p, 1, NULL, NULL, NULL, dma_page_out, NULL, NULL, d);
}

void
pc98_dma_reset(pc98_mb_t *d)
{
    for (uint8_t ch = 0; ch < 4; ch++) {
        dma[ch].page_h = 0;
        dma_set_pc98_autoinc(ch, 0);
        /* 486 boards carry 64 KiB wraps into the 0E05h-0E0Bh high bank. */
        dma_set_pc98_ext_ctrl(ch, PC98_MODEL_IS_486(d->model));
    }
    d->dma_ext_ctrl = 0;
    d->dma_ext_0e00 = 0;
    d->dma_ext_0e02 = 0;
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
    d->dma_access_ctrl = (d->model == PC98_MODEL_BX4) ? 0x00 : 0x04;
    dma_set_mask(d->dma_access_ctrl ? 0x000fffffu : 0xffffffffu);
    if (PC98_MODEL_IS_486(d->model)) {
        d->hole_15m_ctrl = 0x00;
        pc98_apply_15m_hole(d);
    }
}

void
pc98_dma_install_access_io(pc98_mb_t *d)
{
    io_sethandler(0x0439, 1, dma_access_ctrl_in, NULL, NULL,
                  dma_access_ctrl_out, NULL, NULL, d);
    if (PC98_MODEL_IS_486(d->model)) {
        io_sethandler(0x043b, 1, pc98_hole_15m_in, NULL, NULL,
                      pc98_hole_15m_out, NULL, NULL, d);
    }
}

void
pc98_dma_install_ext_io(pc98_mb_t *d)
{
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
