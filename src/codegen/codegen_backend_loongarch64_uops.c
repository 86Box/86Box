#if defined __loongarch_lp64

/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          LoongArch64 backend for the "new" dynamic recompiler -
 *          uop handlers (M1: integer core + control flow; M3: x87/FPU;
 *          M4: MMX; 3DNow! over the same low 64 bits as f32 lanes).
 *
 *          Handlers mirror the arm64 backend's semantics; every unsupported
 *          uop dispatches to a fatal() stub so gaps surface
 *          immediately on the target machine.
 */

#    include <stdint.h>
#    include <86box/86box.h>
#    include "cpu.h"
#    include <86box/mem.h>
#    include <86box/plat_unused.h>

#    include "x86.h"
#    include "x86_flags.h"
#    include "x86seg_common.h"
#    include "x86seg.h"
#    include "x87_sf.h"
#    include "x87.h"
#    include "x87_add_rc.h"
#    include "386_common.h"
#    include "codegen.h"
#    include "codegen_backend.h"
#    include "codegen_backend_loongarch64_defs.h"
#    include "codegen_backend_loongarch64.h"
#    include "codegen_ir.h"
#    include "codegen_ir_defs.h"
#    include "codegen_reg.h"

#    define HOST_REG_GET(reg) (IREG_GET_REG(reg) &0x1f)

#    define REG_IS_L(size)  (size == IREG_SIZE_L)
#    define REG_IS_W(size)  (size == IREG_SIZE_W)
#    define REG_IS_B(size)  (size == IREG_SIZE_B)
#    define REG_IS_BH(size) (size == IREG_SIZE_BH)
#    define REG_IS_D(size)  (size == IREG_SIZE_D)
#    define REG_IS_Q(size)  (size == IREG_SIZE_Q)

static int
codegen_UOP_UNIMPLEMENTED(codeblock_t *block, uop_t *uop)
{
    fatal("codegen_backend_loongarch64_uops: uop %08x not implemented yet\n", uop->type);
    return 0;
}

static int
codegen_ADD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_loong64_ADD_W_REG(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_loong64_ADD_W_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_loong64_ADD_W_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_b, 8);
        host_loong64_ADD_W_REG(block, REG_TEMP, src_reg_a, REG_TEMP);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_a, 8);
        host_loong64_ADD_W_REG(block, REG_TEMP, src_reg_b, REG_TEMP);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg_a, 8, 8);
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_ADD_W_REG(block, REG_TEMP, REG_TEMP, src_reg_b);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("ADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_ANDN(codeblock_t *block, uop_t *uop)
{
    int dest_reg = HOST_REG_GET(uop->dest_reg_a_real);
    int src_a = HOST_REG_GET(uop->src_reg_a_real);
    int src_b = HOST_REG_GET(uop->src_reg_b_real);
    if (REG_IS_Q(IREG_GET_SIZE(uop->dest_reg_a_real)) &&
        REG_IS_Q(IREG_GET_SIZE(uop->src_reg_a_real)) &&
        REG_IS_Q(IREG_GET_SIZE(uop->src_reg_b_real))) {
        /* LSX vandn.v, like x86 PANDN, complements the first source. */
        host_loong64_LSX_3R(block, 0x71280000, dest_reg, src_a, src_b);
    } else
        fatal("ANDN %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
    return 0;
}

static int
codegen_ADD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_ADD_W_IMM(block, dest_reg, src_reg, (uint32_t) uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_ADD_W_IMM(block, REG_TEMP, src_reg, (uint32_t) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_ADD_W_IMM(block, REG_TEMP, src_reg, (uint32_t) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_ADD_W_IMM(block, REG_TEMP, src_reg, (uint32_t) uop->imm_data << 8);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_ADD_W_IMM(block, REG_TEMP, src_reg, (uint32_t) uop->imm_data << 8);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("ADD_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_ADD_LSHIFT(codeblock_t *block, uop_t *uop)
{
    /*dst = src_a + (src_b << imm); alsl.d covers shifts 1..4, plain add
      for the shift-0 case (mirrors arm64's ADD_REG LSL form).*/
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b = HOST_REG_GET(uop->src_reg_b_real);

    if (uop->imm_data)
        /*alsl.d shifts its FIRST source operand (rj): rd = (rj << sa) + rk,
          while the uop semantics (and arm64's ADD_REG LSL) are
          dst = src_a + (src_b << imm) - so the shifted operand must go
          into rj and the plain one into rk.*/
        host_loong64_ALSL_D(block, dest_reg, src_reg_b, src_reg_a, (int) uop->imm_data);
    else
        host_loong64_ADDX_REG(block, dest_reg, src_reg_a, src_reg_b);
    return 0;
}

static int
codegen_AND(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_loong64_LSX_3R(block, 0x71260000, dest_reg, src_reg_a, src_reg_b); /* vand.v */
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_loong64_AND_REG(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_loong64_AND_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_loong64_AND_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_b, 8);
        host_loong64_AND_REG(block, REG_TEMP, src_reg_a, REG_TEMP);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_a, 8);
        host_loong64_AND_REG(block, REG_TEMP, src_reg_b, REG_TEMP);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_AND_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg_b, 8);
        host_loong64_AND_REG(block, REG_TEMP, src_reg_a, REG_TEMP);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_b, 8);
        host_loong64_AND_REG(block, REG_TEMP, src_reg_a, REG_TEMP);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_AND_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("AND %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_AND_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_AND_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size) && dest_reg == src_reg) {
        /*The widened mask keeps the other bits of the destination only when
          it is also the source; with another source they would come from
          that register, so the general case below inserts the result.*/
        host_loong64_AND_IMM(block, dest_reg, src_reg, uop->imm_data | 0xffff0000ull);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size) && dest_reg == src_reg) {
        host_loong64_AND_IMM(block, dest_reg, src_reg, uop->imm_data | 0xffffff00ull);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size) && dest_reg == src_reg) {
        host_loong64_AND_IMM(block, dest_reg, src_reg, (uop->imm_data << 8) | 0xffff00ffull);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_AND_IMM(block, REG_TEMP, src_reg, uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_AND_IMM(block, REG_TEMP, src_reg, uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg, 8);
        host_loong64_AND_IMM(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg, 8);
        host_loong64_AND_IMM(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("AND_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_CALL_FUNC(codeblock_t *block, uop_t *uop)
{
    host_loong64_call(block, uop->p);

    return 0;
}

static int
codegen_CALL_FUNC_RESULT(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (!REG_IS_L(dest_size))
        fatal("CALL_FUNC_RESULT %02x\n", uop->dest_reg_a_real);
    host_loong64_call(block, uop->p);
    host_loong64_MOV_REG(block, dest_reg, REG_A0);

    return 0;
}

/*An exit that adds add to cpu_state._cycles first (uop->imm_data2), used when
  no charged trampoline entry exists in codegen_exit_dest().*/
#    define EXIT_ARM_SIZE 80

static void
codegen_exit_add(codeblock_t *block, int add)
{
    const int offset = (int) ((uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state);

    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, offset);
    host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, (uint32_t) add);
    host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, offset);
}

static void
codegen_exit_arm(codeblock_t *block, int add, void *route)
{
    codegen_exit_add(block, add);
    host_loong64_jump(block, (uintptr_t) route);
}

/*A lazy site's exit (codegen_lazy_site): the branch goes to a stub after the
  block that makes the site's stores, then leaves as the exit would.
  Identical stubs are emitted once.*/
typedef struct lazy_stub_t {
    uint32_t                  *patch;
    const codegen_lazy_list_t *list;
    void                      *route;
    int                        add;
    void                      *addr;
} lazy_stub_t;

static lazy_stub_t lazy_stubs[CODEGEN_LAZY_SITES_MAX];
static int         nr_lazy_stubs;

static void
codegen_lazy_exit(int add, uint32_t *patch, void *route)
{
    lazy_stub_t *stub;

    if (nr_lazy_stubs == CODEGEN_LAZY_SITES_MAX)
        fatal("codegen_lazy_exit - out of stubs\n");
    stub        = &lazy_stubs[nr_lazy_stubs++];
    stub->patch = patch;
    stub->list  = codegen_lazy_site;
    stub->route = route;
    stub->add   = add;
}

static int
lazy_stubs_match(const lazy_stub_t *a, const lazy_stub_t *b)
{
    if ((a->route != b->route) || (a->add != b->add) || (a->list->nr != b->list->nr))
        return 0;
    for (int i = 0; i < a->list->nr; i++) {
        const codegen_lazy_store_t *sa = &a->list->stores[i];
        const codegen_lazy_store_t *sb = &b->list->stores[i];

        if ((sa->ireg != sb->ireg) || (sa->host_reg != sb->host_reg) || (sa->imm != sb->imm))
            return 0;
    }
    return 1;
}

#    define LAZY_STUB_HASH_BITS 6
static uint32_t
lazy_stub_hash(const lazy_stub_t *stub)
{
    uint64_t h = ((uintptr_t) stub->route ^ ((uint64_t) (uint32_t) stub->add << 32) ^ (uint64_t) stub->list->nr) * 0x9e3779b97f4a7c15ull;

    for (int i = 0; i < stub->list->nr; i++) {
        const codegen_lazy_store_t *store = &stub->list->stores[i];

        h = (h ^ store->imm ^ ((uint64_t) store->ireg << 32) ^ ((uint64_t) store->host_reg << 40)) * 0x9e3779b97f4a7c15ull;
    }
    return (uint32_t) (h >> (64 - LAZY_STUB_HASH_BITS));
}

void
codegen_lazy_stubs_emit(codeblock_t *block)
{
    int16_t first[1 << LAZY_STUB_HASH_BITS];
    int16_t next[CODEGEN_LAZY_SITES_MAX];

    for (int h = 0; h < (1 << LAZY_STUB_HASH_BITS); h++)
        first[h] = -1;
    for (int i = 0; i < nr_lazy_stubs; i++) {
        lazy_stub_t   *stub = &lazy_stubs[i];
        const uint32_t h    = lazy_stub_hash(stub);
        int            j;

        for (j = first[h]; j >= 0; j = next[j]) {
            if (lazy_stubs_match(stub, &lazy_stubs[j]))
                break;
        }
        if (j >= 0)
            stub->addr = lazy_stubs[j].addr;
        else {
            void *dest = codegen_exit_dest(stub->route, stub->add);

            next[i]  = first[h];
            first[h] = i;
            codegen_alloc(block, 4);
            stub->addr = &block_write_data[block_pos];
            codegen_reg_lazy_stores(block, stub->list);
            if (dest)
                host_loong64_jump(block, (uintptr_t) dest);
            else {
                codegen_alloc(block, EXIT_ARM_SIZE);
                codegen_exit_arm(block, stub->add, stub->route);
            }
        }
        host_loong64_branch_set_offset(stub->patch, stub->addr);
    }
    nr_lazy_stubs = 0;
}

static void
codegen_exit_branch_ne_add(codeblock_t *block, int add, int reg, void *route)
{
    void     *dest = codegen_exit_dest(route, add);
    uint32_t *skip;

    if (codegen_lazy_site && codegen_lazy_site->nr) {
        codegen_lazy_exit(add, host_loong64_BNE_(block, reg, REG_ZERO), route);
        return;
    }
    if (dest) {
        host_loong64_branch_reg_ne(block, reg, REG_ZERO, dest);
        return;
    }
    codegen_alloc(block, EXIT_ARM_SIZE);
    skip = host_loong64_BEQ_(block, reg, REG_ZERO);
    codegen_exit_arm(block, add, route);
    host_loong64_branch_set_offset(skip, &block_write_data[block_pos]);
}

static void
codegen_exit_branch_ne(codeblock_t *block, uop_t *uop, int reg, void *route)
{
    codegen_exit_branch_ne_add(block, uop->imm_data2, reg, route);
}

static void
codegen_exit_branch_eq_add(codeblock_t *block, int add, int reg, void *route)
{
    void     *dest = codegen_exit_dest(route, add);
    uint32_t *skip;

    if (codegen_lazy_site && codegen_lazy_site->nr) {
        codegen_lazy_exit(add, host_loong64_BEQ_(block, reg, REG_ZERO), route);
        return;
    }
    if (dest) {
        host_loong64_branch_reg_eq(block, reg, REG_ZERO, dest);
        return;
    }
    codegen_alloc(block, EXIT_ARM_SIZE);
    skip = host_loong64_BNE_(block, reg, REG_ZERO);
    codegen_exit_arm(block, add, route);
    host_loong64_branch_set_offset(skip, &block_write_data[block_pos]);
}

static void
codegen_exit_branch_eq(codeblock_t *block, uop_t *uop, int reg, void *route)
{
    codegen_exit_branch_eq_add(block, uop->imm_data2, reg, route);
}

static int
codegen_CALL_INSTRUCTION_FUNC(codeblock_t *block, uop_t *uop)
{
    host_loong64_mov_imm(block, REG_ARG0, uop->imm_data);
    host_loong64_call(block, uop->p);
    codegen_exit_branch_ne(block, uop, REG_A0, codegen_exit_rout);

    return 0;
}

/*Leave the block for an SMI raised by a MediaGX trapped write, with pc set
  after it (from uop->imm_data for UOP_SMI_EXIT_IMM).*/
static int
codegen_SMI_EXIT_IMM(codeblock_t *block, uop_t *uop)
{
    void     *dest = codegen_exit_dest(codegen_exit_rout, uop->imm_data2);
    uint32_t *branch_ptr;

    host_loong64_LDRB_IMM(block, REG_TEMP, REG_CPUSTATE, (int) ((uintptr_t) &cpu_state._smi_line - (uintptr_t) &cpu_state));
    branch_ptr = host_loong64_BEQ_(block, REG_TEMP, REG_ZERO);
    if (uop->type & UOP_TYPE_PARAMS_IMM) {
        host_loong64_mov_imm_w(block, REG_TEMP, (uint32_t) uop->imm_data);
        host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (int) ((uintptr_t) &cpu_state.pc - (uintptr_t) &cpu_state));
    }
    if (dest)
        host_loong64_B(block, dest);
    else
        codegen_exit_arm(block, uop->imm_data2, codegen_exit_rout);
    host_loong64_branch_set_offset(branch_ptr, &block_write_data[block_pos]);

    return 0;
}

static int
codegen_CMP_IMM_JZ(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        /*32-bit equality with no flags reg: canonicalise both sides to
          sign-extended 32-bit form, then xor and test for zero. The
          canonicalisation is required because 32-bit values may be held
          zero-extended (loads) or sign-extended (.w ops).*/
        host_loong64_MOV_W(block, REG_TEMP, src_reg);
        host_loong64_mov_imm_w(block, REG_TEMP2, (uint32_t) uop->imm_data);
        host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    } else
        fatal("CMP_IMM_JZ %02x\n", uop->src_reg_a_real);
    codegen_exit_branch_eq(block, uop, REG_TEMP, uop->p);

    return 0;
}

static int
codegen_JMP(codeblock_t *block, uop_t *uop)
{
    void *dest;

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*An unconditional jump out of the block is an ordinary hand-off (UOP_JMP
      writes registers back), so it can link like the block's end. Fault
      paths reach codegen_exit_rout by conditional branches instead.*/
    if (codegen_block_link && (uop->p == codegen_exit_rout)) {
        if (uop->imm_data2)
            codegen_exit_add(block, uop->imm_data2);
        codegen_link_exit(block);
        return 0;
    }
#    endif
    dest = codegen_exit_dest(uop->p, uop->imm_data2);
    if (!dest) {
        codegen_exit_add(block, uop->imm_data2);
        dest = uop->p;
    }
    host_loong64_jump(block, (uintptr_t) dest);

    return 0;
}

static int
codegen_JMP_DEST(codeblock_t *block, uop_t *uop)
{
    uop->p = host_loong64_B_(block);

    return 0;
}

/*Compare helpers - LA64 has no flags register, so every conditional uop
  canonicalises its operands (32-bit values may be held zero-extended or
  sign-extended) and materialises the condition in a register before
  branching.*/

/*Both operands sign-extended to the uop's width (ext.w.b/h do the 8/16-bit
  forms in one instruction); returns the two registers for blt/bge-family
  compares. The signedness of the 64-bit compare then matches the width.*/
static void
cmp_sext_pair(codeblock_t *block, int size_a, int size_b, int src_a, int src_b, int *ra, int *rb)
{
    if (size_a != size_b)
        fatal("cmp_sext_pair - size mismatch\n");
    if (REG_IS_L(size_a)) {
        host_loong64_MOV_W(block, REG_TEMP, src_a);
        host_loong64_MOV_W(block, REG_TEMP2, src_b);
    } else if (REG_IS_W(size_a)) {
        host_loong64_SEXT_H(block, REG_TEMP, src_a);
        host_loong64_SEXT_H(block, REG_TEMP2, src_b);
    } else if (REG_IS_B(size_a)) {
        host_loong64_SEXT_B(block, REG_TEMP, src_a);
        host_loong64_SEXT_B(block, REG_TEMP2, src_b);
    } else
        fatal("cmp_sext_pair - bad size\n");
    *ra = REG_TEMP;
    *rb = REG_TEMP2;
}

/*Both operands zero-extended to the uop's width (unsigned compares).*/
static void
cmp_zext_pair(codeblock_t *block, int size_a, int size_b, int src_a, int src_b, int *ra, int *rb)
{
    if (size_a != size_b)
        fatal("cmp_zext_pair - size mismatch\n");
    if (REG_IS_L(size_a)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_a, 0, 32);
        host_loong64_UBFX_D(block, REG_TEMP2, src_b, 0, 32);
    } else if (REG_IS_W(size_a)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_a, 0, 16);
        host_loong64_UBFX_D(block, REG_TEMP2, src_b, 0, 16);
    } else if (REG_IS_B(size_a)) {
        host_loong64_ANDI(block, REG_TEMP, src_a, 0xff);
        host_loong64_ANDI(block, REG_TEMP2, src_b, 0xff);
    } else
        fatal("cmp_zext_pair - bad size\n");
    *ra = REG_TEMP;
    *rb = REG_TEMP2;
}

/*Register holding 0 iff the low fields of src_a and src_b are equal
  (xor + zero-extend, so mixed zext/sext upper bits cannot leak).*/
static int
cmp_equal_reg(codeblock_t *block, int size_a, int size_b, int src_a, int src_b)
{
    if (size_a != size_b)
        fatal("cmp_equal_reg - size mismatch\n");
    host_loong64_XOR_REG(block, REG_TEMP, src_a, src_b);
    if (REG_IS_L(size_a))
        host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 0, 32);
    else if (REG_IS_W(size_a))
        host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 0, 16);
    else if (REG_IS_B(size_a))
        host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 0, 8);
    else
        fatal("cmp_equal_reg - bad size\n");
    return REG_TEMP;
}

/*Register whose sign bit is set iff (int-size)a - (int-size)b overflows
  (x86 CMP's OF). Operands are canonicalised to the width's signed form
  first, so the 64-bit difference is exact and the algebra is
  width-independent.*/
static int
cmp_overflow_reg(codeblock_t *block, int size_a, int size_b, int src_a, int src_b)
{
    int ra, rb;
    int width = REG_IS_L(size_a) ? 32 : (REG_IS_W(size_a) ? 16 : 8);

    cmp_sext_pair(block, size_a, size_b, src_a, src_b, &ra, &rb);
    host_loong64_SUBX_REG(block, REG_TEMP3, ra, rb);
    host_loong64_XOR_REG(block, rb, ra, rb);
    host_loong64_XOR_REG(block, ra, ra, REG_TEMP3);
    /*The algebra leaves the overflow sign at bit (width - 1) - the
      sign-extended inputs make the 64-bit difference exact, so its
      bit (width - 1) is the overflow of the width's arithmetic, but
      the branch templates test bit 63. Move the flag up first.*/
    host_loong64_AND_REG(block, REG_TEMP, ra, rb);
    if (width != 64)
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 64 - width);
    return REG_TEMP;
}

/*Sets LBT4 EFLAGS for (width)src_a - (width)src_b when loong64_has_lbt_x86.*/
static void
cmp_x86sub_lbt(codeblock_t *block, int size_a, int size_b, int src_a, int src_b)
{
    if (size_a != size_b)
        fatal("cmp_x86sub_lbt - size mismatch\n");
    if (REG_IS_L(size_a))
        host_loong64_X86SUB_W(block, src_a, src_b);
    else if (REG_IS_W(size_a))
        host_loong64_X86SUB_H(block, src_a, src_b);
    else if (REG_IS_B(size_a))
        host_loong64_X86SUB_B(block, src_a, src_b);
    else
        fatal("cmp_x86sub_lbt - bad size\n");
}

/*The dividend is src_reg_a, and src_reg_b above it at 32 bits. The word divides
  want both operands sign-extended, so all are done in 64 bits*/
static int
codegen_div_common(codeblock_t *block, uop_t *uop, int is_signed)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int lo_reg     = HOST_REG_GET(uop->src_reg_a_real);
    int hi_reg     = HOST_REG_GET(uop->src_reg_b_real);
    int den_reg    = HOST_REG_GET(uop->src_reg_c_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int src_size_c = IREG_GET_SIZE(uop->src_reg_c_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size_a) || !REG_IS_L(src_size_b) || !REG_IS_L(src_size_c))
        fatal("DIV %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    if (is_signed)
        host_loong64_MOV_W(block, REG_TEMP, lo_reg);
    else
        host_loong64_UBFX_D(block, REG_TEMP, lo_reg, 0, 32);
    if (uop->imm_data == 32)
        host_loong64_BFI_D(block, REG_TEMP, hi_reg, 32, 32);
    if (is_signed) {
        host_loong64_MOV_W(block, REG_TEMP2, den_reg);
        host_loong64_DIV_D(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    } else {
        host_loong64_UBFX_D(block, REG_TEMP2, den_reg, 0, 32);
        host_loong64_DIV_DU(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    }
    host_loong64_MOV_W(block, dest_reg, REG_TEMP);

    return 0;
}
static int
codegen_UDIV(codeblock_t *block, uop_t *uop)
{
    return codegen_div_common(block, uop, 0);
}
static int
codegen_SDIV(codeblock_t *block, uop_t *uop)
{
    return codegen_div_common(block, uop, 1);
}

/*|dividend| >> (size - 1) < |divisor|, in 64 bits*/
static int
codegen_SDIV_FITS(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int lo_reg     = HOST_REG_GET(uop->src_reg_a_real);
    int hi_reg     = HOST_REG_GET(uop->src_reg_b_real);
    int den_reg    = HOST_REG_GET(uop->src_reg_c_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int src_size_c = IREG_GET_SIZE(uop->src_reg_c_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size_a) || !REG_IS_L(src_size_b) || !REG_IS_L(src_size_c))
        fatal("SDIV_FITS %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    /*|x| = (x ^ (x >> 63)) - (x >> 63)*/
    host_loong64_MOV_W(block, REG_TEMP, lo_reg);
    if (uop->imm_data == 32)
        host_loong64_BFI_D(block, REG_TEMP, hi_reg, 32, 32);
    host_loong64_SAR_D_IMM(block, REG_TEMP2, REG_TEMP, 63);
    host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    host_loong64_SUBX_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, uop->imm_data - 1);
    host_loong64_MOV_W(block, REG_TEMP2, den_reg);
    host_loong64_SAR_D_IMM(block, REG_TEMP3, REG_TEMP2, 63);
    host_loong64_XOR_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP3);
    host_loong64_SUBX_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP3);
    host_loong64_SLTU(block, dest_reg, REG_TEMP, REG_TEMP2);

    return 0;
}

/*A zero, or the integer bit with the exponent in 15361 to 17405*/
static int
codegen_F80_FITS(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int mant_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int exp_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int mant_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int exp_size  = IREG_GET_SIZE(uop->src_reg_b_real);

    if (!REG_IS_L(dest_size) || !REG_IS_Q(mant_size) || !REG_IS_W(exp_size))
        fatal("F80_FITS %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    host_loong64_MOVFR2GR_D(block, REG_TEMP, mant_reg);
    host_loong64_UBFX_D(block, REG_TEMP3, exp_reg, 0, 15);
    /*The sources are read: dest_reg, which can be exp_reg, from here on*/
    host_loong64_OR_REG(block, dest_reg, REG_TEMP, REG_TEMP3);
    host_loong64_SLTUI(block, dest_reg, dest_reg, 1);
    host_loong64_mov_imm(block, REG_TEMP2, 15361);
    host_loong64_SUBX_REG(block, REG_TEMP3, REG_TEMP3, REG_TEMP2);
    host_loong64_SLTUI(block, REG_TEMP3, REG_TEMP3, 2045);
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 63);
    host_loong64_AND_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
    host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP);

    return 0;
}

/*The fraction's 63 bits rounded to 52 by adding 0x3ff and the bit that will be
  the lowest: a carry out of them goes into the exponent, added in above*/
static int
codegen_F80_TO_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int mant_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int exp_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int mant_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int exp_size  = IREG_GET_SIZE(uop->src_reg_b_real);

    if (!REG_IS_D(dest_size) || !REG_IS_Q(mant_size) || !REG_IS_W(exp_size))
        fatal("F80_TO_DOUBLE %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    host_loong64_MOVFR2GR_D(block, REG_TEMP, mant_reg);
    host_loong64_UBFX_D(block, REG_TEMP2, REG_TEMP, 11, 1);
    host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 0, 63);
    host_loong64_ADDX_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    host_loong64_ADDI_D(block, REG_TEMP, REG_TEMP, 0x3ff);
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 11);
    host_loong64_UBFX_D(block, REG_TEMP3, exp_reg, 0, 15);
    host_loong64_mov_imm(block, REG_TEMP2, 15360);
    host_loong64_SUBX_REG(block, REG_TEMP2, REG_TEMP3, REG_TEMP2);
    host_loong64_MASKEQZ(block, REG_TEMP2, REG_TEMP2, REG_TEMP3); /*a zero's is 0*/
    host_loong64_UBFX_D(block, REG_TEMP3, exp_reg, 15, 1);
    host_loong64_BFI_D(block, REG_TEMP2, REG_TEMP3, 11, 1);
    host_loong64_SHL_D_IMM(block, REG_TEMP2, REG_TEMP2, 52);
    host_loong64_ADDX_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    host_loong64_MOVGR2FR_D(block, dest_reg, REG_TEMP);

    return 0;
}

/*The exponent less 1, with 0 in its place for a zero, is below 2046*/
static int
codegen_DOUBLE_NORMAL(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (!REG_IS_L(dest_size) || !REG_IS_D(src_size))
        fatal("DOUBLE_NORMAL %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    host_loong64_MOVFR2GR_D(block, REG_TEMP, src_reg);
    host_loong64_UBFX_D(block, REG_TEMP2, REG_TEMP, 52, 11);
    host_loong64_ADDI_D(block, REG_TEMP2, REG_TEMP2, -1);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 1);
    host_loong64_MASKEQZ(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
    host_loong64_SLTUI(block, dest_reg, REG_TEMP2, 2046);

    return 0;
}

static int
codegen_F80_MANT(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (!REG_IS_Q(dest_size) || !REG_IS_D(src_size))
        fatal("F80_MANT %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    /*The integer bit, clear for a zero, then the fraction below it*/
    host_loong64_MOVFR2GR_D(block, REG_TEMP, src_reg);
    host_loong64_SHL_D_IMM(block, REG_TEMP2, REG_TEMP, 1);
    host_loong64_SLTU(block, REG_TEMP2, REG_ZERO, REG_TEMP2);
    host_loong64_BFI_D(block, REG_TEMP, REG_TEMP2, 52, 12);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 11);
    host_loong64_MOVGR2FR_D(block, dest_reg, REG_TEMP);

    return 0;
}

static int
codegen_F80_EXP(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (!REG_IS_W(dest_size) || !REG_IS_D(src_size))
        fatal("F80_EXP %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    host_loong64_MOVFR2GR_D(block, REG_TEMP, src_reg);
    host_loong64_UBFX_D(block, REG_TEMP2, REG_TEMP, 52, 11);
    host_loong64_mov_imm(block, REG_TEMP3, 15360);
    host_loong64_ADDX_REG(block, REG_TEMP3, REG_TEMP3, REG_TEMP2);
    host_loong64_MASKEQZ(block, REG_TEMP3, REG_TEMP3, REG_TEMP2);
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 63);
    host_loong64_BFI_D(block, REG_TEMP3, REG_TEMP, 15, 1);
    host_loong64_BFI_W(block, dest_reg, REG_TEMP3, 0, 16);

    return 0;
}

static int
codegen_SELECT(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_reg_c  = HOST_REG_GET(uop->src_reg_c_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int src_size_c = IREG_GET_SIZE(uop->src_reg_c_real);

    if (!REG_IS_L(src_size_a) || (src_size_b != dest_size) || (src_size_c != dest_size))
        fatal("SELECT %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    if (REG_IS_L(dest_size)) {
        host_loong64_MASKEQZ(block, REG_TEMP, src_reg_b, src_reg_a);
        host_loong64_MASKNEZ(block, REG_TEMP2, src_reg_c, src_reg_a);
        host_loong64_OR_REG(block, dest_reg, REG_TEMP, REG_TEMP2);
    } else if (REG_IS_D(dest_size) || REG_IS_Q(dest_size)) {
        host_loong64_MOVGR2CF(block, 0, src_reg_a);
        host_loong64_FSEL(block, dest_reg, src_reg_c, src_reg_b, 0);
    } else
        fatal("SELECT %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    return 0;
}

static int
codegen_CMP_IMM_JNZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_loong64_MOV_W(block, REG_TEMP, src_reg);
        host_loong64_mov_imm_w(block, REG_TEMP2, (uint32_t) uop->imm_data);
        host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    } else if (REG_IS_W(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
        host_loong64_mov_imm_w(block, REG_TEMP2, (uint32_t) uop->imm_data);
        host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    } else
        fatal("CMP_IMM_JNZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);

    return 0;
}
static int
codegen_CMP_IMM_JZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_loong64_MOV_W(block, REG_TEMP, src_reg);
        host_loong64_mov_imm_w(block, REG_TEMP2, (uint32_t) uop->imm_data);
        host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    } else if (REG_IS_W(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
        host_loong64_mov_imm_w(block, REG_TEMP2, (uint32_t) uop->imm_data);
        host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    } else
        fatal("CMP_IMM_JZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_loong64_BEQ_(block, REG_TEMP, REG_ZERO);

    return 0;
}

static int
codegen_TEST_IMM_JZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size) || REG_IS_W(src_size)) {
        uint64_t mask = REG_IS_W(src_size) ? ((uint64_t) uop->imm_data & 0xffff) : (uint64_t) (uint32_t) uop->imm_data;

        host_loong64_AND_IMM(block, REG_TEMP, src_reg, mask);
    } else
        fatal("TEST_IMM_JZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_loong64_BEQ_(block, REG_TEMP, REG_ZERO);

    return 0;
}

static int
codegen_CMP_JB(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg_a, 0, 32);
        host_loong64_UBFX_D(block, REG_TEMP2, src_reg_b, 0, 32);
        host_loong64_SLTU(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    } else
        fatal("CMP_JB %02x\n", uop->src_reg_a_real);
    codegen_exit_branch_ne(block, uop, REG_TEMP, uop->p);

    return 0;
}
static int
codegen_CMP_JNBE(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg_a, 0, 32);
        host_loong64_UBFX_D(block, REG_TEMP2, src_reg_b, 0, 32);
        host_loong64_SLTU(block, REG_TEMP, REG_TEMP2, REG_TEMP);
    } else
        fatal("CMP_JNBE %02x\n", uop->src_reg_a_real);
    codegen_exit_branch_ne(block, uop, REG_TEMP, uop->p);

    return 0;
}

static int
codegen_CMP_JNWITHIN(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int lo_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int hi_reg   = HOST_REG_GET(uop->src_reg_c_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int lo_size  = IREG_GET_SIZE(uop->src_reg_b_real);
    int hi_size  = IREG_GET_SIZE(uop->src_reg_c_real);

    if (REG_IS_L(src_size) && REG_IS_L(lo_size) && REG_IS_L(hi_size)) {
        /*Fault if (uint32_t)src < (uint32_t)lo || (uint32_t)(src + imm) > (uint32_t)hi.*/
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 32);
        host_loong64_UBFX_D(block, REG_TEMP2, lo_reg, 0, 32);
        host_loong64_SLTU(block, REG_TEMP3, REG_TEMP, REG_TEMP2);
        if (uop->imm_data) {
            host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, (uint32_t) uop->imm_data);
            host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 0, 32);
        }
        host_loong64_UBFX_D(block, REG_TEMP2, hi_reg, 0, 32);
        host_loong64_SLTU(block, REG_TEMP, REG_TEMP2, REG_TEMP);
        host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
    } else
        fatal("CMP_JNWITHIN %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    codegen_exit_branch_ne(block, uop, REG_TEMP, uop->p);

    return 0;
}

static int
codegen_CMN_IMM_JC(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        /*Zero-extend both 32-bit operands into 64 bits; bit 32 is the 32-bit carry.*/
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 32);
        host_loong64_ADDX_IMM(block, REG_TEMP, REG_TEMP, (uint64_t) (uint32_t) uop->imm_data);
        host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 32);
    } else
        fatal("CMN_IMM_JC %02x\n", uop->src_reg_a_real);

    codegen_exit_branch_ne(block, uop, REG_TEMP, uop->p);

    return 0;
}

static int
codegen_CMP_JNWITHIN_TOP(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int lo_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int lo_size  = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size) && REG_IS_L(lo_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 32);
        host_loong64_UBFX_D(block, REG_TEMP2, lo_reg, 0, 32);
        host_loong64_SLTU(block, REG_TEMP3, REG_TEMP, REG_TEMP2);
        host_loong64_ADDX_IMM(block, REG_TEMP, REG_TEMP, (uint64_t) (uint32_t) uop->imm_data);
        host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 32);
        host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
    } else
        fatal("CMP_JNWITHIN_TOP %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);

    codegen_exit_branch_ne(block, uop, REG_TEMP, uop->p);

    return 0;
}

static int
codegen_FCMP_JWITHIN_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int lo_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int hi_reg   = HOST_REG_GET(uop->src_reg_c_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int lo_size  = IREG_GET_SIZE(uop->src_reg_b_real);
    int hi_size  = IREG_GET_SIZE(uop->src_reg_c_real);

    if (REG_IS_D(src_size) && REG_IS_D(lo_size) && REG_IS_D(hi_size)) {
        /*Jump iff lo < src && src < hi (quiet clt returns 0 if any operand is NaN).*/
        host_loong64_FCMP_D(block, 0, lo_reg, src_reg, 2);
        host_loong64_FCMP_D(block, 1, src_reg, hi_reg, 2);
        host_loong64_MOVCF2GR(block, REG_TEMP, 0);
        host_loong64_MOVCF2GR(block, REG_TEMP2, 1);
        host_loong64_AND_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    } else
        fatal("FCMP_JWITHIN_DEST %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    uop->p = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);

    return 0;
}

/*The exponent window of x87_divide_fast, 553 <= e <= 1493 for both operands,
  a memory operand of the single kind held to the single's normal range
  (e >= 897); a quotient with a zero fraction (power of two) goes slow too.*/
static int
codegen_FDIV_JSLOW_DEST(codeblock_t *block, uop_t *uop)
{
    int num_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int den_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int q_reg    = HOST_REG_GET(uop->src_reg_c_real);
    int num_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int den_size = IREG_GET_SIZE(uop->src_reg_b_real);
    int q_size   = IREG_GET_SIZE(uop->src_reg_c_real);
    int kind     = (uop->imm_data >> 11) & 3;
    int lo_num   = ((uop->imm_data & 0x200) && (kind == 1)) ? 897 : 553;
    int lo_den   = ((uop->imm_data & 0x400) && (kind == 1)) ? 897 : 553;

    if (!(REG_IS_D(num_size) && REG_IS_D(den_size) && REG_IS_D(q_size)))
        fatal("FDIV_JSLOW_DEST %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    /*num exponent outside [lo_num, 1493]*/
    host_loong64_MOVFR2GR_D(block, REG_TEMP, num_reg);
    host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 52, 11);
    host_loong64_ADDI_D(block, REG_TEMP, REG_TEMP, -lo_num);
    host_loong64_ORI(block, REG_TEMP2, REG_ZERO, 1493 - lo_num);
    host_loong64_SLTU(block, REG_TEMP3, REG_TEMP2, REG_TEMP);

    /*den exponent outside [lo_den, 1493]*/
    host_loong64_MOVFR2GR_D(block, REG_TEMP, den_reg);
    host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 52, 11);
    host_loong64_ADDI_D(block, REG_TEMP, REG_TEMP, -lo_den);
    host_loong64_ORI(block, REG_TEMP2, REG_ZERO, 1493 - lo_den);
    host_loong64_SLTU(block, REG_TEMP, REG_TEMP2, REG_TEMP);
    host_loong64_OR_REG(block, REG_TEMP3, REG_TEMP3, REG_TEMP);

    /*quotient fraction [51:0] == 0 (power of two)*/
    host_loong64_MOVFR2GR_D(block, REG_TEMP, q_reg);
    host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 0, 52);
    host_loong64_SLTUI(block, REG_TEMP, REG_TEMP, 1);
    host_loong64_OR_REG(block, REG_TEMP3, REG_TEMP3, REG_TEMP);

    uop->p = host_loong64_BNE_(block, REG_TEMP3, REG_ZERO);

    return 0;
}

/*Status bits of a divide finished from the host quotient (x87_divide_fast):
  r = num - q * den is exact inside the window; PE is r != 0 and C1 is r and
  num of opposite signs. At 24-bit PC, midpoints with r != 0 and non-normal
  singles fall back to the software divide; otherwise if (double)(float)q != q
  the flags reflect that single rounding. At 64-bit PC they are the rounding's
  to that precision, from the distance to the exact quotient in its units: one
  of 1024 or more, or too near a tie or a value of the format, falls back.
  Unmasked PE falls back as well.*/
static int
codegen_FDIV_FLAGS_JSLOW_DEST(codeblock_t *block, uop_t *uop)
{
    int       dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int       q_reg     = HOST_REG_GET(uop->src_reg_a_real);
    int       num_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int       den_reg   = HOST_REG_GET(uop->src_reg_c_real);
    int       dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int       q_size    = IREG_GET_SIZE(uop->src_reg_a_real);
    int       num_size  = IREG_GET_SIZE(uop->src_reg_b_real);
    int       den_size  = IREG_GET_SIZE(uop->src_reg_c_real);
    int       pc24      = uop->imm_data & 0x2000;
    int       pc64      = uop->imm_data & 0x40000;
    uint32_t *fail_mid  = NULL;
    uint32_t *fail_sub  = NULL;
    uint32_t *fail_big  = NULL;
    uint32_t *fail_near = NULL;
    uint32_t *fail_pe;
    uint32_t *same;
    uint32_t *ok;

    if (!(REG_IS_L(dest_size) && REG_IS_D(q_size) && REG_IS_D(num_size) && REG_IS_D(den_size)))
        fatal("FDIV_FLAGS_JSLOW_DEST %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    /*r = num - q * den (single rounding via fnmsub.d).*/
    host_loong64_FNMSUB_D(block, REG_V_TEMP, q_reg, den_reg, num_reg);
    host_loong64_MOVFR2GR_D(block, REG_TEMP3, REG_V_TEMP);
    if (pc64) {
        /*r == 0: exact, no flags*/
        host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP3, 1);
        host_loong64_MOV_REG(block, dest_reg, REG_ZERO);
        same = host_loong64_BEQ_(block, REG_TEMP3, REG_ZERO);
        /*t = (r / den) * 2^(1086 - q's biased exponent): x - q in units of the
          64-bit grid. V_TEMP2 = n, t to an integer, and V_TEMP = t - n*/
        host_loong64_FDIV_D(block, REG_V_TEMP, REG_V_TEMP, den_reg);
        host_loong64_MOVFR2GR_D(block, REG_TEMP, q_reg);
        host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 52, 11);
        host_loong64_mov_imm(block, REG_TEMP2, 2109);
        host_loong64_SUBX_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
        host_loong64_SHL_D_IMM(block, REG_TEMP2, REG_TEMP2, 52);
        host_loong64_MOVGR2FR_D(block, REG_V_TEMP2, REG_TEMP2);
        host_loong64_FMUL_D(block, REG_V_TEMP, REG_V_TEMP, REG_V_TEMP2);
        host_loong64_FTINTRNE_L_D(block, REG_V_TEMP2, REG_V_TEMP);
        host_loong64_FFINT_D_L(block, REG_V_TEMP2, REG_V_TEMP2);
        host_loong64_FSUB_D(block, REG_V_TEMP, REG_V_TEMP, REG_V_TEMP2);
        /*|n| >= 1024, or |t - n| below 2^-20 or above 0.5 - 2^-20, by their
          upper halves*/
        host_loong64_MOVFR2GR_D(block, REG_TEMP, REG_V_TEMP2);
        host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 32, 31);
        host_loong64_mov_imm(block, REG_TEMP2, 0x40900000);
        fail_big = host_loong64_BGEU_(block, REG_TEMP, REG_TEMP2);
        host_loong64_MOVFR2GR_D(block, REG_TEMP3, REG_V_TEMP);
        host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP3, 32, 31);
        host_loong64_mov_imm(block, REG_TEMP2, 0x3eb00000);
        host_loong64_SUBX_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_loong64_mov_imm(block, REG_TEMP2, 0x3fdffffc - 0x3eb00000);
        fail_near = host_loong64_BGEU_(block, REG_TEMP, REG_TEMP2);
        /*C1: t - n and q of opposite signs*/
        host_loong64_MOVFR2GR_D(block, REG_TEMP, q_reg);
        host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
        host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 63);
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 9);
        host_loong64_ORI(block, dest_reg, REG_TEMP, FPU_SW_Precision);
        host_loong64_branch_set_offset(same, &block_write_data[block_pos]);
        goto check_pe;
    }
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP3, 63);
    host_loong64_MOVFR2GR_D(block, REG_TEMP2, num_reg);
    host_loong64_SHR_D_IMM(block, REG_TEMP2, REG_TEMP2, 63);
    host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 9);
    host_loong64_ORI(block, REG_TEMP, REG_TEMP, FPU_SW_Precision);
    /*Finite double r is +-0.0 iff (r_bits << 1) == 0.*/
    host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP3, 1);
    host_loong64_MASKEQZ(block, dest_reg, REG_TEMP, REG_TEMP3);

    if (pc24) {
        /*Single-precision midpoint with r != 0 -> slow path.*/
        host_loong64_MOVFR2GR_S(block, REG_TEMP, q_reg);
        host_loong64_AND_IMM(block, REG_TEMP, REG_TEMP, 0x1fffffff);
        host_loong64_XOR_IMM(block, REG_TEMP, REG_TEMP, 0x10000000);
        host_loong64_ORI(block, REG_TEMP2, REG_ZERO, 1);
        host_loong64_MASKEQZ(block, REG_TEMP2, REG_TEMP2, REG_TEMP3);
        host_loong64_MASKNEZ(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
        fail_mid = host_loong64_BNE_(block, REG_TEMP2, REG_ZERO);

        /*Non-normal single result (exp == 0 or exp == 255) -> slow path.*/
        host_loong64_FCVT_S_D(block, REG_V_TEMP, q_reg);
        host_loong64_MOVFR2GR_S(block, REG_TEMP, REG_V_TEMP);
        host_loong64_UBFX_D(block, REG_TEMP, REG_TEMP, 23, 8);
        host_loong64_ADDI_D(block, REG_TEMP, REG_TEMP, -1);
        host_loong64_ORI(block, REG_TEMP2, REG_ZERO, 253);
        fail_sub = host_loong64_BLTU_(block, REG_TEMP2, REG_TEMP);

        /*When (double)(float)q != q, report single rounding PE + C1.*/
        host_loong64_FCVT_D_S(block, REG_V_TEMP, REG_V_TEMP);
        host_loong64_FCMP_D(block, 0, REG_V_TEMP, q_reg, 4); /*ceq*/
        same = host_loong64_BCNEZ_(block, 0);
        host_loong64_FCMP_D(block, 0, q_reg, REG_V_TEMP, 2); /*clt: q < s*/
        host_loong64_MOVCF2GR(block, REG_TEMP, 0);
        host_loong64_MOVFR2GR_D(block, REG_TEMP2, q_reg);
        host_loong64_SHR_D_IMM(block, REG_TEMP2, REG_TEMP2, 63);
        host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 9);
        host_loong64_ORI(block, dest_reg, REG_TEMP, FPU_SW_Precision);
        host_loong64_branch_set_offset(same, &block_write_data[block_pos]);
    }

check_pe:
    host_loong64_LDRH_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.npxc - (uintptr_t) &cpu_state);
    host_loong64_XOR_IMM(block, REG_TEMP, REG_TEMP, FPU_SW_Precision);
    host_loong64_AND_REG(block, REG_TEMP, REG_TEMP, dest_reg);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, FPU_SW_Precision);
    fail_pe = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);
    ok      = host_loong64_B_(block);

    if (fail_mid)
        host_loong64_branch_set_offset(fail_mid, &block_write_data[block_pos]);
    if (fail_sub)
        host_loong64_branch_set_offset(fail_sub, &block_write_data[block_pos]);
    if (fail_big)
        host_loong64_branch_set_offset(fail_big, &block_write_data[block_pos]);
    if (fail_near)
        host_loong64_branch_set_offset(fail_near, &block_write_data[block_pos]);
    host_loong64_branch_set_offset(fail_pe, &block_write_data[block_pos]);
    uop->p = host_loong64_B_(block);
    host_loong64_branch_set_offset(ok, &block_write_data[block_pos]);

    return 0;
}

static int
codegen_CMP_JNB_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb;

    cmp_zext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
    uop->p = host_loong64_BGEU_(block, ra, rb);
    return 0;
}
static int
codegen_CMP_JNBE_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb;

    cmp_zext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
    uop->p = host_loong64_BLTU_(block, rb, ra);
    return 0;
}
static int
codegen_CMP_JNL_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb;

    cmp_sext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
    uop->p = host_loong64_BGE_(block, ra, rb);
    return 0;
}
static int
codegen_CMP_JNLE_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb;

    cmp_sext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
    uop->p = host_loong64_BLT_(block, rb, ra);
    return 0;
}
static int
codegen_CMP_JNO_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int t;

    if (loong64_has_lbt_x86) {
        cmp_x86sub_lbt(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
        host_loong64_SETX86J(block, REG_TEMP, LOONG64_X86J_O);
        uop->p = host_loong64_BEQ_(block, REG_TEMP, REG_ZERO);
        return 0;
    }
    t = cmp_overflow_reg(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
    uop->p = host_loong64_BGE_(block, t, REG_ZERO);
    return 0;
}
static int
codegen_CMP_JNZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int t;

    t = cmp_equal_reg(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
    uop->p = host_loong64_BNE_(block, t, REG_ZERO);
    return 0;
}
static int
codegen_CMP_JB_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb;

    cmp_zext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
    uop->p = host_loong64_BLTU_(block, ra, rb);
    return 0;
}
static int
codegen_CMP_JBE_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb;

    cmp_zext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
    uop->p = host_loong64_BGEU_(block, rb, ra);
    return 0;
}
static int
codegen_CMP_JL_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb;

    cmp_sext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
    uop->p = host_loong64_BLT_(block, ra, rb);
    return 0;
}
static int
codegen_CMP_JLE_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb;

    cmp_sext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
    uop->p = host_loong64_BGE_(block, rb, ra);
    return 0;
}
static int
codegen_CMP_JO_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int t;

    if (loong64_has_lbt_x86) {
        cmp_x86sub_lbt(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
        host_loong64_SETX86J(block, REG_TEMP, LOONG64_X86J_O);
        uop->p = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);
        return 0;
    }
    t = cmp_overflow_reg(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
    uop->p = host_loong64_BLT_(block, t, REG_ZERO);
    return 0;
}
static int
codegen_CMP_JZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int t;

    t = cmp_equal_reg(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
    uop->p = host_loong64_BEQ_(block, t, REG_ZERO);
    return 0;
}

static int
codegen_TEST_JNS_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    /*Move the sign bit to bit 63 and branch on the sign - one shift, no
      mask needed (blt/bge test only bit 63).*/
    if (REG_IS_L(src_size))
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 32);
    else if (REG_IS_W(src_size))
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 48);
    else if (REG_IS_B(src_size))
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 56);
    else
        fatal("TEST_JNS_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_loong64_BGE_(block, REG_TEMP, REG_ZERO);

    return 0;
}
static int
codegen_TEST_JS_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size))
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 32);
    else if (REG_IS_W(src_size))
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 48);
    else if (REG_IS_B(src_size))
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 56);
    else
        fatal("TEST_JS_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_loong64_BLT_(block, REG_TEMP, REG_ZERO);

    return 0;
}

static int
codegen_LOAD_FUNC_ARG0(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_W(src_size)) {
        host_loong64_UBFX_D(block, REG_ARG0, src_reg, 0, 16);
    } else if (REG_IS_L(src_size)) {
        /*A 32-bit argument is passed sign-extended, whatever its type*/
        host_loong64_MOV_W(block, REG_ARG0, src_reg);
    } else
        fatal("codegen_LOAD_FUNC_ARG0 %02x\n", uop->src_reg_a_real);

    return 0;
}
static int
codegen_LOAD_FUNC_ARG1(codeblock_t *block, uop_t *uop)
{
    fatal("codegen_LOAD_FUNC_ARG1 %02x\n", uop->src_reg_a_real);
    return 0;
}
static int
codegen_LOAD_FUNC_ARG2(codeblock_t *block, uop_t *uop)
{
    fatal("codegen_LOAD_FUNC_ARG2 %02x\n", uop->src_reg_a_real);
    return 0;
}
static int
codegen_LOAD_FUNC_ARG3(codeblock_t *block, uop_t *uop)
{
    fatal("codegen_LOAD_FUNC_ARG3 %02x\n", uop->src_reg_a_real);
    return 0;
}

static int
codegen_LOAD_FUNC_ARG0_IMM(codeblock_t *block, uop_t *uop)
{
    host_loong64_MOVX_IMM(block, REG_ARG0, uop->imm_data);

    return 0;
}
static int
codegen_LOAD_FUNC_ARG1_IMM(codeblock_t *block, uop_t *uop)
{
    host_loong64_MOVX_IMM(block, REG_ARG1, uop->imm_data);

    return 0;
}
static int
codegen_LOAD_FUNC_ARG2_IMM(codeblock_t *block, uop_t *uop)
{
    host_loong64_MOVX_IMM(block, REG_ARG2, uop->imm_data);

    return 0;
}
static int
codegen_LOAD_FUNC_ARG3_IMM(codeblock_t *block, uop_t *uop)
{
    host_loong64_MOVX_IMM(block, REG_ARG3, uop->imm_data);

    return 0;
}

static int
codegen_LOAD_SEG(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (!REG_IS_W(src_size))
        fatal("LOAD_SEG %02x %p\n", uop->src_reg_a_real, uop->p);

    /*seg_load_cache is populated only on processors following IA load order
      in protected mode outside V86; the routine checks mode again at runtime.*/
    if ((far_load_order == FAR_LOAD_ORDER_IA) && ((block->status & (CPU_STATUS_PMODE | CPU_STATUS_V86)) == CPU_STATUS_PMODE) &&
        ((uop->p == &cpu_state.seg_ds) || (uop->p == &cpu_state.seg_es) || (uop->p == &cpu_state.seg_fs) || (uop->p == &cpu_state.seg_gs) ||
         (uop->p == &cpu_state.seg_ss))) {
        int nr = (uop->p == &cpu_state.seg_ds) ? 0 : (uop->p == &cpu_state.seg_es) ? 1 : (uop->p == &cpu_state.seg_fs) ? 2 : (uop->p == &cpu_state.seg_gs) ? 3 : 4;

        host_loong64_UBFX_D(block, REG_ARG0, src_reg, 0, 16);
        host_loong64_call(block, codegen_load_seg_rout[nr]);
        codegen_exit_branch_ne(block, uop, REG_A0, codegen_exit_rout);
        return 0;
    }

    host_loong64_MOVX_IMM(block, REG_ARG1, (uint64_t) (uintptr_t) uop->p);
    host_loong64_UBFX_D(block, REG_ARG0, src_reg, 0, 16);
    if ((uop->p == &cpu_state.seg_ds) || (uop->p == &cpu_state.seg_es) || (uop->p == &cpu_state.seg_fs) || (uop->p == &cpu_state.seg_gs))
        host_loong64_call(block, (void *) loadseg_pm_fast);
    else
        host_loong64_call(block, (void *) loadseg);
    codegen_exit_branch_ne(block, uop, REG_A0, codegen_exit_rout);

    return 0;
}

enum {
    MEM_INL_B,
    MEM_INL_BH,
    MEM_INL_W,
    MEM_INL_L,
    MEM_INL_Q,
    MEM_INL_SINGLE,
    MEM_INL_DOUBLE
};

static int
mem_inl_size(int kind)
{
    switch (kind) {
        case MEM_INL_B:
        case MEM_INL_BH:
            return 1;
        case MEM_INL_W:
            return 2;
        case MEM_INL_L:
        case MEM_INL_SINGLE:
            return 4;
        default:
            return 8;
    }
}

/*A cold path, emitted after the block (codegen_mem_cold_emit). With more
  accesses in a block than entries, the rest get theirs in place behind a
  branch over it.*/
#    define MEM_COLD_MAX 256

typedef struct mem_cold_t {
    uint32_t            *branch;
    void                *ret;
    void                *rout;
    void                *late;  /*codegen_mem_late_rout, or NULL*/
    int                  is_hi; /*Looked up in the _hi table*/
    codegen_lazy_list_t *lazy;
    int                  add;
    int                  kind;
    int                  store;
    int                  reg; /*Load destination, store source, or -1 for imm*/
    uint32_t             imm;
} mem_cold_t;

static mem_cold_t mem_cold[MEM_COLD_MAX];
static int        nr_mem_cold;

/*GR[reg] = table, via pcalau12i [+ ori] when within +-2 GiB of PC.*/
static void
mem_inl_table(codeblock_t *block, int reg, const uintptr_t *table)
{
    uint8_t *pc;
    int64_t  page_delta;

    codegen_alloc(block, 8);
    pc         = &block_write_data[block_pos];
    page_delta = ((int64_t) ((uintptr_t) table & ~(uintptr_t) 0xfff) -
                  (int64_t) ((uintptr_t) pc & ~(uintptr_t) 0xfff)) >> 12;
    if (page_delta >= -0x80000 && page_delta <= 0x7ffff) {
        host_loong64_PCALAU12I(block, reg, (int32_t) page_delta);
        if ((uintptr_t) table & 0xfff)
            host_loong64_ORI(block, reg, reg, (uint32_t) ((uintptr_t) table & 0xfff));
    } else
        host_loong64_MOVX_IMM(block, reg, (uint64_t) (uintptr_t) table);
}

/*The entry for A0 (zero-extended 32-bit address) from readlookup2 (loads: A1)
  or writelookup2 (stores: A3, page number in A2), in the registers the
  routine expects past its own lookup; and a BEQ_ to the cold path when there
  is no entry (-1) or A0 is not aligned to size. is_hi: use the _hi table.*/
static uint32_t *
mem_inl_lookup(codeblock_t *block, int store, int size, int is_hi)
{
    int page_reg  = store ? REG_A2 : REG_A1;
    int entry_reg = store ? REG_A3 : REG_A1;
    int tbl_reg   = store ? REG_A3 : REG_A2;
    int scr_a     = store ? REG_A4 : REG_A2;
    int scr_b     = store ? REG_A5 : REG_A3;

    host_loong64_SHR_D_IMM(block, page_reg, REG_A0, 12);
    if (is_hi)
        mem_inl_table(block, tbl_reg, store ? writelookup2_hi : readlookup2_hi);
    else
        mem_inl_table(block, tbl_reg, store ? writelookup2 : readlookup2);
    host_loong64_ALSL_D(block, tbl_reg, page_reg, tbl_reg, 3);
    host_loong64_LDRX_IMM(block, entry_reg, tbl_reg, 0);
    host_loong64_ADDI_D(block, scr_a, entry_reg, 1);
    if (size != 1) {
        host_loong64_ANDI(block, scr_b, REG_A0, size - 1);
        host_loong64_MASKNEZ(block, scr_a, scr_a, scr_b);
    }
    return host_loong64_BEQ_(block, scr_a, REG_ZERO);
}

/*A load's result moved where the fast path puts it, from where the routine
  (from_c = 0) or the C function (from_c = 1) leaves it.*/
static void
mem_cold_load_result(codeblock_t *block, const mem_cold_t *cold, int from_c)
{
    switch (cold->kind) {
        case MEM_INL_B:
            host_loong64_BFI_W(block, cold->reg, REG_A0, 0, 8);
            break;
        case MEM_INL_BH:
            host_loong64_BFI_W(block, cold->reg, REG_A0, 8, 8);
            break;
        case MEM_INL_W:
            host_loong64_BFI_W(block, cold->reg, REG_A0, 0, 16);
            break;
        case MEM_INL_L:
            host_loong64_MOV_REG(block, cold->reg, REG_A0);
            break;
        case MEM_INL_SINGLE:
            if (from_c)
                host_loong64_MOVGR2FR_W(block, REG_V_TEMP, REG_A0);
            host_loong64_FCVT_D_S(block, cold->reg, REG_V_TEMP);
            break;
        default:
            if (from_c)
                host_loong64_MOVGR2FR_D(block, cold->reg, REG_A0);
            else
                host_loong64_VMOV_F(block, cold->reg, REG_V_TEMP);
            break;
    }
}

static void
mem_cold_abort_exit(codeblock_t *block, const mem_cold_t *cold)
{
    codegen_lazy_site = cold->lazy;
    codegen_exit_branch_ne_add(block, cold->add, REG_A1, codegen_exit_rout);
    codegen_lazy_site = NULL;
}

/*The store's data where the routine takes it (A1 or REG_V_TEMP).*/
static void
mem_cold_store_data(codeblock_t *block, const mem_cold_t *cold)
{
    switch (cold->kind) {
        case MEM_INL_B:
            if (cold->reg < 0)
                host_loong64_mov_imm_w(block, REG_A1, cold->imm & 0xff);
            else
                host_loong64_ANDI(block, REG_A1, cold->reg, 0xff);
            break;
        case MEM_INL_BH:
            host_loong64_UBFX_D(block, REG_A1, cold->reg, 8, 8);
            break;
        case MEM_INL_W:
            if (cold->reg < 0)
                host_loong64_mov_imm_w(block, REG_A1, cold->imm & 0xffff);
            else
                host_loong64_UBFX_D(block, REG_A1, cold->reg, 0, 16);
            break;
        case MEM_INL_L:
            if (cold->reg < 0)
                host_loong64_mov_imm_w(block, REG_A1, cold->imm);
            else
                host_loong64_MOV_REG(block, REG_A1, cold->reg);
            break;
        case MEM_INL_SINGLE:
            host_loong64_FCVT_S_D(block, REG_V_TEMP, cold->reg);
            break;
        default:
            host_loong64_VMOV_F(block, REG_V_TEMP, cold->reg);
            break;
    }
}

_Static_assert(LOOKUP_HI_FIRST == 16, "mem_cold_low_page shifts address by 16");

/*The branch of an access looked up in a _hi table to where it calls the
  whole routine: its page may have an entry in the full table (or violate
  limit_low). NULL for another access.*/
static uint32_t *
mem_cold_low_page(codeblock_t *block, const mem_cold_t *cold)
{
    if (!cold->is_hi)
        return NULL;
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_A0, 16);
    return host_loong64_BEQ_(block, REG_TEMP, REG_ZERO);
}

/*The two branches come here, where the access calls the routine with its
  limit test, or past the lookup when it makes none.*/
static void
mem_cold_whole(codeblock_t *block, const mem_cold_t *cold, uint32_t *misaligned, uint32_t *low_page)
{
    codegen_alloc(block, 4);
    if (misaligned)
        host_loong64_branch_set_offset(misaligned, &block_write_data[block_pos]);
    if (low_page)
        host_loong64_branch_set_offset(low_page, &block_write_data[block_pos]);
    host_loong64_call(block, cold->late ? cold->late : codegen_mem_routine_entry(cold->rout, 0));
}

static void
mem_cold_body(codeblock_t *block, const mem_cold_t *cold)
{
    if (cold->store)
        mem_cold_store_data(block, cold);
    mem_cold_whole(block, cold, NULL, NULL);
    mem_cold_abort_exit(block, cold);
    if (!cold->store)
        mem_cold_load_result(block, cold, 0);
}

/*A store with no entry for an aligned address goes straight to where the
  routine takes it (tracked store / C path); a misaligned one and one on a
  page the _hi table never holds go to mem_cold_whole; both share the abort
  exit.*/
static void
mem_cold_store(codeblock_t *block, const mem_cold_t *cold)
{
    int       size       = mem_inl_size(cold->kind);
    uint32_t *misaligned = NULL;
    uint32_t *low_page;
    void     *join;

    mem_cold_store_data(block, cold);
    low_page = mem_cold_low_page(block, cold);
    if (size != 1) {
        host_loong64_ANDI(block, REG_TEMP, REG_A0, size - 1);
        misaligned = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);
    }
    host_loong64_call(block, codegen_mem_routine_entry(cold->rout, 1));
    codegen_alloc(block, 4);
    join = &block_write_data[block_pos];
    mem_cold_abort_exit(block, cold);
    host_loong64_jump(block, (uintptr_t) cold->ret);
    if (misaligned || low_page) {
        mem_cold_whole(block, cold, misaligned, low_page);
        host_loong64_jump(block, (uintptr_t) join);
    }
}

/*A load with no entry for an aligned address calls the C function directly;
  a misaligned one and one on a page the _hi table never holds go to
  mem_cold_whole and leave their result in A0 for the shared abort exit and
  move.*/
static void
mem_cold_load(codeblock_t *block, const mem_cold_t *cold)
{
    int       size       = mem_inl_size(cold->kind);
    uint32_t *misaligned = NULL;
    uint32_t *low_page   = mem_cold_low_page(block, cold);
    void     *c_fn;
    void     *join;

    if (size == 1)
        c_fn = (void *) readmembl;
    else if (size == 2)
        c_fn = (void *) readmemwl;
    else if (size == 4)
        c_fn = (void *) readmemll;
    else
        c_fn = (void *) readmemql;
    if (size != 1) {
        host_loong64_ANDI(block, REG_TEMP, REG_A0, size - 1);
        misaligned = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);
    }
    host_loong64_call(block, c_fn);
    codegen_direct_read_8(block, REG_A1, &cpu_state.abrt);
    codegen_alloc(block, 4);
    join = &block_write_data[block_pos];
    mem_cold_abort_exit(block, cold);
    mem_cold_load_result(block, cold, 1);
    host_loong64_jump(block, (uintptr_t) cold->ret);
    if (misaligned || low_page) {
        mem_cold_whole(block, cold, misaligned, low_page);
        if (cold->kind == MEM_INL_SINGLE)
            host_loong64_MOVFR2GR_S(block, REG_A0, REG_V_TEMP);
        else if (size == 8)
            host_loong64_MOVFR2GR_D(block, REG_A0, REG_V_TEMP);
        host_loong64_jump(block, (uintptr_t) join);
    }
}

/*The fast path ends here.*/
static void
mem_cold_add(codeblock_t *block, uop_t *uop, uint32_t *branch, int kind, int store, int reg, uint32_t imm, void *rout)
{
    mem_cold_t  local;
    mem_cold_t *cold = (nr_mem_cold < MEM_COLD_MAX) ? &mem_cold[nr_mem_cold++] : &local;
    uint32_t   *skip;

    cold->branch = branch;
    cold->rout   = rout;
    cold->late   = codegen_mem_late_rout(rout, uop);
    cold->is_hi  = uop->late_limits & LATE_LIMIT_LOW;
    cold->lazy   = codegen_lazy_site;
    cold->add    = uop->imm_data2;
    cold->kind   = kind;
    cold->store  = store;
    cold->reg    = reg;
    cold->imm    = imm;
    if (cold != &local) {
        cold->ret = &block_write_data[block_pos];
        return;
    }
    skip = host_loong64_B_(block);
    codegen_alloc(block, 4);
    host_loong64_branch_set_offset(branch, &block_write_data[block_pos]);
    mem_cold_body(block, cold);
    host_loong64_branch_set_offset(skip, &block_write_data[block_pos]);
}

void
codegen_mem_cold_reset(void)
{
    nr_mem_cold   = 0;
    nr_lazy_stubs = 0;
}

/*After the block's last exit, and before the lazy stubs, which the abort
  exits add to.*/
void
codegen_mem_cold_emit(codeblock_t *block)
{
    for (int c = 0; c < nr_mem_cold; c++) {
        codegen_alloc(block, 4);
        host_loong64_branch_set_offset(mem_cold[c].branch, &block_write_data[block_pos]);
        if (mem_cold[c].store)
            mem_cold_store(block, &mem_cold[c]);
        else
            mem_cold_load(block, &mem_cold[c]);
    }
    nr_mem_cold = 0;
}

static void
codegen_mem_load(codeblock_t *block, uop_t *uop, int kind, int dest_reg, void *rout)
{
    uint32_t *branch = mem_inl_lookup(block, 0, mem_inl_size(kind), uop->late_limits & LATE_LIMIT_LOW);

    switch (kind) {
        case MEM_INL_B:
        case MEM_INL_BH:
            host_loong64_LDRB_REG(block, REG_A2, REG_A1, REG_A0);
            host_loong64_BFI_W(block, dest_reg, REG_A2, (kind == MEM_INL_BH) ? 8 : 0, 8);
            break;
        case MEM_INL_W:
            host_loong64_LDRH_REG(block, REG_A2, REG_A1, REG_A0);
            host_loong64_BFI_W(block, dest_reg, REG_A2, 0, 16);
            break;
        case MEM_INL_L:
            host_loong64_LDR_REG(block, dest_reg, REG_A1, REG_A0);
            break;
        case MEM_INL_SINGLE:
            host_loong64_FLD_S_REG(block, REG_V_TEMP, REG_A1, REG_A0);
            host_loong64_FCVT_D_S(block, dest_reg, REG_V_TEMP);
            break;
        default:
            host_loong64_FLD_D_REG(block, dest_reg, REG_A1, REG_A0);
            break;
    }
    mem_cold_add(block, uop, branch, kind, 0, dest_reg, 0, rout);
}

/*src_reg < 0: store imm.*/
static void
codegen_mem_store(codeblock_t *block, uop_t *uop, int kind, int src_reg, uint32_t imm, void *rout)
{
    uint32_t *branch;
    int       data_reg = src_reg;

    branch = mem_inl_lookup(block, 1, mem_inl_size(kind), uop->late_limits & LATE_LIMIT_LOW);
    if (src_reg < 0) {
        if (imm) {
            host_loong64_mov_imm_w(block, REG_A4, imm);
            data_reg = REG_A4;
        } else
            data_reg = REG_ZERO;
    } else if (kind == MEM_INL_BH) {
        host_loong64_UBFX_D(block, REG_A4, src_reg, 8, 8);
        data_reg = REG_A4;
    }
    switch (kind) {
        case MEM_INL_B:
        case MEM_INL_BH:
            host_loong64_STRB_REG(block, data_reg, REG_A3, REG_A0);
            break;
        case MEM_INL_W:
            host_loong64_STRH_REG(block, data_reg, REG_A3, REG_A0);
            break;
        case MEM_INL_L:
            host_loong64_STR_REG(block, data_reg, REG_A3, REG_A0);
            break;
        case MEM_INL_SINGLE:
            host_loong64_FCVT_S_D(block, REG_V_TEMP, src_reg);
            host_loong64_FST_S_REG(block, REG_V_TEMP, REG_A3, REG_A0);
            break;
        default:
            host_loong64_FST_D_REG(block, src_reg, REG_A3, REG_A0);
            break;
    }
    mem_cold_add(block, uop, branch, kind, 1, src_reg, imm, rout);
}

static int
codegen_MEM_LOAD_ABS(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int seg_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_loong64_ADD_W_IMM(block, REG_A0, seg_reg, (uint32_t) uop->imm_data);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    if (REG_IS_B(dest_size))
        codegen_mem_load(block, uop, MEM_INL_B, dest_reg, codegen_mem_load_byte);
    else if (REG_IS_BH(dest_size))
        codegen_mem_load(block, uop, MEM_INL_BH, dest_reg, codegen_mem_load_byte);
    else if (REG_IS_W(dest_size))
        codegen_mem_load(block, uop, MEM_INL_W, dest_reg, codegen_mem_load_word);
    else if (REG_IS_L(dest_size))
        codegen_mem_load(block, uop, MEM_INL_L, dest_reg, codegen_mem_load_long);
    else
        fatal("MEM_LOAD_ABS - %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MEM_LOAD_REG_EA(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int seg_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    if (uop->imm_data)
        host_loong64_ADD_W_IMM(block, REG_A0, REG_A0, (uint32_t) uop->imm_data);
    if (uop->is_a16)
        host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 16);
    else
        host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    if (REG_IS_W(dest_size))
        host_loong64_call(block, codegen_mem_load_word_ea);
    else if (REG_IS_L(dest_size))
        host_loong64_call(block, codegen_mem_load_long_ea);
    else
        fatal("MEM_LOAD_REG_EA - %02x\n", uop->dest_reg_a_real);
    codegen_exit_branch_ne(block, uop, REG_A1, codegen_exit_rout);
    if (REG_IS_W(dest_size))
        host_loong64_BFI_W(block, dest_reg, REG_A0, 0, 16);
    else
        host_loong64_MOV_REG(block, dest_reg, REG_A0);

    return 0;
}
static int
codegen_MEM_LOAD_REG(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int seg_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    if (uop->imm_data)
        host_loong64_ADD_W_IMM(block, REG_A0, REG_A0, (uint32_t) uop->imm_data);
    if (uop->is_a16)
        host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 16);
    else
        host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    if (REG_IS_B(dest_size))
        codegen_mem_load(block, uop, MEM_INL_B, dest_reg, codegen_mem_load_byte);
    else if (REG_IS_BH(dest_size))
        codegen_mem_load(block, uop, MEM_INL_BH, dest_reg, codegen_mem_load_byte);
    else if (REG_IS_W(dest_size))
        codegen_mem_load(block, uop, MEM_INL_W, dest_reg, codegen_mem_load_word);
    else if (REG_IS_L(dest_size))
        codegen_mem_load(block, uop, MEM_INL_L, dest_reg, codegen_mem_load_long);
    else if (REG_IS_Q(dest_size))
        codegen_mem_load(block, uop, MEM_INL_Q, dest_reg, codegen_mem_load_quad);
    else
        fatal("MEM_LOAD_REG - %02x\n", uop->dest_reg_a_real);

    return 0;
}

static int
codegen_MEM_STORE_ABS(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_b_real);

    host_loong64_ADD_W_IMM(block, REG_A0, seg_reg, (uint32_t) uop->imm_data);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    if (REG_IS_B(src_size))
        codegen_mem_store(block, uop, MEM_INL_B, src_reg, 0, codegen_mem_store_byte);
    else if (REG_IS_BH(src_size))
        codegen_mem_store(block, uop, MEM_INL_BH, src_reg, 0, codegen_mem_store_byte);
    else if (REG_IS_W(src_size))
        codegen_mem_store(block, uop, MEM_INL_W, src_reg, 0, codegen_mem_store_word);
    else if (REG_IS_L(src_size))
        codegen_mem_store(block, uop, MEM_INL_L, src_reg, 0, codegen_mem_store_long);
    else
        fatal("MEM_STORE_ABS - %02x\n", uop->src_reg_b_real);

    return 0;
}
static int
codegen_MEM_STORE_REG(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);
    int src_reg  = HOST_REG_GET(uop->src_reg_c_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_c_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    if (uop->imm_data)
        host_loong64_ADD_W_IMM(block, REG_A0, REG_A0, (uint32_t) uop->imm_data);
    if (uop->is_a16)
        host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 16);
    else
        host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    if (REG_IS_B(src_size))
        codegen_mem_store(block, uop, MEM_INL_B, src_reg, 0, codegen_mem_store_byte);
    else if (REG_IS_BH(src_size))
        codegen_mem_store(block, uop, MEM_INL_BH, src_reg, 0, codegen_mem_store_byte);
    else if (REG_IS_W(src_size))
        codegen_mem_store(block, uop, MEM_INL_W, src_reg, 0, codegen_mem_store_word);
    else if (REG_IS_L(src_size))
        codegen_mem_store(block, uop, MEM_INL_L, src_reg, 0, codegen_mem_store_long);
    else if (REG_IS_Q(src_size))
        codegen_mem_store(block, uop, MEM_INL_Q, src_reg, 0, codegen_mem_store_quad);
    else
        fatal("MEM_STORE_REG - %02x\n", uop->src_reg_c_real);

    return 0;
}

static int
codegen_MEM_STORE_IMM_8(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    codegen_mem_store(block, uop, MEM_INL_B, -1, uop->imm_data, codegen_mem_store_byte);

    return 0;
}
static int
codegen_MEM_STORE_IMM_16(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    codegen_mem_store(block, uop, MEM_INL_W, -1, uop->imm_data, codegen_mem_store_word);

    return 0;
}
static int
codegen_MEM_STORE_IMM_32(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    codegen_mem_store(block, uop, MEM_INL_L, -1, uop->imm_data, codegen_mem_store_long);

    return 0;
}

/*Stores of an immediate through a pointer into cpu_state (handover_walk and
  the seg_cs fast-path fields). The pointer's offset from cpu_state is a
  link-time constant; emit_st_gpr() picks si12/stptr or the extended form.*/
static int
codegen_STORE_PTR_IMM(codeblock_t *block, uop_t *uop)
{
    host_loong64_mov_imm_w(block, REG_TEMP, (uint32_t) uop->imm_data);
    host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (int) ((uintptr_t) uop->p - (uintptr_t) &cpu_state));
    return 0;
}
static int
codegen_STORE_PTR_IMM_8(codeblock_t *block, uop_t *uop)
{
    host_loong64_mov_imm(block, REG_TEMP, uop->imm_data);
    host_loong64_STRB_IMM(block, REG_TEMP, REG_CPUSTATE, (int) ((uintptr_t) uop->p - (uintptr_t) &cpu_state));
    return 0;
}

static int
codegen_MOV(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_MOV_REG(block, dest_reg, src_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_BFI_W(block, dest_reg, src_reg, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_BFI_W(block, dest_reg, src_reg, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_B(src_size)) {
        host_loong64_BFI_W(block, dest_reg, src_reg, 8, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else if (REG_IS_D(dest_size) && REG_IS_D(src_size)) {
        /*x87 ST(i) copy (FLD/FST/FXCH): 64-bit FP<->FP move.*/
        host_loong64_VMOV_F(block, dest_reg, src_reg);
    } else if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        /*ST(i)_i64 mirror and Q temps live in the FP set as well.*/
        host_loong64_VMOV_F(block, dest_reg, src_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_L(src_size)) {
        /*Preserve upper destination bits; only replace the low 16 bits.*/
        host_loong64_BFI_W(block, dest_reg, src_reg, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_L(src_size)) {
        host_loong64_BFI_W(block, dest_reg, src_reg, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_W(src_size)) {
        host_loong64_BFI_W(block, dest_reg, src_reg, 0, 8);
    } else
        fatal("MOV %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_MOV_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_L(dest_size)) {
        host_loong64_mov_imm(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size)) {
        host_loong64_mov_imm_w(block, REG_TEMP, (uint32_t) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size)) {
        host_loong64_ORI(block, REG_TEMP, REG_ZERO, (uint32_t) uop->imm_data & 0xff);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size)) {
        host_loong64_ORI(block, REG_TEMP, REG_ZERO, (uint32_t) uop->imm_data & 0xff);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("MOV_IMM %x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOV_PTR(codeblock_t *block, uop_t *uop)
{
    host_loong64_MOVX_IMM(block, HOST_REG_GET(uop->dest_reg_a_real), (uint64_t) (uintptr_t) uop->p);

    return 0;
}

static int
codegen_MOVSX(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_B(src_size)) {
        host_loong64_SEXT_B(block, dest_reg, src_reg);
    } else if (REG_IS_L(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_SEXT_B(block, dest_reg, REG_TEMP);
    } else if (REG_IS_L(dest_size) && REG_IS_W(src_size)) {
        host_loong64_SEXT_H(block, dest_reg, src_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_B(src_size)) {
        host_loong64_SEXT_B(block, REG_TEMP, src_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_W(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_SEXT_B(block, REG_TEMP, REG_TEMP);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else
        fatal("MOVSX %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_MOVZX(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_L(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 32);
        host_loong64_MOVGR2FR_D(block, dest_reg, REG_TEMP);
    } else if (REG_IS_L(dest_size) && REG_IS_Q(src_size)) {
        host_loong64_MOVFR2GR_S(block, dest_reg, src_reg);
    } else if (REG_IS_L(dest_size) && REG_IS_B(src_size)) {
        host_loong64_ANDI(block, dest_reg, src_reg, 0xff);
    } else if (REG_IS_L(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, dest_reg, src_reg, 8, 8);
    } else if (REG_IS_L(dest_size) && REG_IS_W(src_size)) {
        host_loong64_UBFX_D(block, dest_reg, src_reg, 0, 16);
    } else if (REG_IS_W(dest_size) && REG_IS_B(src_size)) {
        host_loong64_ANDI(block, REG_TEMP, src_reg, 0xff);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_W(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else
        fatal("MOVZX %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

/*Compute a base register holding host pointer p without touching REG_TEMP2 or
  REG_TEMP3: reuse REG_CPUSTATE directly or via si12 addi.d when p is within
  +-2 KiB of cpu_state, otherwise materialise the full 64-bit address.*/
static int
emit_ptr_base(codeblock_t *block, void *p)
{
    intptr_t offset = (intptr_t) ((uintptr_t) p - (uintptr_t) &cpu_state);

    if (offset == 0)
        return REG_CPUSTATE;
    if (offset >= -0x800 && offset <= 0x7ff) {
        host_loong64_ADDI_D(block, REG_TEMP, REG_CPUSTATE, (int32_t) offset);
        return REG_TEMP;
    }
    host_loong64_MOVX_IMM(block, REG_TEMP, (uint64_t) (uintptr_t) p);
    return REG_TEMP;
}

static int
codegen_LOAD_PTR_IDX(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int idx_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int base_reg;

    /*The index register holds a 32-bit byte offset; zero-extend it because
      32-bit operations on LoongArch64 sign-extend into [63:32].*/
    base_reg = emit_ptr_base(block, uop->p);
    host_loong64_UBFX_D(block, REG_TEMP2, idx_reg, 0, 32);
    if ((uop->imm_data == 8) && (REG_IS_Q(dest_size) || REG_IS_D(dest_size)))
        host_loong64_FLD_D_REG(block, dest_reg, base_reg, REG_TEMP2);
    else if ((uop->imm_data == 4) && REG_IS_L(dest_size))
        host_loong64_LDR_REG(block, dest_reg, base_reg, REG_TEMP2);
    else if ((uop->imm_data == 2) && REG_IS_L(dest_size))
        host_loong64_LDRH_REG(block, dest_reg, base_reg, REG_TEMP2);
    else if ((uop->imm_data == 1) && REG_IS_L(dest_size))
        host_loong64_LDRB_REG(block, dest_reg, base_reg, REG_TEMP2);
    else
        fatal("LOAD_PTR_IDX %02x %i\n", uop->dest_reg_a_real, (int) uop->imm_data);

    return 0;
}
static int
codegen_STORE_PTR_IDX(codeblock_t *block, uop_t *uop)
{
    int idx_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_b_real);
    int base_reg;

    base_reg = emit_ptr_base(block, uop->p);
    host_loong64_UBFX_D(block, REG_TEMP2, idx_reg, 0, 32);
    if ((uop->imm_data == 8) && (REG_IS_Q(src_size) || REG_IS_D(src_size)))
        host_loong64_FST_D_REG(block, src_reg, base_reg, REG_TEMP2);
    else if ((uop->imm_data == 4) && REG_IS_L(src_size))
        host_loong64_STR_REG(block, src_reg, base_reg, REG_TEMP2);
    else if ((uop->imm_data == 2) && REG_IS_L(src_size))
        host_loong64_STRH_REG(block, src_reg, base_reg, REG_TEMP2);
    else if ((uop->imm_data == 1) && REG_IS_L(src_size))
        host_loong64_STRB_REG(block, src_reg, base_reg, REG_TEMP2);
    else
        fatal("STORE_PTR_IDX %02x %i\n", uop->src_reg_b_real, (int) uop->imm_data);

    return 0;
}
static int
codegen_STORE_PTR_REG(codeblock_t *block, uop_t *uop)
{
    int      src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int      src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    intptr_t offset   = (intptr_t) ((uintptr_t) uop->p - (uintptr_t) &cpu_state);
    int      base_reg = REG_CPUSTATE;

    /*From cpu_state when a single immediate store reaches it (si12 for all
      sizes, or stptr.w +-32 KiB 4-aligned for size 4), else through the
      direct address.*/
    if (!((offset >= -0x800 && offset <= 0x7ff) ||
          ((uop->imm_data == 4) && !(offset & 3) && (offset >= -0x8000 && offset <= 0x7ffc)))) {
        host_loong64_MOVX_IMM(block, REG_TEMP, (uint64_t) (uintptr_t) uop->p);
        base_reg = REG_TEMP;
        offset   = 0;
    }
    if ((uop->imm_data == 8) && (REG_IS_Q(src_size) || REG_IS_D(src_size)))
        host_loong64_FST_D_IMM(block, src_reg, base_reg, (int) offset);
    else if ((uop->imm_data == 4) && REG_IS_L(src_size))
        host_loong64_STR_W_IMM(block, src_reg, base_reg, (int) offset);
    else if ((uop->imm_data == 2) && REG_IS_L(src_size))
        host_loong64_STRH_IMM(block, src_reg, base_reg, (int) offset);
    else if ((uop->imm_data == 1) && REG_IS_L(src_size))
        host_loong64_STRB_IMM(block, src_reg, base_reg, (int) offset);
    else
        fatal("STORE_PTR_REG %02x %i\n", uop->src_reg_a_real, (int) uop->imm_data);

    return 0;
}
static int
codegen_SWAP_PTR_IDX16(codeblock_t *block, uop_t *uop)
{
    int idx_a    = HOST_REG_GET(uop->src_reg_a_real);
    int idx_b    = HOST_REG_GET(uop->src_reg_b_real);
    int base_reg;

    /*REG_V_TEMP (v0) and REG_V_TEMP2 (v1) hold no IR register
      (codegen_host_fp_reg_list starts at f24).*/
    base_reg = emit_ptr_base(block, uop->p);
    host_loong64_UBFX_D(block, REG_TEMP2, idx_a, 0, 32);
    host_loong64_UBFX_D(block, REG_TEMP3, idx_b, 0, 32);
    host_loong64_VLD_REG(block, REG_V_TEMP, base_reg, REG_TEMP2);
    host_loong64_VLD_REG(block, REG_V_TEMP2, base_reg, REG_TEMP3);
    host_loong64_VST_REG(block, REG_V_TEMP2, base_reg, REG_TEMP2);
    host_loong64_VST_REG(block, REG_V_TEMP, base_reg, REG_TEMP3);

    return 0;
}

static int
codegen_MOV_REG_PTR(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_loong64_MOVX_IMM(block, REG_TEMP, (uint64_t) (uintptr_t) uop->p);
    if (REG_IS_L(dest_size)) {
        host_loong64_LDR_W_IMM(block, dest_reg, REG_TEMP, 0);
    } else if (REG_IS_Q(dest_size) || REG_IS_D(dest_size)) {
        host_loong64_FLD_D_IMM(block, dest_reg, REG_TEMP, 0);
    } else
        fatal("MOV_REG_PTR %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOVZX_REG_PTR_8(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_loong64_MOVX_IMM(block, REG_TEMP, (uint64_t) (uintptr_t) uop->p);
    if (REG_IS_L(dest_size)) {
        host_loong64_LDRB_REG(block, dest_reg, REG_TEMP, REG_ZERO);
    } else if (REG_IS_W(dest_size)) {
        host_loong64_LDRB_REG(block, REG_TEMP, REG_TEMP, REG_ZERO);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size)) {
        host_loong64_LDRB_REG(block, REG_TEMP, REG_TEMP, REG_ZERO);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else
        fatal("MOVZX_REG_PTR_8 %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOVZX_REG_PTR_16(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_loong64_MOVX_IMM(block, REG_TEMP, (uint64_t) (uintptr_t) uop->p);
    if (REG_IS_L(dest_size)) {
        host_loong64_LDRH_REG(block, dest_reg, REG_TEMP, REG_ZERO);
    } else if (REG_IS_W(dest_size)) {
        host_loong64_LDRH_REG(block, REG_TEMP, REG_TEMP, REG_ZERO);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else
        fatal("MOVZX_REG_PTR_16 %02x\n", uop->dest_reg_a_real);

    return 0;
}

static int
codegen_NOP(codeblock_t *block, uop_t *uop)
{
    return 0;
}

#ifdef DEBUG_EXTRA
static int
codegen_LOG_INSTR(codeblock_t *block, uop_t *uop)
{
    /*UOP_LOG_INSTR only exists in DEBUG_EXTRA builds and only logs; the
      interpreter-side logging covers it, so treat it as a barrier-only
      no-op (arm64 does not register it at all).*/
    return 0;
}
#endif

static int
codegen_OR(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_loong64_LSX_3R(block, 0x71268000, dest_reg, src_reg_a, src_reg_b); /* vor.v */
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_loong64_OR_REG(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_loong64_OR_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_ANDI(block, REG_TEMP, src_reg_b, 0xff);
        host_loong64_OR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg_b, 8, 8);
        host_loong64_OR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_ANDI(block, REG_TEMP, src_reg_b, 0xff);
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_OR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg_b, 8, 8);
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_OR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else
        fatal("OR %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_OR_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_OR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size) && dest_reg == src_reg) {
        host_loong64_OR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size) && dest_reg == src_reg) {
        host_loong64_OR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size) && dest_reg == src_reg) {
        host_loong64_OR_IMM(block, dest_reg, src_reg, uop->imm_data << 8);
    } else
        fatal("OR_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_SUB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_loong64_SUB_W_REG(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_loong64_SUB_W_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_loong64_SUB_W_REG(block, REG_TEMP, src_reg_a, src_reg_b);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_b, 8);
        host_loong64_SUB_W_REG(block, REG_TEMP, src_reg_a, REG_TEMP);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg_b, 8);
        host_loong64_SUB_W_REG(block, REG_TEMP, src_reg_a, REG_TEMP);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_a, 8);
        host_loong64_SHR_W_IMM(block, REG_TEMP2, src_reg_b, 8);
        host_loong64_SUB_W_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg_b, 8);
        host_loong64_SUB_W_REG(block, REG_TEMP, src_reg_a, REG_TEMP);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_a, 8);
        host_loong64_SHR_W_IMM(block, REG_TEMP2, src_reg_b, 8);
        host_loong64_SUB_W_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SUB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_SUB_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_SUB_W_IMM(block, dest_reg, src_reg, (uint32_t) uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_SUB_W_IMM(block, REG_TEMP, src_reg, (uint32_t) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_SUB_W_IMM(block, REG_TEMP, src_reg, (uint32_t) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_SUB_W_IMM(block, REG_TEMP, src_reg, (uint32_t) uop->imm_data << 8);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_SUB_W_IMM(block, REG_TEMP, src_reg, (uint32_t) uop->imm_data << 8);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SUB_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

/*Shifts / rotates. The generic layer masks variable shift counts to 0x1f
  and skips the uop when the count is 0, so the .w shift forms' 5-bit count
  fields and x86's 5-bit count mask agree exactly.*/

static int
codegen_SHL(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_SHL_W_REG(block, dest_reg, src_reg, shift_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_SHL_W_REG(block, REG_TEMP, src_reg, shift_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_SHL_W_REG(block, REG_TEMP, src_reg, shift_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_SHL_W_REG(block, REG_TEMP, REG_TEMP, shift_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SHL %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_SHL_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_SHL_W_IMM(block, dest_reg, src_reg, (int) uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_SHL_W_IMM(block, REG_TEMP, src_reg, (int) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_SHL_W_IMM(block, REG_TEMP, src_reg, (int) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_SHL_W_IMM(block, REG_TEMP, REG_TEMP, (int) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SHL_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_SHR(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_SHR_W_REG(block, dest_reg, src_reg, shift_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        /*Mask first: garbage above the value's width must not leak down
          into the shifted low bits.*/
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
        host_loong64_SHR_W_REG(block, REG_TEMP, REG_TEMP, shift_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_ANDI(block, REG_TEMP, src_reg, 0xff);
        host_loong64_SHR_W_REG(block, REG_TEMP, REG_TEMP, shift_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_SHR_W_REG(block, REG_TEMP, REG_TEMP, shift_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SHR %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_SHR_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_SHR_W_IMM(block, dest_reg, src_reg, (int) uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, (int) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_ANDI(block, REG_TEMP, src_reg, 0xff);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, (int) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, (int) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SHR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_SAR(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_SAR_W_REG(block, dest_reg, src_reg, shift_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_SEXT_H(block, REG_TEMP, src_reg);
        host_loong64_SAR_W_REG(block, REG_TEMP, REG_TEMP, shift_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_SEXT_B(block, REG_TEMP, src_reg);
        host_loong64_SAR_W_REG(block, REG_TEMP, REG_TEMP, shift_reg);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_SEXT_H(block, REG_TEMP, src_reg);
        host_loong64_SAR_W_REG(block, REG_TEMP, REG_TEMP, shift_reg);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SAR %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_SAR_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_SAR_W_IMM(block, dest_reg, src_reg, (int) uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_loong64_SEXT_H(block, REG_TEMP, src_reg);
        host_loong64_SAR_W_IMM(block, REG_TEMP, REG_TEMP, (int) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_loong64_SEXT_B(block, REG_TEMP, src_reg);
        host_loong64_SAR_W_IMM(block, REG_TEMP, REG_TEMP, (int) uop->imm_data);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_loong64_SEXT_H(block, REG_TEMP, src_reg);
        host_loong64_SAR_W_IMM(block, REG_TEMP, REG_TEMP, (int) uop->imm_data);
        host_loong64_SHR_W_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SAR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

/*rot = rotr of the duplicated field: rotr by (bits - count) == rol by
  count; for the 8/16-bit forms the value is duplicated so the rotate
  wraps within the field width. Variable counts are 1..31 (count 0 never
  reaches the uops - codegen_ops_shift.c exits to the interpreter).*/

static int
codegen_ROL(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        /*ROL32 == ROR32(32 - count); count is 1..31 so the rotate field
          is 1..31 too (count 0 never reaches the uops).*/
        host_loong64_mov_imm_w(block, REG_TEMP2, 32);
        host_loong64_SUB_W_REG(block, REG_TEMP2, REG_TEMP2, shift_reg);
        host_loong64_ROTR_W_REG(block, dest_reg, src_reg, REG_TEMP2);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (loong64_has_lbt_x86) {
            /*rotr.h masks the count to 4 bits, so (-shift) & 15 == (16 - shift) & 15.*/
            host_loong64_SUB_W_REG(block, REG_TEMP2, REG_ZERO, shift_reg);
            host_loong64_ROTR_H_REG(block, REG_TEMP, src_reg, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
        } else {
            /*Count is masked to 0x1f upstream, so it can exceed 15: rotr.w's
              own 5-bit field makes (16 - count) & 31 the correct rotation for
              every count, with the duplicated copy providing the wrap bit.*/
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
            host_loong64_mov_imm_w(block, REG_TEMP2, 16);
            host_loong64_SUB_W_REG(block, REG_TEMP2, REG_TEMP2, shift_reg);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 16);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_ROTR_W_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
        }
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (loong64_has_lbt_x86) {
            host_loong64_SUB_W_REG(block, REG_TEMP2, REG_ZERO, shift_reg);
            host_loong64_ROTR_B_REG(block, REG_TEMP, src_reg, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
        } else {
            host_loong64_mov_imm_w(block, REG_TEMP2, 8);
            host_loong64_SUB_W_REG(block, REG_TEMP2, REG_TEMP2, shift_reg);
            host_loong64_ANDI(block, REG_TEMP2, REG_TEMP2, 7);
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 8);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 8);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
        }
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        if (loong64_has_lbt_x86) {
            host_loong64_SUB_W_REG(block, REG_TEMP2, REG_ZERO, shift_reg);
            host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg, 8);
            host_loong64_ROTR_B_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
        } else {
            host_loong64_mov_imm_w(block, REG_TEMP2, 8);
            host_loong64_SUB_W_REG(block, REG_TEMP2, REG_TEMP2, shift_reg);
            host_loong64_ANDI(block, REG_TEMP2, REG_TEMP2, 7);
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 8);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
        }
    } else
        fatal("ROL %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_ROL_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (!(uop->imm_data & 31)) {
            if (src_reg != dest_reg)
                host_loong64_MOV_REG(block, dest_reg, src_reg);
        } else {
            host_loong64_ROTR_W_IMM(block, dest_reg, src_reg, 32 - (uop->imm_data & 31));
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if ((uop->imm_data & 15) == 0) {
            if (src_reg != dest_reg)
                host_loong64_BFI_W(block, dest_reg, src_reg, 0, 16);
        } else if (loong64_has_lbt_x86) {
            host_loong64_ROTR_H_IMM(block, REG_TEMP, src_reg, 16 - (int) (uop->imm_data & 15));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 16);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 16 - (uop->imm_data & 15));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
        }
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if ((uop->imm_data & 7) == 0) {
            if (src_reg != dest_reg)
                host_loong64_BFI_W(block, dest_reg, src_reg, 0, 8);
        } else if (loong64_has_lbt_x86) {
            host_loong64_ROTR_B_IMM(block, REG_TEMP, src_reg, 8 - (int) (uop->imm_data & 7));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 8);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 8);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 8 - (uop->imm_data & 7));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
        }
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        if ((uop->imm_data & 7) == 0) {
            if (src_reg != dest_reg) {
                host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
                host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
            }
        } else if (loong64_has_lbt_x86) {
            host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg, 8);
            host_loong64_ROTR_B_IMM(block, REG_TEMP, REG_TEMP, 8 - (int) (uop->imm_data & 7));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 8);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 8 - (uop->imm_data & 7));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
        }
    } else
        fatal("ROL_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_ROR(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_ROTR_W_REG(block, dest_reg, src_reg, shift_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (loong64_has_lbt_x86) {
            host_loong64_ROTR_H_REG(block, REG_TEMP, src_reg, shift_reg);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
            host_loong64_ANDI(block, REG_TEMP2, shift_reg, 15);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 16);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
        }
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (loong64_has_lbt_x86) {
            host_loong64_ROTR_B_REG(block, REG_TEMP, src_reg, shift_reg);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 8);
            host_loong64_ANDI(block, REG_TEMP2, shift_reg, 7);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 8);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
        }
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        if (loong64_has_lbt_x86) {
            host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg, 8);
            host_loong64_ROTR_B_REG(block, REG_TEMP, REG_TEMP, shift_reg);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
            host_loong64_ANDI(block, REG_TEMP2, shift_reg, 7);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 8);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
        }
    } else
        fatal("ROR %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_ROR_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (!(uop->imm_data & 31)) {
            if (src_reg != dest_reg)
                host_loong64_MOV_REG(block, dest_reg, src_reg);
        } else {
            host_loong64_ROTR_W_IMM(block, dest_reg, src_reg, (int) (uop->imm_data & 31));
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if ((uop->imm_data & 15) == 0) {
            if (src_reg != dest_reg)
                host_loong64_BFI_W(block, dest_reg, src_reg, 0, 16);
        } else if (loong64_has_lbt_x86) {
            host_loong64_ROTR_H_IMM(block, REG_TEMP, src_reg, (int) (uop->imm_data & 15));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 16);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, (int) (uop->imm_data & 15));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
        }
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if ((uop->imm_data & 7) == 0) {
            if (src_reg != dest_reg)
                host_loong64_BFI_W(block, dest_reg, src_reg, 0, 8);
        } else if (loong64_has_lbt_x86) {
            host_loong64_ROTR_B_IMM(block, REG_TEMP, src_reg, (int) (uop->imm_data & 7));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 8);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 8);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, (int) (uop->imm_data & 7));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 8);
        }
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        if ((uop->imm_data & 7) == 0) {
            if (src_reg != dest_reg) {
                host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
                host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
            }
        } else if (loong64_has_lbt_x86) {
            host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg, 8);
            host_loong64_ROTR_B_IMM(block, REG_TEMP, REG_TEMP, (int) (uop->imm_data & 7));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
        } else {
            host_loong64_UBFX_D(block, REG_TEMP, src_reg, 8, 8);
            host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP, 8);
            host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
            host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, (int) (uop->imm_data & 7));
            host_loong64_BFI_W(block, dest_reg, REG_TEMP, 8, 8);
        }
    } else
        fatal("ROR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_CMP_SET(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    int ra, rb, t;

    if (!REG_IS_L(dest_size))
        fatal("CMP_SET dest %02x\n", uop->dest_reg_a_real);
    if (src_size_a != src_size_b || !(REG_IS_L(src_size_a) || REG_IS_W(src_size_a) || REG_IS_B(src_size_a)))
        fatal("CMP_SET %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);

    switch (uop->imm_data & 0xf) {
        case UOP_CC_O:
            if (loong64_has_lbt_x86) {
                cmp_x86sub_lbt(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
                host_loong64_SETX86J(block, dest_reg, LOONG64_X86J_O);
            } else {
                t = cmp_overflow_reg(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
                host_loong64_SHR_D_IMM(block, dest_reg, t, 63);
            }
            break;
        case UOP_CC_NO:
            if (loong64_has_lbt_x86) {
                cmp_x86sub_lbt(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
                host_loong64_SETX86J(block, dest_reg, LOONG64_X86J_NO);
            } else {
                t = cmp_overflow_reg(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
                host_loong64_SHR_D_IMM(block, REG_TEMP, t, 63);
                host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
            }
            break;
        case UOP_CC_B:
            cmp_zext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
            host_loong64_SLTU(block, dest_reg, ra, rb);
            break;
        case UOP_CC_NB:
            cmp_zext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
            host_loong64_SLTU(block, REG_TEMP, ra, rb);
            host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
            break;
        case UOP_CC_Z:
            t = cmp_equal_reg(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
            host_loong64_SLTUI(block, dest_reg, t, 1);
            break;
        case UOP_CC_NZ:
            t = cmp_equal_reg(block, src_size_a, src_size_b, src_reg_a, src_reg_b);
            host_loong64_SLTU(block, dest_reg, REG_ZERO, t);
            break;
        case UOP_CC_BE:
            cmp_zext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
            host_loong64_SLTU(block, REG_TEMP, rb, ra);
            host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
            break;
        case UOP_CC_NBE:
            cmp_zext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
            host_loong64_SLTU(block, dest_reg, rb, ra);
            break;
        case UOP_CC_S:
        case UOP_CC_NS:
            host_loong64_SUB_W_REG(block, REG_TEMP, src_reg_a, src_reg_b);
            if (REG_IS_W(src_size_a))
                host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 48);
            else if (REG_IS_B(src_size_a))
                host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 56);
            if ((uop->imm_data & 0xf) == UOP_CC_S) {
                host_loong64_SHR_D_IMM(block, dest_reg, REG_TEMP, 63);
            } else {
                host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 63);
                host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
            }
            break;
        case UOP_CC_L:
            cmp_sext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
            host_loong64_SLT(block, dest_reg, ra, rb);
            break;
        case UOP_CC_NL:
            cmp_sext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
            host_loong64_SLT(block, REG_TEMP, ra, rb);
            host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
            break;
        case UOP_CC_LE:
            cmp_sext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
            host_loong64_SLT(block, REG_TEMP, rb, ra);
            host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
            break;
        case UOP_CC_NLE:
            cmp_sext_pair(block, src_size_a, src_size_b, src_reg_a, src_reg_b, &ra, &rb);
            host_loong64_SLT(block, dest_reg, rb, ra);
            break;
        default:
            fatal("CMP_SET cc %x\n", (unsigned) uop->imm_data);
    }

    return 0;
}

static int
codegen_TEST_SET(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (!REG_IS_L(dest_size))
        fatal("TEST_SET dest %02x\n", uop->dest_reg_a_real);
    if (!(REG_IS_L(src_size) || REG_IS_W(src_size) || REG_IS_B(src_size)))
        fatal("TEST_SET %02x\n", uop->src_reg_a_real);

    switch (uop->imm_data & 0xf) {
        case UOP_CC_O:
        case UOP_CC_B:
            host_loong64_MOV_REG(block, dest_reg, REG_ZERO);
            break;
        case UOP_CC_NO:
        case UOP_CC_NB:
            host_loong64_ORI(block, dest_reg, REG_ZERO, 1);
            break;
        case UOP_CC_Z:
        case UOP_CC_BE:
            if (REG_IS_L(src_size))
                host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 32);
            else if (REG_IS_W(src_size))
                host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
            else
                host_loong64_ANDI(block, REG_TEMP, src_reg, 0xff);
            host_loong64_SLTUI(block, dest_reg, REG_TEMP, 1);
            break;
        case UOP_CC_NZ:
        case UOP_CC_NBE:
            if (REG_IS_L(src_size))
                host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 32);
            else if (REG_IS_W(src_size))
                host_loong64_UBFX_D(block, REG_TEMP, src_reg, 0, 16);
            else
                host_loong64_ANDI(block, REG_TEMP, src_reg, 0xff);
            host_loong64_SLTU(block, dest_reg, REG_ZERO, REG_TEMP);
            break;
        case UOP_CC_S:
        case UOP_CC_L:
            if (REG_IS_L(src_size))
                host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 32);
            else if (REG_IS_W(src_size))
                host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 48);
            else
                host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 56);
            host_loong64_SHR_D_IMM(block, dest_reg, REG_TEMP, 63);
            break;
        case UOP_CC_NS:
        case UOP_CC_NL:
            if (REG_IS_L(src_size))
                host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 32);
            else if (REG_IS_W(src_size))
                host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 48);
            else
                host_loong64_SHL_D_IMM(block, REG_TEMP, src_reg, 56);
            host_loong64_SHR_D_IMM(block, REG_TEMP, REG_TEMP, 63);
            host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
            break;
        case UOP_CC_P:
        case UOP_CC_NP:
            if (loong64_has_lbt_x86) {
                host_loong64_X86OR_B(block, src_reg, REG_ZERO);
                host_loong64_SETX86J(block, dest_reg,
                                     ((uop->imm_data & 0xf) == UOP_CC_P) ? LOONG64_X86J_PE : LOONG64_X86J_PO);
            } else {
                host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg, 4);
                host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, src_reg);
                host_loong64_SHR_W_IMM(block, REG_TEMP2, REG_TEMP, 2);
                host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
                host_loong64_SHR_W_IMM(block, REG_TEMP2, REG_TEMP, 1);
                host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
                if ((uop->imm_data & 0xf) == UOP_CC_P) {
                    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 1);
                    host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
                } else {
                    host_loong64_ANDI(block, dest_reg, REG_TEMP, 1);
                }
            }
            break;
        case UOP_CC_LE:
            if (REG_IS_L(src_size))
                host_loong64_MOV_W(block, REG_TEMP, src_reg);
            else if (REG_IS_W(src_size))
                host_loong64_SEXT_H(block, REG_TEMP, src_reg);
            else
                host_loong64_SEXT_B(block, REG_TEMP, src_reg);
            host_loong64_SLT(block, REG_TEMP, REG_ZERO, REG_TEMP);
            host_loong64_XOR_IMM(block, dest_reg, REG_TEMP, 1);
            break;
        case UOP_CC_NLE:
            if (REG_IS_L(src_size))
                host_loong64_MOV_W(block, REG_TEMP, src_reg);
            else if (REG_IS_W(src_size))
                host_loong64_SEXT_H(block, REG_TEMP, src_reg);
            else
                host_loong64_SEXT_B(block, REG_TEMP, src_reg);
            host_loong64_SLT(block, dest_reg, REG_ZERO, REG_TEMP);
            break;
        default:
            fatal("TEST_SET cc %x\n", (unsigned) uop->imm_data);
    }

    return 0;
}

static int
codegen_FLAGS_REBUILD_LBT(codeblock_t *block, uop_t *uop)
{
    int      dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int      src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int      src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int      src_reg_c  = HOST_REG_GET(uop->src_reg_c_real);
    int      dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    uint32_t op         = (uint32_t) (uop->imm_data & LBT_FLAGS_OP_MASK);
    int      shift_gt1  = !!(uop->imm_data & LBT_FLAGS_SHIFT_GT1);
    int      carry_only = !!(uop->imm_data & LBT_FLAGS_CARRY_ONLY);

    if (!loong64_has_lbt_x86)
        fatal("FLAGS_REBUILD_LBT emitted without LBT\n");
    if (!REG_IS_L(dest_size))
        fatal("FLAGS_REBUILD_LBT dest %02x\n", uop->dest_reg_a_real);

    switch (op) {
        case FLAGS_ZN8:
            host_loong64_X86OR_B(block, src_reg_a, REG_ZERO);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;
        case FLAGS_ZN16:
            host_loong64_X86OR_H(block, src_reg_a, REG_ZERO);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;
        case FLAGS_ZN32:
            host_loong64_X86OR_W(block, src_reg_a, REG_ZERO);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;

        case FLAGS_ADD8:
            host_loong64_X86ADD_B(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;
        case FLAGS_ADD16:
            host_loong64_X86ADD_H(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;
        case FLAGS_ADD32:
            host_loong64_X86ADD_W(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;

        case FLAGS_SUB8:
            host_loong64_X86SUB_B(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;
        case FLAGS_SUB16:
            host_loong64_X86SUB_H(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;
        case FLAGS_SUB32:
            host_loong64_X86SUB_W(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;

        case FLAGS_INC8:
            host_loong64_X86INC_B(block, src_reg_a);
            host_loong64_X86MFFLAG(block, dest_reg, 0x3e);
            break;
        case FLAGS_INC16:
            host_loong64_X86INC_H(block, src_reg_a);
            host_loong64_X86MFFLAG(block, dest_reg, 0x3e);
            break;
        case FLAGS_INC32:
            host_loong64_X86INC_W(block, src_reg_a);
            host_loong64_X86MFFLAG(block, dest_reg, 0x3e);
            break;

        case FLAGS_DEC8:
            host_loong64_X86DEC_B(block, src_reg_a);
            host_loong64_X86MFFLAG(block, dest_reg, 0x3e);
            break;
        case FLAGS_DEC16:
            host_loong64_X86DEC_H(block, src_reg_a);
            host_loong64_X86MFFLAG(block, dest_reg, 0x3e);
            break;
        case FLAGS_DEC32:
            host_loong64_X86DEC_W(block, src_reg_a);
            host_loong64_X86MFFLAG(block, dest_reg, 0x3e);
            break;

        case FLAGS_ADC8:
        case FLAGS_ADC16:
        case FLAGS_ADC32:
            /*Input CF is bit 0 of (op1 ^ op2 ^ res).*/
            host_loong64_XOR_REG(block, REG_TEMP, src_reg_a, src_reg_b);
            host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, src_reg_c);
            host_loong64_X86MTFLAG(block, REG_TEMP, 0x01);
            if (op == FLAGS_ADC8)
                host_loong64_X86ADC_B(block, src_reg_a, src_reg_b);
            else if (op == FLAGS_ADC16)
                host_loong64_X86ADC_H(block, src_reg_a, src_reg_b);
            else
                host_loong64_X86ADC_W(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3f);
            break;

        case FLAGS_SBC8:
        case FLAGS_SBC16:
        case FLAGS_SBC32:
            /*Input borrow is bit 0 of (op1 ^ op2 ^ res), and exact AF is
              bit 4 of (op1 ^ op2 ^ res). Loongson hardware x86sbc.{b,h,w}
              omits borrow_in from AF, so mask AF out of x86mfflag (0x3b)
              and OR bit 4 directly for full rebuilds.*/
            host_loong64_XOR_REG(block, REG_TEMP, src_reg_a, src_reg_b);
            host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, src_reg_c);
            host_loong64_X86MTFLAG(block, REG_TEMP, 0x01);
            if (op == FLAGS_SBC8)
                host_loong64_X86SBC_B(block, src_reg_a, src_reg_b);
            else if (op == FLAGS_SBC16)
                host_loong64_X86SBC_H(block, src_reg_a, src_reg_b);
            else
                host_loong64_X86SBC_W(block, src_reg_a, src_reg_b);
            if (carry_only) {
                host_loong64_X86MFFLAG(block, dest_reg, 0x01);
            } else {
                host_loong64_X86MFFLAG(block, dest_reg, 0x3b);
                host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 0x10);
                host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP);
            }
            break;

        case FLAGS_SHL8:
            /*Caller guarantees count == 1; mask AF out (0x3b) per x86_flags.h.*/
            host_loong64_X86SLL_B(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x3b);
            break;
        case FLAGS_SHL16:
        case FLAGS_SHL32:
            /*Caller guarantees count == 1. SHLD also uses FLAGS_SHL{16,32}
              with flags_res != (flags_op1 << 1), so take CF+OF from x86sll
              and PF+ZF+SF from flags_res (src_reg_c) via x86or.*/
            if (op == FLAGS_SHL16)
                host_loong64_X86SLL_H(block, src_reg_a, src_reg_b);
            else
                host_loong64_X86SLL_W(block, src_reg_a, src_reg_b);
            if (carry_only) {
                host_loong64_X86MFFLAG(block, dest_reg, 0x01);
            } else {
                host_loong64_X86MFFLAG(block, REG_TEMP, 0x21);
                if (op == FLAGS_SHL16)
                    host_loong64_X86OR_H(block, src_reg_c, REG_ZERO);
                else
                    host_loong64_X86OR_W(block, src_reg_c, REG_ZERO);
                host_loong64_X86MFFLAG(block, dest_reg, 0x1a);
                host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP);
            }
            break;

        case FLAGS_SHR8:
            host_loong64_X86SRL_B(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : (shift_gt1 ? 0x1b : 0x3b));
            break;
        case FLAGS_SHR16:
            host_loong64_X86SRL_H(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : (shift_gt1 ? 0x1b : 0x3b));
            break;
        case FLAGS_SHR32:
            host_loong64_X86SRL_W(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : (shift_gt1 ? 0x1b : 0x3b));
            break;

        case FLAGS_SAR8:
            host_loong64_X86SRA_B(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x1b);
            break;
        case FLAGS_SAR16:
            host_loong64_X86SRA_H(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x1b);
            break;
        case FLAGS_SAR32:
            host_loong64_X86SRA_W(block, src_reg_a, src_reg_b);
            host_loong64_X86MFFLAG(block, dest_reg, carry_only ? 0x01 : 0x1b);
            break;

        case FLAGS_ROL8:
        case FLAGS_ROL16:
        case FLAGS_ROL32:
            if (carry_only) {
                host_loong64_ANDI(block, dest_reg, src_reg_a, 1);
            } else {
                /*x86_flags.h computes CF = res[0] and OF = res[msb] ^ res[0]
                  purely from flags_res; 4 GPR instructions avoid LBT4.*/
                int msb = (op == FLAGS_ROL8) ? 7 : ((op == FLAGS_ROL16) ? 15 : 31);
                host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_a, msb);
                host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, src_reg_a);
                host_loong64_ANDI(block, dest_reg, src_reg_a, 1);
                host_loong64_BFI_W(block, dest_reg, REG_TEMP, 11, 1);
            }
            break;

        case FLAGS_ROR8:
        case FLAGS_ROR16:
        case FLAGS_ROR32:
            if (carry_only) {
                int bit = (op == FLAGS_ROR8) ? 7 : ((op == FLAGS_ROR16) ? 15 : 31);
                host_loong64_UBFX_D(block, dest_reg, src_reg_a, bit, 1);
            } else {
                /*x86_flags.h computes CF = res[msb] and OF = res[msb] ^ res[msb-1]
                  purely from flags_res; 5 GPR instructions avoid LBT4.*/
                int msb = (op == FLAGS_ROR8) ? 7 : ((op == FLAGS_ROR16) ? 15 : 31);
                host_loong64_SHR_W_IMM(block, REG_TEMP, src_reg_a, msb - 1);
                host_loong64_SHR_W_IMM(block, REG_TEMP2, REG_TEMP, 1);
                host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
                host_loong64_ANDI(block, dest_reg, REG_TEMP2, 1);
                host_loong64_BFI_W(block, dest_reg, REG_TEMP, 11, 1);
            }
            break;

        default:
            fatal("FLAGS_REBUILD_LBT op %u\n", op);
    }

    return 0;
}

static int
codegen_BSWAP(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size))
        fatal("BSWAP %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    host_loong64_REVB_2W(block, dest_reg, src_reg);

    return 0;
}

static int
codegen_IMUL(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size_a) || !REG_IS_L(src_size_b))
        fatal("IMUL %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    host_loong64_MUL_W(block, dest_reg, src_reg_a, src_reg_b);

    return 0;
}

static int
codegen_IMUL_OV(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size_a) || !REG_IS_L(src_size_b))
        fatal("IMUL_OV %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    if (loong64_has_lbt_x86) {
        host_loong64_X86MUL_W(block, src_reg_a, src_reg_b);
        host_loong64_SETX86J(block, dest_reg, LOONG64_X86J_O);
        return 0;
    }

    /*Full signed 64-bit product vs sign-extended low 32 bits.*/
    host_loong64_MULW_D_W(block, REG_TEMP, src_reg_a, src_reg_b);
    host_loong64_MOV_W(block, REG_TEMP2, REG_TEMP);
    host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    host_loong64_SLTU(block, dest_reg, REG_ZERO, REG_TEMP);

    return 0;
}

static int
codegen_MUL_HI(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size_a) || !REG_IS_L(src_size_b))
        fatal("MUL_HI %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    host_loong64_MULH_WU(block, dest_reg, src_reg_a, src_reg_b);

    return 0;
}

static int
codegen_IMUL_HI(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size_a) || !REG_IS_L(src_size_b))
        fatal("IMUL_HI %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    host_loong64_MULH_W(block, dest_reg, src_reg_a, src_reg_b);

    return 0;
}

static int
codegen_BS_common(codeblock_t *block, uop_t *uop, int reverse)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size_a) || !REG_IS_L(src_size_b))
        fatal("BSF/BSR %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    /*Canonicalise src_reg_a to 32 bits so maskeqz/masknez test only [31:0].*/
    host_loong64_MOV_W(block, REG_TEMP3, src_reg_a);
    if (reverse) {
        host_loong64_CLZ_W(block, REG_TEMP, REG_TEMP3);
        host_loong64_XOR_IMM(block, REG_TEMP, REG_TEMP, 31);
    } else {
        host_loong64_CTZ_W(block, REG_TEMP, REG_TEMP3);
    }
    host_loong64_MASKEQZ(block, REG_TEMP, REG_TEMP, REG_TEMP3);
    host_loong64_MASKNEZ(block, REG_TEMP2, src_reg_b, REG_TEMP3);
    host_loong64_OR_REG(block, dest_reg, REG_TEMP, REG_TEMP2);

    return 0;
}

static int
codegen_BSF(codeblock_t *block, uop_t *uop)
{
    return codegen_BS_common(block, uop, 0);
}

static int
codegen_BSR(codeblock_t *block, uop_t *uop)
{
    return codegen_BS_common(block, uop, 1);
}

static int
codegen_XOR(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_loong64_LSX_3R(block, 0x71270000, dest_reg, src_reg_a, src_reg_b); /* vxor.v */
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_loong64_XOR_REG(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg_b, 0, 16);
        host_loong64_XOR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_ANDI(block, REG_TEMP, src_reg_b, 0xff);
        host_loong64_XOR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg_b, 8, 8);
        host_loong64_XOR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_ANDI(block, REG_TEMP, src_reg_b, 0xff);
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_XOR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_loong64_UBFX_D(block, REG_TEMP, src_reg_b, 8, 8);
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 8);
        host_loong64_XOR_REG(block, dest_reg, src_reg_a, REG_TEMP);
    } else
        fatal("XOR %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_XOR_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_loong64_XOR_IMM(block, dest_reg, src_reg, (uint32_t) uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size) && dest_reg == src_reg) {
        host_loong64_XOR_IMM(block, dest_reg, src_reg, (uint32_t) uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size) && dest_reg == src_reg) {
        host_loong64_XOR_IMM(block, dest_reg, src_reg, (uint32_t) uop->imm_data);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size) && dest_reg == src_reg) {
        host_loong64_XOR_IMM(block, dest_reg, src_reg, (uint32_t) uop->imm_data << 8);
    } else
        fatal("XOR_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

/*=== FP support (x87), mirroring the arm64 backend's semantics ===
  All D-class x87 values live in host FPRs (IREG_ST(r) with sizes
  resolved at compile time); Q-size integer temps are FP-class too.
  The x87 C0/C2/C3 condition bits are materialised into a W GPR via a
  quiet FCMP into FCC0-2 plus movcf2gr/sub.d sign-mask/slli/OR chains
  (LA64 has no CSEL-on-FCC and no fcc->GPR with bit placement). */

static double
codegen_add_rc_s(double a, double b)
{
    const int rc = cpu_state.new_fp_control & 3;

    return x87_round_s_rc(x87_add_rc(a, b, rc), rc);
}

/*Add and narrow to single in the control word's directed RC (x87_add_rc,
  x87_round_s_rc). Directed rounding is idempotent across precisions, so no
  double rounding occurs; narrowing in round-to-nearest misrounds any
  non-exact single sum.*/
static int
codegen_FADD_RC_S(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        host_loong64_FMOV_D(block, REG_F0, src_reg_a);
        host_loong64_FMOV_D(block, REG_F1, src_reg_b);
        host_loong64_call(block, (void *) codegen_add_rc_s); /*returns in REG_F0 (REG_V_TEMP)*/
        if (dest_reg != REG_V_TEMP)
            host_loong64_FMOV_D(block, dest_reg, REG_V_TEMP);
    } else
        fatal("codegen_FADD_RC_S %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_FADD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        host_loong64_FADD_D(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_FSUB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        host_loong64_FSUB_D(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FSUB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_FMUL(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        host_loong64_FMUL_D(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FMUL %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_FDIV(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        host_loong64_FDIV_D(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FDIV %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_FABS(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a)) {
        host_loong64_FABS_D(block, dest_reg, src_reg_a);
    } else
        fatal("codegen_FABS %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_FCHS(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a)) {
        host_loong64_FNEG_D(block, dest_reg, src_reg_a);
    } else
        fatal("codegen_FCHS %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_FSQRT(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a)) {
        host_loong64_FSQRT_D(block, dest_reg, src_reg_a);
    } else
        fatal("codegen_FSQRT %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_FROUND_S(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a)) {
        /*double -> float -> double, host RM = nearest (the same
          approximation both references make for 24-bit precision).*/
        host_loong64_FCVT_S_D(block, REG_V_TEMP, src_reg_a);
        host_loong64_FCVT_D_S(block, dest_reg, REG_V_TEMP);
    } else
        fatal("codegen_FROUND_S %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static double
codegen_round_rc_s(double x)
{
    return x87_round_s_rc(x, cpu_state.new_fp_control & 3);
}
/*Round to single in the control word's directed RC (x87_round_s_rc)*/
static int
codegen_FROUND_RC_S(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a)) {
        host_loong64_FMOV_D(block, REG_F0, src_reg_a);
        host_loong64_call(block, (void *) codegen_round_rc_s); /*in REG_V_TEMP*/
        if (dest_reg != REG_V_TEMP)
            host_loong64_FMOV_D(block, dest_reg, REG_V_TEMP);
    } else
        fatal("codegen_FROUND_RC_S %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

/*Emit the x87 C0/C2/C3 nibble for a compare of src_a vs src_b into the
  W-size GPR dest:
    C3 (0x4000) = equal, C0 (0x0100) = less, C0|C2|C3 (0x4500) = unordered.
  Three quiet FCMPs into FCC0-2, then movcf2gr (whole-register,
  zero-extended 0/1 per the ld8u semantics) + slli/or to place the bits.
  No sign-mask trick is needed - the 0/1 values shift into exact flag
  bits, so the result register always holds a clean 32-bit value. LA64
  has no CSEL-on-FCC; C1 is never set, matching both reference backends
  and the interpreter (x87_compare).*/
static void
emit_fcom_flags(codeblock_t *block, int dest_reg, int src_reg_a, int src_reg_b)
{
    host_loong64_MOV_REG(block, dest_reg, REG_ZERO);
    host_loong64_FCMP_D(block, 0, src_reg_a, src_reg_b, 8); /*cun -> FCC0*/
    host_loong64_FCMP_D(block, 1, src_reg_a, src_reg_b, 4); /*ceq -> FCC1*/
    host_loong64_FCMP_D(block, 2, src_reg_a, src_reg_b, 2); /*clt -> FCC2*/

    /*unordered: C0|C2|C3 (the same 0/1 register shifted three times).*/
    host_loong64_MOVCF2GR(block, REG_TEMP, 0);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 8); /*C0*/
    host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 2); /*C2*/
    host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 4); /*C3*/
    host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP);
    /*equal: C3.*/
    host_loong64_MOVCF2GR(block, REG_TEMP2, 1);
    host_loong64_SHL_D_IMM(block, REG_TEMP2, REG_TEMP2, 14); /*C3*/
    host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP2);
    /*less: C0.*/
    host_loong64_MOVCF2GR(block, REG_TEMP3, 2);
    host_loong64_SHL_D_IMM(block, REG_TEMP3, REG_TEMP3, 8); /*C0*/
    host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP3);
}
static int
codegen_FCOM(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_W(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        emit_fcom_flags(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FCOM %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_FCOM_SIGNED_ZERO(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_W(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        emit_fcom_flags(block, dest_reg, src_reg_a, src_reg_b);
        /*a == -0.0 && b == +0.0 iff ((a ^ 0x8000000000000000) | b) == 0.*/
        host_loong64_MOVFR2GR_D(block, REG_TEMP, src_reg_a);
        host_loong64_MOVFR2GR_D(block, REG_TEMP2, src_reg_b);
        host_loong64_LU52I_D(block, REG_TEMP3, REG_ZERO, 0x800);
        host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
        host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_loong64_MASKEQZ(block, dest_reg, dest_reg, REG_TEMP);
        host_loong64_ORI(block, REG_TEMP2, REG_ZERO, FPU_SW_C0);
        host_loong64_MASKNEZ(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
        host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP2);
    } else
        fatal("codegen_FCOM_SIGNED_ZERO %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_FCOM_CHKCOP(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b = HOST_REG_GET(uop->src_reg_b_real);

    if (uop->imm_data)
        codegen_FCOM_SIGNED_ZERO(block, uop);
    else
        codegen_FCOM(block, uop);

    /*CHKCOP case: a == 0x3fec1a6ff866a936 && b == 0x3fec1a6ff866a938 -> C3.*/
    host_loong64_MOVFR2GR_D(block, REG_TEMP, src_reg_a);
    host_loong64_mov_imm(block, REG_TEMP2, 0x3fec1a6ff866a936ULL);
    host_loong64_XOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    host_loong64_MOVFR2GR_D(block, REG_TEMP3, src_reg_b);
    host_loong64_ADDI_D(block, REG_TEMP2, REG_TEMP2, 2);
    host_loong64_XOR_REG(block, REG_TEMP3, REG_TEMP3, REG_TEMP2);
    host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
    host_loong64_MASKEQZ(block, dest_reg, dest_reg, REG_TEMP);
    host_loong64_mov_imm_w(block, REG_TEMP2, FPU_SW_C3);
    host_loong64_MASKNEZ(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
    host_loong64_OR_REG(block, dest_reg, dest_reg, REG_TEMP2);

    return 0;
}
static int
codegen_FP_ENTER(codeblock_t *block, uop_t *uop)
{
    uint32_t *branch_ptr;

    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cr0 - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 0xc);
    branch_ptr = host_loong64_BEQ_(block, REG_TEMP, REG_ZERO);

    host_loong64_mov_imm_w(block, REG_TEMP, (uint32_t) uop->imm_data);
    host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.oldpc - (uintptr_t) &cpu_state);
    if (uop->imm_data2) {
        host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state);
        host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, (uint32_t) uop->imm_data2);
        host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state);
    }
    host_loong64_ORI(block, REG_ARG0, REG_ZERO, 7);
    host_loong64_call(block, (void *) x86_int);
    host_loong64_B(block, codegen_exit_rout);

    host_loong64_branch_set_offset(branch_ptr, &block_write_data[block_pos]);

    return 0;
}
static int
codegen_MMX_ENTER(codeblock_t *block, uop_t *uop)
{
    uint32_t *branch_ptr;

    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cr0 - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 0xc);
    branch_ptr = host_loong64_BEQ_(block, REG_TEMP, REG_ZERO);

    host_loong64_mov_imm_w(block, REG_TEMP, (uint32_t) uop->imm_data);
    host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.oldpc - (uintptr_t) &cpu_state);
    if (uop->imm_data2) {
        host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state);
        host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, (uint32_t) uop->imm_data2);
        host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state);
    }
    host_loong64_call(block, (void *) codegen_mmx_unavailable);
    host_loong64_B(block, codegen_exit_rout);

    host_loong64_branch_set_offset(branch_ptr, &block_write_data[block_pos]);

    host_loong64_mov_imm_w(block, REG_TEMP, 0x01010101);
    host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.tag[0] - (uintptr_t) &cpu_state);
    host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.tag[4] - (uintptr_t) &cpu_state);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_CPUSTATE, (uintptr_t) &cpu_state.TOP - (uintptr_t) &cpu_state);
    host_loong64_ORI(block, REG_TEMP, REG_ZERO, 1);
    host_loong64_STRB_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.ismmx - (uintptr_t) &cpu_state);

    return 0;
}
static int
codegen_FTST(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_W(dest_size) && REG_IS_D(src_size_a)) {
        host_loong64_MOVGR2FR_D(block, REG_V_TEMP, REG_ZERO); /*+0.0*/
        emit_fcom_flags(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("codegen_FTST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_MEM_LOAD_SINGLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int seg_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (!REG_IS_D(dest_size))
        fatal("MEM_LOAD_SINGLE - %02x\n", uop->dest_reg_a_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    if (uop->imm_data)
        host_loong64_ADD_W_IMM(block, REG_A0, REG_A0, (uint32_t) uop->imm_data);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    codegen_mem_load(block, uop, MEM_INL_SINGLE, dest_reg, codegen_mem_load_single);

    return 0;
}
static int
codegen_MEM_LOAD_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int seg_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (!REG_IS_D(dest_size))
        fatal("MEM_LOAD_DOUBLE - %02x\n", uop->dest_reg_a_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    if (uop->imm_data)
        host_loong64_ADD_W_IMM(block, REG_A0, REG_A0, (uint32_t) uop->imm_data);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    codegen_mem_load(block, uop, MEM_INL_DOUBLE, dest_reg, codegen_mem_load_double);

    return 0;
}
static int
codegen_MEM_STORE_SINGLE(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);
    int src_reg  = HOST_REG_GET(uop->src_reg_c_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_c_real);

    if (!REG_IS_D(src_size))
        fatal("MEM_STORE_SINGLE - %02x\n", uop->src_reg_c_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    if (uop->imm_data)
        host_loong64_ADD_W_IMM(block, REG_A0, REG_A0, (uint32_t) uop->imm_data);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    codegen_mem_store(block, uop, MEM_INL_SINGLE, src_reg, 0, codegen_mem_store_single);

    return 0;
}
static int
codegen_MEM_STORE_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);
    int src_reg  = HOST_REG_GET(uop->src_reg_c_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_c_real);

    if (!REG_IS_D(src_size))
        fatal("MEM_STORE_DOUBLE - %02x\n", uop->src_reg_c_real);

    host_loong64_ADD_W_REG(block, REG_A0, seg_reg, addr_reg);
    if (uop->imm_data)
        host_loong64_ADD_W_IMM(block, REG_A0, REG_A0, (uint32_t) uop->imm_data);
    host_loong64_UBFX_D(block, REG_A0, REG_A0, 0, 32);
    codegen_mem_store(block, uop, MEM_INL_DOUBLE, src_reg, 0, codegen_mem_store_double);

    return 0;
}

static int
codegen_MOV_DOUBLE_INT(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_D(dest_size) && REG_IS_L(src_size)) {
        host_loong64_MOVGR2FR_W(block, REG_V_TEMP, src_reg);
        host_loong64_FFINT_D_W(block, dest_reg, REG_V_TEMP);
    } else if (REG_IS_D(dest_size) && REG_IS_W(src_size)) {
        host_loong64_SEXT_H(block, REG_TEMP, src_reg);
        host_loong64_MOVGR2FR_W(block, REG_V_TEMP, REG_TEMP);
        host_loong64_FFINT_D_W(block, dest_reg, REG_V_TEMP);
    } else if (REG_IS_D(dest_size) && REG_IS_Q(src_size)) {
        /*Q-size integer regs are FP-class (they hold raw int64 in an
          FPR), so ffint.d.l converts directly.*/
        host_loong64_FFINT_D_L(block, dest_reg, src_reg);
    } else
        fatal("codegen_MOV_DOUBLE_INT %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
/*Inline RC fast path for FIST/FISTP: compare cpu_state.new_fp_control against
  uop->imm_data (FIST_RC) and emit the matching fixed-rounding ftintr* directly;
  fall back to codegen_fp_round(_quad) only when the runtime RC differs.
  Result integer bits are left in REG_V_TEMP.*/
static void
codegen_fp_to_int_fpr(codeblock_t *block, uop_t *uop, int src_reg, int is_quad)
{
    uint32_t *slow;
    uint32_t *done;

    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.new_fp_control - (uintptr_t) &cpu_state);
    if (uop->imm_data == X87_ROUNDING_NEAREST) {
        slow = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);
    } else {
        host_loong64_ORI(block, REG_TEMP2, REG_ZERO, (uint32_t) uop->imm_data);
        slow = host_loong64_BNE_(block, REG_TEMP, REG_TEMP2);
    }
    switch (uop->imm_data) {
        case X87_ROUNDING_NEAREST:
            if (is_quad)
                host_loong64_FTINTRNE_L_D(block, REG_V_TEMP, src_reg);
            else
                host_loong64_FTINTRNE_W_D(block, REG_V_TEMP, src_reg);
            break;
        case X87_ROUNDING_UP:
            if (is_quad)
                host_loong64_FTINTRP_L_D(block, REG_V_TEMP, src_reg);
            else
                host_loong64_FTINTRP_W_D(block, REG_V_TEMP, src_reg);
            break;
        case X87_ROUNDING_DOWN:
            if (is_quad)
                host_loong64_FTINTRM_L_D(block, REG_V_TEMP, src_reg);
            else
                host_loong64_FTINTRM_W_D(block, REG_V_TEMP, src_reg);
            break;
        default: /*X87_ROUNDING_CHOP*/
            if (is_quad)
                host_loong64_FTINTRZ_L_D(block, REG_V_TEMP, src_reg);
            else
                host_loong64_FTINTRZ_W_D(block, REG_V_TEMP, src_reg);
            break;
    }
    done = host_loong64_B_(block);
    host_loong64_branch_set_offset(slow, &block_write_data[block_pos]);
    host_loong64_VMOV_F(block, REG_V_TEMP, src_reg);
    host_loong64_call(block, is_quad ? codegen_fp_round_quad : codegen_fp_round);
    host_loong64_branch_set_offset(done, &block_write_data[block_pos]);
}

static int
codegen_MOV_INT_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_D(src_size)) {
        codegen_fp_to_int_fpr(block, uop, src_reg, 0);
        host_loong64_MOVFR2GR_S(block, dest_reg, REG_V_TEMP);
    } else if (REG_IS_W(dest_size) && REG_IS_D(src_size)) {
        codegen_fp_to_int_fpr(block, uop, src_reg, 0);
        host_loong64_MOVFR2GR_S(block, REG_TEMP, REG_V_TEMP);
        /*Word overflow or NaN stores the 16-bit integer indefinite (0x8000).
          LA64 ftintr*.w.d converts NaN to 0, so check unordered explicitly.*/
        host_loong64_SEXT_H(block, REG_TEMP2, REG_TEMP);
        host_loong64_XOR_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
        host_loong64_FCMP_D(block, 0, src_reg, src_reg, 8); /*cun*/
        host_loong64_MOVCF2GR(block, REG_TEMP3, 0);
        host_loong64_OR_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP3);
        host_loong64_MASKNEZ(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_loong64_mov_imm_w(block, REG_TEMP3, 0x8000);
        host_loong64_MASKEQZ(block, REG_TEMP3, REG_TEMP3, REG_TEMP2);
        host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP3);
        host_loong64_BFI_W(block, dest_reg, REG_TEMP, 0, 16);
    } else
        fatal("codegen_MOV_INT_DOUBLE %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_MOV_INT_DOUBLE_64(codeblock_t *block, uop_t *uop)
{
    int dest_reg    = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg     = HOST_REG_GET(uop->src_reg_a_real);
    int src_64_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int tag_reg     = HOST_REG_GET(uop->src_reg_c_real);
    int dest_size   = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size    = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_64_size = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_D(src_size) && REG_IS_Q(src_64_size)) {
        uint32_t *branch_offset;

        /*If TAG_UINT64 is set then the source is MM[] (raw int64 bits in
          an FPR). Otherwise it is a double in ST() and needs rounding to
          64-bit integer bits.*/
        host_loong64_VMOV_F(block, dest_reg, src_64_reg);
        host_loong64_ANDI(block, REG_TEMP, tag_reg, TAG_UINT64);
        branch_offset = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);

        codegen_fp_to_int_fpr(block, uop, src_reg, 1);
        host_loong64_VMOV_F(block, dest_reg, REG_V_TEMP);

        host_loong64_branch_set_offset(branch_offset, &block_write_data[block_pos]);
    } else
        fatal("codegen_MOV_INT_DOUBLE_64 %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_FP_CONTROL_SET(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_W(src_size)) {
        /*Store raw x87 RC (bits 11:10) into cpu_state.new_fp_control.*/
        host_loong64_UBFX_D(block, REG_TEMP, src_reg, 10, 2);
        host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.new_fp_control - (uintptr_t) &cpu_state);
        host_loong64_MOVX_IMM(block, REG_TEMP2, (uint64_t) (uintptr_t) &fpu_ferr);
        host_loong64_STR_W_IMM(block, REG_ZERO, REG_TEMP2, 0);
        host_loong64_MOVX_IMM(block, REG_TEMP2, (uint64_t) (uintptr_t) &fpu_ignne);
        host_loong64_STR_W_IMM(block, REG_ZERO, REG_TEMP2, 0);
    } else
        fatal("FP_CONTROL_SET %02x\n", uop->src_reg_a_real);

    return 0;
}

/* MMX values live in the low 64 bits of an LSX register.  Most packed
   operations therefore map one-for-one to LSX; the upper lanes are dead. */
static int
codegen_MMX_BINOP(codeblock_t *block, uop_t *uop)
{
    int d = HOST_REG_GET(uop->dest_reg_a_real);
    int a = HOST_REG_GET(uop->src_reg_a_real);
    int b = HOST_REG_GET(uop->src_reg_b_real);
    uint32_t op;

    if (!REG_IS_Q(IREG_GET_SIZE(uop->dest_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_b_real)))
        fatal("MMX_BINOP %08x %02x %02x %02x\n", uop->type, uop->dest_reg_a_real,
              uop->src_reg_a_real, uop->src_reg_b_real);

    switch (uop->type & UOP_MASK) {
        case UOP_PADDB & UOP_MASK:   op = 0x700a0000; break;
        case UOP_PADDW & UOP_MASK:   op = 0x700a8000; break;
        case UOP_PADDD & UOP_MASK:   op = 0x700b0000; break;
        case UOP_PADDSB & UOP_MASK:  op = 0x70460000; break;
        case UOP_PADDSW & UOP_MASK:  op = 0x70468000; break;
        case UOP_PADDUSB & UOP_MASK: op = 0x704a0000; break;
        case UOP_PADDUSW & UOP_MASK: op = 0x704a8000; break;
        case UOP_PSUBB & UOP_MASK:   op = 0x700c0000; break;
        case UOP_PSUBW & UOP_MASK:   op = 0x700c8000; break;
        case UOP_PSUBD & UOP_MASK:   op = 0x700d0000; break;
        case UOP_PSUBSB & UOP_MASK:  op = 0x70480000; break;
        case UOP_PSUBSW & UOP_MASK:  op = 0x70488000; break;
        case UOP_PSUBUSB & UOP_MASK: op = 0x704c0000; break;
        case UOP_PSUBUSW & UOP_MASK: op = 0x704c8000; break;
        case UOP_PCMPEQB & UOP_MASK: op = 0x70000000; break;
        case UOP_PCMPEQW & UOP_MASK: op = 0x70008000; break;
        case UOP_PCMPEQD & UOP_MASK: op = 0x70010000; break;
        case UOP_PCMPGTB & UOP_MASK: op = 0x70060000; { int t = a; a = b; b = t; } break;
        case UOP_PCMPGTW & UOP_MASK: op = 0x70068000; { int t = a; a = b; b = t; } break;
        case UOP_PCMPGTD & UOP_MASK: op = 0x70070000; { int t = a; a = b; b = t; } break;
        case UOP_PMULLW & UOP_MASK:  op = 0x70848000; break;
        case UOP_PMULHW & UOP_MASK:  op = 0x70868000; break;
        default: fatal("MMX_BINOP unknown %08x\n", uop->type); return 0;
    }
    host_loong64_LSX_3R(block, op, d, a, b);
    return 0;
}

static int
codegen_MMX_SHIFT(codeblock_t *block, uop_t *uop)
{
    int d = HOST_REG_GET(uop->dest_reg_a_real);
    int s = HOST_REG_GET(uop->src_reg_a_real);
    unsigned count = (unsigned) uop->imm_data;
    unsigned width;
    uint32_t op;
    int arithmetic = 0;

    if (!REG_IS_Q(IREG_GET_SIZE(uop->dest_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_a_real)))
        fatal("MMX_SHIFT %08x %02x %02x\n", uop->type, uop->dest_reg_a_real, uop->src_reg_a_real);

    switch (uop->type & UOP_MASK) {
        case UOP_PSLLW_IMM & UOP_MASK: width = 16; op = 0x732c4000; break;
        case UOP_PSLLD_IMM & UOP_MASK: width = 32; op = 0x732c8000; break;
        case UOP_PSLLQ_IMM & UOP_MASK: width = 64; op = 0x732d0000; break;
        case UOP_PSRLW_IMM & UOP_MASK: width = 16; op = 0x73304000; break;
        case UOP_PSRLD_IMM & UOP_MASK: width = 32; op = 0x73308000; break;
        case UOP_PSRLQ_IMM & UOP_MASK: width = 64; op = 0x73310000; break;
        case UOP_PSRAW_IMM & UOP_MASK: width = 16; op = 0x73344000; arithmetic = 1; break;
        case UOP_PSRAD_IMM & UOP_MASK: width = 32; op = 0x73348000; arithmetic = 1; break;
        default: fatal("MMX_SHIFT unknown %08x\n", uop->type); return 0;
    }
    if (!count)
        host_loong64_VMOV_F(block, d, s);
    else if (count >= width && !arithmetic)
        host_loong64_LSX_3R(block, 0x71270000, d, d, d); /* vxor.v */
    else {
        if (count >= width)
            count = width - 1;
        host_loong64_LSX_2RI(block, op, d, s, count);
    }
    return 0;
}

/*The MMX shifts by a register. The LSX shifts take their count modulo the
  element's width, so one past it is dealt with here: REG_TEMP2 is all ones for
  such a count and 0 otherwise, which makes it width - 1 for an arithmetic
  shift, and clears the result of a logical one.*/
static int
codegen_MMX_SHIFT_REG(codeblock_t *block, uop_t *uop)
{
    int      d = HOST_REG_GET(uop->dest_reg_a_real);
    int      s = HOST_REG_GET(uop->src_reg_a_real);
    int      c = HOST_REG_GET(uop->src_reg_b_real);
    int      width;
    uint32_t op;
    int      arithmetic = 0;

    if (!REG_IS_Q(IREG_GET_SIZE(uop->dest_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_b_real)))
        fatal("MMX_SHIFT_REG %08x %02x %02x %02x\n", uop->type, uop->dest_reg_a_real,
              uop->src_reg_a_real, uop->src_reg_b_real);

    switch (uop->type & UOP_MASK) {
        case UOP_PSLLW & UOP_MASK: width = 16; op = 0x70e88000; break; /* vsll.h */
        case UOP_PSLLD & UOP_MASK: width = 32; op = 0x70e90000; break; /* vsll.w */
        case UOP_PSLLQ & UOP_MASK: width = 64; op = 0x70e98000; break; /* vsll.d */
        case UOP_PSRLW & UOP_MASK: width = 16; op = 0x70ea8000; break; /* vsrl.h */
        case UOP_PSRLD & UOP_MASK: width = 32; op = 0x70eb0000; break; /* vsrl.w */
        case UOP_PSRLQ & UOP_MASK: width = 64; op = 0x70eb8000; break; /* vsrl.d */
        case UOP_PSRAW & UOP_MASK: width = 16; op = 0x70ec8000; arithmetic = 1; break; /* vsra.h */
        case UOP_PSRAD & UOP_MASK: width = 32; op = 0x70ed0000; arithmetic = 1; break; /* vsra.w */
        default: fatal("MMX_SHIFT_REG unknown %08x\n", uop->type); return 0;
    }

    host_loong64_MOVFR2GR_D(block, REG_TEMP, c);
    host_loong64_SLTUI(block, REG_TEMP2, REG_TEMP, width);
    host_loong64_ADDI_D(block, REG_TEMP2, REG_TEMP2, -1);
    if (arithmetic)
        host_loong64_OR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    /* vreplgr2vr.h/w/d */
    host_loong64_LSX_2R(block, (width == 16) ? 0x729f0400 : ((width == 32) ? 0x729f0800 : 0x729f0c00), REG_V_TEMP, REG_TEMP);
    host_loong64_LSX_3R(block, op, d, s, REG_V_TEMP);
    if (!arithmetic) {
        host_loong64_LSX_2R(block, 0x729f0c00, REG_V_TEMP, REG_TEMP2); /* vreplgr2vr.d */
        host_loong64_LSX_3R(block, 0x71280000, d, REG_V_TEMP, d);      /* vandn.v: d & ~mask */
    }
    return 0;
}

static int
codegen_MMX_UNPACK(codeblock_t *block, uop_t *uop)
{
    int d = HOST_REG_GET(uop->dest_reg_a_real);
    int a = HOST_REG_GET(uop->src_reg_a_real);
    int b = HOST_REG_GET(uop->src_reg_b_real);
    uint32_t op;
    int high = 0;

    if (!REG_IS_Q(IREG_GET_SIZE(uop->dest_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_b_real)))
        fatal("MMX_UNPACK %08x\n", uop->type);
    switch (uop->type & UOP_MASK) {
        case UOP_PUNPCKLBW & UOP_MASK: op = 0x711a0000; break;
        case UOP_PUNPCKLWD & UOP_MASK: op = 0x711a8000; break;
        case UOP_PUNPCKLDQ & UOP_MASK: op = 0x711b0000; break;
        case UOP_PUNPCKHBW & UOP_MASK: op = 0x711a0000; high = 1; break;
        case UOP_PUNPCKHWD & UOP_MASK: op = 0x711a8000; high = 1; break;
        case UOP_PUNPCKHDQ & UOP_MASK: op = 0x711b0000; high = 1; break;
        default: fatal("MMX_UNPACK unknown %08x\n", uop->type); return 0;
    }
    if (high) {
        /* Shift before overwriting d: d is normally also a. */
        host_loong64_LSX_2RI(block, 0x728e8000, REG_V_TEMP, a, 4);
        host_loong64_LSX_2RI(block, 0x728e8000, d, b, 4);
        host_loong64_LSX_3R(block, op, d, d, REG_V_TEMP);
    } else
        /* vilvl emits lanes from vk first, which is x86's a,b order. */
        host_loong64_LSX_3R(block, op, d, b, a);
    return 0;
}

/*Native LSX lowering for PACKSSWB, PACKSSDW, PACKUSWB:
  vilvl.d concatenates [a[63:0], b[63:0]] into the 128-bit vector (vk goes to
  low 64 bits, vj to high 64 bits), then vssrani.{b.h,h.w,bu.h} with imm=0
  saturates all 128 bits of vj into the low 64 bits of vd.*/
static int
codegen_MMX_PACK(codeblock_t *block, uop_t *uop)
{
    int      d = HOST_REG_GET(uop->dest_reg_a_real);
    int      a = HOST_REG_GET(uop->src_reg_a_real);
    int      b = HOST_REG_GET(uop->src_reg_b_real);
    uint32_t op;

    if (!REG_IS_Q(IREG_GET_SIZE(uop->dest_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_b_real)))
        fatal("MMX_PACK %08x\n", uop->type);
    switch (uop->type & UOP_MASK) {
        case UOP_PACKSSWB & UOP_MASK: op = 0x73604000; break; /* vssrani.b.h  */
        case UOP_PACKSSDW & UOP_MASK: op = 0x73608000; break; /* vssrani.h.w  */
        case UOP_PACKUSWB & UOP_MASK: op = 0x73644000; break; /* vssrani.bu.h */
        default: fatal("MMX_PACK unknown %08x\n", uop->type); return 0;
    }
    host_loong64_LSX_3R(block, 0x711b8000, d, b, a);  /* vilvl.d d, b, a */
    host_loong64_LSX_2RI(block, op, d, d, 0);         /* vssrani.* d, d, 0 */
    return 0;
}

/*Native LSX lowering for PMADDWD:
  vmulwev.w.h multiplies even signed int16 pairs into int32 lanes, then
  vmaddwod.w.h accumulates the odd signed int16 pairs. Stage through
  REG_V_TEMP when dest aliases a source so vmaddwod still sees both inputs.*/
static int
codegen_MMX_PMADDWD(codeblock_t *block, uop_t *uop)
{
    int d = HOST_REG_GET(uop->dest_reg_a_real);
    int a = HOST_REG_GET(uop->src_reg_a_real);
    int b = HOST_REG_GET(uop->src_reg_b_real);

    if (!REG_IS_Q(IREG_GET_SIZE(uop->dest_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_a_real)) ||
        !REG_IS_Q(IREG_GET_SIZE(uop->src_reg_b_real)))
        fatal("MMX_PMADDWD %08x\n", uop->type);
    if ((d == a) || (d == b)) {
        host_loong64_LSX_3R(block, 0x70908000, REG_V_TEMP, a, b); /* vmulwev.w.h  */
        host_loong64_LSX_3R(block, 0x70ae8000, REG_V_TEMP, a, b); /* vmaddwod.w.h */
        host_loong64_VMOV_F(block, d, REG_V_TEMP);
    } else {
        host_loong64_LSX_3R(block, 0x70908000, d, a, b);          /* vmulwev.w.h  */
        host_loong64_LSX_3R(block, 0x70ae8000, d, a, b);          /* vmaddwod.w.h */
    }
    return 0;
}

/* 3DNow! (AMD 21928). The values live in the low 64 bits of an LSX
   register exactly like MMX's, as two f32 lanes. Everything the manual
   layers on top of plain IEEE arithmetic - the zero-exponent rules, the
   destination-wins ties and NaN rules, the sign handling of PFRCP /
   PFRSQRT and the held-to-zero / maximum-normal masks - is compiled by
   the rop frontend (codegen_ops_3dnow.c), so each handler lowers one uop
   to straight LSX with the interpreter's (x86_ops_3dnow.h) and arm64's
   exact semantics. vilvl.w emits the vk lane first; vbitsel.v selects
   vk where the va bit is set. */

static int
codegen_PFADD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_loong64_LSX_3R(block, 0x71308000, dest_reg, src_reg_a, src_reg_b); /* vfadd.s */
    } else
        fatal("PFADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PFSUB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_loong64_LSX_3R(block, 0x71328000, dest_reg, src_reg_a, src_reg_b); /* vfsub.s */
    } else
        fatal("PFSUB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PFMUL(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_loong64_LSX_3R(block, 0x71388000, dest_reg, src_reg_a, src_reg_b); /* vfmul.s */
    } else
        fatal("PFMUL %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PFCMPEQ(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*The quiet cond gives an all-zero lane on NaN, as the
          interpreter's C == does (and +/-0 compare equal).*/
        host_loong64_LSX_3R(block, 0x0c520000, dest_reg, src_reg_a, src_reg_b); /* vfcmp.ceq.s */
    } else
        fatal("PFCMPEQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PFCMPGT(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*(a > b) as (b < a): the quiet cond is false on NaN, as the
          interpreter's C > is.*/
        host_loong64_LSX_3R(block, 0x0c510000, dest_reg, src_reg_b, src_reg_a); /* vfcmp.clt.s */
    } else
        fatal("PFCMPGT %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PFCMPGE(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*(a >= b) as (b <= a): quiet, so NaN gives an all-zero lane like
          the interpreter's C >=, and +/-0 are 'equal' both ways.*/
        host_loong64_LSX_3R(block, 0x0c530000, dest_reg, src_reg_b, src_reg_a); /* vfcmp.cle.s */
    } else
        fatal("PFCMPGE %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PFMAX(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*The destination unless the source is greater - a tie or a NaN
          keeps it, as the interpreter's C > does. The frontend's
          pf_zero_to_positive applies the zero-exponent and +0 rules
          after this. vbitsel.v is true 4-operand, so dest may alias
          either or both sources.*/
        host_loong64_LSX_3R(block, 0x0c510000, REG_V_TEMP, src_reg_a, src_reg_b);             /* vfcmp.clt.s: a < b */
        host_loong64_LSX_4R(block, 0x0d100000, dest_reg, src_reg_a, src_reg_b, REG_V_TEMP);   /* vbitsel.v */
    } else
        fatal("PFMAX %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PFMIN(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*As PFMAX: the destination unless the source is smaller (b < a).*/
        host_loong64_LSX_3R(block, 0x0c510000, REG_V_TEMP, src_reg_b, src_reg_a);             /* vfcmp.clt.s: b < a */
        host_loong64_LSX_4R(block, 0x0d100000, dest_reg, src_reg_a, src_reg_b, REG_V_TEMP);   /* vbitsel.v */
    } else
        fatal("PFMIN %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PFACC(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*dst[0] = a[0] + a[1], dst[1] = b[0] + b[1]. vilvl.w reads both
          sources into REG_V_TEMP as [a0, b0, a1, b1] before dest is
          written, so every aliasing case (including pfacc mm0, mm0 where
          dest == src_a == src_b) is safe.*/
        host_loong64_LSX_3R(block, 0x711b0000, REG_V_TEMP, src_reg_b, src_reg_a); /* vilvl.w: [a0, b0, a1, b1] */
        host_loong64_LSX_2RI(block, 0x73980000, dest_reg, REG_V_TEMP, 0xee);      /* vshuf4i.w: [a1, b1, a1, b1] */
        host_loong64_LSX_3R(block, 0x71308000, dest_reg, REG_V_TEMP, dest_reg);   /* vfadd.s: [a0+a1, b0+b1, ...] */
    } else
        fatal("PFACC %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PFNACC(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*dst[0] = a[0] - a[1], dst[1] = b[0] - b[1]; alias-safe as PFACC.*/
        host_loong64_LSX_3R(block, 0x711b0000, REG_V_TEMP, src_reg_b, src_reg_a); /* vilvl.w: [a0, b0, a1, b1] */
        host_loong64_LSX_2RI(block, 0x73980000, dest_reg, REG_V_TEMP, 0xee);      /* vshuf4i.w: [a1, b1, a1, b1] */
        host_loong64_LSX_3R(block, 0x71328000, dest_reg, REG_V_TEMP, dest_reg);   /* vfsub.s: [a0-a1, b0-b1, ...] */
    } else
        fatal("PFNACC %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PFPNACC(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*dst[0] = a[0] - a[1], dst[1] = b[0] + b[1]. Both sources are
          packed into REG_V_TEMP first ([a0, b0, a1, b1]), so dest may
          alias either or both sources.*/
        host_loong64_LSX_3R(block, 0x711b0000, REG_V_TEMP, src_reg_b, src_reg_a); /* vilvl.w: [a0, b0, a1, b1] */
        host_loong64_LSX_2RI(block, 0x72f7e000, dest_reg, REG_V_TEMP, 3);         /* vreplvei.w 3: [b1, b1, b1, b1] */
        host_loong64_LSX_3R(block, 0x71308000, dest_reg, REG_V_TEMP, dest_reg);   /* vfadd.s: lane1 = b0+b1 */
        host_loong64_LSX_2RI(block, 0x73840000, dest_reg, REG_V_TEMP, 0x02);      /* vextrins.w: lane0 = a1 */
        host_loong64_LSX_3R(block, 0x71328000, REG_V_TEMP, REG_V_TEMP, dest_reg); /* vfsub.s: lane0 = a0-a1 */
        host_loong64_LSX_2RI(block, 0x73840000, dest_reg, REG_V_TEMP, 0x00);      /* vextrins.w: lane0 = a0-a1 */
    } else
        fatal("PFPNACC %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PF2ID(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a)) {
        /* VFTINTRZ.W.S converts NaNs to zero. Clear the 23 fraction bits
           of NaNs to get infinities that saturate by sign as on the Athlon. */
        host_loong64_LSX_3R(block, 0x0c540000, REG_V_TEMP, src_reg_a, src_reg_a);  /* vfcmp.cun.s */
        host_loong64_LSX_2RI(block, 0x73308000, REG_V_TEMP, REG_V_TEMP, 9);        /* vsrli.w */
        host_loong64_LSX_3R(block, 0x71280000, REG_V_TEMP, REG_V_TEMP, src_reg_a); /* vandn.v */
        host_loong64_LSX_2R(block, 0x729e4800, dest_reg, REG_V_TEMP);              /* vftintrz.w.s */
    } else
        fatal("PF2ID %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_PI2FD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a)) {
        /*Signed i32 -> f32 per lane; FCSR.RM is never touched by this
          backend, so the host default (RN) rounds, like the arm64
          backend's SCVTF and the interpreter's (float) cast.*/
        host_loong64_LSX_2R(block, 0x729e0000, dest_reg, src_reg_a); /* vffint.s.w */
    } else
        fatal("PI2FD %02x\n", uop->dest_reg_a_real);

    return 0;
}

static int
codegen_PFRCP(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a)) {
        /*1.0f / src[0] by a real IEEE division, then lane0 duplicated -
          the arm64 backend's FDIV_S + DUP. The frontend's pf_estimate
          has already stripped the sign and duplicated the source lane,
          and applies the held-to-zero / maximum-normal masks after this
          uop; the dead lane1 divides 1.0f by +0.0f, whose only effect is
          a harmless FCSR flag.*/
        host_loong64_mov_imm_w(block, REG_TEMP, 0x3f800000); /* 1.0f */
        host_loong64_MOVGR2FR_W(block, REG_V_TEMP, REG_TEMP);
        host_loong64_LSX_3R(block, 0x713a8000, dest_reg, REG_V_TEMP, src_reg_a); /* vfdiv.s */
        host_loong64_LSX_2RI(block, 0x72f7e000, dest_reg, dest_reg, 0);          /* vreplvei.w 0 */
    } else
        fatal("PFRCP %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_PFRSQRT(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a)) {
        /*1.0 / sqrt(x) in double precision, rounded to single once, as
          the interpreter computes it; in single precision it would
          round twice. The frontend passes the magnitude (sign stripped,
          lane duplicated) and puts the sign back afterwards. The
          snapshot in REG_V_TEMP keeps dest aliasing src safe.*/
        host_loong64_FCVT_D_S(block, REG_V_TEMP, src_reg_a);
        host_loong64_FSQRT_D(block, REG_V_TEMP, REG_V_TEMP);
        host_loong64_mov_imm_w(block, REG_TEMP, 0x3f800000); /* 1.0f */
        host_loong64_MOVGR2FR_W(block, dest_reg, REG_TEMP);
        host_loong64_FCVT_D_S(block, dest_reg, dest_reg);
        host_loong64_FDIV_D(block, dest_reg, dest_reg, REG_V_TEMP);
        host_loong64_FCVT_S_D(block, dest_reg, dest_reg);
        host_loong64_LSX_2RI(block, 0x72f7e000, dest_reg, dest_reg, 0); /* vreplvei.w 0 */
    } else
        fatal("PFRSQRT %02x\n", uop->dest_reg_a_real);

    return 0;
}

static int
codegen_PSWAPD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a)) {
        /*dst[0] = src[1], dst[1] = src[0]. vshuf4i.w reads src fully
          before writing dest, so dest aliasing src is safe.*/
        host_loong64_LSX_2RI(block, 0x73980000, dest_reg, src_reg_a, 0xe1); /* vshuf4i.w: [src[1], src[0], ...] */
    } else
        fatal("PSWAPD %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_PMULHRW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*dst[i] = (int16)((a[i] * b[i] + 0x8000) >> 16). vmulwev.w.h
          multiplies the even halfwords of the 128-bit register, so each
          operand is first interleaved with itself - vilvl.h of the
          operand with itself makes [h0,h0,h1,h1,...] - which puts the
          four MMX word products (the low 64 bits' halfwords) into the
          even-halfword slots. vsrari.w rounds the arithmetic shift (its
          definition adds 2^(sa-1), exactly the interpreter's + 0x8000),
          and vpickev.h keeps each word's low halfword. Both sources are
          read before dest is first written, so dest aliasing src_a is
          safe (the interleave reads the operand fully before writing
          its duplicate) and dest never aliases src_b while it is live
          (the register allocator's guarantee, same as the arm64
          backend's PMULHRW).*/
        host_loong64_LSX_3R(block, 0x711a8000, REG_V_TEMP, src_reg_b, src_reg_b);  /* vilvl.h: b's halfwords in pairs */
        host_loong64_LSX_3R(block, 0x711a8000, dest_reg, src_reg_a, src_reg_a);   /* vilvl.h: a's halfwords in pairs */
        host_loong64_LSX_3R(block, 0x70908000, dest_reg, dest_reg, REG_V_TEMP);   /* vmulwev.w.h */
        host_loong64_LSX_2RI(block, 0x72a88000, dest_reg, dest_reg, 16);          /* vsrari.w 16 */
        host_loong64_LSX_3R(block, 0x711e8000, dest_reg, dest_reg, dest_reg);    /* vpickev.h */
    } else
        fatal("PMULHRW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PAVGUSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /*Unsigned per-byte average with rounding: (a + b + 1) >> 1, the
          interpreter's formula exactly (vavgr.bu, not truncating vavg.bu).*/
        host_loong64_LSX_3R(block, 0x706a0000, dest_reg, src_reg_a, src_reg_b); /* vavgr.bu */
    } else
        fatal("PAVGUSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

const uOpFn uop_handlers[UOP_MAX] = {
    /*Any uop without a handler below lands here and fatal()s in both
      debug and release builds.*/
    [0 ... UOP_MAX - 1] = codegen_UOP_UNIMPLEMENTED,

    [UOP_CALL_FUNC & UOP_MASK]                = codegen_CALL_FUNC,
    [UOP_CALL_FUNC_ORDERED & UOP_MASK]        = codegen_CALL_FUNC,
    [UOP_CALL_FUNC_RESULT & UOP_MASK]         = codegen_CALL_FUNC_RESULT,
    [UOP_CALL_FUNC_RESULT_ORDERED & UOP_MASK] = codegen_CALL_FUNC_RESULT,
    [UOP_CALL_INSTRUCTION_FUNC & UOP_MASK]    = codegen_CALL_INSTRUCTION_FUNC,
    [UOP_CALL_REP_STRING & UOP_MASK]          = codegen_CALL_INSTRUCTION_FUNC,
    [UOP_SMI_EXIT_IMM & UOP_MASK]             = codegen_SMI_EXIT_IMM,
    [UOP_SMI_EXIT & UOP_MASK]                 = codegen_SMI_EXIT_IMM,

    [UOP_JMP & UOP_MASK]      = codegen_JMP,
    [UOP_JMP_DEST & UOP_MASK] = codegen_JMP_DEST,

    [UOP_LOAD_SEG & UOP_MASK] = codegen_LOAD_SEG,

    [UOP_LOAD_FUNC_ARG_0 & UOP_MASK] = codegen_LOAD_FUNC_ARG0,
    [UOP_LOAD_FUNC_ARG_1 & UOP_MASK] = codegen_LOAD_FUNC_ARG1,
    [UOP_LOAD_FUNC_ARG_2 & UOP_MASK] = codegen_LOAD_FUNC_ARG2,
    [UOP_LOAD_FUNC_ARG_3 & UOP_MASK] = codegen_LOAD_FUNC_ARG3,

    [UOP_LOAD_FUNC_ARG_0_IMM & UOP_MASK] = codegen_LOAD_FUNC_ARG0_IMM,
    [UOP_LOAD_FUNC_ARG_1_IMM & UOP_MASK] = codegen_LOAD_FUNC_ARG1_IMM,
    [UOP_LOAD_FUNC_ARG_2_IMM & UOP_MASK] = codegen_LOAD_FUNC_ARG2_IMM,
    [UOP_LOAD_FUNC_ARG_3_IMM & UOP_MASK] = codegen_LOAD_FUNC_ARG3_IMM,

    [UOP_STORE_P_IMM & UOP_MASK]    = codegen_STORE_PTR_IMM,
    [UOP_STORE_P_IMM_8 & UOP_MASK]  = codegen_STORE_PTR_IMM_8,
    [UOP_LOAD_PTR_IDX & UOP_MASK]   = codegen_LOAD_PTR_IDX,
    [UOP_STORE_PTR_IDX & UOP_MASK]  = codegen_STORE_PTR_IDX,
    [UOP_STORE_PTR_REG & UOP_MASK]  = codegen_STORE_PTR_REG,
    [UOP_SWAP_PTR_IDX16 & UOP_MASK] = codegen_SWAP_PTR_IDX16,

    [UOP_MEM_LOAD_ABS & UOP_MASK]    = codegen_MEM_LOAD_ABS,
    [UOP_MEM_LOAD_REG & UOP_MASK]    = codegen_MEM_LOAD_REG,
    [UOP_MEM_LOAD_REG_EA & UOP_MASK] = codegen_MEM_LOAD_REG_EA,

    [UOP_MEM_STORE_ABS & UOP_MASK] = codegen_MEM_STORE_ABS,
    [UOP_MEM_STORE_REG & UOP_MASK] = codegen_MEM_STORE_REG,

    [UOP_MOV & UOP_MASK]         = codegen_MOV,
    [UOP_MOV_PTR & UOP_MASK]     = codegen_MOV_PTR,
    [UOP_MOV_IMM & UOP_MASK]     = codegen_MOV_IMM,
    [UOP_MOVSX & UOP_MASK]       = codegen_MOVSX,
    [UOP_MOVZX & UOP_MASK]       = codegen_MOVZX,
    [UOP_MOV_REG_PTR & UOP_MASK] = codegen_MOV_REG_PTR,
    [UOP_MOVZX_REG_PTR_8 & UOP_MASK]  = codegen_MOVZX_REG_PTR_8,
    [UOP_MOVZX_REG_PTR_16 & UOP_MASK] = codegen_MOVZX_REG_PTR_16,

    [UOP_ADD & UOP_MASK]       = codegen_ADD,
    [UOP_ADD_IMM & UOP_MASK]   = codegen_ADD_IMM,
    [UOP_ADD_LSHIFT & UOP_MASK] = codegen_ADD_LSHIFT,
    [UOP_AND & UOP_MASK]       = codegen_AND,
    [UOP_ANDN & UOP_MASK]      = codegen_ANDN,
    [UOP_AND_IMM & UOP_MASK]   = codegen_AND_IMM,
    [UOP_OR & UOP_MASK]        = codegen_OR,
    [UOP_OR_IMM & UOP_MASK]    = codegen_OR_IMM,
    [UOP_SUB & UOP_MASK]       = codegen_SUB,
    [UOP_SUB_IMM & UOP_MASK]   = codegen_SUB_IMM,
    [UOP_XOR & UOP_MASK]       = codegen_XOR,
    [UOP_XOR_IMM & UOP_MASK]   = codegen_XOR_IMM,

    [UOP_CMP_IMM_JZ & UOP_MASK] = codegen_CMP_IMM_JZ,

    /*FP (x87) support.*/
    [UOP_FADD & UOP_MASK]             = codegen_FADD,
    [UOP_FADD_RC_S & UOP_MASK]        = codegen_FADD_RC_S,
    [UOP_FSUB & UOP_MASK]             = codegen_FSUB,
    [UOP_FMUL & UOP_MASK]             = codegen_FMUL,
    [UOP_FDIV & UOP_MASK]             = codegen_FDIV,
    [UOP_FCOM & UOP_MASK]             = codegen_FCOM,
    [UOP_FCOM_SIGNED_ZERO & UOP_MASK] = codegen_FCOM_SIGNED_ZERO,
    [UOP_FCOM_CHKCOP & UOP_MASK]      = codegen_FCOM_CHKCOP,
    [UOP_FABS & UOP_MASK]             = codegen_FABS,
    [UOP_FCHS & UOP_MASK]             = codegen_FCHS,
    [UOP_FTST & UOP_MASK]             = codegen_FTST,
    [UOP_FSQRT & UOP_MASK]            = codegen_FSQRT,
    [UOP_FROUND_S & UOP_MASK]         = codegen_FROUND_S,
    [UOP_FROUND_RC_S & UOP_MASK]      = codegen_FROUND_RC_S,
    [UOP_FP_ENTER & UOP_MASK]         = codegen_FP_ENTER,
    [UOP_FP_ENTER_ORDERED & UOP_MASK] = codegen_FP_ENTER,
    [UOP_MMX_ENTER & UOP_MASK]        = codegen_MMX_ENTER,
    [UOP_FP_CONTROL_SET & UOP_MASK]   = codegen_FP_CONTROL_SET,

    [UOP_PADDB & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PADDW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PADDD & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PADDSB & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PADDSW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PADDUSB & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PADDUSW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PSUBB & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PSUBW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PSUBD & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PSUBSB & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PSUBSW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PSUBUSB & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PSUBUSW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PCMPEQB & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PCMPEQW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PCMPEQD & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PCMPGTB & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PCMPGTW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PCMPGTD & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PMULLW & UOP_MASK] = codegen_MMX_BINOP,
    [UOP_PMULHW & UOP_MASK] = codegen_MMX_BINOP,

    [UOP_PSLLW_IMM & UOP_MASK] = codegen_MMX_SHIFT,
    [UOP_PSLLD_IMM & UOP_MASK] = codegen_MMX_SHIFT,
    [UOP_PSLLQ_IMM & UOP_MASK] = codegen_MMX_SHIFT,
    [UOP_PSRAW_IMM & UOP_MASK] = codegen_MMX_SHIFT,
    [UOP_PSRAD_IMM & UOP_MASK] = codegen_MMX_SHIFT,
    [UOP_PSRLW_IMM & UOP_MASK] = codegen_MMX_SHIFT,
    [UOP_PSRLD_IMM & UOP_MASK] = codegen_MMX_SHIFT,
    [UOP_PSRLQ_IMM & UOP_MASK] = codegen_MMX_SHIFT,

    [UOP_PSLLW & UOP_MASK] = codegen_MMX_SHIFT_REG,
    [UOP_PSLLD & UOP_MASK] = codegen_MMX_SHIFT_REG,
    [UOP_PSLLQ & UOP_MASK] = codegen_MMX_SHIFT_REG,
    [UOP_PSRAW & UOP_MASK] = codegen_MMX_SHIFT_REG,
    [UOP_PSRAD & UOP_MASK] = codegen_MMX_SHIFT_REG,
    [UOP_PSRLW & UOP_MASK] = codegen_MMX_SHIFT_REG,
    [UOP_PSRLD & UOP_MASK] = codegen_MMX_SHIFT_REG,
    [UOP_PSRLQ & UOP_MASK] = codegen_MMX_SHIFT_REG,

    [UOP_PUNPCKLBW & UOP_MASK] = codegen_MMX_UNPACK,
    [UOP_PUNPCKLWD & UOP_MASK] = codegen_MMX_UNPACK,
    [UOP_PUNPCKLDQ & UOP_MASK] = codegen_MMX_UNPACK,
    [UOP_PUNPCKHBW & UOP_MASK] = codegen_MMX_UNPACK,
    [UOP_PUNPCKHWD & UOP_MASK] = codegen_MMX_UNPACK,
    [UOP_PUNPCKHDQ & UOP_MASK] = codegen_MMX_UNPACK,

    [UOP_PACKSSWB & UOP_MASK] = codegen_MMX_PACK,
    [UOP_PACKSSDW & UOP_MASK] = codegen_MMX_PACK,
    [UOP_PACKUSWB & UOP_MASK] = codegen_MMX_PACK,
    [UOP_PMADDWD & UOP_MASK]  = codegen_MMX_PMADDWD,

    /*3DNow! - the low 64 bits as two f32 lanes, like the MMX above.*/
    [UOP_PFADD & UOP_MASK]  = codegen_PFADD,
    [UOP_PFSUB & UOP_MASK]  = codegen_PFSUB,
    [UOP_PFMUL & UOP_MASK]  = codegen_PFMUL,
    [UOP_PFACC & UOP_MASK]  = codegen_PFACC,
    [UOP_PFNACC & UOP_MASK] = codegen_PFNACC,
    [UOP_PFPNACC & UOP_MASK] = codegen_PFPNACC,
    [UOP_PFCMPEQ & UOP_MASK] = codegen_PFCMPEQ,
    [UOP_PFCMPGE & UOP_MASK] = codegen_PFCMPGE,
    [UOP_PFCMPGT & UOP_MASK] = codegen_PFCMPGT,
    [UOP_PFMAX & UOP_MASK]  = codegen_PFMAX,
    [UOP_PFMIN & UOP_MASK]  = codegen_PFMIN,
    [UOP_PF2ID & UOP_MASK]  = codegen_PF2ID,
    [UOP_PI2FD & UOP_MASK]  = codegen_PI2FD,
    [UOP_PFRCP & UOP_MASK]  = codegen_PFRCP,
    [UOP_PFRSQRT & UOP_MASK] = codegen_PFRSQRT,
    [UOP_PSWAPD & UOP_MASK] = codegen_PSWAPD,
    [UOP_PMULHRW & UOP_MASK] = codegen_PMULHRW,
    [UOP_PAVGUSB & UOP_MASK] = codegen_PAVGUSB,

    [UOP_MEM_LOAD_SINGLE & UOP_MASK] = codegen_MEM_LOAD_SINGLE,
    [UOP_MEM_LOAD_DOUBLE & UOP_MASK] = codegen_MEM_LOAD_DOUBLE,
    [UOP_MEM_STORE_SINGLE & UOP_MASK] = codegen_MEM_STORE_SINGLE,
    [UOP_MEM_STORE_DOUBLE & UOP_MASK] = codegen_MEM_STORE_DOUBLE,

    [UOP_MOV_DOUBLE_INT & UOP_MASK]    = codegen_MOV_DOUBLE_INT,
    [UOP_MOV_INT_DOUBLE & UOP_MASK]    = codegen_MOV_INT_DOUBLE,
    [UOP_MOV_INT_DOUBLE_64 & UOP_MASK] = codegen_MOV_INT_DOUBLE_64,

    [UOP_CMP_IMM_JZ_DEST & UOP_MASK]       = codegen_CMP_IMM_JZ_DEST,
    [UOP_CMP_IMM_JZ_DEST_COLD & UOP_MASK]  = codegen_CMP_IMM_JZ_DEST,
    [UOP_TEST_IMM_JZ_DEST_COLD & UOP_MASK] = codegen_TEST_IMM_JZ_DEST,
    [UOP_CMP_IMM_JNZ_DEST & UOP_MASK]      = codegen_CMP_IMM_JNZ_DEST,
    [UOP_CMP_JB & UOP_MASK]                = codegen_CMP_JB,
    [UOP_CMP_JNBE & UOP_MASK]              = codegen_CMP_JNBE,
    [UOP_CMP_JNWITHIN & UOP_MASK]          = codegen_CMP_JNWITHIN,
    [UOP_CMN_IMM_JC & UOP_MASK]            = codegen_CMN_IMM_JC,
    [UOP_CMP_JNWITHIN_TOP & UOP_MASK]      = codegen_CMP_JNWITHIN_TOP,
    [UOP_FCMP_JWITHIN_DEST & UOP_MASK]     = codegen_FCMP_JWITHIN_DEST,
    [UOP_FCMP_JWITHIN_DEST_COLD & UOP_MASK] = codegen_FCMP_JWITHIN_DEST,
    [UOP_FDIV_JSLOW_DEST & UOP_MASK]       = codegen_FDIV_JSLOW_DEST,
    [UOP_FDIV_FLAGS_JSLOW_DEST & UOP_MASK] = codegen_FDIV_FLAGS_JSLOW_DEST,

    [UOP_CMP_JNB_DEST & UOP_MASK]  = codegen_CMP_JNB_DEST,
    [UOP_CMP_JNBE_DEST & UOP_MASK] = codegen_CMP_JNBE_DEST,
    [UOP_CMP_JNL_DEST & UOP_MASK]  = codegen_CMP_JNL_DEST,
    [UOP_CMP_JNLE_DEST & UOP_MASK] = codegen_CMP_JNLE_DEST,
    [UOP_CMP_JNO_DEST & UOP_MASK]  = codegen_CMP_JNO_DEST,
    [UOP_CMP_JNZ_DEST & UOP_MASK]  = codegen_CMP_JNZ_DEST,
    [UOP_CMP_JB_DEST & UOP_MASK]   = codegen_CMP_JB_DEST,
    [UOP_CMP_JBE_DEST & UOP_MASK]  = codegen_CMP_JBE_DEST,
    [UOP_CMP_JL_DEST & UOP_MASK]   = codegen_CMP_JL_DEST,
    [UOP_CMP_JLE_DEST & UOP_MASK]  = codegen_CMP_JLE_DEST,
    [UOP_CMP_JO_DEST & UOP_MASK]   = codegen_CMP_JO_DEST,
    [UOP_CMP_JZ_DEST & UOP_MASK]   = codegen_CMP_JZ_DEST,

    [UOP_TEST_JNS_DEST & UOP_MASK] = codegen_TEST_JNS_DEST,
    [UOP_TEST_JS_DEST & UOP_MASK]  = codegen_TEST_JS_DEST,

    [UOP_CMP_SET & UOP_MASK]           = codegen_CMP_SET,
    [UOP_TEST_SET & UOP_MASK]          = codegen_TEST_SET,
    [UOP_SELECT & UOP_MASK]            = codegen_SELECT,
    [UOP_UDIV & UOP_MASK]              = codegen_UDIV,
    [UOP_SDIV & UOP_MASK]              = codegen_SDIV,
    [UOP_SDIV_FITS & UOP_MASK]         = codegen_SDIV_FITS,
    [UOP_F80_FITS & UOP_MASK]          = codegen_F80_FITS,
    [UOP_F80_TO_DOUBLE & UOP_MASK]     = codegen_F80_TO_DOUBLE,
    [UOP_DOUBLE_NORMAL & UOP_MASK]     = codegen_DOUBLE_NORMAL,
    [UOP_F80_MANT & UOP_MASK]          = codegen_F80_MANT,
    [UOP_F80_EXP & UOP_MASK]           = codegen_F80_EXP,
    [UOP_FLAGS_REBUILD_LBT & UOP_MASK] = codegen_FLAGS_REBUILD_LBT,
    [UOP_BSWAP & UOP_MASK]             = codegen_BSWAP,
    [UOP_IMUL & UOP_MASK]     = codegen_IMUL,
    [UOP_IMUL_OV & UOP_MASK]  = codegen_IMUL_OV,
    [UOP_MUL_HI & UOP_MASK]   = codegen_MUL_HI,
    [UOP_IMUL_HI & UOP_MASK]  = codegen_IMUL_HI,
    [UOP_BSF & UOP_MASK]      = codegen_BSF,
    [UOP_BSR & UOP_MASK]      = codegen_BSR,

    [UOP_SAR & UOP_MASK]       = codegen_SAR,
    [UOP_SAR_IMM & UOP_MASK]   = codegen_SAR_IMM,
    [UOP_SHL & UOP_MASK]       = codegen_SHL,
    [UOP_SHL_IMM & UOP_MASK]   = codegen_SHL_IMM,
    [UOP_SHR & UOP_MASK]       = codegen_SHR,
    [UOP_SHR_IMM & UOP_MASK]   = codegen_SHR_IMM,
    [UOP_ROL & UOP_MASK]       = codegen_ROL,
    [UOP_ROL_IMM & UOP_MASK]   = codegen_ROL_IMM,
    [UOP_ROR & UOP_MASK]       = codegen_ROR,
    [UOP_ROR_IMM & UOP_MASK]   = codegen_ROR_IMM,

    [UOP_MEM_STORE_IMM_8 & UOP_MASK]  = codegen_MEM_STORE_IMM_8,
    [UOP_MEM_STORE_IMM_16 & UOP_MASK] = codegen_MEM_STORE_IMM_16,
    [UOP_MEM_STORE_IMM_32 & UOP_MASK] = codegen_MEM_STORE_IMM_32,

    [UOP_NOP_BARRIER & UOP_MASK] = codegen_NOP,

#ifdef DEBUG_EXTRA
    [UOP_LOG_INSTR & UOP_MASK] = codegen_LOG_INSTR,
#endif
};

#endif
