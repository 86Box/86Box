/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          IBM VGA emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2018 Miran Grca.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_8514a.h>
#include <86box/vid_xga.h>
#include <86box/vid_svga.h>
#include <86box/vid_vga.h>
#include <86box/plat_unused.h>
#include "cpu.h"

video_timings_t        timing_vga = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };

static video_timings_t timing_ps1_svga_isa = { .type = VIDEO_ISA, .write_b = 6, .write_w = 8, .write_l = 16, .read_b = 6, .read_w = 8, .read_l = 16 };
static video_timings_t timing_ps1_svga_mca = { .type = VIDEO_MCA, .write_b = 6, .write_w = 8, .write_l = 16, .read_b = 6, .read_w = 8, .read_l = 16 };

extern void    vga_disable(void *p, uint16_t port);
extern void    vga_enable(void *p, uint16_t port);

/* The bits that exist in the registers of the IBM VGA (PS/2 Model 30 286); the
   others read 0. */
static const uint8_t ibm_seq_bits[8]   = { 0x03, 0x3f, 0x0f, 0x3f, 0x0e };
static const uint8_t ibm_gdc_bits[16]  = { 0x0f, 0x0f, 0x0f, 0x1f, 0xf3, 0xfb, 0x0f, 0x0f, 0xff };
static const uint8_t ibm_attr_bits[32] = { 0x3f, 0x3f, 0x3f, 0x3f, 0x3f, 0x3f, 0x3f, 0x3f,
                                           0x3f, 0x3f, 0x3f, 0x3f, 0x3f, 0x3f, 0x3f, 0x3f,
                                           0xef, 0xff, 0x3f, 0x0f, 0x0f };

static uint8_t
vga_ibm_crtc_bits(uint8_t index)
{
    switch (index) {
        case 0x08:
        case 0x0b:
        case 0x14:
            return 0x7f;
        case 0x0a:
            return 0x3f;
        case 0x17:
            return 0xef;
        default:
            return 0xff;
    }
}

/* The vertical retrace interrupt of the onboard VGAs, IRQ 2 of the bus. It was
   requested at the end of the display if CRTC 11h enabled it by then. Enabling
   it later set bit 7 of 3C2h but made no request, nor did the frames after
   that until it had been cleared, and a request stayed in the interrupt
   controller when the VGA was cleared (PS/2 Model 30 286). On Micro Channel the
   line is level sensitive, and is released then. */
static void
ps1vga_vert_int_update(svga_t *svga)
{
    vga_t *vga = (vga_t *) svga->priv;

    /* Called at every event, of which only the first after it is cleared counts. */
    if (vga->irq_latched)
        return;
    vga->irq_latched = 1;

    if (!svga_vert_int_active(svga))
        return;

    if (svga->info->flags & DEVICE_MCA)
        picintlevel(1 << 2, &vga->irq_state);
    else
        picint(1 << 2);
}

static void
ps1vga_vert_int_crtc_write(vga_t *vga)
{
    svga_t *svga = &vga->svga;

    if (!(svga->crtc[0x11] & 0x10)) {
        svga->vert_int   = 0;
        vga->irq_latched = 0;
    }

    if (!svga_vert_int_active(svga) && vga->irq_state)
        picintclevel(1 << 2, &vga->irq_state);
}

void
vga_out(uint16_t addr, uint8_t val, void *priv)
{
    vga_t  *vga  = (vga_t *) priv;
    svga_t *svga = &vga->svga;
    uint8_t old;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x102:
            old = vga->port_102;

            vga->port_102 = val;

            if ((old ^ val) & 0x01) {
                vga_disable(priv, addr);

                if ((val & 0x01) && (vga->ctl & 0x0008))
                    vga_enable(priv, addr);
            }
            return;
        case 0x3c0:
            /* The palette of the IBM VGA cannot be written while it belongs to the display. */
            if (svga->ibm_vga && svga->attrff && svga->attr_palette_enable && (svga->attraddr < 0x10)) {
                svga->attrff = 0;
                return;
            }
            /* Registers 18h to 1Fh are 10h to 17h again. */
            if (svga->ibm_vga && svga->attrff) {
                const uint8_t index = svga->attraddr;

                if (index >= 0x18)
                    svga->attraddr -= 8;
                svga_out(addr, val & ibm_attr_bits[svga->attraddr], svga);
                svga->attraddr = index;
                return;
            }
            break;
        case 0x3c1:
            /* And 3C1h is only for reading (PS/2 Model 30 286). */
            if (svga->ibm_vga)
                return;
            break;
        case 0x3c2:
            if (svga->ibm_vga)
                val &= 0xef;
            break;
        case 0x3c4:
            if (svga->ibm_vga)
                val &= 0x07;
            break;
        case 0x3c5:
            if (svga->ibm_vga)
                val &= ibm_seq_bits[svga->seqaddr];
            break;
        case 0x3ce:
            /* The IBM VGA only has four bits of the index, so F8h to FBh are not the latches. */
            if (svga->ibm_vga)
                val &= 0x0f;
            break;
        case 0x3cf:
            if (svga->ibm_vga)
                val &= ibm_gdc_bits[svga->gdcaddr];
            break;
        case 0x3da:
            if (svga->ibm_vga)
                val &= 0x3b;
            break;
        case 0x3D4:
            svga->crtcreg = val & 0x3f;
            vga->crtc_index = val & 0x80;
            return;
        case 0x3D5:
            if (svga->crtcreg & 0x20)
                return;
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            if (svga->ibm_vga)
                val &= vga_ibm_crtc_bits(svga->crtcreg);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if ((svga->crtcreg == 0x11) && (svga->vert_int_update == ps1vga_vert_int_update)) {
                ps1vga_vert_int_crtc_write(vga);
                /* The interrupt bits don't affect the timings. */
                if (!((old ^ val) & ~0x30))
                    return;
            }
            if (old != val) {
                if (svga->crtcreg < 0xe || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        default:
            break;
    }
    svga_out(addr, val, svga);
}

/* Port 46E8h, a word that the 8-bit bus of the 8086 PS/2 machines carries as two bytes. */
static void
vga_ctl_out(uint16_t addr, uint8_t val, void *priv)
{
    vga_t *        vga = (vga_t *) priv;
    const uint16_t old = vga->ctl;

    if (addr & 1)
        vga->ctl = (old & 0x00ff) | (val << 8);
    else
        vga->ctl = (old & 0xff00) | val;

    if ((old ^ vga->ctl) & 0x0008) {
        vga_disable(priv, addr);

        if ((vga->port_102 & 0x01) && (vga->ctl & 0x0008))
            vga_enable(priv, addr);
    }
}

/* What the IBM VGA reads instead of temp. */
static uint8_t
vga_ibm_read(const svga_t *svga, uint16_t addr, uint8_t temp)
{
    switch (addr) {
        case 0x3c1:
            if (svga->attr_palette_enable && (svga->attraddr < 0x10))
                return 0x3f;
            return svga->attrregs[(svga->attraddr >= 0x18) ? (svga->attraddr - 8) : svga->attraddr];
        case 0x3c2:
            /* The interrupt only shows while it is enabled. The feature connector's inputs are not
               driven. */
            if (!svga_vert_int_active(svga))
                temp &= 0x7f;
            return temp | 0x60;
        case 0x3c5:
            return ibm_seq_bits[svga->seqaddr] ? temp : 0x0f;
        case 0x3cf:
            return ibm_gdc_bits[svga->gdcaddr] ? temp : 0x0f;
        case 0x3da:
            return temp | 0x04;
        default:
            return temp;
    }
}

uint8_t
vga_in(uint16_t addr, void *priv)
{
    vga_t  *vga  = (vga_t *) priv;
    svga_t *svga = &vga->svga;
    uint8_t temp = 0xff;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x102:
            temp = vga->port_102;
            break;
        case 0x3D4:
            temp = svga->crtcreg;
            if (svga->ibm_vga)
                temp |= vga->crtc_index;
            break;
        case 0x3D5:
            switch (svga->crtcreg) {
                default:
                    break;
                case 0x00 ... 0x1f:
                    temp = svga->crtc[svga->crtcreg];
                    break;
                case 0x22:
                    /* On the IBM VGA the plane is selected as for a read of memory in the current
                       mode, with the low bits of the port address, 3D5h or 3B5h (PS/2 Model 30 286). */
                    if (svga->ibm_vga && svga->chain4)
                        temp = svga->latch.b[addr & 0x03];
                    else if (svga->ibm_vga && svga->chain2_read)
                        temp = svga->latch.b[(svga->gdcreg[0x04] & 0x02) | (addr & 0x01)];
                    else
                        temp = svga->latch.b[svga->gdcreg[0x04] & 0x03];
                    break;
                case 0x24:
                    /* And there it has the flip-flop in bit 7 and the low bits of the index in bits
                       3-0, which read 0 while the palette belongs to the display. Bit 4 was always set. */
                    if (svga->ibm_vga) {
                        temp = (svga->attrff ? 0x80 : 0x00) | 0x10 | (svga->attr_palette_enable ? 0x00 : (svga->attraddr & 0x0f));
                        break;
                    }
                    /* TODO: Palette Address Source in bit 2. */
                    temp = (svga->attrff & 0x01) |
                           ((svga->attraddr & 0x1f) << 3);
                    break;
            }
            break;
        default:
            temp = svga_in(addr, svga);
            if (svga->ibm_vga)
                temp = vga_ibm_read(svga, addr, temp);
            break;
    }

    return temp;
}

static uint8_t
vga_ctl_in(uint16_t addr, void *priv)
{
    const vga_t *vga = (const vga_t *) priv;

    return (addr & 1) ? (vga->ctl >> 8) : (vga->ctl & 0xff);
}

void
vga_disable(void *p, uint16_t port)
{
    vga_t * vga  = (vga_t *) p;
    svga_t *svga = &vga->svga;
    ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
    xga_t   *xga = (xga_t *) svga->xga;

    io_removehandler(0x03a0, 0x0040, vga_in, NULL, NULL, vga_out, NULL, NULL, vga);
    mem_mapping_disable(&svga->mapping);
    svga->vga_enabled = 0;
    if (port == 0x03c3) {
        if (ibm8514_active) {
            if (dev != NULL)
                dev->on = 1;
        }
        if (xga_active) {
            if (xga != NULL)
                xga->on = 1;
        }
        svga_recalctimings(svga);
    }
}

void
vga_enable(void *p, uint16_t port)
{
    vga_t * vga  = (vga_t *) p;
    svga_t *svga = &vga->svga;
    ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
    xga_t   *xga = (xga_t *) svga->xga;

    io_sethandler(0x03c0, 0x0020, vga_in, NULL, NULL, vga_out, NULL, NULL, vga);
    if (!(svga->miscout & 1))
        io_sethandler(0x03a0, 0x0020, vga_in, NULL, NULL, vga_out, NULL, NULL, vga);

    mem_mapping_enable(&svga->mapping);
    svga->vga_enabled = 1;
    if (port == 0x03c3) {
        if (ibm8514_active) {
            if (dev != NULL)
                dev->on = 0;
        }
        if (xga_active) {
            if (xga != NULL)
                xga->on = 0;
        }
        svga_recalctimings(svga);
    }
}

int vga_isenabled(void* p)
{
    vga_t* vga = (vga_t*)p;
    svga_t* svga = &vga->svga;

    return svga->vga_enabled;
}

void
vga_init(const device_t *info, vga_t *vga, int enabled)
{
    svga_init(info, &vga->svga, vga, 1 << 18, /*256kb*/
              NULL,
              vga_in, vga_out,
              NULL,
              NULL);

    vga->svga.bpp     = 8;
    vga->svga.miscout = 0;

    vga->svga.vga_enabled = enabled;
}

static void *
vga_standalone_init(const device_t *info)
{
    vga_t *vga = calloc(1, sizeof(vga_t));

    rom_init(&vga->bios_rom, "roms/video/vga/ibm_vga.bin", 0xc0000, 0x8000, 0x7fff, 0x2000, MEM_MAPPING_EXTERNAL);

    video_inform_card(&vga->svga.timing, &timing_vga, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    vga_init(info, vga, 0);
    vga->svga.ibm_vga   = 1;
    vga->svga.vga_rules = VGA_RULES_IBM;

    io_sethandler(0x03a0, 0x0040, vga_in, NULL, NULL, vga_out, NULL, NULL, vga);

    if ((strcmp(machine_get_internal_name(), "ibmps2_m25") == 0) ||
        (strcmp(machine_get_internal_name(), "ibmps2_m30") == 0)) {
        io_sethandler(0x0102, 0x0001, vga_in, NULL, NULL, vga_out, NULL, NULL, vga);
        io_sethandler(0x46e8, 0x0002, vga_ctl_in, NULL, NULL, vga_ctl_out, NULL, NULL, vga);

        vga_disable(vga, 0x0102);
    }

    return vga;
}

/* 3C3h bit 0 switches the registers and memory of an onboard VGA off and on. It
   stays there itself and reads 0 while they are off (PS/2 Model 30 286). The
   Micro Channel machines have a handler of their own. */
static uint8_t
ps1vga_enable_in(UNUSED(uint16_t addr), void *priv)
{
    return vga_isenabled(priv) ? 0x01 : 0x00;
}

static void
ps1vga_enable_out(UNUSED(uint16_t addr), uint8_t val, void *priv)
{
    if ((val & 0x01) == !!vga_isenabled(priv))
        return;

    /* Not as 3C3h, which would also give the picture to an 8514/A or XGA. */
    if (val & 0x01)
        vga_enable(priv, 0);
    else
        vga_disable(priv, 0);
}

/*PS/1 uses a standard VGA controller, but with no option ROM*/
void *
ps1vga_init(const device_t *info)
{
    vga_t *vga = calloc(1, sizeof(vga_t));

    if (info->flags & DEVICE_MCA)
        video_inform_card(&vga->svga.timing, &timing_ps1_svga_mca, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else
        video_inform_card(&vga->svga.timing, &timing_ps1_svga_isa, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    vga_init(info, vga, 1);
    vga->svga.ibm_vga         = 1;
    vga->svga.vga_rules       = VGA_RULES_IBM;
    vga->svga.vert_int_update = ps1vga_vert_int_update;

    io_sethandler(0x03a0, 0x0040, vga_in, NULL, NULL, vga_out, NULL, NULL, vga);
    if (!(info->flags & DEVICE_MCA))
        io_sethandler(0x03c3, 0x0001, ps1vga_enable_in, NULL, NULL, ps1vga_enable_out, NULL, NULL, vga);

    return vga;
}

static int
vga_available(void)
{
    return rom_present("roms/video/vga/ibm_vga.bin");
}

void
vga_close(void *priv)
{
    vga_t *vga = (vga_t *) priv;

    svga_close(&vga->svga);

    free(vga);
}

void
vga_speed_changed(void *priv)
{
    vga_t *vga = (vga_t *) priv;

    svga_recalctimings(&vga->svga);
}

void
vga_force_redraw(void *priv)
{
    vga_t *vga = (vga_t *) priv;

    vga->svga.fullchange = vga->svga.monitor->mon_changeframecount;
}

const device_t vga_device = {
    .name          = "IBM VGA",
    .internal_name = "vga",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = vga_standalone_init,
    .close         = vga_close,
    .reset         = NULL,
    .available     = vga_available,
    .speed_changed = vga_speed_changed,
    .force_redraw  = vga_force_redraw,
    .config        = NULL
};

const device_t ps1vga_device = {
    .name          = "IBM PS/1 VGA",
    .internal_name = "ps1vga",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ps1vga_init,
    .close         = vga_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = vga_speed_changed,
    .force_redraw  = vga_force_redraw,
    .config        = NULL
};

const device_t ps1vga_mca_device = {
    .name          = "IBM PS/1 VGA",
    .internal_name = "ps1vga_mca",
    .flags         = DEVICE_MCA,
    .local         = 0,
    .init          = ps1vga_init,
    .close         = vga_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = vga_speed_changed,
    .force_redraw  = vga_force_redraw,
    .config        = NULL
};
