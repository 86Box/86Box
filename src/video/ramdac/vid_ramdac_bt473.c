/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Brooktree Bt473 true-color RAMDAC, adapted
 *          from the Bt481 RAMDAC emulation.
 *
 *          Literature: Brooktree Bt473 data sheet, L473001 Rev. I
 *          (cited as "BT p. <printed> / PDF <page>").
 *
 * Authors: TheCollector1995.
 *          skiretic
 *
 *          Copyright 2024 TheCollector1995.
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/plat_unused.h>

typedef struct bt473_ramdac_t {
    uint8_t command;
    PALETTE overlay;
} bt473_ramdac_t;

#ifdef ENABLE_BT473_LOG
int bt473_do_log = ENABLE_BT473_LOG;

static void
bt473_log(const char *fmt, ...)
{
    va_list ap;

    if (bt473_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define bt473_log(fmt, ...)
#endif

/* RS1-RS0 come from addr & 3 in the VGA port order (3C8h = 0, 3C9h = 1,
   3C6h = 2, 3C7h = 3), which is the order of the Bt473's own select
   inputs (BT Table 1, p. 4-46 / PDF 2).

   The chip has one address register for the palette RAM and the overlay
   registers, and one modulo-3 counter for the red, green and blue cycles
   (BT Table 2, p. 4-47 / PDF 3). Both live in svga (dac_addr, dac_pos),
   so the palette and the overlay paths below share them, the same way
   the chip does. In 6-bit mode D6 and D7 are ignored on writes and read
   as zero (BT p. 4-47 / PDF 3).

   The palette RAM and the DACs are 8 bits wide in both modes; CR4 only
   sets how many bits the MPU moves. svga is kept in 8-bit mode and the
   palette is stored as the DACs see it. */
void
bt473_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga)
{
    bt473_ramdac_t *ramdac = (bt473_ramdac_t *) priv;
    uint8_t         rs     = (addr & 0x03) | ((!!rs2) << 2);
    int             index;

    switch (rs) {
        case 0x01: /* color palette RAM */
            /* 6-bit data goes to the 6 MSBs with the 2 LSBs zero, at write
               time (BT p. 4-47 / PDF 3, CR4 p. 4-53 / PDF 9). */
            if (!(ramdac->command & 0x10))
                val = (val & 0x3f) << 2;
            svga_out(addr, val, svga);
            break;

        case 0x00: /* address register, RAM write mode */
        case 0x02: /* pixel read mask */
        case 0x03: /* address register, RAM read mode */
            svga_out(addr, val, svga);
            break;

        case 0x04: /* address register, overlay write mode */
        case 0x07: /* address register, overlay read mode */
            svga->dac_pos  = 0;
            svga->dac_addr = (val + (rs == 0x07)) & 0xff;
            break;

        case 0x05: /* overlay registers; ADDR4-7 are ignored here */
            /* The overlay registers are 8 bits wide. In 6-bit mode D5-D0
               are the 6 MSBs and the 2 LSBs are zero (BT p. 4-47 / PDF 3),
               so the registers are kept as the DAC sees them. */
            if (!(ramdac->command & 0x10))
                val = (val & 0x3f) << 2;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_r = val;
                    svga->dac_pos++;
                    break;
                case 1:
                    svga->dac_g = val;
                    svga->dac_pos++;
                    break;
                case 2:
                    /* Overlay color 0 is reserved (BT Table 2, p. 4-47 /
                       PDF 3). */
                    index = svga->dac_addr & 0x0f;
                    if (index) {
                        ramdac->overlay[index].r = svga->dac_r;
                        ramdac->overlay[index].g = svga->dac_g;
                        ramdac->overlay[index].b = val;
                    }
                    svga->dac_pos  = 0;
                    svga->dac_addr = (svga->dac_addr + 1) & 0xff;
                    break;

                default:
                    break;
            }
            break;

        case 0x06: /* command register (BT p. 4-53 / PDF 9) */
            ramdac->command = val;
            bt473_log("Bt473: command = %02X\n", val);
            /* CR4 selects 8-bit (1) or 6-bit (0) MPU color data; the
               colors already loaded keep their 8 bits. */
            svga->fullchange = svga->monitor->mon_changeframecount;
            break;

        default:
            break;
    }
}

uint8_t
bt473_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga)
{
    const bt473_ramdac_t *ramdac = (bt473_ramdac_t *) priv;
    uint8_t               rs     = (addr & 0x03) | ((!!rs2) << 2);
    uint8_t               temp   = 0xff;
    int                   index;

    switch (rs) {
        case 0x00:
        case 0x03:
        case 0x04:
        case 0x07:
            /* Every address select reads the address register, without
               changing it or the read/write mode (BT p. 4-47 / PDF 3). */
            temp = svga->dac_addr;
            break;

        case 0x01:
            /* 6-bit reads return the 6 MSBs (BT p. 4-47 / PDF 3). */
            temp = svga_in(addr, svga);
            if (!(ramdac->command & 0x10))
                temp >>= 2;
            break;

        case 0x02:
            temp = svga_in(addr, svga);
            break;

        case 0x05:
            index = (svga->dac_addr - 1) & 0x0f;
            switch (svga->dac_pos) {
                case 0:
                    temp = ramdac->overlay[index].r;
                    svga->dac_pos++;
                    break;
                case 1:
                    temp = ramdac->overlay[index].g;
                    svga->dac_pos++;
                    break;
                case 2:
                    temp           = ramdac->overlay[index].b;
                    svga->dac_pos  = 0;
                    svga->dac_addr = (svga->dac_addr + 1) & 0xff;
                    break;

                default:
                    break;
            }
            if (!(ramdac->command & 0x10))
                temp >>= 2;
            break;

        case 0x06:
            temp = ramdac->command;
            break;

        default:
            break;
    }

    return temp;
}

uint8_t
bt473_ramdac_get_command(void *priv)
{
    const bt473_ramdac_t *ramdac = (bt473_ramdac_t *) priv;

    return ramdac->command;
}

/* Overlay color 1-15 as it reaches the DACs, for the board's renderer.
   OL3-OL0 = 0 selects no overlay, so index 0 is not a color. */
uint32_t
bt473_ramdac_get_overlay(void *priv, int index)
{
    const bt473_ramdac_t *ramdac = (bt473_ramdac_t *) priv;

    index &= 0x0f;
    return makecol32(ramdac->overlay[index].r, ramdac->overlay[index].g, ramdac->overlay[index].b);
}

static void *
bt473_ramdac_init(UNUSED(const device_t *info))
{
    /* The command and read mask registers are not initialized at power-up
       (BT p. 4-50 / PDF 6, p. 4-53 / PDF 9); the host sets both before it
       turns the display on. Zero here starts the MPU port in 6-bit mode. */
    bt473_ramdac_t *ramdac = (bt473_ramdac_t *) calloc(1, sizeof(bt473_ramdac_t));

    return ramdac;
}

static void
bt473_ramdac_close(void *priv)
{
    bt473_ramdac_t *ramdac = (bt473_ramdac_t *) priv;

    if (ramdac)
        free(ramdac);
}

const device_t bt473_ramdac_device = {
    .name          = "Brooktree Bt473 RAMDAC",
    .internal_name = "bt473_ramdac",
    .flags         = 0,
    .local         = 0,
    .init          = bt473_ramdac_init,
    .close         = bt473_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
