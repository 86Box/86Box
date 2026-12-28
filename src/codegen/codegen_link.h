#ifndef _CODEGEN_LINK_H_
#define _CODEGEN_LINK_H_

#include <86box/dynarec_stats.h>

#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK

/*Block linking: a block's exit jumps straight to the next block when the exit's slot still matches.*/

/*Link slots per block.*/
#define CODEGEN_LINK_SLOTS 3

/*Slots for returns and indirect transfers, keyed by the target pc.*/
#define CODEGEN_LINK_TABLE      16384
#define CODEGEN_LINK_TABLE_ROWS ((CODEGEN_LINK_TABLE + CODEGEN_LINK_SLOTS - 1) / CODEGEN_LINK_SLOTS)
/*Spill slots for blocks with more exits than CODEGEN_LINK_SLOTS.*/
#define CODEGEN_LINK_SPILL      49152
#define CODEGEN_LINK_SPILL_SITE ((BLOCK_SIZE + CODEGEN_LINK_TABLE_ROWS) * CODEGEN_LINK_SLOTS)
#define CODEGEN_LINK_ROWS       (BLOCK_SIZE + CODEGEN_LINK_TABLE_ROWS + CODEGEN_LINK_SPILL / CODEGEN_LINK_SLOTS)
#define CODEGEN_LINK_SITES (CODEGEN_LINK_ROWS * CODEGEN_LINK_SLOTS)

/*Why the link routine serves a record, in the order of DYN_ST_LW_NONE on*/
enum {
    LINK_WHY_NONE,
    LINK_WHY_AREA,
    LINK_WHY_TABLE,
    LINK_WHY_SHARED,
    LINK_WHY_CHK,
    LINK_WHY_2PAGE,
    LINK_WHY_SET,
    LINK_WHY_WAIT,
    /*LINK_WHY_SET by the field group that changed, for the counters*/
    LINK_WHY_SET_PC,
    /*LINK_WHY_SET_PC by the exit's site, for the counters*/
    LINK_WHY_SETP_END = LINK_WHY_SET_PC + 8,
    LINK_WHY_SETP_MID,
    LINK_WHY_SETP_TABLE,
    LINK_WHY_SETP_SPILL,
    LINK_WHY_COUNT
};

/*Groups of slot fields in priority order, naming what changed in a record.*/
enum {
    LINK_RF_PC,     /*exit_pc or virt: another target pc*/
    LINK_RF_CS,     /*exit_cs*/
    LINK_RF_STATUS, /*status or cr0_bits*/
    LINK_RF_NPXC,   /*the x87 control word class*/
    LINK_RF_TOP,    /*top or top_mask*/
    LINK_RF_BLOCK,  /*entry or block: same key, another compiled block*/
    LINK_RF_XLAT,   /*xlat, xlat_val, phys_page or rammask*/
    LINK_RF_MASK,   /*page_mask, dirty_mask or nothing found*/
    LINK_RF_COUNT
};

#if defined(__aarch64__) || defined(_M_ARM64)
#    define LINK_WHY(slot, w)
#else
#    define LINK_WHY(slot, w) ((slot)->why = (w))
#endif

#if defined(__x86_64__) || defined(_M_X64)
/*Set in a slot's why while the exit's area is linked for that record.*/
#    define LINK_WHY_LIVE       0x80
#    define LINK_WHY_UNLIVE(r)  ((r)->why &= ~LINK_WHY_LIVE)
#else
#    define LINK_WHY_UNLIVE(r)
#endif

typedef struct codegen_link_slot_t {
    uint32_t     exit_pc;     /*cpu_state.pc at the exit*/
    uint32_t     exit_cs;     /*CS base at the exit*/
    uint8_t     *entry;       /*Link entry of the target; NULL = empty slot*/
    codeblock_t *block;       /*Target block*/
    uint32_t     gen;         /*block->link_gen when the slot was filled*/
    uint16_t     status;      /*cpu_cur_status after the FPU refresh*/
    uint16_t     npxc;        /*codegen_npxc_class(cpu_state.npxc)*/
    uint32_t     cr0_bits;    /*cr0 & 0xc0000000 (CD can only be clear here)*/
    uint32_t     virt;        /*exit_cs + exit_pc*/
    uint32_t     phys_page;   /*get_phys(virt) & ~0xfff*/
    uint32_t     rammask;     /*rammask, compared when paging is off*/
    uintptr_t   *xlat;        /*&readlookup2[virt >> 12], compared when paging is on*/
    uintptr_t    xlat_val;    /*readlookup2[virt >> 12], never (int)-1*/
    uint64_t    *chk_dirty;   /*block->chk_dirty*/
    uint32_t     exec_epoch;  /*mem_exec_epoch; the phys granule had code memory*/
#if defined(__aarch64__) || defined(_M_ARM64)
    /*codegen_link_epoch when the target was last checked, 0 for not yet.*/
    uint32_t     epoch;
    /*Fits 16 bits there (BLOCK_SIZE 0x10000); the arm64 routine loads it with
      the three fields after it as one word*/
    uint16_t     block_nr;    /*get_block_nr(block)*/
#else
    uint32_t     block_nr;    /*get_block_nr(block)*/
#endif
    uint8_t      top_mask;    /*7 if the block has a static TOP, otherwise 0*/
    uint8_t      top;         /*block->TOP if top_mask is 7, otherwise 0*/
    uint8_t      two_page;    /*1 if block->page_mask2 is set*/
#if !(defined(__aarch64__) || defined(_M_ARM64))
    /*Why the routine serves this record, LINK_WHY_**/
    uint8_t      why;
    /*As on arm64, above*/
    uint32_t     epoch;
#endif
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

/*Precision and rounding classes of an FPU control word, as a slot keeps them.*/
static inline uint16_t
codegen_npxc_class(uint16_t npxc)
{
    return ((npxc & 0x300) ? 0x400 : 0) | ((npxc & 0xc00) ? 0x1000 : 0);
}

#ifdef USE_DYNAREC_STATS
static inline uint16_t
codegen_link_rf_fold(uint64_t v)
{
    v *= 0x9e3779b97f4a7c15ull;
    return (uint16_t) (v >> 48);
}

/*One 16-bit hash per LINK_RF_* group of a slot record*/
static inline void
codegen_link_rec_fields(const codegen_link_slot_t *s, uint16_t *f)
{
    f[LINK_RF_PC]     = codegen_link_rf_fold(s->exit_pc | ((uint64_t) s->virt << 32));
    f[LINK_RF_CS]     = codegen_link_rf_fold(s->exit_cs);
    f[LINK_RF_STATUS] = codegen_link_rf_fold(s->status | ((uint64_t) s->cr0_bits << 16));
    f[LINK_RF_NPXC]   = codegen_link_rf_fold(s->npxc);
    f[LINK_RF_TOP]    = codegen_link_rf_fold(s->top_mask | ((uint64_t) s->top << 8));
    f[LINK_RF_BLOCK]  = codegen_link_rf_fold((uintptr_t) s->entry ^ ((uint64_t) (uintptr_t) s->block << 17));
    f[LINK_RF_XLAT]   = codegen_link_rf_fold(((uint64_t) s->phys_page << 32 | s->rammask) ^ s->xlat_val
                                             ^ ((uint64_t) (uintptr_t) s->xlat << 7));
    f[LINK_RF_MASK]   = codegen_link_rf_fold(s->page_mask ^ ((uint64_t) (uintptr_t) s->dirty_mask << 3) ^ s->two_page);
}

/*The first field group whose hash differs between two records*/
static inline int
codegen_link_rec_diff(const uint16_t *old, const codegen_link_slot_t *now)
{
    uint16_t f[LINK_RF_COUNT];

    codegen_link_rec_fields(now, f);
    for (int g = 0; g < LINK_RF_MASK; g++) {
        if (f[g] != old[g])
            return g;
    }
    return LINK_RF_MASK;
}
#endif

/*Loop-top state of exec386_dynarec(), stored by the link routine.*/
extern int32_t  cycles_old;
extern uint64_t tsc_old;

/*Indexed by the number of the block whose exit uses them.*/
extern codegen_link_slot_t codegen_link_slots[CODEGEN_LINK_ROWS][CODEGEN_LINK_SLOTS];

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
    uint8_t             pad[7];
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
extern uint16_t codegen_link_site_set[CODEGEN_LINK_SITES];
#endif

/*Byte offset of the link entry from &block->data[BLOCK_START]: the first
  instruction after the prologue's register saves.*/
#if defined(__aarch64__) || defined(_M_ARM64)
#    define CODEGEN_LINK_ENTRY_OFFSET 24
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
/*Give a block a new link_gen, so no slot links to it any more.*/
extern void codegen_link_block_changed(codeblock_t *block);
/*Goes up whenever a block's link_gen changes; never 0.*/
extern uint32_t codegen_link_epoch;
/*Make every slot's epoch stale.*/
extern void codegen_link_stale(void);
/*Lowest cycle count at which a direct exit or spin skip may run.*/
extern int32_t codegen_link_floor;

/*Unlinks a block's exits and frees its spill slots.*/
extern void codegen_link_sites_forget(int block_nr);

/*Direct exits: see the backend*/
extern uint32_t codegen_link_map_seen;
/*Links the exit of a slot just filled to its target, when it qualifies.*/
extern void codegen_link_direct(codegen_link_slot_t *slot, codeblock_t *target);
/*Put the exits linked to the target back on the routine.*/
extern void codegen_link_direct_drop(codeblock_t *target);
/*Put every direct exit back on the routine.*/
extern void codegen_link_direct_reset(void);
/*Nonzero while sites wait in link_direct_wait.*/
extern int  codegen_link_direct_waiting;
extern void codegen_link_direct_poll(void);
#if defined(__aarch64__) || defined(_M_ARM64)
/*Nonzero while the CPU thread holds JIT write access.*/
extern int codegen_jit_writing;
#endif
/*Empty every slot.*/
extern void codegen_link_reset(void);

#endif

#endif
