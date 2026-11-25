#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/gdbstub.h>
#include <86box/plat_unused.h>

#include "x86.h"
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

/*Whether every element offset in [off, off + len - 1] passes the limit and
  present checks of CHECK_READ_REP/CHECK_WRITE_REP: the limit check holds for
  all of a range if it holds at both ends.*/
static __inline int
rep_seg_range_ok(const x86seg *chseg, uint32_t off, uint32_t len)
{
    uint32_t last = off + len - 1;

    if ((chseg->base == 0xffffffff) || (last < off))
        return 0;
    if ((off < chseg->limit_low) || (last > chseg->limit_high))
        return 0;
    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG) && !(chseg->access & 0x80))
        return 0;
    return 1;
}

/*A run of forward elements into a RAM page that holds code (one written
  through page_lookup and its mem_write_ram*_page handlers), from a page with
  a direct read lookup, done at once: up to max elements, all within the two
  pages and the segment limits, none of which could fault. Each element is
  written and marked dirty as its handler would, only where it changes the
  page; the page goes on the evict list once at the end if a written byte
  holds code, as the handler would have put it there at that byte. Returns
  the number of elements done, 0 if the next element is not such a one.*/
static __inline uint32_t
rep_tracked_run(x86seg *seg, int is_stos, int shift, uint32_t src, uint32_t dst, uint32_t max, int a32)
{
    const uint32_t size    = 1 << shift;
    const uint32_t dst_lin = es + dst;
    const uint8_t *s       = NULL;
    uint8_t       *d;
    page_t        *page;
    uint32_t       n;
    uint32_t       val     = (shift == 2) ? EAX : ((shift == 1) ? AX : AL);
    uint64_t       written = 0;
    uint64_t       line    = 0;
    uint32_t       cur     = 64;
    int            evict   = 0;

    if ((cpu_state.flags & D_FLAG) || (dst_lin & (size - 1)) || (writelookup2[dst_lin >> 12] != (uintptr_t) LOOKUP_INV))
        return 0;
    page = page_lookup[dst_lin >> 12];
    if ((page == NULL) || (page->mem == NULL) || (page->mem == page_ff) || (page->byte_dirty_mask == NULL))
        return 0;
    if ((page->write_b != mem_write_ramb_page) || (page->write_w != mem_write_ramw_page) || (page->write_l != mem_write_raml_page))
        return 0;
    if (cpu_dr_armed || GDBSTUB_WATCHED(dst_lin))
        return 0;

    n = (0x1000 - (dst_lin & 0xfff)) >> shift;
    if (!a32 && (((0x10000 - dst) >> shift) < n))
        n = (0x10000 - dst) >> shift;
    if (!is_stos) {
        const uint32_t src_lin = seg->base + src;

        if ((src_lin & (size - 1)) || (readlookup2[src_lin >> 12] == (uintptr_t) LOOKUP_INV))
            return 0;
        if (((0x1000 - (src_lin & 0xfff)) >> shift) < n)
            n = (0x1000 - (src_lin & 0xfff)) >> shift;
        if (!a32 && (((0x10000 - src) >> shift) < n))
            n = (0x10000 - src) >> shift;
        s = (const uint8_t *) (readlookup2[src_lin >> 12] + (uintptr_t) src_lin);
    }
    if (max < n)
        n = max;
    if (!n)
        return 0;

    if (SEG_NOT_WRITABLE(&cpu_state.seg_es) || !rep_seg_range_ok(&cpu_state.seg_es, dst, n << shift))
        return 0;
    if (!is_stos && !rep_seg_range_ok(seg, src, n << shift))
        return 0;

    d = page->mem + (dst_lin & 0xfff);
    for (uint32_t off = dst_lin & 0xfff, i = 0; i < n; i++, off += size) {
        uint32_t v = val;

        if (!is_stos)
            memcpy(&v, s + (i << shift), size);
        if (!memcmp(d + (i << shift), &v, size))
            continue;
        memcpy(d + (i << shift), &v, size);
        if ((off >> PAGE_BYTE_MASK_SHIFT) != cur) {
            if (line && (page->byte_code_present_mask[cur] & line))
                evict = 1;
            cur  = off >> PAGE_BYTE_MASK_SHIFT;
            line = 0;
        }
        line |= (((uint64_t) 1 << size) - 1) << (off & PAGE_BYTE_MASK_MASK);
        page->byte_dirty_mask[cur] |= (((uint64_t) 1 << size) - 1) << (off & PAGE_BYTE_MASK_MASK);
        written |= (uint64_t) 1 << cur;
    }
    if (line && (page->byte_code_present_mask[cur] & line))
        evict = 1;
    if (written) {
        page->dirty_mask |= written;
        if ((evict || (page->code_present_mask & written)) && !page_in_evict_list(page))
            page_add_to_evict_list(page);
    }
    mem_logical_addr = dst_lin + ((n - 1) << shift);
    return n;
}

/*Elements the compiled routine does not copy itself, each one as a pass of
  the interpreter's loop in x86_ops_rep_dyn.h: the element, then the steps of
  the registers, the count and the cycles. Carries on while the count is not
  zero, the cycle count is not below cycles_end, no SMI is pending (with one
  pending, only one element runs, as in the interpreter) and the
  next element is also one the routine would not copy, so that a string to a
  page without a direct lookup (video memory, MMIO) does not go back to the
  routine for each element. A run into a RAM page that holds code is done at
  once (rep_tracked_run()); other elements go in runs (rep_run_room()) whose
  checks are made once, and an element no run takes makes its own. Inside a
  run going up, REP MOVSD hands the elements that would follow with no stop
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
            const uint32_t budget = ((cycles >= cycles_end) && !smi_line)                          \
                                        ? (uint32_t) ((cycles - cycles_end) / elem_cycles) + 1     \
                                        : 1;                                                       \
            uint32_t       run    = rep_tracked_run(seg, is_stos, shift, SRC_REG, DEST_REG,        \
                                                    (CNT_REG < budget) ? CNT_REG : budget,         \
                                                    sizeof(CNT_REG) == 4);                         \
            uint32_t       left;                                                                   \
                                                                                                   \
            if (run) {                                                                             \
                if (!(is_stos))                                                                    \
                    SRC_REG += step * (int32_t) run;                                               \
                DEST_REG += step * (int32_t) run;                                                  \
                CNT_REG -= run;                                                                    \
                cycles -= elem_cycles * (int32_t) run;                                             \
                if (!CNT_REG || (cycles < cycles_end) || smi_line                                  \
                    || rep_direct(seg, is_stos, shift, SRC_REG, DEST_REG))                         \
                    return 0;                                                                      \
                continue;                                                                          \
            }                                                                                      \
            run  = rep_run_room(seg, is_stos, shift, mask, CNT_REG, SRC_REG, DEST_REG);            \
            left = run ? run : 1;                                                                  \
            int again = pg;                                                                        \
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
