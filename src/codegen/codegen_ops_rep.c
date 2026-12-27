#include <stdint.h>
#include <string.h>
#if defined __amd64__ || defined _M_X64
#    include <emmintrin.h>
#endif
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>

#include "x86.h"
#include "x86_flags.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "386_common.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_rep.h"

/*do_mmut_r*() and do_mmut_w*() of an element inside a run (rep_run_room()):
  the segment bases are known not to be 0xffffffff, and pg is CR0.PG, which
  no element can change. Like them, they leave the entry used in hit and
  its virtual page in hit_page, and MMUT_UNWALKED in a64[0] when they used
  an entry.*/
#define REP_MMUT(pg, lookup, hit, hit_page, lin, a64, num, write)           \
    do {                                                                    \
        const uint32_t lin_ = (lin);                                        \
        uintptr_t      e_;                                                  \
                                                                            \
        (hit) = (uintptr_t) LOOKUP_INV;                                     \
        if ((pg) || cpu_dr_armed) {                                         \
            e_ = *(volatile uintptr_t *) &(lookup)[lin_ >> 12];             \
            if ((e_ == (uintptr_t) LOOKUP_INV) || (lin_ & ((num) - 1)))     \
                do_mmutranslate(lin_, a64, num, write);                     \
            else {                                                          \
                (hit)      = e_;                                            \
                (hit_page) = lin_ >> 12;                                    \
                (a64)[0]   = MMUT_UNWALKED;                                 \
            }                                                               \
        }                                                                   \
    } while (0)

/*One element of each REP MOVS/STOS form, written as the loop body of the
  interpreter's REP handlers in x86_ops_rep_dyn.h, for the loops below.
  Inside a run (run non-zero) the segment checks are known to pass and are
  left out. Returns non-zero if the element faulted.*/
#define REP_ELEM_OPS(size, SRC_REG, DEST_REG)                                                  \
    static __attribute__((always_inline)) __inline int                                          \
    rep_movsb_##size(x86seg *seg, int run, int pg)                                              \
    {                                                                                           \
        addr64 = addr64_2 = 0x00000000;                                                         \
        do {                                                                                    \
            uint8_t temp;                                                                       \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_READ_REP(seg);                                                        \
                CHECK_READ_REP(seg, SRC_REG, SRC_REG);                                          \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, readlookup2, mmut_hit_r, mmut_hit_r_page, seg->base + SRC_REG, &addr64, 1, 0);                  \
            } else {                                                                            \
                do_mmut_rb(seg->base, SRC_REG, &addr64);                                        \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                         \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, writelookup2, mmut_hit_w, mmut_hit_w_page, es + DEST_REG, &addr64_2, 1, 1);                     \
            } else {                                                                            \
                do_mmut_wb(es, DEST_REG, &addr64_2);                                            \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            temp = readmemb_n(seg->base, SRC_REG, addr64);                                      \
            writememb_n(es, DEST_REG, addr64_2, temp);                                          \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
    static __attribute__((always_inline)) __inline int                                          \
    rep_movsw_##size(x86seg *seg, int run, int pg)                                              \
    {                                                                                           \
        addr64a[0] = addr64a[1] = 0x00000000;                                                   \
        addr64a_2[0] = addr64a_2[1] = 0x00000000;                                               \
        do {                                                                                    \
            uint16_t temp;                                                                      \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_READ_REP(seg);                                                        \
                CHECK_READ_REP(seg, SRC_REG, SRC_REG + 1UL);                                    \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, readlookup2, mmut_hit_r, mmut_hit_r_page, seg->base + SRC_REG, addr64a, 2, 0);                  \
            } else {                                                                            \
                do_mmut_rw(seg->base, SRC_REG, addr64a);                                        \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                   \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, writelookup2, mmut_hit_w, mmut_hit_w_page, es + DEST_REG, addr64a_2, 2, 1);                     \
            } else {                                                                            \
                do_mmut_ww(es, DEST_REG, addr64a_2);                                            \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            temp = readmemw_n(seg->base, SRC_REG, addr64a);                                     \
            writememw_n(es, DEST_REG, addr64a_2, temp);                                         \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
    static __attribute__((always_inline)) __inline int                                          \
    rep_movsl_##size(x86seg *seg, int run, int pg)                                              \
    {                                                                                           \
        addr64a[0] = addr64a[1] = addr64a[2] = addr64a[3] = 0x00000000;                        \
        addr64a_2[0] = addr64a_2[1] = addr64a_2[2] = addr64a_2[3] = 0x00000000;                \
        do {                                                                                    \
            uint32_t temp;                                                                      \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_READ_REP(seg);                                                        \
                CHECK_READ_REP(seg, SRC_REG, SRC_REG + 3UL);                                    \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, readlookup2, mmut_hit_r, mmut_hit_r_page, seg->base + SRC_REG, addr64a, 4, 0);                  \
            } else {                                                                            \
                do_mmut_rl(seg->base, SRC_REG, addr64a);                                        \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                   \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, writelookup2, mmut_hit_w, mmut_hit_w_page, es + DEST_REG, addr64a_2, 4, 1);                     \
            } else {                                                                            \
                do_mmut_wl(es, DEST_REG, addr64a_2);                                            \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            temp = readmeml_n(seg->base, SRC_REG, addr64a);                                     \
            writememl_n(es, DEST_REG, addr64a_2, temp);                                         \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
                                                                                                \
    static __attribute__((always_inline)) __inline int                                          \
    rep_stosb_##size(UNUSED(x86seg *seg), int run, UNUSED(int pg))                              \
    {                                                                                           \
        do {                                                                                    \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                         \
            }                                                                                   \
            writememb(es, DEST_REG, AL);                                                        \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
    static __attribute__((always_inline)) __inline int                                          \
    rep_stosw_##size(UNUSED(x86seg *seg), int run, UNUSED(int pg))                              \
    {                                                                                           \
        do {                                                                                    \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                   \
            }                                                                                   \
            writememw(es, DEST_REG, AX);                                                        \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
    static __attribute__((always_inline)) __inline int                                          \
    rep_stosl_##size(UNUSED(x86seg *seg), int run, UNUSED(int pg))                              \
    {                                                                                           \
        do {                                                                                    \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                   \
            }                                                                                   \
            writememl(es, DEST_REG, EAX);                                                       \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }

REP_ELEM_OPS(a16, SI, DI)
REP_ELEM_OPS(a32, ESI, EDI)

/*Whether the routine would copy the element at the given offsets itself:
  aligned, with direct lookups for its pages*/
static __inline int
rep_direct(x86seg *seg, int is_stos, int shift, uint32_t src, uint32_t dst)
{
    uint32_t dst_lin = es + dst;

    if ((dst_lin & ((1 << shift) - 1)) || (writelookup2[dst_lin >> 12] == (uintptr_t) LOOKUP_INV))
        return 0;
    if (!is_stos) {
        uint32_t src_lin = seg->base + src;

        if ((src_lin & ((1 << shift) - 1)) || (readlookup2[src_lin >> 12] == (uintptr_t) LOOKUP_INV))
            return 0;
    }
    return 1;
}

/*How many elements, from the one at offset off of segment s and stepping
  down if down is set, pass the limit checks of CHECK_READ_REP and
  CHECK_WRITE_REP and neither cross a page nor wrap the offset past mask; 0
  if the first one does not. The sums are 64-bit, so the last byte of an
  element at the top of the offset space keeps its carry.*/
static __inline uint32_t
rep_room(const x86seg *s, uint32_t off, uint32_t mask, int shift, int down)
{
    const uint32_t size = 1 << shift;
    const uint64_t last = (uint64_t) off + size - 1;
    const uint32_t pos  = (s->base + off) & 0xfff;
    uint64_t       lim;
    uint64_t       page;

    if ((last > mask) || (off < s->limit_low) || (last > s->limit_high) || ((pos + size - 1) > 0xfff))
        return 0;
    if (down) {
        lim  = ((uint64_t) off - s->limit_low) >> shift;
        page = pos >> shift;
    } else {
        lim  = (((s->limit_high < mask) ? (uint64_t) s->limit_high : (uint64_t) mask) - last) >> shift;
        page = (0xfff - (pos + size - 1)) >> shift;
    }
    return (uint32_t) (((lim < page) ? lim : page) + 1);
}

/*The number of elements from the current ones that run with the checks of
  the element left out: those that stay inside both segment limits and one
  page of each side, without wrapping an offset, up to the count; 0 when a
  check that does not depend on the offset fails, a debug register is armed
  or the count is 0, for the element to run its checks itself. No element
  changes a segment, CR0 or EFLAGS.VM, so the checks hold for the run.*/
static __inline uint32_t
rep_run_room(x86seg *seg, int is_stos, int shift, uint32_t mask, uint32_t cnt, uint32_t src, uint32_t dst)
{
    const int    down = !!(cpu_state.flags & D_FLAG);
    const x86seg *s_es = &cpu_state.seg_es;
    const int    np    = (msw & 1) && !(cpu_state.eflags & VM_FLAG);
    uint32_t     n     = cnt;
    uint32_t     room;

    if (!n || cpu_dr_armed)
        return 0;
    if ((s_es->base == 0xffffffff) || SEG_NOT_WRITABLE(s_es) || (np && !(s_es->access & 0x80)))
        return 0;
    room = rep_room(s_es, dst, mask, shift, down);
    if (room < n)
        n = room;
    if (!is_stos) {
        if ((seg->base == 0xffffffff) || (np && !(seg->access & 0x80)))
            return 0;
        room = rep_room(seg, src, mask, shift, down);
        if (room < n)
            n = room;
    }
    return n;
}

/*REP MOVSD elements of a page-run, from the one at offsets src and dst, that
  go to a device whose mapping takes runs of dword writes (write_l_run): the
  device takes up to n of them in one call, and the number it took is
  returned (0 when the destination is not such a device). The element before
  translated the destination page, and nothing the device does writes guest
  memory, so the translation, and the Accessed and Dirty bits it set, hold
  for the rest of the page.*/
static __inline uint32_t
rep_movsl_block(x86seg *seg, uint32_t src, uint32_t dst, uint32_t n)
{
    const uint32_t dst_lin = es + dst;
    const uint32_t src_lin = seg->base + src;
    mem_mapping_t *map;
    uintptr_t      e;
    uint32_t       phys;

    if ((mmut_hit_w != (uintptr_t) LOOKUP_INV) || cpu_state.abrt || high_page || mem_held_num
        || ((dst_lin | src_lin) & 3) || mem_page_lookup(dst_lin >> 12))
        return 0;
    if (cr0 >> 31)
        phys = ((addr64a_2[0] & ~0xfff) | (dst_lin & 0xfff)) & rammask;
    else
        phys = dst_lin & rammask;
    map = write_mapping[phys >> MEM_GRANULARITY_BITS];
    if (!map || !map->write_l || !map->write_l_run)
        return 0;
    e = *(volatile uintptr_t *) &readlookup2[src_lin >> 12];
    if (e == (uintptr_t) LOOKUP_INV)
        return 0;

    return map->write_l_run(phys, (const uint32_t *) (e + (uintptr_t) src_lin), n, map->priv);
}

/*Elements the compiled routine does not copy itself, each one as a pass of
  the interpreter's loop in x86_ops_rep_dyn.h: the element, then the steps of
  the registers, the count and the cycles. Carries on while the count is not
  zero, the cycle count is not below cycles_end, no SMI is pending and the
  next element is also one the routine would not copy, so that a string to a
  page without a direct lookup (video memory, MMIO) does not go back to the
  routine for each element. The elements go in runs (rep_run_room()) whose
  checks are made once; an element no run takes makes its own. Inside a run
  going up, REP MOVSD hands the elements that would follow with no stop
  between them to a device that takes them in one call (rep_movsl_block()),
  all but the last of them, which runs as the others did: the elements on
  each side make the translate steps, so the state after the last one is the
  same. Returns non-zero if an element faulted, with the registers left at
  that element.*/
#define REP_RUN_OP(name, size, CNT_REG, SRC_REG, DEST_REG, is_stos, shift, mask)                   \
    static int rep_run_##name##_##size(x86seg *seg, int32_t cycles_end)                            \
    {                                                                                              \
        const int     elem_cycles = (is_stos) ? (is486 ? 4 : 5) : (is486 ? 3 : 4);                 \
        const int32_t step        = (cpu_state.flags & D_FLAG) ? -(1 << (shift)) : (1 << (shift)); \
        const int     pg          = cr0 >> 31;                                                     \
                                                                                                   \
        for (;;) {                                                                                 \
            const uint32_t run  = rep_run_room(seg, is_stos, shift, mask, CNT_REG, SRC_REG, DEST_REG); \
            uint32_t       left = run ? run : 1;                                                   \
                                                                                                   \
            do {                                                                                   \
                if (rep_##name##_##size(seg, run != 0, pg))                                        \
                    return 1;                                                                      \
                if (!(is_stos))                                                                    \
                    SRC_REG += step;                                                               \
                DEST_REG += step;                                                                  \
                CNT_REG--;                                                                         \
                cycles -= elem_cycles;                                                             \
                if (!CNT_REG || (cycles < cycles_end) || smi_line                                  \
                    || rep_direct(seg, is_stos, shift, SRC_REG, DEST_REG))                         \
                    return 0;                                                                      \
                if (!(is_stos) && ((shift) == 2) && run && (step > 0) && (left > 3)) {             \
                    uint32_t more = (uint32_t) (cycles - cycles_end) / elem_cycles + 1;            \
                                                                                                   \
                    if (more > (left - 1))                                                         \
                        more = left - 1;                                                           \
                    if (more > CNT_REG)                                                            \
                        more = CNT_REG;                                                            \
                    if (more > 2) {                                                                \
                        const uint32_t k = rep_movsl_block(seg, SRC_REG, DEST_REG, more - 1);      \
                                                                                                   \
                        SRC_REG += k << 2;                                                         \
                        DEST_REG += k << 2;                                                        \
                        CNT_REG -= k;                                                              \
                        cycles -= (int) k * elem_cycles;                                           \
                        left -= k;                                                                 \
                    }                                                                              \
                }                                                                                  \
            } while (--left);                                                                      \
        }                                                                                          \
    }

#define REP_RUN_OPS(size, CNT_REG, SRC_REG, DEST_REG, mask)         \
    REP_RUN_OP(movsb, size, CNT_REG, SRC_REG, DEST_REG, 0, 0, mask) \
    REP_RUN_OP(movsw, size, CNT_REG, SRC_REG, DEST_REG, 0, 1, mask) \
    REP_RUN_OP(movsl, size, CNT_REG, SRC_REG, DEST_REG, 0, 2, mask) \
    REP_RUN_OP(stosb, size, CNT_REG, SRC_REG, DEST_REG, 1, 0, mask) \
    REP_RUN_OP(stosw, size, CNT_REG, SRC_REG, DEST_REG, 1, 1, mask) \
    REP_RUN_OP(stosl, size, CNT_REG, SRC_REG, DEST_REG, 1, 2, mask)

REP_RUN_OPS(a16, CX, SI, DI, 0xffff)
REP_RUN_OPS(a32, ECX, ESI, EDI, 0xffffffff)

int (*const codegen_rep_run[2][3][2])(x86seg *seg, int32_t cycles_end) = {
    {
        { rep_run_movsb_a16, rep_run_movsb_a32 },
        { rep_run_movsw_a16, rep_run_movsw_a32 },
        { rep_run_movsl_a16, rep_run_movsl_a32 },
    },
    {
        { rep_run_stosb_a16, rep_run_stosb_a32 },
        { rep_run_stosw_a16, rep_run_stosw_a32 },
        { rep_run_stosl_a16, rep_run_stosl_a32 },
    },
};

#if defined __aarch64__ || defined _M_ARM64 || defined __amd64__ || defined _M_X64
/*The routine runs the whole instruction and leaves the guest registers and
  the cycle count in cpu_state, so they are reloaded after it. The cycle
  figures are the interpreter's, and do not change while compiled blocks
  exist. cpu_state.pc is the next instruction for an SMI raised by the last
  element, which leaves the block there.*/
static uint32_t
rep_string(ir_data_t *ir, int is_stos, int shift, uint32_t op_32, uint32_t op_pc)
{
    int      a32         = (op_32 & 0x200) ? 1 : 0;
    uint32_t seg_offset  = 0;
    uint32_t cycle_limit = (is386 && cpu_use_dynarec) ? 1000 : 100;
    uint32_t elem_cycles = is_stos ? (is486 ? 4 : 5) : (is486 ? 3 : 4);

    /*The AMD-K5 pays 4 or 5 cycles an element by the count's low bit
      (x86_ops_rep_timing.h), which one figure for every element cannot
      give, so its REP op runs in the interpreter*/
    if (is_k5)
        return 0;

    if (!is_stos) {
        seg_offset = (uint32_t) ((uintptr_t) op_ea_seg - (uintptr_t) &cpu_state);
        if (seg_offset > 0xfff)
            return 0;
    }

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    codegen_accumulate_flush(ir);
    uop_CALL_REP_STRING(ir, codegen_rep_rout[is_stos][shift][a32], seg_offset | (cycle_limit << 12) | (elem_cycles << 24));
    uop_MOV_REG_PTR(ir, IREG_ECX, &ECX);
    if (!is_stos)
        uop_MOV_REG_PTR(ir, IREG_ESI, &ESI);
    uop_MOV_REG_PTR(ir, IREG_EDI, &EDI);
    uop_MOV_REG_PTR(ir, IREG_cycles, &cpu_state._cycles);

    return op_pc;
}
#else
static uint32_t
rep_string(UNUSED(ir_data_t *ir), UNUSED(int is_stos), UNUSED(int shift), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    return 0;
}
#endif

uint32_t
ropREP_MOVSB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 0, 0, op_32, op_pc);
}
uint32_t
ropREP_MOVSW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 0, 1, op_32, op_pc);
}
uint32_t
ropREP_MOVSL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 0, 2, op_32, op_pc);
}
uint32_t
ropREP_STOSB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 1, 0, op_32, op_pc);
}
uint32_t
ropREP_STOSW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 1, 1, op_32, op_pc);
}
uint32_t
ropREP_STOSL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 1, 2, op_32, op_pc);
}

#if defined __amd64__ || defined _M_X64
static __inline int
rep_seg_readable(const x86seg *s)
{
    const int np = (msw & 1) && !(cpu_state.eflags & VM_FLAG);

    if ((s->base == 0xffffffff) || (np && !(s->access & 0x80)))
        return 0;
    if (np && (s == &cpu_state.seg_cs) && ((s->access & 0x0a) == 0x08))
        return 0;
    return 1;
}

static __inline uint32_t
rep_budget_elems(int32_t cycles_end, int elem_cyc)
{
    if (cycles < cycles_end)
        return 1;
    return (uint32_t) (cycles - cycles_end) / (uint32_t) elem_cyc + 1u;
}

/*packed arg for REP LODS/SCAS/CMPS helpers:
  bits 0..11:  seg offset in cpu_state (unused for SCAS)
  bits 12..13: shift (0=byte, 1=word, 2=dword)
  bit 14:      a32
  bit 15:      fv (1=REPE, 0=REPNE)*/
static int
codegen_rep_lods_helper(uint32_t arg)
{
    x86seg        *seg        = (x86seg *) ((uint8_t *) &cpu_state + (arg & 0xfff));
    const int      shift      = (arg >> 12) & 3;
    const int      size       = 1 << shift;
    const int      a32        = (arg >> 14) & 1;
    const uint32_t mask       = a32 ? 0xffffffffu : 0xffffu;
    const int      elem_cyc   = is486 ? 4 : 5;
    const int32_t  cycles_end = trap ? (cycles + 1) : (cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100));
    const int      down       = !!(cpu_state.flags & D_FLAG);
    const int32_t  step       = down ? -size : size;
    uint32_t       cnt        = a32 ? ECX : (uint32_t) CX;
    uint32_t       src        = a32 ? ESI : (uint32_t) SI;

    while (cnt > 0) {
        uint32_t  room = (!cpu_dr_armed && rep_seg_readable(seg)) ? rep_room(seg, src, mask, shift, down) : 0;
        uint32_t  lin  = seg->base + src;
        uintptr_t e    = room ? *(volatile uintptr_t *) &readlookup2[lin >> 12] : (uintptr_t) LOOKUP_INV;

        if (room && (e != (uintptr_t) LOOKUP_INV) && !(lin & (uint32_t) (size - 1))) {
            uint32_t n = room;
            uint32_t b = rep_budget_elems(cycles_end, elem_cyc);
            if (n > cnt)
                n = cnt;
            if (n > b)
                n = b;
            {
                const uint32_t last_lin = seg->base + ((src + (uint32_t) ((int64_t) (n - 1) * step)) & mask);
                const uint8_t *p        = (const uint8_t *) (e + (uintptr_t) last_lin);
                if (shift == 0)
                    AL = *p;
                else if (shift == 1)
                    memcpy(&AX, p, 2);
                else
                    memcpy(&EAX, p, 4);
            }
            src = (src + (uint32_t) ((int64_t) n * step)) & mask;
            cnt -= n;
            cycles -= (int32_t) n * elem_cyc;
            if ((cycles < cycles_end) || smi_line)
                break;
        } else {
            if (a32) {
                ESI = src;
                ECX = cnt;
            } else {
                SI = (uint16_t) src;
                CX = (uint16_t) cnt;
            }
            SEG_CHECK_READ_REP(seg);
            CHECK_READ_REP(seg, src, src + (uint32_t) (size - 1));
            if (shift == 0) {
                uint8_t v = readmemb(seg->base, src);
                if (cpu_state.abrt)
                    break;
                AL = v;
            } else if (shift == 1) {
                uint16_t v = readmemw(seg->base, src);
                if (cpu_state.abrt)
                    break;
                AX = v;
            } else {
                uint32_t v = readmeml(seg->base, src);
                if (cpu_state.abrt)
                    break;
                EAX = v;
            }
            src = (src + (uint32_t) step) & mask;
            cnt--;
            cycles -= elem_cyc;
            if ((cycles < cycles_end) || smi_line)
                break;
        }
    }

    if (a32) {
        ESI = src;
        ECX = cnt;
    } else {
        SI = (uint16_t) src;
        CX = (uint16_t) cnt;
    }
    if (cnt > 0) {
        cpu_state.pc = cpu_state.oldpc;
        return 1;
    }
    return cpu_state.abrt || smi_line;
}

static int
codegen_rep_scas_helper(uint32_t arg)
{
    const int      shift      = (arg >> 12) & 3;
    const int      size       = 1 << shift;
    const int      a32        = (arg >> 14) & 1;
    const int      fv         = (arg >> 15) & 1;
    const uint32_t mask       = a32 ? 0xffffffffu : 0xffffu;
    const int      elem_cyc   = is486 ? 5 : 8;
    const int32_t  cycles_end = trap ? (cycles + 1) : (cycles - 1000);
    const int      down       = !!(cpu_state.flags & D_FLAG);
    const int32_t  step       = down ? -size : size;
    uint32_t       cnt        = a32 ? ECX : (uint32_t) CX;
    uint32_t       dst        = a32 ? EDI : (uint32_t) DI;
    int            tempz      = fv;

    while ((cnt > 0) && (tempz == fv)) {
        uint32_t  room = (!cpu_dr_armed && rep_seg_readable(&cpu_state.seg_es))
                             ? rep_room(&cpu_state.seg_es, dst, mask, shift, down)
                             : 0;
        uint32_t  lin  = es + dst;
        uintptr_t e    = room ? *(volatile uintptr_t *) &readlookup2[lin >> 12] : (uintptr_t) LOOKUP_INV;

        if (room && !down && (e != (uintptr_t) LOOKUP_INV) && !(lin & (uint32_t) (size - 1))) {
            uint32_t n = room;
            uint32_t b = rep_budget_elems(cycles_end, elem_cyc);
            if (n > cnt)
                n = cnt;
            if (n > b)
                n = b;

            const uint8_t *base_p = (const uint8_t *) (e + (uintptr_t) lin);
            uint32_t       done   = 0;
            int            stopped = 0;

            if (shift == 0) {
                const uint8_t  needle = AL;
                const __m128i  vn     = _mm_set1_epi8((char) needle);

                while (done + 16u <= n) {
                    const __m128i v  = _mm_loadu_si128((const __m128i *) (base_p + done));
                    const int     eq = _mm_movemask_epi8(_mm_cmpeq_epi8(v, vn));
                    const int     sm = fv ? ((~eq) & 0xffff) : eq;
                    if (sm) {
                        done += (uint32_t) __builtin_ctz((unsigned) sm) + 1u;
                        stopped = 1;
                        break;
                    }
                    done += 16u;
                }
                if (!stopped) {
                    while (done < n) {
                        const uint8_t v = base_p[done++];
                        if ((v == needle) != fv) {
                            stopped = 1;
                            break;
                        }
                    }
                }
                setsub8(needle, base_p[done - 1]);
            } else if (shift == 1) {
                const uint16_t needle = AX;
                const __m128i  vn     = _mm_set1_epi16((short) needle);

                while (done + 8u <= n) {
                    const __m128i v  = _mm_loadu_si128((const __m128i *) (base_p + done * 2u));
                    const int     eq = _mm_movemask_epi8(_mm_cmpeq_epi16(v, vn));
                    const int     sm = fv ? ((~eq) & 0xffff) : eq;
                    if (sm) {
                        done += ((uint32_t) __builtin_ctz((unsigned) sm) >> 1) + 1u;
                        stopped = 1;
                        break;
                    }
                    done += 8u;
                }
                if (!stopped) {
                    while (done < n) {
                        uint16_t v;
                        memcpy(&v, base_p + done * 2u, 2);
                        done++;
                        if ((v == needle) != fv) {
                            stopped = 1;
                            break;
                        }
                    }
                }
                {
                    uint16_t last_v;
                    memcpy(&last_v, base_p + (done - 1) * 2u, 2);
                    setsub16(needle, last_v);
                }
            } else {
                const uint32_t needle = EAX;
                const __m128i  vn     = _mm_set1_epi32((int) needle);

                while (done + 4u <= n) {
                    const __m128i v  = _mm_loadu_si128((const __m128i *) (base_p + done * 4u));
                    const int     eq = _mm_movemask_epi8(_mm_cmpeq_epi32(v, vn));
                    const int     sm = fv ? ((~eq) & 0xffff) : eq;
                    if (sm) {
                        done += ((uint32_t) __builtin_ctz((unsigned) sm) >> 2) + 1u;
                        stopped = 1;
                        break;
                    }
                    done += 4u;
                }
                if (!stopped) {
                    while (done < n) {
                        uint32_t v;
                        memcpy(&v, base_p + done * 4u, 4);
                        done++;
                        if ((v == needle) != fv) {
                            stopped = 1;
                            break;
                        }
                    }
                }
                {
                    uint32_t last_v;
                    memcpy(&last_v, base_p + (done - 1) * 4u, 4);
                    setsub32(needle, last_v);
                }
            }

            tempz = ZF_SET() ? 1 : 0;
            dst   = (dst + (done << shift)) & mask;
            cnt  -= done;
            cycles -= (int32_t) done * elem_cyc;
            if (stopped || (cycles < cycles_end) || smi_line)
                break;
        } else {
            if (a32) {
                EDI = dst;
                ECX = cnt;
            } else {
                DI = (uint16_t) dst;
                CX = (uint16_t) cnt;
            }
            SEG_CHECK_READ_REP(&cpu_state.seg_es);
            CHECK_READ_REP(&cpu_state.seg_es, dst, dst + (uint32_t) (size - 1));
            if (shift == 0) {
                uint8_t v = readmemb(es, dst);
                if (cpu_state.abrt)
                    break;
                setsub8(AL, v);
            } else if (shift == 1) {
                uint16_t v = readmemw(es, dst);
                if (cpu_state.abrt)
                    break;
                setsub16(AX, v);
            } else {
                uint32_t v = readmeml(es, dst);
                if (cpu_state.abrt)
                    break;
                setsub32(EAX, v);
            }
            tempz = ZF_SET() ? 1 : 0;
            dst   = (dst + (uint32_t) step) & mask;
            cnt--;
            cycles -= elem_cyc;
            if ((cycles < cycles_end) || smi_line)
                break;
        }
    }

    if (a32) {
        EDI = dst;
        ECX = cnt;
    } else {
        DI = (uint16_t) dst;
        CX = (uint16_t) cnt;
    }
    if ((cnt > 0) && (tempz == fv)) {
        cpu_state.pc = cpu_state.oldpc;
        return 1;
    }
    return cpu_state.abrt || smi_line;
}

static int
codegen_rep_cmps_helper(uint32_t arg)
{
    x86seg        *seg        = (x86seg *) ((uint8_t *) &cpu_state + (arg & 0xfff));
    const int      shift      = (arg >> 12) & 3;
    const int      size       = 1 << shift;
    const int      a32        = (arg >> 14) & 1;
    const int      fv         = (arg >> 15) & 1;
    const uint32_t mask       = a32 ? 0xffffffffu : 0xffffu;
    const int      elem_cyc   = is486 ? 7 : 9;
    const int32_t  cycles_end = trap ? (cycles + 1) : (cycles - 1000);
    const int      down       = !!(cpu_state.flags & D_FLAG);
    const int32_t  step       = down ? -size : size;
    uint32_t       cnt        = a32 ? ECX : (uint32_t) CX;
    uint32_t       src        = a32 ? ESI : (uint32_t) SI;
    uint32_t       dst        = a32 ? EDI : (uint32_t) DI;
    int            tempz      = fv;

    while ((cnt > 0) && (tempz == fv)) {
        uint32_t  room_s = (!cpu_dr_armed && rep_seg_readable(seg)) ? rep_room(seg, src, mask, shift, down) : 0;
        uint32_t  room_d = (room_s && rep_seg_readable(&cpu_state.seg_es))
                               ? rep_room(&cpu_state.seg_es, dst, mask, shift, down)
                               : 0;
        uint32_t  room   = (room_s < room_d) ? room_s : room_d;
        uint32_t  lin_s  = seg->base + src;
        uint32_t  lin_d  = es + dst;
        uintptr_t es_ptr = room ? *(volatile uintptr_t *) &readlookup2[lin_s >> 12] : (uintptr_t) LOOKUP_INV;
        uintptr_t ed_ptr = room ? *(volatile uintptr_t *) &readlookup2[lin_d >> 12] : (uintptr_t) LOOKUP_INV;

        if (room && !down && (es_ptr != (uintptr_t) LOOKUP_INV) && (ed_ptr != (uintptr_t) LOOKUP_INV) &&
            !((lin_s | lin_d) & (uint32_t) (size - 1))) {
            uint32_t n = room;
            uint32_t b = rep_budget_elems(cycles_end, elem_cyc);
            if (n > cnt)
                n = cnt;
            if (n > b)
                n = b;

            const uint8_t *ps      = (const uint8_t *) (es_ptr + (uintptr_t) lin_s);
            const uint8_t *pd      = (const uint8_t *) (ed_ptr + (uintptr_t) lin_d);
            uint32_t       done    = 0;
            int            stopped = 0;

            if (shift == 0) {
                while (done + 16u <= n) {
                    const __m128i vs = _mm_loadu_si128((const __m128i *) (ps + done));
                    const __m128i vd = _mm_loadu_si128((const __m128i *) (pd + done));
                    const int     eq = _mm_movemask_epi8(_mm_cmpeq_epi8(vs, vd));
                    const int     sm = fv ? ((~eq) & 0xffff) : eq;
                    if (sm) {
                        done += (uint32_t) __builtin_ctz((unsigned) sm) + 1u;
                        stopped = 1;
                        break;
                    }
                    done += 16u;
                }
                if (!stopped) {
                    while (done < n) {
                        const uint8_t s_v = ps[done];
                        const uint8_t d_v = pd[done];
                        done++;
                        if ((s_v == d_v) != fv) {
                            stopped = 1;
                            break;
                        }
                    }
                }
                setsub8(ps[done - 1], pd[done - 1]);
            } else if (shift == 1) {
                while (done + 8u <= n) {
                    const __m128i vs = _mm_loadu_si128((const __m128i *) (ps + done * 2u));
                    const __m128i vd = _mm_loadu_si128((const __m128i *) (pd + done * 2u));
                    const int     eq = _mm_movemask_epi8(_mm_cmpeq_epi16(vs, vd));
                    const int     sm = fv ? ((~eq) & 0xffff) : eq;
                    if (sm) {
                        done += ((uint32_t) __builtin_ctz((unsigned) sm) >> 1) + 1u;
                        stopped = 1;
                        break;
                    }
                    done += 8u;
                }
                if (!stopped) {
                    while (done < n) {
                        uint16_t s_v, d_v;
                        memcpy(&s_v, ps + done * 2u, 2);
                        memcpy(&d_v, pd + done * 2u, 2);
                        done++;
                        if ((s_v == d_v) != fv) {
                            stopped = 1;
                            break;
                        }
                    }
                }
                {
                    uint16_t s_v, d_v;
                    memcpy(&s_v, ps + (done - 1) * 2u, 2);
                    memcpy(&d_v, pd + (done - 1) * 2u, 2);
                    setsub16(s_v, d_v);
                }
            } else {
                while (done + 4u <= n) {
                    const __m128i vs = _mm_loadu_si128((const __m128i *) (ps + done * 4u));
                    const __m128i vd = _mm_loadu_si128((const __m128i *) (pd + done * 4u));
                    const int     eq = _mm_movemask_epi8(_mm_cmpeq_epi32(vs, vd));
                    const int     sm = fv ? ((~eq) & 0xffff) : eq;
                    if (sm) {
                        done += ((uint32_t) __builtin_ctz((unsigned) sm) >> 2) + 1u;
                        stopped = 1;
                        break;
                    }
                    done += 4u;
                }
                if (!stopped) {
                    while (done < n) {
                        uint32_t s_v, d_v;
                        memcpy(&s_v, ps + done * 4u, 4);
                        memcpy(&d_v, pd + done * 4u, 4);
                        done++;
                        if ((s_v == d_v) != fv) {
                            stopped = 1;
                            break;
                        }
                    }
                }
                {
                    uint32_t s_v, d_v;
                    memcpy(&s_v, ps + (done - 1) * 4u, 4);
                    memcpy(&d_v, pd + (done - 1) * 4u, 4);
                    setsub32(s_v, d_v);
                }
            }

            tempz = ZF_SET() ? 1 : 0;
            src   = (src + (done << shift)) & mask;
            dst   = (dst + (done << shift)) & mask;
            cnt  -= done;
            cycles -= (int32_t) done * elem_cyc;
            if (stopped || (cycles < cycles_end) || smi_line)
                break;
        } else {
            if (a32) {
                ESI = src;
                EDI = dst;
                ECX = cnt;
            } else {
                SI = (uint16_t) src;
                DI = (uint16_t) dst;
                CX = (uint16_t) cnt;
            }
            SEG_CHECK_READ_REP(&cpu_state.seg_es);
            CHECK_READ_REP(&cpu_state.seg_es, dst, dst + (uint32_t) (size - 1));
            SEG_CHECK_READ_REP(seg);
            CHECK_READ_REP(seg, src, src + (uint32_t) (size - 1));
            if (shift == 0) {
                uint8_t d_v = readmemb(es, dst);
                if (cpu_state.abrt)
                    break;
                uint8_t s_v = readmemb(seg->base, src);
                if (cpu_state.abrt)
                    break;
                setsub8(s_v, d_v);
            } else if (shift == 1) {
                uint16_t d_v = readmemw(es, dst);
                if (cpu_state.abrt)
                    break;
                uint16_t s_v = readmemw(seg->base, src);
                if (cpu_state.abrt)
                    break;
                setsub16(s_v, d_v);
            } else {
                uint32_t d_v = readmeml(es, dst);
                if (cpu_state.abrt)
                    break;
                uint32_t s_v = readmeml(seg->base, src);
                if (cpu_state.abrt)
                    break;
                setsub32(s_v, d_v);
            }
            tempz = ZF_SET() ? 1 : 0;
            src   = (src + (uint32_t) step) & mask;
            dst   = (dst + (uint32_t) step) & mask;
            cnt--;
            cycles -= elem_cyc;
            if ((cycles < cycles_end) || smi_line)
                break;
        }
    }

    if (a32) {
        ESI = src;
        EDI = dst;
        ECX = cnt;
    } else {
        SI = (uint16_t) src;
        DI = (uint16_t) dst;
        CX = (uint16_t) cnt;
    }
    if ((cnt > 0) && (tempz == fv)) {
        cpu_state.pc = cpu_state.oldpc;
        return 1;
    }
    return cpu_state.abrt || smi_line;
}

static uint32_t
rep_lods_compile(ir_data_t *ir, int shift, uint32_t op_32, uint32_t op_pc)
{
    uint32_t seg_offset;

    if (is_k5 || cpu_dram_line_fill)
        return 0;
    seg_offset = (uint32_t) ((uintptr_t) op_ea_seg - (uintptr_t) &cpu_state);
    if (seg_offset > 0xfff)
        return 0;

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    codegen_accumulate_flush(ir);
    uop_CALL_INSTRUCTION_FUNC(ir, codegen_rep_lods_helper,
                              seg_offset | ((uint32_t) shift << 12) | ((op_32 & 0x200) ? (1u << 14) : 0u));
    return op_pc;
}

static uint32_t
rep_scas_cmps_compile(ir_data_t *ir, int is_cmps, int shift, int fv, uint32_t op_32, uint32_t op_pc)
{
    uint32_t seg_offset = 0;

    if (is_k5)
        return 0;
    if (is_cmps) {
        seg_offset = (uint32_t) ((uintptr_t) op_ea_seg - (uintptr_t) &cpu_state);
        if (seg_offset > 0xfff)
            return 0;
    }

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    codegen_accumulate_flush(ir);
    uop_CALL_INSTRUCTION_FUNC(ir, is_cmps ? codegen_rep_cmps_helper : codegen_rep_scas_helper,
                              seg_offset | ((uint32_t) shift << 12) | ((op_32 & 0x200) ? (1u << 14) : 0u) |
                                  ((uint32_t) (fv & 1) << 15));
    codegen_flags_changed = 0;
    return op_pc;
}
#else
static uint32_t
rep_lods_compile(UNUSED(ir_data_t *ir), UNUSED(int shift), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    return 0;
}
static uint32_t
rep_scas_cmps_compile(UNUSED(ir_data_t *ir), UNUSED(int is_cmps), UNUSED(int shift), UNUSED(int fv), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    return 0;
}
#endif

uint32_t ropREP_LODSB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_lods_compile(ir, 0, op_32, op_pc); }
uint32_t ropREP_LODSW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_lods_compile(ir, 1, op_32, op_pc); }
uint32_t ropREP_LODSL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_lods_compile(ir, 2, op_32, op_pc); }
uint32_t ropREPE_SCASB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 0, 0, 1, op_32, op_pc); }
uint32_t ropREPE_SCASW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 0, 1, 1, op_32, op_pc); }
uint32_t ropREPE_SCASL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 0, 2, 1, op_32, op_pc); }
uint32_t ropREPNE_SCASB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 0, 0, 0, op_32, op_pc); }
uint32_t ropREPNE_SCASW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 0, 1, 0, op_32, op_pc); }
uint32_t ropREPNE_SCASL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 0, 2, 0, op_32, op_pc); }
uint32_t ropREPE_CMPSB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 1, 0, 1, op_32, op_pc); }
uint32_t ropREPE_CMPSW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 1, 1, 1, op_32, op_pc); }
uint32_t ropREPE_CMPSL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 1, 2, 1, op_32, op_pc); }
uint32_t ropREPNE_CMPSB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 1, 0, 0, op_32, op_pc); }
uint32_t ropREPNE_CMPSW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 1, 1, 0, op_32, op_pc); }
uint32_t ropREPNE_CMPSL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc) { return rep_scas_cmps_compile(ir, 1, 2, 0, op_32, op_pc); }
