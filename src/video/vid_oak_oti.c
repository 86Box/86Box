/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Oak OTI037C/67/077 emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2018 Miran Grca.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/plat_unused.h>
#include "cpu.h"

#define BIOS_037C_PATH        "roms/video/oti/bios.bin"
#define BIOS_067_AMA932J_PATH "roms/machines/ama932j/OTI067.BIN"
#define BIOS_067_M300_08_PATH "roms/machines/m30008/EVC_BIOS.ROM"
#define BIOS_067_M300_15_PATH "roms/machines/m30015/EVC_BIOS.ROM"
#define BIOS_077_PATH         "roms/video/oti/oti077.vbi"
#define BIOS_077_ACER100T_PATH "roms/machines/acer100t/oti077_acer100t.BIN"
#define BIOS_077_PCS44C_PATH  "roms/machines/pcs44c/V032004G.25"
#define BIOS_077_PB400_PATH   "roms/machines/pb400/PB_400_SYSTEM_VGA_BIOS.BIN"

enum {
    OTI_037C         = 0,
    OTI_037_PBL300SX = 1,
    OTI_067          = 2,
    OTI_067_AMA932J  = 3,
    OTI_067_M300     = 4,
    OTI_077          = 5,
    OTI_077_ACER100T = 6,
    OTI_077_PCS44C   = 7,
    OTI_077_PB400    = 8
};

typedef struct {
    svga_t svga;

    rom_t bios_rom;

    int     index;
    int     en_map;
    uint8_t regs[32];

    uint8_t chip_id;
    uint8_t pos;
    uint8_t enable_register;
    uint8_t dipswitch_val;

    uint32_t vram_size;
    uint32_t vram_mask;
} oti_t;

static video_timings_t timing_oti = { .type = VIDEO_ISA, .write_b = 6, .write_w = 8, .write_l = 16, .read_b = 6, .read_w = 8, .read_l = 16 };

/* Chip version in bits 5-7 of 3DEh: 0 = OTI-037C, 2 = OTI-067, 5 = OTI-077. */
static uint8_t
oti_chip_version(const oti_t *oti)
{
    switch (oti->chip_id) {
        case OTI_067:
        case OTI_067_AMA932J:
        case OTI_067_M300:
            return 2;

        case OTI_077:
        case OTI_077_ACER100T:
        case OTI_077_PCS44C:
        case OTI_077_PB400:
            return 5;

        default:
            return 0;
    }
}

/*
   The extended index register of the OTI-037C, 067 and 077 is only 5 bits
   wide, and of its 32 indices, 00h-08h and 17h-1Fh only exist from the
   OTI-083/087 on, which also widen the index to 8 bits: on these chips,
   index 23h (the 087's Extended Read Segment) is index 03h, and it must not
   hold a value, or software that tests it (SciTech Display Doctor, VGADOC's
   WHATVGA) takes the chip for an OTI-087. The exceptions are index 00h on
   the OTI-037C, which its BIOS checks for 08h during POST, and the scratch
   registers 09h and 0Ah on the OTI-067 and 077, which Oak's own VESA BIOS
   extensions for them save and restore.
 */
static int
oti_ext_reg_present(const oti_t *oti, uint8_t idx)
{
    if (idx == 0x00)
        return !oti->chip_id;

    if ((idx == 0x09) || (idx == 0x0a))
        return !!oti->chip_id;

    return (idx >= 0x0b) && (idx <= 0x16);
}

/*
   The display start address, with its bits 16 and 17 from the extended
   overflow registers. In the packed 256-colour modes (index 0Dh bits 4-3 =
   01b), the CRT controller counts in units twice as large, so the start
   address is doubled along with the offset: UniVBE's display pages there are
   4000h apart for 128 kB.
 */
/*
   Index 0Dh bits 4-3 select the display mode, 01b being packed 256 colours.
   Bit 2 is not part of it: the BIOSes set it in the 16-colour modes of the
   256 kB boards (mode 52h), which then showed every other line twice.
 */
static int
oti_packed_mode(const oti_t *oti)
{
    return (oti->regs[0x0d] & 0x18) == 0x08;
}

static void
oti_set_start_address(svga_t *svga, const oti_t *oti)
{
    svga->memaddr_latch = ((svga->crtc[0x0c] << 8) | svga->crtc[0x0d]) + ((svga->crtc[0x08] & 0x60) >> 5);

    if (oti->chip_id > 0) {
        if (oti->regs[0x14] & 0x08)
            svga->memaddr_latch |= 0x10000;
        if (oti->regs[0x16] & 0x08)
            svga->memaddr_latch |= 0x20000;
    }

    if (oti_packed_mode(oti))
        svga->memaddr_latch <<= 1;
}

static void
oti_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;
    uint8_t old;
    uint8_t idx;
    uint8_t enable;

    if (!oti->chip_id && !(oti->enable_register & 1) && (addr != 0x3c3))
        return;

    if (((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && (addr < 0x3de)) &&
        !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c3:
            if (!oti->chip_id) {
                oti->enable_register = val & 1;
                if ((val & 0x01) && oti->en_map)
                    mem_mapping_enable(&svga->mapping);
                else if (!(val & 0x01)) {
                    oti->en_map = svga->mapping.enable;
                    mem_mapping_disable(&svga->mapping);
                }
                return;
            }
            svga_out(addr, val, svga);
            return;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if ((oti->chip_id == OTI_077) || (oti->chip_id == OTI_077_ACER100T) ||
                (oti->chip_id == OTI_077_PCS44C) || (oti->chip_id == OTI_077_PB400))
                sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
            else
                svga_out(addr, val, svga);
            return;

        case 0x3d4:
            if (oti->chip_id)
                svga->crtcreg = val & 0x3f;
            else
                svga->crtcreg = val; /* FIXME: The BIOS wants to set the test bit? */
            return;

        case 0x3d5:
            if (oti->chip_id && (svga->crtcreg & 0x20))
                return;
            idx = svga->crtcreg;
            if (!oti->chip_id)
                idx &= 0x1f;
            if ((idx < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((idx == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old             = svga->crtc[idx];
            svga->crtc[idx] = val;
            if (old != val) {
                if ((idx < 0x0e) || (idx > 0x10)) {
                    if (idx == 0x0c || idx == 0x0d) {
                        svga->fullchange = 3;
                        oti_set_start_address(svga, oti);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        case 0x3de:
            if (oti->chip_id)
                oti->index = val & 0x1f;
            else
                oti->index = val;
            return;

        case 0x3df:
            idx = oti->index;
            if (!oti->chip_id)
                idx &= 0x1f;
            if (!oti_ext_reg_present(oti, idx))
                return;
            oti->regs[idx] = val;
            switch (idx) {
                case 0xD:
                    if (oti->chip_id == OTI_067) {
                        svga->vram_display_mask = (val & 0x0c) ? oti->vram_mask : 0x3ffff;
                        if (!(val & 0x80))
                            svga->vram_display_mask = 0x3ffff;

                        if ((val & 0x80) && oti->vram_size == 256)
                            mem_mapping_disable(&svga->mapping);
                        else
                            mem_mapping_enable(&svga->mapping);
                    } else if ((oti->chip_id == OTI_077) || (oti->chip_id == OTI_077_ACER100T) ||
                               (oti->chip_id == OTI_077_PCS44C) || (oti->chip_id == OTI_077_PB400)) {
                        svga->vram_display_mask = (val & 0x0c) ? oti->vram_mask : 0x3ffff;

                        switch ((val & 0xc0) >> 6) {
                            default:
                            case 0x00: /* 256 kB of memory */
                                enable = (oti->vram_size >= 256);
                                if (val & 0x0c)
                                    svga->vram_display_mask = MIN(oti->vram_mask, 0x3ffff);
                                break;
                            case 0x01: /* 1 MB of memory */
                            case 0x03:
                                enable = (oti->vram_size >= 1024);
                                if (val & 0x0c)
                                    svga->vram_display_mask = MIN(oti->vram_mask, 0xfffff);
                                break;
                            case 0x02: /* 512 kB of memory */
                                enable = (oti->vram_size >= 512);
                                if (val & 0x0c)
                                    svga->vram_display_mask = MIN(oti->vram_mask, 0x7ffff);
                                break;
                        }

                        if (enable)
                            mem_mapping_enable(&svga->mapping);
                        else
                            mem_mapping_disable(&svga->mapping);
                    } else {
                        if (val & 0x80)
                            mem_mapping_disable(&svga->mapping);
                        else
                            mem_mapping_enable(&svga->mapping);
                    }
                    break;

                case 0x0e:
                case 0x14:
                case 0x16:
                    svga_recalctimings(svga);
                    break;

                case 0x11:
                    svga->read_bank  = (val & 0xf) * 65536;
                    svga->write_bank = (val >> 4) * 65536;
                    break;

                default:
                    break;
            }
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
oti_in(uint16_t addr, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;
    uint8_t idx;
    uint8_t temp;

    if (!oti->chip_id && !(oti->enable_register & 1) && (addr != 0x3C3))
        return 0xff;

    if ((((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && addr < 0x3de) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x50)
                temp = 0;
            else
                temp = 0x10;
            break;

        case 0x3c3:
            if (oti->chip_id)
                temp = svga_in(addr, svga);
            else
                temp = oti->enable_register;
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if ((oti->chip_id == OTI_077) || (oti->chip_id == OTI_077_ACER100T) ||
                (oti->chip_id == OTI_077_PCS44C) || (oti->chip_id == OTI_077_PB400))
                temp = sc1148x_ramdac_in(addr, 0, svga->ramdac, svga);
            else
                temp = svga_in(addr, svga);
            break;

        case 0x3CF:
            temp = svga->gdcreg[svga->gdcaddr & 0xf];
            break;

        case 0x3d4:
            temp = svga->crtcreg;
            break;

        case 0x3d5:
            if (oti->chip_id) {
                if (svga->crtcreg & 0x20)
                    temp = 0xff;
                else
                    temp = svga->crtc[svga->crtcreg];
            } else
                temp = svga->crtc[svga->crtcreg & 0x1f];
            break;

        case 0x3da:
            if (oti->chip_id) {
                temp = svga_in(addr, svga);
                break;
            }

            svga_3da_delay(svga);
            svga->attrff = 0;
            /*
               The OTI-037C BIOS waits for bits 0 and 3 in 0x3da to go low, then reads 0x3da again
               and expects the diagnostic bits to equal the current border colour. As I understand
               it, the 0x3da active enable status does not include the border time, so this may be
               an area where OTI-037C is not entirely VGA compatible.
             */
            svga->cgastat &= ~0x30;
            /* copy color diagnostic info from the overscan color register */
            switch (svga->attrregs[0x12] & 0x30) {
                case 0x00: /* P0 and P2 */
                    if (svga->attrregs[0x11] & 0x01)
                        svga->cgastat |= 0x10;
                    if (svga->attrregs[0x11] & 0x04)
                        svga->cgastat |= 0x20;
                    break;
                case 0x10: /* P4 and P5 */
                    if (svga->attrregs[0x11] & 0x10)
                        svga->cgastat |= 0x10;
                    if (svga->attrregs[0x11] & 0x20)
                        svga->cgastat |= 0x20;
                    break;
                case 0x20: /* P1 and P3 */
                    if (svga->attrregs[0x11] & 0x02)
                        svga->cgastat |= 0x10;
                    if (svga->attrregs[0x11] & 0x08)
                        svga->cgastat |= 0x20;
                    break;
                case 0x30: /* P6 and P7 */
                    if (svga->attrregs[0x11] & 0x40)
                        svga->cgastat |= 0x10;
                    if (svga->attrregs[0x11] & 0x80)
                        svga->cgastat |= 0x20;
                    break;

                default:
                    break;
            }
            temp = svga->cgastat;
            break;

        case 0x3de:
            temp = (oti->index & 0x1f) | (oti_chip_version(oti) << 5);
            break;

        case 0x3df:
            idx = oti->index;
            if (!oti->chip_id)
                idx &= 0x1f;
            if (!oti_ext_reg_present(oti, idx))
                temp = 0xff;
            else if (idx == 0x10)
                temp = oti->dipswitch_val;
            else
                temp = oti->regs[idx];
            break;

        default:
            temp = svga_in(addr, svga);
            break;
    }

    return temp;
}

static void
oti_pos_out(UNUSED(uint16_t addr), uint8_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if ((val ^ oti->pos) & 8) {
        if (val & 8) {
            if (!(oti->svga.miscout & 0x01))
                io_sethandler(0x03a0, 32, oti_in, NULL, NULL,
                              oti_out, NULL, NULL, oti);
            io_sethandler(0x03c0, 32, oti_in, NULL, NULL,
                          oti_out, NULL, NULL, oti);
        } else
            io_removehandler(0x03a0, 64, oti_in, NULL, NULL,
                             oti_out, NULL, NULL, oti);
    }

    oti->pos = val;
}

static uint8_t
oti_pos_in(UNUSED(uint16_t addr), void *priv)
{
    const oti_t *oti = (oti_t *) priv;

    return (oti->pos);
}

static float
oti068_getclock(int clock)
{
    float ret = 0.0;

    switch (clock) {
        default:
        case 0:
            ret = 25175000.0;
            break;
        case 1:
            ret = 28322000.0;
            break;
        case 2:
            ret = 65000000.0;
            break;
        case 3:
            ret = 44900000.0;
            break;
        case 4:
            ret = 28322000.0;
            break;
        case 5:
            ret = 36000000.0;
            break;
        case 6:
            ret = 40000000.0;
            break;
        case 7:
            ret = 36000000.0;
            break;
    }

    return ret;
}

static void
oti_recalctimings(svga_t *svga)
{
    const oti_t *oti     = (oti_t *) svga->priv;
    int          clk_sel = ((svga->miscout >> 2) & 3) | ((oti->regs[0x0d] & 0x20) >> 3);

    svga->clock = (cpuclock * (double) (1ULL << 32)) / oti068_getclock(clk_sel);

    oti_set_start_address(svga, oti);

    if (oti->chip_id > 0) {
        if (oti->regs[0x14] & 0x01)
            svga->vtotal += 0x400;
        if (oti->regs[0x14] & 0x02)
            svga->dispend += 0x400;
        if (oti->regs[0x14] & 0x04)
            svga->vsyncstart += 0x400;

        svga->interlace = !!(oti->regs[0x14] & 0x80);

        if (!svga->scrblank && svga->attr_palette_enable) {
            if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1))
                svga->interlace = 0;
        }

        if (oti->regs[0x0e] & 0x80) {
            svga->write_bank = 0;
            svga->read_bank = 0;
        }
    }

    if (oti_packed_mode(oti))
        svga->rowoffset <<= 1;

    if (svga->bpp == 16) {
        svga->render = svga_render_16bpp_highres;
        svga->hdisp >>= 1;
        svga->dots_per_clock /= 2;
    } else if (svga->bpp == 15) {
        svga->render = svga_render_15bpp_highres;
        svga->hdisp >>= 1;
        svga->dots_per_clock /= 2;
    } else if ((svga->render == svga_render_8bpp_highres) && (svga->seqregs[1] & 0x08)) {
        /*
           The half dot clock also applies to the packed 256-colour modes,
           which then show each byte as two pixels: UniVBE's 320 pixel wide
           256-colour modes on the OTI-077 are its 640 pixel wide ones with
           it set.
         */
        svga->render = svga_render_8bpp_lowres;
    }
}

static void *
oti_init(const device_t *info)
{
    oti_t      *oti   = calloc(1, sizeof(oti_t));
    const char *romfn = NULL;

    oti->chip_id = info->local;

    oti->dipswitch_val = 0x18;

    switch (oti->chip_id) {
        case OTI_037C:
            romfn          = BIOS_037C_PATH;
            oti->vram_size = 256;
            oti->regs[0]   = 0x08; /* FIXME: The BIOS wants to read this at index 0? This index is undocumented. */
            break;

        case OTI_037_PBL300SX:
            romfn          = NULL;
            oti->chip_id   = 0;
            oti->vram_size = 256;
            oti->regs[0]   = 0x08; /* FIXME: The BIOS wants to read this at index 0? This index is undocumented. */
            break;

        case OTI_067_AMA932J:
            romfn          = BIOS_067_AMA932J_PATH;
            oti->chip_id   = 2;
            oti->vram_size = device_get_config_int("memory");
            oti->dipswitch_val |= 0x20;
            oti->pos = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;

        case OTI_067_M300:
            if (rom_present(BIOS_067_M300_15_PATH))
                romfn = BIOS_067_M300_15_PATH;
            else
                romfn = BIOS_067_M300_08_PATH;
            oti->vram_size = device_get_config_int("memory");
            oti->pos       = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;

        case OTI_067:
        case OTI_077:
            romfn          = BIOS_077_PATH;
            oti->vram_size = device_get_config_int("memory");
            oti->pos       = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;
        case OTI_077_ACER100T:
            romfn          = BIOS_077_ACER100T_PATH;
            oti->vram_size = device_get_config_int("memory");
            oti->pos = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;
        case OTI_077_PCS44C:
            romfn          = BIOS_077_PCS44C_PATH;
            oti->vram_size = device_get_config_int("memory");
            oti->pos = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;
        case OTI_077_PB400:
            romfn          = NULL;
            oti->vram_size = device_get_config_int("memory");
            oti->pos = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;

        default:
            break;
    }

    if (romfn != NULL)
        rom_init(&oti->bios_rom, romfn,
                 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

    oti->vram_mask = (oti->vram_size << 10) - 1;

    if (oti->chip_id == OTI_077_ACER100T) {
        /*
           josephillips: Required to show all BIOS
           information on Acer 100T only
        */
        video_inform_card(&oti->svga.timing, &timing_oti, 0x1, video_monitor_pending);
    } else
        video_inform_card(&oti->svga.timing, &timing_oti, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    svga_init(info, &oti->svga, oti, oti->vram_size << 10,
              oti_recalctimings, oti_in, oti_out, NULL, NULL);

    if ((oti->chip_id == OTI_077) || (oti->chip_id == OTI_077_ACER100T) ||
        (oti->chip_id == OTI_077_PCS44C) || (oti->chip_id == OTI_077_PB400))
        oti->svga.ramdac = device_add(&sc11487_ramdac_device); /*Actually a 82c487, probably a clone.*/

    io_sethandler(0x03a0, 64,
                  oti_in, NULL, NULL, oti_out, NULL, NULL, oti);

    oti->svga.miscout       = 0;
    oti->svga.packed_chain4 = 1;

    return oti;
}

static void
oti_close(void *priv)
{
    oti_t *oti = (oti_t *) priv;

    svga_close(&oti->svga);

    free(oti);
}

static void
oti_speed_changed(void *priv)
{
    oti_t *oti = (oti_t *) priv;

    svga_recalctimings(&oti->svga);
}

static void
oti_force_redraw(void *priv)
{
    oti_t *oti = (oti_t *) priv;

    oti->svga.fullchange = oti->svga.monitor->mon_changeframecount;
}

static int
oti037c_available(void)
{
    return (rom_present(BIOS_037C_PATH));
}

static int
oti067_ama932j_available(void)
{
    return (rom_present(BIOS_067_AMA932J_PATH));
}

static int
oti077_acer100t_available(void)
{
    return (rom_present(BIOS_077_ACER100T_PATH));
}

static int
oti077_pcs44c_available(void)
{
    return (rom_present(BIOS_077_PCS44C_PATH));
}

static int
oti077_pb400_available(void)
{
    return (rom_present(BIOS_077_PB400_PATH));
}

static int
oti067_077_available(void)
{
    return (rom_present(BIOS_077_PATH));
}

static int
oti067_m300_available(void)
{
    if (rom_present(BIOS_067_M300_15_PATH))
        return (rom_present(BIOS_067_M300_15_PATH));
    else
        return (rom_present(BIOS_067_M300_08_PATH));
}

// clang-format off
static const device_config_t oti067_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value = 256 },
            { .description = "512 KB", .value = 512 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t oti067_ama932j_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 256,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value = 256 },
            { .description = "512 KB", .value = 512 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t oti077_acer100t_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t oti077_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1024,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t oti037c_device = {
    .name          = "Oak OTI-037C",
    .internal_name = "oti037c",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti037c_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = NULL
};

const device_t oti037_pbl300sx_device = {
    .name          = "Oak OTI-037 On-Board (Packard Bell PB300/PB320)",
    .internal_name = "oti037_pbl300sx",
    .flags         = DEVICE_ISA,
    .local         = 1,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Packard Bell PB300/PB320",
    .config        = NULL
};

const device_t oti067_device = {
    .name          = "Oak OTI-067",
    .internal_name = "oti067",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = 2,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti067_077_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = oti067_config
};

const device_t oti067_ama932j_device = {
    .name          = "Oak OTI-067 On-Board (Arche AMA-932J)",
    .internal_name = "oti067_ama932j",
    .flags         = DEVICE_ISA,
    .local         = 3,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti067_ama932j_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Arche AMA-932J",
    .config        = oti067_ama932j_config
};

const device_t oti067_m300_device = {
    .name          = "Oak OTI-067 On-Board (Olivetti M300-08/15)",
    .internal_name = "oti067_m300",
    .flags         = DEVICE_ISA,
    .local         = 4,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti067_m300_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Olivetti M300-08/15",
    .config        = oti067_config
};

const device_t oti077_device = {
    .name          = "Oak OTI-077",
    .internal_name = "oti077",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = 5,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti067_077_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = oti077_config
};

const device_t oti077_acer100t_device = {
    .name          = "Oak OTI-077 On-Board (Acer 100T)",
    .internal_name = "oti077_acer100t",
    .flags         = DEVICE_ISA,
    .local         = 6,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti077_acer100t_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Acer 100T",
    .config        = oti077_acer100t_config
};
const device_t oti077_pcs44c_device = {
    .name          = "Oak OTI-077 On-Board (Olivetti PCS 44/C)",
    .internal_name = "oti077_pcs44c",
    .flags         = DEVICE_ISA,
    .local         = 7,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti077_pcs44c_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Olivetti PCS 44/C",
    .config        = oti077_acer100t_config
};

const device_t oti077_pb400_device = {
    .name          = "Oak OTI-077 On-Board (Packard Bell PB400)",
    .internal_name = "oti077_pb400",
    .flags         = DEVICE_ISA,
    .local         = 8,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti077_pb400_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = oti077_acer100t_config
};
