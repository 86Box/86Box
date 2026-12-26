/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hybrid Bridge connecting Verite V2200 rdv_board_bus to the Native x86-64/ARM64 Dynarec.
 * Runs scalar/vector ALU, loads/stores, branches, jumps, special ALU, single-word FIFOs,
 * AND direct fast-mode SPR / STEP / FILL / DRAW / TRIANGLE graphics operations natively
 * inside the JIT with zero 5-stage pipeline thrashing, while seamlessly falling back to the
 * authoritative 5-stage + software_graphics core for any unsupported/FIFO-stalling edge case.
 */
#include "vrd_board_jit.h"
#include "rdv2x/pixel_registers.h"
#include "rdv2x/seed_rom.h"
#include "vrd_decode.h"
#include "vrd_jit.h"
#include "rdv2x/clock_profile.h"
#include "../graphics/software_internal.h"
#include "../memory_controller/fabric_internal.h"
#include "../risc/decode_internal.h"
#include "../risc/pipeline_internal.h"
#include <stdlib.h>
#include <string.h>

typedef struct vrd_board_jit {
    vrd_jit  jit;
    vrd_cpu  cpu;
    bool     fifo_stall_valid, fifo_stall_has_slot;
    uint32_t fifo_stall_pc, fifo_stall_ir, fifo_stall_slot_ir;
    uint64_t native_retired;
    uint64_t profile_revision;
    uint64_t input_stalls, output_stalls, interpreter_exits;
    uint64_t dma_poll_clocks, dma_scalar_clocks;
    bool hardware_mode;
    void *fabric_write_user;
    void (*fabric_write)(void *, uint32_t, unsigned);
    uint32_t poll_block_id;
    uint32_t poll_addr;
    uint32_t poll_width;
    uint32_t poll_val;
    uint64_t poll_branches;
    unsigned poll_hits;
} vrd_board_jit;

static bool board_allows_tri_z_clear(const rdv_risc *r);
static void bridge_pump_host_fifo(rdv_board_bus *b, vrd_cpu *c, uint32_t min_words);

static inline uint32_t jit_bswap32(uint32_t v) {
    return (v >> 24u) | ((v >> 8u) & 0xff00u) | ((v << 8u) & 0xff0000u) | (v << 24u);
}

static inline bool is_fifo_r(uint8_t r) {
    return r == 32u || r == 33u || r == 40u || r == 41u;
}

static bool bridge_try_stable_mmio_read(rdv_board_bus *b, uint32_t addr, uint32_t width,
                                        uint32_t *out) {
    if (!b->native_stable_read || !b->device.mem.mmio_read)
        return false;
    uint32_t mapped = addr;
    if (b->device.mem.mmio_alias_base && mapped - b->device.mem.mmio_alias_base <= 0xffcu)
        mapped = 0xffe00000u + (mapped - b->device.mem.mmio_alias_base);
    if (b->device.chip == RDV_CHIP_V1000) {
        if (mapped < 0xffe00400u || mapped >= 0xffe00800u)
            return false;
        const unsigned off = 0x80u + (mapped - 0xffe00400u) / 8u;
        if (off >= 0xb0u && off < 0xc0u)
            return false;
        const unsigned native_width = width == 2u ? 4u : width;
        uint32_t val = 0u;
        if (!b->native_stable_read(b->native_changed_user, off, native_width, &val))
            return false;
        if (width == 2u)
            val = (val >> ((mapped & 2u) ? 0u : 16u)) & 0xffffu;
        *out = val;
        return true;
    }
    if (mapped >= 0xffe00400u && mapped <= 0xffe00560u && !(mapped & 31u)) {
        const unsigned off = (mapped - 0xffe00000u) / 8u;
        return b->native_stable_read(b->native_changed_user, off, width, out);
    }
    return false;
}

static uint32_t bridge_mmio_read(void *user, uint32_t addr, uint32_t width) {
    rdv_board_bus *b = (rdv_board_bus *)user;
    uint32_t out = 0u;
    vrd_board_jit *j = (vrd_board_jit *)b->dynarec;
    if (j) {
        vrd_cpu *c = &j->cpu;
        b->device.risc.drawctl = c->drawctl;
        if (b->dynarec_paced_block_dma && b->dma.busy)
            bridge_pump_host_fifo(b, c, 0u);
        uint32_t stable_val = 0u;
        if (c->current_block_id < j->jit.block_count &&
            j->jit.blocks[c->current_block_id].pure_poll_loop &&
            bridge_try_stable_mmio_read(b, addr, width, &stable_val)) {
            const vrd_block *blk = &j->jit.blocks[c->current_block_id];
            if (j->poll_block_id == blk->id && j->poll_addr == addr &&
                j->poll_width == width && j->poll_val == stable_val &&
                c->branches > j->poll_branches) {
                j->poll_branches = c->branches;
                if (++j->poll_hits >= 2u && c->cycles_left > (int32_t)blk->guest_cycles &&
                    (!blk->timed_fetch_loop || c->timed_loop_ready)) {
                    const uint32_t skip = (uint32_t)(c->cycles_left - 1) / blk->guest_cycles;
                    if (skip) {
                        const uint64_t skip_cycles = (uint64_t)skip * blk->guest_cycles;
                        const uint64_t skip_insns  = (uint64_t)skip * blk->guest_insns;
                        c->cycles      += skip_cycles;
                        c->retired     += skip_insns;
                        c->branches    += skip;
                        c->block_execs += skip;
                        c->cycles_left -= (int32_t)skip_cycles;
                        if (blk->timed_fetch_loop)
                            c->extra_loop_fetch_hits += skip;
                        j->dma_poll_clocks += skip_cycles;
                        j->poll_branches = c->branches;
                    }
                }
            } else {
                j->poll_block_id = blk->id;
                j->poll_addr     = addr;
                j->poll_width    = width;
                j->poll_val      = stable_val;
                j->poll_branches = c->branches;
                j->poll_hits     = 0u;
            }
            return stable_val;
        }
        j->poll_block_id = UINT32_MAX;
    }
    if (b->device.mem.mmio_read)
        (void)b->device.mem.mmio_read(b->device.mem.mmio_user, addr, width, &out);
    return out;
}

static void board_jit_refresh_cache_ptrs(const rdv_board_bus *b, vrd_cpu *c) {
    const rdv_fabric *f = &b->fabric;
    if (!c->vram_timing || !f->ready) {
        c->icache_lines = NULL;
        c->dcache_lines = NULL;
        c->dcache_inline_ok = 0u;
        return;
    }
    const bool i_bypass = f->memctl_configured &&
                          ((f->memdiag & (1u << 6u)) || ((f->memctl & (1u << 14u)) && !f->video_blank));
    c->icache_lines = (f->cfg.i_sets && f->icache_active_last && f->bound_risc && !i_bypass)
                          ? (const uint8_t *)f->i_line
                          : NULL;
    const bool d_bypass = f->memctl_configured &&
                          ((f->memdiag & (1u << 3u)) || ((f->memctl & (1u << 14u)) && !f->video_blank));
    if (!f->cfg.shared_line_bytes && f->cfg.d_sets > 1u && f->cfg.hit_cycles <= 1u && !d_bypass) {
        c->dcache_lines = (const uint8_t *)f->d_line;
        c->dcache_inline_ok = 1u;
    } else {
        c->dcache_lines = NULL;
        c->dcache_inline_ok = 0u;
    }
}

static void bridge_mmio_write(void *user, uint32_t addr, uint32_t width, uint32_t val) {
    rdv_board_bus *b = (rdv_board_bus *)user;
    if (b->dynarec) {
        vrd_board_jit *j = (vrd_board_jit *)b->dynarec;
        j->poll_block_id = UINT32_MAX;
        b->device.risc.drawctl = j->cpu.drawctl;
    }
    if (b->device.mem.mmio_write)
        (void)b->device.mem.mmio_write(b->device.mem.mmio_user, addr, width, val);
    if (b->dynarec) {
        vrd_cpu *c = &((vrd_board_jit *)b->dynarec)->cpu;
        c->riscintr = b->device.risc.riscintr;
        if (c->vram_timing)
            board_jit_refresh_cache_ptrs(b, c);
    }
}

static uint32_t bridge_pixel_status(void *user) {
    rdv_board_bus *b = (rdv_board_bus *)user;
    if (b->device.risc.pixel_status)
        return b->device.risc.pixel_status(b->device.risc.pixel_status_user);
    return 0u;
}

static void bridge_spr_write(void *user, uint8_t index, uint32_t val) {
    rdv_board_bus *b = (rdv_board_bus *)user;
    if (index == RDV_PIXEL_SYNC)
        return; /* All JIT graphics execute synchronously; avoid sync_wait callback overhead */
    (void)rdv_pixel_registers_write(&b->pixel_state, index, val);
    /* V2200 Rev B §2.10 & §4.9: spr FGColor / FGColorRGB in Triangle mode also
     * initialize the Triangle Engine A/R/G/B start accumulators (a4..a7). */
    if ((index == RDV_PIXEL_FG_COLOR || index == RDV_PIXEL_FG_COLOR_RGB) && b->dynarec) {
        vrd_cpu *c = &((vrd_board_jit *)b->dynarec)->cpu;
        const uint64_t rgb = (UINT64_C(1) << 4u) | (UINT64_C(1) << 6u) | (UINT64_C(1) << 7u);
        const uint64_t alpha = index == RDV_PIXEL_FG_COLOR ? (UINT64_C(1) << 5u) : 0u;
        const uint32_t iter_clear = index == RDV_PIXEL_FG_COLOR ? 0x0fu : 0x0du;
        c->triangle_shadow_iter_color &= ~iter_clear;
        if ((c->drawctl & 15u) == 11u) {
            c->triangle_shadow[4u] = ((val >> 16u) & 255u) << 16u;
            c->triangle_shadow[6u] = ((val >> 8u) & 255u) << 16u;
            c->triangle_shadow[7u] = (val & 255u) << 16u;
            if (alpha)
                c->triangle_shadow[5u] = ((val >> 24u) & 255u) << 16u;
            c->triangle_shadow_valid |= rgb | alpha;
        } else {
            /* A newer direct pixel color supersedes old triangle values. */
            c->triangle_shadow_valid &= ~(rgb | alpha);
        }
    }
}

static void board_jit_write_observer(void *user, uint32_t address, unsigned bytes) {
    rdv_board_bus *b = (rdv_board_bus *)user;
    vrd_board_jit_invalidate(b, address, bytes);
    if (b->dynarec_force_interpreter || vrd_board_jit_uses_scheduler(b))
        rdv_fabric_local_written(&b->fabric, address, bytes);
}

bool vrd_board_jit_observes_writes(const rdv_board_bus *b) {
    return b->device.mem.write_observer == board_jit_write_observer &&
           b->device.mem.write_observer_user == b;
}

static void board_jit_sync_write_observer_range(rdv_board_bus *b) {
    vrd_board_jit *j = b ? (vrd_board_jit *)b->dynarec : NULL;
    if (!j || !vrd_board_jit_observes_writes(b)) {
        if (b) {
            b->device.mem.observer_min_addr = NULL;
            b->device.mem.observer_max_addr = NULL;
        }
        return;
    }
    const bool ranged = !j->cpu.vram_timing && !b->dynarec_force_interpreter &&
                        !vrd_board_jit_uses_scheduler(b);
    b->device.mem.observer_min_addr = ranged ? &j->jit.smc.min_addr : NULL;
    b->device.mem.observer_max_addr = ranged ? &j->jit.smc.max_addr : NULL;
}

static void board_jit_set_timed_memory(rdv_board_bus *b, bool enabled) {
    rdv_risc *r = &b->device.risc;
    enabled = enabled && r->profile.fabric_enabled;
    if (r->timing_callback && r->timing_callback != rdv_fabric_timing)
        return;
    if ((r->timing_callback == rdv_fabric_timing) == enabled)
        return;
    rdv_fabric_invalidate_all(&b->fabric);
    b->device.mem.read_observer = enabled ? rdv_fabric_cached_read : NULL;
    b->device.mem.read_observer_user = enabled ? &b->fabric : NULL;
    rdv_risc_bind_timing(r, enabled ? &b->fabric : NULL, enabled ? rdv_fabric_timing : NULL);
}

static bool bridge_warm_instruction(void *user, const vrd_cpu *cpu, uint32_t pc) {
    const rdv_board_bus *b = user;
    const uint32_t offset = cpu->wrap_local ? pc & cpu->vram_mask : pc;
    const rdv_fabric_line *line = rdv_fabric_icache_timing_line(&b->fabric, offset, cpu->cycles);
    return !(cpu->flag & 8u) && line && line->ready_sclk <= cpu->cycles;
}

static bool bridge_timed_prefetch(void *user, uint32_t address, uint64_t cycle, uint32_t *wait) {
    rdv_board_bus *b = user;
    const rdv_memory *mem = &b->device.mem;
    const uint32_t offset = mem->wrap_local && address < VRD_LOCAL_MAX
                                ? address & ((uint32_t)mem->local_bytes - 1u) : address;
    const rdv_timing_request request = {
        .kind = RDV_ACCESS_PREFETCH, .address = offset, .bytes = 8u, .cycle = cycle
    };
    return rdv_fabric_timing(&b->fabric, &request, wait) == RDV_OK;
}

static void bridge_vram_timing(void *user, vrd_cpu *cpu, uint32_t address, unsigned bytes,
                              bool instruction) {
    rdv_board_bus *b = user;
    rdv_risc *r = &b->device.risc;
    const uint32_t offset = cpu->wrap_local ? address & cpu->vram_mask : address;
    uint64_t ready;
    uint32_t extra;
    const bool cache_hit = instruction
        ? bytes == 4u && !(cpu->flag & 8u) &&
          rdv_fabric_icache_timing_hit(&b->fabric, offset, cpu->cycles, &extra)
        : rdv_fabric_dcache_timing_fast(&b->fabric, offset, bytes, cpu->cycles, &extra);
    rdv_result result = RDV_OK;
    if (cache_hit)
        ready = cpu->cycles + extra;
    else {
        const uint32_t saved_flag = r->flag;
        r->flag = cpu->flag; /* Guest register changes become visible at slice exit. */
        result = rdv_fabric_request(
            &b->fabric, instruction ? RDV_MASTER_RISC_I : RDV_MASTER_RISC_D,
            instruction ? RDV_ACCESS_INSTRUCTION : RDV_ACCESS_READ, offset, bytes, cpu->cycles,
            &ready);
        r->flag = saved_flag;
    }
    if (result != RDV_OK)
        return;
    if (instruction) {
        /* A hit leaves the cache layout and enables unchanged. */
        if (!cache_hit || !cpu->icache_lines)
            board_jit_refresh_cache_ptrs(b, cpu);
    } else
        cpu->last_timed_data_line = offset >> cpu->timed_d_line_shift;
    /* Fetch completion is measured from a zero-wait instruction hit.
     * For data accesses the base issue slot already covers one clock. */
    const unsigned base = instruction ? 0u : 1u;
    if (ready > cpu->cycles && ready - cpu->cycles > base) {
        const unsigned wait = (unsigned)(ready - cpu->cycles - base);
        cpu->cycles += wait;
        cpu->cycles_left -= (int32_t)wait;
    }
}

static void board_jit_bind_native_timing(const rdv_board_bus *b, vrd_cpu *c) {
    const bool timed = vrd_board_jit_has_cache_timing(b) && !vrd_board_jit_uses_scheduler(b);
    c->vram_timing = timed ? bridge_vram_timing : NULL;
    c->warm_instruction = timed ? bridge_warm_instruction : NULL;
    c->timed_prefetch = timed ? bridge_timed_prefetch : NULL;
    c->timed_i_line_shift = b->fabric.i_line_shift ? b->fabric.i_line_shift : 5u;
    c->timed_d_line_shift = rdv_fabric_data_shift(&b->fabric) ? rdv_fabric_data_shift(&b->fabric) : 4u;
    c->icache_set_mask = b->fabric.cfg.i_sets ? (b->fabric.cfg.i_sets - 1u) : 0u;
    c->dcache_set_mask = (!b->fabric.cfg.shared_line_bytes && b->fabric.cfg.d_sets > 1u)
                             ? (b->fabric.cfg.d_sets - 1u)
                             : 0u;
    c->line_off_tag = (uint16_t)offsetof(rdv_fabric_line, tag);
    c->line_off_ready = (uint16_t)offsetof(rdv_fabric_line, ready_sclk);
    c->line_off_valid = (uint16_t)offsetof(rdv_fabric_line, valid);
    c->line_stride = (uint16_t)sizeof(rdv_fabric_line);
    board_jit_refresh_cache_ptrs(b, c);
}

/* Read any Verite architectural register from live vrd_cpu (popping/peeking FIFO if needed).
 * Caller MUST verify sufficient FIFO entries before calling if FIFO regs may be accessed. */
static uint32_t jit_read_reg(vrd_cpu *c, uint8_t reg) {
    if (reg < 32u)
        return vrd_constants[reg];
    if (reg >= 64u)
        return c->gpr[vrd_cpu_phys_reg(c, reg)];
    if (reg == 32u || reg == 33u || reg == 40u || reg == 41u) {
        uint32_t v = c->in_size ? c->in_fifo[c->in_head] : 0u;
        if (reg == 32u || reg == 33u) {
            c->in_head = (c->in_head + 1u) & 31u;
            c->in_size--;
        }
        return (reg == 32u || reg == 40u) ? jit_bswap32(v) : v;
    }
    return vrd_helper_read_special(c, reg);
}

static void jit_write_reg(vrd_cpu *c, uint8_t reg, uint32_t val) {
    uint32_t phys = vrd_cpu_phys_reg(c, reg);
    if (phys >= 128u && phys < 256u) {
        c->gpr[phys] = val;
        if (phys < 176u)
            vrd_helper_tri_shadow(c, phys, val);
        return;
    }
    if (phys < 32u || phys == 32u || phys == 34u || phys == 36u || phys == 38u ||
        phys == 41u || phys == 46u || phys == 56u || phys == 57u)
        return;
    if (phys == 33u) {
        (void)vrd_helper_fifo_push(c, val);
        return;
    }
    (void)vrd_helper_write_special(c, phys, val);
}

static void tri_apply_shadow_mono(uint32_t *tri_regs, uint64_t *valid_mask,
                                  uint8_t *iter_color, uint32_t drawctl,
                                  unsigned idx, uint32_t val) {
    static const unsigned groups[6][3] = {
        {4u, 6u, 7u}, {8u, 10u, 11u}, {20u, 22u, 23u},
        {24u, 26u, 27u}, {36u, 38u, 39u}, {40u, 42u, 43u}
    };
    tri_regs[idx] = val;
    if (valid_mask)
        *valid_mask |= (UINT64_C(1) << idx);
    if (iter_color && idx >= 4u && idx <= 7u)
        *iter_color &= (uint8_t)~(1u << (idx - 4u));
    if (!(drawctl & 0x4000u))
        return;
    for (unsigned g = 0u; g < 6u; ++g) {
        if (idx == groups[g][0] || idx == groups[g][1] || idx == groups[g][2]) {
            tri_regs[groups[g][0]] = val;
            tri_regs[groups[g][1]] = val;
            tri_regs[groups[g][2]] = val;
            if (valid_mask) {
                *valid_mask |= (UINT64_C(1) << groups[g][0]) |
                               (UINT64_C(1) << groups[g][1]) |
                               (UINT64_C(1) << groups[g][2]);
            }
            if (iter_color && g == 0u)
                *iter_color &= (uint8_t)~0x0du;
            return;
        }
    }
}

static uint8_t draw_param_pairs(uint8_t op) {
    switch (op) {
    case 0xf0u: case 0xf1u: return 1u;
    case 0xf2u: case 0xf3u: return 2u;
    case 0xf8u: case 0xf9u: return 3u;
    case 0xfau: case 0xfbu: return 4u;
    case 0xfcu: case 0xfdu: return 5u;
    default:                return 0u;
    }
}

static bool draw_count_active(uint8_t op, uint32_t count) {
    uint32_t n = count & 0xffffu;
    if (n == 0u)
        return false;
    if (op >= 0xf0u)
        return n < 0x8000u;
    return true;
}

/* Pump host-staged FIFO words AND active PCI bus-master DMA words directly into
 * vrd_cpu's input FIFO so streaming 3D workloads (VQuake / Interstate '76 / RRedline)
 * run 100% natively in the JIT without falling back to the 5-stage interpreter! */
static void bridge_pump_host_fifo(rdv_board_bus *b, vrd_cpu *c, uint32_t min_words) {
    while (b->host_fifo_count && c->in_size < c->in_limit) {
        const rdv_host_fifo_word *head = &b->host_fifo[b->host_fifo_head];
        uint32_t word = rdv_dma_swap_word(head->value, head->offset >> 2u);
        c->in_fifo[(c->in_head + c->in_size) & 31u] = word;
        c->in_size++;
        b->host_fifo_head = (b->host_fifo_head + 1u) & (b->host_fifo_capacity - 1u);
        --b->host_fifo_count;
        ++b->host_fifo_drained;
    }
    if (!b->host_fifo_count)
        b->host_fifo_head = 0u;
    if (b->dynarec_paced_block_dma && b->dma.busy && !b->dma.faulted && b->host.read_dword &&
        b->host.bus_master_enabled && (b->pci_config[4] & 4u) && (b->native[0x72] & 8u)) {
        uint64_t now = c->cycles;
        const uint64_t period = (uint64_t)b->fabric.host_word_cycles + 1u;
        unsigned steps = 0u;
        unsigned data_words = 0u;
        while (b->dma.busy && !b->dma.faulted && steps < 64u) {
            if (!b->dma_due_valid) {
                uint64_t due = 0u;
                if (rdv_fabric_request_host(&b->fabric, now + 1u, 1u, &due) != RDV_OK)
                    break;
                b->dma_due = due;
                b->dma_due_valid = true;
            }
            if (b->dma_due > now) {
                if (!min_words || c->in_size >= min_words || c->cycles_left <= 0)
                    break;
                const uint64_t wait = b->dma_due - now;
                if (wait > (uint64_t)c->cycles_left)
                    break;
                c->cycles += wait;
                c->cycles_left -= (int32_t)wait;
                b->device.risc.stalls += wait;
                now = c->cycles;
            }
            if (b->dma.descriptor_loaded && c->in_size >= c->in_limit) {
                if (now + 1u > b->dma_pace_floor)
                    b->dma_pace_floor = now + 1u;
                break;
            }
            uint64_t t_first = b->dma_due;
            if (b->dma_pace_floor > t_first)
                t_first = b->dma_pace_floor;
            if (t_first > now) {
                if (!min_words || c->in_size >= min_words || c->cycles_left <= 0)
                    break;
                const uint64_t wait = t_first - now;
                if (wait > (uint64_t)c->cycles_left)
                    break;
                c->cycles += wait;
                c->cycles_left -= (int32_t)wait;
                b->device.risc.stalls += wait;
                now = c->cycles;
            }
            const bool payload = b->dma.descriptor_loaded;
            const unsigned tail = (c->in_head + c->in_size) & 31u;
            uint32_t *slot = &c->in_fifo[tail];
            if (payload && b->host.read_dwords) {
                unsigned space = c->in_limit - c->in_size;
                if (space > 32u - tail)
                    space = 32u - tail;
                if (space > 64u - steps)
                    space = 64u - steps;
                if (period) {
                    const uint64_t due_words = 1u + (now - t_first) / period;
                    if (due_words < space)
                        space = (unsigned)due_words;
                }
                const unsigned copied = rdv_dma_read_burst(&b->dma, &b->host, slot, space);
                if (copied) {
                    c->in_size += copied;
                    steps += copied;
                    data_words += copied;
                    const uint64_t t_last = t_first + (uint64_t)(copied - 1u) * period;
                    if (copied > 1u) {
                        b->fabric.host_requests += copied - 1u;
                        b->fabric.stats.requests[RDV_MASTER_DMA] += copied - 1u;
                        if (t_last > b->fabric.host_bus_busy_until)
                            b->fabric.host_bus_busy_until = t_last;
                    }
                    b->dma_pace_floor = 0u;
                    if (b->dma.busy && t_last < now) {
                        uint64_t due = 0u;
                        if (rdv_fabric_request_host(&b->fabric, t_last + 1u, 1u, &due) == RDV_OK) {
                            b->dma_due = due;
                            b->dma_due_valid = true;
                        } else {
                            b->dma_due_valid = false;
                            break;
                        }
                    } else {
                        b->dma_due_valid = false;
                    }
                    continue;
                }
            }
            rdv_result rc = rdv_dma_step_to_slot(&b->dma, &b->host, slot);
            ++steps;
            if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_INPUT) {
                if (b->dma.faulted)
                    b->interrupt_status |= 0x20u;
                break;
            }
            if (payload && rc == RDV_OK) {
                c->in_size++;
                ++data_words;
            }
            if (rc != RDV_STALL_INPUT) {
                b->dma_pace_floor = 0u;
                if (b->dma.busy && t_first < now) {
                    uint64_t due = 0u;
                    if (rdv_fabric_request_host(&b->fabric, t_first + 1u, 1u, &due) == RDV_OK) {
                        b->dma_due = due;
                        b->dma_due_valid = true;
                    } else {
                        b->dma_due_valid = false;
                        break;
                    }
                } else {
                    b->dma_due_valid = false;
                }
            }
            if (rc == RDV_STALL_INPUT || rc == RDV_HALT)
                break;
        }
        if (steps >= 64u && data_words == 0u && b->dma.busy && !b->dma.faulted) {
            b->dma.busy = false;
            b->dma.faulted = true;
            b->dma.error = RDV_ERR_CONFIG;
            b->interrupt_status |= 0x20u;
        }
        if (b->dma.done)
            b->interrupt_status |= 0x40u;
    } else if (!b->dynarec_pace_dma && b->dma.busy && !b->dma.faulted && b->host.read_dword &&
        b->host.bus_master_enabled &&
        (b->pci_config[4] & 4u) && (b->native[0x72] & 8u)) {
        unsigned steps = 0u;
        unsigned data_words = 0u;
        while (b->dma.busy && !b->dma.faulted && c->in_size < c->in_limit && steps < 64u) {
            const bool payload = b->dma.descriptor_loaded;
            const unsigned tail = (c->in_head + c->in_size) & 31u;
            uint32_t *slot = &c->in_fifo[tail];
            if (payload && b->host.read_dwords) {
                unsigned space = c->in_limit - c->in_size;
                if (space > 32u - tail)
                    space = 32u - tail;
                if (space > 64u - steps)
                    space = 64u - steps;
                const unsigned copied = rdv_dma_read_burst(&b->dma, &b->host, slot, space);
                if (copied) {
                    c->in_size += copied;
                    steps += copied;
                    data_words += copied;
                    b->dma_due_valid = false;
                    continue;
                }
            }
            rdv_result rc = rdv_dma_step_to_slot(&b->dma, &b->host, slot);
            ++steps;
            if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_INPUT) {
                if (b->dma.faulted)
                    b->interrupt_status |= 0x20u;
                break;
            }
            if (payload && rc == RDV_OK) {
                c->in_size++;
                ++data_words;
            }
            b->dma_due_valid = false;
            if (rc == RDV_STALL_INPUT || rc == RDV_HALT)
                break;
        }
        if (steps >= 64u && data_words == 0u && b->dma.busy && !b->dma.faulted) {
            b->dma.busy = false;
            b->dma.faulted = true;
            b->dma.error = RDV_ERR_CONFIG;
            b->interrupt_status |= 0x20u;
        }
        if (b->dma.done)
            b->interrupt_status |= 0x40u;
    }
    const unsigned free_entries = b->host_fifo_count ? 0u : (unsigned)(c->in_limit - c->in_size);
    const bool above = free_entries > (b->native[0x49] & 31u);
    if (above && !b->fifo_low_above)
        b->interrupt_status |= 2u;
    b->fifo_low_above = above;
}

static void bridge_fifo_refill(void *user, vrd_cpu *c, uint32_t min_words) {
    bridge_pump_host_fifo((rdv_board_bus *)user, c, min_words);
}

typedef struct bridge_fill_refill_ctx {
    rdv_board_bus *b;
    vrd_cpu       *c;
} bridge_fill_refill_ctx;

static void bridge_fast_fill_refill(void *user) {
    bridge_fill_refill_ctx *ctx = (bridge_fill_refill_ctx *)user;
    bridge_pump_host_fifo(ctx->b, ctx->c, 1u);
}

static inline bool is_fifo_pop_r(uint8_t r) {
    return r == 32u || r == 33u;
}

static inline bool is_fifo_peek_r(uint8_t r) {
    return r == 40u || r == 41u;
}

/* Direct native fast-mode graphics execution callback invoked from JIT!
 * Returns 0 on success (JIT keeps rolling with zero pipeline fallback),
 * or 1 to fall back cleanly to the authoritative 5-stage pipeline. */
static uint32_t bridge_gfx_exec(void *user, vrd_cpu *c, uint32_t pc, uint32_t raw_ir) {
    rdv_board_bus *b = (rdv_board_bus *)user;
    rdv_risc *r = &b->device.risc;
    rdv_software_graphics *g = &b->software_graphics;
    const uint8_t op = (uint8_t)(raw_ir >> 24u);
    const uint8_t d  = (uint8_t)(raw_ir >> 16u);
    const uint8_t s2 = (uint8_t)(raw_ir >> 8u);
    const uint8_t s1 = (uint8_t)raw_ir;

    if (g->active)
        return 1u;

    /* ---- 1. STEP / STEPV (0xd0..0xdf) ---- */
    if (op >= 0xd0u && op <= 0xdfu) {
        const bool is_vec = op >= 0xd8u;
        if ((c->drawctl & 15u) == 11u &&
            !(raw_ir == 0xd6000000u && board_allows_tri_z_clear(r)))
            return 1u;
        if (is_vec && (((d | s2 | s1) & 1u) || (d >= 32u && d < 64u)))
            return 1u;
        /* Check output FIFO readiness atomically (scalar STEP can target d == 33) */
        const unsigned need_out = (d == 33u) ? 1u : 0u;
        if (need_out && c->out_size + need_out > vrd_output_limit(c, false))
            return 1u;
        /* Check input FIFO readiness atomically before popping */
        unsigned pops = 0u;
        bool has_peek = false;
        if (is_fifo_pop_r(s2)) pops++;
        else if (is_fifo_peek_r(s2)) has_peek = true;
        if (is_fifo_pop_r(s1)) pops++;
        else if (is_fifo_peek_r(s1)) has_peek = true;
        if (is_vec) {
            if (s2 != 32u) {
                if (is_fifo_pop_r((uint8_t)(s2 + 1u))) pops++;
                else if (is_fifo_peek_r((uint8_t)(s2 + 1u)))
                    has_peek = true;
            }
            if (s1 != 32u) {
                if (is_fifo_pop_r((uint8_t)(s1 + 1u))) pops++;
                else if (is_fifo_peek_r((uint8_t)(s1 + 1u)))
                    has_peek = true;
            }
        }
        const unsigned need_in = pops + (has_peek ? 1u : 0u);
        if (need_in) {
            if (b->host_fifo_count || b->dma.busy)
                bridge_pump_host_fifo(b, c, need_in);
            if (c->in_size < need_in)
                return 1u;
        }
        if ((op == 0xd1u || op == 0xd9u) && (!c->seed_rom || r->seed_rom_count != RDV_SEED_ROM_WORDS))
            return 1u;

        const uint32_t saved_in_head = c->in_head;
        const uint32_t saved_in_size = c->in_size;
        uint32_t a, bv;
        if (is_fifo_pop_r(s2) && !is_fifo_pop_r(s1)) {
            bv = jit_read_reg(c, s1);
            a  = jit_read_reg(c, s2);
        } else {
            a  = jit_read_reg(c, s2);
            bv = jit_read_reg(c, s1);
        }
        uint32_t a_odd = 0u, b_odd = 0u;
        if (is_vec) {
            a_odd = (s2 == 32u) ? jit_bswap32(a) : jit_read_reg(c, (uint8_t)(s2 + 1u));
            b_odd = (s1 == 32u) ? jit_bswap32(bv) : jit_read_reg(c, (uint8_t)(s1 + 1u));
        }

        uint32_t sv = 0u, idx = 0u, sc = 0u;
        if (op == 0xd1u || op == 0xd9u) {
            if (rdv_seed_rom_lookup(r, a, &sv, &idx, &sc) != RDV_OK) {
                c->in_head = saved_in_head;
                c->in_size = saved_in_size;
                return 1u;
            }
        }
        if (rdv_software_graphics_fast_step(g, op, s2, a, bv, a_odd, b_odd) != RDV_OK) {
            c->in_head = saved_in_head;
            c->in_size = saved_in_size;
            return 1u;
        }
        {
            const uint64_t clear_mask = rdv_software_step_triangle_clear_mask(g, op, s2);
            c->triangle_shadow_valid &= ~clear_mask;
            c->triangle_shadow_iter_color &= ~(uint32_t)((clear_mask >> 4u) & 0x0fu);
        }
        if (op == 0xd1u || op == 0xd9u) {
            c->seed       = sv;
            c->seed_index = idx;
            c->scale      = sc;
        }
        if (op == 0xd7u || op == 0xdfu)
            r->graphics_count = (uint16_t)(a >> 16u);

        jit_write_reg(c, d, a + bv);
        if (is_vec)
            jit_write_reg(c, (uint8_t)(d + 1u), a_odd + b_odd);
        r->graphics_submissions++;
        return 0u;
    }

    /* ---- 2. FILL ENGINE (0xe7..0xef) ---- */
    if (op >= 0xe7u && op <= 0xefu) {
        /* RDV-EVID-230: use the existing asynchronous engine for timed
         * solid fills. Its pending token governs PixelBusy and Sync. */
        if (op == 0xe8u && b->fabric.cfg.pixel_burst_bytes && b->fabric.cfg.sgram_block_fill)
            return 1u;
        if ((s2 & 1u) || is_fifo_r(s2) || is_fifo_r((uint8_t)(s2 + 1u)) ||
            is_fifo_r(s1) || is_fifo_r(d))
            return 1u;
        if ((op == 0xe7u || op == 0xebu || op == 0xefu) && (b->host_fifo_count || b->dma.busy))
            bridge_pump_host_fifo(b, c, 1u);

        rdv_graphics_packet pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.pc          = pc;
        pkt.instruction = raw_ir;
        pkt.drawctl     = c->drawctl;
        pkt.kind        = RDV_IC_FILL;
        pkt.opcode      = op;
        pkt.destination = d;
        pkt.source2     = s2;
        pkt.source1     = s1;
        pkt.operand_count = 2u;
        pkt.base_address  = jit_read_reg(c, s2);
        pkt.length        = jit_read_reg(c, (uint8_t)(s2 + 1u));
        pkt.operands[1][0] = pkt.base_address;
        pkt.operands[1][1] = pkt.length;
        pkt.operands[2][0] = jit_read_reg(c, s1);
        memcpy(pkt.fill_registers, &c->gpr[128], 16u * sizeof(uint32_t));

        bridge_fill_refill_ctx refill_ctx = {b, c};
        uint32_t dma_avail = 0u;
        const bool dma_fill_ready =
            (op == 0xe7u || op == 0xebu || op == 0xefu) && b->dma.busy && !b->dma.faulted &&
            b->dma.descriptor_loaded && b->dma.words_left && b->host.read_dword &&
            b->host.bus_master_enabled && (b->pci_config[4] & 4u) && (b->native[0x72] & 8u);
        if (dma_fill_ready) {
            if (!b->dynarec_pace_dma) {
                dma_avail = b->dma.words_left;
            } else if (b->dynarec_paced_block_dma && c->cycles_left > 0) {
                const uint64_t period = (uint64_t)b->fabric.host_word_cycles + 1u;
                uint64_t next_t =
                    b->dma_due_valid
                        ? b->dma_due
                        : ((b->fabric.host_bus_busy_until > c->cycles + 1u
                                ? b->fabric.host_bus_busy_until
                                : c->cycles + 1u) +
                           b->fabric.host_word_cycles);
                if (b->dma_pace_floor > next_t)
                    next_t = b->dma_pace_floor;
                const uint64_t end_t = c->cycles + (uint64_t)c->cycles_left;
                if (next_t <= end_t) {
                    uint64_t can_deliver = 1u + (end_t - next_t) / period;
                    if (can_deliver > b->dma.words_left)
                        can_deliver = b->dma.words_left;
                    dma_avail = (uint32_t)can_deliver;
                }
            }
        }
        const uint64_t avail64 =
            (uint64_t)c->in_size + (uint64_t)b->host_fifo_count + (uint64_t)dma_avail;
        const uint32_t total_avail = avail64 > UINT32_MAX ? UINT32_MAX : (uint32_t)avail64;
        const uint64_t fill_start_cycles = c->cycles;
        unsigned pixels = 0u;
        rdv_result rc = rdv_software_graphics_fast_fill(
            g, &pkt, c->in_fifo, &c->in_head, &c->in_size, 31u, total_avail,
            (b->host_fifo_count || dma_avail) ? bridge_fast_fill_refill : NULL, &refill_ctx,
            &pixels);
        if (rc != RDV_OK)
            return 1u;

        jit_write_reg(c, d, pkt.base_address + pkt.operands[2][0]);
        /* Our observer already invalidated this range, or proved there was no
         * translated code to invalidate. Keep the explicit notification for
         * alternate memory bindings and callbacks that can change that state. */
        if (pixels && g->bytes_per_pixel &&
            (!vrd_board_jit_observes_writes(b) || g->risc->memory != &b->device.mem ||
             b->device.mem.write_watch))
            vrd_board_jit_invalidate(b, pkt.base_address, pixels * g->bytes_per_pixel);
        r->graphics_submissions++;
        /* RDV-EVID-135: either book shared DRAM bursts or use ideal interface
         * throughput when the shared model is disabled. Overlap with any host
         * DMA wait already elapsed during refill. */
        uint64_t target_cycles = fill_start_cycles;
        if (b->fabric.cfg.pixel_burst_bytes) {
            target_cycles =
                rdv_software_fill_memory_ready(g, &pkt, pkt.base_address, pixels, fill_start_cycles);
        } else if (g->bytes_per_pixel) {
            unsigned ideal;
            if (rdv_clock_memory_transfer_clocks((uint64_t)pixels * g->bytes_per_pixel, 8u,
                                                 b->fabric.cfg.mclk_numerator,
                                                 b->fabric.cfg.mclk_denominator, &ideal) == RDV_OK)
                target_cycles = fill_start_cycles + ideal;
        }
        uint64_t extra = target_cycles > c->cycles ? target_cycles - c->cycles : 0u;
        if (extra > INT32_MAX / 2u)
            extra = INT32_MAX / 2u;
        if (extra) {
            c->cycles      += extra;
            c->cycles_left -= (int32_t)extra;
        }
        return 0u;
    }

    /* ---- 3. DRAW / RDRAW (0xe0..0xe5, 0xf0..0xfd) ---- */
    if ((op >= 0xe0u && op <= 0xe5u) || (op >= 0xf0u && op <= 0xfdu)) {
        if ((c->drawctl & 15u) == 11u)
            return 1u;
        /* Ultra-fast direct path for single-pixel RGB565 X/U DRAW (0xf0, DrawCtl=4)
         * using direct GPR pairs: zero nested calls, zero packet staging, raw 16-bit VRAM copy. */
        if (op == 0xf0u && c->drawctl == 4u && (d & s2 & s1 & 128u) &&
            g->native_point_copy && g->dst_fmt == 4u && g->scalar_modes_valid &&
            g->scalar_modes_generation && g->packet.kind == RDV_IC_DRAW &&
            g->packet.opcode == 0xf0u && g->packet.drawctl == 4u &&
            g->pixel_state && g->pixel_state->generation == g->scalar_modes_generation &&
            g->next_token != UINT64_MAX) {
            rdv_memory *const m = &b->device.mem;
            const unsigned cnt = r->graphics_count & 65535u;
            const unsigned yv_mask = (1u << 1u) | (1u << 10u);
            if (m->local && m->local_bytes == (uint64_t)g->local_mask + 1u &&
                cnt && cnt < 32768u && !(g->pixel[1] & 0x400u) &&
                (g->shadow_valid & yv_mask) == yv_mask && (g->uv_mask_valid & 2u) &&
                (g->pixel_state->known_bits[1] & 0x400u) &&
                (g->pixel_state->known_bits[2] & 2047u) == 2047u) {
                const uint8_t bd  = (uint8_t)(d & ~1u);
                const uint8_t bs2 = (uint8_t)(s2 & ~1u);
                const uint8_t bs1 = (uint8_t)(s1 & ~1u);
                const uint32_t sx = c->gpr[bs2], su = c->gpr[bs2 + 1u];
                const uint32_t dx = c->gpr[bs1], du = c->gpr[bs1 + 1u];
                const uint32_t u_mask = g->pixel[2] & 2047u;
                const int32_t x = (int32_t)((sx >> 16u) | ((sx & 0x80000000u) ? 0xffff0000u : 0u));
                const uint32_t sy = g->shadow[1];
                const int32_t y = (int32_t)((sy >> 16u) | ((sy & 0x80000000u) ? 0xffff0000u : 0u));
                const bool visible = x >= g->scissor_x0 && x < g->scissor_x1 &&
                                     y >= g->scissor_y0 && y < g->scissor_y1 && !g->z_overflow;
                bool ok = true;
                if (visible) {
                    const uint32_t u = (su >> 16u) & u_mask;
                    const uint32_t v = (g->shadow[10] >> 16u) & g->uv_mask[1];
                    uint64_t source = (uint64_t)g->pixel[0] + (uint64_t)v * g->src_stride + u * 2u;
                    uint64_t dest = (uint64_t)g->pixel[4] + (uint64_t)(uint32_t)y * g->dst_stride +
                                    (uint64_t)(uint32_t)x * 2u;
                    if (m->wrap_local) {
                        source &= g->local_mask;
                        dest &= g->local_mask;
                    }
                    const uint64_t limit = m->local_bytes < RDV_LOCAL_MAX ? m->local_bytes : RDV_LOCAL_MAX;
                    if (source + 2u > limit || dest + 2u > limit) {
                        ok = false;
                    } else {
                        uint16_t raw;
                        memcpy(&raw, m->local + source, 2u);
                        bool store = true;
                        if (g->chroma_en || g->alpha_test_en) {
#if defined(__GNUC__) || defined(__clang__)
                            const uint32_t nat = (uint32_t)__builtin_bswap16(raw);
#else
                            const uint32_t nat = ((uint32_t)m->local[source] << 8u) | m->local[source + 1u];
#endif
                            if (g->chroma_en && (((nat * 0x00010001u) ^ g->pixel[23]) & g->pixel[26]) == 0u) {
                                if (g->alpha_test_en)
                                    store = false;
                                else
                                    raw = 0u;
                            } else if (g->alpha_test_en && 255u <= (g->pixel[29] & 255u)) {
                                store = false;
                            }
                        }
                        if (store) {
                            memcpy(m->local + dest, &raw, 2u);
                            if (!g->pixel_state->pick_hit)
                                rdv_pixel_registers_set_pick_hit(g->pixel_state, true);
                            if (rdv_memory_write_observed(m, (uint32_t)dest, 2u))
                                m->write_observer(m->write_observer_user, (uint32_t)dest, 2u);
                            if (m->write_watch)
                                m->write_watch(m->write_watch_user, (uint32_t)dest, 2u);
                        }
                    }
                }
                if (ok) {
                    const uint32_t nx = sx + dx;
                    const uint32_t nu = su + du;
                    g->shadow[0] = nx;
                    g->shadow[9] = nu;
                    g->shadow_valid |= (1u << 0u) | (1u << 9u);
                    g->uv_mask[0] = u_mask;
                    g->uv_mask_valid |= 1u;
                    r->graphics_count = cnt - 1u;
                    g->active_token = ++g->next_token;
                    g->completed_token = g->active_token;
                    c->gpr[bd]      = nx;
                    c->gpr[bd + 1u] = nu;
                    r->graphics_submissions++;
                    c->cycles      += 1u;
                    c->cycles_left -= 1;
                    return 0u;
                }
            }
        }
        const uint8_t pairs = draw_param_pairs(op);
        const uint8_t count = pairs ? 2u * pairs : 2u;
        const uint8_t align = count <= 2u ? 2u : count <= 4u ? 4u : count <= 8u ? 8u : 16u;
        const uint8_t amask = (uint8_t)~(align - 1u);
        uint8_t bases[3] = {(uint8_t)(d & amask), (uint8_t)(s2 & amask), (uint8_t)(s1 & amask)};

        /* Each aligned register group fits in its bank and contains whole
         * pairs. Check the FIFO pairs without walking every register. The
         * unsigned subtraction excludes addresses below the group base. */
        const bool writes_out = 33u - bases[0] < count;
        const bool pops_s2 = 32u - bases[1] < count;
        const bool pops_s1 = 32u - bases[2] < count;
        const bool has_peek = 40u - bases[1] < count || 40u - bases[2] < count;
        const unsigned need_in = 2u * (pops_s2 + pops_s1) + has_peek;
        if (writes_out && c->out_size >= vrd_output_limit(c, false))
            return 1u;
        if (need_in) {
            if (b->host_fifo_count || b->dma.busy)
                bridge_pump_host_fifo(b, c, need_in);
            if (c->in_size < need_in)
                return 1u;
        }
        /* Snapshot FIFO head/size so if rdv_software_graphics_fast_draw rejects,
         * we restore any popped FIFO words before handing off to 5-stage! */
        const uint32_t saved_in_head = c->in_head;
        const uint32_t saved_in_size = c->in_size;

        rdv_graphics_packet staged;
        rdv_graphics_packet *pkt = &staged;
        /* Same-layout scalar draw packets can be refreshed in the inactive
         * engine. Preserve the previous mode cache key until submission. */
        if (g->scalar_modes_valid && g->packet.kind == RDV_IC_DRAW &&
            g->packet.opcode == op && g->packet.drawctl == c->drawctl &&
            g->next_token != UINT64_MAX && g->pixel_state && g->pixel_state->permissive_hardware)
            pkt = &g->packet;
        else
            memset(pkt, 0, sizeof(*pkt));
        pkt->pc              = pc;
        pkt->instruction     = raw_ir;
        pkt->drawctl         = c->drawctl;
        pkt->count           = r->graphics_count;
        pkt->kind            = RDV_IC_DRAW;
        pkt->opcode          = op;
        pkt->destination     = d;
        pkt->source2         = s2;
        pkt->source1         = s1;
        pkt->operand_count   = count;
        pkt->parameter_pairs = pairs;
        pkt->repeated        = (uint8_t)(op == 0xe1u || op == 0xe5u || op == 0xf1u || op == 0xf3u ||
                                        op == 0xf9u || op == 0xfbu || op == 0xfdu);
        if (count == 2u && (bases[0] & bases[1] & bases[2] & 128u)) {
            /* Direct register pairs need neither segment translation nor the
             * FIFO and special-register helpers. Read all pairs before D. */
            for (unsigned bank = 0u; bank < 3u; ++bank) {
                const uint8_t base = bases[bank];
                pkt->physical[bank][0] = base;
                pkt->physical[bank][1] = base + 1u;
                memcpy(pkt->operands[bank], &c->gpr[base], 2u * sizeof(uint32_t));
            }
        } else {
            for (unsigned bank = 0u; bank < 3u; ++bank) {
                const uint8_t base = bases[bank];
                if (base >= 64u) {
                    /* Draw groups are aligned within one 16-word segment. */
                    const uint8_t phys = base < 128u ? (uint8_t)vrd_cpu_phys_reg(c, base) : base;
                    for (unsigned i = 0u; i < count; ++i)
                        pkt->physical[bank][i] = phys + i;
                    memcpy(pkt->operands[bank], &c->gpr[phys], count * sizeof(uint32_t));
                } else {
                    for (unsigned i = 0u; i < count; ++i) {
                        const uint8_t reg = (uint8_t)(base + i);
                        pkt->physical[bank][i] = reg;
                        pkt->operands[bank][i] = bank == 0u ? c->gpr[reg] : jit_read_reg(c, reg);
                    }
                }
            }
        }

        const uint32_t old_count = r->graphics_count;
        unsigned pixels = 0u;
        rdv_result rc;
#ifdef RDV2X_THREADED_PIXELS
        if (b->pixel_worker && b->device.mem.write_observer == board_jit_write_observer &&
            b->device.mem.write_observer_user == b)
            rc = rdv_software_fast_draw_threaded(g, pkt, &pixels, b->pixel_worker);
        else
#endif
            rc = rdv_software_graphics_fast_draw(g, pkt, &pixels);
        if (rc != RDV_OK) {
            c->in_head = saved_in_head;
            c->in_size = saved_in_size;
            return 1u;
        }

        /* Apply RISC destination pair updates matching rdv_graphics_draw_x1 */
        const bool repeat_writeback = pkt->repeated && pkt->parameter_pairs &&
                                      r->profile.pixel.repeated_parameter_writeback;
        if ((!pkt->repeated || op == 0xe5u || repeat_writeback) &&
            draw_count_active(op, old_count)) {
            const uint32_t repeats = repeat_writeback ? old_count & 0xffffu : 1u;
            for (unsigned i = 0u; i < count; ++i) {
                const uint8_t reg = pkt->physical[0][i];
                const uint32_t value = pkt->operands[1][i] + repeats * pkt->operands[2][i];
                if (reg >= 128u)
                    c->gpr[reg] = value; /* DRAW cannot be issued in Triangle mode. */
                else
                    jit_write_reg(c, reg, value);
            }
        }
        r->graphics_submissions++;
        unsigned units = pixels;
        if (g->parallel && pixels) {
            const unsigned lanes = rdv_parallel_word_lanes(g->bytes_per_pixel);
            const unsigned first = rdv_parallel_pixels_to_boundary(lanes, g->initial_x,
                                                                    g->x_negative);
            units = (pixels + lanes - first + lanes - 1u) / lanes;
        }
        uint64_t extra = units * (g->blend_en ? 2u : 1u);
        if (pixels && rdv_is_parameterized_span(g)) {
            /* Setup precedes the overlapping pixel and memory budgets. */
            const unsigned setup = rdv_rdraw_setup_clocks(g);
            extra = (uint64_t)setup + rdv_software_rdraw_clocks(g, pixels, c->cycles + setup);
        }
        if (extra > 4u * 1024u * 1024u)
            extra = 4u * 1024u * 1024u;
        if (extra) {
            c->cycles      += extra;
            c->cycles_left -= (int32_t)extra;
        }
        return 0u;
    }

    /* ---- 4. TRIANGLE ENGINE (0xfe) ---- */
    if (op == 0xfeu) {
        if ((c->drawctl & 15u) != 11u || ((d | s2 | s1) & 1u))
            return 1u;
        if (d == 32u && c->out_size + 1u > vrd_output_limit(c, false))
            return 1u;
        unsigned pops = 0u;
        bool has_peek = false;
        bool odd_peek_after_pop = false;
        if (is_fifo_pop_r(s2)) pops++;
        else if (is_fifo_peek_r(s2)) has_peek = true;
        if (s2 != 32u) {
            if (is_fifo_pop_r((uint8_t)(s2 + 1u))) pops++;
            else if (is_fifo_peek_r((uint8_t)(s2 + 1u))) {
                has_peek = true;
                if (pops) odd_peek_after_pop = true;
            }
        }
        if (is_fifo_pop_r(s1)) pops++;
        else if (is_fifo_peek_r(s1)) has_peek = true;
        if (s1 != 32u) {
            if (is_fifo_pop_r((uint8_t)(s1 + 1u))) pops++;
            else if (is_fifo_peek_r((uint8_t)(s1 + 1u))) {
                has_peek = true;
                if (pops) odd_peek_after_pop = true;
            }
        }
        const unsigned need_in = odd_peek_after_pop ? (pops + 1u) : (pops ? pops : (has_peek ? 1u : 0u));
        if (need_in) {
            if (b->host_fifo_count || b->dma.busy)
                bridge_pump_host_fifo(b, c, need_in);
            if (c->in_size < need_in)
                return 1u;
        }

        const uint32_t saved_in_head = c->in_head;
        const uint32_t saved_in_size = c->in_size;
        uint32_t a, bv;
        if (is_fifo_pop_r(s2) && !is_fifo_pop_r(s1)) {
            bv = jit_read_reg(c, s1);
            a  = jit_read_reg(c, s2);
        } else {
            a  = jit_read_reg(c, s2);
            bv = jit_read_reg(c, s1);
        }
        uint32_t a_odd = (s2 == 32u) ? jit_bswap32(a) : jit_read_reg(c, (uint8_t)(s2 + 1u));
        uint32_t b_odd = (s1 == 32u) ? jit_bswap32(bv) : jit_read_reg(c, (uint8_t)(s1 + 1u));
        const uint32_t res0 = a + bv;
        const uint32_t res1 = a_odd + b_odd;
        const uint32_t phys_d0 = vrd_cpu_phys_reg(c, d);
        const uint32_t phys_d1 = vrd_cpu_phys_reg(c, (uint8_t)(d + 1u));

        rdv_graphics_packet pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.pc              = pc;
        pkt.instruction     = raw_ir;
        pkt.drawctl         = c->drawctl;
        pkt.kind            = RDV_IC_TRIANGLE;
        pkt.opcode          = 0xfeu;
        pkt.destination     = d;
        pkt.source2         = s2;
        pkt.source1         = s1;
        pkt.operand_count   = 2u;
        pkt.triangle_shadow_tracked = 1u;
        pkt.triangle_shadow_valid   = c->triangle_shadow_valid;
        pkt.triangle_shadow_iter_color = (uint8_t)(c->triangle_shadow_iter_color & 0x0fu);
        for (unsigned i = 0u; i < RDV_GRAPHICS_TRI_REGS; ++i)
            if (c->triangle_shadow_valid & (UINT64_C(1) << i))
                pkt.triangle_registers[i] = c->triangle_shadow[i];
        /* Vector ADD precedes triangle launch and supplies final shadowed pair! */
        if (phys_d0 >= 128u && phys_d0 < 176u) {
            tri_apply_shadow_mono(pkt.triangle_registers, &pkt.triangle_shadow_valid,
                                  &pkt.triangle_shadow_iter_color,
                                  c->drawctl, phys_d0 - 128u, res0);
        }
        if (phys_d1 >= 128u && phys_d1 < 176u) {
            tri_apply_shadow_mono(pkt.triangle_registers, &pkt.triangle_shadow_valid,
                                  &pkt.triangle_shadow_iter_color,
                                  c->drawctl, phys_d1 - 128u, res1);
        }

        uint64_t extra;
        rdv_result rc;
#ifdef RDV2X_THREADED_PIXELS
        /* This observer touches cache validity only. A custom observer may
         * depend on intermediate VRAM contents or on the exact callback time. */
        if (b->pixel_worker && b->device.mem.write_observer == board_jit_write_observer &&
            b->device.mem.write_observer_user == b)
            rc = rdv_software_fast_triangle_timed_threaded(g, &pkt, NULL, c->cycles, &extra,
                                                           b->pixel_worker);
        else
#endif
            rc = rdv_software_fast_triangle_timed(g, &pkt, NULL, c->cycles, &extra);
        if (rc != RDV_OK) {
            c->in_head = saved_in_head;
            c->in_size = saved_in_size;
            return 1u;
        }

        jit_write_reg(c, d, res0);
        jit_write_reg(c, (uint8_t)(d + 1u), res1);
        if (pkt.drawctl & 0x100u)
            c->triangle_shadow_iter_color |= 0x0du;
        if (pkt.drawctl & 0x200u)
            c->triangle_shadow_iter_color |= 0x02u;
        r->graphics_submissions++;
        if (extra > 4u * 1024u * 1024u)
            extra = 4u * 1024u * 1024u;
        if (extra) {
            c->cycles      += extra;
            c->cycles_left -= (int32_t)extra;
        }
        return 0u;
    }

    return 1u;
}

bool vrd_board_jit_init(rdv_board_bus *b) {
    if (!b || !b->device.mem.local || b->device.mem.local_bytes == 0u)
        return false;
    /* Fast-path VRAM masking requires power-of-two VRAM size */
    if ((b->device.mem.local_bytes & (b->device.mem.local_bytes - 1u)) != 0u)
        return false;

    vrd_board_jit *j = (vrd_board_jit *)calloc(1u, sizeof(*j));
    if (!j)
        return false;

#if defined(__aarch64__) || defined(_M_ARM64)
    const vrd_arch host_arch = VRD_ARCH_ARM64;
#elif defined(__x86_64__) || defined(_M_X64)
    const vrd_arch host_arch = VRD_ARCH_X86_64;
#else
    const vrd_arch host_arch = VRD_ARCH_X86_64;
    free(j);
    return false;
#endif
    if (!vrd_jit_init(&j->jit, host_arch, VRD_CODE_CACHE_BYTES)) {
        free(j);
        return false;
    }

    vrd_cpu_init(&j->cpu, b->device.mem.local, (uint32_t)b->device.mem.local_bytes,
                 b->device.mem.rom);
    j->cpu.mmio_user         = b;
    j->cpu.mmio_read         = bridge_mmio_read;
    j->cpu.mmio_write        = bridge_mmio_write;
    j->cpu.spr_user          = b;
    j->cpu.spr_write         = bridge_spr_write;
    j->cpu.pixel_status_user = b;
    j->cpu.pixel_status      = bridge_pixel_status;
    j->cpu.gfx_user          = b;
    j->cpu.gfx_exec          = bridge_gfx_exec;
    j->cpu.fifo_refill_user  = b;
    j->cpu.fifo_refill       = bridge_fifo_refill;
    j->cpu.allow_tri_z_clear = board_allows_tri_z_clear(&b->device.risc);
    j->cpu.wrap_local        = b->device.mem.wrap_local;
    j->cpu.vram_fast_limit   = j->cpu.wrap_local ? VRD_LOCAL_MAX : j->cpu.vram_bytes;
    j->cpu.jit               = &j->jit;
    j->cpu.smc_bitmap        = j->jit.smc.page_count;
    j->cpu.vram_timing_user = b;
    board_jit_bind_native_timing(b, &j->cpu);

    b->dynarec = j;
    return true;
}

void vrd_board_jit_destroy(rdv_board_bus *b) {
    if (!b || !b->dynarec)
        return;
    vrd_board_jit *j = (vrd_board_jit *)b->dynarec;
    if (j->hardware_mode) {
        board_jit_set_timed_memory(b, true);
        b->device.mem.write_observer = j->fabric_write;
        b->device.mem.write_observer_user = j->fabric_write_user;
        b->device.mem.observer_min_addr = NULL;
        b->device.mem.observer_max_addr = NULL;
    }
    vrd_jit_destroy(&j->jit);
    free(j);
    b->dynarec = NULL;
}

void vrd_board_jit_flush(rdv_board_bus *b) {
    if (!b || !b->dynarec)
        return;
    vrd_board_jit *j = (vrd_board_jit *)b->dynarec;
    j->fifo_stall_valid = false;
    j->poll_block_id = UINT32_MAX;
    j->cpu.last_timed_data_line = UINT32_MAX;
    j->cpu.prefetched_pc = UINT32_MAX;
    vrd_jit_flush_all(&j->jit, &j->cpu);
}

void vrd_board_jit_invalidate(rdv_board_bus *b, uint32_t addr, uint32_t size) {
    if (!b || !b->dynarec || !size)
        return;
    vrd_board_jit *j = (vrd_board_jit *)b->dynarec;
    /* A FIFO stall retains its decoded word across VRAM invalidation. */
    if (addr >= VRD_LOCAL_MAX || !j->jit.smc.page_count)
        return;
    if (j->cpu.vram_timing && !b->dynarec_force_interpreter) {
        j->cpu.last_timed_data_line = UINT32_MAX;
        j->cpu.prefetched_pc = UINT32_MAX;
        rdv_fabric_local_written(&b->fabric, addr, size);
    }
    const uint32_t end = size > VRD_LOCAL_MAX - addr ? VRD_LOCAL_MAX : addr + size;
    const uint32_t first = addr > j->jit.smc.min_addr ? addr : j->jit.smc.min_addr;
    const uint32_t limit = end < j->jit.smc.max_addr ? end : j->jit.smc.max_addr;
    if (first >= limit)
        return;
    const uint32_t p0 = first >> VRD_SMC_PAGE_SHIFT;
    const uint32_t p1 = (limit - 1u) >> VRD_SMC_PAGE_SHIFT;
    for (uint32_t p = p0; p <= p1; ++p) {
        if (j->jit.smc.page_count[p]) {
            vrd_jit_invalidate_range(&j->jit, &j->cpu, addr, size);
            return;
        }
    }
}

static bool fetch_be32(const rdv_memory *m, uint32_t pc, uint32_t *out) {
    if ((pc & 3u) != 0u)
        return false;
    if (pc <= 0x00fffffcu && m->local && m->local_bytes >= 4u) {
        uint32_t off = pc;
        if ((size_t)off + 4u > m->local_bytes) {
            if (!m->wrap_local)
                return false;
            off &= (uint32_t)(m->local_bytes - 1u);
        }
        const uint8_t *p = m->local + off;
        *out = ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
               ((uint32_t)p[2] << 8u)  | p[3];
        return true;
    }
    const uint8_t *rom_data = NULL;
    if (pc >= VRD_ROM_BASE && m->rom && m->rom_bytes >= VRD_ROM_BYTES)
        rom_data = m->rom + (pc - VRD_ROM_BASE);
    else if (m->creative_flash && rdv_creative_flash_contains(pc, 4u))
        rom_data = m->creative_flash + (pc - RDV_CREATIVE_FLASH_BASE);
    if (rom_data) {
        const uint8_t *p = rom_data;
        *out = ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
               ((uint32_t)p[2] << 8u)  | p[3];
        return true;
    }
    return false;
}

static void restore_decoded_word(rdv_latch *stage, uint32_t pc, uint32_t raw) {
    memset(stage, 0, sizeof(*stage));
    stage->valid = true;
    stage->pc = pc;
    (void)rdv_decode_fast(raw, &stage->ir);
}

void vrd_board_jit_restore_fifo_latch(rdv_board_bus *b) {
    vrd_board_jit *j = b->dynarec;
    if (!j || !j->fifo_stall_valid)
        return;
    rdv_risc *r = &b->device.risc;
    const uint32_t pc = j->fifo_stall_pc;
    rdv_latch *d = r->stage[RDV_D];
    if (r->fetch_pc != pc || d->valid || r->stage[RDV_F]->valid ||
        r->fetch_request_active || r->host_hold || r->halted || r->faulted) {
        j->fifo_stall_valid = false;
        return;
    }

    uint32_t current;
    const uint32_t slot_pc = vrd_pc_next(pc);
    if (fetch_be32(r->memory, pc, &current) && current == j->fifo_stall_ir &&
        (!j->fifo_stall_has_slot ||
         (fetch_be32(r->memory, slot_pc, &current) && current == j->fifo_stall_slot_ir)))
        return;

    /* Keep Decode and any delay slot covered by the native FIFO guard. */
    restore_decoded_word(d, pc, j->fifo_stall_ir);
    r->fetch_pc = slot_pc;
    if (j->fifo_stall_has_slot) {
        restore_decoded_word(r->stage[RDV_F], slot_pc, j->fifo_stall_slot_ir);
        r->fetch_pc = vrd_pc_next(slot_pc);
    }
    b->dynarec_fallback_active = true;
    b->dynarec_fallback_issued = r->issued + 1u;
    j->fifo_stall_valid = false;
}

static bool board_allows_tri_z_clear(const rdv_risc *r) {
    return !r->strict_hazards && !r->strict_triangle_step;
}

static bool board_requires_memory_bounds(const rdv_memory *mem) {
    return mem && !mem->wrap_local && !mem->permissive_unpopulated;
}

bool vrd_board_jit_can_exec_pc(const rdv_board_bus *b, uint32_t pc) {
    const rdv_risc *r = &b->device.risc;
    const vrd_board_jit *j = b->dynarec;
    if (j && j->profile_revision == r->profile_revision &&
        j->cpu.vram == b->device.mem.local &&
        j->cpu.wrap_local == b->device.mem.wrap_local &&
        j->cpu.prefetch_requires_interpreter == (r->prefetch || r->timing_callback)) {
        const vrd_block *blk = j->jit.l1[(pc >> 2u) & (VRD_L1_TABLE_SIZE - 1u)];
        if (blk && blk->valid && blk->start_pc == pc &&
            blk->timed == (j->cpu.vram_timing != NULL) &&
            (!blk->uses_seg || blk->seg_key == (r->seg & 0x7777u)) &&
            (!blk->uses_tri_shadow || blk->drawctl_key == (r->drawctl & 0x400fu)))
            return true;
    }
    uint32_t raw;
    vrd_insn in, slot;
    if (!fetch_be32(&b->device.mem, pc, &raw) || !vrd_decode(pc, raw, &in))
        return false;
    if (in.info->has_delay_slot) {
        const uint32_t slot_pc = vrd_pc_next(pc);
        if (!fetch_be32(&b->device.mem, slot_pc, &raw) || !vrd_decode(slot_pc, raw, &slot))
            return false;
    }
    const vrd_lowering_mode mode = {
        .seg = r->seg, .drawctl = r->drawctl, .has_spr = true, .has_graphics = true,
        .profile = r->custom_profile ? &r->profile : NULL, .has_seed = r->seed_rom != NULL,
        .strict_memory_bounds = board_requires_memory_bounds(r->memory),
        .allow_tri_z_clear = board_allows_tri_z_clear(r),
        .prefetch_requires_interpreter = r->prefetch || r->timing_callback,
        .timed_prefetch = j && j->cpu.timed_prefetch
    };
    return vrd_ir_can_lower(&mode, &in, in.info->has_delay_slot ? &slot : NULL);
}

unsigned vrd_board_jit_min_fallback_insns(const rdv_board_bus *b, uint32_t pc) {
    uint32_t raw = 0u;
    vrd_insn in;
    if (fetch_be32(&b->device.mem, pc, &raw) && vrd_decode(pc, raw, &in) && in.info->has_delay_slot)
        return 2u;
    return 1u;
}

/* Linearize only the live words, preserving order across different ring
 * capacities on the interpreter and JIT sides of a slice. */
static inline void copy_fifo_words(uint32_t *dst, const uint32_t *src, unsigned head,
                                   unsigned size, unsigned capacity) {
    if (!size)
        return;
    if (size == 1u) {
        dst[0] = src[head];
        return;
    }
    const unsigned contiguous = capacity - head;
    const unsigned first = size < contiguous ? size : contiguous;
    memcpy(dst, src + head, first * sizeof(*dst));
    if (first < size)
        memcpy(dst + first, src, (size - first) * sizeof(*dst));
}

static void sync_risc_to_cpu(const rdv_risc *r, vrd_cpu *c) {
    /* A debugger reset or interpreter execution can drain the load delay. */
    if (c->pc != r->fetch_pc || c->cycles != r->cycles || c->retired != r->retired)
        c->pending_load = 0u;
    memcpy(&c->gpr[128], &r->gpr[128], 128u * sizeof(uint32_t));
    c->pc                = r->fetch_pc;
    c->seg               = r->seg;
    c->flag              = r->flag;
    c->clip              = r->clip;
    c->scale             = r->scale;
    c->seed              = r->seed;
    c->seed_index        = r->seed_index;
    c->riscintr          = r->riscintr;
    c->drawctl           = r->drawctl;
    c->allow_tri_z_clear = board_allows_tri_z_clear(r);
    c->timer_base        = r->timer_base;
    c->timer_epoch_cycle = r->timer_epoch_cycle;
    c->cycles            = r->cycles;
    c->retired           = r->retired;
    c->profile           = r->custom_profile ? &r->profile : NULL;
    c->mmio_alias_base   = r->memory ? r->memory->mmio_alias_base : 0u;
    c->strict_memory_bounds = board_requires_memory_bounds(r->memory);
    c->branches          = r->branches;
    c->seed_rom          = r->seed_rom;
    c->halted            = r->halted;
    c->faulted           = false;
    c->wrap_local        = r->memory ? r->memory->wrap_local : true;
    c->vram_fast_limit   = c->wrap_local ? VRD_LOCAL_MAX : c->vram_bytes;
    if (r->memory && r->memory->local)
        c->vram = r->memory->local;
    c->prefetch_requests = r->prefetch_requests;
    c->last_prefetch_address = r->last_prefetch_address;
    c->rom = (r->memory && r->memory->rom && r->memory->rom_bytes >= VRD_ROM_BYTES)
                 ? r->memory->rom
                 : NULL;
    c->creative_flash = r->memory ? r->memory->creative_flash : NULL;

    c->in_head  = 0u;
    c->in_size  = r->input.size;
    c->in_limit = r->input.limit;
    copy_fifo_words(c->in_fifo, r->input.data, r->input.head, r->input.size, r->input.limit);

    c->out_head  = 0u;
    c->out_size  = r->output.size;
    c->out_limit = r->output.limit;
    copy_fifo_words(c->out_fifo, r->output.data, r->output.head, r->output.size, r->output.limit);

    if (r->triangle_shadow_valid || c->triangle_shadow_valid) {
        memcpy(c->triangle_shadow, r->triangle_shadow, sizeof(c->triangle_shadow));
        c->triangle_shadow_valid = r->triangle_shadow_valid;
    }
    c->triangle_shadow_iter_color = r->triangle_shadow_iter_color;
}

static void sync_cpu_to_risc(const vrd_cpu *c, rdv_risc *r) {
    memcpy(&r->gpr[128], &c->gpr[128], 128u * sizeof(uint32_t));
    r->fetch_pc          = c->pc;
    r->seg               = c->seg;
    r->flag              = c->flag;
    r->clip              = c->clip;
    r->scale             = c->scale;
    r->seed              = c->seed;
    r->seed_index        = c->seed_index;
    r->riscintr          = c->riscintr;
    r->drawctl           = c->drawctl;
    r->timer_base        = c->timer_base;
    r->timer_epoch_cycle = c->timer_epoch_cycle;
    r->cycles            = c->cycles;
    r->retired           = c->retired;
    r->branches          = c->branches;
    r->halted            = c->halted;
    r->prefetch_requests = c->prefetch_requests;
    r->last_prefetch_address = c->last_prefetch_address;

    r->input.head = 0u;
    r->input.size = (uint8_t)c->in_size;
    r->input.tail = c->in_size == r->input.limit ? 0u : r->input.size;
    copy_fifo_words(r->input.data, c->in_fifo, c->in_head, c->in_size, RDV_INPUT_FIFO_DEPTH);

    r->output.head = 0u;
    r->output.size = (uint8_t)c->out_size;
    r->output.tail = c->out_size == r->output.limit ? 0u : r->output.size;
    copy_fifo_words(r->output.data, c->out_fifo, c->out_head, c->out_size, VRD_FIFO_CAPACITY);

    if (c->triangle_shadow_valid || r->triangle_shadow_valid) {
        memcpy(r->triangle_shadow, c->triangle_shadow, sizeof(r->triangle_shadow));
        r->triangle_shadow_valid = c->triangle_shadow_valid;
    }
    r->triangle_shadow_iter_color = c->triangle_shadow_iter_color;
}

void vrd_board_jit_bind_observers(rdv_board_bus *b) {
    if (!b || !b->dynarec)
        return;
    vrd_board_jit *j = (vrd_board_jit *)b->dynarec;
    if (!j->hardware_mode) {
        j->fabric_write = b->device.mem.write_observer;
        j->fabric_write_user = b->device.mem.write_observer_user;
        j->hardware_mode = true;
    }
    b->device.mem.write_observer_user = b;
    b->device.mem.write_observer      = board_jit_write_observer;
    board_jit_set_timed_memory(b, b->dynarec_force_interpreter || vrd_board_jit_uses_scheduler(b));
    board_jit_sync_write_observer_range(b);
}

bool rdv_board_jit_get_profile(const rdv_board_bus *b, rdv_board_jit_profile *out) {
    const vrd_board_jit *j = b ? (const vrd_board_jit *)b->dynarec : NULL;
    if (!j || !out)
        return false;

    *out = (rdv_board_jit_profile){
        .native_retired = j->native_retired,
        .dispatches = j->jit.stats.dispatches,
        .cache_hits = j->jit.stats.cache_hits,
        .compiled = j->jit.stats.blocks_compiled,
        .compile_failures = j->jit.stats.compile_failures,
        .invalidated = j->jit.stats.blocks_invalidated,
        .self_invalidations = j->cpu.smc_self_hits,
        .chains = j->jit.stats.chains_patched,
        .cache_flushes = j->jit.stats.cache_flushes,
        .emitted_bytes = j->jit.stats.bytes_emitted,
        .input_stalls = j->input_stalls,
        .output_stalls = j->output_stalls,
        .interpreter_exits = j->interpreter_exits,
        .dma_poll_clocks = j->dma_poll_clocks,
        .dma_scalar_clocks = j->dma_scalar_clocks,
    };
    return true;
}

void rdv_board_jit_configure(rdv_board_bus *b, bool force_interpreter, bool chaining,
                             bool self_loops, bool optimize_ir, unsigned block_limit) {
    vrd_board_jit *j = b ? (vrd_board_jit *)b->dynarec : NULL;
    if (!j)
        return;

    if (block_limit == 0u || block_limit > VRD_MAX_BLOCK_INSNS)
        block_limit = VRD_MAX_BLOCK_INSNS;

    if (b->dynarec_force_interpreter != force_interpreter ||
        j->jit.enable_chaining != chaining || j->jit.enable_self_loops != self_loops ||
        j->jit.enable_ir_optimization != optimize_ir || j->jit.max_block_insns != block_limit) {
        vrd_board_jit_flush(b);
        j->cpu.last_exit_tag = 0u;
        b->dynarec_force_interpreter = force_interpreter;
        if (j->hardware_mode)
            board_jit_set_timed_memory(b, force_interpreter || vrd_board_jit_uses_scheduler(b));
        board_jit_sync_write_observer_range(b);
        j->jit.enable_chaining = chaining;
        j->jit.enable_self_loops = self_loops;
        j->jit.enable_ir_optimization = optimize_ir;
        j->jit.max_block_insns = block_limit;
    }
}

static void board_jit_update_profile(rdv_board_bus *b, vrd_board_jit *j) {
    const rdv_risc *r = &b->device.risc;
    if (j->profile_revision == r->profile_revision)
        return;
    /* A profile can change which backend owns the code cache. */
    vrd_board_jit_flush(b);
    j->cpu.pending_load = 0u;
    board_jit_bind_native_timing(b, &j->cpu);
    if (j->hardware_mode)
        board_jit_set_timed_memory(b, b->dynarec_force_interpreter || vrd_board_jit_uses_scheduler(b));
    board_jit_sync_write_observer_range(b);
    j->profile_revision = r->profile_revision;
}

rdv_result vrd_board_jit_tick(rdv_board_bus *b) {
    vrd_board_jit *j = b->dynarec;
    rdv_risc *r = &b->device.risc;
    board_jit_update_profile(b, j);
    const uint64_t before = r->retired;
    const rdv_result rc = rdv_risc_tick_native(r, b->risc_step_active, vrd_jit_execute_x1, &j->jit);
    j->native_retired += r->retired - before;
    j->input_stalls += rc == RDV_STALL_INPUT;
    j->output_stalls += rc == RDV_STALL_OUTPUT;
    return rc;
}

unsigned vrd_board_jit_run_scalar(rdv_board_bus *b, unsigned budget, rdv_result *status) {
    vrd_board_jit *j = b->dynarec;
    rdv_risc *r = &b->device.risc;
    board_jit_update_profile(b, j);
    const uint64_t before = r->retired;
    const unsigned ran = rdv_risc_run_steady_native(r, budget, status, vrd_jit_execute_x1,
                                                  &j->jit, &b->clock);
    j->native_retired += r->retired - before;
    j->dma_scalar_clocks += ran;
    return ran;
}

typedef struct vrd_poll_sample {
    uint32_t address, value;
    unsigned reads;
} vrd_poll_sample;

static uint32_t board_jit_poll_read(void *user, uint32_t address, uint32_t width) {
    vrd_poll_sample *sample = user;
    if (address != sample->address || width != 4u)
        return 0u;
    ++sample->reads;
    return sample->value;
}

bool vrd_board_jit_run_poll(rdv_board_bus *b, uint32_t pc, uint32_t address,
                            unsigned dest, uint32_t value, unsigned periods) {
    vrd_board_jit *j = b->dynarec;
    vrd_cpu *cpu = &j->cpu;
    const rdv_risc *r = &b->device.risc;
    board_jit_update_profile(b, j);
    if (cpu->vram_timing)
        return false;
    if (cpu->vram != r->memory->local || cpu->wrap_local != r->memory->wrap_local)
        vrd_board_jit_flush(b);

    /* Run the complete translated block against the stable MMIO sample.
     * Its three architectural instructions span four scheduled clocks. */
    sync_risc_to_cpu(r, cpu);
    cpu->pc = pc;
    cpu->gpr[dest] = value;
    cpu->pending_load = 0u;
    cpu->last_exit_tag = 0u;
    vrd_poll_sample sample = {address, value, 0u};
    cpu->mmio_read = board_jit_poll_read;
    cpu->mmio_user = &sample;
    const vrd_exit_reason exit = vrd_jit_run(&j->jit, cpu, 3);
    cpu->mmio_read = bridge_mmio_read;
    cpu->mmio_user = b;
    cpu->last_exit_tag = 0u;
    cpu->pending_load = 0u;
    if (exit != VRD_EXIT_BUDGET || cpu->pc != pc || cpu->retired - r->retired != 3u ||
        cpu->cycles - r->cycles != 3u || cpu->gpr[dest] != value || sample.reads != 1u)
        return false;
    j->native_retired += 3u;
    j->dma_poll_clocks += (uint64_t)periods * 4u;
    return true;
}

bool vrd_board_jit_run(rdv_board_bus *b, unsigned budget, unsigned *ran_out,
                       vrd_exit_reason *reason_out) {
    vrd_board_jit *j = b->dynarec;
    if (!j || !budget)
        return false;

    rdv_risc *r = &b->device.risc;
    board_jit_update_profile(b, j);
    const bool dma_active = b->dma.busy && !b->dma.faulted && b->host.read_dword &&
                            b->host.bus_master_enabled && (b->pci_config[4] & 4u) &&
                            (b->native[0x72] & 8u);
    if (j->fifo_stall_valid && j->fifo_stall_pc == r->fetch_pc &&
        b->risc_tick_status == RDV_STALL_INPUT && r->input.size == 0u &&
        b->host_fifo_count == 0u && !dma_active) {
        if (ran_out)
            *ran_out = 0u;
        if (reason_out)
            *reason_out = VRD_EXIT_STALL_INPUT;
        return true;
    }
    j->fifo_stall_valid = false;

    const rdv_memory *mem = r->memory;
    if (mem && (j->cpu.vram != mem->local || j->cpu.wrap_local != mem->wrap_local ||
                j->cpu.rom != (mem->rom_bytes >= VRD_ROM_BYTES ? mem->rom : NULL) ||
                j->cpu.creative_flash != mem->creative_flash)) {
        vrd_board_jit_flush(b);
    }
    if (r->custom_profile &&
        (((j->cpu.seed_rom != NULL) != (r->seed_rom != NULL)) ||
         j->cpu.strict_memory_bounds != board_requires_memory_bounds(mem)))
        vrd_board_jit_flush(b);
    const bool observed_prefetch = r->prefetch || r->timing_callback;
    if (j->cpu.prefetch_requires_interpreter != observed_prefetch) {
        /* Blocks can contain hints after their entry instruction. Discard
         * old translations when a callback begins or stops observing them. */
        vrd_board_jit_flush(b);
        j->cpu.prefetch_requires_interpreter = observed_prefetch;
    }
    sync_risc_to_cpu(r, &j->cpu);
    j->poll_block_id = UINT32_MAX;
    board_jit_sync_write_observer_range(b);
    if (j->cpu.vram_timing)
        board_jit_refresh_cache_ptrs(b, &j->cpu);
    const uint64_t start_cycles = j->cpu.cycles;
    const uint64_t start_retired = j->cpu.retired;

    const vrd_exit_reason ex = vrd_jit_run(&j->jit, &j->cpu, (int32_t)budget);

    if (j->cpu.extra_loop_fetch_hits) {
        b->fabric.stats.requests[RDV_MASTER_RISC_I] += j->cpu.extra_loop_fetch_hits;
        b->fabric.stats.i_hits += j->cpu.extra_loop_fetch_hits;
        j->cpu.extra_loop_fetch_hits = 0u;
    }
    if (j->cpu.extra_d_hits) {
        b->fabric.stats.requests[RDV_MASTER_RISC_D] += j->cpu.extra_d_hits;
        if (b->fabric.cfg.shared_line_bytes)
            b->fabric.stats.shared_hits += j->cpu.extra_d_hits;
        else
            b->fabric.stats.d_hits += j->cpu.extra_d_hits;
        j->cpu.extra_d_hits = 0u;
    }
    const uint64_t delta = j->cpu.cycles - start_cycles;
    j->native_retired += j->cpu.retired - start_retired;
    j->input_stalls += ex == VRD_EXIT_STALL_INPUT;
    j->output_stalls += ex == VRD_EXIT_STALL_OUTPUT;
    j->interpreter_exits += ex == VRD_EXIT_GRAPHICS || ex == VRD_EXIT_FAULT;
    sync_cpu_to_risc(&j->cpu, r);

    if ((ex == VRD_EXIT_STALL_INPUT || ex == VRD_EXIT_STALL_OUTPUT) && mem) {
        const uint32_t pc = r->fetch_pc;
        vrd_insn in;
        j->fifo_stall_pc = pc;
        j->fifo_stall_valid = fetch_be32(mem, pc, &j->fifo_stall_ir);
        j->fifo_stall_has_slot = j->fifo_stall_valid && vrd_decode(pc, j->fifo_stall_ir, &in) &&
            in.info->has_delay_slot &&
            fetch_be32(mem, vrd_pc_next(pc), &j->fifo_stall_slot_ir);
    }

    if (ran_out)
        *ran_out = (unsigned)delta;
    if (reason_out)
        *reason_out = ex;
    return true;
}
