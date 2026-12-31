/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common 386 CPU code.
 *
 *
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */
#ifndef _386_COMMON_H_
#define _386_COMMON_H_

#include <stddef.h>
#include <inttypes.h>

#ifdef OPS_286_386
#    define readmemb_n(s, a, b)     readmembl_no_mmut_2386((s) + (a), b)
#    define readmemw_n(s, a, b)     readmemwl_no_mmut_2386((s) + (a), b)
#    define readmeml_n(s, a, b)     readmemll_no_mmut_2386((s) + (a), b)
#    define readmemb_n2(s, a, b)    readmembl_no_mmut_2386((s) + (a), b)
#    define readmemw_n2(s, a, b)    readmemwl_no_mmut_2386((s) + (a), b)
#    define readmeml_n2(s, a, b)    readmemll_no_mmut_2386((s) + (a), b)
#    define readmemb(s, a)          readmembl_2386((s) + (a))
#    define readmemb_ea(s, a)       readmembl_2386((s) + (a))
#    define readmemw_ea(s, a)       readmemwl_2386((s) + (a))
#    define readmeml_ea(s, a)       readmemll_2386((s) + (a))
#    define readmemw(s, a)          readmemwl_2386((s) + (a))
#    define readmeml(s, a)          readmemll_2386((s) + (a))
#    define readmemq(s, a)          readmemql_2386((s) + (a))

#    define writememb_n(s, a, b, v) writemembl_no_mmut_2386((s) + (a), b, v)
#    define writememw_n(s, a, b, v) writememwl_no_mmut_2386((s) + (a), b, v)
#    define writememl_n(s, a, b, v) writememll_no_mmut_2386((s) + (a), b, v)
#    define writememb(s, a, v)      writemembl_2386((s) + (a), v)
#    define writememw(s, a, v)      writememwl_2386((s) + (a), v)
#    define writememl(s, a, v)      writememll_2386((s) + (a), v)
#    define writememq(s, a, v)      writememql_2386((s) + (a), v)

#    define do_mmut_rb(s, a, b)     do_mmutranslate_2386((s) + (a), b, 1, 0)
#    define do_mmut_rw(s, a, b)     do_mmutranslate_2386((s) + (a), b, 2, 0)
#    define do_mmut_rl(s, a, b)     do_mmutranslate_2386((s) + (a), b, 4, 0)
#    define do_mmut_rb2(s, a, b)    do_mmutranslate_2386((s) + (a), b, 1, 0)
#    define do_mmut_rw2(s, a, b)    do_mmutranslate_2386((s) + (a), b, 2, 0)
#    define do_mmut_rl2(s, a, b)    do_mmutranslate_2386((s) + (a), b, 4, 0)

#    define do_mmut_wb(s, a, b)     do_mmutranslate_2386((s) + (a), b, 1, 1)
#    define do_mmut_ww(s, a, b)     do_mmutranslate_2386((s) + (a), b, 2, 1)
#    define do_mmut_wl(s, a, b)     do_mmutranslate_2386((s) + (a), b, 4, 1)
#else
/* No test for debug register breakpoints is needed on the fast paths: while
   one is armed no page is entered into the lookup tables, so every access
   takes the slow path, which makes the check (cpu_dr7_update()). */
#    define readmemb_n(s, a, b)  mmut_readb(mmut_hit_r, 0, s, a, b)
#    define readmemw_n(s, a, b)  mmut_readw(mmut_hit_r, 0, s, a, b)
#    define readmeml_n(s, a, b)  mmut_readl(mmut_hit_r, 0, s, a, b)
#    define readmemb_n2(s, a, b) mmut_readb(mmut_hit_r2, 1048576, s, a, b)
#    define readmemw_n2(s, a, b) mmut_readw(mmut_hit_r2, 1048576, s, a, b)
#    define readmeml_n2(s, a, b) mmut_readl(mmut_hit_r2, 1048576, s, a, b)
static __inline uint8_t
readmemb_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = (s == 0xFFFFFFFF) ? (uintptr_t) LOOKUP_INV : cpu->_readlookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        return *(uint8_t *) (e + (uintptr_t) addr);
    return ((s == 0xFFFFFFFF) ? readmembl_nh : readmembl)(addr);
}
static __inline uint16_t
readmemw_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 1)) ? (uintptr_t) LOOKUP_INV : cpu->_readlookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        return *(uint16_t *) (e + (uintptr_t) addr);
    return ((s == 0xFFFFFFFF) ? readmemwl_nh : readmemwl)(addr);
}
static __inline uint32_t
readmeml_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 3)) ? (uintptr_t) LOOKUP_INV : cpu->_readlookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        return *(uint32_t *) (e + (uintptr_t) addr);
    return ((s == 0xFFFFFFFF) ? readmemll_nh : readmemll)(addr);
}
static __inline uint64_t
readmemq_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 7)) ? (uintptr_t) LOOKUP_INV : cpu->_readlookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        return *(uint64_t *) (e + (uintptr_t) addr);
    return ((s == 0xFFFFFFFF) ? readmemql_nh : readmemql)(addr);
}
static __inline uint8_t
readmemb_ea_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = (s == 0xFFFFFFFF) ? (uintptr_t) LOOKUP_INV : cpu->_readlookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        return *(uint8_t *) (e + (uintptr_t) addr);
    return ((s == 0xFFFFFFFF) ? readmembl_nh : readmembl_eam)(addr);
}
static __inline uint16_t
readmemw_ea_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 1)) ? (uintptr_t) LOOKUP_INV : cpu->_readlookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        return *(uint16_t *) (e + (uintptr_t) addr);
    return ((s == 0xFFFFFFFF) ? readmemwl_nh : readmemwl_eam)(addr);
}
static __inline uint32_t
readmeml_ea_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 3)) ? (uintptr_t) LOOKUP_INV : cpu->_readlookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        return *(uint32_t *) (e + (uintptr_t) addr);
    return ((s == 0xFFFFFFFF) ? readmemll_nh : readmemll_eam)(addr);
}
static __inline void
writememb_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a, uint8_t v)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = (s == 0xFFFFFFFF) ? (uintptr_t) LOOKUP_INV : cpu->_writelookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        *(uint8_t *) (e + (uintptr_t) addr) = v;
    else
        ((s == 0xFFFFFFFF) ? writemembl_nh : writemembl)(addr, v);
}
static __inline void
writememw_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a, uint16_t v)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 1)) ? (uintptr_t) LOOKUP_INV : cpu->_writelookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        *(uint16_t *) (e + (uintptr_t) addr) = v;
    else
        ((s == 0xFFFFFFFF) ? writememwl_nh : writememwl)(addr, v);
}
static __inline void
writememl_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a, uint32_t v)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 3)) ? (uintptr_t) LOOKUP_INV : cpu->_writelookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        *(uint32_t *) (e + (uintptr_t) addr) = v;
    else
        ((s == 0xFFFFFFFF) ? writememll_nh : writememll)(addr, v);
}
static __inline void
writememq_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a, uint64_t v)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 7)) ? (uintptr_t) LOOKUP_INV : cpu->_writelookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        *(uint64_t *) (e + (uintptr_t) addr) = v;
    else
        ((s == 0xFFFFFFFF) ? writememql_nh : writememql)(addr, v);
}
static __inline void
writememb_ea_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a, uint8_t v)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = (s == 0xFFFFFFFF) ? (uintptr_t) LOOKUP_INV : cpu->_writelookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        *(uint8_t *) (e + (uintptr_t) addr) = v;
    else
        ((s == 0xFFFFFFFF) ? writemembl_nh : writemembl_eam)(addr, v);
}
static __inline void
writememw_ea_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a, uint16_t v)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 1)) ? (uintptr_t) LOOKUP_INV : cpu->_writelookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        *(uint16_t *) (e + (uintptr_t) addr) = v;
    else
        ((s == 0xFFFFFFFF) ? writememwl_nh : writememwl_eam)(addr, v);
}
static __inline void
writememl_ea_cpu(x86_cpu_t * const cpu, uint32_t s, uint32_t a, uint32_t v)
{
    const uint32_t  addr = s + a;
    const uintptr_t e    = ((s == 0xFFFFFFFF) || (addr & 3)) ? (uintptr_t) LOOKUP_INV : cpu->_writelookup2[addr >> 12];

    if (e != (uintptr_t) LOOKUP_INV)
        *(uint32_t *) (e + (uintptr_t) addr) = v;
    else
        ((s == 0xFFFFFFFF) ? writememll_nh : writememll_eam)(addr, v);
}

#    define readmemb(s, a)          readmemb_cpu(cpu_cur, (s), (a))
#    define readmemw(s, a)          readmemw_cpu(cpu_cur, (s), (a))
#    define readmeml(s, a)          readmeml_cpu(cpu_cur, (s), (a))
#    define readmemq(s, a)          readmemq_cpu(cpu_cur, (s), (a))
/* The same for geteab() and its like, which had no operand pointer to use:
   the call says so. */
#    define readmemb_ea(s, a)       readmemb_ea_cpu(cpu_cur, (s), (a))
#    define readmemw_ea(s, a)       readmemw_ea_cpu(cpu_cur, (s), (a))
#    define readmeml_ea(s, a)       readmeml_ea_cpu(cpu_cur, (s), (a))

#    define writememb_n(s, a, b, v) mmut_writeb(s, a, b, v)
#    define writememw_n(s, a, b, v) mmut_writew(s, a, b, v)
#    define writememl_n(s, a, b, v) mmut_writel(s, a, b, v)
#    define writememb(s, a, v)      writememb_cpu(cpu_cur, (s), (a), (v))
#    define writememw(s, a, v)      writememw_cpu(cpu_cur, (s), (a), (v))
#    define writememl(s, a, v)      writememl_cpu(cpu_cur, (s), (a), (v))
#    define writememq(s, a, v)      writememq_cpu(cpu_cur, (s), (a), (v))
/* The same for seteab() and its like when fetch_ea left no operand pointer:
   the call says so. */
#    define writememb_ea(s, a, v)   writememb_ea_cpu(cpu_cur, (s), (a), (v))
#    define writememw_ea(s, a, v)   writememw_ea_cpu(cpu_cur, (s), (a), (v))
#    define writememl_ea(s, a, v)   writememl_ea_cpu(cpu_cur, (s), (a), (v))

/* The pointer fetch_ea leaves for a store at a, or NULL. seteaw() and seteal()
   charge no misaligned store through it, but on a page holding code one is
   charged, also when that was written over and has a direct entry. */
static __inline uint32_t *
fetch_ea_w_cpu(x86_cpu_t * const cpu, uint32_t a)
{
    const uintptr_t w = cpu->_writelookup2[a >> 12];

    if ((w == (uintptr_t) LOOKUP_INV) || ((a & 3) && mem_entry_written_over(cpu->_page_lookup[a >> 12], w, a >> 12)))
        return NULL;
    return (uint32_t *) (w + a);
}
#    define fetch_ea_w(a) fetch_ea_w_cpu(cpu_cur, (a))

/* Where aligned stores to the len bytes at a, all in one 64-byte chunk, may go
   directly: the writememw() / writememl() hit, or on a page holding code
   (page_lookup) a chunk where mem_write_ramw_page() / mem_write_raml_page()
   would store the data and change no mask: no code in it, and all its bytes
   dirty (store_full_mask) or the stored ones (store_fast_mask), with no
   breakpoint armed and no entry held for the page. NULL when the C path is to
   run. *tracked is set on a page holding code, which writememwl() /
   writememll() reach: there they clear high_page, and so must the caller. */
static __inline uint8_t *
mem_direct_store_ptr(uint32_t a, uint32_t len, int *tracked)
{
    const uintptr_t w = writelookup2[a >> 12];
#    ifndef USE_GDBSTUB
    const page_t *p;
    uint32_t      c;
    uint64_t      bytes;
#    endif

    *tracked = (w == (uintptr_t) LOOKUP_INV);
    if (!*tracked)
        return (uint8_t *) (w + a);
#    ifndef USE_GDBSTUB
    p = page_lookup[a >> 12];
    if (!p || cpu_dr_armed || (mem_held_num && mem_held_write_listed(a >> 12)))
        return NULL;
    c = (a >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;
    if (!((p->store_full_mask >> c) & 1)) {
        bytes = (((uint64_t) 1 << len) - 1) << (a & PAGE_BYTE_MASK_MASK);
        if (!((p->store_fast_mask >> c) & 1) || ((p->byte_dirty_mask[c] & bytes) != bytes))
            return NULL;
    }
    return &p->mem[a & 0xfff];
#    else
    return NULL;
#    endif
}

/* With paging off and no debug register breakpoint armed, do_mmutranslate()
   has nothing to do: the _no_mmut accessors only read the addresses it fills
   in while paging is on. */
#    define do_mmut_needed() ((cr0 >> 31) || cpu_dr_armed)

#    define do_mmut_rb(s, a, b)  do_mmut_hit(&mmut_hit_r, &mmut_hit_r_page, 0, s, a, b, 1, 0)
#    define do_mmut_rw(s, a, b)  do_mmut_hit(&mmut_hit_r, &mmut_hit_r_page, 0, s, a, b, 2, 0)
#    define do_mmut_rl(s, a, b)  do_mmut_hit(&mmut_hit_r, &mmut_hit_r_page, 0, s, a, b, 4, 0)
#    define do_mmut_rb2(s, a, b) do_mmut_hit(&mmut_hit_r2, &mmut_hit_r2_page, 1048576, s, a, b, 1, 0)
#    define do_mmut_rw2(s, a, b) do_mmut_hit(&mmut_hit_r2, &mmut_hit_r2_page, 1048576, s, a, b, 2, 0)
#    define do_mmut_rl2(s, a, b) do_mmut_hit(&mmut_hit_r2, &mmut_hit_r2_page, 1048576, s, a, b, 4, 0)

#    define do_mmut_wb(s, a, b)  do_mmut_hit(&mmut_hit_w, &mmut_hit_w_page, 0, s, a, b, 1, 1)
#    define do_mmut_ww(s, a, b)  do_mmut_hit(&mmut_hit_w, &mmut_hit_w_page, 0, s, a, b, 2, 1)
#    define do_mmut_wl(s, a, b)  do_mmut_hit(&mmut_hit_w, &mmut_hit_w_page, 0, s, a, b, 4, 1)

/* do_mmut_*() leaves the lookup entry it found and used in place of a walk
   in mmut_hit_r, mmut_hit_r2 (the compare operand's reads, second read set)
   or mmut_hit_w (mem.h), and its virtual page in the matching _page, or
   LOOKUP_INV when it walked or made no test. The
   readmem*_n() or writemem*_n() access that follows uses that entry and
   does not test the table again: a flush from another thread between the
   two would otherwise leave the access with neither an entry nor a walked
   address. When it uses an entry, b[0] is MMUT_UNWALKED (mem.h): if a flush
   or an eviction on the CPU thread drops the entry before the access, the
   access walks then. */

static __inline void
do_mmut_hit(uintptr_t *hit, uint32_t *hit_page, uint32_t set, uint32_t s, uint32_t a, uint32_t *b, int num, int write)
{
    const uint32_t addr = s + a;
    uintptr_t      e;

    *hit = (uintptr_t) LOOKUP_INV;
    if (!do_mmut_needed())
        return;
    if (write)
        e = *(volatile uintptr_t *) &writelookup2[addr >> 12];
    else
        e = *(volatile uintptr_t *) &readlookup2[set | (addr >> 12)];
    if ((e != (uintptr_t) LOOKUP_INV) && (s != 0xFFFFFFFF) && !(addr & (num - 1))) {
        b[0]      = MMUT_UNWALKED;
        *hit      = e;
        *hit_page = addr >> 12;
    } else if (s == 0xFFFFFFFF)
        do_mmutranslate_nh(addr, b, num, write);
    else if (set)
        do_mmutranslate_set2(addr, b, num, write);
    else
        do_mmutranslate(addr, b, num, write);
}

static __inline uint8_t
mmut_readb(uintptr_t hit, uint32_t set, uint32_t s, uint32_t a, uint32_t b)
{
    const uint32_t addr = s + a;

    if (hit == (uintptr_t) LOOKUP_INV)
        hit = *(volatile uintptr_t *) &readlookup2[set | (addr >> 12)];
    if ((hit == (uintptr_t) LOOKUP_INV) || (s == 0xFFFFFFFF))
        return ((s == 0xFFFFFFFF) ? readmembl_no_mmut_nh : readmembl_no_mmut)(addr, b);
    return *(uint8_t *) (hit + (uintptr_t) addr);
}

static __inline uint16_t
mmut_readw(uintptr_t hit, uint32_t set, uint32_t s, uint32_t a, uint32_t *b)
{
    const uint32_t addr = s + a;

    if (hit == (uintptr_t) LOOKUP_INV)
        hit = *(volatile uintptr_t *) &readlookup2[set | (addr >> 12)];
    if ((hit == (uintptr_t) LOOKUP_INV) || (s == 0xFFFFFFFF) || (addr & 1))
        return ((s == 0xFFFFFFFF) ? readmemwl_no_mmut_nh : readmemwl_no_mmut)(addr, b);
    return *(uint16_t *) (hit + (uintptr_t) addr);
}

static __inline uint32_t
mmut_readl(uintptr_t hit, uint32_t set, uint32_t s, uint32_t a, uint32_t *b)
{
    const uint32_t addr = s + a;

    if (hit == (uintptr_t) LOOKUP_INV)
        hit = *(volatile uintptr_t *) &readlookup2[set | (addr >> 12)];
    if ((hit == (uintptr_t) LOOKUP_INV) || (s == 0xFFFFFFFF) || (addr & 3))
        return ((s == 0xFFFFFFFF) ? readmemll_no_mmut_nh : readmemll_no_mmut)(addr, b);
    return *(uint32_t *) (hit + (uintptr_t) addr);
}

static __inline void
mmut_writeb(uint32_t s, uint32_t a, uint32_t b, uint8_t v)
{
    const uint32_t addr = s + a;
    uintptr_t      hit  = mmut_hit_w;

    if (hit == (uintptr_t) LOOKUP_INV)
        hit = *(volatile uintptr_t *) &writelookup2[addr >> 12];
    if ((hit == (uintptr_t) LOOKUP_INV) || (s == 0xFFFFFFFF))
        ((s == 0xFFFFFFFF) ? writemembl_no_mmut_nh : writemembl_no_mmut)(addr, b, v);
    else
        *(uint8_t *) (hit + (uintptr_t) addr) = v;
}

static __inline void
mmut_writew(uint32_t s, uint32_t a, uint32_t *b, uint16_t v)
{
    const uint32_t addr = s + a;
    uintptr_t      hit  = mmut_hit_w;

    if (hit == (uintptr_t) LOOKUP_INV)
        hit = *(volatile uintptr_t *) &writelookup2[addr >> 12];
    if ((hit == (uintptr_t) LOOKUP_INV) || (s == 0xFFFFFFFF) || (addr & 1))
        ((s == 0xFFFFFFFF) ? writememwl_no_mmut_nh : writememwl_no_mmut)(addr, b, v);
    else
        *(uint16_t *) (hit + (uintptr_t) addr) = v;
}

static __inline void
mmut_writel(uint32_t s, uint32_t a, uint32_t *b, uint32_t v)
{
    const uint32_t addr = s + a;
    uintptr_t      hit  = mmut_hit_w;

    if (hit == (uintptr_t) LOOKUP_INV)
        hit = *(volatile uintptr_t *) &writelookup2[addr >> 12];
    if ((hit == (uintptr_t) LOOKUP_INV) || (s == 0xFFFFFFFF) || (addr & 3))
        ((s == 0xFFFFFFFF) ? writememll_no_mmut_nh : writememll_no_mmut)(addr, b, v);
    else
        *(uint32_t *) (hit + (uintptr_t) addr) = v;
}
#endif

/* readmemb() of an immediate in the instruction stream: a code fetch, which
   the window after RESET leaves unmasked (mem_a20_reset_line, mem.c). The
   fetch mark is set for this one read and cleared after it, whatever the
   read does. */
static __inline uint8_t
readmemb_fetch(uint32_t s, uint32_t a)
{
    uint8_t ret;

    if (!mem_a20_reset_line)
        return readmemb(s, a);
    mem_a20_reset_line_fetch = 1;
    ret                      = readmemb(s, a);
    mem_a20_reset_line_fetch = 0;
    return ret;
}

#define check_io_perm(port, size)                                    \
    if (msw & 1 && ((CPL > IOPL) || (cpu_state.eflags & VM_FLAG))) { \
        int tempi = checkio(port, (1 << size) - 1);                  \
        if (cpu_state.abrt)                                          \
            return 1;                                                \
        if (tempi) {                                                 \
            if (cpu_state.eflags & VM_FLAG)                          \
                x86gpf_expected(NULL, 0);                            \
            else                                                     \
                x86gpf(NULL, 0);                                     \
            return 1;                                                \
        }                                                            \
    }

/* An operand outside its segment's limit: #SS(0) through SS, #GP(0)
   through the others, in every mode ("Protected Mode Exceptions" and
   "Real-Address Mode Exceptions" of each instruction, 243191). */
#define SEG_LIMIT_FAULT(chseg)              \
    do {                                    \
        if ((chseg) == &cpu_state.seg_ss)   \
            x86ss(NULL, 0);                 \
        else                                \
            x86gpf("Limit check", 0);       \
    } while (0)

/* Data that may not be written: read-only data, or code in protected mode
   (#GP(0)). CHECK_WRITE_COMMON's type test, made before an instruction
   reads what it will write, so one that ends up writing nothing (a shift
   or rotate by 0) faults all the same, as the compiled code does. */
#define SEG_NOT_WRITABLE(seg) \
    (!((seg)->access & 2) || ((msw & 1) && !(cpu_state.eflags & VM_FLAG) && ((seg)->access & 8)))

/* A null selector also leaves base 0xffffffff (loadseg()), which the access
   reads anyway: the mark is read only for a segment with that base, which a
   descriptor can hold too */
#define SEG_IS_NULL(seg) (((seg)->base == 0xffffffff) && (seg)->null_sel)

#define SEG_CHECK_READ(seg)                  \
    do {                                     \
        if (SEG_IS_NULL(seg)) {              \
            x86gpf("Segment can't read", 0); \
            return 1;                        \
        }                                    \
    } while (0)

#define SEG_CHECK_READ_REP(seg)          \
    if (SEG_IS_NULL(seg)) {              \
        x86gpf("Segment can't read", 0); \
        break;                           \
    }

#define SEG_CHECK_WRITE(seg)                                 \
    do {                                                     \
        if (SEG_IS_NULL(seg) || SEG_NOT_WRITABLE(seg)) {     \
            x86gpf("Segment can't write", 0);                \
            return 1;                                        \
        }                                                    \
    } while (0)

#define SEG_CHECK_WRITE_REP(seg)                     \
    if (SEG_IS_NULL(seg) || SEG_NOT_WRITABLE(seg)) { \
        x86gpf("Segment can't write", 0);            \
        break;                                       \
    }

#define CHECK_READ(chseg, low, high)                                                  \
    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG) && (((chseg)->access & 10) == 8)) { \
        x86gpf("Execute-only (READ)", 0);                                             \
        return 1;                                                                     \
    }                                                                                 \
    if ((low < (chseg)->limit_low) || (high > (chseg)->limit_high)) {                 \
        SEG_LIMIT_FAULT(chseg);                                                       \
        return 1;                                                                     \
    }                                                                                 \
    if (msw & 1 && !(cpu_state.eflags & VM_FLAG) && !((chseg)->access & 0x80)) {                                                                       \
        if ((chseg) == &cpu_state.seg_ss)                                                                                                              \
            x86ss(NULL, (chseg)->seg & 0xfffc);                                                                                                        \
        else                                                                                                                                           \
            x86np("Read from seg not present", (chseg)->seg & 0xfffc);                                                                                 \
        return 1;                                                                                                                                      \
    }

/* A memory operand of n bytes, read by its handler directly rather than
   through geteab/w/l/q: the whole of it is checked before any of it is
   read, as CHECK_READ checks a range. */
#define CHECK_READ_EA(n) CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + (n) - 1)

/* Both ends of the n bytes from eaaddr present and readable (n is at most
   512, so two pages at most), before an instruction loading state from them
   (FLDENV, FRSTOR, FXRSTOR) changes any of it: a page fault part way through
   leaves the FPU as it was. "A program-state change does not normally
   accompany a page-fault exception" (SDM 1999 vol. 3, 5.12). */
#define PROBE_READ_EA(n)                                               \
    do {                                                               \
        if (cr0 & 0x80000000) {                                        \
            const uint32_t probe_lo_ = easeg + cpu_state.eaaddr;       \
            const uint32_t probe_hi_ = probe_lo_ + (n) - 1;            \
                                                                       \
            mmutranslatereal(probe_lo_, 0);                            \
            if (!cpu_state.abrt && ((probe_lo_ ^ probe_hi_) & ~0xfff)) \
                mmutranslatereal(probe_hi_, 0);                        \
            if (cpu_state.abrt)                                        \
                return 1;                                              \
        }                                                              \
    } while (0)

#define CHECK_READ_REP(chseg, low, high)                                         \
    if ((low < (chseg)->limit_low) || (high > (chseg)->limit_high)) {            \
        SEG_LIMIT_FAULT(chseg);                                                  \
        break;                                                                   \
    }                                                                            \
    if (msw & 1 && !(cpu_state.eflags & VM_FLAG) && !((chseg)->access & 0x80)) { \
        if ((chseg) == &cpu_state.seg_ss)                                        \
            x86ss(NULL, (chseg)->seg & 0xfffc);                                  \
        else                                                                     \
            x86np("Read from seg not present", (chseg)->seg & 0xfffc);           \
        break;                                                                   \
    }

#define CHECK_WRITE_COMMON(chseg, low, high)                          \
    if (SEG_NOT_WRITABLE(chseg)) {                                    \
        x86gpf("Segment can't write", 0);                             \
        return 1;                                                     \
    }                                                                 \
    if ((low < (chseg)->limit_low) || (high > (chseg)->limit_high)) { \
        SEG_LIMIT_FAULT(chseg);                                       \
        return 1;                                                     \
    }                                                                 \
    if (msw & 1 && !(cpu_state.eflags & VM_FLAG) && !((chseg)->access & 0x80)) {                                                                                         \
        if ((chseg) == &cpu_state.seg_ss)                                                                                                                                \
            x86ss(NULL, (chseg)->seg & 0xfffc);                                                                                                                          \
        else                                                                                                                                                             \
            x86np("Write to seg not present", (chseg)->seg & 0xfffc);                                                                                                    \
        return 1;                                                                                                                                                        \
    }

#define CHECK_WRITE(chseg, low, high) \
    CHECK_WRITE_COMMON(chseg, low, high)

/* A memory operand of n bytes written by its handler directly rather than
   through seteab/w/l/q: the whole of it is checked before any of it is
   written. */
#define CHECK_WRITE_EA(n) CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + (n) - 1)

#define CHECK_WRITE_2OP(chseg, low, high, low2, high2)                                                                                \
    if (SEG_NOT_WRITABLE(chseg)) {                                                                                                    \
        x86gpf("Segment can't write", 0);                                                                                             \
        return 1;                                                                                                                     \
    }                                                                                                                                 \
    if ((low < (chseg)->limit_low) || (high > (chseg)->limit_high) || (low2 < (chseg)->limit_low) || (high2 > (chseg)->limit_high)) { \
        SEG_LIMIT_FAULT(chseg);                                                                                                       \
        return 1;                                                                                                                     \
    }                                                                                                                                 \
    if (msw & 1 && !(cpu_state.eflags & VM_FLAG) && !((chseg)->access & 0x80)) {                                                                                         \
        if ((chseg) == &cpu_state.seg_ss)                                                                                                                                \
            x86ss(NULL, (chseg)->seg & 0xfffc);                                                                                                                          \
        else                                                                                                                                                             \
            x86np("Write to seg not present", (chseg)->seg & 0xfffc);                                                                                                    \
        return 1;                                                                                                                                                        \
    }

#define CHECK_WRITE_REP(chseg, low, high)                             \
    if (SEG_NOT_WRITABLE(chseg)) {                                    \
        x86gpf("Segment can't write (REP)", 0);                       \
        break;                                                        \
    }                                                                 \
    if ((low < (chseg)->limit_low) || (high > (chseg)->limit_high)) { \
        SEG_LIMIT_FAULT(chseg);                                       \
        break;                                                        \
    }                                                                 \
    if (msw & 1 && !(cpu_state.eflags & VM_FLAG) && !((chseg)->access & 0x80)) {                                                                                         \
        if ((chseg) == &cpu_state.seg_ss)                                                                                                                                \
            x86ss(NULL, (chseg)->seg & 0xfffc);                                                                                                                          \
        else                                                                                                                                                             \
            x86np("Write (REP) to seg not present", (chseg)->seg & 0xfffc);                                                                                              \
        break;                                                                                                                                                           \
    }

#define NOTRM                                         \
    if (!(msw & 1) || (cpu_state.eflags & VM_FLAG)) { \
        x86_int(6);                                   \
        return 1;                                     \
    }

#ifdef OPS_286_386
/* TODO: Introduce functions to read exec. */
static __inline uint8_t
fastreadb(uint32_t a)
{
    uint8_t ret;
    cpu_read_type = 1;
    ret = readmembl_2386(a);
    cpu_read_type = 4;
    if (cpu_state.abrt)
        return 0;
    return ret;
}

static __inline uint16_t
fastreadw(uint32_t a)
{
    uint16_t ret;
    cpu_read_type = 1;
    ret = readmemwl_2386(a);
    cpu_read_type = 4;
    if (cpu_state.abrt)
        return 0;
    return ret;
}

static __inline uint32_t
fastreadl(uint32_t a)
{
    uint32_t ret;
    cpu_read_type = 1;
    ret = readmemll_2386(a);
    cpu_read_type = 4;
    if (cpu_state.abrt)
        return 0;
    return ret;
}
#else
/* A code fetch getpccache() hands to the read handlers. In the window after
   RESET the fetch mark is set for this one read and cleared after it,
   whatever the read does, so that only it reads the reset line unmasked
   (mem_a20_reset_line, mem.c). */
static __inline uint8_t
readmembl_fetch(uint32_t a)
{
    uint8_t ret;

    if (!mem_a20_reset_line)
        return readmembl_nh(a);
    mem_a20_reset_line_fetch = 1;
    ret                      = readmembl_nh(a);
    mem_a20_reset_line_fetch = 0;
    return ret;
}

static __inline uint16_t
readmemwl_fetch(uint32_t a)
{
    uint16_t ret;

    if (!mem_a20_reset_line)
        return readmemwl_nh(a);
    mem_a20_reset_line_fetch = 1;
    ret                      = readmemwl_nh(a);
    mem_a20_reset_line_fetch = 0;
    return ret;
}

static __inline uint32_t
readmemll_fetch(uint32_t a)
{
    uint32_t ret;

    if (!mem_a20_reset_line)
        return readmemll_nh(a);
    mem_a20_reset_line_fetch = 1;
    ret                      = readmemll_nh(a);
    mem_a20_reset_line_fetch = 0;
    return ret;
}

static __attribute__((noinline, unused)) uint8_t
fastreadb_slow(uint32_t a)
{
    uint8_t *t = getpccache(a);
    if (cpu_state.abrt)
        return 0;
    if (t == NULL)
        return readmembl_fetch(a);
    pccache  = a >> 12;
    pccache2 = t;

    return *((uint8_t *) (((uintptr_t) &pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &pccache2[0] & 0xffffffff00000000ULL)));
}

static __attribute__((always_inline)) inline uint8_t
fastreadb_cpu(x86_cpu_t * const cpu, uint32_t a)
{
    if ((a >> 12) == cpu->_pccache)
        return *((uint8_t *) (((uintptr_t) &cpu->_pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &cpu->_pccache2[0] & 0xffffffff00000000ULL)));
    return fastreadb_slow(a);
}
#define fastreadb(a) fastreadb_cpu(cpu_cur, (a))

static __attribute__((noinline, unused)) uint16_t
fastreadw_slow(uint32_t a)
{
    uint8_t *t;
    uint16_t val;
    if ((a & 0xFFF) > 0xFFE) {
        val = fastreadb(a);
        val |= (fastreadb(a + 1) << 8);
        return val;
    }
    t = getpccache(a);
    if (cpu_state.abrt)
        return 0;
    if (t == NULL)
        return readmemwl_fetch(a);

    pccache  = a >> 12;
    pccache2 = t;

    return *((uint16_t *) (((uintptr_t) &pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &pccache2[0] & 0xffffffff00000000ULL)));
}

static __attribute__((always_inline)) inline uint16_t
fastreadw_cpu(x86_cpu_t * const cpu, uint32_t a)
{
    if (((a & 0xFFF) <= 0xFFE) && ((a >> 12) == cpu->_pccache))
        return *((uint16_t *) (((uintptr_t) &cpu->_pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &cpu->_pccache2[0] & 0xffffffff00000000ULL)));
    return fastreadw_slow(a);
}
#define fastreadw(a) fastreadw_cpu(cpu_cur, (a))

static __attribute__((noinline, unused)) uint32_t
fastreadl_slow(uint32_t a)
{
    uint8_t *t;
    uint32_t val;
    if ((a & 0xFFF) < 0xFFD) {
        t = getpccache(a);
        if (cpu_state.abrt)
            return 0;
        if (t == NULL)
            return readmemll_fetch(a);
        pccache2 = t;
        pccache  = a >> 12;

        return *((uint32_t *) (((uintptr_t) &pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &pccache2[0] & 0xffffffff00000000ULL)));
    }
    val = fastreadw(a);
    val |= ((uint32_t) fastreadw(a + 2) << 16);
    return val;
}

static __attribute__((always_inline)) inline uint32_t
fastreadl_cpu(x86_cpu_t * const cpu, uint32_t a)
{
    if (((a & 0xFFF) < 0xFFD) && ((a >> 12) == cpu->_pccache))
        return *((uint32_t *) (((uintptr_t) &cpu->_pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &cpu->_pccache2[0] & 0xffffffff00000000ULL)));
    return fastreadl_slow(a);
}
#define fastreadl(a) fastreadl_cpu(cpu_cur, (a))
#endif

static uint32_t get_ram_ptr_none[2];

static __inline void *
get_ram_ptr(uint32_t a)
{
    if ((a >> 12) == pccache)
        return (void *) (((uintptr_t) &pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &pccache2[0] & 0xffffffff00000000ULL));
    else {
        uint8_t *t = getpccache(a);
        /* Device memory has no host copy; the block that asked is dropped
           (cpu_fetch_device), so it only needs somewhere harmless to point. */
        if (t == NULL)
            return (void *) &get_ram_ptr_none;
        return (void *) (((uintptr_t) &t[a] & 0x00000000ffffffffULL) | ((uintptr_t) &t[0] & 0xffffffff00000000ULL));
    }
}

extern int opcode_has_modrm[256];
extern int opcode_length[256];
extern int opcode_min_length[256];
#define x86_int_sw_iopl_exempt (cpu_cur->_x86_int_sw_iopl_exempt)

#ifdef OPS_286_386
static __inline uint16_t
fastreadw_fetch(uint32_t a)
{
    uint16_t ret;

    cpu_old_paging = (cpu_flush_pending == 2);
    if ((a & 0xFFF) > 0xFFE) {
        ret = fastreadb(a);
        if (!cpu_state.abrt && (opcode_length[ret & 0xff] > 1))
            ret |= ((uint16_t) fastreadb(a + 1) << 8);
    } else if (cpu_state.abrt)
        ret = 0;
    else {
        cpu_read_type = 1;
        ret = readmemwl_2386(a);
        cpu_read_type = 4;
    }
    cpu_old_paging = 0;

    return ret;
}

static __inline uint32_t
fastreadl_fetch(uint32_t a)
{
    uint32_t ret;

    if (cpu_16bitbus || ((a & 0xFFF) > 0xFFC)) {
        ret = fastreadw_fetch(a);
        if (!cpu_state.abrt && (opcode_length[ret & 0xff] > 2))
            ret |= ((uint32_t) fastreadw(a + 2) << 16);
    } else if (cpu_state.abrt)
        ret = 0;
    else {
        cpu_read_type = 1;
        cpu_old_paging = (cpu_flush_pending == 2);
        ret = readmemll_2386(a);
        cpu_old_paging = 0;
        cpu_read_type = 4;
    }

    return ret;
}
#else
static __inline uint16_t
fastreadw_fetch(uint32_t a)
{
    uint8_t *t;
    uint16_t val;
    if ((a & 0xFFF) > 0xFFE) {
        val = fastreadb(a);
        if (opcode_length[val & 0xff] > 1)
            val |= (fastreadb(a + 1) << 8);
        return val;
    }
    if ((a >> 12) == pccache)
        return *((uint16_t *) (((uintptr_t) &pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &pccache2[0] & 0xffffffff00000000ULL)));
    t = getpccache(a);
    if (cpu_state.abrt)
        return 0;
    if (t == NULL)
        return readmemwl_fetch(a);

    pccache  = a >> 12;
    pccache2 = t;

    return *((uint16_t *) (((uintptr_t) &pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &pccache2[0] & 0xffffffff00000000ULL)));

}

static __attribute__((noinline, unused)) uint32_t
fastreadl_fetch_slow(uint32_t a)
{
    uint8_t *t;
    uint32_t val;
    if ((a & 0xFFF) < 0xFFD) {
        if ((a >> 12) != pccache) {
            t = getpccache(a);
            if (cpu_state.abrt)
                return 0;
            if (t == NULL)
                return readmemll_fetch(a);
            pccache2 = t;
            pccache  = a >> 12;
        }
        return *((uint32_t *) (((uintptr_t) &pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &pccache2[0] & 0xffffffff00000000ULL)));
    }
    val = fastreadw_fetch(a);
    if (opcode_length[val & 0xff] > 2)
        val |= ((uint32_t) fastreadw(a + 2) << 16);
    return val;
}

/* The fetch from the cached code page is inline: the out of line part holds
   the frame only a miss or a fetch at the page's end needs, and it tests the
   page again, so its path is unchanged. */
static __attribute__((always_inline)) inline uint32_t
fastreadl_fetch_cpu(x86_cpu_t * const cpu, uint32_t a)
{
    if (((a & 0xFFF) < 0xFFD) && ((a >> 12) == cpu->_pccache))
        return *((uint32_t *) (((uintptr_t) &cpu->_pccache2[a] & 0x00000000ffffffffULL) | ((uintptr_t) &cpu->_pccache2[0] & 0xffffffff00000000ULL)));
    return fastreadl_fetch_slow(a);
}
#define fastreadl_fetch(a) fastreadl_fetch_cpu(cpu_cur, (a))
#endif

/* A memory operand of n bytes must lie inside its segment, whatever the
   instruction then does with it: a shift or rotate by 0 and a BT reading
   past the limit fault as a MOV does (243191, the exceptions of each
   instruction). Raises the fault and answers 1 when it doesn't. */
static __inline int
ea_outside_limit_cpu(x86_cpu_t * const cpu_cur, uint32_t n)
{
    const x86seg  *s    = cpu_state.ea_seg;
    /* 64-bit so that an operand ending at or past 0xffffffff is correctly
       seen as out of range instead of silently wrapping to a low address. */
    const uint64_t high = (uint64_t) cpu_state.eaaddr + n - 1;

    if ((cpu_state.eaaddr >= s->limit_low) && (high <= s->limit_high))
        return 0;
    SEG_LIMIT_FAULT(s);
    return 1;
}
#define ea_outside_limit(n) ea_outside_limit_cpu(cpu_cur, (n))

#ifdef OPS_286_386
static __inline uint8_t
getbyte(void)
{
    uint8_t ret;
    cpu_state.pc++;
    cpu_old_paging = (cpu_flush_pending == 2);
    ret = fastreadb(cs + (cpu_state.pc - 1));
    cpu_old_paging = 0;
    return ret;

}

static __inline uint16_t
getword(void)
{
    uint16_t ret;
    cpu_state.pc += 2;
    cpu_old_paging = (cpu_flush_pending == 2);
    ret = fastreadw(cs + (cpu_state.pc - 2));
    cpu_old_paging = 0;
    return ret;
}

static __inline uint32_t
getlong(void)
{
    uint32_t ret;
    cpu_state.pc += 4;
    cpu_old_paging = (cpu_flush_pending == 2);
    ret = fastreadl(cs + (cpu_state.pc - 4));
    cpu_old_paging = 0;
    return ret;
}

static __inline uint64_t
getquad(void)
{
    uint64_t ret;
    cpu_state.pc += 8;
    cpu_old_paging = (cpu_flush_pending == 2);
    ret = fastreadl(cs + (cpu_state.pc - 8)) | ((uint64_t) fastreadl(cs + (cpu_state.pc - 4)) << 32);
    cpu_old_paging = 0;
    return ret;
}

static __inline uint8_t
geteab(void)
{
    if (cpu_mod == 3)
        return (cpu_rm & 4) ? cpu_state.regs[cpu_rm & 3].b.h : cpu_state.regs[cpu_rm & 3].b.l;
    if (ea_outside_limit(1))
        return 0;
    return readmemb(easeg, cpu_state.eaaddr);
}

static __inline uint16_t
geteaw(void)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].w;
    if (ea_outside_limit(2))
        return 0;
    return readmemw(easeg, cpu_state.eaaddr);
}

static __inline uint32_t
geteal16(void)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].l;
    if (ea_outside_limit(4))
        return 0;
    return readmemw(easeg, cpu_state.eaaddr) |
           ((uint32_t) readmemw(easeg, cpu_state.eaaddr + 2) << 16);
}

static __inline uint32_t
geteal(void)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].l;
    if (ea_outside_limit(4))
        return 0;
    return readmeml(easeg, cpu_state.eaaddr);
}

static __inline uint64_t
geteaq(void)
{
    if (ea_outside_limit(8))
        return 0;
    return readmemq(easeg, cpu_state.eaaddr);
}

static __inline uint8_t
geteab_mem(void)
{
    if (ea_outside_limit(1))
        return 0;
    return readmemb(easeg, cpu_state.eaaddr);
}
static __inline uint16_t
geteaw_mem(void)
{
    if (ea_outside_limit(2))
        return 0;
    return readmemw(easeg, cpu_state.eaaddr);
}
static __inline uint32_t
geteal_mem(void)
{
    if (ea_outside_limit(4))
        return 0;
    return readmeml(easeg, cpu_state.eaaddr);
}

static __inline int
seteaq_cwc(void)
{
    /* All eight bytes, as compiled MOVQ checks them */
    CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, (uint64_t) cpu_state.eaaddr + 7);
    return 0;
}

static __inline void
seteaq(uint64_t v)
{
    if (seteaq_cwc())
        return;
    writememql(easeg + cpu_state.eaaddr, v);
}

/* For the bit operations, which clear the operand pointers. */
#    define geteaw_noptr() geteaw()
#    define geteal_noptr() geteal()
#    define seteaw_noptr(v) seteaw(v)
#    define seteal_noptr(v) seteal(v)

#    define seteab(v)                                                                 \
        if (cpu_mod != 3) {                                                           \
            CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr); \
            writemembl_2386(easeg + cpu_state.eaaddr, v);                             \
        } else if (cpu_rm & 4)                                                        \
            cpu_state.regs[cpu_rm & 3].b.h = v;                                       \
        else                                                                          \
            cpu_state.regs[cpu_rm].b.l = v
#    define seteaw(v)                                                                     \
        if (cpu_mod != 3) {                                                               \
            CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1); \
            writememwl_2386(easeg + cpu_state.eaaddr, v);                                 \
        } else                                                                            \
            cpu_state.regs[cpu_rm].w = v
#    define seteal16(v)                                                                       \
        do {                                                                                  \
            if (cpu_mod != 3) {                                                               \
                CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3); \
                writememwl_2386(easeg + cpu_state.eaaddr, v);                                 \
                if (!cpu_state.abrt) {                                                        \
                    writememwl_2386(easeg + cpu_state.eaaddr + 2, v >> 16);                   \
                }                                                                             \
            } else                                                                            \
                cpu_state.regs[cpu_rm].l = v;                                                 \
        } while (0)
#    define seteal(v)                                                                     \
        if (cpu_mod != 3) {                                                               \
            CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3); \
            writememll_2386(easeg + cpu_state.eaaddr, v);                                 \
        } else                                                                            \
            cpu_state.regs[cpu_rm].l = v

#    define seteab_mem(v) writemembl_2386(easeg + cpu_state.eaaddr, v);
#    define seteaw_mem(v) writememwl_2386(easeg + cpu_state.eaaddr, v);
#    define seteal_mem(v) writememll_2386(easeg + cpu_state.eaaddr, v);
#else
static __attribute__((always_inline)) inline uint8_t
getbyte_cpu(x86_cpu_t * const cpu_cur)
{
    cpu_state.pc++;
    return fastreadb_cpu(cpu_cur, cs + (cpu_state.pc - 1));
}
#define getbyte() getbyte_cpu(cpu_cur)

static __attribute__((always_inline)) inline uint16_t
getword_cpu(x86_cpu_t * const cpu_cur)
{
    cpu_state.pc += 2;
    return fastreadw_cpu(cpu_cur, cs + (cpu_state.pc - 2));
}
#define getword() getword_cpu(cpu_cur)

static __attribute__((always_inline)) inline uint32_t
getlong_cpu(x86_cpu_t * const cpu_cur)
{
    cpu_state.pc += 4;
    return fastreadl_cpu(cpu_cur, cs + (cpu_state.pc - 4));
}
#define getlong() getlong_cpu(cpu_cur)

static __attribute__((always_inline)) inline uint64_t
getquad_cpu(x86_cpu_t * const cpu_cur)
{
    cpu_state.pc += 8;
    return fastreadl_cpu(cpu_cur, cs + (cpu_state.pc - 8)) | ((uint64_t) fastreadl_cpu(cpu_cur, cs + (cpu_state.pc - 4)) << 32);
}
#define getquad() getquad_cpu(cpu_cur)

static __inline uint8_t
geteab_cpu(x86_cpu_t * const cpu_cur)
{
    if (cpu_mod == 3)
        return (cpu_rm & 4) ? cpu_state.regs[cpu_rm & 3].b.h : cpu_state.regs[cpu_rm & 3].b.l;
    if (ea_outside_limit_cpu(cpu_cur, 1))
        return 0;
    if (eal_r)
        return *(uint8_t *) eal_r;
    return readmemb_ea_cpu(cpu_cur, easeg, cpu_state.eaaddr);
}
#define geteab() geteab_cpu(cpu_cur)

static __inline uint16_t
geteaw_cpu(x86_cpu_t * const cpu_cur)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].w;
    if (ea_outside_limit_cpu(cpu_cur, 2))
        return 0;
    if (eal_r)
        return *(uint16_t *) eal_r;
    return readmemw_ea_cpu(cpu_cur, easeg, cpu_state.eaaddr);
}
#define geteaw() geteaw_cpu(cpu_cur)

static __inline uint32_t
geteal16_cpu(x86_cpu_t * const cpu_cur)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].l;
    if (ea_outside_limit_cpu(cpu_cur, 4))
        return 0;
    if (eal_r)
        return *eal_r;
    return readmemw_ea_cpu(cpu_cur, easeg, cpu_state.eaaddr) |
           ((uint32_t) readmemw_ea_cpu(cpu_cur, easeg, cpu_state.eaaddr + 2) << 16);
}
#define geteal16() geteal16_cpu(cpu_cur)

static __inline uint32_t
geteal_cpu(x86_cpu_t * const cpu_cur)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].l;
    if (ea_outside_limit_cpu(cpu_cur, 4))
        return 0;
    if (eal_r)
        return *eal_r;
    return readmeml_ea_cpu(cpu_cur, easeg, cpu_state.eaaddr);
}
#define geteal() geteal_cpu(cpu_cur)

static __inline uint64_t
geteaq_cpu(x86_cpu_t * const cpu_cur)
{
    if (ea_outside_limit_cpu(cpu_cur, 8))
        return 0;
    return readmemq_cpu(cpu_cur, easeg, cpu_state.eaaddr);
}
#define geteaq() geteaq_cpu(cpu_cur)

static __inline uint8_t
geteab_mem_cpu(x86_cpu_t * const cpu_cur)
{
    if (ea_outside_limit_cpu(cpu_cur, 1))
        return 0;
    if (eal_r)
        return *(uint8_t *) eal_r;
    return readmemb_ea_cpu(cpu_cur, easeg, cpu_state.eaaddr);
}
#define geteab_mem() geteab_mem_cpu(cpu_cur)

static __inline uint16_t
geteaw_mem_cpu(x86_cpu_t * const cpu_cur)
{
    if (ea_outside_limit_cpu(cpu_cur, 2))
        return 0;
    if (eal_r)
        return *(uint16_t *) eal_r;
    return readmemw_ea_cpu(cpu_cur, easeg, cpu_state.eaaddr);
}
#define geteaw_mem() geteaw_mem_cpu(cpu_cur)

static __inline uint32_t
geteal_mem_cpu(x86_cpu_t * const cpu_cur)
{
    if (ea_outside_limit_cpu(cpu_cur, 4))
        return 0;
    if (eal_r)
        return *eal_r;
    return readmeml_ea_cpu(cpu_cur, easeg, cpu_state.eaaddr);
}
#define geteal_mem() geteal_mem_cpu(cpu_cur)

static __inline int
seteaq_cwc(void)
{
    /* All eight bytes, as compiled MOVQ checks them */
    CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, (uint64_t) cpu_state.eaaddr + 7);
    return 0;
}

static __inline void
seteaq(uint64_t v)
{
    if (seteaq_cwc())
        return;
    writememq(easeg, cpu_state.eaaddr, v);
}

#    define seteab(v)                                                                 \
        if (cpu_mod != 3) {                                                           \
            CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr); \
            if (eal_w)                                                                \
                *(uint8_t *) eal_w = v;                                               \
            else                                                                      \
                writememb_ea(easeg, cpu_state.eaaddr, v);                             \
        } else if (cpu_rm & 4)                                                        \
            cpu_state.regs[cpu_rm & 3].b.h = v;                                       \
        else                                                                          \
            cpu_state.regs[cpu_rm].b.l = v
#    define seteaw(v)                                                                     \
        if (cpu_mod != 3) {                                                               \
            CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1); \
            if (eal_w)                                                                    \
                *(uint16_t *) eal_w = v;                                                  \
            else                                                                          \
                writememw_ea(easeg, cpu_state.eaaddr, v);                                 \
        } else                                                                            \
            cpu_state.regs[cpu_rm].w = v
#    define seteal16(v)                                                                       \
        do {                                                                                  \
            if (cpu_mod != 3) {                                                               \
                CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3); \
                if (eal_w)                                                                    \
                    *eal_w = v;                                                               \
                else {                                                                        \
                    writememw_ea(easeg, cpu_state.eaaddr, v);                                 \
                    if (!cpu_state.abrt) {                                                    \
                        writememw_ea(easeg, cpu_state.eaaddr + 2, v >> 16);                   \
                    }                                                                         \
                }                                                                             \
            } else                                                                            \
                cpu_state.regs[cpu_rm].l = v;                                                 \
        } while (0)
#    define seteal(v)                                                                     \
        if (cpu_mod != 3) {                                                               \
            CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3); \
            if (eal_w)                                                                    \
                *eal_w = v;                                                               \
            else                                                                          \
                writememl_ea(easeg, cpu_state.eaaddr, v);                                 \
        } else                                                                            \
            cpu_state.regs[cpu_rm].l = v

#    define seteab_mem(v)           \
        if (eal_w)                  \
            *(uint8_t *) eal_w = v; \
        else                        \
            writememb_ea(easeg, cpu_state.eaaddr, v);
#    define seteaw_mem(v)            \
        if (eal_w)                   \
            *(uint16_t *) eal_w = v; \
        else                         \
            writememw_ea(easeg, cpu_state.eaaddr, v);
#    define seteal_mem(v) \
        if (eal_w)        \
            *eal_w = v;   \
        else              \
            writememl_ea(easeg, cpu_state.eaaddr, v);

/* For the bit operations, which clear the operand pointers: the read and the
   store are the memory macros'. */
static __inline uint16_t
geteaw_noptr(void)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].w;
    if (ea_outside_limit(2))
        return 0;
    return readmemw(easeg, cpu_state.eaaddr);
}

static __inline uint32_t
geteal_noptr(void)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].l;
    if (ea_outside_limit(4))
        return 0;
    return readmeml(easeg, cpu_state.eaaddr);
}

#    define seteaw_noptr(v)                                                               \
        if (cpu_mod != 3) {                                                               \
            CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 1); \
            writememw(easeg, cpu_state.eaaddr, v);                                        \
        } else                                                                            \
            cpu_state.regs[cpu_rm].w = v
#    define seteal_noptr(v)                                                               \
        if (cpu_mod != 3) {                                                               \
            CHECK_WRITE_COMMON(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3); \
            writememl(easeg, cpu_state.eaaddr, v);                                        \
        } else                                                                            \
            cpu_state.regs[cpu_rm].l = v
#endif

#define getbytef()          \
    ((uint8_t) (fetchdat)); \
    cpu_state.pc++
#define getwordf()           \
    ((uint16_t) (fetchdat)); \
    cpu_state.pc += 2
#define getbyte2f()              \
    ((uint8_t) (fetchdat >> 8)); \
    cpu_state.pc++
#define getword2f()               \
    ((uint16_t) (fetchdat >> 8)); \
    cpu_state.pc += 2

/* The upper EFLAGS bits, as cpu_state.eflags holds them, that this CPU
   has: RF and VM on every 386, AC from the 486, VIF and VIP with VME, ID
   with CPUID. */
static __inline uint16_t
cpu_eflags_implemented(void)
{
    uint16_t mask = RF_FLAG | VM_FLAG;

    if (is486 || isibm486)
        mask |= AC_FLAG;
    if (cpu_CR4_mask & CR4_VME)
        mask |= VIF_FLAG | VIP_FLAG;
    if (CPUID)
        mask |= VID_FLAG;

    return mask;
}

/* The value a CR0 write stores. On the 386 bits 30-5 are reserved: its
   CR0 has only PG and bits 4-0 (386 DX Microprocessor Programmer's
   Reference Manual, 1990, figure 4-3, PDF p. 113; 386 SX Microprocessor
   Programmer's Reference Manual, 1989, figure 4-3, PDF p. 110). Its CR0
   read returns the reserved bits set, so a value read and written back
   would otherwise turn on the 486's NE, WP, AM, NW and CD here. */
static __inline uint32_t
cpu_cr0_write_value(uint32_t value)
{
    if (is386 && !is486 && !isibm486)
        return value & 0x8000001f;
    /* 486 and later: PE MP EM TS ET NE WP AM NW CD PG; writes to the
       reserved bits (6-15, 17, 19-28) are ignored */
    return value & 0xe005003f;
}

static __inline int
cpu_cr0_invalid(uint32_t value)
{
    if ((value & 0x80000001) == 0x80000000)
        return 1; /* PG requires PE. */

    /* On the 6x86 family, NW means Not Write-Back: NW=1 selects
       write-through caching even with CD=0 (94175 and 94329, table 2-4).
       The 5x86 instead uses NW=1 for write-back (94246, table 5-1), and so
       does the MediaGX (MediaGX MMX data book, Table 3-7).
       Intel's invalid CD/NW combination must not reject either mode. */
    if ((cpu_s->cpu_type == CPU_Cx5x86) ||
        (cpu_s->cpu_type == CPU_Cx6x86) ||
        (cpu_s->cpu_type == CPU_Cx6x86L) ||
        (cpu_s->cpu_type == CPU_Cx6x86MX) ||
        (cpu_s->cpu_type == CPU_CxGX1) ||
        (cpu_s->cpu_type == CPU_STPC))
        return 0;

    /* The Epox GXA486SG hangs if CD=0 and NW=1 is invalid. */
    return (cpu_s->cpu_type >= CPU_WINCHIP) &&
           ((value & 0x60000000) == 0x20000000);
}

/* LOCK on the 486 and later: only the forms below that write memory may
   be locked, anything else is #UD (Intel486 Programmer's Reference and
   Pentium Developer's Manual vol. 3, "LOCK prefix"). BT, CMP and TEST
   don't write, so they aren't on the list. */
static __inline int
x86_lock_opcode(int is_0f, uint8_t opcode)
{
    if (is_0f)
        return (opcode == 0xab) || (opcode == 0xb3) || (opcode == 0xbb) || (opcode == 0xba) || /* BTS BTR BTC, BT group */
               ((opcode & 0xfe) == 0xb0) || ((opcode & 0xfe) == 0xc0) || (opcode == 0xc7);    /* CMPXCHG XADD CMPXCHG8B */

    return ((opcode < 0x38) && ((opcode & 0x06) == 0x00)) || /* ADD OR ADC SBB AND SUB XOR r/m,r */
           ((opcode & 0xfc) == 0x80) || ((opcode & 0xfe) == 0x86) || ((opcode & 0xfe) == 0xf6) || ((opcode & 0xfe) == 0xfe);
}

static __inline int
x86_lock_legal(int is_0f, uint8_t opcode, uint8_t modrm)
{
    int reg = (modrm >> 3) & 7;

    if (!x86_lock_opcode(is_0f, opcode) || ((modrm & 0xc0) == 0xc0))
        return 0;

    if (is_0f) {
        if (opcode == 0xba)
            return reg >= 5; /* BTS BTR BTC imm */
        if (opcode == 0xc7)
            return reg == 1; /* CMPXCHG8B */
        return 1;
    }

    switch (opcode) {
        case 0x80 ... 0x83:
            return reg != 7; /* not CMP */
        case 0xf6 ... 0xf7:
            return (reg == 2) || (reg == 3); /* NOT NEG */
        case 0xfe ... 0xff:
            return reg <= 1; /* INC DEC */
        default:
            return 1;
    }
}

#endif

/* Resume Flag handling. */

int cpu_386_check_instruction_fault(void);
