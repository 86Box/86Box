#if defined __amd64__ || defined _M_X64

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
#    include "386_common.h"
#    include "codegen.h"
#    include "codegen_backend.h"
#    include "codegen_backend_x86-64_defs.h"
#    include "codegen_backend_x86-64_ops.h"
#    include "codegen_backend_x86-64_ops_sse.h"
#    include "codegen_ir.h"
#    include "codegen_ir_defs.h"
#    include "codegen_link.h"

#    define STACK_ARG0        (0)
#    define STACK_ARG1        (4)
#    define STACK_ARG2        (8)
#    define STACK_ARG3        (12)

/*AH-BH exist only for the first four registers; the allocator keeps
  registers accessed via AH-BH (IREG_EAX..EBX) out of R8-R15 (HOST_REG_FLAG_NO_HIGH_BYTE).*/
static inline int
host_reg_get(int reg)
{
    if (IREG_GET_SIZE(reg) == IREG_SIZE_BH) {
        if (IREG_GET_REG(reg) & ~3)
            fatal("x86-64 codegen: high byte of host register %i\n", IREG_GET_REG(reg));
        return IREG_GET_REG(reg) | 4;
    }
    return IREG_GET_REG(reg) & 15;
}
#    define HOST_REG_GET(reg) host_reg_get(reg)

#    define REG_IS_B(size)    (size == IREG_SIZE_B || size == IREG_SIZE_BH)
#    define REG_IS_BH(size)   (size == IREG_SIZE_BH)
#    define REG_IS_D(size)    (size == IREG_SIZE_D)

static inline int
REG_IS_L(int size)
{
    return size == IREG_SIZE_L;
}

static inline int
REG_IS_W(int size)
{
    return size == IREG_SIZE_W;
}

static inline int
REG_IS_Q(int size)
{
    return size == IREG_SIZE_Q;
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

    /*dest == src_b: moving src_a into dest first would clobber src_b; the
      operation commutes, so take the sources the other way round*/
    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        int t     = src_reg_a;
        src_reg_a = src_reg_b;
        src_reg_b = t;
    }

    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_LEA_REG_REG(block, dest_reg, src_reg_a, src_reg_b);
        else
            host_x86_ADD32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_ADD16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_ADD8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        if (dest_reg != src_reg)
            host_x86_LEA_REG_IMM(block, dest_reg, src_reg, uop->imm_data);
        else
            host_x86_ADD32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_ADD16_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_ADD8_REG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ADD_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}

static int
codegen_ADD_LSHIFT(codeblock_t *block, uop_t *uop)
{
    if (!uop->imm_data) {
        if (uop->dest_reg_a_real == uop->src_reg_a_real)
            host_x86_ADD32_REG_REG(block, uop->dest_reg_a_real, uop->src_reg_b_real);
        else
            host_x86_LEA_REG_REG(block, uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
    } else if (uop->imm_data < 4)
        host_x86_LEA_REG_REG_SHIFT(block, uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->imm_data);
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_ADD_LSHIFT - shift out of range %i\n", uop->imm_data);
#    endif
    return 0;
}

static int
codegen_LEA(codeblock_t *block, uop_t *uop)
{
    int dst_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int base_reg  = ir_reg_is_invalid(uop->src_reg_a) ? -1 : HOST_REG_GET(uop->src_reg_a_real);
    int index_reg = ir_reg_is_invalid(uop->src_reg_b) ? -1 : HOST_REG_GET(uop->src_reg_b_real);

    host_x86_LEA32(block, dst_reg, base_reg, index_reg, uop->cc & 3, (int32_t) uop->imm_data);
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

    /*dest == src_b: moving src_a into dest first would clobber src_b; the
      operation commutes, so take the sources the other way round*/
    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        int t     = src_reg_a;
        src_reg_a = src_reg_b;
        src_reg_b = t;
    }

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PAND_XREG_XREG(block, dest_reg, src_reg_b);
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_AND32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_AND16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_AND8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("AND %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_AND32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_AND16_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_AND8_REG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("AND_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}

static int
codegen_ANDN(codeblock_t *block, uop_t *uop)
{
    int dest_reg = HOST_REG_GET(uop->dest_reg_a_real);
#if 0
    int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
#endif
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PANDN_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ANDN %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

/*An exit that adds add to cycles first (uop->imm_data2), with no entry for it
  (codegen_exit_dest): the add in its own arm, which the path that goes on
  branches over. Every exit is an order barrier at least, so cycles is in
  memory. EXIT_ARM_SIZE keeps the branch over the arm and the arm in one
  code chunk: room for the branch, the longest add and the longest jump.*/
#    define EXIT_ARM_SIZE 32

static void
codegen_exit_add(codeblock_t *block, int add)
{
    host_x86_ADD32_ABS_IMM(block, &cpu_state._cycles, add);
}

static void
codegen_exit_arm(codeblock_t *block, int add, void *route)
{
    codegen_exit_add(block, add);
    host_x86_JMP(block, route);
}

/*A lazy site's exit (codegen_lazy_site): its branches go to a stub after the
  block that makes the site's stores, then leaves as the exit would.
  Identical stubs are emitted once.*/
#    define LAZY_STUB_PATCHES 2
typedef struct lazy_stub_t {
    uint32_t                  *patch[LAZY_STUB_PATCHES];
    int                        nr_patches;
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
    stub             = &lazy_stubs[nr_lazy_stubs++];
    stub->patch[0]   = patch;
    stub->nr_patches = 1;
    stub->list       = codegen_lazy_site;
    stub->route      = route;
    stub->add        = add;
}

/*Another branch, its rel32 at patch, to the exit codegen_lazy_exit just
  recorded*/
static void
codegen_lazy_exit_also(uint32_t *patch)
{
    lazy_stub_t *stub = &lazy_stubs[nr_lazy_stubs - 1];

    if (stub->nr_patches == LAZY_STUB_PATCHES)
        fatal("codegen_lazy_exit_also - too many branches\n");
    stub->patch[stub->nr_patches++] = patch;
}

static int
lazy_stubs_match(const lazy_stub_t *a, const lazy_stub_t *b)
{
    if ((a->route != b->route) || (a->add != b->add) || (a->list->nr != b->list->nr))
        return 0;
    for (int i = 0; i < a->list->nr; i++) {
        const codegen_lazy_store_t *sa = &a->list->stores[i];
        const codegen_lazy_store_t *sb = &b->list->stores[i];

        if ((sa->ireg != sb->ireg) || (sa->host_reg != sb->host_reg) || (sa->imm != sb->imm) || (sa->copy_size != sb->copy_size))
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

        h = (h ^ store->imm ^ ((uint64_t) store->ireg << 32) ^ ((uint64_t) store->host_reg << 40) ^ ((uint64_t) store->copy_size << 48)) * 0x9e3779b97f4a7c15ull;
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
            void *dest = codegen_exit_dest(stub->route, stub->add);

            next[i]  = first[h];
            first[h] = i;
            codegen_alloc(block, 16);
            stub->addr = &block_write_data[block_pos];
            codegen_reg_lazy_stores(block, stub->list);
            if (dest)
                host_x86_JMP(block, dest);
            else {
                codegen_alloc(block, EXIT_ARM_SIZE);
                codegen_exit_arm(block, stub->add, stub->route);
            }
        }
        for (j = 0; j < stub->nr_patches; j++)
            *stub->patch[j] = (uintptr_t) stub->addr - ((uintptr_t) stub->patch[j] + 4);
    }
    nr_lazy_stubs = 0;
}

/*A conditional branch to route from branch (host_x86_JNZ_long and the like),
  charging what add adds on the way. Without an entry the branch with the
  opposite condition, inverse, jumps over the arm. Returns where the exit
  starts, for another branch to the same exit, or NULL for a lazy site's
  exit, which takes the other branch with codegen_lazy_exit_also.*/
static void *
codegen_exit_Jcc_add(codeblock_t *block, int add, void *route, uint32_t *(*branch)(codeblock_t *block), uint32_t *(*inverse)(codeblock_t *block))
{
    void     *dest = codegen_exit_dest(route, add);
    uint32_t *jump_p;

    if (codegen_lazy_site && codegen_lazy_site->nr) {
        codegen_lazy_exit(add, branch(block), route);
        return NULL;
    }
    if (dest) {
        jump_p  = branch(block);
        *jump_p = (uintptr_t) dest - ((uintptr_t) jump_p + 4);
        return dest;
    }
    codegen_alloc(block, EXIT_ARM_SIZE);
    jump_p = inverse(block);
    dest   = &block_write_data[block_pos];
    codegen_exit_arm(block, add, route);
    *jump_p = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) jump_p + 4);

    return dest;
}

/*The same, charging what uop->imm_data2 adds*/
static void *
codegen_exit_Jcc(codeblock_t *block, uop_t *uop, void *route, uint32_t *(*branch)(codeblock_t *block), uint32_t *(*inverse)(codeblock_t *block))
{
    return codegen_exit_Jcc_add(block, uop->imm_data2, route, branch, inverse);
}

static int
codegen_CALL_FUNC(codeblock_t *block, uop_t *uop)
{
    codegen_emit_store_persistent_gprs(block);
    host_x86_CALL(block, uop->p);
    codegen_emit_load_persistent_gprs(block);

    return 0;
}

/*An order barrier leaves the cached registers loaded, and EAX, EDX, R8-R10
  are not preserved by the callee. Save only the subset currently holding a
  live IR register, keeping RSP 16-byte aligned (plus Windows' 32-byte home
  area).*/
static const int ordered_call_volatile_regs[5] = { REG_RAX, REG_RDX, REG_R8, REG_R9, REG_R10 };

static int
ordered_call_save_regs(codeblock_t *block, uint16_t live_mask, int saved[5])
{
    int n = 0;

    for (int i = 0; i < 5; i++) {
        int r = ordered_call_volatile_regs[i];
        if (live_mask & (1u << r)) {
            host_x86_PUSH(block, r);
            saved[n++] = r;
        }
    }
#    if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, (n & 1) ? 0x28 : 0x20);
#    else
    if (n & 1)
        host_x86_SUB64_REG_IMM(block, REG_RSP, 0x8);
#    endif
    return n;
}

static void
ordered_call_restore_regs(codeblock_t *block, const int saved[5], int n)
{
#    if _WIN64
    host_x86_ADD64_REG_IMM(block, REG_RSP, (n & 1) ? 0x28 : 0x20);
#    else
    if (n & 1)
        host_x86_ADD64_REG_IMM(block, REG_RSP, 0x8);
#    endif
    for (int i = n - 1; i >= 0; i--)
        host_x86_POP(block, saved[i]);
}

static int
codegen_CALL_FUNC_ORDERED(codeblock_t *block, uop_t *uop)
{
    int saved[5];
    int n = ordered_call_save_regs(block, codegen_reg_live_host_mask(), saved);

    host_x86_CALL(block, uop->p);
    ordered_call_restore_regs(block, saved, n);

    return 0;
}

/*As codegen_CALL_FUNC_ORDERED. dest_reg is about to be written with the
  return value, so it does not need to be saved or restored.*/
static int
codegen_CALL_FUNC_RESULT_ORDERED(codeblock_t *block, uop_t *uop)
{
    int      dest_reg = HOST_REG_GET(uop->dest_reg_a_real);
    int      saved[5];
    uint16_t live = codegen_reg_live_host_mask() & ~(uint16_t) (1u << dest_reg);
    int      n    = ordered_call_save_regs(block, live, saved);

    host_x86_CALL(block, uop->p);
    if (n == 0) {
        if (dest_reg != REG_EAX)
            host_x86_MOV32_REG_REG(block, dest_reg, REG_EAX);
    } else {
        host_x86_MOV32_REG_REG(block, REG_ESI, REG_EAX);
        ordered_call_restore_regs(block, saved, n);
        host_x86_MOV32_REG_REG(block, dest_reg, REG_ESI);
    }

    return 0;
}

static int
codegen_CALL_FUNC_RESULT(codeblock_t *block, uop_t *uop)
{
    int dest_reg = HOST_REG_GET(uop->dest_reg_a_real);

#    ifdef RECOMPILER_DEBUG
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    if (!REG_IS_L(dest_size))
        fatal("CALL_FUNC_RESULT %02x\n", uop->dest_reg_a_real);
#    endif
    codegen_emit_store_persistent_gprs(block);
    host_x86_CALL(block, uop->p);
    codegen_emit_load_persistent_gprs(block);
    host_x86_MOV32_REG_REG(block, dest_reg, REG_EAX);

    return 0;
}

static int
codegen_CALL_INSTRUCTION_FUNC(codeblock_t *block, uop_t *uop)
{
    codegen_emit_store_persistent_gprs(block);
#    if _WIN64
    host_x86_MOV32_REG_IMM(block, REG_ECX, uop->imm_data);
#    else
    host_x86_MOV32_REG_IMM(block, REG_EDI, uop->imm_data);
#    endif
    host_x86_CALL(block, uop->p);
    codegen_emit_load_persistent_gprs(block);
    host_x86_TEST32_REG(block, REG_EAX, REG_EAX);
    codegen_exit_Jcc(block, uop, codegen_exit_rout, host_x86_JNZ_long, host_x86_JZ_long);

    return 0;
}

/*The REP routine keeps RBX, RBP and R12-R15; save only live caller-saved
  cached registers around it as for an ordered call.*/
static int
codegen_CALL_REP_STRING(codeblock_t *block, uop_t *uop)
{
    int saved[5];
    int n = ordered_call_save_regs(block, codegen_reg_live_host_mask(), saved);

    codegen_emit_store_persistent_gprs(block);
#    if _WIN64
    host_x86_MOV32_REG_IMM(block, REG_ECX, uop->imm_data);
#    else
    host_x86_MOV32_REG_IMM(block, REG_EDI, uop->imm_data);
#    endif
    host_x86_CALL(block, uop->p);
    codegen_emit_load_persistent_gprs(block);
    if (n == 0) {
        host_x86_TEST32_REG(block, REG_EAX, REG_EAX);
    } else {
        host_x86_MOV32_REG_REG(block, REG_ESI, REG_EAX);
        ordered_call_restore_regs(block, saved, n);
        host_x86_TEST32_REG(block, REG_ESI, REG_ESI);
    }
    codegen_exit_Jcc(block, uop, codegen_exit_rout, host_x86_JNZ_long, host_x86_JZ_long);

    return 0;
}

/*Leave the block for an SMI the instruction raised, with pc set after it,
  taken from the immediate for SMI_EXIT_IMM. The branch over the exit is
  the only cost while none is pending.*/
static int
codegen_SMI_EXIT_IMM(codeblock_t *block, uop_t *uop)
{
    void     *dest = codegen_exit_dest(codegen_exit_rout, uop->imm_data2);
    uint32_t *branch_offset;

    host_x86_MOVZX_REG_ABS_32_8(block, REG_ECX, &cpu_state._smi_line);
    host_x86_TEST32_REG(block, REG_ECX, REG_ECX);
    branch_offset = host_x86_JZ_long(block);
    if (uop->type & UOP_TYPE_PARAMS_IMM)
        host_x86_MOV32_ABS_IMM(block, &cpu_state.pc, uop->imm_data);
    /*Charging what the block's end would (uop->imm_data2)*/
    if (dest)
        host_x86_JMP(block, dest);
    else
        codegen_exit_arm(block, uop->imm_data2, codegen_exit_rout);
    *branch_offset = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 4;

    return 0;
}

static int
codegen_CMP_IMM_JZ(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_x86_CMP32_REG_IMM(block, src_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_IMM_JZ %02x\n", uop->src_reg_a_real);
#    endif
    codegen_exit_Jcc(block, uop, uop->p, host_x86_JZ_long, host_x86_JNZ_long);

    return 0;
}

static int
codegen_CMP_IMM_JNZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        if (!uop->imm_data)
            host_x86_TEST32_REG(block, src_reg, src_reg);
        else
            host_x86_CMP32_REG_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_W(src_size)) {
        if (!(uop->imm_data & 0xffff))
            host_x86_TEST16_REG(block, src_reg, src_reg);
        else
            host_x86_CMP16_REG_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_B(src_size)) {
        if (!(uop->imm_data & 0xff))
            host_x86_TEST8_REG(block, src_reg, src_reg);
        else
            host_x86_CMP8_REG_IMM(block, src_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_IMM_JNZ_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JNZ_long(block);

    return 0;
}
static int
codegen_CMP_IMM_JZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        if (!uop->imm_data)
            host_x86_TEST32_REG(block, src_reg, src_reg);
        else
            host_x86_CMP32_REG_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_W(src_size)) {
        if (!(uop->imm_data & 0xffff))
            host_x86_TEST16_REG(block, src_reg, src_reg);
        else
            host_x86_CMP16_REG_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_B(src_size)) {
        if (!(uop->imm_data & 0xff))
            host_x86_TEST8_REG(block, src_reg, src_reg);
        else
            host_x86_CMP8_REG_IMM(block, src_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_IMM_JZ_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JZ_long(block);

    return 0;
}
static int
codegen_TEST_IMM_JZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    /*A word register's upper half is not part of its value: the immediate
      tests the low 16 bits only*/
    if (REG_IS_L(src_size))
        host_x86_TEST32_REG_IMM(block, src_reg, uop->imm_data);
    else if (REG_IS_W(src_size))
        host_x86_TEST32_REG_IMM(block, src_reg, uop->imm_data & 0xffff);
    else
        fatal("TEST_IMM_JZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_x86_JZ_long(block);

    return 0;
}

static int
codegen_TEST_IMM_JNZ_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size))
        host_x86_TEST32_REG_IMM(block, src_reg, uop->imm_data);
    else if (REG_IS_W(src_size))
        host_x86_TEST32_REG_IMM(block, src_reg, uop->imm_data & 0xffff);
    else
        fatal("TEST_IMM_JNZ_DEST %02x\n", uop->src_reg_a_real);

    uop->p = host_x86_JNZ_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JB %02x\n", uop->src_reg_a_real);
#    endif
    codegen_exit_Jcc(block, uop, uop->p, host_x86_JB_long, host_x86_JNB_long);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNBE %02x\n", uop->src_reg_a_real);
#    endif
    codegen_exit_Jcc(block, uop, uop->p, host_x86_JNBE_long, host_x86_JBE_long);

    return 0;
}

static int
codegen_CMP_JNWITHIN(codeblock_t *block, uop_t *uop)
{
    int       src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int       lo_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int       hi_reg   = HOST_REG_GET(uop->src_reg_c_real);
    int       src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int       lo_size  = IREG_GET_SIZE(uop->src_reg_b_real);
    int       hi_size  = IREG_GET_SIZE(uop->src_reg_c_real);
    uint32_t *jump_p;
    void     *exit_p;

    if (REG_IS_L(src_size) && REG_IS_L(lo_size) && REG_IS_L(hi_size)) {
        host_x86_CMP32_REG_REG(block, src_reg, lo_reg);
        jump_p = host_x86_JB_long(block);
        if (uop->imm_data) {
            host_x86_LEA_REG_IMM(block, REG_ECX, src_reg, uop->imm_data);
            host_x86_CMP32_REG_REG(block, REG_ECX, hi_reg);
        } else
            host_x86_CMP32_REG_REG(block, src_reg, hi_reg);
        /*Both branches leave through one exit, the second one's arm when it
          has one*/
        exit_p = codegen_exit_Jcc(block, uop, uop->p, host_x86_JNBE_long, host_x86_JBE_long);
        if (exit_p)
            *jump_p = (uintptr_t) exit_p - ((uintptr_t) jump_p + 4);
        else
            codegen_lazy_exit_also(jump_p);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNWITHIN %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);
#    endif

    return 0;
}

/*src_reg + imm carries out of 32 bits exactly when src_reg > ~imm, unsigned,
  which holds for imm 0 as well*/
static int
codegen_CMN_IMM_JC(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_x86_CMP32_REG_IMM(block, src_reg, ~uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMN_IMM_JC %02x\n", uop->src_reg_a_real);
#    endif
    codegen_exit_Jcc(block, uop, uop->p, host_x86_JNBE_long, host_x86_JBE_long);

    return 0;
}

/*The low limit test, then the carry test of CMN_IMM_JC*/
static int
codegen_CMP_JNWITHIN_TOP(codeblock_t *block, uop_t *uop)
{
    int       src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int       lo_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int       src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int       lo_size  = IREG_GET_SIZE(uop->src_reg_b_real);
    uint32_t *jump_p;
    void     *exit_p;

    if (REG_IS_L(src_size) && REG_IS_L(lo_size)) {
        host_x86_CMP32_REG_REG(block, src_reg, lo_reg);
        jump_p = host_x86_JB_long(block);
        host_x86_CMP32_REG_IMM(block, src_reg, ~uop->imm_data);
        /*Both branches leave through one exit, the second one's arm when it
          has one*/
        exit_p  = codegen_exit_Jcc(block, uop, uop->p, host_x86_JNBE_long, host_x86_JBE_long);
        *jump_p = (uintptr_t) exit_p - ((uintptr_t) jump_p + 4);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNWITHIN_TOP %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);
#    endif

    return 0;
}

/*COMISD sets CF, ZF and PF for an unordered pair, so JBE and JNBE take a NaN
  as outside*/
static int
codegen_FCMP_JWITHIN_DEST(codeblock_t *block, uop_t *uop)
{
    int       src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int       lo_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int       hi_reg   = HOST_REG_GET(uop->src_reg_c_real);
    int       src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    int       lo_size  = IREG_GET_SIZE(uop->src_reg_b_real);
    int       hi_size  = IREG_GET_SIZE(uop->src_reg_c_real);
    uint32_t *outside;

    if (REG_IS_D(src_size) && REG_IS_D(lo_size) && REG_IS_D(hi_size)) {
        host_x86_COMISD_XREG_XREG(block, hi_reg, src_reg);
        outside = host_x86_JBE_long(block);
        host_x86_COMISD_XREG_XREG(block, src_reg, lo_reg);
        uop->p   = host_x86_JNBE_long(block);
        *outside = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) outside) - 4;
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("FCMP_JWITHIN_DEST %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);
#    endif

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
    uint32_t *fail_q;
    uint32_t *ok;

    if (!(REG_IS_D(num_size) && REG_IS_D(den_size) && REG_IS_D(q_size)))
        fatal("FDIV_JSLOW_DEST %02x %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    host_x86_MOVQ_REG_XREG(block, REG_RCX, num_reg);
    host_x86_SHR64_IMM(block, REG_RCX, 52);
    host_x86_AND32_REG_IMM(block, REG_ECX, 0x7ff);
    host_x86_SUB32_REG_IMM(block, REG_ECX, lo_num);
    host_x86_CMP32_REG_IMM(block, REG_ECX, 1493 - lo_num);
    fail_num = host_x86_JNBE_long(block);
    host_x86_MOVQ_REG_XREG(block, REG_RCX, den_reg);
    host_x86_SHR64_IMM(block, REG_RCX, 52);
    host_x86_AND32_REG_IMM(block, REG_ECX, 0x7ff);
    host_x86_SUB32_REG_IMM(block, REG_ECX, lo_den);
    host_x86_CMP32_REG_IMM(block, REG_ECX, 1493 - lo_den);
    fail_den = host_x86_JNBE_long(block);
    host_x86_MOVQ_REG_XREG(block, REG_RCX, q_reg);
    host_x86_MOV64_REG_IMM(block, REG_RSI, 0x000fffffffffffffull);
    host_x86_TEST64_REG(block, REG_RSI, REG_RCX);
    fail_q = host_x86_JZ_long(block);
    ok     = host_x86_JMP_long(block);

    *fail_num = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_num + 4);
    *fail_den = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_den + 4);
    *fail_q   = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_q + 4);
    uop->p    = host_x86_JMP_long(block);
    *ok       = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) ok + 4);

    return 0;
}

/*The status bits of a divide finished from the host quotient
  (x87_divide_fast): r = num - q * den is exact inside the window, PE is
  r != 0 and C1 a rounding up in magnitude, r and num of opposite signs. r is
  Dekker's product, the operations of x87_divide_fast's path without FMA in
  its order, worked in XMM_TEMP and four allocated XMM registers the uop does
  not read: their low halves, all an allocated value occupies, wait in R8-R11
  and are put back before the first branch. At 24 bits the quotient rounds
  once more, to single: a single-precision midpoint with r != 0, or a single
  that is not normal, is the software divide's; when the single differs from
  the quotient the flags are that rounding's, C1 for the larger magnitude. PE
  raised while unmasked is the software divide's too, which raises it as the
  interpreter does.*/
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
    int       w[5];
    int       nr_w      = 1;
    uint32_t *fail_mid  = NULL;
    uint32_t *fail_sub  = NULL;
    uint32_t *fail_pe;
    uint32_t *same;
    uint32_t *below;
    uint32_t *ok;

    if (!(REG_IS_L(dest_size) && REG_IS_D(q_size) && REG_IS_D(num_size) && REG_IS_D(den_size)))
        fatal("FDIV_FLAGS_JSLOW_DEST %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    if (codegen_x86_64_has_fma) {
        /* Exact r = num - q * den in one FMA3 instruction. */
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, q_reg);
        host_x86_VFNMADD213SD_XREG_XREG_XREG(block, REG_XMM_TEMP, den_reg, num_reg);
        host_x86_MOVQ_REG_XREG(block, REG_RCX, REG_XMM_TEMP);
    } else {
        static const int spill_gprs[4] = { REG_R11, REG_R8, REG_R9, REG_R10 };
        uint16_t         live_fp       = codegen_reg_live_fp_host_mask() | (1u << q_reg) | (1u << num_reg) | (1u << den_reg);
        int              saved_w[4];
        int              nr_saved = 0;

        w[0] = REG_XMM_TEMP;
        for (int c = REG_XMM1; (c <= REG_XMM15) && (nr_w < 5); c++) {
            if (!(live_fp & (1u << c)))
                w[nr_w++] = c;
        }
        for (int c = REG_XMM1; (c <= REG_XMM15) && (nr_w < 5); c++) {
            if ((c != q_reg) && (c != num_reg) && (c != den_reg) && (live_fp & (1u << c))) {
                w[nr_w++]          = c;
                saved_w[nr_saved++] = c;
            }
        }
        for (int c = 1; c < nr_saved; c++)
            host_x86_PUSH(block, spill_gprs[c]);
        for (int c = 0; c < nr_saved; c++)
            host_x86_MOVQ_REG_XREG(block, spill_gprs[c], saved_w[c]);

        /* split = 2^27 + 1 */
        host_x86_MOV64_REG_IMM(block, REG_RCX, 0x41a0000002000000ull);
        host_x86_MOVQ_XREG_REG(block, w[0], REG_RCX);
        host_x86_MOVQ_XREG_XREG(block, w[1], q_reg);
        host_x86_MULSD_XREG_XREG(block, w[1], w[0]);
        host_x86_MOVQ_XREG_XREG(block, w[2], w[1]);
        host_x86_SUBSD_XREG_XREG(block, w[2], q_reg);
        host_x86_SUBSD_XREG_XREG(block, w[1], w[2]); /* qh */
        host_x86_MOVQ_XREG_XREG(block, w[2], q_reg);
        host_x86_SUBSD_XREG_XREG(block, w[2], w[1]); /* ql */
        host_x86_MOVQ_XREG_XREG(block, w[3], den_reg);
        host_x86_MULSD_XREG_XREG(block, w[3], w[0]);
        host_x86_MOVQ_XREG_XREG(block, w[4], w[3]);
        host_x86_SUBSD_XREG_XREG(block, w[4], den_reg);
        host_x86_SUBSD_XREG_XREG(block, w[3], w[4]); /* bh */
        host_x86_MOVQ_XREG_XREG(block, w[0], den_reg);
        host_x86_SUBSD_XREG_XREG(block, w[0], w[3]); /* bl */
        host_x86_MOVQ_XREG_XREG(block, w[4], q_reg);
        host_x86_MULSD_XREG_XREG(block, w[4], den_reg); /* p */
        host_x86_MOVQ_REG_XREG(block, REG_RSI, w[0]);
        host_x86_MOVQ_XREG_XREG(block, w[0], w[1]);
        host_x86_MULSD_XREG_XREG(block, w[0], w[3]);
        host_x86_SUBSD_XREG_XREG(block, w[0], w[4]); /* qh * bh - p */
        host_x86_MOVQ_REG_XREG(block, REG_RDI, w[4]);
        host_x86_MOVQ_XREG_REG(block, w[4], REG_RSI);
        host_x86_MULSD_XREG_XREG(block, w[1], w[4]);
        host_x86_ADDSD_XREG_XREG(block, w[0], w[1]); /* + qh * bl */
        host_x86_MULSD_XREG_XREG(block, w[3], w[2]);
        host_x86_ADDSD_XREG_XREG(block, w[0], w[3]); /* + ql * bh */
        host_x86_MULSD_XREG_XREG(block, w[2], w[4]);
        host_x86_ADDSD_XREG_XREG(block, w[0], w[2]); /* + ql * bl = e */
        host_x86_MOVQ_XREG_REG(block, w[3], REG_RDI);
        host_x86_MOVQ_XREG_XREG(block, w[1], num_reg);
        host_x86_SUBSD_XREG_XREG(block, w[1], w[3]);
        host_x86_SUBSD_XREG_XREG(block, w[1], w[0]); /* r = (num - p) - e */
        host_x86_MOVQ_REG_XREG(block, REG_RCX, w[1]);
        for (int c = 0; c < nr_saved; c++)
            host_x86_MOVQ_XREG_REG(block, saved_w[c], spill_gprs[c]);
        for (int c = nr_saved - 1; c >= 1; c--)
            host_x86_POP(block, spill_gprs[c]);
    }

    host_x86_MOVQ_REG_XREG(block, REG_RSI, num_reg);
    host_x86_SHR64_IMM(block, REG_RSI, 63);
    host_x86_MOV64_REG_REG(block, REG_RDI, REG_RCX);
    host_x86_SHR64_IMM(block, REG_RDI, 63);
    host_x86_XOR32_REG_REG(block, REG_EDI, REG_ESI);
    host_x86_SHL32_IMM(block, REG_EDI, 9);
    host_x86_OR32_REG_IMM(block, REG_EDI, FPU_SW_Precision);
    host_x86_MOV64_REG_IMM(block, REG_RSI, 0x7fffffffffffffffull);
    host_x86_MOV32_REG_IMM(block, dest_reg, 0);
    host_x86_TEST64_REG(block, REG_RSI, REG_RCX);
    host_x86_CMOVNZ32_REG_REG(block, dest_reg, REG_EDI);
    if (pc24) {
        /* zero below the single's midpoint bit: fraction bits 28..0 = 1 0...0;
           with r == 0 (dest_reg == 0) the midpoint is no concern: ESI stays 1 */
        host_x86_MOVD_REG_XREG(block, REG_R11, q_reg);
        host_x86_AND32_REG_IMM(block, REG_R11, 0x1fffffff);
        host_x86_XOR32_REG_IMM(block, REG_R11, 0x10000000);
        host_x86_MOV32_REG_IMM(block, REG_ESI, 1);
        host_x86_TEST32_REG(block, dest_reg, dest_reg);
        host_x86_CMOVNZ32_REG_REG(block, REG_ESI, REG_R11);
        host_x86_TEST32_REG(block, REG_ESI, REG_ESI);
        fail_mid = host_x86_JZ_long(block);
        host_x86_CVTSD2SS_XREG_XREG(block, REG_XMM_TEMP, q_reg);
        host_x86_MOVD_REG_XREG(block, REG_ECX, REG_XMM_TEMP);
        host_x86_SHR32_IMM(block, REG_ECX, 23);
        host_x86_AND32_REG_IMM(block, REG_ECX, 0xff);
        host_x86_SUB32_REG_IMM(block, REG_ECX, 1);
        host_x86_CMP32_REG_IMM(block, REG_ECX, 253);
        fail_sub = host_x86_JNBE_long(block);
        host_x86_CVTSS2SD_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
        host_x86_MOVQ_REG_XREG(block, REG_RSI, q_reg);
        host_x86_SHR64_IMM(block, REG_RSI, 63);
        host_x86_COMISD_XREG_XREG(block, REG_XMM_TEMP, q_reg);
        same = host_x86_JZ_long(block);
        host_x86_MOV32_REG_IMM(block, dest_reg, FPU_SW_Precision);
        below = host_x86_JB_long(block);
        host_x86_XOR32_REG_IMM(block, REG_ESI, 1);
        *below = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) below + 4);
        /* C1: the single above a positive quotient or below a negative one */
        host_x86_SHL32_IMM(block, REG_ESI, 9);
        host_x86_OR32_REG_REG(block, dest_reg, REG_ESI);
        *same = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) same + 4);
    }
    host_x86_MOVZX_REG_ABS_32_16(block, REG_ECX, &cpu_state.npxc);
    host_x86_XOR32_REG_IMM(block, REG_ECX, FPU_SW_Precision);
    host_x86_AND32_REG_REG(block, REG_ECX, dest_reg);
    host_x86_AND32_REG_IMM(block, REG_ECX, FPU_SW_Precision);
    fail_pe = host_x86_JNZ_long(block);
    ok      = host_x86_JMP_long(block);

    if (fail_mid)
        *fail_mid = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_mid + 4);
    if (fail_sub)
        *fail_sub = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_sub + 4);
    *fail_pe = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_pe + 4);
    uop->p   = host_x86_JMP_long(block);
    *ok      = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) ok + 4);

    return 0;
}

static int
codegen_FDIV_FLAGS_JOK_DEST_COLD(codeblock_t *block, uop_t *uop)
{
    int       dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int       q_reg     = HOST_REG_GET(uop->src_reg_a_real);
    int       num_reg   = HOST_REG_GET(uop->src_reg_b_real);
    int       den_reg   = HOST_REG_GET(uop->src_reg_c_real);
    int       dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int       q_size    = IREG_GET_SIZE(uop->src_reg_a_real);
    int       num_size  = IREG_GET_SIZE(uop->src_reg_b_real);
    int       den_size  = IREG_GET_SIZE(uop->src_reg_c_real);
    int       kind      = (uop->imm_data >> 11) & 3;
    int       lo_num    = ((uop->imm_data & 0x200) && (kind == 1)) ? 897 : 553;
    int       lo_den    = ((uop->imm_data & 0x400) && (kind == 1)) ? 897 : 553;
    int       pc24      = (uop->imm_data & 0x2000) != 0;
    int       pc64      = (uop->imm_data & 0x40000) != 0;
    int       npxc_host = codegen_reg_find_loaded_host_reg(IREG_NPXCx);
    uint32_t *fail_pc   = NULL;
    uint32_t *fail_num;
    uint32_t *fail_den;
    uint32_t *fail_q;
    uint32_t *fail_mid  = NULL;
    uint32_t *fail_sub  = NULL;
    uint32_t *fail_n    = NULL;
    uint32_t *fail_d    = NULL;
    uint32_t *fail_pe;
    uint32_t *r_zero    = NULL;

    if (!(REG_IS_L(dest_size) && REG_IS_D(q_size) && REG_IS_D(num_size) && REG_IS_D(den_size)))
        fatal("FDIV_FLAGS_JOK_DEST_COLD %02x %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real, uop->src_reg_c_real);

    if (!pc24) {
        if (npxc_host >= 0)
            host_x86_MOVZX_REG_32_16(block, REG_ECX, npxc_host);
        else
            host_x86_MOVZX_REG_ABS_32_16(block, REG_ECX, &cpu_state.npxc);
        host_x86_AND32_REG_IMM(block, REG_ECX, 0x300);
        host_x86_CMP32_REG_IMM(block, REG_ECX, pc64 ? 0x300 : 0x200);
        fail_pc = host_x86_JNZ_long(block);
    }

    /* Exponent-window and power-of-two checks (x87_divide_fast). */
    host_x86_MOVQ_REG_XREG(block, REG_RCX, num_reg);
    host_x86_SHR64_IMM(block, REG_RCX, 52);
    host_x86_AND32_REG_IMM(block, REG_ECX, 0x7ff);
    host_x86_SUB32_REG_IMM(block, REG_ECX, lo_num);
    host_x86_CMP32_REG_IMM(block, REG_ECX, 1493 - lo_num);
    fail_num = host_x86_JNBE_long(block);

    host_x86_MOVQ_REG_XREG(block, REG_RCX, den_reg);
    host_x86_SHR64_IMM(block, REG_RCX, 52);
    host_x86_AND32_REG_IMM(block, REG_ECX, 0x7ff);
    host_x86_SUB32_REG_IMM(block, REG_ECX, lo_den);
    host_x86_CMP32_REG_IMM(block, REG_ECX, 1493 - lo_den);
    fail_den = host_x86_JNBE_long(block);

    host_x86_MOVQ_REG_XREG(block, REG_RCX, q_reg);
    host_x86_MOV64_REG_IMM(block, REG_RSI, 0x000fffffffffffffull);
    host_x86_TEST64_REG(block, REG_RSI, REG_RCX);
    fail_q = host_x86_JZ_long(block);

    /* Exact remainder r = num - q * den -> REG_RCX (and REG_XMM_TEMP on FMA). */
    if (codegen_x86_64_has_fma) {
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, q_reg);
        host_x86_VFNMADD213SD_XREG_XREG_XREG(block, REG_XMM_TEMP, den_reg, num_reg);
        host_x86_MOVQ_REG_XREG(block, REG_RCX, REG_XMM_TEMP);
    } else {
        static const int spill_gprs[4] = { REG_R11, REG_R8, REG_R9, REG_R10 };
        uint16_t         live_fp       = codegen_reg_live_fp_host_mask() | (1u << q_reg) | (1u << num_reg) | (1u << den_reg);
        int              w[5];
        int              nr_w     = 1;
        int              saved_w[4];
        int              nr_saved = 0;

        w[0] = REG_XMM_TEMP;
        for (int c = REG_XMM1; (c <= REG_XMM15) && (nr_w < 5); c++) {
            if (!(live_fp & (1u << c)))
                w[nr_w++] = c;
        }
        for (int c = REG_XMM1; (c <= REG_XMM15) && (nr_w < 5); c++) {
            if ((c != q_reg) && (c != num_reg) && (c != den_reg) && (live_fp & (1u << c))) {
                w[nr_w++]           = c;
                saved_w[nr_saved++] = c;
            }
        }
        for (int c = 1; c < nr_saved; c++)
            host_x86_PUSH(block, spill_gprs[c]);
        for (int c = 0; c < nr_saved; c++)
            host_x86_MOVQ_REG_XREG(block, spill_gprs[c], saved_w[c]);

        host_x86_MOV64_REG_IMM(block, REG_RCX, 0x41a0000002000000ull);
        host_x86_MOVQ_XREG_REG(block, w[0], REG_RCX);
        host_x86_MOVQ_XREG_XREG(block, w[1], q_reg);
        host_x86_MULSD_XREG_XREG(block, w[1], w[0]);
        host_x86_MOVQ_XREG_XREG(block, w[2], w[1]);
        host_x86_SUBSD_XREG_XREG(block, w[2], q_reg);
        host_x86_SUBSD_XREG_XREG(block, w[1], w[2]);
        host_x86_MOVQ_XREG_XREG(block, w[2], q_reg);
        host_x86_SUBSD_XREG_XREG(block, w[2], w[1]);
        host_x86_MOVQ_XREG_XREG(block, w[3], den_reg);
        host_x86_MULSD_XREG_XREG(block, w[3], w[0]);
        host_x86_MOVQ_XREG_XREG(block, w[4], w[3]);
        host_x86_SUBSD_XREG_XREG(block, w[4], den_reg);
        host_x86_SUBSD_XREG_XREG(block, w[3], w[4]);
        host_x86_MOVQ_XREG_XREG(block, w[0], den_reg);
        host_x86_SUBSD_XREG_XREG(block, w[0], w[3]);
        host_x86_MOVQ_XREG_XREG(block, w[4], q_reg);
        host_x86_MULSD_XREG_XREG(block, w[4], den_reg);
        host_x86_MOVQ_REG_XREG(block, REG_RSI, w[0]);
        host_x86_MOVQ_XREG_XREG(block, w[0], w[1]);
        host_x86_MULSD_XREG_XREG(block, w[0], w[3]);
        host_x86_SUBSD_XREG_XREG(block, w[0], w[4]);
        host_x86_MOVQ_REG_XREG(block, REG_RDI, w[4]);
        host_x86_MOVQ_XREG_REG(block, w[4], REG_RSI);
        host_x86_MULSD_XREG_XREG(block, w[1], w[4]);
        host_x86_ADDSD_XREG_XREG(block, w[0], w[1]);
        host_x86_MULSD_XREG_XREG(block, w[3], w[2]);
        host_x86_ADDSD_XREG_XREG(block, w[0], w[3]);
        host_x86_MULSD_XREG_XREG(block, w[2], w[4]);
        host_x86_ADDSD_XREG_XREG(block, w[0], w[2]);
        host_x86_MOVQ_XREG_REG(block, w[3], REG_RDI);
        host_x86_MOVQ_XREG_XREG(block, w[1], num_reg);
        host_x86_SUBSD_XREG_XREG(block, w[1], w[3]);
        host_x86_SUBSD_XREG_XREG(block, w[1], w[0]);
        host_x86_MOVQ_REG_XREG(block, REG_RCX, w[1]);
        for (int c = 0; c < nr_saved; c++)
            host_x86_MOVQ_XREG_REG(block, saved_w[c], spill_gprs[c]);
        for (int c = nr_saved - 1; c >= 1; c--)
            host_x86_POP(block, spill_gprs[c]);
    }

    if (pc64) {
        /* 64-bit extended precision (PC == 0x300, default x87 CW 0x037F):
           exact residual/grid check matching x87_divide_fast(). */
        host_x86_MOV32_REG_IMM(block, dest_reg, 0);
        host_x86_MOV64_REG_IMM(block, REG_RSI, 0x7fffffffffffffffull);
        host_x86_TEST64_REG(block, REG_RSI, REG_RCX);
        r_zero = host_x86_JZ_long(block);

        if (!codegen_x86_64_has_fma)
            host_x86_MOVQ_XREG_REG(block, REG_XMM_TEMP, REG_RCX);

        uint16_t live_fp  = codegen_reg_live_fp_host_mask() | (1u << q_reg) | (1u << num_reg) | (1u << den_reg);
        int      w1       = -1;
        int      w1_saved = -1;
        for (int c = REG_XMM1; c <= REG_XMM15; c++) {
            if (!(live_fp & (1u << c))) {
                w1 = c;
                break;
            }
        }
        if (w1 < 0) {
            for (int c = REG_XMM1; c <= REG_XMM15; c++) {
                if ((c != q_reg) && (c != num_reg) && (c != den_reg)) {
                    w1       = c;
                    w1_saved = c;
                    break;
                }
            }
            host_x86_MOVQ_REG_XREG(block, REG_R11, w1_saved);
        }

        /* inv_ulp = 1.0 / ulp = 2^(63 - (q_exp - 1023)) = (2109<<52) - (q & exp_mask) */
        host_x86_MOVQ_REG_XREG(block, REG_RCX, q_reg);
        host_x86_MOV64_REG_IMM(block, REG_RSI, 0x7ff0000000000000ull);
        host_x86_AND64_REG_REG(block, REG_RCX, REG_RSI);
        host_x86_MOV64_REG_IMM(block, REG_RSI, 0x83d0000000000000ull);
        host_x86_SUB64_REG_REG(block, REG_RSI, REG_RCX);
        host_x86_MOVQ_XREG_REG(block, w1, REG_RSI);

        /* t = (r / den) / ulp; n = nearbyint(t); diff = t - n */
        host_x86_DIVSD_XREG_XREG(block, REG_XMM_TEMP, den_reg);
        host_x86_MULSD_XREG_XREG(block, REG_XMM_TEMP, w1);
        host_x86_ROUNDSD_XREG_XREG_IMM(block, w1, REG_XMM_TEMP, 0x08);
        host_x86_MOVQ_REG_XREG(block, REG_RCX, w1);
        host_x86_SUBSD_XREG_XREG(block, REG_XMM_TEMP, w1);
        if (w1_saved >= 0)
            host_x86_MOVQ_XREG_REG(block, w1_saved, REG_R11);

        /* Bail if fabs(n) >= 1024.0 (0x40900000_00000000) or NaN/Inf. */
        host_x86_SHR64_IMM(block, REG_RCX, 32);
        host_x86_AND32_REG_IMM(block, REG_ECX, 0x7fffffff);
        host_x86_CMP32_REG_IMM(block, REG_ECX, 0x40900000);
        fail_n = host_x86_JNB_long(block);

        /* Bail if d < 2^-20 (0x3eb0000000000000) or d > 0.5 - 2^-20 (0x3fdffffc00000000). */
        host_x86_MOVQ_REG_XREG(block, REG_RCX, REG_XMM_TEMP);
        host_x86_MOV64_REG_REG(block, REG_RDI, REG_RCX);
        host_x86_MOV64_REG_IMM(block, REG_RSI, 0x7fffffffffffffffull);
        host_x86_AND64_REG_REG(block, REG_RCX, REG_RSI);
        host_x86_MOV64_REG_IMM(block, REG_RSI, 0x3eb0000000000000ull);
        host_x86_SUB64_REG_REG(block, REG_RCX, REG_RSI);
        host_x86_MOV64_REG_IMM(block, REG_RSI, 0x012ffffc00000000ull);
        host_x86_CMP64_REG_REG(block, REG_RCX, REG_RSI);
        fail_d = host_x86_JNBE_long(block);

        /* up = (signbit(t - n) != signbit(q.d)); dest_reg = PE | (up ? C1 : 0) */
        host_x86_MOVQ_REG_XREG(block, REG_RSI, q_reg);
        host_x86_XOR64_REG_REG(block, REG_RDI, REG_RSI);
        host_x86_SHR64_IMM(block, REG_RDI, 63);
        host_x86_SHL32_IMM(block, REG_EDI, 9);
        host_x86_OR32_REG_IMM(block, REG_EDI, FPU_SW_Precision);
        host_x86_MOV32_REG_REG(block, dest_reg, REG_EDI);
    } else {
        uint32_t *same;
        uint32_t *below;

        host_x86_MOVQ_REG_XREG(block, REG_RSI, num_reg);
        host_x86_SHR64_IMM(block, REG_RSI, 63);
        host_x86_MOV64_REG_REG(block, REG_RDI, REG_RCX);
        host_x86_SHR64_IMM(block, REG_RDI, 63);
        host_x86_XOR32_REG_REG(block, REG_EDI, REG_ESI);
        host_x86_SHL32_IMM(block, REG_EDI, 9);
        host_x86_OR32_REG_IMM(block, REG_EDI, FPU_SW_Precision);
        host_x86_MOV64_REG_IMM(block, REG_RSI, 0x7fffffffffffffffull);
        host_x86_MOV32_REG_IMM(block, dest_reg, 0);
        host_x86_TEST64_REG(block, REG_RSI, REG_RCX);
        host_x86_CMOVNZ32_REG_REG(block, dest_reg, REG_EDI);
        if (pc24) {
            host_x86_MOVD_REG_XREG(block, REG_R11, q_reg);
            host_x86_AND32_REG_IMM(block, REG_R11, 0x1fffffff);
            host_x86_XOR32_REG_IMM(block, REG_R11, 0x10000000);
            host_x86_MOV32_REG_IMM(block, REG_ESI, 1);
            host_x86_TEST32_REG(block, dest_reg, dest_reg);
            host_x86_CMOVNZ32_REG_REG(block, REG_ESI, REG_R11);
            host_x86_TEST32_REG(block, REG_ESI, REG_ESI);
            fail_mid = host_x86_JZ_long(block);
            host_x86_CVTSD2SS_XREG_XREG(block, REG_XMM_TEMP, q_reg);
            host_x86_MOVD_REG_XREG(block, REG_ECX, REG_XMM_TEMP);
            host_x86_SHR32_IMM(block, REG_ECX, 23);
            host_x86_AND32_REG_IMM(block, REG_ECX, 0xff);
            host_x86_SUB32_REG_IMM(block, REG_ECX, 1);
            host_x86_CMP32_REG_IMM(block, REG_ECX, 253);
            fail_sub = host_x86_JNBE_long(block);
            host_x86_CVTSS2SD_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
            host_x86_MOVQ_REG_XREG(block, REG_RSI, q_reg);
            host_x86_SHR64_IMM(block, REG_RSI, 63);
            host_x86_COMISD_XREG_XREG(block, REG_XMM_TEMP, q_reg);
            same = host_x86_JZ_long(block);
            host_x86_MOV32_REG_IMM(block, dest_reg, FPU_SW_Precision);
            below = host_x86_JB_long(block);
            host_x86_XOR32_REG_IMM(block, REG_ESI, 1);
            *below = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) below + 4);
            host_x86_SHL32_IMM(block, REG_ESI, 9);
            host_x86_OR32_REG_REG(block, dest_reg, REG_ESI);
            *same = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) same + 4);
        }
    }

    if (npxc_host >= 0)
        host_x86_MOVZX_REG_32_16(block, REG_ECX, npxc_host);
    else
        host_x86_MOVZX_REG_ABS_32_16(block, REG_ECX, &cpu_state.npxc);
    host_x86_XOR32_REG_IMM(block, REG_ECX, FPU_SW_Precision);
    host_x86_AND32_REG_REG(block, REG_ECX, dest_reg);
    host_x86_AND32_REG_IMM(block, REG_ECX, FPU_SW_Precision);
    fail_pe = host_x86_JNZ_long(block);

    if (r_zero)
        *r_zero = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) r_zero + 4);
    /* Fast path OK: jump over cold fdiv_cold_call region to hot continuation. */
    uop->p = host_x86_JMP_long(block);

    /* Any bailout lands here and falls straight into fdiv_cold_call. */
    if (fail_pc)
        *fail_pc = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_pc + 4);
    *fail_num = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_num + 4);
    *fail_den = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_den + 4);
    *fail_q   = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_q + 4);
    if (fail_mid)
        *fail_mid = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_mid + 4);
    if (fail_sub)
        *fail_sub = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_sub + 4);
    if (fail_n)
        *fail_n = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_n + 4);
    if (fail_d)
        *fail_d = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_d + 4);
    *fail_pe = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) fail_pe + 4);

    return 0;
}

static int
codegen_REBUILD_C_JOK_DEST_COLD(codeblock_t *block, uop_t *uop)
{
    int            dest_reg    = HOST_REG_GET(uop->dest_reg_a_real);
    int            src_a       = HOST_REG_GET(uop->src_reg_a_real);
    const uint32_t expected_op = uop->imm_data;
    uint32_t       imm_op      = 0;
    uint32_t      *mismatch    = NULL;
    int            const_match = 0;

    if (dest_reg != src_a)
        host_x86_MOV16_REG_REG(block, dest_reg, src_a);

    if (codegen_reg_find_lazy_imm(IREG_flags_op, &imm_op)) {
        if (imm_op != expected_op) {
            /* Guaranteed mismatch: jump past the dead uop->p slot straight into
               the cold jit_flags_rebuild_c() call. */
            mismatch  = host_x86_JMP_long(block);
            uop->p    = host_x86_JMP_long(block);
            *mismatch = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) mismatch + 4);
            return 0;
        }
        const_match = 1;
    }

    if (!const_match) {
        int op_host = codegen_reg_find_loaded_host_reg(IREG_flags_op);
        if (op_host >= 0) {
            host_x86_CMP32_REG_IMM(block, op_host, expected_op);
        } else {
            host_x86_MOV32_REG_ABS(block, REG_ECX, &cpu_state.flags_op);
            host_x86_CMP32_REG_IMM(block, REG_ECX, expected_op);
        }
        mismatch = host_x86_JNZ_long(block);
    }

    switch (expected_op) {
        case FLAGS_ZN8:
        case FLAGS_ZN16:
        case FLAGS_ZN32:
            host_x86_AND16_REG_IMM(block, dest_reg, ~C_FLAG);
            break;

        case FLAGS_ADD8:
        case FLAGS_ADD16: {
            int src_b = HOST_REG_GET(uop->src_reg_b_real);
            int src_c = HOST_REG_GET(uop->src_reg_c_real);
            host_x86_MOV32_REG_REG(block, REG_ECX, src_b);
            host_x86_ADD32_REG_REG(block, REG_ECX, src_c);
            host_x86_SHR32_IMM(block, REG_ECX, (expected_op == FLAGS_ADD8) ? 8 : 16);
            host_x86_AND32_REG_IMM(block, REG_ECX, 1);
            host_x86_AND16_REG_IMM(block, dest_reg, ~C_FLAG);
            host_x86_OR16_REG_REG(block, dest_reg, REG_ECX);
            break;
        }

        case FLAGS_ADD32:
        case FLAGS_SUB8:
        case FLAGS_SUB16:
        case FLAGS_SUB32: {
            int src_b = HOST_REG_GET(uop->src_reg_b_real);
            int src_c = HOST_REG_GET(uop->src_reg_c_real);
            host_x86_CMP32_REG_REG(block, src_b, src_c);
            host_x86_SETcc_REG(block, UOP_CC_B, REG_ECX);
            host_x86_MOVZX_REG_32_8(block, REG_ECX, REG_ECX);
            host_x86_AND16_REG_IMM(block, dest_reg, ~C_FLAG);
            host_x86_OR16_REG_REG(block, dest_reg, REG_ECX);
            break;
        }

        default:
            fatal("REBUILD_C_JOK_DEST_COLD unexpected op %u\n", expected_op);
    }

    if (codegen_ir_cold_plain)
        host_x86_MOV16_ABS_REG(block, &cpu_state.flags, dest_reg);

    /* Fast path OK: jump over cold jit_flags_rebuild_c() call. */
    uop->p = host_x86_JMP_long(block);

    if (mismatch)
        *mismatch = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) mismatch + 4);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNB_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JNB_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNBE_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JNBE_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNL_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JNL_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNLE_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JNLE_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNO_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JNO_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JNZ_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JNZ_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JB_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JB_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JBE_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JBE_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JL_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JL_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JLE_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JLE_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JO_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JO_long(block);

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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_JZ_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JZ_long(block);

    return 0;
}

/* True when writing a full 32-bit zero-extended value to the host GPR
   holding ir_reg cannot clobber any guest-observable upper bits. */
static inline int
ireg_can_clobber_upper(ir_reg_t ir_reg)
{
    int r = IREG_GET_REG(ir_reg.reg);

    return (r >= IREG_temp0 && r <= IREG_temp3) ||
           (r >= IREG_CS_seg && r <= IREG_SS_seg) ||
           (r >= IREG_tag0 && r <= IREG_tag7) ||
           r == IREG_NPXCx || r == IREG_NPXSx ||
           r == IREG_flagsx || r == IREG_eflagsx ||
           r == IREG_ssegsx || r == IREG_eaa16 ||
           r == IREG_fpu_op || r == IREG_fpu_CS;
}

static _Alignas(16) const uint64_t fpu_abs_mask[2] = { 0x7fffffffffffffffull, 0x7fffffffffffffffull };
static _Alignas(16) const uint64_t fpu_chs_mask[2] = { 0x8000000000000000ull, 0x8000000000000000ull };

static void
emit_fcom_cc(codeblock_t *block, int dest_reg, int zext, int src_reg_a, int src_reg_b)
{
    int out_reg = zext ? dest_reg : REG_R11;

    host_x86_MOV32_REG_IMM(block, REG_ECX, FPU_SW_C0);
    host_x86_MOV32_REG_IMM(block, REG_ESI, FPU_SW_C3);
    host_x86_MOV32_REG_IMM(block, REG_EDI, FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    host_x86_XOR32_REG_REG(block, out_reg, out_reg);
    host_x86_COMISD_XREG_XREG(block, src_reg_a, src_reg_b);
    host_x86_CMOVB32_REG_REG(block, out_reg, REG_ECX);
    host_x86_CMOVE32_REG_REG(block, out_reg, REG_ESI);
    host_x86_CMOVP32_REG_REG(block, out_reg, REG_EDI);
    if (!zext)
        host_x86_MOV16_REG_REG(block, dest_reg, out_reg);
}

static int
codegen_FABS(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a)) {
        if (dest_reg != src_reg_a)
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
        host_x86_ANDPD_XREG_ABS(block, dest_reg, fpu_abs_mask);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FABS %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if (dest_reg != src_reg_a)
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
        host_x86_XORPD_XREG_ABS(block, dest_reg, fpu_chs_mask);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FCHS %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_FP_CONTROL_SET(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_W(src_size)) {
        /*new_fp_control = the host MXCSR with the x87 RC in its RC field*/
        host_x86_MOVZX_REG_32_16(block, REG_ECX, src_reg);
        host_x86_AND32_REG_IMM(block, REG_ECX, 0x0c00);
        host_x86_SHL32_IMM(block, REG_ECX, 3);
        host_x86_MOV32_REG_ABS(block, REG_ESI, &cpu_state.old_fp_control);
        host_x86_AND32_REG_IMM(block, REG_ESI, ~0x6000);
        host_x86_OR32_REG_REG(block, REG_ECX, REG_ESI);
        host_x86_MOV32_ABS_REG(block, &cpu_state.new_fp_control, REG_ECX);
        host_x86_MOV32_ABS_IMM(block, &fpu_ferr, 0);
        host_x86_MOV32_ABS_IMM(block, &fpu_ignne, 0);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FP_CONTROL_SET %02x\n", uop->src_reg_a_real);
#    endif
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
        host_x86_SQRTSD_XREG_XREG(block, dest_reg, src_reg_a);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FSQRT %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        host_x86_CVTSD2SS_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_CVTSS2SD_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FROUND_S %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        host_x86_PXOR_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
        emit_fcom_cc(block, dest_reg, ireg_can_clobber_upper(uop->dest_reg_a), src_reg_a, REG_XMM_TEMP);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FTST %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        if (dest_reg == src_reg_a) {
            host_x86_ADDSD_XREG_XREG(block, dest_reg, src_reg_b);
        } else if (dest_reg == src_reg_b) {
            host_x86_ADDSD_XREG_XREG(block, dest_reg, src_reg_a);
        } else if (codegen_x86_64_has_avx) {
            host_x86_VADDSD_XREG_XREG_XREG(block, dest_reg, src_reg_a, src_reg_b);
        } else {
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
            host_x86_ADDSD_XREG_XREG(block, dest_reg, src_reg_b);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
/*The sum rounded to nearest, s, is at most one unit from the directed one, so
  both give the same single unless s is a single's midpoint or next to one.
  Those are added by the RC, as is an s of zero (its sign is the RC's) or
  below the single's normal range (its midpoints are elsewhere): LDMXCSR,
  slow and left out for a midpoint that is exact, one sum in ten in Quake.
  The larger operand taken from s leaves no rounding, so s is exact when
  s - a is b and s - b is a.*/
static int
codegen_FADD_RC_S(codeblock_t *block, uop_t *uop)
{
    int       dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int       src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int       src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int       dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int       src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int       src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);
    uint32_t *near_mid;
    uint32_t *tiny;
    uint32_t *inexact;
    uint32_t *exact;
    uint32_t *done;

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_ADDSD_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        /*fraction bits 28..0 = 0x0fffffff to 0x10000002*/
        host_x86_MOVQ_REG_XREG(block, REG_RCX, REG_XMM_TEMP);
        host_x86_LEA_REG_IMM(block, REG_ESI, REG_ECX, 1);
        host_x86_AND32_REG_IMM(block, REG_ESI, 0x1ffffffc);
        host_x86_CMP32_REG_IMM(block, REG_ESI, 0x10000000);
        near_mid = host_x86_JZ_long(block);
        host_x86_SHR64_IMM(block, REG_RCX, 52);
        host_x86_AND32_REG_IMM(block, REG_ECX, 0x7ff);
        host_x86_CMP32_REG_IMM(block, REG_ECX, 1023 - 126);
        done = host_x86_JNB_long(block);
        tiny = host_x86_JMP_long(block);

        *near_mid = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) near_mid + 4);
        host_x86_SUBSD_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_COMISD_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        inexact = host_x86_JNZ_long(block);
        host_x86_MOVQ_XREG_REG(block, REG_XMM_TEMP, REG_RCX);
        host_x86_SUBSD_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        host_x86_COMISD_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_MOVQ_XREG_REG(block, REG_XMM_TEMP, REG_RCX);
        exact = host_x86_JZ_long(block);

        *tiny    = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) tiny + 4);
        *inexact = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) inexact + 4);
        host_x86_LDMXCSR(block, &cpu_state.new_fp_control);
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_ADDSD_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        host_x86_LDMXCSR(block, &cpu_state.old_fp_control);

        *exact = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) exact + 4);
        *done  = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) done + 4);
        host_x86_CVTSD2SS_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
        host_x86_CVTSS2SD_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FADD_RC_S %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        emit_fcom_cc(block, dest_reg, ireg_can_clobber_upper(uop->dest_reg_a), src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FCOM %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b) && dest_reg == src_reg_a) {
        host_x86_DIVSD_XREG_XREG(block, dest_reg, src_reg_b);
    } else if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b) && codegen_x86_64_has_avx) {
        host_x86_VDIVSD_XREG_XREG_XREG(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_DIVSD_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FDIV %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        if (dest_reg == src_reg_a) {
            host_x86_MULSD_XREG_XREG(block, dest_reg, src_reg_b);
        } else if (dest_reg == src_reg_b) {
            host_x86_MULSD_XREG_XREG(block, dest_reg, src_reg_a);
        } else if (codegen_x86_64_has_avx) {
            host_x86_VMULSD_XREG_XREG_XREG(block, dest_reg, src_reg_a, src_reg_b);
        } else {
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
            host_x86_MULSD_XREG_XREG(block, dest_reg, src_reg_b);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FMUL %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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

    if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b) && dest_reg == src_reg_a) {
        host_x86_SUBSD_XREG_XREG(block, dest_reg, src_reg_b);
    } else if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b) && codegen_x86_64_has_avx) {
        host_x86_VSUBSD_XREG_XREG_XREG(block, dest_reg, src_reg_a, src_reg_b);
    } else if (REG_IS_D(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_SUBSD_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FSUB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

static int
codegen_FP_ENTER(codeblock_t *block, uop_t *uop)
{
    uint32_t *branch_offset;

    host_x86_MOV32_REG_ABS(block, REG_ECX, &cr0);
    host_x86_TEST32_REG_IMM(block, REG_ECX, 0xc);
    branch_offset = host_x86_JZ_long(block);
    host_x86_MOV32_ABS_IMM(block, &cpu_state.oldpc, uop->imm_data);
    /*The cycles accumulated so far, charged on this exit only (the uop is an
      order barrier, so cycles is in memory)*/
    if (uop->imm_data2) {
        host_x86_MOV32_REG_ABS(block, REG_ECX, &cpu_state._cycles);
        host_x86_ADD32_REG_IMM(block, REG_ECX, uop->imm_data2);
        host_x86_MOV32_ABS_REG(block, &cpu_state._cycles, REG_ECX);
    }
    codegen_emit_store_persistent_gprs(block);
#    if _WIN64
    host_x86_MOV32_REG_IMM(block, REG_ECX, 7);
#    else
    host_x86_MOV32_REG_IMM(block, REG_EDI, 7);
#    endif
    host_x86_CALL(block, x86_int);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    host_x86_JMP(block, codegen_exit_rout_no_sync);
#    else
    host_x86_JMP(block, codegen_exit_rout_already_stored);
#    endif
    *branch_offset = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 4;

    return 0;
}
static int
codegen_MMX_ENTER(codeblock_t *block, uop_t *uop)
{
    uint32_t *branch_offset;

    host_x86_MOV32_REG_ABS(block, REG_ECX, &cr0);
    host_x86_TEST32_REG_IMM(block, REG_ECX, 0xc);
    branch_offset = host_x86_JZ_long(block);
    host_x86_MOV32_ABS_IMM(block, &cpu_state.oldpc, uop->imm_data);
    /*As codegen_FP_ENTER (the uop is a full barrier)*/
    if (uop->imm_data2) {
        host_x86_MOV32_REG_ABS(block, REG_ECX, &cpu_state._cycles);
        host_x86_ADD32_REG_IMM(block, REG_ECX, uop->imm_data2);
        host_x86_MOV32_ABS_REG(block, &cpu_state._cycles, REG_ECX);
    }
    codegen_emit_store_persistent_gprs(block);
    host_x86_CALL(block, codegen_mmx_unavailable);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    host_x86_JMP(block, codegen_exit_rout_no_sync);
#    else
    host_x86_JMP(block, codegen_exit_rout_already_stored);
#    endif
    *branch_offset = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 4;
    host_x86_MOV32_ABS_IMM(block, &cpu_state.tag[0], 0x01010101);
    host_x86_MOV32_ABS_IMM(block, &cpu_state.tag[4], 0x01010101);
    host_x86_MOV32_ABS_IMM(block, &cpu_state.TOP, 0);
    host_x86_MOV8_ABS_IMM(block, &cpu_state.ismmx, 1);

    return 0;
}

static int
codegen_JMP_DEST(codeblock_t *block, uop_t *uop)
{
    uop->p = host_x86_JMP_long(block);

    return 0;
}

static int
codegen_JMP(codeblock_t *block, uop_t *uop)
{
    void *dest;

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*An unconditional jump out of the block is an ordinary hand-off (UOP_JMP
      writes registers back), so it can link like the block's end. Fault
      paths reach codegen_exit_rout by conditional branches or direct jumps
      instead.*/
    if (codegen_block_link && (uop->p == codegen_exit_rout)) {
        if (uop->imm_data2) {
            if (codegen_cycles_host_reg >= 0) {
                host_x86_ADD32_REG_IMM(block, codegen_cycles_host_reg, uop->imm_data2);
                host_x86_MOV32_ABS_REG(block, &cpu_state._cycles, codegen_cycles_host_reg);
            } else {
                codegen_exit_add(block, uop->imm_data2);
            }
        }
#        ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        if (codegen_block_direct_ok && codegen_exit_pc_is_const)
            codegen_link_direct_exit(block, codegen_exit_pc_const);
        else
#        endif
            codegen_link_exit(block);
        return 0;
    }
#    endif
    dest = codegen_exit_dest(uop->p, uop->imm_data2);
    if (!dest) {
        codegen_exit_add(block, uop->imm_data2);
        dest = uop->p;
    }
    host_x86_JMP(block, dest);

    return 0;
}

static int
codegen_LOAD_FUNC_ARG0(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_W(src_size)) {
#    if _WIN64
        host_x86_MOVZX_REG_32_16(block, REG_ECX, src_reg);
#    else
        host_x86_MOVZX_REG_32_16(block, REG_EDI, src_reg);
#    endif
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_LOAD_FUNC_ARG0 %02x\n", uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_LOAD_FUNC_ARG1(UNUSED(codeblock_t *block), UNUSED(uop_t *uop))
{
#    ifdef RECOMPILER_DEBUG
    fatal("codegen_LOAD_FUNC_ARG1 %02x\n", uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_LOAD_FUNC_ARG2(UNUSED(codeblock_t *block), UNUSED(uop_t *uop))
{
#    ifdef RECOMPILER_DEBUG
    fatal("codegen_LOAD_FUNC_ARG2 %02x\n", uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_LOAD_FUNC_ARG3(UNUSED(codeblock_t *block), UNUSED(uop_t *uop))
{
#    ifdef RECOMPILER_DEBUG
    fatal("codegen_LOAD_FUNC_ARG3 %02x\n", uop->src_reg_a_real);
#    endif
    return 0;
}

static int
codegen_LOAD_FUNC_ARG0_IMM(codeblock_t *block, uop_t *uop)
{
#    if _WIN64
    host_x86_MOV32_REG_IMM(block, REG_ECX, uop->imm_data);
#    else
    host_x86_MOV32_REG_IMM(block, REG_EDI, uop->imm_data);
#    endif
    return 0;
}
static int
codegen_LOAD_FUNC_ARG1_IMM(codeblock_t *block, uop_t *uop)
{
#    if _WIN64
    host_x86_MOV32_REG_IMM(block, REG_EDX, uop->imm_data);
#    else
    host_x86_MOV32_REG_IMM(block, REG_ESI, uop->imm_data);
#    endif
    return 0;
}
static int
codegen_LOAD_FUNC_ARG2_IMM(codeblock_t *block, uop_t *uop)
{
#    if _WIN64
    host_x86_MOV32_REG_IMM(block, REG_R8, uop->imm_data);
#    else
    host_x86_MOV32_REG_IMM(block, REG_EDX, uop->imm_data);
#    endif
    return 0;
}
static int
codegen_LOAD_FUNC_ARG3_IMM(UNUSED(codeblock_t *block), UNUSED(uop_t *uop))
{
#    ifdef RECOMPILER_DEBUG
    fatal("codegen_LOAD_FUNC_ARG3_IMM\n");
#    endif
    return 0;
}

static int
codegen_LOAD_SEG(codeblock_t *block, uop_t *uop)
{
    int src_reg = HOST_REG_GET(uop->src_reg_a_real);

#    ifdef RECOMPILER_DEBUG
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);
    if (!REG_IS_W(src_size))
        fatal("LOAD_SEG %02x %p\n", uop->src_reg_a_real, uop->p);
#    endif
    /*seg_load_cache is filled only on the processors far_load_order marks
      as following the Intel Architecture manuals, and only in protected
      mode outside V86, which the routine checks again*/
    if ((far_load_order == FAR_LOAD_ORDER_IA) && ((block->status & (CPU_STATUS_PMODE | CPU_STATUS_V86)) == CPU_STATUS_PMODE) &&
        ((uop->p == &cpu_state.seg_ds) || (uop->p == &cpu_state.seg_es) || (uop->p == &cpu_state.seg_fs) || (uop->p == &cpu_state.seg_gs) ||
         (uop->p == &cpu_state.seg_ss))) {
        int nr = (uop->p == &cpu_state.seg_ds) ? 0 : (uop->p == &cpu_state.seg_es) ? 1 : (uop->p == &cpu_state.seg_fs) ? 2 : (uop->p == &cpu_state.seg_gs) ? 3 : 4;

        codegen_emit_store_persistent_gprs(block);
#    if _WIN64
        host_x86_MOVZX_REG_32_16(block, REG_ECX, src_reg);
#    else
        host_x86_MOVZX_REG_32_16(block, REG_EDI, src_reg);
#    endif
        host_x86_CALL(block, codegen_load_seg_rout[nr]);
        codegen_emit_load_persistent_gprs(block);
        host_x86_TEST32_REG(block, REG_EAX, REG_EAX);
        codegen_exit_Jcc(block, uop, codegen_exit_rout, host_x86_JNZ_long, host_x86_JZ_long);
        return 0;
    }
    codegen_emit_store_persistent_gprs(block);
#    if _WIN64
    host_x86_MOVZX_REG_32_16(block, REG_ECX, src_reg);
    host_x86_MOV64_REG_IMM(block, REG_EDX, (uint64_t) uop->p);
#    else
    host_x86_MOVZX_REG_32_16(block, REG_EDI, src_reg);
    host_x86_MOV64_REG_IMM(block, REG_ESI, (uint64_t) uop->p);
#    endif
    if ((uop->p == &cpu_state.seg_ds) || (uop->p == &cpu_state.seg_es) || (uop->p == &cpu_state.seg_fs) || (uop->p == &cpu_state.seg_gs))
        host_x86_CALL(block, (void *) loadseg_pm_fast);
    else
        host_x86_CALL(block, (void *) loadseg);
    codegen_emit_load_persistent_gprs(block);
    host_x86_TEST32_REG(block, REG_EAX, REG_EAX);
    codegen_exit_Jcc(block, uop, codegen_exit_rout, host_x86_JNZ_long, host_x86_JZ_long);

    return 0;
}

/*Guest memory accesses. The common case - the page is in the running
  processor's lookup table and the access doesn't cross a size boundary - is
  done inline, the same way the load/store routines start. Anything else
  calls the routine, which looks the page up again and takes its slow path.
  In: ESI = address (and for stores ECX or XMM_TEMP = data). Clobbers RCX,
  RSI, RDI and R11.*/
enum {
    MEM_B,
    MEM_W,
    MEM_L,
    MEM_Q,
    MEM_SINGLE,
    MEM_DOUBLE
};

static inline int
mem_access_size(int kind)
{
    static const int sizes[] = { 1, 2, 4, 8, 4, 8 };

    return sizes[kind];
}

static inline void
jump_here(uint32_t *jump_p)
{
    *jump_p = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) jump_p + 4);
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
        uint32_t *not_neg_zero_p;
        uint32_t *not_pos_zero_p;
        int       zext = ireg_can_clobber_upper(uop->dest_reg_a);

        emit_fcom_cc(block, dest_reg, zext, src_reg_a, src_reg_b);
        host_x86_MOVQ_REG_XREG(block, REG_RSI, src_reg_a);
        host_x86_MOV64_REG_IMM(block, REG_RDI, 0x8000000000000000ULL);
        host_x86_CMP64_REG_REG(block, REG_RSI, REG_RDI);
        not_neg_zero_p = host_x86_JNZ_long(block);
        host_x86_MOVQ_REG_XREG(block, REG_RSI, src_reg_b);
        host_x86_TEST64_REG(block, REG_RSI, REG_RSI);
        not_pos_zero_p = host_x86_JNZ_long(block);
        if (zext)
            host_x86_MOV32_REG_IMM(block, dest_reg, FPU_SW_C0);
        else
            host_x86_MOV16_REG_IMM(block, dest_reg, FPU_SW_C0);
        jump_here(not_neg_zero_p);
        jump_here(not_pos_zero_p);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FCOM_SIGNED_ZERO %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

static int
codegen_FCOM_CHKCOP(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_W(dest_size) && REG_IS_D(src_size_a) && REG_IS_D(src_size_b)) {
        uint32_t *not_image_a_p;
        uint32_t *not_image_b_p;

        if (uop->imm_data)
            codegen_FCOM_SIGNED_ZERO(block, uop);
        else
            codegen_FCOM(block, uop);
        /* C3 when a is the first image and b the first plus 2. */
        host_x86_MOVQ_REG_XREG(block, REG_RSI, src_reg_a);
        host_x86_MOV64_REG_IMM(block, REG_RDI, 0x3fec1a6ff866a936ULL);
        host_x86_CMP64_REG_REG(block, REG_RSI, REG_RDI);
        not_image_a_p = host_x86_JNZ_long(block);
        host_x86_MOVQ_REG_XREG(block, REG_RSI, src_reg_b);
        host_x86_ADD64_REG_IMM(block, REG_RDI, 2);
        host_x86_CMP64_REG_REG(block, REG_RSI, REG_RDI);
        not_image_b_p = host_x86_JNZ_long(block);
        host_x86_MOV16_REG_IMM(block, dest_reg, FPU_SW_C3);
        jump_here(not_image_a_p);
        jump_here(not_image_b_p);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("codegen_FCOM_CHKCOP %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

/*The slow path of an inline load or store (misaligned, or no lookup entry):
  the routine call and the abort exit. It is emitted behind the block, after
  its last exit, so the fast paths take fewer code lines; it comes back with
  a jump. Its abort exit is the access's lazy site exit as it would be
  inline: the host registers hold the same values there. A block with more
  accesses than slots keeps the rest inline.*/
#    define MEM_SLOW_MAX 256

typedef struct mem_slow_t {
    uint32_t            *span_p;
    uint32_t            *misaligned_p;
    uint32_t            *miss_p;
    void                *ret;
    void                *rout;
    void                *late; /*codegen_mem_late_rout, or NULL*/
    codegen_lazy_list_t *lazy;
    uint16_t             live_fp;
    uint32_t             addr_off;
    uint8_t              invalidate_rsi;
    uint8_t              reload_rsi_tbl; /*0: none, 1: readlookup2, 2: readlookup2_hi, 3: writelookup2, 4: writelookup2_hi*/
    uint8_t              full_rout;
    int                  kind;
    int                  reg;
    int                  addr_reg; /*>= 0 when fast path indexed off addr_reg directly*/
    int                  store;
    int                  zext;
    int                  add;
} mem_slow_t;

static mem_slow_t mem_slow[MEM_SLOW_MAX];
static int        nr_mem_slow;

static void
codegen_mem_slow(codeblock_t *block, const mem_slow_t *slow)
{
    void *target_rout;

    if (slow->span_p)
        jump_here(slow->span_p);
    if (slow->misaligned_p)
        jump_here(slow->misaligned_p);
    jump_here(slow->miss_p);
    if (slow->addr_reg >= 0) {
        /*Preserve REG_ECX (loads) / REG_EDI (stores) convention for slow/late routines.*/
        const int dst = slow->store ? REG_EDI : REG_ECX;
        if (slow->addr_off)
            host_x86_LEA_REG_IMM(block, dst, slow->addr_reg, slow->addr_off);
        else
            host_x86_MOV32_REG_REG(block, dst, slow->addr_reg);
    }
    if (slow->store) {
        switch (slow->kind) {
            case MEM_B:
                if (slow->reg != REG_ECX)
                    host_x86_MOV8_REG_REG(block, REG_ECX, slow->reg);
                break;
            case MEM_W:
                if (slow->reg != REG_ECX)
                    host_x86_MOV16_REG_REG(block, REG_ECX, slow->reg);
                break;
            case MEM_L:
                if (slow->reg != REG_ECX)
                    host_x86_MOV32_REG_REG(block, REG_ECX, slow->reg);
                break;
            case MEM_Q:
            case MEM_DOUBLE:
                if (slow->reg != REG_XMM_TEMP)
                    host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, slow->reg);
                break;
            default:
                break;
        }
    }
    /*An access with a limit test left to make calls the routine behind it.
      Otherwise, inline misses go straight to the entry behind the lookup2
      test, except when full_rout is set (e.g. CSE consumer/span/RMW load miss
      where the access's own lookup2 entry may still hit).*/
    if (slow->late)
        target_rout = slow->late;
    else if (slow->full_rout) {
        host_x86_MOV32_REG_REG(block, REG_ESI, slow->store ? REG_EDI : REG_ECX);
        target_rout = slow->rout;
    } else if (slow->store && (slow->rout == codegen_mem_store_byte) && codegen_mem_store_byte_tracked)
        target_rout = codegen_mem_store_byte_tracked;
    else if (slow->store && (slow->rout == codegen_mem_store_word) && codegen_mem_store_word_tracked)
        target_rout = codegen_mem_store_word_tracked;
    else if (slow->store && (slow->rout == codegen_mem_store_long) && codegen_mem_store_long_tracked)
        target_rout = codegen_mem_store_long_tracked;
    else if (slow->store && (slow->rout == codegen_mem_store_quad) && codegen_mem_store_quad_tracked)
        target_rout = codegen_mem_store_quad_tracked;
    else if (slow->store && (slow->rout == codegen_mem_store_double) && codegen_mem_store_double_tracked)
        target_rout = codegen_mem_store_double_tracked;
    else if (!slow->store && (slow->rout == codegen_mem_load_byte))
        target_rout = codegen_mem_load_byte_c_path;
    else if (!slow->store && (slow->rout == codegen_mem_load_word))
        target_rout = slow->misaligned_p ? codegen_mem_load_word_slow : codegen_mem_load_word_c_path;
    else if (!slow->store && (slow->rout == codegen_mem_load_long))
        target_rout = slow->misaligned_p ? codegen_mem_load_long_slow : codegen_mem_load_long_c_path;
    else if (!slow->store && (slow->rout == codegen_mem_load_quad))
        target_rout = slow->misaligned_p ? codegen_mem_load_quad_slow : codegen_mem_load_quad_c_path;
    else if (!slow->store && (slow->rout == codegen_mem_load_single))
        target_rout = slow->misaligned_p ? codegen_mem_load_single_slow : codegen_mem_load_single_c_path;
    else if (!slow->store && (slow->rout == codegen_mem_load_double))
        target_rout = slow->misaligned_p ? codegen_mem_load_double_slow : codegen_mem_load_double_c_path;
    else {
        host_x86_MOV32_REG_REG(block, REG_ESI, slow->store ? REG_EDI : REG_ECX);
        target_rout = slow->rout;
    }
    if (slow->live_fp) {
        host_x86_MOV64_REG_ADDR(block, REG_R11, target_rout);
        host_x86_CALL(block, codegen_mem_call_save_xmm);
    } else {
        host_x86_CALL(block, target_rout);
    }
    host_x86_TEST32_REG(block, REG_ESI, REG_ESI);
    codegen_exit_Jcc_add(block, slow->add, codegen_exit_rout, host_x86_JNZ_long, host_x86_JZ_long);
    if (!slow->store) {
        switch (slow->kind) {
            case MEM_B:
                if (slow->zext)
                    host_x86_MOV32_REG_REG(block, slow->reg, REG_ECX);
                else
                    host_x86_MOV8_REG_REG(block, slow->reg, REG_ECX);
                break;
            case MEM_W:
                if (slow->zext)
                    host_x86_MOV32_REG_REG(block, slow->reg, REG_ECX);
                else
                    host_x86_MOV16_REG_REG(block, slow->reg, REG_ECX);
                break;
            case MEM_L:
                host_x86_MOV32_REG_REG(block, slow->reg, REG_ECX);
                break;
            default:
                host_x86_MOVQ_XREG_XREG(block, slow->reg, REG_XMM_TEMP);
                break;
        }
    }
    if (slow->reload_rsi_tbl && (slow->addr_reg >= 0)) {
        void *const tbl = (slow->reload_rsi_tbl == 1) ? (void *) readlookup2
                        : (slow->reload_rsi_tbl == 2) ? (void *) readlookup2_hi
                        : (slow->reload_rsi_tbl == 3) ? (void *) writelookup2
                                                      : (void *) writelookup2_hi;
        host_x86_MOV32_REG_REG(block, REG_ESI, slow->addr_reg);
        host_x86_SHR32_IMM(block, REG_ESI, 12);
        host_x86_MOV64_REG_TABLE_INDEX(block, REG_RSI, REG_R11, tbl, REG_RSI);
    } else if (slow->invalidate_rsi) {
        host_x86_MOV64_REG_IMM(block, REG_RSI, (uint64_t) -1);
    }
}

/*The fast path ends here: the slow path goes behind the block, or inline
  with a jump over it*/
static void
codegen_mem_slow_add(codeblock_t *block, uop_t *uop, uint32_t *span_p, uint32_t *misaligned_p, uint32_t *miss_p,
                     int kind, int reg, int addr_reg, uint32_t addr_off, int store, int zext, int invalidate_rsi,
                     int reload_rsi_tbl, int full_rout, void *rout)
{
    mem_slow_t  inline_slow;
    mem_slow_t *slow = (nr_mem_slow < MEM_SLOW_MAX) ? &mem_slow[nr_mem_slow++] : &inline_slow;
    uint32_t   *done_p;

    slow->span_p         = span_p;
    slow->misaligned_p   = misaligned_p;
    slow->miss_p         = miss_p;
    slow->rout           = rout;
    slow->late           = codegen_mem_late_rout(rout, uop);
    slow->lazy           = codegen_lazy_site;
    slow->live_fp        = codegen_reg_live_call_volatile_fp_mask();
    slow->addr_off       = addr_off;
    slow->invalidate_rsi = (uint8_t) invalidate_rsi;
    slow->reload_rsi_tbl = (uint8_t) reload_rsi_tbl;
    slow->full_rout      = (uint8_t) full_rout;
    slow->kind           = kind;
    slow->reg            = reg;
    slow->addr_reg       = addr_reg;
    slow->store          = store;
    slow->zext           = zext;
    slow->add            = uop->imm_data2;
    if (slow != &inline_slow) {
        slow->ret = &block_write_data[block_pos];
        return;
    }
    done_p = host_x86_JMP_long(block);
    codegen_mem_slow(block, slow);
    jump_here(done_p);
}

void
codegen_mem_slow_reset(void)
{
    nr_mem_slow = 0;
}

/*After the block's last exit, and before the lazy stubs, which the abort
  exits add to*/
void
codegen_mem_slow_emit(codeblock_t *block)
{
    for (int c = 0; c < nr_mem_slow; c++) {
        codegen_lazy_site = mem_slow[c].lazy;
        codegen_mem_slow(block, &mem_slow[c]);
        host_x86_JMP(block, mem_slow[c].ret);
    }
    codegen_lazy_site = NULL;
    nr_mem_slow       = 0;
}

/*direct_addr >= 0: address is already in a native 32-bit zero-extended host
  GPR (flat segment); avoid redundant MOV ECX, ESI and copy to ECX only inside
  the cold slow stub. Also handles MEM_CSE_PRODUCER / MEM_CSE_CONSUMER.*/
static void
codegen_mem_load_ex(codeblock_t *block, uop_t *uop, int kind, int dest_reg, int direct_addr, void *rout)
{
    uint32_t      *span_p       = NULL;
    uint32_t      *misaligned_p = NULL;
    uint32_t      *miss_p;
    const int      sz      = mem_access_size(kind);
    const int      zext    = (kind == MEM_B || kind == MEM_W) && ireg_can_clobber_upper(uop->dest_reg_a);
    const uint8_t  cse     = uop->mem_cse_flags;
    const int      is_prod = !!(cse & MEM_CSE_PRODUCER);
    const int      is_cons = !!(cse & MEM_CSE_CONSUMER);
    const int32_t  disp    = (is_prod || is_cons) ? (int32_t) uop->imm_data : 0;
    const int      idx     = (direct_addr >= 0) ? direct_addr : REG_RCX;
    /*Never elide alignment check when LATE_LIMIT_TOP is set (relies on it to catch 4 GB wrap).*/
    const int need_align = (sz != 1) && !(cse & MEM_CSE_SKIP_ALIGN) &&
                           (((uop->known_align & (sz - 1)) != (sz - 1)) || (uop->late_limits & LATE_LIMIT_TOP));
    /*When a pure-read producer has disp == 0, do the span guard AFTER the
      load (and after slow-path return) so the slow path skips full_rout AND
      reloads RSI from readlookup2 for subsequent loads in the run.*/
    const int post_span  = is_prod && !(cse & MEM_CSE_WRITE_LOOKUP) && (cse & MEM_CSE_SPAN_CHECK) && (disp == 0) && (direct_addr >= 0);
    const int pre_span   = is_prod && (cse & MEM_CSE_SPAN_CHECK) && !post_span;
    const int reload_tbl = (is_prod && !(cse & MEM_CSE_WRITE_LOOKUP) && (disp == 0) && (direct_addr >= 0))
        ? ((uop->late_limits & LATE_LIMIT_LOW) ? 2 : 1)
        : 0;
    const int full_rout  = is_cons || (is_prod && ((cse & MEM_CSE_WRITE_LOOKUP) || pre_span));
    int       mem_idx    = idx;

    if (!is_cons) {
        if (direct_addr >= 0)
            host_x86_MOV32_REG_REG(block, REG_ESI, direct_addr);
        else
            host_x86_MOV32_REG_REG(block, REG_ECX, REG_ESI);
        if (pre_span) {
            host_x86_MOV32_REG_REG(block, REG_R11, REG_ESI);
            host_x86_AND32_REG_IMM(block, REG_R11, 0xfff);
            host_x86_CMP32_REG_IMM(block, REG_R11, 4096u - uop->mem_cse_span);
            span_p = host_x86_JNBE_long(block);
        }
        host_x86_SHR32_IMM(block, REG_ESI, 12);
        void *const tbl = (cse & MEM_CSE_WRITE_LOOKUP)
            ? ((uop->late_limits & LATE_LIMIT_LOW) ? writelookup2_hi : writelookup2)
            : ((uop->late_limits & LATE_LIMIT_LOW) ? readlookup2_hi : readlookup2);
        host_x86_MOV64_REG_TABLE_INDEX(block, REG_RSI, REG_RDI, tbl, REG_RSI);
    }
    if (need_align) {
        host_x86_TEST8_REG_IMM(block, idx, sz - 1);
        misaligned_p = host_x86_JNZ_long(block);
    }
    host_x86_CMP64_REG_IMM(block, REG_RSI, (uint32_t) -1);
    miss_p = host_x86_JZ_long(block);
    /*High-byte dest (AH-BH: 4..7) cannot share a REX prefix with R8-R15 index.*/
    if ((kind == MEM_B) && !zext && (dest_reg >= 4) && (dest_reg < 8) && (mem_idx >= 8)) {
        host_x86_MOV32_REG_REG(block, REG_ECX, mem_idx);
        mem_idx = REG_RCX;
    }
    switch (kind) {
        case MEM_B:
            if (zext)
                host_x86_MOVZX_BASE_INDEX_DISP_32_8(block, dest_reg, REG_RSI, mem_idx, disp);
            else
                host_x86_MOV8_REG_BASE_INDEX_DISP(block, dest_reg, REG_RSI, mem_idx, disp);
            break;
        case MEM_W:
            if (zext)
                host_x86_MOVZX_BASE_INDEX_DISP_32_16(block, dest_reg, REG_RSI, mem_idx, disp);
            else
                host_x86_MOV16_REG_BASE_INDEX_DISP(block, dest_reg, REG_RSI, mem_idx, disp);
            break;
        case MEM_L:
            host_x86_MOV32_REG_BASE_INDEX_DISP(block, dest_reg, REG_RSI, mem_idx, disp);
            break;
        case MEM_SINGLE:
            host_x86_CVTSS2SD_XREG_BASE_INDEX_DISP(block, dest_reg, REG_RSI, mem_idx, disp);
            break;
        default:
            host_x86_MOVQ_XREG_BASE_INDEX_DISP(block, dest_reg, REG_RSI, mem_idx, disp);
            break;
    }
    codegen_mem_slow_add(block, uop, span_p, misaligned_p, miss_p, kind, dest_reg, direct_addr, (uint32_t) disp, 0, zext,
                         !!(cse & MEM_CSE_KEEP_RSI), reload_tbl, full_rout, rout);
    if (post_span) {
        uint32_t *in_page_p;
        host_x86_MOV32_REG_REG(block, REG_R11, direct_addr);
        host_x86_AND32_REG_IMM(block, REG_R11, 0xfff);
        host_x86_CMP32_REG_IMM(block, REG_R11, 4096u - uop->mem_cse_span);
        in_page_p = host_x86_JBE_long(block);
        host_x86_MOV64_REG_IMM(block, REG_RSI, (uint64_t) -1);
        jump_here(in_page_p);
    }
}

static void
codegen_mem_load(codeblock_t *block, uop_t *uop, int kind, int dest_reg, void *rout)
{
    codegen_mem_load_ex(block, uop, kind, dest_reg, -1, rout);
}

static void
codegen_mem_store_ex(codeblock_t *block, uop_t *uop, int kind, int src_reg, int direct_addr, void *rout)
{
    uint32_t     *span_p       = NULL;
    uint32_t     *misaligned_p = NULL;
    uint32_t     *miss_p;
    const int     sz      = mem_access_size(kind);
    const uint8_t cse     = uop->mem_cse_flags;
    const int     is_prod = !!(cse & MEM_CSE_PRODUCER);
    const int     is_cons = !!(cse & MEM_CSE_CONSUMER);
    const int32_t disp    = (is_prod || is_cons) ? (int32_t) uop->imm_data : 0;
    const int     idx     = (direct_addr >= 0) ? direct_addr : REG_RDI;
    const int     need_align = (sz != 1) && !(cse & MEM_CSE_SKIP_ALIGN) &&
                               (((uop->known_align & (sz - 1)) != (sz - 1)) || (uop->late_limits & LATE_LIMIT_TOP));
    /*A consumer store of a pure same-offset same-size RMW (MEM_CSE_WRITE_LOOKUP)
      already knows writelookup2 missed (or addr is misaligned, which tracked
      handles), so it can call *_tracked directly without re-probing writelookup2.*/
    const int     full_rout  = (is_cons && !(cse & MEM_CSE_WRITE_LOOKUP)) || !!(cse & MEM_CSE_SPAN_CHECK);
    const int     reload_tbl = (is_prod && !(cse & MEM_CSE_SPAN_CHECK) && (direct_addr >= 0))
        ? ((uop->late_limits & LATE_LIMIT_LOW) ? 4 : 3)
        : 0;
    int           mem_idx    = idx;

    if (!is_cons) {
        if (direct_addr >= 0)
            host_x86_MOV32_REG_REG(block, REG_ESI, direct_addr);
        else
            host_x86_MOV32_REG_REG(block, REG_EDI, REG_ESI);
        if (cse & MEM_CSE_SPAN_CHECK) {
            host_x86_MOV32_REG_REG(block, REG_R11, REG_ESI);
            host_x86_AND32_REG_IMM(block, REG_R11, 0xfff);
            host_x86_CMP32_REG_IMM(block, REG_R11, 4096u - uop->mem_cse_span);
            span_p = host_x86_JNBE_long(block);
        }
        host_x86_SHR32_IMM(block, REG_ESI, 12);
        host_x86_MOV64_REG_TABLE_INDEX(block, REG_RSI, REG_R11, (uop->late_limits & LATE_LIMIT_LOW) ? writelookup2_hi : writelookup2, REG_RSI);
    }
    if (need_align) {
        host_x86_TEST8_REG_IMM(block, idx, sz - 1);
        misaligned_p = host_x86_JNZ_long(block);
    }
    host_x86_CMP64_REG_IMM(block, REG_RSI, (uint32_t) -1);
    miss_p = host_x86_JZ_long(block);
    /*High-byte src (AH-BH: 4..7) cannot share a REX prefix with R8-R15 index.*/
    if ((kind == MEM_B) && (src_reg >= 4) && (src_reg < 8) && (mem_idx >= 8)) {
        host_x86_MOV32_REG_REG(block, REG_EDI, mem_idx);
        mem_idx = REG_RDI;
    }
    switch (kind) {
        case MEM_B:
            host_x86_MOV8_BASE_INDEX_DISP_REG(block, REG_RSI, mem_idx, disp, src_reg);
            break;
        case MEM_W:
            host_x86_MOV16_BASE_INDEX_DISP_REG(block, REG_RSI, mem_idx, disp, src_reg);
            break;
        case MEM_L:
            host_x86_MOV32_BASE_INDEX_DISP_REG(block, REG_RSI, mem_idx, disp, src_reg);
            break;
        case MEM_SINGLE:
            host_x86_MOVD_BASE_INDEX_DISP_XREG(block, REG_RSI, mem_idx, disp, src_reg);
            break;
        default:
            host_x86_MOVQ_BASE_INDEX_DISP_XREG(block, REG_RSI, mem_idx, disp, src_reg);
            break;
    }
    codegen_mem_slow_add(block, uop, span_p, misaligned_p, miss_p, kind, src_reg, direct_addr, (uint32_t) disp, 1, 0,
                         !!(cse & MEM_CSE_KEEP_RSI), reload_tbl, full_rout, rout);
}

static void
codegen_mem_store(codeblock_t *block, uop_t *uop, int kind, int src_reg, void *rout)
{
    codegen_mem_store_ex(block, uop, kind, src_reg, -1, rout);
}

static inline void
codegen_mem_addr_reg(codeblock_t *block, const uop_t *uop, int addr_reg)
{
    if (ir_reg_is_invalid(uop->src_reg_a)) {
        if (uop->imm_data)
            host_x86_LEA_REG_IMM(block, REG_ESI, addr_reg, uop->imm_data);
        else
            host_x86_MOV32_REG_REG(block, REG_ESI, addr_reg);
    } else {
        int seg_reg = HOST_REG_GET(uop->src_reg_a_real);
        host_x86_LEA_REG_REG(block, REG_ESI, seg_reg, addr_reg);
        if (uop->imm_data)
            host_x86_ADD32_REG_IMM(block, REG_ESI, uop->imm_data);
    }
}

static int
codegen_MEM_LOAD_ABS(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (ir_reg_is_invalid(uop->src_reg_a))
        host_x86_MOV32_REG_IMM(block, REG_ESI, uop->imm_data);
    else
        host_x86_LEA_REG_IMM(block, REG_ESI, HOST_REG_GET(uop->src_reg_a_real), uop->imm_data);
    if (REG_IS_B(dest_size)) {
        codegen_mem_load(block, uop, MEM_B, dest_reg, codegen_mem_load_byte);
    } else if (REG_IS_W(dest_size)) {
        codegen_mem_load(block, uop, MEM_W, dest_reg, codegen_mem_load_word);
    } else if (REG_IS_L(dest_size)) {
        codegen_mem_load(block, uop, MEM_L, dest_reg, codegen_mem_load_long);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MEM_LOAD_ABS - %02x\n", uop->dest_reg_a_real);
#    endif

    return 0;
}
static int
codegen_MEM_LOAD_REG(codeblock_t *block, uop_t *uop)
{
    int dest_reg    = HOST_REG_GET(uop->dest_reg_a_real);
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size   = IREG_GET_SIZE(uop->dest_reg_a_real);
    int has_cse     = !!(uop->mem_cse_flags & (MEM_CSE_PRODUCER | MEM_CSE_CONSUMER));
    int direct_addr = (has_cse || (ir_reg_is_invalid(uop->src_reg_a) && !uop->imm_data && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real)))) ? addr_reg : -1;

    /*High-byte dest (AH-BH: 4..7) cannot share a REX prefix with R8-R15 index
      (CSE handles bouncing inside codegen_mem_load_ex without touching RSI).*/
    if (!has_cse && (direct_addr >= 8) && REG_IS_B(dest_size) && (dest_reg >= 4) && (dest_reg < 8))
        direct_addr = -1;
    if (direct_addr < 0) {
        codegen_mem_addr_reg(block, uop, addr_reg);
        if (uop->imm_data && uop->is_a16) {
            host_x86_AND32_REG_IMM(block, REG_ESI, 0x0000ffff);
        }
    }
    if (REG_IS_B(dest_size)) {
        codegen_mem_load_ex(block, uop, MEM_B, dest_reg, direct_addr, codegen_mem_load_byte);
    } else if (REG_IS_W(dest_size)) {
        codegen_mem_load_ex(block, uop, MEM_W, dest_reg, direct_addr, codegen_mem_load_word);
    } else if (REG_IS_L(dest_size)) {
        codegen_mem_load_ex(block, uop, MEM_L, dest_reg, direct_addr, codegen_mem_load_long);
    } else if (REG_IS_Q(dest_size)) {
        codegen_mem_load_ex(block, uop, MEM_Q, dest_reg, direct_addr, codegen_mem_load_quad);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MEM_LOAD_REG - %02x\n", uop->dest_reg_a_real);
#    endif

    return 0;
}
static int
codegen_MEM_LOAD_REG_EA(codeblock_t *block, uop_t *uop)
{
    int dest_reg    = HOST_REG_GET(uop->dest_reg_a_real);
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size   = IREG_GET_SIZE(uop->dest_reg_a_real);
    int direct_addr = (ir_reg_is_invalid(uop->src_reg_a) && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real))) ? addr_reg : -1;

    if (direct_addr < 0)
        host_x86_LEA_REG_REG(block, REG_ESI, HOST_REG_GET(uop->src_reg_a_real), addr_reg);
    if (REG_IS_W(dest_size))
        codegen_mem_load_ex(block, uop, MEM_W, dest_reg, direct_addr, codegen_mem_load_word_ea);
    else if (REG_IS_L(dest_size))
        codegen_mem_load_ex(block, uop, MEM_L, dest_reg, direct_addr, codegen_mem_load_long_ea);
    else
        fatal("MEM_LOAD_REG_EA - %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MEM_LOAD_SINGLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg    = HOST_REG_GET(uop->dest_reg_a_real);
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int has_cse     = !!(uop->mem_cse_flags & (MEM_CSE_PRODUCER | MEM_CSE_CONSUMER));
    int direct_addr = (has_cse || (ir_reg_is_invalid(uop->src_reg_a) && !uop->imm_data && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real)))) ? addr_reg : -1;

#    ifdef RECOMPILER_DEBUG
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    if (!REG_IS_D(dest_size))
        fatal("MEM_LOAD_SINGLE - %02x\n", uop->dest_reg_a_real);
#    endif
    if (direct_addr < 0)
        codegen_mem_addr_reg(block, uop, addr_reg);
    codegen_mem_load_ex(block, uop, MEM_SINGLE, dest_reg, direct_addr, codegen_mem_load_single);

    return 0;
}
static int
codegen_MEM_LOAD_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg    = HOST_REG_GET(uop->dest_reg_a_real);
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int has_cse     = !!(uop->mem_cse_flags & (MEM_CSE_PRODUCER | MEM_CSE_CONSUMER));
    int direct_addr = (has_cse || (ir_reg_is_invalid(uop->src_reg_a) && !uop->imm_data && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real)))) ? addr_reg : -1;

#    ifdef RECOMPILER_DEBUG
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    if (!REG_IS_D(dest_size))
        fatal("MEM_LOAD_DOUBLE - %02x\n", uop->dest_reg_a_real);
#    endif
    if (direct_addr < 0)
        codegen_mem_addr_reg(block, uop, addr_reg);
    codegen_mem_load_ex(block, uop, MEM_DOUBLE, dest_reg, direct_addr, codegen_mem_load_double);

    return 0;
}

static int
codegen_MEM_STORE_ABS(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_b_real);

    if (ir_reg_is_invalid(uop->src_reg_a))
        host_x86_MOV32_REG_IMM(block, REG_ESI, uop->imm_data);
    else
        host_x86_LEA_REG_IMM(block, REG_ESI, HOST_REG_GET(uop->src_reg_a_real), uop->imm_data);
    if (REG_IS_B(src_size)) {
        codegen_mem_store(block, uop, MEM_B, src_reg, codegen_mem_store_byte);
    } else if (REG_IS_W(src_size)) {
        codegen_mem_store(block, uop, MEM_W, src_reg, codegen_mem_store_word);
    } else if (REG_IS_L(src_size)) {
        codegen_mem_store(block, uop, MEM_L, src_reg, codegen_mem_store_long);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MEM_STORE_ABS - %02x\n", uop->src_reg_b_real);
#    endif

    return 0;
}

static int
codegen_MEM_STORE_IMM_8(codeblock_t *block, uop_t *uop)
{
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int direct_addr = (ir_reg_is_invalid(uop->src_reg_a) && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real))) ? addr_reg : -1;

    if (direct_addr < 0)
        host_x86_LEA_REG_REG(block, REG_ESI, HOST_REG_GET(uop->src_reg_a_real), addr_reg);
    host_x86_MOV8_REG_IMM(block, REG_ECX, uop->imm_data);
    codegen_mem_store_ex(block, uop, MEM_B, REG_ECX, direct_addr, codegen_mem_store_byte);

    return 0;
}
static int
codegen_MEM_STORE_IMM_16(codeblock_t *block, uop_t *uop)
{
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int direct_addr = (ir_reg_is_invalid(uop->src_reg_a) && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real))) ? addr_reg : -1;

    if (direct_addr < 0)
        host_x86_LEA_REG_REG(block, REG_ESI, HOST_REG_GET(uop->src_reg_a_real), addr_reg);
    host_x86_MOV32_REG_IMM(block, REG_ECX, uop->imm_data & 0xffff); /*only CX is stored*/
    codegen_mem_store_ex(block, uop, MEM_W, REG_ECX, direct_addr, codegen_mem_store_word);

    return 0;
}
static int
codegen_MEM_STORE_IMM_32(codeblock_t *block, uop_t *uop)
{
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int direct_addr = (ir_reg_is_invalid(uop->src_reg_a) && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real))) ? addr_reg : -1;

    if (direct_addr < 0)
        host_x86_LEA_REG_REG(block, REG_ESI, HOST_REG_GET(uop->src_reg_a_real), addr_reg);
    host_x86_MOV32_REG_IMM(block, REG_ECX, uop->imm_data);
    codegen_mem_store_ex(block, uop, MEM_L, REG_ECX, direct_addr, codegen_mem_store_long);

    return 0;
}

static int
codegen_MEM_STORE_REG(codeblock_t *block, uop_t *uop)
{
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int src_reg     = HOST_REG_GET(uop->src_reg_c_real);
    int src_size    = IREG_GET_SIZE(uop->src_reg_c_real);
    int has_cse     = !!(uop->mem_cse_flags & (MEM_CSE_PRODUCER | MEM_CSE_CONSUMER));
    int direct_addr = (has_cse || (ir_reg_is_invalid(uop->src_reg_a) && !uop->imm_data && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real)))) ? addr_reg : -1;

    /*High-byte src (AH-BH: 4..7) cannot share a REX prefix with R8-R15 index.*/
    if (!has_cse && (direct_addr >= 8) && REG_IS_B(src_size) && (src_reg >= 4) && (src_reg < 8))
        direct_addr = -1;
    if (direct_addr < 0)
        codegen_mem_addr_reg(block, uop, addr_reg);
    if (REG_IS_B(src_size)) {
        codegen_mem_store_ex(block, uop, MEM_B, src_reg, direct_addr, codegen_mem_store_byte);
    } else if (REG_IS_W(src_size)) {
        codegen_mem_store_ex(block, uop, MEM_W, src_reg, direct_addr, codegen_mem_store_word);
    } else if (REG_IS_L(src_size)) {
        codegen_mem_store_ex(block, uop, MEM_L, src_reg, direct_addr, codegen_mem_store_long);
    } else if (REG_IS_Q(src_size)) {
        codegen_mem_store_ex(block, uop, MEM_Q, src_reg, direct_addr, codegen_mem_store_quad);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MEM_STORE_REG - %02x\n", uop->src_reg_b_real);
#    endif

    return 0;
}

static int
codegen_MEM_STORE_SINGLE(codeblock_t *block, uop_t *uop)
{
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int src_reg     = HOST_REG_GET(uop->src_reg_c_real);
    int has_cse     = !!(uop->mem_cse_flags & (MEM_CSE_PRODUCER | MEM_CSE_CONSUMER));
    int direct_addr = (has_cse || (ir_reg_is_invalid(uop->src_reg_a) && !uop->imm_data && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real)))) ? addr_reg : -1;

#    ifdef RECOMPILER_DEBUG
    int src_size = IREG_GET_SIZE(uop->src_reg_c_real);
    if (!REG_IS_D(src_size))
        fatal("MEM_STORE_SINGLE - %02x\n", uop->src_reg_b_real);
#    endif
    if (direct_addr < 0)
        codegen_mem_addr_reg(block, uop, addr_reg);
    host_x86_CVTSD2SS_XREG_XREG(block, REG_XMM_TEMP, src_reg);
    codegen_mem_store_ex(block, uop, MEM_SINGLE, REG_XMM_TEMP, direct_addr, codegen_mem_store_single);

    return 0;
}
static int
codegen_MEM_STORE_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int addr_reg    = HOST_REG_GET(uop->src_reg_b_real);
    int src_reg     = HOST_REG_GET(uop->src_reg_c_real);
    int has_cse     = !!(uop->mem_cse_flags & (MEM_CSE_PRODUCER | MEM_CSE_CONSUMER));
    int direct_addr = (has_cse || (ir_reg_is_invalid(uop->src_reg_a) && !uop->imm_data && REG_IS_L(IREG_GET_SIZE(uop->src_reg_b_real)))) ? addr_reg : -1;

#    ifdef RECOMPILER_DEBUG
    int src_size = IREG_GET_SIZE(uop->src_reg_c_real);
    if (!REG_IS_D(src_size))
        fatal("MEM_STORE_DOUBLE - %02x\n", uop->src_reg_b_real);
#    endif
    if (direct_addr < 0)
        codegen_mem_addr_reg(block, uop, addr_reg);
    codegen_mem_store_ex(block, uop, MEM_DOUBLE, src_reg, direct_addr, codegen_mem_store_double);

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
        host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
    } else if (REG_IS_D(dest_size) && REG_IS_D(src_size)) {
        host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg);
    } else if (REG_IS_Q(dest_size) && REG_IS_Q(src_size)) {
        host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MOV %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_MOV_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_L(dest_size)) {
        if (uop->imm_data == 0)
            host_x86_XOR32_REG_REG(block, dest_reg, dest_reg);
        else
            host_x86_MOV32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size)) {
        if (ireg_can_clobber_upper(uop->dest_reg_a)) {
            if ((uop->imm_data & 0xffff) == 0)
                host_x86_XOR32_REG_REG(block, dest_reg, dest_reg);
            else
                host_x86_MOV32_REG_IMM(block, dest_reg, uop->imm_data & 0xffff);
        } else
            host_x86_MOV16_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size)) {
        host_x86_MOV8_REG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MOV_IMM %02x\n", uop->dest_reg_a_real);
#    endif
    return 0;
}
static int
codegen_MOV_PTR(codeblock_t *block, uop_t *uop)
{
    host_x86_MOV64_REG_IMM(block, uop->dest_reg_a_real, (uint64_t) uop->p);
    return 0;
}
static int
codegen_LOAD_PTR_IDX(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int idx_reg   = HOST_REG_GET(uop->src_reg_a_real);

    /*The pointer may be anywhere in the address space. The index register
      holds a 32-bit value, zero-extended, as every 32-bit op leaves it*/
    host_x86_MOV64_REG_IMM(block, REG_ECX, (uint64_t) (uintptr_t) uop->p);
    if ((uop->imm_data == 8) && (REG_IS_Q(dest_size) || REG_IS_D(dest_size)))
        host_x86_MOVQ_XREG_BASE_INDEX(block, dest_reg, REG_ECX, idx_reg);
    else if ((uop->imm_data == 4) && REG_IS_L(dest_size))
        host_x86_MOV32_REG_BASE_INDEX(block, dest_reg, REG_ECX, idx_reg);
    else if ((uop->imm_data == 2) && REG_IS_L(dest_size))
        host_x86_MOVZX_BASE_INDEX_32_16(block, dest_reg, REG_ECX, idx_reg);
    else if ((uop->imm_data == 1) && REG_IS_L(dest_size))
        host_x86_MOVZX_BASE_INDEX_32_8(block, dest_reg, REG_ECX, idx_reg);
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

    host_x86_MOV64_REG_IMM(block, REG_ECX, (uint64_t) (uintptr_t) uop->p);
    if ((uop->imm_data == 8) && (REG_IS_Q(src_size) || REG_IS_D(src_size)))
        host_x86_MOVQ_BASE_INDEX_XREG(block, REG_ECX, idx_reg, src_reg);
    else if ((uop->imm_data == 4) && REG_IS_L(src_size))
        host_x86_MOV32_BASE_INDEX_REG(block, REG_ECX, idx_reg, src_reg);
    else if ((uop->imm_data == 2) && REG_IS_L(src_size))
        host_x86_MOV16_BASE_INDEX_REG(block, REG_ECX, idx_reg, src_reg);
    else if ((uop->imm_data == 1) && REG_IS_L(src_size))
        host_x86_MOV8_BASE_INDEX_REG(block, REG_ECX, idx_reg, src_reg);
    else
        fatal("STORE_PTR_IDX %02x %i\n", uop->src_reg_b_real, (int) uop->imm_data);

    return 0;
}
static inline int
persistent_gpr_for_ptr(const void *p)
{
    if (p == (const void *) &EAX)
        return REG_EBX;
    if (p == (const void *) &ESP)
        return REG_R13;
    if (p == (const void *) &ESI)
        return REG_R14;
    if (p == (const void *) &EDI)
        return REG_R15;
    return -1;
}

static int
codegen_STORE_PTR_REG(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if ((uop->imm_data == 8) && (REG_IS_Q(src_size) || REG_IS_D(src_size))) {
        host_x86_MOVQ_ABS_XREG(block, uop->p, src_reg);
    } else if ((uop->imm_data == 4) && REG_IS_L(src_size)) {
        int ph = persistent_gpr_for_ptr(uop->p);
        if (ph >= 0) {
            if (ph != src_reg)
                host_x86_MOV32_REG_REG(block, ph, src_reg);
        } else {
            host_x86_MOV32_ABS_REG(block, uop->p, src_reg);
        }
    } else if ((uop->imm_data == 2) && REG_IS_L(src_size))
        host_x86_MOV16_ABS_REG(block, uop->p, src_reg);
    else if ((uop->imm_data == 1) && REG_IS_L(src_size))
        host_x86_MOV8_ABS_REG(block, uop->p, src_reg);
    else
        fatal("STORE_PTR_REG %02x %i\n", uop->src_reg_a_real, (int) uop->imm_data);

    return 0;
}

static int
codegen_MOV_REG_PTR(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_L(dest_size)) {
        int ph = persistent_gpr_for_ptr(uop->p);
        if (ph >= 0) {
            if (dest_reg != ph)
                host_x86_MOV32_REG_REG(block, dest_reg, ph);
        } else {
            host_x86_MOV32_REG_ABS(block, dest_reg, uop->p);
        }
    } else if (REG_IS_Q(dest_size) || REG_IS_D(dest_size)) {
        host_x86_MOVQ_XREG_ABS(block, dest_reg, uop->p);
    } else
        fatal("MOV_REG_PTR %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOVZX_REG_PTR_8(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_L(dest_size)) {
        host_x86_MOVZX_REG_ABS_32_8(block, dest_reg, uop->p);
    } else if (REG_IS_W(dest_size)) {
        host_x86_MOVZX_REG_ABS_16_8(block, dest_reg, uop->p);
    } else if (REG_IS_B(dest_size)) {
        host_x86_MOV8_REG_ABS(block, dest_reg, uop->p);
    } else
        fatal("MOVZX_REG_PTR_8 %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOVZX_REG_PTR_16(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_L(dest_size)) {
        host_x86_MOVZX_REG_ABS_32_16(block, dest_reg, uop->p);
    } else if (REG_IS_W(dest_size)) {
        host_x86_MOV16_REG_ABS(block, dest_reg, uop->p);
    } else
        fatal("MOVZX_REG_PTR_16 %02x\n", uop->dest_reg_a_real);

    return 0;
}
static int
codegen_MOVSX(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOVSX_REG_32_16(block, dest_reg, src_reg);
    } else if (REG_IS_BH(src_size) && (dest_reg & 8)) {
        /*AH-BH and R8-R15 can't share an instruction: extend into ECX*/
        host_x86_MOVSX_REG_32_8(block, REG_ECX, src_reg);
        if (REG_IS_L(dest_size))
            host_x86_MOV32_REG_REG(block, dest_reg, REG_ECX);
        else
            host_x86_MOV16_REG_REG(block, dest_reg, REG_ECX);
    } else if (REG_IS_L(dest_size) && REG_IS_B(src_size)) {
        host_x86_MOVSX_REG_32_8(block, dest_reg, src_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_B(src_size)) {
        host_x86_MOVSX_REG_16_8(block, dest_reg, src_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MOVSX %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        host_x86_MOVD_XREG_REG(block, dest_reg, src_reg);
    } else if (REG_IS_L(dest_size) && REG_IS_Q(src_size)) {
        host_x86_MOVD_REG_XREG(block, dest_reg, src_reg);
    } else if (REG_IS_L(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOVZX_REG_32_16(block, dest_reg, src_reg);
    } else if (REG_IS_BH(src_size) && (dest_reg & 8)) {
        /*AH-BH and R8-R15 can't share an instruction: extend into ECX*/
        host_x86_MOVZX_REG_32_8(block, REG_ECX, src_reg);
        if (REG_IS_L(dest_size))
            host_x86_MOV32_REG_REG(block, dest_reg, REG_ECX);
        else
            host_x86_MOV16_REG_REG(block, dest_reg, REG_ECX);
    } else if (REG_IS_L(dest_size) && REG_IS_B(src_size)) {
        host_x86_MOVZX_REG_32_8(block, dest_reg, src_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_B(src_size)) {
        host_x86_MOVZX_REG_16_8(block, dest_reg, src_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MOVZX %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        host_x86_CVTSI2SD_XREG_REG(block, dest_reg, src_reg);
    } else if (REG_IS_D(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOVSX_REG_32_16(block, REG_ECX, src_reg);
        host_x86_CVTSI2SD_XREG_REG(block, dest_reg, REG_ECX);
    } else if (REG_IS_D(dest_size) && REG_IS_Q(src_size)) {
        host_x86_MOVQ_REG_XREG(block, REG_RCX, src_reg);
        host_x86_CVTSI2SD_XREG_REG64(block, dest_reg, REG_RCX);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MOV_DOUBLE_INT %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
/* Convert double in src_reg to signed 32- or 64-bit integer in dest_reg
   using the guest x87 rounding mode, avoiding execution-serializing LDMXCSR
   for round-to-nearest (CVTSD2SI), truncate/_ftol (CVTTSD2SI), and floor/ceil
   on SSE4.1+ hosts (ROUNDSD + CVTSD2SI). Clobbers REG_ESI and REG_XMM_TEMP. */
static void
emit_cvtsd2si_rounded(codeblock_t *block, int dest_reg, int src_reg, int is_64)
{
    if (!(block->status & CPU_STATUS_FPU_RC_NZ) && !codegen_fpu_rc_modified) {
        if (is_64)
            host_x86_CVTSD2SI_REG64_XREG(block, dest_reg, src_reg);
        else
            host_x86_CVTSD2SI_REG_XREG(block, dest_reg, src_reg);
        return;
    }

    uint32_t *not_trunc, *not_nearest, *done_trunc, *done_nearest;

    host_x86_MOV32_REG_ABS(block, REG_ESI, &cpu_state.new_fp_control);
    host_x86_AND32_REG_IMM(block, REG_ESI, 0x6000);
    host_x86_CMP32_REG_IMM(block, REG_ESI, 0x6000);
    not_trunc = host_x86_JNZ_long(block);
    /* RC == 3 (truncate, MSVC/GCC _ftol hot path): zero LDMXCSR */
    if (is_64)
        host_x86_CVTTSD2SI_REG64_XREG(block, dest_reg, src_reg);
    else
        host_x86_CVTTSD2SI_REG_XREG(block, dest_reg, src_reg);
    done_trunc = host_x86_JMP_long(block);

    jump_here(not_trunc);
    host_x86_TEST32_REG(block, REG_ESI, REG_ESI);
    not_nearest = host_x86_JNZ_long(block);
    /* RC == 0 (round to nearest, host default MXCSR): zero LDMXCSR */
    if (is_64)
        host_x86_CVTSD2SI_REG64_XREG(block, dest_reg, src_reg);
    else
        host_x86_CVTSD2SI_REG_XREG(block, dest_reg, src_reg);
    done_nearest = host_x86_JMP_long(block);

    jump_here(not_nearest);
    /* Rare RC == 1 (floor) / RC == 2 (ceil) handled out-of-line in shared helper. */
    host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg);
    host_x86_CALL(block, is_64 ? codegen_cvtsd2si_rc12_64 : codegen_cvtsd2si_rc12_32);
    if (is_64)
        host_x86_MOV64_REG_REG(block, dest_reg, REG_RSI);
    else
        host_x86_MOV32_REG_REG(block, dest_reg, REG_ESI);
    jump_here(done_trunc);
    jump_here(done_nearest);
}

static int
codegen_MOV_INT_DOUBLE(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_D(src_size)) {
        emit_cvtsd2si_rounded(block, dest_reg, src_reg, 0);
    } else if (REG_IS_W(dest_size) && REG_IS_D(src_size)) {
        emit_cvtsd2si_rounded(block, REG_ECX, src_reg, 0);
        /* A word overflow stores the integer indefinite, not the low
           word of the dword conversion. This also catches NaN/infinity. */
        host_x86_MOVSX_REG_32_16(block, REG_ESI, REG_ECX);
        host_x86_CMP32_REG_REG(block, REG_ESI, REG_ECX);
        uint32_t *in_range = host_x86_JZ_long(block);
        host_x86_MOV32_REG_IMM(block, REG_ECX, 0x8000);
        *in_range = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) in_range) - 4;
        host_x86_MOV16_REG_REG(block, dest_reg, REG_ECX);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MOV_INT_DOUBLE %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        host_x86_MOVQ_XREG_XREG(block, dest_reg, src_64_reg);
        host_x86_TEST8_REG(block, tag_reg, tag_reg);
        branch_offset = host_x86_JS_long(block);

        emit_cvtsd2si_rounded(block, REG_RCX, src_reg, 1);
        host_x86_MOVQ_XREG_REG(block, dest_reg, REG_RCX);

        *branch_offset = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 4;
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("MOV_INT_DOUBLE_64 %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}

static int
codegen_NOP(UNUSED(codeblock_t *block), UNUSED(uop_t *uop))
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

    /*dest == src_b: moving src_a into dest first would clobber src_b; the
      operation commutes, so take the sources the other way round*/
    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        int t     = src_reg_a;
        src_reg_a = src_reg_b;
        src_reg_b = t;
    }

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_POR_XREG_XREG(block, dest_reg, src_reg_b);
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_OR32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_OR16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_OR8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("OR %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_OR_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_x86_OR32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_x86_OR16_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_x86_OR8_REG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("OR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        host_x86_PACKSSWB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PACKSSWB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        host_x86_PACKSSDW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PACKSSDW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PACKUSWB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PACKUSWB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PACKUSWB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

static int
codegen_PADDB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PADDB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PADDB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PADDW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PADDW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PADDW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PADDD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PADDD_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PADDD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PADDSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PADDSB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PADDSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PADDSW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PADDSW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PADDSW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PADDUSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PADDUSB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PADDUSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PADDUSW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PADDUSW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PADDUSW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

static int
codegen_PCMPEQB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PCMPEQB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PCMPEQB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PCMPEQW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PCMPEQW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PCMPEQW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PCMPEQD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PCMPEQD_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PCMPEQD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PCMPGTB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PCMPGTB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PCMPGTB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PCMPGTW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PCMPGTW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PCMPGTW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PCMPGTD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PCMPGTD_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PCMPGTD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        host_x86_CVTTPS2DQ_XREG_XREG(block, dest_reg, src_reg_a);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PF2ID %02x %02x\n", uop->dest_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PF2IW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        /* Low 32 bits get truncated int16_t words of (int32_t)src_b.f[0..1];
           high 32 bits are preserved from src_a (matches interpreter opPF2IW). */
        host_x86_CVTTPS2DQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        host_x86_PSHUFLW_XREG_XREG_IMM(block, REG_XMM_TEMP, REG_XMM_TEMP, 0x08);
        if (dest_reg != src_reg_a)
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
        host_x86_MOVSS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PF2IW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        /* dst[0] = src_a[0] + src_a[1], dst[1] = src_b[0] + src_b[1] */
        if (codegen_x86_64_has_avx && codegen_x86_64_has_sse3) {
            host_x86_VPUNPCKLQDQ_XREG_XREG_XREG(block, dest_reg, src_reg_a, src_reg_b);
            host_x86_VHADDPS_XREG_XREG_XREG(block, dest_reg, dest_reg, dest_reg);
        } else if (codegen_x86_64_has_sse3) {
            host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
            host_x86_PUNPCKLQDQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            host_x86_HADDPS_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
            host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        } else {
            host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
            host_x86_UNPCKLPS_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
            host_x86_PSHUFD_XREG_XREG_IMM(block, REG_XMM_TEMP, REG_XMM_TEMP, 0xee);
            host_x86_ADDPS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFACC %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        /* dst[0] = src_a[0] - src_a[1], dst[1] = src_b[0] - src_b[1] */
        if (codegen_x86_64_has_avx && codegen_x86_64_has_sse3) {
            host_x86_VPUNPCKLQDQ_XREG_XREG_XREG(block, dest_reg, src_reg_a, src_reg_b);
            host_x86_VHSUBPS_XREG_XREG_XREG(block, dest_reg, dest_reg, dest_reg);
        } else if (codegen_x86_64_has_sse3) {
            host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
            host_x86_PUNPCKLQDQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            host_x86_HSUBPS_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
            host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        } else {
            host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
            host_x86_UNPCKLPS_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
            host_x86_PSHUFD_XREG_XREG_IMM(block, REG_XMM_TEMP, REG_XMM_TEMP, 0xee);
            host_x86_SUBPS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFNACC %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        /* dst[0] = src_a[0] - src_a[1], dst[1] = src_b[0] + src_b[1] */
        if ((dest_reg != src_reg_a) && (dest_reg != src_reg_b)) {
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
            host_x86_PSHUFD_XREG_XREG_IMM(block, REG_XMM_TEMP, dest_reg, 0x55);
            host_x86_SUBSS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
            host_x86_PSHUFD_XREG_XREG_IMM(block, REG_XMM_TEMP, src_reg_b, 0x55);
            host_x86_ADDSS_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            host_x86_UNPCKLPS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        } else {
            host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
            host_x86_UNPCKLPS_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
            host_x86_PSHUFD_XREG_XREG_IMM(block, REG_XMM_TEMP, REG_XMM_TEMP, 0xee);
            host_x86_SUBSS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
            host_x86_MOVD_REG_XREG(block, REG_ECX, dest_reg);
            host_x86_ADDPS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
            host_x86_MOVD_XREG_REG(block, REG_XMM_TEMP, REG_ECX);
            host_x86_MOVSS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFPNACC %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        host_x86_PSHUFD_XREG_XREG_IMM(block, dest_reg, src_reg_a, 0xe1);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSWAPD %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PFADD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_ADDPS_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFADD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PFCMPEQ(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_CMPPS_XREG_XREG(block, dest_reg, src_reg_b, CMPPS_EQ);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFCMPEQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PFCMPGE(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_CMPPS_XREG_XREG(block, dest_reg, src_reg_b, CMPPS_NLT);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFCMPGE %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PFCMPGT(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_CMPPS_XREG_XREG(block, dest_reg, src_reg_b, CMPPS_NLE);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFCMPGT %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PFMAX(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        /*MAXPS returns its second operand on a tie or a NaN; the interpreter
          keeps the destination unless the source is greater, which is MAXPS
          with the operands the other way round*/
        if (codegen_x86_64_has_avx)
            host_x86_VMAXPS_XREG_XREG_XREG(block, dest_reg, src_reg_b, dest_reg);
        else {
            host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            host_x86_MAXPS_XREG_XREG(block, REG_XMM_TEMP, dest_reg);
            host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFMAX %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PFMIN(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        /*As PFMAX: the destination unless the source is smaller*/
        if (codegen_x86_64_has_avx)
            host_x86_VMINPS_XREG_XREG_XREG(block, dest_reg, src_reg_b, dest_reg);
        else {
            host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            host_x86_MINPS_XREG_XREG(block, REG_XMM_TEMP, dest_reg);
            host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFMIN %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PFMUL(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_MULPS_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFMUL %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        /*TODO: This could be improved (use RCPSS + iteration)*/
        host_x86_MOV32_REG_IMM(block, REG_ECX, 1);
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_CVTSI2SS_XREG_REG(block, dest_reg, REG_ECX);
        host_x86_DIVSS_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        host_x86_UNPCKLPS_XREG_XREG(block, dest_reg, dest_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFRCP %02x %02x\n", uop->dest_reg_a_real);
#    endif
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
        /*1.0 / sqrt(x) in double precision, rounded to single once, as the
          interpreter does it; in single precision it rounds twice*/
        host_x86_CVTSS2SD_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_SQRTSD_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
        host_x86_MOV32_REG_IMM(block, REG_ECX, 1);
        host_x86_CVTSI2SD_XREG_REG(block, dest_reg, REG_ECX);
        host_x86_DIVSD_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
        host_x86_CVTSD2SS_XREG_XREG(block, dest_reg, dest_reg);
        host_x86_UNPCKLPS_XREG_XREG(block, dest_reg, dest_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFRSQRT %02x %02x\n", uop->dest_reg_a_real);
#    endif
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

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_SUBPS_XREG_XREG(block, dest_reg, src_reg_b);
    } else if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b)) {
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_SUBPS_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        host_x86_MOVQ_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PFSUB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        host_x86_CVTDQ2PS_XREG_XREG(block, dest_reg, src_reg_a);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PI2FD %02x %02x\n", uop->dest_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PI2FW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a)) {
        /* Convert sign-extended low two int16_t words src_a.sw[0..1] to float[0..1]
           (matches interpreter opPI2FW). */
        if (dest_reg != src_reg_a)
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
        host_x86_PUNPCKLWD_XREG_XREG(block, dest_reg, dest_reg);
        host_x86_PSRAD_XREG_IMM(block, dest_reg, 16);
        host_x86_CVTDQ2PS_XREG_XREG(block, dest_reg, dest_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PI2FW %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        /* ((int32_t)a * b + 0x8000) >> 16 == PMULHW(a, b) + ((uint16_t)PMULLW(a, b) >> 15) */
        host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_a);
        host_x86_PMULLW_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
        host_x86_PSRLW_XREG_IMM(block, REG_XMM_TEMP, 15);
        if (dest_reg == src_reg_a)
            host_x86_PMULHW_XREG_XREG(block, dest_reg, src_reg_b);
        else if (dest_reg == src_reg_b)
            host_x86_PMULHW_XREG_XREG(block, dest_reg, src_reg_a);
        else {
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
            host_x86_PMULHW_XREG_XREG(block, dest_reg, src_reg_b);
        }
        host_x86_PADDW_XREG_XREG(block, dest_reg, REG_XMM_TEMP);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PMULHRW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        if (dest_reg == src_reg_a)
            host_x86_PAVGB_XREG_XREG(block, dest_reg, src_reg_b);
        else if (dest_reg == src_reg_b)
            host_x86_PAVGB_XREG_XREG(block, dest_reg, src_reg_a);
        else {
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
            host_x86_PAVGB_XREG_XREG(block, dest_reg, src_reg_b);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PAVGUSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

static int
codegen_PMADDWD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PMADDWD_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PMULHW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PMULHW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PMULHW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PMULHW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PMULLW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PMULLW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PMULLW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

static int
codegen_PSLLW_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_Q(dest_size) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSLLW_XREG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSLLW_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PSLLD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_Q(dest_size) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSLLD_XREG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSLLD_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PSLLQ_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_Q(dest_size) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSLLQ_XREG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSLLQ_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PSRAW_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_Q(dest_size) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSRAW_XREG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSRAW_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PSRAD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_Q(dest_size) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSRAD_XREG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSRAD_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PSRLW_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_Q(dest_size) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSRLW_XREG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSRLW_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PSRLD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_Q(dest_size) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSRLD_XREG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSRLD_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}
static int
codegen_PSRLQ_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_Q(dest_size) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSRLQ_XREG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSRLQ_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}

static int
codegen_PSUBB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSUBB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSUBB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PSUBW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSUBW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSUBW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PSUBD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSUBD_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSUBD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PSUBSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSUBSB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSUBSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PSUBSW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSUBSW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSUBSW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PSUBUSB(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSUBUSB_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSUBUSB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PSUBUSW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PSUBUSW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PSUBUSW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}

static int
codegen_PUNPCKHBW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PUNPCKHBW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PUNPCKHBW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PUNPCKHWD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PUNPCKHWD_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PUNPCKHWD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PUNPCKHDQ(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PUNPCKHDQ_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PUNPCKHDQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PUNPCKLBW(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PUNPCKLBW_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PUNPCKLBW %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PUNPCKLWD(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PUNPCKLWD_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PUNPCKLWD %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_PUNPCKLDQ(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PUNPCKLDQ_XREG_XREG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("PUNPCKLDQ %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_ROL32_CL(block, dest_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_ROL16_CL(block, dest_reg);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real) {
            host_x86_MOV32_REG_REG(block, REG_ESI, shift_reg);
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
            host_x86_MOV32_REG_REG(block, REG_ECX, REG_ESI);
        } else
            host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        host_x86_ROL8_CL(block, dest_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ROL %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_ROL32_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_ROL16_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_ROL8_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ROL_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_ROR32_CL(block, dest_reg);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_ROR16_CL(block, dest_reg);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real) {
            host_x86_MOV32_REG_REG(block, REG_ESI, shift_reg);
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
            host_x86_MOV32_REG_REG(block, REG_ECX, REG_ESI);
        } else
            host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        host_x86_ROR8_CL(block, dest_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ROR %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if ((uop->dest_reg_a_real != uop->src_reg_a_real) && codegen_x86_64_has_bmi2)
            host_x86_RORX32_IMM(block, dest_reg, src_reg, (uint8_t) uop->imm_data);
        else {
            if (uop->dest_reg_a_real != uop->src_reg_a_real)
                host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
            host_x86_ROR32_IMM(block, dest_reg, uop->imm_data);
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_ROR16_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_ROR8_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ROR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if (codegen_x86_64_has_bmi2) {
            host_x86_SARX32(block, dest_reg, src_reg, shift_reg);
        } else {
            host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
            if (uop->dest_reg_a_real != uop->src_reg_a_real)
                host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
            host_x86_SAR32_CL(block, dest_reg);
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SAR16_CL(block, dest_reg);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real) {
            host_x86_MOV32_REG_REG(block, REG_ESI, shift_reg);
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
            host_x86_MOV32_REG_REG(block, REG_ECX, REG_ESI);
        } else
            host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        host_x86_SAR8_CL(block, dest_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SAR %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_SAR32_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SAR16_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_SAR8_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SAR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if (codegen_x86_64_has_bmi2) {
            host_x86_SHLX32(block, dest_reg, src_reg, shift_reg);
        } else {
            host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
            if (uop->dest_reg_a_real != uop->src_reg_a_real)
                host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
            host_x86_SHL32_CL(block, dest_reg);
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SHL16_CL(block, dest_reg);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real) {
            host_x86_MOV32_REG_REG(block, REG_ESI, shift_reg);
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
            host_x86_MOV32_REG_REG(block, REG_ECX, REG_ESI);
        } else
            host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        host_x86_SHL8_CL(block, dest_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SHL %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_SHL32_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SHL16_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_SHL8_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SHL_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if (codegen_x86_64_has_bmi2) {
            host_x86_SHRX32(block, dest_reg, src_reg, shift_reg);
        } else {
            host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
            if (uop->dest_reg_a_real != uop->src_reg_a_real)
                host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
            host_x86_SHR32_CL(block, dest_reg);
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SHR16_CL(block, dest_reg);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real) {
            host_x86_MOV32_REG_REG(block, REG_ESI, shift_reg);
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
            host_x86_MOV32_REG_REG(block, REG_ECX, REG_ESI);
        } else
            host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
        host_x86_SHR8_CL(block, dest_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SHR %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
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
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_SHR32_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SHR16_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (uop->dest_reg_a_real != uop->src_reg_a_real)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_SHR8_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SHR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}

/*The emitters address cpu_state, wherever it is, relative to RBP, and fail
  on a pointer they cannot reach*/
static int
codegen_STORE_PTR_IMM(codeblock_t *block, uop_t *uop)
{
    host_x86_MOV32_ABS_IMM(block, uop->p, uop->imm_data);
    return 0;
}
static int
codegen_STORE_PTR_IMM_8(codeblock_t *block, uop_t *uop)
{
    host_x86_MOV8_ABS_IMM(block, uop->p, uop->imm_data);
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

    /*dest == src_b: moving src_a into dest first would clobber src_b, so
      src_b goes to the scratch register first. For 8-bit SUB, hold src_b in
      ESI across MOV8 (which may bounce through CL for AH-BH + R8B-R15B).*/
    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        if (REG_IS_L(src_size_b)) {
            host_x86_MOV32_REG_REG(block, REG_ECX, src_reg_b);
            src_reg_b = REG_ECX;
        } else if (REG_IS_W(src_size_b)) {
            host_x86_MOV16_REG_REG(block, REG_ECX, src_reg_b);
            src_reg_b = REG_ECX;
        } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
            host_x86_MOVZX_REG_32_8(block, REG_ESI, src_reg_b);
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
            host_x86_MOV32_REG_REG(block, REG_ECX, REG_ESI);
            host_x86_SUB8_REG_REG(block, dest_reg, REG_ECX);
            return 0;
        }
    }

    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_SUB32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_SUB16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_SUB8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SUB %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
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
        if (dest_reg != src_reg)
            host_x86_LEA_REG_IMM(block, dest_reg, src_reg, (uint32_t) -(int32_t) uop->imm_data);
        else
            host_x86_SUB32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SUB16_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_SUB8_REG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SUB_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}

static int
codegen_TEST_JNS_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_x86_TEST32_REG(block, src_reg, src_reg);
    } else if (REG_IS_W(src_size)) {
        host_x86_TEST16_REG(block, src_reg, src_reg);
    } else if (REG_IS_B(src_size)) {
        host_x86_TEST8_REG(block, src_reg, src_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("TEST_JNS_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JNS_long(block);

    return 0;
}
static int
codegen_TEST_JS_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_x86_TEST32_REG(block, src_reg, src_reg);
    } else if (REG_IS_W(src_size)) {
        host_x86_TEST16_REG(block, src_reg, src_reg);
    } else if (REG_IS_B(src_size)) {
        host_x86_TEST8_REG(block, src_reg, src_reg);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("TEST_JS_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_JS_long(block);

    return 0;
}

/*The condition goes through CL, which the allocator never hands out, so the
  destination can be any host register*/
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
        host_x86_CMP32_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_CMP16_REG_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_CMP8_REG_REG(block, src_reg_a, src_reg_b);
    } else
        fatal("CMP_SET %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);
    if (!REG_IS_L(dest_size))
        fatal("CMP_SET dest %02x\n", uop->dest_reg_a_real);

    host_x86_SETcc_REG(block, uop->imm_data, REG_ECX);
    host_x86_MOVZX_REG_32_8(block, dest_reg, REG_ECX);

    return 0;
}

static int
codegen_CMP_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_x86_CMP32_REG_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_W(src_size)) {
        host_x86_CMP16_REG_IMM(block, src_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(src_size)) {
        host_x86_CMP8_REG_IMM(block, src_reg, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMP_IMM_JCC_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_TEST_REG_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_x86_TEST32_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_TEST16_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_TEST8_REG(block, src_reg_a, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("TEST_REG_JCC_DEST %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_TEST_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg  = HOST_REG_GET(uop->src_reg_a_real);
    int src_size = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_x86_TEST32_REG_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_W(src_size)) {
        host_x86_TEST16_REG_IMM(block, src_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(src_size)) {
        host_x86_TEST8_B_IMM(block, src_reg, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("TEST_IMM_JCC_DEST %02x\n", uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_CMP_IMM_SET(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_x86_CMP32_REG_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_W(src_size)) {
        host_x86_CMP16_REG_IMM(block, src_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(src_size)) {
        host_x86_CMP8_REG_IMM(block, src_reg, (uint8_t) uop->imm_data);
    } else
        fatal("CMP_IMM_SET %02x\n", uop->src_reg_a_real);
    if (!REG_IS_L(dest_size))
        fatal("CMP_IMM_SET dest %02x\n", uop->dest_reg_a_real);

    host_x86_SETcc_REG(block, uop->cc, REG_ECX);
    host_x86_MOVZX_REG_32_8(block, dest_reg, REG_ECX);
    return 0;
}

static int
codegen_TEST_REG_SET(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_x86_TEST32_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_TEST16_REG(block, src_reg_a, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_TEST8_REG(block, src_reg_a, src_reg_b);
    } else
        fatal("TEST_REG_SET %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);
    if (!REG_IS_L(dest_size))
        fatal("TEST_REG_SET dest %02x\n", uop->dest_reg_a_real);

    host_x86_SETcc_REG(block, uop->cc, REG_ECX);
    host_x86_MOVZX_REG_32_8(block, dest_reg, REG_ECX);
    return 0;
}

static int
codegen_TEST_IMM_SET(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(src_size)) {
        host_x86_TEST32_REG_IMM(block, src_reg, uop->imm_data);
    } else if (REG_IS_W(src_size)) {
        host_x86_TEST16_REG_IMM(block, src_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(src_size)) {
        host_x86_TEST8_B_IMM(block, src_reg, (uint8_t) uop->imm_data);
    } else
        fatal("TEST_IMM_SET %02x\n", uop->src_reg_a_real);
    if (!REG_IS_L(dest_size))
        fatal("TEST_IMM_SET dest %02x\n", uop->dest_reg_a_real);

    host_x86_SETcc_REG(block, uop->cc, REG_ECX);
    host_x86_MOVZX_REG_32_8(block, dest_reg, REG_ECX);
    return 0;
}

/* Fused destructive ALU + Jcc: always emits the flag-setting ALU instruction
   (never LEA) immediately before Jcc so host EFLAGS cannot be clobbered. */
static int
codegen_ADD_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        int t     = src_reg_a;
        src_reg_a = src_reg_b;
        src_reg_b = t;
    }
    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_ADD32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_ADD16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_ADD8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ADD_JCC_DEST %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_SUB_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
            host_x86_MOV32_REG_REG(block, REG_ECX, src_reg_b);
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
            host_x86_SUB32_REG_REG(block, dest_reg, REG_ECX);
        } else {
            if (dest_reg != src_reg_a)
                host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
            host_x86_SUB32_REG_REG(block, dest_reg, src_reg_b);
        }
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
            host_x86_MOV16_REG_REG(block, REG_ECX, src_reg_b);
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
            host_x86_SUB16_REG_REG(block, dest_reg, REG_ECX);
        } else {
            if (dest_reg != src_reg_a)
                host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
            host_x86_SUB16_REG_REG(block, dest_reg, src_reg_b);
        }
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
            host_x86_MOV8_REG_REG(block, REG_ECX, src_reg_b);
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
            host_x86_SUB8_REG_REG(block, dest_reg, REG_ECX);
        } else {
            if (dest_reg != src_reg_a)
                host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
            host_x86_SUB8_REG_REG(block, dest_reg, src_reg_b);
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SUB_JCC_DEST %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_AND_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        int t     = src_reg_a;
        src_reg_a = src_reg_b;
        src_reg_b = t;
    }
    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_AND32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_AND16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_AND8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("AND_JCC_DEST %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_OR_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        int t     = src_reg_a;
        src_reg_a = src_reg_b;
        src_reg_b = t;
    }
    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_OR32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_OR16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_OR8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("OR_JCC_DEST %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_XOR_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        int t     = src_reg_a;
        src_reg_a = src_reg_b;
        src_reg_b = t;
    }
    if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_XOR32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_XOR16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_XOR8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("XOR_JCC_DEST %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_ADD_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_ADD32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_ADD16_REG_IMM(block, dest_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_ADD8_REG_IMM(block, dest_reg, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("ADD_IMM_JCC_DEST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_SUB_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_SUB32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SUB16_REG_IMM(block, dest_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_SUB8_REG_IMM(block, dest_reg, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SUB_IMM_JCC_DEST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_AND_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_AND32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_AND16_REG_IMM(block, dest_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_AND8_REG_IMM(block, dest_reg, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("AND_IMM_JCC_DEST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_OR_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_OR32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_OR16_REG_IMM(block, dest_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_OR8_REG_IMM(block, dest_reg, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("OR_IMM_JCC_DEST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_XOR_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_XOR32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_XOR16_REG_IMM(block, dest_reg, (uint16_t) uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_XOR8_REG_IMM(block, dest_reg, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("XOR_IMM_JCC_DEST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_SHL_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_SHL32_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SHL16_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_SHL8_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SHL_IMM_JCC_DEST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_SHR_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_SHR32_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SHR16_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_SHR8_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SHR_IMM_JCC_DEST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_SAR_IMM_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg   = HOST_REG_GET(uop->src_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
        host_x86_SAR32_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg);
        host_x86_SAR16_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        if (dest_reg != src_reg)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg);
        host_x86_SAR8_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SAR_IMM_JCC_DEST %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_CMN_JCC_DEST(codeblock_t *block, uop_t *uop)
{
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_x86_MOV32_REG_REG(block, REG_ECX, src_reg_a);
        host_x86_ADD32_REG_REG(block, REG_ECX, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_MOV16_REG_REG(block, REG_ECX, src_reg_a);
        host_x86_ADD16_REG_REG(block, REG_ECX, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_MOV8_REG_REG(block, REG_ECX, src_reg_a);
        host_x86_ADD8_REG_REG(block, REG_ECX, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMN_JCC_DEST %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    uop->p = host_x86_Jcc_long(block, uop->cc);
    return 0;
}

static int
codegen_CMN_SET(codeblock_t *block, uop_t *uop)
{
    int dest_reg   = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a  = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b  = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size  = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size_a = IREG_GET_SIZE(uop->src_reg_a_real);
    int src_size_b = IREG_GET_SIZE(uop->src_reg_b_real);

    if (REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        host_x86_MOV32_REG_REG(block, REG_ECX, src_reg_a);
        host_x86_ADD32_REG_REG(block, REG_ECX, src_reg_b);
    } else if (REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        host_x86_MOV16_REG_REG(block, REG_ECX, src_reg_a);
        host_x86_ADD16_REG_REG(block, REG_ECX, src_reg_b);
    } else if (REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        host_x86_MOV8_REG_REG(block, REG_ECX, src_reg_a);
        host_x86_ADD8_REG_REG(block, REG_ECX, src_reg_b);
    } else
        fatal("CMN_SET %02x %02x\n", uop->src_reg_a_real, uop->src_reg_b_real);
    if (!REG_IS_L(dest_size))
        fatal("CMN_SET dest %02x\n", uop->dest_reg_a_real);

    host_x86_SETcc_REG(block, uop->imm_data, REG_ECX);
    host_x86_MOVZX_REG_32_8(block, dest_reg, REG_ECX);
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
        host_x86_TEST32_REG(block, src_reg, src_reg);
    } else if (REG_IS_W(src_size)) {
        host_x86_TEST16_REG(block, src_reg, src_reg);
    } else if (REG_IS_B(src_size)) {
        host_x86_TEST8_REG(block, src_reg, src_reg);
    } else
        fatal("TEST_SET %02x\n", uop->src_reg_a_real);
    if (!REG_IS_L(dest_size))
        fatal("TEST_SET dest %02x\n", uop->dest_reg_a_real);

    host_x86_SETcc_REG(block, uop->imm_data, REG_ECX);
    host_x86_MOVZX_REG_32_8(block, dest_reg, REG_ECX);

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

    if (dest_reg != src_reg)
        host_x86_MOV32_REG_REG(block, dest_reg, src_reg);
    host_x86_BSWAP32_REG(block, dest_reg);

    return 0;
}
/*Single-multiply cache: IMUL_OV / MUL_HI / IMUL_HI leaves the 32-bit low
  product in ESI. When the immediately following uop in the same block is
  UOP_IMUL with identical (src_reg_a, src_reg_b) IR regs+versions and zero
  intervening bytes emitted, reuse ESI directly instead of multiplying twice.*/
static codeblock_t *mul_esi_block = NULL;
static const uop_t *mul_esi_next  = NULL;
static ir_reg_t     mul_esi_src_a;
static ir_reg_t     mul_esi_src_b;
static uint8_t     *mul_esi_end_ptr = NULL;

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

    if ((block == mul_esi_block) && (uop == mul_esi_next) && (&block_write_data[block_pos] == mul_esi_end_ptr) &&
        (uop->src_reg_a.reg == mul_esi_src_a.reg) && (uop->src_reg_a.version == mul_esi_src_a.version) &&
        (uop->src_reg_b.reg == mul_esi_src_b.reg) && (uop->src_reg_b.version == mul_esi_src_b.version)) {
        mul_esi_block = NULL;
        host_x86_MOV32_REG_REG(block, dest_reg, REG_ESI);
        return 0;
    }
    mul_esi_block = NULL;

    if (dest_reg == src_reg_a)
        host_x86_IMUL32_REG_REG(block, dest_reg, src_reg_b);
    else if (dest_reg == src_reg_b)
        host_x86_IMUL32_REG_REG(block, dest_reg, src_reg_a);
    else {
        host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_IMUL32_REG_REG(block, dest_reg, src_reg_b);
    }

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

    /*Keep low 32-bit product in ESI for an immediately following UOP_IMUL.*/
    host_x86_MOV32_REG_REG(block, REG_ESI, src_reg_a);
    host_x86_IMUL32_REG_REG(block, REG_ESI, src_reg_b);
    host_x86_SETcc_REG(block, UOP_CC_O, REG_ECX);
    host_x86_MOVZX_REG_32_8(block, dest_reg, REG_ECX);
    mul_esi_block   = block;
    mul_esi_next    = uop + 1;
    mul_esi_src_a   = uop->src_reg_a;
    mul_esi_src_b   = uop->src_reg_b;
    mul_esi_end_ptr = &block_write_data[block_pos];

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

    /*Keep low 32-bit product in ESI for an immediately following UOP_IMUL.*/
    if (is_signed) {
        host_x86_MOVSXD_REG_REG(block, REG_RSI, src_reg_a);
        host_x86_MOVSXD_REG_REG(block, REG_RCX, src_reg_b);
    } else {
        host_x86_MOV32_REG_REG(block, REG_ESI, src_reg_a);
        host_x86_MOV32_REG_REG(block, REG_ECX, src_reg_b);
    }
    host_x86_IMUL64_REG_REG(block, REG_RSI, REG_RCX);
    host_x86_MOV64_REG_REG(block, REG_RCX, REG_RSI);
    host_x86_SHR64_IMM(block, REG_RCX, 32);
    host_x86_MOV32_REG_REG(block, dest_reg, REG_ECX);
    mul_esi_block   = block;
    mul_esi_next    = uop + 1;
    mul_esi_src_a   = uop->src_reg_a;
    mul_esi_src_b   = uop->src_reg_b;
    mul_esi_end_ptr = &block_write_data[block_pos];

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

    /*The scan's result when the source is zero is not relied on: the old
      value is kept unless ZF says a bit was found. MOV does not modify ZF.*/
    if (reverse)
        host_x86_BSR32_REG_REG(block, REG_ESI, src_reg_a);
    else
        host_x86_BSF32_REG_REG(block, REG_ESI, src_reg_a);
    if (dest_reg != src_reg_b)
        host_x86_MOV32_REG_REG(block, dest_reg, src_reg_b);
    host_x86_CMOVNZ32_REG_REG(block, dest_reg, REG_ESI);

    return 0;
}
static int
codegen_SHLD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_L(dest_size)) {
        if (dest_reg == src_reg_b && dest_reg != src_reg_a) {
            host_x86_MOV32_REG_REG(block, REG_ECX, src_reg_b);
            src_reg_b = REG_ECX;
        }
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_SHLD32_IMM(block, dest_reg, src_reg_b, (uint8_t) uop->imm_data);
    } else if (REG_IS_W(dest_size)) {
        if (dest_reg == src_reg_b && dest_reg != src_reg_a) {
            host_x86_MOV16_REG_REG(block, REG_ECX, src_reg_b);
            src_reg_b = REG_ECX;
        }
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_SHLD16_IMM(block, dest_reg, src_reg_b, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SHLD_IMM %02x\n", uop->dest_reg_a_real);
#    endif
    return 0;
}
static int
codegen_SHRD_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b = HOST_REG_GET(uop->src_reg_b_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_L(dest_size)) {
        if (dest_reg == src_reg_b && dest_reg != src_reg_a) {
            host_x86_MOV32_REG_REG(block, REG_ECX, src_reg_b);
            src_reg_b = REG_ECX;
        }
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_SHRD32_IMM(block, dest_reg, src_reg_b, (uint8_t) uop->imm_data);
    } else if (REG_IS_W(dest_size)) {
        if (dest_reg == src_reg_b && dest_reg != src_reg_a) {
            host_x86_MOV16_REG_REG(block, REG_ECX, src_reg_b);
            src_reg_b = REG_ECX;
        }
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_SHRD16_IMM(block, dest_reg, src_reg_b, (uint8_t) uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("SHRD_IMM %02x\n", uop->dest_reg_a_real);
#    endif
    return 0;
}
static int
codegen_SHLD(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b = HOST_REG_GET(uop->src_reg_b_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_c_real);

    host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
    if (dest_reg == src_reg_b && dest_reg != src_reg_a) {
        host_x86_MOV32_REG_REG(block, REG_ESI, src_reg_b);
        src_reg_b = REG_ESI;
    }
    if (dest_reg != src_reg_a)
        host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
    host_x86_SHLD32_CL(block, dest_reg, src_reg_b);
    return 0;
}
static int
codegen_SHRD(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    int src_reg_b = HOST_REG_GET(uop->src_reg_b_real);
    int shift_reg = HOST_REG_GET(uop->src_reg_c_real);

    host_x86_MOV32_REG_REG(block, REG_ECX, shift_reg);
    if (dest_reg == src_reg_b && dest_reg != src_reg_a) {
        host_x86_MOV32_REG_REG(block, REG_ESI, src_reg_b);
        src_reg_b = REG_ESI;
    }
    if (dest_reg != src_reg_a)
        host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
    host_x86_SHRD32_CL(block, dest_reg, src_reg_b);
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

uint32_t codegen_x86_64_div_rem = 0;

static void
div_load_saved32(codeblock_t *block, int dst_reg, int src_reg)
{
    if (src_reg == REG_EAX)
        host_x86_MOV32_REG_BASE_OFFSET(block, dst_reg, REG_RSP, 8);
    else if (src_reg == REG_EDX)
        host_x86_MOV32_REG_BASE_OFFSET(block, dst_reg, REG_RSP, 0);
    else if (dst_reg != src_reg)
        host_x86_MOV32_REG_REG(block, dst_reg, src_reg);
}

/*UOP_DIV_JOK_DEST_COLD:
  imm_data = width (8, 16, or 32) | (is_signed ? 0x40 : 0).
  Inputs are all 32-bit L regs:
    width 8/16: src_a = dividend (zero/sign-ext), src_b = divisor (zero/sign-ext)
    width 32:   src_a = EAX, src_b = EDX, src_c = divisor
  On OK: writes packed result (8b: (rem<<8)|q, 16b: (rem<<16)|q, 32b: q and
  stores rem in codegen_x86_64_div_rem) to dest_reg_a and jumps to jump_dest.
  On #DE (zero divisor or quotient overflow): falls through into cold #DE stub
  with all live GPRs untouched.*/
static int
codegen_DIV_JOK_DEST_COLD(codeblock_t *block, uop_t *uop)
{
    const int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    const int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    const int src_reg_b = HOST_REG_GET(uop->src_reg_b_real);
    const int src_reg_c = ir_reg_is_invalid(uop->src_reg_c) ? -1 : HOST_REG_GET(uop->src_reg_c_real);
    const int width     = uop->imm_data & 0x3f;
    const int is_signed = (uop->imm_data & 0x40) != 0;
    uint32_t *de_jmps[4];
    int       nr_de = 0;

    codegen_alloc(block, 192);
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);

    if (width == 8 || width == 16) {
        div_load_saved32(block, REG_ECX, src_reg_b);
        host_x86_TEST32_REG(block, REG_ECX, REG_ECX);
        de_jmps[nr_de++] = host_x86_JZ_long(block);
        div_load_saved32(block, REG_EAX, src_reg_a);

        if (!is_signed) {
            host_x86_XOR32_REG_REG(block, REG_EDX, REG_EDX);
            host_x86_DIV32_REG(block, REG_ECX);
            host_x86_TEST32_REG_IMM(block, REG_EAX, (width == 8) ? 0xffffff00u : 0xffff0000u);
            de_jmps[nr_de++] = host_x86_JNZ_long(block);
            host_x86_SHL32_IMM(block, REG_EDX, width);
            host_x86_OR32_REG_REG(block, REG_EAX, REG_EDX);
            host_x86_MOV32_REG_REG(block, REG_ESI, REG_EAX);
        } else if (width == 8) {
            host_x86_CDQ(block);
            host_x86_IDIV32_REG(block, REG_ECX);
            host_x86_MOVSX_REG_32_8(block, REG_ESI, REG_EAX);
            host_x86_CMP32_REG_REG(block, REG_EAX, REG_ESI);
            de_jmps[nr_de++] = host_x86_JNZ_long(block);
            host_x86_AND32_REG_IMM(block, REG_EAX, 0xffu);
            host_x86_SHL32_IMM(block, REG_EDX, 8);
            host_x86_OR32_REG_REG(block, REG_EAX, REG_EDX);
            host_x86_AND32_REG_IMM(block, REG_EAX, 0xffffu);
            host_x86_MOV32_REG_REG(block, REG_ESI, REG_EAX);
        } else {
            /*16-bit IDIV: 64-bit signed division prevents host SIGFPE on 0x80000000 / -1*/
            host_x86_MOVSXD_REG_REG(block, REG_RAX, REG_EAX);
            host_x86_MOVSXD_REG_REG(block, REG_RCX, REG_ECX);
            host_x86_CQO(block);
            host_x86_IDIV64_REG(block, REG_RCX);
            host_x86_MOV64_REG_REG(block, REG_RSI, REG_RAX);
            host_x86_SHL64_IMM(block, REG_RSI, 48);
            host_x86_SAR64_IMM(block, REG_RSI, 48);
            host_x86_CMP64_REG_REG(block, REG_RAX, REG_RSI);
            de_jmps[nr_de++] = host_x86_JNZ_long(block);
            host_x86_AND32_REG_IMM(block, REG_EAX, 0xffffu);
            host_x86_SHL32_IMM(block, REG_EDX, 16);
            host_x86_OR32_REG_REG(block, REG_EAX, REG_EDX);
            host_x86_MOV32_REG_REG(block, REG_ESI, REG_EAX);
        }
    } else {
        /*32-bit DIV / IDIV*/
        div_load_saved32(block, REG_ECX, src_reg_c);
        host_x86_TEST32_REG(block, REG_ECX, REG_ECX);
        de_jmps[nr_de++] = host_x86_JZ_long(block);
        div_load_saved32(block, REG_EAX, src_reg_a);
        div_load_saved32(block, REG_EDX, src_reg_b);

        if (!is_signed) {
            host_x86_CMP32_REG_REG(block, REG_EDX, REG_ECX);
            de_jmps[nr_de++] = host_x86_JNB_long(block);
            host_x86_DIV32_REG(block, REG_ECX);
            host_x86_MOV32_ABS_REG(block, &codegen_x86_64_div_rem, REG_EDX);
            host_x86_MOV32_REG_REG(block, REG_ESI, REG_EAX);
        } else {
            uint8_t *not_min64;

            host_x86_MOV32_REG_REG(block, REG_EAX, REG_EAX); /*zero-extend EAX -> RAX*/
            host_x86_SHL64_IMM(block, REG_RDX, 32);
            host_x86_OR64_REG_REG(block, REG_RAX, REG_RDX);
            host_x86_MOVSXD_REG_REG(block, REG_RCX, REG_ECX);
            host_x86_MOV64_REG_IMM(block, REG_RSI, 0x8000000000000000ULL);
            host_x86_CMP64_REG_REG(block, REG_RAX, REG_RSI);
            not_min64 = host_x86_JNZ_short(block);
            host_x86_CMP64_REG_IMM(block, REG_RCX, (uint32_t) -1);
            de_jmps[nr_de++] = host_x86_JZ_long(block);
            *not_min64 = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) not_min64) - 1;
            host_x86_CQO(block);
            host_x86_IDIV64_REG(block, REG_RCX);
            host_x86_MOVSXD_REG_REG(block, REG_RSI, REG_EAX);
            host_x86_CMP64_REG_REG(block, REG_RAX, REG_RSI);
            de_jmps[nr_de++] = host_x86_JNZ_long(block);
            host_x86_MOV32_ABS_REG(block, &codegen_x86_64_div_rem, REG_EDX);
            host_x86_MOV32_REG_REG(block, REG_ESI, REG_EAX);
        }
    }

    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);
    host_x86_MOV32_REG_REG(block, dest_reg, REG_ESI);
    uop->p = host_x86_JMP_long(block);

    for (int i = 0; i < nr_de; i++)
        *de_jmps[i] = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - ((uintptr_t) de_jmps[i] + 4));
    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);

    return 0;
}

static int
codegen_CMOVNZ(codeblock_t *block, uop_t *uop)
{
    const int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    const int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    int       src_reg_b = HOST_REG_GET(uop->src_reg_b_real);
    const int cond_reg  = HOST_REG_GET(uop->src_reg_c_real);
    const int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);

    if (REG_IS_L(dest_size)) {
        if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
            host_x86_TEST32_REG(block, cond_reg, cond_reg);
            host_x86_CMOVcc32_REG_REG(block, UOP_CC_Z, dest_reg, src_reg_a);
        } else {
            if (dest_reg != src_reg_a)
                host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
            if (dest_reg != src_reg_b) {
                host_x86_TEST32_REG(block, cond_reg, cond_reg);
                host_x86_CMOVcc32_REG_REG(block, UOP_CC_NZ, dest_reg, src_reg_b);
            }
        }
    } else if (REG_IS_W(dest_size)) {
        if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
            host_x86_MOV16_REG_REG(block, REG_ECX, src_reg_b);
            src_reg_b = REG_ECX;
        }
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        if (dest_reg != src_reg_b) {
            host_x86_TEST32_REG(block, cond_reg, cond_reg);
            host_x86_CMOVcc16_REG_REG(block, UOP_CC_NZ, dest_reg, src_reg_b);
        }
    } else if (REG_IS_B(dest_size)) {
        uint8_t *skip;

        if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
            host_x86_MOVZX_REG_32_8(block, REG_ECX, src_reg_b);
            src_reg_b = REG_ECX;
        }
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        if (dest_reg != src_reg_b) {
            codegen_alloc(block, 16);
            host_x86_TEST32_REG(block, cond_reg, cond_reg);
            skip = host_x86_JZ_short(block);
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_b);
            *skip = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) skip) - 1;
        }
    } else if (REG_IS_D(dest_size) || REG_IS_Q(dest_size)) {
        uint8_t *skip;

        if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
            host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
            src_reg_b = REG_XMM_TEMP;
        }
        if (dest_reg != src_reg_a)
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
        if (dest_reg != src_reg_b) {
            codegen_alloc(block, 16);
            host_x86_TEST32_REG(block, cond_reg, cond_reg);
            skip = host_x86_JZ_short(block);
            host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_b);
            *skip = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) skip) - 1;
        }
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("CMOVNZ %02x\n", uop->dest_reg_a_real);
#    endif
    return 0;
}

static int
codegen_mmx_var_shift(codeblock_t *block, uop_t *uop, void (*shift_fn)(codeblock_t *, int, int))
{
    const int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    const int src_reg_a = HOST_REG_GET(uop->src_reg_a_real);
    const int src_reg_b = HOST_REG_GET(uop->src_reg_b_real);

    /*Zero-extend low 64-bit shift count into XMM0 so upper 64 bits never corrupt SSE2 shift.*/
    host_x86_MOVQ_XREG_XREG(block, REG_XMM_TEMP, src_reg_b);
    if (dest_reg != src_reg_a)
        host_x86_MOVQ_XREG_XREG(block, dest_reg, src_reg_a);
    shift_fn(block, dest_reg, REG_XMM_TEMP);
    return 0;
}
static int codegen_PSRLW(codeblock_t *block, uop_t *uop) { return codegen_mmx_var_shift(block, uop, host_x86_PSRLW_XREG_XREG); }
static int codegen_PSRLD(codeblock_t *block, uop_t *uop) { return codegen_mmx_var_shift(block, uop, host_x86_PSRLD_XREG_XREG); }
static int codegen_PSRLQ(codeblock_t *block, uop_t *uop) { return codegen_mmx_var_shift(block, uop, host_x86_PSRLQ_XREG_XREG); }
static int codegen_PSRAW(codeblock_t *block, uop_t *uop) { return codegen_mmx_var_shift(block, uop, host_x86_PSRAW_XREG_XREG); }
static int codegen_PSRAD(codeblock_t *block, uop_t *uop) { return codegen_mmx_var_shift(block, uop, host_x86_PSRAD_XREG_XREG); }
static int codegen_PSLLW(codeblock_t *block, uop_t *uop) { return codegen_mmx_var_shift(block, uop, host_x86_PSLLW_XREG_XREG); }
static int codegen_PSLLD(codeblock_t *block, uop_t *uop) { return codegen_mmx_var_shift(block, uop, host_x86_PSLLD_XREG_XREG); }
static int codegen_PSLLQ(codeblock_t *block, uop_t *uop) { return codegen_mmx_var_shift(block, uop, host_x86_PSLLQ_XREG_XREG); }

static int
codegen_FRNDINT(codeblock_t *block, uop_t *uop)
{
    const int dest_reg = HOST_REG_GET(uop->dest_reg_a_real);
    const int src_reg  = HOST_REG_GET(uop->src_reg_a_real);

    if (uop->imm_data) {
        /*Block guarantees RC == nearest (0): single SSE4.1 ROUNDSD.*/
        host_x86_ROUNDSD_XREG_XREG_IMM(block, dest_reg, src_reg, 0x08);
    } else {
        uint8_t *j_not0, *j_not3, *j_not1;
        uint8_t *j_done[3];

        codegen_alloc(block, 96);
        host_x86_MOV32_REG_ABS(block, REG_ECX, &cpu_state.new_fp_control);
        host_x86_AND32_REG_IMM(block, REG_ECX, 0x6000);
        j_not0 = host_x86_JNZ_short(block);
        host_x86_ROUNDSD_XREG_XREG_IMM(block, dest_reg, src_reg, 0x08); /*nearest*/
        j_done[0] = (uint8_t *) host_x86_JMP_long(block);

        *j_not0 = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) j_not0) - 1;
        host_x86_CMP32_REG_IMM(block, REG_ECX, 0x6000);
        j_not3 = host_x86_JNZ_short(block);
        host_x86_ROUNDSD_XREG_XREG_IMM(block, dest_reg, src_reg, 0x0b); /*trunc*/
        j_done[1] = (uint8_t *) host_x86_JMP_long(block);

        *j_not3 = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) j_not3) - 1;
        host_x86_CMP32_REG_IMM(block, REG_ECX, 0x2000);
        j_not1 = host_x86_JNZ_short(block);
        host_x86_ROUNDSD_XREG_XREG_IMM(block, dest_reg, src_reg, 0x09); /*floor*/
        j_done[2] = (uint8_t *) host_x86_JMP_long(block);

        *j_not1 = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) j_not1) - 1;
        host_x86_ROUNDSD_XREG_XREG_IMM(block, dest_reg, src_reg, 0x0a); /*ceil*/

        for (int i = 0; i < 3; i++)
            *(uint32_t *) j_done[i] = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - ((uintptr_t) j_done[i] + 4));
    }
    return 0;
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

    /*dest == src_b: moving src_a into dest first would clobber src_b; the
      operation commutes, so take the sources the other way round*/
    if ((dest_reg == src_reg_b) && (dest_reg != src_reg_a)) {
        int t     = src_reg_a;
        src_reg_a = src_reg_b;
        src_reg_b = t;
    }

    if (REG_IS_Q(dest_size) && REG_IS_Q(src_size_a) && REG_IS_Q(src_size_b) && uop->dest_reg_a_real == uop->src_reg_a_real) {
        host_x86_PXOR_XREG_XREG(block, dest_reg, src_reg_b);
    } else if (REG_IS_L(dest_size) && REG_IS_L(src_size_a) && REG_IS_L(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV32_REG_REG(block, dest_reg, src_reg_a);
        host_x86_XOR32_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size_a) && REG_IS_W(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV16_REG_REG(block, dest_reg, src_reg_a);
        host_x86_XOR16_REG_REG(block, dest_reg, src_reg_b);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size_a) && REG_IS_B(src_size_b)) {
        if (dest_reg != src_reg_a)
            host_x86_MOV8_REG_REG(block, dest_reg, src_reg_a);
        host_x86_XOR8_REG_REG(block, dest_reg, src_reg_b);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("XOR %02x %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real, uop->src_reg_b_real);
#    endif
    return 0;
}
static int
codegen_XOR_IMM(codeblock_t *block, uop_t *uop)
{
    int dest_reg  = HOST_REG_GET(uop->dest_reg_a_real);
    int dest_size = IREG_GET_SIZE(uop->dest_reg_a_real);
    int src_size  = IREG_GET_SIZE(uop->src_reg_a_real);

    if (REG_IS_L(dest_size) && REG_IS_L(src_size)) {
        host_x86_XOR32_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_W(dest_size) && REG_IS_W(src_size)) {
        host_x86_XOR16_REG_IMM(block, dest_reg, uop->imm_data);
    } else if (REG_IS_B(dest_size) && REG_IS_B(src_size)) {
        host_x86_XOR8_REG_IMM(block, dest_reg, uop->imm_data);
    }
#    ifdef RECOMPILER_DEBUG
    else
        fatal("XOR_IMM %02x %02x\n", uop->dest_reg_a_real, uop->src_reg_a_real);
#    endif
    return 0;
}

const uOpFn uop_handlers[UOP_MAX] = {
    [UOP_CALL_FUNC & UOP_MASK] = codegen_CALL_FUNC,
    [UOP_CALL_FUNC_ORDERED &
        UOP_MASK]
    = codegen_CALL_FUNC_ORDERED,
    [UOP_CALL_FUNC_RESULT_ORDERED &
        UOP_MASK]
    = codegen_CALL_FUNC_RESULT_ORDERED,
    [UOP_CALL_REP_STRING &
        UOP_MASK]
    = codegen_CALL_REP_STRING,
    [UOP_SMI_EXIT_IMM &
        UOP_MASK]
    = codegen_SMI_EXIT_IMM,
    [UOP_SMI_EXIT &
        UOP_MASK]
    = codegen_SMI_EXIT_IMM,
    [UOP_CALL_FUNC_RESULT &
        UOP_MASK]
    = codegen_CALL_FUNC_RESULT,
    [UOP_CALL_INSTRUCTION_FUNC &
        UOP_MASK]
    = codegen_CALL_INSTRUCTION_FUNC,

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
    [UOP_MOV_REG_PTR &
        UOP_MASK]
    = codegen_MOV_REG_PTR,
    [UOP_LOAD_PTR_IDX & UOP_MASK]  = codegen_LOAD_PTR_IDX,
    [UOP_STORE_PTR_IDX & UOP_MASK] = codegen_STORE_PTR_IDX,
    [UOP_STORE_PTR_REG & UOP_MASK] = codegen_STORE_PTR_REG,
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
    [UOP_LEA &
        UOP_MASK]
    = codegen_LEA,
    [UOP_AND &
        UOP_MASK]
    = codegen_AND,
    [UOP_ANDN &
        UOP_MASK]
    = codegen_ANDN,
    [UOP_AND_IMM &
        UOP_MASK]
    = codegen_AND_IMM,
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
    [UOP_CMP_IMM_JNZ_DEST_COLD &
        UOP_MASK]
    = codegen_CMP_IMM_JNZ_DEST,
    [UOP_TEST_IMM_JZ_DEST_COLD &
        UOP_MASK]
    = codegen_TEST_IMM_JZ_DEST,
    [UOP_TEST_IMM_JNZ_DEST_COLD &
        UOP_MASK]
    = codegen_TEST_IMM_JNZ_DEST,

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
    [UOP_CMP_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_CMP_IMM_JCC_DEST,
    [UOP_TEST_REG_JCC_DEST &
        UOP_MASK]
    = codegen_TEST_REG_JCC_DEST,
    [UOP_TEST_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_TEST_IMM_JCC_DEST,
    [UOP_ADD_JCC_DEST &
        UOP_MASK]
    = codegen_ADD_JCC_DEST,
    [UOP_SUB_JCC_DEST &
        UOP_MASK]
    = codegen_SUB_JCC_DEST,
    [UOP_AND_JCC_DEST &
        UOP_MASK]
    = codegen_AND_JCC_DEST,
    [UOP_OR_JCC_DEST &
        UOP_MASK]
    = codegen_OR_JCC_DEST,
    [UOP_XOR_JCC_DEST &
        UOP_MASK]
    = codegen_XOR_JCC_DEST,
    [UOP_ADD_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_ADD_IMM_JCC_DEST,
    [UOP_SUB_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_SUB_IMM_JCC_DEST,
    [UOP_AND_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_AND_IMM_JCC_DEST,
    [UOP_OR_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_OR_IMM_JCC_DEST,
    [UOP_XOR_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_XOR_IMM_JCC_DEST,
    [UOP_SHL_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_SHL_IMM_JCC_DEST,
    [UOP_SHR_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_SHR_IMM_JCC_DEST,
    [UOP_SAR_IMM_JCC_DEST &
        UOP_MASK]
    = codegen_SAR_IMM_JCC_DEST,
    [UOP_CMN_JCC_DEST &
        UOP_MASK]
    = codegen_CMN_JCC_DEST,
    [UOP_CMN_SET &
        UOP_MASK]
    = codegen_CMN_SET,
    [UOP_CMP_JBE_DEST_COLD &
        UOP_MASK]
    = codegen_CMP_JBE_DEST,
    [UOP_SHLD_IMM &
        UOP_MASK]
    = codegen_SHLD_IMM,
    [UOP_SHRD_IMM &
        UOP_MASK]
    = codegen_SHRD_IMM,
    [UOP_SHLD &
        UOP_MASK]
    = codegen_SHLD,
    [UOP_SHRD &
        UOP_MASK]
    = codegen_SHRD,
    [UOP_DIV_JOK_DEST_COLD &
        UOP_MASK]
    = codegen_DIV_JOK_DEST_COLD,
    [UOP_CMOVNZ &
        UOP_MASK]
    = codegen_CMOVNZ,
    [UOP_PSRLW & UOP_MASK]   = codegen_PSRLW,
    [UOP_PSRLD & UOP_MASK]   = codegen_PSRLD,
    [UOP_PSRLQ & UOP_MASK]   = codegen_PSRLQ,
    [UOP_PSRAW & UOP_MASK]   = codegen_PSRAW,
    [UOP_PSRAD & UOP_MASK]   = codegen_PSRAD,
    [UOP_PSLLW & UOP_MASK]   = codegen_PSLLW,
    [UOP_PSLLD & UOP_MASK]   = codegen_PSLLD,
    [UOP_PSLLQ & UOP_MASK]   = codegen_PSLLQ,
    [UOP_FRNDINT & UOP_MASK] = codegen_FRNDINT,
    [UOP_CMP_IMM_SET &
        UOP_MASK]
    = codegen_CMP_IMM_SET,
    [UOP_TEST_REG_SET &
        UOP_MASK]
    = codegen_TEST_REG_SET,
    [UOP_TEST_IMM_SET &
        UOP_MASK]
    = codegen_TEST_IMM_SET,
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
    [UOP_FP_CONTROL_SET &
        UOP_MASK]
    = codegen_FP_CONTROL_SET,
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
    [UOP_FDIV_JSLOW_DEST &
        UOP_MASK]
    = codegen_FDIV_JSLOW_DEST,
    [UOP_FDIV_FLAGS_JSLOW_DEST &
        UOP_MASK]
    = codegen_FDIV_FLAGS_JSLOW_DEST,
    [UOP_FDIV_FLAGS_JOK_DEST_COLD &
        UOP_MASK]
    = codegen_FDIV_FLAGS_JOK_DEST_COLD,
    [UOP_REBUILD_C_JOK_DEST_COLD &
        UOP_MASK]
    = codegen_REBUILD_C_JOK_DEST_COLD,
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
    [UOP_PF2IW &
        UOP_MASK]
    = codegen_PF2IW,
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
    [UOP_PFRSQRT &
        UOP_MASK]
    = codegen_PFRSQRT,
    [UOP_PFSUB &
        UOP_MASK]
    = codegen_PFSUB,
    [UOP_PI2FD &
        UOP_MASK]
    = codegen_PI2FD,
    [UOP_PI2FW &
        UOP_MASK]
    = codegen_PI2FW,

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
    host_x86_MOV8_REG_ABS(block, host_reg, p);
}
void
codegen_direct_read_16(codeblock_t *block, int host_reg, void *p)
{
    host_x86_MOV16_REG_ABS(block, host_reg, p);
}
void
codegen_direct_read_32(codeblock_t *block, int host_reg, void *p)
{
    host_x86_MOV32_REG_ABS(block, host_reg, p);
}
void
codegen_direct_read_64(codeblock_t *block, int host_reg, void *p)
{
    host_x86_MOVQ_XREG_ABS(block, host_reg, p);
}
void
codegen_direct_read_pointer(codeblock_t *block, int host_reg, void *p)
{
    host_x86_MOV64_REG_ABS(block, host_reg, p);
}
void
codegen_direct_read_double(codeblock_t *block, int host_reg, void *p)
{
    host_x86_MOVQ_XREG_ABS(block, host_reg, p);
}
void
codegen_direct_read_st_8(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    int offset = (uintptr_t) base - (((uintptr_t) &cpu_state) + 128);

    host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSP, IREG_TOP_diff_stack_offset);
    host_x86_ADD32_REG_IMM(block, REG_ECX, reg_idx);
    host_x86_AND32_REG_IMM(block, REG_ECX, 7);
    host_x86_MOV8_REG_ABS_REG_REG_SHIFT(block, host_reg, offset, REG_RBP, REG_ECX, 0);
}
void
codegen_direct_read_st_64(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    int offset = (uintptr_t) base - (((uintptr_t) &cpu_state) + 128);

    host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSP, IREG_TOP_diff_stack_offset);
    host_x86_ADD32_REG_IMM(block, REG_ECX, reg_idx);
    host_x86_AND32_REG_IMM(block, REG_ECX, 7);
    host_x86_MOVQ_XREG_ABS_REG_REG_SHIFT(block, host_reg, offset, REG_RBP, REG_ECX, 3);
}
void
codegen_direct_read_st_double(codeblock_t *block, int host_reg, void *base, int reg_idx)
{
    int offset = (uintptr_t) base - (((uintptr_t) &cpu_state) + 128);

    host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSP, IREG_TOP_diff_stack_offset);
    host_x86_ADD32_REG_IMM(block, REG_ECX, reg_idx);
    host_x86_AND32_REG_IMM(block, REG_ECX, 7);
    host_x86_MOVQ_XREG_ABS_REG_REG_SHIFT(block, host_reg, offset, REG_RBP, REG_ECX, 3);
}

void
codegen_direct_write_8(codeblock_t *block, void *p, int host_reg)
{
    host_x86_MOV8_ABS_REG(block, p, host_reg);
}
void
codegen_direct_write_16(codeblock_t *block, void *p, int host_reg)
{
    host_x86_MOV16_ABS_REG(block, p, host_reg);
}
void
codegen_direct_write_32(codeblock_t *block, void *p, int host_reg)
{
    host_x86_MOV32_ABS_REG(block, p, host_reg);
}
void
codegen_direct_write_32_zext(codeblock_t *block, void *p, int host_reg, int copy_size)
{
    if (copy_size == 1) {
        host_x86_MOVZX_REG_32_16(block, REG_ECX, host_reg);
        host_x86_MOV32_ABS_REG(block, p, REG_ECX);
    } else if (copy_size == 2) {
        host_x86_MOVZX_REG_32_8(block, REG_ECX, host_reg);
        host_x86_MOV32_ABS_REG(block, p, REG_ECX);
    } else if (copy_size == 3) {
        host_x86_MOVZX_REG_32_8(block, REG_ECX, host_reg | 4);
        host_x86_MOV32_ABS_REG(block, p, REG_ECX);
    } else {
        host_x86_MOV32_ABS_REG(block, p, host_reg);
    }
}
void
codegen_direct_write_64(codeblock_t *block, void *p, int host_reg)
{
    host_x86_MOVQ_ABS_XREG(block, p, host_reg);
}
void
codegen_direct_write_pointer(codeblock_t *block, void *p, int host_reg)
{
    host_x86_MOV64_ABS_REG(block, p, host_reg);
}
void
codegen_direct_write_double(codeblock_t *block, void *p, int host_reg)
{
    host_x86_MOVQ_ABS_XREG(block, p, host_reg);
}
void
codegen_direct_write_st_8(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    int offset = (uintptr_t) base - (((uintptr_t) &cpu_state) + 128);

    host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSP, IREG_TOP_diff_stack_offset);
    host_x86_ADD32_REG_IMM(block, REG_ECX, reg_idx);
    host_x86_AND32_REG_IMM(block, REG_ECX, 7);
    host_x86_MOV8_ABS_REG_REG_SHIFT_REG(block, offset, REG_RBP, REG_ECX, 0, host_reg);
}
void
codegen_direct_write_st_64(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    int offset = (uintptr_t) base - (((uintptr_t) &cpu_state) + 128);

    host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSP, IREG_TOP_diff_stack_offset);
    host_x86_ADD32_REG_IMM(block, REG_ECX, reg_idx);
    host_x86_AND32_REG_IMM(block, REG_ECX, 7);
    host_x86_MOVQ_ABS_REG_REG_SHIFT_XREG(block, offset, REG_RBP, REG_ECX, 3, host_reg);
}
void
codegen_direct_write_st_double(codeblock_t *block, void *base, int reg_idx, int host_reg)
{
    int offset = (uintptr_t) base - (((uintptr_t) &cpu_state) + 128);

    host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSP, IREG_TOP_diff_stack_offset);
    host_x86_ADD32_REG_IMM(block, REG_ECX, reg_idx);
    host_x86_AND32_REG_IMM(block, REG_ECX, 7);
    host_x86_MOVQ_ABS_REG_REG_SHIFT_XREG(block, offset, REG_RBP, REG_ECX, 3, host_reg);
}

void
codegen_direct_write_ptr(codeblock_t *block, void *p, int host_reg)
{
    host_x86_MOV64_ABS_REG(block, p, host_reg);
}

void
codegen_direct_read_16_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_x86_MOV16_REG_BASE_OFFSET(block, host_reg, REG_ESP, stack_offset);
}
void
codegen_direct_read_32_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_x86_MOV32_REG_BASE_OFFSET(block, host_reg, REG_RSP, stack_offset);
}
void
codegen_direct_read_64_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_x86_MOVQ_XREG_BASE_OFFSET(block, host_reg, REG_RSP, stack_offset);
}
void
codegen_direct_read_pointer_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_x86_MOV64_REG_BASE_OFFSET(block, host_reg, REG_RSP, stack_offset);
}
void
codegen_direct_read_double_stack(codeblock_t *block, int host_reg, int stack_offset)
{
    host_x86_MOVQ_XREG_BASE_OFFSET(block, host_reg, REG_RSP, stack_offset);
}

void
codegen_direct_write_32_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_x86_MOV32_BASE_OFFSET_REG(block, REG_RSP, stack_offset, host_reg);
}
void
codegen_direct_write_64_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_x86_MOVQ_BASE_OFFSET_XREG(block, REG_RSP, stack_offset, host_reg);
}
void
codegen_direct_write_pointer_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_x86_MOV64_BASE_OFFSET_REG(block, REG_RSP, stack_offset, host_reg);
}
void
codegen_direct_write_double_stack(codeblock_t *block, int stack_offset, int host_reg)
{
    host_x86_MOVQ_BASE_OFFSET_XREG(block, REG_RSP, stack_offset, host_reg);
}

void
codegen_set_jump_dest(UNUSED(codeblock_t *block), void *p)
{
    *(uint32_t *) p = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) p + 4);
}

void
codegen_direct_write_8_imm(codeblock_t *block, void *p, uint8_t imm_data)
{
    host_x86_MOV8_ABS_IMM(block, p, imm_data);
}
void
codegen_direct_write_16_imm(codeblock_t *block, void *p, uint16_t imm_data)
{
    host_x86_MOV16_ABS_IMM(block, p, imm_data);
}
void
codegen_direct_write_32_imm(codeblock_t *block, void *p, uint32_t imm_data)
{
    host_x86_MOV32_ABS_IMM(block, p, imm_data);
}
void
codegen_direct_write_32_imm_stack(codeblock_t *block, int stack_offset, uint32_t imm_data)
{
    host_x86_MOV32_BASE_OFFSET_IMM(block, REG_ESP, stack_offset, imm_data);
}

#endif
