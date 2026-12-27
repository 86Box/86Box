#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include <86box/timer.h>

#include "x86.h"
#include "x86_flags.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x87_sf.h"
#include "x87.h"

#include "386_common.h"

#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_allocator.h"
#include "codegen_backend.h"
#include "codegen_ir.h"
#include "codegen_link.h"
#include "codegen_public.h"
#include "codegen_reg.h"

extern int codegen_record_faulted; /* 386_common.c */

uint8_t *block_write_data = NULL;

int      codegen_flat_ds;
int      codegen_flat_ss;
/*0: not wide, 1: wide, 2: wide0 as well (CPU_STATUS_NOTWIDE0DS)*/
int      codegen_wide_ds;
int      codegen_wide_ss;
int      codegen_v86_64k;
int      mmx_ebx_ecx_loaded;
int      codegen_flags_changed = 0;
int      codegen_fpu_entered   = 0;
int      codegen_fpu_es_check  = 0;
int      codegen_mmx_entered   = 0;
int      codegen_in_place_end   = 0;
uint8_t  codegen_fpu_tag_valid  = 0;
uint8_t  codegen_fpu_tag_empty  = 0;
uint8_t  codegen_fpu_tag_no_i64 = 0;
int      codegen_fpu_loaded_iq[8];
x86seg  *op_ea_seg;
int      op_ssegs;
uint32_t op_old_pc;

uint32_t recomp_page = -1;

int        block_current = 0;
static int block_num;
int        block_pos;

uint32_t codegen_endpc;

int        codegen_block_cycles;

#ifdef DEBUG_EXTRA
uint32_t instr_counts[256 * 256];
#endif

static uint32_t block_free_list;
static void     delete_block(codeblock_t *block);
static void     delete_dirty_block(codeblock_t *block);

/*Temporary list of code blocks that have recently been evicted. This allows for
  some historical state to be kept when a block is the target of self-modifying
  code.

  The size of this list is limited to DIRTY_LIST_MAX_SIZE blocks. When this is
  exceeded the oldest entry will be moved to the free list.*/
static uint32_t block_dirty_list_head;
static uint32_t block_dirty_list_tail;
static int      dirty_list_size = 0;
#define DIRTY_LIST_MAX_SIZE 64

/*Each page's blocks also sit on one of 65 lists per page list
  (codeblock_t::chunk_key): 0-63 for a block whose dirty test reads only the
  dirty bits of that 64-byte chunk (and of the next one, for a checked
  block's first list), 64 for every other block. A page gets an entry with
  its first listed block and frees it when both lists are empty. Entry 0
  is none. mask_base is the byte dirty array the lists are keyed to.*/
#define CHUNK_LIST_OTHER 64
typedef struct block_chunk_lists_t {
    uint32_t head[2][CHUNK_LIST_OTHER + 1];
    union {
        const uint64_t *mask_base;
        uint32_t        next_free;
    };
} block_chunk_lists_t;
static uint32_t            *block_chunk_page;   /*Per page number: its entry, or 0*/
static uint32_t             block_chunk_page_nr;
static block_chunk_lists_t *block_chunk_lists;
static uint32_t             block_chunk_lists_nr, block_chunk_lists_max;
static uint32_t             block_chunk_lists_free;
static uint64_t             block_list_stamp;

/*Earlier compiled versions of byte-mask blocks that read their immediates from
  memory (CODEBLOCK_NO_IMMEDIATES). Code that flips one of its opcodes back and
  forth, such as a clc/stc used as a switch, dirties its block on every flip,
  and no compile mode covers a changed opcode. When such a block is
  invalidated its compiled code is kept with the code bytes it was compiled
  from; when the block is next run, a kept version whose bytes match guest
  memory again is put back instead of compiling the same bytes again. It is
  put back only on the terms any cached block is run on: the same code bytes,
  status and FPU top-of-stack, and the same page for its second chunk. The
  bytes are read where instructions are fetched from (_mem_exec), and that
  mapping must be the one the version was compiled under: a version reads its
  immediates through pointers into it, and ROM and shadow RAM at one address
  can differ.*/
#define BLOCK_VERSION_NR        8192
#define BLOCK_VERSION_PER_BLOCK 16
#define BLOCK_VERSION_CHAIN_MAX 4

enum {
    BLOCK_VERSION_FREE = 0,
    BLOCK_VERSION_CURRENT,
    BLOCK_VERSION_KEPT,
    BLOCK_VERSION_CHAINED
};

#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
#    define BLOCK_VERSION_MAX_EDGES 4
typedef struct block_version_edge_t {
    uint8_t *patch_jmp;
    uint8_t *patch_jmp_slow;
    uint8_t *flush_stub;
    uint8_t *patch_imm;
    uint8_t *resolve_stub;
    uint8_t *fallback_stub;
    uint32_t target_pc;
    uint16_t expected_npxc;
    uint8_t  slot_idx;
    uint8_t  flags;
} block_version_edge_t;
#endif

typedef struct block_version_t {
    struct mem_block_t *head_mem_block;
    const uint8_t      *exec, *exec_2; /*_mem_exec[] of each chunk's page when compiled*/
    uint64_t            page_mask, page_mask2;
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    /*The entry check of a version compiled for a checked block: per word of
      code compared, its bytes and the mask of the ones compiled from*/
    uint64_t            chk[2 * 16];
#    if defined(__amd64__) || defined(_M_X64)
    int32_t            *chk_miss_jmp[16];
    uint8_t            *chk_chain_entry;
    uint16_t            chain_next;
#    endif
#endif
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    block_version_edge_t direct_edges[BLOCK_VERSION_MAX_EDGES];
    uint8_t              direct_edge_nr;
#    ifdef CODEGEN_PROFILE
    uint8_t             *direct_entry;
#    endif
#endif
    uint32_t            phys_2;
    uint32_t            owner; /*Number of the code block*/
    uint16_t            cs_sel; /*CS selector: x87 code stores it as the FPU CS*/
    uint16_t            status;
    uint16_t            flags; /*CODEBLOCK_HAS_FPU and CODEBLOCK_STATIC_TOP of this version*/
    uint16_t            next;  /*Next older kept version of the owner, or the next free one*/
    uint8_t             TOP;
    uint8_t             state;
    uint8_t             checked; /*Compiled for a checked block, with the entry check*/
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    uint8_t             chk_nr;       /*Words the entry check compares*/
    uint8_t             chk_word[16]; /*Their offsets in code, in words*/
#endif
    uint8_t             code[128]; /*The first 64-byte chunk, then the second*/
} block_version_t;

/*Index 0 is not used: 0 means none*/
static block_version_t block_versions[BLOCK_VERSION_NR + 1];
static uint16_t        block_version_free_list;
static uint16_t        block_version_hand = 1;
/*Version of the code a block holds now, and its newest kept version*/
static uint16_t block_version_cur[BLOCK_SIZE];
static uint16_t block_version_kept[BLOCK_SIZE];
/*The block's two chunks as fetched when its compile started. A version is
  recorded only if they are unchanged at the end: the compile pass runs the
  block, and not every change to code bytes or to the second chunk's mapping
  marks them dirty (page table accessed bits, writes through a direct write
  lookup, a CR3 load). Each instruction is also checked as it is compiled
  (codegen_block_version_check_ins()), since a change can be undone again
  before the end.*/
static int            block_version_start_ok;
static const uint8_t *block_version_start_exec, *block_version_start_exec_2;
static uint32_t       block_version_start_phys_2;
static uint16_t       block_version_start_cs;
static uint8_t        block_version_start_code[128];

codegen_entry_check_t codegen_entry_check;
/*The dirty mask a checked block is given: writes never set it*/
static uint64_t block_untracked_mask;
/*A block's chk_dirty, as its dirty pointer says: untracked, the two words its
  entry check and the link routine test, as writes set them*/
static void
block_chk_dirty_sync(codeblock_t *block)
{
#if defined(__amd64__) || defined(_M_X64)
    /*x86-64 checked blocks verify live _mem_exec bytes directly (and chain
      up to BLOCK_VERSION_CHAIN_MAX versions in-JIT), so dirty-word checks
      are not required.*/
    block->chk_dirty = NULL;
#else
    block->chk_dirty = (block->dirty_mask == &block_untracked_mask) ?
        &pages[block->phys >> 12].byte_dirty_mask[(block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK] : NULL;
#endif
}

/*A page's code or dirty masks are about to change: its fast store chunks no
  longer hold. Its byte masks may be another page's (an alias), whose own fast
  chunks read the same byte masks, so that page's go too.*/
static void
page_store_fast_clear(page_t *page)
{
    page->store_fast_mask = 0;
    page->store_full_mask = 0;
    if (!page->byte_masks_own && page->byte_dirty_mask && (page->byte_dirty_mask >= byte_dirty_mask)) {
        const uintptr_t owner = (uintptr_t) (page->byte_dirty_mask - byte_dirty_mask) / 64;

        if ((owner < pages_sz) && (pages[owner].byte_dirty_mask == page->byte_dirty_mask)) {
            pages[owner].store_fast_mask = 0;
            pages[owner].store_full_mask = 0;
        }
    }
}
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
/*The version a checked block's compile records, once its code is generated*/
static uint16_t block_version_checked_nr;
/*The cooldown a checked block's strike sets when it is compiled again where
  it is, applied as that compile starts (codegen_block_check())*/
static codeblock_t *block_checked_cooldown_block;
static uint64_t     block_checked_cooldown;
/*The checked block the loop is entering (codegen_block_check())*/
static codeblock_t *block_checked_entering;
static void         block_checked_invalidate(codeblock_t *block);

/*Whether a checked block's bytes were written since its page was last
  flushed: the dirty bits writes set, which its dirty pointers do not show*/
static int
block_checked_written(const codeblock_t *block)
{
    const uint64_t *dirty = &pages[block->phys >> 12].byte_dirty_mask[(block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK];

    return (dirty[0] & block->page_mask) || (dirty[1] & block->page_mask2);
}

/*A checked block with code, whichever kind of version it runs: written, it
  is invalidated without the dirty list (block_checked_invalidate())*/
static int
block_checked_has_code(const codeblock_t *block)
{
    return ((block->flags & (CODEBLOCK_CHECKED | CODEBLOCK_WAS_RECOMPILED)) == (CODEBLOCK_CHECKED | CODEBLOCK_WAS_RECOMPILED)) && block->head_mem_block;
}

#endif

static void
block_version_owner_sync(uint32_t block_nr)
{
    codegen_allocator_owner(block_nr, codeblock[block_nr].head_mem_block || block_version_kept[block_nr]);
}

static void
block_versions_init(void)
{
    memset(block_versions, 0, sizeof(block_versions));
    memset(block_version_cur, 0, sizeof(block_version_cur));
    memset(block_version_kept, 0, sizeof(block_version_kept));
    for (int c = 1; c <= BLOCK_VERSION_NR; c++)
        block_versions[c].next = (c < BLOCK_VERSION_NR) ? (c + 1) : 0;
    block_version_free_list = 1;
    block_version_hand      = 1;
}

static void
block_version_free(uint16_t nr)
{
    block_version_t *v = &block_versions[nr];

    if (((v->state == BLOCK_VERSION_KEPT) || (v->state == BLOCK_VERSION_CHAINED)) && v->head_mem_block)
        codegen_allocator_free_version(v->head_mem_block);
    v->head_mem_block       = NULL;
    v->state                = BLOCK_VERSION_FREE;
#if defined(CODEGEN_BACKEND_HAS_ENTRY_CHECK) && (defined(__amd64__) || defined(_M_X64))
    v->chain_next           = 0;
#endif
    v->next                 = block_version_free_list;
    block_version_free_list = nr;
}

/*Unlink a kept version from its owner's list and free it*/
static void
block_version_drop_kept(uint16_t nr)
{
    uint16_t *link = &block_version_kept[block_versions[nr].owner];

    while (*link && (*link != nr))
        link = &block_versions[*link].next;
    if (*link)
        *link = block_versions[nr].next;
    block_version_free(nr);
    block_version_owner_sync(block_versions[nr].owner);
}

static uint16_t
block_version_alloc(void)
{
    uint16_t nr;

    if (!block_version_free_list) {
        /*Every record in use: free the next kept version round the pool*/
        for (int c = 0; c < BLOCK_VERSION_NR; c++) {
            nr                 = block_version_hand;
            block_version_hand = (block_version_hand % BLOCK_VERSION_NR) + 1;
            if (block_versions[nr].state == BLOCK_VERSION_KEPT) {
                block_version_drop_kept(nr);
                break;
            }
        }
        if (!block_version_free_list)
            return 0;
    }
    nr                      = block_version_free_list;
    block_version_free_list = block_versions[nr].next;
    block_versions[nr].next = 0;
    return nr;
}

#if defined(CODEGEN_BACKEND_HAS_ENTRY_CHECK) && (defined(__amd64__) || defined(_M_X64))
static void block_version_unchain(uint32_t block_nr);
#endif

/*The block is being freed: its current version's memory goes with the block,
  its kept versions' memory goes here.*/
static void
block_versions_free_all(uint32_t block_nr)
{
#if defined(CODEGEN_BACKEND_HAS_ENTRY_CHECK) && (defined(__amd64__) || defined(_M_X64))
    block_version_unchain(block_nr);
#endif
    if (block_version_cur[block_nr]) {
        block_version_free(block_version_cur[block_nr]);
        block_version_cur[block_nr] = 0;
    }
    while (block_version_kept[block_nr]) {
        uint16_t nr                  = block_version_kept[block_nr];
        block_version_kept[block_nr] = block_versions[nr].next;
        block_version_free(nr);
    }
    block_version_owner_sync(block_nr);
}

/*Copy the 64-byte chunk at phys, as fetched, into code and return the
  mapping it came from; NULL if code there is not fetched from host memory.*/
static const uint8_t *
block_version_read_chunk(uint32_t phys, uint8_t *code)
{
    const uint8_t *exec = _mem_exec[phys >> MEM_GRANULARITY_BITS];

    if (exec)
        memcpy(code, &exec[(phys & MEM_GRANULARITY_MASK) & ~0x3f], 64);
    return exec;
}

static inline uint64_t
expand_byte_mask8(uint8_t m)
{
    uint64_t out = 0;

    if (m & 0x01u) out |= 0x00000000000000ffULL;
    if (m & 0x02u) out |= 0x000000000000ff00ULL;
    if (m & 0x04u) out |= 0x0000000000ff0000ULL;
    if (m & 0x08u) out |= 0x00000000ff000000ULL;
    if (m & 0x10u) out |= 0x000000ff00000000ULL;
    if (m & 0x20u) out |= 0x0000ff0000000000ULL;
    if (m & 0x40u) out |= 0x00ff000000000000ULL;
    if (m & 0x80u) out |= 0xff00000000000000ULL;
    return out;
}

static int
block_version_chunk_matches(uint32_t phys, const uint8_t *exec, uint64_t mask, const uint8_t *code)
{
    const uint8_t *fetch = _mem_exec[phys >> MEM_GRANULARITY_BITS];

    if (!fetch || (fetch != exec))
        return 0;
    fetch = &fetch[(phys & MEM_GRANULARITY_MASK) & ~0x3f];
    for (int w = 0; w < 8; w++) {
        const uint8_t mb = (uint8_t) ((mask >> (w * 8)) & 0xffu);
        if (!mb)
            continue;
        uint64_t fw, cw;
        memcpy(&fw, &fetch[w * 8], sizeof(fw));
        memcpy(&cw, &code[w * 8], sizeof(cw));
        if ((fw ^ cw) & expand_byte_mask8(mb))
            return 0;
    }
    return 1;
}

#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
/*The words of the version's two chunks that hold bytes it was compiled from,
  as the entry check compares them*/
static void
block_version_chk_fill(block_version_t *v)
{
    v->chk_nr = 0;
    for (int w = 0; w < 16; w++) {
        const uint64_t bits = ((w < 8) ? (v->page_mask >> (w * 8)) : (v->page_mask2 >> ((w - 8) * 8))) & 0xff;
        uint64_t       mask = 0;
        uint64_t       code;

        if (!bits)
            continue;
        for (int b = 0; b < 8; b++) {
            if (bits & (1 << b))
                mask |= (uint64_t) 0xff << (b * 8);
        }
        memcpy(&code, &v->code[w * 8], sizeof(code));
        v->chk_word[v->chk_nr]     = w;
        v->chk[v->chk_nr * 2]      = code & mask;
        v->chk[v->chk_nr * 2 + 1]  = mask;
        v->chk_nr++;
    }
}
#endif

#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
const int codegen_has_block_link = 1;

/*cpu_dyn_block_link as of the last codegen_init()/codegen_reset(). Both free
  every block, so no block runs under a mode other than the one it was
  compiled for: a block compiled without links returns garbage.*/
int codegen_block_link = 1;

#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
int      codegen_block_direct_ok  = 0;
uint16_t codegen_block_entry_npxc = 0;
int      codegen_ir_end_is_direct = 0;
codegen_direct_ibtb_state_t codegen_direct_ibtb __attribute__((aligned(64)));
uint8_t                     codegen_direct_ibtb_active = 0;

_Static_assert(sizeof(codegen_direct_ibtb_entry_t) == 16, "IBTB entry must be 16 bytes");
_Static_assert(offsetof(codegen_direct_ibtb_state_t, entries) == 64, "IBTB entries must be 64-byte aligned at offset 64");
_Static_assert(offsetof(codegen_direct_ibtb_state_t, gen) == offsetof(codegen_direct_ibtb_state_t, entries) - 8, "IBTB gen at entries-8");

static uint32_t ibtb_ctx_cs      = 0xffffffffu;
static uint16_t ibtb_ctx_status  = 0xffffu;
static uint32_t ibtb_ctx_cr0     = 0xffffffffu;
static uint32_t ibtb_ctx_rammask = 0;

void
codegen_direct_ibtb_invalidate(void)
{
    uint32_t next_epoch = codegen_direct_ibtb.gen + 1u;

    if (!next_epoch) {
        memset(codegen_direct_ibtb.entries, 0, sizeof(codegen_direct_ibtb.entries));
        next_epoch = 1u;
    }
    codegen_direct_ibtb.gen    = next_epoch;
    codegen_direct_ibtb_active = 0;
}

void
codegen_direct_ibtb_sync_ctx(void)
{
    const uint16_t st_no_fpu = (uint16_t) (cpu_cur_status & ~(CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ));
    const uint32_t cr0_bits  = cr0 & 0xc0000000u;

    if (UNLIKELY(!codegen_direct_ibtb.gen || (ibtb_ctx_cs != cs) || (ibtb_ctx_status != st_no_fpu) ||
                 (ibtb_ctx_cr0 != cr0_bits) || (ibtb_ctx_rammask != rammask))) {
        codegen_direct_ibtb_invalidate();
        ibtb_ctx_cs      = cs;
        ibtb_ctx_status  = st_no_fpu;
        ibtb_ctx_cr0     = cr0_bits;
        ibtb_ctx_rammask = rammask;
    }
}

void
codegen_direct_ibtb_populate(codeblock_t *target)
{
    if (!codegen_block_link || !target || !target->valid)
        return;
    if ((target->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST | CODEBLOCK_HAS_FPU)) != CODEBLOCK_WAS_RECOMPILED)
        return;

    const uint32_t page_nr = target->phys >> 12;
    if (!page_nr)
        return;
    page_t *page = &pages[page_nr];

    if ((target->_cs != cs) || (target->pc != (cs + cpu_state.pc)) || !page->byte_masks_own)
        return;
    if (((target->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) ||
        ((target->status & cpu_cur_status & CPU_STATUS_MASK) != (cpu_cur_status & CPU_STATUS_MASK)))
        return;

    const int is_checked = (target->dirty_mask == &block_untracked_mask);
    if (is_checked) {
        if ((target->pc & 0xfff) >= 0xfc0)
            return;
        if (target->chk_dirty &&
            ((target->chk_dirty[0] & target->page_mask) ||
             (target->page_mask2 && (target->chk_dirty[1] & target->page_mask2))))
            return;
    } else {
        if ((target->page_mask2 != 0) || page_in_evict_list(page) || (*target->dirty_mask & target->page_mask))
            return;
    }

    codegen_direct_ibtb_sync_ctx();

    const uint32_t               pc  = cpu_state.pc;
    const uint32_t               idx = (pc ^ (pc >> 6)) & CODEGEN_DIRECT_IBTB_MASK;
    codegen_direct_ibtb_entry_t *e   = &codegen_direct_ibtb.entries[idx];
#        ifdef CODEGEN_PROFILE
    void *target_entry = target->direct_entry;
#        else
    void *target_entry = &target->data[BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET];
#        endif
    e->expected_pc             = pc;
    e->direct_gen              = codegen_direct_ibtb.gen;
    e->entry                   = target_entry;
    codegen_direct_ibtb_active = 1;
}

static codegen_direct_edge_t codegen_direct_edges[CODEGEN_DIRECT_EDGES_MAX];
static uint32_t              direct_edge_free_head = 0;
static uint32_t              direct_xpage_head     = 0;
static int                   direct_edges_inited   = 0;

static void
codegen_direct_ibtb_evict_block(const codeblock_t *block)
{
    if (!codegen_direct_ibtb_active || !block)
        return;
    const uint32_t               pc  = block->pc - block->_cs;
    const uint32_t               idx = (pc ^ (pc >> 6)) & CODEGEN_DIRECT_IBTB_MASK;
    codegen_direct_ibtb_entry_t *e   = &codegen_direct_ibtb.entries[idx];

    if (e->expected_pc == pc)
        e->direct_gen = 0;
}

static inline void
direct_patch_rel32(uint8_t *patch_jmp, const void *dest)
{
    intptr_t disp = (intptr_t) dest - ((intptr_t) patch_jmp + 4);
    int32_t  d32  = (int32_t) disp;

#        ifndef RELEASE_BUILD
    if (disp != (intptr_t) d32)
        fatal("direct_patch_rel32: target %p out of rel32 range from %p\n", dest, (void *) patch_jmp);
#        endif
    memcpy(patch_jmp, &d32, sizeof(d32));
}

static inline void
direct_patch_jmp_or_nop(uint8_t *patch_jmp, const void *dest)
{
    if (dest) {
        patch_jmp[-1] = 0xe9;
        direct_patch_rel32(patch_jmp, dest);
    } else {
        static const uint8_t nop5[5] = { 0x0f, 0x1f, 0x44, 0x00, 0x00 };
        memcpy(patch_jmp - 1, nop5, 5);
    }
}

static inline void
direct_patch_imm32(uint8_t *patch_imm, uint32_t val)
{
    memcpy(patch_imm, &val, sizeof(val));
}

static void
direct_xpage_add(uint32_t edge_id)
{
    codegen_direct_edge_t *e = &codegen_direct_edges[edge_id];

    e->xpage_prev = 0;
    e->xpage_next = direct_xpage_head;
    if (direct_xpage_head)
        codegen_direct_edges[direct_xpage_head].xpage_prev = edge_id;
    direct_xpage_head = edge_id;
    e->flags |= DIRECT_EDGE_CROSS_PAGE;
}

static void
direct_xpage_remove(uint32_t edge_id)
{
    codegen_direct_edge_t *e = &codegen_direct_edges[edge_id];

    if (!(e->flags & DIRECT_EDGE_CROSS_PAGE))
        return;
    if (e->xpage_prev)
        codegen_direct_edges[e->xpage_prev].xpage_next = e->xpage_next;
    else
        direct_xpage_head = e->xpage_next;
    if (e->xpage_next)
        codegen_direct_edges[e->xpage_next].xpage_prev = e->xpage_prev;
    e->xpage_prev = 0;
    e->xpage_next = 0;
    e->flags &= ~DIRECT_EDGE_CROSS_PAGE;
}

static void
direct_dst_add(uint32_t edge_id, codeblock_t *target)
{
    codegen_direct_edge_t *e = &codegen_direct_edges[edge_id];

    e->dst_block = get_block_nr(target);
    e->dst_prev  = 0;
    e->dst_next  = target->direct_in_head;
    if (target->direct_in_head)
        codegen_direct_edges[target->direct_in_head].dst_prev = edge_id;
    target->direct_in_head = edge_id;
}

static void
direct_dst_remove(uint32_t edge_id)
{
    codegen_direct_edge_t *e = &codegen_direct_edges[edge_id];

    if (!e->dst_block)
        return;
    codeblock_t *target = &codeblock[e->dst_block];
    if (e->dst_prev)
        codegen_direct_edges[e->dst_prev].dst_next = e->dst_next;
    else
        target->direct_in_head = e->dst_next;
    if (e->dst_next)
        codegen_direct_edges[e->dst_next].dst_prev = e->dst_prev;
    e->dst_block = 0;
    e->dst_prev  = 0;
    e->dst_next  = 0;
}

static void
direct_edge_unpatch(uint32_t edge_id, int to_fallback)
{
    codegen_direct_edge_t *e = &codegen_direct_edges[edge_id];

    direct_xpage_remove(edge_id);
    direct_dst_remove(edge_id);
    uint8_t *slow_dest = (to_fallback && e->fallback_stub) ? e->fallback_stub : e->resolve_stub;
    if (e->patch_imm) {
        direct_patch_imm32(e->patch_imm, 0xffffffffu);
        if (e->flags & DIRECT_EDGE_CHECK_NPXC)
            direct_patch_rel32(e->patch_imm + 6, e->flush_stub ? e->flush_stub : slow_dest);
    }
    if (e->flush_stub) {
        if (e->patch_jmp)
            direct_patch_jmp_or_nop(e->patch_jmp, NULL);
        if (e->patch_jmp_slow)
            direct_patch_rel32(e->patch_jmp_slow, slow_dest);
    } else if (e->patch_jmp) {
        direct_patch_rel32(e->patch_jmp, slow_dest);
    }
    e->flags &= ~(DIRECT_EDGE_PATCHED | DIRECT_EDGE_FALLBACK);
    if (to_fallback)
        e->flags |= DIRECT_EDGE_FALLBACK;
}

void
codegen_direct_reset(void)
{
    for (uint32_t c = 1; c < CODEGEN_DIRECT_EDGES_MAX; c++) {
        codegen_direct_edges[c].src_next = (c + 1 < CODEGEN_DIRECT_EDGES_MAX) ? (c + 1) : 0;
        codegen_direct_edges[c].dst_block = 0;
        codegen_direct_edges[c].flags     = 0;
    }
    direct_edge_free_head = 1;
    direct_xpage_head     = 0;
    direct_edges_inited   = 1;
    memset(&codegen_direct_ibtb, 0, sizeof(codegen_direct_ibtb));
    codegen_direct_ibtb.gen    = 1u;
    codegen_direct_ibtb_active = 0;
    ibtb_ctx_cs                = 0xffffffffu;
}

uint32_t
codegen_direct_edge_register(codeblock_t *src, uint8_t *patch_jmp, uint8_t *patch_jmp_slow,
                             uint8_t *flush_stub, uint8_t *patch_imm,
                             uint8_t *resolve_stub, uint8_t *fallback_stub,
                             uint32_t target_pc, uint16_t expected_npxc,
                             uint8_t slot_idx, uint8_t flags)
{
    if (!direct_edges_inited)
        codegen_direct_reset();
    if (!direct_edge_free_head)
        return 0;

    uint32_t               id = direct_edge_free_head;
    codegen_direct_edge_t *e  = &codegen_direct_edges[id];
    direct_edge_free_head     = e->src_next;

    e->patch_jmp      = patch_jmp;
    e->patch_jmp_slow = patch_jmp_slow;
    e->flush_stub     = flush_stub;
    e->patch_imm      = patch_imm;
    e->resolve_stub   = resolve_stub;
    e->fallback_stub  = fallback_stub;
    e->src_block     = get_block_nr(src);
    e->dst_block     = 0;
    e->target_pc     = target_pc;
    e->expected_npxc = expected_npxc;
    e->slot_idx      = slot_idx;
    e->flags         = flags;
    e->dst_prev      = 0;
    e->dst_next      = 0;
    e->xpage_prev    = 0;
    e->xpage_next    = 0;
    e->src_next      = src->direct_out_head;
    src->direct_out_head = id;
    return id;
}

void
codegen_direct_unlink_target(codeblock_t *target)
{
    while (target->direct_in_head)
        direct_edge_unpatch(target->direct_in_head, 0);
    codegen_direct_ibtb_evict_block(target);
}

void
codegen_direct_free_source(codeblock_t *src)
{
    const int is_versionable = (src->flags & CODEBLOCK_NO_IMMEDIATES) != 0;

    while (src->direct_out_head) {
        uint32_t               id   = src->direct_out_head;
        codegen_direct_edge_t *e    = &codegen_direct_edges[id];
        uint32_t               next = e->src_next;

        /* Unpatch before freeing; for versionable blocks (whose head_mem_block
           may be kept in block_versions[] and later restored), point JMP to the
           cold_link_fallback stub so a restored version never bounces to C. */
        direct_edge_unpatch(id, is_versionable);
        e->patch_jmp      = NULL;
        e->patch_jmp_slow = NULL;
        e->flush_stub     = NULL;
        e->patch_imm      = NULL;
        e->resolve_stub  = NULL;
        e->fallback_stub = NULL;
        e->src_block     = 0;
        e->flags         = 0;
        e->src_next      = direct_edge_free_head;
        direct_edge_free_head = id;
        src->direct_out_head  = next;
    }
}

void
codegen_direct_unlink_cross_page(void)
{
    while (direct_xpage_head)
        direct_edge_unpatch(direct_xpage_head, 0);
    codegen_direct_ibtb_invalidate();
}

static void
direct_unlink_page_blocks(page_t *page)
{
    for (uint32_t b = page->block; b; b = codeblock[b].next) {
        if (codeblock[b].direct_in_head)
            codegen_direct_unlink_target(&codeblock[b]);
    }
}

void
codegen_direct_unlink_page(page_t *page)
{
    cpu_direct_break();
    codegen_direct_ibtb_invalidate();
    if (!direct_edges_inited || !page)
        return;
    direct_unlink_page_blocks(page);
    if (!page->byte_masks_own && page->byte_dirty_mask && (page->byte_dirty_mask >= byte_dirty_mask)) {
        const uintptr_t owner = (uintptr_t) (page->byte_dirty_mask - byte_dirty_mask) / 64;
        if ((owner < pages_sz) && (pages[owner].byte_dirty_mask == page->byte_dirty_mask))
            direct_unlink_page_blocks(&pages[owner]);
    }
}

void
codegen_direct_unlink_all(void)
{
    cpu_direct_break();
    codegen_direct_ibtb_invalidate();
    if (!direct_edges_inited)
        return;
    for (uint32_t b = 1; b < BLOCK_SIZE; b++) {
        if (codeblock[b].direct_in_head)
            codegen_direct_unlink_target(&codeblock[b]);
    }
}

static void
direct_unpatch_mru_slot(codeblock_t *src, uint8_t slot_idx)
{
    for (uint32_t id = src->direct_out_head; id; id = codegen_direct_edges[id].src_next) {
        codegen_direct_edge_t *e = &codegen_direct_edges[id];
        if ((e->flags & DIRECT_EDGE_INDIRECT_MRU) && (e->slot_idx == slot_idx)) {
            if (e->flags & DIRECT_EDGE_PATCHED)
                direct_edge_unpatch(id, 0);
        }
    }
}

static void
direct_version_save_edges(codeblock_t *src, block_version_t *v)
{
#        ifdef CODEGEN_PROFILE
    v->direct_entry   = src->direct_entry;
#        endif
    v->direct_edge_nr = 0;
    for (uint32_t id = src->direct_out_head; id && (v->direct_edge_nr < BLOCK_VERSION_MAX_EDGES); id = codegen_direct_edges[id].src_next) {
        const codegen_direct_edge_t *e = &codegen_direct_edges[id];
        if (e->flags & DIRECT_EDGE_SIBLING)
            continue;
        block_version_edge_t        *d = &v->direct_edges[v->direct_edge_nr++];
        d->patch_jmp      = e->patch_jmp;
        d->patch_jmp_slow = e->patch_jmp_slow;
        d->flush_stub     = e->flush_stub;
        d->patch_imm      = e->patch_imm;
        d->resolve_stub  = e->resolve_stub;
        d->fallback_stub = e->fallback_stub;
        d->target_pc     = e->target_pc;
        d->expected_npxc = e->expected_npxc;
        d->slot_idx      = e->slot_idx;
        d->flags         = e->flags & (DIRECT_EDGE_INDIRECT_MRU | DIRECT_EDGE_CHECK_NPXC);
    }
}

static void
direct_version_restore_edges(codeblock_t *src, const block_version_t *v, int is_sibling)
{
#        ifdef CODEGEN_PROFILE
    if (!is_sibling)
        src->direct_entry = v->direct_entry;
#        else
    (void) is_sibling;
#        endif
    for (uint8_t i = 0; i < v->direct_edge_nr; i++) {
        const block_version_edge_t *d = &v->direct_edges[i];
        if (d->patch_imm) {
            direct_patch_imm32(d->patch_imm, 0xffffffffu);
            if (d->flags & DIRECT_EDGE_CHECK_NPXC)
                direct_patch_rel32(d->patch_imm + 6, d->flush_stub ? d->flush_stub : d->resolve_stub);
        }
        if (d->flush_stub) {
            if (d->patch_jmp)
                direct_patch_jmp_or_nop(d->patch_jmp, NULL);
            if (d->patch_jmp_slow)
                direct_patch_rel32(d->patch_jmp_slow, d->resolve_stub);
        } else if (d->patch_jmp)
            direct_patch_rel32(d->patch_jmp, d->resolve_stub);
        if (!codegen_direct_edge_register(src, d->patch_jmp, d->patch_jmp_slow,
                                          d->flush_stub, d->patch_imm,
                                          d->resolve_stub, d->fallback_stub,
                                          d->target_pc, d->expected_npxc,
                                          d->slot_idx, d->flags | (is_sibling ? DIRECT_EDGE_SIBLING : 0))) {
            if (d->flush_stub) {
                if (d->patch_jmp)
                    direct_patch_jmp_or_nop(d->patch_jmp, NULL);
                if (d->patch_jmp_slow && d->fallback_stub)
                    direct_patch_rel32(d->patch_jmp_slow, d->fallback_stub);
            } else if (d->patch_jmp && d->fallback_stub)
                direct_patch_rel32(d->patch_jmp, d->fallback_stub);
        }
    }
}

static void
codegen_direct_try_patch(codeblock_t *src, uint8_t slot_idx, int site, codeblock_t *target)
{
    const uint16_t cur_npxc = cpu_state.npxc & 0x0f00;

    for (uint32_t id = src->direct_out_head; id; id = codegen_direct_edges[id].src_next) {
        codegen_direct_edge_t *e = &codegen_direct_edges[id];

        if (e->flags & DIRECT_EDGE_FALLBACK)
            continue;

        const int is_mru = (e->flags & DIRECT_EDGE_INDIRECT_MRU) != 0;
        if (is_mru) {
            if (e->slot_idx != slot_idx)
                continue;
        } else if (e->target_pc != cpu_state.pc) {
            continue;
        }

        const int check_npxc = (e->flags & DIRECT_EDGE_CHECK_NPXC) != 0;

        if (e->flags & DIRECT_EDGE_PATCHED) {
            /* If a CHECK_NPXC direct edge saw a different runtime rounding/precision
               control word than the patched target's, fall back to codegen_link_rout. */
            if (check_npxc && (cur_npxc != e->expected_npxc) && e->fallback_stub && (e->slot_idx == slot_idx))
                direct_edge_unpatch(id, 1);
            continue;
        }

        if (is_mru && codegen_link_site_set[site])
            continue;

        const uint32_t page_nr = target->phys >> 12;
        page_t        *page    = &pages[page_nr];
#        ifdef CODEGEN_PROFILE
        uint8_t *target_entry = target->direct_entry;
#        else
        uint8_t *target_entry = &target->data[BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET];
#        endif
        const intptr_t disp = (intptr_t) target_entry - ((intptr_t) e->patch_jmp + 4);

        /* When check_npxc is set, the inline (cpu_state.npxc & 0x0f00) == target_npxc
           compare decides the FPU_PC24/FPU_RC_NZ status bits, just as codegen_link_rout
           does, allowing direct links across FLDCW rounding-mode transitions (_ftol). */
        const uint16_t status_flags_mask = check_npxc
            ? (uint16_t) (CPU_STATUS_FLAGS & ~(CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ))
            : (uint16_t) CPU_STATUS_FLAGS;

        /* Permanent ineligibility checks: if a static direct exit targets an
           incompatible or two-page block, patch it to cold_link_fallback so it
           uses codegen_link_rout instead of returning to C every time. */
        const int is_checked = (target->dirty_mask == &block_untracked_mask);
        const int perm_bad   = !page_nr ||
                               (src->_cs != target->_cs) ||
                               (target->pc != (src->_cs + cpu_state.pc)) ||
                               (((src->status ^ target->status) & status_flags_mask) != 0) ||
                               ((src->status & ~target->status & CPU_STATUS_MASK) != 0) ||
                               !page->byte_masks_own ||
                               (!is_checked && (target->page_mask2 != 0)) ||
                               (is_checked && ((target->pc & 0xfff) >= 0xfc0)) ||
                               (disp != (intptr_t) (int32_t) disp);
        if (perm_bad) {
            if (!is_mru && e->fallback_stub)
                direct_edge_unpatch(id, 1);
            continue;
        }

        /* Transient eligibility checks: wait until target has warmed up (runs_left == 0)
           and its page is clean and off the evict list. */
        if (target->runs_left)
            continue;
        if (is_checked) {
            if (target->chk_dirty &&
                ((target->chk_dirty[0] & target->page_mask) ||
                 (target->page_mask2 && (target->chk_dirty[1] & target->page_mask2))))
                continue;
        } else {
            if (page_in_evict_list(page) || (*target->dirty_mask & target->page_mask))
                continue;
        }

        /* Eligible: attach to target's incoming list (and cross-page list if needed)
           and patch the exit site. */
        direct_dst_add(id, target);
        if ((src->pc ^ target->pc) & ~0xfffu)
            direct_xpage_add(id);
        if (is_mru && e->patch_imm)
            direct_patch_imm32(e->patch_imm, cpu_state.pc);
        else if (check_npxc && e->patch_imm) {
            e->expected_npxc = cur_npxc;
            direct_patch_imm32(e->patch_imm, cur_npxc);
        }
        if (e->flush_stub) {
            const int kills_flags = ((target->flags & CODEBLOCK_KILLS_ALL_FLAGS) != 0) &&
                                    !is_checked && !(target->flags & CODEBLOCK_STATIC_TOP);
            if (kills_flags) {
                direct_patch_jmp_or_nop(e->patch_jmp, target_entry);
            } else {
                direct_patch_jmp_or_nop(e->patch_jmp, NULL);
                direct_patch_rel32(e->patch_jmp_slow, target_entry);
            }
        } else {
            direct_patch_rel32(e->patch_jmp, target_entry);
        }
        e->flags |= DIRECT_EDGE_PATCHED;
    }
}
#    endif

/*Last link_gen handed out. Values only grow between wraps, so a block never
  gets back a value a slot may still hold for it.*/
static uint32_t link_gen_last = 0;

#    ifdef CODEGEN_BACKEND_HAS_LINK_SETS
codegen_link_set_t codegen_link_sets[CODEGEN_LINK_SETS] __attribute__((aligned(64)));

#        if !defined(__amd64__) && !defined(_M_X64)
/*The orders of e[0..2], most recently used first: 012 021 102 120 201 210*/
const uint8_t codegen_link_set_mtf[6][4] = {
    { 0, 2, 4 },
    { 1, 2, 4 },
    { 0, 2, 5 },
    { 0, 3, 5 },
    { 1, 3, 4 },
    { 1, 3, 5 }
};
/*The least recently used entry of each order*/
static const uint8_t link_set_lru[6] = { 2, 1, 2, 0, 1, 0 };
#        endif

codegen_link_slot_t codegen_link_targets[CODEGEN_LINK_TARGETS];

uint16_t        codegen_link_site_set[BLOCK_SIZE * CODEGEN_LINK_SLOTS];
static uint16_t link_set_free[CODEGEN_LINK_SETS];
static int      link_set_free_nr;

static void
link_sets_reset(void)
{
    memset(codegen_link_site_set, 0, sizeof(codegen_link_site_set));
    memset(codegen_link_targets, 0, sizeof(codegen_link_targets));
    link_set_free_nr = 0;
    for (int c = CODEGEN_LINK_SETS - 1; c > 0; c--)
        link_set_free[link_set_free_nr++] = c;
}

static void
link_site_release(int site)
{
    if (codegen_link_site_set[site] && (codegen_link_site_set[site] != CODEGEN_LINK_SET_ONE))
        link_set_free[link_set_free_nr++] = codegen_link_site_set[site];
    codegen_link_site_set[site] = 0;
}

#        if !defined(__amd64__) && !defined(_M_X64)
/*The slot is about to be filled for a target at another key: keep the record
  it holds in its set, in the entry that holds that target if one does (as
  the routine would have swapped it), else in the least recently used one.
  With no set yet, the slot gets one the second time its target changes.*/
static void
link_set_keep(codegen_link_slot_t *slot)
{
    const int           site = ((uintptr_t) slot - (uintptr_t) codegen_link_slots) / sizeof(codegen_link_slot_t);
    codegen_link_set_t *set;
    int                 n;

    if (!codegen_link_site_set[site]) {
        codegen_link_site_set[site] = CODEGEN_LINK_SET_ONE;
        return;
    }
    if (codegen_link_site_set[site] == CODEGEN_LINK_SET_ONE) {
        if (!link_set_free_nr)
            return;
        codegen_link_site_set[site] = link_set_free[--link_set_free_nr];
        set                         = &codegen_link_sets[codegen_link_site_set[site]];
        memset(set, 0, sizeof(codegen_link_set_t));
#            if defined(__aarch64__) || defined(_M_ARM64)
        slot->set = set->e[1].set = set->e[2].set = codegen_link_site_set[site];
#            endif
        set->e[0] = *slot;
        return;
    }
    set = &codegen_link_sets[codegen_link_site_set[site]];
    for (n = 0; n < 3; n++) {
        if ((set->e[n].exit_pc == cpu_state.pc) && (set->e[n].exit_cs == cs))
            break;
    }
    if (n == 3)
        n = link_set_lru[set->order];
    set->e[n]  = *slot;
    set->order = codegen_link_set_mtf[set->order][n];
}
#        endif
#    endif

void
codegen_link_reset(void)
{
#    if defined(__amd64__) || defined(_M_X64)
    memset(codegen_link_slots, 0, sizeof(codegen_link_slots));
#    else
    /*Compiled exits rely on where their fixed slots say they leave to*/
    for (int c = 0; c < BLOCK_SIZE * CODEGEN_LINK_SLOTS; c++) {
        codegen_link_slot_t *slot = &codegen_link_slots[0][0] + c;

        if (slot->fixed) {
            slot->entry = NULL;
            slot->state = slot->epoch = 0;
        } else
            memset(slot, 0, sizeof(codegen_link_slot_t));
    }
#    endif
    if (!cpu_state.link_epoch)
        cpu_state.link_epoch = 1;
#    ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    link_sets_reset();
#    endif
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    codegen_direct_reset();
#    endif
}

/*It is 0 now: no slot may hold a value it takes again*/
void
codegen_link_epoch_wrap(void)
{
    cpu_state.link_epoch = 1;
    codegen_link_reset();
}

void
codegen_link_epoch_move(void)
{
    if (is_cpu_thread)
        codegen_link_epoch_move_cpu();
    else if (codegen_block_link) {
        __atomic_store_n(&cpu_events.link_stop, 1, __ATOMIC_RELEASE);
        cpu_direct_break();
    }
}

void
codegen_link_block_changed(codeblock_t *block)
{
    if (!codegen_block_link)
        return;

#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    if (block->direct_in_head)
        codegen_direct_unlink_target(block);
    else
        codegen_direct_ibtb_evict_block(block);
#    endif
    codegen_link_epoch_move_cpu();
    link_gen_last++;
    if (!link_gen_last) {
        /*Wrapped. Empty every slot and renumber every block, so no value
          given out before the wrap can come back to the same block.*/
        codegen_link_reset();
        for (int c = 0; c < BLOCK_SIZE; c++)
            codeblock[c].link_gen = ++link_gen_last;
        link_gen_last++;
    }
    block->link_gen = link_gen_last;
}

/*Empty the slots used by the block's own exits.*/
static void
link_slots_clear(codeblock_t *block)
{
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    if (block->direct_out_head)
        codegen_direct_free_source(block);
#    endif
#    ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    for (int c = 0; c < CODEGEN_LINK_SLOTS; c++)
        link_site_release(get_block_nr(block) * CODEGEN_LINK_SLOTS + c);
#    endif
    memset(codegen_link_slots[get_block_nr(block)], 0, sizeof(codegen_link_slots[0]));
}

#    if defined(__amd64__) || defined(_M_X64)
static inline void
link_slot_fill(codegen_link_slot_t *dst, codeblock_t *block, uint32_t phys,
               uint32_t cr0_bits, uint32_t page, uint16_t npxc, uintptr_t xlat_val)
{
    dst->entry     = NULL;
    dst->exit_pc   = cpu_state.pc;
    dst->exit_cs   = cs;
    dst->block     = block;
    dst->gen       = block->link_gen;
    dst->status    = cpu_cur_status;
    dst->npxc      = npxc;
    dst->phys_page = page;
    dst->cr0_bits  = cr0_bits;
    dst->rammask   = rammask;
    dst->block_nr  = get_block_nr(block);
    dst->xlat_val  = xlat_val;
    dst->hash_idx  = BLOCK_HASH(phys, block->status);
    dst->top_mask  = (block->flags & CODEBLOCK_STATIC_TOP) ? 7 : 0;
    dst->top       = (block->flags & CODEBLOCK_STATIC_TOP) ? block->TOP : 0;
    dst->two_page  = !!block->page_mask2;
    dst->pad       = 0;
    dst->entry     = &block->data[BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET];
}

void
codegen_link_patch(codegen_link_slot_t *from, codeblock_t *block, uint32_t phys)
{
    const uint32_t       virt     = cs + cpu_state.pc;
    const uint32_t       cr0_bits = cr0 & 0xc0000000;
    const uint32_t       page     = phys & ~0xfff;
    const uint16_t       npxc     = cpu_state.npxc & 0x0f00;
    uintptr_t            xlat_val = 0;
    codegen_link_slot_t *slot     = (codegen_link_slot_t *) ((uintptr_t) from & ~(uintptr_t) 1u);
    const int            site     = (int) (slot - &codegen_link_slots[0][0]);

    if (__atomic_load_n(&cpu_events.link_stop, __ATOMIC_RELAXED)) {
        (void) __atomic_exchange_n(&cpu_events.link_stop, 0, __ATOMIC_ACQUIRE);
        codegen_link_epoch_move_cpu();
    }

    /*Only a compiled block the hash already points to.*/
    if ((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) != CODEBLOCK_WAS_RECOMPILED)
        return;
    if (codeblock_hash[BLOCK_HASH(phys, block->status)] != get_block_nr(block))
        return;
    if (cr0 >> 31) {
        /*The routine can only redo the translation from readlookup2.*/
        xlat_val = readlookup2[virt >> 12];
        if ((int) xlat_val == -1)
            return;
        if ((((uint32_t) ((xlat_val + (virt & ~0xfff)) - (uintptr_t) ram)) & ~0xfff) != page)
            return;
    } else if (((virt & rammask) & ~0xfff) != page)
        return;

#        ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    {
        const uint32_t src_nr   = (uint32_t) site / CODEGEN_LINK_SLOTS;
        const uint8_t  slot_idx = (uint8_t) ((uint32_t) site % CODEGEN_LINK_SLOTS);
        codeblock_t   *src      = &codeblock[src_nr];

        if (src->valid && src->direct_out_head) {
            int is_indirect_slot = 0;
            for (uint32_t id = src->direct_out_head; id; id = codegen_direct_edges[id].src_next) {
                if ((codegen_direct_edges[id].slot_idx == slot_idx) &&
                    (codegen_direct_edges[id].flags & DIRECT_EDGE_INDIRECT_MRU)) {
                    is_indirect_slot = 1;
                    break;
                }
            }
            /* If this indirect slot now targets a different PC/CS, mark it
               polymorphic before trying to patch an MRU edge. */
            if (slot->entry && ((slot->exit_pc != cpu_state.pc) || (slot->exit_cs != cs)))
                direct_unpatch_mru_slot(src, slot_idx);
            else
                codegen_direct_try_patch(src, slot_idx, site, block);
            if (is_indirect_slot)
                codegen_direct_ibtb_populate(block);
        }
    }
#        endif

    if (slot->entry && (slot->exit_pc == cpu_state.pc) && (slot->exit_cs == cs)) {
        if ((slot->block == block) && (slot->gen == block->link_gen) && (slot->status == cpu_cur_status) &&
            (slot->npxc == npxc) && (slot->cr0_bits == cr0_bits) && (slot->phys_page == page) &&
            (slot->rammask == rammask) && (slot->xlat_val == xlat_val))
            return;
        link_slot_fill(slot, block, phys, cr0_bits, page, npxc, xlat_val);
        return;
    }

#        ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    if (slot->entry) {
        const uint64_t new_key = (uint64_t) cpu_state.pc | ((uint64_t) cs << 32);
        uint16_t       set_nr  = codegen_link_site_set[site];

        if (!set_nr) {
            codegen_link_site_set[site] = CODEGEN_LINK_SET_ONE;
            link_slot_fill(slot, block, phys, cr0_bits, page, npxc, xlat_val);
            codegen_link_targets[CODEGEN_LINK_TARGET(virt)] = *slot;
            return;
        }
        if (set_nr == CODEGEN_LINK_SET_ONE) {
            if (!link_set_free_nr) {
                link_slot_fill(slot, block, phys, cr0_bits, page, npxc, xlat_val);
                codegen_link_targets[CODEGEN_LINK_TARGET(virt)] = *slot;
                return;
            }
            set_nr                      = link_set_free[--link_set_free_nr];
            codegen_link_site_set[site] = set_nr;
            codegen_link_set_t *set     = &codegen_link_sets[set_nr];
            memset(set, 0, sizeof(codegen_link_set_t));
            set->e[0]       = *slot;
            set->keys[0]    = (uint64_t) slot->exit_pc | ((uint64_t) slot->exit_cs << 32);
            set->next_evict = 1;
            link_slot_fill(slot, block, phys, cr0_bits, page, npxc, xlat_val);
            codegen_link_targets[CODEGEN_LINK_TARGET(virt)] = *slot;
            return;
        }

        codegen_link_set_t *set = &codegen_link_sets[set_nr];
        for (int n = 0; n < CODEGEN_LINK_SET_WAYS; n++) {
            if (set->keys[n] == new_key && set->e[n].entry) {
                link_slot_fill(&set->e[n], block, phys, cr0_bits, page, npxc, xlat_val);
                codegen_link_targets[CODEGEN_LINK_TARGET(virt)] = set->e[n];
                return;
            }
        }
        int evict = set->next_evict;
        set->next_evict = (uint8_t) ((evict + 1) % CODEGEN_LINK_SET_WAYS);
        set->keys[evict] = new_key;
        link_slot_fill(&set->e[evict], block, phys, cr0_bits, page, npxc, xlat_val);
        codegen_link_targets[CODEGEN_LINK_TARGET(virt)] = set->e[evict];
        return;
    }
#        endif

    link_slot_fill(slot, block, phys, cr0_bits, page, npxc, xlat_val);
}
#    else
int      codegen_link_exits;
int      codegen_link_pc_known;
uint32_t codegen_link_pc;

codegen_link_slot_t *
codegen_link_exit_slot(codeblock_t *block, int site, codegen_link_kind_t *kind)
{
    codegen_link_slot_t *slot = &codegen_link_slots[get_block_nr(block)][site % CODEGEN_LINK_SLOTS];

    /*Not where exits share a slot, nor in a block that changed CS. The slot
      of a kept version put back is empty, so its exit is compared again
      before the slot gets an epoch*/
    *kind = CODEGEN_LINK_ANY;
    if (codegen_link_pc_known && (codegen_link_exits <= CODEGEN_LINK_SLOTS) && (cs == block->_cs)) {
        slot->exit_pc = codegen_link_pc;
        slot->exit_cs = cs;
        slot->fixed   = 1;
        *kind         = (((cs + codegen_link_pc) ^ block->pc) & ~0xfff) ? CODEGEN_LINK_OTHER_PAGE : CODEGEN_LINK_SAME_PAGE;
    }
    return slot;
}

void
codegen_link_patch(codegen_link_slot_t *from, codeblock_t *block, uint32_t phys)
{
    const uint32_t       virt     = cs + cpu_state.pc;
    const uint32_t       page     = phys & ~0xfff;
    const uint32_t       state    = CODEGEN_LINK_STATE(cpu_cur_status, cpu_state.npxc, cr0);
    uintptr_t           *xlat     = NULL;
    uintptr_t            xlat_val = 0;
    codegen_link_slot_t *slot;
#        ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    bool                 other_target;
#        endif

    if (__atomic_load_n(&cpu_events.link_stop, __ATOMIC_RELAXED)) {
        (void) __atomic_exchange_n(&cpu_events.link_stop, 0, __ATOMIC_ACQUIRE);
        codegen_link_epoch_move_cpu();
    }

    /*Only a compiled block the hash already points to.*/
    if ((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) != CODEBLOCK_WAS_RECOMPILED)
        return;
    if (codeblock_hash[BLOCK_HASH(phys, block->status)] != get_block_nr(block))
        return;
    if (cr0 >> 31) {
        /*The routine can only redo the translation from readlookup2.*/
        xlat = &readlookup2[virt >> 12];
        if ((int) *xlat == -1)
            return;
        xlat_val = *xlat;
    }
    /*phys may have come from get_phys()'s one-entry cache, which can be
      stale. Only fill if a fresh translation gives the same page.*/
    if (cr0 >> 31) {
        if ((((uint32_t) ((xlat_val + (virt & ~0xfff)) - (uintptr_t) ram)) & ~0xfff) != (phys & ~0xfff))
            return;
    } else if (((virt & rammask) & ~0xfff) != (phys & ~0xfff))
        return;

    /*The exit's own slot, whatever it held. An interrupt or a trap may have
      been taken since a fixed one's exit*/
    slot = from;
    if (slot->fixed && ((slot->exit_pc != cpu_state.pc) || (slot->exit_cs != cs)))
        return;
    /* A previously linked exit can return to the dispatcher for timing or
       event checks. The block generation covers the target's compiled state;
       current CPU and translation guards still have to match the record. */
    if (slot->entry && slot->exit_pc == cpu_state.pc && slot->exit_cs == cs &&
        slot->block == block && slot->gen == block->link_gen && slot->state == state &&
        slot->phys_page == page &&
        slot->rammask == rammask && slot->xlat == xlat && slot->xlat_val == xlat_val)
        return;
#        ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    other_target = slot->entry && ((slot->exit_pc != cpu_state.pc) || (slot->exit_cs != cs));
    if (other_target)
        link_set_keep(slot);
#        endif

    slot->entry      = NULL;
    slot->exit_pc    = cpu_state.pc;
    slot->exit_cs    = cs;
    slot->block      = block;
    slot->gen        = block->link_gen;
    slot->state      = state;
    slot->epoch      = 0;
    slot->phys_page  = page;
    slot->rammask    = rammask;
    slot->xlat       = xlat;
    slot->xlat_val   = xlat_val;
    slot->mem_exec   = &_mem_exec[phys >> MEM_GRANULARITY_BITS];
    slot->hash       = &codeblock_hash[BLOCK_HASH(phys, block->status)];
    slot->block_nr   = get_block_nr(block);
    slot->top_mask   = (block->flags & CODEBLOCK_STATIC_TOP) ? 7 : 0;
    slot->top        = (block->flags & CODEBLOCK_STATIC_TOP) ? block->TOP : 0;
    slot->two_page   = !!block->page_mask2;
    slot->page_mask  = block->page_mask;
    slot->dirty_mask = block->dirty_mask;
    slot->entry      = &block->data[BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET];
#        ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    if (other_target)
        codegen_link_targets[CODEGEN_LINK_TARGET(virt)] = *slot;
#        endif
}
#    endif
#else
const int codegen_has_block_link = 0;
#endif

static void
block_free_list_add(codeblock_t *block)
{
#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        fatal("block_free_list_add: block=%p in dirty list\n", block);
#endif
    if (block_free_list)
        block->next = block_free_list;
    else
        block->next = 0;
    block_free_list = get_block_nr(block);
    block->flags    = CODEBLOCK_IN_FREE_LIST;
    block_versions_free_all(get_block_nr(block));
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
    link_slots_clear(block);
#endif
}

static void
block_dirty_list_add(codeblock_t *block)
{
#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        fatal("block_dirty_list_add: block=%p already in dirty list\n", block);
#endif
    if (block_dirty_list_head != BLOCK_INVALID) {
        codeblock_t *old_head = &codeblock[block_dirty_list_head];

        block->next           = block_dirty_list_head;
        block->prev           = BLOCK_INVALID;
        block_dirty_list_head = old_head->prev = get_block_nr(block);
    } else {
        /*List empty*/
        block->prev = block->next = BLOCK_INVALID;
        block_dirty_list_head = block_dirty_list_tail = get_block_nr(block);
    }
    block->flags |= CODEBLOCK_IN_DIRTY_LIST;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#endif
    dirty_list_size++;
    if (dirty_list_size > DIRTY_LIST_MAX_SIZE) {
        /*Evict oldest block to the free list*/
        codeblock_t *evict_block = &codeblock[block_dirty_list_tail];

#ifndef RELEASE_BUILD
        if (!(evict_block->flags & CODEBLOCK_IN_DIRTY_LIST))
            fatal("block_dirty_list_add: evict_block=%p %x %x not in dirty list\n", evict_block, evict_block->phys, evict_block->flags);
        if (!block_dirty_list_tail)
            fatal("block_dirty_list_add - !block_dirty_list_tail\n");
        if (evict_block->prev == BLOCK_INVALID)
            fatal("block_dirty_list_add - evict_block->prev == BLOCK_INVALID\n");
#endif

        block_dirty_list_tail             = evict_block->prev;
        codeblock[evict_block->prev].next = BLOCK_INVALID;

        dirty_list_size--;
        evict_block->flags &= ~CODEBLOCK_IN_DIRTY_LIST;
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
        /* A block compiled in byte-mask form that can have versions is not
           deleted: it is made checked, without code and off the lists as
           block_checked_invalidate() leaves one, keeping its versions. Its
           next entry (codegen_block_check()) puts back the kept version
           compiled from the bytes there or compiles it with the entry
           check. Its masks are per byte, as the entry tests read them. */
        if (((evict_block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_BYTE_MASK)) == (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_BYTE_MASK)) &&
            !evict_block->head_mem_block && ((evict_block->pc & 0xfff) < 0xfc0)) {
            evict_block->next = evict_block->prev = BLOCK_INVALID;
            evict_block->flags |= CODEBLOCK_CHECKED | CODEBLOCK_NO_IMMEDIATES;
            evict_block->dirty_mask = &block_untracked_mask;
            block_chk_dirty_sync(evict_block);
            if (evict_block->dirty_mask2)
                evict_block->dirty_mask2 = &block_untracked_mask;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
            codegen_link_block_changed(evict_block);
#    endif
            return;
        }
#endif
        delete_dirty_block(evict_block);
    }
}

static void
block_dirty_list_remove(codeblock_t *block)
{
    codeblock_t *prev_block = &codeblock[block->prev];
    codeblock_t *next_block = &codeblock[block->next];

#ifndef RELEASE_BUILD
    if (!(block->flags & CODEBLOCK_IN_DIRTY_LIST))
        fatal("block_dirty_list_remove: block=%p not in dirty list\n", block);
#endif

    /*Is block head of list*/
    if (block->prev == BLOCK_INVALID)
        block_dirty_list_head = block->next;
    else
        prev_block->next = block->next;

    /*Is block tail of list?*/
    if (block->next == BLOCK_INVALID)
        block_dirty_list_tail = block->prev;
    else
        next_block->prev = block->prev;

    dirty_list_size--;
#ifndef RELEASE_BUILD
    if (dirty_list_size < 0)
        fatal("remove - dirty_list_size < 0!\n");
#endif
    block->flags &= ~CODEBLOCK_IN_DIRTY_LIST;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#endif
}

int
codegen_purge_purgable_list(void)
{
    if (purgable_page_list_head) {
        page_t *page = &pages[purgable_page_list_head];

        if (page->code_present_mask & page->dirty_mask) {
            codegen_check_flush(page, page->dirty_mask, purgable_page_list_head << 12);

            if (block_free_list)
                return 1;
        }
    }
    return 0;
}

/*The hand of the clock block_recycle_stale() and codegen_delete_random_block()
  sweep the blocks with*/
static int block_clock_hand;

/*One turn of the clock at most: the first block not run since the hand last
  passed it is deleted, to be handed out again. A block run since then is
  passed over once, as codegen_delete_random_block() does. Blocks on the
  dirty list are left to it: they are code rewritten while it ran, the blocks
  most likely to be wanted again, as taking its oldest one showed (a full
  cache of Windows 95 and a game rewriting its code made that block again
  almost every time). Returns 0 after a turn in which every block had run.*/
static int
block_recycle_stale(void)
{
    int block_nr = block_clock_hand & BLOCK_MASK;

    for (int steps = 0; steps < BLOCK_SIZE; steps++, block_nr = (block_nr + 1) & BLOCK_MASK) {
        codeblock_t *block = &codeblock[block_nr];

        if (!block_nr || (block_nr == block_current) || !block->valid || (block->flags & CODEBLOCK_IN_DIRTY_LIST))
            continue;
        if (block->used) {
            block->used = 0;
            continue;
        }
        block_clock_hand = (block_nr + 1) & BLOCK_MASK;
        delete_block(block);
        return 1;
    }
    block_clock_hand = block_nr;
    return 0;
}

static codeblock_t *
block_free_list_get(void)
{
    codeblock_t *block = NULL;

    while (!block_free_list) {
        /*Free list is empty: a block not run lately first*/
        if (block_recycle_stale())
            continue;
        /*Then the dirty list*/
        if (block_dirty_list_tail) {
#ifndef RELEASE_BUILD
            if (dirty_list_size <= 0)
                fatal("get - dirty_list_size <= 0!\n");
#endif
            /*Reuse oldest block*/
            block = &codeblock[block_dirty_list_tail];

            block_dirty_list_tail = block->prev;
            if (block->prev == BLOCK_INVALID)
                block_dirty_list_head = BLOCK_INVALID;
            else
                codeblock[block->prev].next = BLOCK_INVALID;
            dirty_list_size--;
            block->flags &= ~CODEBLOCK_IN_DIRTY_LIST;
            delete_dirty_block(block);
            block_free_list = get_block_nr(block);
            break;
        }
        /*Free list is empty - free up a block*/
        if (!codegen_purge_purgable_list())
            codegen_delete_random_block(0);
    }

    block           = &codeblock[block_free_list];
    block_free_list = block->next;
    block->flags &= ~CODEBLOCK_IN_FREE_LIST;
    block->next = 0;
    return block;
}

void
codegen_init(void)
{
    codegen_check_regs();
    codegen_allocator_init();
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_block_link = cpu_dyn_block_link;
#endif

    codegen_backend_init();
    block_versions_init();
    block_free_list = 0;
    for (uint32_t c = 0; c < BLOCK_SIZE; c++)
        block_free_list_add(&codeblock[c]);
    block_dirty_list_head = block_dirty_list_tail = 0;
    dirty_list_size                               = 0;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_reset();
#endif
#ifdef DEBUG_EXTRA
    memset(instr_counts, 0, sizeof(instr_counts));
#endif
}

void
codegen_reset(void)
{
    int c;

    /*The page table may already have been replaced. Drop its entry numbers
      before unlinking the old blocks, then reset the chunk table at once.*/
    if (block_chunk_page)
        memset(block_chunk_page, 0, block_chunk_page_nr * sizeof(uint32_t));
    for (c = 1; c < BLOCK_SIZE; c++) {
        codeblock_t *block = &codeblock[c];

        if (block->valid) {
            block->phys   = 0;
            block->phys_2 = 0;
            delete_block(block);
        }
    }

    memset(codeblock, 0, BLOCK_SIZE * sizeof(codeblock_t));
    memset(codeblock_hash, 0, HASH_SIZE * sizeof(uint32_t));
    mem_reset_page_blocks();
    block_chunk_lists_nr   = 0;
    block_chunk_lists_free = 0;
    block_list_stamp       = 0;

    block_free_list = 0;
    for (c = 0; c < BLOCK_SIZE; c++) {
        codeblock[c].valid = 0;
        block_free_list_add(&codeblock[c]);
    }
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_reset();
    codegen_block_link = cpu_dyn_block_link;
#endif
}

void
dump_block(void)
{
#if 0
    codeblock_t *block = pages[0x119000 >> 12].block;

    pclog("dump_block:\n");
    while (block) {
        uint32_t start_pc = (block->pc & 0xffc) | (block->phys & ~0xfff);
        uint32_t end_pc = (block->endpc & 0xffc) | (block->phys & ~0xfff);

        pclog(" %p : %08x-%08x  %08x-%08x %p %p\n", (void *)block, start_pc, end_pc,  block->pc, block->endpc, (void *)block->prev, (void *)block->next);

        if (!block->pc)
            fatal("Dead PC=0\n");

        block = block->next;
    }

    pclog("dump_block done\n");*/
#endif
}

/*The page's entry in the chunk list table, made if it has none*/
static uint32_t
block_chunk_lists_get(uint32_t page_nr)
{
    if (page_nr >= block_chunk_page_nr) {
        uint32_t nr = (page_nr + 1 > 2 * block_chunk_page_nr) ? (page_nr + 1) : (2 * block_chunk_page_nr);

        block_chunk_page = realloc(block_chunk_page, nr * sizeof(uint32_t));
        if (!block_chunk_page)
            fatal("block_chunk_lists_get: out of memory\n");
        memset(&block_chunk_page[block_chunk_page_nr], 0, (nr - block_chunk_page_nr) * sizeof(uint32_t));
        block_chunk_page_nr = nr;
    }
    if (!block_chunk_page[page_nr]) {
        uint32_t entry = block_chunk_lists_free;

        if (entry)
            block_chunk_lists_free = block_chunk_lists[entry].next_free;
        else {
            if (!block_chunk_lists_nr)
                block_chunk_lists_nr = 1;
            if (block_chunk_lists_nr >= block_chunk_lists_max) {
                block_chunk_lists_max = block_chunk_lists_max ? (2 * block_chunk_lists_max) : 256;
                block_chunk_lists     = realloc(block_chunk_lists, block_chunk_lists_max * sizeof(block_chunk_lists_t));
                if (!block_chunk_lists)
                    fatal("block_chunk_lists_get: out of memory\n");
            }
            entry = block_chunk_lists_nr++;
            memset(&block_chunk_lists[entry], 0, sizeof(block_chunk_lists_t));
        }
        block_chunk_lists[entry].mask_base = pages[page_nr].byte_dirty_mask;
        block_chunk_page[page_nr]          = entry;
    }
    return block_chunk_page[page_nr];
}

static void
block_chunk_lists_release(uint32_t page_nr)
{
    const uint32_t entry = block_chunk_page[page_nr];

    if (entry && !pages[page_nr].block && !pages[page_nr].block_2) {
        block_chunk_page[page_nr]          = 0;
        block_chunk_lists[entry].next_free = block_chunk_lists_free;
        block_chunk_lists_free             = entry;
    }
}

/*The chunk list a block's dirty test reads, for its first (dirty_mask) or
  second (dirty_mask2) page list: the chunk of the byte dirty word of
  mask_base it points at, or that of a checked block's untracked one (whose
  test reads the page's array, mask_base while the chunk lists are walked),
  else CHUNK_LIST_OTHER*/
static uint8_t
block_chunk_key(uint32_t phys, const uint64_t *dirty_mask, const uint64_t *mask_base)
{
    const int chunk = (phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;

    if (mask_base && (pages[phys >> 12].byte_dirty_mask == mask_base) &&
        ((dirty_mask == &block_untracked_mask) || (dirty_mask == &mask_base[chunk])))
        return chunk;
    return CHUNK_LIST_OTHER;
}

static int
block_list_stamp_cmp(const void *a, const void *b)
{
    const uint64_t sa = codeblock[*(const uint32_t *) a].list_stamp;
    const uint64_t sb = codeblock[*(const uint32_t *) b].list_stamp;

    return (sa > sb) - (sa < sb);
}

/*The list stamps of every listed block numbered again from 1, in the order
  they have: every listed block is on one chunk list of its first page*/
static void
block_list_stamp_renumber(void)
{
    static uint32_t order[BLOCK_SIZE];
    uint32_t        nr = 0;

    for (uint32_t e = 1; e < block_chunk_lists_nr; e++) {
        for (int k = 0; k <= CHUNK_LIST_OTHER; k++) {
            for (uint32_t b = block_chunk_lists[e].head[0][k]; b; b = codeblock[b].chunk_next)
                order[nr++] = b;
        }
    }
    qsort(order, nr, sizeof(order[0]), block_list_stamp_cmp);
    for (uint32_t c = 0; c < nr; c++)
        codeblock[order[c]].list_stamp = c + 1;
    block_list_stamp = nr;
}

static void
add_to_chunk_lists(codeblock_t *block)
{
    uint32_t             block_nr = get_block_nr(block);
    block_chunk_lists_t *lists;

    /*The merge in codegen_check_flush() needs the page lists' order*/
    if (block_list_stamp == UINT64_MAX)
        block_list_stamp_renumber();
    block->list_stamp  = ++block_list_stamp;
    block->chunk_lists = block_chunk_lists_get(block->phys >> 12);
    block->chunk_key   = block_chunk_key(block->phys, block->dirty_mask, block_chunk_lists[block->chunk_lists].mask_base);
    lists              = &block_chunk_lists[block->chunk_lists];
    block->chunk_prev  = BLOCK_INVALID;
    block->chunk_next  = lists->head[0][block->chunk_key];
    if (block->chunk_next)
        codeblock[block->chunk_next].chunk_prev = block_nr;
    lists->head[0][block->chunk_key] = block_nr;

    if (block->page_mask2) {
        block->chunk_lists_2 = block_chunk_lists_get(block->phys_2 >> 12);
        block->chunk_key_2   = block_chunk_key(block->phys_2, block->dirty_mask2, block_chunk_lists[block->chunk_lists_2].mask_base);
        lists                = &block_chunk_lists[block->chunk_lists_2];
        block->chunk_prev_2  = BLOCK_INVALID;
        block->chunk_next_2  = lists->head[1][block->chunk_key_2];
        if (block->chunk_next_2)
            codeblock[block->chunk_next_2].chunk_prev_2 = block_nr;
        lists->head[1][block->chunk_key_2] = block_nr;
    }
}

static void
remove_from_chunk_list(codeblock_t *block)
{
    if (block->chunk_prev)
        codeblock[block->chunk_prev].chunk_next = block->chunk_next;
    else
        block_chunk_lists[block->chunk_lists].head[0][block->chunk_key] = block->chunk_next;
    if (block->chunk_next)
        codeblock[block->chunk_next].chunk_prev = block->chunk_prev;
}

static void
remove_from_chunk_list_2(codeblock_t *block)
{
    if (block->chunk_prev_2)
        codeblock[block->chunk_prev_2].chunk_next_2 = block->chunk_next_2;
    else
        block_chunk_lists[block->chunk_lists_2].head[1][block->chunk_key_2] = block->chunk_next_2;
    if (block->chunk_next_2)
        codeblock[block->chunk_next_2].chunk_prev_2 = block->chunk_prev_2;
}

static void
add_to_block_list(codeblock_t *block)
{
    uint32_t block_prev_nr = pages[block->phys >> 12].block;
    uint32_t block_nr      = get_block_nr(block);

#ifndef RELEASE_BUILD
    if (!block->page_mask)
        fatal("add_to_block_list - mask = 0 %" PRIx64 " %" PRIx64 "\n", block->page_mask, block->page_mask2);
#endif

    if (block_prev_nr) {
        block->next                    = block_prev_nr;
        codeblock[block_prev_nr].prev  = block_nr;
        pages[block->phys >> 12].block = block_nr;
    } else {
        block->next                    = BLOCK_INVALID;
        pages[block->phys >> 12].block = block_nr;
    }
    mem_page_mark_code(block->phys >> 12);
    block->flags |= CODEBLOCK_IN_PAGE_LIST;

    if (block->next) {
#ifndef RELEASE_BUILD
        if (!codeblock[block->next].valid)
            fatal("!block->next->valid %p %p %x %x\n", (void *) &codeblock[block->next], (void *) codeblock, block_current, block_pos);
#endif
    }

    if (block->page_mask2) {
        block->flags |= CODEBLOCK_HAS_PAGE2;

        block_prev_nr = pages[block->phys_2 >> 12].block_2;

        if (block_prev_nr) {
            block->next_2                      = block_prev_nr;
            codeblock[block_prev_nr].prev_2    = block_nr;
            pages[block->phys_2 >> 12].block_2 = block_nr;
        } else {
            block->next_2                      = BLOCK_INVALID;
            pages[block->phys_2 >> 12].block_2 = block_nr;
        }
        mem_page_mark_code(block->phys_2 >> 12);
    }
    add_to_chunk_lists(block);
}

static void
remove_from_block_list(codeblock_t *block, UNUSED(uint32_t pc))
{
    /* Not page_mask: a recompile clears that while the block stays listed,
       and a block given up before its first instruction is marked would be
       freed still on the list, which then loops when it is listed again */
    if (!(block->flags & CODEBLOCK_IN_PAGE_LIST))
        return;
    block->flags &= ~CODEBLOCK_IN_PAGE_LIST;
#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        fatal("remove_from_block_list: in dirty list\n");
#endif
    remove_from_chunk_list(block);
    if (block->prev) {
        codeblock[block->prev].next = block->next;
        if (block->next)
            codeblock[block->next].prev = block->prev;
    } else {
        pages[block->phys >> 12].block = block->next;
        if (block->next)
            codeblock[block->next].prev = BLOCK_INVALID;
        else {
            mem_flush_write_page(block->phys, 0);
            block_chunk_lists_release(block->phys >> 12);
            mem_page_update_code(block->phys >> 12);
        }
    }

    if (!(block->flags & CODEBLOCK_HAS_PAGE2)) {
#ifndef RELEASE_BUILD
        if (block->prev_2 || block->next_2)
            fatal("Invalid block_2 %x %p %08x\n", block->flags, block, block->phys);
#endif
        return;
    }
    block->flags &= ~CODEBLOCK_HAS_PAGE2;
    remove_from_chunk_list_2(block);

    if (block->prev_2) {
        codeblock[block->prev_2].next_2 = block->next_2;
        if (block->next_2)
            codeblock[block->next_2].prev_2 = block->prev_2;
    } else {
        pages[block->phys_2 >> 12].block_2 = block->next_2;
        if (block->next_2)
            codeblock[block->next_2].prev_2 = BLOCK_INVALID;
        else {
            mem_flush_write_page(block->phys_2, 0);
            block_chunk_lists_release(block->phys_2 >> 12);
            mem_page_update_code(block->phys_2 >> 12);
        }
    }
}

/*Strike threshold, base cooldown length (in tsc counts), and cap on the
  exponential backoff applied per consecutive strike, for the SMC-thrash
  interpret fallback (see page_t).*/
#define SMC_THRASH_STRIKE_THRESHOLD 3
#define SMC_THRASH_BASE_COOLDOWN    4096
#define SMC_THRASH_MAX_STRIKES      8

static void
invalidate_block(codeblock_t *block)
{
    uint32_t old_pc = block->pc;

#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        fatal("invalidate_block: already in dirty list\n");
    if (!block->valid)
        fatal("Invalidating deleted block\n");
#endif
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    /* Rewritten again after it was compiled to read its immediates from
       memory: its next compiles get the entry check, and while its current
       code has one, writes stop marking the block and the check compares its
       own bytes with memory on every entry instead (codegen_block_check()).
       Only a block with versions, whose two chunks are in one page. */
    if (((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_BYTE_MASK | CODEBLOCK_NO_IMMEDIATES)) ==
         (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_BYTE_MASK | CODEBLOCK_NO_IMMEDIATES)) &&
        ((block->pc & 0xfff) < 0xfc0))
        block->flags |= CODEBLOCK_CHECKED;
#endif
    /* A block that compiled, then got rewritten before it ran often enough
       from block->data to make up for compiling it, cost more than
       interpreting it would have: count it as a strike against the block.
       One that ran often enough paid for itself, so it clears the block's
       strikes instead. One that was only marked, never compiled, cost
       nothing extra and tells neither. */
    if (block->flags & CODEBLOCK_WAS_RECOMPILED) {
        if (block->runs_left) {
            if (block->smc_strikes < SMC_THRASH_MAX_STRIKES)
                block->smc_strikes++;
            if (block->smc_strikes >= SMC_THRASH_STRIKE_THRESHOLD)
                block->smc_cooldown_until = tsc + ((uint64_t) SMC_THRASH_BASE_COOLDOWN << (block->smc_strikes - SMC_THRASH_STRIKE_THRESHOLD));
        } else
            block->smc_strikes = 0;
    }
    remove_from_block_list(block, old_pc);
    block_dirty_list_add(block);
    if (block->head_mem_block) {
        uint32_t block_nr = get_block_nr(block);
#if defined(CODEGEN_BACKEND_HAS_ENTRY_CHECK) && (defined(__amd64__) || defined(_M_X64))
        block_version_unchain(block_nr);
#endif
        uint16_t cur      = block_version_cur[block_nr];

        if (cur && (block_versions[cur].head_mem_block == block->head_mem_block)) {
            /*Keep it, newest first, and no more than BLOCK_VERSION_PER_BLOCK*/
            uint16_t nr;
            int      c = 1;

            block_versions[cur].state    = BLOCK_VERSION_KEPT;
            block_versions[cur].next     = block_version_kept[block_nr];
            block_version_kept[block_nr] = cur;
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
            direct_version_save_edges(block, &block_versions[cur]);
#endif
            for (nr = cur; block_versions[nr].next; nr = block_versions[nr].next) {
                if (++c > BLOCK_VERSION_PER_BLOCK) {
                    uint16_t oldest          = block_versions[nr].next;
                    block_versions[nr].next  = 0;
                    block_versions[oldest].next = 0;
                    block_version_free(oldest);
                    break;
                }
            }
        } else {
            if (cur)
                block_version_free(cur);
            codegen_allocator_free_version(block->head_mem_block);
        }
        block_version_cur[block_nr] = 0;
        block->head_mem_block       = NULL;
        block_version_owner_sync(block_nr);
    }
    block->head_mem_block = NULL;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    link_slots_clear(block);
#endif
}

static void
delete_block(codeblock_t *block)
{
    uint32_t old_pc = block->pc;

    if (block == &codeblock[codeblock_hash[BLOCK_HASH(block->phys, block->status)]])
        codeblock_hash[BLOCK_HASH(block->phys, block->status)] = BLOCK_INVALID;

#ifndef RELEASE_BUILD
    if (!block->valid)
        fatal("Deleting deleted block\n");
#endif
    block->valid = 0;

    codeblock_tree_delete(block);
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        block_dirty_list_remove(block);
    else
        remove_from_block_list(block, old_pc);
    if (block->head_mem_block)
        codegen_allocator_free(block->head_mem_block);
    block->head_mem_block = NULL;
    block_free_list_add(block);
}

static void
delete_dirty_block(codeblock_t *block)
{
    if (block == &codeblock[codeblock_hash[BLOCK_HASH(block->phys, block->status)]])
        codeblock_hash[BLOCK_HASH(block->phys, block->status)] = BLOCK_INVALID;

#ifndef RELEASE_BUILD
    if (!block->valid)
        fatal("Deleting deleted block\n");
#endif
    block->valid = 0;

    codeblock_tree_delete(block);
    block_free_list_add(block);
}

void
codegen_delete_block(codeblock_t *block)
{
    if (block->valid)
        delete_block(block);
}

/*The page is moving to another array. Delete its blocks and their kept
  versions, whose entry checks can have the old array built into them.*/
void
codegen_invalidate_page_masks(page_t *page)
{
    const uint32_t page_nr   = (uint32_t) (page - pages);
    const uint32_t recording = ((recomp_page != -1) && codeblock[block_current].valid) ? block_current : 0;

    if (recording) {
        codeblock_t *block = &codeblock[recording];

        /*The instruction being recorded can change its own mapping. The
          loop discards the unfinished record when the instruction returns.*/
        codegen_record_faulted = 1;
        if (((block->phys >> 12) == page_nr) ||
            ((block->flags & CODEBLOCK_HAS_PAGE2) && ((block->phys_2 >> 12) == page_nr))) {
            remove_from_block_list(block, block->pc);
            block_versions_free_all(recording);
        }
    }

    /*The tree also has blocks off the page lists that still own versions.*/
    while (page->head) {
        uint32_t block_nr = page->head;

        if (block_nr == recording) {
            codeblock_t *block = &codeblock[block_nr];

            block_nr = block->left ? block->left : block->right;
            if (!block_nr)
                break;
        }
        delete_block(&codeblock[block_nr]);
    }
    while (page->block_2)
        delete_block(&codeblock[page->block_2]);

    /*The queued dirty bits belong to the old array, which may be shared.
      Page number 0 is the end of the evict list.*/
    if (page_nr && page_in_evict_list(page))
        page_remove_from_evict_list(page);
}

void
codegen_delete_random_block(int required_mem_block)
{
    int block_nr = block_clock_hand & BLOCK_MASK;
    int steps    = 0;

    /* A second chance, as a clock: a block run since the sweep last came by
       is passed over once; one full turn clears them all, so the sweep
       ends. Evicting blindly threw out code about to run again. */
    while (1) {
        if (block_nr && block_nr != block_current) {
            codeblock_t *block = &codeblock[block_nr];

            if (block->valid && block->used) {
                block->used = 0;
                block_nr    = (block_nr + 1) & BLOCK_MASK;
                continue;
            }
            if (block->valid && (!required_mem_block || block->head_mem_block)) {
                block_clock_hand = (block_nr + 1) & BLOCK_MASK;
                delete_block(block);
                return;
            }
        }
        block_nr = (block_nr + 1) & BLOCK_MASK;
        /* Two turns take every second chance: a third finding nothing is
           a cache with no block it may give up. */
        if (++steps > (3 * BLOCK_SIZE))
            fatal("codegen_delete_random_block: no block can be evicted\n");
    }
}

/*A block on the page's first list, as the flush tests and invalidates it*/
static void
check_flush_block(codeblock_t *block)
{
    if (*block->dirty_mask & block->page_mask) {
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
        if (block_checked_has_code(block))
            block_checked_invalidate(block);
        else
#endif
            invalidate_block(block);
    }
#if defined(CODEGEN_BACKEND_HAS_ENTRY_CHECK) && !defined(__amd64__) && !defined(_M_X64)
    else if ((block->dirty_mask == &block_untracked_mask) && block->head_mem_block && block_checked_written(block))
        block_checked_invalidate(block);
#endif
}

/*A block on the page's second list (page_mask2 in this page)*/
static void
check_flush_block_2(codeblock_t *block)
{
    if (*block->dirty_mask2 & block->page_mask2) {
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
        if (block_checked_has_code(block))
            block_checked_invalidate(block);
        else
#endif
            invalidate_block(block);
    }
}

/*Most chunk lists one walk merges; past that the whole page list is walked*/
#define CHECK_FLUSH_MAX_LISTS 8

/*The blocks of one page list that are on the given chunk lists, in the page
  list's order (falling list_stamp), tested as the walk of the whole list
  tests them. A block on any other chunk list reads only dirty bits that are
  clear, so that walk would pass it over.*/
static void
check_flush_chunk_lists(const uint32_t *heads, uint64_t chunks, int second)
{
    uint32_t cur[CHECK_FLUSH_MAX_LISTS + 1];
    int      nr = 0;

    if (heads[CHUNK_LIST_OTHER])
        cur[nr++] = heads[CHUNK_LIST_OTHER];
    for (; chunks; chunks &= chunks - 1) {
        const uint32_t head = heads[__builtin_ctzll(chunks)];

        if (head)
            cur[nr++] = head;
    }
    while (nr) {
        codeblock_t *block;
        uint32_t     next;
        int          newest = 0;

        for (int c = 1; c < nr; c++) {
            if (codeblock[cur[c]].list_stamp > codeblock[cur[newest]].list_stamp)
                newest = c;
        }
        block = &codeblock[cur[newest]];
        next  = second ? block->chunk_next_2 : block->chunk_next;
        if (next)
            cur[newest] = next;
        else
            cur[newest] = cur[--nr];
        if (second)
            check_flush_block_2(block);
        else
            check_flush_block(block);
    }
}

void
codegen_check_flush(page_t *page, UNUSED(uint64_t mask), UNUSED(uint32_t phys_addr))
{
    const uint32_t page_nr                = (uint32_t) (page - pages);
    const uint32_t lists_nr               = (page_nr < block_chunk_page_nr) ? block_chunk_page[page_nr] : 0;
    uint32_t       block_nr               = page->block;
    uint64_t       chunks                 = 0;
    int            remove_from_evict_list = 0;
    int            whole                  = !lists_nr || (page->mem == page_ff) || (page->byte_dirty_mask != block_chunk_lists[lists_nr].mask_base);

    /*The chunks with dirty bytes*/
    for (int c = 0; !whole && (c < 64); c++) {
        if (page->byte_dirty_mask[c])
            chunks |= (uint64_t) 1 << c;
    }
    /*A checked block's first-list test reads its second chunk's bits too*/
    if (!whole && (__builtin_popcountll(chunks | (chunks >> 1)) < CHECK_FLUSH_MAX_LISTS))
        check_flush_chunk_lists(block_chunk_lists[lists_nr].head[0], chunks | (chunks >> 1), 0);
    else {
        while (block_nr) {
            codeblock_t *block      = &codeblock[block_nr];
            uint32_t     next_block = block->next;

            check_flush_block(block);
#ifndef RELEASE_BUILD
            if (block_nr == next_block)
                fatal("Broken 1\n");
#endif
            block_nr = next_block;
        }
    }

    /*The first walk can release the entry if the second list is empty.*/
    if (page->block_2 && !whole && (__builtin_popcountll(chunks) < CHECK_FLUSH_MAX_LISTS))
        check_flush_chunk_lists(block_chunk_lists[lists_nr].head[1], chunks, 1);
    else {
        block_nr = page->block_2;

        while (block_nr) {
            codeblock_t *block      = &codeblock[block_nr];
            uint32_t     next_block = block->next_2;

            check_flush_block_2(block);
#ifndef RELEASE_BUILD
            if (block_nr == next_block)
                fatal("Broken 2\n");
#endif
            block_nr = next_block;
        }
    }

    page_store_fast_clear(page);
    if (page->code_present_mask & page->dirty_mask)
        remove_from_evict_list = 1;
    page->code_present_mask &= ~page->dirty_mask;
    page->dirty_mask = 0;

    /* A page with no RAM behind it has no byte masks of its own */
    if (page->mem != page_ff) {
        if (!whole) {
            for (uint64_t d = chunks; d; d &= d - 1) {
                const uint8_t c = (uint8_t) __builtin_ctzll(d);
                if (page->byte_code_present_mask[c] & page->byte_dirty_mask[c])
                    remove_from_evict_list = 0;
                page->byte_code_present_mask[c] &= ~page->byte_dirty_mask[c];
                page->byte_dirty_mask[c] = 0;
            }
        } else {
            for (uint8_t c = 0; c < 64; c++) {
                if (page->byte_code_present_mask[c] & page->byte_dirty_mask[c])
                    remove_from_evict_list = 0;
                page->byte_code_present_mask[c] &= ~page->byte_dirty_mask[c];
                page->byte_dirty_mask[c] = 0;
            }
        }
    }
    if (remove_from_evict_list
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        || (page_nr && page_in_evict_list(page))
#endif
    )
        page_remove_from_evict_list(page);
}

void
codegen_block_init(uint32_t phys_addr)
{
    codeblock_t *block;
    page_t      *page = &pages[phys_addr >> 12];

    if (!page->block)
        mem_flush_write_page(phys_addr, cs + cpu_state.pc);
    block = block_free_list_get();
#ifndef RELEASE_BUILD
    if (!block)
        fatal("codegen_block_init: block_free_list_get() returned NULL\n");
#endif
    block_current = get_block_nr(block);

    block_num                 = BLOCK_HASH(phys_addr, cpu_cur_status);
    codeblock_hash[block_num] = block_current;
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    if (block == block_checked_cooldown_block)
        block_checked_cooldown_block = NULL;
#endif

    block->valid             = 1;
    block->ins               = 0;
    block->smc_strikes        = 0;
    block->smc_cooldown_until = 0;
    block->pc                = cs + cpu_state.pc;
    block->_cs         = cs;
    block->phys        = phys_addr;
    block->dirty_mask  = &page->dirty_mask;
    block_chk_dirty_sync(block);
    block->dirty_mask2 = NULL;
    block->next = block->prev = BLOCK_INVALID;
    block->next_2 = block->prev_2 = BLOCK_INVALID;
    block->page_mask = block->page_mask2 = 0;
    block->flags                         = CODEBLOCK_STATIC_TOP;
    block->status                        = cpu_cur_status;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#endif

    recomp_page = block->phys & ~0xfff;
    codeblock_tree_add(block);
}

static ir_data_t *ir_data;

ir_data_t *
codegen_get_ir_data(void)
{
    return ir_data;
}

void
codegen_block_start_recompile(codeblock_t *block)
{
    page_t *page = &pages[block->phys >> 12];

    if (!page->block)
        mem_flush_write_page(block->phys, cs + cpu_state.pc);

    block_num     = BLOCK_HASH(block->phys, block->status);
    block_current = get_block_nr(block); // block->pnt;

#ifndef RELEASE_BUILD
    if (block->pc != cs + cpu_state.pc || (block->flags & CODEBLOCK_WAS_RECOMPILED))
        fatal("Recompile to used block!\n");
#endif

#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    if (block == block_checked_cooldown_block) {
        block->smc_cooldown_until    = block_checked_cooldown;
        block_checked_cooldown_block = NULL;
    }
    /*Writes leave the dirty bits over a checked block's bytes set. Cleared
      first, as the page of any rewritten block is before it is compiled, so
      that a write the compile pass makes to them is seen as it is for any
      block (codegen_block_end_recompile()). Not for one still on the dirty
      list: the dispatcher flushed its page as for any block there, and a
      flush may evict it from the list.*/
    if (((block->flags & (CODEBLOCK_CHECKED | CODEBLOCK_IN_DIRTY_LIST)) == CODEBLOCK_CHECKED) && block_checked_written(block))
        codegen_check_flush(page, page->dirty_mask, block->phys);
#endif
#if defined(CODEGEN_BACKEND_HAS_ENTRY_CHECK) && (defined(__amd64__) || defined(_M_X64))
    block_version_unchain(block_current);
#endif
    if (block_version_cur[block_current]) {
        block_version_free(block_version_cur[block_current]);
        block_version_cur[block_current] = 0;
    }
    /*Only blocks whose second chunk is in the same page get versions: writes
      to the next page during the compile are not tracked (recomp_page covers
      this page only), and a mapping change there can drop page_mask2.*/
    block_version_start_ok = 0;
    if ((block->flags & CODEBLOCK_BYTE_MASK) && (block->flags & CODEBLOCK_NO_IMMEDIATES) && ((block->pc & 0xfff) < 0xfc0)) {
        block_version_start_exec   = block_version_read_chunk(block->phys, block_version_start_code);
        block_version_start_phys_2 = block->phys + 0x40;
        block_version_start_exec_2 = block_version_read_chunk(block_version_start_phys_2, &block_version_start_code[64]);
        block_version_start_cs     = CS;
        block_version_start_ok     = (block_version_start_exec != NULL);
    }
    if (block->head_mem_block) {
        codegen_allocator_free(block->head_mem_block);
        block->head_mem_block = NULL;
    }
    block->head_mem_block = codegen_allocator_allocate(NULL, block_current);
    block->data           = codeblock_allocator_get_ptr(block->head_mem_block);

    /* The NOTFLAT bits stay as the block was marked: a visit with a segment
       flat may compile a block marked with it not flat, and narrowing the
       bits would leave every later non-flat visit a new block. */
    block->status = (cpu_cur_status & ~CPU_STATUS_MASK) | (block->status & CPU_STATUS_MASK);
    block->used   = 1; /* new: not the next thing the eviction sweep takes */
    block->runs_left = SMC_THRASH_RUN_MASK; /* not yet run from block->data */

    block->page_mask = block->page_mask2 = 0;
    block->ins                           = 0;

    cpu_block_end = 0;

    codegen_block_cycles = 0;
    codegen_timing_block_start();

    recomp_page = block->phys & ~0xfff;

    codegen_flags_changed = 0;
    codegen_flags_known_reset();
    codegen_fpu_entered   = 0;
    codegen_fpu_es_check  = 0;
    codegen_mmx_entered   = 0;
    codegen_in_place_end  = 0;
    codegen_fpu_class_dirty = 0;
    codegen_fpu_rc_modified = 0;
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    codegen_block_direct_ok  = 1;
    codegen_block_entry_npxc = cpu_state.npxc & 0x0f00;
#endif

    codegen_fpu_loaded_iq[0] = codegen_fpu_loaded_iq[1] = codegen_fpu_loaded_iq[2] = codegen_fpu_loaded_iq[3] = codegen_fpu_loaded_iq[4] = codegen_fpu_loaded_iq[5] = codegen_fpu_loaded_iq[6] = codegen_fpu_loaded_iq[7] = 0;

    cpu_state.seg_ds.checked = cpu_state.seg_es.checked = cpu_state.seg_fs.checked = cpu_state.seg_gs.checked = (cr0 & 1) ? 0 : 1;

    block->TOP = cpu_state.TOP & 7;
    block->flags |= CODEBLOCK_WAS_RECOMPILED;
    codegen_page2_walked     = 0;
    codegen_fetch_walk_off   = 0;
    codegen_fetch_walk_defer = 0;

    codegen_flat_ds = !(block->status & CPU_STATUS_NOTFLATDS);
    codegen_flat_ss = !(block->status & CPU_STATUS_NOTFLATSS);
    codegen_flat_es = !(block->status & CPU_STATUS_NOTFLATES);
    codegen_wide_ds = (block->status & CPU_STATUS_NOTWIDEDS) ? 0 : ((block->status & CPU_STATUS_NOTWIDE0DS) ? 1 : 2);
    codegen_wide_ss = (block->status & CPU_STATUS_NOTWIDESS) ? 0 : ((block->status & CPU_STATUS_NOTWIDE0SS) ? 1 : 2);
    codegen_v86_64k = (block->status & CPU_STATUS_V86) && !(block->status & CPU_STATUS_NOT64K);

    if (block->flags & CODEBLOCK_BYTE_MASK) {
        block->dirty_mask  = &page->byte_dirty_mask[(block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK];
        block_chk_dirty_sync(block);
        block->dirty_mask2 = NULL;
    }
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
    link_slots_clear(block);
#endif

    ir_data        = codegen_ir_init();
    ir_data->block = block;
    codegen_reg_reset();
    codegen_accumulate_reset();
    codegen_generate_reset();
}

void
codegen_block_remove(void)
{
    codeblock_t *block = &codeblock[block_current];

    delete_block(block);

    recomp_page = -1;
}

void
codegen_block_generate_end_mask_recompile(void)
{
    codeblock_t *block = &codeblock[block_current];
    page_t      *p;
    /*Writes do not mark a block whose current code is a version with the
      entry check: that compares its bytes on every entry instead*/
    const int untracked = block_version_cur[block_current] && block_versions[block_version_cur[block_current]].checked;

    p = &pages[block->phys >> 12];
    page_store_fast_clear(p);
    if (block->flags & CODEBLOCK_BYTE_MASK) {
        int offset = (block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;

#if defined(CODEGEN_BACKEND_HAS_ENTRY_CHECK) && (defined(__amd64__) || defined(_M_X64))
        if (!untracked)
            p->byte_code_present_mask[offset] |= block->page_mask;
#else
        /*Marked as code either way: devices that write RAM directly mark
          only bytes marked as code (mem_phys_has_code())*/
        p->byte_code_present_mask[offset] |= block->page_mask;
#endif
        block->dirty_mask = untracked ? &block_untracked_mask : &p->byte_dirty_mask[offset];
        block_chk_dirty_sync(block);
    } else {
        p->code_present_mask |= block->page_mask;
        mem_page_mark_code(block->phys >> 12);
    }

    if ((*(block->dirty_mask) & block->page_mask) && !page_in_evict_list(p))
        page_add_to_evict_list(p);

    block->phys_2 = -1;
    block->next_2 = block->prev_2 = BLOCK_INVALID;
    if (block->page_mask2) {
        /*The second chunk or page is the one the lookup checks
          (386_dynarec.c): the next 64 bytes of a byte-mask block, else the
          next page. Not codegen_endpc, which guesses where the last
          instruction ends from where it starts: one of 11 bytes or more
          marks bytes past the guess, in a chunk or page it doesn't name.*/
        uint32_t pc_2 = block->pc + ((block->flags & CODEBLOCK_BYTE_MASK) ? 0x40 : 0x400);

        block->phys_2 = get_phys_noabrt(pc_2);
        if (block->phys_2 != -1) {
            page_t *page_2 = &pages[block->phys_2 >> 12];

            page_store_fast_clear(page_2);
            if (block->flags & CODEBLOCK_BYTE_MASK) {
                int offset = (block->phys_2 >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;

#if defined(CODEGEN_BACKEND_HAS_ENTRY_CHECK) && (defined(__amd64__) || defined(_M_X64))
                if (!untracked)
                    page_2->byte_code_present_mask[offset] |= block->page_mask2;
#else
                page_2->byte_code_present_mask[offset] |= block->page_mask2;
#endif
                block->dirty_mask2 = untracked ? &block_untracked_mask : &page_2->byte_dirty_mask[offset];
            } else {
                page_2->code_present_mask |= block->page_mask2;
                mem_page_mark_code(block->phys_2 >> 12);
                block->dirty_mask2 = &page_2->dirty_mask;
            }
            if (((*block->dirty_mask2) & block->page_mask2) && !page_in_evict_list(page_2))
                page_add_to_evict_list(page_2);

            if (!pages[block->phys_2 >> 12].block_2)
                mem_flush_write_page(block->phys_2, pc_2);

#ifndef RELEASE_BUILD
            if (!block->page_mask2)
                fatal("!page_mask2\n");
            if (block->next_2) {
                if (!codeblock[block->next_2].valid)
                    fatal("!block->next_2->valid %p\n", (void *) &codeblock[block->next_2]);
            }
#endif
        } else {
            /*Second page not present. page_mask2 is most likely set only because
              the recompiler didn't know how long the last instruction was, so
              clear it*/
            block->page_mask2 = 0;
        }
    }

    recomp_page = -1;
}

void
codegen_block_generate_end_mask_mark(void)
{
    codeblock_t *block = &codeblock[block_current];
    uint32_t     start_pc;
    uint32_t     end_pc;
    page_t      *p;

#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_BYTE_MASK)
        fatal("codegen_block_generate_end_mask2() - BYTE_MASK\n");
#endif

    block->page_mask = 0;
    start_pc         = (block->pc & 0xfff) & ~63;
    if ((block->pc ^ codegen_endpc) & ~0xfff)
        end_pc = 0xfff & ~63;
    else
        end_pc = (codegen_endpc & 0xfff) & ~63;
    if (end_pc < start_pc)
        end_pc = 0xfff;
    start_pc >>= PAGE_MASK_SHIFT;
    end_pc >>= PAGE_MASK_SHIFT;

    for (; start_pc <= end_pc; start_pc++) {
        block->page_mask |= ((uint64_t) 1 << start_pc);
    }

    p = &pages[block->phys >> 12];
    page_store_fast_clear(p);
    p->code_present_mask |= block->page_mask;
    mem_page_mark_code(block->phys >> 12);
    if ((p->dirty_mask & block->page_mask) && !page_in_evict_list(p))
        page_add_to_evict_list(p);

    block->phys_2     = -1;
    block->page_mask2 = 0;
    block->next_2 = block->prev_2 = BLOCK_INVALID;
    if ((block->pc ^ codegen_endpc) & ~0xfff) {
        block->phys_2 = get_phys_noabrt(codegen_endpc);
        if (block->phys_2 != -1) {
            page_t *page_2 = &pages[block->phys_2 >> 12];

            start_pc = 0;
            end_pc   = (codegen_endpc & 0xfff) >> PAGE_MASK_SHIFT;
            for (; start_pc <= end_pc; start_pc++)
                block->page_mask2 |= ((uint64_t) 1 << start_pc);

            page_store_fast_clear(page_2);
            page_2->code_present_mask |= block->page_mask2;
            mem_page_mark_code(block->phys_2 >> 12);
            if ((page_2->dirty_mask & block->page_mask2) && !page_in_evict_list(page_2))
                page_add_to_evict_list(page_2);

            if (!pages[block->phys_2 >> 12].block_2)
                mem_flush_write_page(block->phys_2, codegen_endpc);

#ifndef RELEASE_BUILD
            if (!block->page_mask2)
                fatal("!page_mask2\n");
            if (block->next_2) {
                if (!codeblock[block->next_2].valid)
                    fatal("!block->next_2->valid %p\n", (void *) &codeblock[block->next_2]);
            }
#endif
            block->dirty_mask2 = &page_2->dirty_mask;
        } else {
            /*Second page not present. page_mask2 is most likely set only because
              the recompiler didn't know how long the last instruction was, so
              clear it*/
            block->page_mask2 = 0;
        }
    }

    recomp_page = -1;
}

void
codegen_block_end(void)
{
    codeblock_t *block = &codeblock[block_current];

    codegen_block_generate_end_mask_mark();
    add_to_block_list(block);
}

#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
/*A checked block's compile records its version before the code is
  generated, for the entry check to compare with, on the terms any version is
  recorded on: the bytes and mapping as at the start of the compile, if they
  are the same now and none of its code bytes is dirty. Its dirty pointers
  are already the untracked ones here, so the bits are read from the page,
  whose two chunks hold both of the block's (codegen_block_start_recompile()
  cleared them).*/
static void
block_version_checked_start(codeblock_t *block, uint64_t page_mask2_compiled)
{
    const uint64_t *dirty = &pages[block->phys >> 12].byte_dirty_mask[(block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK];
    block_version_t *v;
    uint16_t         nr;

    if (!block_version_start_ok || (block->page_mask2 != page_mask2_compiled) ||
        (dirty[0] & block->page_mask) || (block->page_mask2 && (dirty[1] & block->page_mask2)) ||
        !block_version_chunk_matches(block->phys, block_version_start_exec, block->page_mask, block_version_start_code) ||
        (block->page_mask2 &&
         ((block->phys_2 != block_version_start_phys_2) ||
          !block_version_chunk_matches(block->phys_2, block_version_start_exec_2, block->page_mask2, &block_version_start_code[64]))))
        return;
    nr = block_version_alloc();
    if (!nr)
        return;
    v                 = &block_versions[nr];
    v->exec           = block_version_start_exec;
    v->exec_2         = block->page_mask2 ? block_version_start_exec_2 : NULL;
    memcpy(v->code, block_version_start_code, sizeof(v->code));
    v->cs_sel         = block_version_start_cs;
    v->head_mem_block = block->head_mem_block;
    v->page_mask      = block->page_mask;
    v->page_mask2     = block->page_mask2;
    v->phys_2         = block->phys_2;
    v->owner          = get_block_nr(block);
    v->status         = block->status;
    v->TOP            = block->TOP;
    v->checked        = 1;
    block_version_chk_fill(v);

    codegen_entry_check.dirty         = dirty;
    codegen_entry_check.dirty_bits[0] = block->page_mask;
    codegen_entry_check.dirty_bits[1] = block->page_mask2;
    codegen_entry_check.exec_slot = &_mem_exec[block->phys >> MEM_GRANULARITY_BITS];
    codegen_entry_check.exec      = v->exec;
    codegen_entry_check.offset    = (block->phys & MEM_GRANULARITY_MASK) & ~0x3f;
    codegen_entry_check.word      = v->chk_word;
    codegen_entry_check.chk       = v->chk;
    codegen_entry_check.nr        = v->chk_nr;
#    if defined(__amd64__) || defined(_M_X64)
    memset(v->chk_miss_jmp, 0, sizeof(v->chk_miss_jmp));
    v->chk_chain_entry                  = NULL;
    v->chain_next                       = 0;
    codegen_entry_check.miss_jmps       = v->chk_miss_jmp;
    codegen_entry_check.chain_entry_out = &v->chk_chain_entry;
#    endif
    block_version_checked_nr      = nr;
}

#    if defined(__amd64__) || defined(_M_X64)
static void
block_version_set_miss_target(block_version_t *v, const void *dest)
{
    for (int n = 0; n < v->chk_nr; n++) {
        if (!v->chk_miss_jmp[n])
            continue;
        const intptr_t disp = (intptr_t) dest - ((intptr_t) v->chk_miss_jmp[n] + 4);
        const int32_t  d32  = (int32_t) disp;
        if (disp == (intptr_t) d32)
            memcpy(v->chk_miss_jmp[n], &d32, sizeof(d32));
        else
            direct_patch_rel32((uint8_t *) v->chk_miss_jmp[n], codegen_exit_rout);
    }
}

static void
block_version_unchain(uint32_t block_nr)
{
    uint16_t cur_nr = block_version_cur[block_nr];
    if (!cur_nr)
        return;

    block_version_t *cur = &block_versions[cur_nr];
    uint16_t         sib = cur->chain_next;
    if (!sib)
        return;

    block_version_set_miss_target(cur, codegen_exit_rout);
    cur->chain_next = 0;
    while (sib) {
        block_version_t *sv   = &block_versions[sib];
        uint16_t         next = sv->chain_next;

        block_version_set_miss_target(sv, codegen_exit_rout);
        sv->chain_next               = 0;
        sv->state                    = BLOCK_VERSION_KEPT;
        sv->next                     = block_version_kept[block_nr];
        block_version_kept[block_nr] = sib;
        sib                          = next;
    }
    block_version_owner_sync(block_nr);
}

static void
page_recompute_byte_code_mask(page_t *page, int offset)
{
    if (!page || (page->mem == page_ff) || !page->byte_masks_own)
        return;

    uint64_t mask = 0;
    for (uint32_t b = page->block; b; b = codeblock[b].next) {
        const codeblock_t *cb = &codeblock[b];
        if ((cb->flags & CODEBLOCK_BYTE_MASK) && (cb->dirty_mask != &block_untracked_mask) &&
            (((cb->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK) == (uint32_t) offset))
            mask |= cb->page_mask;
    }
    for (uint32_t b = page->block_2; b; b = codeblock[b].next_2) {
        const codeblock_t *cb = &codeblock[b];
        if ((cb->flags & CODEBLOCK_BYTE_MASK) && (cb->dirty_mask2 != &block_untracked_mask) &&
            (((cb->phys_2 >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK) == (uint32_t) offset))
            mask |= cb->page_mask2;
    }
    page->byte_code_present_mask[offset] = mask;
    page_store_fast_clear(page);
}

static void
block_version_chain_build(codeblock_t *block)
{
    const uint32_t block_nr = get_block_nr(block);
    const uint16_t cur_nr   = block_version_cur[block_nr];

    if (!cur_nr)
        return;

    block_version_t *cur = &block_versions[cur_nr];
    if (!cur->checked || !cur->chk_nr)
        return;

    block_version_set_miss_target(cur, codegen_exit_rout);
    cur->chain_next = 0;

    block_version_t *prev  = cur;
    int              count = 1;
    uint16_t        *link  = &block_version_kept[block_nr];

    while (*link && (count < BLOCK_VERSION_CHAIN_MAX)) {
        const uint16_t   sib_nr = *link;
        block_version_t *sib    = &block_versions[sib_nr];

        if (!sib->checked || !sib->head_mem_block || !sib->chk_nr ||
            (sib->cs_sel != cur->cs_sel) || (sib->status != cur->status) || (sib->exec != cur->exec) ||
            ((sib->flags & CODEBLOCK_STATIC_TOP) != (cur->flags & CODEBLOCK_STATIC_TOP)) ||
            ((sib->flags & CODEBLOCK_STATIC_TOP) && (sib->TOP != cur->TOP))) {
            link = &sib->next;
            continue;
        }

        uint8_t *sib_entry = sib->chk_chain_entry
            ? sib->chk_chain_entry
            : (codeblock_allocator_get_ptr(sib->head_mem_block) + BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET);
        const intptr_t disp = (intptr_t) sib_entry - ((intptr_t) prev->chk_miss_jmp[0] + 4);
        if (disp != (intptr_t) (int32_t) disp) {
            link = &sib->next;
            continue;
        }

        *link           = sib->next;
        sib->next       = 0;
        sib->chain_next = 0;
        sib->state      = BLOCK_VERSION_CHAINED;
        prev->chain_next = sib_nr;
        block_version_set_miss_target(prev, sib_entry);
        block_version_set_miss_target(sib, codegen_exit_rout);
#        ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        direct_version_restore_edges(block, sib, 1);
#        endif
        prev = sib;
        count++;
    }
    block_version_owner_sync(block_nr);
}
#    endif
#endif

void
codegen_block_end_recompile(codeblock_t *block)
{
    uint64_t page_mask2_compiled = block->page_mask2;
    int      drain_from;

    codegen_accumulate_record(ACC_END, 0, 0, 0, 0, 0);
    drain_from = codegen_block_cycles;
    codegen_timing_block_end();
    codegen_exit_end_charge_apply(ir_data, codegen_block_cycles - drain_from);
    codegen_accumulate_timing(ir_data);

    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        block_dirty_list_remove(block);
    else
        remove_from_block_list(block, block->pc);
    block->next = block->prev = BLOCK_INVALID;
    block->next_2 = block->prev_2 = BLOCK_INVALID;
    codegen_block_generate_end_mask_recompile();
#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    block_version_checked_nr = 0;
    if (block->flags & CODEBLOCK_CHECKED) {
        /*Without a version its code has nothing to compare with and stays
          marked by writes, as codegen_block_generate_end_mask_recompile()
          left it*/
        block_version_checked_start(block, page_mask2_compiled);
        if (block_version_checked_nr) {
            block->dirty_mask = &block_untracked_mask;
            block_chk_dirty_sync(block);
            if (block->dirty_mask2)
                block->dirty_mask2 = &block_untracked_mask;
        }
    }
#endif
    add_to_block_list(block);

    if (!(block->flags & CODEBLOCK_HAS_FPU))
        block->flags &= ~CODEBLOCK_STATIC_TOP;

    /*The unrolled branch falls through when taken. Only its not-taken
      exit owes the drain and the branch credit.*/
    if (!codegen_ir_unrolling())
        codegen_accumulate_flush(ir_data);
    codegen_ir_compile(ir_data, block);
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#endif

#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    if (block_version_checked_nr) {
        block_version_t *v = &block_versions[block_version_checked_nr];

        codegen_entry_check.nr                  = 0;
#    if defined(__amd64__) || defined(_M_X64)
        codegen_entry_check.miss_jmps       = NULL;
        codegen_entry_check.chain_entry_out = NULL;
#    endif
        v->flags                                = block->flags & (CODEBLOCK_HAS_FPU | CODEBLOCK_STATIC_TOP | CODEBLOCK_KILLS_ALL_FLAGS);
        v->state                                = BLOCK_VERSION_CURRENT;
        block_version_cur[get_block_nr(block)] = block_version_checked_nr;
#    if defined(__amd64__) || defined(_M_X64)
        page_recompute_byte_code_mask(&pages[block->phys >> 12],
                                      (block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK);
        if (block->page_mask2 && (block->phys_2 != -1))
            page_recompute_byte_code_mask(&pages[block->phys_2 >> 12],
                                          (block->phys_2 >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK);
        block_version_chain_build(block);
#    endif
        return;
    }
#endif

    /*Record what this version was compiled from, so it can be kept when the
      guest rewrites the block: the bytes and mappings as at the start of the
      compile, if they are the same now and none of its code bytes is dirty
      (the block may have rewritten them as it ran here).*/
    if (block_version_start_ok && (block->page_mask2 == page_mask2_compiled) &&
        (block->flags & CODEBLOCK_BYTE_MASK) && (block->flags & CODEBLOCK_NO_IMMEDIATES) &&
        !(*block->dirty_mask & block->page_mask) &&
        !(block->page_mask2 && (*block->dirty_mask2 & block->page_mask2))) {
        uint16_t nr = block_version_alloc();

        if (nr) {
            block_version_t *v = &block_versions[nr];

            v->exec   = block_version_start_exec;
            v->exec_2 = block->page_mask2 ? block_version_start_exec_2 : NULL;
            memcpy(v->code, block_version_start_code, sizeof(v->code));
            if (block_version_chunk_matches(block->phys, v->exec, block->page_mask, v->code) &&
                (!block->page_mask2 ||
                 ((block->phys_2 == block_version_start_phys_2) &&
                  block_version_chunk_matches(block->phys_2, v->exec_2, block->page_mask2, &v->code[64])))) {
                v->cs_sel                             = block_version_start_cs;
                v->head_mem_block                     = block->head_mem_block;
                v->page_mask                          = block->page_mask;
                v->page_mask2                         = block->page_mask2;
                v->phys_2                             = block->phys_2;
                v->owner                              = get_block_nr(block);
                v->status                             = block->status;
                v->flags                              = block->flags & (CODEBLOCK_HAS_FPU | CODEBLOCK_STATIC_TOP | CODEBLOCK_KILLS_ALL_FLAGS);
                v->TOP                                = block->TOP;
                v->checked                            = 0;
                v->state                              = BLOCK_VERSION_CURRENT;
                block_version_cur[get_block_nr(block)] = nr;
            } else
                block_version_free(nr);
        }
    }
}

/*Put back a kept version of a block in the dirty list whose code bytes are in
  guest memory again. Returns 1 if the block now holds compiled code.*/
int
codegen_block_restore_version(codeblock_t *block)
{
    uint32_t  block_nr = get_block_nr(block);
    uint16_t *link     = &block_version_kept[block_nr];
    page_t   *page     = &pages[block->phys >> 12];

    while (*link) {
        uint16_t         nr = *link;
        block_version_t *v  = &block_versions[nr];

        if ((v->cs_sel != CS) || ((v->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) ||
            ((v->status & cpu_cur_status & CPU_STATUS_MASK) != (cpu_cur_status & CPU_STATUS_MASK)) ||
            ((v->flags & CODEBLOCK_STATIC_TOP) && (v->TOP != (cpu_state.TOP & 7))) ||
            !block_version_chunk_matches(block->phys, v->exec, v->page_mask, v->code)) {
            link = &v->next;
            continue;
        }
        if (v->page_mask2 && ((v->phys_2 != (block->phys + 0x40)) ||
                              !block_version_chunk_matches(v->phys_2, v->exec_2, v->page_mask2, &v->code[64]))) {
            link = &v->next;
            continue;
        }

        /*Match: it becomes the block's current code, as a compile would*/
        *link                       = v->next;
        v->next                     = 0;
        v->state                    = BLOCK_VERSION_CURRENT;
        block_version_cur[block_nr] = nr;

        if (!page->block)
            mem_flush_write_page(block->phys, cs + cpu_state.pc);
        block_current = block_nr;
        block_dirty_list_remove(block);
        block->next = block->prev = BLOCK_INVALID;
        block->next_2 = block->prev_2 = BLOCK_INVALID;

        block->head_mem_block = v->head_mem_block;
        block->data           = codeblock_allocator_get_ptr(v->head_mem_block);
        block->page_mask      = v->page_mask;
        block->page_mask2     = v->page_mask2;
        block->status         = v->status;
        block->TOP            = v->TOP;
        block->dirty_mask     = &page->byte_dirty_mask[(block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK];
        block_chk_dirty_sync(block);
        block->dirty_mask2    = NULL;
        block->flags          = (block->flags & ~(CODEBLOCK_HAS_FPU | CODEBLOCK_STATIC_TOP | CODEBLOCK_KILLS_ALL_FLAGS)) | v->flags | CODEBLOCK_WAS_RECOMPILED;
        /* Restoring a kept version is cheap (a few memcmp calls), unlike a
           real recompile: do not let it count as an SMC-thrash strike if
           it gets invalidated again before being run often from block->data. */
        block->runs_left      = 0;
        codegen_block_generate_end_mask_recompile();
        add_to_block_list(block);
        block_version_owner_sync(block_nr);
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        codegen_link_block_changed(block);
#endif
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        direct_version_restore_edges(block, v, 0);
#endif
        return 1;
    }
    return 0;
}

#ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
/*Keep a checked block's current version, newest first, and no more than
  BLOCK_VERSION_PER_BLOCK, as invalidate_block() keeps it*/
static void
block_version_keep_current(codeblock_t *block)
{
    uint32_t block_nr = get_block_nr(block);
#    if defined(__amd64__) || defined(_M_X64)
    block_version_unchain(block_nr);
#    endif
    uint16_t cur      = block_version_cur[block_nr];

    if (cur) {
        int      c = 1;
        uint16_t nr;

        block_versions[cur].state    = BLOCK_VERSION_KEPT;
        block_versions[cur].next     = block_version_kept[block_nr];
        block_version_kept[block_nr] = cur;
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        direct_version_save_edges(block, &block_versions[cur]);
#    endif
        for (nr = cur; block_versions[nr].next; nr = block_versions[nr].next) {
            if (++c > BLOCK_VERSION_PER_BLOCK) {
                uint16_t oldest             = block_versions[nr].next;
                block_versions[nr].next     = 0;
                block_versions[oldest].next = 0;
                block_version_free(oldest);
                break;
            }
        }
        block_version_cur[block_nr] = 0;
    } else if (block->head_mem_block)
        codegen_allocator_free_version(block->head_mem_block);
    block->head_mem_block = NULL;
    block_version_owner_sync(block_nr);
}

/*Put back the kept version of a checked block whose bytes are in guest
  memory, on the terms and from the versions codegen_block_restore_version()
  puts one back from: one compiled before the block was checked has no entry
  check and is marked by writes again. Returns 1 if one was.*/
static int
block_version_put_back(codeblock_t *block)
{
    uint32_t  block_nr = get_block_nr(block);
    uint16_t *link     = &block_version_kept[block_nr];
    page_t   *page     = &pages[block->phys >> 12];

    while (*link) {
        uint16_t         nr = *link;
        block_version_t *v  = &block_versions[nr];

        if (
#    if defined(__amd64__) || defined(_M_X64)
            !v->checked ||
#    endif
            (v->cs_sel != CS) || ((v->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) ||
            ((v->status & cpu_cur_status & CPU_STATUS_MASK) != (cpu_cur_status & CPU_STATUS_MASK)) ||
            ((v->flags & CODEBLOCK_STATIC_TOP) && (v->TOP != (cpu_state.TOP & 7))) ||
            !block_version_chunk_matches(block->phys, v->exec, v->page_mask, v->code)) {
            link = &v->next;
            continue;
        }
        if (v->page_mask2 && ((v->phys_2 != (block->phys + 0x40)) ||
                              !block_version_chunk_matches(v->phys_2, v->exec_2, v->page_mask2, &v->code[64]))) {
            link = &v->next;
            continue;
        }

        *link                       = v->next;
        v->next                     = 0;
        v->state                    = BLOCK_VERSION_CURRENT;
        block_version_cur[block_nr] = nr;

        block_current = block_nr;
        remove_from_block_list(block, block->pc);
        if (!page->block)
            mem_flush_write_page(block->phys, cs + cpu_state.pc);
        block->next = block->prev = BLOCK_INVALID;
        block->next_2 = block->prev_2 = BLOCK_INVALID;

        block->head_mem_block = v->head_mem_block;
        block->data           = codeblock_allocator_get_ptr(v->head_mem_block);
        block->page_mask      = v->page_mask;
        block->page_mask2     = v->page_mask2;
        block->status         = v->status;
        block->TOP            = v->TOP;
        block->dirty_mask2    = NULL;
        block->flags          = (block->flags & ~(CODEBLOCK_HAS_FPU | CODEBLOCK_STATIC_TOP | CODEBLOCK_KILLS_ALL_FLAGS)) | v->flags | CODEBLOCK_WAS_RECOMPILED;
        block->runs_left      = 0;
        if (block == block_checked_cooldown_block) {
            block->smc_cooldown_until    = block_checked_cooldown;
            block_checked_cooldown_block = NULL;
        }
        codegen_block_generate_end_mask_recompile();
        add_to_block_list(block);
        block_version_owner_sync(block_nr);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        codegen_link_block_changed(block);
#    endif
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        direct_version_restore_edges(block, v, 0);
#    endif
#    if defined(__amd64__) || defined(_M_X64)
        if (v->checked) {
            page_recompute_byte_code_mask(&pages[block->phys >> 12],
                                          (block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK);
            if (block->page_mask2 && (block->phys_2 != -1))
                page_recompute_byte_code_mask(&pages[block->phys_2 >> 12],
                                              (block->phys_2 >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK);
            block_version_chain_build(block);
        }
#    endif
        return 1;
    }
    return 0;
}

/*A checked block whose bytes were written, as invalidate_block() handles a
  block marked by writes, but not put on the dirty list, whose evictions would
  take its mode and its versions with it: the strike counted and its current
  version kept, leaving it without code. Its next entry
  (codegen_block_check()) puts back the kept version compiled from the bytes
  there now or compiles it again where it is, as the loop does with a block
  on the dirty list. The cooldown the strike sets on the block the loop is
  entering starts with that, as the loop tests the cooldown before
  invalidate_block() sets it.*/
static void
block_checked_invalidate(codeblock_t *block)
{
    uint64_t cooldown = block->smc_cooldown_until;

    if (block->runs_left) {
        if (block->smc_strikes < SMC_THRASH_MAX_STRIKES)
            block->smc_strikes++;
        if (block->smc_strikes >= SMC_THRASH_STRIKE_THRESHOLD)
            cooldown = tsc + ((uint64_t) SMC_THRASH_BASE_COOLDOWN << (block->smc_strikes - SMC_THRASH_STRIKE_THRESHOLD));
    } else
        block->smc_strikes = 0;
    if (block == block_checked_entering) {
        block_checked_cooldown_block = block;
        block_checked_cooldown       = cooldown;
    } else
        block->smc_cooldown_until = cooldown;
    /*Off its page lists, as invalidate_block() takes a block off them: the
      put back or the compile lists it again*/
    remove_from_block_list(block, block->pc);
    block_version_keep_current(block);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    link_slots_clear(block);
#    endif
    /*Without code its next entry has to reach codegen_block_check(): the
      dirty bits the flush clears would let the loop run it*/
    block->dirty_mask = &block_untracked_mask;
    block_chk_dirty_sync(block);
    if (block->dirty_mask2)
        block->dirty_mask2 = &block_untracked_mask;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#    endif
}

/*A checked block left to be compiled again, not compiled yet: its page
  flushed first if its bytes were written again, as the loop flushes the page
  of a block on the dirty list, then the kept version compiled from the bytes
  there now put back, as codegen_block_restore_version() puts one back.
  Returns 1 if one was.*/
int
codegen_block_put_back(codeblock_t *block)
{
    if (block_checked_written(block))
        codegen_check_flush(&pages[block->phys >> 12], pages[block->phys >> 12].dirty_mask, block->phys);
    return block_version_put_back(block);
}

/*A checked block about to run. Unless its current code is marked by writes,
  the bytes its current version was compiled from are compared with guest
  memory, through the mapping they were compiled under, as its code does on a
  linked entry; code marked by writes is told by its dirty bits only. If they
  are the same and none was written since, it runs.
  Otherwise it is handled as the loop handles a block marked by writes and
  written, or left without code since: in its SMC cooldown it is interpreted
  as it is (returns -1); otherwise its page is flushed, which invalidates it
  (block_checked_invalidate()), and it gets the kept version compiled from the
  bytes there now (returns 1: it runs as the loop runs a block it put back,
  without the tests before) or is compiled again where it is.*/
int
codegen_block_check(codeblock_t *block)
{
    const uint16_t cur     = block_version_cur[get_block_nr(block)];
    const uint8_t *exec    = _mem_exec[block->phys >> MEM_GRANULARITY_BITS];
    const int      written = block_checked_written(block);
    int            same    = 0;

    /*Current code marked by writes (a version compiled before the block was
      checked): only its dirty bits tell, as for any block marked by writes*/
    if (block->dirty_mask != &block_untracked_mask)
        same = 1;
    else if (cur && (exec == block_versions[cur].exec)) {
        const uint8_t *code = &exec[(block->phys & MEM_GRANULARITY_MASK) & ~0x3f];
        uint16_t       vnr  = cur;

        while (vnr) {
            const block_version_t *v = &block_versions[vnr];
            int                    c;

            if (v->exec == exec) {
                for (c = 0; c < v->chk_nr; c++) {
                    uint64_t word;

                    memcpy(&word, &code[v->chk_word[c] * 8], sizeof(word));
                    if ((word ^ v->chk[c * 2]) & v->chk[c * 2 + 1])
                        break;
                }
                if (c == v->chk_nr) {
                    same = 1;
                    break;
                }
            }
#    if defined(__amd64__) || defined(_M_X64)
            vnr = v->chain_next;
#    else
            vnr = 0;
#    endif
        }
    }
#    if defined(__amd64__) || defined(_M_X64)
    if (same && ((block->dirty_mask == &block_untracked_mask) || !written))
        return 0;
#    else
    if (same && !written)
        return 0;
#    endif
    if (block->smc_cooldown_until > tsc)
        return -1;

    block_checked_entering = block;
    if (written)
        codegen_check_flush(&pages[block->phys >> 12], pages[block->phys >> 12].dirty_mask, block->phys);
    /*Not written, but not the bytes it was compiled from (another mapping)*/
    if (block->head_mem_block)
        block_checked_invalidate(block);
    block_checked_entering = NULL;
    if (block_version_put_back(block))
        return 1;
    block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#    endif
    return 0;
}
#endif

/*Called in the compile pass after an instruction at linear addr is compiled
  and before it runs. The bytes the compiler read must be the start snapshot,
  fetched through the memory it was taken from; else the version is not
  recorded. A write that leaves no dirty bits and is undone before the end of
  the compile is only seen here.*/
void
codegen_block_version_check_ins(uint32_t addr)
{
    const codeblock_t *block = &codeblock[block_current];
    const uint8_t     *fetch;
    uint32_t           offset;
    uint32_t           end;

    if (!block_version_start_ok)
        return;

    offset = addr - (block->pc & ~0x3f);
    if (((addr >> 12) != pccache) || (offset >= 128)) {
        block_version_start_ok = 0;
        return;
    }
    fetch = (const uint8_t *) ((((uintptr_t) &pccache2[addr]) & 0x00000000ffffffffULL) | (((uintptr_t) &pccache2[0]) & 0xffffffff00000000ULL));
    if (fetch != &block_version_start_exec[((block->phys & MEM_GRANULARITY_MASK) & ~0x3f) + offset]) {
        block_version_start_ok = 0;
        return;
    }
    /*To the end of the snapshot: the decoders take any number of prefixes,
      so an instruction is not bounded at 15 bytes here*/
    if (memcmp(fetch, &block_version_start_code[offset], 128 - offset)) {
        block_version_start_ok = 0;
        return;
    }
    /*And it must end inside the snapshot: after its prefixes come at most 0F,
      a second opcode byte, ModR/M, SIB, disp32 and imm32*/
    for (end = offset; end < 128; end++) {
        switch (block_version_start_code[end]) {
            case 0x26: case 0x2e: case 0x36: case 0x3e: case 0x64: case 0x65:
            case 0x66: case 0x67: case 0xf0: case 0xf2: case 0xf3:
                continue;
            default:
                break;
        }
        break;
    }
    if ((end + 12) > 128)
        block_version_start_ok = 0;
}

void
codegen_flush(void)
{
    /*A TLB flush ends get_phys()'s cached translation, as it ends the fetch
      cache: the next block lookup translates again, and its walk sets the
      Accessed bits the fetch would. A real entry is page aligned, so this
      tag never hits, there or in the link routines' compare.*/
    get_phys_phys = 0xffffffff;
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    cpu_direct_break();
    codegen_direct_unlink_cross_page();
#endif
}

int      codegen_page2_walked;
int      codegen_fetch_walk_off;
int      codegen_fetch_walk_defer;
uint32_t codegen_fetch_walk_deferred;

/*Compiled code fetches nothing: the walk of the second page the
  interpreter's fetch would make at this point, every time the block gets
  here. A full barrier, so it is safe inside a handler (the temporaries are
  written back), and its exit takes the #PF from this instruction's oldpc.
  The cycles it may leave with are stamped on it (uop_alloc)*/
void
codegen_fetch_walk(uint32_t addr)
{
    ir_data_t *ir = codegen_get_ir_data();

    codegen_page2_walked = 1;
    /*A displacement whose walk is made later (codegen_skip, codegen.c's
      codegen_generate_ea), linear 0 as any other address*/
    if (codegen_fetch_walk_defer) {
        codegen_fetch_walk_deferred = addr | 1;
        return;
    }
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_CALL_INSTRUCTION_FUNC(ir, dynarec_fetch_walk, addr);
}

void
codegen_mark_code_present_multibyte(codeblock_t *block, uint32_t start_pc, int len)
{
    if (len) {
        uint32_t end_pc = start_pc + (len - 1);

        if (block->flags & CODEBLOCK_BYTE_MASK) {
            uint32_t start_pc_masked = start_pc & PAGE_MASK_MASK;
            uint32_t end_pc_masked   = end_pc & PAGE_MASK_MASK;

            if ((start_pc ^ block->pc) & ~0x3f) /*Starts in second page*/
            {
                for (; start_pc_masked <= end_pc_masked; start_pc_masked++)
                    block->page_mask2 |= ((uint64_t) 1 << start_pc_masked);
            } else if (((start_pc + (len - 1)) ^ block->pc) & ~0x3f) /*Crosses both pages*/
            {
                for (; start_pc_masked <= 63; start_pc_masked++)
                    block->page_mask |= ((uint64_t) 1 << start_pc_masked);
                for (start_pc_masked = 0; start_pc_masked <= end_pc_masked; start_pc_masked++)
                    block->page_mask2 |= ((uint64_t) 1 << start_pc_masked);
            } else /*First page only*/
            {
                for (; start_pc_masked <= end_pc_masked; start_pc_masked++)
                    block->page_mask |= ((uint64_t) 1 << start_pc_masked);
            }
        } else {
            uint32_t start_pc_shifted = start_pc >> PAGE_MASK_SHIFT;
            uint32_t end_pc_shifted   = end_pc >> PAGE_MASK_SHIFT;
            start_pc_shifted &= PAGE_MASK_MASK;
            end_pc_shifted &= PAGE_MASK_MASK;

            if ((start_pc ^ block->pc) & ~0xfff) /*Starts in second page*/
            {
                for (; start_pc_shifted <= end_pc_shifted; start_pc_shifted++)
                    block->page_mask2 |= ((uint64_t) 1 << start_pc_shifted);
            } else if (((start_pc + (len - 1)) ^ block->pc) & ~0xfff) /*Crosses both pages*/
            {
                for (; start_pc_shifted <= 63; start_pc_shifted++)
                    block->page_mask |= ((uint64_t) 1 << start_pc_shifted);
                for (start_pc_shifted = 0; start_pc_shifted <= end_pc_shifted; start_pc_shifted++)
                    block->page_mask2 |= ((uint64_t) 1 << start_pc_shifted);
            } else /*First page only*/
            {
                for (; start_pc_shifted <= end_pc_shifted; start_pc_shifted++)
                    block->page_mask |= ((uint64_t) 1 << start_pc_shifted);
            }
        }
    }
}
