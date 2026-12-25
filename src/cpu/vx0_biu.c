/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Vx0 BIU emulation.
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
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include "x86.h"
#include <86box/machine.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/ppi.h>
#include <86box/timer.h>
#include <86box/gdbstub.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include "vx0_biu.h"

#define do_cycle()           wait_vx0(1, 0)
#define do_cycle_i()         do_cycle()

#define pfq_ip              (cpu_cur->_vx0.pfq_ip)
#define pfq_in              (cpu_cur->_vx0.pfq_in)
#define pfq_size            (cpu_cur->_vx0.pfq_size)
#define pfq                 (cpu_cur->_vx0.pfq)
#define biu_cycles          (cpu_cur->_vx0.biu_cycles)
#define biu_wait            (cpu_cur->_vx0.biu_wait)
#define biu_wait_length     (cpu_cur->_vx0.biu_wait_length)
#define mem_data            (cpu_cur->_vx0.mem_data)
#define mem_seg             (cpu_cur->_vx0.mem_seg)
#define mem_addr            (cpu_cur->_vx0.mem_addr)
#define biu_state           (cpu_cur->_vx0.biu_state)
#define biu_next_state      (cpu_cur->_vx0.biu_next_state)
#define biu_state_length    (cpu_cur->_vx0.biu_state_length)
#define biu_state_total_len (cpu_cur->_vx0.biu_state_total_len)
#define dma_state           (cpu_cur->_vx0.dma_state)
#define dma_state_length    (cpu_cur->_vx0.dma_state_length)
#define wait_states         (cpu_cur->_vx0.wait_states)
#define fetch_suspended     (cpu_cur->_vx0.fetch_suspended)
#define dma_wait_states     (cpu_cur->_vx0.dma_wait_states)
#define bus_access_done     (cpu_cur->_vx0.bus_access_done)

void biu_pfq_set_pos_cpu(x86_cpu_t *cpu, int pos) { (void) cpu; biu_pfq_set_pos(pos); }
void biu_pfq_set_ip_cpu(x86_cpu_t *cpu, uint16_t ip) { (void) cpu; biu_pfq_set_ip(ip); }
void biu_pfq_set_prefetching_cpu(x86_cpu_t *cpu, int p) { (void) cpu; biu_pfq_set_prefetching(p); }
int biu_pfq_get_pos_cpu(x86_cpu_t *cpu) { (void) cpu; return biu_pfq_get_pos(); }
uint16_t biu_pfq_get_ip_cpu(x86_cpu_t *cpu) { (void) cpu; return biu_pfq_get_ip(); }
int biu_pfq_get_prefetching_cpu(x86_cpu_t *cpu) { (void) cpu; return biu_pfq_get_prefetching(); }
int biu_pfq_get_size_cpu(x86_cpu_t *cpu) { (void) cpu; return biu_pfq_get_size(); }
void wait_vx0_cpu(x86_cpu_t *cpu, int c, int bus) { (void) cpu; wait_vx0(c, bus); }

#define BUS_CYCLE       (biu_cycles & 3)
#define BUS_CYCLE_T1    biu_cycles = 0
#define BUS_CYCLE_NEXT  biu_cycles = (biu_cycles + 1) & 3

/* DEBUG stuff. */
const char *lpBiuStates[7] = { "Ti   ", "Ti S ", "Ti D ", "Ti R ", "Tw   ", "T%i PF", "T%i EU" };

#ifdef ENABLE_VX0_BIU_LOG
int vx0_biu_do_log = ENABLE_VX0_BIU_LOG;

static void
vx0_biu_log(const char *fmt, ...)
{
    va_list ap;

    if (vx0_biu_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define vx0_biu_log(fmt, ...)
#endif

void
biu_pfq_set_pos(int pos)
{
    pfq_pos = pos;
}

void
biu_pfq_set_ip(uint16_t ip)
{
    pfq_ip = ip;
}

void
biu_pfq_set_prefetching(int p)
{
    fetch_suspended = !p;
}

int
biu_pfq_get_pos(void)
{
    return pfq_pos;
}

uint16_t
biu_pfq_get_ip(void)
{
    return pfq_ip;
}

int
biu_pfq_get_prefetching(void)
{
    return !fetch_suspended;
}

int
biu_pfq_get_size(void)
{
    return pfq_size;
}

void
biu_set_bus_cycle(int bus_cycle)
{
    biu_cycles = bus_cycle;
}

void
biu_set_bus_state(int bus_state)
{
    biu_state = bus_state;
}

void
biu_set_bus_next_state(int bus_next_state)
{
    biu_state = bus_next_state;
}

void
biu_set_cycle_t1(void)
{
    BUS_CYCLE_T1;
}

void
biu_set_next_cycle(void)
{
    BUS_CYCLE_NEXT;
}

int
biu_get_bus_cycle(void)
{
    return BUS_CYCLE;
}

int
biu_get_bus_state(void)
{
    return biu_state;
}

int
biu_get_bus_next_state(void)
{
    return biu_next_state;
}

static void pfq_add(void);

static void
pfq_resume(int delay)
{
    if (cpu_is_nec)
       biu_state = BIU_STATE_PF;
    else {
        biu_state = BIU_STATE_RESUME;
        biu_state_length = delay;
        biu_state_total_len = delay;
    }
}

static void
pfq_switch_to_pf(int delay)
{
    if (cpu_is_nec)
       biu_next_state = BIU_STATE_PF;
    else {
        biu_next_state = BIU_STATE_RESUME;
        biu_state_length = delay;
        biu_state_total_len = delay;
    }
}

static uint8_t
biu_queue_delay(void)
{
    if (is8086)
        return pfq_pos == 4;
    else
        return pfq_pos == 3;
}

static void
pfq_schedule(void)
{
    if (biu_state == BIU_STATE_EU) {
        if (!cpu_is_nec && biu_queue_delay()) {
            biu_next_state = BIU_STATE_DELAY;
            biu_state_length = 3;
            biu_state_total_len = 3;
        } else if ((cpu_is_nec || !fetch_suspended) && (pfq_pos < 4))
            biu_next_state = BIU_STATE_PF;
        else
            biu_next_state = BIU_STATE_IDLE;
    } else {
        if (!cpu_is_nec && biu_queue_delay()) {
            biu_next_state = BIU_STATE_DELAY;
            biu_state_length = 3;
            biu_state_total_len = 3;
        } else
            biu_next_state = BIU_STATE_PF;
    }
}

void
biu_reset(void)
{
    BUS_CYCLE_T1;
    biu_cycles          = 0;
    biu_wait            = 0;
    bus_request_type    = 0;
    biu_queue_preload   = 0;
    pic_data            = -1;
    mem_data            = 0;
    mem_seg             = 0;
    mem_addr            = 0;
    wait_states         = 0;
    dma_state           = DMA_STATE_IDLE;
    dma_state_length    = 0;
    biu_state           = BIU_STATE_IDLE;
    biu_next_state      = BIU_STATE_IDLE;
    biu_state_length    = 0;
    pfq_size            = is8086 ? 6 : 4;
    pfq_in              = 0x0000;
}

static void
process_timers(void)
{
    /* On 808x systems, clock speed is usually crystal frequency divided by an integer. */
    tsc += ((uint64_t) xt_cpu_multi >> 32ULL);    /* Shift xt_cpu_multi by 32 bits to
                                                     the right and then multiply. */
    if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
        timer_process();
}

static void
cycles_forward(int c)
{
    for (int i = 0; i < c; i++) {
        cycles--;
        if (!is286)
            process_timers();
    }
}

static void
bus_outb(uint16_t port, uint8_t val)
{
    outb(port, val);
}

static void
bus_outw(uint16_t port, uint16_t val)
{
    outw(port, val);
}

static uint8_t
bus_inb(uint16_t port)
{
    uint8_t ret;

    ret = inb(port);

    return ret;
}

static uint16_t
bus_inw(uint16_t port)
{
    uint16_t ret;

    ret = inw(port);

    return ret;
}

void
resub_cycles_vx0(int old_cycles)
{
    if (old_cycles > cycles)
        wait_states = old_cycles - cycles;

    cycles = old_cycles;
}

static void
bus_do_io(int io_type)
{
    int      old_cycles = cycles;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("(%02X) bus_do_io(%02X): %04X\n", cpu_opcode, io_type, cpu_state.eaaddr);
    }

    if (io_type & BUS_OUT) {
        if (io_type & BUS_WIDE)
            bus_outw((uint16_t) cpu_state.eaaddr, AX);
        else if (io_type & BUS_HIGH)
            bus_outb(((uint16_t) cpu_state.eaaddr + 1) & 0xffff, AH);
        else
            bus_outb((uint16_t) cpu_state.eaaddr, AL);
    } else {
        if (io_type & BUS_WIDE)
            AX = bus_inw((uint16_t) cpu_state.eaaddr);
        else if (io_type & BUS_HIGH)
            AH = bus_inb(((uint16_t) cpu_state.eaaddr + 1) & 0xffff);
        else
            AL = bus_inb((uint16_t) cpu_state.eaaddr);
    }

    resub_cycles_vx0(old_cycles);
}

static void
bus_writeb(uint32_t seg, uint32_t addr, uint8_t val)
{
    write_mem_b(seg + addr, val);
}

static void
bus_writew(uint32_t seg, uint32_t addr, uint16_t val)
{
    write_mem_w(seg + addr, val);
}

static uint8_t
bus_readb(uint32_t seg, uint32_t addr)
{
    uint8_t ret = read_mem_b(seg + addr);

    return ret;
}

static uint16_t
bus_readw(uint32_t seg, uint32_t addr)
{
    uint16_t ret = read_mem_w(seg + addr);

    return ret;
}

static void
bus_do_mem(int io_type)
{
    int      old_cycles = cycles;

    if (io_type & BUS_OUT) {
        if (io_type & BUS_WIDE)
            bus_writew(mem_seg, (uint32_t) mem_addr, mem_data);
        else if (io_type & BUS_HIGH) {
            if (is186 && !cpu_is_nec)
                bus_writeb(mem_seg, ((uint32_t) mem_addr) + 1, mem_data >> 8);
            else
                bus_writeb(mem_seg, (uint32_t) ((mem_addr + 1) & 0xffff), mem_data >> 8);
        } else
            bus_writeb(mem_seg, (uint32_t) mem_addr, mem_data & 0xff);
    } else {
        if (io_type & BUS_WIDE)
            mem_data = bus_readw(mem_seg, (uint32_t) mem_addr);
        else if (io_type & BUS_HIGH) {
            if (is186 && !cpu_is_nec)
                mem_data = (mem_data & 0x00ff) |
                           (((uint16_t) bus_readb(mem_seg, ((uint32_t) mem_addr) + 1)) << 8);
            else
                mem_data = (mem_data & 0x00ff) |
                           (((uint16_t) bus_readb(mem_seg, (uint32_t) ((mem_addr + 1) & 0xffff))) << 8);
        } else
            mem_data = (mem_data & 0xff00) | ((uint16_t) bus_readb(mem_seg, (uint32_t) mem_addr));
    }

    resub_cycles_vx0(old_cycles);
}

static void
biu_print_cycle(void)
{
    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        if (biu_state >= BIU_STATE_PF) {
            if (biu_wait) {
                vx0_biu_log("[%04X:%04X] [%i, %i] (%i) %s (%i)\n", CS, cpu_state.pc, dma_state, dma_wait_states,
                            pfq_pos, lpBiuStates[BIU_STATE_WAIT], wait_states);
            } else {
                char temp[16] = { 0 };

                sprintf(temp, lpBiuStates[biu_state], biu_cycles + 1);
                vx0_biu_log("[%04X:%04X] [%i, %i] (%i) %s\n", CS, cpu_state.pc, dma_state, dma_wait_states,
                            pfq_pos, temp);
            }
        } else {
            vx0_biu_log("[%04X:%04X] [%i, %i] (%i) %s\n", CS, cpu_state.pc, dma_state, dma_wait_states,
                        pfq_pos, lpBiuStates[biu_state]);
        }
    }
}

static void
do_wait(void)
{
    if (wait_states > 0)
        wait_states--;

    if (dma_wait_states > 0)
        dma_wait_states--;
}

static void
run_dma_cycle(void)
{
    int bus_cycle_check = ((biu_state < BIU_STATE_PF) || (BUS_CYCLE == BUS_T3) ||
                           (BUS_CYCLE == BUS_T4) || biu_wait) && !in_lock;

    switch (dma_state) {
        case DMA_STATE_TIMER:
            dma_state = DMA_STATE_DREQ;
            dma_state_length = 1;
            break;
        case DMA_STATE_DREQ:
            dma_state = DMA_STATE_HRQ;
            dma_state_length = 1;
            break;
        case DMA_STATE_HRQ:
            if (!in_lock && bus_cycle_check) {
                dma_state = DMA_STATE_HLDA;
                dma_state_length = 1;
            }
            break;
        case DMA_STATE_HLDA:
            dma_state = DMA_STATE_OPERATING;
            dma_state_length = 4;
            break;
        case DMA_STATE_OPERATING:
            dma_state_length--;
            if (dma_state_length == 3) {
                if ((strcmp(machine_get_internal_name(), "ibmps2_m25") == 0) ||
                    (strcmp(machine_get_internal_name(), "ibmps2_m30") == 0))
                    dma_wait_states = 12;    /* 3 + 9 */
                else
                    dma_wait_states = 7;     /* 3 + 4 */
            } else if (dma_state_length == 0) {
                dma_state = DMA_STATE_IDLE;
                dma_state_length = 1;
            }
            break;
    }
}

static void
biu_cycle_idle(int type)
{
    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] [%i, %i] (%i) %s\n", CS, cpu_state.pc, dma_state, dma_wait_states,
                    pfq_pos, lpBiuStates[type]);
    }

    run_dma_cycle();
    cycles_forward(1);

    do_wait();
}

/* Reads a byte from the memory but does not advance the BIU. */
static uint8_t
readmembf(uint32_t a)
{
    uint8_t ret;

    a   = cs + (a & 0xffff);
    ret = read_mem_b(a);

    return ret;
}

static uint16_t
readmemwf(uint16_t a)
{
    uint16_t ret;

    ret = read_mem_w(cs + (a & 0xffff));

    return ret;
}

static void
do_bus_access(void)
{
    int io_type = (biu_state == BIU_STATE_EU) ? bus_request_type : BUS_CODE;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] %02X bus access %02X\n", CS, cpu_state.pc, cpu_opcode, io_type);
    }

    if (io_type != 0) {
        wait_states = 0;
        switch (io_type & BUS_ACCESS_TYPE) {
            case BUS_CODE:
                if (is8086)
                    pfq_in = readmemwf(pfq_ip);
                else
                    pfq_in = readmembf(pfq_ip);
                break;
            case BUS_IO:
                bus_do_io(io_type);
                break;
            case BUS_MEM:
                bus_do_mem(io_type);
                break;
            case BUS_PIC:
                pic_data = pic_irq_ack();
                break;
            default:
                break;
        }
    }
}

static uint8_t
biu_queue_has_room(void)
{
    if (is8086)
        return pfq_pos < 5;
    else
        return pfq_pos < 4;
}

static void
biu_do_cycle(void)
{
    int biu_old_state = biu_state;

    biu_print_cycle();

    switch (biu_state) {
        default:
            fatal("Invalid BIU state: %02X\n", biu_state);
            break;
        case BIU_STATE_RESUME:
            if (biu_state_length > 0) {
                biu_state_length--;
                if (biu_state_length == 0) {
                    biu_state = BIU_STATE_PF;
                    biu_next_state = BIU_STATE_PF;
               }
            } else {
                biu_state = BIU_STATE_PF;
                biu_next_state = BIU_STATE_PF;
            }
            break;
        case BIU_STATE_IDLE:
        case BIU_STATE_SUSP:
            biu_state = biu_next_state;
            break;
        case BIU_STATE_DELAY:
            if (biu_state_length > 0) {
                biu_state_length--;
                if (biu_state_length == 0) {
                    if (biu_queue_has_room()) {
                        biu_state = BIU_STATE_PF;
                        biu_next_state = BIU_STATE_PF;
                    } else {
                        biu_state = BIU_STATE_IDLE;
                        biu_next_state = BIU_STATE_IDLE;
                   }
                }
            } else {
                if (biu_queue_has_room()) {
                    biu_state = BIU_STATE_PF;
                    biu_next_state = BIU_STATE_PF;
                } else {
                    biu_state = BIU_STATE_IDLE;
                    biu_next_state = BIU_STATE_IDLE;
               }
            }
            break;
        case BIU_STATE_PF:
        case BIU_STATE_EU:
            if (biu_wait) {
                if ((wait_states == 0) && (dma_wait_states == 0)) {
                    biu_wait = 0;
                    BUS_CYCLE_NEXT;
                }
            } else {
                if (BUS_CYCLE == BUS_T4) {
                    if (biu_state == BIU_STATE_PF)
                        pfq_add();
                    biu_state = biu_next_state;
                }

                if ((BUS_CYCLE == BUS_T3) && (biu_state == BIU_STATE_EU)) {
                    if ((bus_request_type != 0) && ((bus_request_type & BUS_ACCESS_TYPE) == BUS_IO)) {
                        int board_ws = 1;

                        if ((strcmp(machine_get_internal_name(), "ibmps2_m25") == 0) ||
                            (strcmp(machine_get_internal_name(), "ibmps2_m30") == 0))
                            board_ws = 4;

                        wait_states += board_ws;
                    }
                }

                if ((BUS_CYCLE == BUS_T3) && ((wait_states != 0) || (dma_wait_states != 0)))
                    biu_wait = 1;
                else {
                    biu_wait = 0;
                    BUS_CYCLE_NEXT;
                }

                if ((BUS_CYCLE == BUS_T1) && (biu_state == BIU_STATE_IDLE) && biu_queue_delay()) {
                    if (biu_old_state == BIU_STATE_EU)
                        pfq_resume(2);
                    else
                        biu_state = BIU_STATE_PF;
                }
            }

            if (bus_access_done && !biu_wait)
                bus_access_done = 0;
            break;
    }
}

static int
biu_is_last_tw(void)
{
    return ((biu_state >= BIU_STATE_PF) && biu_wait && ((wait_states + dma_wait_states) == 1));
}

static void
biu_cycle(void)
{
    if (biu_state >= BIU_STATE_PF) {
        if (BUS_CYCLE == BUS_T2)
            pfq_schedule();
        else if (((BUS_CYCLE == BUS_T3) && !biu_wait) || biu_is_last_tw()) {
            if (!bus_access_done) {
                do_bus_access();
                bus_access_done = 1;
            }
        }
    }

    run_dma_cycle();

    biu_do_cycle();

    cycles_forward(1);

    do_wait();
}

static void
biu_eu_request(void)
{
    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] EU request, biu_state = %02X\n", CS, cpu_state.pc, biu_state);
    }
    switch (biu_state) {
        default:
            fatal("Invalid BIU state: %02X\n", biu_state);
            break;
        case BIU_STATE_RESUME:
            /* Resume it - leftover cycles. */
            if (!cpu_is_nec)  for (uint8_t i = 0; i < (biu_state_total_len - biu_state_length); i++)
                biu_cycle_idle(biu_state);
            break;
        case BIU_STATE_IDLE:
        case BIU_STATE_SUSP:
            /* Resume it - 3 cycles. */
            if (!cpu_is_nec)  for (uint8_t i = 0; i < 3; i++)
                biu_cycle_idle(biu_state);
            break;
        case BIU_STATE_DELAY:
        case BIU_STATE_EU:
            /* Do the request immediately (needs hardware testing). */
            biu_state_length = 0;
            break;
        case BIU_STATE_PF:
            /* Transition the state. */
            switch (BUS_CYCLE) {
                case BUS_T1:
                case BUS_T2:
                    /* Leftover BIU cycles. */
                    do
                       biu_cycle();
                    while (BUS_CYCLE != BUS_T1); 
                    break;
                case BUS_T3:
                case BUS_T4:
                    /* Leftover BIU cycles. */
                    do
                       biu_cycle();
                    while (BUS_CYCLE != BUS_T1); 
                    /* The two abort cycles. */
                    if (!cpu_is_nec)  for (uint8_t i = 0; i < 2; i++)
                        biu_cycle_idle(BIU_STATE_IDLE);
                    break;

                default:
                    break;
            }
            break;
    }

    biu_state        = BIU_STATE_EU;
    biu_next_state   = BIU_STATE_EU;

    biu_state_length = 0;
}

void
wait_vx0(int c, UNUSED(int bus))
{
    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] %02X %i cycles\n", CS, cpu_state.pc, cpu_opcode, c);
    }

    for (uint16_t i = 0; i < c; i++)
        biu_cycle();
}

/* This is for external subtraction of cycles, ie. wait states. */
void
sub_cycles_vx0(int c)
{
    cycles -= c;
}

void
biu_begin_eu(void)
{
    biu_eu_request();
}

static void
biu_wait_for_write_finish(void)
{
    while (BUS_CYCLE != BUS_T4) {
        biu_cycle();
        if (biu_wait_length == 1)
            break;
    }
}

void
biu_wait_for_read_finish(void)
{
    biu_wait_for_write_finish();
    biu_cycle();
}

void
cpu_io_vx0(int bits, int out, uint16_t port)
{
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;

    if (out) {
        if (bits == 16) {
            if (is8086 && !(port & 1)) {
                bus_request_type = BUS_IO | BUS_OUT | BUS_WIDE;
                biu_begin_eu();
                biu_wait_for_write_finish();
            } else {
                bus_request_type = BUS_IO | BUS_OUT;
                biu_begin_eu();
                biu_wait_for_write_finish();
                biu_cycle();
                biu_state = BIU_STATE_EU;
                biu_state_length = 0;
                bus_request_type = BUS_IO | BUS_OUT | BUS_HIGH;
                biu_wait_for_write_finish();
            }
        } else {
            bus_request_type = BUS_IO | BUS_OUT;
            biu_begin_eu();
            biu_wait_for_write_finish();
        }
    } else {
        if (bits == 16) {
            if (is8086 && !(port & 1)) {
                bus_request_type = BUS_IO | BUS_WIDE;
                biu_begin_eu();
                biu_wait_for_read_finish();
            } else {
                bus_request_type = BUS_IO;
                biu_begin_eu();
                biu_wait_for_read_finish();
                biu_state = BIU_STATE_EU;
                biu_state_length = 0;
                bus_request_type = BUS_IO | BUS_HIGH;
                biu_wait_for_read_finish();
            }
        } else {
            bus_request_type = BUS_IO;
            biu_begin_eu();
            biu_wait_for_read_finish();
        }
    }

    bus_request_type = 0;
}

void
biu_state_set_eu(void)
{
    biu_state = BIU_STATE_EU;
    biu_state_length = 0;
}

/* Reads a byte from the memory and advances the BIU. */
uint8_t
readmemb_vx0(uint32_t s, uint16_t a)
{
    uint8_t ret;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] readmemb_vx0\n", CS, cpu_state.pc);
    }

    mem_seg          = s;
    mem_addr         = a;
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;
    bus_request_type = BUS_MEM;
    biu_begin_eu();
    biu_wait_for_read_finish();
    ret              = mem_data & 0xff;
    bus_request_type = 0;

    return ret;
}

/* Reads a word from the memory and advances the BIU. */
uint16_t
readmemw_vx0(uint32_t s, uint16_t a)
{
    uint16_t ret;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] readmemw_vx0\n", CS, cpu_state.pc);
    }

    mem_seg  = s;
    mem_addr = a;
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;
    if (is8086 && !(a & 1)) {
        bus_request_type = BUS_MEM | BUS_WIDE;
        biu_begin_eu();
        biu_wait_for_read_finish();
    } else {
        bus_request_type = BUS_MEM | BUS_HIGH;
        biu_begin_eu();
        biu_wait_for_read_finish();
        biu_state = BIU_STATE_EU;
        biu_state_length = 0;
        bus_request_type = BUS_MEM;
        biu_wait_for_read_finish();
    }
    ret              = mem_data;
    bus_request_type = 0;

    return ret;
}

uint16_t
readmem_vx0(uint32_t s)
{
    if (cpu_opcode & 1)
        return readmemw_vx0(s, cpu_state.eaaddr);
    else
        return (uint16_t) readmemb_vx0(s, cpu_state.eaaddr);
}

#include <inttypes.h>

uint32_t
readmeml_vx0(uint32_t s, uint16_t a)
{
    uint32_t ret = 0;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] readmeml_vx0\n", CS, cpu_state.pc);
    }

    mem_seg  = s;
    mem_addr = a;
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;
    int i = 0;
    int shift = 0;
    int len = 0;
    while (i < 4) {
        if (i == 3) {
            bus_request_type = BUS_MEM;
            biu_begin_eu();
            biu_wait_for_read_finish();
            len = 1;
        } else {
            if (is8086 && !(a & 1)) {
                bus_request_type = BUS_MEM | BUS_WIDE;
                biu_begin_eu();
                biu_wait_for_read_finish();
            } else {
                bus_request_type = BUS_MEM | BUS_HIGH;
                biu_begin_eu();
                biu_wait_for_read_finish();
                biu_state = BIU_STATE_EU;
                biu_state_length = 0;
                bus_request_type = BUS_MEM;
                biu_wait_for_read_finish();
            }
            len = 2;
        }
        ret |= ((uint32_t) mem_data << shift);
        shift += (8 * len);
        i += len;
        mem_addr = (mem_addr + len) & 0xffff;
        biu_state = BIU_STATE_EU;
        biu_state_length = 0;
    }
    bus_request_type = 0;

    return ret;
}

uint64_t
readmemq_vx0(uint32_t s, uint16_t a)
{
    uint64_t ret = 0;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] readmemq_vx0\n", CS, cpu_state.pc);
    }

    mem_seg  = s;
    mem_addr = a;
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;
    int i = 0;
    int shift = 0;
    int len = 0;
    while (i < 8) {
        if (i == 7) {
            bus_request_type = BUS_MEM;
            biu_begin_eu();
            biu_wait_for_read_finish();
            len = 1;
        } else {
            if (is8086 && !(a & 1)) {
                bus_request_type = BUS_MEM | BUS_WIDE;
                biu_begin_eu();
                biu_wait_for_read_finish();
            } else {
                bus_request_type = BUS_MEM | BUS_HIGH;
                biu_begin_eu();
                biu_wait_for_read_finish();
                biu_state = BIU_STATE_EU;
                biu_state_length = 0;
                bus_request_type = BUS_MEM;
                biu_wait_for_read_finish();
            }
            len = 2;
        }
        ret |= ((uint64_t) mem_data << shift);
        shift += (8 * len);
        i += len;
        mem_addr = (mem_addr + len) & 0xffff;
        biu_state = BIU_STATE_EU;
        biu_state_length = 0;
    }
    bus_request_type = 0;

    return ret;
}

/* Writes a byte to the memory and advances the BIU. */
void
writememb_vx0(uint32_t s, uint32_t a, uint8_t v)
{
    uint32_t addr = s + a;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] writememb_vx0\n", CS, cpu_state.pc);
    }

    mem_seg          = s;
    mem_addr         = a;
    mem_data         = v;
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;
    bus_request_type = BUS_MEM | BUS_OUT;
    biu_begin_eu();
    biu_wait_for_write_finish();
    bus_request_type = 0;

    if ((addr >= 0xf0000) && (addr <= 0xfffff))
        cpu_last_addr = addr & 0xffff;
}

/* Writes a word to the memory and advances the BIU. */
void
writememw_vx0(uint32_t s, uint32_t a, uint16_t v)
{
    uint32_t addr = s + a;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] writememw_vx0\n", CS, cpu_state.pc);
    }

    mem_seg  = s;
    mem_addr = a;
    mem_data = v;
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;
    if (is8086 && !(a & 1)) {
        bus_request_type = BUS_MEM | BUS_OUT | BUS_WIDE;
        biu_begin_eu();
        biu_wait_for_write_finish();
    } else {
        bus_request_type = BUS_MEM | BUS_OUT | BUS_HIGH;
        biu_begin_eu();
        biu_wait_for_write_finish();
        biu_cycle();
        biu_state = BIU_STATE_EU;
        biu_state_length = 0;
        bus_request_type = BUS_MEM | BUS_OUT;
        biu_wait_for_write_finish();
    }
    bus_request_type = 0;

    if ((addr >= 0xf0000) && (addr <= 0xfffff))
        cpu_last_addr = addr & 0xffff;
}

void
writemem_vx0(uint32_t s, uint16_t v)
{
    if (cpu_opcode & 1)
        writememw_vx0(s, cpu_state.eaaddr, v);
    else
        writememb_vx0(s, cpu_state.eaaddr, (uint8_t) (v & 0xff));
}

void
writememl_vx0(uint32_t s, uint32_t a, uint32_t v)
{
    uint32_t addr = s + a;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] writememl_vx0\n", CS, cpu_state.pc);
    }

    mem_seg  = s;
    mem_addr = a;
    mem_data = v;
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;
    int i = 0;
    int shift = 0;
    int len = 0;
    while (i < 4) {
        if (i == 3) {
            bus_request_type = BUS_MEM | BUS_OUT;
            biu_begin_eu();
            biu_wait_for_write_finish();
            len = 1;
        } else {
            if (is8086 && !(a & 1)) {
                bus_request_type = BUS_MEM | BUS_OUT | BUS_WIDE;
                biu_begin_eu();
                biu_wait_for_write_finish();
            } else {
                bus_request_type = BUS_MEM | BUS_OUT | BUS_HIGH;
                biu_begin_eu();
                biu_wait_for_write_finish();
                biu_cycle();
                biu_state = BIU_STATE_EU;
                biu_state_length = 0;
                bus_request_type = BUS_MEM | BUS_OUT;
                biu_wait_for_write_finish();
            }
            len = 2;
        }
        shift += (8 * len);
        mem_data = v >> shift;
        i += len;
        mem_addr = (mem_addr + len) & 0xffff;
        biu_cycle();
        biu_state = BIU_STATE_EU;
        biu_state_length = 0;
    }
    bus_request_type = 0;

    if ((addr >= 0xf0000) && (addr <= 0xfffff))
        cpu_last_addr = addr & 0xffff;
}

void
writememq_vx0(uint32_t s, uint32_t a, uint64_t v)
{
    uint32_t addr = s + a;

    if ((CS == DEBUG_SEG) && (cpu_state.pc >= DEBUG_OFF_L) && (cpu_state.pc <= DEBUG_OFF_H)) {
        vx0_biu_log("[%04X:%04X] writememq_vx0\n", CS, cpu_state.pc);
    }

    mem_seg  = s;
    mem_addr = a;
    mem_data = v;
    /* Do this, otherwise, the first half of the operation never happens. */
    if ((BUS_CYCLE == BUS_T4) && (biu_state == BIU_STATE_EU))
        BUS_CYCLE_T1;
    int i = 0;
    int shift = 0;
    int len = 0;
    while (i < 8) {
        if (i == 7) {
            bus_request_type = BUS_MEM | BUS_OUT;
            biu_begin_eu();
            biu_wait_for_write_finish();
            len = 1;
        } else {
            if (is8086 && !(a & 1)) {
                bus_request_type = BUS_MEM | BUS_OUT | BUS_WIDE;
                biu_begin_eu();
                biu_wait_for_write_finish();
            } else {
                bus_request_type = BUS_MEM | BUS_OUT | BUS_HIGH;
                biu_begin_eu();
                biu_wait_for_write_finish();
                biu_cycle();
                biu_state = BIU_STATE_EU;
                biu_state_length = 0;
                bus_request_type = BUS_MEM | BUS_OUT;
                biu_wait_for_write_finish();
            }
            len = 2;
        }
        shift += (8 * len);
        mem_data = v >> shift;
        i += len;
        mem_addr = (mem_addr + len) & 0xffff;
        biu_cycle();
        biu_state = BIU_STATE_EU;
        biu_state_length = 0;
    }
    bus_request_type = 0;

    if ((addr >= 0xf0000) && (addr <= 0xfffff))
        cpu_last_addr = addr & 0xffff;
}

static void
pfq_write(void)
{
    uint16_t tempw;
    /* Byte fetch on odd addres on 8086 to simulate the HL toggle. */
    int fetch_word = is8086 && !(pfq_ip & 1);

    if (fetch_word && (pfq_pos < (pfq_size - 1))) {
        /* The 8086 fetches 2 bytes at a time, and only if there's at least 2 bytes
           free in the queue. */
        tempw                         = pfq_in;
        *(uint16_t *) &(pfq[pfq_pos]) = tempw;
        pfq_ip                        = (pfq_ip + 2) & 0xffff;
        pfq_pos += 2;
    } else if (!fetch_word && (pfq_pos < pfq_size)) {
        /* The 8088 fetches 1 byte at a time, and only if there's at least 1 byte
           free in the queue. */
        if (pfq_pos >= 0)
            pfq[pfq_pos] = pfq_in & 0xff;
        pfq_ip       = (pfq_ip + 1) & 0xffff;
        pfq_pos++;
    }

    if (pfq_pos >= pfq_size)
        pfq_pos = pfq_size;
}

/* The bytes the BIU holds for the next instruction, oldest first: an opcode
   already taken from the queue, then the queue. Changes nothing; for
   debuggers, as the processor runs these bytes rather than memory's. */
int
biu_pfq_peek(uint8_t *buf, int max)
{
    int n = 0;

    if (biu_queue_preload && (n < max))
        buf[n++] = biu_preload_byte;
    for (int i = 0; (i < pfq_pos) && (n < max); i++)
        buf[n++] = pfq[i];

    return n;
}

uint8_t
biu_pfq_read(void)
{
    uint8_t temp;

    temp = pfq[0];
    for (int i = 0; i < (pfq_size - 1); i++)
        pfq[i] = pfq[i + 1];
    pfq_pos--;
    if (pfq_pos < 0)
        pfq_pos = 0;
    cpu_state.pc = (cpu_state.pc + 1) & 0xffff;
    return temp;
}

void
biu_resume_on_queue_read(void)
{
    if ((biu_next_state == BIU_STATE_IDLE) && (pfq_pos == 3))
        // pfq_switch_to_pf(cpu_is_nec ? 0 : ((biu_state == BIU_STATE_IDLE) ? 3 : 0));
        pfq_switch_to_pf(cpu_is_nec ? 0 : 3);
}

/* Fetches a byte from the prefetch queue, or from memory if the queue has
   been drained.

   Cycles: 1                         If fetching from the queue;
           (4 - (biu_cycles & 3))    If fetching from the bus - fetch into the queue;
           1                         If fetching from the bus - delay. */
uint8_t
biu_pfq_fetchb_common(void)
{
    uint8_t temp;

    if (biu_queue_preload) {
        if (nx)
            nx = 0;

        biu_queue_preload = 0;
        return biu_preload_byte;
    }

    if (pfq_pos > 0) {
        if (biu_state == BIU_STATE_DELAY) {
            while (biu_state == BIU_STATE_DELAY)
                biu_cycle();
        }

        temp = biu_pfq_read();
        biu_resume_on_queue_read();
    } else {
        /* Fill the queue. */
        while (pfq_pos == 0)
            biu_cycle();

        /* Fetch. */
        temp = biu_pfq_read();
    }

    do_cycle();
    return temp;
}

/* The timings are above. */
uint8_t
biu_pfq_fetchb(void)
{
    uint8_t ret;

    ret = biu_pfq_fetchb_common();
    return ret;
}

/* Fetches a word from the prefetch queue, or from memory if the queue has
   been drained. */
uint16_t
biu_pfq_fetchw(void)
{
    uint16_t temp;

    temp = biu_pfq_fetchb_common();
    temp |= (biu_pfq_fetchb_common() << 8);

    return temp;
}

uint16_t
biu_pfq_fetch(void)
{
    if (cpu_opcode & 1)
        return biu_pfq_fetchw();
    else
        return (uint16_t) biu_pfq_fetchb();
}

/* Adds bytes to the prefetch queue based on the instruction's cycle count. */
static void
pfq_add(void)
{
    if ((biu_state == BIU_STATE_PF) && (pfq_pos < pfq_size))
        pfq_write();
}

void
biu_update_pc(void)
{
    pfq_ip = cpu_state.pc;
    biu_queue_preload = 0;
}

/* Clear the prefetch queue - called on reset and on anything that affects either CS or IP. */
void
biu_queue_flush(void)
{
    pfq_pos        = 0;
    biu_update_pc();

    fetch_suspended = 0;

    /* FLUSH command. */
    if ((biu_state == BIU_STATE_SUSP) || (biu_state == BIU_STATE_IDLE))
        pfq_resume(3);
}

static void
biu_bus_wait_finish(void)
{
    while (BUS_CYCLE != BUS_T4)
        biu_cycle();
}

void
biu_suspend_fetch(void)
{
    biu_state_length = 0;
    fetch_suspended = 1;

    if (biu_state == BIU_STATE_PF) {
        if (cpu_is_nec)
            BUS_CYCLE_T1;
        else {
            biu_bus_wait_finish();
            biu_cycle();
        }
        biu_state = BIU_STATE_IDLE;
        biu_next_state = BIU_STATE_IDLE;
    } else {
        if (biu_state == BIU_STATE_EU)
            BUS_CYCLE_T1;
        biu_state = BIU_STATE_IDLE;
        biu_next_state = BIU_STATE_IDLE;
    }
}

/* Memory refresh read - called by reads and writes on DMA channel 0. */
void
refreshread_vx0(void)
{
    if (dma_state == DMA_STATE_IDLE) {
        dma_state = DMA_STATE_TIMER;
        dma_state_length = 1;
    }
}
