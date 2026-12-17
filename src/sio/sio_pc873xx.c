/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the NatSemi PC87311, PC87332 and PC87338 Super I/O chips.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2020 Miran Grca.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/lpt.h>
#include <86box/mem.h>
#include <86box/nvr.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/serial.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/fdd.h>
#include <86box/fdc.h>
#include <86box/sio.h>

#ifdef ENABLE_PC873XX_LOG
int pc873xx_do_log = ENABLE_PC873XX_LOG;

static void
pc873xx_log(const char *fmt, ...)
{
    va_list ap;

    if (pc873xx_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pc873xx_log(fmt, ...)
#endif

typedef struct pc873xx_t {
    uint8_t   baddr;
    uint8_t   is_332;
    uint8_t   is_338;
    uint8_t   locked;
    uint8_t   tries;
    uint8_t   has_ide;
    uint8_t   fdc_on;
    uint8_t   regs[256];
    uint16_t  base_addr;
    int       cur_reg;
    int       max_reg;
    fdc_t    *fdc;
    serial_t *uart[2];
    lpt_t    *lpt;
} pc873xx_t;

/* PC87338 Plug and Play mode (PNP0 bit 3 = 1): the base addresses come from
   PBAL/H, S1BAL/H, S2BAL/H (A9:A2 in the low byte, A11:A10 in the high byte),
   the interrupts from nibbles in PNP0 and PNP1 [D, tables 20-23]. */
#define PC87338_PNP(dev) ((dev)->is_338 && ((dev)->regs[0x1b] & 0x08))

static uint8_t
pc87338_irq(uint8_t nibble)
{
    /* 0 disabled, 3-7 = IRQ3-7, 9-12 = IRQ9-12, 15 = IRQ15 [D]; the codes
       the datasheet calls invalid disable the interrupt. */
    static const uint8_t map[16] = { 0xff, 0xff, 0xff, 3, 4, 5, 6, 7, 0xff, 9, 10, 11, 12, 0xff, 0xff, 15 };

    return map[nibble & 0x0f];
}

static uint16_t
pc87338_base(pc873xx_t *dev, int idx)
{
    return (uint16_t) ((((dev->regs[idx + 1] & 0x07) << 8) | dev->regs[idx]) << 2);
}

static void
lpt_handler(pc873xx_t *dev)
{
    int      temp;
    uint16_t lpt_port = LPT1_ADDR;
    uint8_t  lpt_irq = LPT2_IRQ;
    uint8_t  lpt_dma = ((dev->regs[0x18] & 0x06) >> 1);

    lpt_port_remove(dev->lpt);

    if (lpt_dma == 0x00)
        lpt_dma = 0xff;

    temp  = dev->regs[0x01] & 0x03;

    if (PC87338_PNP(dev)) {
        lpt_port = pc87338_base(dev, 0x42);
        lpt_irq  = pc87338_irq(dev->regs[0x1b] >> 4);
        temp     = -1;
    }

    switch (temp) {
        case -1:
            break;
        case 0x00:
            lpt_port = LPT1_ADDR;
            lpt_irq  = (dev->regs[0x02] & 0x08) ? LPT1_IRQ : LPT2_IRQ;
            break;
        case 0x01:
            lpt_port = LPT_MDA_ADDR;
            lpt_irq = LPT_MDA_IRQ;
            break;
        case 0x02:
            lpt_port = LPT2_ADDR;
            lpt_irq  = LPT2_IRQ;
            break;
        case 0x03:
            lpt_port = 0x000;
            lpt_irq  = 0xff;
            break;

        default:
            break;
    }

    if (PC87338_PNP(dev))
        lpt_set_cnfgb_readout(dev->lpt, (dev->regs[0x1b] & 0x07) << 3);
    else
        lpt_set_cnfgb_readout(dev->lpt, (lpt_irq == 5) ? 0x38 : 0x08);
    lpt_set_ext(dev->lpt, !!(dev->regs[0x02] & 0x80));

    if (dev->is_332) {
        lpt_set_epp(dev->lpt, !!(dev->regs[0x04] & 0x01));
        lpt_set_ecp(dev->lpt, !!(dev->regs[0x04] & 0x04));

        lpt_port_dma(dev->lpt, lpt_dma);
    }

    if (lpt_port)
        lpt_port_setup(dev->lpt, lpt_port);

    lpt_port_irq(dev->lpt, lpt_irq);
}

static void
serial_handler(pc873xx_t *dev, int uart)
{
    int temp;

    if (PC87338_PNP(dev)) {
        serial_setup(dev->uart[uart], pc87338_base(dev, uart ? 0x46 : 0x44),
                     pc87338_irq(dev->regs[0x1c] >> (uart ? 4 : 0)));
        return;
    }

    temp = (dev->regs[1] >> (2 << uart)) & 3;

    switch (temp) {
        case 0:
            serial_setup(dev->uart[uart], COM1_ADDR, 4);
            break;
        case 1:
            serial_setup(dev->uart[uart], COM2_ADDR, 3);
            break;
        case 2:
            switch ((dev->regs[1] >> 6) & 3) {
                case 0:
                    serial_setup(dev->uart[uart], COM3_ADDR, COM3_IRQ);
                    break;
                case 1:
                    serial_setup(dev->uart[uart], 0x338, COM3_IRQ);
                    break;
                case 2:
                    serial_setup(dev->uart[uart], COM4_ADDR, COM3_IRQ);
                    break;
                case 3:
                    serial_setup(dev->uart[uart], 0x220, COM3_IRQ);
                    break;

                default:
                    break;
            }
            break;
        case 3:
            switch ((dev->regs[1] >> 6) & 3) {
                case 0:
                    serial_setup(dev->uart[uart], COM4_ADDR, COM4_IRQ);
                    break;
                case 1:
                    serial_setup(dev->uart[uart], 0x238, COM4_IRQ);
                    break;
                case 2:
                    serial_setup(dev->uart[uart], 0x2e0, COM4_IRQ);
                    break;
                case 3:
                    serial_setup(dev->uart[uart], 0x228, COM4_IRQ);
                    break;

                default:
                    break;
            }
            break;

        default:
            break;
    }
}

static void
ide_handler(pc873xx_t *dev)
{
    /* TODO: Make an ide_disable(channel) and ide_enable(channel) so we can simplify this. */
    if (dev->has_ide == 2) {
        ide_sec_disable();
        ide_set_base(1, (dev->regs[0x00] & 0x80) ? 0x170 : 0x1f0);
        ide_set_side(1, (dev->regs[0x00] & 0x80) ? 0x376 : 0x3f6);
        if (dev->regs[0x00] & 0x40)
            ide_sec_enable();
    } else if (dev->has_ide == 1) {
        ide_pri_disable();
        ide_set_base(0, (dev->regs[0x00] & 0x80) ? 0x170 : 0x1f0);
        ide_set_side(0, (dev->regs[0x00] & 0x80) ? 0x376 : 0x3f6);
        if (dev->regs[0x00] & 0x40)
            ide_pri_enable();
    }
}

static void
pc873xx_write(uint16_t port, uint8_t val, void *priv)
{
    pc873xx_t *dev = (pc873xx_t *) priv;
    uint8_t    index;
    uint8_t    valxor;

    index = (port & 1) ? 0 : 1;

    if (index) {
        dev->cur_reg = val & (dev->is_338 ? 0xff : 0x1f);
        dev->tries   = 0;
        return;
    } else {
        if (dev->tries) {
            valxor     = val ^ dev->regs[dev->cur_reg];
            dev->tries = 0;
            if (dev->is_338 && dev->locked) {
                pc873xx_log("PC87338: write %02X = %02X ignored, configuration locked\n", dev->cur_reg, val);
                return;
            }
            if ((dev->cur_reg <= dev->max_reg) && (dev->cur_reg != 8))
                dev->regs[dev->cur_reg] = val;
            else
                return;
        } else {
            dev->tries++;
            return;
        }
    }

    if (dev->cur_reg <= dev->max_reg)  switch (dev->cur_reg) {
        case 0x00:
            if (valxor & 0x01) {
                lpt_port_remove(dev->lpt);
                if ((val & 0x01) && !(dev->regs[0x02] & 0x01))
                    lpt_handler(dev);
            }
            if (valxor & 0x02) {
                serial_remove(dev->uart[0]);
                if ((val & 0x02) && !(dev->regs[0x02] & 0x01))
                    serial_handler(dev, 0);
            }
            if (valxor & 0x04) {
                serial_remove(dev->uart[1]);
                if ((val & 0x04) && !(dev->regs[0x02] & 0x01))
                    serial_handler(dev, 1);
            }
            if (valxor & 0x28) {
                fdc_remove(dev->fdc);
                if ((val & 0x08) && !(dev->regs[0x02] & 0x01))
                    fdc_set_base(dev->fdc, (val & 0x20) ? FDC_SECONDARY_ADDR : FDC_PRIMARY_ADDR);
            }
            if (dev->has_ide && (valxor & 0xc0))
                ide_handler(dev);
            break;
        case 0x01:
            if (valxor & 0x03) {
                lpt_port_remove(dev->lpt);
                if ((dev->regs[0x00] & 0x01) && !(dev->regs[0x02] & 0x01))
                    lpt_handler(dev);
            }
            if (valxor & 0xcc) {
                serial_remove(dev->uart[0]);
                if ((dev->regs[0x00] & 0x02) && !(dev->regs[0x02] & 0x01))
                    serial_handler(dev, 0);
            }
            if (valxor & 0xf0) {
                serial_remove(dev->uart[1]);
                if ((dev->regs[0x00] & 0x04) && !(dev->regs[0x02] & 0x01))
                    serial_handler(dev, 1);
            }
            break;
        case 0x02:
            if (valxor & 0x01) {
                lpt_port_remove(dev->lpt);
                serial_remove(dev->uart[0]);
                serial_remove(dev->uart[1]);
                fdc_remove(dev->fdc);

                if (!(val & 0x01)) {
                    if (dev->regs[0x00] & 0x01)
                        lpt_handler(dev);
                    if (dev->regs[0x00] & 0x02)
                        serial_handler(dev, 0);
                    if (dev->regs[0x00] & 0x04)
                        serial_handler(dev, 1);
                    if (dev->regs[0x00] & 0x08)
                        fdc_set_base(dev->fdc, (dev->regs[0x00] & 0x20) ? FDC_SECONDARY_ADDR : FDC_PRIMARY_ADDR);
                }
            }
            if (valxor & 0x88) {
                lpt_port_remove(dev->lpt);
                if ((dev->regs[0x00] & 0x01) && !(dev->regs[0x02] & 0x01))
                    lpt_handler(dev);
            }
            break;
        case 0x04:
            if (valxor & 0x05) {
                lpt_port_remove(dev->lpt);
                if ((dev->regs[0x00] & 0x01) && !(dev->regs[0x02] & 0x01))
                    lpt_handler(dev);
            }
            break;
        case 0x06:
            if (valxor & 0x08) {
                lpt_port_remove(dev->lpt);
                if ((dev->regs[0x00] & 0x01) && !(dev->regs[0x02] & 0x01))
                    lpt_handler(dev);
            }
            break;

        default:
            break;
    }

    if (!dev->is_338)
        return;

    pc873xx_log("PC87338: write %02X = %02X\n", dev->cur_reg, val);

    switch (dev->cur_reg) {
        case 0x02:
            /* Bit 6 locks every configuration register until reset [D]. */
            if (val & 0x40)
                dev->locked = 1;
            break;
        case 0x1b:
        case 0x1c:
        case 0x42:
        case 0x43:
        case 0x44:
        case 0x45:
        case 0x46:
        case 0x47:
            /* Plug and Play mode switch, interrupts or base addresses changed. */
            if (dev->regs[0x02] & 0x01)
                break;
            if (dev->cur_reg == 0x1b || dev->cur_reg == 0x42 || dev->cur_reg == 0x43) {
                lpt_port_remove(dev->lpt);
                if (dev->regs[0x00] & 0x01)
                    lpt_handler(dev);
            }
            if (dev->cur_reg == 0x1b || dev->cur_reg == 0x1c || dev->cur_reg == 0x44 || dev->cur_reg == 0x45) {
                serial_remove(dev->uart[0]);
                if (dev->regs[0x00] & 0x02)
                    serial_handler(dev, 0);
            }
            if (dev->cur_reg == 0x1b || dev->cur_reg == 0x1c || dev->cur_reg == 0x46 || dev->cur_reg == 0x47) {
                serial_remove(dev->uart[1]);
                if (dev->regs[0x00] & 0x04)
                    serial_handler(dev, 1);
            }
            break;
        case 0x4a:
        case 0x4b:
            /* SBAL/SBAH would move the INDEX/DATA pair; not modelled. */
            pc873xx_log("PC87338: relocation of the configuration port (%02X = %02X) not emulated\n",
                        dev->cur_reg, val);
            break;
        case 0x51:
            /* CLK: bit 3 (multiplier clock valid) follows bit 2 (enable) at once [D, I]. */
            dev->regs[0x51] = (val & 0x07) | ((val & 0x04) ? 0x08 : 0x00);
            break;
        default:
            break;
    }
}

uint8_t
pc873xx_read(uint16_t port, void *priv)
{
    pc873xx_t *dev = (pc873xx_t *) priv;
    uint8_t    ret = 0xff;
    uint8_t    index;

    index = (port & 1) ? 0 : 1;

    if (index) {
        if (dev->tries == 0xff) {
            ret = 0x88;
            dev->tries = 0xfe;
        } else if (dev->tries == 0xfe) {
            ret = 0x00;
            dev->tries = 0;
        } else {
            ret        = dev->cur_reg & (dev->is_338 ? 0xff : 0x1f);
            dev->tries = 0;
        }
    } else {
        if (dev->cur_reg == 8)
            ret = dev->is_338 ? 0xb0 : 0x10; /* PC87338 SID B0h, revision bits unknown */
        else if (dev->is_338 && (dev->cur_reg <= dev->max_reg))
            ret = dev->regs[dev->cur_reg];
        else if (!dev->is_338 && (dev->cur_reg < 14))
            ret = dev->regs[dev->cur_reg];
    }

    return ret;
}

static void
pc873xx_reset(pc873xx_t *dev)
{
    memset(dev->regs, 0, dev->is_338 ? sizeof(dev->regs) : 15);
    dev->tries  = 0xff;
    dev->locked = 0;

    if (dev->is_338) {
        /* PC87338 [D, table 6 and 2.3]: every function off after reset, the
           BIOS enables each one. */
        dev->regs[0x00] = 0x00;
        dev->regs[0x01] = 0x10;
        dev->regs[0x03] = 0x01;
        dev->regs[0x08] = 0xb0;
        dev->regs[0x09] = 0xc0;
        dev->regs[0x41] = 0x30;
        dev->regs[0x4a] = 0x2e;
        dev->regs[0x4b] = 0x00;
    } else {
        dev->regs[0x00] = dev->fdc_on ? 0x4f : 0x07;
        if (dev->has_ide == 2)
            dev->regs[0x00] |= 0x80;
        dev->regs[0x01] = 0x10;
        dev->regs[0x03] = 0x01;
        dev->regs[0x05] = 0x0D;
        dev->regs[0x08] = 0x70;
    }

    /*
        0 = 360 rpm @ 500 kbps for 3.5"
        1 = Default, 300 rpm @ 500, 300, 250, 1000 kbps for 3.5"
    */
    lpt_port_remove(dev->lpt);
    lpt_handler(dev);
    serial_remove(dev->uart[0]);
    serial_remove(dev->uart[1]);
    serial_handler(dev, 0);
    serial_handler(dev, 1);
    fdc_reset(dev->fdc);
    fdc_remove(dev->fdc);
    if ((dev->regs[0x00] & 0x08) && !(dev->regs[0x02] & 0x01))
        fdc_set_base(dev->fdc, (dev->regs[0x00] & 0x20) ? FDC_SECONDARY_ADDR : FDC_PRIMARY_ADDR);

    if (dev->has_ide)
        ide_handler(dev);
}

static void
pc873xx_close(void *priv)
{
    pc873xx_t *dev = (pc873xx_t *) priv;

    free(dev);
}

static void *
pc873xx_init(const device_t *info)
{
    pc873xx_t *dev = (pc873xx_t *) calloc(1, sizeof(pc873xx_t));

    if (info->local & PCX73XX_DENSEL_LOW)
        dev->fdc = device_add_params(&fdc_at_nsc_device, (void *) (FDC_FLAG_PNP | FDC_FLAG_DENSEL_INVERT));
    else
        dev->fdc = device_add_params(&fdc_at_nsc_device, (void *) FDC_FLAG_PNP);

    dev->uart[0] = device_add_inst(&ns16550_device, 1);
    dev->uart[1] = device_add_inst(&ns16550_device, 2);

    dev->lpt = device_add_inst(&lpt_port_device, 1);
    lpt_set_cnfgb_readout(dev->lpt, 0x08);

    dev->is_338  = !!(info->local & PC87338);
    dev->is_332  = !!(info->local & PC87332) || dev->is_338;
    dev->max_reg = dev->is_338 ? 0x52 : (dev->is_332 ? 0x08 : 0x02);

    dev->has_ide = info->local & (PCX73XX_IDE_PRI | PCX73XX_IDE_SEC);
    dev->fdc_on  = !!(info->local & PCX73XX_FDC_ON);

    dev->baddr   = (info->local & PCX730X_BADDR) >> PCX730X_BADDR_SHIFT;
    pc873xx_reset(dev);

    switch (dev->baddr) {
        default:
        case 0x00:
            dev->base_addr = 0x0398;
            break;
        case 0x01:
            dev->base_addr = 0x026e;
            break;
        case 0x02:
            dev->base_addr = 0x015c;
            break;
        case 0x03:
            /* Our PC87332 machine use this unless otherwise specified. */
            dev->base_addr = 0x002e;
            break;
    }

    io_sethandler(dev->base_addr, 0x0002,
                  pc873xx_read, NULL, NULL, pc873xx_write, NULL, NULL, dev);

    return dev;
}

const device_t pc873xx_device = {
    .name          = "National Semiconductor PC873xx Super I/O",
    .internal_name = "pc873xx",
    .flags         = 0,
    .local         = 0x00,
    .init          = pc873xx_init,
    .close         = pc873xx_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
