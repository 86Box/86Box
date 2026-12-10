/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native Code Cache, L1/L2 Keyed Block Table, Direct Block Chaining,
 * Intrusive Reverse Unlinking, and Sub-Page Exact SMC Invalidation.
 */
#include "vrd_arm64_emu.h"
#include "vrd_jit.h"
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#if defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>
#if defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
/* The host x86 dynarec interprets instructions while compiling them. Its
 * device callbacks can enter the Vérité cache or execute a RISC block. */
extern int codegen_in_recompile;
static _Thread_local bool inside_vrd_execution;
#endif
#endif
#endif

static inline uint32_t hash_key(uint32_t pc, uint32_t seg, uint32_t drawctl) {
    uint32_t h = (pc >> 2u) * 2654435761u;
    h ^= (seg * 2246822519u) ^ (drawctl * 3266489917u);
    h ^= h >> 16u;
    return h & (VRD_HASH_TABLE_SIZE - 1u);
}

static inline uint32_t l1_index(uint32_t pc) {
    return (pc >> 2u) & (VRD_L1_TABLE_SIZE - 1u);
}

static inline uint32_t ic_index(uint32_t pc) {
    return (pc >> 2u) & (VRD_IC_TABLE_SIZE - 1u);
}

static inline uint32_t cpu_ic_key(const vrd_cpu *cpu) {
    return vrd_compute_ic_key(cpu->seg, cpu->drawctl);
}

static inline void populate_ic(vrd_jit *jit, const vrd_cpu *cpu, const vrd_block *blk) {
    if (!jit->enable_chaining ||
        (jit->arch != VRD_ARCH_X86_64 && jit->arch != VRD_ARCH_ARM64) ||
        !blk || !blk->valid || blk->smc_hot || !blk->body)
        return;
    vrd_ic_entry *e = &jit->ic_table[ic_index(blk->start_pc)];
    e->pc   = blk->start_pc;
    e->key  = cpu_ic_key(cpu);
    e->body = jit->arm64_emu ? blk->body : (jit->code_rx + (blk->body - jit->code_buf));
}

static inline bool block_matches_cpu(const vrd_block *b, const vrd_cpu *cpu, uint32_t pc) {
    if (!b || !b->valid || b->start_pc != pc || b->timed != (cpu->vram_timing != NULL))
        return false;
    if (b->uses_seg && b->seg_key != (cpu->seg & 0x7777u))
        return false;
    if (b->uses_tri_shadow && b->drawctl_key != (cpu->drawctl & 0x400fu))
        return false;
    return true;
}

/* On Apple Silicon, MAP_JIT write access is per thread. Return to
 * execution mode after each emitter or chain patch, including patches
 * made by a helper called from an executing block. */
static inline void set_code_writable(bool writable) {
#if defined(__APPLE__) && defined(__aarch64__)
#if defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
    writable = writable || (codegen_in_recompile && !inside_vrd_execution);
#endif
    if (__builtin_available(macOS 11.0, *))
        pthread_jit_write_protect_np(writable ? 0 : 1);
#else
    (void)writable;
#endif
}

#if defined(__APPLE__) && defined(__aarch64__) && defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
void vrd_jit_call_apple_arm64(vrd_cpu *cpu, const uint8_t *entry) {
    const bool restore_host_write = codegen_in_recompile != 0;
    if (restore_host_write) {
        inside_vrd_execution = true;
        set_code_writable(false);
    }
    ((void (*)(vrd_cpu *))(uintptr_t)entry)(cpu);
    if (restore_host_write) {
        inside_vrd_execution = false;
        set_code_writable(true);
    }
}
#endif

static void publish_code(vrd_jit *jit, const uint8_t *write_addr, size_t size) {
    uint8_t *entry = jit->code_rx + (write_addr - jit->code_buf);
#ifdef _WIN32
    FlushInstructionCache(GetCurrentProcess(), entry, size);
#else
    __builtin___clear_cache((char *)entry, (char *)entry + size);
#endif
}

static inline void patch_exit_jump(vrd_jit *jit, uint8_t *patch_addr, const uint8_t *target) {
    set_code_writable(true);
    if (jit->arch == VRD_ARCH_X86_64) {
        vrd_x64_patch_jump(patch_addr, target);
    } else {
        vrd_a64_patch_branch(patch_addr, target);
    }
    set_code_writable(false);
    if (jit->arch == VRD_ARCH_ARM64 && jit->arm64_emu)
        vrd_arm64_emu_invalidate_tb(jit->arm64_emu, patch_addr, 4u);
    publish_code(jit, patch_addr, jit->arch == VRD_ARCH_X86_64 ? 5u : 4u);
}

static void emit_shared_epilogue(vrd_jit *jit) {
    jit->code_used = 0u;
    set_code_writable(true);
    if (jit->arch == VRD_ARCH_X86_64)
        jit->epilogue_code = vrd_x64_emit_epilogue(jit);
    else
        jit->epilogue_code = vrd_a64_emit_epilogue(jit);
    set_code_writable(false);
    if (jit->epilogue_code)
        publish_code(jit, jit->epilogue_code, jit->code_used);
    /* Align next block start to 16 bytes */
    jit->code_used = (jit->code_used + 15u) & ~(size_t)15u;
}

bool vrd_jit_init(vrd_jit *jit, vrd_arch arch, size_t code_bytes) {
    memset(jit, 0, sizeof(*jit));
    jit->arch = arch;
    jit->code_cap = code_bytes ? code_bytes : VRD_CODE_CACHE_BYTES;
    /* Backend branch displacements must span the whole cache. */
    if (jit->code_cap > 64u * 1024u * 1024u)
        return false;
    jit->code_cap = (jit->code_cap + 4095u) & ~(size_t)4095u;
    jit->block_cap = VRD_BLOCK_POOL_MAX;
    jit->enable_chaining   = true;
    jit->enable_self_loops = true;
    jit->enable_ir_optimization = true;
    jit->max_block_insns = VRD_MAX_BLOCK_INSNS;

#ifdef _WIN32
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_EXECUTE_READWRITE,
                                        0, (DWORD)jit->code_cap, NULL);
    if (!mapping)
        return false;
    jit->code_buf = (uint8_t *)MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, jit->code_cap);
    jit->code_rx = (uint8_t *)MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_EXECUTE,
                                           0, 0, jit->code_cap);
    CloseHandle(mapping);
#elif defined(__APPLE__) && defined(__aarch64__) && defined(MAP_JIT)
    jit->code_buf = (uint8_t *)mmap(NULL, jit->code_cap,
                                    PROT_READ | PROT_WRITE | PROT_EXEC,
                                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
    if (jit->code_buf == MAP_FAILED)
        jit->code_buf = NULL;
    jit->code_rx = jit->code_buf;
#else
    /* Strict W^X via dual-mapped anonymous backing fd (memfd_create / shm_open). */
    int fd = -1;
#if defined(__linux__) && defined(SYS_memfd_create)
    fd = (int)syscall(SYS_memfd_create, "vrd_jit", 1u /* MFD_CLOEXEC */);
#endif
#ifndef __ANDROID__
    /* Android's libc does not provide POSIX shared memory. */
    if (fd < 0) {
        static volatile uint32_t shm_seq = 0u;
        char name[64];
        const uint32_t seq =
#if defined(__GNUC__) || defined(__clang__)
            __atomic_fetch_add(&shm_seq, 1u, __ATOMIC_RELAXED);
#else
            shm_seq++;
#endif
        snprintf(name, sizeof(name), "/vrd_jit_%ld_%u", (long)getpid(), seq);
        fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0)
            (void)shm_unlink(name);
    }
#endif
    if (fd >= 0 && ftruncate(fd, (off_t)jit->code_cap) == 0) {
        void *rw = mmap(NULL, jit->code_cap, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        void *rx = mmap(NULL, jit->code_cap, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
        close(fd);
        if (rw != MAP_FAILED && rx != MAP_FAILED) {
            jit->code_buf = (uint8_t *)rw;
            jit->code_rx  = (uint8_t *)rx;
        } else {
            if (rw != MAP_FAILED)
                munmap(rw, jit->code_cap);
            if (rx != MAP_FAILED)
                munmap(rx, jit->code_cap);
        }
    } else if (fd >= 0) {
        close(fd);
    }
#endif
    if (!jit->code_buf || !jit->code_rx) {
        vrd_jit_destroy(jit);
        return false;
    }

    jit->blocks = (vrd_block *)calloc(jit->block_cap, sizeof(vrd_block));
    jit->code_pages = (vrd_code_page_ref **)calloc(VRD_SMC_NUM_PAGES, sizeof(*jit->code_pages));
    if (!jit->blocks || !jit->code_pages) {
        vrd_jit_destroy(jit);
        return false;
    }

    if (!vrd_smc_init(&jit->smc)) {
        vrd_jit_destroy(jit);
        return false;
    }
    emit_shared_epilogue(jit);
    if (!jit->epilogue_code) {
        vrd_jit_destroy(jit);
        return false;
    }
    return true;
}

static void free_all_edges(vrd_jit *jit) {
    for (uint32_t i = 0u; i < jit->block_count; ++i) {
        for (unsigned e = 0u; e < VRD_MAX_BLOCK_EXITS; ++e) {
            if (jit->blocks[i].exits[e].edge) {
                free(jit->blocks[i].exits[e].edge);
                jit->blocks[i].exits[e].edge = NULL;
            }
        }
        jit->blocks[i].incoming = NULL;
    }
}

void vrd_jit_destroy(vrd_jit *jit) {
    vrd_smc_destroy(&jit->smc);
    free(jit->code_pages);
    jit->code_pages = NULL;
    if (jit->blocks) {
        free_all_edges(jit);
        free(jit->blocks);
        jit->blocks = NULL;
    }
    if (jit->code_buf) {
#ifdef _WIN32
        UnmapViewOfFile(jit->code_buf);
#else
        if (jit->code_rx && jit->code_rx != jit->code_buf)
            munmap(jit->code_rx, jit->code_cap);
        munmap(jit->code_buf, jit->code_cap);
#endif
        jit->code_buf = NULL;
    }
#ifdef _WIN32
    if (jit->code_rx)
        UnmapViewOfFile(jit->code_rx);
#endif
    jit->code_rx = NULL;
}

void vrd_jit_flush_all(vrd_jit *jit, vrd_cpu *cpu) {
    if (!jit->block_count && !jit->x1_count)
        return;
    free_all_edges(jit);
    if (jit->arm64_emu && jit->code_used > 0u)
        vrd_arm64_emu_invalidate_tb(jit->arm64_emu, jit->code_buf, jit->code_used);

    memset(jit->blocks, 0, (size_t)jit->block_count * sizeof(vrd_block));
    memset(jit->l1,     0, sizeof(jit->l1));
    memset(jit->ic_table, 0, sizeof(jit->ic_table));
    memset(jit->hash,   0, sizeof(jit->hash));
    /* Preserve page_heat / page_hot across flushes so SMC tuning persists! */
    vrd_smc_clear_counts(&jit->smc);
    memset(jit->code_pages, 0, VRD_SMC_NUM_PAGES * sizeof(*jit->code_pages));
    jit->block_count = 0u;
    memset(jit->x1, 0, sizeof(jit->x1));
    jit->x1_count = 0u;
    jit->stats.cache_flushes++;
    emit_shared_epilogue(jit);
    if (cpu) {
        cpu->smc_flushes++;
        cpu->last_exit_tag = 0u;
        cpu->prefetched_pc = UINT32_MAX;
    }
}

rdv_result vrd_jit_execute_x1(void *user, rdv_risc *r, rdv_latch *l, bool paired) {
    vrd_jit *jit = user;
    const unsigned op = paired ? l->paired_raw >> 24u : l->ir.opcode;
    vrd_x1_kernel entry = jit->x1[paired][op];
    if (!entry) {
        const size_t offset = (jit->code_used + 15u) & ~(size_t)15u;
        if (offset >= jit->code_cap)
            return RDV_ERR_CONFIG;
        uint8_t *const code = jit->code_buf + offset;
        set_code_writable(true);
        const size_t size = vrd_emit_x1_kernel(jit->arch, code, jit->code_cap - offset, op, paired);
        set_code_writable(false);
        if (!size) {
            jit->stats.compile_failures++;
            return RDV_ERR_CONFIG;
        }
        publish_code(jit, code, size);
        entry = (vrd_x1_kernel)(uintptr_t)(jit->code_rx + offset);
        jit->x1[paired][op] = entry;
        jit->x1_count++;
        jit->code_used = offset + size;
        jit->stats.blocks_compiled++;
        jit->stats.bytes_emitted += size;
    } else {
        jit->stats.cache_hits++;
    }
    jit->stats.dispatches++;
#if defined(__APPLE__) && defined(__aarch64__) && defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
    const bool restore_host_write = codegen_in_recompile != 0;
    if (restore_host_write) {
        inside_vrd_execution = true;
        set_code_writable(false);
    }
    const rdv_result rc = entry(r, l);
    if (restore_host_write) {
        inside_vrd_execution = false;
        set_code_writable(true);
    }
    return rc;
#else
    return entry(r, l);
#endif
}

vrd_block *vrd_jit_lookup(vrd_jit *jit, const vrd_cpu *cpu, uint32_t pc) {
    vrd_block *b = jit->l1[l1_index(pc)];
    if (block_matches_cpu(b, cpu, pc)) {
        populate_ic(jit, cpu, b);
        return b;
    }

    uint32_t seg = cpu->seg & 0x7777u;
    uint32_t dc  = cpu->drawctl & 0x400fu;

    /* Probe both specialized key and generic (0xffffffff) variants */
    uint32_t keys[4][2] = {
        {seg, dc},
        {seg, 0xffffffffu},
        {0xffffffffu, dc},
        {0xffffffffu, 0xffffffffu}
    };
    for (unsigned k = 0u; k < 4u; ++k) {
        uint32_t slot = hash_key(pc, keys[k][0], keys[k][1]);
        for (uint32_t probe = 0u; probe < VRD_HASH_TABLE_SIZE; ++probe) {
            vrd_block *cand = jit->hash[(slot + probe) & (VRD_HASH_TABLE_SIZE - 1u)];
            if (!cand)
                break;
            if (block_matches_cpu(cand, cpu, pc)) {
                jit->l1[l1_index(pc)] = cand;
                populate_ic(jit, cpu, cand);
                return cand;
            }
        }
    }
    return NULL;
}

static void insert_block_hash(vrd_jit *jit, vrd_block *blk) {
    uint32_t slot = hash_key(blk->start_pc, blk->seg_key, blk->drawctl_key);
    for (uint32_t probe = 0u; probe < VRD_HASH_TABLE_SIZE; ++probe) {
        uint32_t idx = (slot + probe) & (VRD_HASH_TABLE_SIZE - 1u);
        if (!jit->hash[idx] || !jit->hash[idx]->valid) {
            jit->hash[idx] = blk;
            break;
        }
    }
    jit->l1[l1_index(blk->start_pc)] = blk;
}

static void unwatch_code(vrd_jit *jit, vrd_block *block) {
    for (unsigned i = 0; i < block->page_ref_count; ++i) {
        vrd_code_page_ref *ref = &block->page_refs[i];
        *ref->prev = ref->next;
        if (ref->next)
            ref->next->prev = ref->prev;
        const uint32_t start = ref->page << VRD_SMC_PAGE_SHIFT;
        vrd_smc_unregister_block(&jit->smc, start, start + 1u);
    }
    block->page_ref_count = 0u;
}

static bool watch_code_range(vrd_jit *jit, vrd_block *block, uint32_t start, uint32_t end) {
    if (start >= end)
        return true;
    const uint32_t first = start >> VRD_SMC_PAGE_SHIFT;
    const uint32_t last = (end - 1u) >> VRD_SMC_PAGE_SHIFT;
    for (uint32_t page = first; page <= last; ++page) {
        /* A physical wrap in boards with less than one SMC page can visit
         * that page twice. Each block must appear in a page list only once. */
        if (block->page_ref_count && block->page_refs[0].page == page)
            continue;
        if (block->page_ref_count >= VRD_MAX_BLOCK_CODE_PAGES)
            return false;
        vrd_code_page_ref *ref = &block->page_refs[block->page_ref_count++];
        *ref = (vrd_code_page_ref){
            .block = block,
            .next = jit->code_pages[page],
            .prev = &jit->code_pages[page],
            .page = page
        };
        if (ref->next)
            ref->next->prev = &ref->next;
        jit->code_pages[page] = ref;
        const uint32_t page_start = page << VRD_SMC_PAGE_SHIFT;
        /* The observer uses this bounding range for byte writes anywhere in
         * the watched page, including native fills and mirrored addresses. */
        vrd_smc_register_block(&jit->smc, page_start, page_start + (1u << VRD_SMC_PAGE_SHIFT));
    }
    return true;
}

static bool watch_code(vrd_jit *jit, vrd_block *block) {
    if (block->source_start >= VRD_LOCAL_MAX)
        return true;
    const uint32_t end = block->source_end < block->source_limit ? block->source_end : block->source_limit;
    return watch_code_range(jit, block, block->source_start, end) &&
           (block->source_end <= block->source_limit ||
            watch_code_range(jit, block, 0u, block->source_end - block->source_limit));
}

vrd_block *vrd_jit_compile(vrd_jit *jit, vrd_cpu *cpu, uint32_t pc) {
    vrd_ir_block ir;
    bool hot_page = vrd_smc_page_is_hot(&jit->smc,
        pc < VRD_LOCAL_MAX && cpu->wrap_local ? pc & cpu->vram_mask : pc);

    /* Flush code cache cleanly if nearing code or block pool capacity */
    if (jit->block_count >= jit->block_cap - 1u || jit->code_used + 32768u >= jit->code_cap)
        vrd_jit_flush_all(jit, cpu);

    if (!vrd_ir_build(cpu, pc, hot_page, jit->max_block_insns, &ir) || ir.overflow)
        return NULL;
    if (!jit->enable_self_loops || (ir.timed_loads && jit->arch != VRD_ARCH_X86_64))
        ir.has_self_loop = false;
    vrd_ir_optimize(&ir, jit->enable_ir_optimization);

    uint32_t id = jit->block_count;
    vrd_block *blk = &jit->blocks[id];
    memset(blk, 0, sizeof(*blk));
    blk->id              = id;
    blk->start_pc        = ir.start_pc;
    blk->end_pc          = ir.end_pc;
    blk->source_limit    = cpu->vram_bytes;
    blk->source_start    = pc < VRD_LOCAL_MAX && cpu->wrap_local ? pc & cpu->vram_mask : pc;
    uint32_t source_bytes = (ir.end_pc - pc) & 0x00ffffffu;
    if (pc < VRD_LOCAL_MAX && source_bytes > blk->source_limit)
        source_bytes = blk->source_limit; /* A tiny mirrored framebuffer can wrap more than once. */
    blk->source_end      = blk->source_start + source_bytes;
    blk->uses_seg        = ir.uses_seg;
    blk->uses_tri_shadow = ir.uses_tri_shadow;
    blk->mutates_keys    = ir.mutates_keys;
    blk->seg_key         = ir.uses_seg ? ir.seg_snapshot : 0xffffffffu;
    blk->drawctl_key     = ir.uses_tri_shadow ? ir.drawctl_key : 0xffffffffu;
    blk->guest_insns     = ir.guest_insns;
    blk->guest_cycles    = ir.guest_cycles;
    if (ir.timed_loads) {
        memcpy(blk->load_at, ir.load_at, sizeof(blk->load_at));
        memcpy(blk->entry_reads, ir.entry_reads, sizeof(blk->entry_reads));
        const unsigned bytes = ir.guest_insns * 4u;
        if (!ir.has_timer && ir.line_stride && bytes && ir.start_pc <= VRD_LOCAL_MAX - bytes &&
            (!cpu->wrap_local || (blk->source_start < cpu->vram_bytes &&
                                  bytes <= cpu->vram_bytes - blk->source_start))) {
            const uint32_t first = blk->source_start >> ir.timed_i_line_shift;
            const uint32_t last = (blk->source_start + bytes - 1u) >> ir.timed_i_line_shift;
            ir.timed_i_line_tag = first;
            if (last - first < VRD_INLINE_ICACHE_LINES)
                ir.timed_i_line_count = (uint8_t)(last - first + 1u);
        }
    }
    blk->smc_hot         = ir.smc_sensitive;
    blk->has_self_loop   = ir.has_self_loop;
    blk->has_timer       = ir.has_timer;
    blk->timed           = ir.timed_loads;

    jit->code_used = (jit->code_used + 15u) & ~(size_t)15u;
    size_t start_off = jit->code_used;
    set_code_writable(true);
    bool ok = (jit->arch == VRD_ARCH_X86_64)
                  ? vrd_x64_compile_block(jit, &ir, blk)
                  : vrd_a64_compile_block(jit, &ir, blk);
    set_code_writable(false);
    if (!ok || !watch_code(jit, blk)) {
        unwatch_code(jit, blk);
        jit->code_used = start_off;
        return NULL;
    }

    publish_code(jit, blk->code, jit->code_used - start_off);
    blk->valid     = true;
    blk->code_size = (uint32_t)(jit->code_used - start_off);
    jit->block_count++;
    jit->stats.blocks_compiled++;
    jit->stats.bytes_emitted += blk->code_size;
    if (blk->has_self_loop)
        jit->stats.self_loop_blocks++;

    insert_block_hash(jit, blk);
    populate_ic(jit, cpu, blk);

    if (jit->arm64_emu)
        vrd_arm64_emu_invalidate_tb(jit->arm64_emu, blk->code, blk->code_size);
    return blk;
}

void vrd_jit_chain(vrd_jit *jit, vrd_block *src, unsigned exit_idx, vrd_block *dst) {
    if (!jit->enable_chaining || !src || !dst || !src->valid || !dst->valid)
        return;
    if (exit_idx >= VRD_MAX_BLOCK_EXITS)
        return;
    if (src->timed != dst->timed || (src->timed && jit->arch != VRD_ARCH_X86_64))
        return;
    /* Do not chain into or out of hot SMC pages (prevents patch/unlink thrashing!)
     * or out of blocks that mutate Seg / DrawCtl (exit keys differ from entry keys!). */
    if (src->smc_hot || dst->smc_hot || src->mutates_keys)
        return;
    /* Only chain if compile-time specialization keys are guaranteed compatible */
    if (dst->uses_seg && (!src->uses_seg || src->seg_key != dst->seg_key))
        return;
    if (dst->uses_tri_shadow && (!src->uses_tri_shadow || src->drawctl_key != dst->drawctl_key))
        return;

    vrd_block_exit *ex = &src->exits[exit_idx];
    if (!ex->valid || ex->chained || !ex->patch_addr || ex->target_pc != dst->start_pc)
        return;

    vrd_chain_edge *edge = (vrd_chain_edge *)malloc(sizeof(vrd_chain_edge));
    if (!edge)
        return;
    edge->src_block  = src;
    edge->dst_block  = dst;
    edge->patch_addr = ex->patch_addr;
    edge->stub_addr  = ex->stub_addr;
    edge->next_in    = dst->incoming;
    dst->incoming    = edge;

    ex->edge    = edge;
    ex->chained = true;

    /* Patch direct jump straight to dst->body (bypasses prologue!) */
    patch_exit_jump(jit, ex->patch_addr, dst->body);
    jit->stats.chains_patched++;
}

static void unlink_block(vrd_jit *jit, vrd_block *blk) {
    /* 1. Unlink all incoming jumps from other blocks pointing to blk */
    vrd_chain_edge *in = blk->incoming;
    while (in) {
        vrd_chain_edge *next = in->next_in;
        if (in->src_block && in->src_block->valid && in->patch_addr && in->stub_addr) {
            patch_exit_jump(jit, in->patch_addr, in->stub_addr);
            for (unsigned e = 0u; e < VRD_MAX_BLOCK_EXITS; ++e) {
                if (in->src_block->exits[e].edge == in) {
                    in->src_block->exits[e].chained = false;
                    in->src_block->exits[e].edge    = NULL;
                }
            }
            jit->stats.chains_unlinked++;
        }
        free(in);
        in = next;
    }
    blk->incoming = NULL;

    /* 2. Remove blk's outgoing edges from target blocks' incoming lists */
    for (unsigned e = 0u; e < VRD_MAX_BLOCK_EXITS; ++e) {
        vrd_chain_edge *out = blk->exits[e].edge;
        if (!out)
            continue;
        if (out->dst_block) {
            vrd_chain_edge **pp = &out->dst_block->incoming;
            while (*pp) {
                if (*pp == out) {
                    *pp = out->next_in;
                    break;
                }
                pp = &(*pp)->next_in;
            }
        }
        /* The invalidated source can still be finishing its current instruction. */
        patch_exit_jump(jit, out->patch_addr, out->stub_addr);
        free(out);
        blk->exits[e].edge    = NULL;
        blk->exits[e].chained = false;
    }
}

void vrd_jit_invalidate_range(vrd_jit *jit, vrd_cpu *cpu, uint32_t addr, uint32_t size) {
    if (!size || addr >= VRD_LOCAL_MAX)
        return;
    uint32_t end_addr   = size > VRD_LOCAL_MAX - addr ? VRD_LOCAL_MAX : addr + size;
    uint32_t first_page = addr >> VRD_SMC_PAGE_SHIFT;
    uint32_t last_page  = (end_addr - 1u) >> VRD_SMC_PAGE_SHIFT;
    bool any_hit        = false;

    jit->smc.total_writes_checked++;
    for (uint32_t page = first_page; page <= last_page; ++page) {
        for (vrd_code_page_ref *ref = jit->code_pages[page]; ref;) {
            vrd_block *b = ref->block;
            ref = ref->next;
            const uint32_t source_end =
                b->source_end < b->source_limit ? b->source_end : b->source_limit;
            const bool wrapped_hit = b->source_end > b->source_limit &&
                                     addr < b->source_end - b->source_limit;
            if (!((end_addr > b->source_start && addr < source_end) || wrapped_hit))
                continue;

            any_hit = true;
            unlink_block(jit, b);
            unwatch_code(jit, b);
            b->valid = false;
            if (jit->l1[l1_index(b->start_pc)] == b)
                jit->l1[l1_index(b->start_pc)] = NULL;
            if (jit->ic_table[ic_index(b->start_pc)].pc == b->start_pc)
                jit->ic_table[ic_index(b->start_pc)].body = NULL;
            jit->stats.blocks_invalidated++;
            jit->smc.exact_invalidations++;
            if (cpu) {
                cpu->smc_flushes++;
                if (cpu->current_block_id == b->id) {
                    cpu->active_block_invalidated = 1u;
                    cpu->smc_self_hits++;
                }
            }
        }
    }

    if (!any_hit) {
        jit->smc.false_sharing_skips++;
        return;
    }

    /* Update SMC page heat and promote repeatedly-modified code pages to hot-SMC mode */
    for (uint32_t p = first_page; p <= last_page && p < VRD_SMC_NUM_PAGES; ++p) {
        if (jit->smc.page_heat[p] < 0xffffu)
            jit->smc.page_heat[p]++;
        if (!jit->smc.page_hot[p] && jit->smc.page_heat[p] >= VRD_SMC_HOT_THRESHOLD) {
            jit->smc.page_hot[p] = 1u;
            jit->smc.hot_pages_promoted++;
        }
    }
}
