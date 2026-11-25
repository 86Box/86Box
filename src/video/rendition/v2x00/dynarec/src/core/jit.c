/* SPDX-License-Identifier: GPL-2.0-or-later
 * Unified Verite V2200 Dynamic Recompiler Execution Dispatcher
 * (Native x86-64 execution & Unicorn QEMU ARM64 execution + online block chaining).
 */
#include "vrd_arm64_emu.h"
#include "vrd_jit.h"

typedef void (*vrd_native_entry_fn)(vrd_cpu *cpu);

vrd_exit_reason vrd_jit_run(vrd_jit *jit, vrd_cpu *cpu, int32_t cycle_budget) {
    if (!jit || !cpu || cycle_budget <= 0)
        return VRD_EXIT_BUDGET;

    cpu->jit        = jit;
    cpu->smc_bitmap = jit->smc.page_count;
    cpu->current_block_id = UINT32_MAX;
    cpu->cycles_left = cycle_budget;
    cpu->exit_reason = VRD_EXIT_NONE;

    if (cpu->halted)
        return VRD_EXIT_HALT;
    if (cpu->faulted)
        return VRD_EXIT_FAULT;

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

        if (cpu->vram_timing && blk->start_pc < VRD_LOCAL_MAX &&
            cpu->prefetched_pc != blk->start_pc) {
            /* Timing profile dispatches every block. Reserve complete
             * cache-line portions, including a branch's delay slot. */
            unsigned remaining = blk->guest_insns * 4u;
            uint32_t address = blk->start_pc;
            while (remaining) {
                const unsigned line_bytes = (cpu->flag & 8u) ? 16u : 32u;
                const unsigned to_line_end = line_bytes - (address & (line_bytes - 1u));
                const unsigned bytes = remaining < to_line_end ? remaining : to_line_end;
                /* With I-cache enabled, one word triggers a whole line fill. */
                cpu->vram_timing(cpu->vram_timing_user, cpu, address, (cpu->flag & 8u) ? bytes : 4u,
                                 true);
                address = (address + bytes) & (VRD_LOCAL_MAX - 1u);
                remaining -= bytes;
            }
            if (cpu->cycles_left <= 0) {
                cpu->prefetched_pc = blk->start_pc;
                return VRD_EXIT_BUDGET;
            }
        }
        if (cpu->vram_timing)
            cpu->prefetched_pc = UINT32_MAX;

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
