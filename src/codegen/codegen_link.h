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

  An exit tries a direct routine first (codegen_link_kind_t), which makes
  most of those checks with one compare: the slot holds the state it was
  filled for and the epoch at which every check of its target last passed,
  cpu_state.link_short and link_epoch the ones now. No timer due and the
  slice not used up are one compare too, with cpu_state.link_floor.

  A slot never needs cutting to stay correct: it is checked on every use,
  and link_gen changes whenever the target block is freed, recompiled or has
  any field below changed.*/

/*cpu_state.link_epoch moves after every change that can make a check of the
  target fail: the block itself, its codeblock_hash[] entry, _mem_exec[],
  readlookup2[], rammask, or a dirty bit that gets set. The eviction sweep,
  which clears used, moves it by the block it ends up deleting. A target that
  passed at one epoch passes for as long as it stays.

  It is moved by the CPU thread only and never 0. Other threads set
  cpu_events.link_stop, which stops every link until codegen_link_patch()
  turns it into a move.*/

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
    uint32_t     state;       /*CODEGEN_LINK_STATE(), never 0 in a filled slot*/
    uint32_t     epoch;       /*cpu_state.link_epoch when the target last passed
                                every check, 0 = not yet*/
    uint8_t     *entry;       /*Link entry of the target; NULL = empty slot*/
    codeblock_t *block;       /*Target block*/
    uint32_t     gen;         /*block->link_gen when the slot was filled*/
    uint32_t     phys_page;   /*get_phys(virt) & ~0xfff*/
    uint32_t     rammask;     /*rammask, compared when paging is off*/
    uint32_t     fixed;       /*1 if the exit always leaves with exit_pc and
                                exit_cs, which it is given as it is compiled*/
    uintptr_t   *xlat;        /*&readlookup2[virt >> 12], compared when paging is on*/
    uintptr_t    xlat_val;    /*readlookup2[virt >> 12], never (int)-1*/
    uint8_t    **mem_exec;    /*&_mem_exec[phys >> MEM_GRANULARITY_BITS]*/
    uint32_t    *hash;        /*&codeblock_hash[BLOCK_HASH(phys, status)]*/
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

/*What cpu_state.link_short and a slot's state hold: cpu_cur_status, with
  FPU_PC24 set and FPU_RC_NZ clear as npxc says what they are, the rounding
  and precision fields of npxc above it, and PG and CD of CR0*/
#define CODEGEN_LINK_STATE(status, npxc, cr0)                                    \
    ((((status) | CPU_STATUS_FPU_PC24) & ~CPU_STATUS_FPU_RC_NZ & 0xffff)       \
     | ((uint32_t) ((npxc) & 0x0f00) << 16) | ((cr0) & 0xc0000000))

/*The direct routines. All but ANY are for an exit whose slot is fixed: with
  nothing changed by C since, it leaves where the slot says, without a look.*/
typedef enum codegen_link_kind_t {
    CODEGEN_LINK_SAME_PAGE = 0, /*to the page its own block starts on, whose
                                  translation get_phys() still holds*/
    CODEGEN_LINK_OTHER_PAGE,
    CODEGEN_LINK_ANY,
    CODEGEN_LINK_KINDS
} codegen_link_kind_t;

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

/*Records shared by every exit whose target changes, by the target's address.
  After a miss in the set the routine takes the record here if its key
  matches, with the same checks, and leaves slot and set as they are. Meant
  for returns and calls through a register with more targets than a set
  holds.*/
#    define CODEGEN_LINK_TARGETS       4096
#    define CODEGEN_LINK_TARGET(virt) (((virt) ^ ((virt) >> 12)) & (CODEGEN_LINK_TARGETS - 1))
extern codegen_link_slot_t codegen_link_targets[CODEGEN_LINK_TARGETS];
#endif

#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
#    define CODEGEN_DIRECT_EDGES_MAX 131072 /* index 0 = invalid */

#    define DIRECT_EDGE_INDIRECT_MRU (1u << 0)
#    define DIRECT_EDGE_CHECK_NPXC   (1u << 1)
#    define DIRECT_EDGE_CROSS_PAGE   (1u << 2)
#    define DIRECT_EDGE_PATCHED      (1u << 3)
#    define DIRECT_EDGE_FALLBACK     (1u << 4)
#    define DIRECT_EDGE_SIBLING      (1u << 5)

typedef struct codegen_direct_edge_t {
    uint8_t *patch_jmp;      /* Ptr to 4-byte rel32 in hot JMP rel32 */
    uint8_t *patch_jmp_slow; /* When flags sunk: ptr to rel32 after flush_stub; else NULL */
    uint8_t *flush_stub;     /* When flags sunk: stub flushing flags before patch_jmp_slow; else NULL */
    uint8_t *patch_imm;      /* For MRU/CHECK_NPXC edge: ptr to 4-byte imm32; else NULL */
    uint8_t *resolve_stub;   /* Unpatched target: cold_resolve_stub or ibtb_probe */
    uint8_t *fallback_stub;  /* Permanent-ineligible target: cold_link_fallback */
    uint32_t src_block;      /* Owning source block number */
    uint32_t dst_block;      /* Patched target block number (0 if unpatched) */
    uint32_t target_pc;      /* Static target EIP (or 0xffffffff for MRU) */
    uint16_t expected_npxc;  /* Expected cpu_state.npxc & 0x0f00 if CHECK_NPXC */
    uint8_t  slot_idx;       /* Associated slot index 0..CODEGEN_LINK_SLOTS-1 */
    uint8_t  flags;          /* DIRECT_EDGE_* */
    uint32_t src_next;       /* Outgoing list per src_block */
    uint32_t dst_prev;       /* Incoming doubly-linked list per dst_block */
    uint32_t dst_next;
    uint32_t xpage_prev;     /* Active cross-page patched edges doubly-linked list */
    uint32_t xpage_next;
} codegen_direct_edge_t;

extern uint32_t codegen_direct_edge_register(codeblock_t *src, uint8_t *patch_jmp, uint8_t *patch_jmp_slow,
                                             uint8_t *flush_stub, uint8_t *patch_imm,
                                             uint8_t *resolve_stub, uint8_t *fallback_stub,
                                             uint32_t target_pc, uint16_t expected_npxc,
                                             uint8_t slot_idx, uint8_t flags);
extern void     codegen_direct_unlink_target(codeblock_t *target);
extern void     codegen_direct_free_source(codeblock_t *src);
extern void     codegen_direct_unlink_cross_page(void);
extern void     codegen_direct_unlink_page(struct page_t *page);
extern void     codegen_direct_unlink_all(void);
extern void     codegen_direct_reset(void);

#    define CODEGEN_DIRECT_IBTB_BITS 11
#    define CODEGEN_DIRECT_IBTB_SIZE (1u << CODEGEN_DIRECT_IBTB_BITS)
#    define CODEGEN_DIRECT_IBTB_MASK (CODEGEN_DIRECT_IBTB_SIZE - 1u)

typedef struct codegen_direct_ibtb_entry_t {
    uint32_t expected_pc; /* guest cpu_state.pc, or 0xffffffff = empty */
    uint32_t direct_gen;  /* matches codegen_direct_ibtb.gen (0 = invalid) */
    void    *entry;       /* target direct_entry */
} codegen_direct_ibtb_entry_t;

typedef struct codegen_direct_ibtb_state_t {
    uint32_t                    pad0[14];                          /* offset 0  (56 B) */
    uint32_t                    gen;                               /* offset 56 (entries - 8) */
    uint32_t                    pad1;                              /* offset 60 (entries - 4) */
    codegen_direct_ibtb_entry_t entries[CODEGEN_DIRECT_IBTB_SIZE]; /* offset 64 (64B aligned) */
} codegen_direct_ibtb_state_t;

extern codegen_direct_ibtb_state_t codegen_direct_ibtb;
extern uint8_t                     codegen_direct_ibtb_active;

extern void codegen_direct_ibtb_invalidate(void);
extern void codegen_direct_ibtb_sync_ctx(void);
extern void codegen_direct_ibtb_populate(codeblock_t *target);
#endif

/*Byte offset of the link entry from &block->data[BLOCK_START]: the first
  instruction after the prologue's register saves.*/
#if defined(__aarch64__) || defined(_M_ARM64)
/*Ten register pair stores*/
#    define CODEGEN_LINK_ENTRY_OFFSET 40
#elif defined(_WIN64)
/*Eight pushes, the frame (imm32), the XMM6-XMM15 saves, MOV RBP, &cpu_state + 128,
  persistent GPR loads (RBX=EAX, R13=ESP, R14=ESI, R15=EDI), and NOP padding so
  the link entry is 32-byte aligned.*/
#    define CODEGEN_LINK_ENTRY_OFFSET 160
#else
/*Six pushes, the frame, MOV RBP, &cpu_state + 128, persistent GPR loads
  (RBX=EAX, R13=ESP, R14=ESI, R15=EDI), and NOP padding so the link entry
  is 64-byte aligned for DSB/OpCache fetch.*/
#    define CODEGEN_LINK_ENTRY_OFFSET 64
#endif

/*Fill a slot of the pair the previous block returned, for the block about
  to run at cs:pc from physical address phys. Does nothing if the block or
  the state does not qualify.*/
extern void codegen_link_patch(codegen_link_slot_t *from, codeblock_t *block, uint32_t phys);
/*The slot of a block's exit number site, as the exit is compiled, and the
  routine it tries first*/
extern codegen_link_slot_t *codegen_link_exit_slot(codeblock_t *block, int site, codegen_link_kind_t *kind);
/*Set by codegen_ir_compile(): how many exits the block has, and for the one
  about to be compiled whether cpu_state.pc is always codegen_link_pc there*/
extern int      codegen_link_exits;
extern int      codegen_link_pc_known;
extern uint32_t codegen_link_pc;
/*Give a block a new link_gen, so no slot links to it any more.*/
extern void codegen_link_block_changed(codeblock_t *block);
/*Empty every slot.*/
extern void codegen_link_reset(void);

#endif

#endif
