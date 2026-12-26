/* SPDX-License-Identifier: GPL-2.0-or-later
 * Rendition Verite V2200 RISC Dynamic Recompiler (x86-64 & ARM64)
 * Core CPU architectural state, exit reasons, and helper table.
 */
#ifndef VRD_TYPES_H
#define VRD_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "rvux/profile.h"

#define VRD_LOCAL_MAX       0x01000000u /* 16 MiB local VRAM space */
#define VRD_ROM_BASE        0xfffe0000u /* 128 KiB RISC EPROM */
#define VRD_MAX_BLOCK_INSNS 64u
#define VRD_ROM_BYTES       0x00020000u
#define VRD_MMIO_BASE       0xffe00000u
#define VRD_MMIO_END        0xffe00ffcu
#define VRD_SEED_ROM_WORDS  8192u
#define VRD_FIFO_CAPACITY   32u
#define VRD_SMC_PAGE_SHIFT  8u          /* 256-byte pages = 64 instructions/page */
#define VRD_SMC_PAGE_BYTES  (1u << VRD_SMC_PAGE_SHIFT)
#define VRD_SMC_NUM_PAGES   (VRD_LOCAL_MAX >> VRD_SMC_PAGE_SHIFT) /* 65536 pages */

typedef enum vrd_arch {
    VRD_ARCH_X86_64 = 0,
    VRD_ARCH_ARM64  = 1
} vrd_arch;

typedef enum vrd_exit_reason {
    VRD_EXIT_NONE         = 0,
    VRD_EXIT_BUDGET       = 1, /* Block cycle budget exhausted */
    VRD_EXIT_HALT         = 2, /* HALT instruction executed */
    VRD_EXIT_STALL_INPUT  = 3, /* Input FIFO empty on pop/peek */
    VRD_EXIT_STALL_OUTPUT = 4, /* Output FIFO full on push */
    VRD_EXIT_MMIO         = 5, /* Unhandled/external MMIO exit */
    VRD_EXIT_GRAPHICS     = 6, /* Graphics engine instruction (step/draw/fill/tri/spr) */
    VRD_EXIT_SMC          = 7, /* Self-modifying write hit current block */
    VRD_EXIT_FAULT        = 8, /* Undefined/unaligned/memory fault */
    VRD_EXIT_DISPATCH     = 9  /* Unchained jump / indirect branch -> return to dispatcher */
} vrd_exit_reason;

typedef enum vrd_helper_id {
    VRD_H_READ_SPECIAL = 0,  /* uint32_t(vrd_cpu *c, uint32_t reg) */
    VRD_H_WRITE_SPECIAL,     /* uint32_t(vrd_cpu *c, uint32_t reg, uint32_t val) -> 0 ok, !=0 exit */
    VRD_H_READ_MEM_SLOW,     /* uint32_t(vrd_cpu *c, uint32_t addr, uint32_t width) */
    VRD_H_WRITE_MEM_SLOW,    /* void(vrd_cpu *c, uint32_t addr, uint32_t width, uint32_t val) */
    VRD_H_SMC_WRITE,         /* uint32_t(vrd_cpu *c, uint32_t addr, uint32_t width, uint32_t next_pc) -> 1 if self-hit */
    VRD_H_F2I,               /* uint32_t(vrd_cpu *c, uint32_t bits, uint32_t scale) */
    VRD_H_SEEDSR,            /* uint32_t(vrd_cpu *c, uint32_t val, uint32_t shift_arg) */
    VRD_H_SORT,              /* void(vrd_cpu *c, uint32_t packed_regs, uint32_t s1v, uint32_t s2v, uint32_t s3v) */
    VRD_H_TRI_SHADOW,        /* void(vrd_cpu *c, uint32_t phys_reg, uint32_t val) */
    VRD_H_STORE_YUV,         /* void(vrd_cpu *c, uint32_t op, uint32_t addr, uint32_t val) */
    VRD_H_FIFO_POP,          /* uint32_t(vrd_cpu *c, uint32_t swap_bytes) -> sets exit_reason on empty */
    VRD_H_FIFO_PUSH,         /* uint32_t(vrd_cpu *c, uint32_t val) -> 0 ok, 1 stall */
    VRD_H_GRAPHICS_EXIT,     /* void(vrd_cpu *c, uint32_t pc, uint32_t ir) */
    VRD_H_SPR,               /* void(vrd_cpu *c, uint32_t index, uint32_t val) */
    VRD_H_GFX_CMD,           /* uint32_t(vrd_cpu *c, uint32_t pc, uint32_t raw_ir) -> 0 ok, !=0 fallback */
    VRD_H_FIFO_CHECK,        /* uint32_t(vrd_cpu *c, uint32_t packed_need) -> 0 ok, 1 stall */
    VRD_H_GFX_LINK,          /* uint32_t(vrd_cpu *c, uint32_t pc, uint32_t raw_ir, uint32_t link) */
    VRD_H_TIMED_BLOCK_ENTRY, /* uint32_t(vrd_cpu *c, uint32_t block_id) -> 1 if ready */
    VRD_H_TIMED_PREFETCH,    /* uint32_t(vrd_cpu *c, uint32_t addr, uint32_t pc, uint32_t phase) */
    VRD_HELPER_COUNT
} vrd_helper_id;

struct vrd_cpu;
struct vrd_jit;
struct vrd_ic_entry;

typedef uint32_t (*vrd_mmio_read_fn)(void *user, uint32_t addr, uint32_t width);
typedef void (*vrd_mmio_write_fn)(void *user, uint32_t addr, uint32_t width, uint32_t value);
typedef void (*vrd_spr_write_fn)(void *user, uint8_t index, uint32_t value);
typedef uint32_t (*vrd_pixel_status_fn)(void *user);
typedef uint32_t (*vrd_gfx_exec_fn)(void *user, struct vrd_cpu *cpu, uint32_t pc, uint32_t raw_ir);
typedef void (*vrd_fifo_refill_fn)(void *user, struct vrd_cpu *cpu, uint32_t min_words);
typedef void (*vrd_vram_timing_fn)(void *user, struct vrd_cpu *cpu, uint32_t address,
                                   unsigned bytes, bool instruction);
typedef bool (*vrd_warm_instruction_fn)(void *user, const struct vrd_cpu *cpu, uint32_t pc);
typedef bool (*vrd_timed_prefetch_fn)(void *user, uint32_t address, uint64_t cycle, uint32_t *wait);

/* Architectural state shared 1:1 with compiled x86-64 / ARM64 code.
 * Keep hot fields within the first 2 KiB for compact immediate displacements. */
typedef struct vrd_cpu {
    /* Offset 0: gpr[0..31] = constant registers, gpr[128..255] = 128 physical GPRs */
    uint32_t gpr[256];

    /* Offset 1024: hot architectural control & execution state */
    uint32_t pc;
    int32_t  cycles_left;
    uint32_t exit_reason;
    uint32_t exit_pc;
    uint32_t exit_ir;
    uint32_t exit_addr;

    uint32_t seg;
    uint32_t flag;
    uint32_t clip;
    uint32_t scale;
    uint32_t seed;
    uint32_t seed_index;
    uint32_t riscintr;
    uint32_t drawctl;
    uint32_t ic_key; /* precomputed (seg & 0x7777u) | ((drawctl & 0x400fu) << 16u) */
    uint32_t timer_base;
    uint32_t vram_mask;
    uint32_t vram_bytes;
    uint32_t vram_fast_limit;
    uint32_t last_timed_data_line;
    uint32_t timed_i_line_shift;
    uint32_t timed_d_line_shift;
    uint32_t icache_set_mask;
    uint32_t dcache_set_mask;
    uint32_t dcache_inline_ok;
    uint16_t line_off_tag;
    uint16_t line_off_ready;
    uint16_t line_off_valid;
    uint16_t line_stride;
    unsigned pending_load;
    uint32_t prefetched_pc;
    uint32_t timed_loop_ready;
    uint32_t current_block_id;
    uint32_t active_block_invalidated;
    bool allow_tri_z_clear;
    uint32_t last_exit_tag;       /* bit31=valid, bits[30:2]=block_id, bits[1:0]=exit_idx */

    /* 64-bit counters & memory pointers (8-byte aligned) */
    uint64_t cycles;
    uint64_t retired;
    uint64_t branches;
    uint64_t timer_epoch_cycle;
    uint64_t block_execs;
    uint64_t chain_hits;
    uint64_t smc_flushes;
    uint64_t smc_page_hits;
    uint64_t smc_self_hits;

    uint8_t        *vram;
    const uint8_t  *rom;
    const uint32_t *seed_rom;
    uint8_t        *smc_bitmap;   /* 1 byte per 256B page: # compiled blocks touching page */
    struct vrd_jit *jit;

    /* Helper trampoline addresses (native pointers on x64, stub addresses on Unicorn ARM64) */
    uint64_t helpers[VRD_HELPER_COUNT];

    /* Physical rings can hold the largest supported profile. */
    uint32_t in_fifo[VRD_FIFO_CAPACITY];
    uint32_t in_head, in_size, in_limit;
    uint32_t out_fifo[VRD_FIFO_CAPACITY];
    uint32_t out_head, out_size, out_limit;

    /* Triangle Engine private shadow of a0..a31, q0..q15 */
    uint32_t triangle_shadow[48];
    uint64_t triangle_shadow_valid;
    uint32_t triangle_shadow_iter_color;

    /* External device callbacks */
    void               *mmio_user;
    vrd_mmio_read_fn    mmio_read;
    vrd_mmio_write_fn   mmio_write;
    void               *spr_user;
    vrd_spr_write_fn    spr_write;
    void               *pixel_status_user;
    vrd_pixel_status_fn pixel_status;
    void               *gfx_user;
    vrd_gfx_exec_fn     gfx_exec;
    void               *fifo_refill_user;
    vrd_fifo_refill_fn  fifo_refill;
    void               *vram_timing_user;
    vrd_vram_timing_fn  vram_timing;
    vrd_warm_instruction_fn warm_instruction; /* zero-wait hit that survives a pure loop */
    vrd_timed_prefetch_fn timed_prefetch;
    uint64_t extra_loop_fetch_hits;
    uint64_t extra_d_hits;
    const uint8_t *icache_lines;
    const uint8_t *dcache_lines;
    struct vrd_ic_entry *ic_table;

    bool halted;
    bool faulted;
    bool wrap_local;
    bool strict_mode;
    bool prefetch_requires_interpreter;
    bool strict_memory_bounds;
    const rvux_profile *profile;
    uint32_t mmio_alias_base;
    uint32_t last_prefetch_address;
    uint64_t prefetch_requests;
    uint32_t timer_fetch_tail[VRD_MAX_BLOCK_INSNS]; /* fetch wait after each issue slot */
    const uint8_t *creative_flash;
} vrd_cpu;

static inline uint32_t vrd_output_limit(const vrd_cpu *c, bool flag_read) {
    const unsigned limit = c->profile ? (flag_read ? c->profile->risc.output_flag_limit :
                                                     c->profile->risc.output_decode_limit) : 6u;
    return (c->flag & (1u << 30u)) || !limit || limit > c->out_limit ? c->out_limit : limit;
}

void     vrd_cpu_init(vrd_cpu *c, uint8_t *vram, uint32_t vram_bytes, const uint8_t *rom);
void     vrd_cpu_reset(vrd_cpu *c, uint32_t start_pc);
void     vrd_cpu_bind_seed_rom(vrd_cpu *c, const uint32_t *seed_rom);
bool     vrd_cpu_fifo_push_in(vrd_cpu *c, uint32_t word);
bool     vrd_cpu_fifo_pop_out(vrd_cpu *c, uint32_t *word);
static inline uint32_t vrd_cpu_phys_reg(const vrd_cpu *c, uint8_t reg) {
    if (reg >= 64u && reg <= 127u) {
        unsigned segment = (reg >> 4u) & 3u;
        unsigned offset  = (c->seg >> (segment * 4u)) & 7u;
        return 128u + (offset << 4u) + (reg & 15u);
    }
    return reg;
}

/* Helper implementations invoked by JIT or ARM64 Unicorn trampoline */
uint32_t vrd_helper_read_special(vrd_cpu *c, uint32_t reg);
uint32_t vrd_helper_write_special(vrd_cpu *c, uint32_t reg, uint32_t val);
uint32_t vrd_helper_read_mem_slow(vrd_cpu *c, uint32_t addr, uint32_t width);
void     vrd_helper_write_mem_slow(vrd_cpu *c, uint32_t addr, uint32_t width, uint32_t val);
void     vrd_helper_smc_write(vrd_cpu *c, uint32_t offset, uint32_t width);
uint32_t vrd_helper_f2i(vrd_cpu *c, uint32_t bits, uint32_t scale);
uint32_t vrd_helper_seedsr(vrd_cpu *c, uint32_t val, uint32_t shift_arg);
void     vrd_helper_sort(vrd_cpu *c, uint32_t packed_regs, uint32_t s1v, uint32_t s2v, uint32_t s3v);
void     vrd_helper_tri_shadow(vrd_cpu *c, uint32_t phys_reg, uint32_t val);
void     vrd_helper_store_yuv(vrd_cpu *c, uint32_t op, uint32_t addr, uint32_t val);
uint32_t vrd_helper_fifo_pop(vrd_cpu *c, uint32_t swap_bytes);
uint32_t vrd_helper_fifo_push(vrd_cpu *c, uint32_t val);
uint32_t vrd_helper_fifo_check(vrd_cpu *c, uint32_t packed_need);
void     vrd_helper_graphics_exit(vrd_cpu *c, uint32_t pc, uint32_t ir);
void     vrd_helper_spr(vrd_cpu *c, uint32_t index, uint32_t val);
uint32_t vrd_helper_gfx_cmd(vrd_cpu *c, uint32_t pc, uint32_t raw_ir);
uint32_t vrd_helper_gfx_link(vrd_cpu *c, uint32_t pc, uint32_t raw_ir, uint32_t link);
uint32_t vrd_helper_timed_prefetch(vrd_cpu *c, uint32_t address, uint32_t pc, uint32_t phase);

static inline uint32_t vrd_compute_ic_key(uint32_t seg, uint32_t drawctl) {
    return (seg & 0x7777u) | ((drawctl & 0x400fu) << 16u);
}

#endif
