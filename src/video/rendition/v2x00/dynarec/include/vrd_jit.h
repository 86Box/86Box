/* SPDX-License-Identifier: GPL-2.0-or-later
 * Unified Verite V2200 Dynamic Recompiler (x86-64 native & ARM64 backend)
 * with multi-GPR allocation, direct block chaining, reverse unlinking, and SMC tuning.
 */
#ifndef VRD_JIT_H
#define VRD_JIT_H

#include "vrd_ir.h"
#include "vrd_smc.h"
#include "vrd_types.h"
#include "rdv2x/risc.h"

#define VRD_CODE_CACHE_BYTES (8u * 1024u * 1024u) /* 8 MiB native code cache */
#define VRD_BLOCK_POOL_MAX   16384u
#define VRD_L1_TABLE_SIZE    4096u
#define VRD_IC_TABLE_SIZE    1024u                /* Inline indirect-jump L1 cache */
#define VRD_HASH_TABLE_SIZE  32768u
#define VRD_MAX_BLOCK_CODE_PAGES \
    ((VRD_MAX_BLOCK_INSNS * 4u + 2u * ((1u << VRD_SMC_PAGE_SHIFT) - 1u)) >> VRD_SMC_PAGE_SHIFT)
#define VRD_MAX_BLOCK_EXITS  2u                   /* taken + fallthrough */

struct vrd_block;
struct vrd_arm64_emu;
typedef rdv_result (*vrd_x1_kernel)(rdv_risc *, rdv_latch *);

typedef struct vrd_chain_edge {
    struct vrd_block *src_block;
    struct vrd_block *dst_block;
    uint8_t          *patch_addr;    /* JMP rel32 (x64) or B rel26 (ARM64) site */
    uint8_t          *stub_addr;     /* original unchained exit stub target */
    struct vrd_chain_edge *next_in;  /* intrusive list of incoming links on dst_block */
} vrd_chain_edge;

typedef struct vrd_block_exit {
    uint32_t          target_pc;
    uint8_t          *patch_addr;    /* patchable branch instruction in code cache */
    uint8_t          *stub_addr;     /* unchained trampoline address */
    bool              valid;
    bool              chained;
    vrd_chain_edge   *edge;
} vrd_block_exit;

typedef struct vrd_code_page_ref {
    struct vrd_block *block;
    struct vrd_code_page_ref *next;
    struct vrd_code_page_ref **prev;
    uint32_t page;
} vrd_code_page_ref;

typedef struct vrd_block {
    uint32_t          id;
    uint32_t          start_pc;
    uint32_t          end_pc;
    uint32_t          source_start;  /* physical VRAM range, including wrapped PC aliases */
    uint32_t          source_end;
    uint32_t          source_limit;
    uint32_t          seg_key;       /* 0xffffffff if !uses_seg */
    uint32_t          drawctl_key;   /* 0xffffffff if !uses_tri_shadow */
    uint32_t          guest_insns;
    uint32_t          guest_cycles;
    uint16_t          load_at[VRD_MAX_BLOCK_INSNS + 1u];
    uint64_t          entry_reads[2];
    uint32_t          code_size;
    uint8_t          *code;          /* C-ABI prologue entry point */
    uint8_t          *body;          /* Direct-chained body entry point (skips prologue!) */
    bool              valid;
    bool              uses_seg;
    bool              uses_tri_shadow;
    bool              mutates_keys;
    bool              smc_hot;
    bool              has_self_loop;
    bool              has_timer;
    bool              timed;
    bool              timed_fetch_loop; /* a pinned loop contained in one VRAM I-cache line */
    bool              pure_poll_loop;   /* pinned read-only loop with invariant single MMIO load */
    vrd_block_exit    exits[VRD_MAX_BLOCK_EXITS];
    vrd_chain_edge   *incoming;      /* all blocks currently chained TO this block */
    vrd_code_page_ref page_refs[VRD_MAX_BLOCK_CODE_PAGES];
    unsigned          page_ref_count;
    uint64_t          exec_count;
} vrd_block;

typedef struct vrd_jit_stats {
    uint64_t blocks_compiled;
    uint64_t blocks_invalidated;
    uint64_t chains_patched;
    uint64_t chains_unlinked;
    uint64_t cache_flushes;
    uint64_t self_loop_blocks;
    uint64_t bytes_emitted;
    uint64_t dispatches;
    uint64_t cache_hits;
    uint64_t compile_failures;
} vrd_jit_stats;

typedef struct vrd_ic_entry {
    uint32_t pc;
    uint32_t key;
    uint8_t *body;
} vrd_ic_entry;

typedef struct vrd_jit {
    vrd_arch               arch;
    uint8_t               *code_buf;  /* emission and relative-address calculations */
    uint8_t               *code_rx;   /* native execution view */
    size_t                 code_cap;
    size_t                 code_used;
    uint8_t               *epilogue_code; /* shared epilogue stub for all blocks */
    vrd_block             *blocks;
    uint32_t               block_count;
    uint32_t               block_cap;
    vrd_block             *l1[VRD_L1_TABLE_SIZE];
    vrd_ic_entry           ic_table[VRD_IC_TABLE_SIZE];
    vrd_block             *hash[VRD_HASH_TABLE_SIZE];
    vrd_code_page_ref    **code_pages;
    vrd_smc_state          smc;
    vrd_jit_stats          stats;
    struct vrd_arm64_emu  *arm64_emu; /* non-NULL when executing ARM64 via Unicorn */
    bool                   enable_chaining;
    bool                   enable_self_loops;
    bool                   enable_ir_optimization;
    unsigned               max_block_insns;
    vrd_x1_kernel          x1[2][RVUX_OP_COUNT]; /* primary and paired scalar */
    unsigned               x1_count;
} vrd_jit;

bool       vrd_jit_init(vrd_jit *jit, vrd_arch arch, size_t code_bytes);
void       vrd_jit_destroy(vrd_jit *jit);
void       vrd_jit_flush_all(vrd_jit *jit, vrd_cpu *cpu);
vrd_block *vrd_jit_lookup(vrd_jit *jit, const vrd_cpu *cpu, uint32_t pc);
vrd_block *vrd_jit_compile(vrd_jit *jit, vrd_cpu *cpu, uint32_t pc);
void       vrd_jit_chain(vrd_jit *jit, vrd_block *src, unsigned exit_idx, vrd_block *dst);
void       vrd_jit_invalidate_range(vrd_jit *jit, vrd_cpu *cpu, uint32_t addr, uint32_t size);

/* Execute up to cycle_budget cycles using the configured backend (x86-64 or ARM64). */
vrd_exit_reason vrd_jit_run(vrd_jit *jit, vrd_cpu *cpu, int32_t cycle_budget);
uint32_t        vrd_jit_enter_timed_block(vrd_cpu *cpu, uint32_t block_id);

size_t vrd_emit_x1_kernel(vrd_arch arch, uint8_t *code, size_t capacity, unsigned op, bool paired);
rdv_result vrd_jit_execute_x1(void *user, rdv_risc *r, rdv_latch *l, bool paired);

#if defined(__APPLE__) && defined(__aarch64__) && defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
void vrd_jit_call_apple_arm64(vrd_cpu *cpu, const uint8_t *entry);
#endif

/* Backend compilation entry points */
uint8_t *vrd_x64_emit_epilogue(vrd_jit *jit);
bool     vrd_x64_compile_block(vrd_jit *jit, const vrd_ir_block *ir, vrd_block *blk);
void     vrd_x64_patch_jump(uint8_t *patch_addr, const uint8_t *target_addr);

uint8_t *vrd_a64_emit_epilogue(vrd_jit *jit);
bool     vrd_a64_compile_block(vrd_jit *jit, const vrd_ir_block *ir, vrd_block *blk);
void     vrd_a64_patch_branch(uint8_t *patch_addr, const uint8_t *target_addr);

#endif
