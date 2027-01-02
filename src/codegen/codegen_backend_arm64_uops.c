#if defined __aarch64__ || defined _M_ARM64

#    include <stdint.h>
#    include <86box/86box.h>
#    include "cpu.h"
#    include <86box/mem.h>
#    include <86box/plat_unused.h>

#    include "x86.h"
#    include "x86seg_common.h"
#    include "x86seg.h"
#    include "x87_sf.h"
#    include "x87.h"
#    include "x87_add_rc.h"
#    include "386_common.h"
#    include "codegen.h"
#    include "codegen_backend.h"
#    include "codegen_backend_arm64_defs.h"
#    include "codegen_backend_arm64_ops.h"
#    include "codegen_ir.h"

#    define OFFSET19(offset)  (((offset >> 2) << 5) & 0x00ffffe0)

#    define HOST_REG_GET(reg) (IREG_GET_REG(reg) & 0x1f)

#    define REG_IS_L(size)    (size == IREG_SIZE_L)
#    define REG_IS_W(size)    (size == IREG_SIZE_W)
#    define REG_IS_B(size)    (size == IREG_SIZE_B)
#    define REG_IS_BH(size)   (size == IREG_SIZE_BH)
#    define REG_IS_D(size)    (size == IREG_SIZE_D)
#    define REG_IS_Q(size)    (size == IREG_SIZE_Q)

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
        host_arm64_ADD_REG(block, dest_reg, src_reg_a, src_reg_b, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_ADD_REG(block, REG_TEMP, src_reg_a, src_reg_b, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_ADD_REG(block, REG_TEMP, src_reg_a, src_reg_b, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b)) {
        host_arm64_ADD_REG_LSR(block, REG_TEMP, src_reg_a, src_reg_b, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_ADD_REG_LSR(block, REG_TEMP, src_reg_b, src_reg_a, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg_a, 0x0000ff00);
        host_arm64_ADD_REG(block, REG_TEMP, REG_TEMP, src_reg_b, 0);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("ADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_ADD_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_ADD_IMM(block, REG_TEMP, src_reg, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_ADD_IMM(block, REG_TEMP, src_reg, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_ADD_IMM(block, REG_TEMP, src_reg, uop->imm_data << 8);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("ADD_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_ADD_LSHIFT(codeblock_t *block, uop_t *uop)
{
    host_arm64_ADD_REG(block, uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->imm_data);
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
        host_arm64_AND_REG_V(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_AND_REG(block, dest_reg, src_reg_a, src_reg_b, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_ORR_IMM(block, REG_TEMP, src_reg_b, 0xffff0000);
        host_arm64_AND_REG(block, dest_reg, src_reg_a, REG_TEMP, 0);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_ORR_IMM(block, REG_TEMP, src_reg_b, 0xffffff00);
        host_arm64_AND_REG(block, dest_reg, src_reg_a, REG_TEMP, 0);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_ORR_IMM(block, REG_TEMP, src_reg_b, 0xffff00ff);
        host_arm64_AND_REG_ASR(block, dest_reg, src_reg_a, REG_TEMP, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_ORR_IMM(block, REG_TEMP, src_reg_b, 0xffffff00);
        host_arm64_AND_REG_ROR(block, dest_reg, src_reg_a, REG_TEMP, 24);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_ORR_IMM(block, REG_TEMP, src_reg_b, 0xffff00ff);
        host_arm64_AND_REG(block, dest_reg, src_reg_a, REG_TEMP, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_AND_REG(block, REG_TEMP, src_reg_a, src_reg_b, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_AND_REG(block, REG_TEMP, src_reg_a, src_reg_b, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b)) {
        host_arm64_ORR_IMM(block, REG_TEMP, src_reg_b, 0xffff00ff);
        host_arm64_AND_REG_ROR(block, REG_TEMP, src_reg_a, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_ORR_IMM(block, REG_TEMP, src_reg_a, 0xffff00ff);
        host_arm64_AND_REG_ROR(block, REG_TEMP, src_reg_b, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_arm64_AND_REG(block, REG_TEMP, src_reg_a, src_reg_b, 0);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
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
        host_arm64_AND_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size) && dest_reg == src_reg) {
        /*The widened mask keeps the other bits of the destination only when
          it is also the source; with another source they would come from
          that register, so the general case below inserts the result.*/
        host_arm64_AND_IMM(block, dest_reg, src_reg, uop->imm_data | 0xffff0000);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size) && dest_reg == src_reg) {
        host_arm64_AND_IMM(block, dest_reg, src_reg, uop->imm_data | 0xffffff00);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size) && dest_reg == src_reg) {
        host_arm64_AND_IMM(block, dest_reg, src_reg, (uop->imm_data << 8) | 0xffff00ff);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_MOV_REG_LSR(block, REG_TEMP, src_reg, 8);
        host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_MOV_REG_LSR(block, REG_TEMP, src_reg, 8);
        host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("AND_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_ANDN(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_BIC_REG_V(block, dest_reg, src_reg_b, src_reg_a);
    } else
        fatal("ANDN %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

/*An exit that adds add to cycles first (uop->imm_data2), with no entry for it
  (codegen_exit_dest): the add in its own arm, which the path that goes on
  branches over. Every exit is an order barrier at least, so cycles is in
  memory.*/
#define EXIT_ARM_SIZE 48

static void
codegen_exit_add(codeblock_t *block, int add)
{
    const int offset = (uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state;

    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, offset);
    host_arm64_ADD_IMM(block, REG_TEMP, REG_TEMP, add);
    host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, offset);
}

static void
codegen_exit_arm(codeblock_t *block, int add, void *route)
{
    codegen_exit_add(block, add);
    host_arm64_jump(block, (uintptr_t) route);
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

    /*One exit per lazy uop, and no more lazy uops with stores than lists*/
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

/*Equal stubs (lazy_stubs_match) hash alike*/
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
    /*The first stub of each set of equal ones, chained by hash: a later
      stub equal to it takes its code*/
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
            next[i]  = first[h];
            first[h] = i;
            void *dest = codegen_exit_dest(stub->route, stub->add);

            codegen_alloc(block, 4);
            stub->addr = &block_write_data[block_pos];
            codegen_reg_lazy_stores(block, stub->list);
            if (dest)
                host_arm64_jump(block, (uintptr_t) dest);
            else {
                codegen_alloc(block, EXIT_ARM_SIZE);
                codegen_exit_arm(block, stub->add, stub->route);
            }
        }
        host_arm64_branch_set_offset(stub->patch, stub->addr);
    }
    nr_lazy_stubs = 0;
}

/*CBNZ reg to route, charging what add adds on the way*/
static void
codegen_exit_CBNZ_add(codeblock_t *block, int add, int reg, void *route)
{
    void     *dest = codegen_exit_dest(route, add);
    uint32_t *skip;

    if (codegen_lazy_site && codegen_lazy_site->nr) {
        codegen_lazy_exit(add, host_arm64_CBNZ_(block, reg), route);
        return;
    }
    if (dest) {
        host_arm64_CBNZ(block, reg, (uintptr_t) dest);
        return;
    }
    codegen_alloc(block, EXIT_ARM_SIZE);
    skip = host_arm64_CBZ_SHORT_(block, reg);
    codegen_exit_arm(block, add, route);
    host_arm64_short_branch_set_offset(skip, &block_write_data[block_pos]);
}

/*The same, charging what uop->imm_data2 adds*/
static void
codegen_exit_CBNZ(codeblock_t *block, uop_t *uop, int reg, void *route)
{
    codegen_exit_CBNZ_add(block, uop->imm_data2, reg, route);
}

/*B.EQ to uop->p, the same way*/
static void
codegen_exit_BEQ(codeblock_t *block, uop_t *uop)
{
    void     *dest = codegen_exit_dest(uop->p, uop->imm_data2);
    uint32_t *skip;

    if (codegen_lazy_site && codegen_lazy_site->nr) {
        codegen_lazy_exit(uop->imm_data2, host_arm64_BEQ_(block), uop->p);
        return;
    }
    if (dest) {
        host_arm64_BEQ(block, dest);
        return;
    }
    codegen_alloc(block, EXIT_ARM_SIZE);
    skip = host_arm64_BNE_SHORT_(block);
    codegen_exit_arm(block, uop->imm_data2, uop->p);
    host_arm64_short_branch_set_offset(skip, &block_write_data[block_pos]);
}

/*A conditional branch to uop->p from branch (host_arm64_BCC_ and the like:
  a B.cond over a B, which host_arm64_branch_set_offset turns into one
  B.cond when it reaches), the same way. Without an entry the branch goes to
  the arm, which the path that goes on jumps over.*/
static void
codegen_exit_Bcond(codeblock_t *block, uop_t *uop, uint32_t *(*branch)(codeblock_t *block))
{
    void     *dest = codegen_exit_dest(uop->p, uop->imm_data2);
    uint32_t *jump_p;
    uint32_t *skip;
    void     *arm;

    if (codegen_lazy_site && codegen_lazy_site->nr) {
        codegen_lazy_exit(uop->imm_data2, branch(block), uop->p);
        return;
    }
    if (dest) {
        jump_p = branch(block);
        host_arm64_branch_set_offset(jump_p, dest);
        return;
    }
    codegen_alloc(block, 16 + EXIT_ARM_SIZE);
    jump_p = branch(block);
    skip   = host_arm64_B_(block);
    arm    = &block_write_data[block_pos];
    codegen_exit_arm(block, uop->imm_data2, uop->p);
    host_arm64_branch_set_offset(skip, &block_write_data[block_pos]);
    host_arm64_branch_set_offset(jump_p, arm);
}

static int
codegen_CALL_FUNC(codeblock_t *block, uop_t *uop)
{
    host_arm64_call(block, uop->p);

    return 0;
}

static int
codegen_CALL_FUNC_RESULT(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (!REG_IS_L(dest_size))
        fatal("CALL_FUNC_RESULT %02x\n", uop->dest_reg_a_real);
    host_arm64_call(block, uop->p);
    host_arm64_MOV_REG(block, dest_reg, REG_W0, 0);

    return 0;
}

static int
codegen_CALL_INSTRUCTION_FUNC(codeblock_t *block, uop_t *uop)
{
    host_arm64_mov_imm(block, REG_ARG0, uop->imm_data);
    host_arm64_call(block, uop->p);
    codegen_exit_CBNZ(block, uop, REG_X0, codegen_exit_rout);

    return 0;
}

/*Leave the block for an SMI the instruction raised, with pc set after it,
  taken from the immediate for SMI_EXIT_IMM. The branch over the exit is
  the only cost while none is pending.*/
static int
codegen_SMI_EXIT_IMM(codeblock_t *block, uop_t *uop)
{
    void     *dest = codegen_exit_dest(codegen_exit_rout, uop->imm_data2);
    uint32_t *branch_ptr;

    host_arm64_LDRB_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state._smi_line - (uintptr_t) &cpu_state);
    host_arm64_CMP_IMM(block, REG_TEMP, 0);
    branch_ptr = host_arm64_BEQ_(block);
    if (uop->type & UOP_TYPE_PARAMS_IMM) {
        host_arm64_mov_imm(block, REG_TEMP, uop->imm_data);
        host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.pc - (uintptr_t) &cpu_state);
    }
    /*Charging what the block's end would (uop->imm_data2)*/
    if (dest)
        host_arm64_B(block, dest);
    else
        codegen_exit_arm(block, uop->imm_data2, codegen_exit_rout);
    host_arm64_branch_set_offset(branch_ptr, &block_write_data[block_pos]);

    return 0;
}

static int
codegen_CMP_IMM_JZ(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_arm64_CMP_IMM(block, src_reg, uop->imm_data);
    } else
        fatal("CMP_IMM_JZ %02x\n", uop->src_reg_a_real);
    codegen_exit_BEQ(block, uop);

    return 0;
}

static int
codegen_CMP_IMM_JNZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_arm64_CMP_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_W(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, 0xffff);
        host_arm64_CMP_IMM(block, REG_TEMP, uop->imm_data);
    } else
        fatal("CMP_IMM_JNZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BNE_(block);

    return 0;
}
static int
codegen_CMP_IMM_JZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_arm64_CMP_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_W(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, 0xffff);
        host_arm64_CMP_IMM(block, REG_TEMP, uop->imm_data);
    } else
        fatal("CMP_IMM_JZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BEQ_(block);

    return 0;
}

static int
codegen_TEST_IMM_JZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size) || REG_IS_W(src_size))
        host_arm64_TST_IMM(block, src_reg, uop->imm_data);
    else
        fatal("TEST_IMM_JZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BEQ_(block);

    return 0;
}

static int
codegen_CMP_JB(codeblock_t *block, uop_t *uop)
{
    int       src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int       src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int       src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int       src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else
        fatal("CMP_JB %02x\n", uop->src_reg_a_real);

    codegen_exit_Bcond(block, uop, host_arm64_BCC_);

    return 0;
}
static int
codegen_CMP_JNBE(codeblock_t *block, uop_t *uop)
{
    int       src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int       src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int       src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int       src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else
        fatal("CMP_JNBE %02x\n", uop->src_reg_a_real);

    codegen_exit_Bcond(block, uop, host_arm64_BHI_);

    return 0;
}

/*The compare with the low limit sets the flags; the conditional compare of
  the operand's last byte with the high limit runs only when that passed
  (CS), and otherwise sets C alone, which fails as HI does*/
static int
codegen_CMP_JNWITHIN(codeblock_t *block, uop_t *uop)
{
    int       src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int       lo_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int       hi_reg   = HOST_REG_GET(uop->src_reg_c_real);
    int       src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int       lo_size  = IREG_GET_SIZE(uop->src_reg_b_real);
    int       hi_size  = IREG_GET_SIZE(uop->src_reg_c_real);

    if (REG_IS_L(src_size) && REG_IS_L(lo_size) && REG_IS_L(hi_size)) {
        host_arm64_CMP_REG(block, src_reg, lo_reg);
        if (uop->imm_data) {
            host_arm64_ADD_IMM(block, REG_TEMP, src_reg, uop->imm_data);
            host_arm64_CCMP_REG_CS(block, REG_TEMP, hi_reg, 2);
        } else
            host_arm64_CCMP_REG_CS(block, src_reg, hi_reg, 2);
    } else
        fatal("CMP_JNWITHIN %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    codegen_exit_Bcond(block, uop, host_arm64_BHI_);

    return 0;
}

/*B.CS to uop->p as codegen_exit_Bcond, but as the one B.CS alone when its
  target or the target's veneer is in range*/
static void
codegen_exit_BCS(codeblock_t *block, uop_t *uop)
{
    void *dest = codegen_exit_dest(uop->p, uop->imm_data2);

    if (!(codegen_lazy_site && codegen_lazy_site->nr) && dest && host_arm64_BCS_near(block, dest))
        return;
    codegen_exit_Bcond(block, uop, host_arm64_BCS_);
}

static int
codegen_CMN_IMM_JC(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size))
        host_arm64_CMN_IMM(block, src_reg, uop->imm_data);
    else
        fatal("CMN_IMM_JC %02x\n", uop->src_reg_a_real);

    codegen_exit_BCS(block, uop);

    return 0;
}

/*The compare with the low limit sets C when that passed; the conditional
  compare-negative then sets C as the add of imm carries, and otherwise sets
  C alone, which fails as the carry does*/
static int
codegen_CMP_JNWITHIN_TOP(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int lo_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int lo_size  = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size) && REG_IS_L(lo_size)) {
        host_arm64_CMP_REG(block, src_reg, lo_reg);
        host_arm64_CCMN_IMM_CS(block, src_reg, uop->imm_data, 2);
    } else
        fatal("CMP_JNWITHIN_TOP %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);

    codegen_exit_BCS(block, uop);

    return 0;
}

/*The compare with the low bound sets the flags; the conditional compare
  with the high bound runs only when the value is above it (GT, which a NaN
  fails), and otherwise sets V alone, which fails GT as well*/
static int
codegen_FCMP_JWITHIN_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg    = HOST_REG_GET(uop->src_reg_a_real);
    int lo_reg     = HOST_REG_GET(uop->src_reg_b_real);
    int hi_reg     = HOST_REG_GET(uop->src_reg_c_real);
    int src_size   = IREG_GET_SIZE(uop->src_reg_a_real);
    int lo_size    = IREG_GET_SIZE(uop->src_reg_b_real);
    int hi_size    = IREG_GET_SIZE(uop->src_reg_c_real);

    if (REG_IS_D(src_size) && REG_IS_D(lo_size) && REG_IS_D(hi_size)) {
        host_arm64_FCMP_D(block, src_reg, lo_reg);
        host_arm64_FCCMP_D_GT(block, hi_reg, src_reg, 1);
    } else
        fatal("FCMP_JWITHIN_DEST %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    uop->p = host_arm64_BGT_(block);

    return 0;
}

/*The exponent window of x87_divide_fast, 553 <= e <= 1493 for both operands,
  a memory operand of the single kind held to the single's normal range
  (e >= 897: a denormal single raises DE, which the software divide does);
  a quotient with a zero fraction, a power of two, goes there as well*/
static int
codegen_FDIV_JSLOW_DEST(codeblock_t *block, uop_t *uop)
{
    int       num_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int       den_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int       q_reg    = HOST_REG_GET(uop->src_reg_c_real);
    int       num_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int       den_size = IREG_GET_SIZE(uop->src_reg_b_real);
    int       q_size   = IREG_GET_SIZE(uop->src_reg_c_real);
    int       kind     = (uop->imm_data >> 11) & 3;
    int       lo_num   = ((uop->imm_data & 0x200) && (kind == 1)) ? 897 : 553;
    int       lo_den   = ((uop->imm_data & 0x400) && (kind == 1)) ? 897 : 553;
    uint32_t *fail_num;
    uint32_t *fail_den;
    uint32_t *fail_p5 = NULL;
    uint32_t *fail_q;
    uint32_t *ok;

    if (!(REG_IS_D(num_size) && REG_IS_D(den_size) && REG_IS_D(q_size)))
        fatal("FDIV_JSLOW_DEST %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    host_arm64_FMOV_Q_D(block, REG_TEMP, num_reg);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 52, 11);
    host_arm64_SUB_IMM(block, REG_TEMP, REG_TEMP, lo_num);
    host_arm64_CMP_IMM(block, REG_TEMP, 1493 - lo_num);
    fail_num = host_arm64_BHI_(block);
    host_arm64_FMOV_Q_D(block, REG_TEMP, den_reg);
    /* Each of the five faulty P5 prefixes ends in six ones. Only emit
       this filter for affected CPUs. The slow path checks all ten bits. */
    if (cpu_has_fdiv_bug) {
        host_arm64_UBFX_X(block, REG_TEMP2, REG_TEMP, 42, 6);
        host_arm64_CMP_IMM(block, REG_TEMP2, 63);
        fail_p5 = host_arm64_BEQ_(block);
    }
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 52, 11);
    host_arm64_SUB_IMM(block, REG_TEMP, REG_TEMP, lo_den);
    host_arm64_CMP_IMM(block, REG_TEMP, 1493 - lo_den);
    fail_den = host_arm64_BHI_(block);
    /* the fraction: its upper 20 bits from the X view, the lower 32 from the S view */
    host_arm64_FMOV_Q_D(block, REG_TEMP, q_reg);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 32, 20);
    host_arm64_FMOV_W_S(block, REG_TEMP2, q_reg);
    host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2, 0);
    host_arm64_CMP_IMM(block, REG_TEMP, 0);
    fail_q = host_arm64_BEQ_(block);
    ok = host_arm64_B_(block);

    if (fail_p5)
        host_arm64_branch_set_offset(fail_p5, &block_write_data[block_pos]);
    host_arm64_branch_set_offset(fail_num, &block_write_data[block_pos]);
    host_arm64_branch_set_offset(fail_den, &block_write_data[block_pos]);
    host_arm64_branch_set_offset(fail_q, &block_write_data[block_pos]);
    uop->p = host_arm64_B_(block);
    host_arm64_branch_set_offset(ok, &block_write_data[block_pos]);

    return 0;
}

/*The status bits of a divide finished from the host quotient
  (x87_divide_fast): r = num - q * den is exact inside the window, PE is
  r != 0 and C1 a rounding up in magnitude, r and num of opposite signs. At
  24 bits the quotient rounds once more, to single: a single-precision
  midpoint with r != 0, or a single that is not normal, is the software
  divide's; when the single differs from the quotient the flags are that
  rounding's, C1 for the larger magnitude. At 64 bits they are the rounding's
  to that precision, from the distance to the exact quotient in its units: one
  of 1024 or more, or too near a tie or a value of the format, is the software
  divide's. PE raised while unmasked is the software divide's too, which
  raises it as the interpreter does.*/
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

    host_arm64_FMSUB_D(block, REG_V_TEMP, q_reg, den_reg, num_reg);
    if (pc64) {
        /* r == 0: exact, no flags */
        host_arm64_MOVZ_IMM(block, dest_reg, 0);
        host_arm64_FCMP_D_ZERO(block, REG_V_TEMP);
        same = host_arm64_BEQ_(block);
        /* t = (r / den) * 2^(1086 - q's biased exponent): x - q in units of the
           64-bit grid. V1 = n, t to an integer, and V_TEMP = t - n */
        host_arm64_FDIV_D(block, REG_V_TEMP, REG_V_TEMP, den_reg);
        host_arm64_FMOV_Q_D(block, REG_TEMP, q_reg);
        host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 52, 11);
        host_arm64_MOVZ_IMM(block, REG_TEMP2, 2109);
        host_arm64_SUB_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP, 0);
        host_arm64_ORRX_REG(block, REG_TEMP2, REG_XZR, REG_TEMP2, 52);
        host_arm64_FMOV_D_Q(block, REG_V1, REG_TEMP2);
        host_arm64_FMUL_D(block, REG_V_TEMP, REG_V_TEMP, REG_V1);
        host_arm64_FRINTX_D(block, REG_V1, REG_V_TEMP);
        host_arm64_FSUB_D(block, REG_V_TEMP, REG_V_TEMP, REG_V1);
        /* |n| >= 1024, or |t - n| below 2^-20 or above 0.5 - 2^-20, by their
           upper halves */
        host_arm64_FMOV_Q_D(block, REG_TEMP, REG_V1);
        host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 32, 31);
        host_arm64_CMP_IMM(block, REG_TEMP, 0x40900000);
        fail_big = host_arm64_BCS_(block);
        host_arm64_FMOV_Q_D(block, REG_TEMP, REG_V_TEMP);
        host_arm64_UBFX_X(block, REG_TEMP2, REG_TEMP, 32, 31);
        host_arm64_SUB_IMM(block, REG_TEMP2, REG_TEMP2, 0x3eb00000);
        host_arm64_CMP_IMM(block, REG_TEMP2, 0x3fdffffc - 0x3eb00000);
        fail_near = host_arm64_BCS_(block);
        /* C1: t - n and q of opposite signs */
        host_arm64_FMOV_Q_D(block, REG_TEMP2, q_reg);
        host_arm64_EORX_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2, 0);
        host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 63, 1);
        host_arm64_MOV_REG(block, REG_TEMP, REG_TEMP, 9);
        host_arm64_ORR_IMM(block, dest_reg, REG_TEMP, FPU_SW_Precision);
        host_arm64_branch_set_offset(same, &block_write_data[block_pos]);
        goto check_pe;
    }
    host_arm64_FMOV_Q_D(block, REG_TEMP, REG_V_TEMP);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 63, 1);
    host_arm64_FMOV_Q_D(block, REG_TEMP2, num_reg);
    host_arm64_UBFX_X(block, REG_TEMP2, REG_TEMP2, 63, 1);
    host_arm64_EOR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2, 0);
    host_arm64_MOV_REG(block, REG_TEMP, REG_TEMP, 9);
    host_arm64_ORR_IMM(block, REG_TEMP, REG_TEMP, FPU_SW_Precision);
    if (pc24) {
        /* zero below the single's midpoint bit: fraction bits 28..0 = 1 0...0 */
        host_arm64_FMOV_W_S(block, REG_TEMP2, q_reg);
        host_arm64_AND_IMM(block, REG_TEMP2, REG_TEMP2, 0x1fffffff);
        host_arm64_EOR_IMM(block, REG_TEMP2, REG_TEMP2, 0x10000000);
    }
    host_arm64_FCMP_D_ZERO(block, REG_V_TEMP);
    host_arm64_MOVZ_IMM(block, dest_reg, 0);
    host_arm64_CSEL_NE(block, dest_reg, REG_TEMP, dest_reg);
    if (pc24) {
        /* with r == 0 the midpoint is no concern: REG_TEMP is not zero */
        host_arm64_CSEL_NE(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
        host_arm64_CMP_IMM(block, REG_TEMP2, 0);
        fail_mid = host_arm64_BEQ_(block);
        host_arm64_FCVT_S_D(block, REG_V_TEMP, q_reg);
        host_arm64_FMOV_W_S(block, REG_TEMP2, REG_V_TEMP);
        host_arm64_UBFX(block, REG_TEMP2, REG_TEMP2, 23, 8);
        host_arm64_SUB_IMM(block, REG_TEMP2, REG_TEMP2, 1);
        host_arm64_CMP_IMM(block, REG_TEMP2, 253);
        fail_sub = host_arm64_BHI_(block);
        host_arm64_FCVT_D_S(block, REG_V_TEMP, REG_V_TEMP);
        host_arm64_FCMP_D(block, REG_V_TEMP, q_reg);
        same = host_arm64_BEQ_(block);
        host_arm64_MOVZ_IMM(block, REG_TEMP2, FPU_SW_Precision);
        host_arm64_ORR_IMM(block, REG_TEMP, REG_TEMP2, FPU_SW_C1);
        host_arm64_CSEL_GT(block, dest_reg, REG_TEMP, REG_TEMP2);
        host_arm64_CSEL_LT(block, REG_TEMP2, REG_TEMP, REG_TEMP2);
        host_arm64_FMOV_Q_D(block, REG_TEMP, q_reg);
        host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 63, 1);
        host_arm64_CMP_IMM(block, REG_TEMP, 0);
        host_arm64_CSEL_NE(block, dest_reg, REG_TEMP2, dest_reg);
        host_arm64_branch_set_offset(same, &block_write_data[block_pos]);
    }
check_pe:
    host_arm64_LDRH_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.npxc - (uintptr_t) &cpu_state);
    host_arm64_EOR_IMM(block, REG_TEMP, REG_TEMP, FPU_SW_Precision);
    host_arm64_AND_REG(block, REG_TEMP, REG_TEMP, dest_reg, 0);
    host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, FPU_SW_Precision);
    host_arm64_CMP_IMM(block, REG_TEMP, 0);
    fail_pe = host_arm64_BNE_(block);
    ok      = host_arm64_B_(block);

    if (fail_mid)
        host_arm64_branch_set_offset(fail_mid, &block_write_data[block_pos]);
    if (fail_sub)
        host_arm64_branch_set_offset(fail_sub, &block_write_data[block_pos]);
    if (fail_big)
        host_arm64_branch_set_offset(fail_big, &block_write_data[block_pos]);
    if (fail_near)
        host_arm64_branch_set_offset(fail_near, &block_write_data[block_pos]);
    host_arm64_branch_set_offset(fail_pe, &block_write_data[block_pos]);
    uop->p = host_arm64_B_(block);
    host_arm64_branch_set_offset(ok, &block_write_data[block_pos]);

    return 0;
}

static int
codegen_CMP_JNB_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JNB_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BCS_(block);

    return 0;
}
static int
codegen_CMP_JNBE_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JNBE_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BHI_(block);

    return 0;
}
static int
codegen_CMP_JNL_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JNL_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BGE_(block);

    return 0;
}
static int
codegen_CMP_JNLE_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JNLE_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BGT_(block);

    return 0;
}
static int
codegen_CMP_JNO_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JNO_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BVC_(block);

    return 0;
}
static int
codegen_CMP_JNZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JNZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BNE_(block);

    return 0;
}
static int
codegen_CMP_JB_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JB_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BCC_(block);

    return 0;
}
static int
codegen_CMP_JBE_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JBE_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BLS_(block);

    return 0;
}
static int
codegen_CMP_JL_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JL_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BLT_(block);

    return 0;
}
static int
codegen_CMP_JLE_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JLE_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BLE_(block);

    return 0;
}
static int
codegen_CMP_JO_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JO_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BVS_(block);

    return 0;
}
static int
codegen_CMP_JZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_JZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BEQ_(block);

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
        host_arm64_FABS_D(block, dest_reg, src_reg_a);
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
        host_arm64_FNEG_D(block, dest_reg, src_reg_a);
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
        host_arm64_FSQRT_D(block, dest_reg, src_reg_a);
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
        host_arm64_FCVT_S_D(block, REG_V_TEMP, src_reg_a);
        host_arm64_FCVT_D_S(block, dest_reg, REG_V_TEMP);
    } else
        fatal("codegen_FROUND_S %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static double
codegen_round_rc_s(double x)
{
    return x87_round_s_rc(x, (cpu_state.new_fp_control >> 3) & 3);
}
/*REG_V_TEMP = src_reg (not REG_V_TEMP) with the 29 low bits rounded off in
  the directed mode rc: cut, or away from zero with RC down and a negative
  value or RC up and a positive one. EQ if rc is still the control word's RC
  and the value a single: no other lies between it and src_reg then, so it is
  x87_round_s_rc()'s result. Not so for a NaN. Changes V1.*/
static void
codegen_round_low_29(codeblock_t *block, int src_reg, int rc)
{
    if (rc == X87_ROUNDING_CHOP)
        host_arm64_USHR_V2D(block, REG_V_TEMP, src_reg, 29);
    else {
        if (rc == X87_ROUNDING_UP)
            host_arm64_FNEG_D(block, REG_V_TEMP, src_reg);
        host_arm64_SSHR_V2D(block, REG_V_TEMP, (rc == X87_ROUNDING_UP) ? REG_V_TEMP : src_reg, 63);
        host_arm64_USHR_V2D(block, REG_V_TEMP, REG_V_TEMP, 35); /*0x1fffffff or 0*/
        host_arm64_ADD_D(block, REG_V_TEMP, REG_V_TEMP, src_reg);
        host_arm64_USHR_V2D(block, REG_V_TEMP, REG_V_TEMP, 29);
    }
    host_arm64_SHL_V2D(block, REG_V_TEMP, REG_V_TEMP, 29);
    host_arm64_FCVT_S_D(block, REG_V1, REG_V_TEMP);
    host_arm64_FCVT_D_S(block, REG_V1, REG_V1);
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.new_fp_control - (uintptr_t) &cpu_state);
    host_arm64_CMP_IMM(block, REG_TEMP, rc << 3);
    host_arm64_FCCMP_D_EQ(block, REG_V1, REG_V_TEMP, 0);
}
/*Round to single in the control word's directed RC, inline in the one it was
  compiled with; in another, out of the single's range, and a NaN, by a call*/
static int
codegen_FROUND_RC_S(codeblock_t *block, uop_t *uop)
{
    int       dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int       src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int       dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int       src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    uint32_t *done;

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a)) {
        /*The short branch stays within one allocator block*/
        codegen_alloc(block, 88);
        codegen_round_low_29(block, src_reg_a, uop->imm_data);
        if (uop->imm_data != X87_ROUNDING_CHOP)
            host_arm64_FCCMP_D_EQ(block, src_reg_a, src_reg_a, 0);
        done = host_arm64_BEQ_SHORT_(block);
        host_arm64_FMOV_D_D(block, REG_V0, src_reg_a);
        host_arm64_call(block, codegen_round_rc_s); /*in REG_V_TEMP*/
        host_arm64_short_branch_set_offset(done, &block_write_data[block_pos]);
        host_arm64_FMOV_D_D(block, dest_reg, REG_V_TEMP);
    } else
        fatal("codegen_FROUND_RC_S %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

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
        /* +0: x - x is NaN when the scratch register holds an infinity or a NaN */
        host_arm64_EOR_REG_V(block, REG_V_TEMP, REG_V_TEMP, REG_V_TEMP);
        host_arm64_MOVZ_IMM(block, dest_reg, 0);
        host_arm64_FCMP_D(block, src_reg_a, REG_V_TEMP);
        host_arm64_ORR_IMM(block, REG_TEMP, dest_reg, FPU_SW_C3);
        host_arm64_ORR_IMM(block, REG_TEMP2, dest_reg, FPU_SW_C0);
        host_arm64_CSEL_EQ(block, dest_reg, REG_TEMP, dest_reg);
        host_arm64_ORR_IMM(block, REG_TEMP, dest_reg, FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
        host_arm64_CSEL_CC(block, dest_reg, REG_TEMP2, dest_reg);
        host_arm64_CSEL_VS(block, dest_reg, REG_TEMP, dest_reg);
    } else
        fatal("codegen_FTST %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_FADD_D(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static double
codegen_add_rc_s(double a, double b)
{
    const int rc = (cpu_state.new_fp_control >> 3) & 3;

    return x87_round_s_rc(x87_add_rc(a, b, rc), rc);
}
/*Add and narrow to single in the control word's directed RC (x87_add_rc,
  x87_round_s_rc). Directed rounding is idempotent across precisions, so no
  double rounding occurs; narrowing in round-to-nearest misrounds any
  non-exact single sum. A sum that is exact as a double (taking either operand
  off gives the other) rounds as codegen_FROUND_RC_S. Not with RC down, where
  a zero sum can be -0.*/
static int
codegen_FADD_RC_S(codeblock_t *block, uop_t *uop)
{
    int       dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int       src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int       src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int       dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int       src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int       src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    uint32_t *done       = NULL;

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        codegen_alloc(block, 108); /*for the short branch*/
        if (uop->imm_data != X87_ROUNDING_DOWN) {
            host_arm64_FADD_D(block, REG_V2, src_reg_a, src_reg_b);
            codegen_round_low_29(block, REG_V2, uop->imm_data);
            host_arm64_FSUB_D(block, REG_V1, REG_V2, src_reg_a);
            host_arm64_FCCMP_D_EQ(block, REG_V1, src_reg_b, 0);
            host_arm64_FSUB_D(block, REG_V1, REG_V2, src_reg_b);
            host_arm64_FCCMP_D_EQ(block, REG_V1, src_reg_a, 0);
            done = host_arm64_BEQ_SHORT_(block);
        }
        host_arm64_FMOV_D_D(block, REG_V0, src_reg_a);
        host_arm64_FMOV_D_D(block, REG_V1, src_reg_b);
        host_arm64_call(block, codegen_add_rc_s); /*in REG_V_TEMP*/
        if (done)
            host_arm64_short_branch_set_offset(done, &block_write_data[block_pos]);
        host_arm64_FMOV_D_D(block, dest_reg, REG_V_TEMP);
    } else
        fatal("codegen_FADD_RC_S %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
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
        host_arm64_MOVZ_IMM(block, dest_reg, 0);
        host_arm64_FCMP_D(block, src_reg_a, src_reg_b);
        host_arm64_ORR_IMM(block, REG_TEMP, dest_reg, FPU_SW_C3);
        host_arm64_ORR_IMM(block, REG_TEMP2, dest_reg, FPU_SW_C0);
        host_arm64_CSEL_EQ(block, dest_reg, REG_TEMP, dest_reg);
        host_arm64_ORR_IMM(block, REG_TEMP, dest_reg, FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
        host_arm64_CSEL_CC(block, dest_reg, REG_TEMP2, dest_reg);
        host_arm64_CSEL_VS(block, dest_reg, REG_TEMP, dest_reg);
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
        host_arm64_MOVZ_IMM(block, dest_reg, 0);
        host_arm64_FCMP_D(block, src_reg_a, src_reg_b);
        host_arm64_ORR_IMM(block, REG_TEMP, dest_reg, FPU_SW_C3);
        host_arm64_ORR_IMM(block, REG_TEMP2, dest_reg, FPU_SW_C0);
        host_arm64_CSEL_EQ(block, dest_reg, REG_TEMP, dest_reg);
        host_arm64_ORR_IMM(block, REG_TEMP, dest_reg, FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
        host_arm64_CSEL_CC(block, dest_reg, REG_TEMP2, dest_reg);
        host_arm64_CSEL_VS(block, dest_reg, REG_TEMP, dest_reg);
        /* On the images, b | (a << 1) is zero only when b is +0 and a is a
           zero of either sign; a nonzero a is then -0. */
        host_arm64_FMOV_Q_D(block, REG_TEMP, src_reg_a);
        host_arm64_FMOV_Q_D(block, REG_TEMP2, src_reg_b);
        host_arm64_ORRX_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP, 1);
        host_arm64_CMPX_REG(block, REG_TEMP2, REG_XZR);
        host_arm64_CCMPX_REG_EQ(block, REG_TEMP, REG_XZR, 4);
        host_arm64_MOVZ_IMM(block, REG_TEMP, FPU_SW_C0);
        host_arm64_CSEL_NE(block, dest_reg, REG_TEMP, dest_reg);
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
    /* C3 when a is the first image and b the first plus 2; the flags are
       NE after the CCMP otherwise. */
    host_arm64_FMOV_Q_D(block, REG_TEMP, src_reg_a);
    host_arm64_MOVX_IMM(block, REG_TEMP2, 0x3fec1a6ff866a936ULL);
    host_arm64_CMPX_REG(block, REG_TEMP, REG_TEMP2);
    host_arm64_FMOV_Q_D(block, REG_TEMP, src_reg_b);
    host_arm64_ADDX_IMM(block, REG_TEMP2, REG_TEMP2, 2);
    host_arm64_CCMPX_REG_EQ(block, REG_TEMP, REG_TEMP2, 0);
    host_arm64_MOVZ_IMM(block, REG_TEMP, FPU_SW_C3);
    host_arm64_CSEL_EQ(block, dest_reg, REG_TEMP, dest_reg);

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
        host_arm64_FDIV_D(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FDIV %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_FMUL_D(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FMUL %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_FSUB_D(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("codegen_FSUB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_FP_ENTER(codeblock_t *block, uop_t *uop)
{
    uint32_t *branch_ptr;

    if (!in_range12_w((uintptr_t) &cr0 - (uintptr_t) &cpu_state))
        fatal("codegen_FP_ENTER - out of range\n");

    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cr0 - (uintptr_t) &cpu_state);
    host_arm64_TST_IMM(block, REG_TEMP, 0xc);
    branch_ptr = host_arm64_BEQ_(block);

    host_arm64_mov_imm(block, REG_TEMP, uop->imm_data);
    host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.oldpc - (uintptr_t) &cpu_state);
    /*The cycles accumulated so far, charged on this exit only (the uop is an
      order barrier, so cycles is in memory)*/
    if (uop->imm_data2) {
        host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state);
        host_arm64_ADD_IMM(block, REG_TEMP, REG_TEMP, uop->imm_data2);
        host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state);
    }
    host_arm64_mov_imm(block, REG_ARG0, 7);
    host_arm64_call(block, x86_int);
    host_arm64_B(block, codegen_exit_rout);

    host_arm64_branch_set_offset(branch_ptr, &block_write_data[block_pos]);

    return 0;
}
static int
codegen_MMX_ENTER(codeblock_t *block, uop_t *uop)
{
    uint32_t *branch_ptr;

    if (!in_range12_w((uintptr_t) &cr0 - (uintptr_t) &cpu_state))
        fatal("codegen_MMX_ENTER - out of range\n");

    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cr0 - (uintptr_t) &cpu_state);
    host_arm64_TST_IMM(block, REG_TEMP, 0xc);
    branch_ptr = host_arm64_BEQ_(block);

    host_arm64_mov_imm(block, REG_TEMP, uop->imm_data);
    host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.oldpc - (uintptr_t) &cpu_state);
    host_arm64_call(block, codegen_mmx_unavailable);
    host_arm64_B(block, codegen_exit_rout);

    /* Patch against the active write cursor; block->data can point at stale
       bytes here when block emission is still in-flight. */
    host_arm64_branch_set_offset(branch_ptr, &block_write_data[block_pos]);

    host_arm64_mov_imm(block, REG_TEMP, 0x01010101);
    host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.tag[0] - (uintptr_t) &cpu_state);
    host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.tag[4] - (uintptr_t) &cpu_state);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_CPUSTATE, (uintptr_t) &cpu_state.TOP - (uintptr_t) &cpu_state);
    host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, 1);
    host_arm64_STRB_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.ismmx - (uintptr_t) &cpu_state);

    return 0;
}

/*A jump within the block, to a uop: the branch is patched when the IR
  reaches its destination (codegen_set_jump_dest)*/
static int
codegen_JMP_DEST(codeblock_t *block, uop_t *uop)
{
    uop->p = host_arm64_B_(block);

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
    host_arm64_jump(block, (uintptr_t) dest);

    return 0;
}

static int
codegen_LOAD_FUNC_ARG0(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_W(src_size)) {
        host_arm64_AND_IMM(block, REG_ARG0, src_reg, 0xffff);
    } else if (REG_IS_L(src_size)) {
        host_arm64_MOV_REG(block, REG_ARG0, src_reg, 0);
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
    host_arm64_MOVX_IMM(block, REG_ARG0, uop->imm_data);

    return 0;
}
static int
codegen_LOAD_FUNC_ARG1_IMM(codeblock_t *block, uop_t *uop)
{
    host_arm64_MOVX_IMM(block, REG_ARG1, uop->imm_data);

    return 0;
}
static int
codegen_LOAD_FUNC_ARG2_IMM(codeblock_t *block, uop_t *uop)
{
    host_arm64_MOVX_IMM(block, REG_ARG2, uop->imm_data);

    return 0;
}
static int
codegen_LOAD_FUNC_ARG3_IMM(codeblock_t *block, uop_t *uop)
{
    host_arm64_MOVX_IMM(block, REG_ARG3, uop->imm_data);

    return 0;
}

static int
codegen_LOAD_SEG(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (!REG_IS_W(src_size))
        fatal("LOAD_SEG %02x %p\n", uop->src_reg_a_real, uop->p);

    /*seg_load_cache is filled only on the processors far_load_order marks
      as following the Intel Architecture manuals, and only in protected
      mode outside V86, which the routine checks again. In the other modes
      the routine loads all but SS itself, on any processor*/
    const int pmode = (block->status & (CPU_STATUS_PMODE | CPU_STATUS_V86)) == CPU_STATUS_PMODE;

    if ((pmode ? (far_load_order == FAR_LOAD_ORDER_IA) : (uop->p != &cpu_state.seg_ss)) &&
        ((uop->p == &cpu_state.seg_ds) || (uop->p == &cpu_state.seg_es) || (uop->p == &cpu_state.seg_fs) || (uop->p == &cpu_state.seg_gs) ||
         (uop->p == &cpu_state.seg_ss))) {
        int nr = (uop->p == &cpu_state.seg_ds) ? 0 : (uop->p == &cpu_state.seg_es) ? 1 : (uop->p == &cpu_state.seg_fs) ? 2 : (uop->p == &cpu_state.seg_gs) ? 3 : 4;

        host_arm64_AND_IMM(block, REG_ARG0, src_reg, 0xffff);
        host_arm64_call(block, codegen_load_seg_rout[nr]);
        codegen_exit_CBNZ(block, uop, REG_X0, codegen_exit_rout);
        return 0;
    }
    host_arm64_MOVX_IMM(block, REG_ARG1, (uint64_t) uop->p);
    host_arm64_AND_IMM(block, REG_ARG0, src_reg, 0xffff);
    if ((uop->p == &cpu_state.seg_ds) || (uop->p == &cpu_state.seg_es) || (uop->p == &cpu_state.seg_fs) || (uop->p == &cpu_state.seg_gs))
        host_arm64_call(block, (void *) loadseg_pm_fast);
    else
        host_arm64_call(block, (void *) loadseg);
    codegen_exit_CBNZ(block, uop, REG_X0, codegen_exit_rout);

    return 0;
}

/*Loads and stores. An aligned access to a page with a readlookup2[] or
  writelookup2[] entry is made in the block, as the shared routines would, and
  charges no cycles. Anything else branches to a cold path after the block's
  last exit, which calls the routine as before.
  In - W0 = address. Uses X1 and X2.*/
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
  accesses in a block than entries, the rest get theirs in place, behind a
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

/*X<reg> = table, from the PC when it is in ADRP's reach*/
static void
mem_inl_table(codeblock_t *block, int reg, const uintptr_t *table)
{
    codegen_alloc(block, 8);
    if (host_arm64_ADRP_in_range((uintptr_t) table)) {
        host_arm64_ADRP(block, reg, (uintptr_t) table);
        host_arm64_ADDX_IMM(block, reg, reg, (uintptr_t) table & 0xfff);
    } else
        host_arm64_MOVX_IMM(block, reg, (uint64_t) (uintptr_t) table);
}

/*The entry for W0 from readlookup2 (loads: X1, the page number in W1) or
  writelookup2 (stores: X3, the page number in W2), in the registers the
  routine has them in past its own lookup, where the cold path enters it; and
  a B.EQ to the cold path, taken when there is no entry (-1) or W0 is not
  aligned to size. is_hi: from readlookup2_hi or writelookup2_hi. Returns the
  branch.*/
static uint32_t *
mem_inl_lookup(codeblock_t *block, int store, int size, int is_hi)
{
    int page_reg  = store ? REG_W2 : REG_W1;
    int entry_reg = store ? REG_X3 : REG_X1;

    host_arm64_MOV_REG_LSR(block, page_reg, REG_W0, 12);
    if (is_hi)
        mem_inl_table(block, store ? REG_X3 : REG_X2, store ? writelookup2_hi : readlookup2_hi);
    else
        mem_inl_table(block, store ? REG_X3 : REG_X2, store ? writelookup2 : readlookup2);
    host_arm64_LDRX_REG_LSL3(block, entry_reg, store ? REG_X3 : REG_X2, page_reg);
    if (size == 1)
        host_arm64_CMNX_IMM(block, entry_reg, 1);
    else {
        /*Misaligned: Z set without the compare*/
        host_arm64_TST_IMM(block, REG_W0, size - 1);
        host_arm64_CCMNX_IMM_EQ(block, entry_reg, 1, 4);
    }
    return host_arm64_BEQ_(block);
}

/*A load's result moved where the fast path puts it, from where the routine
  (from_c = 0) or the C function (from_c = 1) leaves it*/
static void
mem_cold_load_result(codeblock_t *block, const mem_cold_t *cold, int from_c)
{
    switch (cold->kind) {
        case MEM_INL_B:
            host_arm64_BFI(block, cold->reg, REG_X0, 0, 8);
            break;
        case MEM_INL_BH:
            host_arm64_BFI(block, cold->reg, REG_X0, 8, 8);
            break;
        case MEM_INL_W:
            host_arm64_BFI(block, cold->reg, REG_X0, 0, 16);
            break;
        case MEM_INL_L:
            host_arm64_MOV_REG(block, cold->reg, REG_X0, 0);
            break;
        case MEM_INL_SINGLE:
            if (from_c)
                host_arm64_FMOV_S_W(block, REG_V_TEMP, REG_W0);
            host_arm64_FCVT_D_S(block, cold->reg, REG_V_TEMP);
            break;
        default:
            if (from_c)
                host_arm64_FMOV_D_Q(block, cold->reg, REG_X0);
            else
                host_arm64_FMOV_D_D(block, cold->reg, REG_V_TEMP);
            break;
    }
}

static void
mem_cold_abort_exit(codeblock_t *block, const mem_cold_t *cold)
{
    codegen_lazy_site = cold->lazy;
    codegen_exit_CBNZ_add(block, cold->add, REG_X1, codegen_exit_rout);
    codegen_lazy_site = NULL;
}

/*The store's data where the routine takes it*/
static void
mem_cold_store_data(codeblock_t *block, const mem_cold_t *cold)
{
    switch (cold->kind) {
        case MEM_INL_B:
            if (cold->reg < 0)
                host_arm64_mov_imm(block, REG_W1, cold->imm);
            else
                host_arm64_AND_IMM(block, REG_W1, cold->reg, 0xff);
            break;
        case MEM_INL_BH:
            host_arm64_UBFX(block, REG_W1, cold->reg, 8, 8);
            break;
        case MEM_INL_W:
            if (cold->reg < 0)
                host_arm64_mov_imm(block, REG_W1, cold->imm);
            else
                host_arm64_AND_IMM(block, REG_W1, cold->reg, 0xffff);
            break;
        case MEM_INL_L:
            if (cold->reg < 0)
                host_arm64_mov_imm(block, REG_W1, cold->imm);
            else
                host_arm64_MOV_REG(block, REG_W1, cold->reg, 0);
            break;
        case MEM_INL_SINGLE:
            host_arm64_FCVT_S_D(block, REG_V_TEMP, cold->reg);
            break;
        default:
            host_arm64_FMOV_D_D(block, REG_V_TEMP, cold->reg);
            break;
    }
}

/*The branch of an access looked up in a _hi table to where it calls the
  whole routine: its page may have an entry in the other table. NULL for
  another access*/
static uint32_t *
mem_cold_low_page(codeblock_t *block, const mem_cold_t *cold)
{
    if (!cold->is_hi)
        return NULL;
    host_arm64_TST_IMM(block, REG_W0, ~((LOOKUP_HI_FIRST << 12) - 1));
    return host_arm64_BEQ_(block);
}

/*The two branches come here, where the access calls the routine with its
  limit test, or past the lookup when it makes none*/
static void
mem_cold_whole(codeblock_t *block, const mem_cold_t *cold, uint32_t *misaligned, uint32_t *low_page)
{
    codegen_alloc(block, 4);
    if (misaligned)
        host_arm64_branch_set_offset(misaligned, &block_write_data[block_pos]);
    if (low_page)
        host_arm64_branch_set_offset(low_page, &block_write_data[block_pos]);
    host_arm64_call(block, cold->late ? cold->late : codegen_mem_routine_entry(cold->rout, 0));
}

/*The routine call (mem_cold_whole) and its abort exit, and a load's result
  moved where the fast path puts it*/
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
  routine takes it, a misaligned one and one on a page the _hi table never
  holds to mem_cold_whole; both share the abort exit*/
static void
mem_cold_store(codeblock_t *block, const mem_cold_t *cold)
{
    uint32_t *misaligned = NULL;
    uint32_t *low_page;
    void     *join;

    mem_cold_store_data(block, cold);
    low_page = mem_cold_low_page(block, cold);
    if (mem_inl_size(cold->kind) != 1) {
        host_arm64_TST_IMM(block, REG_W0, mem_inl_size(cold->kind) - 1);
        misaligned = host_arm64_BNE_(block);
    }
    host_arm64_call(block, codegen_mem_routine_entry(cold->rout, 1));
    codegen_alloc(block, 4);
    join = &block_write_data[block_pos];
    mem_cold_abort_exit(block, cold);
    host_arm64_jump(block, (uintptr_t) cold->ret);
    if (misaligned || low_page) {
        mem_cold_whole(block, cold, misaligned, low_page);
        host_arm64_jump(block, (uintptr_t) join);
    }
}

/*A load with no entry for an aligned address calls the C function the
  routine calls there, as the routine does, without the routine's call and
  tests; a misaligned one and one on a page the _hi table never holds go to
  mem_cold_whole, and leave their result where the C function does for the
  shared abort exit and move*/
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
        host_arm64_TST_IMM(block, REG_W0, size - 1);
        misaligned = host_arm64_BNE_(block);
    }
    host_arm64_call(block, c_fn);
    codegen_direct_read_8(block, REG_W1, &cpu_state.abrt);
    codegen_alloc(block, 4);
    join = &block_write_data[block_pos];
    mem_cold_abort_exit(block, cold);
    mem_cold_load_result(block, cold, 1);
    host_arm64_jump(block, (uintptr_t) cold->ret);
    if (misaligned || low_page) {
        mem_cold_whole(block, cold, misaligned, low_page);
        if (cold->kind == MEM_INL_SINGLE)
            host_arm64_FMOV_W_S(block, REG_W0, REG_V_TEMP);
        else if (size == 8)
            host_arm64_FMOV_Q_D(block, REG_X0, REG_V_TEMP);
        host_arm64_jump(block, (uintptr_t) join);
    }
}

/*The fast path ends here*/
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
    skip = host_arm64_B_(block);
    codegen_alloc(block, 4);
    host_arm64_branch_set_offset(branch, &block_write_data[block_pos]);
    mem_cold_body(block, cold);
    host_arm64_branch_set_offset(skip, &block_write_data[block_pos]);
}

void
codegen_mem_cold_reset(void)
{
    nr_mem_cold = 0;
}

/*After the block's last exit, and before the lazy stubs, which the abort
  exits add to*/
void
codegen_mem_cold_emit(codeblock_t *block)
{
    for (int c = 0; c < nr_mem_cold; c++) {
        codegen_alloc(block, 4);
        host_arm64_branch_set_offset(mem_cold[c].branch, &block_write_data[block_pos]);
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
            host_arm64_LDRB_REG(block, REG_W2, REG_X1, REG_X0);
            host_arm64_BFI(block, dest_reg, REG_W2, (kind == MEM_INL_BH) ? 8 : 0, 8);
            break;
        case MEM_INL_W:
            host_arm64_LDRH_REG(block, REG_W2, REG_X1, REG_X0);
            host_arm64_BFI(block, dest_reg, REG_W2, 0, 16);
            break;
        case MEM_INL_L:
            host_arm64_LDR_REG(block, dest_reg, REG_X1, REG_X0);
            break;
        case MEM_INL_SINGLE:
            host_arm64_LDR_REG_F32(block, REG_V_TEMP, REG_X1, REG_X0);
            host_arm64_FCVT_D_S(block, dest_reg, REG_V_TEMP);
            break;
        default:
            host_arm64_LDR_REG_F64(block, dest_reg, REG_X1, REG_X0);
            break;
    }
    mem_cold_add(block, uop, branch, kind, 0, dest_reg, 0, rout);
}

/*src_reg < 0: store imm*/
static void
codegen_mem_store(codeblock_t *block, uop_t *uop, int kind, int src_reg, uint32_t imm, void *rout)
{
    uint32_t *branch;
    int       data_reg = src_reg;

    branch = mem_inl_lookup(block, 1, mem_inl_size(kind), uop->late_limits & LATE_LIMIT_LOW);
    if (src_reg < 0) {
        if (imm) {
            host_arm64_mov_imm(block, REG_W2, imm);
            data_reg = REG_W2;
        } else
            data_reg = REG_WZR;
    } else if (kind == MEM_INL_BH) {
        host_arm64_UBFX(block, REG_W2, src_reg, 8, 8);
        data_reg = REG_W2;
    }
    switch (kind) {
        case MEM_INL_B:
        case MEM_INL_BH:
            host_arm64_STRB_REG(block, data_reg, REG_X3, REG_X0);
            break;
        case MEM_INL_W:
            host_arm64_STRH_REG(block, data_reg, REG_X3, REG_X0);
            break;
        case MEM_INL_L:
            host_arm64_STR_REG(block, data_reg, REG_X3, REG_X0);
            break;
        case MEM_INL_SINGLE:
            host_arm64_FCVT_S_D(block, REG_V_TEMP, src_reg);
            host_arm64_STR_REG_F32(block, REG_V_TEMP, REG_X3, REG_X0);
            break;
        default:
            host_arm64_STR_REG_F64(block, src_reg, REG_X3, REG_X0);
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

    host_arm64_ADD_IMM(block, REG_X0, seg_reg, uop->imm_data);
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

    host_arm64_ADD_REG(block, REG_X0, seg_reg, addr_reg, 0);
    if (uop->is_a16)
        host_arm64_AND_IMM(block, REG_X0, REG_X0, 0xffff);
    if (REG_IS_W(dest_size))
        host_arm64_call(block, codegen_mem_load_word_ea);
    else if (REG_IS_L(dest_size))
        host_arm64_call(block, codegen_mem_load_long_ea);
    else
        fatal("MEM_LOAD_REG_EA - %02x\n", uop->dest_reg_a_real);
    codegen_exit_CBNZ(block, uop, REG_X1, codegen_exit_rout);
    if (REG_IS_W(dest_size))
        host_arm64_BFI(block, dest_reg, REG_X0, 0, 16);
    else
        host_arm64_MOV_REG(block, dest_reg, REG_X0, 0);

    return 0;
}
static int
codegen_MEM_LOAD_REG(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int seg_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_arm64_ADD_REG(block, REG_X0, seg_reg, addr_reg, 0);
    if (uop->imm_data)
        host_arm64_ADD_IMM(block, REG_X0, REG_X0, uop->imm_data);
    if (uop->is_a16)
        host_arm64_AND_IMM(block, REG_X0, REG_X0, 0xffff);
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
codegen_MEM_LOAD_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int seg_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (!REG_IS_D(dest_size))
        fatal("MEM_LOAD_DOUBLE - %02x\n", uop->dest_reg_a_real);

    host_arm64_ADD_REG(block, REG_X0, seg_reg, addr_reg, 0);
    if (uop->imm_data)
        host_arm64_ADD_IMM(block, REG_X0, REG_X0, uop->imm_data);
    codegen_mem_load(block, uop, MEM_INL_DOUBLE, dest_reg, codegen_mem_load_double);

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
        fatal("MEM_LOAD_DOUBLE - %02x\n", uop->dest_reg_a_real);

    host_arm64_ADD_REG(block, REG_X0, seg_reg, addr_reg, 0);
    if (uop->imm_data)
        host_arm64_ADD_IMM(block, REG_X0, REG_X0, uop->imm_data);
    codegen_mem_load(block, uop, MEM_INL_SINGLE, dest_reg, codegen_mem_load_single);

    return 0;
}

static int
codegen_MEM_STORE_ABS(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_b_real);

    host_arm64_ADD_IMM(block, REG_W0, seg_reg, uop->imm_data);
    if (REG_IS_B(src_size))
        codegen_mem_store(block, uop, MEM_INL_B, src_reg, 0, codegen_mem_store_byte);
    else if (REG_IS_BH(src_size))
        codegen_mem_store(block, uop, MEM_INL_BH, src_reg, 0, codegen_mem_store_byte);
    else if (REG_IS_W(src_size))
        codegen_mem_store(block, uop, MEM_INL_W, src_reg, 0, codegen_mem_store_word);
    else if (REG_IS_L(src_size))
        codegen_mem_store(block, uop, MEM_INL_L, src_reg, 0, codegen_mem_store_long);
    else
        fatal("MEM_STORE_ABS - %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MEM_STORE_REG(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);
    int src_reg  = HOST_REG_GET(uop->src_reg_c_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_c_real);

    host_arm64_ADD_REG(block, REG_W0, seg_reg, addr_reg, 0);
    if (uop->imm_data)
        host_arm64_ADD_IMM(block, REG_X0, REG_X0, uop->imm_data);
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

    host_arm64_ADD_REG(block, REG_W0, seg_reg, addr_reg, 0);
    codegen_mem_store(block, uop, MEM_INL_B, -1, uop->imm_data, codegen_mem_store_byte);

    return 0;
}
static int
codegen_MEM_STORE_IMM_16(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);

    host_arm64_ADD_REG(block, REG_W0, seg_reg, addr_reg, 0);
    codegen_mem_store(block, uop, MEM_INL_W, -1, uop->imm_data, codegen_mem_store_word);

    return 0;
}
static int
codegen_MEM_STORE_IMM_32(codeblock_t *block, uop_t *uop)
{
    int seg_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int addr_reg = HOST_REG_GET(uop->src_reg_b_real);

    host_arm64_ADD_REG(block, REG_W0, seg_reg, addr_reg, 0);
    codegen_mem_store(block, uop, MEM_INL_L, -1, uop->imm_data, codegen_mem_store_long);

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
        fatal("MEM_STORE_REG - %02x\n", uop->dest_reg_a_real);

    host_arm64_ADD_REG(block, REG_W0, seg_reg, addr_reg, 0);
    if (uop->imm_data)
        host_arm64_ADD_IMM(block, REG_X0, REG_X0, uop->imm_data);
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
        fatal("MEM_STORE_REG - %02x\n", uop->dest_reg_a_real);

    host_arm64_ADD_REG(block, REG_W0, seg_reg, addr_reg, 0);
    if (uop->imm_data)
        host_arm64_ADD_IMM(block, REG_X0, REG_X0, uop->imm_data);
    codegen_mem_store(block, uop, MEM_INL_DOUBLE, src_reg, 0, codegen_mem_store_double);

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
        host_arm64_MOV_REG(block, dest_reg, src_reg, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_BFI(block, dest_reg, src_reg, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_BFI(block, dest_reg, src_reg, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_MOV_REG_LSR(block, REG_TEMP, src_reg, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_B(src_size)) {
        host_arm64_BFI(block, dest_reg, src_reg, 8, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_MOV_REG_LSR(block, REG_TEMP, src_reg, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else if (REG_IS_D(dest_size) && REG_IS_D(src_size)) {
        host_arm64_FMOV_D_D(block, dest_reg, src_reg);
    } else if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        host_arm64_FMOV_D_D(block, dest_reg, src_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_L(src_size)) {
        /* Preserve upper destination bits; only replace the architected low 16 bits. */
        host_arm64_BFI(block, dest_reg, src_reg, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_L(src_size)) {
        /* Same truncation rule for 8-bit destinations from 32-bit temps. */
        host_arm64_BFI(block, dest_reg, src_reg, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_W(src_size)) {
        /* 16->8 form follows same low-byte-only semantics as x86 partial register writes. */
        host_arm64_BFI(block, dest_reg, src_reg, 0, 8);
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
        host_arm64_mov_imm(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size)) {
        host_arm64_MOVK_IMM(block, dest_reg, uop->imm_data & 0xffff);
    } else if (REG_IS_B(dest_size)) {
        host_arm64_MOVZ_IMM(block, REG_TEMP, uop->imm_data & 0xff);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size)) {
        host_arm64_MOVZ_IMM(block, REG_TEMP, uop->imm_data & 0xff);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("MOV_IMM %x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOV_PTR(codeblock_t *block, uop_t *uop)
{
    host_arm64_MOVX_IMM(block, uop->dest_reg_a_real, (uint64_t) uop->p);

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
        host_arm64_SBFX(block, dest_reg, src_reg, 0, 8);
    } else if (REG_IS_L(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_SBFX(block, dest_reg, src_reg, 8, 8);
    } else if (REG_IS_L(dest_size) && REG_IS_W(src_size)) {
        host_arm64_SBFX(block, dest_reg, src_reg, 0, 16);
    } else if (REG_IS_W(dest_size) && REG_IS_B(src_size)) {
        host_arm64_SBFX(block, REG_TEMP, src_reg, 0, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_W(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_SBFX(block, REG_TEMP, src_reg, 8, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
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
        host_arm64_FMOV_D_Q(block, dest_reg, src_reg);
    } else if (REG_IS_L(dest_size) && REG_IS_Q(src_size)) {
        host_arm64_FMOV_W_S(block, dest_reg, src_reg);
    } else if (REG_IS_L(dest_size) && REG_IS_B(src_size)) {
        host_arm64_AND_IMM(block, dest_reg, src_reg, 0xff);
    } else if (REG_IS_L(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_UBFX(block, dest_reg, src_reg, 8, 8);
    } else if (REG_IS_L(dest_size) && REG_IS_W(src_size)) {
        host_arm64_AND_IMM(block, dest_reg, src_reg, 0xffff);
    } else if (REG_IS_W(dest_size) && REG_IS_B(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, 0xff);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_W(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else
        fatal("MOVZX %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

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
        host_arm64_SCVTF_D_W(block, dest_reg, src_reg);
    } else if (REG_IS_D(dest_size) && REG_IS_W(src_size)) {
        host_arm64_SBFX(block, REG_TEMP, src_reg, 0, 16);
        host_arm64_SCVTF_D_W(block, dest_reg, REG_TEMP);
    } else if (REG_IS_D(dest_size) && REG_IS_Q(src_size)) {
        host_arm64_FMOV_Q_D(block, REG_TEMP, src_reg);
        host_arm64_SCVTF_D_Q(block, dest_reg, REG_TEMP);
    } else
        fatal("MOV_DOUBLE_INT %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
/*dest_reg (a GPR, X if is_quad, else W) = src_reg converted in the x87 RC
  new_fp_control holds (RC << 3, the index codegen_fp_round branches on).
  uop->imm_data is the RC the instruction was compiled with: while
  new_fp_control still says it, the FCVT?S codegen_fp_round would pick for
  it runs inline. Another RC calls the routine.*/
static void
codegen_fp_to_int(codeblock_t *block, uop_t *uop, int dest_reg, int src_reg, int is_quad)
{
    uint32_t *slow;
    uint32_t *done;

    /*The short branch stays within one allocator block*/
    codegen_alloc(block, 64);
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.new_fp_control - (uintptr_t) &cpu_state);
    if (uop->imm_data == X87_ROUNDING_NEAREST)
        slow = host_arm64_CBNZ_SHORT_(block, REG_TEMP);
    else {
        host_arm64_CMP_IMM(block, REG_TEMP, uop->imm_data << 3);
        slow = host_arm64_BNE_SHORT_(block);
    }
    switch (uop->imm_data) {
        case X87_ROUNDING_NEAREST: /*tie even*/
            if (is_quad)
                host_arm64_FCVTNS_X_D(block, dest_reg, src_reg);
            else
                host_arm64_FCVTNS_W_D(block, dest_reg, src_reg);
            break;
        case X87_ROUNDING_UP: /*pos inf*/
            if (is_quad)
                host_arm64_FCVTPS_X_D(block, dest_reg, src_reg);
            else
                host_arm64_FCVTPS_W_D(block, dest_reg, src_reg);
            break;
        case X87_ROUNDING_DOWN: /*neg inf*/
            if (is_quad)
                host_arm64_FCVTMS_X_D(block, dest_reg, src_reg);
            else
                host_arm64_FCVTMS_W_D(block, dest_reg, src_reg);
            break;
        default: /*X87_ROUNDING_CHOP, zero*/
            if (is_quad)
                host_arm64_FCVTZS_X_D(block, dest_reg, src_reg);
            else
                host_arm64_FCVTZS_W_D(block, dest_reg, src_reg);
            break;
    }
    done = host_arm64_B_(block);
    host_arm64_short_branch_set_offset(slow, &block_write_data[block_pos]);
    host_arm64_FMOV_D_D(block, REG_V_TEMP, src_reg);
    host_arm64_call(block, is_quad ? codegen_fp_round_quad : codegen_fp_round);
    if (dest_reg != REG_TEMP)
        host_arm64_MOV_REG(block, dest_reg, REG_TEMP, 0);
    host_arm64_branch_set_offset(done, &block_write_data[block_pos]);
}
static int
codegen_MOV_INT_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_D(src_size)) {
        codegen_fp_to_int(block, uop, dest_reg, src_reg, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_D(src_size)) {
        codegen_fp_to_int(block, uop, REG_TEMP, src_reg, 0);
        /* A word overflow stores the integer indefinite. ARM converts
           NaN to zero, so unordered inputs need an explicit check. */
        host_arm64_SBFX(block, REG_TEMP2, REG_TEMP, 0, 16);
        host_arm64_CMP_REG(block, REG_TEMP2, REG_TEMP);
        host_arm64_MOVZ_IMM(block, REG_TEMP2, 0x8000);
        host_arm64_CSEL_EQ(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_FCMP_D(block, src_reg, src_reg);
        host_arm64_CSEL_VS(block, REG_TEMP, REG_TEMP2, REG_TEMP);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else
        fatal("MOV_INT_DOUBLE %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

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

        /*If TAG_UINT64 is set then the source is MM[]. Otherwise it is a double in ST()*/
        host_arm64_FMOV_D_D(block, dest_reg, src_64_reg);
        branch_offset = host_arm64_TBNZ(block, tag_reg, 7);

        codegen_fp_to_int(block, uop, REG_TEMP, src_reg, 1);
        host_arm64_FMOV_D_Q(block, dest_reg, REG_TEMP);

        host_arm64_branch_set_offset(branch_offset, &block_write_data[block_pos]);
    } else
        fatal("MOV_INT_DOUBLE_64 %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_FP_CONTROL_SET(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_W(src_size)) {
        /*new_fp_control = RC << 3, the index codegen_fp_round branches on*/
        host_arm64_UBFX(block, REG_TEMP, src_reg, 10, 2);
        host_arm64_ORR_REG(block, REG_TEMP, REG_WZR, REG_TEMP, 3);
        host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.new_fp_control - (uintptr_t) &cpu_state);
        host_arm64_MOVX_IMM(block, REG_TEMP2, (uint64_t) (uintptr_t) &fpu_ferr);
        host_arm64_STR_IMM_W(block, REG_WZR, REG_TEMP2, 0);
        host_arm64_MOVX_IMM(block, REG_TEMP2, (uint64_t) (uintptr_t) &fpu_ignne);
        host_arm64_STR_IMM_W(block, REG_WZR, REG_TEMP2, 0);
    } else
        fatal("FP_CONTROL_SET %02x\n", uop->src_reg_a_real);

    return 0;
}
static int
codegen_LOAD_PTR_IDX(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int idx_reg   = HOST_REG_GET(uop->src_reg_a_real);

    /*The offset register is read whole: its 32-bit value, zero-extended*/
    host_arm64_MOVX_IMM(block, REG_TEMP, (uint64_t) uop->p);
    if ((uop->imm_data == 8) && (REG_IS_Q(dest_size) || REG_IS_D(dest_size)))
        host_arm64_LDR_REG_F64(block, dest_reg, REG_TEMP, idx_reg);
    else if ((uop->imm_data == 4) && REG_IS_L(dest_size))
        host_arm64_LDR_REG(block, dest_reg, REG_TEMP, idx_reg);
    else if ((uop->imm_data == 2) && REG_IS_L(dest_size))
        host_arm64_LDRH_REG(block, dest_reg, REG_TEMP, idx_reg);
    else if ((uop->imm_data == 1) && REG_IS_L(dest_size))
        host_arm64_LDRB_REG(block, dest_reg, REG_TEMP, idx_reg);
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

    host_arm64_MOVX_IMM(block, REG_TEMP, (uint64_t) uop->p);
    if ((uop->imm_data == 8) && (REG_IS_Q(src_size) || REG_IS_D(src_size)))
        host_arm64_STR_REG_F64(block, src_reg, REG_TEMP, idx_reg);
    else if ((uop->imm_data == 4) && REG_IS_L(src_size))
        host_arm64_STR_REG(block, src_reg, REG_TEMP, idx_reg);
    else if ((uop->imm_data == 2) && REG_IS_L(src_size))
        host_arm64_STRH_REG(block, src_reg, REG_TEMP, idx_reg);
    else if ((uop->imm_data == 1) && REG_IS_L(src_size))
        host_arm64_STRB_REG(block, src_reg, REG_TEMP, idx_reg);
    else
        fatal("STORE_PTR_IDX %02x %i\n", uop->src_reg_b_real, (int) uop->imm_data);

    return 0;
}
static int
codegen_STORE_PTR_REG(codeblock_t *block, uop_t *uop)
{
    int       src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int       src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    intptr_t  offset   = (intptr_t) ((uintptr_t) uop->p - (uintptr_t) &cpu_state);
    int       base_reg = REG_CPUSTATE;

    /*From cpu_state when the scaled offset reaches it (fpu_state lies just
      past it), else through the address*/
    if (((uop->imm_data == 8) && !in_range12_q(offset)) || ((uop->imm_data == 4) && !in_range12_w(offset)) ||
        ((uop->imm_data == 2) && !in_range12_h(offset)) || ((uop->imm_data == 1) && !in_range12_b(offset))) {
        host_arm64_MOVX_IMM(block, REG_TEMP, (uint64_t) uop->p);
        base_reg = REG_TEMP;
        offset   = 0;
    }
    if ((uop->imm_data == 8) && (REG_IS_Q(src_size) || REG_IS_D(src_size)))
        host_arm64_STR_IMM_F64(block, src_reg, base_reg, offset);
    else if ((uop->imm_data == 4) && REG_IS_L(src_size))
        host_arm64_STR_IMM_W(block, src_reg, base_reg, offset);
    else if ((uop->imm_data == 2) && REG_IS_L(src_size))
        host_arm64_STRH_IMM(block, src_reg, base_reg, offset);
    else if ((uop->imm_data == 1) && REG_IS_L(src_size))
        host_arm64_STRB_IMM(block, src_reg, base_reg, offset);
    else
        fatal("STORE_PTR_REG %02x %i\n", uop->src_reg_a_real, (int) uop->imm_data);

    return 0;
}

static int
codegen_SWAP_PTR_IDX16(codeblock_t *block, uop_t *uop)
{
    int idx_a = HOST_REG_GET(uop->src_reg_a_real);
    int idx_b = HOST_REG_GET(uop->src_reg_b_real);

    /*V0 and V1 hold no IR register (codegen_host_fp_reg_list starts at V8)*/
    host_arm64_MOVX_IMM(block, REG_TEMP, (uint64_t) uop->p);
    host_arm64_ADDX_REG_UXTW(block, REG_TEMP2, REG_TEMP, idx_a);
    host_arm64_ADDX_REG_UXTW(block, REG_TEMP, REG_TEMP, idx_b);
    host_arm64_LDR_Q128_BASE(block, REG_V0, REG_TEMP2);
    host_arm64_LDR_Q128_BASE(block, REG_V1, REG_TEMP);
    host_arm64_STR_Q128_BASE(block, REG_V1, REG_TEMP2);
    host_arm64_STR_Q128_BASE(block, REG_V0, REG_TEMP);

    return 0;
}

static int
codegen_MOV_REG_PTR(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_arm64_MOVX_IMM(block, REG_TEMP, (uint64_t) uop->p);
    if (REG_IS_L(dest_size)) {
        host_arm64_LDR_IMM_W(block, dest_reg, REG_TEMP, 0);
    } else if (REG_IS_Q(dest_size) || REG_IS_D(dest_size)) {
        host_arm64_LDR_IMM_F64(block, dest_reg, REG_TEMP, 0);
    } else
        fatal("MOV_REG_PTR %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOVZX_REG_PTR_8(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_arm64_MOVX_IMM(block, REG_TEMP, (uint64_t) uop->p);
    if (REG_IS_L(dest_size)) {
        host_arm64_LDRB_IMM_W(block, dest_reg, REG_TEMP, 0);
    } else if (REG_IS_W(dest_size)) {
        host_arm64_LDRB_IMM_W(block, REG_TEMP, REG_TEMP, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size)) {
        host_arm64_LDRB_IMM_W(block, REG_TEMP, REG_TEMP, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else
        fatal("MOVZX_REG_PTR_8 %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOVZX_REG_PTR_16(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    host_arm64_MOVX_IMM(block, REG_TEMP, (uint64_t) uop->p);
    if (REG_IS_L(dest_size)) {
        host_arm64_LDRH_IMM(block, dest_reg, REG_TEMP, 0);
    } else if (REG_IS_W(dest_size)) {
        host_arm64_LDRH_IMM(block, REG_TEMP, REG_TEMP, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else
        fatal("MOVZX_REG_PTR_16 %02x\n", uop->dest_reg_a_real);

    return 0;
}

static int
codegen_NOP(codeblock_t *block, uop_t *uop)
{
    return 0;
}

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
        host_arm64_ORR_REG_V(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_ORR_REG(block, dest_reg, src_reg_a, src_reg_b, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_ORR_REG(block, REG_TEMP, src_reg_a, src_reg_b, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg_b, 0xff);
        host_arm64_ORR_REG(block, dest_reg, src_reg_a, REG_TEMP, 0);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_UBFX(block, REG_TEMP, src_reg_b, 8, 8);
        host_arm64_ORR_REG(block, dest_reg, src_reg_a, REG_TEMP, 0);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg_b, 0xff);
        host_arm64_ORR_REG(block, dest_reg, src_reg_a, REG_TEMP, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_UBFX(block, REG_TEMP, src_reg_b, 8, 8);
        host_arm64_ORR_REG(block, dest_reg, src_reg_a, REG_TEMP, 8);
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
        host_arm64_ORR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size) && dest_reg == src_reg) {
        host_arm64_ORR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size) && dest_reg == src_reg) {
        host_arm64_ORR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size) && dest_reg == src_reg) {
        host_arm64_ORR_IMM(block, dest_reg, src_reg, uop->imm_data << 8);
    } else
        fatal("OR_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_PACKSSWB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_arm64_INS_D(block, REG_V_TEMP, dest_reg, 0, 0);
        host_arm64_INS_D(block, REG_V_TEMP, src_reg_b, 1, 0);
        host_arm64_SQXTN_V8B_8H(block, dest_reg, REG_V_TEMP);
    } else
        fatal("PACKSSWB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PACKSSDW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_arm64_INS_D(block, REG_V_TEMP, dest_reg, 0, 0);
        host_arm64_INS_D(block, REG_V_TEMP, src_reg_b, 1, 0);
        host_arm64_SQXTN_V4H_4S(block, dest_reg, REG_V_TEMP);
    } else
        fatal("PACKSSDW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PACKUSWB(codeblock_t *block, uop_t *uop)
{
    int dest_reg = HOST_REG_GET(uop->dest_reg_a_real), src_reg_b = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real), src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_arm64_INS_D(block, REG_V_TEMP, dest_reg, 0, 0);
        host_arm64_INS_D(block, REG_V_TEMP, src_reg_b, 1, 0);
        host_arm64_SQXTUN_V8B_8H(block, dest_reg, REG_V_TEMP);
    } else
        fatal("PACKUSWB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PADDB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ADD_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PADDB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PADDW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ADD_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PADDW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PADDD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ADD_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PADDD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PADDSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SQADD_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PADDSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PADDSW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SQADD_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PADDSW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PADDUSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_UQADD_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PADDUSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PADDUSW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_UQADD_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PADDUSW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PCMPEQB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_CMEQ_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PCMPEQB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PCMPEQW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_CMEQ_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PCMPEQW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PCMPEQD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_CMEQ_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PCMPEQD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PCMPGTB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_CMGT_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PCMPGTB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PCMPGTW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_CMGT_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PCMPGTW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PCMPGTD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_CMGT_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PCMPGTD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        /* FCVTZS converts NaNs to zero. Keeping only the top byte of each
           NaN gives +/-2^127, which saturates by sign as on the Athlon. */
        host_arm64_FCMEQ_V2S(block, REG_V_TEMP, src_reg_a, src_reg_a);
        host_arm64_ORR_IMM_V2S(block, REG_V_TEMP, 0xff, 24);
        host_arm64_AND_REG_V(block, REG_V_TEMP, src_reg_a, REG_V_TEMP);
        host_arm64_FCVTZS_V2S(block, dest_reg, REG_V_TEMP);
    } else
        fatal("PF2ID %02x\n", uop->dest_reg_a_real);

    return 0;
}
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
        host_arm64_FADD_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PFADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_FCMEQ_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PFCMPEQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_FCMGE_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PFCMPGE %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_FCMGT_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PFCMPGT %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        /* The destination unless the source is greater (a tie or a NaN keeps
           it), as the interpreter does; FMAX has other rules for both. */
        host_arm64_FCMGT_V2S(block, REG_V_TEMP, src_reg_b, src_reg_a);
        if (dest_reg != src_reg_a)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg_a);
        host_arm64_BIT_V(block, dest_reg, src_reg_b, REG_V_TEMP);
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
        /* As PFMAX: the destination unless the source is smaller. */
        host_arm64_FCMGT_V2S(block, REG_V_TEMP, src_reg_a, src_reg_b);
        if (dest_reg != src_reg_a)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg_a);
        host_arm64_BIT_V(block, dest_reg, src_reg_b, REG_V_TEMP);
    } else
        fatal("PFMIN %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_FMUL_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PFMUL %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        /* Keep exact semantics and preserve src when ModRM aliases dst/src. */
        if (dest_reg == src_reg_a) {
            host_arm64_FMOV_S_ONE(block, REG_V_TEMP);
            host_arm64_FDIV_S(block, dest_reg, REG_V_TEMP, src_reg_a);
        } else {
            host_arm64_FMOV_S_ONE(block, dest_reg);
            host_arm64_FDIV_S(block, dest_reg, dest_reg, src_reg_a);
        }
        host_arm64_DUP_V2S(block, dest_reg, dest_reg, 0);
    } else
        fatal("PFRCP %02x\n", uop->dest_reg_a_real);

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
        /* PFACC semantics map directly to pairwise add across src_a/src_b vectors:
           dst[0] = src_a[0] + src_a[1], dst[1] = src_b[0] + src_b[1]. */
        host_arm64_FADDP_V2S(block, dest_reg, src_reg_a, src_reg_b);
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
        /* Pairwise semantics:
           dst[0] = src_a[0] - src_a[1], dst[1] = src_b[0] - src_b[1]. */
        host_arm64_DUP_V2S(block, REG_V_TEMP, src_reg_a, 0);
        host_arm64_DUP_V2S(block, dest_reg, src_reg_a, 1);
        host_arm64_FSUB_V2S(block, REG_V_TEMP, REG_V_TEMP, dest_reg);

        host_arm64_DUP_V2S(block, dest_reg, src_reg_b, 0);
        host_arm64_DUP_V2S(block, src_reg_a, src_reg_b, 1);
        host_arm64_FSUB_V2S(block, dest_reg, dest_reg, src_reg_a);

        host_arm64_ZIP1_V2S(block, dest_reg, REG_V_TEMP, dest_reg);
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
        /* Pairwise semantics:
           dst[0] = src_a[0] - src_a[1], dst[1] = src_b[0] + src_b[1]. */
        host_arm64_DUP_V2S(block, REG_V_TEMP, src_reg_a, 0);
        host_arm64_DUP_V2S(block, dest_reg, src_reg_a, 1);
        host_arm64_FSUB_V2S(block, REG_V_TEMP, REG_V_TEMP, dest_reg);

        host_arm64_DUP_V2S(block, dest_reg, src_reg_b, 0);
        host_arm64_DUP_V2S(block, src_reg_a, src_reg_b, 1);
        host_arm64_FADD_V2S(block, dest_reg, dest_reg, src_reg_a);

        host_arm64_ZIP1_V2S(block, dest_reg, REG_V_TEMP, dest_reg);
    } else
        fatal("PFPNACC %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        /* Alias-safe swap using source snapshot:
           dst[0] = src[1], dst[1] = src[0]. */
        host_arm64_FMOV_D_D(block, REG_V_TEMP, src_reg_a);
        host_arm64_DUP_V2S(block, dest_reg, REG_V_TEMP, 1);
        host_arm64_DUP_V2S(block, REG_V_TEMP, REG_V_TEMP, 0);
        host_arm64_INS_S(block, dest_reg, REG_V_TEMP, 1, 0);
    } else
        fatal("PSWAPD %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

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
        /* 1.0 / sqrt(x) in double precision, rounded to single once, as the
           interpreter does it; in single precision it rounds twice. */
        host_arm64_FCVT_D_S(block, REG_V_TEMP, src_reg_a);
        host_arm64_FSQRT_D(block, REG_V_TEMP, REG_V_TEMP);
        host_arm64_FMOV_S_ONE(block, dest_reg);
        host_arm64_FCVT_D_S(block, dest_reg, dest_reg);
        host_arm64_FDIV_D(block, dest_reg, dest_reg, REG_V_TEMP);
        host_arm64_FCVT_S_D(block, dest_reg, dest_reg);
        host_arm64_DUP_V2S(block, dest_reg, dest_reg, 0);
    } else
        fatal("PFRSQRT %02x\n", uop->dest_reg_a_real);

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
        host_arm64_FSUB_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PFSUB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_SCVTF_V2S(block, dest_reg, src_reg_a);
    } else
        fatal("PI2FD %02x\n", uop->dest_reg_a_real);

    return 0;
}

static int
codegen_PMADDWD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SMULL_V4S_4H(block, REG_V_TEMP, src_reg_a, src_reg_b);
        host_arm64_ADDP_V4S(block, dest_reg, REG_V_TEMP, REG_V_TEMP);
    } else
        fatal("PMADDWD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PMULHW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SMULL_V4S_4H(block, dest_reg, src_reg_a, src_reg_b);
        host_arm64_SHRN_V4H_4S(block, dest_reg, dest_reg, 16);
    } else
        fatal("PMULHW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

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
        host_arm64_SMULL_V4S_4H(block, REG_V_TEMP, src_reg_a, src_reg_b);
        host_arm64_SRSHR_V4S(block, REG_V_TEMP, REG_V_TEMP, 16);
        host_arm64_XTN_V4H_4S(block, dest_reg, REG_V_TEMP);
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
        host_arm64_URHADD_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PAVGUSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PMULLW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_MUL_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PMULLW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PSLLW_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        if (uop->imm_data == 0)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg);
        else if (uop->imm_data > 15)
            host_arm64_EOR_REG_V(block, dest_reg, dest_reg, dest_reg);
        else
            host_arm64_SHL_V4H(block, dest_reg, src_reg, uop->imm_data);
    } else
        fatal("PSLLW_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_PSLLD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        if (uop->imm_data == 0)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg);
        else if (uop->imm_data > 31)
            host_arm64_EOR_REG_V(block, dest_reg, dest_reg, dest_reg);
        else
            host_arm64_SHL_V2S(block, dest_reg, src_reg, uop->imm_data);
    } else
        fatal("PSLLD_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_PSLLQ_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        if (uop->imm_data == 0)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg);
        else if (uop->imm_data > 63)
            host_arm64_EOR_REG_V(block, dest_reg, dest_reg, dest_reg);
        else
            host_arm64_SHL_V2D(block, dest_reg, src_reg, uop->imm_data);
    } else
        fatal("PSLLQ_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_PSRAW_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        if (uop->imm_data == 0)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg);
        else if (uop->imm_data > 15)
            host_arm64_SSHR_V4H(block, dest_reg, src_reg, 15);
        else
            host_arm64_SSHR_V4H(block, dest_reg, src_reg, uop->imm_data);
    } else
        fatal("PSRAW_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_PSRAD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        if (uop->imm_data == 0)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg);
        else if (uop->imm_data > 31)
            host_arm64_SSHR_V2S(block, dest_reg, src_reg, 31);
        else
            host_arm64_SSHR_V2S(block, dest_reg, src_reg, uop->imm_data);
    } else
        fatal("PSRAD_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_PSRLW_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        if (uop->imm_data == 0)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg);
        else if (uop->imm_data > 15)
            host_arm64_EOR_REG_V(block, dest_reg, dest_reg, dest_reg);
        else
            host_arm64_USHR_V4H(block, dest_reg, src_reg, uop->imm_data);
    } else
        fatal("PSRLW_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_PSRLD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        if (uop->imm_data == 0)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg);
        else if (uop->imm_data > 31)
            host_arm64_EOR_REG_V(block, dest_reg, dest_reg, dest_reg);
        else
            host_arm64_USHR_V2S(block, dest_reg, src_reg, uop->imm_data);
    } else
        fatal("PSRLD_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_PSRLQ_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        if (uop->imm_data == 0)
            host_arm64_FMOV_D_D(block, dest_reg, src_reg);
        else if (uop->imm_data > 63)
            host_arm64_EOR_REG_V(block, dest_reg, dest_reg, dest_reg);
        else
            host_arm64_USHR_V2D(block, dest_reg, src_reg, uop->imm_data);
    } else
        fatal("PSRLQ_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

/*The count of an MMX shift by a register into REG_TEMP, for USHL and SSHL:
  negative for a right shift. They take a signed byte, so the 64-bit operand
  is limited to 127, which shifts out every bit of any element*/
static void
mmx_shift_count(codeblock_t *block, int count_reg, int right)
{
    host_arm64_FMOV_Q_D(block, REG_TEMP, count_reg);
    host_arm64_MOVZ_IMM(block, REG_TEMP2, 127);
    host_arm64_CMPX_IMM(block, REG_TEMP, 127);
    host_arm64_CSELX_LS(block, REG_TEMP, REG_TEMP, REG_TEMP2);
    if (right)
        host_arm64_SUB_REG(block, REG_TEMP, REG_WZR, REG_TEMP, 0);
}
static int
codegen_PSLLW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        mmx_shift_count(block, src_reg_b, 0);
        host_arm64_DUP_V4H_W(block, REG_V_TEMP, REG_TEMP);
        host_arm64_USHL_V4H(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("PSLLW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSLLD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        mmx_shift_count(block, src_reg_b, 0);
        host_arm64_DUP_V2S_W(block, REG_V_TEMP, REG_TEMP);
        host_arm64_USHL_V2S(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("PSLLD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSLLQ(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        mmx_shift_count(block, src_reg_b, 0);
        host_arm64_FMOV_D_Q(block, REG_V_TEMP, REG_TEMP);
        host_arm64_USHL_D(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("PSLLQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSRAW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        mmx_shift_count(block, src_reg_b, 1);
        host_arm64_DUP_V4H_W(block, REG_V_TEMP, REG_TEMP);
        host_arm64_SSHL_V4H(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("PSRAW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSRAD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        mmx_shift_count(block, src_reg_b, 1);
        host_arm64_DUP_V2S_W(block, REG_V_TEMP, REG_TEMP);
        host_arm64_SSHL_V2S(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("PSRAD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSRLW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        mmx_shift_count(block, src_reg_b, 1);
        host_arm64_DUP_V4H_W(block, REG_V_TEMP, REG_TEMP);
        host_arm64_USHL_V4H(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("PSRLW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSRLD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        mmx_shift_count(block, src_reg_b, 1);
        host_arm64_DUP_V2S_W(block, REG_V_TEMP, REG_TEMP);
        host_arm64_USHL_V2S(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("PSRLD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSRLQ(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        mmx_shift_count(block, src_reg_b, 1);
        host_arm64_FMOV_D_Q(block, REG_V_TEMP, REG_TEMP);
        host_arm64_USHL_D(block, dest_reg, src_reg_a, REG_V_TEMP);
    } else
        fatal("PSRLQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PSUBB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SUB_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PSUBB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSUBW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SUB_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PSUBW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSUBD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SUB_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PSUBD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSUBSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SQSUB_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PSUBSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSUBSW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_SQSUB_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PSUBSW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSUBUSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_UQSUB_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PSUBUSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PSUBUSW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_UQSUB_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PSUBUSW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_PUNPCKHBW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ZIP2_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PUNPCKHBW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PUNPCKHWD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ZIP2_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PUNPCKHWD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PUNPCKHDQ(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ZIP2_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PUNPCKHDQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PUNPCKLBW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ZIP1_V8B(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PUNPCKLBW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PUNPCKLWD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ZIP1_V4H(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PUNPCKLWD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}
static int
codegen_PUNPCKLDQ(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_arm64_ZIP1_V2S(block, dest_reg, src_reg_a, src_reg_b);
    } else
        fatal("PUNPCKLDQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    return 0;
}

static int
codegen_ROL(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_arm64_mov_imm(block, REG_TEMP2, 32);
        host_arm64_SUB_REG(block, REG_TEMP2, REG_TEMP2, shift_reg, 0);
        host_arm64_ROR(block, dest_reg, src_reg, REG_TEMP2);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_mov_imm(block, REG_TEMP2, 16);
        host_arm64_UBFX(block, REG_TEMP, src_reg, 0, 16);
        host_arm64_SUB_REG(block, REG_TEMP2, REG_TEMP2, shift_reg, 0);
        host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 16);
        host_arm64_ROR(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
        cs = cs;
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_mov_imm(block, REG_TEMP2, 8);
        host_arm64_SUB_REG(block, REG_TEMP2, REG_TEMP2, shift_reg, 0);
        host_arm64_UBFX(block, REG_TEMP, src_reg, 0, 8);
        host_arm64_AND_IMM(block, REG_TEMP2, REG_TEMP2, 7);
        host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 8);
        host_arm64_LSR(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_mov_imm(block, REG_TEMP2, 8);
        host_arm64_SUB_REG(block, REG_TEMP2, REG_TEMP2, shift_reg, 0);
        host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
        host_arm64_AND_IMM(block, REG_TEMP2, REG_TEMP2, 7);
        host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 8);
        host_arm64_LSR(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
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
                host_arm64_MOV_REG(block, dest_reg, src_reg, 0);
        } else {
            host_arm64_MOV_REG_ROR(block, dest_reg, src_reg, 32 - (uop->imm_data & 31));
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if ((uop->imm_data & 15) == 0) {
            if (src_reg != dest_reg)
                host_arm64_BFI(block, dest_reg, src_reg, 0, 16);
        } else {
            host_arm64_UBFX(block, REG_TEMP, src_reg, 0, 16);
            host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 16);
            host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 16 - (uop->imm_data & 15));
            host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
        }
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if ((uop->imm_data & 7) == 0) {
            if (src_reg != dest_reg)
                host_arm64_BFI(block, dest_reg, src_reg, 0, 8);
        } else {
            host_arm64_UBFX(block, REG_TEMP, src_reg, 0, 8);
            host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 8);
            host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8 - (uop->imm_data & 7));
            host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
        }
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        if ((uop->imm_data & 7) == 0) {
            if (src_reg != dest_reg)
                fatal("ROL_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
        } else {
            host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
            host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 8);
            host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8 - (uop->imm_data & 7));
            host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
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
        host_arm64_ROR(block, dest_reg, src_reg, shift_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_UBFX(block, REG_TEMP, src_reg, 0, 16);
        host_arm64_AND_IMM(block, REG_TEMP2, shift_reg, 15);
        host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 16);
        host_arm64_LSR(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_UBFX(block, REG_TEMP, src_reg, 0, 8);
        host_arm64_AND_IMM(block, REG_TEMP2, shift_reg, 7);
        host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 8);
        host_arm64_LSR(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
        host_arm64_AND_IMM(block, REG_TEMP2, shift_reg, 7);
        host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 8);
        host_arm64_LSR(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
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
                host_arm64_MOV_REG(block, dest_reg, src_reg, 0);
        } else {
            host_arm64_MOV_REG_ROR(block, dest_reg, src_reg, uop->imm_data & 31);
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if ((uop->imm_data & 15) == 0) {
            if (src_reg != dest_reg)
                fatal("ROR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
        } else {
            host_arm64_UBFX(block, REG_TEMP, src_reg, 0, 16);
            host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 16);
            host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, uop->imm_data & 15);
            host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
        }
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if ((uop->imm_data & 7) == 0) {
            if (src_reg != dest_reg)
                fatal("ROR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
        } else {
            host_arm64_UBFX(block, REG_TEMP, src_reg, 0, 8);
            host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 8);
            host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, uop->imm_data & 7);
            host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
        }
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        if ((uop->imm_data & 7) == 0) {
            if (src_reg != dest_reg)
                fatal("ROR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
        } else {
            host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
            host_arm64_ORR_REG(block, REG_TEMP, REG_TEMP, REG_TEMP, 8);
            host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, uop->imm_data & 7);
            host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
        }
    } else
        fatal("ROR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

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
        host_arm64_ASR(block, dest_reg, src_reg, shift_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, 16);
        host_arm64_ASR(block, REG_TEMP, REG_TEMP, shift_reg);
        host_arm64_UBFX(block, REG_TEMP, REG_TEMP, 16, 16);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, 24);
        host_arm64_ASR(block, REG_TEMP, REG_TEMP, shift_reg);
        host_arm64_UBFX(block, REG_TEMP, REG_TEMP, 24, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, 16);
        host_arm64_ASR(block, REG_TEMP, REG_TEMP, shift_reg);
        host_arm64_UBFX(block, REG_TEMP, REG_TEMP, 24, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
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
        host_arm64_MOV_REG_ASR(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, 16);
        host_arm64_MOV_REG_ASR(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_UBFX(block, REG_TEMP, REG_TEMP, 16, 16);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, 24);
        host_arm64_MOV_REG_ASR(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_UBFX(block, REG_TEMP, REG_TEMP, 24, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, 16);
        host_arm64_MOV_REG_ASR(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_UBFX(block, REG_TEMP, REG_TEMP, 24, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SAR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}
static int
codegen_SHL(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_arm64_LSL(block, dest_reg, src_reg, shift_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_LSL(block, REG_TEMP, src_reg, shift_reg);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_LSL(block, REG_TEMP, src_reg, shift_reg);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
        host_arm64_LSL(block, REG_TEMP, REG_TEMP, shift_reg);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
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
        host_arm64_MOV_REG(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
        host_arm64_MOV_REG(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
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
        host_arm64_LSR(block, dest_reg, src_reg, shift_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, 0xffff);
        host_arm64_LSR(block, REG_TEMP, REG_TEMP, shift_reg);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, 0xff);
        host_arm64_LSR(block, REG_TEMP, REG_TEMP, shift_reg);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
        host_arm64_LSR(block, REG_TEMP, REG_TEMP, shift_reg);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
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
        host_arm64_MOV_REG_LSR(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, 0xffff);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg, 0xff);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_UBFX(block, REG_TEMP, src_reg, 8, 8);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SHR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_STORE_PTR_IMM(codeblock_t *block, uop_t *uop)
{
    host_arm64_mov_imm(block, REG_W16, uop->imm_data);

    if (in_range12_w((uintptr_t) uop->p - (uintptr_t) &cpu_state))
        host_arm64_STR_IMM_W(block, REG_W16, REG_CPUSTATE, (uintptr_t) uop->p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_STORE_PTR_IMM - not in range\n");

    return 0;
}
static int
codegen_STORE_PTR_IMM_8(codeblock_t *block, uop_t *uop)
{
    host_arm64_mov_imm(block, REG_W16, uop->imm_data);

    if (in_range12_b((uintptr_t) uop->p - (uintptr_t) &cpu_state))
        host_arm64_STRB_IMM(block, REG_W16, REG_CPUSTATE, (uintptr_t) uop->p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_STORE_PTR_IMM - not in range\n");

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
        host_arm64_SUB_REG(block, dest_reg, src_reg_a, src_reg_b, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_SUB_REG(block, REG_TEMP, src_reg_a, src_reg_b, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_SUB_REG(block, REG_TEMP, src_reg_a, src_reg_b, 0);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b)) {
        host_arm64_SUB_REG_LSR(block, REG_TEMP, src_reg_a, src_reg_b, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_SUB_REG(block, REG_TEMP, src_reg_a, src_reg_b, 8);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_arm64_MOV_REG_LSR(block, REG_TEMP, src_reg_a, 8);
        host_arm64_SUB_REG_LSR(block, REG_TEMP, REG_TEMP, src_reg_b, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_SUB_REG(block, REG_TEMP, src_reg_a, src_reg_b, 8);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b)) {
        host_arm64_MOV_REG_LSR(block, REG_TEMP, src_reg_a, 8);
        host_arm64_SUB_REG_LSR(block, REG_TEMP, REG_TEMP, src_reg_b, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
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
        host_arm64_SUB_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_arm64_SUB_IMM(block, REG_TEMP, src_reg, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 16);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_arm64_SUB_IMM(block, REG_TEMP, src_reg, uop->imm_data);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_B(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_SUB_IMM(block, REG_TEMP, src_reg, uop->imm_data << 8);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 0, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size)) {
        host_arm64_SUB_IMM(block, REG_TEMP, src_reg, uop->imm_data << 8);
        host_arm64_MOV_REG_LSR(block, REG_TEMP, REG_TEMP, 8);
        host_arm64_BFI(block, dest_reg, REG_TEMP, 8, 8);
    } else
        fatal("SUB_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

static int
codegen_TEST_JNS_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_arm64_TST_IMM(block, src_reg, 1 << 31);
    } else if (REG_IS_W(src_size)) {
        host_arm64_TST_IMM(block, src_reg, 1 << 15);
    } else if (REG_IS_B(src_size)) {
        host_arm64_TST_IMM(block, src_reg, 1 << 7);
    } else
        fatal("TEST_JNS_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BEQ_(block);

    return 0;
}
static int
codegen_TEST_JS_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_arm64_TST_IMM(block, src_reg, 1 << 31);
    } else if (REG_IS_W(src_size)) {
        host_arm64_TST_IMM(block, src_reg, 1 << 15);
    } else if (REG_IS_B(src_size)) {
        host_arm64_TST_IMM(block, src_reg, 1 << 7);
    } else
        fatal("TEST_JS_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_arm64_BNE_(block);

    return 0;
}

/*ARM64 condition for each uop_cc_t, after a CMP of the operands shifted up
  to bit 31*/
static const int arm64_cc[16] = {
    [UOP_CC_O] = 0x6 /*VS*/, [UOP_CC_NO] = 0x7 /*VC*/,
    [UOP_CC_B] = 0x3 /*CC*/, [UOP_CC_NB] = 0x2 /*CS*/,
    [UOP_CC_Z] = 0x0 /*EQ*/, [UOP_CC_NZ] = 0x1 /*NE*/,
    [UOP_CC_BE] = 0x9 /*LS*/, [UOP_CC_NBE] = 0x8 /*HI*/,
    [UOP_CC_S] = 0x4 /*MI*/, [UOP_CC_NS] = 0x5 /*PL*/,
    [UOP_CC_L] = 0xb /*LT*/, [UOP_CC_NL] = 0xa /*GE*/,
    [UOP_CC_LE] = 0xd /*LE*/, [UOP_CC_NLE] = 0xc /*GT*/
};

static int
codegen_CMP_SET(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_CMP_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 16);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 16);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg_a, 24);
        host_arm64_CMP_REG_LSL(block, REG_TEMP, src_reg_b, 24);
    } else
        fatal("CMP_SET %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);
    if (!REG_IS_L(dest_size))
        fatal("CMP_SET dest %02x\n", uop->dest_reg_a_real);

    host_arm64_CSET(block, dest_reg, arm64_cc[uop->imm_data & 0xf]);

    return 0;
}
static int
codegen_TEST_SET(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_arm64_CMP_IMM(block, src_reg, 0);
    } else if (REG_IS_W(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, 16);
        host_arm64_CMP_IMM(block, REG_TEMP, 0);
    } else if (REG_IS_B(src_size)) {
        host_arm64_MOV_REG(block, REG_TEMP, src_reg, 24);
        host_arm64_CMP_IMM(block, REG_TEMP, 0);
    } else
        fatal("TEST_SET %02x\n", uop->src_reg_a_real);
    if (!REG_IS_L(dest_size))
        fatal("TEST_SET dest %02x\n", uop->dest_reg_a_real);

    host_arm64_CSET(block, dest_reg, arm64_cc[uop->imm_data & 0xf]);

    return 0;
}

/*The dividend is src_reg_a, and src_reg_b above it at 32 bits*/
static int
codegen_UDIV(codeblock_t *block, uop_t *uop)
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
        fatal("UDIV %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    if (uop->imm_data == 32) {
        host_arm64_MOV_REG(block, REG_TEMP, lo_reg, 0);
        host_arm64_ORRX_REG(block, REG_TEMP, REG_TEMP, hi_reg, 32);
        host_arm64_MOV_REG(block, REG_TEMP2, den_reg, 0);
        host_arm64_UDIVX(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_MOV_REG(block, dest_reg, REG_TEMP, 0);
    } else
        host_arm64_UDIV(block, dest_reg, lo_reg, den_reg);

    return 0;
}
static int
codegen_SDIV(codeblock_t *block, uop_t *uop)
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
        fatal("SDIV %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    if (uop->imm_data == 32) {
        host_arm64_MOV_REG(block, REG_TEMP, lo_reg, 0);
        host_arm64_ORRX_REG(block, REG_TEMP, REG_TEMP, hi_reg, 32);
        host_arm64_SBFX_X(block, REG_TEMP2, den_reg, 0, 32);
        host_arm64_SDIVX(block, REG_TEMP, REG_TEMP, REG_TEMP2);
        host_arm64_MOV_REG(block, dest_reg, REG_TEMP, 0);
    } else
        host_arm64_SDIV(block, dest_reg, lo_reg, den_reg);

    return 0;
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

    if (uop->imm_data == 32) {
        host_arm64_MOV_REG(block, REG_TEMP, lo_reg, 0);
        host_arm64_ORRX_REG(block, REG_TEMP, REG_TEMP, hi_reg, 32);
    } else
        host_arm64_SBFX_X(block, REG_TEMP, lo_reg, 0, 32);
    host_arm64_CMPX_IMM(block, REG_TEMP, 0);
    host_arm64_CNEGX_LT(block, REG_TEMP, REG_TEMP);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, uop->imm_data - 1, 65 - uop->imm_data);
    host_arm64_SBFX_X(block, REG_TEMP2, den_reg, 0, 32);
    host_arm64_CMPX_IMM(block, REG_TEMP2, 0);
    host_arm64_CNEGX_LT(block, REG_TEMP2, REG_TEMP2);
    host_arm64_CMPX_REG(block, REG_TEMP, REG_TEMP2);
    host_arm64_CSET(block, dest_reg, arm64_cc[UOP_CC_B]);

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

    host_arm64_FMOV_Q_D(block, REG_TEMP, mant_reg);
    host_arm64_UBFX(block, REG_TEMP2, exp_reg, 0, 15);
    /*The sources are read: dest_reg, which can be exp_reg, from here on*/
    host_arm64_ORRX_REG(block, REG_X16, REG_TEMP, REG_TEMP2, 0);
    host_arm64_CMPX_IMM(block, REG_X16, 0);
    host_arm64_CSET(block, dest_reg, arm64_cc[UOP_CC_Z]);
    host_arm64_SUB_IMM(block, REG_TEMP2, REG_TEMP2, 15361);
    host_arm64_CMP_IMM(block, REG_TEMP2, 2045);
    host_arm64_CSET(block, REG_TEMP2, arm64_cc[UOP_CC_B]);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 63, 1);
    host_arm64_AND_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2, 0);
    host_arm64_ORR_REG(block, dest_reg, dest_reg, REG_TEMP, 0);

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

    host_arm64_FMOV_Q_D(block, REG_TEMP, mant_reg);
    host_arm64_UBFX_X(block, REG_TEMP2, REG_TEMP, 11, 1);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 0, 63);
    host_arm64_ADDX_REG_LSL(block, REG_TEMP, REG_TEMP, REG_TEMP2, 0);
    host_arm64_ADDX_IMM(block, REG_TEMP, REG_TEMP, 0x3ff);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 11, 53);
    host_arm64_UBFX(block, REG_TEMP2, exp_reg, 0, 15);
    host_arm64_CMP_IMM(block, REG_TEMP2, 0);
    host_arm64_SUB_IMM(block, REG_TEMP2, REG_TEMP2, 15360);
    host_arm64_CSEL_EQ(block, REG_TEMP2, REG_WZR, REG_TEMP2); /*a zero's is 0*/
    host_arm64_UBFX(block, REG_X16, exp_reg, 15, 1);
    host_arm64_ORR_REG(block, REG_TEMP2, REG_TEMP2, REG_X16, 11);
    host_arm64_ADDX_REG_LSL(block, REG_TEMP, REG_TEMP, REG_TEMP2, 52);
    host_arm64_FMOV_D_Q(block, dest_reg, REG_TEMP);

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

    host_arm64_FMOV_Q_D(block, REG_TEMP, src_reg);
    host_arm64_UBFX_X(block, REG_TEMP2, REG_TEMP, 52, 11);
    host_arm64_SUB_IMM(block, REG_TEMP2, REG_TEMP2, 1);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 0, 63);
    host_arm64_CMPX_IMM(block, REG_TEMP, 0);
    host_arm64_CSEL_EQ(block, REG_TEMP2, REG_WZR, REG_TEMP2);
    host_arm64_CMP_IMM(block, REG_TEMP2, 2046);
    host_arm64_CSET(block, dest_reg, arm64_cc[UOP_CC_B]);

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
    host_arm64_FMOV_Q_D(block, REG_TEMP, src_reg);
    host_arm64_UBFX_X(block, REG_TEMP2, REG_TEMP, 0, 63);
    host_arm64_CMPX_IMM(block, REG_TEMP2, 0);
    host_arm64_CSET_NE(block, REG_TEMP2);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 0, 52);
    host_arm64_ORRX_REG(block, REG_TEMP, REG_TEMP, REG_TEMP2, 52);
    host_arm64_ORRX_REG(block, REG_TEMP, REG_XZR, REG_TEMP, 11);
    host_arm64_FMOV_D_Q(block, dest_reg, REG_TEMP);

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

    host_arm64_FMOV_Q_D(block, REG_TEMP, src_reg);
    host_arm64_UBFX_X(block, REG_TEMP2, REG_TEMP, 52, 11);
    host_arm64_CMP_IMM(block, REG_TEMP2, 0);
    host_arm64_ADD_IMM(block, REG_TEMP2, REG_TEMP2, 15360);
    host_arm64_CSEL_EQ(block, REG_TEMP2, REG_WZR, REG_TEMP2);
    host_arm64_UBFX_X(block, REG_TEMP, REG_TEMP, 63, 1);
    host_arm64_ORR_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP, 15);
    host_arm64_BFI(block, dest_reg, REG_TEMP2, 0, 16);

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

    host_arm64_CMP_IMM(block, src_reg_a, 0);
    if (REG_IS_L(dest_size))
        host_arm64_CSEL_NE(block, dest_reg, src_reg_b, src_reg_c);
    else if (REG_IS_D(dest_size) || REG_IS_Q(dest_size))
        host_arm64_FCSEL_D_NE(block, dest_reg, src_reg_b, src_reg_c);
    else
        fatal("SELECT %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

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

    host_arm64_REV(block, dest_reg, src_reg);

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

    host_arm64_MUL(block, dest_reg, src_reg_a, src_reg_b);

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

    /*The full 64-bit product, and whether it equals its low word sign extended*/
    host_arm64_SMULL(block, REG_TEMP, src_reg_a, src_reg_b);
    host_arm64_CMP_X_W_SXTW(block, REG_TEMP, REG_TEMP);
    host_arm64_CSET(block, dest_reg, 0x1 /*NE*/);

    return 0;
}
static int
codegen_MUL_HI_common(codeblock_t *block, uop_t *uop, int is_signed)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (!REG_IS_L(dest_size) || !REG_IS_L(src_size_a) || !REG_IS_L(src_size_b))
        fatal("MUL_HI %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);

    if (is_signed)
        host_arm64_SMULL(block, REG_TEMP, src_reg_a, src_reg_b);
    else
        host_arm64_UMULL(block, REG_TEMP, src_reg_a, src_reg_b);
    host_arm64_LSR64_32(block, dest_reg, REG_TEMP);

    return 0;
}
static int
codegen_MUL_HI(codeblock_t *block, uop_t *uop)
{
    return codegen_MUL_HI_common(block, uop, 0);
}
static int
codegen_IMUL_HI(codeblock_t *block, uop_t *uop)
{
    return codegen_MUL_HI_common(block, uop, 1);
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

    if (reverse) {
        /*31 - leading zeros; for 0-31 that is the same as XOR 31*/
        host_arm64_CLZ(block, REG_TEMP, src_reg_a);
        host_arm64_EOR_IMM(block, REG_TEMP, REG_TEMP, 31);
    } else {
        host_arm64_RBIT(block, REG_TEMP, src_reg_a);
        host_arm64_CLZ(block, REG_TEMP, REG_TEMP);
    }
    host_arm64_CMP_IMM(block, src_reg_a, 0);
    host_arm64_CSEL_EQ(block, dest_reg, src_reg_b, REG_TEMP);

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
        host_arm64_EOR_REG_V(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_arm64_EOR_REG(block, dest_reg, src_reg_a, src_reg_b, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg_b, 0xffff);
        host_arm64_EOR_REG(block, dest_reg, src_reg_a, REG_TEMP, 0);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg_b, 0xff);
        host_arm64_EOR_REG(block, dest_reg, src_reg_a, REG_TEMP, 0);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_UBFX(block, REG_TEMP, src_reg_b, 8, 8);
        host_arm64_EOR_REG(block, dest_reg, src_reg_a, REG_TEMP, 0);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_B(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_AND_IMM(block, REG_TEMP, src_reg_b, 0xff);
        host_arm64_EOR_REG(block, dest_reg, src_reg_a, REG_TEMP, 8);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size_a) && REG_IS_BH(src_size_b) && dest_reg == src_reg_a) {
        host_arm64_UBFX(block, REG_TEMP, src_reg_b, 8, 8);
        host_arm64_EOR_REG(block, dest_reg, src_reg_a, REG_TEMP, 8);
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
        host_arm64_EOR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size) && dest_reg == src_reg) {
        host_arm64_EOR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size) && dest_reg == src_reg) {
        host_arm64_EOR_IMM(block, dest_reg, src_reg, uop->imm_data);
    } else if (REG_IS_BH(dest_size) && REG_IS_BH(src_size) && dest_reg == src_reg) {
        host_arm64_EOR_IMM(block, dest_reg, src_reg, uop->imm_data << 8);
    } else
        fatal("XOR_IMM %x %x\n", uop->dest_reg_a_real, uop->src_reg_a_real);

    return 0;
}

const uOpFn uop_handlers[UOP_MAX] = {
    [UOP_CALL_FUNC & UOP_MASK] = codegen_CALL_FUNC,
    [UOP_CALL_FUNC_RESULT &
        UOP_MASK]
    = codegen_CALL_FUNC_RESULT,
    [UOP_CALL_FUNC_RESULT_ORDERED &
        UOP_MASK]
    = codegen_CALL_FUNC_RESULT,
    [UOP_CALL_INSTRUCTION_FUNC &
        UOP_MASK]
    = codegen_CALL_INSTRUCTION_FUNC,
    [UOP_CALL_REP_STRING &
        UOP_MASK]
    = codegen_CALL_INSTRUCTION_FUNC,
    [UOP_SMI_EXIT_IMM &
        UOP_MASK]
    = codegen_SMI_EXIT_IMM,
    [UOP_SMI_EXIT &
        UOP_MASK]
    = codegen_SMI_EXIT_IMM,
    [UOP_CALL_FUNC_ORDERED &
        UOP_MASK]
    = codegen_CALL_FUNC,

    [UOP_JMP &
        UOP_MASK]
    = codegen_JMP,
    [UOP_JMP_DEST &
        UOP_MASK]
    = codegen_JMP_DEST,

    [UOP_LOAD_SEG &
        UOP_MASK]
    = codegen_LOAD_SEG,

    [UOP_LOAD_FUNC_ARG_0 &
        UOP_MASK]
    = codegen_LOAD_FUNC_ARG0,
    [UOP_LOAD_FUNC_ARG_1 &
        UOP_MASK]
    = codegen_LOAD_FUNC_ARG1,
    [UOP_LOAD_FUNC_ARG_2 &
        UOP_MASK]
    = codegen_LOAD_FUNC_ARG2,
    [UOP_LOAD_FUNC_ARG_3 &
        UOP_MASK]
    = codegen_LOAD_FUNC_ARG3,

    [UOP_LOAD_FUNC_ARG_0_IMM &
        UOP_MASK]
    = codegen_LOAD_FUNC_ARG0_IMM,
    [UOP_LOAD_FUNC_ARG_1_IMM &
        UOP_MASK]
    = codegen_LOAD_FUNC_ARG1_IMM,
    [UOP_LOAD_FUNC_ARG_2_IMM &
        UOP_MASK]
    = codegen_LOAD_FUNC_ARG2_IMM,
    [UOP_LOAD_FUNC_ARG_3_IMM &
        UOP_MASK]
    = codegen_LOAD_FUNC_ARG3_IMM,

    [UOP_STORE_P_IMM &
        UOP_MASK]
    = codegen_STORE_PTR_IMM,
    [UOP_STORE_P_IMM_8 &
        UOP_MASK]
    = codegen_STORE_PTR_IMM_8,

    [UOP_MEM_LOAD_ABS &
        UOP_MASK]
    = codegen_MEM_LOAD_ABS,
    [UOP_MEM_LOAD_REG &
        UOP_MASK]
    = codegen_MEM_LOAD_REG,
    [UOP_MEM_LOAD_REG_EA &
        UOP_MASK]
    = codegen_MEM_LOAD_REG_EA,
    [UOP_MEM_LOAD_SINGLE &
        UOP_MASK]
    = codegen_MEM_LOAD_SINGLE,
    [UOP_MEM_LOAD_DOUBLE &
        UOP_MASK]
    = codegen_MEM_LOAD_DOUBLE,

    [UOP_MEM_STORE_ABS &
        UOP_MASK]
    = codegen_MEM_STORE_ABS,
    [UOP_MEM_STORE_REG &
        UOP_MASK]
    = codegen_MEM_STORE_REG,
    [UOP_MEM_STORE_IMM_8 &
        UOP_MASK]
    = codegen_MEM_STORE_IMM_8,
    [UOP_MEM_STORE_IMM_16 &
        UOP_MASK]
    = codegen_MEM_STORE_IMM_16,
    [UOP_MEM_STORE_IMM_32 &
        UOP_MASK]
    = codegen_MEM_STORE_IMM_32,
    [UOP_MEM_STORE_SINGLE &
        UOP_MASK]
    = codegen_MEM_STORE_SINGLE,
    [UOP_MEM_STORE_DOUBLE &
        UOP_MASK]
    = codegen_MEM_STORE_DOUBLE,

    [UOP_MOV &
        UOP_MASK]
    = codegen_MOV,
    [UOP_MOV_PTR &
        UOP_MASK]
    = codegen_MOV_PTR,
    [UOP_MOV_IMM &
        UOP_MASK]
    = codegen_MOV_IMM,
    [UOP_MOVSX &
        UOP_MASK]
    = codegen_MOVSX,
    [UOP_MOVZX &
        UOP_MASK]
    = codegen_MOVZX,
    [UOP_MOV_DOUBLE_INT &
        UOP_MASK]
    = codegen_MOV_DOUBLE_INT,
    [UOP_MOV_INT_DOUBLE &
        UOP_MASK]
    = codegen_MOV_INT_DOUBLE,
    [UOP_MOV_INT_DOUBLE_64 &
        UOP_MASK]
    = codegen_MOV_INT_DOUBLE_64,
    [UOP_FP_CONTROL_SET &
        UOP_MASK]
    = codegen_FP_CONTROL_SET,
    [UOP_MOV_REG_PTR &
        UOP_MASK]
    = codegen_MOV_REG_PTR,
    [UOP_LOAD_PTR_IDX & UOP_MASK]  = codegen_LOAD_PTR_IDX,
    [UOP_STORE_PTR_IDX & UOP_MASK] = codegen_STORE_PTR_IDX,
    [UOP_STORE_PTR_REG & UOP_MASK] = codegen_STORE_PTR_REG,
    [UOP_SWAP_PTR_IDX16 & UOP_MASK] = codegen_SWAP_PTR_IDX16,
    [UOP_MOVZX_REG_PTR_8 &
        UOP_MASK]
    = codegen_MOVZX_REG_PTR_8,
    [UOP_MOVZX_REG_PTR_16 &
        UOP_MASK]
    = codegen_MOVZX_REG_PTR_16,

    [UOP_ADD &
        UOP_MASK]
    = codegen_ADD,
    [UOP_ADD_IMM &
        UOP_MASK]
    = codegen_ADD_IMM,
    [UOP_ADD_LSHIFT &
        UOP_MASK]
    = codegen_ADD_LSHIFT,
    [UOP_AND &
        UOP_MASK]
    = codegen_AND,
    [UOP_AND_IMM &
        UOP_MASK]
    = codegen_AND_IMM,
    [UOP_ANDN &
        UOP_MASK]
    = codegen_ANDN,
    [UOP_OR &
        UOP_MASK]
    = codegen_OR,
    [UOP_OR_IMM &
        UOP_MASK]
    = codegen_OR_IMM,
    [UOP_SUB &
        UOP_MASK]
    = codegen_SUB,
    [UOP_SUB_IMM &
        UOP_MASK]
    = codegen_SUB_IMM,
    [UOP_XOR &
        UOP_MASK]
    = codegen_XOR,
    [UOP_XOR_IMM &
        UOP_MASK]
    = codegen_XOR_IMM,

    [UOP_SAR &
        UOP_MASK]
    = codegen_SAR,
    [UOP_SAR_IMM &
        UOP_MASK]
    = codegen_SAR_IMM,
    [UOP_SHL &
        UOP_MASK]
    = codegen_SHL,
    [UOP_SHL_IMM &
        UOP_MASK]
    = codegen_SHL_IMM,
    [UOP_SHR &
        UOP_MASK]
    = codegen_SHR,
    [UOP_SHR_IMM &
        UOP_MASK]
    = codegen_SHR_IMM,
    [UOP_ROL &
        UOP_MASK]
    = codegen_ROL,
    [UOP_ROL_IMM &
        UOP_MASK]
    = codegen_ROL_IMM,
    [UOP_ROR &
        UOP_MASK]
    = codegen_ROR,
    [UOP_ROR_IMM &
        UOP_MASK]
    = codegen_ROR_IMM,

    [UOP_CMP_IMM_JZ &
        UOP_MASK]
    = codegen_CMP_IMM_JZ,

    [UOP_CMP_JB &
        UOP_MASK]
    = codegen_CMP_JB,
    [UOP_CMP_JNBE &
        UOP_MASK]
    = codegen_CMP_JNBE,
    [UOP_FCMP_JWITHIN_DEST &
        UOP_MASK]
    = codegen_FCMP_JWITHIN_DEST,
    [UOP_FCMP_JWITHIN_DEST_COLD &
        UOP_MASK]
    = codegen_FCMP_JWITHIN_DEST,
    [UOP_FDIV_JSLOW_DEST &
        UOP_MASK]
    = codegen_FDIV_JSLOW_DEST,
    [UOP_FDIV_FLAGS_JSLOW_DEST &
        UOP_MASK]
    = codegen_FDIV_FLAGS_JSLOW_DEST,
    [UOP_CMP_JNWITHIN &
        UOP_MASK]
    = codegen_CMP_JNWITHIN,
    [UOP_CMN_IMM_JC &
        UOP_MASK]
    = codegen_CMN_IMM_JC,
    [UOP_CMP_JNWITHIN_TOP &
        UOP_MASK]
    = codegen_CMP_JNWITHIN_TOP,

    [UOP_CMP_JNB_DEST &
        UOP_MASK]
    = codegen_CMP_JNB_DEST,
    [UOP_CMP_JNBE_DEST &
        UOP_MASK]
    = codegen_CMP_JNBE_DEST,
    [UOP_CMP_JNL_DEST &
        UOP_MASK]
    = codegen_CMP_JNL_DEST,
    [UOP_CMP_JNLE_DEST &
        UOP_MASK]
    = codegen_CMP_JNLE_DEST,
    [UOP_CMP_JNO_DEST &
        UOP_MASK]
    = codegen_CMP_JNO_DEST,
    [UOP_CMP_JNZ_DEST &
        UOP_MASK]
    = codegen_CMP_JNZ_DEST,
    [UOP_CMP_JB_DEST &
        UOP_MASK]
    = codegen_CMP_JB_DEST,
    [UOP_CMP_JBE_DEST &
        UOP_MASK]
    = codegen_CMP_JBE_DEST,
    [UOP_CMP_JL_DEST &
        UOP_MASK]
    = codegen_CMP_JL_DEST,
    [UOP_CMP_JLE_DEST &
        UOP_MASK]
    = codegen_CMP_JLE_DEST,
    [UOP_CMP_JO_DEST &
        UOP_MASK]
    = codegen_CMP_JO_DEST,
    [UOP_CMP_JZ_DEST &
        UOP_MASK]
    = codegen_CMP_JZ_DEST,

    [UOP_CMP_IMM_JNZ_DEST &
        UOP_MASK]
    = codegen_CMP_IMM_JNZ_DEST,
    [UOP_CMP_IMM_JZ_DEST &
        UOP_MASK]
    = codegen_CMP_IMM_JZ_DEST,
    [UOP_CMP_IMM_JZ_DEST_COLD &
        UOP_MASK]
    = codegen_CMP_IMM_JZ_DEST,
    [UOP_TEST_IMM_JZ_DEST_COLD &
        UOP_MASK]
    = codegen_TEST_IMM_JZ_DEST,

    [UOP_TEST_JNS_DEST &
        UOP_MASK]
    = codegen_TEST_JNS_DEST,
    [UOP_TEST_JS_DEST &
        UOP_MASK]
    = codegen_TEST_JS_DEST,
    [UOP_CMP_SET &
        UOP_MASK]
    = codegen_CMP_SET,
    [UOP_TEST_SET &
        UOP_MASK]
    = codegen_TEST_SET,
    [UOP_SELECT &
        UOP_MASK]
    = codegen_SELECT,
    [UOP_UDIV &
        UOP_MASK]
    = codegen_UDIV,
    [UOP_SDIV &
        UOP_MASK]
    = codegen_SDIV,
    [UOP_SDIV_FITS &
        UOP_MASK]
    = codegen_SDIV_FITS,
    [UOP_F80_FITS &
        UOP_MASK]
    = codegen_F80_FITS,
    [UOP_F80_TO_DOUBLE &
        UOP_MASK]
    = codegen_F80_TO_DOUBLE,
    [UOP_DOUBLE_NORMAL &
        UOP_MASK]
    = codegen_DOUBLE_NORMAL,
    [UOP_F80_MANT &
        UOP_MASK]
    = codegen_F80_MANT,
    [UOP_F80_EXP &
        UOP_MASK]
    = codegen_F80_EXP,
    [UOP_BSWAP &
        UOP_MASK]
    = codegen_BSWAP,
    [UOP_IMUL &
        UOP_MASK]
    = codegen_IMUL,
    [UOP_IMUL_OV &
        UOP_MASK]
    = codegen_IMUL_OV,
    [UOP_MUL_HI &
        UOP_MASK]
    = codegen_MUL_HI,
    [UOP_IMUL_HI &
        UOP_MASK]
    = codegen_IMUL_HI,
    [UOP_BSF &
        UOP_MASK]
    = codegen_BSF,
    [UOP_BSR &
        UOP_MASK]
    = codegen_BSR,

    [UOP_FP_ENTER &
        UOP_MASK]
    = codegen_FP_ENTER,
    [UOP_FP_ENTER_ORDERED &
        UOP_MASK]
    = codegen_FP_ENTER,
    [UOP_MMX_ENTER &
        UOP_MASK]
    = codegen_MMX_ENTER,

    [UOP_FADD &
        UOP_MASK]
    = codegen_FADD,
    [UOP_FADD_RC_S &
        UOP_MASK]
    = codegen_FADD_RC_S,
    [UOP_FCOM &
        UOP_MASK]
    = codegen_FCOM,
    [UOP_FCOM_SIGNED_ZERO &
        UOP_MASK]
    = codegen_FCOM_SIGNED_ZERO,
    [UOP_FCOM_CHKCOP &
        UOP_MASK]
    = codegen_FCOM_CHKCOP,
    [UOP_FDIV &
        UOP_MASK]
    = codegen_FDIV,
    [UOP_FMUL &
        UOP_MASK]
    = codegen_FMUL,
    [UOP_FSUB &
        UOP_MASK]
    = codegen_FSUB,

    [UOP_FABS &
        UOP_MASK]
    = codegen_FABS,
    [UOP_FCHS &
        UOP_MASK]
    = codegen_FCHS,
    [UOP_FSQRT &
        UOP_MASK]
    = codegen_FSQRT,
    [UOP_FROUND_S &
        UOP_MASK]
    = codegen_FROUND_S,

    [UOP_FROUND_RC_S &
        UOP_MASK]
    = codegen_FROUND_RC_S,
    [UOP_FTST &
        UOP_MASK]
    = codegen_FTST,

    [UOP_PACKSSWB &
        UOP_MASK]
    = codegen_PACKSSWB,
    [UOP_PACKSSDW &
        UOP_MASK]
    = codegen_PACKSSDW,
    [UOP_PACKUSWB &
        UOP_MASK]
    = codegen_PACKUSWB,

    [UOP_PADDB &
        UOP_MASK]
    = codegen_PADDB,
    [UOP_PADDW &
        UOP_MASK]
    = codegen_PADDW,
    [UOP_PADDD &
        UOP_MASK]
    = codegen_PADDD,
    [UOP_PADDSB &
        UOP_MASK]
    = codegen_PADDSB,
    [UOP_PADDSW &
        UOP_MASK]
    = codegen_PADDSW,
    [UOP_PADDUSB &
        UOP_MASK]
    = codegen_PADDUSB,
    [UOP_PADDUSW &
        UOP_MASK]
    = codegen_PADDUSW,

    [UOP_PCMPEQB &
        UOP_MASK]
    = codegen_PCMPEQB,
    [UOP_PCMPEQW &
        UOP_MASK]
    = codegen_PCMPEQW,
    [UOP_PCMPEQD &
        UOP_MASK]
    = codegen_PCMPEQD,
    [UOP_PCMPGTB &
        UOP_MASK]
    = codegen_PCMPGTB,
    [UOP_PCMPGTW &
        UOP_MASK]
    = codegen_PCMPGTW,
    [UOP_PCMPGTD &
        UOP_MASK]
    = codegen_PCMPGTD,

    [UOP_PF2ID &
        UOP_MASK]
    = codegen_PF2ID,
    [UOP_PFADD &
        UOP_MASK]
    = codegen_PFADD,
    [UOP_PFCMPEQ &
        UOP_MASK]
    = codegen_PFCMPEQ,
    [UOP_PFCMPGE &
        UOP_MASK]
    = codegen_PFCMPGE,
    [UOP_PFCMPGT &
        UOP_MASK]
    = codegen_PFCMPGT,
    [UOP_PFMAX &
        UOP_MASK]
    = codegen_PFMAX,
    [UOP_PFMIN &
        UOP_MASK]
    = codegen_PFMIN,
    [UOP_PFMUL &
        UOP_MASK]
    = codegen_PFMUL,
    [UOP_PFRCP &
        UOP_MASK]
    = codegen_PFRCP,
    [UOP_PFACC &
        UOP_MASK]
    = codegen_PFACC,
    [UOP_PFNACC &
        UOP_MASK]
    = codegen_PFNACC,
    [UOP_PFPNACC &
        UOP_MASK]
    = codegen_PFPNACC,
    [UOP_PSWAPD &
        UOP_MASK]
    = codegen_PSWAPD,
    [UOP_PFRSQRT &
        UOP_MASK]
    = codegen_PFRSQRT,
    [UOP_PFSUB &
        UOP_MASK]
    = codegen_PFSUB,
    [UOP_PI2FD &
        UOP_MASK]
    = codegen_PI2FD,

    [UOP_PMADDWD &
        UOP_MASK]
    = codegen_PMADDWD,
    [UOP_PMULHW &
        UOP_MASK]
    = codegen_PMULHW,
    [UOP_PMULHRW &
        UOP_MASK]
    = codegen_PMULHRW,
    [UOP_PAVGUSB &
        UOP_MASK]
    = codegen_PAVGUSB,
    [UOP_PMULLW &
        UOP_MASK]
    = codegen_PMULLW,

    [UOP_PSLLW_IMM &
        UOP_MASK]
    = codegen_PSLLW_IMM,
    [UOP_PSLLD_IMM &
        UOP_MASK]
    = codegen_PSLLD_IMM,
    [UOP_PSLLQ_IMM &
        UOP_MASK]
    = codegen_PSLLQ_IMM,
    [UOP_PSRAW_IMM &
        UOP_MASK]
    = codegen_PSRAW_IMM,
    [UOP_PSRAD_IMM &
        UOP_MASK]
    = codegen_PSRAD_IMM,
    [UOP_PSRLW_IMM &
        UOP_MASK]
    = codegen_PSRLW_IMM,
    [UOP_PSRLD_IMM &
        UOP_MASK]
    = codegen_PSRLD_IMM,
    [UOP_PSRLQ_IMM &
        UOP_MASK]
    = codegen_PSRLQ_IMM,
    [UOP_PSLLW &
        UOP_MASK]
    = codegen_PSLLW,
    [UOP_PSLLD &
        UOP_MASK]
    = codegen_PSLLD,
    [UOP_PSLLQ &
        UOP_MASK]
    = codegen_PSLLQ,
    [UOP_PSRAW &
        UOP_MASK]
    = codegen_PSRAW,
    [UOP_PSRAD &
        UOP_MASK]
    = codegen_PSRAD,
    [UOP_PSRLW &
        UOP_MASK]
    = codegen_PSRLW,
    [UOP_PSRLD &
        UOP_MASK]
    = codegen_PSRLD,
    [UOP_PSRLQ &
        UOP_MASK]
    = codegen_PSRLQ,

    [UOP_PSUBB &
        UOP_MASK]
    = codegen_PSUBB,
    [UOP_PSUBW &
        UOP_MASK]
    = codegen_PSUBW,
    [UOP_PSUBD &
        UOP_MASK]
    = codegen_PSUBD,
    [UOP_PSUBSB &
        UOP_MASK]
    = codegen_PSUBSB,
    [UOP_PSUBSW &
        UOP_MASK]
    = codegen_PSUBSW,
    [UOP_PSUBUSB &
        UOP_MASK]
    = codegen_PSUBUSB,
    [UOP_PSUBUSW &
        UOP_MASK]
    = codegen_PSUBUSW,

    [UOP_PUNPCKHBW &
        UOP_MASK]
    = codegen_PUNPCKHBW,
    [UOP_PUNPCKHWD &
        UOP_MASK]
    = codegen_PUNPCKHWD,
    [UOP_PUNPCKHDQ &
        UOP_MASK]
    = codegen_PUNPCKHDQ,
    [UOP_PUNPCKLBW &
        UOP_MASK]
    = codegen_PUNPCKLBW,
    [UOP_PUNPCKLWD &
        UOP_MASK]
    = codegen_PUNPCKLWD,
    [UOP_PUNPCKLDQ &
        UOP_MASK]
    = codegen_PUNPCKLDQ,

    [UOP_NOP_BARRIER &
        UOP_MASK]
    = codegen_NOP
};

void
codegen_direct_read_8(codeblock_t *block, int host_reg, void *p)
{
    if (in_range12_b((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_LDRB_IMM_W(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_read_8 - not in range\n");
}
void
codegen_direct_read_16(codeblock_t *block, int host_reg, void *p)
{
    if (in_range12_h((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_LDRH_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_read_16 - not in range\n");
}
void
codegen_direct_read_32(codeblock_t *block, int host_reg, void *p)
{
    if (in_range12_w((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_LDR_IMM_W(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_read_32 - not in range\n");
}
void
codegen_direct_read_64(codeblock_t *block, int host_reg, void *p)
{
    if (in_range12_q((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_LDR_IMM_F64(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_read_double - not in range\n");
}
void
codegen_direct_read_pointer(codeblock_t *block, int host_reg, void *p)
{
    if (in_range12_q((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_LDR_IMM_X(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_read_pointer - not in range\n");
}
void
codegen_direct_read_double(codeblock_t *block, int host_reg, void *p)
{
    if (in_range12_q((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_LDR_IMM_F64(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_read_double - not in range\n");
}
void
codegen_direct_read_st_8(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_XSP, IREG_TOP_diff_stack_offset);
    host_arm64_ADD_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_arm64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, 7);
    host_arm64_LDRB_REG(block, host_reg, REG_TEMP2, REG_TEMP);
}
void
codegen_direct_read_st_64(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_XSP, IREG_TOP_diff_stack_offset);
    host_arm64_ADD_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_arm64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, 7);
    host_arm64_LDR_REG_F64_S(block, host_reg, REG_TEMP2, REG_TEMP);
}
void
codegen_direct_read_st_double(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_XSP, IREG_TOP_diff_stack_offset);
    host_arm64_ADD_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_arm64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, 7);
    host_arm64_LDR_REG_F64_S(block, host_reg, REG_TEMP2, REG_TEMP);
}

void
codegen_direct_write_8(codeblock_t *block, void *p, int host_reg)
{
    if (in_range12_b((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STRB_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_8 - not in range\n");
}
void
codegen_direct_write_16(codeblock_t *block, void *p, int host_reg)
{
    if (in_range12_h((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STRH_IMM(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_16 - not in range\n");
}
void
codegen_direct_write_32(codeblock_t *block, void *p, int host_reg)
{
    if (in_range12_w((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STR_IMM_W(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_32 - not in range\n");
}
void
codegen_direct_write_64(codeblock_t *block, void *p, int host_reg)
{
    if (in_range12_q((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STR_IMM_F64(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_double - not in range\n");
}
void
codegen_direct_write_double(codeblock_t *block, void *p, int host_reg)
{
    if (in_range12_q((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STR_IMM_F64(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_double - not in range\n");
}
void
codegen_direct_write_st_8(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_XSP, IREG_TOP_diff_stack_offset);
    host_arm64_ADD_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_arm64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, 7);
    host_arm64_STRB_REG(block, host_reg, REG_TEMP2, REG_TEMP);
}
void
codegen_direct_write_st_64(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_XSP, IREG_TOP_diff_stack_offset);
    host_arm64_ADD_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_arm64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, 7);
    host_arm64_STR_REG_F64_S(block, host_reg, REG_TEMP2, REG_TEMP);
}
void
codegen_direct_write_st_double(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_XSP, IREG_TOP_diff_stack_offset);
    host_arm64_ADD_IMM(block, REG_TEMP, REG_TEMP, reg_idx);
    host_arm64_ADDX_IMM(block, REG_TEMP2, REG_CPUSTATE, (uintptr_t) base - (uintptr_t) &cpu_state);
    host_arm64_AND_IMM(block, REG_TEMP, REG_TEMP, 7);
    host_arm64_STR_REG_F64_S(block, host_reg, REG_TEMP2, REG_TEMP);
}

void
codegen_direct_write_ptr(codeblock_t *block, void *p, int host_reg)
{
    if (in_range12_q((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STR_IMM_Q(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_ptr - not in range\n");
}

void
codegen_direct_read_16_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    if (in_range12_h(stack_offset))
        host_arm64_LDRH_IMM(block, host_reg, REG_XSP, stack_offset);
    else
        fatal("codegen_direct_read_32_stack - not in range\n");
}
void
codegen_direct_read_32_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    if (in_range12_w(stack_offset))
        host_arm64_LDR_IMM_W(block, host_reg, REG_XSP, stack_offset);
    else
        fatal("codegen_direct_read_32_stack - not in range\n");
}
void
codegen_direct_read_pointer_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    if (in_range12_q(stack_offset))
        host_arm64_LDR_IMM_X(block, host_reg, REG_XSP, stack_offset);
    else
        fatal("codegen_direct_read_pointer_stack - not in range\n");
}
void
codegen_direct_read_64_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_arm64_LDR_IMM_F64(block, host_reg, REG_XSP, stack_offset);
}
void
codegen_direct_read_double_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_arm64_LDR_IMM_F64(block, host_reg, REG_XSP, stack_offset);
}

void
codegen_direct_write_32_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    if (in_range12_w(stack_offset))
        host_arm64_STR_IMM_W(block, host_reg, REG_XSP, stack_offset);
    else
        fatal("codegen_direct_write_32_stack - not in range\n");
}
void
codegen_direct_write_64_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_arm64_STR_IMM_F64(block, host_reg, REG_XSP, stack_offset);
}
void
codegen_direct_write_double_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_arm64_STR_IMM_F64(block, host_reg, REG_XSP, stack_offset);
}

void
codegen_set_jump_dest(codeblock_t *block, void *p)
{
    host_arm64_branch_set_offset(p, &block_write_data[block_pos]);
}

void
codegen_direct_write_8_imm(codeblock_t *block, void *p, uint8_t imm_data)
{
    /* Used by MOV_IMM-style uops to skip temp register materialization in the IR layer. */
    host_arm64_mov_imm(block, REG_W16, imm_data);

    if (in_range12_b((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STRB_IMM(block, REG_W16, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_8_imm - not in range\n");
}
void
codegen_direct_write_16_imm(codeblock_t *block, void *p, uint16_t imm_data)
{
    /* Mirrors 8/32-bit helpers so MOV_IMM-to-cpu_state stays a single backend write path. */
    host_arm64_mov_imm(block, REG_W16, imm_data);

    if (in_range12_h((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STRH_IMM(block, REG_W16, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_16_imm - not in range\n");
}
void
codegen_direct_write_32_imm(codeblock_t *block, void *p, uint32_t imm_data)
{
    /* 32-bit immediate store fast path used by generic emitters. */
    host_arm64_mov_imm(block, REG_W16, imm_data);

    if (in_range12_w((uintptr_t) p - (uintptr_t) &cpu_state))
        host_arm64_STR_IMM_W(block, REG_W16, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
    else
        fatal("codegen_direct_write_32_imm - not in range\n");
}
void
codegen_direct_write_32_imm_stack(codeblock_t *block, int stack_offset, uint32_t imm_data)
{
    /* Stack form keeps parity with direct cpu_state writes and enforces the same range guard. */
    host_arm64_mov_imm(block, REG_W16, imm_data);

    if (in_range12_w(stack_offset))
        host_arm64_STR_IMM_W(block, REG_W16, REG_XSP, stack_offset);
    else
        fatal("codegen_direct_write_32_imm_stack - not in range\n");
}
#endif
