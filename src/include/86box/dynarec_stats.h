/* Dynarec path counters and the JIT map, built only with USE_DYNAREC_STATS. The counters inside compiled code also
   need DYNAREC_STATS=1 in the environment. */
#ifndef EMU_DYNAREC_STATS_H
#define EMU_DYNAREC_STATS_H

enum {
    DYN_ST_LOOP,          /* blocks the main loop ran, either way */
    DYN_ST_INTERP_BLOCK,  /* interpreted: interpreter forced, cache off or a flush pending */
    DYN_ST_DISPATCH,      /* dispatcher entries */
    DYN_ST_DEVICE_CODE,   /* interpreted: code in device memory */
    DYN_ST_ABRT_ENTRY,    /* dispatcher entered with an abort pending */
    DYN_ST_HASH_HIT,
    DYN_ST_TREE_HIT,
    DYN_ST_LOOKUP_MISS,
    DYN_ST_CHECK_INTERP,  /* entry check: written, interpreted in its cooldown */
    DYN_ST_CHECK_PUT_BACK,
    DYN_ST_SMC_COOLDOWN,  /* interpreted in an SMC cooldown */
    DYN_ST_DIRTY_FLUSH,   /* dispatcher flushed a written page */
    DYN_ST_TO_BYTE_MASK,
    DYN_ST_TO_NO_IMM,
    DYN_ST_TOP_RECOMPILE,
    DYN_ST_VERSION_TRY,
    DYN_ST_VERSION_HIT,
    DYN_ST_PUT_BACK,
    DYN_ST_RUN,           /* compiled blocks entered from the dispatcher */
    DYN_ST_LINK_PATCH,
    DYN_ST_COMPILE,
    DYN_ST_COMPILE_INS,
    DYN_ST_COMPILE_KEPT,
    DYN_ST_COMPILE_NS,
    DYN_ST_MARK,
    DYN_ST_MARK_INS,
    DYN_ST_MARK_KEPT,
    DYN_ST_MARK_NS,
    DYN_ST_REMOVED,
    DYN_ST_RESET,
    DYN_ST_TLB_FLUSH,
    DYN_ST_CHECK_FLUSH,
    DYN_ST_INVALIDATE,
    DYN_ST_SMC_STRIKE,
    DYN_ST_SMC_COOLDOWN_SET,
    DYN_ST_EVICT_STALE,
    DYN_ST_EVICT_DIRTY,
    DYN_ST_EVICT_CLOCK,
    DYN_ST_CODE_PAGE_WRITE, /* a write put a page holding code on the evict list */
    DYN_ST_INTERP_INS,
    DYN_ST_HLT,
    DYN_ST_OP_NATIVE,     /* instructions compiled to uops */
    DYN_ST_OP_HELPER,     /* instructions compiled as a call to the interpreter's handler */
    DYN_ST_CYC_RUN,       /* guest cycles by path */
    DYN_ST_CYC_INTERP,
    DYN_ST_CYC_COMPILE,
    DYN_ST_CYC_MARK,
    DYN_ST_BLOCK_RUNS,    /* DYNAREC_STATS=1: every compiled block run, linked ones included */
    DYN_ST_BLOCK_INS,
    DYN_ST_HELPER_CALLS,
    DYN_ST_DIRECT_EMIT,   /* direct exit stubs made */
    DYN_ST_DIRECT_UNDO,   /* exits put back on the link routine */
    DYN_ST_DIRECT_RESET,  /* stub pool emptied */
    DYN_ST_DIRECT_WAIT,   /* sites queued for a target with runs left */
    DYN_ST_END_JMP,       /* DYNAREC_STATS=1: compiled block runs by the block's last instruction */
    DYN_ST_END_CALL,
    DYN_ST_END_RET,
    DYN_ST_END_IND,       /* indirect near jmp or call */
    DYN_ST_END_JCC,       /* Jcc, LOOP, JCXZ */
    DYN_ST_END_FAR,       /* far jmp, call or ret, IRET, INT */
    DYN_ST_END_LIMIT,     /* MAX_INSTRUCTION_COUNT reached */
    DYN_ST_END_FALL,      /* anything else: page end, MOV CR0, a handler that ends the block */
    DYN_ST_SYNC_IO,       /* port reads and writes */
    DYN_ST_SYNC_MMIO,     /* CPU accesses that reach a mapping without exec memory */
    DYN_ST_SYNC_TSC,      /* RDTSC */
    DYN_ST_SYNC_FAULT,    /* exceptions delivered through x86_doabrt() */
    DYN_ST_SYNC_IRQ,      /* hardware interrupts delivered */
    DYN_ST_LP_SKIP,       /* refills refused: not hashed, or the translation disagrees */
    DYN_ST_UNDO_CHANGED,  /* direct exits undone because their target lost its hash entry or changed */
    DYN_ST_UNDO_FORGET,   /* direct exits undone because their own block was freed */
    DYN_ST_UNDO_SET,      /* direct exits undone to write the area again for the slot's new record */
    DYN_ST_SS_PUSH,       /* shadow frames pushed by blocks ending on a near CALL */
    DYN_ST_SS_HIT,        /* near RET block ends that returned through the shadow frame */
    DYN_ST_SS_MISS,       /* near RET block ends whose top frame held another pc */
    DYN_ST_SS_EMPTY,      /* near RET block ends with no shadow frame */
    DYN_ST_SPIN_SKIP,     /* LOOP-to-itself blocks fast-forwarded in the dispatcher */
    DYN_ST_SPIN_RUNS,     /* runs of those blocks skipped */
    DYN_ST_POLL_SKIP,     /* poll loops that left registers and flags unchanged, fast-forwarded in the dispatcher */
    DYN_ST_POLL_RUNS,     /* runs of those blocks skipped */
    DYN_ST_LP_KEEP,       /* link refills that found the slot already as it would be filled, left as it was */
    DYN_ST_LX_ROUT,       /* link routine entries, from an exit or a direct exit's miss */
    DYN_ST_LX_HIT,        /* of those, entries that jumped to the next block */
    DYN_ST_LX_DIRECT,     /* direct exits that jumped to the next block */
    DYN_ST_LD_SHARED,     /* direct link refused: the exit shares its slot or has no area */
    DYN_ST_LD_SET,        /* area not written again: the exit's record changed LINK_RELINK_MAX times in this window */
    DYN_ST_LD_CHK,        /* direct link refused: the target checks its code at entry */
    DYN_ST_LD_2PAGE,      /* direct link refused: the target spans two pages */
    DYN_ST_LD_LINKED,     /* direct link not needed: the exit already jumps to its area */
    DYN_ST_LD_QUEUED,     /* direct link not queued again: the site already waits */
    DYN_ST_APM_IDLE,      /* APM CPU Idle calls that waited for an interrupt */
    DYN_ST_APM_IDLE_CYC,  /* cycles those waits passed */
    DYN_ST_FOLLOW_JMP,    /* compiled near JMPs a block went on through */
    DYN_ST_FOLLOW_CALL,   /* compiled near CALLs a block went on through */
    DYN_ST_FOLLOW_RET,    /* compiled near RETs a block went on through, to the CALL it went on through */
    DYN_ST_FOLLOW_PAGE,   /* transfers a block went on through onto its second page */
    DYN_ST_LPK_FLAGS,     /* lp_skip by the check that refused it: the target not compiled */
    DYN_ST_LPK_DIRTY,     /* the target on the dirty list */
    DYN_ST_LPK_HASH,      /* the hash entry for phys names another block */
    DYN_ST_LPK_SPIN,      /* a spin block or poll candidate exiting to itself */
    DYN_ST_LPK_XLAT,      /* no readlookup2 entry for the target's page */
    DYN_ST_LPK_PAGE,      /* the fresh translation names another page than phys */
    DYN_ST_LW_NONE,       /* link routine hits by why the record has no direct area: not classified */
    DYN_ST_LW_AREA,       /* the exit has an area for the record, which missed or was not taken */
    DYN_ST_LW_TABLE,      /* a pc-keyed table slot, never linked directly */
    DYN_ST_LW_SHARED,     /* a slot shared by several exits */
    DYN_ST_LW_CHK,        /* the target checks its code at entry */
    DYN_ST_LW_2PAGE,      /* the target spans two pages */
    DYN_ST_LW_SET,        /* the site used up its relinks for the window */
    DYN_ST_LW_WAIT,       /* the target still counts runs */
    DYN_ST_LWS_PC,        /* lw_set hits by the field group the slot's record changed first, LINK_RF_*: target pc */
    DYN_ST_LWS_CS,        /* CS base */
    DYN_ST_LWS_STATUS,    /* status bits or CR0 */
    DYN_ST_LWS_NPXC,      /* x87 control word class */
    DYN_ST_LWS_TOP,       /* x87 TOP */
    DYN_ST_LWS_BLOCK,     /* same key, another compiled block */
    DYN_ST_LWS_XLAT,      /* page translation */
    DYN_ST_LWS_MASK,      /* page or dirty mask, or no group found */
    DYN_ST_LWP_END,       /* lws_pc hits by the exit's site: a block's end exit */
    DYN_ST_LWP_MID,       /* a mid-block exit's own slot */
    DYN_ST_LWP_TABLE,     /* a pc-keyed table slot */
    DYN_ST_LWP_SPILL,     /* a spill slot */
    DYN_ST_LS_SWAP,       /* key misses the slot's set served */
    DYN_ST_US_PC,         /* undo_set by the field group the slot's record changed first, LINK_RF_*: target pc */
    DYN_ST_US_CS,
    DYN_ST_US_STATUS,
    DYN_ST_US_NPXC,
    DYN_ST_US_TOP,
    DYN_ST_US_BLOCK,
    DYN_ST_US_XLAT,
    DYN_ST_US_MASK,
    DYN_ST_LDS_PC,        /* ld_set by the field group the slot's record changed first, LINK_RF_*: target pc */
    DYN_ST_LDS_CS,
    DYN_ST_LDS_STATUS,
    DYN_ST_LDS_NPXC,
    DYN_ST_LDS_TOP,
    DYN_ST_LDS_BLOCK,
    DYN_ST_LDS_XLAT,
    DYN_ST_LDS_MASK,
    DYN_ST_HLT_WAIT,      /* dispatcher passes that waited for an event after a HLT, to the next timer event */
    DYN_ST_HLT_WAIT_CYC,  /* cycles those waits passed */
    DYN_ST_LDK_JMP,       /* ld_set by the exit's kind, DYN_END_* of the block for its end exit: JMP */
    DYN_ST_LDK_CALL,
    DYN_ST_LDK_RET,
    DYN_ST_LDK_IND,
    DYN_ST_LDK_JCC,
    DYN_ST_LDK_FAR,
    DYN_ST_LDK_LIMIT,
    DYN_ST_LDK_FALL,
    DYN_ST_LDK_MID,       /* a mid-block exit's own slot */
    DYN_ST_LDK_TABLE,     /* a pc-keyed table slot */
    DYN_ST_LDK_SPILL,     /* a spill slot */
    DYN_ST_COUNT
};

/* Guest cycle buckets, in the order of DYN_ST_CYC_RUN on. */
enum {
    DYN_PATH_RUN,
    DYN_PATH_INTERP,
    DYN_PATH_COMPILE,
    DYN_PATH_MARK
};

/* Block end kinds, in the order of DYN_ST_END_JMP on. */
enum {
    DYN_END_JMP,
    DYN_END_CALL,
    DYN_END_RET,
    DYN_END_IND,
    DYN_END_JCC,
    DYN_END_FAR,
    DYN_END_LIMIT,
    DYN_END_FALL
};

/* Device accesses per mapping: reads and writes by size, then dword runs and their dwords. */
#define DYN_MMIO_MAPS  16
#define DYN_MMIO_KINDS 10
enum {
    DYN_MMIO_RB,
    DYN_MMIO_RW,
    DYN_MMIO_RL,
    DYN_MMIO_RQ,
    DYN_MMIO_WB,
    DYN_MMIO_WW,
    DYN_MMIO_WL,
    DYN_MMIO_WQ,
    DYN_MMIO_RUN,
    DYN_MMIO_RUN_DW
};
struct _mem_mapping_;

#define DYN_HELPER_TABLES 16
#define DYN_HELPER_OPS    (DYN_HELPER_TABLES * 1024)

#ifdef USE_DYNAREC_STATS
extern uint64_t dyn_stats[DYN_ST_COUNT];
extern uint64_t dyn_stats_helper_ops[DYN_HELPER_OPS];
extern int      dyn_stats_runtime;
extern int      dyn_stats_path;

#    define DYN_ST(i)        (dyn_stats[(i)]++)
#    define DYN_ST_ADD(i, n) (dyn_stats[(i)] += (uint64_t) (n))
#    define DYN_PATH(p)      (dyn_stats_path = (p))

extern uint64_t plat_get_ns(void);
extern void     dyn_stats_init(void);
extern void     dyn_stats_reset(void);
extern int      dyn_stats_text(char *buf, int size);
extern int      dyn_stats_block_run(uint32_t block_nr);
extern int      dyn_stats_helper(uint32_t idx);
extern void     dyn_sync(int i);
extern void     dyn_pmint(int num, int soft);
extern void     dyn_io_trap(uint16_t port);
extern void     dyn_mmio(struct _mem_mapping_ *map, uint32_t addr, int kind, uint32_t n);
extern void     dyn_timer_note(void (*cb)(void *priv), int enable, uint32_t walked);

extern void codegen_jitmap_write(const char *path);
extern int  codegen_backend_stubs(const void **addr, const char **name, int max, const void **end);
#else
#    define dyn_stats_runtime    0
#    define DYN_ST(i)            ((void) (i))
#    define DYN_ST_ADD(i, n)     ((void) sizeof(n))
#    define DYN_PATH(p)          ((void) 0)
#    define dyn_sync(i)          ((void) (i))
#    define dyn_pmint(num, soft) ((void) 0)
#    define dyn_io_trap(port)    ((void) 0)
#endif

#endif
