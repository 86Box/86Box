#include "386_common.h"
#include "codegen_backend.h"

static inline int
LOAD_SP_WITH_OFFSET(ir_data_t *ir, int offset)
{
    if (stack32) {
        if (offset) {
            uop_ADD_IMM(ir, IREG_eaaddr, IREG_ESP, offset);
            return IREG_eaaddr;
        } else
            return IREG_ESP;
    } else {
        if (offset) {
            uop_ADD_IMM(ir, IREG_eaaddr_W, IREG_SP, offset);
            uop_MOVZX(ir, IREG_eaaddr, IREG_eaaddr_W);
            return IREG_eaaddr;
        } else {
            uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
            return IREG_eaaddr;
        }
    }
}

static inline int
LOAD_SP(ir_data_t *ir)
{
    return LOAD_SP_WITH_OFFSET(ir, 0);
}

static inline void
ADD_SP(ir_data_t *ir, int offset)
{
    if (stack32)
        uop_ADD_IMM(ir, IREG_ESP, IREG_ESP, offset);
    else
        uop_ADD_IMM(ir, IREG_SP, IREG_SP, offset);
}
static inline void
SUB_SP(ir_data_t *ir, int offset)
{
    if (stack32)
        uop_SUB_IMM(ir, IREG_ESP, IREG_ESP, offset);
    else
        uop_SUB_IMM(ir, IREG_SP, IREG_SP, offset);
}

static inline void
fpu_POP(codeblock_t *block, ir_data_t *ir)
{
    /* The legacy FPU stores TAG_EMPTY as zero. Clear the physical tag
       before advancing TOP, including for compare and arithmetic pops. */
    uop_MOV_IMM(ir, IREG_tag(0), 0);
    if (block->flags & CODEBLOCK_STATIC_TOP)
        uop_MOV_IMM(ir, IREG_FPU_TOP, cpu_state.TOP + 1);
    else
        uop_ADD_IMM(ir, IREG_FPU_TOP, IREG_FPU_TOP, 1);
}
static inline void
fpu_POP2(codeblock_t *block, ir_data_t *ir)
{
    uop_MOV_IMM(ir, IREG_tag(0), 0);
    uop_MOV_IMM(ir, IREG_tag(1), 0);
    if (block->flags & CODEBLOCK_STATIC_TOP)
        uop_MOV_IMM(ir, IREG_FPU_TOP, cpu_state.TOP + 2);
    else
        uop_ADD_IMM(ir, IREG_FPU_TOP, IREG_FPU_TOP, 2);
}
static inline void
fpu_PUSH(codeblock_t *block, ir_data_t *ir)
{
    if (block->flags & CODEBLOCK_STATIC_TOP)
        uop_MOV_IMM(ir, IREG_FPU_TOP, cpu_state.TOP - 1);
    else
        uop_SUB_IMM(ir, IREG_FPU_TOP, IREG_FPU_TOP, 1);
}

int codegen_addr_bound(ir_data_t *ir, int addr_reg, uint32_t *bound, int *is_const);

int call_far_rm(codeblock_t *block, ir_data_t *ir, int is32, int sel_reg, uint16_t sel, uint32_t ret_pc);
void *call_far_func(codeblock_t *block, int is32);

static inline void
CHECK_SEG_LIMITS(UNUSED(codeblock_t *block), ir_data_t *ir, x86seg *seg, int addr_reg, int end_offset)
{
    if ((seg == &cpu_state.seg_ds && codegen_flat_ds && !(cpu_cur_status & CPU_STATUS_NOTFLATDS)) || (seg == &cpu_state.seg_ss && codegen_flat_ss && !(cpu_cur_status & CPU_STATUS_NOTFLATSS)) || (seg == &cpu_state.seg_es && codegen_flat_es && !(cpu_cur_status & CPU_STATUS_NOTFLATES)))
        return;

    /*#SS(0) through SS, #GP(0) through the others*/
    void *rout = (seg == &cpu_state.seg_ss) ? codegen_ss_rout : codegen_gpf_rout;

    /*A wide DS or SS has limit_high 0xffffffff, which the 32-bit end of the
      access can't exceed: only the low bound is tested*/
    if ((seg == &cpu_state.seg_ds && codegen_wide_ds && !(cpu_cur_status & CPU_STATUS_NOTWIDEDS)) || (seg == &cpu_state.seg_ss && codegen_wide_ss && !(cpu_cur_status & CPU_STATUS_NOTWIDESS))) {
        uop_CMP_JB(ir, addr_reg, ireg_seg_limit_low(seg), rout);
        return;
    }

#ifdef CODEGEN_BACKEND_HAS_STACK_LIMIT_UOPS
    /*Limits 0..0xffff (codegen_v86_64k): an address known to be at most
      0xffff faults only when its end passes 0xffff, which no 32-bit wrap can
      hide, and that is the carry out of addr_reg + 0xffff0000 + end_offset.
      Any other address keeps the full test, whose 32-bit end wraps as the
      interpreter's does*/
    if (codegen_v86_64k && !(cpu_cur_status & CPU_STATUS_NOT64K)) {
        uint32_t bound;
        int      is_const;

        if (codegen_addr_bound(ir, addr_reg, &bound, &is_const) && (bound <= 0xffff)) {
            if ((bound + end_offset) <= 0xffff)
                return;
            if (!is_const) {
                uop_CMN_IMM_JC(ir, addr_reg, 0xffff0000 + end_offset, rout);
                return;
            }
        }
    }
#endif

#if defined __aarch64__ || defined _M_ARM64 || defined __amd64__ || defined _M_X64
    uop_CMP_JNWITHIN(ir, addr_reg, ireg_seg_limit_low(seg), ireg_seg_limit_high(seg), end_offset, rout);
#else
    /*Only the arm64 and x86-64 backends implement UOP_CMP_JNWITHIN*/
    uop_CMP_JB(ir, addr_reg, ireg_seg_limit_low(seg), rout);
    if (end_offset) {
        uop_ADD_IMM(ir, IREG_temp3, addr_reg, end_offset);
        uop_CMP_JNBE(ir, IREG_temp3, ireg_seg_limit_high(seg), rout);
    } else
        uop_CMP_JNBE(ir, addr_reg, ireg_seg_limit_high(seg), rout);
#endif
}

/*The SS limit test of a push or pop of n bytes at addr_reg, as the
  interpreter's PUSH_W/PUSH_L/POP_W/POP_L make it, in any mode: #SS(0)
  before the access and before SP moves. Their end is summed in 64 bits, so
  on a 32-bit stack n bytes that run past 4 GB fault as well, which the
  limits of a flat or wide SS and a 32-bit sum both miss: the carry out of
  addr_reg + n - 1 is that case. A backend without the carry uops tests it
  with temp_reg, which must be free here. A 16-bit stack's end can't pass
  0x10002.*/
static inline void
CHECK_STACK_LIMITS(codeblock_t *block, ir_data_t *ir, int addr_reg, int n, int temp_reg)
{
    if (!stack32) {
        CHECK_SEG_LIMITS(block, ir, &cpu_state.seg_ss, addr_reg, n - 1);
        return;
    }
#ifdef CODEGEN_BACKEND_HAS_STACK_LIMIT_UOPS
    (void) temp_reg;
    if (codegen_flat_ss && !(cpu_cur_status & CPU_STATUS_NOTFLATSS))
        uop_CMN_IMM_JC(ir, addr_reg, n - 1, codegen_ss_rout);
    else if (codegen_wide_ss && !(cpu_cur_status & CPU_STATUS_NOTWIDESS))
        uop_CMP_JNWITHIN_TOP(ir, addr_reg, ireg_seg_limit_low(&cpu_state.seg_ss), n - 1, codegen_ss_rout);
    else {
        /*A 32-bit end that wrapped passes the high limit test*/
        CHECK_SEG_LIMITS(block, ir, &cpu_state.seg_ss, addr_reg, n - 1);
        uop_CMN_IMM_JC(ir, addr_reg, n - 1, codegen_ss_rout);
    }
#else
    CHECK_SEG_LIMITS(block, ir, &cpu_state.seg_ss, addr_reg, n - 1);
    uop_ADD_IMM(ir, temp_reg, addr_reg, n - 1);
    uop_CMP_JB(ir, temp_reg, addr_reg, codegen_ss_rout);
#endif
}

/*An operand read from RAM at run time (CODEBLOCK_NO_IMMEDIATES) goes
  through a host pointer bound when the block is compiled, and only the
  block's first page has its mapping checked when the block is looked up.
  One that is not wholly on that page is compiled in and marked instead, as
  a Jcc displacement is (jcc_dynamic_start): the mark puts its page under
  the second-page checks, and a write to it recompiles the block.*/
/*Not one in the second chunk of a byte-mask block starting in its page's
  last chunk: that chunk's page is checked at the lookup as the first one
  is, the block marking code there (codegen_imm_page2 sees that it does).*/
/*So is one never written yet (codeblock_t::smc_written): rewrites have
  been elsewhere in the block*/
extern int codegen_imm_page2;
static inline int
immediate_off_first_page(codeblock_t *block, uint32_t addr, int len)
{
    int on_ram = 0;

    if (!(((addr + len - 1) ^ block->pc) & ~0xfff)) {
        /*The pairing models read every one on the first page from RAM, as
          which writes recompile the block is part of their timing*/
        if (codegen_timing_paired() || codegen_block_written(block, addr, len))
            on_ram = 1;
    } else if ((block->flags & CODEBLOCK_BYTE_MASK) && ((block->pc & 0xfc0) == 0xfc0) &&
               (((addr + len - 1) - (block->pc & ~0x3f)) < 128) && codegen_block_written(block, addr, len)) {
        codegen_imm_page2 = 1 + ((addr + len - 1) & 0x3f);
        on_ram            = 1;
    }
    if (on_ram) {
        /*Read from RAM all the same, but a byte the timing model priced by
          its value is code: a rewrite of it recompiles the block*/
        for (int c = 0; c < 8; c++) {
            if ((codegen_op_priced & (1 << c)) && ((codegen_op_priced_pc + c - addr) < (uint32_t) len)) {
                codegen_mark_code_present(block, addr, len);
                break;
            }
        }
        return 0;
    }
    codegen_mark_code_present(block, addr, len);
    return 1;
}

static inline void
LOAD_IMMEDIATE_FROM_RAM_8(codeblock_t *block, ir_data_t *ir, int dest_reg, uint32_t addr)
{
    if (immediate_off_first_page(block, addr, 1))
        uop_MOV_IMM(ir, dest_reg, fastreadb(addr));
    else
        uop_MOVZX_REG_PTR_8(ir, dest_reg, get_ram_ptr(addr));
}

void LOAD_IMMEDIATE_FROM_RAM_16_unaligned(codeblock_t *block, ir_data_t *ir, int dest_reg, uint32_t addr);
static inline void
LOAD_IMMEDIATE_FROM_RAM_16(codeblock_t *block, ir_data_t *ir, int dest_reg, uint32_t addr)
{
    if (immediate_off_first_page(block, addr, 2))
        uop_MOV_IMM(ir, dest_reg, fastreadw(addr));
    else if ((addr & 0xfff) == 0xfff)
        LOAD_IMMEDIATE_FROM_RAM_16_unaligned(block, ir, dest_reg, addr);
    else
        uop_MOVZX_REG_PTR_16(ir, dest_reg, get_ram_ptr(addr));
}

void LOAD_IMMEDIATE_FROM_RAM_32_unaligned(codeblock_t *block, ir_data_t *ir, int dest_reg, uint32_t addr);
static inline void
LOAD_IMMEDIATE_FROM_RAM_32(codeblock_t *block, ir_data_t *ir, int dest_reg, uint32_t addr)
{
    if (immediate_off_first_page(block, addr, 4))
        uop_MOV_IMM(ir, dest_reg, fastreadl(addr));
    else if ((addr & 0xfff) >= 0xffd)
        LOAD_IMMEDIATE_FROM_RAM_32_unaligned(block, ir, dest_reg, addr);
    else
        uop_MOV_REG_PTR(ir, dest_reg, get_ram_ptr(addr));
}

int codegen_flags_rebuild_known(ir_data_t *ir, int carry_only);
int codegen_flags_rebuild_known_optimized(ir_data_t *ir, int carry_only, int memory_operand);
void codegen_flags_rebuild(ir_data_t *ir);
void codegen_flags_rebuild_v(ir_data_t *ir);
int codegen_cf_known(ir_data_t *ir, int dest_reg);
int codegen_call_is_flags_helper(const void *p);
void codegen_flags_known_use(ir_data_t *ir, int cf_kept);
int  codegen_flags_cf_known(ir_data_t *ir, int dest_reg);
int  codegen_flags_zn_known(ir_data_t *ir, int dest_reg, int flag, void *func);
/*After SAHF's last uop: flags_op is FLAGS_UNKNOWN from here at run time*/
void codegen_flags_unknown_from(ir_data_t *ir);
int  codegen_flags_jcc_read(ir_data_t *ir, int flag);
void codegen_rebuild_c_call(ir_data_t *ir);
uint32_t codegen_alu_family_eax_imm(codeblock_t *block, ir_data_t *ir, uint32_t op_pc);

/*The instruction is #UD; returns the handler's -1*/
uint32_t codegen_ud(ir_data_t *ir);

int codegen_can_unroll_full(codeblock_t *block, ir_data_t *ir, uint32_t next_pc, uint32_t dest_addr);
static inline int
codegen_can_unroll(codeblock_t *block, ir_data_t *ir, uint32_t next_pc, uint32_t dest_addr)
{
    /*The pairing models do not unroll a byte-mask block's loop: its block
      boundaries are part of their timing*/
    if ((block->flags & CODEBLOCK_BYTE_MASK) && codegen_timing_paired())
        return 0;

    /*An unrolled loop's handler returns the loop's start, and a handler
      returning 0 means it compiled nothing: the instruction would run a
      second time through the interpreter. So never at offset 0.*/
    if (!dest_addr)
        return 0;

    /*Is dest within block?*/
    if (dest_addr > next_pc)
        return 0;
    if ((cs + dest_addr) < block->pc)
        return 0;

    return codegen_can_unroll_full(block, ir, next_pc, dest_addr);
}
