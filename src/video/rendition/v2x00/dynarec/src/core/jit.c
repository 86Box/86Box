/* SPDX-License-Identifier: GPL-2.0-or-later
 * Unified Verite V2200 Dynamic Recompiler Execution Dispatcher
 * (Native x86-64 execution & Unicorn QEMU ARM64 execution + online block chaining).
 */
#include <string.h>

#include "vrd_arm64_emu.h"
#include "vrd_jit.h"

typedef void (*vrd_native_entry_fn)(vrd_cpu *cpu);

static void reserve_block_fetches(vrd_cpu *cpu, const vrd_block *blk) {
    /* Reserve complete cache-line portions, including the branch delay slot.
     * ICacheOff forces a miss on each instruction fetch. */
    const unsigned line_bytes = 1u << (cpu->timed_i_line_shift ? cpu->timed_i_line_shift : 5u);
    const unsigned fetch_step = (cpu->flag & 8u) ? 4u : line_bytes;
    const unsigned block_bytes = blk->guest_insns * 4u;
    uint32_t *tail = blk->has_timer ? cpu->timer_fetch_tail : NULL;
    if (tail)
        memset(tail, 0, blk->guest_insns * sizeof(*tail));

    unsigned remaining = block_bytes;
    uint32_t address = blk->start_pc;
    while (remaining) {
        const unsigned to_line_end = fetch_step - (address & (fetch_step - 1u));
        const unsigned bytes = remaining < to_line_end ? remaining : to_line_end;
        const uint64_t before = tail ? cpu->cycles : 0u;
        cpu->vram_timing(cpu->vram_timing_user, cpu, address, 4u, true);
        if (tail)
            tail[(block_bytes - remaining) / 4u] = (uint32_t)(cpu->cycles - before);
        address = (address + bytes) & (VRD_LOCAL_MAX - 1u);
        remaining -= bytes;
    }

    /* Timer includes a wait to fetch the current instruction and excludes
     * waits reserved for subsequent instructions in the same block. */
    if (tail) {
        uint32_t later = 0u;
        for (unsigned i = blk->guest_insns; i > 0u; --i) {
            const uint32_t wait = tail[i - 1u];
            tail[i - 1u] = later;
            later += wait;
        }
    }
}

uint32_t vrd_jit_enter_timed_block(vrd_cpu *cpu, uint32_t block_id) {
    const vrd_block *blk = &cpu->jit->blocks[block_id];
    cpu->pc = blk->start_pc;
    if (blk->start_pc < VRD_LOCAL_MAX && cpu->prefetched_pc != blk->start_pc) {
        reserve_block_fetches(cpu, blk);
        if (cpu->cycles_left <= 0) {
            cpu->prefetched_pc = blk->start_pc;
            return 0u;
        }
    }

    cpu->prefetched_pc = UINT32_MAX;
    if (vrd_load_use_conflict(cpu->pending_load, blk->entry_reads)) {
        cpu->pending_load = 0u;
        ++cpu->cycles;
        if (--cpu->cycles_left == 0) {
            cpu->prefetched_pc = blk->start_pc;
            return 0u;
        }
    }

    if (blk->timed_fetch_loop)
        cpu->timed_loop_ready = cpu->warm_instruction &&
            cpu->warm_instruction(cpu->vram_timing_user, cpu, blk->start_pc);
    return 1u;
}

vrd_exit_reason vrd_jit_run(vrd_jit *jit, vrd_cpu *cpu, int32_t cycle_budget) {
    if (!jit || !cpu || cycle_budget <= 0)
        return VRD_EXIT_BUDGET;

    cpu->jit        = jit;
    cpu->smc_bitmap = jit->smc.page_count;
    cpu->ic_table   = jit->ic_table;
    cpu->ic_key     = vrd_compute_ic_key(cpu->seg, cpu->drawctl);
    cpu->current_block_id = UINT32_MAX;
    cpu->cycles_left = cycle_budget;
    cpu->exit_reason = VRD_EXIT_NONE;

    if (cpu->halted)
        return VRD_EXIT_HALT;
    if (cpu->faulted)
        return VRD_EXIT_FAULT;

    /* The x86-64 body prepares timing at every entry, including native chains.
     * Other backends prepare and recover the pending load in the dispatcher. */
    const bool dispatch_timing = cpu->vram_timing && jit->arch != VRD_ARCH_X86_64;
    while (cpu->cycles_left > 0) {
        jit->stats.dispatches++;
        vrd_block *blk = vrd_jit_lookup(jit, cpu, cpu->pc);
        if (blk) {
            jit->stats.cache_hits++;
        } else {
            blk = vrd_jit_compile(jit, cpu, cpu->pc);
            if (!blk) {
                jit->stats.compile_failures++;
                cpu->last_exit_tag = 0u;
                cpu->exit_pc       = cpu->pc;
                cpu->exit_reason   = VRD_EXIT_GRAPHICS;
                return VRD_EXIT_GRAPHICS;
            }
        }

        if (dispatch_timing && !vrd_jit_enter_timed_block(cpu, blk->id))
            return VRD_EXIT_BUDGET;
        const uint64_t start_retired = dispatch_timing ? cpu->retired : 0u;

        /* Complete deferred block chaining if the previous block exited unchained */
        if ((cpu->last_exit_tag & 0x80000000u) != 0u) {
            uint32_t src_id   = (cpu->last_exit_tag & 0x7fffffffu) >> 2u;
            unsigned exit_idx = cpu->last_exit_tag & 3u;
            cpu->last_exit_tag = 0u;
            if (src_id < jit->block_count) {
                vrd_block *src = &jit->blocks[src_id];
                if (src->valid)
                    vrd_jit_chain(jit, src, exit_idx, blk);
            }
        }

        cpu->exit_reason = VRD_EXIT_NONE;
        cpu->last_exit_tag = 0u;
        /* A block invalidated while executing cannot take an outgoing chain. */
        cpu->active_block_invalidated = 0u;
        blk->exec_count++;

#if defined(__x86_64__) || defined(_M_X64)
        const bool native = jit->arch == VRD_ARCH_X86_64;
#elif defined(__aarch64__) || defined(_M_ARM64)
        const bool native = jit->arch == VRD_ARCH_ARM64 && !jit->arm64_emu;
#else
        const bool native = false;
#endif
        if (native) {
            const uint8_t *entry = jit->code_rx + (blk->code - jit->code_buf);
#if defined(__APPLE__) && defined(__aarch64__) && defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
            vrd_jit_call_apple_arm64(cpu, entry);
#else
            ((vrd_native_entry_fn)(uintptr_t)entry)(cpu);
#endif
        } else {
            if (!jit->arm64_emu || !vrd_arm64_emu_exec_block(jit->arm64_emu, cpu, blk)) {
                cpu->faulted     = true;
                cpu->exit_reason = VRD_EXIT_FAULT;
                return VRD_EXIT_FAULT;
            }
        }

        if (dispatch_timing && cpu->retired != start_retired) {
            const uint64_t count = cpu->retired - start_retired;
            cpu->pending_load = count <= blk->guest_insns ? blk->load_at[count] : 0u;
        }
        cpu->current_block_id = UINT32_MAX;
        switch ((vrd_exit_reason)cpu->exit_reason) {
        case VRD_EXIT_DISPATCH:
            continue;
        case VRD_EXIT_SMC:
            /* Self-modifying store invalidated current block; continue cleanly at updated pc */
            continue;
        case VRD_EXIT_BUDGET:
        case VRD_EXIT_NONE:
            if (cpu->cycles_left <= 0)
                return VRD_EXIT_BUDGET;
            continue;
        default:
            return (vrd_exit_reason)cpu->exit_reason;
        }
    }
    return VRD_EXIT_BUDGET;
}
