/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          808x CPU emulation, mostly ported from reenigne's XTCE, which
 *          is cycle-accurate.
 *
 * Authors: Andrew Jenner, <https://www.reenigne.org>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2015-2020 Andrew Jenner.
 *          Copyright 2016-2020 Miran Grca.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include "cpu.h"
#include "x86.h"
#include "i8080.h"
#include <86box/i8018x.h>
#include <86box/machine.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/ppi.h>
#include <86box/timer.h>
#include <86box/gdbstub.h>
#include <86box/debugger.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include "x86_interrupt.h"
#include "vx0_biu.h"
#include "xtce_86box.h"

/* Per-CPU bus/platform dispatch helpers. */
static __inline uint8_t
bus_read_mem_b(x86_cpu_t *cpu, uint32_t addr)
{
    if (cpu->_bus.read_mem_b != NULL)
        return cpu->_bus.read_mem_b(addr, cpu->_bus.priv);
    return read_mem_b(addr);
}

static __inline uint16_t
bus_read_mem_w(x86_cpu_t *cpu, uint32_t addr)
{
    if (cpu->_bus.read_mem_w != NULL)
        return cpu->_bus.read_mem_w(addr, cpu->_bus.priv);
    return read_mem_w(addr);
}

static __inline void
bus_write_mem_b(x86_cpu_t *cpu, uint32_t addr, uint8_t val)
{
    if (cpu->_bus.write_mem_b != NULL)
        cpu->_bus.write_mem_b(addr, val, cpu->_bus.priv);
    else
        write_mem_b(addr, val);
}

static __inline void
bus_write_mem_w(x86_cpu_t *cpu, uint32_t addr, uint16_t val)
{
    if (cpu->_bus.write_mem_w != NULL)
        cpu->_bus.write_mem_w(addr, val, cpu->_bus.priv);
    else
        write_mem_w(addr, val);
}

static __inline uint8_t
bus_inb(x86_cpu_t *cpu, uint16_t port)
{
    if (cpu->_bus.inb != NULL)
        return cpu->_bus.inb(port, cpu->_bus.priv);
    return inb(port);
}

static __inline uint16_t
bus_inw(x86_cpu_t *cpu, uint16_t port)
{
    if (cpu->_bus.inw != NULL)
        return cpu->_bus.inw(port, cpu->_bus.priv);
    return inw(port);
}

static __inline void
bus_outb(x86_cpu_t *cpu, uint16_t port, uint8_t val)
{
    if (cpu->_bus.outb != NULL)
        cpu->_bus.outb(port, val, cpu->_bus.priv);
    else
        outb(port, val);
}

static __inline void
bus_outw(x86_cpu_t *cpu, uint16_t port, uint16_t val)
{
    if (cpu->_bus.outw != NULL)
        cpu->_bus.outw(port, val, cpu->_bus.priv);
    else
        outw(port, val);
}

static __inline int
bus_pcb_pending(x86_cpu_t *cpu)
{
    if (cpu->_i8018x_pcb != NULL)
        return i8018x_pcb_icu_pending_dev(cpu->_i8018x_pcb);
    if (cpu->_is_main_cpu && i8018x_pcb_current != NULL)
        return i8018x_pcb_icu_pending();
    return 0;
}

static __inline int
bus_pcb_take(x86_cpu_t *cpu, int *type)
{
    if (cpu->_i8018x_pcb != NULL)
        return i8018x_pcb_icu_take_dev(cpu->_i8018x_pcb, type);
    if (cpu->_is_main_cpu && i8018x_pcb_current != NULL)
        return i8018x_pcb_icu_take(type);
    return 0;
}

static __inline int
bus_int_pending(x86_cpu_t *cpu)
{
    if (cpu->_bus.int_pending != NULL)
        return cpu->_bus.int_pending(cpu->_bus.priv);
    if (cpu->_is_main_cpu)
        return x86_external_interrupt_pending();
    return 0;
}

static __inline int
bus_int_ack(x86_cpu_t *cpu)
{
    if (cpu->_bus.int_ack != NULL)
        return cpu->_bus.int_ack(cpu->_bus.priv);
    if (cpu->_is_main_cpu) {
        if (!cascade)
            return pic_irq_ack_instance(pic.int_pending ? &pic : &pic2);
        return pic_irq_ack();
    }
    return 0;
}

static __inline int
bus_nmi_pending(x86_cpu_t *cpu)
{
    if (cpu->_bus.nmi_pending != NULL)
        return cpu->_bus.nmi_pending(cpu->_bus.priv);
    if (cpu->_is_main_cpu)
        return nmi && cpu->_nmi_enable && nmi_mask;
    return 0;
}

static __inline void
bus_nmi_clear(x86_cpu_t *cpu)
{
    if (cpu->_bus.nmi_clear != NULL)
        cpu->_bus.nmi_clear(cpu->_bus.priv);
    else if (cpu->_is_main_cpu) {
#ifndef OLD_NMI_BEHAVIOR
        nmi = 0;
#endif
    }
}

static __inline void
bus_fpu_int_set(x86_cpu_t *cpu, int level)
{
    if (cpu->_bus.fpu_int_line != NULL)
        cpu->_bus.fpu_int_line(level, cpu->_bus.priv);
    else if (cpu->_is_main_cpu)
        fpu_int_set(level);
}

static __inline void
bus_clock_end(x86_cpu_t *cpu, int diff)
{
    if (cpu->_bus.clock_end != NULL) {
        cpu->_bus.clock_end(diff, cpu->_bus.priv);
    } else if (cpu->_is_main_cpu) {
        /* On 808x systems, clock speed is usually crystal frequency divided by an integer. */
        tsc += (uint64_t) diff * ((uint64_t) xt_cpu_multi >> 32ULL);
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
            timer_process();
    }
}

static __inline int
bus_clock_stop_query(x86_cpu_t *cpu)
{
    if (cpu->_bus.clock_stop_query != NULL)
        return cpu->_bus.clock_stop_query(cpu->_bus.priv);
    if (cpu->_is_main_cpu && (cpu_clock_stop_query != NULL))
        return cpu_clock_stop_query();
    return 0;
}

/* Shorthands used inside transformed body for bus helpers. */
#define bus_read_mem_b_c(addr)        bus_read_mem_b(cpu, (addr))
#define bus_read_mem_w_c(addr)        bus_read_mem_w(cpu, (addr))
#define bus_write_mem_b_c(addr, val)  bus_write_mem_b(cpu, (addr), (val))
#define bus_write_mem_w_c(addr, val)  bus_write_mem_w(cpu, (addr), (val))
#define bus_inb_c(port)               bus_inb(cpu, (port))
#define bus_inw_c(port)               bus_inw(cpu, (port))
#define bus_outb_c(port, val)         bus_outb(cpu, (port), (val))
#define bus_outw_c(port, val)         bus_outw(cpu, (port), (val))
#define bus_fpu_int_set_c(level)      bus_fpu_int_set(cpu, (level))

/* Various things needed for 8087 (compiled against cpu_cur). */
#define OP_TABLE(name) ops_##name

#define CPU_BLOCK_END()
#define SEG_CHECK_READ(seg)
#define SEG_CHECK_WRITE(seg)
#define CHECK_READ(a, b, c)
#define CHECK_READ_EA(n)
#define PROBE_READ_EA(n)
#define CHECK_WRITE_EA(n)
#define CHECK_WRITE(a, b, c)
#define UN_USED(x) (void) (x)
#define fetch_ea_16(val)
#define fetch_ea_32(val)
#define PREFETCH_RUN(a, b, c, d, e, f, g, h)

#define CYCLES(val)            {                              wait_cycs(val, 0);     }

#define CLOCK_CYCLES_ALWAYS(val)     {                                    wait_cycs(val, 0);           }

#define CLOCK_CYCLES_FPU(val)     {                                 wait_cycs(val, 0);        }

#define CLOCK_CYCLES(val)              {                                      if (fpu_cycles > 0) {                  fpu_cycles -= (val);               if (fpu_cycles < 0) {                  wait_cycs(val, 0);             }                              } else {                               wait_cycs(val, 0);             }                              }

#define CONCURRENCY_CYCLES(c) fpu_cycles = (c)

typedef int (*OpFn)(uint32_t fetchdat);

#ifdef ENABLE_808X_LOG
#if 0
void dumpregs(int);
#endif
int x808x_do_log = ENABLE_808X_LOG;

static void
x808x_log(const char *fmt, ...)
{
    va_list ap;

    if (x808x_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define x808x_log(fmt, ...)
#endif

static uint8_t  readmemb(x86_cpu_t *cpu, uint32_t s, uint32_t a);
static uint16_t readmemw(x86_cpu_t *cpu, uint32_t s, uint16_t a);
static uint32_t readmeml(x86_cpu_t *cpu, uint32_t s, uint16_t a);
static uint64_t readmemq(x86_cpu_t *cpu, uint32_t s, uint16_t a);
static void     writememb(x86_cpu_t *cpu, uint32_t s, uint32_t a, uint8_t v);
static void     writememw(x86_cpu_t *cpu, uint32_t s, uint32_t a, uint16_t v);
static void     writememl(x86_cpu_t *cpu, uint32_t s, uint32_t a, uint32_t v);
static void     writememq(x86_cpu_t *cpu, uint32_t s, uint32_t a, uint64_t v);
static uint8_t  geteab(x86_cpu_t *cpu);
static uint16_t geteaw(x86_cpu_t *cpu);
static uint32_t geteal(x86_cpu_t *cpu);
static uint64_t geteaq(x86_cpu_t *cpu);
static void     seteab(x86_cpu_t *cpu, uint8_t val);
static void     seteaw(x86_cpu_t *cpu, uint16_t val);
static void     seteal(x86_cpu_t *cpu, uint32_t val);
static void     seteaq(x86_cpu_t *cpu, uint64_t val);

/* Trampolines for x87_ops.h (compiled with cpu_cur as the active CPU). */
static __inline uint16_t x87_readmemw(uint32_t s, uint16_t a) { return readmemw(cpu_cur, s, a); }
static __inline uint32_t x87_readmeml(uint32_t s, uint16_t a) { return readmeml(cpu_cur, s, a); }
static __inline uint64_t x87_readmemq(uint32_t s, uint16_t a) { return readmemq(cpu_cur, s, a); }
static __inline void     x87_writememb(uint32_t s, uint32_t a, uint8_t v) { writememb(cpu_cur, s, a, v); }
static __inline void     x87_writememw(uint32_t s, uint32_t a, uint16_t v) { writememw(cpu_cur, s, a, v); }
static __inline void     x87_writememl(uint32_t s, uint32_t a, uint32_t v) { writememl(cpu_cur, s, a, v); }
static __inline void     x87_writememq(uint32_t s, uint32_t a, uint64_t v) { writememq(cpu_cur, s, a, v); }
static __inline uint16_t x87_geteaw(void) { return geteaw(cpu_cur); }
static __inline uint32_t x87_geteal(void) { return geteal(cpu_cur); }
static __inline uint64_t x87_geteaq(void) { return geteaq(cpu_cur); }
static __inline void     x87_seteaw(uint16_t val) { seteaw(cpu_cur, val); }
static __inline void     x87_seteal(uint32_t val) { seteal(cpu_cur, val); }
static __inline void     x87_seteaq(uint64_t val) { seteaq(cpu_cur, val); }

#undef readmemb
#undef readmemw
#undef readmeml
#undef readmemq
#define readmemw(s, a)     x87_readmemw(s, a)
#define readmeml(s, a)     x87_readmeml(s, a)
#define readmemq(s, a)     x87_readmemq(s, a)
#define writememb(s, a, v) x87_writememb(s, a, v)
#define writememw(s, a, v) x87_writememw(s, a, v)
#define writememl(s, a, v) x87_writememl(s, a, v)
#define writememq(s, a, v) x87_writememq(s, a, v)
#define geteaw()           x87_geteaw()
#define geteal()           x87_geteal()
#define geteaq()           x87_geteaq()
#define seteaw(v)          x87_seteaw(v)
#define seteal(v)          x87_seteal(v)
#define seteaq(v)          x87_seteaq(v)

#define FPU_8087
#define tempc cpu_cur->_x808x.tempc_fpu
#include "x87_sf.h"
#include "x87.h"
#include "x87_ops.h"
#undef tempc
#undef FPU_8087

#undef readmemb
#undef readmemw
#undef readmeml
#undef readmemq
#undef writememb
#undef writememw
#undef writememl
#undef writememq
#undef geteab
#undef geteaw
#undef geteal
#undef geteaq
#undef seteab
#undef seteaw
#undef seteal
#undef seteaq

/* Explicit per-CPU macro bindings for all functions below (use `cpu` param). */
#undef cpu_state
#define cpu_state             (cpu->_state)
#undef fpu_state
#define fpu_state             (cpu->_fpu)
#undef cycles
#define cycles                (cpu->_state._cycles)
#undef cpu_opcode
#define cpu_opcode            (cpu->_opcode)
#undef rmdat
#define rmdat                 (cpu->_rmdat)
#undef cpu_rmdat
#define cpu_rmdat             (cpu->_rmdat)
#undef easeg
#define easeg                 (cpu->_easeg)
#undef in_lock
#define in_lock               (cpu->_in_lock)
#undef nmi_enable
#define nmi_enable            (cpu->_nmi_enable)
#undef fpu_cycles
#define fpu_cycles            (cpu->_fpu_cycles)
#undef is8086
#define is8086                (cpu->_is8086)
#undef is186
#define is186                 (cpu->_is186)
#undef is286
#define is286                 (cpu->_is286)
#undef is80c88
#define is80c88               (cpu->_is80c88)
#undef cpu_is_nec
#define cpu_is_nec            (cpu->_is_nec)
#undef is_mazovia
#define is_mazovia            (cpu->_is_mazovia)
#undef hasfpu
#define hasfpu                (cpu->_hasfpu)
#undef cpu_clock_gated
#define cpu_clock_gated       (cpu->_ctrl.clock_gated)
#undef mod1add
#define mod1add               (cpu->_mod1add)
#undef mod1seg
#define mod1seg               (cpu->_mod1seg)
#undef cpu_dhlt_events
#define cpu_dhlt_events       (cpu->_x808x.dhlt_events)
#undef cpu_dhlt_last_event
#define cpu_dhlt_last_event   (cpu->_x808x.dhlt_last_event)
#undef use_custom_nmi_vector
#define use_custom_nmi_vector (cpu->_x808x._use_custom_nmi_vector)
#undef custom_nmi_vector
#define custom_nmi_vector     (cpu->_x808x._custom_nmi_vector)
#undef pfq_pos
#define pfq_pos               (cpu->_x808x._pfq_pos)
#undef cpu_last_addr
#define cpu_last_addr         (cpu->_x808x._last_addr)
#undef pfq
#define pfq                   (cpu->_x808x.pfq)
#undef pfq_ip
#define pfq_ip                (cpu->_x808x.pfq_ip)
#undef pfq_size
#define pfq_size              (cpu->_x808x.pfq_size)
#undef biu_cycles
#define biu_cycles            (cpu->_x808x.biu_cycles)
#undef prefetching
#define prefetching           (cpu->_x808x.prefetching)
#undef refresh
#define refresh               (cpu->_x808x.refresh)
#undef cycdiff
#define cycdiff               (cpu->_x808x.cycdiff)
#undef oldc
#define oldc                  (cpu->_x808x.oldc)
#undef cpu_alu_op
#define cpu_alu_op            (cpu->_x808x.cpu_alu_op)
#undef completed
#define completed             (cpu->_x808x.completed)
#undef in_rep
#define in_rep                (cpu->_x808x.in_rep)
#undef repeating
#define repeating             (cpu->_x808x.repeating)
#undef rep_c_flag
#define rep_c_flag            (cpu->_x808x.rep_c_flag)
#undef noint
#define noint                 (cpu->_x808x.noint)
#undef tempc_fpu
#define tempc_fpu             (cpu->_x808x.tempc_fpu)
#undef clear_lock
#define clear_lock            (cpu->_x808x.clear_lock)
#undef is_new_biu
#define is_new_biu            (cpu->_x808x.is_new_biu)
#undef cpu_src
#define cpu_src               (cpu->_x808x.cpu_src)
#undef cpu_dest
#define cpu_dest              (cpu->_x808x.cpu_dest)
#undef cpu_data
#define cpu_data              (cpu->_x808x.cpu_data)
#undef ovr_seg
#define ovr_seg               (cpu->_x808x.ovr_seg)
#undef opseg
#define opseg                 (cpu->_x808x.opseg)
#undef _opseg
#define _opseg                (cpu->_x808x._opseg)
#undef emulated_processor
#define emulated_processor    (cpu->_x808x.emulated_i8080)
#undef cpu_md_write_disable
#define cpu_md_write_disable  (cpu->_x808x.md_write_disable)

#undef getr8
#define getr8(r) ((r & 4) ? cpu_state.regs[r & 3].b.h : cpu_state.regs[r & 3].b.l)
#undef setr8
#define setr8(r, v)                    \
    if (r & 4)                         \
        cpu_state.regs[r & 3].b.h = v; \
    else                               \
        cpu_state.regs[r & 3].b.l = v;

static void pfq_add(x86_cpu_t *cpu, int c, int add);
static void set_pzs(x86_cpu_t *cpu, int bits);
static void set_if(x86_cpu_t *cpu, int cond);

static void
pfq_set_pos(x86_cpu_t *cpu, int pos)
{
    pfq_pos = pos;
}

static void
pfq_set_ip(x86_cpu_t *cpu, uint16_t ip)
{
    pfq_ip = ip;
}

void
pfq_set_prefetching(x86_cpu_t *cpu, int p)
{
    prefetching = p;
}

int
pfq_get_pos(x86_cpu_t *cpu)
{
    return pfq_pos;
}

uint16_t
pfq_get_ip(x86_cpu_t *cpu)
{
    return pfq_ip;
}

int
pfq_get_prefetching(x86_cpu_t *cpu)
{
    return prefetching;
}

int
pfq_get_size(x86_cpu_t *cpu)
{
    return pfq_size;
}


uint16_t
get_last_addr(void)
{
    x86_cpu_t *cpu = cpu_cur;
    return cpu_last_addr;
}

static void
clock_end(x86_cpu_t *cpu)
{
    int diff = cycdiff - cycles;

    bus_clock_end(cpu, diff);
}

static void
fetch_and_bus(x86_cpu_t *cpu, int c, int bus)
{
    if (refresh > 0) {
        /* Finish the current fetch, if any. */
        cycles -= ((4 - (biu_cycles & 3)) & 3);
        pfq_add(cpu, (4 - (biu_cycles & 3)) & 3, 1);

        int ref_cycs = cpu->_x808x.refresh_cycles ? cpu->_x808x.refresh_cycles : 4;

        /* Add 4 memory access cycles. */
        cycles -= ref_cycs;
        pfq_add(cpu, ref_cycs, 0);

        refresh--;
    }

    pfq_add(cpu, c, !bus);
    if (bus < 2) {
        clock_end(cpu);
        cycdiff = cycles;
    }
}

static void
i808x_wait(x86_cpu_t *cpu, int c, int bus)
{
    cycles -= c;
    fetch_and_bus(cpu, c, bus);
}

/* This is for external subtraction of cycles. */
void
sub_cycles(int c)
{
    x86_cpu_t *cpu = cpu_cur;
    if (xtce_active()) {
        xtce_sub_cycles(c);
        return;
    }

    if (c <= 0)
        return;

    cycles -= c;

    if (!is286)
        fetch_and_bus(cpu, c, 2);
}

void
resub_cycles(int old_cycles)
{
    x86_cpu_t *cpu = cpu_cur;
    int cyc_diff = 0;

    if (old_cycles > cycles) {
        cyc_diff = old_cycles - cycles;
        cycles   = old_cycles;
        sub_cycles(cyc_diff);
    }
}


static void
cpu_io(x86_cpu_t *cpu, int bits, int out, uint16_t port)
{
    int cycs = cpu->_x808x.io_cycles ? cpu->_x808x.io_cycles : 4;

    if (is_new_biu)
        cpu_io_vx0(bits, out, port);
    else {
        int old_cycles = cycles;

        if (out) {
            wait_cycs_cpu(cpu, cycs, 1);
            if (bits == 16) {
                if (is8086 && !(port & 1)) {
                    old_cycles = cycles;
                    bus_outw_c(port, AX);
                } else {
                    wait_cycs_cpu(cpu, cycs, 1);
                    old_cycles = cycles;
                    bus_outb_c(port++, AL);
                    bus_outb_c(port, AH);
                }
            } else {
                old_cycles = cycles;
                bus_outb_c(port, AL);
            }
        } else {
            wait_cycs_cpu(cpu, cycs, 1);
            if (bits == 16) {
                if (is8086 && !(port & 1)) {
                    old_cycles = cycles;
                    AX         = bus_inw_c(port);
                } else {
                    wait_cycs_cpu(cpu, cycs, 1);
                    old_cycles = cycles;
                    AL         = bus_inb_c(port++);
                    AH         = bus_inb_c(port);
                }
            } else {
                old_cycles = cycles;
                AL         = bus_inb_c(port);
            }
        }

        resub_cycles(old_cycles);
    }
}

/* Reads a byte from the memory and advances the BIU. */
static uint8_t
readmemb(x86_cpu_t *cpu, uint32_t s, uint32_t a)
{
    if (is_new_biu)
        return readmemb_vx0(s, a);
    else {
        uint8_t ret;

        wait_cycs_cpu(cpu, 4, 1);
        ret = bus_read_mem_b_c(s + a);

        return ret;
    }
}

/* Reads a byte from the memory but does not advance the BIU. */
static uint8_t
readmembf(x86_cpu_t *cpu, uint32_t a)
{
    uint8_t ret;

    a   = cs + (a & 0xffff);
    ret = bus_read_mem_b_c(a);

    return ret;
}

/* Reads a word from the memory and advances the BIU. */
static uint16_t
readmemw(x86_cpu_t *cpu, uint32_t s, uint16_t a)
{
    if (is_new_biu)
        return readmemw_vx0(s, a);
    else {
        uint16_t ret;

        wait_cycs_cpu(cpu, 4, 1);
        if (is8086 && !(a & 1))
            ret = bus_read_mem_w_c(s + a);
        else {
            wait_cycs_cpu(cpu, 4, 1);
            ret = bus_read_mem_b_c(s + a);
            ret |= bus_read_mem_b_c(s + ((is186 && !cpu_is_nec) ? (a + 1) : (a + 1) & 0xffff)) << 8;
        }

        return ret;
    }
}

static uint16_t
readmemwf(x86_cpu_t *cpu, uint16_t a)
{
    uint16_t ret;

    ret = bus_read_mem_w_c(cs + (a & 0xffff));

    return ret;
}

static uint16_t
readmem(x86_cpu_t *cpu, uint32_t s)
{
    if (is_new_biu)
        return readmem_vx0(s);
    else {
        if (cpu_opcode & 1)
            return readmemw(cpu, s, cpu_state.eaaddr);
        else
            return (uint16_t) readmemb(cpu, s, cpu_state.eaaddr);
    }
}

static uint32_t
readmeml(x86_cpu_t *cpu, uint32_t s, uint16_t a)
{
    if (is_new_biu)
        return readmeml_vx0(s, a);
    else {
        uint32_t temp;

        temp = (uint32_t) (readmemw(cpu, s, a + 2)) << 16;
        temp |= readmemw(cpu, s, a);

        return temp;
    }
}

static uint64_t
readmemq(x86_cpu_t *cpu, uint32_t s, uint16_t a)
{
    if (is_new_biu)
        return readmemq_vx0(s, a);
    else {
        uint64_t temp;

        temp = (uint64_t) (readmeml(cpu, s, a + 4)) << 32;
        temp |= readmeml(cpu, s, a);

        return temp;
    }
}

/* Writes a byte to the memory and advances the BIU. */
static void
writememb(x86_cpu_t *cpu, uint32_t s, uint32_t a, uint8_t v)
{
    if (is_new_biu)
        writememb_vx0(s, a, v);
    else {
        uint32_t addr = s + a;

        wait_cycs_cpu(cpu, 4, 1);
        bus_write_mem_b_c(addr, v);

        if ((addr >= 0xf0000) && (addr <= 0xfffff))
            cpu_last_addr = addr & 0xffff;
    }
}

/* Writes a word to the memory and advances the BIU. */
static void
writememw(x86_cpu_t *cpu, uint32_t s, uint32_t a, uint16_t v)
{
    if (is_new_biu)
        writememw_vx0(s, a, v);
    else {
        uint32_t addr = s + a;

        wait_cycs_cpu(cpu, 4, 1);
        if (is8086 && !(a & 1))
            bus_write_mem_w_c(addr, v);
        else {
            bus_write_mem_b_c(addr, v & 0xff);
            wait_cycs_cpu(cpu, 4, 1);
            addr = s + ((is186 && !cpu_is_nec) ? (a + 1) : ((a + 1) & 0xffff));
            bus_write_mem_b_c(addr, v >> 8);
        }

        if ((addr >= 0xf0000) && (addr <= 0xfffff))
            cpu_last_addr = addr & 0xffff;
    }
}

static void
writemem(x86_cpu_t *cpu, uint32_t s, uint16_t v)
{
    if (is_new_biu)
        writemem_vx0(s, v);
    else {
        if (cpu_opcode & 1)
            writememw(cpu, s, cpu_state.eaaddr, v);
        else
            writememb(cpu, s, cpu_state.eaaddr, (uint8_t) (v & 0xff));
    }
}

static void
writememl(x86_cpu_t *cpu, uint32_t s, uint32_t a, uint32_t v)
{
    if (is_new_biu)
        writememl_vx0(s, a, v);
    else {
        writememw(cpu, s, a, v & 0xffff);
        writememw(cpu, s, a + 2, v >> 16);
    }
}

static void
writememq(x86_cpu_t *cpu, uint32_t s, uint32_t a, uint64_t v)
{
    if (is_new_biu)
        writememl_vx0(s, a, v);
    else {
        writememl(cpu, s, a, v & 0xffffffff);
        writememl(cpu, s, a + 4, v >> 32);
    }
}

static void
pfq_write(x86_cpu_t *cpu)
{
    uint16_t tempw;

    if (is8086 && (pfq_pos < (pfq_size - 1))) {
        /* The 8086 fetches 2 bytes at a time, and only if there's at least 2 bytes
           free in the queue. */
        tempw                         = readmemwf(cpu, pfq_ip);
        *(uint16_t *) &(pfq[pfq_pos]) = tempw;
        pfq_ip += 2;
        pfq_pos += 2;
    } else if (!is8086 && (pfq_pos < pfq_size)) {
        /* The 8088 fetches 1 byte at a time, and only if there's at least 1 byte
           free in the queue. */
        pfq[pfq_pos] = readmembf(cpu, pfq_ip);
        pfq_ip++;
        pfq_pos++;
    }
}

static uint8_t
pfq_read(x86_cpu_t *cpu)
{
    if (is_new_biu)
        return biu_pfq_read();
    else {
        uint8_t temp = pfq[0];

        for (int i = 0; i < (pfq_size - 1); i++)
            pfq[i] = pfq[i + 1];
        pfq_pos--;
        cpu_state.pc = (cpu_state.pc + 1) & 0xffff;
        return temp;
    }
}

/* Fetches a byte from the prefetch queue, or from memory if the queue has
   been drained. */
static uint8_t
pfq_fetchb_common(x86_cpu_t *cpu)
{
    if (is_new_biu)
        return biu_pfq_fetchb_common();
    else {
        uint8_t temp;

        if (pfq_pos == 0) {
            /* Reset prefetch queue internal position. */
            pfq_ip = cpu_state.pc;
            /* Fill the queue. */
            wait_cycs_cpu(cpu, 4 - (biu_cycles & 3), 0);
        }

        /* Fetch. */
        temp = pfq_read(cpu);
        return temp;
    }
}

static uint8_t
pfq_fetchb(x86_cpu_t *cpu)
{
    if (is_new_biu)
        return biu_pfq_fetchb();
    else {
        uint8_t ret;

        ret = pfq_fetchb_common(cpu);
        wait_cycs_cpu(cpu, 1, 0);
        return ret;
    }
}

/* Fetches a word from the prefetch queue, or from memory if the queue has
   been drained. */
static uint16_t
pfq_fetchw(x86_cpu_t *cpu)
{
    if (is_new_biu)
        return biu_pfq_fetchw();
    else {
        uint16_t temp;

        temp = pfq_fetchb_common(cpu);
        wait_cycs_cpu(cpu, 1, 0);
        temp |= (pfq_fetchb_common(cpu) << 8);

        return temp;
    }
}

static uint16_t
pfq_fetch(x86_cpu_t *cpu)
{
    if (is_new_biu)
        return biu_pfq_fetch();
    else {
        if (cpu_opcode & 1)
            return pfq_fetchw(cpu);
        else
            return (uint16_t) pfq_fetchb(cpu);
    }
}

/* Adds bytes to the prefetch queue based on the instruction's cycle count. */
static void
pfq_add(x86_cpu_t *cpu, int c, int add)
{
    int d;

    if ((c <= 0) || (pfq_pos >= pfq_size))
        return;

    for (d = 0; d < c; d++) {
        biu_cycles = (biu_cycles + 1) & 0x03;
        if (prefetching && add && (biu_cycles == 0x00))
            pfq_write(cpu);
    }
}

static void
pfq_clear_pos(x86_cpu_t *cpu)
{
    if (is_new_biu)
        biu_queue_flush();
    else
        pfq_pos = 0;
}

/* Clear the prefetch queue - called on reset and on anything that affects either CS or IP. */
static void
pfq_clear(x86_cpu_t *cpu)
{
    if (is_new_biu) {
        biu_suspend_fetch();
        biu_queue_flush();
    } else {
        pfq_pos     = 0;
        prefetching = 0;
    }
}

static void
load_cs(x86_cpu_t *cpu, uint16_t seg)
{
    cpu_state.seg_cs.base = seg << 4;
    cpu_state.seg_cs.seg  = seg & 0xffff;
}

static void
load_seg(x86_cpu_t *cpu, uint16_t seg, x86seg *s)
{
    s->base = seg << 4;
    s->seg  = seg & 0xffff;
}

uint8_t fetch_i8080_opcode(void *priv, uint16_t addr)
{
    x86_cpu_t *cpu = (x86_cpu_t *) priv;
    return readmemb(cpu, cs, addr);
}

uint8_t fetch_i8080_data(void *priv, uint16_t addr)
{
    x86_cpu_t *cpu = (x86_cpu_t *) priv;
    return readmemb(cpu, ds, addr);
}

void put_i8080_data(void *priv, uint16_t addr, uint8_t val)
{
    x86_cpu_t *cpu = (x86_cpu_t *) priv;
    writememb(cpu, ds, addr, val);
}

static uint8_t i8080_port_in(void *priv, uint8_t port)
{
    x86_cpu_t *cpu = (x86_cpu_t *) priv;
    cpu_io(cpu, 8, 0, port);
    return AL;
}

static void i8080_port_out(void *priv, uint8_t port, uint8_t val)
{
    x86_cpu_t *cpu = (x86_cpu_t *) priv;
    AL = val;
    cpu_io(cpu, 8, 1, port);
}

void
x86_808x_reset(x86_cpu_t *cpu, int hard)
{
    i808x_hook_prefetch_queue_cpu(cpu, pfq_set_pos, pfq_set_ip, pfq_set_prefetching,
                              pfq_get_pos, pfq_get_ip, pfq_get_prefetching,
                              pfq_get_size, i808x_wait);

    is_new_biu = 0;
    biu_cycles = 0;
    in_rep     = 0;
    completed  = 1;
    repeating  = 0;
    clear_lock = 0;
    refresh    = 0;
    ovr_seg    = NULL;

    if (hard) {
        opseg[0]  = &es;
        opseg[1]  = &cs;
        opseg[2]  = &ss;
        opseg[3]  = &ds;
        _opseg[0] = &cpu_state.seg_es;
        _opseg[1] = &cpu_state.seg_cs;
        _opseg[2] = &cpu_state.seg_ss;
        _opseg[3] = &cpu_state.seg_ds;

        pfq_size = (is8086) ? 6 : 4;
    }

    pfq_clear(cpu);

    load_cs(cpu, 0xFFFF);
    cpu_state.pc = 0;
    if (cpu_is_nec)
        cpu_state.flags |= MD_FLAG;
    if (cpu->_is_main_cpu) {
        rammask = 0xfffff;
        if (machines[machine].cpu_io_cycles)
            cpu->_x808x.io_cycles = machines[machine].cpu_io_cycles;
        else if (is_mazovia)
            cpu->_x808x.io_cycles = 5;
        else if ((strcmp(machine_get_internal_name(), "ibmps2_m25") == 0) ||
                 (strcmp(machine_get_internal_name(), "ibmps2_m30") == 0))
            cpu->_x808x.io_cycles = 8;
        else
            cpu->_x808x.io_cycles = 4;

        if ((strcmp(machine_get_internal_name(), "ibmps2_m25") == 0) ||
            (strcmp(machine_get_internal_name(), "ibmps2_m30") == 0))
            cpu->_x808x.refresh_cycles = 9;
        else
            cpu->_x808x.refresh_cycles = 4;
    } else {
        if (!cpu->_x808x.io_cycles)
            cpu->_x808x.io_cycles = 4;
        if (!cpu->_x808x.refresh_cycles)
            cpu->_x808x.refresh_cycles = 4;
    }

    prefetching = 1;
    cpu_alu_op  = 0;

    use_custom_nmi_vector = 0x00;
    custom_nmi_vector     = 0x00000000;

    cpu_md_write_disable = 1;
    i8080_init(&emulated_processor);
    emulated_processor.userdata      = cpu;
    emulated_processor.write_byte    = put_i8080_data;
    emulated_processor.read_byte     = fetch_i8080_data;
    emulated_processor.read_byte_seg = fetch_i8080_opcode;
    emulated_processor.port_in       = i8080_port_in;
    emulated_processor.port_out      = i8080_port_out;
}

static void
set_ip(x86_cpu_t *cpu, uint16_t new_ip)
{
    if (is_new_biu)
        cpu_state.pc          = new_ip;
    else {
        pfq_ip = cpu_state.pc = new_ip;
        prefetching           = 1;
    }
}

/* The IP of the next instruction. Between instructions the new BIU already
   holds that instruction's cpu_opcode (finalize()), and IP has moved past it. */
uint16_t
ip_808x(void)
{
    x86_cpu_t *cpu = cpu_cur;
    if (xtce_active())
        return xtce_ip();

    return (cpu_state.pc - (is_new_biu && biu_queue_preload)) & 0xffff;
}

/* Refill the prefetch queue from CS:IP, as a jump does, after something
   outside the instruction stream (a debugger) changed either of them or
   the memory there. */
void
flush_prefetch_808x(void)
{
    x86_cpu_t *cpu = cpu_cur;
    if (xtce_active()) {
        xtce_flush_prefetch();
        return;
    }

    if (is_new_biu) {
        cpu_state.pc = ip_808x();
        biu_suspend_fetch();
        biu_queue_flush();
    } else {
        pfq_clear(cpu);
        set_ip(cpu, cpu_state.pc);
    }
}

/* The bytes the prefetch queue holds for the next instruction, oldest
   first, without changing anything. The processor runs these rather than
   what is in memory now. */
int
queue_peek_808x(uint8_t *buf, int max)
{
    x86_cpu_t *cpu = cpu_cur;
    int n = 0;

    if (xtce_active())
        return xtce_queue_peek(buf, max);

    if (is_new_biu)
        return biu_pfq_peek(buf, max);

    for (int i = 0; (i < pfq_pos) && (n < max); i++)
        buf[n++] = pfq[i];

    return n;
}

/* Move to new_ip from outside the instruction stream (a debugger). */
void
set_ip_808x(uint16_t new_ip)
{
    x86_cpu_t *cpu = cpu_cur;
    if (xtce_active()) {
        xtce_set_ip(new_ip);
        return;
    }

    biu_queue_preload = 0;
    cpu_state.pc      = new_ip;
    flush_prefetch_808x();
}

/* Memory refresh read - called by reads and writes on DMA channel 0. */
void
refreshread(void)
{
    x86_cpu_t *cpu = cpu_cur;
    if (xtce_active()) {
        xtce_refresh();
        return;
    }

    refresh++;
}

static uint16_t
get_accum(x86_cpu_t *cpu, int bits)
{
    return (bits == 16) ? AX : AL;
}

static void
set_accum(x86_cpu_t *cpu, int bits, uint16_t val)
{
    if (bits == 16)
        AX = val;
    else
        AL = val;
}

static uint16_t
sign_extend(x86_cpu_t *cpu, uint8_t data)
{
    return data + (data < 0x80 ? 0 : 0xff00);
}

/* Fetches the effective address from the prefetch queue according to MOD and R/M. */
static void
do_mod_rm(x86_cpu_t *cpu)
{
    rmdat   = pfq_fetchb(cpu);
    cpu_reg = (rmdat >> 3) & 7;
    cpu_mod = (rmdat >> 6) & 3;
    cpu_rm  = rmdat & 7;

    if (cpu_mod == 3)
        return;

    wait_cycs_cpu(cpu, 1, 0);
    if ((rmdat & 0xc7) == 0x06) {
        wait_cycs_cpu(cpu, 1, 0);
        cpu_state.eaaddr = pfq_fetchw(cpu);
        easeg            = ovr_seg ? *ovr_seg : ds;
        wait_cycs_cpu(cpu, 1, 0);
        return;
    } else
        switch (cpu_rm) {
            case 0:
            case 3:
                wait_cycs_cpu(cpu, 2, 0);
                break;
            case 1:
            case 2:
                wait_cycs_cpu(cpu, 3, 0);
                break;
        }
    cpu_state.eaaddr = (*mod1add[0][cpu_rm]) + (*mod1add[1][cpu_rm]);
    easeg            = ovr_seg ? *ovr_seg : *mod1seg[cpu_rm];
    switch (rmdat & 0xc0) {
        case 0x40:
            wait_cycs_cpu(cpu, 3, 0);
            cpu_state.eaaddr += sign_extend(cpu, pfq_fetchb(cpu));
            break;
        case 0x80:
            wait_cycs_cpu(cpu, 3, 0);
            cpu_state.eaaddr += pfq_fetchw(cpu);
            break;
    }
    cpu_state.eaaddr &= 0xffff;
    wait_cycs_cpu(cpu, 2, 0);
}

/* Reads a byte from the effective address. */
static uint8_t
geteab(x86_cpu_t *cpu)
{
    if (cpu_mod == 3)
        return (getr8(cpu_rm));

    return readmemb(cpu, easeg, cpu_state.eaaddr);
}

/* Reads a word from the effective address. */
static uint16_t
geteaw(x86_cpu_t *cpu)
{
    if (cpu_mod == 3)
        return cpu_state.regs[cpu_rm].w;

    return readmemw(cpu, easeg, cpu_state.eaaddr);
}

/* Neede for 8087 - memory only. */
static uint32_t
geteal(x86_cpu_t *cpu)
{
    if (cpu_mod == 3) {
        fatal("808x register geteal(cpu)\n");
        return 0xffffffff;
    }

    return readmeml(cpu, easeg, cpu_state.eaaddr);
}

/* Neede for 8087 - memory only. */
static uint64_t
geteaq(x86_cpu_t *cpu)
{
    if (cpu_mod == 3) {
        fatal("808x register geteaq(cpu)\n");
        return 0xffffffff;
    }

    return readmemq(cpu, easeg, cpu_state.eaaddr);
}

static void
read_ea(x86_cpu_t *cpu, int memory_only, int bits)
{
    if (cpu_mod != 3) {
        if (bits == 16)
            cpu_data = readmemw(cpu, easeg, cpu_state.eaaddr);
        else
            cpu_data = readmemb(cpu, easeg, cpu_state.eaaddr);
        return;
    }
    if (!memory_only) {
        if (bits == 8) {
            cpu_data = getr8(cpu_rm);
        } else
            cpu_data = cpu_state.regs[cpu_rm].w;
    }
}

static void
read_ea2(x86_cpu_t *cpu, int bits)
{
    cpu_state.eaaddr = (cpu_state.eaaddr + 2) & 0xffff;
    if (bits == 16)
        cpu_data = readmemw(cpu, easeg, cpu_state.eaaddr);
    else
        cpu_data = readmemb(cpu, easeg, cpu_state.eaaddr);
}

/* Writes a byte to the effective address. */
static void
seteab(x86_cpu_t *cpu, uint8_t val)
{
    if (cpu_mod == 3) {
        setr8(cpu_rm, val);
    } else
        writememb(cpu, easeg, cpu_state.eaaddr, val);
}

/* Writes a word to the effective address. */
static void
seteaw(x86_cpu_t *cpu, uint16_t val)
{
    if (cpu_mod == 3)
        cpu_state.regs[cpu_rm].w = val;
    else
        writememw(cpu, easeg, cpu_state.eaaddr, val);
}

static void
seteal(x86_cpu_t *cpu, uint32_t val)
{
    if (cpu_mod == 3) {
        fatal("808x register seteal(cpu)\n");
        return;
    } else
        writememl(cpu, easeg, cpu_state.eaaddr, val);
}

static void
seteaq(x86_cpu_t *cpu, uint64_t val)
{
    if (cpu_mod == 3) {
        fatal("808x register seteaq(cpu)\n");
        return;
    } else
        writememq(cpu, easeg, cpu_state.eaaddr, val);
}

/* x87_ops.h included above before per-CPU macros. */

/* For the debugger: whether the 8087 tables hold nothing for ESC op (D8-DF)
   with ModR/M byte modrm. vx0.c dispatches through
   its own copy of the same tables. */
int
fpu_8087_op_illegal(uint8_t op, uint8_t modrm)
{
    static const OpFn *const tables[2][8] = {
        { ops_fpu_8087_d8, ops_fpu_8087_d9, ops_fpu_8087_da, ops_fpu_8087_db,
          ops_fpu_8087_dc, ops_fpu_8087_dd, ops_fpu_8087_de, ops_fpu_8087_df },
        { ops_sf_fpu_8087_d8, ops_sf_fpu_8087_d9, ops_sf_fpu_8087_da, ops_sf_fpu_8087_db,
          ops_sf_fpu_8087_dc, ops_sf_fpu_8087_dd, ops_sf_fpu_8087_de, ops_sf_fpu_8087_df }
    };
    const OpFn *t;

    if ((op < 0xd8) || (op > 0xdf))
        return 0;

    t = tables[!!fpu_softfloat][op - 0xd8];
    /* Indexed as the cores do: D8 and DC by reg and mod only. */
    if ((op == 0xd8) || (op == 0xdc))
        return t[(modrm >> 3) & 0x1f] == FPU_ILLEGAL_a16;
    return t[modrm] == FPU_ILLEGAL_a16;
}

/* The 8087's INT output: an unmasked exception is pending and the interrupt
   enable mask is clear. */
static int
fpu_8087_int(x86_cpu_t *cpu)
{
    return fpu_softfloat && (fpu_state.swd & FPU_SW_Summary) && !(fpu_state.cwd & FPU_SW_Summary);
}

/* Runs an 8087 ESC instruction for the XTCE cores, which have done the bus cycles. seg_base is the segment base of the operand. */
void
fpu_8087_exec(uint8_t op, uint8_t modrm, uint16_t ea, uint32_t seg_base)
{
    x86_cpu_t *cpu = cpu_cur;
    const uint8_t  saved_opcode  = cpu_opcode;
    const uint32_t saved_rmdat   = rmdat;
    const uint32_t saved_easeg   = easeg;
    const int32_t  saved_rm_data = cpu_state.rm_data.rm_mod_reg_data;
    const uint16_t saved_pc      = cpu_state.pc;
    const int      saved_int     = hasfpu && fpu_8087_int(cpu);

    cpu_opcode           = op;
    rmdat            = modrm;
    cpu_mod          = (modrm >> 6) & 3;
    cpu_reg          = (modrm >> 3) & 7;
    cpu_rm           = modrm & 7;
    cpu_state.eaaddr = ea;
    easeg            = seg_base;

    x87_op = ((op & 0x07) << 8) | (modrm & 0xff);

    if (!hasfpu) {
        if (cpu_mod != 3)
            (void) readmemw(cpu, easeg, ea);
    } else if (fpu_softfloat) {
        switch (op) {
            case 0xd8: ops_sf_fpu_8087_d8[(modrm >> 3) & 0x1f](modrm); break;
            case 0xd9: ops_sf_fpu_8087_d9[modrm](modrm); break;
            case 0xda: ops_sf_fpu_8087_da[modrm](modrm); break;
            case 0xdb: ops_sf_fpu_8087_db[modrm](modrm); break;
            case 0xdc: ops_sf_fpu_8087_dc[(modrm >> 3) & 0x1f](modrm); break;
            case 0xdd: ops_sf_fpu_8087_dd[modrm](modrm); break;
            case 0xde: ops_sf_fpu_8087_de[modrm](modrm); break;
            case 0xdf: ops_sf_fpu_8087_df[modrm](modrm); break;
            default: break;
        }
    } else {
        switch (op) {
            case 0xd8: ops_fpu_8087_d8[(modrm >> 3) & 0x1f](modrm); break;
            case 0xd9: ops_fpu_8087_d9[modrm](modrm); break;
            case 0xda: ops_fpu_8087_da[modrm](modrm); break;
            case 0xdb: ops_fpu_8087_db[modrm](modrm); break;
            case 0xdc: ops_fpu_8087_dc[(modrm >> 3) & 0x1f](modrm); break;
            case 0xdd: ops_fpu_8087_dd[modrm](modrm); break;
            case 0xde: ops_fpu_8087_de[modrm](modrm); break;
            case 0xdf: ops_fpu_8087_df[modrm](modrm); break;
            default: break;
        }
    }

    /* INT rises with the exception; it does not wait for the next numeric
       instruction. */
    if (hasfpu && !saved_int && fpu_8087_int(cpu))
        bus_fpu_int_set_c(1);

    cpu_state.fpu_op = x87_op;
    cpu_state.fpu_CS = cpu_state.temp_CS;
    cpu_state.fpu_cs = cpu_state.temp_cs;
    cpu_state.fpu_pc = cpu_state.temp_pc;
    cpu_state.fpu_DS = seg_base >> 4;
    cpu_state.fpu_ds = seg_base;
    cpu_state.fpu_ea = cpu_state.eaaddr;

    cpu_state.pc                      = saved_pc;
    cpu_state.rm_data.rm_mod_reg_data = saved_rm_data;
    easeg                             = saved_easeg;
    rmdat                             = saved_rmdat;
    cpu_opcode                            = saved_opcode;
}

/* Pushes a word to the stack. */
static void
push(x86_cpu_t *cpu, uint16_t *val)
{
    if ((is186 && !cpu_is_nec) && (SP == 1)) {
        writememw(cpu, ss - 1, 0, *val);
        SP = cpu_state.eaaddr = 0xFFFF;
        return;
    }
    SP -= 2;
    cpu_state.eaaddr = (SP & 0xffff);
    writememw(cpu, ss, cpu_state.eaaddr, *val);
}

/* Pops a word from the stack. */
static uint16_t
pop(x86_cpu_t *cpu)
{
    cpu_state.eaaddr = (SP & 0xffff);
    SP += 2;
    return readmemw(cpu, ss, cpu_state.eaaddr);
}

static void
cpu_808x_access(x86_cpu_t *cpu, int num, UNUSED(int bits))
{
    switch (num) {
        case  0:
        case 61:
        case 63 ... 64:
        case 67:
        case 69:
        case 71 ... 72:
        default:
            break;
        case  1:
        case  6 ...  9:
        case 17:
        case 20 ... 21:
        case 24:
        case 28:
        case 47 ... 51:
        case 55 ... 56:
        case 62:
        case 66:
        case 68:
            wait_cycs_cpu(cpu, 1, 0);
            break;
        case  3:
        case 11:
        case 15:
        case 22 ... 23:
        case 25 ... 26:
        case 35:
        case 44 ... 46:
        case 52 ... 54:
            wait_cycs_cpu(cpu, 2, 0);
            break;
        case 16:
        case 18 ... 19:
        case 27:
        case 32:
        case 37:
        case 42:
            wait_cycs_cpu(cpu, 3, 0);
            break;
        case 10:
        case 12 ... 14:
        case 29 ... 30:
        case 33 ... 34:
        case 39:
        case 41:
        case 60:
            wait_cycs_cpu(cpu, 4, 0);
            break;
        case  4:
        case 70:
            wait_cycs_cpu(cpu, 5, 0);
            break;
        case 31:
        case 38:
        case 40:
            wait_cycs_cpu(cpu, 6, 0);
            break;
        case 5:
            if (cpu_opcode == 0xcc)
                wait_cycs_cpu(cpu, 7, 0);
            else
                wait_cycs_cpu(cpu, 4, 0);
            break;
        case 36:
            wait_cycs_cpu(cpu, 1, 0);
            if (is_new_biu)
                biu_suspend_fetch();
            else
                pfq_clear(cpu);
            wait_cycs_cpu(cpu, 1, 0);
            if (cpu_mod != 3)
                wait_cycs_cpu(cpu, 1, 0);
            wait_cycs_cpu(cpu, 3, 0);
            break;
        case 43:
            wait_cycs_cpu(cpu, 2, 0);
            if (is_new_biu)
                biu_suspend_fetch();
            else
                pfq_clear(cpu);
            wait_cycs_cpu(cpu, 1, 0);
            break;
        case 57:
            if (cpu_mod != 3)
                wait_cycs_cpu(cpu, 2, 0);
            wait_cycs_cpu(cpu, 4, 0);
            break;
        case 58:
            if (cpu_mod != 3)
                wait_cycs_cpu(cpu, 1, 0);
            wait_cycs_cpu(cpu, 4, 0);
            break;
        case 59:
            wait_cycs_cpu(cpu, 2, 0);
            if (is_new_biu)
                biu_suspend_fetch();
            else
                pfq_clear(cpu);
            if (cpu_mod != 3)
                wait_cycs_cpu(cpu, 1, 0);
            wait_cycs_cpu(cpu, 3, 0);
            break;
        case 65:
            wait_cycs_cpu(cpu, 1, 0);
            if (is_new_biu)
                biu_suspend_fetch();
            else
                pfq_clear(cpu);
            wait_cycs_cpu(cpu, 2, 0);
            if (cpu_mod != 3)
                wait_cycs_cpu(cpu, 1, 0);
            break;
    }
}

/* Calls an interrupt. */
static void
interrupt(x86_cpu_t *cpu, uint16_t addr)
{
    uint16_t old_cs, old_ip;
    uint16_t new_cs, new_ip;
    uint16_t tempf;

    addr <<= 2;
    cpu_state.eaaddr = addr;
    old_cs           = CS;
    cpu_808x_access(cpu, 5, 16);
    new_ip = readmemw(cpu, 0, cpu_state.eaaddr);
    wait_cycs_cpu(cpu, 1, 0);
    cpu_state.eaaddr = (cpu_state.eaaddr + 2) & 0xffff;
    cpu_808x_access(cpu, 6, 16);
    new_cs      = readmemw(cpu, 0, cpu_state.eaaddr);
    if (is_new_biu)
        biu_suspend_fetch();
    else {
        prefetching = 0;
        pfq_clear(cpu);
    }
    ovr_seg = NULL;
    if (is_new_biu)
        wait_cycs_cpu(cpu, 2, 0);
    else
        cpu_808x_access(cpu, 39, 16);
    tempf = cpu_state.flags & (cpu_is_nec ? 0x8fd7 : 0x0fd7);
    push(cpu, &tempf);
    cpu_state.flags &= ~(I_FLAG | T_FLAG);
    if (cpu_is_nec)
        cpu_state.flags |= MD_FLAG;
    if (is_new_biu)
        wait_cycs_cpu(cpu, 4, 0);
    else
        cpu_808x_access(cpu, 40, 16);
    push(cpu, &old_cs);
    old_ip = cpu_state.pc;
    load_cs(cpu, new_cs);
    if (is_new_biu)
        wait_cycs_cpu(cpu, 3, 0);
    else
        cpu_808x_access(cpu, 68, 16);
    set_ip(cpu, new_ip);
    if (is_new_biu) {
        biu_queue_flush();
        wait_cycs_cpu(cpu, 4, 0);
    } else
        cpu_808x_access(cpu, 41, 16);
    push(cpu, &old_ip);
}

static void
custom_nmi(x86_cpu_t *cpu)
{
    uint16_t old_cs, old_ip;
    uint16_t new_cs, new_ip;
    uint16_t tempf;

    cpu_state.eaaddr = 0x0002;
    old_cs           = CS;
    cpu_808x_access(cpu, 5, 16);
    (void) readmemw(cpu, 0, cpu_state.eaaddr);
    new_ip = custom_nmi_vector & 0xffff;
    wait_cycs_cpu(cpu, 1, 0);
    cpu_state.eaaddr = (cpu_state.eaaddr + 2) & 0xffff;
    cpu_808x_access(cpu, 6, 16);
    (void) readmemw(cpu, 0, cpu_state.eaaddr);
    new_cs      = custom_nmi_vector >> 16;
    prefetching = 0;
    pfq_clear(cpu);
    ovr_seg = NULL;
    cpu_808x_access(cpu, 39, 16);
    tempf = cpu_state.flags & (cpu_is_nec ? 0x8fd7 : 0x0fd7);
    push(cpu, &tempf);
    cpu_state.flags &= ~(I_FLAG | T_FLAG);
    if (cpu_is_nec)
        cpu_state.flags |= MD_FLAG;
    cpu_808x_access(cpu, 40, 16);
    push(cpu, &old_cs);
    old_ip = cpu_state.pc;
    load_cs(cpu, new_cs);
    cpu_808x_access(cpu, 68, 16);
    set_ip(cpu, new_ip);
    cpu_808x_access(cpu, 41, 16);
    push(cpu, &old_ip);
}

static int
irq_pending(x86_cpu_t *cpu, int nec_hlt)
{
    uint8_t temp;
    int     i_flag = (cpu_state.flags & I_FLAG) || nec_hlt;

    /* Isolate Convertible IRET compatibility; this is not a proven CMOS-only
     * instruction difference. Other CPU models retain the upstream predicates.
     * And 8018x's on-chip controller asks for service through the same maskable
     * path the 8259 does. */
    temp = bus_nmi_pending(cpu) || ((cpu_state.flags & T_FLAG) && !noint) ||
           (i_flag && (bus_int_pending(cpu) || bus_pcb_pending(cpu)) && (is80c88 ? !(noint & 1) : !noint));

    return temp;
}

static void
check_interrupts(x86_cpu_t *cpu, int nec_hlt)
{
    int temp;
    int     i_flag = (cpu_state.flags & I_FLAG) || nec_hlt;

    if (irq_pending(cpu, nec_hlt)) {
        if ((cpu_state.flags & T_FLAG) && (is80c88 ? !noint : !(noint & 1))) {
            interrupt(cpu, 1);
            return;
        }
        if (bus_nmi_pending(cpu)) {
            nmi_enable = 0;
            if (use_custom_nmi_vector)
                custom_nmi(cpu);
            else
                interrupt(cpu, 2);
            bus_nmi_clear(cpu);
            /* An 80186 stops DMA from here until the handler's IRET. */
            cpu_dhlt_events++;
            cpu_dhlt_last_event = 1;
            return;
        }
        if (i_flag && (bus_int_pending(cpu) || bus_pcb_pending(cpu)) && (is80c88 ? !(noint & 1) : !noint)) {
            int icu = bus_pcb_pending(cpu);

            repeating = 0;
            completed = 1;
            ovr_seg   = NULL;
            wait_cycs_cpu(cpu, 3, 0);
            /* The on-chip controller vectors internally, so it hands over the
               type itself and the 8259 runs no acknowledge cycle for it. */
            if (icu) {
                /* A pulse that ended before the acknowledge leaves nothing to
                   hand over, and type 0 is not a source. */
                if (!bus_pcb_take(cpu, &temp))
                    return;
            } else
                temp = bus_int_ack(cpu);
            wait_cycs_cpu(cpu, 4, 1);
            wait_cycs_cpu(cpu, 1, 0);
            /* ACK to PIC */
            if (!icu && cpu->_bus.int_ack == NULL && cpu->_is_main_cpu && cascade)
                temp = pic_irq_ack();
            wait_cycs_cpu(cpu, 4, 1);
            wait_cycs_cpu(cpu, 1, 0);
            in_lock    = 0;
            clear_lock = 0;
            wait_cycs_cpu(cpu, 1, 0);
            /* Here is where temp should be filled, but we cheat. */
            wait_cycs_cpu(cpu, 3, 0);
            cpu_opcode = 0x00;
            interrupt(cpu, temp);
        }
    }
}

static void
rep_rewind_ip(x86_cpu_t *cpu)
{
    pfq_clear(cpu);
    if (cpu_is_nec && (ovr_seg != NULL))
        set_ip(cpu, (uint16_t) (cpu_state.pc - 3));
    else
        set_ip(cpu, (uint16_t) (cpu_state.pc - 2));
}

static int
rep_action(x86_cpu_t *cpu, int bits)
{
    uint16_t t;

    if (in_rep == 0)
        return 0;
    wait_cycs_cpu(cpu, 2, 0);
    t = CX;
    if (irq_pending(cpu, 0) && (repeating != 0)) {
        cpu_808x_access(cpu, 71, bits);
        rep_rewind_ip(cpu);
        t = 0;
    }
    if (t == 0) {
        wait_cycs_cpu(cpu, 1, 0);
        completed = 1;
        repeating = 0;
        return 1;
    }
    --CX;
    completed = 0;
    wait_cycs_cpu(cpu, 2, 0);
    if (!repeating)
        wait_cycs_cpu(cpu, 2, 0);
    return 0;
}

static uint16_t
jump(x86_cpu_t *cpu, uint16_t delta)
{
    uint16_t old_ip;
    cpu_808x_access(cpu, 67, 8);
    if (is_new_biu)
        biu_suspend_fetch();
    else if (is80c88) {
        /* Retain Convertible branch timing only on its model, not as a proven
         * CMOS-only difference: finish SUSP's outstanding fetch before CORR. */
        if (prefetching && (pfq_pos < pfq_size))
            wait_cycs_cpu(cpu, (4 - (biu_cycles & 3)) & 3, 0);
        pfq_clear(cpu);
        /* CORR occupies the address adder for two clocks; the shared
         * microcode delay below already includes one of them. */
        wait_cycs_cpu(cpu, 1, 0);
    }
    else
        pfq_clear(cpu);
    wait_cycs_cpu(cpu, 5, 0);
    old_ip = cpu_state.pc;
    set_ip(cpu, (cpu_state.pc + delta) & 0xffff);
    if (is_new_biu)
        biu_queue_flush();
    else if (is80c88)
        biu_cycles = 0; /* The target starts a new T1, not an old fetch phase. */
    return old_ip;
}

static void
jump_short(x86_cpu_t *cpu)
{
    jump(cpu, sign_extend(cpu, (uint8_t) cpu_data));
}

static uint16_t
jump_near(x86_cpu_t *cpu)
{
    return jump(cpu, pfq_fetchw(cpu));
}

/* Performs a conditional jump. */
static void
jcc(x86_cpu_t *cpu, uint8_t op, int cond)
{
    /* int8_t offset; */

    wait_cycs_cpu(cpu, 1, 0);
    cpu_data = pfq_fetchb(cpu);
    wait_cycs_cpu(cpu, 1, 0);
    if ((!cond) == !!(op & 0x01))
        jump_short(cpu);
}

static void
set_cf(x86_cpu_t *cpu, int cond)
{
    cpu_state.flags = (cpu_state.flags & ~C_FLAG) | (cond ? C_FLAG : 0);
}

static void
set_if(x86_cpu_t *cpu, int cond)
{
    cpu_state.flags = (cpu_state.flags & ~I_FLAG) | (cond ? I_FLAG : 0);
}

static void
set_df(x86_cpu_t *cpu, int cond)
{
    cpu_state.flags = (cpu_state.flags & ~D_FLAG) | (cond ? D_FLAG : 0);
}

static void
bitwise(x86_cpu_t *cpu, int bits, uint16_t data)
{
    cpu_data = data;
    cpu_state.flags &= ~(C_FLAG | A_FLAG | V_FLAG);
    set_pzs(cpu, bits);
}

static void
test(x86_cpu_t *cpu, int bits, uint16_t dest, uint16_t src)
{
    cpu_dest = dest;
    cpu_src  = src;
    bitwise(cpu, bits, (cpu_dest & cpu_src));
}

static void
set_of(x86_cpu_t *cpu, int of)
{
    cpu_state.flags = (cpu_state.flags & ~0x800) | (of ? 0x800 : 0);
}

static int
top_bit(x86_cpu_t *cpu, uint16_t w, int bits)
{
    return (w & (1 << (bits - 1)));
}

static void
set_of_add(x86_cpu_t *cpu, int bits)
{
    set_of(cpu, top_bit(cpu, (cpu_data ^ cpu_src) & (cpu_data ^ cpu_dest), bits));
}

static void
set_of_sub(x86_cpu_t *cpu, int bits)
{
    set_of(cpu, top_bit(cpu, (cpu_dest ^ cpu_src) & (cpu_data ^ cpu_dest), bits));
}

static void
set_af(x86_cpu_t *cpu, int af)
{
    cpu_state.flags = (cpu_state.flags & ~0x10) | (af ? 0x10 : 0);
}

static void
do_af(x86_cpu_t *cpu)
{
    set_af(cpu, ((cpu_data ^ cpu_src ^ cpu_dest) & 0x10) != 0);
}

static void
set_apzs(x86_cpu_t *cpu, int bits)
{
    set_pzs(cpu, bits);
    do_af(cpu);
}

static void
add(x86_cpu_t *cpu, int bits)
{
    int size_mask = (1 << bits) - 1;
    int special_case = 0;
    uint32_t temp_src = cpu_src;

    if ((cpu_alu_op == 2) && !(cpu_src & size_mask) && (cpu_state.flags & C_FLAG))
        special_case = 1;

    cpu_data = cpu_dest + cpu_src;
    if ((cpu_alu_op == 2) && (cpu_state.flags & C_FLAG))
        cpu_src--;
    set_apzs(cpu, bits);
    set_of_add(cpu, bits);

    /* Anything - FF with carry on is basically anything + 0x100: value stays
       unchanged but carry goes on. */
    if (special_case)
        cpu_state.flags |= C_FLAG;
    else
        set_cf(cpu, (temp_src & size_mask) > (cpu_data & size_mask));
}

static void
sub(x86_cpu_t *cpu, int bits)
{
    int size_mask = (1 << bits) - 1;
    int special_case = 0;
    uint32_t temp_src = cpu_src;

    if ((cpu_alu_op == 3) && !(cpu_src & size_mask) && (cpu_state.flags & C_FLAG))
        special_case = 1;

    cpu_data = cpu_dest - cpu_src;
    if ((cpu_alu_op == 3) && (cpu_state.flags & C_FLAG))
        cpu_src--;
    set_apzs(cpu, bits);
    set_of_sub(cpu, bits);

    /* Anything - FF with carry on is basically anything - 0x100: value stays
       unchanged but carry goes on. */
    if (special_case)
        cpu_state.flags |= C_FLAG;
    else
        set_cf(cpu, (temp_src & size_mask) > (cpu_dest & size_mask));
}

static void
alu_op(x86_cpu_t *cpu, int bits)
{
    switch (cpu_alu_op) {
        case 1:
            bitwise(cpu, bits, (cpu_dest | cpu_src));
            break;
        case 2:
            if (cpu_state.flags & C_FLAG)
                cpu_src++;
            /* Fall through. */
        case 0:
            add(cpu, bits);
            break;
        case 3:
            if (cpu_state.flags & C_FLAG)
                cpu_src++;
            /* Fall through. */
        case 5:
        case 7:
            sub(cpu, bits);
            break;
        case 4:
            test(cpu, bits, cpu_dest, cpu_src);
            break;
        case 6:
            bitwise(cpu, bits, (cpu_dest ^ cpu_src));
            break;
    }
}

static void
set_sf(x86_cpu_t *cpu, int bits)
{
    cpu_state.flags = (cpu_state.flags & ~0x80) | (top_bit(cpu, cpu_data, bits) ? 0x80 : 0);
}

static void
set_pf(x86_cpu_t *cpu)
{
    cpu_state.flags = (cpu_state.flags & ~4) | (!__builtin_parity(cpu_data & 0xFF) << 2);
}

static void
mul(x86_cpu_t *cpu, uint16_t a, uint16_t b)
{
    int      negate    = 0;
    int      bit_count = 8;
    int      carry, i;
    uint16_t high_bit = 0x80;
    uint16_t size_mask;
    uint16_t c, r;

    size_mask = (1 << bit_count) - 1;

    if (cpu_opcode != 0xd5) {
        if (cpu_opcode & 1) {
            bit_count = 16;
            high_bit  = 0x8000;
        } else
            wait_cycs_cpu(cpu, 8, 0);

        size_mask = (1 << bit_count) - 1;

        if ((rmdat & 0x38) == 0x28 || cpu_opcode == 0x69 || cpu_opcode == 0x6b) {
            if (!top_bit(cpu, a, bit_count)) {
                if (top_bit(cpu, b, bit_count)) {
                    wait_cycs_cpu(cpu, 1, 0);
                    if ((b & size_mask) != ((cpu_opcode & 1) ? 0x8000 : 0x80))
                        wait_cycs_cpu(cpu, 1, 0);
                    b      = ~b + 1;
                    negate = 1;
                }
            } else {
                wait_cycs_cpu(cpu, 1, 0);
                a      = ~a + 1;
                negate = 1;
                if (top_bit(cpu, b, bit_count)) {
                    b      = ~b + 1;
                    negate = 0;
                } else
                    wait_cycs_cpu(cpu, 4, 0);
            }
            wait_cycs_cpu(cpu, 10, 0);
        }
        wait_cycs_cpu(cpu, 3, 0);
    }

    c = 0;
    a &= size_mask;
    carry = (a & 1) != 0;
    a >>= 1;
    for (i = 0; i < bit_count; ++i) {
        wait_cycs_cpu(cpu, 7, 0);
        if (carry) {
            cpu_src  = c;
            cpu_dest = b;
            add(cpu, bit_count);
            c = cpu_data & size_mask;
            wait_cycs_cpu(cpu, 1, 0);
            carry = !!(cpu_state.flags & C_FLAG);
        }
        r     = (c >> 1) + (carry ? high_bit : 0);
        carry = (c & 1) != 0;
        c     = r;
        r     = (a >> 1) + (carry ? high_bit : 0);
        carry = (a & 1) != 0;
        a     = r;
    }
    if (negate) {
        c = ~c;
        a = (~a + 1) & size_mask;
        if (a == 0)
            ++c;
        wait_cycs_cpu(cpu, 9, 0);
    }
    cpu_data = a;
    cpu_dest = c;

    set_sf(cpu, bit_count);
    set_pf(cpu);
    set_af(cpu, 0);
}

static void
set_of_rotate(x86_cpu_t *cpu, int bits)
{
    set_of(cpu, top_bit(cpu, cpu_data ^ cpu_dest, bits));
}

static void
set_zf_ex(x86_cpu_t *cpu, int zf)
{
    cpu_state.flags = (cpu_state.flags & ~0x40) | (zf ? 0x40 : 0);
}

static void
set_zf(x86_cpu_t *cpu, int bits)
{
    int size_mask = (1 << bits) - 1;

    set_zf_ex(cpu, (cpu_data & size_mask) == 0);
}

static void
set_pzs(x86_cpu_t *cpu, int bits)
{
    set_pf(cpu);
    set_zf(cpu, bits);
    set_sf(cpu, bits);
}

static void
set_co_mul(x86_cpu_t *cpu, UNUSED(int bits), int carry)
{
    set_cf(cpu, carry);
    set_of(cpu, carry);
    set_zf_ex(cpu, !carry);
    if (!carry)
        wait_cycs_cpu(cpu, 1, 0);
}

/* Was div(), renamed to avoid conflicts with stdlib div(). */
static int
x86_div(x86_cpu_t *cpu, uint16_t l, uint16_t h)
{
    int      b, bit_count = 8;
    int      negative          = 0;
    int      dividend_negative = 0;
    int      size_mask, carry;
    uint16_t r;

    if (cpu_opcode & 1) {
        l         = AX;
        h         = DX;
        bit_count = 16;
    }

    size_mask = (1 << bit_count) - 1;

    if (cpu_opcode != 0xd4) {
        if ((rmdat & 0x38) == 0x38) {
            if (top_bit(cpu, h, bit_count)) {
                h = ~h;
                l = (~l + 1) & size_mask;
                if (l == 0)
                    ++h;
                h &= size_mask;
                negative          = 1;
                dividend_negative = 1;
                wait_cycs_cpu(cpu, 4, 0);
            }
            if (top_bit(cpu, cpu_src, bit_count)) {
                cpu_src  = ~cpu_src + 1;
                negative = !negative;
            } else
                wait_cycs_cpu(cpu, 1, 0);
            wait_cycs_cpu(cpu, 9, 0);
        }
        wait_cycs_cpu(cpu, 3, 0);
    }
    wait_cycs_cpu(cpu, 8, 0);
    cpu_src &= size_mask;
    if (h >= cpu_src) {
        if (cpu_opcode != 0xd4)
            wait_cycs_cpu(cpu, 1, 0);
        interrupt(cpu, 0);
        return 0;
    }
    if (cpu_opcode != 0xd4)
        wait_cycs_cpu(cpu, 1, 0);
    wait_cycs_cpu(cpu, 2, 0);
    carry = 1;
    for (b = 0; b < bit_count; ++b) {
        r     = (l << 1) + (carry ? 1 : 0);
        carry = top_bit(cpu, l, bit_count);
        l     = r;
        r     = (h << 1) + (carry ? 1 : 0);
        carry = top_bit(cpu, h, bit_count);
        h     = r;
        wait_cycs_cpu(cpu, 8, 0);
        if (carry) {
            carry = 0;
            h -= cpu_src;
            if (b == bit_count - 1)
                wait_cycs_cpu(cpu, 2, 0);
        } else {
            carry = cpu_src > h;
            if (!carry) {
                h -= cpu_src;
                wait_cycs_cpu(cpu, 1, 0);
                if (b == bit_count - 1)
                    wait_cycs_cpu(cpu, 2, 0);
            }
        }
    }
    l = ~((l << 1) + (carry ? 1 : 0));
    if (cpu_opcode != 0xd4 && (rmdat & 0x38) == 0x38) {
        wait_cycs_cpu(cpu, 4, 0);
        if (top_bit(cpu, l, bit_count)) {
            if (cpu_mod == 3)
                wait_cycs_cpu(cpu, 1, 0);
            interrupt(cpu, 0);
            return 0;
        }
        wait_cycs_cpu(cpu, 7, 0);
        if (negative)
            l = ~l + 1;
        if (dividend_negative)
            h = ~h + 1;
    }
    if (cpu_opcode == 0xd4) {
        AL = h & 0xff;
        AH = l & 0xff;
    } else {
        AH = h & 0xff;
        AL = l & 0xff;
        if (cpu_opcode & 1) {
            DX = h;
            AX = l;
        }
    }
    return 1;
}

static uint16_t
string_increment(x86_cpu_t *cpu, int bits)
{
    int d = bits >> 3;
    if (cpu_state.flags & D_FLAG)
        cpu_state.eaaddr -= d;
    else
        cpu_state.eaaddr += d;
    cpu_state.eaaddr &= 0xffff;
    return cpu_state.eaaddr;
}

static void
lods(x86_cpu_t *cpu, int bits)
{
    cpu_state.eaaddr = SI;
    if (bits == 16)
        cpu_data = readmemw(cpu, (ovr_seg ? *ovr_seg : ds), cpu_state.eaaddr);
    else
        cpu_data = readmemb(cpu, (ovr_seg ? *ovr_seg : ds), cpu_state.eaaddr);
    SI = string_increment(cpu, bits);
}

static void
stos(x86_cpu_t *cpu, int bits)
{
    cpu_state.eaaddr = DI;
    if (bits == 16)
        writememw(cpu, es, cpu_state.eaaddr, cpu_data);
    else
        writememb(cpu, es, cpu_state.eaaddr, (uint8_t) (cpu_data & 0xff));
    DI = string_increment(cpu, bits);
}

static void
aa(x86_cpu_t *cpu)
{
    set_pzs(cpu, 8);
    AL = cpu_data & 0x0f;
    wait_cycs_cpu(cpu, 6, 0);
}

static void
set_ca(x86_cpu_t *cpu)
{
    set_cf(cpu, 1);
    set_af(cpu, 1);
}

static void
clear_ca(x86_cpu_t *cpu)
{
    set_cf(cpu, 0);
    set_af(cpu, 0);
}

static uint16_t
get_ea(x86_cpu_t *cpu)
{
    if (cpu_opcode & 1)
        return geteaw(cpu);
    else
        return (uint16_t) geteab(cpu);
}

static uint16_t
get_reg(x86_cpu_t *cpu, uint8_t reg)
{
    if (cpu_opcode & 1)
        return cpu_state.regs[reg].w;
    else
        return (uint16_t) getr8(reg);
}

static void
set_ea(x86_cpu_t *cpu, uint16_t val)
{
    if (cpu_opcode & 1)
        seteaw(cpu, val);
    else
        seteab(cpu, (uint8_t) (val & 0xff));
}

static void
set_reg(x86_cpu_t *cpu, uint8_t reg, uint16_t val)
{
    if (cpu_opcode & 1)
        cpu_state.regs[reg].w = val;
    else
        setr8(reg, (uint8_t) (val & 0xff));
}

static void
cpu_data_opff_rm(x86_cpu_t *cpu)
{
    if (!(cpu_opcode & 1)) {
        if (cpu_mod != 3)
            cpu_data |= 0xff00;
        else
            cpu_data = cpu_state.regs[cpu_rm].w;
    }
}

uint8_t
cpu_inb(x86_cpu_t *cpu, uint16_t port)
{
    int     old_cycles = cycles;
    uint8_t ret;

    wait_cycs_cpu(cpu, is_mazovia ? 5 : 4, 1);
    old_cycles = cycles;

    ret = bus_inb_c(port);

    resub_cycles(old_cycles);

    return ret;
}

uint16_t
cpu_inw(x86_cpu_t *cpu, uint16_t port)
{
    int      old_cycles = cycles;
    uint16_t ret;

    wait_cycs_cpu(cpu, is_mazovia ? 5 : 4, 1);
    if (is8086 && !(port & 1)) {
        old_cycles = cycles;
        ret = bus_inw_c(port);
    } else {
        wait_cycs_cpu(cpu, is_mazovia ? 5 : 4, 1);
        old_cycles = cycles;
        ret = bus_inb_c(port++);
        ret |= (bus_inb_c(port) << 8);
    }

    resub_cycles(old_cycles);

    return ret;
}

void
cpu_outb(x86_cpu_t *cpu, uint16_t port, uint16_t val)
{
    int old_cycles = cycles;

    wait_cycs_cpu(cpu, is_mazovia ? 5 : 4, 1);
    old_cycles = cycles;

    bus_outb_c(port, val);

    resub_cycles(old_cycles);
}

void
cpu_outw(x86_cpu_t *cpu, uint16_t port, uint16_t val)
{
    int old_cycles = cycles;

    wait_cycs_cpu(cpu, is_mazovia ? 5 : 4, 1);

    if (is8086 && !(port & 1)) {
        old_cycles = cycles;
        bus_outw_c(port, val);
    } else {
        wait_cycs_cpu(cpu, is_mazovia ? 5 : 4, 1);
        old_cycles = cycles;
        bus_outb_c(port++, val);
        bus_outb_c(port, val >> 8);
    }

    resub_cycles(old_cycles);
}

void
x86_808x_exec_instruction(x86_cpu_t *cpu)
{
    uint8_t  temp = 0, temp2, old_af, nests;
    uint16_t addr, tempw, new_cs, new_ip, handled = 0;
    uint16_t tempw_int, size, tempbp, lowbound, old_flags;
    uint16_t highbound, regval, orig_sp, wordtopush, immediate;
    int      bits;
    uint32_t dest_seg;

    if (!repeating)
        handled         = 0;

    completed = 1;
    // pclog("[%04X:%04X] Opcode: %02X\n", CS, cpu_state.pc, cpu_opcode);

    if (is186) {
        switch (cpu_opcode) {
            case 0x60:             /* PUSHA/PUSH R */
                orig_sp = SP;
                wait_cycs_cpu(cpu, 1, 0);
                push(cpu, &AX);
                push(cpu, &CX);
                push(cpu, &DX);
                push(cpu, &BX);
                push(cpu, &orig_sp);
                push(cpu, &BP);
                push(cpu, &SI);
                push(cpu, &DI);
                handled = 1;
                break;
            case 0x61:             /* POPA/POP R */
                wait_cycs_cpu(cpu, 9, 0);
                DI = pop(cpu);
                SI = pop(cpu);
                BP = pop(cpu);
                (void) pop(cpu); /* former orig_sp */
                BX      = pop(cpu);
                DX      = pop(cpu);
                CX      = pop(cpu);
                AX      = pop(cpu);
                handled = 1;
                break;

            case 0x62:             /* BOUND r/m */
                lowbound  = 0;
                highbound = 0;
                regval    = 0;
                do_mod_rm(cpu);

                lowbound  = readmemw(cpu, easeg, cpu_state.eaaddr);
                highbound = readmemw(cpu, easeg, cpu_state.eaaddr + 2);
                regval    = get_reg(cpu, cpu_reg);
                if (lowbound > regval || highbound < regval) {
                    cpu_state.pc = cpu_state.oldpc;
                    interrupt(cpu, 5);
                }
                handled = 1;
                break;

            case 0x64:
            case 0x65:
                if (cpu_is_nec) {
                    /* REPC/REPNC */
                    wait_cycs_cpu(cpu, 1, 0);
                    in_rep     = (cpu_opcode == 0x64 ? 1 : 2);
                    rep_c_flag = 1;
                    completed  = 0;
                    handled    = 1;
                }
                break;

            case 0x68:
                wordtopush = pfq_fetchw(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                push(cpu, &wordtopush);
                handled = 1;
                break;

            case 0x69:
                immediate = 0;
                bits      = 16;
                do_mod_rm(cpu);
                read_ea(cpu, 0, 16);
                immediate = pfq_fetchw(cpu);
                mul(cpu, cpu_data & 0xFFFF, immediate);
                set_reg(cpu, cpu_reg, cpu_data);
                set_co_mul(cpu, 16, cpu_dest != ((cpu_data & 0x8000) ? 0xffff : 0));
                handled = 1;
                break;

            case 0x6a:
                wordtopush = sign_extend(cpu, pfq_fetchb(cpu));
                push(cpu, &wordtopush);
                handled = 1;
                break;

            case 0x6b:             /* IMUL reg16,reg16/mem16,imm8 */
                immediate = 0;
                bits      = 16;
                do_mod_rm(cpu);
                read_ea(cpu, 0, 16);
                immediate = sign_extend(cpu, pfq_fetchb(cpu));
                mul(cpu, cpu_data & 0xFFFF, immediate);
                set_reg(cpu, cpu_reg, cpu_data);
                set_co_mul(cpu, 16, cpu_dest != ((cpu_data & 0x8000) ? 0xffff : 0));
                handled = 1;
                break;

            case 0x6c ... 0x6d:    /* INM dst, DW/INS dst, DX */
                bits    = 8 << (cpu_opcode & 1);
                handled = 1;
                if (!repeating)
                    wait_cycs_cpu(cpu, 2, 0);

                if (rep_action(cpu, bits))
                    break;
                else if (!repeating)
                    wait_cycs_cpu(cpu, 7, 0);

                if (bits == 16) {
                    writememw(cpu, es, DI, cpu_inw(cpu, DX));
                    DI += (cpu_state.flags & D_FLAG) ? -2 : 2;
                } else {
                    writememb(cpu, es, DI, cpu_inb(cpu, DX));
                    DI += (cpu_state.flags & D_FLAG) ? -1 : 1;
                }

                if (in_rep == 0)
                    break;

                repeating = 1;
                clock_end(cpu);
                break;

            case 0x6e ... 0x6f:    /* OUTM DW, src/OUTS DX, src */
                dest_seg = ovr_seg ? *ovr_seg : ds;
                bits     = 8 << (cpu_opcode & 1);
                handled  = 1;
                if (!repeating)
                    wait_cycs_cpu(cpu, 2, 0);

                if (rep_action(cpu, bits))
                    break;
                else if (!repeating)
                    wait_cycs_cpu(cpu, 7, 0);

                if (bits == 16) {
                    cpu_outw(cpu, DX, readmemw(cpu, dest_seg, SI));
                    SI += (cpu_state.flags & D_FLAG) ? -2 : 2;
                } else {
                    cpu_outb(cpu, DX, readmemb(cpu, dest_seg, SI));
                    SI += (cpu_state.flags & D_FLAG) ? -1 : 1;
                }
                if (in_rep == 0)
                    break;

                repeating = 1;
                clock_end(cpu);
                break;

            case 0xc8:             /* ENTER/PREPARE */
                tempw_int = 0;
                size      = pfq_fetchw(cpu);
                nests     = pfq_fetchb(cpu);

                push(cpu, &BP);
                tempw_int = SP;
                if (nests > 0) {
                    while (--nests) {
                        tempbp = 0;
                        BP -= 2;
                        tempbp = readmemw(cpu, ss, BP);
                        push(cpu, &tempbp);
                    }
                    push(cpu, &tempw_int);
                }
                BP = tempw_int;
                SP -= size;
                handled = 1;
                break;

            case 0xc0 ... 0xc1:    /* rot imm8 */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                if (cpu_mod == 3)
                    wait_cycs_cpu(cpu, 1, 0);
                cpu_808x_access(cpu, 53, bits);
                cpu_data = get_ea(cpu);
                cpu_src  = pfq_fetchb(cpu);

                wait_cycs_cpu(cpu, (cpu_mod != 3) ? 9 : 6, 0);

                if (!cpu_is_nec)
                    cpu_src &= 0x1f;

                while (cpu_src != 0) {
                    cpu_dest = cpu_data;
                    oldc     = cpu_state.flags & C_FLAG;
                    switch (rmdat & 0x38) {
                        case 0x00: /* ROL */
                            set_cf(cpu, top_bit(cpu, cpu_data, bits));
                            cpu_data <<= 1;
                            cpu_data |= ((cpu_state.flags & C_FLAG) ? 1 : 0);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            break;
                        case 0x08: /* ROR */
                            set_cf(cpu, (cpu_data & 1) != 0);
                            cpu_data >>= 1;
                            if (cpu_state.flags & C_FLAG)
                                cpu_data |= (!(cpu_opcode & 1) ? 0x80 : 0x8000);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            break;
                        case 0x10: /* RCL */
                            set_cf(cpu, top_bit(cpu, cpu_data, bits));
                            cpu_data = (cpu_data << 1) | (oldc ? 1 : 0);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            break;
                        case 0x18: /* RCR */
                            set_cf(cpu, (cpu_data & 1) != 0);
                            cpu_data >>= 1;
                            if (oldc)
                                cpu_data |= (!(cpu_opcode & 0x01) ? 0x80 : 0x8000);
                            set_cf(cpu, (cpu_dest & 1) != 0);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            break;
                        case 0x20: /* SHL */
                            set_cf(cpu, top_bit(cpu, cpu_data, bits));
                            cpu_data <<= 1;
                            set_of_rotate(cpu, bits);
                            set_af(cpu, (cpu_data & 0x10) != 0);
                            set_pzs(cpu, bits);
                            break;
                        case 0x28: /* SHR */
                            set_cf(cpu, (cpu_data & 1) != 0);
                            cpu_data >>= 1;
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            set_pzs(cpu, bits);
                            break;
                        case 0x30: /* SETMO - undocumented? */
                            bitwise(cpu, bits, 0xffff);
                            set_cf(cpu, 0);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            set_pzs(cpu, bits);
                            break;
                        case 0x38: /* SAR */
                            set_cf(cpu, (cpu_data & 1) != 0);
                            cpu_data >>= 1;
                            if (!(cpu_opcode & 1))
                                cpu_data |= (cpu_dest & 0x80);
                            else
                                cpu_data |= (cpu_dest & 0x8000);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            set_pzs(cpu, bits);
                            break;
                    }
                    if ((cpu_opcode & 2) != 0)
                        wait_cycs_cpu(cpu, 4, 0);
                    --cpu_src;
                }
                cpu_808x_access(cpu, 17, bits);
                set_ea(cpu, cpu_data);
                handled = 1;
                break;

            case 0xc9: /* LEAVE/DISPOSE */
                SP      = BP;
                BP      = pop(cpu);
                handled = 1;
                break;
        }
    }
    if (!handled) {
        if (!is186 && !cpu_is_nec && (cpu_opcode >= 0x60) && (cpu_opcode <= 0x6f))
            cpu_opcode |= 0x10;

        switch (cpu_opcode) {
            case 0x06:
            case 0x0e:
            case 0x16:
            case 0x1e:             /* PUSH seg */
                cpu_808x_access(cpu, 29, 16);
                push(cpu, &(_opseg[(cpu_opcode >> 3) & 0x03]->seg));
                break;
            case 0x07:
            case 0x0f:
            case 0x17:
            case 0x1f:             /* POP seg */
                cpu_808x_access(cpu, 22, 16);
                if (cpu_opcode == 0x0f) {
                    load_cs(cpu, pop(cpu));
                    pfq_pos = 0;
                } else
                    load_seg(cpu, pop(cpu), _opseg[(cpu_opcode >> 3) & 0x03]);
                wait_cycs_cpu(cpu, 1, 0);
                /* All POP segment instructions suppress interrupts for one instruction. */
                noint = 1;
                break;

            case 0x26:             /* ES: */
            case 0x2e:             /* CS: */
            case 0x36:             /* SS: */
            case 0x3e:             /* DS: */
                wait_cycs_cpu(cpu, 1, 0);
                ovr_seg   = opseg[(cpu_opcode >> 3) & 0x03];
                completed = 0;
                break;

             case 0x00 ... 0x03:    /* alu rm, r / r, rm */
             case 0x08 ... 0x0b:
             case 0x10 ... 0x13:
             case 0x18 ... 0x1b:
             case 0x20 ... 0x23:
             case 0x28 ... 0x2b:
             case 0x30 ... 0x33:
             case 0x38 ... 0x3b:
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 46, bits);
                tempw      = get_ea(cpu);
                cpu_alu_op = (cpu_opcode >> 3) & 7;
                if ((cpu_opcode & 2) == 0) {
                    cpu_dest = tempw;
                    cpu_src  = get_reg(cpu, cpu_reg);
                } else {
                    cpu_dest = get_reg(cpu, cpu_reg);
                    cpu_src  = tempw;
                }
                if (cpu_mod != 3)
                    wait_cycs_cpu(cpu, 2, 0);
                wait_cycs_cpu(cpu, 1, 0);
                alu_op(cpu, bits);
                if (cpu_alu_op != 7) {
                    if ((cpu_opcode & 2) == 0) {
                        cpu_808x_access(cpu, 10, bits);
                        set_ea(cpu, cpu_data);
                        if (cpu_mod == 3)
                            wait_cycs_cpu(cpu, 1, 0);
                    } else {
                        set_reg(cpu, cpu_reg, cpu_data);
                        wait_cycs_cpu(cpu, 1, 0);
                    }
                } else
                    wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0x04 ... 0x05:    /* alu A, imm */
            case 0x0c ... 0x0d:
            case 0x14 ... 0x15:
            case 0x1c ... 0x1d:
            case 0x24 ... 0x25:
            case 0x2c ... 0x2d:
            case 0x34 ... 0x35:
            case 0x3c ... 0x3d:
                bits = 8 << (cpu_opcode & 1);
                wait_cycs_cpu(cpu, 1, 0);
                cpu_data   = pfq_fetch(cpu);
                cpu_dest   = get_accum(cpu, bits); /* AX/AL */
                cpu_src    = cpu_data;
                cpu_alu_op = (cpu_opcode >> 3) & 7;
                alu_op(cpu, bits);
                if (cpu_alu_op != 7)
                    set_accum(cpu, bits, cpu_data);
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0x27:             /* DAA */
                cpu_dest = AL;
                set_of(cpu, 0);
                old_af = !!(cpu_state.flags & A_FLAG);
                if ((cpu_state.flags & A_FLAG) || (AL & 0x0f) > 9) {
                    cpu_src  = 6;
                    cpu_data = cpu_dest + cpu_src;
                    set_of_add(cpu, 8);
                    cpu_dest = cpu_data;
                    set_af(cpu, 1);
                }
                if ((cpu_state.flags & C_FLAG) || AL > (old_af ? 0x9f : 0x99)) {
                    cpu_src  = 0x60;
                    cpu_data = cpu_dest + cpu_src;
                    set_of_add(cpu, 8);
                    cpu_dest = cpu_data;
                    set_cf(cpu, 1);
                }
                AL = cpu_dest;
                set_pzs(cpu, 8);
                wait_cycs_cpu(cpu, 3, 0);
                break;
            case 0x2f:             /* DAS */
                cpu_dest = AL;
                set_of(cpu, 0);
                old_af = !!(cpu_state.flags & A_FLAG);
                if ((cpu_state.flags & A_FLAG) || ((AL & 0xf) > 9)) {
                    cpu_src  = 6;
                    cpu_data = cpu_dest - cpu_src;
                    set_of_sub(cpu, 8);
                    cpu_dest = cpu_data;
                    set_af(cpu, 1);
                }
                if ((cpu_state.flags & C_FLAG) || AL > (old_af ? 0x9f : 0x99)) {
                    cpu_src  = 0x60;
                    cpu_data = cpu_dest - cpu_src;
                    set_of_sub(cpu, 8);
                    cpu_dest = cpu_data;
                    set_cf(cpu, 1);
                }
                AL = cpu_dest;
                set_pzs(cpu, 8);
                wait_cycs_cpu(cpu, 3, 0);
                break;
            case 0x37:             /* AAA */
                wait_cycs_cpu(cpu, 1, 0);
                if ((cpu_state.flags & A_FLAG) || ((AL & 0xf) > 9)) {
                    cpu_src = 6;
                    ++AH;
                    set_ca(cpu);
                } else {
                    cpu_src = 0;
                    clear_ca(cpu);
                    wait_cycs_cpu(cpu, 1, 0);
                }
                cpu_dest = AL;
                cpu_data = cpu_dest + cpu_src;
                set_of_add(cpu, 8);
                aa(cpu);
                break;
            case 0x3f:             /* AAS */
                wait_cycs_cpu(cpu, 1, 0);
                if ((cpu_state.flags & A_FLAG) || ((AL & 0xf) > 9)) {
                    cpu_src = 6;
                    --AH;
                    set_ca(cpu);
                } else {
                    cpu_src = 0;
                    clear_ca(cpu);
                    wait_cycs_cpu(cpu, 1, 0);
                }
                cpu_dest = AL;
                cpu_data = cpu_dest - cpu_src;
                set_of_sub(cpu, 8);
                aa(cpu);
                break;

            case 0x40 ... 0x4f:    /* INCDEC rw */
                wait_cycs_cpu(cpu, 1, 0);
                cpu_dest = cpu_state.regs[cpu_opcode & 7].w;
                cpu_src  = 1;
                bits     = 16;
                if ((cpu_opcode & 8) == 0) {
                    cpu_data = cpu_dest + cpu_src;
                    set_of_add(cpu, bits);
                } else {
                    cpu_data = cpu_dest - cpu_src;
                    set_of_sub(cpu, bits);
                }
                do_af(cpu);
                set_pzs(cpu, 16);
                cpu_state.regs[cpu_opcode & 7].w = cpu_data;
                break;

            case 0x50 ... 0x57:    /* PUSH r16 */
                cpu_808x_access(cpu, 30, 16);
                push(cpu, &(cpu_state.regs[cpu_opcode & 0x07].w));
                break;
            case 0x58 ... 0x5f:    /* POP r16 */
                cpu_808x_access(cpu, 23, 16);
                cpu_state.regs[cpu_opcode & 0x07].w = pop(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0x70 ... 0x71:    /* JO, JNO */
                jcc(cpu, cpu_opcode, cpu_state.flags & V_FLAG);
                break;
            case 0x72 ... 0x73:    /* JB, JNB */
                jcc(cpu, cpu_opcode, cpu_state.flags & C_FLAG);
                break;
            case 0x74 ... 0x75:    /* JE, JNE */
                jcc(cpu, cpu_opcode, cpu_state.flags & Z_FLAG);
                break;
            case 0x76 ... 0x77:    /* JBE, JBBE */
                jcc(cpu, cpu_opcode, cpu_state.flags & (C_FLAG | Z_FLAG));
                break;
            case 0x78 ... 0x79:    /* JS, JNS */
                jcc(cpu, cpu_opcode, cpu_state.flags & N_FLAG);
                break;
            case 0x7a ... 0x7b:    /* JP, JNP */
                jcc(cpu, cpu_opcode, cpu_state.flags & P_FLAG);
                break;
            case 0x7c ... 0x7d:    /* JL, JNL */
                temp  = (cpu_state.flags & N_FLAG) ? 1 : 0;
                temp2 = (cpu_state.flags & V_FLAG) ? 1 : 0;
                jcc(cpu, cpu_opcode, temp ^ temp2);
                break;
            case 0x7e ... 0x7f:    /* JLE, JNLE */
                temp  = (cpu_state.flags & N_FLAG) ? 1 : 0;
                temp2 = (cpu_state.flags & V_FLAG) ? 1 : 0;
                jcc(cpu, cpu_opcode, (cpu_state.flags & Z_FLAG) || (temp != temp2));
                break;

            case 0x80 ... 0x83:    /* alu rm, imm */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 47, bits);
                cpu_data = get_ea(cpu);
                cpu_dest = cpu_data;
                if (cpu_mod != 3)
                    wait_cycs_cpu(cpu, 3, 0);
                if (cpu_opcode == 0x81) {
                    if (cpu_mod == 3)
                        wait_cycs_cpu(cpu, 1, 0);
                    cpu_src = pfq_fetchw(cpu);
                } else {
                    if (cpu_mod == 3)
                        wait_cycs_cpu(cpu, 1, 0);
                    if (cpu_opcode == 0x83)
                        cpu_src = sign_extend(cpu, pfq_fetchb(cpu));
                    else
                        cpu_src = pfq_fetchb(cpu) | 0xff00;
                }
                wait_cycs_cpu(cpu, 1, 0);
                cpu_alu_op = (rmdat & 0x38) >> 3;
                alu_op(cpu, bits);
                if (cpu_alu_op != 7) {
                    cpu_808x_access(cpu, 11, bits);
                    set_ea(cpu, cpu_data);
                } else {
                    if (cpu_mod != 3)
                        wait_cycs_cpu(cpu, 1, 0);
                }
                break;

            case 0x84 ... 0x85:
                /* TEST rm, reg */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 48, bits);
                cpu_data = get_ea(cpu);
                test(cpu, bits, cpu_data, get_reg(cpu, cpu_reg));
                if (cpu_mod == 3)
                    wait_cycs_cpu(cpu, 2, 0);
                wait_cycs_cpu(cpu, 2, 0);
                break;
            case 0x86 ... 0x87:
                /* XCHG rm, reg */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 49, bits);
                cpu_data = get_ea(cpu);
                cpu_src  = get_reg(cpu, cpu_reg);
                set_reg(cpu, cpu_reg, cpu_data);
                wait_cycs_cpu(cpu, 3, 0);
                cpu_808x_access(cpu, 12, bits);
                set_ea(cpu, cpu_src);
                break;

            case 0x88 ... 0x89:
                /* MOV rm, reg */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                cpu_808x_access(cpu, 13, bits);
                set_ea(cpu, get_reg(cpu, cpu_reg));
                break;
            case 0x8a ... 0x8b:
                /* MOV reg, rm */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 50, bits);
                set_reg(cpu, cpu_reg, get_ea(cpu));
                wait_cycs_cpu(cpu, 1, 0);
                if (cpu_mod != 3)
                    wait_cycs_cpu(cpu, 2, 0);
                break;

            case 0x8c:             /* MOV w,sreg */
                do_mod_rm(cpu);
                if (cpu_mod == 3)
                    wait_cycs_cpu(cpu, 1, 0);
                cpu_808x_access(cpu, 14, 16);
                seteaw(cpu, _opseg[(rmdat & 0x18) >> 3]->seg);
                break;

            case 0x8d:             /* LEA */
                do_mod_rm(cpu);
                cpu_state.regs[cpu_reg].w = cpu_state.eaaddr;
                wait_cycs_cpu(cpu, 1, 0);
                if (cpu_mod != 3)
                    wait_cycs_cpu(cpu, 2, 0);
                break;

            case 0x8e:             /* MOV sreg,w */
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 51, 16);
                tempw = geteaw(cpu);
                if ((rmdat & 0x18) == 0x08) {
                    load_cs(cpu, tempw);
                    pfq_clear_pos(cpu);
                } else
                    load_seg(cpu, tempw, _opseg[(rmdat & 0x18) >> 3]);
                wait_cycs_cpu(cpu, 1, 0);
                if (cpu_mod != 3)
                    wait_cycs_cpu(cpu, 2, 0);
                if (((rmdat & 0x18) >> 3) == 2)
                    noint = 1;
                break;

            case 0x8f:             /* POPW */
                do_mod_rm(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                cpu_src = cpu_state.eaaddr;
                cpu_808x_access(cpu, 24, 16);
                if (cpu_mod != 3)
                    wait_cycs_cpu(cpu, 2, 0);
                cpu_data         = pop(cpu);
                cpu_state.eaaddr = cpu_src;
                wait_cycs_cpu(cpu, 2, 0);
                cpu_808x_access(cpu, 15, 16);
                seteaw(cpu, cpu_data);
                break;

            case 0x90 ... 0x97:    /* XCHG AX, rw */
                wait_cycs_cpu(cpu, 1, 0);
                cpu_data                     = cpu_state.regs[cpu_opcode & 7].w;
                cpu_state.regs[cpu_opcode & 7].w = AX;
                AX                           = cpu_data;
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0x98:             /* CBW */
                wait_cycs_cpu(cpu, 1, 0);
                AX = sign_extend(cpu, AL);
                break;
            case 0x99:             /* CWD */
                wait_cycs_cpu(cpu, 4, 0);
                if (!top_bit(cpu, AX, 16))
                    DX = 0;
                else {
                    wait_cycs_cpu(cpu, 1, 0);
                    DX = 0xffff;
                }
                break;
            case 0x9a:             /* CALL FAR */
                wait_cycs_cpu(cpu, 1, 0);
                new_ip = pfq_fetchw(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                new_cs = pfq_fetchw(cpu);
                if (is_new_biu)
                    biu_suspend_fetch();
                else {
                    pfq_clear(cpu);
                    cpu_808x_access(cpu, 31, 16);
                }
                push(cpu, &(CS));
                if (!is_new_biu)
                    cpu_808x_access(cpu, 60, 16);
                cpu_state.oldpc = cpu_state.pc;
                load_cs(cpu, new_cs);
                set_ip(cpu, new_ip);
                if (is_new_biu) {
                    wait_cycs_cpu(cpu, 3, 0);
                    biu_queue_flush();
                }
                cpu_808x_access(cpu, 32, 16);
                push(cpu, (uint16_t *) &(cpu_state.oldpc));
                break;
            case 0x9b:             /* WAIT */
                if (!repeating)
                    wait_cycs_cpu(cpu, 2, 0);
                wait_cycs_cpu(cpu, 5, 0);
#ifdef NO_HACK
                if (irq_pending(cpu, 0)) {
                    wait_cycs_cpu(cpu, 7, 0);
                    check_interrupts(cpu, 0);
                } else {
                    repeating = 1;
                    completed = 0;
                    if (!is_new_biu)
                        clock_end(cpu);
                }
#else
                wait_cycs_cpu(cpu, 7, 0);
                if (fpu_softfloat && (fpu_state.swd & FPU_SW_Summary) && !(fpu_state.cwd & FPU_SW_Summary))
                    bus_fpu_int_set_c(1);
                check_interrupts(cpu, 0);
#endif
                break;
            case 0x9c:             /* PUSHF */
                cpu_808x_access(cpu, 33, 16);
                if (cpu_is_nec)
                    tempw = (cpu_state.flags & 0x8fd7) | 0x7000;
                else
                    tempw = (cpu_state.flags & 0x0fd7) | 0xf000;
                push(cpu, &tempw);
                break;
            case 0x9d: {           /* POPF */
                uint16_t old_flags = cpu_state.flags;
                cpu_808x_access(cpu, 25, 16);
                if (cpu_is_nec && cpu_md_write_disable)
                    cpu_state.flags = pop(cpu) | 0x8002;
                else
                    cpu_state.flags = pop(cpu) | 0x0002;
                wait_cycs_cpu(cpu, 1, 0);
                if ((old_flags ^ cpu_state.flags) & T_FLAG)
                    noint = 1;
                break;
            } case 0x9e:           /* SAHF */
                wait_cycs_cpu(cpu, 1, 0);
                cpu_state.flags = (cpu_state.flags & 0xff02) | AH;
                wait_cycs_cpu(cpu, 2, 0);
                break;
            case 0x9f:             /* LAHF */
                wait_cycs_cpu(cpu, 1, 0);
                AH = cpu_state.flags & 0xd7;
                break;

            case 0xa0 ... 0xa1:    /* MOV A, [iw] */
                bits = 8 << (cpu_opcode & 1);
                wait_cycs_cpu(cpu, 1, 0);
                cpu_state.eaaddr = pfq_fetchw(cpu);
                cpu_808x_access(cpu, 1, bits);
                set_accum(cpu, bits, readmem(cpu, (ovr_seg ? *ovr_seg : ds)));
                wait_cycs_cpu(cpu, 1, 0);
                break;
            case 0xa2 ... 0xa3:    /* MOV [iw], A */
                bits = 8 << (cpu_opcode & 1);
                wait_cycs_cpu(cpu, 1, 0);
                cpu_state.eaaddr = pfq_fetchw(cpu);
                cpu_808x_access(cpu, 7, bits);
                writemem(cpu, (ovr_seg ? *ovr_seg : ds), get_accum(cpu, bits));
                break;

            case 0xa4 ... 0xa5:    /* MOVS */
            case 0xac ... 0xad:    /* LODS */
                bits = 8 << (cpu_opcode & 1);
                if (!repeating) {
                    wait_cycs_cpu(cpu, 1, 0);
                    if ((cpu_opcode & 8) == 0 && in_rep != 0)
                        wait_cycs_cpu(cpu, 1, 0);
                }
                if (rep_action(cpu, bits)) {
                    wait_cycs_cpu(cpu, 1, 0);
                    if ((cpu_opcode & 8) != 0)
                         wait_cycs_cpu(cpu, 1, 0);
                    break;
                }
                if (in_rep != 0 && (cpu_opcode & 8) != 0)
                    wait_cycs_cpu(cpu, 1, 0);
                cpu_808x_access(cpu, 20, bits);
                lods(cpu, bits);
                if ((cpu_opcode & 8) == 0) {
                    cpu_808x_access(cpu, 27, bits);
                    stos(cpu, bits);
                } else {
                    set_accum(cpu, bits, cpu_data);
                    if (in_rep != 0)
                        wait_cycs_cpu(cpu, 2, 0);
                }
                if (in_rep == 0) {
                    wait_cycs_cpu(cpu, 3, 0);
                    if ((cpu_opcode & 8) != 0)
                        wait_cycs_cpu(cpu, 1, 0);
                    break;
                }
                repeating = 1;
                if (!is_new_biu)
                    clock_end(cpu);
                break;

            case 0xa6 ... 0xa7:    /* CMPS */
            case 0xae ... 0xaf:    /* SCAS */
                bits = 8 << (cpu_opcode & 1);
                if (!repeating)
                    wait_cycs_cpu(cpu, 1, 0);
                if (rep_action(cpu, bits)) {
                    wait_cycs_cpu(cpu, 2, 0);
                    break;
                }
                if (in_rep != 0)
                    wait_cycs_cpu(cpu, 1, 0);
                wait_cycs_cpu(cpu, 1, 0);
                cpu_dest = get_accum(cpu, bits);
                if ((cpu_opcode & 8) == 0) {
                    cpu_808x_access(cpu, 21, bits);
                    lods(cpu, bits);
                    wait_cycs_cpu(cpu, 1, 0);
                    cpu_dest = cpu_data;
                }
                cpu_808x_access(cpu, 2, bits);
                cpu_state.eaaddr = DI;
                cpu_data         = readmem(cpu, es);
                DI               = string_increment(cpu, bits);
                cpu_src          = cpu_data;
                sub(cpu, bits);
                wait_cycs_cpu(cpu, 2, 0);
                if (in_rep == 0) {
                    wait_cycs_cpu(cpu, 3, 0);
                    break;
                }
                if ((!!(cpu_state.flags & (rep_c_flag ? C_FLAG : Z_FLAG))) == (in_rep == 1)) {
                    completed = 1;
                    wait_cycs_cpu(cpu, 4, 0);
                    break;
                }
                repeating = 1;
                if (!is_new_biu)
                    clock_end(cpu);
                break;

            case 0xa8 ... 0xa9:    /* TEST A, imm */
                bits = 8 << (cpu_opcode & 1);
                wait_cycs_cpu(cpu, 1, 0);
                cpu_data = pfq_fetch(cpu);
                test(cpu, bits, get_accum(cpu, bits), cpu_data);
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0xaa ... 0xab:    /* STOS */
                bits = 8 << (cpu_opcode & 1);
                if (!repeating) {
                    wait_cycs_cpu(cpu, 1, 0);
                    if (in_rep != 0)
                        wait_cycs_cpu(cpu, 1, 0);
                }
                if (rep_action(cpu, bits)) {
                    wait_cycs_cpu(cpu, 1, 0);
                    break;
                }
                cpu_data = AX;
                cpu_808x_access(cpu, 28, bits);
                stos(cpu, bits);
                if (in_rep == 0) {
                    wait_cycs_cpu(cpu, 3, 0);
                    break;
                }
                repeating = 1;
                if (!is_new_biu)
                    clock_end(cpu);
                break;

            case 0xb0 ... 0xb7:    /* MOV cpu_reg,#8 */
                wait_cycs_cpu(cpu, 1, 0);
                if (cpu_opcode & 0x04)
                    cpu_state.regs[cpu_opcode & 0x03].b.h = pfq_fetchb(cpu);
                else
                    cpu_state.regs[cpu_opcode & 0x03].b.l = pfq_fetchb(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0xb8 ... 0xbf:    /* MOV cpu_reg,#16 */
                wait_cycs_cpu(cpu, 1, 0);
                cpu_state.regs[cpu_opcode & 0x07].w = pfq_fetchw(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0xc0 ... 0xc3:    /* RET */
            case 0xc8 ... 0xcb:
                bits = 8 + (cpu_opcode & 0x08);
                if ((cpu_opcode & 9) != 1)
                    wait_cycs_cpu(cpu, 1, 0);
                if (!(cpu_opcode & 1)) {
                    cpu_src = pfq_fetchw(cpu);
                    wait_cycs_cpu(cpu, 1, 0);
                }
                if ((cpu_opcode & 9) == 9)
                    wait_cycs_cpu(cpu, 1, 0);
                if (is_new_biu)
                    biu_suspend_fetch();
                else
                    pfq_clear(cpu);
                cpu_808x_access(cpu, 26, bits);
                new_ip = pop(cpu);
                wait_cycs_cpu(cpu, 2, 0);
                if ((cpu_opcode & 8) == 0)
                    new_cs = CS;
                else {
                    cpu_808x_access(cpu, 42, bits);
                    new_cs = pop(cpu);
                    if (cpu_opcode & 1)
                        wait_cycs_cpu(cpu, 1, 0);
                }
                if (!(cpu_opcode & 1)) {
                    SP += cpu_src;
                    wait_cycs_cpu(cpu, 1, 0);
                }
                load_cs(cpu, new_cs);
                cpu_808x_access(cpu, 72, bits);
                set_ip(cpu, new_ip);
                if (is_new_biu)
                    biu_queue_flush();
                break;

            case 0xc4 ... 0xc5:    /* LsS rw, rmd */
                do_mod_rm(cpu);
                bits = 16;
                cpu_808x_access(cpu, 52, bits);
                read_ea(cpu, 1, bits);
                cpu_state.regs[cpu_reg].w = cpu_data;
                cpu_808x_access(cpu, 57, bits);
                read_ea2(cpu, bits);
                load_seg(cpu, cpu_data, (cpu_opcode & 0x01) ? &cpu_state.seg_ds : &cpu_state.seg_es);
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0xc6 ... 0xc7:    /* MOV rm, imm */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                if (cpu_mod != 3)
                    wait_cycs_cpu(cpu, 2, 0);
                cpu_data = pfq_fetch(cpu);
                if (cpu_mod == 3)
                    wait_cycs_cpu(cpu, 1, 0);
                cpu_808x_access(cpu, 16, bits);
                set_ea(cpu, cpu_data);
                break;

            case 0xcc:             /* INT 3 */
#ifdef USE_GDBSTUB
                /* A debugger breakpoint: stop on it, and fetch from it
                   again once the original byte is back. */
                if (cpu->_is_main_cpu && gdbstub_int3()) {
                    flush_prefetch_808x();
                    break;
                }
#endif
                interrupt(cpu, 3);
                break;
            case 0xcd:             /* INT */
                wait_cycs_cpu(cpu, 1, 0);
                interrupt(cpu, pfq_fetchb(cpu));
                break;
            case 0xce:             /* INTO */
                wait_cycs_cpu(cpu, 3, 0);
                if (cpu_state.flags & V_FLAG) {
                    wait_cycs_cpu(cpu, 2, 0);
                    interrupt(cpu, 4);
                }
                break;
            case 0xcf:             /* IRET */
                cpu_808x_access(cpu, 43, 8);
                new_ip = pop(cpu);
                wait_cycs_cpu(cpu, 3, 0);
                cpu_808x_access(cpu, 44, 8);
                new_cs = pop(cpu);
                load_cs(cpu, new_cs);
                cpu_808x_access(cpu, 62, 8);
                set_ip(cpu, new_ip);
                if (is_new_biu)
                    biu_queue_flush();
                cpu_808x_access(cpu, 45, 8);
                if (cpu_is_nec && cpu_md_write_disable)
                    cpu_state.flags = pop(cpu) | 0x8002;
                else
                    cpu_state.flags = pop(cpu) | 0x0002;
                wait_cycs_cpu(cpu, 5, 0);
                /* The 80C88 compatibility predicates delay TF, not INTR;
                 * legacy models keep their upstream interpretation of noint. */
                noint      = 2;
                nmi_enable = 1;
                /* ... and an 80186 lets DMA run again from here. */
                cpu_dhlt_events++;
                cpu_dhlt_last_event = 2;
                break;

            case 0xd0 ... 0xd3:    /* rot rm */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                if (cpu_mod == 3)
                    wait_cycs_cpu(cpu, 1, 0);
                cpu_808x_access(cpu, 53, bits);
                cpu_data = get_ea(cpu);
                if ((cpu_opcode & 2) == 0) {
                    cpu_src = 1;
                    wait_cycs_cpu(cpu, (cpu_mod != 3) ? 4 : 0, 0);
                } else {
                    cpu_src = CL;
                    wait_cycs_cpu(cpu, (cpu_mod != 3) ? 9 : 6, 0);
                }
                if (is186 && !cpu_is_nec)
                    cpu_src &= 0x1f;
                while (cpu_src != 0) {
                    cpu_dest = cpu_data;
                    oldc     = cpu_state.flags & C_FLAG;
                    switch (rmdat & 0x38) {
                        case 0x00: /* ROL */
                            set_cf(cpu, top_bit(cpu, cpu_data, bits));
                            cpu_data <<= 1;
                            cpu_data |= ((cpu_state.flags & C_FLAG) ? 1 : 0);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            break;
                        case 0x08: /* ROR */
                            set_cf(cpu, (cpu_data & 1) != 0);
                            cpu_data >>= 1;
                            if (cpu_state.flags & C_FLAG)
                                cpu_data |= (!(cpu_opcode & 1) ? 0x80 : 0x8000);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            break;
                        case 0x10: /* RCL */
                            set_cf(cpu, top_bit(cpu, cpu_data, bits));
                            cpu_data = (cpu_data << 1) | (oldc ? 1 : 0);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            break;
                        case 0x18: /* RCR */
                            set_cf(cpu, (cpu_data & 1) != 0);
                            cpu_data >>= 1;
                            if (oldc)
                                cpu_data |= (!(cpu_opcode & 0x01) ? 0x80 : 0x8000);
                            set_cf(cpu, (cpu_dest & 1) != 0);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            break;
                        case 0x20: /* SHL */
                            set_cf(cpu, top_bit(cpu, cpu_data, bits));
                            cpu_data <<= 1;
                            set_of_rotate(cpu, bits);
                            set_af(cpu, (cpu_data & 0x10) != 0);
                            set_pzs(cpu, bits);
                            break;
                        case 0x28: /* SHR */
                            set_cf(cpu, (cpu_data & 1) != 0);
                            cpu_data >>= 1;
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            set_pzs(cpu, bits);
                            break;
                        case 0x30: /* SETMO - undocumented? */
                            bitwise(cpu, bits, 0xffff);
                            set_cf(cpu, 0);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            set_pzs(cpu, bits);
                            break;
                        case 0x38: /* SAR */
                            set_cf(cpu, (cpu_data & 1) != 0);
                            cpu_data >>= 1;
                            if (!(cpu_opcode & 1))
                                cpu_data |= (cpu_dest & 0x80);
                            else
                                cpu_data |= (cpu_dest & 0x8000);
                            set_of_rotate(cpu, bits);
                            set_af(cpu, 0);
                            set_pzs(cpu, bits);
                            break;
                    }
                    if ((cpu_opcode & 2) != 0)
                        wait_cycs_cpu(cpu, 4, 0);
                    --cpu_src;
                }
                cpu_808x_access(cpu, 17, bits);
                set_ea(cpu, cpu_data);
                break;

            case 0xd4:             /* AAM */
                wait_cycs_cpu(cpu, 1, 0);
                cpu_src = pfq_fetchb(cpu);
                if (x86_div(cpu, AL, 0)) {
                    cpu_data = AL;
                    set_pzs(cpu, 8);
                }
                break;
            case 0xd5:             /* AAD */
                wait_cycs_cpu(cpu, 1, 0);
                if (cpu_is_nec) {
                    (void) pfq_fetchb(cpu);
                    mul(cpu, 10, AH);
                } else
                    mul(cpu, pfq_fetchb(cpu), AH);
                cpu_dest = AL;
                cpu_src  = cpu_data;
                add(cpu, 8);
                AL = cpu_data;
                AH = 0x00;
                set_pzs(cpu, 8);
                break;
            case 0xd6:             /* SALC */
                if (!cpu_is_nec) {
                    wait_cycs_cpu(cpu, 1, 0);
                    AL = (cpu_state.flags & C_FLAG) ? 0xff : 0x00;
                    wait_cycs_cpu(cpu, 1, 0);
                    break;
                }
                fallthrough;
            case 0xd7:             /* XLATB */
                cpu_state.eaaddr = (BX + AL) & 0xffff;
                cpu_808x_access(cpu, 4, 8);
                AL = readmemb(cpu, (ovr_seg ? *ovr_seg : ds), cpu_state.eaaddr);
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0xd8 ... 0xdf:    /* esc i, r, rm */
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 54, 16);
                tempw = cpu_state.pc;
                x87_op = ((cpu_opcode & 0x07) << 8) | (rmdat & 0xff);
                if (!hasfpu)
                    geteaw(cpu);
                else {
                    x86_cpu_t *saved_cpu_cur = cpu_cur;
                    if (cpu != cpu_cur)
                        cpu_switch(cpu);
                    if (fpu_softfloat)  switch (cpu_opcode) {
                    case 0xd8:
                        ops_sf_fpu_8087_d8[(rmdat >> 3) & 0x1f](rmdat);
                        break;
                    case 0xd9:
                        ops_sf_fpu_8087_d9[rmdat & 0xff](rmdat);
                        break;
                    case 0xda:
                        ops_sf_fpu_8087_da[rmdat & 0xff](rmdat);
                        break;
                    case 0xdb:
                        ops_sf_fpu_8087_db[rmdat & 0xff](rmdat);
                        break;
                    case 0xdc:
                        ops_sf_fpu_8087_dc[(rmdat >> 3) & 0x1f](rmdat);
                        break;
                    case 0xdd:
                        ops_sf_fpu_8087_dd[rmdat & 0xff](rmdat);
                        break;
                    case 0xde:
                        ops_sf_fpu_8087_de[rmdat & 0xff](rmdat);
                        break;
                    case 0xdf:
                        ops_sf_fpu_8087_df[rmdat & 0xff](rmdat);
                        break;

                    default:
                        break;
                } else  switch (cpu_opcode) {
                    case 0xd8:
                        ops_fpu_8087_d8[(rmdat >> 3) & 0x1f](rmdat);
                        break;
                    case 0xd9:
                        ops_fpu_8087_d9[rmdat & 0xff](rmdat);
                        break;
                    case 0xda:
                        ops_fpu_8087_da[rmdat & 0xff](rmdat);
                        break;
                    case 0xdb:
                        ops_fpu_8087_db[rmdat & 0xff](rmdat);
                        break;
                    case 0xdc:
                        ops_fpu_8087_dc[(rmdat >> 3) & 0x1f](rmdat);
                        break;
                    case 0xdd:
                        ops_fpu_8087_dd[rmdat & 0xff](rmdat);
                        break;
                    case 0xde:
                        ops_fpu_8087_de[rmdat & 0xff](rmdat);
                        break;
                    case 0xdf:
                        ops_fpu_8087_df[rmdat & 0xff](rmdat);
                        break;

                    default:
                        break;
                }
                    if (cpu != saved_cpu_cur)
                        cpu_switch(saved_cpu_cur);
                }
                cpu_state.fpu_op = x87_op;
                cpu_state.fpu_CS = cpu_state.temp_CS;
                cpu_state.fpu_cs = cpu_state.temp_cs;
                cpu_state.fpu_pc = cpu_state.temp_pc;
                cpu_state.fpu_DS = easeg >> 4;
                cpu_state.fpu_ds = easeg;
                cpu_state.fpu_ea = cpu_state.eaaddr;
                cpu_state.pc = tempw; /* Do this as the x87 code advances it, which is needed on
                                         the 286+ core, but not here. */
                wait_cycs_cpu(cpu, 1, 0);
                if (cpu_mod != 3)
                    wait_cycs_cpu(cpu, 2, 0);
                break;

            case 0xe0 ... 0xe3:    /* LOOP */
                wait_cycs_cpu(cpu, 3, 0);
                cpu_data = pfq_fetchb(cpu);
                if (cpu_opcode != 0xe2)
                    wait_cycs_cpu(cpu, 1, 0);
                if (cpu_opcode != 0xe3) {
                    --CX;
                    oldc = (CX != 0);
                    switch (cpu_opcode) {
                        case 0xe0:
                            if (cpu_state.flags & Z_FLAG)
                                oldc = 0;
                            break;
                        case 0xe1:
                             if (!(cpu_state.flags & Z_FLAG))
                                 oldc = 0;
                             break;
                    }
                } else
                    oldc = (CX == 0);
                if (oldc)
                    jump_short(cpu);
                break;

            case 0xe4 ... 0xe7:
            case 0xec ... 0xef:
                bits = 8 << (cpu_opcode & 1);
                if ((cpu_opcode & 0x0e) != 0x0c)
                    wait_cycs_cpu(cpu, 1, 0);
                if ((cpu_opcode & 8) == 0)
                    cpu_data = pfq_fetchb(cpu);
                else
                    cpu_data = DX;
                cpu_state.eaaddr = cpu_data;
                if ((cpu_opcode & 2) == 0) {
                    cpu_808x_access(cpu, 3, bits);
                    if (cpu_opcode & 1)
                        cpu_io(cpu, 16, 0, cpu_data);
                    else
                        cpu_io(cpu, 8, 0, cpu_data);
                    wait_cycs_cpu(cpu, 1, 0);
                } else {
                    if ((cpu_opcode & 8) == 0)
                        cpu_808x_access(cpu, 8, bits);
                    else
                        cpu_808x_access(cpu, 9, bits);
                    if (cpu_opcode & 1)
                        cpu_io(cpu, 16, 1, cpu_data);
                    else
                        cpu_io(cpu, 8, 1, cpu_data);
                }
                break;

            case 0xe8:             /* CALL rel 16 */
                wait_cycs_cpu(cpu, 1, 0);
                cpu_state.oldpc = jump_near(cpu);
                cpu_808x_access(cpu, 34, 8);
                push(cpu, (uint16_t *) &(cpu_state.oldpc));
                break;
            case 0xe9:             /* JMP rel 16 */
                wait_cycs_cpu(cpu, 1, 0);
                jump_near(cpu);
                break;
            case 0xea:             /* JMP far */
                wait_cycs_cpu(cpu, 1, 0);
                addr = pfq_fetchw(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                tempw = pfq_fetchw(cpu);
                load_cs(cpu, tempw);
                cpu_808x_access(cpu, 70, 8);
                if (is_new_biu)
                    biu_suspend_fetch();
                else
                    pfq_clear(cpu);
                set_ip(cpu, addr);
                if (is_new_biu)
                    biu_queue_flush();
                break;
            case 0xeb:             /* JMP rel */
                wait_cycs_cpu(cpu, 1, 0);
                cpu_data = (int8_t) pfq_fetchb(cpu);
                jump_short(cpu);
                wait_cycs_cpu(cpu, 1, 0);
                break;

            case 0xf0 ... 0xf1:    /*LOCK - F1 is alias*/
                in_lock = 1;
                wait_cycs_cpu(cpu, 1, 0);
                completed = 0;
                break;

            case 0xf2 ... 0xf3:    /* REPNE, REPE */
                wait_cycs_cpu(cpu, 1, 0);
                in_rep     = (cpu_opcode == 0xf2 ? 1 : 2);
                completed  = 0;
                rep_c_flag = 0;
                break;

            case 0xf4:             /* HLT */
                if (!repeating) {
                    wait_cycs_cpu(cpu, 1, 0);
                    pfq_clear(cpu);
                }
                wait_cycs_cpu(cpu, 1, 0);
                if (irq_pending(cpu, cpu_is_nec)) {
                    wait_cycs_cpu(cpu, cycles & 1, 0);
                    check_interrupts(cpu, cpu_is_nec);
                } else {
                    repeating = 1;
                    completed = 0;
                    clock_end(cpu);
                }
                break;
            case 0xf5:             /* CMC */
                wait_cycs_cpu(cpu, 1, 0);
                cpu_state.flags ^= C_FLAG;
                break;

            case 0xf6 ... 0xf7:
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 55, bits);
                cpu_data = get_ea(cpu);
                switch (rmdat & 0x38) {
                    case 0x00: case 0x08:    /* TEST */
                        wait_cycs_cpu(cpu, 2, 0);
                        if (cpu_mod != 3)
                            wait_cycs_cpu(cpu, 1, 0);
                        cpu_src = pfq_fetch(cpu);
                        wait_cycs_cpu(cpu, 1, 0);
                        test(cpu, bits, cpu_data, cpu_src);
                        if (cpu_mod != 3)
                            wait_cycs_cpu(cpu, 1, 0);
                        break;
                    case 0x10: case 0x18:    /* NOT, NEG */
                        wait_cycs_cpu(cpu, 2, 0);
                        if ((rmdat & 0x38) == 0x10)
                            cpu_data = ~cpu_data;
                        else {
                            cpu_src  = cpu_data;
                            cpu_dest = 0;
                            sub(cpu, bits);
                        }
                        cpu_808x_access(cpu, 18, bits);
                        set_ea(cpu, cpu_data);
                        break;
                    case 0x20: case 0x28:    /* MUL, IMUL */
                        old_flags = cpu_state.flags;
                        wait_cycs_cpu(cpu, 1, 0);
                        mul(cpu, get_accum(cpu, bits), cpu_data);
                        if (cpu_opcode & 1) {
                            AX = cpu_data;
                            DX = cpu_dest;
                            set_co_mul(cpu, bits, DX != ((AX & 0x8000) == 0 || (rmdat & 0x38) == 0x20 ? 0 : 0xffff));
                            cpu_data = DX;
                        } else {
                            AL = (uint8_t) cpu_data;
                            AH = (uint8_t) cpu_dest;
                            set_co_mul(cpu, bits, AH != ((AL & 0x80) == 0 || (rmdat & 0x38) == 0x20 ? 0 : 0xff));
                            if (!cpu_is_nec)
                                cpu_data = AH;
                        }
                        set_sf(cpu, bits);
                        set_pf(cpu);
                        if (cpu_mod != 3)
                            wait_cycs_cpu(cpu, 1, 0);
                        /* NOTE: When implementing the V20, care should be taken to not change
                                 the zero flag. */
                        if (cpu_is_nec)
                            cpu_state.flags = (cpu_state.flags & ~Z_FLAG) | (old_flags & Z_FLAG);
                        break;
                    case 0x30: case 0x38:    /* DIV, IDIV */
                        if (cpu_mod != 3)
                            wait_cycs_cpu(cpu, 1, 0);
                        cpu_src = cpu_data;
                        if (x86_div(cpu, AL, AH))
                            wait_cycs_cpu(cpu, 1, 0);
                        break;
                }
                break;

            case 0xf8 ... 0xf9:    /* CLCSTC */
                wait_cycs_cpu(cpu, 1, 0);
                set_cf(cpu, cpu_opcode & 1);
                break;
            case 0xfa ... 0xfb:    /* CLISTI */
                wait_cycs_cpu(cpu, 1, 0);
                if ((cpu_opcode & 1) && !(cpu_state.flags & I_FLAG))
                    noint = 1;
                set_if(cpu, cpu_opcode & 1);
                break;
            case 0xfc ... 0xfd:    /* CLDSTD */
                wait_cycs_cpu(cpu, 1, 0);
                set_df(cpu, cpu_opcode & 1);
                break;

            case 0xfe ... 0xff:    /* misc */
                bits = 8 << (cpu_opcode & 1);
                do_mod_rm(cpu);
                cpu_808x_access(cpu, 56, bits);
                read_ea(cpu, ((rmdat & 0x38) == 0x18) || ((rmdat & 0x38) == 0x28), bits);
                switch (rmdat & 0x38) {
                    case 0x00: case 0x08:    /* INC rm, DEC rm */
                        cpu_dest = cpu_data;
                        cpu_src  = 1;
                        if ((rmdat & 0x38) == 0x00) {
                            cpu_data = cpu_dest + cpu_src;
                            set_of_add(cpu, bits);
                         } else {
                            cpu_data = cpu_dest - cpu_src;
                            set_of_sub(cpu, bits);
                        }
                        do_af(cpu);
                        set_pzs(cpu, bits);
                        wait_cycs_cpu(cpu, 2, 0);
                        cpu_808x_access(cpu, 19, bits);
                        set_ea(cpu, cpu_data);
                        break;
                    case 0x10:               /* CALL rm */
                        cpu_data_opff_rm(cpu);
                        cpu_808x_access(cpu, 63, bits);
                        wait_cycs_cpu(cpu, 1, 0);
                        if (is_new_biu)
                            biu_suspend_fetch();
                        else
                            pfq_clear(cpu);
                        wait_cycs_cpu(cpu, 4, 0);
                        if (cpu_mod != 3)
                            wait_cycs_cpu(cpu, 1, 0);
                        wait_cycs_cpu(cpu, 1, 0); /* Wait. */
                        cpu_state.oldpc = cpu_state.pc;
                        set_ip(cpu, cpu_data);
                        if (is_new_biu)
                            biu_queue_flush();
                        wait_cycs_cpu(cpu, 2, 0);
                        cpu_808x_access(cpu, 35, bits);
                        push(cpu, (uint16_t *) &(cpu_state.oldpc));
                        break;
                    case 0x18:               /* CALL rmd */
                        new_ip = cpu_data;
                        cpu_808x_access(cpu, 58, bits);
                        read_ea2(cpu, bits);
                        if (!(cpu_opcode & 1))
                            cpu_data |= 0xff00;
                        new_cs = cpu_data;
                        cpu_808x_access(cpu, 36, bits);
                        push(cpu, &(CS));
                        cpu_808x_access(cpu, 64, bits);
                        if (!is_new_biu)
                            wait_cycs_cpu(cpu, 4, 0);
                        cpu_state.oldpc = cpu_state.pc;
                        load_cs(cpu, new_cs);
                        set_ip(cpu, new_ip);
                        if (is_new_biu) {
                            wait_cycs_cpu(cpu, 3, 0);
                            biu_queue_flush();
                        }
                        cpu_808x_access(cpu, 37, bits);
                        push(cpu, (uint16_t *) &(cpu_state.oldpc));
                        break;
                    case 0x20:               /* JMP rm */
                        cpu_data_opff_rm(cpu);
                        cpu_808x_access(cpu, 65, bits);
                        set_ip(cpu, cpu_data);
                        if (is_new_biu)
                            biu_queue_flush();
                        break;
                    case 0x28:               /* JMP rmd */
                        new_ip = cpu_data;
                        cpu_808x_access(cpu, 59, bits);
                        read_ea2(cpu, bits);
                        if (!(cpu_opcode & 1))
                            cpu_data |= 0xff00;
                        new_cs = cpu_data;
                        load_cs(cpu, new_cs);
                        cpu_808x_access(cpu, 66, bits);
                        set_ip(cpu, new_ip);
                        if (is_new_biu)
                            biu_queue_flush();
                        break;
                    case 0x30: case 0x38:    /* PUSH rm */
                        if (cpu_mod != 3)
                            wait_cycs_cpu(cpu, 1, 0);
                        cpu_808x_access(cpu, 38, bits);
                        push(cpu, (uint16_t *) &(cpu_data));
                        break;
                }
                break;

            default:
                x808x_log("Illegal cpu_opcode: %02X\n", cpu_opcode);
                pfq_fetchb(cpu);
                wait_cycs_cpu(cpu, 8, 0);
                break;
        }
    }
}

/* Multi-instance 808x / 80186 API. */
#undef is8086
#undef is186
#undef is80c88
#undef is_mazovia
#undef hasfpu
x86_cpu_t *
x86_808x_create(const x86_808x_config_t *cfg, const cpu_bus_t *bus)
{
    x86_cpu_t *cpu = x86_cpu_alloc();
    if (cpu == NULL)
        return NULL;

    cpu->_is_main_cpu = 0;
    cpu->_started     = 1;
    cpu->_nmi_enable  = 1;
    cpu->_pccache     = 0xffffffff;
    cpu->_mmut_hit_r  = (uintptr_t) LOOKUP_INV;
    cpu->_mmut_hit_r2 = (uintptr_t) LOOKUP_INV;
    cpu->_mmut_hit_w  = (uintptr_t) LOOKUP_INV;
    cpu->_smm._old_rammask = 0xffffffff;
    cpu->_smm._io_size     = 1;
    cpu->_ctrl.throttle_period = 8;

    if (cfg != NULL) {
        cpu->_is8086     = cfg->is8086;
        cpu->_is186      = cfg->is186;
        cpu->_is80c88    = cfg->is80c88;
        cpu->_is_nec     = cfg->is_nec;
        cpu->_is_mazovia = cfg->is_mazovia;
        cpu->_hasfpu     = cfg->hasfpu;
        cpu->_x808x.io_cycles      = cfg->io_cycles ? cfg->io_cycles : (cfg->is_mazovia ? 5 : 4);
        cpu->_x808x.refresh_cycles = cfg->refresh_cycles ? cfg->refresh_cycles : 4;
    } else {
        cpu->_is8086 = 1;
        cpu->_is186  = 1;
        cpu->_x808x.io_cycles      = 4;
        cpu->_x808x.refresh_cycles = 4;
    }

    if (bus != NULL)
        cpu->_bus = *bus;

    x86_init_mod1_tables(cpu);
    x86_808x_reset(cpu, 1);
    return cpu;
}

void
x86_808x_destroy(x86_cpu_t *cpu)
{
    x86_cpu_free(cpu);
}

void
x86_808x_attach_i8018x_pcb(x86_cpu_t *cpu, struct i8018x_pcb_t *pcb)
{
    if (cpu != NULL)
        cpu->_i8018x_pcb = pcb;
}

static void
x86_808x_prepare_direct_interrupt(x86_cpu_t *cpu)
{
    /* Mirror rep_action()'s restart-IP preparation when interrupting an
       in-progress REP string instruction directly. Keep HLT wake-up
       separate: HLT sets repeating with in_rep == 0 (or opcode 0xf4) and
       must resume at the instruction following HLT. */
    if ((repeating != 0) && (in_rep != 0) && (cpu_opcode != 0xf4))
        rep_rewind_ip(cpu);

    repeating  = 0;
    completed  = 1;
    in_rep     = 0;
    rep_c_flag = 0;
    ovr_seg    = NULL;
    in_lock    = 0;
    clear_lock = 0;
}

void
x86_808x_nmi(x86_cpu_t *cpu)
{
    if (cpu == NULL)
        return;
    x86_808x_prepare_direct_interrupt(cpu);
    nmi_enable = 0;
    if (use_custom_nmi_vector)
        custom_nmi(cpu);
    else
        interrupt(cpu, 2);
    cpu_dhlt_events++;
    cpu_dhlt_last_event = 1;
}

void
x86_808x_set_ip(x86_cpu_t *cpu, uint16_t ip)
{
    if (cpu == NULL)
        return;
    cpu_state.pc = ip;
    pfq_clear(cpu);
    set_ip(cpu, ip);
}

uint16_t
x86_808x_get_ip(const x86_cpu_t *cpu)
{
    if (cpu == NULL)
        return 0;
    return (uint16_t) (cpu->_state.pc & 0xffff);
}

void
x86_808x_interrupt(x86_cpu_t *cpu, uint16_t addr)
{
    if (cpu != NULL) {
        x86_808x_prepare_direct_interrupt(cpu);
        interrupt(cpu, addr);
    }
}

/* Executes instructions up to the specified number of cycles on `cpu`. */
void
x86_808x_exec(x86_cpu_t *cpu, int32_t cycs)
{
    cycles += cycs;

    while (cycles > 0) {
        cycdiff = cycles;

        /* A board may hold the CPU clock on a part that supports it. Keep
         * continuous peripherals running; the CPU does not execute. */
        if (cpu->_is80c88 && cpu_clock_gated && bus_clock_stop_query(cpu)) {
            cycles -= cycles > 64 ? 64 : cycles;
            clock_end(cpu);
            continue;
        }
        if (cpu->_is80c88 && cpu_clock_gated && (cpu->_bus.clock_stop_query != NULL || (cpu->_is_main_cpu && cpu_clock_stop_query != NULL)))
            check_interrupts(cpu, 0);

        if (!repeating) {
            cpu_state.oldpc = cpu_state.pc;
            /* Temp variables for FPU exception reporting. */
            cpu_state.temp_CS = CS;
            cpu_state.temp_cs = cs;
            cpu_state.temp_pc = cpu_state.pc;
            cpu_opcode        = pfq_fetchb(cpu);
            oldc              = cpu_state.flags & C_FLAG;
            if (clear_lock) {
                in_lock    = 0;
                clear_lock = 0;
            }
            wait_cycs_cpu(cpu, 1, 0);
        }

        x86_808x_exec_instruction(cpu);

        if (completed) {
            repeating  = 0;
            ovr_seg    = NULL;
            in_rep     = 0;
            rep_c_flag = 0;
            if (in_lock)
                clear_lock = 1;
            clock_end(cpu);
            check_interrupts(cpu, 0);

            if (noint)
                noint = 0;

            cpu_alu_op = 0;
        }

        if (cpu->_is_main_cpu) {
#ifdef USE_GDBSTUB
            if (gdbstub_instruction())
                return;
#endif
            if (DEBUGGER_INSTRUCTION_PASS(completed))
                return;
        }
    }
}

void
reset_808x(int hard)
{
    x86_808x_reset(cpu_cur, hard);
}

void
execx86(int cycs)
{
    x86_808x_exec(cpu_cur, cycs);
}
