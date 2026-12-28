/*
 * Reference copy for the SVGA core tests: do not edit, and do not keep it in
 * step with the source. It holds the address decode and the memory
 * access functions, verbatim except for two later fixes: svga_write_common()
 * returns early when no plane in use is selected, and text writes use the
 * monitor's redraw count for interlaced modes.
 *
 * Source: src/video/vid_svga.c
 * Commit: ccdb2274ab547edfbcde5c5982e13c475c10510e
 *
 * svga_ref_names.h renames the functions to ref_*, so that this copy links
 * next to the current code.
 */
#include "svga_ref_names.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>

#define svga_log(fmt, ...)

uint32_t
svga_decode_addr(svga_t *svga, uint32_t addr, int write)
{
    int memory_map_mode = (svga->gdcreg[6] >> 2) & 3;

    /* Misc Output bit 1 (RAM Enable) clear: the card does not decode its
       display memory window. Windows 98 multi-monitor support relies on this
       to verify a secondary VGA card's legacy memory is off before it lets
       the card decode its PCI memory. */
    if (!(svga->miscout & 0x02) &&
        ((svga->ven_mem_enabled == NULL) ||
         !svga->ven_mem_enabled(svga->ven_mem_enabled_priv)))
        return 0xffffffff;

    addr &= 0x1ffff;

    switch (memory_map_mode) {
        case 0:
            break;
        case 1:
            if (addr >= 0x10000)
                return 0xffffffff;
            break;
        case 2:
            addr -= 0x10000;
            if (addr >= 0x8000)
                return 0xffffffff;
            break;
        default:
        case 3:
            addr -= 0x18000;
            if (addr >= 0x8000)
                return 0xffffffff;
            break;
    }

    if (memory_map_mode <= 1) {
        if (write)
            addr += svga->write_bank;
        else
            addr += svga->read_bank;
    }

    return addr;
}

/* On this decode, odd/even selects the plane with host A0 and the word
   within that plane with the active-low VGA page bit. */
static inline uint32_t
svga_chain2_address(const svga_t *svga, uint32_t addr)
{
    unsigned page = svga->chain2_page_select && (svga->gdcreg[6] & 2) && !(svga->miscout & 0x20);
    return ((addr & ~1u) | page) << 2;
}

static __inline void
svga_write_common(uint32_t addr, uint8_t val, uint8_t linear, void *priv)
{
    svga_t *svga       = (svga_t *) priv;
    uint8_t writemask2 = svga->writemask;
    int     reset_wm   = 0;
    latch_t vall;
    uint8_t wm         = svga->writemask;
    uint8_t count;
    uint8_t i, orig_i;

    if (svga->adv_flags & FLAG_ADDR_BY8)
        writemask2 = svga->seqregs[2];

    cycles -= video_timing_get(&svga->timing)->write_b;

    if (!linear) {
        xga_write_test(addr, val, svga);
        addr = svga_decode_addr(svga, addr, 1);
        if (addr == 0xffffffff) {
            svga_log("WriteCommon Over.\n");
            return;
        }
    }

    if (!(svga->gdcreg[6] & 1))
        svga->fullchange = svga->monitor->mon_changeframecount;

    if ((svga->adv_flags & FLAG_ADDR_BY16) && (svga->writemode == 4 || svga->writemode == 5))
        addr <<= 4;
    else if ((svga->adv_flags & FLAG_ADDR_BY8) && (svga->writemode < 4))
        addr <<= 3;
    else if (((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) && (svga->writemode < 4)) {
        writemask2 &= 1 << (addr & 3);
        addr &= ~3;
    } else if (svga->chain4 && (svga->writemode < 4)) {
        writemask2 &= 1 << (addr & 3);
        if (!linear)
            addr &= ~3;
        addr = ((addr & 0xfffc) << 2) | ((addr & 0x30000) >> 14) | (addr & ~0x3ffff);
    } else if (svga->chain2_write) {
        writemask2 &= 0x5 << (addr & 1);
        addr = svga_chain2_address(svga, addr);
    } else
        addr <<= 2;

    if (!writemask2 && svga->writemode < 4)
        return;

    addr &= svga->decode_mask;

    if (svga->translate_address)
        addr = svga->translate_address(addr, priv);

    if (addr >= svga->vram_max) {
        svga_log("WriteBankedOver=%08x, val=%02x.\n", addr & svga->vram_mask, val);
        return;
    }

    addr &= svga->vram_mask;

    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;

    count = 4;
    if (svga->adv_flags & FLAG_LATCH8)
        count = 8;
    else
        writemask2 &= ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) ? 0xf0 : 0x0f;

    /* No plane in use is selected: nothing to write, and the zero counts
       below are undefined for an empty mask. */
    if (!writemask2) {
        if ((svga->writemode >= 4) && svga->ven_write)
            svga->ven_write(svga, val, addr);
        return;
    }

#if __has_builtin(__builtin_clzg) && __has_builtin(__builtin_ctzg)
    i = ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) ? __builtin_clzg(writemask2) : __builtin_ctzg(writemask2);
    count = 8 - (((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) ? (__builtin_ctzg(writemask2)) : (__builtin_clzg(writemask2)));
#else
    i = ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) ? (__builtin_clz(writemask2) - 24) : __builtin_ctz(writemask2);
    count = 8 - (((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) ? (__builtin_ctz(writemask2)) : (__builtin_clz(writemask2) - 24));
#endif

    orig_i = i;

    /* Undocumented Cirrus Logic behavior: The datasheet says that, with EXT_WRITE and FLAG_ADDR_BY8, the write mask only
       changes meaning in write modes 4 and 5, as well as write mode 1. In reality, however, all other write modes are also
       affected, as proven by the Windows 3.1 CL-GD 5422/4 drivers in 8bpp modes. */
    switch (svga->writemode) {
        case 0:
            val = ((val >> (svga->gdcreg[3] & 7)) | (val << (8 - (svga->gdcreg[3] & 7))));
            if ((svga->gdcreg[8] == 0xff) && !(svga->gdcreg[3] & 0x18) && (!svga->gdcreg[1] || svga->set_reset_disabled)) {
                for (; i < count; i++) {
                    if ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = val;
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = val;
                    }
                }
                return;
            } else {
                for (; i < count; i++) {
                    if (svga->gdcreg[1] & (1 << i))
                        vall.b[i] = !!(svga->gdcreg[0] & (1 << i)) * 0xff;
                    else
                        vall.b[i] = val;
                }
            }
            break;
        case 1:
            for (; i < count; i++) {
                if ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) {
                    if (writemask2 & (0x80 >> i))
                        svga->vram[addr | i] = svga->latch.b[i];
                } else {
                    if (writemask2 & (1 << i))
                        svga->vram[addr | i] = svga->latch.b[i];
                }
            }
            return;
        case 2:
            for (; i < count; i++)
                vall.b[i] = !!(val & (1 << i)) * 0xff;

            if (!(svga->gdcreg[3] & 0x18) && (!svga->gdcreg[1] || svga->set_reset_disabled)) {
                for (i = orig_i; i < count; i++) {
                    if ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | (svga->latch.b[i] & ~svga->gdcreg[8]);
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | (svga->latch.b[i] & ~svga->gdcreg[8]);
                    }
                }
                return;
            }
            break;
        case 3:
            val = ((val >> (svga->gdcreg[3] & 7)) | (val << (8 - (svga->gdcreg[3] & 7))));
            wm  = svga->gdcreg[8];
            svga->gdcreg[8] &= val;

            for (i = 0; i < count; i++)
                vall.b[i] = !!(svga->gdcreg[0] & (1 << i)) * 0xff;

            reset_wm = 1;
            break;
        default:
            if (svga->ven_write)
                svga->ven_write(svga, val, addr);
            return;
    }

    switch (svga->gdcreg[3] & 0x18) {
        case 0x00: /* Set */
            for (i = orig_i; i < count; i++) {
                if ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) {
                    if (writemask2 & (0x80 >> i))
                        svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | (svga->latch.b[i] & ~svga->gdcreg[8]);
                } else {
                    if (writemask2 & (1 << i))
                        svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | (svga->latch.b[i] & ~svga->gdcreg[8]);
                }
            }
            break;
        case 0x08: /* AND */
            for (i = orig_i; i < count; i++) {
                if ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) {
                    if (writemask2 & (0x80 >> i))
                        svga->vram[addr | i] = (vall.b[i] | ~svga->gdcreg[8]) & svga->latch.b[i];
                } else {
                    if (writemask2 & (1 << i))
                        svga->vram[addr | i] = (vall.b[i] | ~svga->gdcreg[8]) & svga->latch.b[i];
                }
            }
            break;
        case 0x10: /* OR */
            for (i = orig_i; i < count; i++) {
                if ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) {
                    if (writemask2 & (0x80 >> i))
                        svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | svga->latch.b[i];
                } else {
                    if (writemask2 & (1 << i))
                        svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | svga->latch.b[i];
                }
            }
            break;
        case 0x18: /* XOR */
            for (i = orig_i; i < count; i++) {
                if ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8)) {
                    if (writemask2 & (0x80 >> i))
                        svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) ^ svga->latch.b[i];
                } else {
                    if (writemask2 & (1 << i))
                        svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) ^ svga->latch.b[i];
                }
            }
            break;

        default:
            break;
    }

    if (reset_wm)
        svga->gdcreg[8] = wm;
}

static __inline uint8_t
svga_read_common(uint32_t addr, uint8_t linear, void *priv)
{
    svga_t  *svga       = (svga_t *) priv;
    uint32_t latch_addr = 0;
    int      readplane  = svga->readplane;
    uint8_t  count;
    uint8_t  temp;
    uint8_t  ret = 0x00;

    if (svga->adv_flags & FLAG_ADDR_BY8)
        readplane = svga->gdcreg[4] & 7;

    cycles -= video_timing_get(&svga->timing)->read_b;

    if (!linear) {
        (void) xga_read_test(addr, svga);
        addr = svga_decode_addr(svga, addr, 0);
        if (addr == 0xffffffff)
            return 0xff;
    }

    count = 2;
    if (svga->adv_flags & FLAG_LATCH8)
        count = 3;

    latch_addr = (addr << count) & svga->decode_mask;
    count      = (1 << count);

    if (svga->adv_flags & FLAG_ADDR_BY16)
        addr <<= 4;
    else if (svga->adv_flags & FLAG_ADDR_BY8)
        addr <<= 3;
    else if ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) {
        addr &= svga->decode_mask;
        if (svga->translate_address)
            addr = svga->translate_address(addr, priv);
        if (addr >= svga->vram_max)
            return 0xff;
        latch_addr = (addr & svga->vram_mask) & ~3;
        for (uint8_t i = 0; i < count; i++)
            svga->latch.b[i] = svga->vram[latch_addr | i];
        return svga->vram[addr & svga->vram_mask];
    } else if (svga->chain4 && !svga->force_old_addr) {
        readplane = addr & 3;
        addr      = ((addr & 0xfffc) << 2) | ((addr & 0x30000) >> 14) | (addr & ~0x3ffff);
        latch_addr = addr;
    } else if (svga->chain2_read) {
        readplane = (readplane & 2) | (addr & 1);
        addr = svga_chain2_address(svga, addr);
        if (svga->chain2_page_select)
            latch_addr = addr;
    } else
        addr <<= 2;

    addr &= svga->decode_mask;

    if (svga->translate_address) {
        latch_addr = svga->translate_address(latch_addr, priv);
        addr       = svga->translate_address(addr, priv);
    }

    /* standard VGA latched access */
    if (latch_addr >= svga->vram_max) {
        for (uint8_t i = 0; i < count; i++)
            svga->latch.b[i] = 0xff;
    } else {
        latch_addr &= svga->vram_mask;

        for (uint8_t i = 0; i < count; i++)
            svga->latch.b[i] = svga->vram[latch_addr | i];
    }

    if (addr >= svga->vram_max)
        return 0xff;

    addr &= svga->vram_mask;

    if (svga->readmode) {
        temp = 0xff;

        for (uint8_t pixel = 0; pixel < 8; pixel++) {
            for (uint8_t plane = 0; plane < count; plane++) {
                if (svga->colournocare & (1 << plane)) {
                    /* If we care about a plane, and the pixel has a mismatch on it, clear its bit. */
                    if (((svga->latch.b[plane] >> pixel) & 1) != ((svga->colourcompare >> plane) & 1))
                        temp &= ~(1 << pixel);
                }
            }
        }

        ret = temp;
    } else
        ret = svga->vram[addr | readplane];

    return ret;
}

void
svga_write(uint32_t addr, uint8_t val, void *priv)
{
    svga_write_common(addr, val, 0, priv);
}

void
svga_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_write_common(addr, val, 1, priv);
}

uint8_t
svga_read(uint32_t addr, void *priv)
{
    return svga_read_common(addr, 0, priv);
}

uint8_t
svga_read_linear(uint32_t addr, void *priv)
{
    return svga_read_common(addr, 1, priv);
}

void
svga_writeb_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        svga_write_linear(addr, val, priv);
        return;
    }

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
    svga->vram[addr]              = val;
}

/* The bus charge of a word/dword access on the slow (planar, latched or
   raster-op) path. On an ISA or MCA card it crosses the bus once at the
   card's word/dword timing even though the card splits it into byte
   operations (a 32-bit write to a 16-bit card is two 16-bit bus cycles, not
   four byte ones). On the other buses a card's word/dword timing can be
   below its byte timing (Rage 128 and Banshee: write_b 2, write_l 1), where
   a single charge would make a dword cheaper than one byte, so the slow
   path keeps one byte charge per byte. */
static __inline int
svga_slow_charge(const svga_t *svga, int timing, int timing_b, int nbytes)
{
    const video_timings_t *t = svga->timing.desc;

    if (t && ((t->type == VIDEO_ISA) || (t->type == VIDEO_MCA)))
        return timing;

    return timing_b * nbytes;
}

/* A word or dword in write modes 0-3 with the standard four-plane
   addressing: the same VRAM, changedvram and fullchange results as one
   svga_write_common() call per byte, lowest byte first, with the register
   state read once per access. Nothing a byte writes (VRAM, changedvram,
   fullchange, the XGA test state) is read back by the next byte, and the
   latches are only loaded by reads. */
static void
svga_write_planar(svga_t *svga, uint32_t addr, uint32_t val, int nbytes, uint8_t linear)
{
    uint8_t *const       vram        = svga->vram;
    uint8_t *const       changedvram = svga->changedvram;
    const int            framecount  = svga->monitor->mon_changeframecount;
    const uint32_t       decode_mask = svga->decode_mask;
    const uint32_t       vram_max    = svga->vram_max;
    const uint32_t       vram_mask   = svga->vram_mask;
    uint32_t           (*translate)(uint32_t addr, void *priv) = svga->translate_address;
    const uint8_t        writemode   = svga->writemode;
    const uint8_t        writemask   = svga->writemask;
    const int            text        = !(svga->gdcreg[6] & 1);
    const int            chain4_byte = (svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only;
    const int            chain4      = svga->chain4;
    const int            chain2      = svga->chain2_write;
    const uint8_t        rot         = svga->gdcreg[3] & 7;
    const uint8_t        rop         = svga->gdcreg[3] & 0x18;
    const uint8_t        bitmask     = svga->gdcreg[8];
    const uint8_t        sr_enable   = svga->gdcreg[1];
    const uint8_t        sr_value    = svga->gdcreg[0];
    const int            mode0_plain = (bitmask == 0xff) && !rop && (!sr_enable || svga->set_reset_disabled);
    uint8_t              latch[4];
    uint8_t              sr[4];

    for (uint8_t i = 0; i < 4; i++) {
        latch[i] = svga->latch.b[i];
        sr[i]    = !!(sr_value & (1 << i)) * 0xff;
    }

    for (int n = 0; n < nbytes; n++, addr++, val >>= 8) {
        uint32_t a          = addr;
        uint8_t  b          = val & 0xff;
        uint8_t  writemask2 = writemask;
        uint8_t  vall[4];
        uint8_t  mask;

        if (!linear) {
            xga_write_test(a, b, svga);
            a = svga_decode_addr(svga, a, 1);
            if (a == 0xffffffff)
                continue;
        }

        if (text)
            svga->fullchange = framecount;

        if (chain4_byte) {
            writemask2 &= 1 << (a & 3);
            a &= ~3;
        } else if (chain4) {
            writemask2 &= 1 << (a & 3);
            if (!linear)
                a &= ~3;
            a = ((a & 0xfffc) << 2) | ((a & 0x30000) >> 14) | (a & ~0x3ffff);
        } else if (chain2) {
            writemask2 &= 0x5 << (a & 1);
            a = svga_chain2_address(svga, a);
        } else
            a <<= 2;

        if (!writemask2)
            continue;

        a &= decode_mask;

        if (translate)
            a = translate(a, svga);

        if (a >= vram_max)
            continue;

        a &= vram_mask;

        changedvram[a >> 12] = framecount;

        switch (writemode) {
            case 0:
                b = ((b >> rot) | (b << (8 - rot)));
                if (mode0_plain) {
                    for (uint8_t i = 0; i < 4; i++) {
                        if (writemask2 & (1 << i))
                            vram[a | i] = b;
                    }
                    continue;
                }
                for (uint8_t i = 0; i < 4; i++)
                    vall[i] = (sr_enable & (1 << i)) ? sr[i] : b;
                mask = bitmask;
                break;
            case 1:
                for (uint8_t i = 0; i < 4; i++) {
                    if (writemask2 & (1 << i))
                        vram[a | i] = latch[i];
                }
                continue;
            case 2:
                for (uint8_t i = 0; i < 4; i++)
                    vall[i] = !!(b & (1 << i)) * 0xff;
                mask = bitmask;
                break;
            default:
                b = ((b >> rot) | (b << (8 - rot)));
                for (uint8_t i = 0; i < 4; i++)
                    vall[i] = sr[i];
                mask = bitmask & b;
                break;
        }

        for (uint8_t i = 0; i < 4; i++) {
            if (!(writemask2 & (1 << i)))
                continue;
            switch (rop) {
                case 0x00: /* Set */
                    vram[a | i] = (vall[i] & mask) | (latch[i] & ~mask);
                    break;
                case 0x08: /* AND */
                    vram[a | i] = (vall[i] | ~mask) & latch[i];
                    break;
                case 0x10: /* OR */
                    vram[a | i] = (vall[i] & mask) | latch[i];
                    break;
                default: /* XOR */
                    vram[a | i] = (vall[i] & mask) ^ latch[i];
                    break;
            }
        }
    }
}

void
svga_writew_common(uint32_t addr, uint16_t val, uint8_t linear, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        int bus_cycles = cycles - svga_slow_charge(svga, video_timing_get(&svga->timing)->write_w, video_timing_get(&svga->timing)->write_b, 2);
        if ((svga->writemode < 4) && !(svga->adv_flags & (FLAG_ADDR_BY8 | FLAG_ADDR_BY16 | FLAG_LATCH8 | FLAG_EXT_WRITE)))
            svga_write_planar(svga, addr, val, 2, linear);
        else {
            svga_write_common(addr, val, linear, priv);
            svga_write_common(addr + 1, val >> 8, linear, priv);
        }
        cycles = bus_cycles;
        return;
    }

    cycles -= video_timing_get(&svga->timing)->write_w;

    if (!linear) {
        xga_write_test(addr, val & 0xff, svga);
        xga_write_test(addr + 1, val >> 8, svga);
        addr = svga_decode_addr(svga, addr, 1);

        if (addr == 0xffffffff)
            return;
    }

    addr &= svga->decode_mask;
    if (svga->translate_address) {
        uint32_t addr2 = svga->translate_address(addr, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = val & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        addr2 = svga->translate_address(addr + 1, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = (val >> 8) & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        return;
    }
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;

    svga->changedvram[addr >> 12]   = svga->monitor->mon_changeframecount;
    *(uint16_t *) &svga->vram[addr] = val;
}

void
svga_writew(uint32_t addr, uint16_t val, void *priv)
{
    svga_writew_common(addr, val, 0, priv);
}

void
svga_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    svga_writew_common(addr, val, 1, priv);
}

void
svga_writel_common(uint32_t addr, uint32_t val, uint8_t linear, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        int bus_cycles = cycles - svga_slow_charge(svga, video_timing_get(&svga->timing)->write_l, video_timing_get(&svga->timing)->write_b, 4);
        if ((svga->writemode < 4) && !(svga->adv_flags & (FLAG_ADDR_BY8 | FLAG_ADDR_BY16 | FLAG_LATCH8 | FLAG_EXT_WRITE)))
            svga_write_planar(svga, addr, val, 4, linear);
        else {
            svga_write_common(addr, val, linear, priv);
            svga_write_common(addr + 1, val >> 8, linear, priv);
            svga_write_common(addr + 2, val >> 16, linear, priv);
            svga_write_common(addr + 3, val >> 24, linear, priv);
        }
        cycles = bus_cycles;
        return;
    }

    cycles -= video_timing_get(&svga->timing)->write_l;

    if (!linear) {
        xga_write_test(addr, val & 0xff, svga);
        xga_write_test(addr + 1, (val >> 8) & 0xff, svga);
        xga_write_test(addr + 2, (val >> 16) & 0xff, svga);
        xga_write_test(addr + 3, (val >> 24) & 0xff, svga);
        addr = svga_decode_addr(svga, addr, 1);

        if (addr == 0xffffffff)
            return;
    }

    addr &= svga->decode_mask;
    if (svga->translate_address) {
        uint32_t addr2 = svga->translate_address(addr, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = val & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        addr2 = svga->translate_address(addr + 1, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = (val >> 8) & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        addr2 = svga->translate_address(addr + 2, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = (val >> 16) & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        addr2 = svga->translate_address(addr + 3, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = (val >> 24) & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        return;
    }
    if (addr >= svga->vram_max)
        return;

    addr &= svga->vram_mask;

    svga->changedvram[addr >> 12]   = svga->monitor->mon_changeframecount;
    *(uint32_t *) &svga->vram[addr] = val;
}

void
svga_writel(uint32_t addr, uint32_t val, void *priv)
{
    svga_writel_common(addr, val, 0, priv);
}

void
svga_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    svga_writel_common(addr, val, 1, priv);
}

uint8_t
svga_readb_linear(uint32_t addr, void *priv)
{
    const svga_t *svga = (svga_t *) priv;

    if (!svga->fast)
        return svga_read_linear(addr, priv);

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xff;

    return svga->vram[addr & svga->vram_mask];
}

uint16_t
svga_readw_common(uint32_t addr, uint8_t linear, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        int      bus_cycles = cycles - svga_slow_charge(svga, video_timing_get(&svga->timing)->read_w, video_timing_get(&svga->timing)->read_b, 2);
        uint16_t ret        = svga_read_common(addr, linear, priv) | (svga_read_common(addr + 1, linear, priv) << 8);
        cycles              = bus_cycles;
        return ret;
    }

    cycles -= video_timing_get(&svga->timing)->read_w;

    if (!linear) {
        (void) xga_read_test(addr, svga);
        (void) xga_read_test(addr + 1, svga);
        addr = svga_decode_addr(svga, addr, 0);
        if (addr == 0xffffffff)
            return 0xffff;
    }

    addr &= svga->decode_mask;
    if (svga->translate_address) {
        uint8_t  val1  = 0xff;
        uint8_t  val2  = 0xff;
        uint32_t addr2 = svga->translate_address(addr, priv);
        if (addr2 < svga->vram_max)
            val1 = svga->vram[addr2 & svga->vram_mask];
        addr2 = svga->translate_address(addr + 1, priv);
        if (addr2 < svga->vram_max)
            val2 = svga->vram[addr2 & svga->vram_mask];
        return (val2 << 8) | val1;
    }
    if (addr >= svga->vram_max)
        return 0xffff;

    return *(uint16_t *) &svga->vram[addr & svga->vram_mask];
}

uint16_t
svga_readw(uint32_t addr, void *priv)
{
    return svga_readw_common(addr, 0, priv);
}

uint16_t
svga_readw_linear(uint32_t addr, void *priv)
{
    return svga_readw_common(addr, 1, priv);
}

uint32_t
svga_readl_common(uint32_t addr, uint8_t linear, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        int      bus_cycles = cycles - svga_slow_charge(svga, video_timing_get(&svga->timing)->read_l, video_timing_get(&svga->timing)->read_b, 4);
        uint32_t ret        = svga_read_common(addr, linear, priv) | (svga_read_common(addr + 1, linear, priv) << 8) | (svga_read_common(addr + 2, linear, priv) << 16) | (svga_read_common(addr + 3, linear, priv) << 24);
        cycles              = bus_cycles;
        return ret;
    }

    cycles -= video_timing_get(&svga->timing)->read_l;

    if (!linear) {
        (void) xga_read_test(addr, svga);
        (void) xga_read_test(addr + 1, svga);
        (void) xga_read_test(addr + 2, svga);
        (void) xga_read_test(addr + 3, svga);
        addr = svga_decode_addr(svga, addr, 0);
        if (addr == 0xffffffff)
            return 0xffffffff;
    }

    addr &= svga->decode_mask;
    if (svga->translate_address) {
        uint8_t  val1  = 0xff;
        uint8_t  val2  = 0xff;
        uint8_t  val3  = 0xff;
        uint8_t  val4  = 0xff;
        uint32_t addr2 = svga->translate_address(addr, priv);
        if (addr2 < svga->vram_max)
            val1 = svga->vram[addr2 & svga->vram_mask];
        addr2 = svga->translate_address(addr + 1, priv);
        if (addr2 < svga->vram_max)
            val2 = svga->vram[addr2 & svga->vram_mask];
        addr2 = svga->translate_address(addr + 2, priv);
        if (addr2 < svga->vram_max)
            val3 = svga->vram[addr2 & svga->vram_mask];
        addr2 = svga->translate_address(addr + 3, priv);
        if (addr2 < svga->vram_max)
            val4 = svga->vram[addr2 & svga->vram_mask];
        return (val4 << 24) | (val3 << 16) | (val2 << 8) | val1;
    }
    if (addr >= svga->vram_max)
        return 0xffffffff;

    return *(uint32_t *) &svga->vram[addr & svga->vram_mask];
}

uint32_t
svga_readl(uint32_t addr, void *priv)
{
    return svga_readl_common(addr, 0, priv);
}

uint32_t
svga_readl_linear(uint32_t addr, void *priv)
{
    return svga_readl_common(addr, 1, priv);
}
