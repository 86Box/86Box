#ifndef _CODEGEN_REG_H_
#define _CODEGEN_REG_H_

#define IREG_REG_MASK      0xff
#define IREG_SIZE_SHIFT    8
#define IREG_SIZE_MASK     (7 << IREG_SIZE_SHIFT)

#define IREG_GET_REG(reg)  ((reg) &IREG_REG_MASK)
#define IREG_GET_SIZE(reg) ((reg) &IREG_SIZE_MASK)

#define IREG_SIZE_L        (0 << IREG_SIZE_SHIFT)
#define IREG_SIZE_W        (1 << IREG_SIZE_SHIFT)
#define IREG_SIZE_B        (2 << IREG_SIZE_SHIFT)
#define IREG_SIZE_BH       (3 << IREG_SIZE_SHIFT)
#define IREG_SIZE_D        (4 << IREG_SIZE_SHIFT)
#define IREG_SIZE_Q        (5 << IREG_SIZE_SHIFT)

enum {
    IREG_EAX,
    IREG_ECX,
    IREG_EDX,
    IREG_EBX,
    IREG_ESP,
    IREG_EBP,
    IREG_ESI,
    IREG_EDI,

    IREG_flags_op,
    IREG_flags_res,
    IREG_flags_op1,
    IREG_flags_op2,

    IREG_pc,
    IREG_oldpc,

    IREG_eaaddr,
    IREG_ea_seg,
    IREG_op32,
    IREG_ssegsx,

    IREG_rm_mod_reg,

    IREG_cycles,

    IREG_CS_base,
    IREG_DS_base,
    IREG_ES_base,
    IREG_FS_base,
    IREG_GS_base,
    IREG_SS_base,

    IREG_CS_seg,
    IREG_DS_seg,
    IREG_ES_seg,
    IREG_FS_seg,
    IREG_GS_seg,
    IREG_SS_seg,

    /*FPU stack registers are physical registers. Use IREG_ST() / IREG_tag()
      to access.
      When CODEBLOCK_STATIC_TOP is set, the physical register number will be
      used directly to index the stack. When it is clear, the difference
      between the current value of TOP and the value when the block was
      first compiled will be added to adjust for any changes in TOP.*/
    IREG_ST0,
    IREG_ST1,
    IREG_ST2,
    IREG_ST3,
    IREG_ST4,
    IREG_ST5,
    IREG_ST6,
    IREG_ST7,

    IREG_tag0,
    IREG_tag1,
    IREG_tag2,
    IREG_tag3,
    IREG_tag4,
    IREG_tag5,
    IREG_tag6,
    IREG_tag7,

    IREG_ST0_i64,
    IREG_ST1_i64,
    IREG_ST2_i64,
    IREG_ST3_i64,
    IREG_ST4_i64,
    IREG_ST5_i64,
    IREG_ST6_i64,
    IREG_ST7_i64,

    IREG_MM0x,
    IREG_MM1x,
    IREG_MM2x,
    IREG_MM3x,
    IREG_MM4x,
    IREG_MM5x,
    IREG_MM6x,
    IREG_MM7x,

    /*The MMX registers of the softfloat FPU: the significands of its 80-bit
      registers (fpu_state.st_space[].signif), as the interpreter's MMP[]*/
    IREG_SF_MM0x,
    IREG_SF_MM1x,
    IREG_SF_MM2x,
    IREG_SF_MM3x,
    IREG_SF_MM4x,
    IREG_SF_MM5x,
    IREG_SF_MM6x,
    IREG_SF_MM7x,

    IREG_NPXCx,
    IREG_NPXSx,

    IREG_flagsx,
    IREG_eflagsx,

    IREG_CS_limit_low,
    IREG_DS_limit_low,
    IREG_ES_limit_low,
    IREG_FS_limit_low,
    IREG_GS_limit_low,
    IREG_SS_limit_low,

    IREG_CS_limit_high,
    IREG_DS_limit_high,
    IREG_ES_limit_high,
    IREG_FS_limit_high,
    IREG_GS_limit_high,
    IREG_SS_limit_high,

    IREG_eaa16,
    IREG_x87_op,

    IREG_FPU_TOP,

    /*Temporary registers are stored on the stack, and are not guaranteed to
      be preserved across uOPs. They will not be written back if they will
      not be read again.*/
    IREG_temp0,
    IREG_temp1,
    IREG_temp2,
    IREG_temp3,

    IREG_temp0d,
    IREG_temp1d,
    IREG_temp2d,

    IREG_fpu_op,
    IREG_fpu_CS,
    IREG_fpu_cs,
    IREG_fpu_pc,
    /* IREG_fpu_DS,
    IREG_fpu_ds,
    IREG_fpu_ea, */
    IREG_sf_exc,

    IREG_x87_operandx,

    /*The temporaries again, for an instruction compiled in place of a call
      (codegen_reg_in_place), and oldpc, which it may set again to what the
      block set it to ahead of the call*/
    IREG_in_place_temp0,
    IREG_in_place_temp1,
    IREG_in_place_temp2,
    IREG_in_place_temp3,

    IREG_in_place_temp0d,
    IREG_in_place_temp1d,
    IREG_in_place_temp2d,

    IREG_in_place_oldpc,

    IREG_COUNT,

    IREG_INVALID = 255,

    IREG_AX = IREG_EAX + IREG_SIZE_W,
    IREG_CX = IREG_ECX + IREG_SIZE_W,
    IREG_DX = IREG_EDX + IREG_SIZE_W,
    IREG_BX = IREG_EBX + IREG_SIZE_W,
    IREG_SP = IREG_ESP + IREG_SIZE_W,
    IREG_BP = IREG_EBP + IREG_SIZE_W,
    IREG_SI = IREG_ESI + IREG_SIZE_W,
    IREG_DI = IREG_EDI + IREG_SIZE_W,

    IREG_AL = IREG_EAX + IREG_SIZE_B,
    IREG_CL = IREG_ECX + IREG_SIZE_B,
    IREG_DL = IREG_EDX + IREG_SIZE_B,
    IREG_BL = IREG_EBX + IREG_SIZE_B,

    IREG_AH = IREG_EAX + IREG_SIZE_BH,
    IREG_CH = IREG_ECX + IREG_SIZE_BH,
    IREG_DH = IREG_EDX + IREG_SIZE_BH,
    IREG_BH = IREG_EBX + IREG_SIZE_BH,

    IREG_flags_res_W = IREG_flags_res + IREG_SIZE_W,
    IREG_flags_op1_W = IREG_flags_op1 + IREG_SIZE_W,
    IREG_flags_op2_W = IREG_flags_op2 + IREG_SIZE_W,

    IREG_flags_res_B = IREG_flags_res + IREG_SIZE_B,
    IREG_flags_op1_B = IREG_flags_op1 + IREG_SIZE_B,
    IREG_flags_op2_B = IREG_flags_op2 + IREG_SIZE_B,

    IREG_temp0_W = IREG_temp0 + IREG_SIZE_W,
    IREG_temp1_W = IREG_temp1 + IREG_SIZE_W,
    IREG_temp2_W = IREG_temp2 + IREG_SIZE_W,
    IREG_temp3_W = IREG_temp3 + IREG_SIZE_W,

    IREG_temp0_B = IREG_temp0 + IREG_SIZE_B,
    IREG_temp1_B = IREG_temp1 + IREG_SIZE_B,
    IREG_temp2_B = IREG_temp2 + IREG_SIZE_B,
    IREG_temp3_B = IREG_temp3 + IREG_SIZE_B,

    IREG_temp0_D = IREG_temp0d + IREG_SIZE_D,
    IREG_temp1_D = IREG_temp1d + IREG_SIZE_D,
    IREG_temp2_D = IREG_temp2d + IREG_SIZE_D,

    IREG_temp0_Q = IREG_temp0d + IREG_SIZE_Q,
    IREG_temp1_Q = IREG_temp1d + IREG_SIZE_Q,
    IREG_temp2_Q = IREG_temp2d + IREG_SIZE_Q,

    IREG_eaaddr_W = IREG_eaaddr + IREG_SIZE_W,

    IREG_CS_seg_W = IREG_CS_seg + IREG_SIZE_W,
    IREG_DS_seg_W = IREG_DS_seg + IREG_SIZE_W,
    IREG_ES_seg_W = IREG_ES_seg + IREG_SIZE_W,
    IREG_FS_seg_W = IREG_FS_seg + IREG_SIZE_W,
    IREG_GS_seg_W = IREG_GS_seg + IREG_SIZE_W,
    IREG_SS_seg_W = IREG_SS_seg + IREG_SIZE_W,

    IREG_x87_operand = IREG_x87_operandx + IREG_SIZE_D,

    IREG_MM0 = IREG_MM0x + IREG_SIZE_Q,
    IREG_MM1 = IREG_MM1x + IREG_SIZE_Q,
    IREG_MM2 = IREG_MM2x + IREG_SIZE_Q,
    IREG_MM3 = IREG_MM3x + IREG_SIZE_Q,
    IREG_MM4 = IREG_MM4x + IREG_SIZE_Q,
    IREG_MM5 = IREG_MM5x + IREG_SIZE_Q,
    IREG_MM6 = IREG_MM6x + IREG_SIZE_Q,
    IREG_MM7 = IREG_MM7x + IREG_SIZE_Q,

    IREG_SF_MM0 = IREG_SF_MM0x + IREG_SIZE_Q,

    IREG_NPXC = IREG_NPXCx + IREG_SIZE_W,
    IREG_NPXS = IREG_NPXSx + IREG_SIZE_W,

    IREG_ssegs = IREG_ssegsx + IREG_SIZE_B,

    IREG_flags  = IREG_flagsx + IREG_SIZE_W,
    IREG_eflags = IREG_eflagsx + IREG_SIZE_W,

    IREG_fpu_op_b = IREG_fpu_op + IREG_SIZE_B,
    IREG_fpu_CS_w = IREG_fpu_CS + IREG_SIZE_W,
    IREG_fpu_cs_l = IREG_fpu_cs + IREG_SIZE_L,
    IREG_fpu_pc_l = IREG_fpu_pc + IREG_SIZE_L,
    IREG_sf_exc_b = IREG_sf_exc + IREG_SIZE_B
};

#define IREG_8(reg)                (((reg) &4) ? (((reg) &3) + IREG_AH) : ((reg) + IREG_AL))
#define IREG_16(reg)               ((reg) + IREG_AX)
#define IREG_32(reg)               ((reg) + IREG_EAX)

#define IREG_ST(r)                 (IREG_ST0 + ((cpu_state.TOP + (r)) & 7) + IREG_SIZE_D)
#define IREG_ST_i64(r)             (IREG_ST0_i64 + ((cpu_state.TOP + (r)) & 7) + IREG_SIZE_Q)
#define IREG_tag(r)                (IREG_tag0 + ((cpu_state.TOP + (r)) & 7) + IREG_SIZE_B)
#define IREG_tag_B(r)              (IREG_tag0 + ((cpu_state.TOP + (r)) & 7) + IREG_SIZE_B)

/*Which set the block is compiled against is fixed until the next hard reset,
  which changes fpu_softfloat and flushes every block (codegen_reset)*/
#define IREG_MM(reg)               ((reg) + (fpu_softfloat ? IREG_SF_MM0 : IREG_MM0))

/*Where the block temporaries start on the stack: above the 32 bytes of home
  space on Windows x64, whose callees may store their arguments there (the
  frame is CODEGEN_WIN64_FRAME, codegen_backend_x86-64.c). The FPU TOP
  difference the block keeps between the integer and the double ones moves
  with them: left at 32, it was temp0.*/
#if defined(_WIN64) && (defined(__x86_64__) || defined(_M_X64))
#    define CODEGEN_TEMP_BASE 0x10
#else
#    define CODEGEN_TEMP_BASE 0
#endif

#define IREG_TOP_diff_stack_offset (32 + CODEGEN_TEMP_BASE)

static inline int
ireg_seg_base(x86seg *seg)
{
    if (seg == &cpu_state.seg_cs)
        return IREG_CS_base;
    if (seg == &cpu_state.seg_ds)
        return IREG_DS_base;
    if (seg == &cpu_state.seg_es)
        return IREG_ES_base;
    if (seg == &cpu_state.seg_fs)
        return IREG_FS_base;
    if (seg == &cpu_state.seg_gs)
        return IREG_GS_base;
    if (seg == &cpu_state.seg_ss)
        return IREG_SS_base;
    fatal("ireg_seg_base : unknown segment\n");
    return 0;
}

static inline int
ireg_seg_limit_low(x86seg *seg)
{
    if (seg == &cpu_state.seg_cs)
        return IREG_CS_limit_low;
    if (seg == &cpu_state.seg_ds)
        return IREG_DS_limit_low;
    if (seg == &cpu_state.seg_es)
        return IREG_ES_limit_low;
    if (seg == &cpu_state.seg_fs)
        return IREG_FS_limit_low;
    if (seg == &cpu_state.seg_gs)
        return IREG_GS_limit_low;
    if (seg == &cpu_state.seg_ss)
        return IREG_SS_limit_low;
    fatal("ireg_seg_limit_low : unknown segment\n");
    return 0;
}
static inline int
ireg_seg_limit_high(x86seg *seg)
{
    if (seg == &cpu_state.seg_cs)
        return IREG_CS_limit_high;
    if (seg == &cpu_state.seg_ds)
        return IREG_DS_limit_high;
    if (seg == &cpu_state.seg_es)
        return IREG_ES_limit_high;
    if (seg == &cpu_state.seg_fs)
        return IREG_FS_limit_high;
    if (seg == &cpu_state.seg_gs)
        return IREG_GS_limit_high;
    if (seg == &cpu_state.seg_ss)
        return IREG_SS_limit_high;
    fatal("ireg_seg_limit_high : unknown segment\n");
    return 0;
}

extern uint8_t reg_last_version[IREG_COUNT];
/*The registers a read or a write has used since codegen_reg_reset(), one
  bit each: only theirs have version state for it to clear*/
extern uint64_t reg_touched[(IREG_COUNT + 63) / 64];
extern uint64_t dirty_ir_regs[2];
extern uint64_t ireg_permanent_mask[2];

static inline int
ireg_is_permanent(int reg)
{
    return !!(ireg_permanent_mask[(reg >> 6) & 1] & (1ull << (reg & 0x3f)));
}

/*This version of the register must be calculated, regardless of whether it is
  apparently required or not. Do not optimise out.*/
#define REG_FLAGS_REQUIRED (1 << 0)
/*This register and the parent uOP have been optimised out.*/
#define REG_FLAGS_DEAD (1 << 1)

typedef struct {
    /*Refcount of pending reads on this register version. Wider than
      REG_REFCOUNT_MAX needs: the uncounted reads come on top*/
    uint16_t refcount;
    /*Flags*/
    uint8_t flags;
    /*Reads in refcount made by uops standing in for a C call that reads
      nothing: left out where the count decides the block's end or unrolling*/
    uint8_t uncounted;
    /*uOP that generated this register version*/
    uint16_t parent_uop;
    /*Pointer to next register version in dead register list*/
    uint16_t next;
} reg_version_t;

extern reg_version_t reg_version[IREG_COUNT][256];

/*Head of dead register list; a list of register versions that are not used and
  can be optimised out*/
extern uint16_t reg_dead_list;

static inline void
add_to_dead_list(reg_version_t *regv, int reg, int version)
{
    regv->next    = reg_dead_list;
    reg_dead_list = version | (reg << 8);
}

typedef struct {
    uint16_t reg;
    uint16_t version;
} ir_reg_t;

extern ir_reg_t invalid_ir_reg;

typedef uint16_t ir_host_reg_t;

extern int max_version_refcount;

#define REG_VERSION_MAX  250
#define REG_REFCOUNT_MAX 250

/*Set while uops stand in for a C call: their reads and temporaries
  (IREG_in_place_temp0) are left out of the counts that end the block and
  limit unrolling. They must check that their temporaries have versions left*/
extern int codegen_reg_in_place;

/*The register that stands for the temporary reg there*/
#define IREG_in_place(reg) ((reg) - IREG_temp0 + IREG_in_place_temp0)

static inline int
codegen_reg_is_temp(int reg)
{
    return (IREG_GET_REG(reg) >= IREG_temp0) && (IREG_GET_REG(reg) <= IREG_temp2d);
}

static inline int
codegen_reg_is_sf_mm(int reg)
{
    return (IREG_GET_REG(reg) >= IREG_SF_MM0x) && (IREG_GET_REG(reg) <= IREG_SF_MM7x);
}

static inline ir_reg_t
codegen_reg_read(int reg)
{
    ir_reg_t       ireg;
    reg_version_t *version;

#ifndef RELEASE_BUILD
    if (IREG_GET_REG(reg) == IREG_INVALID)
        fatal("codegen_reg_read - IREG_INVALID\n");
#endif
    if (codegen_reg_in_place && codegen_reg_is_temp(reg))
        reg = IREG_in_place(reg);
    reg_touched[IREG_GET_REG(reg) >> 6] |= 1ull << (IREG_GET_REG(reg) & 0x3f);
    ireg.reg       = reg;
    ireg.version   = reg_last_version[IREG_GET_REG(reg)];
    version        = &reg_version[IREG_GET_REG(ireg.reg)][ireg.version];
    version->flags = 0;
    version->refcount++;
    if (codegen_reg_in_place)
        version->uncounted++;
#ifndef RELEASE_BUILD
    if (!version->refcount)
        fatal("codegen_reg_read - refcount overflow\n");
    else
#endif
        if ((version->refcount - version->uncounted) > REG_REFCOUNT_MAX)
        CPU_BLOCK_END();
    if ((version->refcount - version->uncounted) > max_version_refcount)
        max_version_refcount = version->refcount - version->uncounted;
#if 0
    pclog("codegen_reg_read: %i %i %i\n", reg & IREG_REG_MASK, ireg.version, reg_version_refcount[IREG_GET_REG(ireg.reg)][ireg.version]);
#endif
    return ireg;
}

/*Whether the version of reg the next read gets can take another read
  without its 8-bit refcount wrapping*/
static inline int
codegen_reg_read_has_room(int reg)
{
    return reg_version[IREG_GET_REG(reg)][reg_last_version[IREG_GET_REG(reg)]].refcount < 254;
}

/*The next read of reg stands in for a C call that reads no register: it is
  left out of the counts that end the block and limit unrolling, which stay
  as they were with the call*/
static inline void
codegen_reg_read_uncounted(int reg)
{
    reg_touched[IREG_GET_REG(reg) >> 6] |= 1ull << (IREG_GET_REG(reg) & 0x3f);
    reg_version[IREG_GET_REG(reg)][reg_last_version[IREG_GET_REG(reg)]].uncounted++;
}

int reg_is_native_size(ir_reg_t ir_reg);
int ireg_is_high_byte_accessed(int ireg);
void codegen_reg_set_high_byte_mask(uint8_t mask);

/*The x87 tags the block's code so far has left valid and empty, one bit per
  IREG_tag0 + n: what holds on every path through it that is still in the
  block. Forgotten whenever the block may have entered the FPU again
  (codegen_generate_call), and a tag's bits whenever any uop writes it.*/
extern uint8_t codegen_fpu_tag_valid;
extern uint8_t codegen_fpu_tag_empty;
extern uint8_t codegen_fpu_tag_no_i64;

static inline ir_reg_t
codegen_reg_write(int reg, int uop_nr)
{
    ir_reg_t       ireg;
    int            last_version;
    reg_version_t *version;

    if (codegen_reg_in_place) {
        if (codegen_reg_is_temp(reg))
            reg = IREG_in_place(reg);
        else if (reg == IREG_oldpc)
            reg = IREG_in_place_oldpc;
#ifndef RELEASE_BUILD
        else if (!codegen_reg_is_sf_mm(reg))
            fatal("codegen_reg_write - register %i written in place of a call\n", IREG_GET_REG(reg));
        if (reg_last_version[IREG_GET_REG(reg)] >= REG_VERSION_MAX)
            fatal("codegen_reg_write - out of versions in place of a call\n");
#endif
    }
    last_version = reg_last_version[IREG_GET_REG(reg)];

    reg_touched[IREG_GET_REG(reg) >> 6] |= 1ull << (IREG_GET_REG(reg) & 0x3f);
    if ((unsigned) (IREG_GET_REG(reg) - IREG_tag0) < 8) {
        codegen_fpu_tag_valid  &= ~(1 << (IREG_GET_REG(reg) - IREG_tag0));
        codegen_fpu_tag_empty  &= ~(1 << (IREG_GET_REG(reg) - IREG_tag0));
        codegen_fpu_tag_no_i64 &= ~(1 << (IREG_GET_REG(reg) - IREG_tag0));
    }

    if (dirty_ir_regs[(IREG_GET_REG(reg) >> 6) & 3] & (1ull << ((uint64_t)IREG_GET_REG(reg) & 0x3full))) {
        dirty_ir_regs[(IREG_GET_REG(reg) >> 6) & 3] &= ~(1ull << ((uint64_t)IREG_GET_REG(reg) & 0x3full));
        if (ireg_is_permanent(IREG_GET_REG(reg)) && last_version > 0) {
            reg_version[IREG_GET_REG(reg)][last_version].flags |= REG_FLAGS_REQUIRED;
        }
    }
    ireg.reg     = reg;
    ireg.version = last_version + 1;

    if (last_version && !reg_version[IREG_GET_REG(reg)][last_version].refcount && !(reg_version[IREG_GET_REG(reg)][last_version].flags & REG_FLAGS_REQUIRED)) {
        if (reg_is_native_size(ireg)) /*Non-native size registers have an implicit dependency on the previous version, so don't add to dead list*/
            add_to_dead_list(&reg_version[IREG_GET_REG(reg)][last_version], IREG_GET_REG(reg), last_version);
    }

    reg_last_version[IREG_GET_REG(reg)]++;

    if (!codegen_reg_in_place) {
        if (reg_last_version[IREG_GET_REG(reg)] > REG_VERSION_MAX)
            CPU_BLOCK_END();
        if (reg_last_version[IREG_GET_REG(reg)] > max_version_refcount)
            max_version_refcount = reg_last_version[IREG_GET_REG(reg)];
    }

    version             = &reg_version[IREG_GET_REG(reg)][ireg.version];
    version->refcount   = 0;
    version->flags      = 0;
    version->uncounted  = 0;
    version->parent_uop = uop_nr;
#if 0
    pclog("codegen_reg_write: %i\n", reg & IREG_REG_MASK);
#endif
    return ireg;
}

static inline int
ir_reg_is_invalid(ir_reg_t ir_reg)
{
    return (IREG_GET_REG(ir_reg.reg) == IREG_INVALID);
}

struct ir_data_t;

void codegen_reg_reset(void);
/*Disable a host integer register for the current block (e.g. R12 in NO_IMMEDIATES)*/
void codegen_reg_disable_host_reg(int host_reg);
/*Bitmask of host integer register numbers (1 << reg) currently holding a valid IR register*/
uint16_t codegen_reg_live_host_mask(void);
/*Return host integer register number holding ireg, or -1 if not currently loaded*/
int codegen_reg_find_loaded_host_reg(int ireg);
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
/*Return persistent host GPR number for cross-block pinned guest regs
  (IREG_EAX->RBX, IREG_ESP->R13, IREG_ESI->R14, IREG_EDI->R15), or -1.*/
int codegen_reg_persistent_host_reg(int ireg);
#endif
/*Return 1 and store deferred immediate if ireg is currently pending in lazy_pending[]*/
int codegen_reg_find_lazy_imm(int ireg, uint32_t *imm_out);
/*Invalidate x87 tag/TOP/ST host slots overlapped by UOP_MMX_ENTER (keeps GPRs and MM0..7)*/
void codegen_reg_invalidate_x87_for_mmx(void);
/*Host GPR still holding cpu_state._cycles immediately after codegen_reg_flush_invalidate(), or -1*/
extern int codegen_cycles_host_reg;
extern int codegen_pc_host_reg;
/*Bitmask of host FP register numbers (1 << reg) currently holding a valid IR register*/
uint16_t codegen_reg_live_fp_host_mask(void);
/*Bitmask of host FP register numbers (1 << reg) currently live and HOST_REG_FLAG_CALL_VOLATILE*/
uint16_t codegen_reg_live_call_volatile_fp_mask(void);
/*Invalidate clean FP host registers marked HOST_REG_FLAG_CALL_VOLATILE after an ordered C call flush*/
void codegen_reg_invalidate_call_volatile_fp(void);
/*Write back all dirty registers*/
void codegen_reg_flush(struct ir_data_t *ir, codeblock_t *block);
/*Write back and evict all registers*/
void codegen_reg_flush_invalidate(struct ir_data_t *ir, codeblock_t *block);
/*Evict IREG_cycles if it is cached and clean*/
void codegen_reg_drop_cycles(void);

/*Register ir_reg usage for this uOP. This ensures that required registers aren't evicted*/
void codegen_reg_prepare_bh(codeblock_t *block, ir_reg_t dest_reg_a, ir_reg_t src_reg_a, ir_reg_t src_reg_b, ir_reg_t src_reg_c);
void codegen_reg_end_bh(void);
void codegen_reg_alloc_register(ir_reg_t dest_reg_a, ir_reg_t src_reg_a, ir_reg_t src_reg_b, ir_reg_t src_reg_c);

#ifdef CODEGEN_BACKEND_HAS_MOV_IMM
int  codegen_reg_is_loaded(ir_reg_t ir_reg);
void codegen_reg_write_imm(codeblock_t *block, ir_reg_t ir_reg, uint32_t imm_data);
int  codegen_reg_can_write_imm(const codeblock_t *block, ir_reg_t ir_reg);
#endif

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
/*At most this many immediates/copies wait for their store at once; one more stores
  the oldest*/
#    define CODEGEN_LAZY_PENDING_MAX 12
#    define CODEGEN_LAZY_STORES_MAX  (CODEGEN_HOST_REGS + CODEGEN_HOST_FP_REGS + CODEGEN_LAZY_PENDING_MAX)
/*Lazy sites a block may have; past them a site writes back as before*/
#    define CODEGEN_LAZY_SITES_MAX 256
/*host_reg for an immediate store*/
#    define CODEGEN_LAZY_IMM 0xff

/*copy_size values in codegen_lazy_store_t:
  0 = native store (or LAZY_IMM / 32-bit LAZY_COPY)
  1 = MOVZX 32<-16, 2 = MOVZX 32<-8 low, 3 = MOVZX 32<-8 high (host_reg|4)*/
typedef struct codegen_lazy_store_t {
    uint32_t imm;
    uint8_t  ireg;
    uint8_t  host_reg;
    uint8_t  copy_size;
} codegen_lazy_store_t;

/*The stores a fault at a lazy site makes before it leaves, in order:
  the pending immediates/copies, then the dirty registers*/
typedef struct codegen_lazy_list_t {
    int                  nr;
    codegen_lazy_store_t stores[CODEGEN_LAZY_STORES_MAX];
} codegen_lazy_list_t;

/*The list of the lazy uop being compiled, NULL when it has no stores (its
  exit is then emitted as for any other uop)*/
extern codegen_lazy_list_t *codegen_lazy_site;

/*Hold an immediate for a register not in a host register, in place of
  storing it now*/
void codegen_reg_defer_imm(codeblock_t *block, ir_reg_t ir_reg, uint32_t imm_data);
/*Drop any stale host slot holding ir_reg (refcount==0) and defer the immediate*/
int  codegen_reg_drop_and_defer_imm(codeblock_t *block, ir_reg_t ir_reg, uint32_t imm_data);
#    ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
/*Defer a MOV/MOVZX into IREG_flags_res/op1/op2 (refcount==0) when src is in a host GPR.
  Returns 1 if deferred, 0 if caller should emit normally.*/
int  codegen_reg_defer_copy(codeblock_t *block, ir_reg_t dest_ir, ir_reg_t src_ir, int is_movzx);
/*Discard any pending/dirty IREG_oldpc before a normal non-faulting exit.*/
void codegen_reg_discard_oldpc(void);
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
/*Flush/invalidate all registers as codegen_reg_flush_invalidate(), but sink
  dirty/pending flags_{op,res,op1,op2} stores into sunk_flags for direct exits.*/
void codegen_reg_flush_invalidate_sink_flags(struct ir_data_t *ir, codeblock_t *block, codegen_lazy_list_t *sunk_flags, int avoid_eax);
extern codegen_lazy_list_t codegen_exit_sunk_flags;
/*True in-block backward loop register pinning helpers.*/
int  codegen_reg_is_pinned(int ireg);
void codegen_reg_loop_prepare(codeblock_t *block, const uint64_t hot_mask[2], const uint64_t written_mask[2], const uint8_t in_ver[IREG_COUNT], int pin_slot_out[IREG_COUNT]);
void codegen_reg_loop_backedge_flush(codeblock_t *block, int *cycles_hreg_out, int keep_flags_for_exit);
void codegen_reg_loop_unpin(void);
#    endif
/*Drop dead flags_* (bit 0=flags_op, 1=flags_res, 2=flags_op1, 3=flags_op2) from
  lazy_pending and dead host slots without storing them.*/
void codegen_reg_kill_dead_flags(uint8_t kill_mask);
#    endif
/*codegen_reg_flush for a lazy uop: the integer registers that a fault stub
  can store stay dirty, and go on its list with the pending immediates*/
void codegen_reg_flush_lazy(struct ir_data_t *ir, codeblock_t *block);
/*Emit the stores of list*/
void codegen_reg_lazy_stores(codeblock_t *block, const codegen_lazy_list_t *list);
#endif

#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
/*Keep the allocator's state at a branch over a cold region*/
void codegen_reg_cold_snapshot(void);
/*Take it back at the region's destination*/
void codegen_reg_cold_restore(void);
/*Before the branch over a region that goes on: ireg, which it writes, out of
  the host registers and the held immediates*/
void codegen_reg_cold_drop(codeblock_t *block, int ireg);
/*Whether what the allocator holds can be loaded again after a call*/
int codegen_reg_cold_can_rejoin(void);
/*At the end of a region that goes on: load what the copy holds, take it back*/
void codegen_reg_cold_rejoin(codeblock_t *block);
#endif

ir_host_reg_t codegen_reg_alloc_read_reg(codeblock_t *block, ir_reg_t ir_reg, int *host_reg_idx);
ir_host_reg_t codegen_reg_alloc_write_reg(codeblock_t *block, ir_reg_t ir_reg);

void codegen_reg_rename(codeblock_t *block, ir_reg_t src, ir_reg_t dst);

void codegen_reg_mark_as_required(void);
void codegen_reg_process_dead_list(struct ir_data_t *ir);
#endif
