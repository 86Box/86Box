/* NEC PC-9821 PEGC registers and packed/planar VRAM access. */

#include <string.h>
#include "vid_pc98_core.h"

void
pc98_pegc_reset(pc98_video_t *v)
{
    v->pegc_palette_index  = 0;
    v->pegc_palette_active = false;
    v->pegc_packed_mode    = true;
    v->pegc_linear_enabled = false;
    memset(v->pegc_palette, 0, sizeof(v->pegc_palette));
    memset(v->pegc_bank, 0, sizeof(v->pegc_bank));
    memset(v->pegc_regs, 0, sizeof(v->pegc_regs));
    memset(v->pegc_pattern, 0, sizeof(v->pegc_pattern));
    v->pegc_pattern_mask = 31;
    v->pegc_remain       = 0;
    v->pegc_first_r      = true;
    v->pegc_first_w      = true;
    v->pegc_shift_cnt    = 0;
    v->pegc_latch_width  = 0;
    memset(v->pegc_shift_buf, 0, sizeof(v->pegc_shift_buf));
}

static uint32_t
pegc_pattern_read_bits(const pc98_video_t *v, unsigned slot, unsigned lane_bit, unsigned bit_count)
{
    const uint16_t rop = (uint16_t) (v->pegc_regs[0x08] | ((uint16_t) v->pegc_regs[0x09] << 8));
    if (rop & 0x8000u) {
        if (slot >= 32u || lane_bit != 0u)
            return 0u;
        return v->pegc_pattern[slot];
    }
    if (slot >= 8u)
        return 0u;
    uint32_t ret = 0u;
    for (unsigned i = 0; i < bit_count && (lane_bit + i) < 32u; i++) {
        if (v->pegc_pattern[lane_bit + i] & (1u << slot))
            ret |= (1u << i);
    }
    return ret;
}

static void
pegc_pattern_write_bits(pc98_video_t *v, unsigned slot, unsigned lane_bit, unsigned bit_count, uint32_t data)
{
    if (!v->has_pegc_planar)
        return;
    const uint16_t rop = (uint16_t) (v->pegc_regs[0x08] | ((uint16_t) v->pegc_regs[0x09] << 8));
    if (rop & 0x8000u) {
        if (slot < 32u && lane_bit == 0u)
            v->pegc_pattern[slot] = (uint8_t) data;
        return;
    }
    v->pegc_pattern_mask = (bit_count == 32u) ? 31u : 15u;
    if (slot >= 8u)
        return;
    const uint8_t pbit = (uint8_t) (1u << slot);
    for (unsigned i = 0; i < bit_count && (lane_bit + i) < 32u; i++) {
        if (data & (1u << i))
            v->pegc_pattern[lane_bit + i] |= pbit;
        else
            v->pegc_pattern[lane_bit + i] &= (uint8_t) ~pbit;
    }
}

uint8_t
pc98_pegc_mmio_read8(pc98_video_t *v, uint32_t off)
{
    off &= 0x7fffu;
    if (off == 0x0004u)
        return v->pegc_bank[0] & 0x0fu;
    if (off == 0x0006u)
        return v->pegc_bank[1] & 0x0fu;
    if (off == 0x0100u)
        return v->pegc_packed_mode ? 0x00u : 0x01u;
    if (off == 0x0102u)
        return v->pegc_linear_enabled ? 0x01u : 0x00u;
    if (off >= 0x0104u && off <= 0x011fu)
        return v->pegc_regs[off - 0x0100u];
    if (off >= 0x0120u && off <= 0x019fu) {
        const unsigned rel = off - 0x0120u;
        return (uint8_t) pegc_pattern_read_bits(v, rel >> 2, (rel & 3u) * 8u, 8u);
    }
    return 0x00u;
}

uint16_t
pc98_pegc_mmio_read16(pc98_video_t *v, uint32_t off)
{
    off &= 0x7fffu;
    if ((off >= 0x0120u && off <= 0x019eu) && !(off & 1u)) {
        const unsigned rel = off - 0x0120u;
        return (uint16_t) pegc_pattern_read_bits(v, rel >> 2, (rel & 3u) * 8u, 16u);
    }
    return (uint16_t) (pc98_pegc_mmio_read8(v, off) |
                       ((uint16_t) pc98_pegc_mmio_read8(v, off + 1u) << 8));
}

uint32_t
pc98_pegc_mmio_read32(pc98_video_t *v, uint32_t off)
{
    off &= 0x7fffu;
    if ((off >= 0x0120u && off <= 0x019cu) && !(off & 3u)) {
        const unsigned rel = off - 0x0120u;
        return pegc_pattern_read_bits(v, rel >> 2, 0u, 32u);
    }
    return (uint32_t) pc98_pegc_mmio_read16(v, off) |
           ((uint32_t) pc98_pegc_mmio_read16(v, off + 2u) << 16);
}

/* A real PC-9821Xe10 has only the packed mode: E0100h and E0104h-E019Fh read 0
 * whatever is written, while the banks and E0102h work (MiSTer_PC9821
 * docs/probes/XAUTO2-XE10-PEGCR.TXT).  The PC-9801BX4 shares its board and
 * firmware, so it is assumed to be the same.  Without has_pegc_planar those
 * registers drop writes and keep their reset value, 0. */
void
pc98_pegc_mmio_write8(pc98_video_t *v, uint32_t off, uint8_t val)
{
    off &= 0x7fffu;
    if (off == 0x0004u) {
        v->pegc_bank[0] = val & 0x0fu;
    } else if (off == 0x0006u) {
        v->pegc_bank[1] = val & 0x0fu;
    } else if (off == 0x0100u) {
        if (!v->has_pegc_planar)
            return;
        v->pegc_packed_mode = !(val & 0x01u);
        v->pegc_remain      = 0;
        v->pegc_shift_cnt   = 0;
        v->pegc_first_r     = true;
        v->pegc_first_w     = true;
    } else if (off == 0x0102u) {
        v->pegc_linear_enabled = (val & 0x01u) != 0;
    } else if (off >= 0x0104u && off <= 0x011fu) {
        if (v->has_pegc_planar)
            v->pegc_regs[off - 0x0100u] = val;
    } else if (off >= 0x0120u && off <= 0x019fu) {
        const unsigned rel = off - 0x0120u;
        pegc_pattern_write_bits(v, rel >> 2, (rel & 3u) * 8u, 8u, val);
    }
}

void
pc98_pegc_mmio_write16(pc98_video_t *v, uint32_t off, uint16_t val)
{
    off &= 0x7fffu;
    if ((off >= 0x0120u && off <= 0x019eu) && !(off & 1u)) {
        const unsigned rel = off - 0x0120u;
        pegc_pattern_write_bits(v, rel >> 2, (rel & 3u) * 8u, 16u, val);
        return;
    }
    pc98_pegc_mmio_write8(v, off, (uint8_t) val);
    pc98_pegc_mmio_write8(v, off + 1u, (uint8_t) (val >> 8));
}

void
pc98_pegc_mmio_write32(pc98_video_t *v, uint32_t off, uint32_t val)
{
    off &= 0x7fffu;
    if ((off >= 0x0120u && off <= 0x019cu) && !(off & 3u)) {
        const unsigned rel = off - 0x0120u;
        pegc_pattern_write_bits(v, rel >> 2, 0u, 32u, val);
        return;
    }
    pc98_pegc_mmio_write16(v, off, (uint16_t) val);
    pc98_pegc_mmio_write16(v, off + 2u, (uint16_t) (val >> 16));
}

/* E0112h/E0113h expose the fifth shift bit only on a 32-bit VRAM cycle. */
static uint32_t
pegc_planar_read(pc98_video_t *v, uint32_t addr, unsigned width)
{
    uint32_t       ret        = 0;
    const uint8_t  plane_mask = v->pegc_regs[0x04];
    const uint8_t  pal1       = v->pegc_regs[0x14];
    const uint16_t rop        = (uint16_t) (v->pegc_regs[0x08] | ((uint16_t) v->pegc_regs[0x09] << 8));
    const bool     cpu_data   = (rop & 0x0100u) != 0;
    const bool     shift_dir  = (rop & 0x0200u) != 0;
    const bool     pat_update = (rop & 0x2000u) != 0;

    if (pat_update)
        v->pegc_pattern_mask = width - 1u;

    for (unsigned i = 0; i < width; i++) {
        const uint32_t tmp        = (addr + (shift_dir ? width - 1u - i : i)) & 0x7ffffu;
        const uint8_t  pixel_data = v->ext_gvram[tmp];

        if (!((pixel_data ^ pal1) & (uint8_t) ~plane_mask))
            ret |= UINT32_C(1) << i;

        if (pat_update)
            v->pegc_pattern[tmp & v->pegc_pattern_mask] = pixel_data;
    }

    if (!cpu_data) {
        v->pegc_latch_width = 0;
        if (v->pegc_remain == 0u) {
            v->pegc_remain  = (uint16_t) (((v->pegc_regs[0x10] | ((uint16_t) v->pegc_regs[0x11] << 8)) & 0x0fffu) + 1u);
            v->pegc_first_w = true;
            v->pegc_first_r = true;
            v->pegc_shift_cnt = 0;
        }
        const unsigned src_shift  = v->pegc_first_r ? (v->pegc_regs[0x12] & (width - 1u)) : 0u;
        const unsigned read_count = width - src_shift;
        for (unsigned i = 0; i < read_count; i++) {
            const unsigned pos = src_shift + i;
            const uint32_t tmp = (addr + (shift_dir ? width - 1u - pos : pos)) & 0x7ffffu;
            if (v->pegc_shift_cnt < sizeof(v->pegc_shift_buf))
                v->pegc_shift_buf[v->pegc_shift_cnt++] = v->ext_gvram[tmp];
        }
        v->pegc_first_r = false;
    }

    return ret;
}

static void
pegc_planar_write(pc98_video_t *v, uint32_t addr, uint32_t data, unsigned width)
{
    const uint8_t  plane_mask = v->pegc_regs[0x04];
    const uint16_t rop        = (uint16_t) (v->pegc_regs[0x08] | ((uint16_t) v->pegc_regs[0x09] << 8));
    const uint32_t pixel_mask = (uint32_t) v->pegc_regs[0x0c] |
                                ((uint32_t) v->pegc_regs[0x0d] << 8) |
                                ((uint32_t) v->pegc_regs[0x0e] << 16) |
                                ((uint32_t) v->pegc_regs[0x0f] << 24);
    const bool     cpu_data    = (rop & 0x0100u) != 0;
    const bool     shift_dir   = (rop & 0x0200u) != 0;
    const uint8_t  ropmethod   = (uint8_t) ((rop >> 10) & 3u);
    const bool     ropupdmode  = (rop & 0x1000u) != 0;
    const uint8_t  pal1        = v->pegc_regs[0x14];
    const uint8_t  pal2        = v->pegc_regs[0x18];

    if (v->pegc_remain == 0u) {
        v->pegc_remain    = (uint16_t) (((v->pegc_regs[0x10] | ((uint16_t) v->pegc_regs[0x11] << 8)) & 0x0fffu) + 1u);
        v->pegc_first_w   = true;
        v->pegc_first_r   = true;
        v->pegc_shift_cnt = 0;
    }

    const unsigned dst_shift = v->pegc_first_w ? (v->pegc_regs[0x13] & (width - 1u)) : 0u;

    if (cpu_data) {
        const unsigned src_shift = v->pegc_first_r ? (v->pegc_regs[0x12] & (width - 1u)) : 0u;
        v->pegc_latch_width = 0;
        for (unsigned i = src_shift; i < width; i++) {
            const unsigned bit_idx = i ^ 7u; /* Pixels run from MSB to LSB within a byte. */
            if (v->pegc_shift_cnt < sizeof(v->pegc_shift_buf))
                v->pegc_shift_buf[v->pegc_shift_cnt++] = (data & (UINT32_C(1) << bit_idx)) ? 0xffu : 0x00u;
        }
        v->pegc_first_r = false;
    }

    unsigned process_count = width - dst_shift;
    if (process_count > v->pegc_remain)
        process_count = v->pegc_remain;
    /* An underfilled shifter must not consume pixels or advance the destination. */
    if (process_count > v->pegc_shift_cnt) {
        if (v->pegc_latch_width != width || v->pegc_remain != width ||
            dst_shift || (v->pegc_regs[0x12] & (width - 1u)))
            return;
        v->pegc_shift_cnt = (uint8_t) width;
    }

    for (unsigned i = 0; i < process_count; i++) {
        const unsigned p_idx          = i + dst_shift;
        const uint32_t tmp            = (addr + (shift_dir ? width - 1u - p_idx : p_idx)) & 0x7ffffu;
        const uint32_t pixel_mask_pos = UINT32_C(1) << (p_idx ^ 7u);

        if (pixel_mask & pixel_mask_pos) {
            const uint8_t src = v->pegc_shift_buf[i];
            const uint8_t dst = v->ext_gvram[tmp];

            if (ropupdmode) {
                uint8_t c4 = 0, c8 = 0, res = 0;
                if (ropmethod == 0u) {
                    c4 = c8 = v->pegc_pattern[tmp & v->pegc_pattern_mask];
                } else if (ropmethod == 1u) {
                    c4 = c8 = pal2;
                } else if (ropmethod == 2u) {
                    c4 = c8 = pal1;
                } else {
                    c4 = pal1;
                    c8 = pal2;
                }
                if (rop & 0x80u) res |= (uint8_t) (src & dst & c4);
                if (rop & 0x40u) res |= (uint8_t) (src & dst & (uint8_t) ~c4);
                if (rop & 0x20u) res |= (uint8_t) (src & (uint8_t) ~dst & c4);
                if (rop & 0x10u) res |= (uint8_t) (src & (uint8_t) ~dst & (uint8_t) ~c4);
                if (rop & 0x08u) res |= (uint8_t) ((uint8_t) ~src & dst & c8);
                if (rop & 0x04u) res |= (uint8_t) ((uint8_t) ~src & dst & (uint8_t) ~c8);
                if (rop & 0x02u) res |= (uint8_t) ((uint8_t) ~src & (uint8_t) ~dst & c8);
                if (rop & 0x01u) res |= (uint8_t) ((uint8_t) ~src & (uint8_t) ~dst & (uint8_t) ~c8);

                v->ext_gvram[tmp] = (uint8_t) ((dst & plane_mask) | (res & (uint8_t) ~plane_mask));
            } else {
                v->ext_gvram[tmp] = (uint8_t) ((src & (uint8_t) ~plane_mask) | (dst & plane_mask));
            }
        }
        v->pegc_remain--;
    }

    if (v->pegc_remain == 0u) {
        v->pegc_latch_width = (process_count == width && v->pegc_shift_cnt == width) ? (uint8_t) width : 0;
        v->pegc_first_w     = true;
        v->pegc_first_r     = true;
        v->pegc_shift_cnt   = 0;
    } else {
        v->pegc_first_w = false;
        const unsigned rem = v->pegc_shift_cnt - process_count;
        for (unsigned i = 0; i < rem; i++)
            v->pegc_shift_buf[i] = v->pegc_shift_buf[i + process_count];
        v->pegc_shift_cnt = (uint8_t) rem;
    }
}

uint8_t
pc98_pegc_vram_read8(pc98_video_t *v, uint32_t off)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return 0xffu;
    if (v->pegc_packed_mode) {
        const uint32_t addr = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
        return v->ext_gvram[addr];
    }
    const uint16_t w = (uint16_t) pegc_planar_read(v, (off & ~1u) * 8u, 16u);
    return (off & 1u) ? (uint8_t) (w >> 8) : (uint8_t) w;
}

uint16_t
pc98_pegc_vram_read16(pc98_video_t *v, uint32_t off)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return 0xffffu;
    if (v->pegc_packed_mode) {
        if ((off & 0x7fffu) <= 0x7ffeu) {
            const uint32_t addr = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
            return (uint16_t) (v->ext_gvram[addr] | ((uint16_t) v->ext_gvram[addr + 1u] << 8));
        }
        return (uint16_t) (pc98_pegc_vram_read8(v, off) | ((uint16_t) pc98_pegc_vram_read8(v, off + 1u) << 8));
    }
    if (!(off & 1u))
        return (uint16_t) pegc_planar_read(v, off * 8u, 16u);
    const uint8_t lo = pc98_pegc_vram_read8(v, off);
    return (uint16_t) (lo | ((uint16_t) pc98_pegc_vram_read8(v, off + 1u) << 8));
}

uint32_t
pc98_pegc_vram_read32(pc98_video_t *v, uint32_t off)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return 0xffffffffu;
    if (v->pegc_packed_mode && (off & 0x7fffu) <= 0x7ffcu) {
        const uint32_t addr = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
        return (uint32_t) v->ext_gvram[addr] |
               ((uint32_t) v->ext_gvram[addr + 1u] << 8) |
               ((uint32_t) v->ext_gvram[addr + 2u] << 16) |
               ((uint32_t) v->ext_gvram[addr + 3u] << 24);
    }
    if (!v->pegc_packed_mode && !(off & 3u))
        return pegc_planar_read(v, off * 8u, 32u);
    const uint16_t lo = pc98_pegc_vram_read16(v, off);
    return (uint32_t) lo | ((uint32_t) pc98_pegc_vram_read16(v, off + 2u) << 16);
}

void
pc98_pegc_vram_write8(pc98_video_t *v, uint32_t off, uint8_t val)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return;
    if (v->pegc_packed_mode) {
        const uint32_t addr = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
        v->ext_gvram[addr]  = val;
        return;
    }
    pegc_planar_write(v, (off & ~1u) * 8u, (off & 1u) ? ((uint32_t) val << 8) : val, 16u);
}

void
pc98_pegc_vram_write16(pc98_video_t *v, uint32_t off, uint16_t val)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return;
    if (v->pegc_packed_mode) {
        if ((off & 0x7fffu) <= 0x7ffeu) {
            const uint32_t addr     = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
            v->ext_gvram[addr]      = (uint8_t) val;
            v->ext_gvram[addr + 1u] = (uint8_t) (val >> 8);
            return;
        }
        pc98_pegc_vram_write8(v, off, (uint8_t) val);
        pc98_pegc_vram_write8(v, off + 1u, (uint8_t) (val >> 8));
        return;
    }
    if (!(off & 1u)) {
        pegc_planar_write(v, off * 8u, val, 16u);
        return;
    }
    pc98_pegc_vram_write8(v, off, (uint8_t) val);
    pc98_pegc_vram_write8(v, off + 1u, (uint8_t) (val >> 8));
}

void
pc98_pegc_vram_write32(pc98_video_t *v, uint32_t off, uint32_t val)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return;
    if (v->pegc_packed_mode && (off & 0x7fffu) <= 0x7ffcu) {
        const uint32_t addr     = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
        v->ext_gvram[addr]      = (uint8_t) val;
        v->ext_gvram[addr + 1u] = (uint8_t) (val >> 8);
        v->ext_gvram[addr + 2u] = (uint8_t) (val >> 16);
        v->ext_gvram[addr + 3u] = (uint8_t) (val >> 24);
        return;
    }
    if (!v->pegc_packed_mode && !(off & 3u)) {
        pegc_planar_write(v, off * 8u, val, 32u);
        return;
    }
    pc98_pegc_vram_write16(v, off, (uint16_t) val);
    pc98_pegc_vram_write16(v, off + 2u, (uint16_t) (val >> 16));
}
