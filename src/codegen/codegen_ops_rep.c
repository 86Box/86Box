#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/gdbstub.h>
#include <86box/plat_unused.h>

#include "x86.h"
#include "x86_ops.h"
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

/*What the translate step of a dword at lin leaves: that of a walk that would
  find w, or, with w NULL, that of the lookup entry e*/
static __inline void
rep_translated(const mem_walk_t *w, uintptr_t e, uint32_t lin, uintptr_t *hit, uint32_t *hit_page, uint32_t *a64)
{
    if (w) {
        *hit = (uintptr_t) LOOKUP_INV;
        mem_walk_again(w, lin, a64);
    } else {
        *hit      = e;
        *hit_page = lin >> 12;
        a64[0]    = MMUT_UNWALKED;
        a64[1] = a64[2] = a64[3] = 0;
    }
}

/*Up to n more REP MOVSD elements of a page-run after one that is done, the
  next at offsets src and dst, stepping by step: what the loop below does for
  each of them, except that a page behind a handler, or one of misaligned
  elements, has its page table entries looked up once (mem_walk_keep()) and
  only compared after that. Returns how many it did, with their cycles taken
  off; it stops where the loop would, and before an element it has no
  translation for. No entry is held for a page of the run (mem_held_num): the
  element before has moved it into the table. If cpu_state.abrt is set, the
  one after those faulted.*/
static uint32_t
rep_movsl_again(const x86seg *seg, uint32_t src, uint32_t dst, uint32_t n, int32_t step, int32_t cycles_end, int elem_cycles)
{
    uint32_t             src_lin  = seg->base + src;
    uint32_t             dst_lin  = es + dst;
    const int            src_walk = (src_lin & 3) || (readlookup2[src_lin >> 12] == (uintptr_t) LOOKUP_INV);
    const int            dst_walk = (dst_lin & 3) || (writelookup2[dst_lin >> 12] == (uintptr_t) LOOKUP_INV);
    uint32_t             k        = 0;
    mem_walk_t           src_w;
    mem_walk_t           dst_w;
    const mem_mapping_t *map;

    if ((!src_walk && !dst_walk) || (src_walk && !mem_walk_keep(&src_w, src_lin, 0))
        || (dst_walk && !mem_walk_keep(&dst_w, dst_lin, 1)))
        return 0;

    /*Such a device takes them in one call (rep_movsl_block())*/
    map = dst_walk ? write_mapping[(dst_w.pte & rammask) >> MEM_GRANULARITY_BITS] : NULL;
    if (map && map->write_l_run)
        return 0;

    while ((k < n) && (cycles >= cycles_end) && !smi_line) {
        const uintptr_t src_e = *(volatile uintptr_t *) &readlookup2[src_lin >> 12];
        const uintptr_t dst_e = *(volatile uintptr_t *) &writelookup2[dst_lin >> 12];
        uint32_t        val;

        if (GDBSTUB_WATCHED(dst_lin))
            break;
        if (src_walk ? ((!(src_lin & 3) && (src_e != (uintptr_t) LOOKUP_INV)) || !mem_walk_holds(&src_w))
                     : (src_e == (uintptr_t) LOOKUP_INV))
            break;
        if (dst_walk ? ((!(dst_lin & 3) && (dst_e != (uintptr_t) LOOKUP_INV)) || page_lookup[dst_lin >> 12] || !mem_walk_holds(&dst_w))
                     : (dst_e == (uintptr_t) LOOKUP_INV))
            break;

        rep_translated(src_walk ? &src_w : NULL, src_e, src_lin, &mmut_hit_r, &mmut_hit_r_page, addr64a);
        rep_translated(dst_walk ? &dst_w : NULL, dst_e, dst_lin, &mmut_hit_w, &mmut_hit_w_page, addr64a_2);

        val = readmeml_n(src_lin, 0, addr64a);
        map = write_mapping[(addr64a_2[0] & rammask) >> MEM_GRANULARITY_BITS];
        if (dst_walk && !(dst_lin & 3) && map && map->write_l && !cpu_state.abrt) {
            mem_logical_addr = dst_lin;
            map->write_l(addr64a_2[0] & rammask, val, map->priv);
        } else
            writememl_n(dst_lin, 0, addr64a_2, val);
        if (cpu_state.abrt)
            break;

        src_lin += step;
        dst_lin += step;
        cycles -= elem_cycles;
        k++;
    }
    return k;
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
  same. With paging on, the other REP MOVSD elements of a run go to
  rep_movsl_again() until it takes none. Returns non-zero if an element
  faulted, with the registers left at that element.*/
#define REP_RUN_OP(name, size, CNT_REG, SRC_REG, DEST_REG, is_stos, shift, mask)                   \
    static int rep_run_##name##_##size(x86seg *seg, int32_t cycles_end)                            \
    {                                                                                              \
        const int     elem_cycles = (is_stos) ? (is486 ? 4 : 5) : (is486 ? 3 : 4);                 \
        const int32_t step        = (cpu_state.flags & D_FLAG) ? -(1 << (shift)) : (1 << (shift)); \
        const int     pg          = cr0 >> 31;                                                     \
                                                                                                   \
        for (;;) {                                                                                 \
            const uint32_t run   = rep_run_room(seg, is_stos, shift, mask, CNT_REG, SRC_REG, DEST_REG); \
            uint32_t       left  = run ? run : 1;                                                  \
            int            again = pg;                                                             \
                                                                                                   \
            do {                                                                                   \
                if (rep_##name##_##size(seg, run != 0, pg))                                        \
                    return 1;                                                                      \
                if (!(is_stos))                                                                    \
                    SRC_REG += step;                                                               \
                DEST_REG += step;                                                                  \
                CNT_REG--;                                                                         \
                cycles -= elem_cycles;                                                             \
                if (!(is_stos) && ((shift) == 2) && again && (left > 1) && CNT_REG) {              \
                    const uint32_t n = (CNT_REG < (left - 1)) ? CNT_REG : (left - 1);              \
                    const uint32_t k = rep_movsl_again(seg, SRC_REG, DEST_REG, n, step, cycles_end, elem_cycles); \
                                                                                                   \
                    SRC_REG += k * step;                                                           \
                    DEST_REG += k * step;                                                          \
                    CNT_REG -= k;                                                                  \
                    left -= k;                                                                     \
                    again = (k != 0);                                                              \
                    if (cpu_state.abrt)                                                            \
                        return 1;                                                                  \
                }                                                                                  \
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

#if defined __aarch64__ || defined _M_ARM64 || defined __amd64__ || defined _M_X64 || defined __loongarch_lp64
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

/*REP CMPS. The interpreter's op (x86_ops_rep_dyn.h) compares one element and
  leaves the block to be entered again for the next, which costs far more
  than the comparison. These go on to the next element, for as long as REP
  SCAS does, and take off for each what leaving and entering again charged:
  imm is the offset of the source's segment in cpu_state, with the cycles of
  a pass through the block above it (codegen_accumulate_again()).*/

/*One element that no run takes, as the interpreter's op does it*/
#define REP_CMPS_ELEM(name, size, type, SRC_REG, DEST_REG, last, clear, mmut, mmut2, read, read2, setsub)\
    static int                                                                                     \
    rep_##name##_elem_##size(x86seg *seg)                                                          \
    {                                                                                              \
        type temp;                                                                                 \
        type temp2;                                                                                \
                                                                                                   \
        clear;                                                                                     \
        SEG_CHECK_READ(&cpu_state.seg_es);                                                         \
        CHECK_READ(&cpu_state.seg_es, DEST_REG, DEST_REG + last);                                  \
        high_page = 0;                                                                             \
        mmut;                                                                                      \
        if (cpu_state.abrt)                                                                        \
            return 1;                                                                              \
                                                                                                   \
        SEG_CHECK_READ(seg);                                                                       \
        CHECK_READ(seg, SRC_REG, SRC_REG + last);                                                  \
        high_page = 0;                                                                             \
        mmut2;                                                                                     \
        if (cpu_state.abrt)                                                                        \
            return 1;                                                                              \
                                                                                                   \
        temp       = read;                                                                         \
        is_compare = 1;                                                                            \
        temp2      = read2;                                                                        \
        is_compare = 0;                                                                            \
        if (cpu_state.abrt)                                                                        \
            return 1;                                                                              \
        setsub(temp2, temp);                                                                       \
        return 0;                                                                                  \
    }

#define REP_CMPS_ELEMS(size, SRC_REG, DEST_REG) \
    REP_CMPS_ELEM(cmpsb, size, uint8_t, SRC_REG, DEST_REG, 0, addr64 = addr64_2 = 0x00000000, \
                  do_mmut_rb(es, DEST_REG, &addr64), do_mmut_rb2(seg->base, SRC_REG, &addr64_2), \
                  readmemb_n(es, DEST_REG, addr64), readmemb_n2(seg->base, SRC_REG, addr64_2), setsub8) \
    REP_CMPS_ELEM(cmpsw, size, uint16_t, SRC_REG, DEST_REG, 1UL, \
                  addr64a[0] = addr64a[1] = addr64a_2[0] = addr64a_2[1] = 0x00000000, \
                  do_mmut_rw(es, DEST_REG, addr64a), do_mmut_rw2(seg->base, SRC_REG, addr64a_2), \
                  readmemw_n(es, DEST_REG, addr64a), readmemw_n2(seg->base, SRC_REG, addr64a_2), setsub16) \
    REP_CMPS_ELEM(cmpsl, size, uint32_t, SRC_REG, DEST_REG, 3UL, \
                  memset(addr64a, 0, sizeof(addr64a)); memset(addr64a_2, 0, sizeof(addr64a_2)), \
                  do_mmut_rl(es, DEST_REG, addr64a), do_mmut_rl2(seg->base, SRC_REG, addr64a_2), \
                  readmeml_n(es, DEST_REG, addr64a), readmeml_n2(seg->base, SRC_REG, addr64a_2), setsub32)

REP_CMPS_ELEMS(a16, SI, DI)
REP_CMPS_ELEMS(a32, ESI, EDI)

/*How many elements, up to the count, pass the checks of the element above and
  have both sides in one page each with a direct lookup, whose host addresses
  go in src_p and dst_p; 0 for none. Reading such a page has no effect to
  repeat. misaligned is what the misaligned reads of an element charge.*/
static uint32_t
rep_cmps_run(const x86seg *seg, int shift, uint32_t mask, uint32_t cnt, uint32_t src, uint32_t dst, int down,
             const uint8_t **src_p, const uint8_t **dst_p, int *misaligned)
{
    const x86seg  *s_es    = &cpu_state.seg_es;
    const uint32_t src_lin = seg->base + src;
    const uint32_t dst_lin = s_es->base + dst;
    const uint32_t align   = (1 << shift) - 1;
    uintptr_t      src_e;
    uintptr_t      dst_e;
    uint32_t       room;

    if (cpu_dr_armed || (seg->base == 0xffffffff) || (s_es->base == 0xffffffff))
        return 0;
    /*Present, and not execute-only*/
    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG) &&
        (!(seg->access & 0x80) || !(s_es->access & 0x80) || ((seg->access & 10) == 8) || ((s_es->access & 10) == 8)))
        return 0;
    dst_e = readlookup2[dst_lin >> 12];
    src_e = readlookup2[1048576 | (src_lin >> 12)];
    if (src_e == (uintptr_t) LOOKUP_INV)
        src_e = readlookup2[src_lin >> 12];
    if ((src_e == (uintptr_t) LOOKUP_INV) || (dst_e == (uintptr_t) LOOKUP_INV))
        return 0;
    if ((src_lin | dst_lin) & align) {
        /*A Cyrix charges only some of them*/
        if (cpu_cyrix_alignment)
            return 0;
        *misaligned = (((src_lin & align) != 0) + ((dst_lin & align) != 0)) * timing_misaligned;
    }
    room = rep_room(s_es, dst, mask, shift, down);
    if (room < cnt)
        cnt = room;
    room = rep_room(seg, src, mask, shift, down);
    if (room < cnt)
        cnt = room;
    *src_p = (const uint8_t *) (src_e + (uintptr_t) src_lin);
    *dst_p = (const uint8_t *) (dst_e + (uintptr_t) dst_lin);
    return cnt;
}

/*The number of elements compared, of n, up to the first whose being equal is
  not what the prefix goes on for*/
static __inline uint32_t
rep_cmps_scan(const uint8_t *src, const uint8_t *dst, uint32_t n, int shift, int down, int equal)
{
    const uint32_t size = 1 << shift;
    uint32_t       c    = 0;

    if (equal && !down) {
        const uint32_t bytes = n << shift;
        uint32_t       pos   = 0;

        for (; (pos + 8) <= bytes; pos += 8) {
            uint64_t a;
            uint64_t b;

            memcpy(&a, src + pos, 8);
            memcpy(&b, dst + pos, 8);
            if (a != b)
                return ((pos + (__builtin_ctzll(a ^ b) >> 3)) >> shift) + 1;
        }
        c = pos >> shift;
    }
    for (; c < n; c++) {
        const int32_t pos = (down ? -(int32_t) c : (int32_t) c) * (int32_t) size;

        if ((memcmp(src + pos, dst + pos, size) == 0) != equal)
            return c + 1;
    }
    return n;
}

#define REP_CMPS_OP(name, size, type, CNT_REG, SRC_REG, DEST_REG, shift, mask, setsub, rep, equal) \
    static int                                                                                     \
    rep_##name##_##size##_##rep(uint32_t imm)                                                      \
    {                                                                                              \
        x86seg   *seg        = (x86seg *) ((uintptr_t) &cpu_state + (imm & 0xfff));                \
        const int again      = imm >> 12;                                                          \
        const int cost       = is486 ? 7 : 9;                                                      \
        const int down       = !!(cpu_state.flags & D_FLAG);                                       \
        const int step       = down ? -(1 << (shift)) : (1 << (shift));                            \
        const int cycles_end = trap ? (cycles + 1) : (cycles - 1000);                              \
                                                                                                   \
        while (CNT_REG) {                                                                          \
            const uint8_t *src;                                                                    \
            const uint8_t *dst;                                                                    \
            int            misaligned = 0;                                                         \
            uint32_t       n = rep_cmps_run(seg, shift, mask, CNT_REG, SRC_REG, DEST_REG, down, &src, &dst, &misaligned);\
                                                                                                   \
            if (n) {                                                                               \
                const int each = cost + misaligned + again;                                        \
                const int room = cycles - cost - misaligned - cycles_end;                          \
                type      temp;                                                                    \
                type      temp2;                                                                   \
                                                                                                   \
                if (room < 0)                                                                      \
                    n = 1;                                                                         \
                else if ((n > 2) && (((int) (n - 2) * each) > room))                               \
                    n = (uint32_t) (room / each) + 2;                                              \
                n = rep_cmps_scan(src, dst, n, shift, down, equal);                                \
                memcpy(&temp2, src + (int32_t) (n - 1) * step, sizeof(temp2));                     \
                memcpy(&temp, dst + (int32_t) (n - 1) * step, sizeof(temp));                       \
                setsub(temp2, temp);                                                               \
                cycles -= (int) (n - 1) * each + cost + misaligned;                                \
            } else {                                                                               \
                if (rep_##name##_elem_##size(seg))                                                 \
                    return 1;                                                                      \
                n = 1;                                                                             \
                cycles -= cost;                                                                    \
            }                                                                                      \
            SRC_REG += n * step;                                                                   \
            DEST_REG += n * step;                                                                  \
            CNT_REG -= n;                                                                          \
            if (!CNT_REG || ((ZF_SET() ? 1 : 0) != (equal)))                                       \
                break;                                                                             \
            if ((cycles < cycles_end) || smi_line) {                                               \
                CPU_BLOCK_END();                                                                   \
                cpu_state.pc = cpu_state.oldpc;                                                    \
                return 1;                                                                          \
            }                                                                                      \
            cycles -= again;                                                                       \
        }                                                                                          \
        return smi_line;                                                                           \
    }

#define REP_CMPS_OPS(size, CNT_REG, SRC_REG, DEST_REG, mask, rep, equal) \
    REP_CMPS_OP(cmpsb, size, uint8_t, CNT_REG, SRC_REG, DEST_REG, 0, mask, setsub8, rep, equal) \
    REP_CMPS_OP(cmpsw, size, uint16_t, CNT_REG, SRC_REG, DEST_REG, 1, mask, setsub16, rep, equal) \
    REP_CMPS_OP(cmpsl, size, uint32_t, CNT_REG, SRC_REG, DEST_REG, 2, mask, setsub32, rep, equal)

REP_CMPS_OPS(a16, CX, SI, DI, 0xffff, NE, 0)
REP_CMPS_OPS(a16, CX, SI, DI, 0xffff, E, 1)
REP_CMPS_OPS(a32, ECX, ESI, EDI, 0xffffffff, NE, 0)
REP_CMPS_OPS(a32, ECX, ESI, EDI, 0xffffffff, E, 1)

/*Indexed by [REPE][log2 element size][32-bit addressing]*/
static int (*const rep_cmps_func[2][3][2])(uint32_t imm) = {
    {
        { rep_cmpsb_a16_NE, rep_cmpsb_a32_NE },
        { rep_cmpsw_a16_NE, rep_cmpsw_a32_NE },
        { rep_cmpsl_a16_NE, rep_cmpsl_a32_NE },
    },
    {
        { rep_cmpsb_a16_E, rep_cmpsb_a32_E },
        { rep_cmpsw_a16_E, rep_cmpsw_a32_E },
        { rep_cmpsl_a16_E, rep_cmpsl_a32_E },
    },
};

/*Called as an interpreted op is: the registers and flags it changes are read
  again after it, and a nonzero answer leaves the block.*/
static uint32_t
rep_cmps(ir_data_t *ir, int equal, uint8_t opcode, uint32_t op_32, uint32_t op_pc)
{
    const int      shift      = (opcode & 1) ? ((op_32 & 0x100) ? 2 : 1) : 0;
    const uint32_t seg_offset = (uint32_t) ((uintptr_t) op_ea_seg - (uintptr_t) &cpu_state);

    /*The AMD-K5 pays the loop's entry only once, which its op keeps track of
      over the passes (x86_ops_rep_dyn.h): it stays with the interpreter*/
    if (is_k5 || (seg_offset > 0xfff))
        return 0;
    if (!codegen_accumulate_again_room())
        return 0;

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    codegen_accumulate_flush(ir);
    uop_CALL_INSTRUCTION_FUNC(ir, rep_cmps_func[equal][shift][(op_32 & 0x200) ? 1 : 0], seg_offset);
    codegen_accumulate_again(ir, 12);
    codegen_flags_changed = 0;

    return op_pc;
}
uint32_t
ropREPNE_CMPS(UNUSED(codeblock_t *block), ir_data_t *ir, uint8_t opcode, UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_cmps(ir, 0, opcode, op_32, op_pc);
}
uint32_t
ropREPE_CMPS(UNUSED(codeblock_t *block), ir_data_t *ir, uint8_t opcode, UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_cmps(ir, 1, opcode, op_32, op_pc);
}
