#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>

#include "x87_sf.h"
#include "codegen.h"
#include "codegen_backend.h"
#include "codegen_ir_defs.h"
#include "codegen_reg.h"
#include "codegen_profile.h"

int      max_version_refcount;
int      codegen_reg_in_place;
uint16_t reg_dead_list = 0;

uint8_t       reg_last_version[IREG_COUNT];
uint64_t      reg_touched[(IREG_COUNT + 63) / 64];
reg_version_t reg_version[IREG_COUNT][256];

ir_reg_t invalid_ir_reg = { IREG_INVALID };

ir_reg_t        _host_regs[CODEGEN_HOST_REGS];
static uint8_t  _host_reg_dirty[CODEGEN_HOST_REGS];
static uint32_t _host_reg_last_use[CODEGEN_HOST_REGS];

ir_reg_t        host_fp_regs[CODEGEN_HOST_FP_REGS];
static uint8_t  host_fp_reg_dirty[CODEGEN_HOST_FP_REGS];
static uint32_t host_fp_reg_last_use[CODEGEN_HOST_FP_REGS];

typedef struct host_reg_set_t {
    ir_reg_t       *regs;
    uint8_t        *dirty;
    uint32_t       *last_use;
    host_reg_def_t *reg_list;
    uint32_t        use_clock;
    uint16_t        locked;
    uint16_t        disabled;
    uint16_t        pinned;
    int             nr_regs;
    /*Bit c set while regs[c] holds a version of that IR register, so a
      search for one visits only the host registers that hold it, in the
      order a walk over all of them would*/
    uint16_t        slots[IREG_COUNT];
} host_reg_set_t;

static host_reg_set_t host_reg_set;
static host_reg_set_t host_fp_reg_set;

/*Every store to regs[] goes through here to keep slots[] in step*/
static inline void
host_reg_assign(host_reg_set_t *reg_set, int c, ir_reg_t ir_reg)
{
    int old_reg = IREG_GET_REG(reg_set->regs[c].reg);
    int new_reg = IREG_GET_REG(ir_reg.reg);

    if (old_reg != IREG_INVALID)
        reg_set->slots[old_reg] &= ~(1 << c);
    if (new_reg != IREG_INVALID)
        reg_set->slots[new_reg] |= (1 << c);
    reg_set->regs[c] = ir_reg;
}

uint64_t dirty_ir_regs[2] = { 0, 0 };

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
enum {
    LAZY_KIND_IMM  = 0,
    LAZY_KIND_COPY = 1
};

/*Immediates and deferred copies not stored yet, oldest first. Each is stored
  before anything loads or stores memory it overlaps, and at every full flush,
  so cpu_state takes the stores in the order it does without them*/
typedef struct lazy_pending_entry_t {
    uint32_t imm;
    uint8_t  ireg;
    uint8_t  kind;
    uint8_t  src_slot;
    uint8_t  src_size;
} lazy_pending_entry_t;

static lazy_pending_entry_t lazy_pending[CODEGEN_LAZY_PENDING_MAX];
static int                  nr_lazy_pending;
static uint16_t             lazy_copy_src_slots;
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
static uint16_t             lazy_copy_src_persistent;
#endif

static codegen_lazy_list_t lazy_lists[CODEGEN_LAZY_SITES_MAX];
static int                 nr_lazy_lists;
codegen_lazy_list_t       *codegen_lazy_site;

/*Bit r set while IR register r has an entry in lazy_pending[] (one at most)*/
static uint64_t lazy_pending_mask[2];

/*The tables below never change: codegen_reg_lazy_init() builds them once*/
/*Registers of the guest's state that a stub can store from the host
  register they are in: no C reached from a lazy uop on its way on reads
  one, and the uop leaves its host register alone until its exit branch.
  Never IREG_cycles, and never in a host register a C call does not
  preserve (lazy_volatile_slots)*/
static uint8_t ireg_lazy_deferrable[IREG_COUNT];
/*IR registers an immediate is stored to at once rather than held*/
static uint8_t ireg_imm_direct[IREG_COUNT];
/*Bit j of ireg_mem_overlap[i] set when j's memory overlaps i's*/
static uint64_t ireg_mem_overlap[IREG_COUNT][2];
/*Integer and FP host registers a C call does not preserve (HOST_REG_FLAG_VOLATILE)*/
static uint16_t lazy_volatile_slots;
static uint16_t lazy_fp_volatile_slots;

static void codegen_reg_lazy_init(void);
#endif

enum {
    REG_BYTE,
    REG_WORD,
    REG_DWORD,
    REG_QWORD,
    REG_POINTER,
    REG_DOUBLE,
    REG_FPU_ST_BYTE,
    REG_FPU_ST_DOUBLE,
    REG_FPU_ST_QWORD
};

enum {
    REG_INTEGER,
    REG_FP
};

enum {
    /*Register may be accessed outside of code block, and must be written
      back before any control transfers*/
    REG_PERMANENT = 0,
    /*Register will not be accessed outside of code block, and does not need
      to be written back if there are no readers remaining*/
    REG_VOLATILE = 1
};

struct
{
    int   native_size;
    void *p;
    int   type;
    int   is_volatile;
} ireg_data[IREG_COUNT] = {
    [IREG_EAX] = {REG_DWORD,          &EAX,                               REG_INTEGER, REG_PERMANENT},
    [IREG_ECX] = { REG_DWORD,         &ECX,                               REG_INTEGER, REG_PERMANENT},
    [IREG_EDX] = { REG_DWORD,         &EDX,                               REG_INTEGER, REG_PERMANENT},
    [IREG_EBX] = { REG_DWORD,         &EBX,                               REG_INTEGER, REG_PERMANENT},
    [IREG_ESP] = { REG_DWORD,         &ESP,                               REG_INTEGER, REG_PERMANENT},
    [IREG_EBP] = { REG_DWORD,         &EBP,                               REG_INTEGER, REG_PERMANENT},
    [IREG_ESI] = { REG_DWORD,         &ESI,                               REG_INTEGER, REG_PERMANENT},
    [IREG_EDI] = { REG_DWORD,         &EDI,                               REG_INTEGER, REG_PERMANENT},

    [IREG_flags_op]  = { REG_DWORD,         &cpu_state.flags_op,                REG_INTEGER, REG_PERMANENT},
    [IREG_flags_res] = { REG_DWORD,         &cpu_state.flags_res,               REG_INTEGER, REG_PERMANENT},
    [IREG_flags_op1] = { REG_DWORD,         &cpu_state.flags_op1,               REG_INTEGER, REG_PERMANENT},
    [IREG_flags_op2] = { REG_DWORD,         &cpu_state.flags_op2,               REG_INTEGER, REG_PERMANENT},

    [IREG_pc]    = { REG_DWORD,         &cpu_state.pc,                      REG_INTEGER, REG_PERMANENT},
    [IREG_oldpc] = { REG_DWORD,         &cpu_state.oldpc,                   REG_INTEGER, REG_PERMANENT},

    [IREG_eaaddr] = { REG_DWORD,         &cpu_state.eaaddr,                  REG_INTEGER, REG_PERMANENT},
    [IREG_ea_seg] = { REG_POINTER,       &cpu_state.ea_seg,                  REG_INTEGER, REG_PERMANENT},

    [IREG_op32]   = { REG_DWORD,         &cpu_state.op32,                    REG_INTEGER, REG_PERMANENT},
    [IREG_ssegsx] = { REG_BYTE,          &cpu_state.ssegs,                   REG_INTEGER, REG_PERMANENT},

    [IREG_rm_mod_reg] = { REG_DWORD,         &cpu_state.rm_data.rm_mod_reg_data, REG_INTEGER, REG_PERMANENT},

    [IREG_cycles] = { REG_DWORD,         &cpu_state._cycles,                 REG_INTEGER, REG_PERMANENT},

    [IREG_CS_base] = { REG_DWORD,         &cpu_state.seg_cs.base,             REG_INTEGER, REG_PERMANENT},
    [IREG_DS_base] = { REG_DWORD,         &cpu_state.seg_ds.base,             REG_INTEGER, REG_PERMANENT},
    [IREG_ES_base] = { REG_DWORD,         &cpu_state.seg_es.base,             REG_INTEGER, REG_PERMANENT},
    [IREG_FS_base] = { REG_DWORD,         &cpu_state.seg_fs.base,             REG_INTEGER, REG_PERMANENT},
    [IREG_GS_base] = { REG_DWORD,         &cpu_state.seg_gs.base,             REG_INTEGER, REG_PERMANENT},
    [IREG_SS_base] = { REG_DWORD,         &cpu_state.seg_ss.base,             REG_INTEGER, REG_PERMANENT},

    [IREG_CS_seg] = { REG_WORD,          &cpu_state.seg_cs.seg,              REG_INTEGER, REG_PERMANENT},
    [IREG_DS_seg] = { REG_WORD,          &cpu_state.seg_ds.seg,              REG_INTEGER, REG_PERMANENT},
    [IREG_ES_seg] = { REG_WORD,          &cpu_state.seg_es.seg,              REG_INTEGER, REG_PERMANENT},
    [IREG_FS_seg] = { REG_WORD,          &cpu_state.seg_fs.seg,              REG_INTEGER, REG_PERMANENT},
    [IREG_GS_seg] = { REG_WORD,          &cpu_state.seg_gs.seg,              REG_INTEGER, REG_PERMANENT},
    [IREG_SS_seg] = { REG_WORD,          &cpu_state.seg_ss.seg,              REG_INTEGER, REG_PERMANENT},

    [IREG_FPU_TOP] = { REG_DWORD,         &cpu_state.TOP,                     REG_INTEGER, REG_PERMANENT},

    [IREG_ST0] = { REG_FPU_ST_DOUBLE, &cpu_state.ST[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST1] = { REG_FPU_ST_DOUBLE, &cpu_state.ST[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST2] = { REG_FPU_ST_DOUBLE, &cpu_state.ST[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST3] = { REG_FPU_ST_DOUBLE, &cpu_state.ST[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST4] = { REG_FPU_ST_DOUBLE, &cpu_state.ST[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST5] = { REG_FPU_ST_DOUBLE, &cpu_state.ST[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST6] = { REG_FPU_ST_DOUBLE, &cpu_state.ST[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST7] = { REG_FPU_ST_DOUBLE, &cpu_state.ST[0],                   REG_FP,      REG_PERMANENT},

    [IREG_tag0] = { REG_FPU_ST_BYTE,   &cpu_state.tag[0],                  REG_INTEGER, REG_PERMANENT},
    [IREG_tag1] = { REG_FPU_ST_BYTE,   &cpu_state.tag[0],                  REG_INTEGER, REG_PERMANENT},
    [IREG_tag2] = { REG_FPU_ST_BYTE,   &cpu_state.tag[0],                  REG_INTEGER, REG_PERMANENT},
    [IREG_tag3] = { REG_FPU_ST_BYTE,   &cpu_state.tag[0],                  REG_INTEGER, REG_PERMANENT},
    [IREG_tag4] = { REG_FPU_ST_BYTE,   &cpu_state.tag[0],                  REG_INTEGER, REG_PERMANENT},
    [IREG_tag5] = { REG_FPU_ST_BYTE,   &cpu_state.tag[0],                  REG_INTEGER, REG_PERMANENT},
    [IREG_tag6] = { REG_FPU_ST_BYTE,   &cpu_state.tag[0],                  REG_INTEGER, REG_PERMANENT},
    [IREG_tag7] = { REG_FPU_ST_BYTE,   &cpu_state.tag[0],                  REG_INTEGER, REG_PERMANENT},

    [IREG_ST0_i64] = { REG_FPU_ST_QWORD,  &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST1_i64] = { REG_FPU_ST_QWORD,  &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST2_i64] = { REG_FPU_ST_QWORD,  &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST3_i64] = { REG_FPU_ST_QWORD,  &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST4_i64] = { REG_FPU_ST_QWORD,  &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST5_i64] = { REG_FPU_ST_QWORD,  &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST6_i64] = { REG_FPU_ST_QWORD,  &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},
    [IREG_ST7_i64] = { REG_FPU_ST_QWORD,  &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},

    [IREG_MM0x] = { REG_QWORD,         &cpu_state.MM[0],                   REG_FP,      REG_PERMANENT},
    [IREG_MM1x] = { REG_QWORD,         &cpu_state.MM[1],                   REG_FP,      REG_PERMANENT},
    [IREG_MM2x] = { REG_QWORD,         &cpu_state.MM[2],                   REG_FP,      REG_PERMANENT},
    [IREG_MM3x] = { REG_QWORD,         &cpu_state.MM[3],                   REG_FP,      REG_PERMANENT},
    [IREG_MM4x] = { REG_QWORD,         &cpu_state.MM[4],                   REG_FP,      REG_PERMANENT},
    [IREG_MM5x] = { REG_QWORD,         &cpu_state.MM[5],                   REG_FP,      REG_PERMANENT},
    [IREG_MM6x] = { REG_QWORD,         &cpu_state.MM[6],                   REG_FP,      REG_PERMANENT},
    [IREG_MM7x] = { REG_QWORD,         &cpu_state.MM[7],                   REG_FP,      REG_PERMANENT},

    [IREG_SF_MM0x] = { REG_QWORD,      &fpu_state.st_space[0].signif,      REG_FP,      REG_PERMANENT},
    [IREG_SF_MM1x] = { REG_QWORD,      &fpu_state.st_space[1].signif,      REG_FP,      REG_PERMANENT},
    [IREG_SF_MM2x] = { REG_QWORD,      &fpu_state.st_space[2].signif,      REG_FP,      REG_PERMANENT},
    [IREG_SF_MM3x] = { REG_QWORD,      &fpu_state.st_space[3].signif,      REG_FP,      REG_PERMANENT},
    [IREG_SF_MM4x] = { REG_QWORD,      &fpu_state.st_space[4].signif,      REG_FP,      REG_PERMANENT},
    [IREG_SF_MM5x] = { REG_QWORD,      &fpu_state.st_space[5].signif,      REG_FP,      REG_PERMANENT},
    [IREG_SF_MM6x] = { REG_QWORD,      &fpu_state.st_space[6].signif,      REG_FP,      REG_PERMANENT},
    [IREG_SF_MM7x] = { REG_QWORD,      &fpu_state.st_space[7].signif,      REG_FP,      REG_PERMANENT},

    [IREG_NPXCx] = { REG_WORD,          &cpu_state.npxc,                    REG_INTEGER, REG_PERMANENT},
    [IREG_NPXSx] = { REG_WORD,          &cpu_state.npxs,                    REG_INTEGER, REG_PERMANENT},

    [IREG_flagsx]  = { REG_WORD,          &cpu_state.flags,                   REG_INTEGER, REG_PERMANENT},
    [IREG_eflagsx] = { REG_WORD,          &cpu_state.eflags,                  REG_INTEGER, REG_PERMANENT},

    [IREG_CS_limit_low] = { REG_DWORD,         &cpu_state.seg_cs.limit_low,        REG_INTEGER, REG_PERMANENT},
    [IREG_DS_limit_low] = { REG_DWORD,         &cpu_state.seg_ds.limit_low,        REG_INTEGER, REG_PERMANENT},
    [IREG_ES_limit_low] = { REG_DWORD,         &cpu_state.seg_es.limit_low,        REG_INTEGER, REG_PERMANENT},
    [IREG_FS_limit_low] = { REG_DWORD,         &cpu_state.seg_fs.limit_low,        REG_INTEGER, REG_PERMANENT},
    [IREG_GS_limit_low] = { REG_DWORD,         &cpu_state.seg_gs.limit_low,        REG_INTEGER, REG_PERMANENT},
    [IREG_SS_limit_low] = { REG_DWORD,         &cpu_state.seg_ss.limit_low,        REG_INTEGER, REG_PERMANENT},

    [IREG_CS_limit_high] = { REG_DWORD,         &cpu_state.seg_cs.limit_high,       REG_INTEGER, REG_PERMANENT},
    [IREG_DS_limit_high] = { REG_DWORD,         &cpu_state.seg_ds.limit_high,       REG_INTEGER, REG_PERMANENT},
    [IREG_ES_limit_high] = { REG_DWORD,         &cpu_state.seg_es.limit_high,       REG_INTEGER, REG_PERMANENT},
    [IREG_FS_limit_high] = { REG_DWORD,         &cpu_state.seg_fs.limit_high,       REG_INTEGER, REG_PERMANENT},
    [IREG_GS_limit_high] = { REG_DWORD,         &cpu_state.seg_gs.limit_high,       REG_INTEGER, REG_PERMANENT},
    [IREG_SS_limit_high] = { REG_DWORD,         &cpu_state.seg_ss.limit_high,       REG_INTEGER, REG_PERMANENT},

    [IREG_eaa16] = { REG_WORD,         &cpu_state.eaaddr,                  REG_INTEGER, REG_PERMANENT},
    [IREG_x87_op] = { REG_DWORD,        &x87_op,                            REG_INTEGER, REG_PERMANENT},

    [IREG_fpu_op] = { REG_WORD,         &cpu_state.fpu_op,                            REG_INTEGER, REG_PERMANENT},
    [IREG_fpu_CS] = { REG_WORD,         &cpu_state.fpu_CS,                            REG_INTEGER, REG_PERMANENT},
    [IREG_fpu_cs] = { REG_DWORD,        &cpu_state.fpu_cs,                            REG_INTEGER, REG_PERMANENT},
    [IREG_fpu_pc] = { REG_DWORD,        &cpu_state.fpu_pc,                            REG_INTEGER, REG_PERMANENT},
    [IREG_sf_exc] = { REG_DWORD,        &cpu_state.sf_exc,                            REG_INTEGER, REG_PERMANENT},

    [IREG_x87_operandx] = { REG_DOUBLE, &cpu_state.x87_operand,                       REG_FP,      REG_PERMANENT},

 /*Temporary registers are stored on the stack, and are not guaranteed to
  be preserved across uOPs. They will not be written back if they will
  not be read again. On Windows x64 they sit above the 32 bytes of home
  space a called function may store its arguments in.*/
    [IREG_temp0] = { REG_DWORD,         (void *) (16 + CODEGEN_TEMP_BASE),  REG_INTEGER, REG_VOLATILE },
    [IREG_temp1] = { REG_DWORD,         (void *) (20 + CODEGEN_TEMP_BASE),  REG_INTEGER, REG_VOLATILE },
    [IREG_temp2] = { REG_DWORD,         (void *) (24 + CODEGEN_TEMP_BASE),  REG_INTEGER, REG_VOLATILE },
    [IREG_temp3] = { REG_DWORD,         (void *) (28 + CODEGEN_TEMP_BASE),  REG_INTEGER, REG_VOLATILE },

    [IREG_temp0d] = { REG_DOUBLE,        (void *) (40 + CODEGEN_TEMP_BASE),  REG_FP,      REG_VOLATILE },
    [IREG_temp1d] = { REG_DOUBLE,        (void *) (48 + CODEGEN_TEMP_BASE),  REG_FP,      REG_VOLATILE },
    [IREG_temp2d] = { REG_DOUBLE,        (void *) (56 + CODEGEN_TEMP_BASE),  REG_FP,      REG_VOLATILE },

 /*In the same places on the stack: no temporary is live where an instruction
  compiled in place of a call starts, and none of these after it. oldpc is
  the same dword: both only ever get the instruction's own address*/
    [IREG_in_place_temp0] = { REG_DWORD, (void *) (16 + CODEGEN_TEMP_BASE),  REG_INTEGER, REG_VOLATILE },
    [IREG_in_place_temp1] = { REG_DWORD, (void *) (20 + CODEGEN_TEMP_BASE),  REG_INTEGER, REG_VOLATILE },
    [IREG_in_place_temp2] = { REG_DWORD, (void *) (24 + CODEGEN_TEMP_BASE),  REG_INTEGER, REG_VOLATILE },
    [IREG_in_place_temp3] = { REG_DWORD, (void *) (28 + CODEGEN_TEMP_BASE),  REG_INTEGER, REG_VOLATILE },

    [IREG_in_place_temp0d] = { REG_DOUBLE, (void *) (40 + CODEGEN_TEMP_BASE), REG_FP,     REG_VOLATILE },
    [IREG_in_place_temp1d] = { REG_DOUBLE, (void *) (48 + CODEGEN_TEMP_BASE), REG_FP,     REG_VOLATILE },
    [IREG_in_place_temp2d] = { REG_DOUBLE, (void *) (56 + CODEGEN_TEMP_BASE), REG_FP,     REG_VOLATILE },
    [IREG_in_place_oldpc]  = { REG_DWORD,  &cpu_state.oldpc,                   REG_INTEGER, REG_PERMANENT},
};

static const uint8_t native_requested_sizes[9][8] = 
{
    [REG_BYTE][IREG_SIZE_B >> IREG_SIZE_SHIFT]          = 1,
    [REG_FPU_ST_BYTE][IREG_SIZE_B >> IREG_SIZE_SHIFT]   = 1,
    [REG_WORD][IREG_SIZE_W >> IREG_SIZE_SHIFT]          = 1,
    [REG_DWORD][IREG_SIZE_L >> IREG_SIZE_SHIFT]         = 1,
    [REG_QWORD][IREG_SIZE_D >> IREG_SIZE_SHIFT]         = 1,
    [REG_FPU_ST_QWORD][IREG_SIZE_D >> IREG_SIZE_SHIFT]  = 1,
    [REG_DOUBLE][IREG_SIZE_D >> IREG_SIZE_SHIFT]        = 1,
    [REG_FPU_ST_DOUBLE][IREG_SIZE_D >> IREG_SIZE_SHIFT] = 1,
    [REG_QWORD][IREG_SIZE_Q >> IREG_SIZE_SHIFT]         = 1,
    [REG_FPU_ST_QWORD][IREG_SIZE_Q >> IREG_SIZE_SHIFT]  = 1,
    [REG_DOUBLE][IREG_SIZE_Q >> IREG_SIZE_SHIFT]        = 1,
    [REG_FPU_ST_DOUBLE][IREG_SIZE_Q >> IREG_SIZE_SHIFT] = 1,

#if defined __ARM_EABI__ || defined _ARM_ || defined _M_ARM || defined __aarch64__ || defined _M_ARM64 || defined __loongarch_lp64
    [REG_POINTER][IREG_SIZE_Q >> IREG_SIZE_SHIFT] = 1
#else
    [REG_POINTER][(sizeof(void *) == 4) ? (IREG_SIZE_L >> IREG_SIZE_SHIFT) : (IREG_SIZE_Q >> IREG_SIZE_SHIFT)] = 1
#endif
};

/*The IR registers that hold state outside the block (REG_PERMANENT): a
  version of one may be read by C code the IR does not see -- a helper, the
  interpreter after the block -- so it is kept once such code may have run,
  wherever it sits in the enumeration (IREG_x87_operandx and IREG_fpu_op..
  IREG_sf_exc come after the temporaries)*/
uint64_t ireg_permanent_mask[2];

/*0xff for each permanent register from IREG_ESP up, 0 for the others. Built
  once with ireg_permanent_mask by codegen_check_regs(): ireg_data never
  changes*/
static uint8_t ireg_mark_bytes[IREG_COUNT];

_Static_assert(sizeof(reg_last_version[0]) == 1, "codegen_reg_mark_as_required() reads reg_last_version 8 bytes at a time");
_Static_assert((IREG_COUNT % 8) == 0, "codegen_reg_mark_as_required() reads reg_last_version 8 bytes at a time");

void
codegen_reg_mark_as_required(void)
{
    /* This used to start from IREG_EAX, now only starts from IREG_ESP since the first 4 registers are never optimized out. */
    /* It also no longer iterates through volatile registers unnecessarily. */
    /*Most registers are not written in a block: a group of 8 with no
      written one to mark is passed over whole. Only whether the 64-bit word
      is zero is used, so the host's byte order does not matter, and the
      registers are still visited in ascending order*/
    for (int group = 0; group < IREG_COUNT; group += 8) {
        uint64_t written;
        uint64_t marked;

        memcpy(&written, &reg_last_version[group], 8);
        memcpy(&marked, &ireg_mark_bytes[group], 8);
        if (!(written & marked))
            continue;

        for (int reg = group; reg < (group + 8); reg++) {
            int last_version = reg_last_version[reg];

            if (ireg_mark_bytes[reg] && (last_version > 0))
                reg_version[reg][last_version].flags |= REG_FLAGS_REQUIRED;
        }
    }
    dirty_ir_regs[0] = dirty_ir_regs[1] = 0;
}

/*Per-block bitmask of guest EAX..EBX (bits 0..3) actually read or written via
  IREG_SIZE_BH (AH/CH/DH/BH). Computed after unrolling over all live & sunk uops.*/
static uint8_t block_hb_mask = 0x0f;
/*Per-uop bitmask of dynamic guest GPRs accessed via IREG_SIZE_BH (BH/CH/DH) by
  the current uop. Any operand touching a reg in this mask (even via BL/BX/EBX)
  allocates strictly in EAX/EDX; all other operands of that uop allocate strictly
  in NO_HIGH_BYTE slots so EAX/EDX stay free.*/
static uint32_t host_reg_uop_bh_mask = 0;

void
codegen_reg_set_high_byte_mask(uint8_t mask)
{
    block_hb_mask = mask & 0x0fu;
}

int
ireg_is_high_byte_accessed(int ireg)
{
    if ((unsigned) ireg <= IREG_EBX)
        return (block_hb_mask >> ireg) & 1;
    return 0;
}

static inline int
host_reg_can_hold(const host_reg_set_t *reg_set, int c, ir_reg_t ir_reg)
{
    if (reg_set->disabled & (1 << c))
        return 0;
    if (reg_set == &host_reg_set) {
        const int r = IREG_GET_REG(ir_reg.reg);
        if ((IREG_GET_SIZE(ir_reg.reg) == IREG_SIZE_BH) || ((r < 32) && (host_reg_uop_bh_mask & (1u << r))))
            return !(reg_set->reg_list[c].flags & HOST_REG_FLAG_NO_HIGH_BYTE);
        if (host_reg_uop_bh_mask && !(reg_set->reg_list[c].flags & HOST_REG_FLAG_NO_HIGH_BYTE))
            return 0;
    }
    return 1;
}

int
reg_is_native_size(ir_reg_t ir_reg)
{
    int native_size    = ireg_data[IREG_GET_REG(ir_reg.reg)].native_size;
    int requested_size = IREG_GET_SIZE(ir_reg.reg);

    return native_requested_sizes[native_size][requested_size >> IREG_SIZE_SHIFT];
}

void
codegen_check_regs(void)
{
    int i = 0;

    ireg_permanent_mask[0] = ireg_permanent_mask[1] = 0;
    for (i = 0; i < IREG_COUNT; i++) {
        if (ireg_data[i].is_volatile == REG_PERMANENT)
            ireg_permanent_mask[i >> 6] |= 1ull << (i & 0x3f);
        ireg_mark_bytes[i] = (ireg_data[i].is_volatile == REG_PERMANENT) ? 0xff : 0;
    }
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    codegen_reg_lazy_init();
#endif

    for (i = 0; i < IREG_COUNT; i++) {
        if (ireg_data[i].is_volatile == REG_VOLATILE)
            continue;

        /*The softfloat MMX registers are in fpu_state, past cpu_state:
          MMX is compiled with softfloat only where the backend reaches them
          (codegen_mmx_interpreted)*/
        if ((i >= IREG_SF_MM0x) && (i <= IREG_SF_MM7x))
            continue;

        if (ireg_data[i].p && ((uintptr_t)ireg_data[i].p - (uintptr_t)&cpu_state) >= sizeof(cpu_state)) {
            fatal("Register number %d outside cpu_state!\n", i);
        }
    }
}

void
codegen_reg_disable_host_reg(int host_reg)
{
    for (int c = 0; c < host_reg_set.nr_regs; c++) {
        if (host_reg_set.reg_list[c].reg == host_reg) {
            host_reg_set.disabled |= (1 << c);
            return;
        }
    }
}

uint16_t
codegen_reg_live_host_mask(void)
{
    uint16_t mask = 0;

    for (int c = 0; c < host_reg_set.nr_regs; c++) {
        if (!ir_reg_is_invalid(host_reg_set.regs[c]))
            mask |= (uint16_t) (1u << host_reg_set.reg_list[c].reg);
    }
    return mask;
}

#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
int
codegen_reg_persistent_host_reg(int ireg)
{
    switch (ireg) {
        case IREG_EAX:
            return REG_EBX;
        case IREG_ESP:
            return REG_R13;
        case IREG_ESI:
            return REG_R14;
        case IREG_EDI:
            return REG_R15;
        default:
            return -1;
    }
}
#endif

int
codegen_reg_find_loaded_host_reg(int ireg)
{
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    {
        int ph = codegen_reg_persistent_host_reg(ireg);
        if (ph >= 0)
            return ph;
    }
#endif
    for (int c = 0; c < host_reg_set.nr_regs; c++) {
        if (!ir_reg_is_invalid(host_reg_set.regs[c]) && (IREG_GET_REG(host_reg_set.regs[c].reg) == ireg))
            return host_reg_set.reg_list[c].reg;
    }
    return -1;
}

int
codegen_reg_find_lazy_imm(int ireg, uint32_t *imm_out)
{
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    for (int i = 0; i < nr_lazy_pending; i++) {
        if ((lazy_pending[i].kind == LAZY_KIND_IMM) && (lazy_pending[i].ireg == ireg)) {
            *imm_out = lazy_pending[i].imm;
            return 1;
        }
    }
#else
    (void) ireg;
    (void) imm_out;
#endif
    return 0;
}

void
codegen_reg_invalidate_x87_for_mmx(void)
{
    for (int c = 0; c < host_reg_set.nr_regs; c++) {
        if (ir_reg_is_invalid(host_reg_set.regs[c]))
            continue;
        int r = IREG_GET_REG(host_reg_set.regs[c].reg);
        if ((r == IREG_FPU_TOP) || ((unsigned) (r - IREG_tag0) < 8)) {
            host_reg_assign(&host_reg_set, c, invalid_ir_reg);
            host_reg_set.dirty[c] = 0;
        }
    }
    for (int c = 0; c < host_fp_reg_set.nr_regs; c++) {
        if (ir_reg_is_invalid(host_fp_reg_set.regs[c]))
            continue;
        int r = IREG_GET_REG(host_fp_reg_set.regs[c].reg);
        if (((unsigned) (r - IREG_ST0) < 8) || ((unsigned) (r - IREG_ST0_i64) < 8)) {
            host_reg_assign(&host_fp_reg_set, c, invalid_ir_reg);
            host_fp_reg_set.dirty[c] = 0;
        }
    }
}

uint16_t
codegen_reg_live_fp_host_mask(void)
{
    uint16_t mask = 0;

    for (int c = 0; c < host_fp_reg_set.nr_regs; c++) {
        if (!ir_reg_is_invalid(host_fp_reg_set.regs[c]))
            mask |= (uint16_t) (1u << host_fp_reg_set.reg_list[c].reg);
    }
    return mask;
}

uint16_t
codegen_reg_live_call_volatile_fp_mask(void)
{
    uint16_t mask = 0;

    for (int c = 0; c < host_fp_reg_set.nr_regs; c++) {
        if (!ir_reg_is_invalid(host_fp_reg_set.regs[c]) &&
            (host_fp_reg_set.reg_list[c].flags & HOST_REG_FLAG_CALL_VOLATILE))
            mask |= (uint16_t) (1u << host_fp_reg_set.reg_list[c].reg);
    }
    return mask;
}

void
codegen_reg_invalidate_call_volatile_fp(void)
{
    host_reg_set_t *reg_set = &host_fp_reg_set;

    for (int c = 0; c < reg_set->nr_regs; c++) {
        if (reg_set->reg_list[c].flags & HOST_REG_FLAG_CALL_VOLATILE) {
#ifdef CODEGEN_PROFILE
            if (!ir_reg_is_invalid(reg_set->regs[c]))
                codegen_profile.xmm_evictions++;
#endif
            host_reg_assign(reg_set, c, invalid_ir_reg);
            reg_set->dirty[c] = 0;
        }
    }
}

void
codegen_reg_reset(void)
{
    int c;

    host_reg_set.regs        = _host_regs;
    host_reg_set.dirty       = _host_reg_dirty;
    host_reg_set.last_use    = _host_reg_last_use;
    host_reg_set.reg_list    = codegen_host_reg_list;
    host_reg_set.use_clock   = 0;
    host_reg_set.locked      = 0;
    host_reg_set.disabled    = 0;
    host_reg_set.pinned      = 0;
    host_reg_set.nr_regs     = CODEGEN_HOST_REGS;
    host_fp_reg_set.regs     = host_fp_regs;
    host_fp_reg_set.dirty    = host_fp_reg_dirty;
    host_fp_reg_set.last_use = host_fp_reg_last_use;
    host_fp_reg_set.reg_list = codegen_host_fp_reg_list;
    host_fp_reg_set.use_clock = 0;
    host_fp_reg_set.locked   = 0;
    host_fp_reg_set.disabled = 0;
    host_fp_reg_set.pinned   = 0;
    host_fp_reg_set.nr_regs  = CODEGEN_HOST_FP_REGS;

    codegen_reg_in_place = 0;
    dirty_ir_regs[0] = dirty_ir_regs[1] = 0;
    block_hb_mask           = 0x0f;
    host_reg_uop_bh_mask    = 0;
    codegen_cycles_host_reg = -1;
    codegen_pc_host_reg           = -1;

    for (int w = 0; w < (int) (sizeof(reg_touched) / sizeof(reg_touched[0])); w++) {
        uint64_t touched = reg_touched[w];

        reg_touched[w] = 0;
        while (touched) {
            c = (w << 6) + __builtin_ctzll(touched);
            touched &= touched - 1;
            reg_last_version[c]        = 0;
            reg_version[c][0].refcount = 0;
            reg_version[c][0].uncounted = 0;
        }
    }
    for (c = 0; c < CODEGEN_HOST_REGS; c++) {
        host_reg_assign(&host_reg_set, c, invalid_ir_reg);
        host_reg_set.dirty[c]    = 0;
        host_reg_set.last_use[c] = 0;
    }
    for (c = 0; c < CODEGEN_HOST_FP_REGS; c++) {
        host_reg_assign(&host_fp_reg_set, c, invalid_ir_reg);
        host_fp_reg_set.dirty[c]    = 0;
        host_fp_reg_set.last_use[c] = 0;
    }

    reg_dead_list        = 0;
    max_version_refcount = 0;

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    nr_lazy_pending      = 0;
    nr_lazy_lists        = 0;
    lazy_pending_mask[0] = lazy_pending_mask[1] = 0;
    lazy_copy_src_slots  = 0;
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    lazy_copy_src_persistent = 0;
#    endif
    codegen_lazy_site    = NULL;
#endif
}

static inline int
ir_get_refcount(ir_reg_t ir_reg)
{
    return reg_version[IREG_GET_REG(ir_reg.reg)][ir_reg.version].refcount;
}

static inline host_reg_set_t *
get_reg_set(ir_reg_t ir_reg)
{
    if (ireg_data[IREG_GET_REG(ir_reg.reg)].type == REG_INTEGER)
        return &host_reg_set;
    else
        return &host_fp_reg_set;
}

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
static void lazy_pending_store_overlapping(codeblock_t *block, int ireg);
static void lazy_pending_store_all(codeblock_t *block);
static void lazy_pending_drop(int ireg);
static void lazy_pending_flush_src_slot(codeblock_t *block, int slot);
static void lazy_store_host(codeblock_t *block, int ireg, int host_reg, int copy_size);
#endif

static void
codegen_reg_load(host_reg_set_t *reg_set, codeblock_t *block, int c, ir_reg_t ir_reg)
{
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    if (reg_set == &host_reg_set) {
        lazy_pending_flush_src_slot(block, c);
        if (codegen_lazy_site) {
            codegen_lazy_list_t *list = codegen_lazy_site;
            int                  hreg = host_reg_set.reg_list[c].reg;
            int                  i    = 0;

            while (i < list->nr) {
                if ((list->stores[i].host_reg != CODEGEN_LAZY_IMM) && (list->stores[i].host_reg == hreg) &&
                    (ireg_data[list->stores[i].ireg].type == REG_INTEGER)) {
                    lazy_store_host(block, list->stores[i].ireg, hreg, list->stores[i].copy_size);
                    list->nr--;
                    for (int j = i; j < list->nr; j++)
                        list->stores[j] = list->stores[j + 1];
                } else
                    i++;
            }
        }
    }
    lazy_pending_store_overlapping(block, IREG_GET_REG(ir_reg.reg));
#endif
    switch (ireg_data[IREG_GET_REG(ir_reg.reg)].native_size) {
        case REG_WORD:
#ifndef RELEASE_BUILD
            if (ireg_data[IREG_GET_REG(ir_reg.reg)].type != REG_INTEGER)
                fatal("codegen_reg_load - REG_WORD !REG_INTEGER\n");
#endif
            if ((uintptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p < 256)
                codegen_direct_read_16_stack(block, reg_set->reg_list[c].reg, (intptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            else
                codegen_direct_read_16(block, reg_set->reg_list[c].reg, ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            break;

        case REG_DWORD:
#ifndef RELEASE_BUILD
            if (ireg_data[IREG_GET_REG(ir_reg.reg)].type != REG_INTEGER)
                fatal("codegen_reg_load - REG_DWORD !REG_INTEGER\n");
#endif
            if ((uintptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p < 256)
                codegen_direct_read_32_stack(block, reg_set->reg_list[c].reg, (intptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            else
                codegen_direct_read_32(block, reg_set->reg_list[c].reg, ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            break;

        case REG_QWORD:
#ifndef RELEASE_BUILD
            if (ireg_data[IREG_GET_REG(ir_reg.reg)].type != REG_FP)
                fatal("codegen_reg_load - REG_QWORD !REG_FP\n");
#endif
            if ((uintptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p < 256)
                codegen_direct_read_64_stack(block, reg_set->reg_list[c].reg, (intptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            else
                codegen_direct_read_64(block, reg_set->reg_list[c].reg, ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            break;

        case REG_POINTER:
#ifndef RELEASE_BUILD
            if (ireg_data[IREG_GET_REG(ir_reg.reg)].type != REG_INTEGER)
                fatal("codegen_reg_load - REG_POINTER !REG_INTEGER\n");
#endif
            if ((uintptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p < 256)
                codegen_direct_read_pointer_stack(block, reg_set->reg_list[c].reg, (intptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            else
                codegen_direct_read_pointer(block, reg_set->reg_list[c].reg, ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            break;

        case REG_DOUBLE:
#ifndef RELEASE_BUILD
            if (ireg_data[IREG_GET_REG(ir_reg.reg)].type != REG_FP)
                fatal("codegen_reg_load - REG_DOUBLE !REG_FP\n");
#endif
            if ((uintptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p < 256)
                codegen_direct_read_double_stack(block, reg_set->reg_list[c].reg, (intptr_t) ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            else
                codegen_direct_read_double(block, reg_set->reg_list[c].reg, ireg_data[IREG_GET_REG(ir_reg.reg)].p);
            break;

        case REG_FPU_ST_BYTE:
#ifndef RELEASE_BUILD
            if (ireg_data[IREG_GET_REG(ir_reg.reg)].type != REG_INTEGER)
                fatal("codegen_reg_load - REG_FPU_ST_BYTE !REG_INTEGER\n");
#endif
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_read_8(block, reg_set->reg_list[c].reg, &cpu_state.tag[ir_reg.reg & 7]);
            else
                codegen_direct_read_st_8(block, reg_set->reg_list[c].reg, &cpu_state.tag[0], ir_reg.reg & 7);
            break;

        case REG_FPU_ST_QWORD:
#ifndef RELEASE_BUILD
            if (ireg_data[IREG_GET_REG(ir_reg.reg)].type != REG_FP)
                fatal("codegen_reg_load - REG_FPU_ST_QWORD !REG_FP\n");
#endif
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_read_64(block, reg_set->reg_list[c].reg, &cpu_state.MM[ir_reg.reg & 7]);
            else
                codegen_direct_read_st_64(block, reg_set->reg_list[c].reg, &cpu_state.MM[0], ir_reg.reg & 7);
            break;

        case REG_FPU_ST_DOUBLE:
#ifndef RELEASE_BUILD
            if (ireg_data[IREG_GET_REG(ir_reg.reg)].type != REG_FP)
                fatal("codegen_reg_load - REG_FPU_ST_DOUBLE !REG_FP\n");
#endif
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_read_double(block, reg_set->reg_list[c].reg, &cpu_state.ST[ir_reg.reg & 7]);
            else
                codegen_direct_read_st_double(block, reg_set->reg_list[c].reg, &cpu_state.ST[0], ir_reg.reg & 7);
            break;

        default:
            fatal("codegen_reg_load - native_size=%i reg=%i\n", ireg_data[IREG_GET_REG(ir_reg.reg)].native_size, IREG_GET_REG(ir_reg.reg));
    }

    host_reg_assign(reg_set, c, ir_reg);
}

static void
codegen_reg_writeback(host_reg_set_t *reg_set, codeblock_t *block, int c, int invalidate)
{
    int   ir_reg = IREG_GET_REG(reg_set->regs[c].reg);
    void *p      = ireg_data[ir_reg].p;

    if (!reg_version[ir_reg][reg_set->regs[c].version].refcount && ireg_data[ir_reg].is_volatile)
        return;

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    lazy_pending_store_overlapping(block, ir_reg);
    /*The lazy uop's dest allocation evicting a register on its list: it is
      in memory now, and its host register may be loaded with another before
      the uop's exit branch*/
    if (codegen_lazy_site) {
        codegen_lazy_list_t *list = codegen_lazy_site;
        int                  type = (reg_set == &host_reg_set) ? REG_INTEGER : REG_FP;
        int                  i    = 0;

        while (i < list->nr) {
            if ((list->stores[i].host_reg != CODEGEN_LAZY_IMM) &&
                (list->stores[i].ireg == ir_reg) &&
                (list->stores[i].host_reg == reg_set->reg_list[c].reg) &&
                (ireg_data[list->stores[i].ireg].type == type)) {
                list->nr--;
                for (int j = i; j < list->nr; j++)
                    list->stores[j] = list->stores[j + 1];
            } else
                i++;
        }
    }
#endif
    switch (ireg_data[ir_reg].native_size) {
        case REG_BYTE:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_INTEGER)
                fatal("codegen_reg_writeback - REG_BYTE !REG_INTEGER\n");
            if ((uintptr_t) p < 256)
                fatal("codegen_reg_writeback - REG_BYTE %p\n", p);
#endif
            codegen_direct_write_8(block, p, reg_set->reg_list[c].reg);
            break;

        case REG_WORD:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_INTEGER)
                fatal("codegen_reg_writeback - REG_WORD !REG_INTEGER\n");
            if ((uintptr_t) p < 256)
                fatal("codegen_reg_writeback - REG_WORD %p\n", p);
#endif
            codegen_direct_write_16(block, p, reg_set->reg_list[c].reg);
            break;

        case REG_DWORD:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_INTEGER)
                fatal("codegen_reg_writeback - REG_DWORD !REG_INTEGER\n");
#endif
            if ((uintptr_t) p < 256)
                codegen_direct_write_32_stack(block, (intptr_t) p, reg_set->reg_list[c].reg);
            else
                codegen_direct_write_32(block, p, reg_set->reg_list[c].reg);
            break;

        case REG_QWORD:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_FP)
                fatal("codegen_reg_writeback - REG_QWORD !REG_FP\n");
#endif
            if ((uintptr_t) p < 256)
                codegen_direct_write_64_stack(block, (intptr_t) p, reg_set->reg_list[c].reg);
            else
                codegen_direct_write_64(block, p, reg_set->reg_list[c].reg);
            break;

        case REG_POINTER:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_INTEGER)
                fatal("codegen_reg_writeback - REG_POINTER !REG_INTEGER\n");
            if ((uintptr_t) p < 256)
                fatal("codegen_reg_writeback - REG_POINTER %p\n", p);
#endif
            codegen_direct_write_ptr(block, p, reg_set->reg_list[c].reg);
            break;

        case REG_DOUBLE:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_FP)
                fatal("codegen_reg_writeback - REG_DOUBLE !REG_FP\n");
#endif
            if ((uintptr_t) p < 256)
                codegen_direct_write_double_stack(block, (intptr_t) p, reg_set->reg_list[c].reg);
            else
                codegen_direct_write_double(block, p, reg_set->reg_list[c].reg);
            break;

        case REG_FPU_ST_BYTE:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_INTEGER)
                fatal("codegen_reg_writeback - REG_FPU_ST_BYTE !REG_INTEGER\n");
#endif
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_write_8(block, &cpu_state.tag[reg_set->regs[c].reg & 7], reg_set->reg_list[c].reg);
            else
                codegen_direct_write_st_8(block, &cpu_state.tag[0], reg_set->regs[c].reg & 7, reg_set->reg_list[c].reg);
            break;

        case REG_FPU_ST_QWORD:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_FP)
                fatal("codegen_reg_writeback - REG_FPU_ST_QWORD !REG_FP\n");
#endif
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_write_64(block, &cpu_state.MM[reg_set->regs[c].reg & 7], reg_set->reg_list[c].reg);
            else
                codegen_direct_write_st_64(block, &cpu_state.MM[0], reg_set->regs[c].reg & 7, reg_set->reg_list[c].reg);
            break;

        case REG_FPU_ST_DOUBLE:
#ifndef RELEASE_BUILD
            if (ireg_data[ir_reg].type != REG_FP)
                fatal("codegen_reg_writeback - REG_FPU_ST_DOUBLE !REG_FP\n");
#endif
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_write_double(block, &cpu_state.ST[reg_set->regs[c].reg & 7], reg_set->reg_list[c].reg);
            else
                codegen_direct_write_st_double(block, &cpu_state.ST[0], reg_set->regs[c].reg & 7, reg_set->reg_list[c].reg);
            break;

        default:
            fatal("codegen_reg_flush - native_size=%i\n", ireg_data[ir_reg].native_size);
    }

    if (invalidate)
        host_reg_assign(reg_set, c, invalid_ir_reg);
    reg_set->dirty[c] = 0;
}

#ifdef CODEGEN_BACKEND_HAS_MOV_IMM
void
codegen_reg_write_imm(codeblock_t *block, ir_reg_t ir_reg, uint32_t imm_data)
{
    int   reg_idx = IREG_GET_REG(ir_reg.reg);
    void *p       = ireg_data[reg_idx].p;

    switch (ireg_data[reg_idx].native_size) {
        case REG_BYTE:
#    ifndef RELEASE_BUILD
            if ((uintptr_t) p < 256)
                fatal("codegen_reg_write_imm - REG_BYTE %p\n", p);
#    endif
            codegen_direct_write_8_imm(block, p, imm_data);
            break;

        case REG_WORD:
#    ifndef RELEASE_BUILD
            if ((uintptr_t) p < 256)
                fatal("codegen_reg_write_imm - REG_WORD %p\n", p);
#    endif
            codegen_direct_write_16_imm(block, p, imm_data);
            break;

        case REG_DWORD:
            if ((uintptr_t) p < 256)
                codegen_direct_write_32_imm_stack(block, (int) ((uintptr_t) p), imm_data);
            else
                codegen_direct_write_32_imm(block, p, imm_data);
            break;

        case REG_FPU_ST_BYTE:
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_write_8_imm(block, &cpu_state.tag[reg_idx & 7], imm_data);
            else
                fatal("codegen_reg_write_imm - dynamic TOP REG_FPU_ST_BYTE\n");
            break;

        case REG_POINTER:
        case REG_QWORD:
        case REG_DOUBLE:
        case REG_FPU_ST_QWORD:
        case REG_FPU_ST_DOUBLE:
        default:
            fatal("codegen_reg_write_imm - native_size=%i\n", ireg_data[reg_idx].native_size);
    }
}

int
codegen_reg_can_write_imm(const codeblock_t *block, ir_reg_t ir_reg)
{
    switch (ireg_data[IREG_GET_REG(ir_reg.reg)].native_size) {
        case REG_BYTE:
        case REG_WORD:
        case REG_DWORD:
            return 1;
        case REG_FPU_ST_BYTE:
            return (block->flags & CODEBLOCK_STATIC_TOP) != 0;
        default:
            return 0;
    }
}
#endif

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
static int
ireg_mem_size(int ireg)
{
    switch (ireg_data[ireg].native_size) {
        case REG_BYTE:
            return 1;
        case REG_WORD:
            return 2;
        case REG_DWORD:
            return 4;
        case REG_POINTER:
            return sizeof(void *);
        case REG_FPU_ST_BYTE:
            return 8;
        case REG_FPU_ST_QWORD:
        case REG_FPU_ST_DOUBLE:
            return 64;
        default:
            return 8;
    }
}

static int
ireg_mem_overlaps(int ireg_a, int ireg_b)
{
    uintptr_t a = (uintptr_t) ireg_data[ireg_a].p;
    uintptr_t b = (uintptr_t) ireg_data[ireg_b].p;

    if (a < 256 || b < 256)
        return 0;
    return (a < (b + ireg_mem_size(ireg_b))) && (b < (a + ireg_mem_size(ireg_a)));
}

static void
codegen_reg_lazy_init(void)
{
    lazy_volatile_slots = 0;
    for (int c = 0; c < CODEGEN_HOST_REGS; c++) {
        if (codegen_host_reg_list[c].flags & HOST_REG_FLAG_VOLATILE)
            lazy_volatile_slots |= (1 << c);
    }
    lazy_fp_volatile_slots = 0;
    for (int c = 0; c < CODEGEN_HOST_FP_REGS; c++) {
        if (codegen_host_fp_reg_list[c].flags & HOST_REG_FLAG_VOLATILE)
            lazy_fp_volatile_slots |= (1 << c);
    }

    for (int i = 0; i < IREG_COUNT; i++) {
        ireg_lazy_deferrable[i] = 0;
        if ((i != IREG_cycles) && !ireg_data[i].is_volatile) {
            switch (ireg_data[i].native_size) {
                case REG_BYTE:
                case REG_WORD:
                case REG_DWORD:
                case REG_POINTER:
                case REG_QWORD:
                case REG_DOUBLE:
                case REG_FPU_ST_BYTE:
                case REG_FPU_ST_QWORD:
                case REG_FPU_ST_DOUBLE:
                    ireg_lazy_deferrable[i] = (uintptr_t) ireg_data[i].p >= 256;
                    break;
                default:
                    break;
            }
        }

        ireg_imm_direct[i] = ireg_data[i].is_volatile || ((uintptr_t) ireg_data[i].p < 256);

        ireg_mem_overlap[i][0] = ireg_mem_overlap[i][1] = 0;
        for (int j = 0; j < IREG_COUNT; j++) {
            if (ireg_mem_overlaps(j, i))
                ireg_mem_overlap[i][j >> 6] |= 1ull << (j & 0x3f);
        }
    }
}

static void
lazy_recompute_src_slots(void)
{
    uint16_t mask = 0;
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    uint16_t pmask = 0;
#    endif

    for (int i = 0; i < nr_lazy_pending; i++) {
        if (lazy_pending[i].kind == LAZY_KIND_COPY) {
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
            if (lazy_pending[i].src_slot & 0x80u)
                pmask |= (uint16_t) (1u << (lazy_pending[i].src_slot & 0x7fu));
            else
#    endif
                mask |= (uint16_t) (1u << lazy_pending[i].src_slot);
        }
    }
    lazy_copy_src_slots = mask;
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    lazy_copy_src_persistent = pmask;
#    endif
}

static void
lazy_pending_remove(int i)
{
    int was_copy = (lazy_pending[i].kind == LAZY_KIND_COPY);

    lazy_pending_mask[lazy_pending[i].ireg >> 6] &= ~(1ull << (lazy_pending[i].ireg & 0x3f));
    nr_lazy_pending--;
    for (; i < nr_lazy_pending; i++)
        lazy_pending[i] = lazy_pending[i + 1];
    if (was_copy)
        lazy_recompute_src_slots();
}

static void
lazy_store_host_copy(codeblock_t *block, int ireg, int host_reg, int copy_size)
{
#    ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
    if (copy_size) {
        codegen_direct_write_32_zext(block, ireg_data[ireg].p, host_reg, copy_size);
        return;
    }
#    else
    (void) copy_size;
#    endif
    codegen_direct_write_32(block, ireg_data[ireg].p, host_reg);
}

static void
lazy_pending_store(codeblock_t *block, int i)
{
    if (lazy_pending[i].kind == LAZY_KIND_COPY) {
        int host_reg =
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
            (lazy_pending[i].src_slot & 0x80u) ? (int) (lazy_pending[i].src_slot & 0x7fu) :
#    endif
            host_reg_set.reg_list[lazy_pending[i].src_slot].reg;

        lazy_store_host_copy(block, lazy_pending[i].ireg, host_reg, lazy_pending[i].src_size);
    } else {
        ir_reg_t ir_reg;

        ir_reg.reg     = lazy_pending[i].ireg;
        ir_reg.version = 0;
        codegen_reg_write_imm(block, ir_reg, lazy_pending[i].imm);
    }
    lazy_pending_remove(i);
}

#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
static void
lazy_pending_flush_persistent(codeblock_t *block, int hreg)
{
    int i = 0;

    if (!(lazy_copy_src_persistent & (1u << hreg)))
        return;
    while (i < nr_lazy_pending) {
        if ((lazy_pending[i].kind == LAZY_KIND_COPY) && (lazy_pending[i].src_slot == (uint8_t) (0x80u | (uint8_t) hreg))) {
            int ireg = lazy_pending[i].ireg;

            lazy_pending_store(block, i);
            if (codegen_lazy_site) {
                codegen_lazy_list_t *list = codegen_lazy_site;
                int                  k    = 0;

                while (k < list->nr) {
                    if (list->stores[k].ireg == ireg) {
                        list->nr--;
                        for (int j = k; j < list->nr; j++)
                            list->stores[j] = list->stores[j + 1];
                    } else
                        k++;
                }
            }
        } else
            i++;
    }
}
#    endif

static void
lazy_pending_flush_src_slot(codeblock_t *block, int slot)
{
    int i = 0;

    if (!(lazy_copy_src_slots & (1u << slot)))
        return;
    while (i < nr_lazy_pending) {
        if ((lazy_pending[i].kind == LAZY_KIND_COPY) && (lazy_pending[i].src_slot == slot)) {
            int ireg = lazy_pending[i].ireg;

            lazy_pending_store(block, i);
            if (codegen_lazy_site) {
                codegen_lazy_list_t *list = codegen_lazy_site;
                int                  k    = 0;

                while (k < list->nr) {
                    if (list->stores[k].ireg == ireg) {
                        list->nr--;
                        for (int j = k; j < list->nr; j++)
                            list->stores[j] = list->stores[j + 1];
                    } else
                        k++;
                }
            }
        } else
            i++;
    }
}

static void
lazy_pending_store_all(codeblock_t *block)
{
    while (nr_lazy_pending)
        lazy_pending_store(block, 0);
}

/*Store the pending immediates whose memory overlaps ireg's, before ireg is
  loaded from or stored to it*/
static void
lazy_pending_store_overlapping(codeblock_t *block, int ireg)
{
    int i = 0;

    if (!((lazy_pending_mask[0] & ireg_mem_overlap[ireg][0]) | (lazy_pending_mask[1] & ireg_mem_overlap[ireg][1])))
        return;
    while (i < nr_lazy_pending) {
        if (ireg_mem_overlaps(lazy_pending[i].ireg, ireg))
            lazy_pending_store(block, i);
        else
            i++;
    }
}

/*ireg gets a whole new value in a host register, which supersedes its
  pending immediate/copy*/
static void
lazy_pending_drop(int ireg)
{
    if (!(lazy_pending_mask[ireg >> 6] & (1ull << (ireg & 0x3f))))
        return;
    for (int i = 0; i < nr_lazy_pending; i++) {
        if (lazy_pending[i].ireg == ireg) {
            lazy_pending_remove(i);
            return;
        }
    }
}

void
codegen_reg_defer_imm(codeblock_t *block, ir_reg_t ir_reg, uint32_t imm_data)
{
    int ireg = IREG_GET_REG(ir_reg.reg);

    if (ireg_imm_direct[ireg]) {
        codegen_reg_write_imm(block, ir_reg, imm_data);
        return;
    }
    lazy_pending_drop(ireg);
    if (nr_lazy_pending == CODEGEN_LAZY_PENDING_MAX)
        lazy_pending_store(block, 0);
    lazy_pending[nr_lazy_pending].ireg     = ireg;
    lazy_pending[nr_lazy_pending].imm      = imm_data;
    lazy_pending[nr_lazy_pending].kind     = LAZY_KIND_IMM;
    lazy_pending[nr_lazy_pending].src_slot = 0;
    lazy_pending[nr_lazy_pending].src_size = 0;
    nr_lazy_pending++;
    lazy_pending_mask[ireg >> 6] |= 1ull << (ireg & 0x3f);
}

int
codegen_reg_drop_and_defer_imm(codeblock_t *block, ir_reg_t ir_reg, uint32_t imm_data)
{
    int ireg = IREG_GET_REG(ir_reg.reg);

    if ((ireg_data[ireg].type != REG_INTEGER) || ireg_imm_direct[ireg])
        return 0;
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    if (codegen_reg_persistent_host_reg(ireg) >= 0)
        return 0;
#    endif
    if (host_reg_set.pinned & host_reg_set.slots[ireg])
        return 0;
    for (uint16_t slots = host_reg_set.slots[ireg]; slots; slots &= slots - 1) {
        int c = __builtin_ctz(slots);

        if (host_reg_set.regs[c].version <= ir_reg.version - 1) {
            lazy_pending_flush_src_slot(block, c);
            host_reg_assign(&host_reg_set, c, invalid_ir_reg);
            host_reg_set.dirty[c] = 0;
        }
    }
    codegen_reg_defer_imm(block, ir_reg, imm_data);
    return 1;
}

#    ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
int
codegen_reg_defer_copy(codeblock_t *block, ir_reg_t dest_ir, ir_reg_t src_ir, int is_movzx)
{
    int dest_ireg = IREG_GET_REG(dest_ir.reg);
    int src_ireg  = IREG_GET_REG(src_ir.reg);
    int src_size  = IREG_GET_SIZE(src_ir.reg);
    int copy_size = 0;
    int s         = -1;

    if ((dest_ireg != IREG_flags_res) && (dest_ireg != IREG_flags_op1) && (dest_ireg != IREG_flags_op2))
        return 0;
    if (IREG_GET_SIZE(dest_ir.reg) != IREG_SIZE_L)
        return 0;
    if (ireg_data[src_ireg].type != REG_INTEGER)
        return 0;
    if (is_movzx) {
        if (src_size == IREG_SIZE_W)
            copy_size = 1;
        else if (src_size == IREG_SIZE_B)
            copy_size = 2;
        else if (src_size == IREG_SIZE_BH)
            copy_size = 3;
        else
            return 0;
    } else {
        if (src_size != IREG_SIZE_L)
            return 0;
        copy_size = 0;
    }

    /* Find src_ir already resident in a host GPR with exact version. */
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    {
        int ph = codegen_reg_persistent_host_reg(src_ireg);
        if (ph >= 0) {
            if ((copy_size == 3) && (ph & ~3))
                return 0;
            reg_version[src_ireg][src_ir.version].refcount--;
            for (uint16_t slots = host_reg_set.slots[dest_ireg]; slots; slots &= slots - 1) {
                int c = __builtin_ctz(slots);
                if (host_reg_set.regs[c].version <= dest_ir.version - 1) {
                    lazy_pending_flush_src_slot(block, c);
                    host_reg_assign(&host_reg_set, c, invalid_ir_reg);
                    host_reg_set.dirty[c] = 0;
                }
            }
            lazy_pending_drop(dest_ireg);
            if (nr_lazy_pending == CODEGEN_LAZY_PENDING_MAX)
                lazy_pending_store(block, 0);
            lazy_pending[nr_lazy_pending].ireg     = dest_ireg;
            lazy_pending[nr_lazy_pending].imm      = 0;
            lazy_pending[nr_lazy_pending].kind     = LAZY_KIND_COPY;
            lazy_pending[nr_lazy_pending].src_slot = (uint8_t) (0x80u | (uint8_t) ph);
            lazy_pending[nr_lazy_pending].src_size = (uint8_t) copy_size;
            nr_lazy_pending++;
            lazy_pending_mask[dest_ireg >> 6] |= 1ull << (dest_ireg & 0x3f);
            lazy_copy_src_persistent |= (uint16_t) (1u << ph);
            return 1;
        }
    }
#    endif
    for (uint16_t slots = host_reg_set.slots[src_ireg]; slots; slots &= slots - 1) {
        int c = __builtin_ctz(slots);

        if (host_reg_set.regs[c].version == src_ir.version) {
            s = c;
            break;
        }
    }
    if (s < 0)
        return 0;
    if ((copy_size == 3) && (host_reg_set.reg_list[s].reg & ~3))
        return 0;

    /* Consume this uop's read of src_ir. */
    reg_version[src_ireg][src_ir.version].refcount--;
    host_reg_set.last_use[s] = ++host_reg_set.use_clock;

    /* Drop any stale host slot holding dest_ireg (refcount == 0). */
    for (uint16_t slots = host_reg_set.slots[dest_ireg]; slots; slots &= slots - 1) {
        int c = __builtin_ctz(slots);

        if (host_reg_set.regs[c].version <= dest_ir.version - 1) {
            lazy_pending_flush_src_slot(block, c);
            host_reg_assign(&host_reg_set, c, invalid_ir_reg);
            host_reg_set.dirty[c] = 0;
        }
    }

    lazy_pending_drop(dest_ireg);
    if (nr_lazy_pending == CODEGEN_LAZY_PENDING_MAX)
        lazy_pending_store(block, 0);
    lazy_pending[nr_lazy_pending].ireg     = dest_ireg;
    lazy_pending[nr_lazy_pending].imm      = 0;
    lazy_pending[nr_lazy_pending].kind     = LAZY_KIND_COPY;
    lazy_pending[nr_lazy_pending].src_slot = (uint8_t) s;
    lazy_pending[nr_lazy_pending].src_size = (uint8_t) copy_size;
    nr_lazy_pending++;
    lazy_pending_mask[dest_ireg >> 6] |= 1ull << (dest_ireg & 0x3f);
    lazy_copy_src_slots |= (uint16_t) (1u << s);
    return 1;
}

void
codegen_reg_discard_oldpc(void)
{
    lazy_pending_drop(IREG_oldpc);
    for (uint16_t slots = host_reg_set.slots[IREG_oldpc]; slots; slots &= slots - 1) {
        int c = __builtin_ctz(slots);
        if (!ir_get_refcount(host_reg_set.regs[c]) && !(lazy_copy_src_slots & (1u << c))) {
            host_reg_set.dirty[c] = 0;
            host_reg_assign(&host_reg_set, c, invalid_ir_reg);
        }
    }
}

#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
codegen_lazy_list_t codegen_exit_sunk_flags;

static inline int
ireg_is_sinkable_flag(int ireg)
{
    return (ireg == IREG_flags_op) || (ireg == IREG_flags_res) ||
           (ireg == IREG_flags_op1) || (ireg == IREG_flags_op2);
}

static inline int host_reg_needs_writeback(const host_reg_set_t *reg_set, int c);

void
codegen_reg_flush_invalidate_sink_flags(UNUSED(ir_data_t *ir), codeblock_t *block,
                                        codegen_lazy_list_t *sunk_flags, int avoid_eax)
{
    host_reg_set_t *reg_set;
    int             c;
    int             cycles_reg = -1;
    int             cycles_cnt = 0;
    int             pc_reg     = -1;
    int             pc_cnt     = 0;

    sunk_flags->nr = 0;
    reg_set        = &host_reg_set;
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (!ir_reg_is_invalid(reg_set->regs[c])) {
            const int r = IREG_GET_REG(reg_set->regs[c].reg);
            if (r == IREG_cycles) {
                cycles_reg = reg_set->reg_list[c].reg;
                cycles_cnt++;
            } else if (r == IREG_pc) {
                pc_reg = reg_set->reg_list[c].reg;
                pc_cnt++;
            }
        }
    }
    const int skip_eax = avoid_eax || (cycles_cnt != 1);

    /* Partition lazy_pending[]: sink flags_{op,res,op1,op2} into sunk_flags,
       store everything else eagerly. */
    {
        int i = 0;
        while (i < nr_lazy_pending) {
            const int ireg = lazy_pending[i].ireg;
            if (ireg_is_sinkable_flag(ireg) && (sunk_flags->nr < CODEGEN_LAZY_STORES_MAX)) {
                if (lazy_pending[i].kind == LAZY_KIND_COPY) {
                    const int hreg =
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                        (lazy_pending[i].src_slot & 0x80u) ? (int) (lazy_pending[i].src_slot & 0x7fu) :
#    endif
                        host_reg_set.reg_list[lazy_pending[i].src_slot].reg;
                    if (skip_eax && (hreg == 0)) {
                        lazy_pending_store(block, i);
                        continue;
                    }
                    sunk_flags->stores[sunk_flags->nr].ireg      = ireg;
                    sunk_flags->stores[sunk_flags->nr].host_reg  = hreg;
                    sunk_flags->stores[sunk_flags->nr].imm       = 0;
                    sunk_flags->stores[sunk_flags->nr].copy_size = lazy_pending[i].src_size;
                    sunk_flags->nr++;
                } else {
                    sunk_flags->stores[sunk_flags->nr].ireg      = ireg;
                    sunk_flags->stores[sunk_flags->nr].host_reg  = CODEGEN_LAZY_IMM;
                    sunk_flags->stores[sunk_flags->nr].imm       = lazy_pending[i].imm;
                    sunk_flags->stores[sunk_flags->nr].copy_size = 0;
                    sunk_flags->nr++;
                }
                lazy_pending_remove(i);
            } else {
                lazy_pending_store(block, i);
            }
        }
    }

    for (c = 0; c < reg_set->nr_regs; c++) {
        if (host_reg_needs_writeback(reg_set, c)) {
            const int ireg = IREG_GET_REG(reg_set->regs[c].reg);
            const int hreg = reg_set->reg_list[c].reg;
            if (ireg_is_sinkable_flag(ireg) && !(skip_eax && (hreg == 0)) &&
                (sunk_flags->nr < CODEGEN_LAZY_STORES_MAX)) {
                sunk_flags->stores[sunk_flags->nr].ireg      = ireg;
                sunk_flags->stores[sunk_flags->nr].host_reg  = hreg;
                sunk_flags->stores[sunk_flags->nr].imm       = 0;
                sunk_flags->stores[sunk_flags->nr].copy_size = 0;
                sunk_flags->nr++;
            } else {
#ifdef CODEGEN_PROFILE
                codegen_profile.gpr_flushes++;
#endif
                codegen_reg_writeback(reg_set, block, c, 1);
            }
        }
        host_reg_assign(reg_set, c, invalid_ir_reg);
        reg_set->dirty[c] = 0;
    }
    codegen_cycles_host_reg = (cycles_cnt == 1) ? cycles_reg : -1;
    codegen_pc_host_reg     = (pc_cnt == 1) ? pc_reg : -1;

    reg_set = &host_fp_reg_set;
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
            codegen_profile.xmm_flushes++;
#endif
            codegen_reg_writeback(reg_set, block, c, 1);
        }
#ifdef CODEGEN_PROFILE
        if (!ir_reg_is_invalid(reg_set->regs[c]))
            codegen_profile.xmm_evictions++;
#endif
        host_reg_assign(reg_set, c, invalid_ir_reg);
        reg_set->dirty[c] = 0;
    }
}

static int
ireg_native_size_bits(int ireg)
{
    switch (ireg_data[ireg].native_size) {
        case REG_BYTE:
        case REG_FPU_ST_BYTE:
            return IREG_SIZE_B;
        case REG_WORD:
            return IREG_SIZE_W;
        case REG_DWORD:
            return IREG_SIZE_L;
        case REG_POINTER:
            return (sizeof(void *) == 4) ? IREG_SIZE_L : IREG_SIZE_Q;
        case REG_QWORD:
        case REG_FPU_ST_QWORD:
            return IREG_SIZE_Q;
        case REG_DOUBLE:
        case REG_FPU_ST_DOUBLE:
            return IREG_SIZE_D;
        default:
            return IREG_SIZE_L;
    }
}

int
codegen_reg_is_pinned(int ireg)
{
    const host_reg_set_t *reg_set = (ireg_data[ireg].type == REG_INTEGER) ? &host_reg_set : &host_fp_reg_set;

    return (reg_set->pinned & reg_set->slots[ireg]) != 0;
}

static inline int
mask_has_ireg(const uint64_t mask[2], int r)
{
    return (mask[r >> 6] & (1ull << (r & 0x3f))) != 0;
}

void
codegen_reg_loop_prepare(codeblock_t *block, const uint64_t hot_mask[2], const uint64_t written_mask[2],
                         const uint8_t in_ver[IREG_COUNT], int pin_slot_out[IREG_COUNT])
{
    host_reg_set_t *sets[2] = { &host_reg_set, &host_fp_reg_set };

    for (int r = 0; r < IREG_COUNT; r++)
        pin_slot_out[r] = -1;

    lazy_pending_store_all(block);
    host_reg_uop_bh_mask   = 0;
    host_reg_set.pinned    = 0;
    host_fp_reg_set.pinned        = 0;
    host_reg_set.locked           = 0;
    host_fp_reg_set.locked        = 0;

    /* Flush and evict all non-hot slots; retain hot slots that already hold
       in_ver[r] (writing back read-only hot slots once if dirty). Never pin a
       high-byte-accessed GPR in a NO_HIGH_BYTE slot. */
    for (int si = 0; si < 2; si++) {
        host_reg_set_t *reg_set = sets[si];

        for (int c = 0; c < reg_set->nr_regs; c++) {
            if (ir_reg_is_invalid(reg_set->regs[c]))
                continue;
            const int r = IREG_GET_REG(reg_set->regs[c].reg);
            if (mask_has_ireg(hot_mask, r) && (pin_slot_out[r] < 0) &&
                (reg_set->regs[c].version == in_ver[r]) &&
                !((si == 0) && ireg_is_high_byte_accessed(r) && (reg_set->reg_list[c].flags & HOST_REG_FLAG_NO_HIGH_BYTE))) {
                if (!mask_has_ireg(written_mask, r) && reg_set->dirty[c]) {
                    codegen_reg_writeback(reg_set, block, c, 0);
                }
                reg_set->pinned |= (uint16_t) (1u << c);
                pin_slot_out[r]  = c;
            } else {
                if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
                    if (si == 0)
                        codegen_profile.gpr_flushes++;
                    else
                        codegen_profile.xmm_flushes++;
#endif
                    codegen_reg_writeback(reg_set, block, c, 1);
                } else {
                    host_reg_assign(reg_set, c, invalid_ir_reg);
                    reg_set->dirty[c] = 0;
                }
            }
        }
    }

    /* Pre-load any hot register not yet resident: pass 0 loads high-byte GPRs
       first so they strictly claim EAX/EDX before non-high-byte GPRs. */
    for (int pass = 0; pass < 2; pass++) {
        for (int r = 0; r < IREG_COUNT; r++) {
            if (!mask_has_ireg(hot_mask, r) || (pin_slot_out[r] >= 0))
                continue;
            const int is_hb = (ireg_data[r].type == REG_INTEGER) && ireg_is_high_byte_accessed(r);
            if ((pass == 0) != is_hb)
                continue;

            host_reg_set_t *reg_set = (ireg_data[r].type == REG_INTEGER) ? &host_reg_set : &host_fp_reg_set;
            ir_reg_t        ir_r;
            ir_reg_t        ir_check;
            ir_r.reg         = r | ireg_native_size_bits(r);
            ir_r.version     = in_ver[r];
            ir_check.reg     = r | (is_hb ? IREG_SIZE_BH : ireg_native_size_bits(r));
            ir_check.version = in_ver[r];

            int c = reg_set->nr_regs;
            for (int s = 0; s < reg_set->nr_regs; s++) {
                if (ir_reg_is_invalid(reg_set->regs[s]) && !(reg_set->pinned & (1u << s)) && host_reg_can_hold(reg_set, s, ir_check)) {
                    c = s;
                    break;
                }
            }
#ifndef RELEASE_BUILD
            if (c == reg_set->nr_regs)
                fatal("codegen_reg_loop_prepare - out of host registers for ireg %i\n", r);
#endif
#ifdef CODEGEN_PROFILE
            if (reg_set == &host_fp_reg_set)
                codegen_profile.xmm_reloads++;
            else
                codegen_profile.gpr_reloads++;
#endif
            codegen_reg_load(reg_set, block, c, ir_r);
            reg_set->dirty[c]    = 0;
            reg_set->last_use[c] = ++reg_set->use_clock;
            reg_set->pinned     |= (uint16_t) (1u << c);
            pin_slot_out[r]      = c;
        }
    }

    /* Mark every loop-written pinned register dirty at loop_header so cold
       exits and lazy fault stubs always flush values written on iterations 2+. */
    for (int r = 0; r < IREG_COUNT; r++) {
        if (pin_slot_out[r] < 0)
            continue;
        host_reg_set_t *reg_set = (ireg_data[r].type == REG_INTEGER) ? &host_reg_set : &host_fp_reg_set;
        reg_set->dirty[pin_slot_out[r]] = mask_has_ireg(written_mask, r) ? 1 : 0;
    }
}

void
codegen_reg_loop_backedge_flush(codeblock_t *block, int *cycles_hreg_out, int keep_flags_for_exit)
{
    host_reg_set_t *sets[2]  = { &host_reg_set, &host_fp_reg_set };
    int             cyc_hreg = -1;

    if (host_reg_set.slots[IREG_cycles] && !(host_reg_set.slots[IREG_cycles] & (host_reg_set.slots[IREG_cycles] - 1))) {
        int c    = __builtin_ctz(host_reg_set.slots[IREG_cycles]);
        cyc_hreg = host_reg_set.reg_list[c].reg;
    }

    codegen_reg_discard_oldpc();
    /* IREG_eaaddr is never live across guest instructions; drop it from
       lazy_pending and unpinned host slots so the backedge never stores it. */
    lazy_pending_drop(IREG_eaaddr);
    for (uint16_t slots = host_reg_set.slots[IREG_eaaddr]; slots; slots &= slots - 1) {
        int c = __builtin_ctz(slots);
        if (!(host_reg_set.pinned & (1u << c)) && !(lazy_copy_src_slots & (1u << c))) {
            host_reg_set.dirty[c] = 0;
            host_reg_assign(&host_reg_set, c, invalid_ir_reg);
        }
    }

    if (keep_flags_for_exit) {
        int i = 0;
        while (i < nr_lazy_pending) {
            if (ireg_is_sinkable_flag(lazy_pending[i].ireg))
                i++;
            else
                lazy_pending_store(block, i);
        }
    } else {
        lazy_pending_store_all(block);
    }

    for (int si = 0; si < 2; si++) {
        host_reg_set_t *reg_set = sets[si];

        for (int c = 0; c < reg_set->nr_regs; c++) {
            if (reg_set->pinned & (1u << c))
                continue;
            if (keep_flags_for_exit && (si == 0)) {
                if (!ir_reg_is_invalid(reg_set->regs[c]) && ireg_is_sinkable_flag(IREG_GET_REG(reg_set->regs[c].reg)))
                    continue;
                if (lazy_copy_src_slots & (1u << c))
                    continue;
            }
            if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
                if (si == 0)
                    codegen_profile.gpr_flushes++;
                else
                    codegen_profile.xmm_flushes++;
#endif
                codegen_reg_writeback(reg_set, block, c, 1);
            } else {
                host_reg_assign(reg_set, c, invalid_ir_reg);
                reg_set->dirty[c] = 0;
            }
        }
    }

    *cycles_hreg_out = cyc_hreg;
}

void
codegen_reg_loop_unpin(void)
{
    host_reg_set.pinned    = 0;
    host_fp_reg_set.pinned = 0;
}
#    endif

void
codegen_reg_kill_dead_flags(uint8_t kill_mask)
{
    static const int flag_iregs[4] = { IREG_flags_op, IREG_flags_res, IREG_flags_op1, IREG_flags_op2 };

    if (!kill_mask)
        return;
    for (int i = 0; i < 4; i++) {
        int ireg;

        if (!(kill_mask & (1u << i)))
            continue;
        ireg = flag_iregs[i];
        lazy_pending_drop(ireg);
        for (uint16_t slots = host_reg_set.slots[ireg]; slots; slots &= slots - 1) {
            int c = __builtin_ctz(slots);

            if (!ir_get_refcount(host_reg_set.regs[c]) && !(lazy_copy_src_slots & (1u << c))) {
                host_reg_set.dirty[c] = 0;
                host_reg_assign(&host_reg_set, c, invalid_ir_reg);
            }
        }
    }
}
#    endif

static void
lazy_store_host(codeblock_t *block, int ireg, int host_reg, int copy_size)
{
    void *p = ireg_data[ireg].p;

    if (copy_size) {
        lazy_store_host_copy(block, ireg, host_reg, copy_size);
        return;
    }

    switch (ireg_data[ireg].native_size) {
        case REG_BYTE:
            codegen_direct_write_8(block, p, host_reg);
            break;
        case REG_WORD:
            codegen_direct_write_16(block, p, host_reg);
            break;
        case REG_DWORD:
            codegen_direct_write_32(block, p, host_reg);
            break;
        case REG_POINTER:
            codegen_direct_write_ptr(block, p, host_reg);
            break;
        case REG_QWORD:
            codegen_direct_write_64(block, p, host_reg);
            break;
        case REG_DOUBLE:
            codegen_direct_write_double(block, p, host_reg);
            break;
        case REG_FPU_ST_BYTE:
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_write_8(block, &cpu_state.tag[ireg & 7], host_reg);
            else
                codegen_direct_write_st_8(block, &cpu_state.tag[0], ireg & 7, host_reg);
            break;
        case REG_FPU_ST_QWORD:
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_write_64(block, &cpu_state.MM[ireg & 7], host_reg);
            else
                codegen_direct_write_st_64(block, &cpu_state.MM[0], ireg & 7, host_reg);
            break;
        case REG_FPU_ST_DOUBLE:
            if (block->flags & CODEBLOCK_STATIC_TOP)
                codegen_direct_write_double(block, &cpu_state.ST[ireg & 7], host_reg);
            else
                codegen_direct_write_st_double(block, &cpu_state.ST[0], ireg & 7, host_reg);
            break;
        default:
            fatal("lazy_store_host - native_size=%i\n", ireg_data[ireg].native_size);
    }
}

void
codegen_reg_lazy_stores(codeblock_t *block, const codegen_lazy_list_t *list)
{
    for (int i = 0; i < list->nr; i++) {
        const codegen_lazy_store_t *store = &list->stores[i];

        if (store->host_reg == CODEGEN_LAZY_IMM) {
            ir_reg_t ir_reg;

            ir_reg.reg     = store->ireg;
            ir_reg.version = 0;
            codegen_reg_write_imm(block, ir_reg, store->imm);
        } else
            lazy_store_host(block, store->ireg, store->host_reg, store->copy_size);
    }
}
#endif

static void
alloc_reg(ir_reg_t ir_reg)
{
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    if (codegen_reg_persistent_host_reg(IREG_GET_REG(ir_reg.reg)) >= 0)
        return;
#endif
    host_reg_set_t *reg_set = get_reg_set(ir_reg);
    uint16_t        slots   = reg_set->slots[IREG_GET_REG(ir_reg.reg)];

    if (slots) {
        int c = __builtin_ctz(slots);

#ifndef RELEASE_BUILD
        if (reg_set->regs[c].version != ir_reg.version)
            fatal("alloc_reg - host_regs[c].version != ir_reg.version  %i %p %p  %i %i\n", c, reg_set, &host_reg_set, reg_set->regs[c].reg, ir_reg.reg);
#endif
        reg_set->locked |= (1 << c);
    }
}

static void
alloc_dest_reg(ir_reg_t ir_reg, int dest_reference)
{
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    if (codegen_reg_persistent_host_reg(IREG_GET_REG(ir_reg.reg)) >= 0)
        return;
#endif
    host_reg_set_t *reg_set = get_reg_set(ir_reg);
    uint16_t        slots   = reg_set->slots[IREG_GET_REG(ir_reg.reg)];

    if (slots) {
        int c = __builtin_ctz(slots);

        if (reg_set->regs[c].version == ir_reg.version) {
            reg_set->locked |= (1 << c);
        } else {
            /*The immediate prior version may have been
              optimised out, so search backwards to find the
              last valid version*/
            int prev_version = ir_reg.version - 1;
            while (prev_version >= 0) {
                const reg_version_t *regv = &reg_version[IREG_GET_REG(reg_set->regs[c].reg)][prev_version];

                if (!(regv->flags & REG_FLAGS_DEAD) && regv->refcount == dest_reference) {
                    reg_set->locked |= (1 << c);
                    return;
                }
                prev_version--;
            }
            fatal("codegen_reg_alloc_register - host_regs[c].version != dest_reg_a.version  %i,%i %i\n", reg_set->regs[c].version, ir_reg.version, dest_reference);
        }
    }
}

static inline int
host_reg_needs_writeback(const host_reg_set_t *reg_set, int c)
{
    int ir_reg;

    if (!reg_set->dirty[c] || ir_reg_is_invalid(reg_set->regs[c]))
        return 0;
    ir_reg = IREG_GET_REG(reg_set->regs[c].reg);
    return ir_get_refcount(reg_set->regs[c]) || !ireg_data[ir_reg].is_volatile;
}

/*Ensure every dynamic BH/CH/DH operand of the upcoming uop can reside in a
  high-byte-capable host GPR (EAX/EDX) without exhausting slots when 3 dynamic
  HB regs are live in the same block:
  1. Vacate any unpinned HB slot holding a register outside bh_mask.
  2. Flush/evict any bh_mask register currently sitting in a NO_HIGH_BYTE slot
     so alloc_read_reg/alloc_write_reg reloads it directly into EAX/EDX.
  3. Record host_reg_uop_bh_mask = bh_mask so all operands touching a bh_mask
     register (even via BL/BX/EBX in e.g. ADD BL, BH or MOV BH, BL) allocate in
     EAX/EDX while all other operands allocate strictly in NO_HIGH_BYTE slots.*/
void
codegen_reg_prepare_bh(codeblock_t *block, ir_reg_t dest_reg_a, ir_reg_t src_reg_a, ir_reg_t src_reg_b, ir_reg_t src_reg_c)
{
    const ir_reg_t ops[4]  = { src_reg_a, src_reg_b, src_reg_c, dest_reg_a };
    uint32_t       bh_mask = 0;

    host_reg_uop_bh_mask = 0;
    for (int i = 0; i < 4; i++) {
        if (!ir_reg_is_invalid(ops[i]) && (IREG_GET_SIZE(ops[i].reg) == IREG_SIZE_BH)) {
            int r = IREG_GET_REG(ops[i].reg);
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
            if (codegen_reg_persistent_host_reg(r) >= 0)
                continue;
#endif
            if ((unsigned) r < 32u)
                bh_mask |= 1u << r;
        }
    }
    if (!bh_mask)
        return;

    for (int s = 0; s < host_reg_set.nr_regs; s++) {
        if (ir_reg_is_invalid(host_reg_set.regs[s]))
            continue;
        int r      = IREG_GET_REG(host_reg_set.regs[s].reg);
        int in_bh  = ((unsigned) r < 32u) && ((bh_mask & (1u << r)) != 0);
        if (host_reg_set.pinned & (1u << s)) {
#ifndef RELEASE_BUILD
            if (in_bh && (host_reg_set.reg_list[s].flags & HOST_REG_FLAG_NO_HIGH_BYTE))
                fatal("codegen_reg_prepare_bh: pinned BH ireg %i in NO_HIGH_BYTE slot %i\n", r, s);
#endif
            continue;
        }
        if (!(host_reg_set.reg_list[s].flags & HOST_REG_FLAG_NO_HIGH_BYTE)) {
            /*HB slot holding a non-BH register: vacate it for this uop.*/
            if (!in_bh) {
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
                lazy_pending_flush_src_slot(block, s);
#endif
                if (host_reg_needs_writeback(&host_reg_set, s))
                    codegen_reg_writeback(&host_reg_set, block, s, 1);
                else {
                    host_reg_assign(&host_reg_set, s, invalid_ir_reg);
                    host_reg_set.dirty[s] = 0;
                }
            }
        } else if (in_bh) {
            /*BH operand currently in a NO_HIGH_BYTE slot: evict so it reloads into EAX/EDX.*/
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
            lazy_pending_flush_src_slot(block, s);
#endif
            if (host_reg_needs_writeback(&host_reg_set, s))
                codegen_reg_writeback(&host_reg_set, block, s, 1);
            else {
                host_reg_assign(&host_reg_set, s, invalid_ir_reg);
                host_reg_set.dirty[s] = 0;
            }
        }
    }
    host_reg_uop_bh_mask = bh_mask;
}

void
codegen_reg_end_bh(void)
{
    host_reg_uop_bh_mask = 0;
}

void
codegen_reg_alloc_register(ir_reg_t dest_reg_a, ir_reg_t src_reg_a, ir_reg_t src_reg_b, ir_reg_t src_reg_c)
{
    int dest_reference = 0;

    host_reg_set.locked    = 0;
    host_fp_reg_set.locked = 0;

    if (!ir_reg_is_invalid(dest_reg_a)) {
        if (!ir_reg_is_invalid(src_reg_a) && IREG_GET_REG(src_reg_a.reg) == IREG_GET_REG(dest_reg_a.reg) && src_reg_a.version == dest_reg_a.version - 1)
            dest_reference++;
        if (!ir_reg_is_invalid(src_reg_b) && IREG_GET_REG(src_reg_b.reg) == IREG_GET_REG(dest_reg_a.reg) && src_reg_b.version == dest_reg_a.version - 1)
            dest_reference++;
        if (!ir_reg_is_invalid(src_reg_c) && IREG_GET_REG(src_reg_c.reg) == IREG_GET_REG(dest_reg_a.reg) && src_reg_c.version == dest_reg_a.version - 1)
            dest_reference++;
    }
    if (!ir_reg_is_invalid(src_reg_a))
        alloc_reg(src_reg_a);
    if (!ir_reg_is_invalid(src_reg_b))
        alloc_reg(src_reg_b);
    if (!ir_reg_is_invalid(src_reg_c))
        alloc_reg(src_reg_c);
    if (!ir_reg_is_invalid(dest_reg_a))
        alloc_dest_reg(dest_reg_a, dest_reference);
}

/*Pick a host register slot for ir_reg:
  1. First unused compatible slot (NO_HIGH_BYTE slots appear first in the list).
  2. Ranked eviction among unlocked compatible slots:
       tier 0: no spill needed & refcount == 0 (dead clean / dead volatile temp)
       tier 1: no spill needed & refcount > 0  (clean live)
       tier 2: spill needed    & refcount == 0 (dirty permanent, no future reads)
       tier 3: spill needed    & refcount > 0  (dirty live)
     Within each tier, prefer NO_HIGH_BYTE slots when ir_reg does not need
     high-byte access (preserving EBX/EAX/EDX for IREG_EAX..EBX), and break
     ties by LRU (smallest last_use).*/
static int
host_reg_pick_victim(const host_reg_set_t *reg_set, ir_reg_t ir_reg)
{
    int      c;
    int      best      = reg_set->nr_regs;
    int      best_rank = 100;
    uint32_t best_use  = UINT32_MAX;
    int      incoming_hb = ireg_is_high_byte_accessed(IREG_GET_REG(ir_reg.reg));

    /*Prefer free high-byte slots first for high-byte-accessed registers so
      normal 1-2 HB blocks stay in EAX/EDX with zero migrations.*/
    if ((reg_set == &host_reg_set) && incoming_hb && !host_reg_uop_bh_mask) {
        for (c = 0; c < reg_set->nr_regs; c++) {
            if (ir_reg_is_invalid(reg_set->regs[c]) && !(reg_set->reg_list[c].flags & HOST_REG_FLAG_NO_HIGH_BYTE) && host_reg_can_hold(reg_set, c, ir_reg))
                return c;
        }
    }
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (ir_reg_is_invalid(reg_set->regs[c]) && host_reg_can_hold(reg_set, c, ir_reg))
            return c;
    }

    for (c = 0; c < reg_set->nr_regs; c++) {
        if ((reg_set->locked & (1 << c)) || (reg_set->pinned & (1 << c)) || !host_reg_can_hold(reg_set, c, ir_reg))
            continue;
        int      needs_wb   = host_reg_needs_writeback(reg_set, c) ? 1 : 0;
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
        if ((reg_set == &host_reg_set) && (lazy_copy_src_slots & (1u << c)))
            needs_wb = 1;
#endif
        int      live_ref   = ir_get_refcount(reg_set->regs[c]) ? 1 : 0;
        int      tier       = (needs_wb << 1) | live_ref;
        int      protect_hb = (!incoming_hb && !(reg_set->reg_list[c].flags & HOST_REG_FLAG_NO_HIGH_BYTE)) ? 1 : 0;
        int      rank       = (tier << 1) | protect_hb;
        uint32_t use        = reg_set->last_use[c];

        if ((rank < best_rank) || ((rank == best_rank) && (use < best_use))) {
            best      = c;
            best_rank = rank;
            best_use  = use;
        }
    }
    return best;
}

ir_host_reg_t
codegen_reg_alloc_read_reg(codeblock_t *block, ir_reg_t ir_reg, int *host_reg_idx)
{
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    {
        int r  = IREG_GET_REG(ir_reg.reg);
        int ph = codegen_reg_persistent_host_reg(r);
        if (ph >= 0) {
#    ifdef CODEGEN_PROFILE
            codegen_profile.gpr_hits++;
#    endif
            reg_version[r][ir_reg.version].refcount--;
#    ifndef RELEASE_BUILD
            if (reg_version[r][ir_reg.version].refcount == (uint16_t) -1)
                fatal("codegen_reg_alloc_read_reg persistent - refcount < 0\n");
#    endif
            if (host_reg_idx)
                *host_reg_idx = -1;
            return ph | IREG_GET_SIZE(ir_reg.reg);
        }
    }
#endif
    host_reg_set_t *reg_set = get_reg_set(ir_reg);
    int             c;

    /*Search for required register*/
    c = reg_set->nr_regs;
    for (uint16_t slots = reg_set->slots[IREG_GET_REG(ir_reg.reg)]; slots; slots &= slots - 1) {
        int s = __builtin_ctz(slots);

        if (reg_set->regs[s].version == ir_reg.version) {
            c = s;
            break;
        }

        if (reg_set->regs[s].version <= ir_reg.version) {
            reg_version[IREG_GET_REG(reg_set->regs[s].reg)][reg_set->regs[s].version].refcount++;
            c = s;
            break;
        }

#ifndef RELEASE_BUILD
        if (reg_version[IREG_GET_REG(reg_set->regs[s].reg)][reg_set->regs[s].version].refcount)
            fatal("codegen_reg_alloc_read_reg - version mismatch!\n");
#endif
    }

    if (c == reg_set->nr_regs) {
        c = host_reg_pick_victim(reg_set, ir_reg);
#ifndef RELEASE_BUILD
        if (c == reg_set->nr_regs)
            fatal("codegen_reg_alloc_read_reg - out of registers\n");
#endif
        if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
            if (reg_set == &host_fp_reg_set)
                codegen_profile.xmm_spills++;
            else
                codegen_profile.gpr_spills++;
#endif
            codegen_reg_writeback(reg_set, block, c, 1);
        }
#ifdef CODEGEN_PROFILE
        if (reg_set == &host_fp_reg_set)
            codegen_profile.xmm_reloads++;
        else
            codegen_profile.gpr_reloads++;
#endif
        codegen_reg_load(reg_set, block, c, ir_reg);
        reg_set->locked |= (1 << c);
        reg_set->dirty[c] = 0;
    }
#ifdef CODEGEN_PROFILE
    else {
        if (reg_set == &host_fp_reg_set)
            codegen_profile.xmm_hits++;
        else
            codegen_profile.gpr_hits++;
    }
#endif

    reg_set->last_use[c] = ++reg_set->use_clock;

    reg_version[IREG_GET_REG(reg_set->regs[c].reg)][reg_set->regs[c].version].refcount--;
#ifndef RELEASE_BUILD
    if (reg_version[IREG_GET_REG(reg_set->regs[c].reg)][reg_set->regs[c].version].refcount == (uint16_t) -1)
        fatal("codegen_reg_alloc_read_reg - refcount < 0\n");
#endif

#ifndef RELEASE_BUILD
    if ((reg_set == &host_reg_set) && (IREG_GET_SIZE(ir_reg.reg) == IREG_SIZE_BH) &&
        (reg_set->reg_list[c].flags & HOST_REG_FLAG_NO_HIGH_BYTE))
        fatal("codegen_reg_alloc_read_reg: BH ireg %i in NO_HIGH_BYTE slot %i (hreg %i)\n",
              IREG_GET_REG(ir_reg.reg), c, reg_set->reg_list[c].reg);
#endif

    if (host_reg_idx)
        *host_reg_idx = c;
    return reg_set->reg_list[c].reg | IREG_GET_SIZE(ir_reg.reg);
}

ir_host_reg_t
codegen_reg_alloc_write_reg(codeblock_t *block, ir_reg_t ir_reg)
{
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    {
        int r  = IREG_GET_REG(ir_reg.reg);
        int ph = codegen_reg_persistent_host_reg(r);
        if (ph >= 0) {
#    ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
            lazy_pending_flush_persistent(block, ph);
#    endif
#    ifndef RELEASE_BUILD
            if (ir_reg.version > 0) {
                int pv = ir_reg.version - 1;
                while (pv >= 0 && (reg_version[r][pv].flags & REG_FLAGS_DEAD))
                    pv--;
                if ((pv >= 0) && reg_version[r][pv].refcount)
                    fatal("codegen_reg_alloc_write_reg persistent - overlapping live version %i.%i (ref=%i)\n",
                          r, pv, reg_version[r][pv].refcount);
            }
#    endif
#    ifdef CODEGEN_PROFILE
            codegen_profile.gpr_hits++;
#    endif
            return ph | IREG_GET_SIZE(ir_reg.reg);
        }
    }
#endif
    host_reg_set_t *reg_set = get_reg_set(ir_reg);
    int             c;

    /*An x87 tag is a byte written as 32 bits, the whole of its host register:
      nothing of the old one is left to read in*/
    if (!reg_is_native_size(ir_reg) && !((ireg_data[IREG_GET_REG(ir_reg.reg)].native_size == REG_FPU_ST_BYTE) && (IREG_GET_SIZE(ir_reg.reg) == IREG_SIZE_L))) {
        /*Read in parent register so we can do partial accesses to it*/
        ir_reg_t parent_reg;

        parent_reg.reg     = IREG_GET_REG(ir_reg.reg) | ((IREG_GET_SIZE(ir_reg.reg) == IREG_SIZE_BH) ? IREG_SIZE_BH : IREG_SIZE_L);
        parent_reg.version = ir_reg.version - 1;
        reg_version[IREG_GET_REG(ir_reg.reg)][ir_reg.version - 1].refcount++;

        codegen_reg_alloc_read_reg(block, parent_reg, &c);

#ifndef RELEASE_BUILD
        if (IREG_GET_REG(reg_set->regs[c].reg) != IREG_GET_REG(ir_reg.reg) || reg_set->regs[c].version > ir_reg.version - 1)
            fatal("codegen_reg_alloc_write_reg sub_reg - doesn't match  %i %02x.%i %02x.%i\n", c,
                  reg_set->regs[c].reg, reg_set->regs[c].version,
                  ir_reg.reg, ir_reg.version);
#endif

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
        if (reg_set == &host_reg_set)
            lazy_pending_flush_src_slot(block, c);
#endif
        host_reg_assign(reg_set, c, ir_reg);
        reg_set->dirty[c]    = 1;
        reg_set->last_use[c] = ++reg_set->use_clock;
        return reg_set->reg_list[c].reg | IREG_GET_SIZE(ir_reg.reg);
    }

    /*Search for previous version in host register*/
    c = reg_set->nr_regs;
    for (uint16_t slots = reg_set->slots[IREG_GET_REG(ir_reg.reg)]; slots; slots &= slots - 1) {
        int s = __builtin_ctz(slots);

        if (reg_set->regs[s].version <= ir_reg.version - 1) {
#ifndef RELEASE_BUILD
            if (reg_version[IREG_GET_REG(reg_set->regs[s].reg)][reg_set->regs[s].version].refcount != 0)
                fatal("codegen_reg_alloc_write_reg - previous version refcount != 0\n");
#endif
            c = s;
            break;
        }
    }

    if (c == reg_set->nr_regs) {
        c = host_reg_pick_victim(reg_set, ir_reg);
#ifndef RELEASE_BUILD
        if (c == reg_set->nr_regs)
            fatal("codegen_reg_alloc_write_reg - out of registers\n");
#endif
        if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
            if (reg_set == &host_fp_reg_set)
                codegen_profile.xmm_spills++;
            else
                codegen_profile.gpr_spills++;
#endif
            codegen_reg_writeback(reg_set, block, c, 1);
        }
    }
#ifdef CODEGEN_PROFILE
    else {
        if (reg_set == &host_fp_reg_set)
            codegen_profile.xmm_hits++;
        else
            codegen_profile.gpr_hits++;
    }
#endif

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    if (reg_set == &host_reg_set)
        lazy_pending_flush_src_slot(block, c);
    lazy_pending_drop(IREG_GET_REG(ir_reg.reg));
#endif
    host_reg_assign(reg_set, c, ir_reg);
    reg_set->dirty[c]    = 1;
    reg_set->last_use[c] = ++reg_set->use_clock;
    return reg_set->reg_list[c].reg | IREG_GET_SIZE(ir_reg.reg);
}

#ifdef CODEGEN_BACKEND_HAS_MOV_IMM
int
codegen_reg_is_loaded(ir_reg_t ir_reg)
{
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    if (codegen_reg_persistent_host_reg(IREG_GET_REG(ir_reg.reg)) >= 0)
        return 1;
#    endif
    const host_reg_set_t *reg_set = get_reg_set(ir_reg);

    /*Search for previous version in host register*/
    for (uint16_t slots = reg_set->slots[IREG_GET_REG(ir_reg.reg)]; slots; slots &= slots - 1) {
        int c = __builtin_ctz(slots);

        if (reg_set->regs[c].version <= ir_reg.version - 1) {
#    ifndef RELEASE_BUILD
            if (reg_version[IREG_GET_REG(reg_set->regs[c].reg)][reg_set->regs[c].version].refcount != 0)
                fatal("codegen_reg_alloc_write_reg - previous version refcount != 0\n");
#    endif
            return 1;
        }
    }
    return 0;
}
#endif

void
codegen_reg_rename(codeblock_t *block, ir_reg_t src, ir_reg_t dst)
{
    host_reg_set_t *reg_set = get_reg_set(src);
    int             c;
    int             target;

#if 0
    pclog("rename: %i.%i -> %i.%i\n", src.reg,src.version, dst.reg, dst.version);
#endif

    /*Search for required register*/
    c = reg_set->nr_regs;
    for (uint16_t slots = reg_set->slots[IREG_GET_REG(src.reg)]; slots; slots &= slots - 1) {
        int s = __builtin_ctz(slots);

        if (reg_set->regs[s].version == src.version) {
            c = s;
            break;
        }
    }
#ifndef RELEASE_BUILD
    if (c == reg_set->nr_regs)
        fatal("codegen_reg_rename: Can't find register to rename\n");
#endif
    target = c;
    if (reg_set->dirty[target])
        codegen_reg_writeback(reg_set, block, target, 0);
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    lazy_pending_drop(IREG_GET_REG(dst.reg));
#endif
    host_reg_assign(reg_set, target, dst);
    reg_set->dirty[target]    = 1;
    reg_set->last_use[target] = ++reg_set->use_clock;
#if 0
    pclog("renamed reg %i dest=%i.%i\n", target, dst.reg, dst.version);
#endif

    /*Invalidate any stale copies of the dest register*/
    for (uint16_t slots = reg_set->slots[IREG_GET_REG(dst.reg)] & ~(1 << target); slots; slots &= slots - 1) {
        c = __builtin_ctz(slots);
        host_reg_assign(reg_set, c, invalid_ir_reg);
        reg_set->dirty[c] = 0;
    }
}

/*The C code behind an order-barrier uop (a memory slow path charging
  timing_misaligned or wait states, a helper) can change cycles in memory,
  which a copy kept in a host register would then overwrite at the next
  cycle flush.*/
void
codegen_reg_drop_cycles(void)
{
    host_reg_set_t *reg_set = &host_reg_set;

    for (int c = 0; c < reg_set->nr_regs; c++) {
        if (!ir_reg_is_invalid(reg_set->regs[c]) && IREG_GET_REG(reg_set->regs[c].reg) == IREG_cycles && !reg_set->dirty[c])
            host_reg_assign(reg_set, c, invalid_ir_reg);
    }
}

void
codegen_reg_flush(UNUSED(ir_data_t *ir), codeblock_t *block)
{
    host_reg_set_t *reg_set;
    int             c;

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    lazy_pending_store_all(block);
#endif
    reg_set = &host_reg_set;
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
            codegen_profile.gpr_flushes++;
#endif
            codegen_reg_writeback(reg_set, block, c, 0);
        } else
            reg_set->dirty[c] = 0;
        /*The C code behind an ordered access (a memory access's slow path,
          a device's handler) charges its own cycles to cpu_state._cycles: a
          copy kept past it would be written back over them*/
        if ((reg_set->reg_list[c].flags & HOST_REG_FLAG_VOLATILE) ||
            (!ir_reg_is_invalid(reg_set->regs[c]) && (IREG_GET_REG(reg_set->regs[c].reg) == IREG_cycles))) {
            host_reg_assign(reg_set, c, invalid_ir_reg);
            reg_set->dirty[c] = 0;
        }
    }

    reg_set = &host_fp_reg_set;
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
            codegen_profile.xmm_flushes++;
#endif
            codegen_reg_writeback(reg_set, block, c, 0);
        } else
            reg_set->dirty[c] = 0;
        if (reg_set->reg_list[c].flags & HOST_REG_FLAG_VOLATILE) {
#ifdef CODEGEN_PROFILE
            if (!ir_reg_is_invalid(reg_set->regs[c]))
                codegen_profile.xmm_evictions++;
#endif
            host_reg_assign(reg_set, c, invalid_ir_reg);
            reg_set->dirty[c] = 0;
        }
    }
}

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
void
codegen_reg_flush_lazy(ir_data_t *ir, codeblock_t *block)
{
    host_reg_set_t      *reg_set;
    codegen_lazy_list_t *list;
    int                  c;
    uint16_t             deferred    = 0;
    uint16_t             written     = 0;
    uint16_t             fp_deferred = 0;
    uint16_t             fp_written  = 0;

    codegen_lazy_site = NULL;
    if (nr_lazy_lists == CODEGEN_LAZY_SITES_MAX) {
        codegen_reg_flush(ir, block);
        return;
    }

    /*What is not deferred goes first, as codegen_reg_flush does it, so the
      pending immediates it stores are off the list. A write-back changes
      only its own host register's dirty flag, so the dirty registers can be
      sorted before any is written back*/
    reg_set = &host_reg_set;
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (!ir_reg_is_invalid(reg_set->regs[c]) && reg_set->dirty[c]) {
            if (!(lazy_volatile_slots & (1 << c)) && ireg_lazy_deferrable[IREG_GET_REG(reg_set->regs[c].reg)])
                deferred |= (1 << c);
            else if (!(lazy_volatile_slots & (1 << c)) && ireg_data[IREG_GET_REG(reg_set->regs[c].reg)].is_volatile)
                ; /*Non-evicted volatile temp stays dirty in host GPR*/
            else if (host_reg_needs_writeback(reg_set, c))
                written |= (1 << c);
            else
                reg_set->dirty[c] = 0;
        }
    }
    for (; written; written &= written - 1) {
#ifdef CODEGEN_PROFILE
        codegen_profile.gpr_flushes++;
#endif
        codegen_reg_writeback(reg_set, block, __builtin_ctz(written), 0);
    }
    for (uint16_t dropped = lazy_volatile_slots | reg_set->slots[IREG_cycles]; dropped; dropped &= dropped - 1) {
        c = __builtin_ctz(dropped);
        lazy_pending_flush_src_slot(block, c);
        host_reg_assign(reg_set, c, invalid_ir_reg);
        reg_set->dirty[c] = 0;
    }

    reg_set = &host_fp_reg_set;
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (!ir_reg_is_invalid(reg_set->regs[c]) && reg_set->dirty[c]) {
            int ireg = IREG_GET_REG(reg_set->regs[c].reg);

            if (!(lazy_fp_volatile_slots & (1 << c)) && ireg_lazy_deferrable[ireg])
                fp_deferred |= (1 << c);
            else if (!(lazy_fp_volatile_slots & (1 << c)) && ireg_data[ireg].is_volatile)
                ; /*Non-evicted volatile FP temp stays dirty in host XMM*/
            else if (host_reg_needs_writeback(reg_set, c))
                fp_written |= (1 << c);
            else
                reg_set->dirty[c] = 0;
        }
    }
    for (; fp_written; fp_written &= fp_written - 1) {
#ifdef CODEGEN_PROFILE
        codegen_profile.xmm_flushes++;
#endif
        codegen_reg_writeback(reg_set, block, __builtin_ctz(fp_written), 0);
    }
    for (uint16_t dropped = lazy_fp_volatile_slots; dropped; dropped &= dropped - 1) {
        c = __builtin_ctz(dropped);
#ifdef CODEGEN_PROFILE
        if (!ir_reg_is_invalid(reg_set->regs[c]))
            codegen_profile.xmm_evictions++;
#endif
        host_reg_assign(reg_set, c, invalid_ir_reg);
        reg_set->dirty[c] = 0;
    }

    list     = &lazy_lists[nr_lazy_lists];
    list->nr = 0;
    for (c = 0; c < nr_lazy_pending; c++) {
        list->stores[list->nr].ireg = lazy_pending[c].ireg;
        if (lazy_pending[c].kind == LAZY_KIND_COPY) {
            list->stores[list->nr].host_reg =
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                (lazy_pending[c].src_slot & 0x80u) ? (uint8_t) (lazy_pending[c].src_slot & 0x7fu) :
#    endif
                host_reg_set.reg_list[lazy_pending[c].src_slot].reg;
            list->stores[list->nr].imm       = 0;
            list->stores[list->nr].copy_size = lazy_pending[c].src_size;
        } else {
            list->stores[list->nr].host_reg  = CODEGEN_LAZY_IMM;
            list->stores[list->nr].imm       = lazy_pending[c].imm;
            list->stores[list->nr].copy_size = 0;
        }
        list->nr++;
    }
    reg_set = &host_reg_set;
    for (; deferred; deferred &= deferred - 1) {
        c = __builtin_ctz(deferred);
        list->stores[list->nr].ireg      = IREG_GET_REG(reg_set->regs[c].reg);
        list->stores[list->nr].host_reg  = reg_set->reg_list[c].reg;
        list->stores[list->nr].imm       = 0;
        list->stores[list->nr].copy_size = 0;
        list->nr++;
    }
    reg_set = &host_fp_reg_set;
    for (; fp_deferred; fp_deferred &= fp_deferred - 1) {
        c = __builtin_ctz(fp_deferred);
        list->stores[list->nr].ireg      = IREG_GET_REG(reg_set->regs[c].reg);
        list->stores[list->nr].host_reg  = reg_set->reg_list[c].reg;
        list->stores[list->nr].imm       = 0;
        list->stores[list->nr].copy_size = 0;
        list->nr++;
    }
    if (list->nr) {
        nr_lazy_lists++;
        codegen_lazy_site = list;
    }
}
#endif

#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
/*The allocator at a branch over a cold region (UOP_TYPE_COLD): what each
  host register holds, whether it is dirty, and the immediates not stored
  yet. Regions do not nest, so there is one copy. The versions' read counts
  are not in it: after the region they count the reads the uops past it
  make, which is what the path that skips the region still has to make.*/
static struct {
    ir_reg_t regs[CODEGEN_HOST_REGS];
    uint8_t  dirty[CODEGEN_HOST_REGS];
    uint32_t last_use[CODEGEN_HOST_REGS];
    uint32_t use_clock;
    uint16_t slots[IREG_COUNT];
    ir_reg_t fp_regs[CODEGEN_HOST_FP_REGS];
    uint8_t  fp_dirty[CODEGEN_HOST_FP_REGS];
    uint32_t fp_last_use[CODEGEN_HOST_FP_REGS];
    uint32_t fp_use_clock;
    uint16_t fp_slots[IREG_COUNT];
#    ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    lazy_pending_entry_t lazy_pending[CODEGEN_LAZY_PENDING_MAX];
    int                  nr_lazy_pending;
    uint64_t             lazy_pending_mask[2];
    uint16_t             lazy_copy_src_slots;
#        ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    uint16_t             lazy_copy_src_persistent;
#        endif
#    endif
} cold_state;
#    ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
_Static_assert(sizeof(cold_state.lazy_pending) == sizeof(lazy_pending), "cold_state.lazy_pending is a copy of lazy_pending");
#    endif

void
codegen_reg_cold_snapshot(void)
{
    memcpy(cold_state.regs, host_reg_set.regs, sizeof(cold_state.regs));
    memcpy(cold_state.dirty, host_reg_set.dirty, sizeof(cold_state.dirty));
    memcpy(cold_state.last_use, host_reg_set.last_use, sizeof(cold_state.last_use));
    cold_state.use_clock = host_reg_set.use_clock;
    memcpy(cold_state.slots, host_reg_set.slots, sizeof(cold_state.slots));
    memcpy(cold_state.fp_regs, host_fp_reg_set.regs, sizeof(cold_state.fp_regs));
    memcpy(cold_state.fp_dirty, host_fp_reg_set.dirty, sizeof(cold_state.fp_dirty));
    memcpy(cold_state.fp_last_use, host_fp_reg_set.last_use, sizeof(cold_state.fp_last_use));
    cold_state.fp_use_clock = host_fp_reg_set.use_clock;
    memcpy(cold_state.fp_slots, host_fp_reg_set.slots, sizeof(cold_state.fp_slots));
#    ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    memcpy(cold_state.lazy_pending, lazy_pending, sizeof(cold_state.lazy_pending));
    cold_state.nr_lazy_pending      = nr_lazy_pending;
    cold_state.lazy_pending_mask[0] = lazy_pending_mask[0];
    cold_state.lazy_pending_mask[1] = lazy_pending_mask[1];
    cold_state.lazy_copy_src_slots  = lazy_copy_src_slots;
#        ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    cold_state.lazy_copy_src_persistent = lazy_copy_src_persistent;
#        endif
#    endif
}

/*At the region's destination, which only the branch reaches: the host
  registers hold there what they held at the branch, which ran nothing
  else*/
void
codegen_reg_cold_restore(void)
{
    memcpy(host_reg_set.regs, cold_state.regs, sizeof(cold_state.regs));
    memcpy(host_reg_set.dirty, cold_state.dirty, sizeof(cold_state.dirty));
    memcpy(host_reg_set.last_use, cold_state.last_use, sizeof(cold_state.last_use));
    host_reg_set.use_clock = cold_state.use_clock;
    memcpy(host_reg_set.slots, cold_state.slots, sizeof(cold_state.slots));
    memcpy(host_fp_reg_set.regs, cold_state.fp_regs, sizeof(cold_state.fp_regs));
    memcpy(host_fp_reg_set.dirty, cold_state.fp_dirty, sizeof(cold_state.fp_dirty));
    memcpy(host_fp_reg_set.last_use, cold_state.fp_last_use, sizeof(cold_state.fp_last_use));
    host_fp_reg_set.use_clock = cold_state.fp_use_clock;
    memcpy(host_fp_reg_set.slots, cold_state.fp_slots, sizeof(cold_state.fp_slots));
    host_reg_set.locked    = 0;
    host_fp_reg_set.locked = 0;
#    ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    memcpy(lazy_pending, cold_state.lazy_pending, sizeof(cold_state.lazy_pending));
    nr_lazy_pending      = cold_state.nr_lazy_pending;
    lazy_pending_mask[0] = cold_state.lazy_pending_mask[0];
    lazy_pending_mask[1] = cold_state.lazy_pending_mask[1];
    lazy_copy_src_slots  = cold_state.lazy_copy_src_slots;
#        ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    lazy_copy_src_persistent = cold_state.lazy_copy_src_persistent;
#        endif
    codegen_lazy_site    = NULL;
#    endif
}

/*Before the branch over a region that goes on at its destination, for each
  register the region writes: it leaves the host registers and the held
  immediates, stored first. After the region each path then finds its own
  value of it in memory, as when the branch wrote everything back.*/
void
codegen_reg_cold_drop(codeblock_t *block, int ireg)
{
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    {
        int ph = codegen_reg_persistent_host_reg(ireg);
        if (ph >= 0) {
#        ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
            lazy_pending_flush_persistent(block, ph);
#        endif
            return;
        }
    }
#    endif
    host_reg_set_t *reg_set = (ireg_data[ireg].type == REG_INTEGER) ? &host_reg_set : &host_fp_reg_set;

#    ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    lazy_pending_store_overlapping(block, ireg);
#    endif
    for (uint16_t slots = reg_set->slots[ireg]; slots; slots &= slots - 1) {
        int c = __builtin_ctz(slots);

#    ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
        if (reg_set == &host_reg_set)
            lazy_pending_flush_src_slot(block, c);
#    endif
        if (reg_set->dirty[c])
            codegen_reg_writeback(reg_set, block, c, 0);
        host_reg_assign(reg_set, c, invalid_ir_reg);
        reg_set->dirty[c] = 0;
    }
}

/*Whether the registers the allocator holds now can be loaded again from
  memory after a call: not when an IR register is in two host registers,
  two versions of which memory holds one*/
int
codegen_reg_cold_can_rejoin(void)
{
    for (int r = 0; r < IREG_COUNT; r++) {
        if ((host_reg_set.slots[r] & (host_reg_set.slots[r] - 1)) || (host_fp_reg_set.slots[r] & (host_fp_reg_set.slots[r] - 1)))
            return 0;
    }
    return 1;
}

/*The end of a region that goes on at its destination, after its call wrote
  every register back and dropped them: each register the copy holds is
  loaded into the host register it is in there (the call changes none of
  them in memory), and the copy is taken back. A temporary no uop reads any
  more is left out.*/
void
codegen_reg_cold_rejoin(codeblock_t *block)
{
#    ifndef RELEASE_BUILD
    if (nr_lazy_pending)
        fatal("codegen_reg_cold_rejoin - %i immediates held\n", nr_lazy_pending);
    for (int c = 0; c < CODEGEN_HOST_REGS; c++) {
        if (!ir_reg_is_invalid(host_reg_set.regs[c]) && host_reg_set.dirty[c] &&
            (!ireg_data[IREG_GET_REG(host_reg_set.regs[c].reg)].is_volatile || ir_get_refcount(host_reg_set.regs[c])))
            fatal("codegen_reg_cold_rejoin - %02x.%i not written back\n", host_reg_set.regs[c].reg, host_reg_set.regs[c].version);
    }
    for (int c = 0; c < CODEGEN_HOST_FP_REGS; c++) {
        if (!ir_reg_is_invalid(host_fp_reg_set.regs[c]) && host_fp_reg_set.dirty[c] &&
            (!ireg_data[IREG_GET_REG(host_fp_reg_set.regs[c].reg)].is_volatile || ir_get_refcount(host_fp_reg_set.regs[c])))
            fatal("codegen_reg_cold_rejoin - %02x.%i not written back\n", host_fp_reg_set.regs[c].reg, host_fp_reg_set.regs[c].version);
    }
#    endif
    for (int c = 0; c < CODEGEN_HOST_REGS; c++) {
        ir_reg_t ir_reg = cold_state.regs[c];

        if (ir_reg_is_invalid(ir_reg))
            continue;
        if (ireg_data[IREG_GET_REG(ir_reg.reg)].is_volatile && !ir_get_refcount(ir_reg)) {
            cold_state.slots[IREG_GET_REG(ir_reg.reg)] &= ~(1 << c);
            cold_state.regs[c]  = invalid_ir_reg;
            cold_state.dirty[c] = 0;
            continue;
        }
        codegen_reg_load(&host_reg_set, block, c, ir_reg);
    }
    for (int c = 0; c < CODEGEN_HOST_FP_REGS; c++) {
        ir_reg_t ir_reg = cold_state.fp_regs[c];

        if (ir_reg_is_invalid(ir_reg))
            continue;
        if (ireg_data[IREG_GET_REG(ir_reg.reg)].is_volatile && !ir_get_refcount(ir_reg)) {
            cold_state.fp_slots[IREG_GET_REG(ir_reg.reg)] &= ~(1 << c);
            cold_state.fp_regs[c]  = invalid_ir_reg;
            cold_state.fp_dirty[c] = 0;
            continue;
        }
        codegen_reg_load(&host_fp_reg_set, block, c, ir_reg);
    }
    codegen_reg_cold_restore();
}

#endif

int codegen_cycles_host_reg = -1;
int codegen_pc_host_reg     = -1;

void
codegen_reg_flush_invalidate(UNUSED(ir_data_t *ir), codeblock_t *block)
{
    host_reg_set_t *reg_set;
    int             c;
    int             cycles_reg = -1;
    int             cycles_cnt = 0;
    int             pc_reg     = -1;
    int             pc_cnt     = 0;

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
    lazy_pending_store_all(block);
#endif
    reg_set = &host_reg_set;
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (!ir_reg_is_invalid(reg_set->regs[c])) {
            const int r = IREG_GET_REG(reg_set->regs[c].reg);
            if (r == IREG_cycles) {
                cycles_reg = reg_set->reg_list[c].reg;
                cycles_cnt++;
            } else if (r == IREG_pc) {
                pc_reg = reg_set->reg_list[c].reg;
                pc_cnt++;
            }
        }
        if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
            codegen_profile.gpr_flushes++;
#endif
            codegen_reg_writeback(reg_set, block, c, 1);
        }
        host_reg_assign(reg_set, c, invalid_ir_reg);
        reg_set->dirty[c] = 0;
    }
    codegen_cycles_host_reg = (cycles_cnt == 1) ? cycles_reg : -1;
    codegen_pc_host_reg     = (pc_cnt == 1) ? pc_reg : -1;

    reg_set = &host_fp_reg_set;
    for (c = 0; c < reg_set->nr_regs; c++) {
        if (host_reg_needs_writeback(reg_set, c)) {
#ifdef CODEGEN_PROFILE
            codegen_profile.xmm_flushes++;
#endif
            codegen_reg_writeback(reg_set, block, c, 1);
        }
#ifdef CODEGEN_PROFILE
        if (!ir_reg_is_invalid(reg_set->regs[c]))
            codegen_profile.xmm_evictions++;
#endif
        host_reg_assign(reg_set, c, invalid_ir_reg);
        reg_set->dirty[c] = 0;
    }
}

static void
dead_list_try_push_src(ir_data_t *ir, ir_reg_t src)
{
    if (src.reg == IREG_INVALID)
        return;
    int            r    = IREG_GET_REG(src.reg);
    int            v    = src.version;
    reg_version_t *regv = &reg_version[r][v];

    if (regv->refcount)
        regv->refcount--;
    if (regv->refcount || !v || (regv->flags & (REG_FLAGS_REQUIRED | REG_FLAGS_DEAD)))
        return;
    /* Do not kill version v if the next live version of r is a partial
       (non-native-size) write that implicitly preserves bits of v. */
    int last = reg_last_version[r];
    for (int nv = v + 1; nv <= last; nv++) {
        if (reg_version[r][nv].flags & REG_FLAGS_DEAD)
            continue;
        if (!reg_is_native_size(ir->uops[reg_version[r][nv].parent_uop].dest_reg_a))
            return;
        break;
    }
    add_to_dead_list(regv, r, v);
}

/*Process dead register list, and optimise out register versions and uOPs where
  possible*/
void
codegen_reg_process_dead_list(ir_data_t *ir)
{
    while (reg_dead_list) {
        int            version = reg_dead_list & 0xff;
        int            reg     = reg_dead_list >> 8;
        reg_version_t *regv    = &reg_version[reg][version];

        reg_dead_list = regv->next;
        if (!version || regv->refcount || (regv->flags & (REG_FLAGS_REQUIRED | REG_FLAGS_DEAD)))
            continue;

        uop_t *uop = &ir->uops[regv->parent_uop];

        /*Barrier, cold-branch, and jump uOPs must be preserved*/
        if (!(uop->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_COLD | UOP_TYPE_JUMP))) {
            uop->type = UOP_INVALID;
            regv->flags |= REG_FLAGS_DEAD;
            /*Adjust refcounts on source registers. If these drop to
              zero then those registers can be considered for removal*/
            dead_list_try_push_src(ir, uop->src_reg_a);
            dead_list_try_push_src(ir, uop->src_reg_b);
            dead_list_try_push_src(ir, uop->src_reg_c);
        }
    }
}
