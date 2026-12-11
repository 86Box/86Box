/* SPDX-License-Identifier: GPL-2.0-or-later
 * Verite V2200 CPU state initialization and JIT runtime C helper routines.
 */
#include "vrd_decode.h"
#include "vrd_jit.h"
#include "vrd_types.h"
#include "rdv2x/memory.h"
#include <limits.h>
#include <string.h>

static inline uint32_t bswap32(uint32_t v) {
    return (v >> 24u) | ((v >> 8u) & 0xff00u) | ((v << 8u) & 0xff0000u) | (v << 24u);
}

void vrd_cpu_init(vrd_cpu *c, uint8_t *vram, uint32_t vram_bytes, const uint8_t *rom) {
    memset(c, 0, sizeof(*c));
    memcpy(c->gpr, vrd_constants, sizeof(vrd_constants));
    c->vram       = vram;
    c->vram_bytes = vram_bytes;
    const bool fast_vram = vram && vram_bytes >= 4u && vram_bytes <= VRD_LOCAL_MAX &&
                           (vram_bytes & (vram_bytes - 1u)) == 0u;
    c->vram_mask  = fast_vram ? vram_bytes - 1u : 0u;
    c->vram_fast_limit = fast_vram ? VRD_LOCAL_MAX : 0u;
    c->last_timed_data_line = UINT32_MAX;
    c->prefetched_pc = UINT32_MAX;
    c->rom        = rom;
    c->current_block_id = UINT32_MAX;
    c->flag       = 8u; /* ICacheOff set at reset */
    c->in_limit   = 32u;
    c->out_limit  = 8u;
    c->wrap_local = fast_vram;

    /* Populate native C helper addresses (overwritten with sentinel stubs in Unicorn ARM64 mode) */
    c->helpers[VRD_H_READ_SPECIAL]  = (uint64_t)(uintptr_t)&vrd_helper_read_special;
    c->helpers[VRD_H_WRITE_SPECIAL] = (uint64_t)(uintptr_t)&vrd_helper_write_special;
    c->helpers[VRD_H_READ_MEM_SLOW] = (uint64_t)(uintptr_t)&vrd_helper_read_mem_slow;
    c->helpers[VRD_H_WRITE_MEM_SLOW]= (uint64_t)(uintptr_t)&vrd_helper_write_mem_slow;
    c->helpers[VRD_H_SMC_WRITE]     = (uint64_t)(uintptr_t)&vrd_helper_smc_write;
    c->helpers[VRD_H_F2I]           = (uint64_t)(uintptr_t)&vrd_helper_f2i;
    c->helpers[VRD_H_SEEDSR]        = (uint64_t)(uintptr_t)&vrd_helper_seedsr;
    c->helpers[VRD_H_SORT]          = (uint64_t)(uintptr_t)&vrd_helper_sort;
    c->helpers[VRD_H_TRI_SHADOW]    = (uint64_t)(uintptr_t)&vrd_helper_tri_shadow;
    c->helpers[VRD_H_STORE_YUV]     = (uint64_t)(uintptr_t)&vrd_helper_store_yuv;
    c->helpers[VRD_H_FIFO_POP]      = (uint64_t)(uintptr_t)&vrd_helper_fifo_pop;
    c->helpers[VRD_H_FIFO_PUSH]     = (uint64_t)(uintptr_t)&vrd_helper_fifo_push;
    c->helpers[VRD_H_GRAPHICS_EXIT] = (uint64_t)(uintptr_t)&vrd_helper_graphics_exit;
    c->helpers[VRD_H_SPR]           = (uint64_t)(uintptr_t)&vrd_helper_spr;
    c->helpers[VRD_H_GFX_CMD]       = (uint64_t)(uintptr_t)&vrd_helper_gfx_cmd;
    c->helpers[VRD_H_GFX_LINK]      = (uint64_t)(uintptr_t)&vrd_helper_gfx_link;
    c->helpers[VRD_H_FIFO_CHECK]    = (uint64_t)(uintptr_t)&vrd_helper_fifo_check;
    c->helpers[VRD_H_TIMED_BLOCK_ENTRY] = (uint64_t)(uintptr_t)&vrd_jit_enter_timed_block;
    c->helpers[VRD_H_TIMED_PREFETCH] = (uint64_t)(uintptr_t)&vrd_helper_timed_prefetch;
}

void vrd_cpu_reset(vrd_cpu *c, uint32_t start_pc) {
    c->pc          = start_pc;
    c->halted      = false;
    c->faulted     = false;
    c->exit_reason = VRD_EXIT_NONE;
    c->cycles_left = 0;
    c->last_timed_data_line = UINT32_MAX;
    c->prefetched_pc = UINT32_MAX;
    c->pending_load = 0u;
}

void vrd_cpu_bind_seed_rom(vrd_cpu *c, const uint32_t *seed_rom) {
    c->seed_rom = seed_rom;
}

bool vrd_cpu_fifo_push_in(vrd_cpu *c, uint32_t word) {
    if (c->in_size >= c->in_limit)
        return false;
    c->in_fifo[(c->in_head + c->in_size) & 31u] = word;
    c->in_size++;
    return true;
}

bool vrd_cpu_fifo_pop_out(vrd_cpu *c, uint32_t *word) {
    if (!c->out_size)
        return false;
    *word = c->out_fifo[c->out_head];
    c->out_head = (c->out_head + 1u) & (VRD_FIFO_CAPACITY - 1u);
    c->out_size--;
    return true;
}

uint32_t vrd_helper_read_special(vrd_cpu *c, uint32_t reg) {
    switch (reg) {
    case 34u: return c->seed;
    case 35u: return (c->seg | 0x8888u) | (c->seed_index << 19u);
    case 36u: return c->scale;
    case 37u: {
        uint32_t v = c->flag;
        if (c->pixel_status)
            v = (v & ~0x30000u) | (c->pixel_status(c->pixel_status_user) & 0x30000u);
        v &= ~(1u << 1u); /* PixelBusy */
        if (!c->in_size && c->fifo_refill)
            c->fifo_refill(c->fifo_refill_user, c, 0u);
        if (c->in_size)
            v |= (1u << 31u);
        else
            v &= ~(1u << 31u);
        if (c->out_size < vrd_output_limit(c, true))
            v |= (1u << 2u);
        else
            v &= ~(1u << 2u);
        return v;
    }
    case 38u: return c->clip;
    case 39u: return c->timer_base + (uint32_t)(c->cycles - c->timer_epoch_cycle);
    case 40u:
    case 41u: {
        if (!c->in_size && c->fifo_refill)
            c->fifo_refill(c->fifo_refill_user, c, 0u);
        uint32_t v = c->in_size ? c->in_fifo[c->in_head] : 0u;
        return (reg == 40u) ? bswap32(v) : v;
    }
    case 46u: return c->clip & 0x3cu;
    case 47u: {
        uint32_t v = c->riscintr & 0x003fc03fu;
        if ((v & (v >> 16u)) & 0x3fu)
            v |= 0x80000000u;
        return v;
    }
    case 56u: return 0xfffff000u;
    case 57u: return 0xfffff800u;
    default:  return 0u;
    }
}

uint32_t vrd_helper_write_special(vrd_cpu *c, uint32_t reg, uint32_t val) {
    switch (reg) {
    case 35u:
        c->seg = val & 0x7777u;
        c->ic_key = vrd_compute_ic_key(c->seg, c->drawctl);
        return 0u;
    case 37u: {
        const uint32_t old_flag = c->flag;
        c->flag = (c->flag & ~0x400000f8u) | (val & 0x400000f9u);
        if ((old_flag ^ c->flag) & 8u)
            c->icache_lines = NULL;
        if (val & 1u)
            c->cycles_left = 0; /* Yield promptly to board_bus to latch SignalSys host IRQ */
        return 0u;
    }
    case 39u:
        c->timer_base = val;
        c->timer_epoch_cycle = c->cycles;
        return 0u;
    case 40u:
        c->drawctl = val;
        c->ic_key = vrd_compute_ic_key(c->seg, c->drawctl);
        return 0u;
    case 47u:
        c->riscintr = (c->riscintr & ~0x003f0000u) | (val & 0x003f0000u);
        c->riscintr &= ~(val & 0x3fu);
        return 0u;
    default:
        return 0u;
    }
}

uint32_t vrd_helper_timed_prefetch(vrd_cpu *c, uint32_t address, uint32_t pc, uint32_t phase) {
    uint32_t wait;
    if (!c->timed_prefetch(c->vram_timing_user, address, c->cycles + phase, &wait)) {
        vrd_helper_graphics_exit(c, pc, 0u);
        return 1u;
    }
    /* The IR already charges the instruction's issue clock. */
    if (wait > 1u) {
        c->cycles += wait - 1u;
        c->cycles_left -= (int32_t)(wait - 1u);
    }
    /* A different hint can evict the shared read line. */
    c->last_timed_data_line = UINT32_MAX;
    c->last_prefetch_address = address;
    ++c->prefetch_requests;
    return 0u;
}

uint32_t vrd_helper_read_mem_slow(vrd_cpu *c, uint32_t addr, uint32_t width) {
    if (c->mmio_alias_base && addr - c->mmio_alias_base <= VRD_MMIO_END - VRD_MMIO_BASE)
        addr = VRD_MMIO_BASE + (addr - c->mmio_alias_base);
    if (addr >= VRD_MMIO_BASE && addr <= VRD_MMIO_END) {
        if (c->mmio_read)
            return c->mmio_read(c->mmio_user, addr, width);
        return 0u;
    }
    const uint8_t *rom_data = NULL;
    if (addr >= VRD_ROM_BASE && c->rom)
        rom_data = c->rom + (addr - VRD_ROM_BASE);
    else if (c->creative_flash && rdv_creative_flash_contains(addr, width))
        rom_data = c->creative_flash + (addr - RDV_CREATIVE_FLASH_BASE);
    if (rom_data) {
        const uint8_t *p = rom_data;
        if (width == 4u)
            return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
                   ((uint32_t)p[2] << 8u)  | p[3];
        if (width == 2u)
            return ((uint32_t)p[0] << 8u) | p[1];
        return p[0];
    }
    if (addr < VRD_LOCAL_MAX && c->vram) {
        uint32_t off = c->wrap_local ? (addr & c->vram_mask) : addr;
        if ((size_t)off + width <= c->vram_bytes) {
            if (c->vram_timing)
                c->vram_timing(c->vram_timing_user, c, addr, width, false);
            const uint8_t *p = c->vram + off;
            if (width == 4u)
                return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
                       ((uint32_t)p[2] << 8u)  | p[3];
            if (width == 2u)
                return ((uint32_t)p[0] << 8u) | p[1];
            return p[0];
        }
    }
    return 0u;
}

void vrd_helper_write_mem_slow(vrd_cpu *c, uint32_t addr, uint32_t width, uint32_t val) {
    if (c->mmio_alias_base && addr - c->mmio_alias_base <= VRD_MMIO_END - VRD_MMIO_BASE)
        addr = VRD_MMIO_BASE + (addr - c->mmio_alias_base);
    if (addr >= VRD_MMIO_BASE && addr <= VRD_MMIO_END) {
        if (c->mmio_write)
            c->mmio_write(c->mmio_user, addr, width, val);
        return;
    }
    if (addr < VRD_LOCAL_MAX && c->vram) {
        uint32_t off = c->wrap_local ? (addr & c->vram_mask) : addr;
        if ((size_t)off + width <= c->vram_bytes) {
            uint8_t *p = c->vram + off;
            if (width == 4u) {
                p[0] = (uint8_t)(val >> 24u); p[1] = (uint8_t)(val >> 16u);
                p[2] = (uint8_t)(val >> 8u);  p[3] = (uint8_t)val;
            } else if (width == 2u) {
                p[0] = (uint8_t)(val >> 8u);  p[1] = (uint8_t)val;
            } else {
                p[0] = (uint8_t)val;
            }
            if (c->jit && c->smc_bitmap && c->smc_bitmap[off >> VRD_SMC_PAGE_SHIFT])
                vrd_jit_invalidate_range(c->jit, c, off, width);
        }
    }
}

void vrd_helper_smc_write(vrd_cpu *c, uint32_t offset, uint32_t width) {
    c->smc_page_hits++;
    vrd_jit_invalidate_range(c->jit, c, offset, width);
}

uint32_t vrd_helper_f2i(vrd_cpu *c, uint32_t bits, uint32_t scale) {
    unsigned sign = bits >> 31u;
    unsigned exp  = (bits >> 23u) & 0xffu;
    uint32_t frac = bits & 0x7fffffu;
    (void)c;
    if (scale > 30u)
        scale &= 31u;
    if (exp == 255u)
        return sign ? (uint32_t)INT32_MIN : (uint32_t)INT32_MAX;
    if (exp == 0u && !frac)
        return 0u;
    if (exp == 0u)
        return sign ? UINT32_MAX : 0u;
    int e = (int)exp - 127 + (int)scale;
    if (e >= 31)
        return sign ? (uint32_t)INT32_MIN : (uint32_t)INT32_MAX;
    if (e < 0)
        return sign ? UINT32_MAX : 0u;
    uint64_t whole = (uint64_t)(frac | 0x800000u);
    int shift = e - 23;
    bool rem = false;
    if (shift >= 0) {
        whole <<= (unsigned)shift;
    } else {
        unsigned rs = (unsigned)(-shift);
        rem = (whole & ((UINT64_C(1) << rs) - 1u)) != 0u;
        whole >>= rs;
    }
    if (!sign)
        return whole > (uint64_t)INT32_MAX ? (uint32_t)INT32_MAX : (uint32_t)whole;
    whole += (unsigned)rem;
    return whole >= UINT64_C(2147483648) ? (uint32_t)INT32_MIN : (uint32_t)(-(int64_t)whole);
}

uint32_t vrd_helper_seedsr(vrd_cpu *c, uint32_t val, uint32_t shift_arg) {
    uint32_t width = 0u;
    if (val) {
#if defined(__GNUC__) || defined(__clang__)
        width = 32u - (uint32_t)__builtin_clz(val);
#else
        uint32_t tmp = val;
        while (tmp) { ++width; tmp >>= 1u; }
#endif
    }
    uint32_t index = width ? ((val << (32u - width)) >> 19u) :
                     c->profile ? c->profile->risc.zero_seed_index : VRD_SEED_ROM_WORDS / 2u;
    uint32_t raw   = (c->seed_rom && index < VRD_SEED_ROM_WORDS) ? c->seed_rom[index] : 0u;
    c->seed        = raw;
    c->seed_index  = index;
    c->scale       = width;
    const bool unsigned_shift = c->profile && c->profile->risc.seed_shift == RVUX_SEED_SHIFT_UNSIGNED;
    int64_t shift  = (int64_t)width - (unsigned_shift ? (int64_t)shift_arg : (int64_t)(int32_t)shift_arg);
    if (shift >= 0)
        return shift < 32 ? (raw >> (unsigned)shift) : 0u;
    uint64_t lsh = (uint64_t)(-shift);
    return lsh < 32u ? (raw << (unsigned)lsh) : 0u;
}

static int64_t fixed_ceil_s32(uint32_t word) {
    int64_t n = (int64_t)(int32_t)word;
    return n >= 0 ? (n + 65535) / 65536 : n / 65536;
}

void vrd_helper_sort(vrd_cpu *c, uint32_t packed_regs, uint32_t s1v, uint32_t s2v, uint32_t s3v) {
    struct item { int32_t val; uint8_t idx; } v[3];
    v[0] = (struct item){(int32_t)s1v, (uint8_t)(packed_regs & 255u)};
    v[1] = (struct item){(int32_t)s2v, (uint8_t)((packed_regs >> 8u) & 255u)};
    v[2] = (struct item){(int32_t)s3v, (uint8_t)((packed_regs >> 16u) & 255u)};
    for (unsigned i = 1u; i < 3u; ++i) {
        struct item tmp = v[i];
        unsigned j = i;
        while (j && v[j - 1u].val > tmp.val) {
            v[j] = v[j - 1u];
            --j;
        }
        v[j] = tmp;
    }
    uint32_t segv = (((uint32_t)(v[0].idx >> 4u) & 7u) << 0u) |
                    (((uint32_t)(v[1].idx >> 4u) & 7u) << 4u) |
                    (((uint32_t)(v[2].idx >> 4u) & 7u) << 8u);
    c->seg = (c->seg & 0x7000u) | (segv & 0x0777u);
    c->ic_key = vrd_compute_ic_key(c->seg, c->drawctl);
    const bool short_span = c->profile && c->profile->risc.sort_comparison == RVUX_SORT_RAW_COORDINATES ?
                            (int64_t)v[2].val - 1 < v[0].val :
                            fixed_ceil_s32((uint32_t)v[2].val) - 1 < fixed_ceil_s32((uint32_t)v[0].val);
    uint8_t cbits = short_span ? 15u : 0u;
    for (unsigned n = 0u; n < 4u; ++n) {
        unsigned bit = ((unsigned)cbits >> n) & 1u;
        c->clip = ((c->clip << 1u) & 0xfcu) | (bit << 2u);
    }
}

void vrd_helper_tri_shadow(vrd_cpu *c, uint32_t phys_reg, uint32_t val) {
    static const unsigned groups[6][3] = {
        {4u, 6u, 7u}, {8u, 10u, 11u}, {20u, 22u, 23u},
        {24u, 26u, 27u}, {36u, 38u, 39u}, {40u, 42u, 43u}
    };
    if (phys_reg < 128u || phys_reg >= 176u || (c->drawctl & 15u) != 11u)
        return;
    unsigned idx = phys_reg - 128u;
    c->triangle_shadow[idx] = val;
    c->triangle_shadow_valid |= (UINT64_C(1) << idx);
    if (idx >= 4u && idx <= 7u)
        c->triangle_shadow_iter_color &= ~(1u << (idx - 4u));
    if (c->drawctl & 0x4000u) { /* DrawCtl.mono */
        for (unsigned g = 0u; g < 6u; ++g) {
            for (unsigned l = 0u; l < 3u; ++l) {
                if (groups[g][l] == idx) {
                    c->triangle_shadow[groups[g][0]] = val;
                    c->triangle_shadow[groups[g][1]] = val;
                    c->triangle_shadow[groups[g][2]] = val;
                    c->triangle_shadow_valid |= (UINT64_C(1) << groups[g][0]) |
                                                (UINT64_C(1) << groups[g][1]) |
                                                (UINT64_C(1) << groups[g][2]);
                    if (g == 0u)
                        c->triangle_shadow_iter_color &= ~0x0du;
                    return;
                }
            }
        }
    }
}

void vrd_helper_store_yuv(vrd_cpu *c, uint32_t op, uint32_t addr, uint32_t val) {
    const uint32_t base_addr = addr & (op == 0x7du ? ~7u : ~15u);
    const unsigned base = (op == 0x7du) ? 0u : (op == 0x7eu) ? 1u : 3u;
    const unsigned stride = (op == 0x7du) ? 2u : 4u;
    for (unsigned k = 0u; k < 4u; ++k)
        vrd_helper_write_mem_slow(c, base_addr + base + k * stride, 1u,
                                  (val >> (24u - 8u * k)) & 255u);
}

uint32_t vrd_helper_fifo_check(vrd_cpu *c, uint32_t packed_need) {
    const uint32_t need_in  = packed_need & 0xffffu;
    const uint32_t need_out = packed_need >> 16u;
    if (need_in && c->in_size < need_in && c->fifo_refill)
        c->fifo_refill(c->fifo_refill_user, c, need_in);
    if (need_in && c->in_size < need_in) {
        c->exit_reason = VRD_EXIT_STALL_INPUT;
        return 1u;
    }
    if (need_out) {
        const uint32_t thresh = vrd_output_limit(c, false);
        if (c->out_size + need_out > thresh) {
            c->exit_reason = VRD_EXIT_STALL_OUTPUT;
            return 1u;
        }
    }
    return 0u;
}

/* mode: bit0 = byte-swap (r32/r40), bit1 = non-popping peek (r40/r41).
 * Both popping (r32/r33) and non-popping (r40/r41) FIFO reads stall on empty FIFO! */
uint32_t vrd_helper_fifo_pop(vrd_cpu *c, uint32_t mode) {
    if (!c->in_size && c->fifo_refill)
        c->fifo_refill(c->fifo_refill_user, c, 1u);
    if (!c->in_size) {
        c->exit_reason = VRD_EXIT_STALL_INPUT;
        return 0u;
    }
    uint32_t v = c->in_fifo[c->in_head];
    if (!(mode & 2u)) {
        c->in_head = (c->in_head + 1u) & 31u;
        c->in_size--;
    }
    return (mode & 1u) ? bswap32(v) : v;
}

uint32_t vrd_helper_fifo_push(vrd_cpu *c, uint32_t val) {
    const uint32_t thresh = vrd_output_limit(c, false);
    if (c->out_size >= thresh) {
        c->exit_reason = VRD_EXIT_STALL_OUTPUT;
        return 1u;
    }
    c->out_fifo[(c->out_head + c->out_size) & (VRD_FIFO_CAPACITY - 1u)] = val;
    c->out_size++;
    return 0u;
}

void vrd_helper_graphics_exit(vrd_cpu *c, uint32_t pc, uint32_t ir) {
    c->exit_pc     = pc;
    c->exit_ir     = ir;
    c->pc          = pc;
    c->exit_reason = VRD_EXIT_GRAPHICS;
}

void vrd_helper_spr(vrd_cpu *c, uint32_t index, uint32_t val) {
    if (c->spr_write)
        c->spr_write(c->spr_user, (uint8_t)(index & 255u), val);
}

uint32_t vrd_helper_gfx_cmd(vrd_cpu *c, uint32_t pc, uint32_t raw_ir) {
    if (c->gfx_exec && c->gfx_exec(c->gfx_user, c, pc, raw_ir) == 0u)
        return 0u;
    c->exit_pc     = pc;
    c->exit_ir     = raw_ir;
    c->pc          = pc;
    c->exit_reason = VRD_EXIT_GRAPHICS;
    return 1u;
}

uint32_t vrd_helper_gfx_link(vrd_cpu *c, uint32_t pc, uint32_t raw_ir, uint32_t link) {
    /* The frontend uses this only for regular GPRs above the triangle banks.
     * A graphics rejection retries the jump, so the link cannot become visible
     * to the interpreter before then. The slot may overwrite it on success. */
    const uint32_t old_link = c->gpr[link];
    c->gpr[link] = vrd_pc_next(vrd_pc_next(pc));
    const uint32_t result = vrd_helper_gfx_cmd(c, pc, raw_ir);
    if (result)
        c->gpr[link] = old_link;
    return result;
}
