/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Matrox MGA-G200 WARP triangle setup engine register stub.
 *          Stores WARP instruction memory, control registers, and vertex
 *          register file cleanly without stalling drivers; microcode
 *          execution / HLE triangle setup will be layered on top later.
 */
#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include "vid_mga.h"

void
mga_warp_reset(mystique_t *mystique)
{
    memset(&mystique->warp, 0, sizeof(mystique->warp));
}

uint8_t
mga_warp_read_b(mystique_t *mystique, uint32_t addr)
{
    const mga_warp_t *w   = &mystique->warp;
    uint32_t          val = 0;

    addr &= 0x3fff;

    if (addr >= REG_WR0 && addr <= REG_WR63 + 3) {
        val = w->wr[(addr - REG_WR0) >> 2];
    } else if (addr >= REG_WIMEMDATA_START && addr <= REG_WIMEMDATA_END) {
        const uint32_t idx = (w->wimemaddr + ((addr - REG_WIMEMDATA_START) >> 2)) & 0x3ffu;
        val                = w->imem[idx];
    } else {
        switch (addr & 0x3ffc) {
            case REG_WIADDR:
            case REG_WIADDRNB:
                val = w->wiaddr;
                break;
            case REG_WFLAG:
            case REG_WFLAGNB:
                val = w->wflag;
                break;
            case REG_WGETMSB:
                val = w->wgetmsb;
                break;
            case REG_WVRTXSZ:
                val = w->wvrtxsz;
                break;
            case REG_WIMEMADDR:
                val = w->wimemaddr;
                break;
            case REG_WCODEADDR:
                val = w->wcodeaddr;
                break;
            case REG_WMISC:
                val = w->wmisc;
                break;
            case REG_SETUPADDRESS:
                val = w->setupaddress;
                break;
            case REG_SETUPEND:
                val = w->setupend;
                break;
            default:
                break;
        }
    }

    return (uint8_t) ((val >> ((addr & 3) * 8)) & 0xffu);
}

static void
warp_write_byte_into(uint32_t *reg, uint32_t addr, uint8_t val)
{
    const uint32_t shift = (addr & 3) * 8;
    *reg                 = (*reg & ~(0xffu << shift)) | ((uint32_t) val << shift);
}

void
mga_warp_write_b(mystique_t *mystique, uint32_t addr, uint8_t val)
{
    mga_warp_t *w = &mystique->warp;

    addr &= 0x3fff;

    if (addr >= REG_WR0 && addr <= REG_WR63 + 3) {
        warp_write_byte_into(&w->wr[(addr - REG_WR0) >> 2], addr, val);
        return;
    }

    if (addr >= REG_WIMEMDATA_START && addr <= REG_WIMEMDATA_END) {
        const uint32_t idx = (w->wimemaddr + ((addr - REG_WIMEMDATA_START) >> 2)) & 0x3ffu;
        warp_write_byte_into(&w->imem[idx], addr, val);
        if ((addr & 3) == 3 && ((addr & 0x7c) == 0x7c))
            w->wimemaddr = (w->wimemaddr + 32) & 0x3ffu;
        return;
    }

    switch (addr & 0x3ffc) {
        case REG_WIADDR:
        case REG_WIADDRNB:
            warp_write_byte_into(&w->wiaddr, addr, val);
            break;
        case REG_WFLAG:
        case REG_WFLAGNB:
            warp_write_byte_into(&w->wflag, addr, val);
            break;
        case REG_WGETMSB:
            warp_write_byte_into(&w->wgetmsb, addr, val);
            break;
        case REG_WVRTXSZ:
            warp_write_byte_into(&w->wvrtxsz, addr, val);
            break;
        case REG_WIMEMADDR:
            warp_write_byte_into(&w->wimemaddr, addr, val);
            break;
        case REG_WCODEADDR:
            warp_write_byte_into(&w->wcodeaddr, addr, val);
            break;
        case REG_WMISC:
            warp_write_byte_into(&w->wmisc, addr, val);
            break;
        case REG_SETUPADDRESS:
            warp_write_byte_into(&w->setupaddress, addr, val);
            break;
        case REG_SETUPEND:
            warp_write_byte_into(&w->setupend, addr, val);
            if ((addr & 3) == 3) {
                w->setupaddress = (w->setupend & ~3u) | (w->setupaddress & 3u);
                if (mystique->primptr & 1)
                    mga_primptr_writeback(mystique);
            }
            break;
        default:
            break;
    }
}

void
mga_warp_write_l(mystique_t *mystique, uint32_t addr, uint32_t val)
{
    mga_warp_t *w = &mystique->warp;

    addr &= 0x3ffc;

    if (addr >= REG_WIMEMDATA_START && addr <= REG_WIMEMDATA_END) {
        const uint32_t off = (addr - REG_WIMEMDATA_START) >> 2;
        const uint32_t idx = (w->wimemaddr + off) & 0x3ffu;
        w->imem[idx]       = val;
        if (off == 31)
            w->wimemaddr = (w->wimemaddr + 32) & 0x3ffu;
        return;
    }

    switch (addr) {
        case REG_WIADDRNB:
            w->wiaddr = val;
            break;
        case REG_WFLAGNB:
            w->wflag = val;
            break;
        case REG_WIMEMADDR:
            w->wimemaddr = val & 0x3ffu;
            break;
        case REG_WCODEADDR:
            w->wcodeaddr = val;
            break;
        case REG_WMISC:
            w->wmisc = val;
            break;
        default:
            break;
    }
}

void
mga_warp_accel_write_l(mystique_t *mystique, uint32_t addr, uint32_t val)
{
    mga_warp_t *w = &mystique->warp;

    addr &= 0x3ffc;

    if (addr >= REG_WR0 && addr <= REG_WR63) {
        w->wr[(addr - REG_WR0) >> 2] = val;
        return;
    }

    switch (addr) {
        case REG_WIADDR:
            w->wiaddr = val;
            break;
        case REG_WFLAG:
            w->wflag = val;
            break;
        case REG_WGETMSB:
            w->wgetmsb = val;
            break;
        case REG_WVRTXSZ:
            w->wvrtxsz = val;
            break;
        case REG_SETUPADDRESS:
            w->setupaddress = val;
            break;
        case REG_SETUPEND:
            w->setupend     = val;
            w->setupaddress = (val & ~3u) | (w->setupaddress & 3u);
            if (mystique->primptr & 1)
                mga_primptr_writeback(mystique);
            break;
        default:
            break;
    }
}
