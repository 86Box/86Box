#ifndef _CODEGEN_LINK_H_
#define _CODEGEN_LINK_H_

#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK

/*Block linking. A block that ends normally branches to a shared routine
  with the exit's own slot in the return register (x0 on arm64, RAX on
  x86-64). If cpu_state.pc and the CS base match the slot, the routine repeats, inline,
  every check exec386_dynarec() and exec386_dynarec_dyn() would make between
  this block and the next one, and if they all pass it does their stores and
  jumps to the next block's link entry, skipping its register saves.
  Anything else returns to C as before, still returning the slots
  (codegen_exit_rout returns NULL).

  A slot never needs cutting to stay correct: it is checked on every use,
  and link_gen changes whenever the target block is freed, recompiled or has
  any field below changed.*/

/*Three per block, one each for its end and two mid-block exits; a fourth
  exit shares the first.*/
#define CODEGEN_LINK_SLOTS 3

#if defined(__amd64__) || defined(_M_X64)
/* Slim 64-byte (single cache line) slot for x86-64.
   Redundant pointers (page_mask, dirty_mask, xlat, mem_exec, virt) are either
   read directly from block (already hot in L1 for link_gen/chk_dirty/used) or
   computed on demand from phys_page/ESI. */
typedef struct codegen_link_slot_t {
    uint32_t     exit_pc;     /* 0:  cpu_state.pc at the exit */
    uint32_t     exit_cs;     /* 4:  CS base at the exit (exit_pc|exit_cs = 8-byte key) */
    uint8_t     *entry;       /* 8:  Link entry of the target; NULL = empty slot */
    codeblock_t *block;       /* 16: Target block */
    uint32_t     gen;         /* 24: block->link_gen when the slot was filled */
    uint16_t     status;      /* 28: cpu_cur_status after the FPU refresh */
    uint16_t     npxc;        /* 30: cpu_state.npxc & 0x0f00 */
    uint32_t     phys_page;   /* 32: get_phys(virt) & ~0xfff */
    uint32_t     cr0_bits;    /* 36: cr0 & 0xc0000000 (CD can only be clear here) */
    uint32_t     rammask;     /* 40: rammask, compared when paging is off */
    uint32_t     block_nr;    /* 44: get_block_nr(block) */
    uintptr_t    xlat_val;    /* 48: readlookup2[virt >> 12], never (int)-1 */
    uint32_t     hash_idx;    /* 56: HASH(phys) index into codeblock_hash[] */
    uint8_t      top_mask;    /* 60: 7 if the block has a static TOP, otherwise 0 */
    uint8_t      top;         /* 61: block->TOP if top_mask is 7, otherwise 0 */
    uint8_t      two_page;    /* 62: 1 if block->page_mask2 is set */
    uint8_t      pad;         /* 63: reserved */
} codegen_link_slot_t;
#else
typedef struct codegen_link_slot_t {
    uint32_t     exit_pc;     /*cpu_state.pc at the exit*/
    uint32_t     exit_cs;     /*CS base at the exit*/
    uint8_t     *entry;       /*Link entry of the target; NULL = empty slot*/
    codeblock_t *block;       /*Target block*/
    uint32_t     gen;         /*block->link_gen when the slot was filled*/
    uint16_t     status;      /*cpu_cur_status after the FPU refresh*/
    uint16_t     npxc;        /*cpu_state.npxc & 0x0f00*/
    uint32_t     cr0_bits;    /*cr0 & 0xc0000000 (CD can only be clear here)*/
    uint32_t     virt;        /*exit_cs + exit_pc*/
    uint32_t     phys_page;   /*get_phys(virt) & ~0xfff*/
    uint32_t     rammask;     /*rammask, compared when paging is off*/
    uintptr_t   *xlat;        /*&readlookup2[virt >> 12], compared when paging is on*/
    uintptr_t    xlat_val;    /*readlookup2[virt >> 12], never (int)-1*/
    uint8_t    **mem_exec;    /*&_mem_exec[phys >> MEM_GRANULARITY_BITS]*/
    uint32_t    *hash;        /*&codeblock_hash[HASH(phys)]*/
#    if defined(__aarch64__) || defined(_M_ARM64)
    /*Fits 16 bits there (BLOCK_SIZE 0x10000); the arm64 routine loads it with
      the three fields after it as one word*/
    uint16_t     block_nr;    /*get_block_nr(block)*/
#    else
    uint32_t     block_nr;    /*get_block_nr(block)*/
#    endif
    uint8_t      top_mask;    /*7 if the block has a static TOP, otherwise 0*/
    uint8_t      top;         /*block->TOP if top_mask is 7, otherwise 0*/
    uint8_t      two_page;    /*1 if block->page_mask2 is set*/
#    if defined(CODEGEN_BACKEND_HAS_LINK_SETS) && (defined(__aarch64__) || defined(_M_ARM64))
    /*In the padding of the word block_nr starts, which the routine's hit
      path tests only below bit 33. Every slot record of a set holds the
      set's number, so a record keeps it right wherever it is copied. There
      is no room for it on x86-64, whose routine reads
      codegen_link_site_set.*/
    uint16_t     set;         /*the exit's set in codegen_link_sets, 0 = none*/
#    endif
    uint64_t     page_mask;   /*block->page_mask*/
    uint64_t    *dirty_mask;  /*block->dirty_mask*/
} codegen_link_slot_t;
#endif

/*Loop-top state of exec386_dynarec(), stored by the link routine.*/
extern int32_t  cycles_old;
extern uint64_t tsc_old;

/*Indexed by the number of the block whose exit uses them.*/
extern codegen_link_slot_t codegen_link_slots[BLOCK_SIZE][CODEGEN_LINK_SLOTS];

#ifdef CODEGEN_BACKEND_HAS_LINK_SETS
#    if defined(__amd64__) || defined(_M_X64)
/* 7-way backup set (8 targets total with primary slot), 512 bytes aligned.
   All 7 keys sit in the first 64-byte cache line for a single-line zero-copy
   lookup without swapping records on key_miss. */
#        define CODEGEN_LINK_SETS     8192
#        define CODEGEN_LINK_SET_WAYS 7

typedef struct codegen_link_set_t {
    uint8_t             next_evict;
    uint8_t             pad[7];
    uint64_t            keys[CODEGEN_LINK_SET_WAYS];
    codegen_link_slot_t e[CODEGEN_LINK_SET_WAYS];
} codegen_link_set_t;

extern codegen_link_set_t codegen_link_sets[CODEGEN_LINK_SETS];
#    else
/*A slot whose target changed more than once gets a set holding the three
  records it held most recently before its current one. After a key
  mismatch the routine looks for the target there and, if it is found,
  swaps that record with the slot's and goes on with the same checks; the
  slot always holds the target its exit last went to, so a set changes
  nothing for an exit that matches the slot. Records are only ever made by
  codegen_link_patch() and copied whole, and none of their fields depends on
  where they sit.*/
#        define CODEGEN_LINK_SETS 16384

typedef struct codegen_link_set_t {
    uint8_t             order;   /*codegen_link_set_mtf state*/
    uint8_t             pad[7];
    codegen_link_slot_t e[3];
} codegen_link_set_t;

/*Number 0 is never used*/
extern codegen_link_set_t codegen_link_sets[CODEGEN_LINK_SETS];
/*[order][n]: order after e[n] was used*/
extern const uint8_t codegen_link_set_mtf[6][4];
#    endif

/*Per slot, indexed as codegen_link_slots[0][]: 0 = its target has not
  changed since it was emptied, CODEGEN_LINK_SET_ONE = once, otherwise the
  number of its set. A target that changes once, and then stays, gets no
  set.*/
#    define CODEGEN_LINK_SET_ONE 0xffff
extern uint16_t codegen_link_site_set[BLOCK_SIZE * CODEGEN_LINK_SLOTS];
#endif

#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
#    define CODEGEN_DIRECT_EDGES_MAX 131072 /* index 0 = invalid */

#    define DIRECT_EDGE_INDIRECT_MRU (1u << 0)
#    define DIRECT_EDGE_CHECK_NPXC   (1u << 1)
#    define DIRECT_EDGE_CROSS_PAGE   (1u << 2)
#    define DIRECT_EDGE_PATCHED      (1u << 3)
#    define DIRECT_EDGE_FALLBACK     (1u << 4)

typedef struct codegen_direct_edge_t {
    uint8_t *patch_jmp;     /* Ptr to 4-byte rel32 in JMP rel32 */
    uint8_t *patch_imm;     /* For MRU edge: ptr to 4-byte imm32 in CMP [RBP+pc], imm32; else NULL */
    uint8_t *resolve_stub;  /* Unpatched target: cold_resolve_stub or cold_indirect_slow */
    uint8_t *fallback_stub; /* Permanent-ineligible target: cold_link_fallback */
    uint32_t src_block;     /* Owning source block number */
    uint32_t dst_block;     /* Patched target block number (0 if unpatched) */
    uint32_t target_pc;     /* Static target EIP (or 0xffffffff for MRU) */
    uint16_t expected_npxc; /* Expected cpu_state.npxc & 0x0f00 if CHECK_NPXC */
    uint8_t  slot_idx;      /* Associated slot index 0..CODEGEN_LINK_SLOTS-1 */
    uint8_t  flags;         /* DIRECT_EDGE_* */
    uint32_t src_next;      /* Outgoing list per src_block */
    uint32_t dst_prev;      /* Incoming doubly-linked list per dst_block */
    uint32_t dst_next;
    uint32_t xpage_prev;    /* Active cross-page patched edges doubly-linked list */
    uint32_t xpage_next;
} codegen_direct_edge_t;

extern uint32_t codegen_direct_edge_register(codeblock_t *src, uint8_t *patch_jmp, uint8_t *patch_imm,
                                             uint8_t *resolve_stub, uint8_t *fallback_stub,
                                             uint32_t target_pc, uint16_t expected_npxc,
                                             uint8_t slot_idx, uint8_t flags);
extern void     codegen_direct_unlink_target(codeblock_t *target);
extern void     codegen_direct_free_source(codeblock_t *src);
extern void     codegen_direct_unlink_cross_page(void);
extern void     codegen_direct_unlink_page(struct page_t *page);
extern void     codegen_direct_unlink_all(void);
extern void     codegen_direct_reset(void);
#endif

/*Byte offset of the link entry from &block->data[BLOCK_START]: the first
  instruction after the prologue's register saves.*/
#if defined(__aarch64__) || defined(_M_ARM64)
#    define CODEGEN_LINK_ENTRY_OFFSET 24
#elif defined(_WIN64)
/*Eight pushes, the frame (imm32), the XMM6-XMM15 saves, MOV RBP, &cpu_state + 128,
  and 10 bytes of multi-byte NOP padding so the link entry is 64-byte aligned.*/
#    define CODEGEN_LINK_ENTRY_OFFSET 128
#else
/*Six pushes, the frame, MOV RBP, &cpu_state + 128, and 8-byte NOP padding
  so the link entry is 32-byte aligned for DSB/OpCache fetch.*/
#    define CODEGEN_LINK_ENTRY_OFFSET 32
#endif

/*Fill a slot of the pair the previous block returned, for the block about
  to run at cs:pc from physical address phys. Does nothing if the block or
  the state does not qualify.*/
extern void codegen_link_patch(codegen_link_slot_t *from, codeblock_t *block, uint32_t phys);
/*Give a block a new link_gen, so no slot links to it any more.*/
extern void codegen_link_block_changed(codeblock_t *block);
/*Empty every slot.*/
extern void codegen_link_reset(void);

#endif

#endif
