/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the VIA Apollo series of chips.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          RichardG, <richardg867@gmail.com>
 *          Tiseno100,
 *
 *          Copyright 2020 Miran Grca.
 *          Copyright 2020 RichardG.
 *          Copyright 2020 Tiseno100.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/smram.h>
#include <86box/io.h>
#include <86box/device.h>
#include <86box/pci.h>
#include <86box/chipset.h>
#include <86box/plat_unused.h>
#include <86box/spd.h>
#include <86box/agpgart.h>

#define VIA_585  0x05851000
#define VIA_595  0x05950000
#define VIA_597  0x05970100
#define VIA_598  0x05980000
#define VIA_691  0x06910600
#define VIA_693A 0x06914400
#define VIA_694  0x0691c200
#define VIA_8601 0x86010500

typedef struct via_apollo_t {
    uint8_t  drb_unit;
    uint8_t  pci_slot;
    uint8_t  last_row_end;
    uint8_t  pad0;

    uint8_t  pci_conf[256];

    uint32_t id;

    uint64_t dram_top;

    smram_t   *smram;
    agpgart_t *agpgart;
} via_apollo_t;

static void
apollo_map(uint32_t addr, uint32_t size, int state)
{
    switch (state & 3) {
        case 0:
            mem_set_mem_state_both(addr, size, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
            break;
        case 1:
            mem_set_mem_state_both(addr, size, MEM_READ_EXTANY | MEM_WRITE_INTERNAL);
            break;
        case 2:
            mem_set_mem_state_both(addr, size, MEM_READ_INTERNAL | MEM_WRITE_EXTANY);
            break;
        case 3:
            mem_set_mem_state_both(addr, size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
            break;
        default:
            break;
    }

    flushmmucache_nopc();
}

/* DRAM only answers below the ending address of the last row. Anything above
   that, up to 4 GB, goes to PCI and AGP. */
static void
apollo_set_dram_top(via_apollo_t *dev, uint64_t top)
{
    const uint64_t ram_top = (uint64_t) mem_size << 10;

    if (top < 0x00100000ULL)
        top = 0x00100000ULL;
    if (top > ram_top)
        top = ram_top;
    if (top == dev->dram_top)
        return;

    if (top > dev->dram_top)
        mem_set_mem_state_both(dev->dram_top, top - dev->dram_top, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
    else
        mem_set_mem_state_both(top, dev->dram_top - top, MEM_READ_EXTANY | MEM_WRITE_EXTANY);

    dev->dram_top = top;

    flushmmucache();
}

static void
apollo_smram_map(via_apollo_t *dev, int smm, uint32_t host_base, uint32_t size, int is_smram)
{
    if (((is_smram & 0x03) == 0x01) || ((is_smram & 0x03) == 0x02))
        smram_enable(dev->smram, host_base, 0x000a0000, size, 0, 1);

    mem_set_mem_state_smram_ex(smm, host_base, size, is_smram & 0x03);
    flushmmucache();
}

static void
apollo_agp_map(via_apollo_t *dev)
{
    /* Make sure the aperture's base is aligned to its size. */
    dev->pci_conf[0x12] &= dev->pci_conf[0x84] << 4;
    dev->pci_conf[0x13] &= 0xf0 | (dev->pci_conf[0x84] >> 4);

    if (!dev->agpgart)
        return;

    /* Map aperture and GART. */
    agpgart_set_aperture(dev->agpgart,
                         (dev->pci_conf[0x12] << 16) | (dev->pci_conf[0x13] << 24),
                         ((uint32_t) (uint8_t) ~dev->pci_conf[0x84] + 1) << 20,
                         !!(dev->pci_conf[0x88] & 0x02));
    agpgart_set_gart(dev->agpgart, (dev->pci_conf[0x89] << 8) | (dev->pci_conf[0x8a] << 16) | (dev->pci_conf[0x8b] << 24));
}

/* AGP status A4h. Bit 1 (2x) reads back AGP control ACh bit 3 on the
   VT82C598MVP/691/693A/694X, and the 694X's 4G, Fast Write and 4x bits (5, 4, 2)
   read back AGP miscellaneous control AEh, which the BIOS sets; the VP3 and the
   VT8601 always report 1x and 2x (their datasheets). */
static void
apollo_agp_status(via_apollo_t *dev)
{
    if ((dev->id < VIA_598) || (dev->id == VIA_8601))
        return;

    dev->pci_conf[0xa4] = 0x01 | ((dev->pci_conf[0xac] & 0x08) >> 2);
    if (dev->id == VIA_694)
        dev->pci_conf[0xa4] |= dev->pci_conf[0xae] & 0x34;
}

static void
via_apollo_setup(via_apollo_t *dev)
{
    /* Host Bridge */
    dev->pci_conf[0x00] = 0x06; /*VIA*/
    dev->pci_conf[0x01] = 0x11;
    dev->pci_conf[0x02] = dev->id >> 16;
    dev->pci_conf[0x03] = dev->id >> 24;
    /* The VT8601's host bridge is 0601h (8601h is its AGP bridge, device 1);
       dev->id keeps 8601h, which orders it after the 694X in the checks below. */
    if (dev->id == VIA_8601)
        dev->pci_conf[0x03] = 0x06;

    dev->pci_conf[0x04] = 6;
    dev->pci_conf[0x05] = 0;

    /* Only the pre-AGP VPX/VP2 lack a capability list; on the others
       bit 4 points the guest at the AGP capability at A0h. */
    if (dev->id < VIA_597)
        dev->pci_conf[0x06] = 0xa0;
    else
        dev->pci_conf[0x06] = 0x90;

    dev->pci_conf[0x07] = 0x02;

    dev->pci_conf[0x08] = dev->id >> 8;
    dev->pci_conf[0x09] = 0;
    dev->pci_conf[0x0a] = 0;
    dev->pci_conf[0x0b] = 6;
    dev->pci_conf[0x0c] = 0;
    dev->pci_conf[0x0d] = 0;
    dev->pci_conf[0x0e] = 0;
    dev->pci_conf[0x0f] = 0;

    if (dev->id >= VIA_597) {
        dev->pci_conf[0x10] = 0x08;
        dev->pci_conf[0x34] = 0xa0;
    }

    if (dev->id < VIA_597)
        dev->pci_conf[0x52] = 0x02;
    else if (dev->id >= VIA_694)
        dev->pci_conf[0x52] = (dev->id == VIA_694) ? 0x90 : 0x10;

    if (dev->id >= VIA_693A)
        dev->pci_conf[0x53] = 0x10;

    if (dev->id == VIA_691) {
        dev->pci_conf[0x56] = 0x01;
        dev->pci_conf[0x57] = 0x01;
    }

    if (dev->id >= VIA_694)
        dev->pci_conf[0x58] = 0x40;
    else if (dev->id >= VIA_585)
        dev->pci_conf[0x58] = 0x05;

    if (dev->id < VIA_597)
        dev->pci_conf[0x59] = 0x02;

    dev->pci_conf[0x5a] = 0x01;
    dev->pci_conf[0x5b] = 0x01;
    dev->pci_conf[0x5c] = 0x01;
    dev->pci_conf[0x5d] = 0x01;
    dev->pci_conf[0x5e] = 0x01;
    dev->pci_conf[0x5f] = 0x01;

    dev->pci_conf[0x64] = (dev->id < VIA_597) ? 0xab : 0xec;
    if (dev->id >= VIA_597) {
        dev->pci_conf[0x65] = 0xec;
        dev->pci_conf[0x66] = 0xec;
    }
    if (dev->id >= VIA_691)
        dev->pci_conf[0x67] = 0xec; /* DRAM Timing for Banks 6, 7 */
    if (dev->id >= VIA_693A) {
        if (cpu_busspeed < 95000000) { /* 66 MHz */
            cpu_set_pci_speed(cpu_busspeed / 2);
            cpu_set_agp_speed(cpu_busspeed);
            dev->pci_conf[0x68] |= 0x00;
        } else if (cpu_busspeed < 124000000) { /* 100 MHz */
            cpu_set_pci_speed(cpu_busspeed / 3);
            cpu_set_agp_speed(cpu_busspeed / 1.5);
            dev->pci_conf[0x68] |= 0x01;
        } else { /* 133 MHz */
            cpu_set_pci_speed(cpu_busspeed / 4);
            cpu_set_agp_speed(cpu_busspeed / 2);
            dev->pci_conf[0x68] |= (dev->id == VIA_8601) ? 0x03 : 0x02;
        }
    } else if (dev->id >= VIA_598) {
        if (cpu_busspeed < ((dev->id >= VIA_691) ? 100000000 : 75000000)) { /* 66 MHz */
            cpu_set_pci_speed(cpu_busspeed / 2);
            cpu_set_agp_speed(cpu_busspeed);
            dev->pci_conf[0x68] |= 0x00;
        } else if (cpu_busspeed < 100000000) { /* 75/83 MHz (not available on 691) */
            cpu_set_pci_speed(cpu_busspeed / 2.5);
            cpu_set_agp_speed(cpu_busspeed / 1.25);
            dev->pci_conf[0x68] |= 0x03;
        } else { /* 100 MHz */
            cpu_set_pci_speed(cpu_busspeed / 3);
            cpu_set_agp_speed(cpu_busspeed / 1.5);
            dev->pci_conf[0x68] |= 0x01;
        }
    }
    dev->pci_conf[0x6b] = 0x01;

    if (dev->id >= VIA_597) {
        dev->pci_conf[0xa0] = 0x02;
        /* The VT82C694X (Pro133A) is AGP 2.0, 4x when its BIOS sets AEh bit 2;
           the others are AGP 1.0 with 1x and 2x. */
        dev->pci_conf[0xa2] = (dev->id == VIA_694) ? 0x20 : 0x10;
        dev->pci_conf[0xa4] = 0x03;
        dev->pci_conf[0xa5] = 0x02;
        dev->pci_conf[0xa7] = 0x07;

        /* ACh bit 3 (2x supported, read back at A4h bit 1) starts set;
           the MVP3 and Pro datasheets give 0, but a BIOS such as the AX59Pro's
           never sets it, and real boards with them report 2x. */
        if ((dev->id >= VIA_598) && (dev->id != VIA_8601))
            dev->pci_conf[0xac] = 0x08;
        if ((dev->id == VIA_693A) || (dev->id == VIA_694))
            dev->pci_conf[0xad] = 0x02;
        apollo_agp_status(dev);

        if (dev->id == VIA_694) {
            dev->pci_conf[0xb0] = 0x80; /* The datasheet refers it as 8xh */
            dev->pci_conf[0xb1] = 0x63;
        }
    }
}

static void
via_apollo_host_bridge_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    via_apollo_t *dev = (via_apollo_t *) priv;
    uint8_t       last_row;
    uint8_t       prev_row;

    if (func)
        return;

    /*Read-only addresses*/
    if ((addr < 4) || ((addr > 5) && (addr < 7)) || ((addr >= 8) && (addr < 0xd)) || ((addr >= 0xe) && (addr != 0x0f) && (addr < 0x12)) || ((addr >= 0x14) && (addr < 0x50)) || ((addr > 0x7a) && (addr < 0x7e)) || ((addr >= 0x81) && (addr < 0x84)) || ((addr >= 0x85) && (addr < 0x88)) || ((addr >= 0x8c) && (addr < 0xa8)) || ((addr >= 0xaa) && (addr < 0xac)) || ((addr > 0xad) && (addr < 0xf0)) || ((addr >= 0xf8) && (addr < 0xfc)))
        return;
    if (((addr == 0x12) || (addr == 0x13)) && (dev->id < VIA_597))
        return;
    if (((addr == 0x78) || (addr >= 0xad)) && (dev->id == VIA_597))
        return;
    /* The 694X's AGP miscellaneous control (AEh) is read-write. */
    if ((addr == 0xae) && (dev->id == VIA_694)) {
        dev->pci_conf[0xae] = val & 0x34;
        apollo_agp_status(dev);
        return;
    }
    if (((addr == 0x67) || ((addr >= 0xf0) && (addr < 0xfc))) && (dev->id < VIA_691))
        return;

    switch (addr) {
        case 0x04:
            dev->pci_conf[0x04] = (dev->pci_conf[0x04] & ~0x40) | (val & 0x40);
            break;

        case 0x05:
            /* Only SERR# enable and fast back-to-back enable live here. */
            dev->pci_conf[0x05] = (dev->pci_conf[0x05] & ~0x03) | (val & 0x03);
            break;

        case 0x07:
            dev->pci_conf[0x07] &= ~(val & 0xb0);
            break;
        case 0x0d:
            if (dev->id == VIA_8601)
                dev->pci_conf[0x0d] = (dev->pci_conf[0x0d] & ~0x07) | (val & 0x07);
            else if (dev->id == VIA_694)
                dev->pci_conf[0x0d] = (dev->pci_conf[0x0d] & ~0xf8) | (val & 0xf8);
            else
                dev->pci_conf[0x0d] = (dev->pci_conf[0x0d] & ~0x07) | (val & 0x07);

            dev->pci_conf[0x75] = (dev->pci_conf[0x75] & ~0x30) | ((val & 0x06) << 3);
            break;

        case 0x0f:
            dev->pci_conf[0x0f] = (dev->pci_conf[0x0f] & ~0xcf) | (val & 0xcf);
            break;
        case 0x12: /* Graphics Aperture Base */
            dev->pci_conf[0x12] = (val & 0xf0);
            apollo_agp_map(dev);
            break;
        case 0x13: /* Graphics Aperture Base */
            dev->pci_conf[0x13] = val;
            apollo_agp_map(dev);
            break;

        case 0x50: /* Cache Control 1 */
            if (dev->id == VIA_8601)
                dev->pci_conf[0x50] = (dev->pci_conf[0x50] & ~0xd3) | (val & 0xd3);
            else if (dev->id >= VIA_693A)
                dev->pci_conf[0x50] = (dev->pci_conf[0x50] & ~0xd1) | (val & 0xd1);
            else if (dev->id == VIA_595)
                dev->pci_conf[0x50] = (dev->pci_conf[0x50] & ~0xfb) | (val & 0xfb);
            else if ((dev->id == VIA_585) || (dev->id == VIA_691))
                dev->pci_conf[0x50] = val;
            else
                dev->pci_conf[0x50] = (dev->pci_conf[0x50] & ~0xf8) | (val & 0xf8);
            break;
        case 0x51: /* Cache Control 2 */
            if (dev->id == VIA_694)
                dev->pci_conf[0x51] = (dev->pci_conf[0x51] & ~0xdd) | (val & 0xdd);
            else if (dev->id >= VIA_693A)
                dev->pci_conf[0x51] = (dev->pci_conf[0x51] & ~0xd9) | (val & 0xd9);
            else if (dev->id >= VIA_691)
                dev->pci_conf[0x51] = val;
            else if (dev->id < VIA_597)
                dev->pci_conf[0x51] = (dev->pci_conf[0x51] & ~0x2b) | (val & 0x2b);
            else
                dev->pci_conf[0x51] = (dev->pci_conf[0x51] & ~0xeb) | (val & 0xeb);
            break;
        case 0x52: /* Non_Cacheable Control */
            if (dev->id == VIA_8601)
                dev->pci_conf[0x52] = (dev->pci_conf[0x52] & ~0xdf) | (val & 0xdf);
            else if (dev->id >= VIA_693A)
                dev->pci_conf[0x52] = val;
            else if (dev->id == VIA_691)
                dev->pci_conf[0x52] = (dev->pci_conf[0x52] & ~0x9f) | (val & 0x9f);
            else
                dev->pci_conf[0x52] = (dev->pci_conf[0x52] & ~0xf5) | (val & 0xf5);
            break;
        case 0x53: /* System Performance Control */
            if (dev->id == VIA_8601)
                dev->pci_conf[0x53] = (dev->pci_conf[0x53] & ~0xfc) | (val & 0xfc);
            else if ((dev->id == VIA_691) || (dev->id == VIA_694))
                dev->pci_conf[0x53] = val;
            else if ((dev->id < VIA_597) || (dev->id == VIA_693A))
                dev->pci_conf[0x53] = (dev->pci_conf[0x53] & ~0xf8) | (val & 0xf8);
            else
                dev->pci_conf[0x53] = (dev->pci_conf[0x53] & ~0xf0) | (val & 0xf0);
            break;
        case 0x54:
            if (dev->id == VIA_585)
                dev->pci_conf[0x54] = val;
            else
                dev->pci_conf[0x54] = (dev->pci_conf[0x54] & ~0x07) | (val & 0x07);
            break;

        case 0x56:
        case 0x57:
        case 0x5a:
        case 0x5b:
        case 0x5c:
        case 0x5d:
        case 0x5e:
        case 0x5f: /* DRAM Row Ending Address */
            if ((dev->id >= VIA_691) && (dev->id != VIA_8601)) {
                spd_write_drbs(dev->pci_conf, 0x5a, 0x56, dev->drb_unit);
                last_row = 0x57;
                prev_row = 0x56;
            } else if (addr >= 0x5a) {
                spd_write_drbs(dev->pci_conf, 0x5a, 0x5f, dev->drb_unit);
                last_row = 0x5f;
                prev_row = 0x5e;
            } else
                break;

            /* The rows are always sized from SPD, but once they are, BIOSes may
               lower the ending address of the last row to make room for their PCI
               and AGP memory allocations, as the ASUS CUV4X-LS and CUV4X-D ones
               do with 4 GB. Let the last row shrink, as long as it does not end
               below the previous one. */
            if (addr == last_row)
                dev->last_row_end = val;
            if ((dev->last_row_end >= dev->pci_conf[prev_row]) && (dev->last_row_end < dev->pci_conf[last_row]))
                dev->pci_conf[last_row] = dev->last_row_end;

            apollo_set_dram_top(dev, ((uint64_t) dev->pci_conf[last_row] * dev->drb_unit) << 20);
            break;

        case 0x58:
            if ((dev->id <= VIA_597) || ((dev->id >= VIA_693A) && (dev->id < VIA_8601)))
                dev->pci_conf[0x58] = (dev->pci_conf[0x58] & ~0xee) | (val & 0xee);
            else
                dev->pci_conf[0x58] = val;
            break;
        case 0x59:
            if (dev->id >= VIA_693A)
                dev->pci_conf[0x59] = (dev->pci_conf[0x59] & ~0xee) | (val & 0xee);
            else if (dev->id == VIA_691)
                dev->pci_conf[0x59] = val;
            else if (dev->id < VIA_597)
                dev->pci_conf[0x59] = (dev->pci_conf[0x59] & ~0xe7) | (val & 0xe7);
            else
                dev->pci_conf[0x59] = (dev->pci_conf[0x59] & ~0xf0) | (val & 0xf0);
            break;

        case 0x61: /* Shadow RAM Control 1 */
            apollo_map(0xc0000, 0x04000, val & 0x03);
            apollo_map(0xc4000, 0x04000, (val & 0x0c) >> 2);
            apollo_map(0xc8000, 0x04000, (val & 0x30) >> 4);
            apollo_map(0xcc000, 0x04000, (val & 0xc0) >> 6);

            dev->pci_conf[0x61] = val;
            break;
        case 0x62: /* Shadow RAM Control 2 */
            apollo_map(0xd0000, 0x04000, val & 0x03);
            apollo_map(0xd4000, 0x04000, (val & 0x0c) >> 2);
            apollo_map(0xd8000, 0x04000, (val & 0x30) >> 4);
            apollo_map(0xdc000, 0x04000, (val & 0xc0) >> 6);

            dev->pci_conf[0x62] = val;
            break;
        case 0x63: /* Shadow RAM Control 3 */
            shadowbios       = 0;
            shadowbios_write = 0;

            apollo_map(0xf0000, 0x10000, (val & 0x30) >> 4);
            shadowbios       = (((val & 0x30) >> 4) & 0x02);
            shadowbios_write = (((val & 0x30) >> 4) & 0x01);

            apollo_map(0xe0000, 0x10000, (val & 0xc0) >> 6);
            shadowbios |= (((val & 0xc0) >> 6) & 0x02);
            shadowbios_write |= (((val & 0xc0) >> 6) & 0x01);

            dev->pci_conf[0x63] = val;
            smram_disable_all();
            if ((dev->id == VIA_693A) || (dev->id == VIA_694))
                /* Not the VT82C691's encoding (VT82C693A and VT82C694X datasheets,
                   Device 0 Offset 63). */
                switch (val & 0x03) {
                    default:
                    case 0x00:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1); /* SMM: Code DRAM, Data DRAM */
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 0); /* Non-SMM: Code PCI, Data PCI */
                        break;
                    case 0x02:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 2); /* SMM: Code DRAM, Data PCI */
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 0); /* Non-SMM: Code PCI, Data PCI */
                        break;
                    case 0x01:
                    case 0x03:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1); /* SMM: Code DRAM, Data DRAM */
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 1); /* Non-SMM: Code DRAM, Data DRAM */
                        break;
                }
            else if (dev->id >= VIA_691)
                switch (val & 0x03) {
                    default:
                    case 0x00:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1); /* SMM: Code DRAM, Data DRAM */
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 0); /* Non-SMM: Code PCI, Data PCI */
                        break;
                    case 0x01:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1); /* SMM: Code DRAM, Data DRAM */
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 1); /* Non-SMM: Code DRAM, Data DRAM */
                        break;
                    case 0x02:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 3); /* SMM: Code Invalid, Data Invalid */
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 2); /* Non-SMM: Code DRAM, Data PCI */
                        break;
                    case 0x03:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1); /* SMM: Code DRAM, Data DRAM */
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 3); /* Non-SMM: Code Invalid, Data Invalid */
                        break;
                }
            else if (dev->id >= VIA_597)
                switch (val & 0x03) {
                    default:
                    case 0x00:
                        /* Disable SMI Address Redirection (default) */
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 0);
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 0);
                        break;
                    case 0x01:
                        /* Allow access to DRAM Axxxx-Bxxxx for both normal and SMI cycles */
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1);
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 1);
                        break;
                    case 0x02:
                        /* Reserved */
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 3);
                        if (dev->id == VIA_597) {
                            /* SMI 3xxxx-4xxxx redirect to Axxxx-Bxxxx. */
                            apollo_smram_map(dev, 1, 0x00030000, 0x00020000, 1);
                        }
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 3);
                        break;
                    case 0x03:
                        /* Allow SMI Axxxx-Bxxxx DRAM access */
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1);
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 0);
                        break;
                }
            else if (dev->id == VIA_595)
                switch (val & 0x03) {
                    case 0x00:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 0);
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 0);
                        break;
                    case 0x01:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1);
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 0);
                        break;
                    case 0x02:
                        apollo_smram_map(dev, 1, 0x00030000, 0x00020000, 1);
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 3);
                        break;
                    case 0x03:
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1);
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 1);
                        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 3);
                        apollo_smram_map(dev, 0, 0x000a0000, 0x00020000, 3);
                        break;

                    default:
                        break;
                }
            else {
                smram_enable(dev->smram, 0x000a0000, 0x000a0000, 0x00020000,
                             (dev->pci_conf[0x6d] & 0x10) && (dev->pci_conf[0x63] & 0x01),
                             dev->pci_conf[0x63] & 0x01);
                flushmmucache();
            }
            break;
        case 0x65:
            if (dev->id == VIA_585)
                dev->pci_conf[0x65] = (dev->pci_conf[0x65] & ~0xfd) | (val & 0xfd);
            else if (dev->id == VIA_595)
                dev->pci_conf[0x65] = (dev->pci_conf[0x65] & ~0xf9) | (val & 0xf9);
            else
                dev->pci_conf[0x65] = val;
            break;
        case 0x66:
            if (dev->id == VIA_585)
                dev->pci_conf[0x66] = (dev->pci_conf[0x66] & ~0xaf) | (val & 0xaf);
            else if (dev->id == VIA_595)
                dev->pci_conf[0x66] = (dev->pci_conf[0x66] & ~0x8f) | (val & 0x8f);
            else
                dev->pci_conf[0x66] = val;
            break;
        case 0x68:
            if (dev->id != VIA_595) {
                if (dev->id == VIA_597)
                    dev->pci_conf[0x68] = (dev->pci_conf[0x68] & ~0xfe) | (val & 0xfe);
                else if ((dev->id == VIA_693A) || (dev->id == VIA_694))
                    dev->pci_conf[0x68] = (dev->pci_conf[0x68] & ~0xdc) | (val & 0xdc);
                else
                    dev->pci_conf[0x68] = (dev->pci_conf[0x68] & ~0xfc) | (val & 0xfc);
            }
            break;
        case 0x69:
            if ((dev->id != VIA_585) && (dev->id != VIA_595)) {
                if ((dev->id == VIA_693A) && (dev->id < VIA_8601))
                    dev->pci_conf[0x69] = (dev->pci_conf[0x69] & ~0xfe) | (val & 0xfe);
                else
                    dev->pci_conf[0x69] = val;
            }
            break;
        case 0x6b:
            if ((dev->id == VIA_693A) && (dev->id < VIA_8601))
                dev->pci_conf[0x6b] = val;
            else if (dev->id == VIA_691)
                dev->pci_conf[0x6b] = (dev->pci_conf[0x6b] & ~0xcf) | (val & 0xcf);
            else if (dev->id == VIA_595)
                dev->pci_conf[0x6b] = (dev->pci_conf[0x6b] & ~0xc0) | (val & 0xc0);
            else if (dev->id == VIA_585)
                dev->pci_conf[0x6b] = (dev->pci_conf[0x6b] & ~0xc4) | (val & 0xc4);
            else
                dev->pci_conf[0x6b] = (dev->pci_conf[0x6b] & ~0xc1) | (val & 0xc1);
            break;
        case 0x6c:
            if ((dev->id == VIA_597) || ((dev->id == VIA_693A) && (dev->id < VIA_8601)))
                dev->pci_conf[0x6c] = (dev->pci_conf[0x6c] & ~0x1f) | (val & 0x1f);
            else if (dev->id == VIA_598)
                dev->pci_conf[0x6c] = (dev->pci_conf[0x6c] & ~0x7f) | (val & 0x7f);
            else if (dev->id == VIA_585)
                dev->pci_conf[0x6c] = (dev->pci_conf[0x6c] & ~0xef) | (val & 0xef);
            else
                dev->pci_conf[0x6c] = val;
            break;
        case 0x6d:
            if ((dev->id == VIA_597) || (dev->id == VIA_694))
                dev->pci_conf[0x6d] = (dev->pci_conf[0x6d] & ~0x0f) | (val & 0x0f);
            else if ((dev->id == VIA_598) || (dev->id == VIA_693A) || (dev->id == VIA_8601))
                dev->pci_conf[0x6d] = (dev->pci_conf[0x6d] & ~0x7f) | (val & 0x7f);
            else
                dev->pci_conf[0x6d] = val;
            if (dev->id == VIA_585) {
                smram_disable_all();
                smram_enable(dev->smram, 0x000a0000, 0x000a0000, 0x00020000,
                             (dev->pci_conf[0x6d] & 0x10) && (dev->pci_conf[0x63] & 0x01),
                             dev->pci_conf[0x63] & 0x01);
                flushmmucache();
            }
            break;
        case 0x6e:
            if ((dev->id == VIA_595) || (dev->id == VIA_694))
                dev->pci_conf[0x6e] = val;
            else
                dev->pci_conf[0x6e] = (dev->pci_conf[0x6e] & ~0xb7) | (val & 0xb7);
            break;

        case 0x70:
            if (dev->id >= VIA_693A)
                dev->pci_conf[0x70] = (dev->pci_conf[0x70] & ~0xdf) | (val & 0xdf);
            else if (dev->id == VIA_597)
                dev->pci_conf[0x70] = (dev->pci_conf[0x70] & ~0xf1) | (val & 0xf1);
            else if (dev->id < VIA_597)
                dev->pci_conf[0x70] = (dev->pci_conf[0x70] & ~0xe3) | (val & 0xe3);
            else
                dev->pci_conf[0x70] = val;
            break;
        case 0x71:
            if ((dev->id < VIA_597) || (dev->id == VIA_694))
                dev->pci_conf[0x71] = (dev->pci_conf[0x71] & ~0xdf) | (val & 0xdf);
            else
                dev->pci_conf[0x71] = val;
            break;
        case 0x73:
            if (dev->id >= VIA_693A)
                dev->pci_conf[0x73] = (dev->pci_conf[0x73] & ~0x7f) | (val & 0x7f);
            else if (dev->id < VIA_597)
                dev->pci_conf[0x73] = (dev->pci_conf[0x73] & ~0xef) | (val & 0xef);
            else
                dev->pci_conf[0x73] = val;
            break;
        case 0x74:
            if ((dev->id == VIA_693A) || (dev->id == VIA_8601))
                dev->pci_conf[0x74] = (dev->pci_conf[0x74] & ~0xdf) | (val & 0xdf);
            else if (dev->id == VIA_694)
                dev->pci_conf[0x74] = (dev->pci_conf[0x74] & ~0x9f) | (val & 0x9f);
            else
                dev->pci_conf[0x74] = (dev->pci_conf[0x74] & ~0xc0) | (val & 0xc0);
            break;
        case 0x75:
            if (dev->id >= VIA_693A)
                dev->pci_conf[0x75] = val;
            else
                dev->pci_conf[0x75] = (dev->pci_conf[0x75] & ~0xcf) | (val & 0xcf);
            break;
        case 0x76:
            if (dev->id >= VIA_693A)
                dev->pci_conf[0x76] = val;
            else if (dev->id < VIA_597)
                dev->pci_conf[0x76] = (dev->pci_conf[0x76] & ~0xb0) | (val & 0xb0);
            else
                dev->pci_conf[0x76] = (dev->pci_conf[0x76] & ~0xf0) | (val & 0xf0);
            break;
        case 0x77:
            if (dev->id < VIA_693A)
                dev->pci_conf[0x77] = (dev->pci_conf[0x77] & ~0xc0) | (val & 0xc0);
            break;
        case 0x78:
            dev->pci_conf[0x78] = (dev->pci_conf[0x78] & ~0xd5) | (val & 0xd5);
            break;
        case 0x79:
            dev->pci_conf[0x79] = (dev->pci_conf[0x79] & ~0xfc) | (val & 0xfc);
            break;
        case 0x7a:
            dev->pci_conf[0x7a] = (dev->pci_conf[0x7a] & ~0x89) | (val & 0x89);
            break;
        case 0x7e:
            if ((dev->id != VIA_8601) && (dev->id != VIA_694))
                dev->pci_conf[0x7e] = (dev->pci_conf[0x7e] & ~0x3f) | (val & 0x3f);
            break;

        case 0x80:
            dev->pci_conf[0x80] = (dev->pci_conf[0x80] & ~0x8f) | (val & 0x8f);
            break;
        case 0x84:
            /* The datasheet first mentions 7-0 but then says 3-0 are reserved -
               - minimum of 16 MB for the graphics aperture? 8601 datasheet doesn't refer it. */
            if (dev->id >= VIA_693A)
                dev->pci_conf[0x84] = val;
            else
                dev->pci_conf[0x84] = (dev->pci_conf[0x84] & ~0xf0) | (val & 0xf0);
            apollo_agp_map(dev);
            break;
        case 0x88:
            /* Bit 0 is reserved on the 693A, 694X and 8601, bit 2 on the VP3. */
            if ((dev->id == VIA_693A) || (dev->id == VIA_694) || (dev->id == VIA_8601))
                dev->pci_conf[0x88] = (dev->pci_conf[0x88] & ~0x06) | (val & 0x06);
            else if (dev->id == VIA_597)
                dev->pci_conf[0x88] = (dev->pci_conf[0x88] & ~0x03) | (val & 0x03);
            else
                dev->pci_conf[0x88] = (dev->pci_conf[0x88] & ~0x07) | (val & 0x07);
            apollo_agp_map(dev);
            break;
        case 0x89:
            dev->pci_conf[0x89] = val & 0xf0;
            apollo_agp_map(dev);
            break;
        case 0x8a:
        case 0x8b:
            dev->pci_conf[addr] = val;
            apollo_agp_map(dev);
            break;

        case 0xa8:
            if (dev->id == VIA_694)
                dev->pci_conf[0xa8] = (dev->pci_conf[0xa8] & ~0x37) | (val & 0x37);
            else
                dev->pci_conf[0xa8] = (dev->pci_conf[0xa8] & ~0x03) | (val & 0x03);
            break;
        case 0xa9:
            dev->pci_conf[0xa9] = (dev->pci_conf[0xa9] & ~0x03) | (val & 0x03);
            break;
        case 0xac:
            /* Bits 6-0 on the 693A, 694X and 8601 (bit 7, AGP Disable, is a
               strap); bits 2-0 on the VP3. */
            if ((dev->id == VIA_693A) || (dev->id == VIA_694) || (dev->id == VIA_8601))
                dev->pci_conf[0xac] = (dev->pci_conf[0xac] & ~0x7f) | (val & 0x7f);
            else if (dev->id == VIA_597)
                dev->pci_conf[0xac] = (dev->pci_conf[0xac] & ~0x07) | (val & 0x07);
            else
                dev->pci_conf[0xac] = (dev->pci_conf[0xac] & ~0x0f) | (val & 0x0f);
            apollo_agp_status(dev);
            break;
        case 0xad:
            /* Bit 4 (first or last DRAM ready) on the 693A and 694X. */
            if ((dev->id == VIA_693A) || (dev->id == VIA_694))
                dev->pci_conf[0xad] = (dev->pci_conf[0xad] & ~0x1f) | (val & 0x1f);
            else
                dev->pci_conf[0xad] = (dev->pci_conf[0xad] & ~0x0f) | (val & 0x0f);
            break;

        case 0xfc:
            /* Bit 1 is the back-door for the A7h request depth on the
               693A, 694X and 8601. */
            if ((dev->id == VIA_693A) || (dev->id == VIA_694) || (dev->id == VIA_8601))
                dev->pci_conf[0xfc] = (dev->pci_conf[0xfc] & ~0x03) | (val & 0x03);
            else if (dev->id > VIA_597)
                dev->pci_conf[0xfc] = (dev->pci_conf[0xfc] & ~0x01) | (val & 0x01);
            break;

        case 0xfd:
            if (dev->id == VIA_8601)
                dev->pci_conf[0xfd] = (dev->pci_conf[0xfd] & ~0x07) | (val & 0x07);
            else
                dev->pci_conf[0xfd] = val;
            break;

        default:
            dev->pci_conf[addr] = val;
            break;
    }
}

static uint8_t
via_apollo_read(int func, int addr, UNUSED(int len), void *priv)
{
    const via_apollo_t *dev = (via_apollo_t *) priv;
    uint8_t             ret = 0xff;

    if (func == 0) {
        if ((dev->pci_conf[0xfc] & 0x01) && ((addr == 2) || (addr == 3)))
            ret = dev->pci_conf[addr + 0xfc];
        else if ((addr == 0xa7) && (dev->pci_conf[0xfc] & 0x02) && (dev->id >= VIA_693A))
            /* The back-door request depth, FDh bits 2-0 (4-0 on the 694X). */
            ret = dev->pci_conf[0xfd] & ((dev->id == VIA_694) ? 0x1f : 0x07);
        else
            ret = dev->pci_conf[addr];
    }

    return ret;
}

static void
via_apollo_write(int func, int addr, int len, uint8_t val, void *priv)
{
    switch (func) {
        case 0:
            via_apollo_host_bridge_write(func, addr, len, val, priv);
            break;
        default:
            break;
    }
}

static void
via_apollo_reset(void *priv)
{
    via_apollo_write(0, 0x61, 1, 0x00, priv);
    via_apollo_write(0, 0x62, 1, 0x00, priv);
    via_apollo_write(0, 0x63, 1, 0x00, priv);
}

static void *
via_apollo_init(const device_t *info)
{
    via_apollo_t *dev = (via_apollo_t *) calloc(1, sizeof(via_apollo_t));

    dev->smram = smram_add();
    if (dev->id != VIA_8601)
        apollo_smram_map(dev, 1, 0x000a0000, 0x00020000, 1); /* SMM: Code DRAM, Data DRAM */

    pci_add_card(PCI_ADD_NORTHBRIDGE, via_apollo_read, via_apollo_write, dev, &dev->pci_slot);

    dev->id = info->local;

    switch (dev->id) {
        case VIA_597:
            device_add(&via_vp3_agp_device);
            break;

        case VIA_691:
            device_add(&via_apro_agp_device);
            break;

        case VIA_8601:
            device_add(&via_vt8601_agp_device);
            break;

        case VIA_598:
        case VIA_693A:
        case VIA_694:
            device_add(&via_mvp3_agp_device);
            break;

        default:
            break;
    }

    if (dev->id >= VIA_597)
        dev->agpgart = device_add(&agpgart_device);

    if ((dev->id >= VIA_694) && (dev->id != VIA_8601))
        dev->drb_unit = 16;
    else if (dev->id >= VIA_597)
        dev->drb_unit = 8;
    else
        dev->drb_unit = 4;

    /* Until the BIOS sizes the rows, decode as much RAM as the row ending
       registers can describe, which leaves the top of the 4 GB space alone. */
    dev->last_row_end = 0xff;
    dev->dram_top     = (uint64_t) mem_size << 10;
    apollo_set_dram_top(dev, (0xffULL * dev->drb_unit) << 20);

    via_apollo_setup(dev);
    via_apollo_reset(dev);

    return dev;
}

static void
via_apollo_close(void *priv)
{
    via_apollo_t *dev = (via_apollo_t *) priv;

    smram_del(dev->smram);

    free(dev);
}

const device_t via_vpx_device = {
    .name          = "VIA Apollo VPX",
    .internal_name = "via_vpx",
    .flags         = DEVICE_PCI,
    .local         = VIA_585, /*VT82C585*/
    .init          = via_apollo_init,
    .close         = via_apollo_close,
    .reset         = via_apollo_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t amd640_device = {
    .name          = "AMD 640 System Controller",
    .internal_name = "amd640",
    .flags         = DEVICE_PCI,
    .local         = VIA_595, /*VT82C595*/
    .init          = via_apollo_init,
    .close         = via_apollo_close,
    .reset         = via_apollo_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_vp3_device = {
    .name          = "VIA Apollo VP3",
    .internal_name = "via_vp3",
    .flags         = DEVICE_PCI,
    .local         = VIA_597, /*VT82C597*/
    .init          = via_apollo_init,
    .close         = via_apollo_close,
    .reset         = via_apollo_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_mvp3_device = {
    .name          = "VIA Apollo MVP3",
    .internal_name = "via_mvp3",
    .flags         = DEVICE_PCI,
    .local         = VIA_598, /*VT82C598MVP*/
    .init          = via_apollo_init,
    .close         = via_apollo_close,
    .reset         = via_apollo_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_apro_device = {
    .name          = "VIA Apollo Pro",
    .internal_name = "via_apro",
    .flags         = DEVICE_PCI,
    .local         = VIA_691, /*VT82C691*/
    .init          = via_apollo_init,
    .close         = via_apollo_close,
    .reset         = via_apollo_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_apro133_device = {
    .name          = "VIA Apollo Pro133",
    .internal_name = "via_apro133",
    .flags         = DEVICE_PCI,
    .local         = VIA_693A, /*VT82C693A*/
    .init          = via_apollo_init,
    .close         = via_apollo_close,
    .reset         = via_apollo_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_apro133a_device = {
    .name          = "VIA Apollo Pro133A",
    .internal_name = "via_apro_133a",
    .flags         = DEVICE_PCI,
    .local         = VIA_694, /*VT82C694X*/
    .init          = via_apollo_init,
    .close         = via_apollo_close,
    .reset         = via_apollo_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_vt8601_device = {
    .name          = "VIA Apollo ProMedia",
    .internal_name = "via_vt8601",
    .flags         = DEVICE_PCI,
    .local         = VIA_8601, /*VT8601*/
    .init          = via_apollo_init,
    .close         = via_apollo_close,
    .reset         = via_apollo_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
