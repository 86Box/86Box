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
#if defined(__aarch64__) || defined(_M_ARM64)
    /*Fits 16 bits there (BLOCK_SIZE 0x10000); the arm64 routine loads it with
      the three fields after it as one word*/
    uint16_t     block_nr;    /*get_block_nr(block)*/
#else
    uint32_t     block_nr;    /*get_block_nr(block)*/
#endif
    uint8_t      top_mask;    /*7 if the block has a static TOP, otherwise 0*/
    uint8_t      top;         /*block->TOP if top_mask is 7, otherwise 0*/
    uint8_t      two_page;    /*1 if block->page_mask2 is set*/
#if defined(CODEGEN_BACKEND_HAS_LINK_SETS) && (defined(__aarch64__) || defined(_M_ARM64))
    /*In the padding of the word block_nr starts, which the routine's hit
      path tests only below bit 33. Every slot record of a set holds the
      set's number, so a record keeps it right wherever it is copied. There
      is no room for it on x86-64, whose routine reads
      codegen_link_site_set.*/
    uint16_t     set;         /*the exit's set in codegen_link_sets, 0 = none*/
#endif
    uint64_t     page_mask;   /*block->page_mask*/
    uint64_t    *dirty_mask;  /*block->dirty_mask*/
} codegen_link_slot_t;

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
/*A slot whose target changed more than once gets a set holding the three
  records it held most recently before its current one. After a key
  mismatch the routine looks for the target there and, if it is found,
  swaps that record with the slot's and goes on with the same checks; the
  slot always holds the target its exit last went to, so a set changes
  nothing for an exit that matches the slot. Records are only ever made by
  codegen_link_patch() and copied whole, and none of their fields depends on
  where they sit.*/
#    define CODEGEN_LINK_SETS 16384

typedef struct codegen_link_set_t {
    uint8_t             order;   /*codegen_link_set_mtf state*/
    uint8_t             pad[3];
    /*x86-64: offset in codegen_link_mcache of the record the routine last
      found there for this set's exit; set 0 stands for exits with none*/
    uint32_t            last_mcache;
    codegen_link_slot_t e[3];
} codegen_link_set_t;

/*Number 0 is never used*/
extern codegen_link_set_t codegen_link_sets[CODEGEN_LINK_SETS];
/*[order][n]: order after e[n] was used*/
extern const uint8_t codegen_link_set_mtf[6][4];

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

#ifdef CODEGEN_BACKEND_HAS_LINK_MCACHE
/*An exit with more targets than its slot and set hold (an indirect call or
  jump through a table, a RET shared by many callers) would miss every time
  and go back to C. After a set miss the routine also tries the record at
  the target's index in this table, shared by every exit, with the same
  checks as for a slot. codegen_link_patch() copies a record here when it
  fills a slot that has a set. A record is checked on every use like any
  other except for link_gen: codegen_link_block_changed() empties the
  block's record instead (block->link_mcache), so the routine skips that
  load from the target's codeblock_t, often a cache miss here.*/
#    define CODEGEN_LINK_MCACHE_BITS 13
#    define CODEGEN_LINK_MCACHE_SIZE (1 << CODEGEN_LINK_MCACHE_BITS)
#    define CODEGEN_LINK_MCACHE_MUL  0x9e3779b1u
/*Index of the record for the target at virt (cs + pc)*/
#    define CODEGEN_LINK_MCACHE_INDEX(virt) ((uint32_t) ((uint32_t) (virt) * CODEGEN_LINK_MCACHE_MUL) >> (32 - CODEGEN_LINK_MCACHE_BITS))
/*Each record on its own aligned pair of cache lines*/
#    define CODEGEN_LINK_MCACHE_SHIFT 7
/*hint_rec and hint_entry: the record found after this one the last time
  an exit went on to this one's target and then (from the same exit, or
  another with no set) to another, and its link entry. The routine
  prefetches both when it finds this record, so an exit that goes through
  its targets in the same order as before finds the next one's record and
  code in cache. Only ever prefetched; neither is checked.*/
typedef union codegen_link_mcache_t {
    struct {
        codegen_link_slot_t r;
        void               *hint_rec;
        uint8_t            *hint_entry;
    };
    uint8_t pad[1 << CODEGEN_LINK_MCACHE_SHIFT];
} codegen_link_mcache_t;
extern codegen_link_mcache_t codegen_link_mcache[CODEGEN_LINK_MCACHE_SIZE];
#endif

/*Byte offset of the link entry from &block->data[BLOCK_START]: the first
  instruction after the prologue's register saves.*/
#if defined(__aarch64__) || defined(_M_ARM64)
/*Ten register pair stores*/
#    define CODEGEN_LINK_ENTRY_OFFSET 40
#elif defined(_WIN64)
/*Eight pushes, the frame and the XMM6/XMM7 saves*/
#    define CODEGEN_LINK_ENTRY_OFFSET 28
#else
/*Six pushes and the frame*/
#    define CODEGEN_LINK_ENTRY_OFFSET 14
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
