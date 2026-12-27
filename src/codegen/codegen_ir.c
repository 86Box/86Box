#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>

#include "codegen.h"
#include "codegen_allocator.h"
#include "codegen_backend.h"
#include "codegen_ir.h"
#include "codegen_accumulate.h"
#include "codegen_reg.h"
#include "codegen_profile.h"
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#    include "codegen_link.h"
#endif
#include "x86.h"
#include "x86_flags.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_jit_wrappers.h"

extern int       has_ea;
static ir_data_t ir_block;

static int codegen_unroll_start;
static int codegen_unroll_count;
static int codegen_unroll_first_instruction;
static int codegen_unroll_branch;
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
static int true_loop_barrier = -1;
#endif

extern int codegen_get_loop_timing(int first_instruction);

#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
/*Per uop, 1 for the inline ES test codegen_generate_call adds in front of a
  no-wait x87 instruction's FERR# call (and its copies in an unrolled loop):
  left out of what decides the unrolling and of the dead-flags pass's joins,
  so that both decide as they did with the bare call. Cleared up to
  uncounted_end as a block starts*/
static uint8_t codegen_uop_uncounted[UOP_NR_MAX];
static int     uncounted_end;
int            codegen_ir_cold_plain = 0;

void
codegen_ir_set_uncounted(int c)
{
    codegen_uop_uncounted[c] = 1;
    if (c >= uncounted_end)
        uncounted_end = c + 1;
}

int
codegen_ir_uncounted_since(ir_data_t *ir, int start)
{
    int nr = 0;

    for (int c = start; c < ir->wr_pos; c++)
        nr += codegen_uop_uncounted[c];
    return nr;
}
#endif

ir_data_t *
codegen_ir_init(void)
{
    ir_block.wr_pos       = 0;
    ir_block.nr_jump_uops = 0;
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
    memset(codegen_uop_uncounted, 0, uncounted_end);
    uncounted_end = 0;
#endif

    codegen_unroll_count = 0;
    codegen_accumulate_begin();
    codegen_exit_end_charge_clear();

    return &ir_block;
}

int
codegen_ir_unrolling(void)
{
    return codegen_unroll_count;
}

void
codegen_ir_set_unroll(int count, int start, int first_instruction)
{
    codegen_unroll_count             = count;
    codegen_unroll_start             = start;
    codegen_unroll_first_instruction = first_instruction;
    codegen_unroll_branch            = ir_block.wr_pos;
}

static void
duplicate_uop(ir_data_t *ir, uop_t *uop, int offset)
{
    uop_t *new_uop = uop_alloc_unroll(ir, uop->type);

    if (!ir_reg_is_invalid(uop->src_reg_a))
        new_uop->src_reg_a = codegen_reg_read(uop->src_reg_a.reg);
    if (!ir_reg_is_invalid(uop->src_reg_b))
        new_uop->src_reg_b = codegen_reg_read(uop->src_reg_b.reg);
    if (!ir_reg_is_invalid(uop->src_reg_c))
        new_uop->src_reg_c = codegen_reg_read(uop->src_reg_c.reg);
    if (!ir_reg_is_invalid(uop->dest_reg_a))
        new_uop->dest_reg_a = codegen_reg_write(uop->dest_reg_a.reg, ir->wr_pos - 1);

    new_uop->type      = uop->type;
    new_uop->imm_data  = uop->imm_data;
    new_uop->imm_data2 = uop->imm_data2;
    new_uop->p         = uop->p;
    new_uop->pc        = uop->pc;
    new_uop->cc        = uop->cc;
#if defined __ARM_EABI__ || defined _ARM_ || defined _M_ARM || defined __aarch64__ || defined _M_ARM64 || defined __loongarch_lp64
    new_uop->is_a16   = uop->is_a16;
#endif
    new_uop->late_limits = uop->late_limits;

    if (uop->jump_dest_uop != -1) {
        new_uop->jump_dest_uop = uop->jump_dest_uop + offset;
    }
}

/*A copy of a flag read compiled in place of a call (codegen_flags_read_t).
  Where the loop starts after the uop that set the flags op it was compiled
  for, the copy runs after the loop's own flag changes and calls the
  function, as the copy of the call would. Otherwise it is the same uop,
  with the call's effects on the counts: its reads uncounted, the registers
  marked as the copy of the call's barrier marks them. Returns the register
  the next uop must test in place of the one it tests (a pair whose copy
  calls func), -1 when the next uop is copied as it is*/
static int
duplicate_flags_read(ir_data_t *ir, uop_t *uop, const codegen_flags_read_t *rd)
{
    if ((rd->producer >= 0) && (rd->producer < codegen_unroll_start)) {
#if defined __aarch64__ || defined _M_ARM64 || defined __amd64__ || defined _M_X64
        const uint32_t type = UOP_CALL_FUNC_RESULT_ORDERED;
#else
        const uint32_t type = UOP_CALL_FUNC_RESULT;
#endif
        const int dest    = rd->pair ? IREG_GET_REG(uop->dest_reg_a.reg) : uop->dest_reg_a.reg;
        uop_t    *new_uop = uop_alloc_unroll(ir, type);

        new_uop->dest_reg_a = codegen_reg_write(dest, ir->wr_pos - 1);
        new_uop->type       = type;
        new_uop->imm_data   = 0;
        new_uop->imm_data2  = uop->imm_data2;
        new_uop->p          = rd->func;
        new_uop->pc         = uop->pc;
#if defined __ARM_EABI__ || defined _ARM_ || defined _M_ARM || defined __aarch64__ || defined _M_ARM64 || defined __loongarch_lp64
        new_uop->is_a16 = 0;
#endif
        return rd->pair ? dest : -1;
    }
    codegen_reg_mark_as_required();
    if (!ir_reg_is_invalid(uop->src_reg_a))
        codegen_reg_read_uncounted(uop->src_reg_a.reg);
    if (!ir_reg_is_invalid(uop->src_reg_b))
        codegen_reg_read_uncounted(uop->src_reg_b.reg);
    duplicate_uop(ir, uop, 0);
    return -1;
}

#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
/*An order barrier whose C, if any, reads none of the guest's state on the
  way on, and whose only branch leaves the block for a fault: an access, or
  a check that branches to a fault route. Everything else that orders (the
  ordered calls, the REP routine, the SMI and x87 exits, the jumps whose
  join expects memory current) keeps the full flush.*/
static int
codegen_uop_is_lazy(const uop_t *uop)
{
    switch (uop->type & UOP_MASK) {
        case UOP_MEM_LOAD_ABS & UOP_MASK:
        case UOP_MEM_LOAD_REG & UOP_MASK:
        case UOP_MEM_LOAD_REG_EA & UOP_MASK:
        case UOP_MEM_LOAD_SINGLE & UOP_MASK:
        case UOP_MEM_LOAD_DOUBLE & UOP_MASK:
        case UOP_MEM_STORE_ABS & UOP_MASK:
        case UOP_MEM_STORE_REG & UOP_MASK:
        case UOP_MEM_STORE_IMM_8 & UOP_MASK:
        case UOP_MEM_STORE_IMM_16 & UOP_MASK:
        case UOP_MEM_STORE_IMM_32 & UOP_MASK:
        case UOP_MEM_STORE_SINGLE & UOP_MASK:
        case UOP_MEM_STORE_DOUBLE & UOP_MASK:
            return 1;

        case UOP_CMP_JNWITHIN & UOP_MASK:
        case UOP_CMP_IMM_JZ & UOP_MASK:
        case UOP_CMP_JB & UOP_MASK:
        case UOP_CMP_JNBE & UOP_MASK:
        case UOP_CMN_IMM_JC & UOP_MASK:
            return (uop->p == codegen_gpf_rout) || (uop->p == codegen_ss_rout) || (uop->p == codegen_exit_rout);

        default:
            return 0;
    }
}
#endif

/*Flags rebuilds whose result nothing can see, left out of the block once it
  is generated and unrolled: the C rebuild calls (with the reload of flags
  and the flags_op write after them) and the inline rebuilds of
  codegen_flags_rebuild_known(). A rebuild writes some bits of flags and,
  unless it only rebuilds CF, sets flags_op to FLAGS_UNKNOWN. It is left out
  when, on every path on from it:
  - (flags_op written) no uop can see flags_op before a later uop writes it;
  - (flags) each bit it wrote is rewritten without being read, or is one the
    flags op written after it computes from flags_res/op1/op2 alone, before
    anything can read that bit. When the flags op changes, the bits the old
    op computed and the new one does not are rewritten first, so such a bit
    never shows the rebuild's value again.
  A memory access, a C call, any exit, the block end and every read of flags
  or flags_op count as reads; an AND, OR or XOR of flags with itself keeps
  the bits in place. A uop an in-block jump may skip only narrows what is
  known. A rebuild between a jump and its destination stays, and so does a
  call that is the first full barrier after a join: the join counts on it.*/
enum {
    FLAGS_SITE_CALL_FULL,
    FLAGS_SITE_CALL_C,
    FLAGS_SITE_CALL_ZPNA,
    FLAGS_SITE_INLINE,
    FLAGS_SITE_READ
};

#define FLAGS_SITE_MAX 1024
static struct {
    int      start;
    int      end;
    int      kind;
    int      valid;
    int      kept;
    int      removed;
    uint16_t written;
} flags_site[FLAGS_SITE_MAX];
static int     flags_site_nr;
/*Per uop: 1 + the site it belongs to*/
static int16_t flags_site_of[UOP_NR_MAX];
static uint8_t flags_jump_dest[UOP_NR_MAX];
/*Per uop, noted before the dead list removes any: 1 + the op of a MOV_IMM
  of flags_op, -1 for any other write of flags_op, 0 otherwise*/
static int16_t flags_op_write[UOP_NR_MAX];

#define FLAGS_UNROLL_MAX 16
static int flags_unroll_off[FLAGS_UNROLL_MAX];
static int flags_unroll_nr;

/*The bits of flags the op computes from flags_res/op1/op2 alone*/
static uint16_t
flags_op_computes(int op)
{
    switch (op) {
        case FLAGS_ZN8:
        case FLAGS_ZN16:
        case FLAGS_ZN32:
        case FLAGS_ADD8:
        case FLAGS_ADD16:
        case FLAGS_ADD32:
        case FLAGS_SUB8:
        case FLAGS_SUB16:
        case FLAGS_SUB32:
        case FLAGS_SHL8:
        case FLAGS_SHL16:
        case FLAGS_SHL32:
        case FLAGS_SHR8:
        case FLAGS_SHR16:
        case FLAGS_SHR32:
        case FLAGS_SAR8:
        case FLAGS_SAR16:
        case FLAGS_SAR32:
        case FLAGS_ADC8:
        case FLAGS_ADC16:
        case FLAGS_ADC32:
        case FLAGS_SBC8:
        case FLAGS_SBC16:
        case FLAGS_SBC32:
        case FLAGS_SHRD16:
        case FLAGS_SHRD32:
            return 0x8d5;
        case FLAGS_INC8:
        case FLAGS_INC16:
        case FLAGS_INC32:
        case FLAGS_DEC8:
        case FLAGS_DEC16:
        case FLAGS_DEC32:
            return 0x8d5 & ~C_FLAG;
        case FLAGS_ROL8:
        case FLAGS_ROL16:
        case FLAGS_ROL32:
        case FLAGS_ROR8:
        case FLAGS_ROR16:
        case FLAGS_ROR32:
            return C_FLAG | V_FLAG;
        default:
            return 0;
    }
}

static void
codegen_flags_dead_note_ops(ir_data_t *ir)
{
    for (int c = 0; c < ir->wr_pos; c++) {
        const uop_t *uop = &ir->uops[c];

        flags_op_write[c] = 0;
        if (ir_reg_is_invalid(uop->dest_reg_a) || (IREG_GET_REG(uop->dest_reg_a.reg) != IREG_GET_REG(IREG_flags_op)))
            continue;
        if (((uop->type & UOP_MASK) == (UOP_MOV_IMM & UOP_MASK)) && reg_is_native_size(uop->dest_reg_a) && (uop->imm_data <= FLAGS_SHRD32))
            flags_op_write[c] = 1 + (int) uop->imm_data;
        else
            flags_op_write[c] = -1;
    }
}

static int
ir_reg_is(ir_reg_t ir_reg, int reg)
{
    return !ir_reg_is_invalid(ir_reg) && (IREG_GET_REG(ir_reg.reg) == IREG_GET_REG(reg));
}

/*How a uop outside the sites meets flags: 0 not at all, 1 reads flags or
  flags_op, 2 keeps every bit of flags in place, 3 clears the bits of flags
  not in *keep, 4 writes the whole of flags*/
static int
flags_dead_use(const uop_t *uop, uint16_t *keep)
{
    uint32_t t   = uop->type & UOP_MASK;
    int      dst = ir_reg_is(uop->dest_reg_a, IREG_flags);
    int      a   = ir_reg_is(uop->src_reg_a, IREG_flags);
    int      b   = ir_reg_is(uop->src_reg_b, IREG_flags);
    int      c   = ir_reg_is(uop->src_reg_c, IREG_flags);

    if ((t == (UOP_MOV_REG_PTR & UOP_MASK)) || (t == (UOP_MOVZX_REG_PTR_8 & UOP_MASK)) || (t == (UOP_MOVZX_REG_PTR_16 & UOP_MASK))) {
        if ((uop->p == (void *) &cpu_state.flags) || (uop->p == (void *) &cpu_state.flags_op))
            return 1;
    }
    if (ir_reg_is(uop->src_reg_a, IREG_flags_op) || ir_reg_is(uop->src_reg_b, IREG_flags_op) || ir_reg_is(uop->src_reg_c, IREG_flags_op))
        return 1;
    if (!dst && !a && !b && !c)
        return 0;
    if (dst && reg_is_native_size(uop->dest_reg_a) && a && !b && !c) {
        if (t == (UOP_AND_IMM & UOP_MASK)) {
            *keep = (uint16_t) uop->imm_data;
            return 3;
        }
        if ((t == (UOP_OR_IMM & UOP_MASK)) || (t == (UOP_XOR_IMM & UOP_MASK)) || (t == (UOP_OR & UOP_MASK)))
            return 2;
    }
    if (dst && reg_is_native_size(uop->dest_reg_a) && !a && !b && !c)
        return 4;
    return 1;
}

static int
flags_site_left_out(int s)
{
    return !flags_site[s].valid || flags_site[s].removed;
}

/*Whether site s can be left out (section comment above)*/
static int
flags_site_is_dead(ir_data_t *ir, int s)
{
    uint16_t vis    = flags_site[s].written;
    uint16_t shadow = 0;
    int      op     = (flags_site[s].kind == FLAGS_SITE_CALL_C) || ((flags_site[s].kind == FLAGS_SITE_INLINE) && (flags_site[s].written == C_FLAG)) ? -1 : FLAGS_UNKNOWN;
    int      pend   = -1;
    /*Until flags_op is written on every path*/
    int      op_pending = (op == FLAGS_UNKNOWN);

    for (int c = flags_site[s].end; c < ir->wr_pos; c++) {
        const uop_t *uop = &ir->uops[c];
        uint32_t     t   = uop->type & UOP_MASK;
        int          new_op;
        int          r;

#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
        /*The FERR# test touches no flags state and its branch skips only
          the call: passed over, as the bare call was*/
        if (codegen_uop_uncounted[c])
            continue;
        if ((uop->type & UOP_TYPE_COLD) && (flags_site_of[c] > 0) && (flags_site[flags_site_of[c] - 1].kind == FLAGS_SITE_CALL_C))
            continue;
#endif
        if (flags_site_of[c]) {
            int      s2   = flags_site_of[c] - 1;
            int      k2   = flags_site[s2].kind;
            int      at   = flags_site[s2].start;
            uint16_t w    = 0;
            int      sets = 0;

            c = flags_site[s2].end - 1;
            if (!flags_site[s2].valid)
                continue;
            if (k2 == FLAGS_SITE_READ) {
                if (op_pending || (vis & ~shadow & flags_site[s2].written))
                    return 0;
                continue;
            }
            if (op_pending) {
                if (flags_site_left_out(s2))
                    continue;
                return 0;
            }
            if (k2 == FLAGS_SITE_INLINE) {
                /*Its bits come from the op it was compiled for*/
                w    = flags_site[s2].written;
                sets = (w != C_FLAG);
            } else if ((op >= 0) && (op != FLAGS_UNKNOWN)) {
                /*Only the bits the op computes are new: the rest are
                  read from flags and written back as they were*/
                w    = flags_op_computes(op) & flags_site[s2].written;
                sets = (k2 != FLAGS_SITE_CALL_C);
            } else {
                /*No op pending, or not known: a call that may change
                  nothing passes the bits on while it is kept*/
                if (!flags_site_left_out(s2) && (vis & ~shadow))
                    return 0;
                sets = (k2 != FLAGS_SITE_CALL_C);
            }
            if (at >= pend)
                vis &= ~w;
            if (sets) {
                if (at >= pend) {
                    shadow = 0;
                    op     = FLAGS_UNKNOWN;
                } else {
                    shadow = 0;
                    op     = (op == FLAGS_UNKNOWN) ? op : -1;
                }
            }
            if (!(vis & ~shadow))
                return 1;
            continue;
        }
        new_op = flags_op_write[c] ? ((flags_op_write[c] > 0) ? (flags_op_write[c] - 1) : -1) : -2;
        if (new_op != -2) {
            uint16_t computes = (new_op < 0) ? 0 : flags_op_computes(new_op);

            if (c >= pend) {
                shadow     = computes;
                op         = new_op;
                op_pending = 0;
            } else {
                shadow &= computes;
                op = (op == new_op) ? op : -1;
            }
            if (!op_pending && !(vis & ~shadow))
                return 1;
            if ((t == UOP_INVALID) || (flags_op_write[c] > 0))
                continue;
        }
        if (t == UOP_INVALID)
            continue;
        {
            uint16_t keep = 0xffff;

            switch (flags_dead_use(uop, &keep)) {
                case 1:
                    if (op_pending || (vis & ~shadow))
                        return 0;
                    break;
                case 3:
                    if (c >= pend)
                        vis &= keep;
                    break;
                case 4:
                    if (c >= pend)
                        vis = 0;
                    break;
                default:
                    break;
            }
            if (!op_pending && !(vis & ~shadow))
                return 1;
        }
        if ((uop->type & UOP_TYPE_JUMP) && (uop->jump_dest_uop >= 0)) {
            if (uop->jump_dest_uop > pend)
                pend = uop->jump_dest_uop;
            continue;
        }
        switch (t) {
            case UOP_LOAD_FUNC_ARG_0 & UOP_MASK:
            case UOP_LOAD_FUNC_ARG_1 & UOP_MASK:
            case UOP_LOAD_FUNC_ARG_2 & UOP_MASK:
            case UOP_LOAD_FUNC_ARG_3 & UOP_MASK:
            case UOP_LOAD_FUNC_ARG_0_IMM & UOP_MASK:
            case UOP_LOAD_FUNC_ARG_1_IMM & UOP_MASK:
            case UOP_LOAD_FUNC_ARG_2_IMM & UOP_MASK:
            case UOP_LOAD_FUNC_ARG_3_IMM & UOP_MASK:
            case UOP_NOP_BARRIER & UOP_MASK:
                r = 0;
                break;
            case UOP_CALL_INSTRUCTION_FUNC & UOP_MASK:
            case UOP_MEM_LOAD_ABS & UOP_MASK:
            case UOP_MEM_LOAD_REG & UOP_MASK:
            case UOP_MEM_LOAD_REG_EA & UOP_MASK:
            case UOP_MEM_LOAD_SINGLE & UOP_MASK:
            case UOP_MEM_LOAD_DOUBLE & UOP_MASK:
            case UOP_MEM_STORE_ABS & UOP_MASK:
            case UOP_MEM_STORE_REG & UOP_MASK:
            case UOP_MEM_STORE_IMM_8 & UOP_MASK:
            case UOP_MEM_STORE_IMM_16 & UOP_MASK:
            case UOP_MEM_STORE_IMM_32 & UOP_MASK:
            case UOP_MEM_STORE_SINGLE & UOP_MASK:
            case UOP_MEM_STORE_DOUBLE & UOP_MASK:
            case UOP_CALL_FUNC & UOP_MASK:
            case UOP_CALL_FUNC_ORDERED & UOP_MASK:
            case UOP_CALL_FUNC_RESULT & UOP_MASK:
            case UOP_CALL_FUNC_RESULT_ORDERED & UOP_MASK:
            case UOP_LOAD_SEG & UOP_MASK:
            case UOP_CALL_REP_STRING & UOP_MASK:
                r = 1;
                break;
            default:
                r = !!(uop->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER));
                break;
        }
        if (r && (op_pending || (vis & ~shadow)))
            return 0;
    }
    return !op_pending && !(vis & ~shadow);
}

static void
flags_site_add(int start, int end, int kind, uint16_t written)
{
    if (flags_site_nr == FLAGS_SITE_MAX)
        return;
    flags_site[flags_site_nr].start   = start;
    flags_site[flags_site_nr].end     = end;
    flags_site[flags_site_nr].kind    = kind;
    flags_site[flags_site_nr].written = written;
    flags_site_nr++;
}

static void
flags_dead_unread(ir_reg_t ir_reg)
{
    if (!ir_reg_is_invalid(ir_reg))
        reg_version[IREG_GET_REG(ir_reg.reg)][ir_reg.version].refcount--;
}

/*Leaves site s out: every uop goes but the last write of flags, which
  becomes a move from the version before the site, so the uops after it read
  the value they would have read had the site changed nothing. 0, changing
  nothing, when a value the site makes is read after it some other way*/
static int
flags_site_remove(ir_data_t *ir, int s)
{
    int last_flags  = -1;
    int first_flags = -1;
    int before;

    for (int c = flags_site[s].start; c < flags_site[s].end; c++) {
        const uop_t *uop = &ir->uops[c];

        if (ir_reg_is(uop->dest_reg_a, IREG_flags)) {
            if (first_flags < 0)
                first_flags = c;
            if ((uop->type & UOP_MASK) != UOP_INVALID)
                last_flags = c;
        }
        if (((uop->type & UOP_MASK) == UOP_INVALID) || ir_reg_is_invalid(uop->dest_reg_a) || ir_reg_is(uop->dest_reg_a, IREG_flags))
            continue;
        {
            int reads = 0;

            for (int d = c + 1; d < flags_site[s].end; d++) {
                const uop_t *u = &ir->uops[d];

                if ((u->type & UOP_MASK) == UOP_INVALID)
                    continue;
                if (!ir_reg_is_invalid(u->src_reg_a) && (IREG_GET_REG(u->src_reg_a.reg) == IREG_GET_REG(uop->dest_reg_a.reg)) && (u->src_reg_a.version == uop->dest_reg_a.version))
                    reads++;
                if (!ir_reg_is_invalid(u->src_reg_b) && (IREG_GET_REG(u->src_reg_b.reg) == IREG_GET_REG(uop->dest_reg_a.reg)) && (u->src_reg_b.version == uop->dest_reg_a.version))
                    reads++;
                if (!ir_reg_is_invalid(u->src_reg_c) && (IREG_GET_REG(u->src_reg_c.reg) == IREG_GET_REG(uop->dest_reg_a.reg)) && (u->src_reg_c.version == uop->dest_reg_a.version))
                    reads++;
            }
            if (reg_version[IREG_GET_REG(uop->dest_reg_a.reg)][uop->dest_reg_a.version].refcount != reads)
                return 0;
        }
    }
    before = (first_flags < 0) ? -1 : (ir->uops[first_flags].dest_reg_a.version - 1);
    if ((last_flags >= 0) && (reg_version[IREG_GET_REG(IREG_flags)][before].flags & REG_FLAGS_DEAD))
        return 0;

    for (int c = flags_site[s].start; c < flags_site[s].end; c++) {
        uop_t *uop = &ir->uops[c];

        if ((uop->type & UOP_MASK) == UOP_INVALID)
            continue;
        flags_dead_unread(uop->src_reg_a);
        flags_dead_unread(uop->src_reg_b);
        flags_dead_unread(uop->src_reg_c);
        if (c == last_flags) {
            uop->type              = UOP_MOV;
            uop->src_reg_a.reg     = uop->dest_reg_a.reg;
            uop->src_reg_a.version = before;
            uop->src_reg_b         = invalid_ir_reg;
            uop->src_reg_c         = invalid_ir_reg;
            uop->jump_dest_uop     = -1;
            reg_version[IREG_GET_REG(IREG_flags)][before].refcount++;
        } else
            uop->type = UOP_INVALID;
    }
    return 1;
}

/*After the dead list: find the sites, judge them from the last back (so a
  later site's fate is known), and leave the dead ones out*/
static void
codegen_flags_dead_pass(ir_data_t *ir, int unroll_start, int unroll_end)
{
    const codegen_flags_inline_t *inl;
    int                           nr_inl   = codegen_flags_inline_sites(&inl);
    const codegen_flags_read_t   *rd;
    int                           nr_rd    = codegen_flags_read_sites(&rd);
    int                           maxdest  = -1;
    int                           join     = 0;
    int                           si       = 0;

    flags_site_nr = 0;
    memset(flags_site_of, 0, sizeof(int16_t) * ir->wr_pos);
    memset(flags_jump_dest, 0, ir->wr_pos);

    /*The inline sites by first uop, the unrolled copies included*/
    for (int i = 0; i < nr_inl; i++) {
        if (inl[i].end > ir->wr_pos)
            continue;
        flags_site_of[inl[i].start] = i + 1;
        if ((inl[i].start >= unroll_start) && (inl[i].end <= unroll_end)) {
            for (int k = 0; k < flags_unroll_nr; k++) {
                if ((inl[i].end + flags_unroll_off[k]) <= ir->wr_pos)
                    flags_site_of[inl[i].start + flags_unroll_off[k]] = i + 1;
            }
        }
    }
    /*The flag reads compiled in place of calls, as negative indexes: each is
      the read its call was, in the copies too*/
    for (int i = 0; i < nr_rd; i++) {
        if (rd[i].uop >= ir->wr_pos)
            continue;
        flags_site_of[rd[i].uop] = -(i + 1);
        if ((rd[i].uop >= unroll_start) && (rd[i].uop < unroll_end)) {
            for (int k = 0; k < flags_unroll_nr; k++) {
                if ((rd[i].uop + flags_unroll_off[k]) < ir->wr_pos)
                    flags_site_of[rd[i].uop + flags_unroll_off[k]] = -(i + 1);
            }
        }
    }
    for (int c = 0; c < ir->wr_pos; c++) {
        const uop_t *uop = &ir->uops[c];
        uint32_t     t   = uop->type & UOP_MASK;

        if (flags_site_of[c] < 0) {
            flags_site_add(c, c + 1, FLAGS_SITE_READ, rd[-flags_site_of[c] - 1].read);
            continue;
        }
        if (flags_site_of[c]) {
            const codegen_flags_inline_t *site = &inl[flags_site_of[c] - 1];
            int                           end  = c + site->end - site->start;

            flags_site_add(c, end, FLAGS_SITE_INLINE, site->written);
            c = end - 1;
            continue;
        }
        if ((t == (UOP_CALL_FUNC & UOP_MASK)) || (t == (UOP_CALL_FUNC_ORDERED & UOP_MASK))) {
            int kind;
            int end = c + 1;

            /*SAHF's jit_flags_rebuild_v rebuilds only OF, but SAHF writes
              bits 0-7 next with nothing between that reads or can fault:
              the same site as the full rebuild*/
            if ((uop->p == (void *) jit_flags_rebuild) || (uop->p == (void *) jit_flags_rebuild_v))
                kind = FLAGS_SITE_CALL_FULL;
            else if (codegen_flags_is_rebuild_c(uop->p))
                kind = FLAGS_SITE_CALL_C;
            else if (codegen_flags_is_rebuild_zpna(uop->p))
                kind = FLAGS_SITE_CALL_ZPNA;
            else
                continue;
            /*The reload of flags and the flags_op write after the call*/
            if ((end < ir->wr_pos) && ((ir->uops[end].type & UOP_MASK) == (UOP_MOVZX_REG_PTR_16 & UOP_MASK)) &&
                ir_reg_is(ir->uops[end].dest_reg_a, IREG_flags) && (ir->uops[end].p == (void *) &cpu_state.flags))
                end++;
            if ((end < ir->wr_pos) && (flags_op_write[end] == 1 + FLAGS_UNKNOWN))
                end++;
            flags_site_add(c, end, kind,
                           (kind == FLAGS_SITE_CALL_FULL) ? 0x8d5 : (kind == FLAGS_SITE_CALL_C) ? C_FLAG : (0x8d5 & ~(C_FLAG | V_FLAG)));
            c = end - 1;
        } else if (((t == (UOP_CMP_IMM_JZ_DEST_COLD & UOP_MASK)) && ir_reg_is(uop->src_reg_a, IREG_flags_op)) ||
                   (t == (UOP_REBUILD_C_JOK_DEST_COLD & UOP_MASK))) {
            if (((c + 1) < ir->wr_pos) && (uop->jump_dest_uop == (c + 2)) &&
                ((ir->uops[c + 1].type & UOP_MASK) == (UOP_CALL_FUNC & UOP_MASK)) &&
                (ir->uops[c + 1].p == (void *) jit_flags_rebuild_c)) {
                flags_site_add(c, c + 2, FLAGS_SITE_CALL_C, C_FLAG);
                c++;
            }
        } else if ((t == (UOP_CALL_FUNC_RESULT & UOP_MASK)) || (t == (UOP_CALL_FUNC_RESULT_ORDERED & UOP_MASK))) {
            uint16_t bit;

            if (uop->p == (void *) jit_CF_SET)
                bit = C_FLAG;
            else if (uop->p == (void *) jit_VF_SET)
                bit = V_FLAG;
            else if (uop->p == (void *) jit_ZF_SET)
                bit = Z_FLAG;
            else if (uop->p == (void *) jit_NF_SET)
                bit = N_FLAG;
            else if (uop->p == (void *) jit_PF_SET)
                bit = P_FLAG;
            else
                continue;
            flags_site_add(c, c + 1, FLAGS_SITE_READ, bit);
        }
    }

    memset(flags_site_of, 0, sizeof(int16_t) * ir->wr_pos);
    for (int s = 0; s < flags_site_nr; s++) {
        flags_site[s].valid   = 0;
        flags_site[s].removed = 0;
        for (int c = flags_site[s].start; c < flags_site[s].end; c++) {
            flags_site_of[c] = s + 1;
            if ((ir->uops[c].type & UOP_MASK) != UOP_INVALID)
                flags_site[s].valid = 1;
        }
        /*A read stays a read when the dead list has taken its uop: the call
          it stands for is a barrier, which the dead list keeps*/
        if (flags_site[s].kind == FLAGS_SITE_READ)
            flags_site[s].valid = 1;
    }

    /*Sites a jump may skip, and calls that would close a join*/
    for (int c = 0; c < ir->wr_pos; c++) {
        const uop_t *uop = &ir->uops[c];

        if (flags_jump_dest[c])
            join = 1;
        while ((si < flags_site_nr) && (flags_site[si].start == c)) {
            flags_site[si].kept = (maxdest > c) || (join && (uop->type & UOP_TYPE_BARRIER));
            si++;
        }
        if (((uop->type & UOP_MASK) != UOP_INVALID) && (uop->type & UOP_TYPE_BARRIER))
            join = 0;
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
        /*The FERR# test's branch skips only the call, which no flags site
          sits in, and its destination counts on no later call (the
          allocator is as it was at the branch there): passed over, as the
          bare call was*/
        if (codegen_uop_uncounted[c])
            continue;
        if ((uop->type & UOP_TYPE_COLD) && (flags_site_of[c] > 0) && (flags_site[flags_site_of[c] - 1].kind == FLAGS_SITE_CALL_C))
            continue;
#endif
        if ((uop->type & UOP_TYPE_JUMP) && (uop->jump_dest_uop >= 0)) {
            if (uop->jump_dest_uop > maxdest)
                maxdest = uop->jump_dest_uop;
            if (uop->jump_dest_uop < ir->wr_pos)
                flags_jump_dest[uop->jump_dest_uop] = 1;
        }
    }

    for (int s = flags_site_nr - 1; s >= 0; s--) {
        if (!flags_site[s].valid || flags_site[s].kept || (flags_site[s].kind == FLAGS_SITE_READ))
            continue;
        if (flags_site_is_dead(ir, s))
            flags_site[s].removed = flags_site_remove(ir, s);
    }
}

#ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
static int codegen_cold_rejoins(const ir_data_t *ir, int c);

#    define FLIVE_OP  (1u << 0)
#    define FLIVE_RES (1u << 1)
#    define FLIVE_OP1 (1u << 2)
#    define FLIVE_OP2 (1u << 3)
#    define FLIVE_ALL (FLIVE_OP | FLIVE_RES | FLIVE_OP1 | FLIVE_OP2)

static uint8_t  lazy_kill_after[UOP_NR_MAX];
static uint8_t  cold_kill_after[UOP_NR_MAX];
static int16_t  cold_sink_uop[UOP_NR_MAX];
static uint32_t cold_sink_type[UOP_NR_MAX];

static inline int
flag_reg_bit(int reg)
{
    switch (reg) {
        case IREG_flags_op:
            return FLIVE_OP;
        case IREG_flags_res:
            return FLIVE_RES;
        case IREG_flags_op1:
            return FLIVE_OP1;
        case IREG_flags_op2:
            return FLIVE_OP2;
        default:
            return 0;
    }
}

static inline uint8_t
flags_op_needs_mask(int op)
{
    if (op < 0)
        return FLIVE_ALL;
    switch (op) {
        case FLAGS_UNKNOWN:
            return FLIVE_OP;
        case FLAGS_ZN8:
        case FLAGS_ZN16:
        case FLAGS_ZN32:
        case FLAGS_ROL8:
        case FLAGS_ROL16:
        case FLAGS_ROL32:
        case FLAGS_ROR8:
        case FLAGS_ROR16:
        case FLAGS_ROR32:
            return FLIVE_OP | FLIVE_RES;
        default:
            return FLIVE_ALL;
    }
}

static inline int
cmp_dest_to_cc(uint32_t op)
{
    switch (op) {
        case UOP_CMP_JO_DEST & UOP_MASK:   return UOP_CC_O;
        case UOP_CMP_JNO_DEST & UOP_MASK:  return UOP_CC_NO;
        case UOP_CMP_JB_DEST & UOP_MASK:   return UOP_CC_B;
        case UOP_CMP_JNB_DEST & UOP_MASK:  return UOP_CC_NB;
        case UOP_CMP_JZ_DEST & UOP_MASK:   return UOP_CC_Z;
        case UOP_CMP_JNZ_DEST & UOP_MASK:  return UOP_CC_NZ;
        case UOP_CMP_JBE_DEST & UOP_MASK:  return UOP_CC_BE;
        case UOP_CMP_JNBE_DEST & UOP_MASK: return UOP_CC_NBE;
        case UOP_CMP_JL_DEST & UOP_MASK:   return UOP_CC_L;
        case UOP_CMP_JNL_DEST & UOP_MASK:  return UOP_CC_NL;
        case UOP_CMP_JLE_DEST & UOP_MASK:  return UOP_CC_LE;
        case UOP_CMP_JNLE_DEST & UOP_MASK: return UOP_CC_NLE;
        default:                           return -1;
    }
}

static inline int
is_jcc_dest_uop(uint32_t op)
{
    if (cmp_dest_to_cc(op) >= 0)
        return 1;
    switch (op) {
        case UOP_CMP_IMM_JZ_DEST & UOP_MASK:
        case UOP_CMP_IMM_JNZ_DEST & UOP_MASK:
        case UOP_TEST_JS_DEST & UOP_MASK:
        case UOP_TEST_JNS_DEST & UOP_MASK:
        case UOP_CMP_IMM_JCC_DEST & UOP_MASK:
        case UOP_TEST_REG_JCC_DEST & UOP_MASK:
        case UOP_TEST_IMM_JCC_DEST & UOP_MASK:
        case UOP_CMN_JCC_DEST & UOP_MASK:
        case UOP_OR_IMM_JCC_DEST & UOP_MASK:
        case UOP_XOR_IMM_JCC_DEST & UOP_MASK:
        case UOP_SHL_IMM_JCC_DEST & UOP_MASK:
        case UOP_SHR_IMM_JCC_DEST & UOP_MASK:
        case UOP_SAR_IMM_JCC_DEST & UOP_MASK:
            return 1;
        default:
            return 0;
    }
}

static inline int
is_pure_flag_uop(uint32_t op)
{
    switch (op) {
        case UOP_MOV & UOP_MASK:
        case UOP_MOVZX & UOP_MASK:
        case UOP_MOVSX & UOP_MASK:
        case UOP_MOV_IMM & UOP_MASK:
        case UOP_ADD & UOP_MASK:
        case UOP_ADD_IMM & UOP_MASK:
        case UOP_SUB & UOP_MASK:
        case UOP_SUB_IMM & UOP_MASK:
        case UOP_AND & UOP_MASK:
        case UOP_AND_IMM & UOP_MASK:
        case UOP_OR & UOP_MASK:
        case UOP_OR_IMM & UOP_MASK:
        case UOP_XOR & UOP_MASK:
        case UOP_XOR_IMM & UOP_MASK:
        case UOP_SHL & UOP_MASK:
        case UOP_SHL_IMM & UOP_MASK:
        case UOP_SHR & UOP_MASK:
        case UOP_SHR_IMM & UOP_MASK:
        case UOP_SAR & UOP_MASK:
        case UOP_SAR_IMM & UOP_MASK:
            return 1;
        default:
            return 0;
    }
}

static inline int
size_matches_width(int sz_a, int sz_b)
{
    if (sz_a == sz_b)
        return 1;
    return ((sz_a == IREG_SIZE_B) || (sz_a == IREG_SIZE_BH)) && ((sz_b == IREG_SIZE_B) || (sz_b == IREG_SIZE_BH));
}

static inline int
ireg_can_forward(ir_reg_t cand, const int16_t cur_ver[IREG_COUNT])
{
    int r;

    if (ir_reg_is_invalid(cand))
        return 0;
    r = IREG_GET_REG(cand.reg);
    if (cur_ver[r] != (int16_t) cand.version)
        return 0;
    if (reg_version[r][cand.version].flags & REG_FLAGS_DEAD)
        return 0;
    if (reg_version[r][cand.version].refcount >= 253)
        return 0;
    return 1;
}

/* Pass 1: Forward flags_op1/op2/res in CMP/TEST branches and SETcc directly
   to their unmodified source registers/immediates, and promote single-branch
   Jcc exit regions to UOP_TYPE_COLD. */
static void
codegen_ir_forward_flags(ir_data_t *ir)
{
    static uint16_t jump_in_deg[UOP_NR_MAX + 1];
    int16_t         def_uop[IREG_COUNT];
    int16_t         cur_ver[IREG_COUNT];
    int             n = ir->wr_pos;

    memset(jump_in_deg, 0, sizeof(uint16_t) * (n + 1));
    for (int c = 0; c < n; c++) {
        const uop_t *u = &ir->uops[c];

        if ((u->type & UOP_MASK) == UOP_INVALID)
            continue;
        if ((u->type & UOP_TYPE_JUMP) && (u->jump_dest_uop >= 0)) {
            if ((u->jump_dest_uop <= c) || (u->jump_dest_uop > n))
                return; /* Unexpected non-forward jump: skip pass safely */
            jump_in_deg[u->jump_dest_uop]++;
        }
    }
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    if ((true_loop_barrier > 0) && (true_loop_barrier < n))
        jump_in_deg[true_loop_barrier]++;
#    endif

    for (int r = 0; r < IREG_COUNT; r++) {
        def_uop[r] = -1;
        cur_ver[r] = 0;
    }

    for (int c = 0; c < n; c++) {
        uop_t   *u  = &ir->uops[c];
        uint32_t op = u->type & UOP_MASK;

        if (jump_in_deg[c] > 0) {
            for (int r = 0; r < IREG_COUNT; r++) {
                def_uop[r] = -1;
                cur_ver[r] = -1;
            }
        }
        if (op == UOP_INVALID)
            continue;

        /* Transform A1: CMP_<cc>_DEST, CMP_SET, CMN_JCC_DEST, CMN_SET reading flags_op1/op2/res */
        if ((cmp_dest_to_cc(op) >= 0) || (op == (UOP_CMP_SET & UOP_MASK)) ||
            (op == (UOP_CMN_JCC_DEST & UOP_MASK)) || (op == (UOP_CMN_SET & UOP_MASK))) {
            int      is_cmn = (op == (UOP_CMN_JCC_DEST & UOP_MASK)) || (op == (UOP_CMN_SET & UOP_MASK));
            int      is_set = (op == (UOP_CMP_SET & UOP_MASK)) || (op == (UOP_CMN_SET & UOP_MASK));
            int      cc     = is_set ? (int) u->imm_data : (is_cmn ? (int) u->cc : cmp_dest_to_cc(op));
            int      sz     = IREG_GET_SIZE(u->src_reg_a.reg);
            ir_reg_t new_a  = u->src_reg_a;
            ir_reg_t new_b  = u->src_reg_b;
            int      got_a  = 0;
            int      got_b  = 0;
            int      b_imm  = 0;
            uint32_t imm_v  = 0;

            /* Special case: ADD + JC/JNC emits CMP(flags_res, flags_op1).
               Since CF = (res < op1) == (res < op2) for ADD, forward flags_res
               and either flags_op1 or flags_op2 (when flags_op is FLAGS_ADD*). */
            if (!is_cmn && ((cc == UOP_CC_B) || (cc == UOP_CC_NB)) &&
                ir_reg_is(u->src_reg_a, IREG_flags_res) && ir_reg_is(u->src_reg_b, IREG_flags_op1) &&
                (def_uop[IREG_flags_op] >= 0) && (def_uop[IREG_flags_res] >= 0)) {
                const uop_t *dfop = &ir->uops[def_uop[IREG_flags_op]];
                int          add_sz = -1;

                if (((dfop->type & UOP_MASK) == (UOP_MOV_IMM & UOP_MASK)) && reg_is_native_size(dfop->dest_reg_a)) {
                    if (dfop->imm_data == FLAGS_ADD8)
                        add_sz = IREG_SIZE_B;
                    else if (dfop->imm_data == FLAGS_ADD16)
                        add_sz = IREG_SIZE_W;
                    else if (dfop->imm_data == FLAGS_ADD32)
                        add_sz = IREG_SIZE_L;
                }
                if ((add_sz >= 0) && (def_uop[IREG_flags_res] < def_uop[IREG_flags_op])) {
                    const uop_t *da   = &ir->uops[def_uop[IREG_flags_res]];
                    uint32_t     do_a = da->type & UOP_MASK;

                    if ((da->dest_reg_a.version == u->src_reg_a.version) &&
                        (((add_sz == IREG_SIZE_L) && (do_a == (UOP_MOV & UOP_MASK)) && (IREG_GET_SIZE(da->src_reg_a.reg) == IREG_SIZE_L)) ||
                         ((add_sz != IREG_SIZE_L) && (do_a == (UOP_MOVZX & UOP_MASK)) && size_matches_width(IREG_GET_SIZE(da->src_reg_a.reg), add_sz))) &&
                        ireg_can_forward(da->src_reg_a, cur_ver)) {
                        new_a = da->src_reg_a;
                        got_a = 1;
                    }
                    /* Try flags_op1 first, then commutative flags_op2 */
                    const int op_regs[2] = { IREG_flags_op1, IREG_flags_op2 };
                    for (int oi = 0; oi < 2 && !got_b && !b_imm; oi++) {
                        int d_idx = def_uop[op_regs[oi]];
                        if ((d_idx < 0) || (d_idx >= def_uop[IREG_flags_op]))
                            continue;
                        const uop_t *db   = &ir->uops[d_idx];
                        uint32_t     do_b = db->type & UOP_MASK;
                        if ((oi == 0) && (db->dest_reg_a.version != u->src_reg_b.version))
                            continue;
                        if ((do_b == (UOP_MOV_IMM & UOP_MASK)) && reg_is_native_size(db->dest_reg_a)) {
                            if (got_a || (add_sz == IREG_SIZE_L)) {
                                b_imm = 1;
                                imm_v = db->imm_data;
                            }
                        } else if ((((add_sz == IREG_SIZE_L) && (do_b == (UOP_MOV & UOP_MASK)) && (IREG_GET_SIZE(db->src_reg_a.reg) == IREG_SIZE_L)) ||
                                    ((add_sz != IREG_SIZE_L) && (do_b == (UOP_MOVZX & UOP_MASK)) && size_matches_width(IREG_GET_SIZE(db->src_reg_a.reg), add_sz))) &&
                                   ireg_can_forward(db->src_reg_a, cur_ver)) {
                            new_b = db->src_reg_a;
                            got_b = 1;
                        }
                    }
                    /* For 8/16-bit ADD, both operands must match width */
                    if ((add_sz != IREG_SIZE_L) && !b_imm && !(got_a && got_b && size_matches_width(IREG_GET_SIZE(new_a.reg), IREG_GET_SIZE(new_b.reg)))) {
                        got_a = 0;
                        got_b = 0;
                    }
                }
            } else {
                if (ir_reg_is(u->src_reg_a, IREG_flags_op1) && (def_uop[IREG_flags_op1] >= 0)) {
                    const uop_t *da   = &ir->uops[def_uop[IREG_flags_op1]];
                    uint32_t     do_a = da->type & UOP_MASK;

                    if ((da->dest_reg_a.version == u->src_reg_a.version) &&
                        (((sz == IREG_SIZE_L) && (do_a == (UOP_MOV & UOP_MASK)) && (IREG_GET_SIZE(da->src_reg_a.reg) == IREG_SIZE_L)) ||
                         ((sz != IREG_SIZE_L) && (do_a == (UOP_MOVZX & UOP_MASK)) &&
                          (is_cmn ? (IREG_GET_SIZE(da->src_reg_a.reg) == sz) : size_matches_width(IREG_GET_SIZE(da->src_reg_a.reg), sz)))) &&
                        ireg_can_forward(da->src_reg_a, cur_ver)) {
                        new_a = da->src_reg_a;
                        got_a = 1;
                    }
                }
                if (ir_reg_is(u->src_reg_b, IREG_flags_op2) && (def_uop[IREG_flags_op2] >= 0)) {
                    const uop_t *db   = &ir->uops[def_uop[IREG_flags_op2]];
                    uint32_t     do_b = db->type & UOP_MASK;

                    if (db->dest_reg_a.version == u->src_reg_b.version) {
                        if (!is_cmn && (do_b == (UOP_MOV_IMM & UOP_MASK)) && reg_is_native_size(db->dest_reg_a)) {
                            b_imm = 1;
                            imm_v = db->imm_data;
                        } else if ((((sz == IREG_SIZE_L) && (do_b == (UOP_MOV & UOP_MASK)) && (IREG_GET_SIZE(db->src_reg_a.reg) == IREG_SIZE_L)) ||
                                    ((sz != IREG_SIZE_L) && (do_b == (UOP_MOVZX & UOP_MASK)) &&
                                     (is_cmn ? (IREG_GET_SIZE(db->src_reg_a.reg) == sz) : size_matches_width(IREG_GET_SIZE(db->src_reg_a.reg), sz)))) &&
                                   ireg_can_forward(db->src_reg_a, cur_ver)) {
                            new_b = db->src_reg_a;
                            got_b = 1;
                        }
                    }
                }
            }

            if (b_imm) {
                if (got_a) {
                    reg_version[IREG_GET_REG(u->src_reg_a.reg)][u->src_reg_a.version].refcount--;
                    reg_version[IREG_GET_REG(new_a.reg)][new_a.version].refcount++;
                    u->src_reg_a = new_a;
                }
                reg_version[IREG_GET_REG(u->src_reg_b.reg)][u->src_reg_b.version].refcount--;
                u->src_reg_b = invalid_ir_reg;
                u->imm_data  = imm_v;
                u->cc        = (uint8_t) cc;
                u->type      = is_set ? UOP_CMP_IMM_SET : ((u->type & ~UOP_MASK) | (UOP_CMP_IMM_JCC_DEST & UOP_MASK));
            } else {
                if (got_a) {
                    reg_version[IREG_GET_REG(u->src_reg_a.reg)][u->src_reg_a.version].refcount--;
                    reg_version[IREG_GET_REG(new_a.reg)][new_a.version].refcount++;
                    u->src_reg_a = new_a;
                }
                if (got_b) {
                    reg_version[IREG_GET_REG(u->src_reg_b.reg)][u->src_reg_b.version].refcount--;
                    reg_version[IREG_GET_REG(new_b.reg)][new_b.version].refcount++;
                    u->src_reg_b = new_b;
                }
            }
        }
        /* Transform A2: CMP_IMM_JZ/JNZ(flags_res, 0), TEST_JS/JNS(flags_res),
           TEST_SET(flags_res), TEST_REG_JCC_DEST(flags_res, flags_res, cc) */
        else if ((((op == (UOP_CMP_IMM_JZ_DEST & UOP_MASK)) || (op == (UOP_CMP_IMM_JNZ_DEST & UOP_MASK))) && (u->imm_data == 0) &&
                  ir_reg_is(u->src_reg_a, IREG_flags_res)) ||
                 (((op == (UOP_TEST_JS_DEST & UOP_MASK)) || (op == (UOP_TEST_JNS_DEST & UOP_MASK)) || (op == (UOP_TEST_SET & UOP_MASK))) &&
                  ir_reg_is(u->src_reg_a, IREG_flags_res)) ||
                 ((op == (UOP_TEST_REG_JCC_DEST & UOP_MASK)) && ir_reg_is(u->src_reg_a, IREG_flags_res) &&
                  (u->src_reg_a.reg == u->src_reg_b.reg) && (u->src_reg_a.version == u->src_reg_b.version))) {
            int def_idx = def_uop[IREG_flags_res];

            if ((def_idx >= 0) && (ir->uops[def_idx].dest_reg_a.version == u->src_reg_a.version)) {
                const uop_t *dr        = &ir->uops[def_idx];
                uint32_t     dr_op     = dr->type & UOP_MASK;
                int          is_set    = (op == (UOP_TEST_SET & UOP_MASK));
                int          is_self   = (op == (UOP_TEST_REG_JCC_DEST & UOP_MASK));
                int          dec_cnt   = is_self ? 2 : 1;
                int          cc        = is_set  ? (int) u->imm_data :
                                         is_self ? (int) u->cc :
                                         (op == (UOP_CMP_IMM_JZ_DEST & UOP_MASK))  ? UOP_CC_Z :
                                         (op == (UOP_CMP_IMM_JNZ_DEST & UOP_MASK)) ? UOP_CC_NZ :
                                         (op == (UOP_TEST_JS_DEST & UOP_MASK))     ? UOP_CC_S : UOP_CC_NS;
                int          is_z      = (cc == UOP_CC_Z) || (cc == UOP_CC_NZ);
                int          is_p      = (cc == UOP_CC_P) || (cc == UOP_CC_NP);
                int          u_sz      = IREG_GET_SIZE(u->src_reg_a.reg);

                /* Chase through UOP_MOVZX(flags_res, flags_res_B/W) to the producing SUB/AND */
                if ((dr_op == (UOP_MOVZX & UOP_MASK)) && ir_reg_is(dr->src_reg_a, IREG_flags_res)) {
                    int prev_idx = reg_version[IREG_flags_res][dr->src_reg_a.version].parent_uop;
                    if ((prev_idx >= 0) && (prev_idx < def_idx)) {
                        const uop_t *prev = &ir->uops[prev_idx];
                        if (((prev->type & UOP_MASK) != UOP_INVALID) && ir_reg_is(prev->dest_reg_a, IREG_flags_res) &&
                            (prev->dest_reg_a.version == dr->src_reg_a.version)) {
                            /* Check no join between prev_idx and def_idx */
                            int ok = 1;
                            for (int k = prev_idx + 1; k <= def_idx; k++) {
                                if (jump_in_deg[k] > 0) {
                                    ok = 0;
                                    break;
                                }
                            }
                            if (ok) {
                                dr    = prev;
                                dr_op = dr->type & UOP_MASK;
                            }
                        }
                    }
                }

                if (is_z && (dr_op == (UOP_SUB & UOP_MASK)) && ireg_can_forward(dr->src_reg_a, cur_ver) && ireg_can_forward(dr->src_reg_b, cur_ver)) {
                    reg_version[IREG_flags_res][u->src_reg_a.version].refcount -= dec_cnt;
                    reg_version[IREG_GET_REG(dr->src_reg_a.reg)][dr->src_reg_a.version].refcount++;
                    reg_version[IREG_GET_REG(dr->src_reg_b.reg)][dr->src_reg_b.version].refcount++;
                    u->src_reg_a = dr->src_reg_a;
                    u->src_reg_b = dr->src_reg_b;
                    if (is_set)
                        u->type = UOP_CMP_SET;
                    else
                        u->type = (u->type & ~UOP_MASK) | (((cc == UOP_CC_Z) ? UOP_CMP_JZ_DEST : UOP_CMP_JNZ_DEST) & UOP_MASK);
                } else if (is_z && (dr_op == (UOP_SUB_IMM & UOP_MASK)) && ireg_can_forward(dr->src_reg_a, cur_ver)) {
                    reg_version[IREG_flags_res][u->src_reg_a.version].refcount -= dec_cnt;
                    reg_version[IREG_GET_REG(dr->src_reg_a.reg)][dr->src_reg_a.version].refcount++;
                    u->src_reg_a = dr->src_reg_a;
                    u->src_reg_b = invalid_ir_reg;
                    u->imm_data  = dr->imm_data;
                    u->cc        = (uint8_t) cc;
                    u->type      = is_set ? UOP_CMP_IMM_SET : ((u->type & ~UOP_MASK) | (UOP_CMP_IMM_JCC_DEST & UOP_MASK));
                } else if ((dr_op == (UOP_AND & UOP_MASK)) && ireg_can_forward(dr->src_reg_a, cur_ver) && ireg_can_forward(dr->src_reg_b, cur_ver) &&
                           (is_z || is_p || size_matches_width(IREG_GET_SIZE(dr->src_reg_a.reg), u_sz))) {
                    reg_version[IREG_flags_res][u->src_reg_a.version].refcount -= dec_cnt;
                    reg_version[IREG_GET_REG(dr->src_reg_a.reg)][dr->src_reg_a.version].refcount++;
                    reg_version[IREG_GET_REG(dr->src_reg_b.reg)][dr->src_reg_b.version].refcount++;
                    u->src_reg_a = dr->src_reg_a;
                    u->src_reg_b = dr->src_reg_b;
                    u->cc        = (uint8_t) cc;
                    u->type      = is_set ? UOP_TEST_REG_SET : ((u->type & ~UOP_MASK) | (UOP_TEST_REG_JCC_DEST & UOP_MASK));
                } else if ((dr_op == (UOP_AND_IMM & UOP_MASK)) && ireg_can_forward(dr->src_reg_a, cur_ver) &&
                           (is_z || is_p || size_matches_width(IREG_GET_SIZE(dr->src_reg_a.reg), u_sz))) {
                    reg_version[IREG_flags_res][u->src_reg_a.version].refcount -= dec_cnt;
                    reg_version[IREG_GET_REG(dr->src_reg_a.reg)][dr->src_reg_a.version].refcount++;
                    u->src_reg_a = dr->src_reg_a;
                    u->src_reg_b = invalid_ir_reg;
                    u->imm_data  = dr->imm_data;
                    u->cc        = (uint8_t) cc;
                    u->type      = is_set ? UOP_TEST_IMM_SET : ((u->type & ~UOP_MASK) | (UOP_TEST_IMM_JCC_DEST & UOP_MASK));
                } else if (((dr_op == (UOP_MOV & UOP_MASK)) || (dr_op == (UOP_MOVZX & UOP_MASK))) && ireg_can_forward(dr->src_reg_a, cur_ver) &&
                           (reg_version[IREG_GET_REG(dr->src_reg_a.reg)][dr->src_reg_a.version].refcount + dec_cnt <= 253) &&
                           (is_z || is_p || size_matches_width(IREG_GET_SIZE(dr->src_reg_a.reg), u_sz))) {
                    ir_reg_t fwd = dr->src_reg_a;

                    if (is_p && !size_matches_width(IREG_GET_SIZE(fwd.reg), IREG_SIZE_B))
                        fwd.reg = IREG_GET_REG(fwd.reg) | IREG_SIZE_B;
                    reg_version[IREG_flags_res][u->src_reg_a.version].refcount -= dec_cnt;
                    reg_version[IREG_GET_REG(fwd.reg)][fwd.version].refcount += dec_cnt;
                    u->src_reg_a = fwd;
                    if (is_self)
                        u->src_reg_b = fwd;
                }
            }
        }

        /* Update tracking state for this uop */
        if ((u->type & UOP_TYPE_BARRIER) || (op == (UOP_CALL_REP_STRING & UOP_MASK)) || (op == (UOP_CALL_INSTRUCTION_FUNC & UOP_MASK)) ||
            (op == (UOP_LOAD_SEG & UOP_MASK))) {
            for (int r = 0; r < IREG_COUNT; r++) {
                def_uop[r] = -1;
                cur_ver[r] = -1;
            }
        } else if ((op == (UOP_CALL_FUNC_ORDERED & UOP_MASK)) || (op == (UOP_CALL_FUNC_RESULT_ORDERED & UOP_MASK))) {
            def_uop[IREG_flags_op]  = -1;
            def_uop[IREG_flags_res] = -1;
            def_uop[IREG_flags_op1] = -1;
            def_uop[IREG_flags_op2] = -1;
            if (!ir_reg_is_invalid(u->dest_reg_a)) {
                int dr_r   = IREG_GET_REG(u->dest_reg_a.reg);
                def_uop[dr_r] = c;
                cur_ver[dr_r] = (int16_t) u->dest_reg_a.version;
            }
        } else if (!ir_reg_is_invalid(u->dest_reg_a)) {
            int dr_r   = IREG_GET_REG(u->dest_reg_a.reg);
            def_uop[dr_r] = c;
            cur_ver[dr_r] = (int16_t) u->dest_reg_a.version;
        }
    }

    /* Transform A3: Promote single-branch Jcc exit regions to UOP_TYPE_COLD */
    {
        int in_cold_dest = -1;

        for (int c = 0; c < n; c++) {
            uop_t   *u  = &ir->uops[c];
            uint32_t op = u->type & UOP_MASK;

            if (c >= in_cold_dest)
                in_cold_dest = -1;
            if (op == UOP_INVALID)
                continue;
            if (u->type & UOP_TYPE_COLD) {
                if (u->jump_dest_uop > in_cold_dest)
                    in_cold_dest = u->jump_dest_uop;
                continue;
            }
            if (in_cold_dest >= 0)
                continue;
            if ((u->type & UOP_TYPE_JUMP) && is_jcc_dest_uop(op)) {
                int dest = u->jump_dest_uop;
                int ok   = 1;
                int last = -1;

                if ((dest <= c + 1) || (dest >= n) || (jump_in_deg[dest] != 1))
                    continue;
                for (int d = c + 1; d < dest; d++) {
                    const uop_t *ud   = &ir->uops[d];
                    uint32_t     udop = ud->type & UOP_MASK;

                    if (jump_in_deg[d] > 0) {
                        ok = 0;
                        break;
                    }
                    if (udop == UOP_INVALID)
                        continue;
                    if ((ud->type & (UOP_TYPE_JUMP | UOP_TYPE_COLD | UOP_TYPE_BARRIER)) || !ir_reg_is_invalid(ud->src_reg_a) ||
                        !ir_reg_is_invalid(ud->src_reg_b) || !ir_reg_is_invalid(ud->src_reg_c)) {
                        ok = 0;
                        break;
                    }
                    if ((udop == (UOP_MOV_IMM & UOP_MASK)) && ir_reg_is(ud->dest_reg_a, IREG_pc))
                        last = d;
                    else if ((udop == (UOP_JMP & UOP_MASK)) && (ud->p == codegen_exit_rout))
                        last = d;
                    else {
                        ok = 0;
                        break;
                    }
                }
                if (ok && (last >= 0) && ((ir->uops[last].type & UOP_MASK) == (UOP_JMP & UOP_MASK))) {
                    u->type      = (u->type & ~UOP_TYPE_ORDER_BARRIER) | UOP_TYPE_COLD;
                    in_cold_dest = dest;
                }
            }
        }
    }
}

/* Pass 2: Barrier-aware backward liveness for IREG_flags_{op,res,op1,op2}.
   Deletes dead flag writes, computes lazy_kill_after[] for fault-only barriers,
   and computes cold_kill_after[] for UOP_TYPE_COLD Jcc exits. */
static void
codegen_flags_liveness_pass(ir_data_t *ir)
{
    static int8_t   known_op[UOP_NR_MAX + 1];
    static uint8_t  live_hot_before[UOP_NR_MAX + 1];
    static uint8_t  live_fault_before[UOP_NR_MAX + 1];
    static uint16_t jump_in_deg[UOP_NR_MAX + 1];
    int             n = ir->wr_pos;

    memset(lazy_kill_after, 0, n);
    memset(cold_kill_after, 0, n);
    memset(jump_in_deg, 0, sizeof(uint16_t) * (n + 1));

    for (int c = 0; c < n; c++) {
        const uop_t *u = &ir->uops[c];

        if ((u->type & UOP_MASK) == UOP_INVALID)
            continue;
        if ((u->type & UOP_TYPE_JUMP) && (u->jump_dest_uop >= 0)) {
            if ((u->jump_dest_uop <= c) || (u->jump_dest_uop > n))
                return;
            jump_in_deg[u->jump_dest_uop]++;
        }
    }
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    if ((true_loop_barrier > 0) && (true_loop_barrier < n))
        jump_in_deg[true_loop_barrier]++;
#    endif

    /* Forward pass: track known flags_op constant at each uop */
    {
        int cur = -1;

        for (int c = 0; c < n; c++) {
            const uop_t *u  = &ir->uops[c];
            uint32_t     op = u->type & UOP_MASK;

            if (jump_in_deg[c] > 0)
                cur = -1;
            known_op[c] = (int8_t) cur;
            if (op == UOP_INVALID)
                continue;
            if ((op == (UOP_MOV_IMM & UOP_MASK)) && ir_reg_is(u->dest_reg_a, IREG_flags_op) && reg_is_native_size(u->dest_reg_a) && (u->imm_data <= FLAGS_SHRD32)) {
                cur = (int) u->imm_data;
            } else if ((u->type & UOP_TYPE_BARRIER) || (op == (UOP_CALL_FUNC_ORDERED & UOP_MASK)) ||
                       (op == (UOP_CALL_FUNC_RESULT_ORDERED & UOP_MASK)) || (op == (UOP_CALL_REP_STRING & UOP_MASK)) ||
                       (op == (UOP_LOAD_SEG & UOP_MASK)) || (op == (UOP_CALL_INSTRUCTION_FUNC & UOP_MASK)) ||
                       ir_reg_is(u->dest_reg_a, IREG_flags_op)) {
                cur = -1;
            }
        }
        known_op[n] = (int8_t) cur;
    }

    /* Backward pass: exact liveness of {flags_op, flags_res, flags_op1, flags_op2} */
    live_hot_before[n]   = flags_op_needs_mask(known_op[n]);
    live_fault_before[n] = 0;

    for (int c = n - 1; c >= 0; c--) {
        uop_t   *u     = &ir->uops[c];
        uint32_t op    = u->type & UOP_MASK;
        uint8_t  lhot  = live_hot_before[c + 1];
        uint8_t  lflt  = live_fault_before[c + 1];

        if (op == UOP_INVALID) {
            live_hot_before[c]   = lhot;
            live_fault_before[c] = lflt;
            continue;
        }

        if (op == (UOP_JMP & UOP_MASK)) {
            /* Unconditional exit out of block */
            lhot = flags_op_needs_mask(known_op[c]);
            lflt = 0;
        } else if (op == (UOP_JMP_DEST & UOP_MASK)) {
            lhot = live_hot_before[u->jump_dest_uop];
            lflt = live_fault_before[u->jump_dest_uop];
        } else if ((u->type & UOP_TYPE_JUMP) && (u->jump_dest_uop >= 0)) {
            uint8_t dhot = live_hot_before[u->jump_dest_uop];
            uint8_t dflt = live_fault_before[u->jump_dest_uop];

            if ((u->type & UOP_TYPE_COLD) && (u->jump_dest_uop < n) && !codegen_cold_rejoins(ir, c)) {
                cold_kill_after[c] = (uint8_t) ((lhot | lflt) & ~(dhot | dflt));
            }
            lhot |= dhot;
            lflt |= dflt;
        } else if (codegen_uop_is_lazy(u)) {
            uint8_t need  = flags_op_needs_mask(known_op[c]);
            uint8_t after = (uint8_t) (lhot | lflt);

            lazy_kill_after[c] = (uint8_t) (need & ~after);
            lflt |= need;
        } else if ((u->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER)) && (op != (UOP_NOP_BARRIER & UOP_MASK)) &&
                   (op != (UOP_LOAD_FUNC_ARG_0_IMM & UOP_MASK)) && (op != (UOP_LOAD_FUNC_ARG_1_IMM & UOP_MASK)) &&
                   (op != (UOP_LOAD_FUNC_ARG_2_IMM & UOP_MASK)) && (op != (UOP_LOAD_FUNC_ARG_3_IMM & UOP_MASK))) {
            lhot |= flags_op_needs_mask(known_op[c]);
        }

        /* Check if this uop writes a dead flag register */
        if (!ir_reg_is_invalid(u->dest_reg_a)) {
            int db = flag_reg_bit(IREG_GET_REG(u->dest_reg_a.reg));

            if (db) {
                int r = IREG_GET_REG(u->dest_reg_a.reg);
                int v = u->dest_reg_a.version;

                if (is_pure_flag_uop(op) && !(u->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP | UOP_TYPE_COLD)) &&
                    !((lhot | lflt) & db) && (reg_version[r][v].refcount == 0)) {
                    flags_dead_unread(u->src_reg_a);
                    flags_dead_unread(u->src_reg_b);
                    flags_dead_unread(u->src_reg_c);
                    reg_version[r][v].flags |= REG_FLAGS_DEAD;
                    u->type = UOP_INVALID;
                    live_hot_before[c]   = lhot;
                    live_fault_before[c] = lflt;
                    continue;
                }
                if (reg_is_native_size(u->dest_reg_a)) {
                    lhot &= (uint8_t) ~db;
                    lflt &= (uint8_t) ~db;
                }
            }
        }

        /* Direct IR reads of flags_* keep them live on hot path */
        if (!ir_reg_is_invalid(u->src_reg_a))
            lhot |= (uint8_t) flag_reg_bit(IREG_GET_REG(u->src_reg_a.reg));
        if (!ir_reg_is_invalid(u->src_reg_b))
            lhot |= (uint8_t) flag_reg_bit(IREG_GET_REG(u->src_reg_b.reg));
        if (!ir_reg_is_invalid(u->src_reg_c))
            lhot |= (uint8_t) flag_reg_bit(IREG_GET_REG(u->src_reg_c.reg));

        live_hot_before[c]   = lhot;
        live_fault_before[c] = lflt;
    }
}

static inline int
uop_is_fused_jcc_sized(const uop_t *up)
{
    int dsz = IREG_GET_SIZE(up->dest_reg_a.reg);

    if ((dsz != IREG_SIZE_L) && (dsz != IREG_SIZE_W) && (dsz != IREG_SIZE_B))
        return 0;
    if (!ir_reg_is_invalid(up->src_reg_a) && (IREG_GET_SIZE(up->src_reg_a.reg) != dsz))
        return 0;
    if (!ir_reg_is_invalid(up->src_reg_b) && (IREG_GET_SIZE(up->src_reg_b.reg) != dsz))
        return 0;
    return 1;
}

static inline uint32_t
ireg_size_mask(int sz)
{
    if ((sz == IREG_SIZE_B) || (sz == IREG_SIZE_BH))
        return 0xffu;
    if (sz == IREG_SIZE_W)
        return 0xffffu;
    return 0xffffffffu;
}

/* Check whether branch operand `cand` represents `target` either directly or
   via a MOV/MOVZX into a flags_op1/flags_op2/flags_res temporary produced
   before `c` with no control-flow join in between. */
static int
branch_op_matches(const ir_data_t *ir, const uint16_t *jump_in_deg, int c, ir_reg_t cand, ir_reg_t target, int flag_ireg)
{
    if (ir_reg_is_invalid(cand) || ir_reg_is_invalid(target))
        return 0;
    if ((cand.reg == target.reg) && (cand.version == target.version))
        return 1;
    if (flag_ireg >= 0 && ir_reg_is(cand, flag_ireg) && size_matches_width(IREG_GET_SIZE(cand.reg), IREG_GET_SIZE(target.reg))) {
        int pu = reg_version[flag_ireg][cand.version].parent_uop;
        if ((pu >= 0) && (pu < c)) {
            const uop_t *up  = &ir->uops[pu];
            uint32_t     uop = up->type & UOP_MASK;
            if (((uop == (UOP_MOV & UOP_MASK)) || (uop == (UOP_MOVZX & UOP_MASK))) &&
                ir_reg_is(up->dest_reg_a, flag_ireg) && (up->dest_reg_a.version == cand.version) &&
                (up->src_reg_a.reg == target.reg) && (up->src_reg_a.version == target.version)) {
                for (int k = pu + 1; k <= c; k++) {
                    if (jump_in_deg[k] > 0)
                        return 0;
                }
                return 1;
            }
        }
    }
    return 0;
}

/* Pass 3: Sink cold-only flags_res computations (CMP's SUB, TEST's AND, or
   ALU's MOV/MOVZX into flags_res) into cold exits, then fuse destructive ALU
   + UOP_TYPE_COLD Jcc (unary Z/S/P/LE and binary SUB/SUB_IMM/ADD/ADD_IMM). */
static void
codegen_ir_fuse_alu_and_sink(ir_data_t *ir)
{
    static uint16_t jump_in_deg[UOP_NR_MAX + 1];
    int             n = ir->wr_pos;

    for (int c = 0; c < n; c++)
        cold_sink_uop[c] = -1;
    memset(jump_in_deg, 0, sizeof(uint16_t) * (n + 1));

    for (int c = 0; c < n; c++) {
        const uop_t *u = &ir->uops[c];

        if ((u->type & UOP_MASK) == UOP_INVALID)
            continue;
        if ((u->type & UOP_TYPE_JUMP) && (u->jump_dest_uop >= 0)) {
            if ((u->jump_dest_uop <= c) || (u->jump_dest_uop > n))
                return;
            jump_in_deg[u->jump_dest_uop]++;
        }
    }
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    if ((true_loop_barrier > 0) && (true_loop_barrier < n))
        jump_in_deg[true_loop_barrier]++;
#    endif

    for (int c = 0; c < n; c++) {
        uop_t   *u  = &ir->uops[c];
        uint32_t op = u->type & UOP_MASK;

        if ((op == UOP_INVALID) || !(u->type & UOP_TYPE_COLD) || (u->jump_dest_uop >= n) || codegen_cold_rejoins(ir, c))
            continue;

        /* 3b (first): Sink cold-only flags_res write (SUB/AND/MOV/MOVZX) into
           the cold exit region so it doesn't block Pass 3a ALU+Jcc fusion. */
        if (cold_kill_after[c] & FLIVE_RES) {
            for (int k = c - 1; k >= 0; k--) {
                uop_t   *uk   = &ir->uops[k];
                uint32_t ukop = uk->type & UOP_MASK;

                if (jump_in_deg[k + 1] > 0)
                    break;
                if (ukop == UOP_INVALID)
                    continue;
                if (uk->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP | UOP_TYPE_COLD))
                    break;
                if (ir_reg_is(uk->dest_reg_a, IREG_flags_res)) {
                    const int is_mov = (ukop == (UOP_MOV & UOP_MASK)) || (ukop == (UOP_MOVZX & UOP_MASK));
                    const int is_alu = (ukop == (UOP_SUB & UOP_MASK)) || (ukop == (UOP_SUB_IMM & UOP_MASK)) ||
                                       (ukop == (UOP_AND & UOP_MASK)) || (ukop == (UOP_AND_IMM & UOP_MASK));
                    if (reg_is_native_size(uk->dest_reg_a) && (reg_version[IREG_flags_res][uk->dest_reg_a.version].refcount == 0) &&
                        (is_alu || is_mov)) {
                        const ir_reg_t srcs[2]  = { uk->src_reg_a, uk->src_reg_b };
                        int            can_sink = 1;

                        for (int si = 0; si < 2; si++) {
                            int sr;

                            if (ir_reg_is_invalid(srcs[si]))
                                continue;
                            sr = IREG_GET_REG(srcs[si].reg);
                            if (is_mov && (flag_reg_bit(sr) || (sr == IREG_cycles) || !ireg_is_permanent(sr))) {
                                can_sink = 0;
                                break;
                            }
                            if (!ireg_is_permanent(sr)) {
                                int read_by_c = (!ir_reg_is_invalid(u->src_reg_a) && (IREG_GET_REG(u->src_reg_a.reg) == sr) &&
                                                 (u->src_reg_a.version == srcs[si].version)) ||
                                                (!ir_reg_is_invalid(u->src_reg_b) && (IREG_GET_REG(u->src_reg_b.reg) == sr) &&
                                                 (u->src_reg_b.version == srcs[si].version));
                                if (!read_by_c) {
                                    can_sink = 0;
                                    break;
                                }
                            }
                            for (int m = k + 1; m <= c; m++) {
                                if (((ir->uops[m].type & UOP_MASK) != UOP_INVALID) && ir_reg_is(ir->uops[m].dest_reg_a, sr)) {
                                    can_sink = 0;
                                    break;
                                }
                            }
                            if (!can_sink)
                                break;
                        }
                        if (can_sink) {
                            flags_dead_unread(uk->src_reg_a);
                            flags_dead_unread(uk->src_reg_b);
                            cold_sink_uop[c]  = (int16_t) k;
                            cold_sink_type[c] = uk->type;
                            uk->type          = UOP_INVALID;
                        }
                    }
                    break;
                }
            }
        }

        /* 3a-1: Unary result-test fusion:
           CMP_IMM_JZ/JNZ(z, 0), TEST_JS/JNS(z), TEST_REG_JCC_DEST(z, z, cc) */
        if (((op == (UOP_CMP_IMM_JZ_DEST & UOP_MASK)) && (u->imm_data == 0)) ||
            ((op == (UOP_CMP_IMM_JNZ_DEST & UOP_MASK)) && (u->imm_data == 0)) ||
            (op == (UOP_TEST_JS_DEST & UOP_MASK)) || (op == (UOP_TEST_JNS_DEST & UOP_MASK)) ||
            ((op == (UOP_TEST_REG_JCC_DEST & UOP_MASK)) && !ir_reg_is_invalid(u->src_reg_a) &&
             (u->src_reg_a.reg == u->src_reg_b.reg) && (u->src_reg_a.version == u->src_reg_b.version))) {
            ir_reg_t z            = u->src_reg_a;
            int      zr           = IREG_GET_REG(z.reg);
            int      is_self_test = (op == (UOP_TEST_REG_JCC_DEST & UOP_MASK));
            int      cc           = is_self_test                              ? (int) u->cc :
                                    (op == (UOP_CMP_IMM_JZ_DEST & UOP_MASK))  ? UOP_CC_Z :
                                    (op == (UOP_CMP_IMM_JNZ_DEST & UOP_MASK)) ? UOP_CC_NZ :
                                    (op == (UOP_TEST_JS_DEST & UOP_MASK))     ? UOP_CC_S : UOP_CC_NS;
            int      is_p         = (cc == UOP_CC_P) || (cc == UOP_CC_NP);
            int      is_le        = (cc == UOP_CC_LE) || (cc == UOP_CC_NLE);

            if (!ir_reg_is_invalid(z) && !flag_reg_bit(zr) && (zr != IREG_cycles)) {
                int p = -1;

                for (int k = c - 1; k >= 0; k--) {
                    const uop_t *uk   = &ir->uops[k];
                    uint32_t     ukop = uk->type & UOP_MASK;

                    if (jump_in_deg[k + 1] > 0)
                        break;
                    if (ukop == UOP_INVALID)
                        continue;
                    if (!ir_reg_is_invalid(uk->dest_reg_a) && (IREG_GET_REG(uk->dest_reg_a.reg) == zr)) {
                        int sz_ok = (uk->dest_reg_a.reg == z.reg) ||
                                    (is_p && (IREG_GET_SIZE(z.reg) == IREG_SIZE_B) && (IREG_GET_SIZE(uk->dest_reg_a.reg) != IREG_SIZE_BH));
                        if (sz_ok && (uk->dest_reg_a.version == z.version))
                            p = k;
                        break;
                    }
                    if ((uk->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP | UOP_TYPE_COLD)) ||
                        ir_reg_is(uk->src_reg_a, zr) || ir_reg_is(uk->src_reg_b, zr) || ir_reg_is(uk->src_reg_c, zr))
                        break;
                    if (!ir_reg_is(uk->dest_reg_a, IREG_cycles) && !flag_reg_bit(IREG_GET_REG(uk->dest_reg_a.reg)))
                        break;
                }

                if (p >= 0) {
                    uop_t   *up    = &ir->uops[p];
                    uint32_t upop  = up->type & UOP_MASK;
                    uint32_t fused = 0;

                    if (uop_is_fused_jcc_sized(up)) {
                        switch (upop) {
                            case UOP_AND & UOP_MASK:     fused = UOP_AND_JCC_DEST;     break;
                            case UOP_OR & UOP_MASK:      fused = UOP_OR_JCC_DEST;      break;
                            case UOP_XOR & UOP_MASK:     fused = UOP_XOR_JCC_DEST;     break;
                            case UOP_AND_IMM & UOP_MASK: fused = UOP_AND_IMM_JCC_DEST; break;
                            case UOP_OR_IMM & UOP_MASK:  fused = UOP_OR_IMM_JCC_DEST;  break;
                            case UOP_XOR_IMM & UOP_MASK: fused = UOP_XOR_IMM_JCC_DEST; break;
                            case UOP_ADD & UOP_MASK:     if (!is_le) fused = UOP_ADD_JCC_DEST;     break;
                            case UOP_SUB & UOP_MASK:     if (!is_le) fused = UOP_SUB_JCC_DEST;     break;
                            case UOP_ADD_IMM & UOP_MASK: if (!is_le) fused = UOP_ADD_IMM_JCC_DEST; break;
                            case UOP_SUB_IMM & UOP_MASK: if (!is_le) fused = UOP_SUB_IMM_JCC_DEST; break;
                            case UOP_SHL_IMM & UOP_MASK: if (!is_le && (up->imm_data & 31u)) fused = UOP_SHL_IMM_JCC_DEST; break;
                            case UOP_SHR_IMM & UOP_MASK: if (!is_le && (up->imm_data & 31u)) fused = UOP_SHR_IMM_JCC_DEST; break;
                            case UOP_SAR_IMM & UOP_MASK: if (!is_le && (up->imm_data & 31u)) fused = UOP_SAR_IMM_JCC_DEST; break;
                            default: break;
                        }
                    }
                    if (fused) {
                        int sa = ir_reg_is_invalid(up->src_reg_a) ? -1 : IREG_GET_REG(up->src_reg_a.reg);
                        int sb = ir_reg_is_invalid(up->src_reg_b) ? -1 : IREG_GET_REG(up->src_reg_b.reg);

                        if ((sa == IREG_cycles) || (sb == IREG_cycles) || ((sa >= 0) && flag_reg_bit(sa)) || ((sb >= 0) && flag_reg_bit(sb)))
                            fused = 0;
                    }
                    if (fused) {
                        reg_version[zr][z.version].refcount -= is_self_test ? 2 : 1;
                        reg_version[zr][z.version].parent_uop = (uint16_t) c;
                        u->type       = fused;
                        u->cc         = (uint8_t) cc;
                        u->dest_reg_a = up->dest_reg_a;
                        u->src_reg_a  = up->src_reg_a;
                        u->src_reg_b  = up->src_reg_b;
                        u->src_reg_c  = invalid_ir_reg;
                        u->imm_data   = up->imm_data;
                        up->type      = UOP_INVALID;
                    }
                }
            }
        }
        /* 3a-2: Binary SUB/SUB_IMM/ADD/ADD_IMM + CMP/CMN cold Jcc fusion for all conditions */
        else if ((cmp_dest_to_cc(op) >= 0) || (op == (UOP_CMP_IMM_JCC_DEST & UOP_MASK)) || (op == (UOP_CMN_JCC_DEST & UOP_MASK))) {
            int is_cmp_imm = (op == (UOP_CMP_IMM_JCC_DEST & UOP_MASK));
            int is_cmn     = (op == (UOP_CMN_JCC_DEST & UOP_MASK));
            int cc         = is_cmp_imm ? (int) u->cc : is_cmn ? (int) u->cc : cmp_dest_to_cc(op);

            for (int k = c - 1; k >= 0; k--) {
                uop_t   *up    = &ir->uops[k];
                uint32_t upop  = up->type & UOP_MASK;
                uint32_t fused = 0;

                if (jump_in_deg[k + 1] > 0)
                    break;
                if (upop == UOP_INVALID)
                    continue;
                if (up->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP | UOP_TYPE_COLD))
                    break;
                if (ir_reg_is_invalid(up->dest_reg_a))
                    break;

                int dr = IREG_GET_REG(up->dest_reg_a.reg);
                if (flag_reg_bit(dr) || (dr == IREG_cycles))
                    continue;

                if (uop_is_fused_jcc_sized(up)) {
                    int      dsz  = IREG_GET_SIZE(up->dest_reg_a.reg);
                    uint32_t mask = ireg_size_mask(dsz);

                    if (!is_cmp_imm && !is_cmn && (upop == (UOP_SUB & UOP_MASK)) &&
                        branch_op_matches(ir, jump_in_deg, c, u->src_reg_a, up->src_reg_a, IREG_flags_op1) &&
                        branch_op_matches(ir, jump_in_deg, c, u->src_reg_b, up->src_reg_b, IREG_flags_op2)) {
                        fused = UOP_SUB_JCC_DEST;
                    } else if (is_cmp_imm && (upop == (UOP_SUB_IMM & UOP_MASK)) &&
                               ((u->imm_data & mask) == (up->imm_data & mask)) &&
                               branch_op_matches(ir, jump_in_deg, c, u->src_reg_a, up->src_reg_a, IREG_flags_op1)) {
                        fused = UOP_SUB_IMM_JCC_DEST;
                    } else if (is_cmn && (upop == (UOP_ADD & UOP_MASK)) &&
                               ((branch_op_matches(ir, jump_in_deg, c, u->src_reg_a, up->src_reg_a, IREG_flags_op1) &&
                                 branch_op_matches(ir, jump_in_deg, c, u->src_reg_b, up->src_reg_b, IREG_flags_op2)) ||
                                (branch_op_matches(ir, jump_in_deg, c, u->src_reg_a, up->src_reg_b, IREG_flags_op1) &&
                                 branch_op_matches(ir, jump_in_deg, c, u->src_reg_b, up->src_reg_a, IREG_flags_op2)))) {
                        fused = UOP_ADD_JCC_DEST;
                    } else if (!is_cmp_imm && !is_cmn && ((cc == UOP_CC_B) || (cc == UOP_CC_NB)) &&
                               (upop == (UOP_ADD & UOP_MASK)) &&
                               branch_op_matches(ir, jump_in_deg, c, u->src_reg_a, up->dest_reg_a, IREG_flags_res) &&
                               (branch_op_matches(ir, jump_in_deg, c, u->src_reg_b, up->src_reg_a, IREG_flags_op1) ||
                                branch_op_matches(ir, jump_in_deg, c, u->src_reg_b, up->src_reg_b, IREG_flags_op2))) {
                        fused = UOP_ADD_JCC_DEST;
                    } else if (is_cmp_imm && ((cc == UOP_CC_B) || (cc == UOP_CC_NB)) &&
                               (upop == (UOP_ADD_IMM & UOP_MASK)) &&
                               ((u->imm_data & mask) == (up->imm_data & mask)) &&
                               branch_op_matches(ir, jump_in_deg, c, u->src_reg_a, up->dest_reg_a, IREG_flags_res)) {
                        fused = UOP_ADD_IMM_JCC_DEST;
                    }
                }

                if (fused) {
                    int sa = ir_reg_is_invalid(up->src_reg_a) ? -1 : IREG_GET_REG(up->src_reg_a.reg);
                    int sb = ir_reg_is_invalid(up->src_reg_b) ? -1 : IREG_GET_REG(up->src_reg_b.reg);
                    int ok = (sa != IREG_cycles) && (sb != IREG_cycles) &&
                             ((sa < 0) || !flag_reg_bit(sa)) && ((sb < 0) || !flag_reg_bit(sb));

                    for (int m = k + 1; ok && (m < c); m++) {
                        const uop_t *um = &ir->uops[m];
                        if ((um->type & UOP_MASK) == UOP_INVALID)
                            continue;
                        if (ir_reg_is(um->src_reg_a, dr) || ir_reg_is(um->src_reg_b, dr) || ir_reg_is(um->src_reg_c, dr))
                            ok = 0;
                        if ((sa >= 0) && ir_reg_is(um->dest_reg_a, sa))
                            ok = 0;
                        if ((sb >= 0) && ir_reg_is(um->dest_reg_a, sb))
                            ok = 0;
                    }
                    if (ok) {
                        flags_dead_unread(u->src_reg_a);
                        flags_dead_unread(u->src_reg_b);
                        reg_version[dr][up->dest_reg_a.version].parent_uop = (uint16_t) c;
                        u->type       = fused;
                        u->cc         = (uint8_t) cc;
                        u->dest_reg_a = up->dest_reg_a;
                        u->src_reg_a  = up->src_reg_a;
                        u->src_reg_b  = up->src_reg_b;
                        u->src_reg_c  = invalid_ir_reg;
                        u->imm_data   = up->imm_data;
                        up->type      = UOP_INVALID;
                    }
                }
                break;
            }
        }
    }
}

#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
/* Determine whether this block unconditionally overwrites all 6 guest flags
   (CF, PF, AF, ZF, SF, OF) in cpu_state.flags_{op,res,op1,op2} before any
   read of flags, fault/memory/call barrier, or branch. When set, direct-link
   predecessors with sunk flag stores can bypass their flush_stub and jump
   straight to this block's entry. */
static void
compute_block_kills_all_flags(const ir_data_t *ir, codeblock_t *block)
{
    uint8_t written     = 0;
    uint8_t written_any = 0;

    block->flags &= ~CODEBLOCK_KILLS_ALL_FLAGS;
    if (block->flags & (CODEBLOCK_CHECKED | CODEBLOCK_STATIC_TOP))
        return;

    for (int c = 0; c < ir->wr_pos; c++) {
        const uop_t   *u  = &ir->uops[c];
        const uint32_t op = u->type & UOP_MASK;

        if (op == UOP_INVALID)
            continue;
        if (flags_jump_dest[c] ||
            (u->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP | UOP_TYPE_COLD | UOP_TYPE_JUMP_DEST)))
            return;
        if (ir_reg_is(u->src_reg_a, IREG_flags) || ir_reg_is(u->src_reg_b, IREG_flags) || ir_reg_is(u->src_reg_c, IREG_flags) ||
            ir_reg_is(u->src_reg_a, IREG_flags_op) || ir_reg_is(u->src_reg_b, IREG_flags_op) || ir_reg_is(u->src_reg_c, IREG_flags_op))
            return;
        if (!(written_any & FLIVE_RES) &&
            (ir_reg_is(u->src_reg_a, IREG_flags_res) || ir_reg_is(u->src_reg_b, IREG_flags_res) || ir_reg_is(u->src_reg_c, IREG_flags_res)))
            return;
        if (!(written_any & FLIVE_OP1) &&
            (ir_reg_is(u->src_reg_a, IREG_flags_op1) || ir_reg_is(u->src_reg_b, IREG_flags_op1) || ir_reg_is(u->src_reg_c, IREG_flags_op1)))
            return;
        if (!(written_any & FLIVE_OP2) &&
            (ir_reg_is(u->src_reg_a, IREG_flags_op2) || ir_reg_is(u->src_reg_b, IREG_flags_op2) || ir_reg_is(u->src_reg_c, IREG_flags_op2)))
            return;
        if (((op == (UOP_MOV_REG_PTR & UOP_MASK)) || (op == (UOP_MOVZX_REG_PTR_8 & UOP_MASK)) || (op == (UOP_MOVZX_REG_PTR_16 & UOP_MASK))) &&
            ((u->p == (void *) &cpu_state.flags) || (u->p == (void *) &cpu_state.flags_op) ||
             (u->p == (void *) &cpu_state.flags_res) || (u->p == (void *) &cpu_state.flags_op1) || (u->p == (void *) &cpu_state.flags_op2)))
            return;

        if (!ir_reg_is_invalid(u->dest_reg_a)) {
            const int dr     = IREG_GET_REG(u->dest_reg_a.reg);
            const int native = reg_is_native_size(u->dest_reg_a);

            if (dr == IREG_flags_res) {
                written_any |= FLIVE_RES;
                if (native)
                    written |= FLIVE_RES;
            } else if (dr == IREG_flags_op1) {
                written_any |= FLIVE_OP1;
                if (native)
                    written |= FLIVE_OP1;
            } else if (dr == IREG_flags_op2) {
                written_any |= FLIVE_OP2;
                if (native)
                    written |= FLIVE_OP2;
            } else if (dr == IREG_flags_op) {
                if (!native || (op != (UOP_MOV_IMM & UOP_MASK)))
                    return;
                switch (u->imm_data) {
                    case FLAGS_ZN8:
                    case FLAGS_ZN16:
                    case FLAGS_ZN32:
                        if (written & FLIVE_RES)
                            block->flags |= CODEBLOCK_KILLS_ALL_FLAGS;
                        return;
                    case FLAGS_ADD8:
                    case FLAGS_ADD16:
                    case FLAGS_ADD32:
                    case FLAGS_SUB8:
                    case FLAGS_SUB16:
                    case FLAGS_SUB32:
                        if ((written & (FLIVE_RES | FLIVE_OP1 | FLIVE_OP2)) == (FLIVE_RES | FLIVE_OP1 | FLIVE_OP2))
                            block->flags |= CODEBLOCK_KILLS_ALL_FLAGS;
                        return;
                    default:
                        return;
                }
            }
        }
    }
}
#    endif
#endif

#ifdef CODEGEN_BACKEND_HAS_LATE_LIMITS
static struct {
    void *routine;
    void *late[LATE_NR];
} late_routines[LATE_ROUTINES];

void
codegen_late_routines_init(codeblock_t *block, void *const routines[LATE_ROUTINES])
{
    for (int c = 0; c < LATE_ROUTINES; c++) {
        const int size = ((c % 6) == 1) ? 2 : 4;

        late_routines[c].routine           = routines[c];
        late_routines[c].late[LATE_DS]     = codegen_build_late_routine(block, routines[c], LATE_DS, size);
        late_routines[c].late[LATE_SS]     = codegen_build_late_routine(block, routines[c], LATE_SS, size);
        late_routines[c].late[LATE_SS_TOP] = codegen_build_late_routine(block, routines[c], LATE_SS_TOP, size);
    }
}

void *
codegen_mem_late_rout(void *routine, const uop_t *uop)
{
    const int kind = (uop->src_reg_a.reg == IREG_DS_base) ? LATE_DS : ((uop->late_limits & LATE_LIMIT_TOP) ? LATE_SS_TOP : LATE_SS);

    if (!uop->late_limits)
        return NULL;
    for (int c = 0; c < LATE_ROUTINES; c++) {
        if (late_routines[c].routine == routine)
            return late_routines[c].late[kind];
    }
    fatal("codegen_mem_late_rout - unknown routine %p\n", routine);
    return NULL;
}

int
codegen_is_late_routine(const void *p)
{
    for (int c = 0; c < LATE_ROUTINES * LATE_NR; c++) {
        if (late_routines[c / LATE_NR].late[c % LATE_NR] == p)
            return 1;
    }
    return 0;
}

/*Whether the access can make test's limit test on its slow path: the
  operand the test was made for, leaving with the same cycles*/
static int
codegen_limits_fit(const uop_t *test, const uop_t *access)
{
    uint32_t offset = access->imm_data;
    int      size;

    switch (access->type & UOP_MASK) {
        case UOP_MEM_LOAD_REG & UOP_MASK:
        case UOP_MEM_LOAD_SINGLE & UOP_MASK:
        case UOP_MEM_LOAD_DOUBLE & UOP_MASK:
            size = IREG_GET_SIZE(access->dest_reg_a.reg);
            break;
        case UOP_MEM_STORE_REG & UOP_MASK:
        case UOP_MEM_STORE_SINGLE & UOP_MASK:
        case UOP_MEM_STORE_DOUBLE & UOP_MASK:
            size = IREG_GET_SIZE(access->src_reg_c.reg);
            break;
        case UOP_MEM_STORE_IMM_8 & UOP_MASK:
            size   = IREG_SIZE_B;
            offset = 0;
            break;
        case UOP_MEM_STORE_IMM_16 & UOP_MASK:
            size   = IREG_SIZE_W;
            offset = 0;
            break;
        case UOP_MEM_STORE_IMM_32 & UOP_MASK:
            size   = IREG_SIZE_L;
            offset = 0;
            break;
        default:
            return 0;
    }
    /*A push or pop of a word or a dword: imm is its size - 1*/
    if ((test->late_limits & LATE_LIMIT_TOP) && (size != ((test->imm_data == 3) ? IREG_SIZE_L : IREG_SIZE_W)))
        return 0;
    return !offset && !access->is_a16 &&
           ((access->src_reg_a.reg == ((test->p == codegen_ss_rout) ? IREG_SS_base : IREG_DS_base)) ||
            ((test->p == codegen_ss_rout) && (test->late_limits == LATE_LIMIT_TOP) && (access->src_reg_a.reg == IREG_INVALID))) &&
           (access->src_reg_b.reg == test->src_reg_a.reg) && (access->src_reg_b.version == test->src_reg_a.version) &&
           (access->imm_data2 == test->imm_data2);
}

/*Limit tests that need not be made before their access, left out: the
  access makes them on its slow path (codegen_mem_late_rout), which every
  operand they fail for takes. One past 4 GB is misaligned, as the base is 0;
  one below the low limit is on a page the _hi tables never hold. Done once
  the block is generated, as the timing model and the unrolling count uops.
  What comes between the two only makes temporaries*/
static void
codegen_late_limits_pass(ir_data_t *ir)
{
    for (int c = 0; c < ir->wr_pos; c++) {
        uop_t *test = &ir->uops[c];

        if (!test->late_limits)
            continue;
        for (int d = c + 1; (d < ir->wr_pos) && !flags_jump_dest[d]; d++) {
            uop_t *uop = &ir->uops[d];

            if ((uop->type & UOP_MASK) == UOP_INVALID)
                continue;
            if (codegen_limits_fit(test, uop)) {
                uop->late_limits = test->late_limits;
                if (uop->late_limits & LATE_LIMIT_LOW)
                    mem_lookup_hi_start();
                flags_dead_unread(test->src_reg_a);
                flags_dead_unread(test->src_reg_b);
                test->type = UOP_INVALID;
                c          = d;
                break;
            }
            if ((uop->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP)) || ir_reg_is_invalid(uop->dest_reg_a) || !codegen_reg_is_temp(uop->dest_reg_a.reg))
                break;
        }
    }
}
#endif

/*Intra-block EA CSE & displacement folding pass (M8.3): eliminates redundant
  recomputations of IREG_eaaddr with identical (base_ver, index_ver, scale) and
  folds small constant displacement deltas into flat-segment MEM_LOAD/STORE_REG
  imm_data so subsequent page-base CSE can group them under a single lookup.*/
static int
extract_ea_expr(const uop_t *u, int *base_reg, int *base_ver, int *idx_reg, int *idx_ver, uint8_t *scale, uint32_t *disp)
{
    const uint32_t op = u->type & UOP_MASK;
    int            br = -1, bv = 0, ir_r = -1, iv = 0;
    uint8_t        sc = 0;
    uint32_t       dp = 0;

    switch (op) {
        case UOP_LEA & UOP_MASK:
            if (!ir_reg_is_invalid(u->src_reg_a)) {
                if (IREG_GET_SIZE(u->src_reg_a.reg) != IREG_SIZE_L)
                    return 0;
                br = IREG_GET_REG(u->src_reg_a.reg);
                bv = u->src_reg_a.version;
            }
            if (!ir_reg_is_invalid(u->src_reg_b)) {
                if (IREG_GET_SIZE(u->src_reg_b.reg) != IREG_SIZE_L)
                    return 0;
                ir_r = IREG_GET_REG(u->src_reg_b.reg);
                iv   = u->src_reg_b.version;
                sc   = u->cc & 3u;
            }
            dp = u->imm_data;
            break;
        case UOP_ADD_IMM & UOP_MASK:
            if (ir_reg_is_invalid(u->src_reg_a) || (IREG_GET_SIZE(u->src_reg_a.reg) != IREG_SIZE_L))
                return 0;
            br = IREG_GET_REG(u->src_reg_a.reg);
            bv = u->src_reg_a.version;
            dp = u->imm_data;
            break;
        case UOP_ADD & UOP_MASK:
            if (ir_reg_is_invalid(u->src_reg_a) || ir_reg_is_invalid(u->src_reg_b) ||
                (IREG_GET_SIZE(u->src_reg_a.reg) != IREG_SIZE_L) || (IREG_GET_SIZE(u->src_reg_b.reg) != IREG_SIZE_L))
                return 0;
            br   = IREG_GET_REG(u->src_reg_a.reg);
            bv   = u->src_reg_a.version;
            ir_r = IREG_GET_REG(u->src_reg_b.reg);
            iv   = u->src_reg_b.version;
            break;
        case UOP_ADD_LSHIFT & UOP_MASK:
            if (ir_reg_is_invalid(u->src_reg_a) || ir_reg_is_invalid(u->src_reg_b) ||
                (IREG_GET_SIZE(u->src_reg_a.reg) != IREG_SIZE_L) || (IREG_GET_SIZE(u->src_reg_b.reg) != IREG_SIZE_L))
                return 0;
            br   = IREG_GET_REG(u->src_reg_a.reg);
            bv   = u->src_reg_a.version;
            ir_r = IREG_GET_REG(u->src_reg_b.reg);
            iv   = u->src_reg_b.version;
            sc   = (uint8_t) (u->imm_data & 3u);
            break;
        default:
            return 0;
    }

    if ((br == IREG_eaaddr) || (ir_r == IREG_eaaddr))
        return 0;
    if ((br < 0) && (ir_r < 0))
        return 0;
    /*Canonicalize commutative (base + index) with scale == 0.*/
    if ((sc == 0) && (br >= 0) && (ir_r >= 0) && (ir_r < br)) {
        int tr = br, tv = bv;
        br   = ir_r;
        bv   = iv;
        ir_r = tr;
        iv   = tv;
    }
    *base_reg = br;
    *base_ver = bv;
    *idx_reg  = ir_r;
    *idx_ver  = iv;
    *scale    = sc;
    *disp     = dp;
    return 1;
}

static void
codegen_ea_cse_pass(ir_data_t *ir)
{
    int      ea_valid = 0;
    int      ea_ver   = 0;
    int      ea_br = -1, ea_bv = 0, ea_ir = -1, ea_iv = 0;
    uint8_t  ea_scale = 0;
    uint32_t ea_disp  = 0;

    for (int c = 0; c < ir->wr_pos; c++) {
        uop_t         *uop = &ir->uops[c];
        const uint32_t op  = uop->type & UOP_MASK;

        if (op == UOP_INVALID)
            continue;
        if (flags_jump_dest[c] || (uop->type & (UOP_TYPE_JUMP_DEST | UOP_TYPE_BARRIER | UOP_TYPE_JUMP))) {
            ea_valid = 0;
            if ((uop->type & UOP_TYPE_COLD) && (uop->jump_dest_uop > c))
                c = uop->jump_dest_uop - 1;
            continue;
        }

        if (ir_reg_is_invalid(uop->dest_reg_a) || (IREG_GET_REG(uop->dest_reg_a.reg) != IREG_eaaddr))
            continue;

        if (IREG_GET_SIZE(uop->dest_reg_a.reg) != IREG_SIZE_L) {
            ea_valid = 0;
            continue;
        }

        int      br, bv, ir_r, iv;
        uint8_t  sc;
        uint32_t dp;
        const int new_ver = uop->dest_reg_a.version;
        if (!extract_ea_expr(uop, &br, &bv, &ir_r, &iv, &sc, &dp)) {
            ea_valid = 0;
            continue;
        }

        if (ea_valid && (br == ea_br) && (bv == ea_bv) && (ir_r == ea_ir) && (iv == ea_iv) && (sc == ea_scale)) {
            const uint32_t delta    = dp - ea_disp;
            int            can_fold = (delta == 0) || (delta < 256u);
            int            n_uses   = 0;
            int            overwritten_safely = 0;
            int            saw_barrier_or_end = 0;

            for (int k = c + 1; can_fold && (k < ir->wr_pos); k++) {
                const uop_t   *uk   = &ir->uops[k];
                const uint32_t ukop = uk->type & UOP_MASK;
                if (ukop == UOP_INVALID)
                    continue;
                if (flags_jump_dest[k] || (uk->type & (UOP_TYPE_JUMP_DEST | UOP_TYPE_BARRIER | UOP_TYPE_JUMP | UOP_TYPE_COLD)))
                    saw_barrier_or_end = 1;
                if (!saw_barrier_or_end && (uk->type & UOP_TYPE_ORDER_BARRIER) && !codegen_uop_is_lazy(uk))
                    saw_barrier_or_end = 1;

                const ir_reg_t *srcs[3] = { &uk->src_reg_a, &uk->src_reg_b, &uk->src_reg_c };
                for (int si = 0; si < 3; si++) {
                    if (!ir_reg_is_invalid(*srcs[si]) && (IREG_GET_REG(srcs[si]->reg) == IREG_eaaddr) && (srcs[si]->version == new_ver)) {
                        if (saw_barrier_or_end || (IREG_GET_SIZE(srcs[si]->reg) != IREG_SIZE_L)) {
                            can_fold = 0;
                            break;
                        }
                        if (delta != 0) {
                            const int ok_mem = (si == 1) && ir_reg_is_invalid(uk->src_reg_a) && !uk->is_a16 && !uk->late_limits && !uk->imm_data &&
                                               ((ukop == (UOP_MEM_LOAD_REG & UOP_MASK)) || (ukop == (UOP_MEM_STORE_REG & UOP_MASK)));
                            if (!ok_mem) {
                                can_fold = 0;
                                break;
                            }
                        }
                        n_uses++;
                    }
                }
                if (!saw_barrier_or_end && !ir_reg_is_invalid(uk->dest_reg_a) && (IREG_GET_REG(uk->dest_reg_a.reg) == IREG_eaaddr))
                    overwritten_safely = 1;
            }

            if (can_fold && (n_uses > 0) && ((delta == 0) || overwritten_safely) &&
                ((reg_version[IREG_eaaddr][ea_ver].refcount + n_uses) <= 250)) {
                for (int k = c + 1; k < ir->wr_pos; k++) {
                    uop_t         *uk   = &ir->uops[k];
                    const uint32_t ukop = uk->type & UOP_MASK;
                    if (ukop == UOP_INVALID)
                        continue;
                    ir_reg_t *srcs[3] = { &uk->src_reg_a, &uk->src_reg_b, &uk->src_reg_c };
                    for (int si = 0; si < 3; si++) {
                        if (!ir_reg_is_invalid(*srcs[si]) && (IREG_GET_REG(srcs[si]->reg) == IREG_eaaddr) && (srcs[si]->version == new_ver)) {
                            srcs[si]->version = ea_ver;
                            if (delta != 0)
                                uk->imm_data += delta;
                            reg_version[IREG_eaaddr][ea_ver].refcount++;
                            if (reg_version[IREG_eaaddr][new_ver].refcount > 0)
                                reg_version[IREG_eaaddr][new_ver].refcount--;
                        }
                    }
                }
                if (delta == 0)
                    reg_version[IREG_eaaddr][ea_ver].flags |= (reg_version[IREG_eaaddr][new_ver].flags & REG_FLAGS_REQUIRED);
                flags_dead_unread(uop->src_reg_a);
                flags_dead_unread(uop->src_reg_b);
                uop->type = UOP_INVALID;
                /*Keep ea_valid = 1 with the existing ea_ver.*/
                continue;
            }
        }

        ea_valid = 1;
        ea_ver   = new_ver;
        ea_br    = br;
        ea_bv    = bv;
        ea_ir    = ir_r;
        ea_iv    = iv;
        ea_scale = sc;
        ea_disp  = dp;
    }
}

/*Static low-bit alignment dataflow pass (M8.2): tracks contiguous trailing
  zero bits (mask in {0, 1, 3, 7}) for each 32-bit IR register across the
  unrolled block and stamps uop->known_align on flat-segment memory accesses
  without LATE_LIMIT_TOP so the backend can elide redundant alignment tests.*/
static inline uint8_t
low_zero_mask_u32(uint32_t val)
{
    if ((val & 7u) == 0)
        return 7u;
    if ((val & 3u) == 0)
        return 3u;
    if ((val & 1u) == 0)
        return 1u;
    return 0u;
}

static void
codegen_known_align_pass(ir_data_t *ir)
{
    uint8_t known_zero[IREG_COUNT];
    memset(known_zero, 0, sizeof(known_zero));

    for (int c = 0; c < ir->wr_pos; c++) {
        uop_t         *uop = &ir->uops[c];
        const uint32_t op  = uop->type & UOP_MASK;

        uop->known_align = 0;
        if (op == UOP_INVALID)
            continue;

        if (flags_jump_dest[c] || (uop->type & UOP_TYPE_JUMP_DEST))
            memset(known_zero, 0, sizeof(known_zero));

        /*Stamp flat-segment memory accesses (never elide if LATE_LIMIT_TOP).*/
        if (!(uop->late_limits & LATE_LIMIT_TOP) && !uop->is_a16 && ir_reg_is_invalid(uop->src_reg_a)) {
            switch (op) {
                case UOP_MEM_LOAD_ABS & UOP_MASK:
                case UOP_MEM_STORE_ABS & UOP_MASK:
                    uop->known_align = low_zero_mask_u32(uop->imm_data);
                    break;
                case UOP_MEM_LOAD_REG & UOP_MASK:
                case UOP_MEM_LOAD_REG_EA & UOP_MASK:
                case UOP_MEM_LOAD_SINGLE & UOP_MASK:
                case UOP_MEM_LOAD_DOUBLE & UOP_MASK:
                case UOP_MEM_STORE_REG & UOP_MASK:
                case UOP_MEM_STORE_SINGLE & UOP_MASK:
                case UOP_MEM_STORE_DOUBLE & UOP_MASK:
                    if (!ir_reg_is_invalid(uop->src_reg_b) && (IREG_GET_SIZE(uop->src_reg_b.reg) == IREG_SIZE_L)) {
                        const int r = IREG_GET_REG(uop->src_reg_b.reg);
                        if ((unsigned) r < IREG_COUNT)
                            uop->known_align = known_zero[r] & low_zero_mask_u32(uop->imm_data);
                    }
                    break;
                case UOP_MEM_STORE_IMM_8 & UOP_MASK:
                case UOP_MEM_STORE_IMM_16 & UOP_MASK:
                case UOP_MEM_STORE_IMM_32 & UOP_MASK:
                    if (!ir_reg_is_invalid(uop->src_reg_b) && (IREG_GET_SIZE(uop->src_reg_b.reg) == IREG_SIZE_L)) {
                        const int r = IREG_GET_REG(uop->src_reg_b.reg);
                        if ((unsigned) r < IREG_COUNT)
                            uop->known_align = known_zero[r];
                    }
                    break;
                default:
                    break;
            }
        }

        if (uop->type & UOP_TYPE_BARRIER) {
            memset(known_zero, 0, sizeof(known_zero));
            continue;
        }
        if ((uop->type & UOP_TYPE_COLD) && (uop->jump_dest_uop > c)) {
            /*Skip over cold regions without letting cold writes pollute hot alignment.*/
            c = uop->jump_dest_uop - 1;
            continue;
        }

        if (ir_reg_is_invalid(uop->dest_reg_a))
            continue;
        const int dst = IREG_GET_REG(uop->dest_reg_a.reg);
        if ((unsigned) dst >= IREG_COUNT)
            continue;
        if (IREG_GET_SIZE(uop->dest_reg_a.reg) != IREG_SIZE_L) {
            known_zero[dst] = 0;
            continue;
        }

        const int     sa = ir_reg_is_invalid(uop->src_reg_a) ? -1 : IREG_GET_REG(uop->src_reg_a.reg);
        const int     sb = ir_reg_is_invalid(uop->src_reg_b) ? -1 : IREG_GET_REG(uop->src_reg_b.reg);
        const uint8_t za = ((sa >= 0) && ((unsigned) sa < IREG_COUNT) && (IREG_GET_SIZE(uop->src_reg_a.reg) == IREG_SIZE_L)) ? known_zero[sa] : 0;
        const uint8_t zb = ((sb >= 0) && ((unsigned) sb < IREG_COUNT) && (IREG_GET_SIZE(uop->src_reg_b.reg) == IREG_SIZE_L)) ? known_zero[sb] : 0;
        uint8_t       zd = 0;

        switch (op) {
            case UOP_MOV_IMM & UOP_MASK:
                zd = low_zero_mask_u32(uop->imm_data);
                break;
            case UOP_MOV & UOP_MASK:
                zd = za;
                break;
            case UOP_AND_IMM & UOP_MASK: {
                uint8_t cleared = 0;
                if ((uop->imm_data & 7u) == 0)
                    cleared = 7u;
                else if ((uop->imm_data & 3u) == 0)
                    cleared = 3u;
                else if ((uop->imm_data & 1u) == 0)
                    cleared = 1u;
                zd = za | cleared;
                break;
            }
            case UOP_AND & UOP_MASK:
                zd = za | zb;
                break;
            case UOP_OR_IMM & UOP_MASK:
            case UOP_XOR_IMM & UOP_MASK:
            case UOP_ADD_IMM & UOP_MASK:
            case UOP_SUB_IMM & UOP_MASK:
                zd = za & low_zero_mask_u32(uop->imm_data);
                break;
            case UOP_OR & UOP_MASK:
            case UOP_XOR & UOP_MASK:
            case UOP_ADD & UOP_MASK:
            case UOP_SUB & UOP_MASK:
                zd = za & zb;
                break;
            case UOP_SHL_IMM & UOP_MASK: {
                const uint32_t sh = uop->imm_data & 31u;
                if (sh >= 3u)
                    zd = 7u;
                else if (sh > 0u)
                    zd = (uint8_t) (((za << sh) | ((1u << sh) - 1u)) & 7u);
                else
                    zd = za;
                break;
            }
            case UOP_ADD_LSHIFT & UOP_MASK: {
                const uint32_t sh = uop->imm_data & 3u;
                const uint8_t  zs = (uint8_t) (((zb << sh) | ((1u << sh) - 1u)) & 7u);
                zd                = za & zs;
                break;
            }
            case UOP_LEA & UOP_MASK: {
                uint8_t z = low_zero_mask_u32(uop->imm_data);
                if (sa >= 0)
                    z &= za;
                if (sb >= 0) {
                    const uint32_t sh = uop->cc & 3u;
                    const uint8_t  zs = (uint8_t) (((zb << sh) | ((1u << sh) - 1u)) & 7u);
                    z &= zs;
                }
                zd = z;
                break;
            }
            default:
                zd = 0;
                break;
        }
        known_zero[dst] = zd;
    }
}

#if defined(__amd64__) || defined(_M_X64)
/*Intra-block page-base CSE & single-lookup RMW pass (M8.3): groups consecutive
  flat-segment memory accesses sharing the same (base_reg, base_ver, late_low)
  across RSI-preserving ALU/FP/MMX uops so the producer probes lookup2 once and
  consumers reuse RSI directly via [RSI + base_reg + disp].*/
static int
uop_preserves_rsi(uint32_t op)
{
    switch (op) {
        case UOP_INVALID:
        case UOP_MOV & UOP_MASK:
        case UOP_MOV_IMM & UOP_MASK:
        case UOP_MOVZX & UOP_MASK:
        case UOP_MOVSX & UOP_MASK:
        case UOP_LEA & UOP_MASK:
        case UOP_ADD & UOP_MASK:
        case UOP_ADD_IMM & UOP_MASK:
        case UOP_ADD_LSHIFT & UOP_MASK:
        case UOP_SUB & UOP_MASK:
        case UOP_SUB_IMM & UOP_MASK:
        case UOP_AND & UOP_MASK:
        case UOP_AND_IMM & UOP_MASK:
        case UOP_ANDN & UOP_MASK:
        case UOP_OR & UOP_MASK:
        case UOP_OR_IMM & UOP_MASK:
        case UOP_XOR & UOP_MASK:
        case UOP_XOR_IMM & UOP_MASK:
        case UOP_SHL_IMM & UOP_MASK:
        case UOP_SHR_IMM & UOP_MASK:
        case UOP_SAR_IMM & UOP_MASK:
        case UOP_ROL_IMM & UOP_MASK:
        case UOP_ROR_IMM & UOP_MASK:
        case UOP_FADD & UOP_MASK:
        case UOP_FSUB & UOP_MASK:
        case UOP_FMUL & UOP_MASK:
        case UOP_FDIV & UOP_MASK:
        case UOP_PADDB & UOP_MASK:
        case UOP_PADDW & UOP_MASK:
        case UOP_PADDD & UOP_MASK:
        case UOP_PADDSB & UOP_MASK:
        case UOP_PADDSW & UOP_MASK:
        case UOP_PADDUSB & UOP_MASK:
        case UOP_PADDUSW & UOP_MASK:
        case UOP_PSUBB & UOP_MASK:
        case UOP_PSUBW & UOP_MASK:
        case UOP_PSUBD & UOP_MASK:
        case UOP_PSUBSB & UOP_MASK:
        case UOP_PSUBSW & UOP_MASK:
        case UOP_PSUBUSB & UOP_MASK:
        case UOP_PSUBUSW & UOP_MASK:
        case UOP_PFADD & UOP_MASK:
        case UOP_PFSUB & UOP_MASK:
        case UOP_PFMUL & UOP_MASK:
        case UOP_PFMAX & UOP_MASK:
        case UOP_PFMIN & UOP_MASK:
        case UOP_CMP_SET & UOP_MASK:
        case UOP_TEST_SET & UOP_MASK:
        case UOP_CMP_IMM_SET & UOP_MASK:
        case UOP_TEST_REG_SET & UOP_MASK:
        case UOP_TEST_IMM_SET & UOP_MASK:
        case UOP_CMN_SET & UOP_MASK:
            return 1;
        default:
            return 0;
    }
}

static int
mem_cse_uop_info(const uop_t *u, int *is_write, int *sz)
{
    const uint32_t op = u->type & UOP_MASK;
    int            w  = 0;
    int            s  = 0;

    if (!ir_reg_is_invalid(u->src_reg_a) || u->is_a16 || (u->late_limits & LATE_LIMIT_TOP))
        return 0;
    if (ir_reg_is_invalid(u->src_reg_b) || (IREG_GET_SIZE(u->src_reg_b.reg) != IREG_SIZE_L))
        return 0;

    switch (op) {
        case UOP_MEM_LOAD_REG & UOP_MASK: {
            const int dst_sz = IREG_GET_SIZE(u->dest_reg_a.reg);
            s = (dst_sz == IREG_SIZE_B || dst_sz == IREG_SIZE_BH) ? 1 : (dst_sz == IREG_SIZE_W) ? 2 : (dst_sz == IREG_SIZE_L) ? 4 : (dst_sz == IREG_SIZE_Q) ? 8 : 0;
            w = 0;
            break;
        }
        case UOP_MEM_LOAD_SINGLE & UOP_MASK:
            s = 4;
            w = 0;
            break;
        case UOP_MEM_LOAD_DOUBLE & UOP_MASK:
            s = 8;
            w = 0;
            break;
        case UOP_MEM_STORE_REG & UOP_MASK: {
            const int src_sz = IREG_GET_SIZE(u->src_reg_c.reg);
            s = (src_sz == IREG_SIZE_B || src_sz == IREG_SIZE_BH) ? 1 : (src_sz == IREG_SIZE_W) ? 2 : (src_sz == IREG_SIZE_L) ? 4 : (src_sz == IREG_SIZE_Q) ? 8 : 0;
            w = 1;
            break;
        }
        case UOP_MEM_STORE_SINGLE & UOP_MASK:
            s = 4;
            w = 1;
            break;
        case UOP_MEM_STORE_DOUBLE & UOP_MASK:
            s = 8;
            w = 1;
            break;
        default:
            return 0;
    }
    if (!s || (u->imm_data >= 256u) || ((u->imm_data + (uint32_t) s) > 255u) || ((u->imm_data & (uint32_t) (s - 1)) != 0))
        return 0;
    *is_write = w;
    *sz       = s;
    return 1;
}

static int
uop_is_any_mem(uint32_t op)
{
    switch (op) {
        case UOP_MEM_LOAD_ABS & UOP_MASK:
        case UOP_MEM_LOAD_REG & UOP_MASK:
        case UOP_MEM_LOAD_REG_EA & UOP_MASK:
        case UOP_MEM_LOAD_SINGLE & UOP_MASK:
        case UOP_MEM_LOAD_DOUBLE & UOP_MASK:
        case UOP_MEM_STORE_ABS & UOP_MASK:
        case UOP_MEM_STORE_REG & UOP_MASK:
        case UOP_MEM_STORE_IMM_8 & UOP_MASK:
        case UOP_MEM_STORE_IMM_16 & UOP_MASK:
        case UOP_MEM_STORE_IMM_32 & UOP_MASK:
        case UOP_MEM_STORE_SINGLE & UOP_MASK:
        case UOP_MEM_STORE_DOUBLE & UOP_MASK:
            return 1;
        default:
            return 0;
    }
}

static void
codegen_mem_cse_pass(ir_data_t *ir)
{
    for (int c = 0; c < ir->wr_pos; c++) {
        ir->uops[c].mem_cse_flags = 0;
        ir->uops[c].mem_cse_span  = 0;
    }

    for (int c = 0; c < ir->wr_pos; c++) {
        uop_t *u0 = &ir->uops[c];
        int    w0, sz0;

        if ((u0->type & UOP_MASK) == UOP_INVALID)
            continue;
        if ((u0->type & UOP_TYPE_COLD) && (u0->jump_dest_uop > c)) {
            c = u0->jump_dest_uop - 1;
            continue;
        }
        if (!mem_cse_uop_info(u0, &w0, &sz0))
            continue;

        int run_idx[32];
        int run_sz[32];
        int nr        = 0;
        int has_load  = !w0;
        int has_write = w0;
        int max_end   = (int) u0->imm_data + sz0;

        run_idx[nr]  = c;
        run_sz[nr++] = sz0;

        for (int d = c + 1; (d < ir->wr_pos) && (nr < 32); d++) {
            const uop_t   *ud   = &ir->uops[d];
            const uint32_t udop = ud->type & UOP_MASK;

            if (udop == UOP_INVALID)
                continue;
            if (flags_jump_dest[d] || (ud->type & (UOP_TYPE_JUMP_DEST | UOP_TYPE_BARRIER | UOP_TYPE_JUMP | UOP_TYPE_COLD)))
                break;

            if (uop_is_any_mem(udop)) {
                int wd, szd;
                if (!mem_cse_uop_info(ud, &wd, &szd))
                    break;
                if ((ud->src_reg_b.reg != u0->src_reg_b.reg) || (ud->src_reg_b.version != u0->src_reg_b.version) ||
                    ((ud->late_limits & LATE_LIMIT_LOW) != (u0->late_limits & LATE_LIMIT_LOW)))
                    break;
                run_idx[nr]  = d;
                run_sz[nr++] = szd;
                has_load  |= !wd;
                has_write |= wd;
                if (((int) ud->imm_data + szd) > max_end)
                    max_end = (int) ud->imm_data + szd;
            } else if (!uop_preserves_rsi(udop)) {
                break;
            }
        }

        if (nr < 2)
            continue;

        /*If multiple loads precede the first store (e.g. [ea+0] load, [ea+2]
          load, [ea+0] store), split off the pure-read prefix so its producer
          probes readlookup2 directly and reloads RSI for the remaining loads
          even on a TLB miss.*/
        if (has_load && has_write && !w0) {
            int first_write = -1;
            for (int i = 1; i < nr; i++) {
                int wi, szi;
                mem_cse_uop_info(&ir->uops[run_idx[i]], &wi, &szi);
                if (wi) {
                    first_write = i;
                    break;
                }
            }
            if (first_write >= 2) {
                nr        = first_write;
                has_write = 0;
                max_end   = 0;
                for (int i = 0; i < nr; i++) {
                    const int end_i = (int) ir->uops[run_idx[i]].imm_data + run_sz[i];
                    if (end_i > max_end)
                        max_end = end_i;
                }
            }
        }
        if (has_load && has_write && mem_asymmetric_rw)
            continue;

        u0->mem_cse_flags = MEM_CSE_PRODUCER | MEM_CSE_KEEP_RSI | (has_write ? MEM_CSE_WRITE_LOOKUP : 0);
        if ((u0->imm_data != 0) || (max_end > sz0)) {
            u0->mem_cse_flags |= MEM_CSE_SPAN_CHECK;
            u0->mem_cse_span = (uint8_t) max_end;
        }
        const int rmw_direct_tracked = has_load && has_write && !(u0->mem_cse_flags & MEM_CSE_SPAN_CHECK);
        for (int i = 1; i < nr; i++) {
            uop_t    *ui  = &ir->uops[run_idx[i]];
            const int szi = run_sz[i];
            ui->mem_cse_flags = MEM_CSE_CONSUMER | ((i + 1 < nr) ? MEM_CSE_KEEP_RSI : 0);
            if (rmw_direct_tracked && (szi == sz0) && (ui->imm_data == 0))
                ui->mem_cse_flags |= MEM_CSE_WRITE_LOOKUP;
            if ((szi == 1) || ((ui->known_align & (szi - 1)) == (szi - 1)) || (szi <= sz0))
                ui->mem_cse_flags |= MEM_CSE_SKIP_ALIGN;
        }
        c = run_idx[nr - 1];
    }
}
#endif

#if defined(CODEGEN_BACKEND_HAS_COLD_REGION) && !defined(RELEASE_BUILD)
/*Per uop, while a block is compiled: COLD_IN for the uops of a cold region,
  COLD_DEST for a region's destination*/
enum {
    COLD_IN   = 1,
    COLD_DEST = 2
};
static uint8_t cold_mark[UOP_NR_MAX + 1];

/*A cold region (UOP_TYPE_COLD) as the allocator needs it: its branches stay
  inside it, no other branch reaches its destination, it holds no other
  region and ends in an unconditional jump out of the block; no uop past it
  reads a register version written inside it, which the path that skips it
  never made*/
static void
codegen_cold_check(ir_data_t *ir, const uop_t *uop, int c, int region_start, int region_dest)
{
    const ir_reg_t *src[3] = { &uop->src_reg_a, &uop->src_reg_b, &uop->src_reg_c };

    if ((uop->type & UOP_TYPE_COLD) && (region_dest != -1))
        fatal("cold region at %i: uop %i opens another\n", region_start, c);
    if ((uop->type & UOP_TYPE_COLD) && ((uop->jump_dest_uop <= (c + 1)) || (uop->jump_dest_uop > ir->wr_pos)))
        fatal("cold region at %i: destination %i\n", c, uop->jump_dest_uop);
    if ((uop->type & UOP_TYPE_COLD) && (uop->jump_dest_uop < ir->wr_pos) && (ir->uops[uop->jump_dest_uop].type & UOP_TYPE_JUMP_DEST))
        fatal("cold region at %i: destination %i has another branch\n", c, uop->jump_dest_uop);
    if ((uop->type & UOP_TYPE_JUMP) && !(uop->type & UOP_TYPE_COLD) && (uop->jump_dest_uop >= 0)) {
        if ((uop->jump_dest_uop <= ir->wr_pos) && (cold_mark[uop->jump_dest_uop] & COLD_DEST))
            fatal("cold region: uop %i branches to destination %i\n", c, uop->jump_dest_uop);
        if ((region_dest != -1) && ((uop->jump_dest_uop <= c) || (uop->jump_dest_uop >= region_dest)))
            fatal("cold region at %i: uop %i branches out of it to %i\n", region_start, c, uop->jump_dest_uop);
    }
    if (region_dest != -1)
        return;
    for (int i = 0; i < 3; i++) {
        if (!ir_reg_is_invalid(*src[i]) && src[i]->version && (cold_mark[reg_version[IREG_GET_REG(src[i]->reg)][src[i]->version].parent_uop] & COLD_IN))
            fatal("cold region: uop %i reads %02x.%i, written inside one\n", c, src[i]->reg, src[i]->version);
    }
}
#endif

#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
/*Whether the cold region the branch at c opens goes on at its destination:
  one that leaves the block ends in an unconditional jump*/
static int
codegen_cold_rejoins(const ir_data_t *ir, int c)
{
    for (int d = ir->uops[c].jump_dest_uop - 1; d > c; d--) {
        if ((ir->uops[d].type & UOP_MASK) != UOP_INVALID)
            return (ir->uops[d].type & UOP_MASK) != (UOP_JMP & UOP_MASK);
    }
    return 0;
}

/*Before the branch over a region that goes on: the registers it writes
  leave the allocator (codegen_reg_cold_drop)*/
static void
codegen_cold_drop_written(ir_data_t *ir, codeblock_t *block, int c)
{
    for (int d = c + 1; d < ir->uops[c].jump_dest_uop; d++) {
        if (((ir->uops[d].type & UOP_MASK) != UOP_INVALID) && !ir_reg_is_invalid(ir->uops[d].dest_reg_a))
            codegen_reg_cold_drop(block, IREG_GET_REG(ir->uops[d].dest_reg_a.reg));
    }
}
#endif

#if defined(CODEGEN_BACKEND_HAS_BLOCK_LINK) && !defined(CODEGEN_BACKEND_HAS_DIRECT_LINK)
/*Whether cpu_state.pc is a constant after this uop: only as the last thing
  that may write it was a constant, on the one path that comes here*/
static void
link_pc_track(const uop_t *uop)
{
    if (uop->type & UOP_TYPE_BARRIER)
        codegen_link_pc_known = 0;
    if ((uop->type & UOP_TYPE_PARAMS_REGS) && !ir_reg_is_invalid(uop->dest_reg_a) && (IREG_GET_REG(uop->dest_reg_a.reg) == IREG_pc)) {
        codegen_link_pc_known = ((uop->type & UOP_MASK) == (UOP_MOV_IMM & UOP_MASK)) && (uop->dest_reg_a.reg == IREG_pc);
        codegen_link_pc       = uop->imm_data;
    }
    if ((uop->type & UOP_TYPE_PARAMS_IMM) && !(uop->type & UOP_TYPE_PARAMS_REGS) && (uop->p == &cpu_state.pc))
        codegen_link_pc_known = 0;
}
#endif

#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
static inline int
is_loop_excluded_ireg(int r)
{
    switch (r) {
        case IREG_pc:
        case IREG_oldpc:
        case IREG_cycles:
        case IREG_eaaddr:
        case IREG_op32:
        case IREG_ea_seg:
        case IREG_ssegsx:
        case IREG_rm_mod_reg:
        case IREG_x87_op:
        case IREG_flags_op:
        case IREG_flags_res:
        case IREG_flags_op1:
        case IREG_flags_op2:
        case IREG_flagsx:
        case IREG_fpu_op:
        case IREG_fpu_CS:
        case IREG_fpu_cs:
        case IREG_fpu_pc:
        case IREG_sf_exc:
            return 1;
        default:
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
            if (codegen_reg_persistent_host_reg(r) >= 0)
                return 1;
#    endif
            return !ireg_is_permanent(r);
    }
}

static inline int
is_loop_fp_ireg(int r)
{
    return ((r >= IREG_ST0) && (r <= IREG_ST7)) ||
           ((r >= IREG_ST0_i64) && (r <= IREG_ST7_i64)) ||
           ((r >= IREG_MM0x) && (r <= IREG_MM7x)) ||
           ((r >= IREG_SF_MM0x) && (r <= IREG_SF_MM7x)) ||
           (r == IREG_x87_operandx);
}

static inline void
loop_mask_set(uint64_t mask[2], int r)
{
    mask[r >> 6] |= 1ull << (r & 0x3f);
}

static inline int
loop_mask_has(const uint64_t mask[2], int r)
{
    return (mask[r >> 6] & (1ull << (r & 0x3f))) != 0;
}

/* Pre-check before unroll duplication whether Iteration 1 is eligible for a
   true in-block backward loop (peel-1 + native backedge) instead of 10x static
   unrolling. */
static int
codegen_true_loop_precheck(const ir_data_t *ir, const codeblock_t *block,
                           int unroll_start, int unroll_end, const uint8_t *unroll_skip,
                           const codegen_flags_read_t *rd_sites, int nr_rd)
{
    uint64_t hot_mask[2]  = { 0, 0 };
    uint64_t excl_wr[2]   = { 0, 0 };
    int      n_gprs          = 0;
    int      max_unpin_op    = 0;
    int      n_xmms          = 0;

    if (!codegen_block_link || !codegen_block_direct_ok || codegen_fpu_rc_modified || is_k5)
        return 0;
    if (block->flags & (CODEBLOCK_BYTE_MASK | CODEBLOCK_NO_IMMEDIATES | CODEBLOCK_CHECKED))
        return 0;
    if (unroll_end <= unroll_start)
        return 0;

    /* Reject if a flag read in the loop was compiled from a flags_op before
       the loop (duplicate_flags_read would turn it into a C call in Iter 1). */
    for (int i = 0; i < nr_rd; i++) {
        if ((rd_sites[i].uop >= unroll_start) && (rd_sites[i].uop < unroll_end) &&
            (rd_sites[i].producer >= 0) && (rd_sites[i].producer < unroll_start))
            return 0;
    }

    for (int c = unroll_start; c < unroll_end; c++) {
        const uop_t   *u  = &ir->uops[c];
        const uint32_t op = u->type & UOP_MASK;

        if (unroll_skip[c] || (op == UOP_INVALID))
            continue;
        if (u->type & UOP_TYPE_COLD) {
            if ((u->jump_dest_uop <= c) || (u->jump_dest_uop > unroll_end) || codegen_cold_rejoins(ir, c))
                return 0;
            c = u->jump_dest_uop - 1;
            continue;
        }
        /* Single-branch Jcc exit region (will be promoted to UOP_TYPE_COLD by Transform A3). */
        if ((u->type & UOP_TYPE_JUMP) && is_jcc_dest_uop(op)) {
            int dest = u->jump_dest_uop;
            int ok   = (dest > c + 1) && (dest <= unroll_end);
            int last = -1;

            for (int d = c + 1; ok && (d < dest); d++) {
                const uop_t   *ud   = &ir->uops[d];
                const uint32_t udop = ud->type & UOP_MASK;
                if (unroll_skip[d] || (udop == UOP_INVALID))
                    continue;
                if ((udop == (UOP_MOV_IMM & UOP_MASK)) && ir_reg_is(ud->dest_reg_a, IREG_pc))
                    last = d;
                else if ((udop == (UOP_JMP & UOP_MASK)) && (ud->p == codegen_exit_rout))
                    last = d;
                else
                    ok = 0;
            }
            if (!ok || (last < 0) || ((ir->uops[last].type & UOP_MASK) != (UOP_JMP & UOP_MASK)))
                return 0;
            /* Check sources of the branch itself. */
            const ir_reg_t bsrcs[2] = { u->src_reg_a, u->src_reg_b };
            for (int si = 0; si < 2; si++) {
                if (!ir_reg_is_invalid(bsrcs[si])) {
                    int r = IREG_GET_REG(bsrcs[si].reg);
                    if (is_loop_excluded_ireg(r)) {
                        if (flag_reg_bit(r) && !loop_mask_has(excl_wr, r))
                            return 0;
                    } else if (!loop_mask_has(hot_mask, r)) {
                        loop_mask_set(hot_mask, r);
                        if (is_loop_fp_ireg(r))
                            n_xmms++;
                        else
                            n_gprs++;
                    }
                }
            }
            c = dest - 1;
            continue;
        }
        if (u->type & (UOP_TYPE_BARRIER | UOP_TYPE_JUMP))
            return 0;
        if ((u->type & UOP_TYPE_ORDER_BARRIER) && !codegen_uop_is_lazy(u))
            return 0;

        const ir_reg_t srcs[3] = { u->src_reg_a, u->src_reg_b, u->src_reg_c };
        int            unpin_op = 0;
        for (int si = 0; si < 3; si++) {
            if (ir_reg_is_invalid(srcs[si]))
                continue;
            int r = IREG_GET_REG(srcs[si].reg);
            if (is_loop_excluded_ireg(r)) {
                if ((flag_reg_bit(r) || (r == IREG_eaaddr)) && !loop_mask_has(excl_wr, r))
                    return 0;
                if (!is_loop_fp_ireg(r)
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                    && (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                )
                    unpin_op++;
            } else if (!loop_mask_has(hot_mask, r)) {
                loop_mask_set(hot_mask, r);
                if (is_loop_fp_ireg(r))
                    n_xmms++;
                else
                    n_gprs++;
            }
        }
        if (!ir_reg_is_invalid(u->dest_reg_a)) {
            int r = IREG_GET_REG(u->dest_reg_a.reg);
            if (is_loop_excluded_ireg(r)) {
                loop_mask_set(excl_wr, r);
                if (!is_loop_fp_ireg(r)
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                    && (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                )
                    unpin_op++;
            } else if (!loop_mask_has(hot_mask, r)) {
                loop_mask_set(hot_mask, r);
                if (is_loop_fp_ireg(r))
                    n_xmms++;
                else
                    n_gprs++;
            }
        }
        if (unpin_op > max_unpin_op)
            max_unpin_op = unpin_op;
    }

#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    return (n_gprs <= 3) && ((n_gprs + max_unpin_op) <= 6) && (n_xmms <= 12);
#    else
    return (n_gprs <= 6) && ((n_gprs + max_unpin_op) <= 10) && (n_xmms <= 12);
#    endif
}

/* Determine whether the true loop body [loop_start .. n) unconditionally
   overwrites all 6 guest flags before any flag read, memory op, barrier, or
   branch (same rule as compute_block_kills_all_flags). */
static int
true_loop_kills_all_flags(const ir_data_t *ir, int loop_start)
{
    uint8_t written     = 0;
    uint8_t written_any = 0;

    for (int c = loop_start; c < ir->wr_pos; c++) {
        const uop_t   *u  = &ir->uops[c];
        const uint32_t op = u->type & UOP_MASK;

        if (op == UOP_INVALID)
            continue;
        if (((c > loop_start) && flags_jump_dest[c]) ||
            (u->type & (UOP_TYPE_BARRIER | UOP_TYPE_ORDER_BARRIER | UOP_TYPE_JUMP | UOP_TYPE_COLD | UOP_TYPE_JUMP_DEST)))
            return 0;
        if (ir_reg_is(u->src_reg_a, IREG_flags) || ir_reg_is(u->src_reg_b, IREG_flags) || ir_reg_is(u->src_reg_c, IREG_flags) ||
            ir_reg_is(u->src_reg_a, IREG_flags_op) || ir_reg_is(u->src_reg_b, IREG_flags_op) || ir_reg_is(u->src_reg_c, IREG_flags_op))
            return 0;
        if (!(written_any & FLIVE_RES) &&
            (ir_reg_is(u->src_reg_a, IREG_flags_res) || ir_reg_is(u->src_reg_b, IREG_flags_res) || ir_reg_is(u->src_reg_c, IREG_flags_res)))
            return 0;
        if (!(written_any & FLIVE_OP1) &&
            (ir_reg_is(u->src_reg_a, IREG_flags_op1) || ir_reg_is(u->src_reg_b, IREG_flags_op1) || ir_reg_is(u->src_reg_c, IREG_flags_op1)))
            return 0;
        if (!(written_any & FLIVE_OP2) &&
            (ir_reg_is(u->src_reg_a, IREG_flags_op2) || ir_reg_is(u->src_reg_b, IREG_flags_op2) || ir_reg_is(u->src_reg_c, IREG_flags_op2)))
            return 0;
        if (!ir_reg_is_invalid(u->dest_reg_a)) {
            const int dr     = IREG_GET_REG(u->dest_reg_a.reg);
            const int native = reg_is_native_size(u->dest_reg_a);
            if (dr == IREG_flags_res) {
                written_any |= FLIVE_RES;
                if (native)
                    written |= FLIVE_RES;
            } else if (dr == IREG_flags_op1) {
                written_any |= FLIVE_OP1;
                if (native)
                    written |= FLIVE_OP1;
            } else if (dr == IREG_flags_op2) {
                written_any |= FLIVE_OP2;
                if (native)
                    written |= FLIVE_OP2;
            } else if (dr == IREG_flags_op) {
                if (!native || (op != (UOP_MOV_IMM & UOP_MASK)))
                    return 0;
                switch (u->imm_data) {
                    case FLAGS_ZN8:
                    case FLAGS_ZN16:
                    case FLAGS_ZN32:
                        return (written & FLIVE_RES) != 0;
                    case FLAGS_ADD8:
                    case FLAGS_ADD16:
                    case FLAGS_ADD32:
                    case FLAGS_SUB8:
                    case FLAGS_SUB16:
                    case FLAGS_SUB32:
                        return (written & (FLIVE_RES | FLIVE_OP1 | FLIVE_OP2)) == (FLIVE_RES | FLIVE_OP1 | FLIVE_OP2);
                    default:
                        return 0;
                }
            }
        }
    }
    return 0;
}

/* Final post-optimization verification on Iteration 1 [loop_start .. ir->wr_pos).
   Returns 1 if safe to emit as a true in-block backward loop, filling out
   hot_mask, written_mask, in_ver, pc_uop_out, and dest_pc_out. */
static int
codegen_true_loop_finalize(ir_data_t *ir, const codeblock_t *block, int loop_start,
                           uint64_t hot_mask[2], uint64_t written_mask[2],
                           uint8_t in_ver[IREG_COUNT], int *pc_uop_out, uint32_t *dest_pc_out)
{
    int      n          = ir->wr_pos;
    uint64_t excl_wr[2] = { 0, 0 };
    uint8_t  cur_v[IREG_COUNT];
    int      n_gprs       = 0;
    int      n_hb_gprs    = 0;
    int      unpin_hb     = 0;
    int      max_unpin_op = 0;
    int      n_xmms       = 0;
    int32_t  cyc_delta  = 0;
    int      pc_uop     = -1;
    uint32_t dest_pc    = 0;

    hot_mask[0] = hot_mask[1] = 0;
    written_mask[0] = written_mask[1] = 0;
    memset(in_ver, 0, IREG_COUNT);

    if (!codegen_block_link || !codegen_block_direct_ok || codegen_fpu_rc_modified || is_k5)
        return 0;
    if (block->flags & (CODEBLOCK_BYTE_MASK | CODEBLOCK_NO_IMMEDIATES | CODEBLOCK_CHECKED))
        return 0;
    if ((loop_start <= 0) || (loop_start >= n))
        return 0;

    /* Check pre-loop cold regions do not straddle loop_start, no jump lands at
       ir->wr_pos, and compute live SSA version entering loop_start. */
    {
        int pre_cold_dest = -1;

        for (int c = 0; c < loop_start; c++) {
            const uop_t   *u  = &ir->uops[c];
            const uint32_t op = u->type & UOP_MASK;

            if (c == pre_cold_dest)
                pre_cold_dest = -1;
            if (op == UOP_INVALID)
                continue;
            if ((u->type & UOP_TYPE_JUMP) && (u->jump_dest_uop >= loop_start))
                return 0;
            if (u->type & UOP_TYPE_COLD) {
                if (u->jump_dest_uop >= loop_start)
                    return 0;
                pre_cold_dest = u->jump_dest_uop;
                continue;
            }
            if (pre_cold_dest >= 0)
                continue;
            if (!ir_reg_is_invalid(u->dest_reg_a))
                in_ver[IREG_GET_REG(u->dest_reg_a.reg)] = u->dest_reg_a.version;
        }
        if (pre_cold_dest >= 0)
            return 0;
    }

    memcpy(cur_v, in_ver, IREG_COUNT);

    /* Walk Iteration 1 [loop_start .. n): verify structure, collect hot/written
       masks, verify single-version pinning invariant and negative cycle delta. */
    for (int c = loop_start; c < n; c++) {
        const uop_t   *u  = &ir->uops[c];
        const uint32_t op = u->type & UOP_MASK;

        if (op == UOP_INVALID)
            continue;

        if (u->type & UOP_TYPE_COLD) {
            if ((u->jump_dest_uop <= c) || (u->jump_dest_uop >= n) || codegen_cold_rejoins(ir, c))
                return 0;
            /* Check branch sources + cold sunk uop + cold region reads. */
            const ir_reg_t bsrcs[3]  = { u->src_reg_a, u->src_reg_b, u->src_reg_c };
            int            bunpin_op = 0;
            for (int si = 0; si < 3; si++) {
                if (ir_reg_is_invalid(bsrcs[si]))
                    continue;
                int r = IREG_GET_REG(bsrcs[si].reg);
                if (is_loop_excluded_ireg(r)) {
                    if ((flag_reg_bit(r) || (r == IREG_eaaddr)) && !loop_mask_has(excl_wr, r))
                        return 0;
                    if (!is_loop_fp_ireg(r) && ireg_is_high_byte_accessed(r))
                        unpin_hb = 1;
                    if (!is_loop_fp_ireg(r)
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                        && (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                    )
                        bunpin_op++;
                } else {
                    if (bsrcs[si].version != cur_v[r])
                        return 0;
                    if (!loop_mask_has(hot_mask, r)) {
                        loop_mask_set(hot_mask, r);
                        if (is_loop_fp_ireg(r))
                            n_xmms++;
                        else {
                            n_gprs++;
                            if (ireg_is_high_byte_accessed(r))
                                n_hb_gprs++;
                        }
                    }
                }
            }
            if (!ir_reg_is_invalid(u->dest_reg_a)) {
                int r = IREG_GET_REG(u->dest_reg_a.reg);
                if (is_loop_excluded_ireg(r)) {
                    loop_mask_set(excl_wr, r);
                    if (!is_loop_fp_ireg(r) && ireg_is_high_byte_accessed(r))
                        unpin_hb = 1;
                    if (!is_loop_fp_ireg(r)
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                        && (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                    )
                        bunpin_op++;
                } else {
                    if (!loop_mask_has(hot_mask, r)) {
                        loop_mask_set(hot_mask, r);
                        if (is_loop_fp_ireg(r))
                            n_xmms++;
                        else {
                            n_gprs++;
                            if (ireg_is_high_byte_accessed(r))
                                n_hb_gprs++;
                        }
                    }
                    loop_mask_set(written_mask, r);
                    cur_v[r] = u->dest_reg_a.version;
                }
            }
            if (bunpin_op > max_unpin_op)
                max_unpin_op = bunpin_op;
            /* Check any cold-sunk uop or cold body reads against pinned regs. */
            if (cold_sink_uop[c] >= 0) {
                const uop_t   *su        = &ir->uops[cold_sink_uop[c]];
                const ir_reg_t ssr[3]    = { su->src_reg_a, su->src_reg_b, su->dest_reg_a };
                int            sunpin_op = 0;
                for (int si = 0; si < 3; si++) {
                    if (!ir_reg_is_invalid(ssr[si])) {
                        int r = IREG_GET_REG(ssr[si].reg);
                        if (!is_loop_excluded_ireg(r)) {
                            if ((si < 2) && (ssr[si].version != cur_v[r]))
                                return 0;
                            if (!loop_mask_has(hot_mask, r))
                                return 0;
                        } else {
                            if (!is_loop_fp_ireg(r) && ireg_is_high_byte_accessed(r))
                                unpin_hb = 1;
                            if (!is_loop_fp_ireg(r)
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                                && (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                            )
                                sunpin_op++;
                        }
                    }
                }
                if (sunpin_op > max_unpin_op)
                    max_unpin_op = sunpin_op;
            }
            for (int d = c + 1; d < u->jump_dest_uop; d++) {
                const uop_t *ud = &ir->uops[d];
                if ((ud->type & UOP_MASK) == UOP_INVALID)
                    continue;
                if ((ud->type & UOP_TYPE_JUMP) && (ud->jump_dest_uop >= u->jump_dest_uop))
                    return 0;
                const ir_reg_t csrcs[3]  = { ud->src_reg_a, ud->src_reg_b, ud->src_reg_c };
                int            cunpin_op = 0;
                for (int si = 0; si < 3; si++) {
                    if (!ir_reg_is_invalid(csrcs[si])) {
                        int r = IREG_GET_REG(csrcs[si].reg);
                        if (!is_loop_excluded_ireg(r)) {
                            if (csrcs[si].version != cur_v[r])
                                return 0;
                            if (!loop_mask_has(hot_mask, r))
                                return 0;
                        } else {
                            if (!is_loop_fp_ireg(r) && ireg_is_high_byte_accessed(r))
                                unpin_hb = 1;
                            if (!is_loop_fp_ireg(r)
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                                && (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                            )
                                cunpin_op++;
                        }
                    }
                }
                if (!ir_reg_is_invalid(ud->dest_reg_a)) {
                    int r = IREG_GET_REG(ud->dest_reg_a.reg);
                    if (!is_loop_fp_ireg(r) && !loop_mask_has(hot_mask, r)) {
                        if (ireg_is_high_byte_accessed(r))
                            unpin_hb = 1;
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                        if (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                            cunpin_op++;
                    }
                }
                if (cunpin_op > max_unpin_op)
                    max_unpin_op = cunpin_op;
            }
            c = u->jump_dest_uop - 1;
            continue;
        }

        if (u->type & (UOP_TYPE_BARRIER | UOP_TYPE_JUMP))
            return 0;
        if ((u->type & UOP_TYPE_ORDER_BARRIER) && !codegen_uop_is_lazy(u))
            return 0;

        if ((op == (UOP_ADD_IMM & UOP_MASK)) && ir_reg_is(u->dest_reg_a, IREG_cycles) && ir_reg_is(u->src_reg_a, IREG_cycles))
            cyc_delta += (int32_t) u->imm_data;

        if ((op == (UOP_MOV_IMM & UOP_MASK)) && ir_reg_is(u->dest_reg_a, IREG_pc) && reg_is_native_size(u->dest_reg_a)) {
            pc_uop  = c;
            dest_pc = (uint32_t) u->imm_data;
        }

        const ir_reg_t srcs[3] = { u->src_reg_a, u->src_reg_b, u->src_reg_c };
        int            unpin_op = 0;
        for (int si = 0; si < 3; si++) {
            if (ir_reg_is_invalid(srcs[si]))
                continue;
            int r = IREG_GET_REG(srcs[si].reg);
            if (is_loop_excluded_ireg(r)) {
                if ((flag_reg_bit(r) || (r == IREG_eaaddr)) && !loop_mask_has(excl_wr, r))
                    return 0;
                if (!is_loop_fp_ireg(r) && ireg_is_high_byte_accessed(r))
                    unpin_hb = 1;
                if (!is_loop_fp_ireg(r)
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                    && (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                )
                    unpin_op++;
            } else {
                if (srcs[si].version != cur_v[r])
                    return 0;
                if (!loop_mask_has(hot_mask, r)) {
                    loop_mask_set(hot_mask, r);
                    if (is_loop_fp_ireg(r))
                        n_xmms++;
                    else {
                        n_gprs++;
                        if (ireg_is_high_byte_accessed(r))
                            n_hb_gprs++;
                    }
                }
            }
        }
        if (!ir_reg_is_invalid(u->dest_reg_a)) {
            int r = IREG_GET_REG(u->dest_reg_a.reg);
            if (is_loop_excluded_ireg(r)) {
                loop_mask_set(excl_wr, r);
                if (!is_loop_fp_ireg(r) && ireg_is_high_byte_accessed(r))
                    unpin_hb = 1;
                if (!is_loop_fp_ireg(r)
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                    && (codegen_reg_persistent_host_reg(r) < 0)
#    endif
                )
                    unpin_op++;
            } else {
                if (!loop_mask_has(hot_mask, r)) {
                    loop_mask_set(hot_mask, r);
                    if (is_loop_fp_ireg(r))
                        n_xmms++;
                    else {
                        n_gprs++;
                        if (ireg_is_high_byte_accessed(r))
                            n_hb_gprs++;
                    }
                }
                loop_mask_set(written_mask, r);
                cur_v[r] = u->dest_reg_a.version;
            }
        }
        if (unpin_op > max_unpin_op)
            max_unpin_op = unpin_op;
    }

    if ((cyc_delta >= 0) || (pc_uop < 0) || unpin_hb)
        return 0;
#    ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
    {
        const int no_imm      = (block->flags & CODEBLOCK_NO_IMMEDIATES) ? 1 : 0;
        const int avail_total = 6 - no_imm;
        const int avail_no_hb = 4 - no_imm;
        if ((n_gprs > 3) || ((n_gprs + max_unpin_op) > avail_total) || (n_hb_gprs > 2) ||
            ((n_hb_gprs > 0) && (((n_gprs - n_hb_gprs) + max_unpin_op) > avail_no_hb)) || (n_xmms > 12))
            return 0;
    }
#    else
    if ((n_gprs > 6) || ((n_gprs + max_unpin_op) > 10) || (n_hb_gprs > 3) || (n_xmms > 12))
        return 0;
#    endif

    /* Verify nothing after pc_uop can fault or exit, and kill redundant
       codegen_set_loop_start writes (op32/ea_seg/ssegs) in Iteration 1. */
    for (int c = pc_uop + 1; c < n; c++) {
        uop_t         *u  = &ir->uops[c];
        const uint32_t op = u->type & UOP_MASK;

        if (op == UOP_INVALID)
            continue;
        if ((op == (UOP_ADD_IMM & UOP_MASK)) && ir_reg_is(u->dest_reg_a, IREG_cycles))
            continue;
        if (((op == (UOP_MOV_IMM & UOP_MASK)) || (op == (UOP_MOV_PTR & UOP_MASK))) &&
            !ir_reg_is_invalid(u->dest_reg_a) &&
            (ir_reg_is(u->dest_reg_a, IREG_op32) || ir_reg_is(u->dest_reg_a, IREG_ea_seg) || ir_reg_is(u->dest_reg_a, IREG_ssegsx)) &&
            (reg_version[IREG_GET_REG(u->dest_reg_a.reg)][u->dest_reg_a.version].refcount == 0)) {
            u->type = UOP_INVALID;
            continue;
        }
        return 0;
    }

    *pc_uop_out  = pc_uop;
    *dest_pc_out = dest_pc;
    return 1;
}
#endif

void
codegen_ir_compile(ir_data_t *ir, codeblock_t *block)
{
    int jump_target_at_end = -1;
    int c;
    int unroll_end         = 0;
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    int      true_loop_start      = -1;
    int      true_loop_body_copies = 1;
    int      true_loop_kills_flags = 0;
    int      use_true_loop        = 0;
    int      in_true_loop         = 0;
    int      true_loop_pc_uop     = -1;
    uint32_t true_loop_dest_pc    = 0;
    void    *true_loop_header     = NULL;
    uint64_t true_loop_hot[2]     = { 0, 0 };
    uint64_t true_loop_wr[2]      = { 0, 0 };
    uint8_t  true_loop_in_ver[IREG_COUNT];
    int      true_loop_pins[IREG_COUNT];
#endif
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
    /*The destination of the cold region being compiled, and whether the
      region goes on there*/
    int cold_dest   = -1;
    int cold_rejoin = 0;
    /*A branch over a cold region compiled as an order barrier instead*/
    int cold_plain = 0;
#    ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
    int cold_branch_uop = -1;
#    endif
#    ifndef RELEASE_BUILD
    int cold_start     = -1;
    int cold_last_type = 0;
#    endif
#endif

    flags_unroll_nr = 0;
    if (codegen_unroll_count) {
        const codegen_flags_read_t *rd_sites;
        int                         nr_rd = codegen_flags_read_sites(&rd_sites);
        int                         taken_cycles;

        codegen_set_loop_start(ir, codegen_unroll_first_instruction);
        unroll_end = ir->wr_pos;
        taken_cycles = codegen_accumulate_unroll(ir, codegen_get_loop_timing(codegen_unroll_first_instruction), codegen_unroll_start, codegen_unroll_branch);

        /* Identify loop-entry guards established by iteration 0 that are
           redundant on unrolled iterations 1..N-1. Skipped uops emit
           UOP_INVALID placeholders so jump_dest_uop offsets and
           flags_unroll_off[] stay exact. */
        uint8_t unroll_skip[UOP_NR_MAX];
        if (unroll_end > codegen_unroll_start)
            memset(&unroll_skip[codegen_unroll_start], 0, (size_t) (unroll_end - codegen_unroll_start));
        {
            int in_cold_end          = -1;
            int loop_has_noncold_call = 0;
            int loop_has_fp_enter     = 0;
            int loop_has_mmx_enter    = 0;
            int first_flags_op_write  = unroll_end;

            for (c = codegen_unroll_start; c < unroll_end; c++) {
                const uop_t   *u  = &ir->uops[c];
                const uint32_t op = u->type & UOP_MASK;

                if (c < in_cold_end)
                    continue;
                if ((u->type & UOP_TYPE_COLD) && (u->jump_dest_uop <= unroll_end)) {
                    in_cold_end = u->jump_dest_uop;
                    continue;
                }
                if ((op == (UOP_CALL_FUNC & UOP_MASK)) ||
                    (op == (UOP_CALL_FUNC_RESULT & UOP_MASK)) ||
                    (op == (UOP_CALL_INSTRUCTION_FUNC & UOP_MASK)) ||
                    (op == (UOP_CALL_FUNC_ORDERED & UOP_MASK)) ||
                    (op == (UOP_CALL_FUNC_RESULT_ORDERED & UOP_MASK)))
                    loop_has_noncold_call = 1;
                if ((op == (UOP_FP_ENTER & UOP_MASK)) || (op == (UOP_FP_ENTER_ORDERED & UOP_MASK)))
                    loop_has_fp_enter = 1;
                if (op == (UOP_MMX_ENTER & UOP_MASK))
                    loop_has_mmx_enter = 1;
                if ((first_flags_op_write == unroll_end) && !ir_reg_is_invalid(u->dest_reg_a) &&
                    (IREG_GET_REG(u->dest_reg_a.reg) == IREG_flags_op))
                    first_flags_op_write = c;
            }

            const int skip_mmx = codegen_mmx_entered && !loop_has_fp_enter && !loop_has_noncold_call;
            const int skip_fp  = codegen_fpu_entered && !codegen_fpu_es_check && !loop_has_mmx_enter && !loop_has_noncold_call;
            const int skip_rc  = codegen_flags_changed && !loop_has_noncold_call &&
                                 (cpu_state.flags_op >= FLAGS_INC8) && (cpu_state.flags_op <= FLAGS_DEC32);

            for (c = codegen_unroll_start; c < unroll_end; c++) {
                const uop_t   *u  = &ir->uops[c];
                const uint32_t op = u->type & UOP_MASK;

                if (skip_mmx) {
                    if (op == (UOP_MMX_ENTER & UOP_MASK))
                        unroll_skip[c] = 1;
                    else if ((op == (UOP_TEST_IMM_JZ_DEST_COLD & UOP_MASK)) &&
                             ir_reg_is(u->src_reg_a, IREG_NPXS) && (u->imm_data == 0x80) &&
                             (u->jump_dest_uop == (c + 4)) && ((c + 3) < unroll_end) &&
                             (ir->uops[c + 2].p == (void *) codegen_fp_pending)) {
                        unroll_skip[c]     = 1;
                        unroll_skip[c + 1] = 1;
                        unroll_skip[c + 2] = 1;
                        unroll_skip[c + 3] = 1;
                        c += 3;
                        continue;
                    }
                }
                if (skip_fp && ((op == (UOP_FP_ENTER_ORDERED & UOP_MASK)) || (op == (UOP_FP_ENTER & UOP_MASK))))
                    unroll_skip[c] = 1;
                if (skip_rc && (c < first_flags_op_write) && ((c + 1) < unroll_end) &&
                    (u->type & UOP_TYPE_COLD) && (u->jump_dest_uop == (c + 2)) &&
                    ((ir->uops[c + 1].type & UOP_MASK) == (UOP_CALL_FUNC & UOP_MASK)) &&
                    (ir->uops[c + 1].p == (void *) jit_flags_rebuild_c)) {
                    unroll_skip[c]     = 1;
                    unroll_skip[c + 1] = 1;
                    c++;
                }
            }
        }

        int unroll_limit = codegen_unroll_count;
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        if ((codegen_unroll_count > 1) &&
            codegen_true_loop_precheck(ir, block, codegen_unroll_start, unroll_end, unroll_skip, rd_sites, nr_rd)) {
            /* Peel Iteration 0 and unroll the steady-state loop body up to 4x
               (bounded by codegen_unroll_count - 1 and 400 uops) so dead-flag
               elimination and cycle/backedge checks amortize 4x while keeping
               GPRs/XMMs pinned across all iterations and code ~2x smaller than
               10x static unrolling. */
            const int iter_uops = unroll_end - codegen_unroll_start;
            int       copies    = (iter_uops > 0) ? (400 / iter_uops) : 1;
            if (copies > 4)
                copies = 4;
            if (copies > (codegen_unroll_count - 1))
                copies = codegen_unroll_count - 1;
            if (copies < 1)
                copies = 1;
            true_loop_body_copies = copies;
            unroll_limit          = 1 + copies;
            true_loop_start       = unroll_end;
        }
#endif

        for (int unroll_count = 1; unroll_count < unroll_limit; unroll_count++) {
            int offset   = ir->wr_pos - codegen_unroll_start;
            int rd       = 0;
            int pair_reg = -1;

            if (flags_unroll_nr < FLAGS_UNROLL_MAX)
                flags_unroll_off[flags_unroll_nr++] = offset;
            //                        pclog("Unroll from %i to %i, offset %i - iteration %i\n", codegen_unroll_start, ir->wr_pos, offset, unroll_count);
            for (c = codegen_unroll_start; c < unroll_end; c++) {
                //                                pclog(" Duplicate uop %i\n", c);
                while ((rd < nr_rd) && (rd_sites[rd].uop < c))
                    rd++;
                if (unroll_skip[c]) {
                    uop_t *nop_uop = uop_alloc_unroll(ir, UOP_INVALID);
                    nop_uop->type  = UOP_INVALID;
                    continue;
                }
                if (pair_reg >= 0) {
                    uop_t test = ir->uops[c];

                    test.src_reg_a.reg = pair_reg;
                    duplicate_uop(ir, &test, offset);
                    pair_reg = -1;
                } else if ((rd < nr_rd) && (rd_sites[rd].uop == c))
                    pair_reg = duplicate_flags_read(ir, &ir->uops[c], &rd_sites[rd]);
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
                else if (codegen_uop_uncounted[c]) {
                    const uop_t *uop = &ir->uops[c];

                    if (!ir_reg_is_invalid(uop->src_reg_a))
                        codegen_reg_read_uncounted(uop->src_reg_a.reg);
                    codegen_ir_set_uncounted(ir->wr_pos);
                    duplicate_uop(ir, &ir->uops[c], offset);
                }
#endif
                else
                    duplicate_uop(ir, &ir->uops[c], offset);
                codegen_accumulate_copy(ir, c);
            }
            if (taken_cycles)
                uop_ADD_IMM(ir, IREG_cycles, IREG_cycles, taken_cycles);
        }
    }

    codegen_reg_mark_as_required();
    codegen_flags_dead_note_ops(ir);
    codegen_reg_process_dead_list(ir);
    codegen_flags_dead_pass(ir, codegen_unroll_count ? codegen_unroll_start : 0, unroll_end);
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    true_loop_barrier = true_loop_start;
    if ((true_loop_start > 0) && (true_loop_start < ir->wr_pos))
        flags_jump_dest[true_loop_start] = 1;
#endif
#ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    compute_block_kills_all_flags(ir, block);
    codegen_exit_sunk_flags.nr = 0;
#    endif
    codegen_ir_forward_flags(ir);
    codegen_flags_liveness_pass(ir);
    codegen_ir_fuse_alu_and_sink(ir);
#endif
#ifdef CODEGEN_BACKEND_HAS_LATE_LIMITS
    codegen_late_limits_pass(ir);
#endif
    codegen_ea_cse_pass(ir);
    codegen_known_align_pass(ir);
#if defined(__amd64__) || defined(_M_X64)
    codegen_mem_cse_pass(ir);
#endif
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    true_loop_barrier = -1;
#endif
    {
        /* Pre-scan all live and cold-sunk uops to compute the exact 4-bit
           high-byte (AH/CH/DH/BH) access mask for EAX..EBX in this block. */
        uint8_t hb_mask = 0;

        for (c = 0; c < ir->wr_pos; c++) {
            const uop_t *u = &ir->uops[c];
            int          active = ((u->type & UOP_MASK) != UOP_INVALID);
#ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
            if (!active) {
                /* Keep scanning sunk cold uops as well; checking every uop is cheap. */
                active = 1;
            }
#endif
            if (!active)
                continue;
            const ir_reg_t regs[4] = { u->dest_reg_a, u->src_reg_a, u->src_reg_b, u->src_reg_c };
            for (int ri = 0; ri < 4; ri++) {
                if ((regs[ri].reg != IREG_INVALID) && (IREG_GET_SIZE(regs[ri].reg) == IREG_SIZE_BH)) {
                    int r = IREG_GET_REG(regs[ri].reg);
                    if ((unsigned) r <= IREG_EBX)
                        hb_mask |= (uint8_t) (1u << r);
                }
            }
        }
        codegen_reg_set_high_byte_mask(hb_mask);
    }
    block_write_data = codeblock_allocator_get_ptr(block->head_mem_block);
    block_pos        = 0;
#ifdef CODEGEN_PROFILE
    codegen_profile_chunk_bytes  = 0;
    codegen_profile_chunk_chains = 0;
#endif
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    if (codegen_block_direct_ok) {
        for (c = 0; c < ir->wr_pos; c++) {
            if ((ir->uops[c].type & UOP_MASK) == (UOP_LOAD_SEG & UOP_MASK)) {
                codegen_block_direct_ok = 0;
                break;
            }
        }
    }
    codegen_ir_end_is_direct = 0;
    if (codegen_block_direct_ok && codegen_block_link) {
        int end_has_jump = 0;
        for (c = 0; c < ir->wr_pos; c++) {
            if ((ir->uops[c].type & UOP_TYPE_JUMP) && (ir->uops[c].jump_dest_uop == ir->wr_pos)) {
                end_has_jump = 1;
                break;
            }
        }
        if (!end_has_jump) {
            for (int k = ir->wr_pos - 1; k >= 0; k--) {
                const uop_t   *u  = &ir->uops[k];
                const uint32_t op = u->type & UOP_MASK;
                if (op == UOP_INVALID)
                    continue;
                if ((op == (UOP_MOV_IMM & UOP_MASK)) && (IREG_GET_REG(u->dest_reg_a.reg) == IREG_pc)) {
                    codegen_ir_end_is_direct = 1;
                    break;
                }
                if ((u->type & UOP_TYPE_JUMP_DEST) ||
                    (op == (UOP_CALL_INSTRUCTION_FUNC & UOP_MASK)) ||
                    (op == (UOP_CALL_FUNC & UOP_MASK)) ||
                    (op == (UOP_CALL_FUNC_RESULT & UOP_MASK)) ||
                    (op == (UOP_JMP & UOP_MASK)) ||
                    ((u->dest_reg_a.reg != IREG_INVALID) && (IREG_GET_REG(u->dest_reg_a.reg) == IREG_pc)))
                    break;
            }
        }
    }
    if (true_loop_start > 0) {
        use_true_loop = codegen_true_loop_finalize(ir, block, true_loop_start,
                                                   true_loop_hot, true_loop_wr, true_loop_in_ver,
                                                   &true_loop_pc_uop, &true_loop_dest_pc);
        if (use_true_loop) {
            codegen_ir_end_is_direct = 1;
            true_loop_kills_flags    = true_loop_kills_all_flags(ir, true_loop_start);
        }
    }
#elif defined(CODEGEN_BACKEND_HAS_BLOCK_LINK)
    codegen_link_pc_known = 0;
    codegen_link_exits    = 1;
    for (c = 0; c < ir->wr_pos; c++)
        codegen_link_exits += ((ir->uops[c].type & UOP_MASK) == (UOP_JMP & UOP_MASK)) && (ir->uops[c].p == codegen_exit_rout);
#endif
    codegen_backend_prologue(block);
#if defined(CODEGEN_BACKEND_HAS_COLD_REGION) && !defined(RELEASE_BUILD)
    memset(cold_mark, 0, ir->wr_pos + 1);
#endif
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    int      pc_is_const       = 0;
    uint32_t pc_const_val      = 0;
    int      cold_pc_is_const  = 0;
    uint32_t cold_pc_const_val = 0;
#endif

    for (c = 0; c < ir->wr_pos; c++) {
        uop_t *uop = &ir->uops[c];
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
        int at_cold = 0;
#endif

        //                pclog("uOP %i : %08x\n", c, uop->type);

#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
        /*Only the branch over the region gets here, which ran nothing
          else: the allocator is as it was there. A region that goes on
          loads that state first, on its own path. The branch lands after
          those loads and before anything this uop writes back, which the
          path that skips the region has to write too*/
        if (c == cold_dest) {
            if (cold_rejoin)
                codegen_reg_cold_rejoin(block);
            else {
#    ifndef RELEASE_BUILD
                if ((cold_last_type & UOP_MASK) != (UOP_JMP & UOP_MASK))
                    fatal("cold region at %i: ends in %08x\n", cold_start, cold_last_type);
#    endif
                codegen_reg_cold_restore();
#    ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
                if (cold_branch_uop >= 0) {
                    codegen_reg_kill_dead_flags(cold_kill_after[cold_branch_uop]);
                    cold_branch_uop = -1;
                }
#    endif
            }
            for (uop_t *uop_dest = uop; uop_dest->jump_list_next != -1;) {
                uop_dest = &ir->uops[uop_dest->jump_list_next];
                codegen_set_jump_dest(block, uop_dest->p);
            }
            cold_dest = -1;
            at_cold   = 1;
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
            pc_is_const  = cold_pc_is_const;
            pc_const_val = cold_pc_const_val;
#    endif
        }
#endif
        if (uop->type & UOP_TYPE_BARRIER) {
#if defined(CODEGEN_BACKEND_HAS_HOST_EFLAGS) && defined(CODEGEN_BACKEND_HAS_DIRECT_LINK)
            const int is_normal_exit = ((uop->type & UOP_MASK) == (UOP_JMP & UOP_MASK)) &&
                                       (uop->p == codegen_exit_rout) && codegen_block_link &&
                                       codegen_block_direct_ok && !((uop->type & UOP_TYPE_JUMP_DEST) && !at_cold);
            const int self_nonkill   = (pc_const_val == (block->pc - block->_cs)) &&
                                       !(block->flags & CODEBLOCK_KILLS_ALL_FLAGS);
            if (is_normal_exit && pc_is_const && !codegen_fpu_rc_modified && !self_nonkill) {
                codegen_reg_discard_oldpc();
                codegen_reg_flush_invalidate_sink_flags(ir, block, &codegen_exit_sunk_flags, 1);
            } else if (is_normal_exit) {
                codegen_reg_discard_oldpc();
                codegen_reg_flush_invalidate(ir, block);
            } else
#endif
                codegen_reg_flush_invalidate(ir, block);
        }
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
        /*The jumps left memory current: what the path that falls through
          holds back since then is stored on that path, before the join*/
#    ifdef CODEGEN_BACKEND_HAS_COLD_REGION
        else if ((uop->type & UOP_TYPE_JUMP_DEST) && !at_cold)
#    else
        else if (uop->type & UOP_TYPE_JUMP_DEST)
#    endif
            codegen_reg_flush(ir, block);
#endif

#ifdef CODEGEN_BACKEND_HAS_ALIGN
        if ((codegen_unroll_count > 0) && (codegen_unroll_start > 0) && (c == codegen_unroll_start)
#    ifdef CODEGEN_BACKEND_HAS_COLD_REGION
            && (cold_dest == -1)
#    endif
        )
            codegen_backend_align(block, 16);
#endif
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
        if ((uop->type & UOP_TYPE_JUMP_DEST) && !at_cold) {
#else
        if (uop->type & UOP_TYPE_JUMP_DEST) {
#endif
            uop_t *uop_dest = uop;

            while (uop_dest->jump_list_next != -1) {
                uop_dest = &ir->uops[uop_dest->jump_list_next];
                codegen_set_jump_dest(block, uop_dest->p);
            }
            codegen_cycles_host_reg = -1;
            codegen_pc_host_reg     = -1;
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
            pc_is_const = 0;
#endif
        }

#if defined(CODEGEN_BACKEND_HAS_BLOCK_LINK) && !defined(CODEGEN_BACKEND_HAS_DIRECT_LINK)
        if (uop->type & UOP_TYPE_JUMP_DEST)
            codegen_link_pc_known = 0;
#endif
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        if (use_true_loop && (c == true_loop_start)) {
            const int loop_insns = (block->ins - codegen_unroll_first_instruction) * true_loop_body_copies;
            codegen_reg_loop_prepare(block, true_loop_hot, true_loop_wr, true_loop_in_ver, true_loop_pins);
            true_loop_header = codegen_backend_loop_header(block, (loop_insns > 0) ? loop_insns : 1);
            in_true_loop     = 1;
            pc_is_const      = 0;
        }
        if (use_true_loop && (c == true_loop_pc_uop))
            continue;
#endif

        if ((uop->type & UOP_MASK) == UOP_INVALID)
            continue;
#if defined(CODEGEN_BACKEND_HAS_COLD_REGION) && !defined(RELEASE_BUILD)
        codegen_cold_check(ir, uop, c, cold_start, cold_dest);
        if (cold_dest != -1) {
            cold_mark[c]   = COLD_IN;
            cold_last_type = uop->type;
        }
#endif

#ifdef CODEGEN_BACKEND_HAS_MOV_IMM
        if ((uop->type & UOP_MASK) == (UOP_MOV_IMM & UOP_MASK) && reg_is_native_size(uop->dest_reg_a) &&
            codegen_reg_can_write_imm(block, uop->dest_reg_a) &&
            reg_version[IREG_GET_REG(uop->dest_reg_a.reg)][uop->dest_reg_a.version].refcount <= 0 &&
#    ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
            (codegen_reg_drop_and_defer_imm(block, uop->dest_reg_a, uop->imm_data) ||
             (!codegen_reg_is_loaded(uop->dest_reg_a) && (codegen_reg_defer_imm(block, uop->dest_reg_a, uop->imm_data), 1)))) {
#    else
            !codegen_reg_is_loaded(uop->dest_reg_a)) {
            codegen_reg_write_imm(block, uop->dest_reg_a, uop->imm_data);
#    endif
        } else
#endif
#ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
            if ((((uop->type & UOP_MASK) == (UOP_MOV & UOP_MASK)) || ((uop->type & UOP_MASK) == (UOP_MOVZX & UOP_MASK))) &&
                reg_version[IREG_GET_REG(uop->dest_reg_a.reg)][uop->dest_reg_a.version].refcount <= 0 &&
                codegen_reg_defer_copy(block, uop->dest_reg_a, uop->src_reg_a, (uop->type & UOP_MASK) == (UOP_MOVZX & UOP_MASK))) {
            /* Deferred zero-cost copy into flags_{res,op1,op2} */
        } else
#endif
            if ((uop->type & UOP_MASK) == (UOP_MOV & UOP_MASK) && reg_version[IREG_GET_REG(uop->src_reg_a.reg)][uop->src_reg_a.version].refcount <= 1 && reg_is_native_size(uop->src_reg_a) && reg_is_native_size(uop->dest_reg_a) && (ireg_is_high_byte_accessed(IREG_GET_REG(uop->src_reg_a.reg)) || !ireg_is_high_byte_accessed(IREG_GET_REG(uop->dest_reg_a.reg)))
#ifdef CODEGEN_BACKEND_HAS_PERSISTENT_GPRS
                && (codegen_reg_persistent_host_reg(IREG_GET_REG(uop->src_reg_a.reg)) < 0)
                && (codegen_reg_persistent_host_reg(IREG_GET_REG(uop->dest_reg_a.reg)) < 0)
#endif
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
                && !(in_true_loop && (codegen_reg_is_pinned(IREG_GET_REG(uop->src_reg_a.reg)) || codegen_reg_is_pinned(IREG_GET_REG(uop->dest_reg_a.reg))))
#endif
            ) {
            /*Special case for UOP_MOV - if source register won't be used again then
              just rename it to dest register instead of moving. Not when that could
              leave a register accessed via AH-BH in a host register without high-byte forms*/
            codegen_reg_alloc_register(invalid_ir_reg, uop->src_reg_a, invalid_ir_reg, invalid_ir_reg);
            uop->src_reg_a_real = codegen_reg_alloc_read_reg(block, uop->src_reg_a, NULL);
            codegen_reg_rename(block, uop->src_reg_a, uop->dest_reg_a);
            if (uop->type & UOP_TYPE_ORDER_BARRIER)
                codegen_reg_flush(ir, block);
        } else {
            if (uop->type & UOP_TYPE_PARAMS_REGS) {
                codegen_reg_prepare_bh(block, uop->dest_reg_a, uop->src_reg_a, uop->src_reg_b, uop->src_reg_c);
                codegen_reg_alloc_register(uop->dest_reg_a, uop->src_reg_a, uop->src_reg_b, uop->src_reg_c);
                if (uop->src_reg_a.reg != IREG_INVALID) {
                    uop->src_reg_a_real = codegen_reg_alloc_read_reg(block, uop->src_reg_a, NULL);
                }
                if (uop->src_reg_b.reg != IREG_INVALID) {
                    uop->src_reg_b_real = codegen_reg_alloc_read_reg(block, uop->src_reg_b, NULL);
                }
                if (uop->src_reg_c.reg != IREG_INVALID) {
                    uop->src_reg_c_real = codegen_reg_alloc_read_reg(block, uop->src_reg_c, NULL);
                }
            }

            if (uop->type & UOP_TYPE_ORDER_BARRIER) {
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
                if (codegen_uop_is_lazy(uop)) {
                    codegen_reg_flush_lazy(ir, block);
#    ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
                    codegen_reg_kill_dead_flags(lazy_kill_after[c]);
#    endif
                } else
#endif
                    codegen_reg_flush(ir, block);
                if (((uop->type & UOP_MASK) == (UOP_CALL_FUNC_ORDERED & UOP_MASK)) ||
                    ((uop->type & UOP_MASK) == (UOP_CALL_FUNC_RESULT_ORDERED & UOP_MASK)))
                    codegen_reg_invalidate_call_volatile_fp();
                if ((uop->type & UOP_MASK) == (UOP_MMX_ENTER & UOP_MASK))
                    codegen_reg_invalidate_x87_for_mmx();
            }
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
            if (uop->type & UOP_TYPE_COLD) {
                /*An order barrier instead: for a region at the block's end,
                  whose branch would land past the end's write-back, and for
                  one that goes on when a register is held twice*/
                cold_plain = (uop->jump_dest_uop >= ir->wr_pos);
                if (!cold_plain && codegen_cold_rejoins(ir, c)) {
                    codegen_cold_drop_written(ir, block, c);
                    cold_plain = !codegen_reg_cold_can_rejoin();
                }
                if (cold_plain)
                    codegen_reg_flush(ir, block);
                codegen_ir_cold_plain = cold_plain;
            } else {
                codegen_ir_cold_plain = 0;
            }
#endif

            if (uop->type & UOP_TYPE_PARAMS_REGS) {
                if (uop->dest_reg_a.reg != IREG_INVALID) {
                    uop->dest_reg_a_real = codegen_reg_alloc_write_reg(block, uop->dest_reg_a);
                }
                codegen_reg_end_bh();
            }
#ifndef RELEASE_BUILD
            if (!uop_handlers[uop->type & UOP_MASK])
                fatal("!uop_handlers[uop->type & UOP_MASK] %08x\n", uop->type);
#endif
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
            codegen_exit_pc_is_const = pc_is_const;
            codegen_exit_pc_const    = pc_const_val;
#endif
            uop_handlers[uop->type & UOP_MASK](block, uop);
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
            codegen_lazy_site = NULL;
#endif
            if (uop->type & UOP_TYPE_ORDER_BARRIER)
                codegen_reg_drop_cycles();
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
            /*Nothing is written back: the path that skips the region goes
              on with the registers as they are, and the region starts from
              them too, storing what it needs before its own calls*/
            if ((uop->type & UOP_TYPE_COLD) && cold_plain)
                codegen_reg_drop_cycles();
            else if (uop->type & UOP_TYPE_COLD) {
                codegen_reg_cold_snapshot();
                cold_dest   = uop->jump_dest_uop;
                cold_rejoin = codegen_cold_rejoins(ir, c);
#    ifdef CODEGEN_BACKEND_HAS_HOST_EFLAGS
                cold_branch_uop = cold_rejoin ? -1 : c;
                if (cold_sink_uop[c] >= 0) {
                    uop_t sunk = ir->uops[cold_sink_uop[c]];

                    sunk.type = cold_sink_type[c];
                    if (!ir_reg_is_invalid(sunk.src_reg_a))
                        reg_version[IREG_GET_REG(sunk.src_reg_a.reg)][sunk.src_reg_a.version].refcount++;
                    if (!ir_reg_is_invalid(sunk.src_reg_b))
                        reg_version[IREG_GET_REG(sunk.src_reg_b.reg)][sunk.src_reg_b.version].refcount++;
                    codegen_reg_prepare_bh(block, sunk.dest_reg_a, sunk.src_reg_a, sunk.src_reg_b, invalid_ir_reg);
                    codegen_reg_alloc_register(sunk.dest_reg_a, sunk.src_reg_a, sunk.src_reg_b, invalid_ir_reg);
                    if (!ir_reg_is_invalid(sunk.src_reg_a))
                        sunk.src_reg_a_real = codegen_reg_alloc_read_reg(block, sunk.src_reg_a, NULL);
                    if (!ir_reg_is_invalid(sunk.src_reg_b))
                        sunk.src_reg_b_real = codegen_reg_alloc_read_reg(block, sunk.src_reg_b, NULL);
                    if (!ir_reg_is_invalid(sunk.dest_reg_a))
                        sunk.dest_reg_a_real = codegen_reg_alloc_write_reg(block, sunk.dest_reg_a);
                    codegen_reg_end_bh();
                    uop_handlers[sunk.type & UOP_MASK](block, &sunk);
                }
#    endif
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
                cold_pc_is_const  = pc_is_const;
                cold_pc_const_val = pc_const_val;
                pc_is_const       = 0;
#    endif
#    ifndef RELEASE_BUILD
                cold_start     = c;
                cold_last_type = 0;
                cold_mark[cold_dest] = COLD_DEST;
#    endif
            }
#endif
        }

#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        {
            const uint32_t op = uop->type & UOP_MASK;
            if ((op == (UOP_MOV_IMM & UOP_MASK)) && (IREG_GET_REG(uop->dest_reg_a.reg) == IREG_pc)) {
                pc_is_const  = 1;
                pc_const_val = uop->imm_data;
            } else if ((op == (UOP_CALL_INSTRUCTION_FUNC & UOP_MASK)) ||
                       (op == (UOP_CALL_FUNC & UOP_MASK)) ||
                       (op == (UOP_CALL_FUNC_RESULT & UOP_MASK)) ||
                       (op == (UOP_LOAD_SEG & UOP_MASK)) ||
                       ((uop->dest_reg_a.reg != IREG_INVALID) && (IREG_GET_REG(uop->dest_reg_a.reg) == IREG_pc))) {
                pc_is_const = 0;
            }
        }
#elif defined(CODEGEN_BACKEND_HAS_BLOCK_LINK)
        link_pc_track(uop);
#endif

        if (uop->type & UOP_TYPE_JUMP) {
            if (uop->jump_dest_uop == ir->wr_pos) {
                if (jump_target_at_end == -1)
                    jump_target_at_end = c;
                else {
                    uop_t *uop_dest = &ir->uops[jump_target_at_end];

                    while (uop_dest->jump_list_next != -1)
                        uop_dest = &ir->uops[uop_dest->jump_list_next];

                    uop_dest->jump_list_next = c;
                }
            } else {
                uop_t *uop_dest = &ir->uops[uop->jump_dest_uop];

                while (uop_dest->jump_list_next != -1)
                    uop_dest = &ir->uops[uop_dest->jump_list_next];

                uop_dest->jump_list_next = c;
                ir->uops[uop->jump_dest_uop].type |= UOP_TYPE_JUMP_DEST;
            }
        }
    }

#if defined(CODEGEN_BACKEND_HAS_HOST_EFLAGS) && defined(CODEGEN_BACKEND_HAS_DIRECT_LINK)
    if (use_true_loop && in_true_loop && (jump_target_at_end == -1)) {
        int cyc_hreg = -1;

        codegen_reg_loop_backedge_flush(block, &cyc_hreg, true_loop_kills_flags);
        codegen_backend_loop_backedge(block, true_loop_header, cyc_hreg);
        codegen_reg_loop_unpin();
        codegen_reg_discard_oldpc();
        codegen_reg_flush_invalidate(ir, block);
        codegen_direct_write_32_imm(block, &cpu_state.pc, true_loop_dest_pc);
        codegen_ir_end_is_true_loop = 1;
    } else {
        const int self_nonkill = (pc_const_val == (block->pc - block->_cs)) &&
                                 !(block->flags & CODEBLOCK_KILLS_ALL_FLAGS);
        if (codegen_block_link && codegen_block_direct_ok && pc_is_const && !codegen_fpu_rc_modified && !self_nonkill && (jump_target_at_end == -1)) {
            codegen_reg_discard_oldpc();
            codegen_reg_flush_invalidate_sink_flags(ir, block, &codegen_exit_sunk_flags, 1);
        } else if (codegen_block_link && codegen_block_direct_ok && (jump_target_at_end == -1)) {
            codegen_reg_discard_oldpc();
            codegen_reg_flush_invalidate(ir, block);
        } else
            codegen_reg_flush_invalidate(ir, block);
    }
#else
    codegen_reg_flush_invalidate(ir, block);
#endif

    if (jump_target_at_end != -1) {
        uop_t *uop_dest = &ir->uops[jump_target_at_end];

#if defined(CODEGEN_BACKEND_HAS_BLOCK_LINK) && !defined(CODEGEN_BACKEND_HAS_DIRECT_LINK)
        codegen_link_pc_known = 0;
#endif
        while (1) {
            codegen_set_jump_dest(block, uop_dest->p);
            if (uop_dest->jump_list_next == -1)
                break;
            uop_dest = &ir->uops[uop_dest->jump_list_next];
        }
        codegen_cycles_host_reg = -1;
        codegen_pc_host_reg     = -1;
#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        pc_is_const = 0;
#endif
    }

#ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    codegen_exit_pc_is_const = pc_is_const;
    codegen_exit_pc_const    = pc_const_val;
#endif
    codegen_backend_epilogue(block);
#ifdef CODEGEN_PROFILE
    codegen_profile.blocks_compiled++;
    codegen_profile.guest_insns_compiled += block->ins;
    codegen_profile.chunk_chains += codegen_profile_chunk_chains;
    if (codegen_profile_chunk_bytes >= BLOCK_START)
        codegen_profile.host_bytes_emitted += (codegen_profile_chunk_bytes - BLOCK_START) + (uint64_t) block_pos;
    else if (block_pos >= BLOCK_START)
        codegen_profile.host_bytes_emitted += (uint64_t) (block_pos - BLOCK_START);
#endif
    block_write_data = NULL;
#if 0
    if (has_ea)
        fatal("IR compilation complete\n");
#endif
}
