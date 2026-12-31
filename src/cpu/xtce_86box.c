/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Glue between 86Box and the XTCE-Blue 8088/8086/V20/V30 cores.
 *
 *          The cores are driven pin by pin, one clock at a time. This file
 *          models the system board side of the bus (READY, ISA 16-to-8-bit
 *          conversion, the I/O wait state, and the channel 0 DRAM refresh
 *          DMA cycle) after XTCE-Blue's Bus.h, and forwards the actual
 *          data transfers to 86Box's memory, I/O and interrupt code.
 *
 *          86Box devices only report their wait states by subtracting
 *          cycles from the CPU's budget while they are being accessed, so
 *          the device access is done as early as its data is known
 *          (at the start of a read, when the write data is driven for a
 *          write), the deduction is captured, and the same number of
 *          clocks is then emitted as real wait states on READY.
 *
 * Authors: Copilot, for the 86Box project.
 *
 *          Copyright 2026 The 86Box contributors.
 */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include "cpu.h"
#include "x86.h"
#include <86box/machine.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/plat_unused.h>
#include <86box/gdbstub.h>
#include <86box/debugger.h>
#include "x86_interrupt.h"
#include "xtce_core.h"
#include "xtce_86box.h"

/*#define ENABLE_XTCE_LOG 1*/
#ifdef ENABLE_XTCE_LOG
int xtce_do_log = ENABLE_XTCE_LOG;

static void
xtce_log(const char *fmt, ...)
{
    va_list ap;

    if (xtce_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define xtce_log(fmt, ...)
#endif

/* Bus status codes, as in the cores' BusStatus. */
enum {
    ST_INTA    = 0,
    ST_IOR     = 1,
    ST_IOW     = 2,
    ST_HALT    = 3,
    ST_FETCH   = 4,
    ST_MEMR    = 5,
    ST_MEMW    = 6,
    ST_PASSIVE = 7
};

enum {
    CONV_IDLE,
    CONV_DATA,
    CONV_RECOVERY,
    CONV_NEXT,
    CONV_COMPLETE
};

enum {
    D_IDLE,
    D_DREQ,
    D_HRQ,
    D_AEN,
    D_S0,
    D_S1,
    D_S2,
    D_S3,
    D_S4,
    D_DELAYED_T1,
    D_DELAYED_T2,
    D_DELAYED_T3
};

extern void fpu_8087_exec(uint8_t op, uint8_t modrm, uint16_t ea, uint32_t seg_base);

typedef struct xtce_state_t {
    bool         enabled;
    bool         is_nec;
    bool         force_reload;
#ifdef ENABLE_XTCE_LOG
    unsigned     dbg_reloads;
#endif
    xtce_regs_t  snapshot;
    uint32_t     acc_addr;
    int          acc_status;
    unsigned     acc_width;
    int          acc_cycle;
    int          acc_wait;
    int          io_extra;
    uint16_t     rd_data;
    bool         wr_valid;
    bool         wr_done;
    uint16_t     wr_data;
    int          conv_phase;
    uint32_t     conv_addr;
    unsigned     conv_lane;
    uint16_t     conv_rd;
    bool         in_callback;
    int          dev_wait;
    int          isa_base;
    int          dma_state;
    bool         dma_req;
    void       (*dma_cb)(void *);
    void        *dma_opaque;
    bool         lock_pin;
    bool         passive_pin;
    bool         prev_passive_pin;
    bool         last_non_dma_ready;
    bool         nmi_line;
} xtce_state_t;

static xtce_state_t xtce_st = {
    .force_reload       = true,
    .acc_status         = ST_PASSIVE,
    .acc_width          = 1,
    .conv_phase         = CONV_IDLE,
    .isa_base           = 0xa0000,
    .passive_pin        = true,
    .prev_passive_pin   = true,
    .last_non_dma_ready = true,
};

#define xtce_enabled       (xtce_st.enabled)
#define xtce_is_nec        (xtce_st.is_nec)
#define force_reload       (xtce_st.force_reload)
#ifdef ENABLE_XTCE_LOG
#    define dbg_reloads    (xtce_st.dbg_reloads)
#endif
#define snapshot           (xtce_st.snapshot)
#define acc_addr           (xtce_st.acc_addr)
#define acc_status         (xtce_st.acc_status)
#define acc_width          (xtce_st.acc_width)
#define acc_cycle          (xtce_st.acc_cycle)
#define acc_wait           (xtce_st.acc_wait)
#define io_extra           (xtce_st.io_extra)
#define rd_data            (xtce_st.rd_data)
#define wr_valid           (xtce_st.wr_valid)
#define wr_done            (xtce_st.wr_done)
#define wr_data            (xtce_st.wr_data)
#define conv_phase         (xtce_st.conv_phase)
#define conv_addr          (xtce_st.conv_addr)
#define conv_lane          (xtce_st.conv_lane)
#define conv_rd            (xtce_st.conv_rd)
#define in_callback        (xtce_st.in_callback)
#define dev_wait           (xtce_st.dev_wait)
#define isa_base           (xtce_st.isa_base)
#define dma_state          (xtce_st.dma_state)
#define dma_req            (xtce_st.dma_req)
#define dma_cb             (xtce_st.dma_cb)
#define dma_opaque         (xtce_st.dma_opaque)
#define lock_pin           (xtce_st.lock_pin)
#define passive_pin        (xtce_st.passive_pin)
#define prev_passive_pin   (xtce_st.prev_passive_pin)
#define last_non_dma_ready (xtce_st.last_non_dma_ready)
#define nmi_line           (xtce_st.nmi_line)

int xtce_isa_base = 0;

static void
host_cycle(void)
{
    cpu_state._cycles--;
    tsc += ((uint64_t) xt_cpu_multi >> 32ULL);
    if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
        timer_process();
}

/* Time passing with the CPU frozen, as when the 8087 emulation takes its time. */
void
xtce_sub_cycles(int c)
{
    if (c <= 0)
        return;

    cpu_state._cycles -= c;

    /* No timers from here: this may be called from inside one, or from inside
       a device callback, whose caller accounts for it. */
    if (!in_callback)
        tsc += (uint64_t) c * ((uint64_t) xt_cpu_multi >> 32ULL);
}

static void
xtce_wait(int c, UNUSED(int bus))
{
    xtce_sub_cycles(c);
}

static void
frozen_cycles(int c)
{
    while (c-- > 0)
        host_cycle();
}

#define CAPTURE_BEGIN                          \
    const int cap_before = cpu_state._cycles;  \
    in_callback          = true

#define CAPTURE_END                                    \
    in_callback = false;                               \
    if (cap_before > cpu_state._cycles)                \
        dev_wait += cap_before - cpu_state._cycles;    \
    cpu_state._cycles = cap_before

static bool
is_io(int status)
{
    return (status == ST_IOR) || (status == ST_IOW);
}

static bool
is_write(int status)
{
    return (status == ST_IOW) || (status == ST_MEMW);
}

static bool
is_isa_memory(uint32_t addr)
{
    return (addr >= (uint32_t) isa_base) && (addr < 0xf0000);
}

static bool
needs_conversion(uint32_t addr, int status)
{
    if (is_io(status))
        return true;
    if ((status == ST_MEMR) || (status == ST_MEMW) || (status == ST_FETCH))
        return is_isa_memory(addr) || is_isa_memory((addr + 1) & 0xfffff);

    return false;
}

static uint32_t
address_mask(int status)
{
    return is_io(status) ? 0xffff : 0xfffff;
}

static uint8_t
dev_read_byte(uint32_t addr, int status)
{
    uint8_t ret;

    CAPTURE_BEGIN;
    if (is_io(status))
        ret = inb((uint16_t) addr);
    else if (use_custom_nmi_vector && (addr >= 8) && (addr < 12) && xtce_core_in_vector_fetch())
        ret = (uint8_t) (custom_nmi_vector >> (8 * (addr - 8)));
    else
        ret = read_mem_b(addr);
    CAPTURE_END;

    return ret;
}

static uint16_t
dev_read_word(uint32_t addr)
{
    uint16_t ret;

    CAPTURE_BEGIN;
    ret = read_mem_w(addr);
    CAPTURE_END;

    return ret;
}

static void
dev_write_byte(uint32_t addr, int status, uint8_t val)
{
    CAPTURE_BEGIN;
    if (is_io(status))
        outb((uint16_t) addr, val);
    else {
        write_mem_b(addr, val);
        if ((addr >= 0xf0000) && (addr <= 0xfffff))
            cpu_last_addr = addr & 0xffff;
    }
    CAPTURE_END;
}

static void
dev_write_word(uint32_t addr, uint16_t val)
{
    CAPTURE_BEGIN;
    write_mem_w(addr, val);
    if ((addr >= 0xf0000) && (addr <= 0xfffff))
        cpu_last_addr = addr & 0xffff;
    CAPTURE_END;
}

/* The word access goes to the device in one piece on a 16-bit bus. */
static bool
word_direct(void)
{
    return (acc_width == 2) && (conv_phase == CONV_IDLE) && !(acc_addr & 1);
}

/* Starts a transfer of one byte (or one aligned word), performing the
   device side of it right away if it is a read. */
static void
byte_start(uint32_t addr, int status, unsigned width, int lane)
{
    acc_addr  = addr;
    acc_cycle = 0;
    dev_wait  = 0;

    switch (status) {
        case ST_INTA:
            if (!xtce_is_nec) {
                /* Two INTA cycles; the PIC sequences them itself and gives the vector in the second. */
                rd_data = pic_irq_ack();
            }
            break;
        case ST_IOR:
        case ST_MEMR:
        case ST_FETCH:
            if ((width == 2) && (conv_phase == CONV_IDLE) && !(addr & 1))
                rd_data = dev_read_word(addr);
            else if ((width == 2) && (conv_phase == CONV_IDLE)) {
                rd_data = dev_read_byte(addr, status);
                rd_data |= (uint16_t) dev_read_byte((addr + 1) & address_mask(status), status) << 8;
            } else
                rd_data = dev_read_byte(addr, status);
            break;
        case ST_MEMW:
        case ST_IOW:
            /* Done when the data is driven (or, at the latest, when it is written). */
            if (wr_valid && (conv_phase != CONV_IDLE) && (lane == 1)) {
                dev_write_byte(addr, status, (uint8_t) (wr_data >> 8));
                wr_done = true;
            }
            break;
        default:
            break;
    }

    acc_wait = dev_wait + ((is_io(status) && (status != ST_INTA)) ? io_extra : 0);
}

static bool
non_dma_ready(void)
{
    if (is_io(acc_status))
        return acc_cycle >= (3 + acc_wait);
    if (acc_wait > 0)
        return acc_cycle >= (2 + acc_wait);

    return true;
}

static bool
dma_ready(void)
{
    switch (dma_state) {
        case D_S1:
        case D_S2:
        case D_S3:
        case D_S4:
        case D_DELAYED_T1:
        case D_DELAYED_T2:
            return false;
        default:
            return true;
    }
}

static bool
get_aen(void)
{
    return (dma_state >= D_AEN) && (dma_state <= D_S4);
}

static bool
conv_ready(void)
{
    return (conv_phase == CONV_IDLE) || (conv_phase == CONV_COMPLETE);
}

static void
tick_converter(void)
{
    switch (conv_phase) {
        case CONV_DATA: {
            const bool writing = is_write(acc_status);

            if ((acc_cycle < 2) || !non_dma_ready() || (writing && !wr_valid))
                return;
            if (writing) {
                /* Lane 0 is done when the data is driven, lane 1 when it starts. */
                if (!wr_done) {
                    dev_wait = 0;
                    dev_write_byte(acc_addr, acc_status, (uint8_t) (wr_data >> (8 * conv_lane)));
                    frozen_cycles(dev_wait);
                    wr_done = true;
                }
            } else
                conv_rd |= (uint16_t) (rd_data & 0xff) << (8 * conv_lane);
            conv_phase = (conv_lane == 0) ? CONV_RECOVERY : CONV_COMPLETE;
            break;
        }
        case CONV_RECOVERY:
            conv_phase = CONV_NEXT;
            break;
        case CONV_NEXT:
            conv_lane = 1;
            wr_done   = false;
            byte_start((conv_addr + 1) & address_mask(acc_status), acc_status, 1, 1);
            conv_phase = CONV_DATA;
            break;
        default:
            break;
    }
}

void
xtce_bus_start_access(uint32_t address, int status, unsigned width)
{
    acc_status = status;
    acc_width  = width;
    address &= address_mask(status);
    conv_phase = CONV_IDLE;
    wr_valid   = false;
    wr_done    = false;

    if ((width == 2) && needs_conversion(address, status)) {
        conv_phase = CONV_DATA;
        conv_addr  = address;
        conv_lane  = 0;
        conv_rd    = 0;
    }

    byte_start(address, status, width, 0);
}

void
xtce_bus_drive_write(uint16_t value)
{
    if (!is_write(acc_status) || wr_valid)
        return;

    wr_data  = value;
    wr_valid = true;

    /* The data is known, so the device can be told now; its wait states
       then apply to this very access. */
    dev_wait = 0;
    if (conv_phase != CONV_IDLE)
        dev_write_byte(acc_addr, acc_status, (uint8_t) (value >> (8 * conv_lane)));
    else if (word_direct())
        dev_write_word(acc_addr, value);
    else {
        dev_write_byte(acc_addr, acc_status, (uint8_t) value);
        if (acc_width == 2)
            dev_write_byte((acc_addr + 1) & address_mask(acc_status), acc_status, (uint8_t) (value >> 8));
    }
    wr_done = true;
    acc_wait += dev_wait;
}

void
xtce_bus_write(uint16_t value)
{
    if (wr_done || !is_write(acc_status))
        return;

    /* The core wrote without driving the data first: do it now, as a stall. */
    xtce_bus_drive_write(value);
    frozen_cycles(acc_wait);
    acc_wait = 0;
}

uint16_t
xtce_bus_read(void)
{
    if ((conv_phase != CONV_IDLE) && (acc_width == 2))
        return conv_rd;

    return rd_data;
}

int
xtce_bus_ready(void)
{
    return dma_ready() && non_dma_ready() && conv_ready() &&
           ((conv_phase == CONV_IDLE) || !get_aen());
}

int
xtce_glue_budget(void)
{
    return cpu_state._cycles;
}

uint8_t
xtce_bus_acknowledge(void)
{
    return pic_irq_ack();
}

int
xtce_bus_interrupt_pending(void)
{
    return x86_external_interrupt_pending();
}

void
xtce_bus_set_lock(int lock)
{
    lock_pin = lock != 0;
    in_lock  = lock_pin ? 1 : 0;
}

void
xtce_bus_set_passive_or_halt(int passive)
{
    passive_pin = passive != 0;
}

void
xtce_bus_tick(void)
{
    host_cycle();

    {
        const bool want_nmi = nmi && nmi_enable && nmi_mask;

        if (want_nmi != nmi_line) {
            nmi_line = want_nmi;
            xtce_core_set_nmi(want_nmi);
        }
    }

    /* A write to the DMA controller does not count towards what the bus cycle
       in progress waits for, as it would deadlock against the DMA it starts. */
    if ((acc_status != ST_IOW) || ((acc_addr & 0x3e0) != 0x000))
        last_non_dma_ready = non_dma_ready();

    switch (dma_state) {
        case D_IDLE:
            if (dma_req)
                dma_state = D_DREQ;
            break;
        case D_DREQ:
            dma_state = D_HRQ;
            break;
        case D_HRQ:
            if ((passive_pin || prev_passive_pin) && !lock_pin && last_non_dma_ready && conv_ready())
                dma_state = D_AEN;
            break;
        case D_AEN:
            dma_state = D_S0;
            break;
        case D_S0:
            dma_req   = false;
            dma_state = D_S1;
            break;
        case D_S1:
            dma_state = D_S2;
            break;
        case D_S2: {
            void (*cb)(void *) = dma_cb;
            void *opaque       = dma_opaque;

            dma_cb     = NULL;
            dma_opaque = NULL;
            dma_state  = D_S3;
            if (cb != NULL) {
                /* The refresh transfer has no wait states of its own. */
                const int before = cpu_state._cycles;

                in_callback = true;
                cb(opaque);
                in_callback = false;
                cpu_state._cycles = before;
            }
            break;
        }
        case D_S3:
            dma_state = D_S4;
            break;
        case D_S4:
            dma_state = D_DELAYED_T1;
            break;
        case D_DELAYED_T1:
            dma_state = D_DELAYED_T2;
            acc_cycle = 0;
            break;
        case D_DELAYED_T2:
            dma_state = D_DELAYED_T3;
            break;
        case D_DELAYED_T3:
            dma_state = D_IDLE;
            break;
        default:
            break;
    }
    prev_passive_pin = passive_pin;

    last_non_dma_ready = non_dma_ready();
    if ((conv_phase == CONV_IDLE) || (!get_aen() && dma_ready())) {
        ++acc_cycle;
        tick_converter();
    }
}

bool
xtce_dma_try_request_ex(UNUSED(unsigned wait_clocks), void (*ack_callback)(void *opaque), void *opaque)
{
    if (!xtce_enabled)
        return false;

    /* Before DACK, the request and callback identify the level request and
       suppress duplicate PIT edges; DACK clears both before calling back. */
    if (dma_req || (dma_cb != NULL))
        return false;

    dma_cb     = ack_callback;
    dma_opaque = opaque;
    dma_req    = true;

    return true;
}

bool
xtce_dma_cancel_request_ex(void (*ack_callback)(void *opaque), void *opaque)
{
    if (!xtce_enabled || !dma_req || (dma_state > D_HRQ))
        return false;
    if ((dma_cb != ack_callback) || (dma_opaque != opaque))
        return false;

    dma_req    = false;
    dma_cb     = NULL;
    dma_opaque = NULL;
    if ((dma_state == D_DREQ) || (dma_state == D_HRQ))
        dma_state = D_IDLE;

    return true;
}

void
xtce_refresh(void)
{
    (void) xtce_dma_try_request_ex(6, NULL, NULL);
}

bool
xtce_active(void)
{
    return xtce_enabled && !cpu_legacy_808x;
}

void
xtce_glue_esc(uint8_t opcode, uint8_t modrm, uint16_t ea, uint32_t seg_base)
{
    cpu_state.temp_CS = cpu_state.seg_cs.seg;
    cpu_state.temp_cs = cpu_state.seg_cs.base;
    cpu_state.temp_pc = cpu_state.pc;

    fpu_8087_exec(opcode, modrm, ea, seg_base);
}

static void
set_seg(x86seg *dst, uint16_t selector)
{
    dst->seg        = selector;
    dst->base       = (uint32_t) selector << 4;
    dst->limit      = 0xffff;
    dst->limit_low  = 0;
    dst->limit_high = 0xffff;
    dst->access     = 0;
    dst->ar_high    = 0;
    dst->checked    = 1;
}

static uint16_t
flags_mask(void)
{
    return xtce_is_nec ? 0x8fd7 : 0x0fd7;
}

static void
export_state(void)
{
    xtce_regs_t r;

    xtce_core_get_regs(&r);
    for (int i = 0; i < 8; i++)
        cpu_state.regs[i].w = r.r[i];
    cpu_state.flags = (r.flags & flags_mask()) | 0x0002;
    set_seg(&cpu_state.seg_es, r.seg[0]);
    set_seg(&cpu_state.seg_cs, r.seg[1]);
    set_seg(&cpu_state.seg_ss, r.seg[2]);
    set_seg(&cpu_state.seg_ds, r.seg[3]);
    cpu_state.pc = r.ip;

    r.flags  = cpu_state.flags;
    snapshot = r;
}

static void
gather_state(xtce_regs_t *r)
{
    for (int i = 0; i < 8; i++)
        r->r[i] = cpu_state.regs[i].w;
    r->seg[0] = cpu_state.seg_es.seg;
    r->seg[1] = cpu_state.seg_cs.seg;
    r->seg[2] = cpu_state.seg_ss.seg;
    r->seg[3] = cpu_state.seg_ds.seg;
    r->ip     = cpu_state.pc;
    r->flags  = cpu_state.flags;
}

/* Something outside the instruction stream (a debugger, a savestate, a
   reset) may have changed the state: if so, restart the core from it at an
   instruction boundary with an empty prefetch queue. */
static void
import_state(void)
{
    xtce_regs_t r;

    gather_state(&r);
    if (!force_reload && !memcmp(&r, &snapshot, sizeof(r)))
        return;

    force_reload = false;
#ifdef ENABLE_XTCE_LOG
    dbg_reloads++;
#endif
    r.flags      = (r.flags & flags_mask()) | 0x0002;
    xtce_core_load_regs(&r);
    snapshot       = r;
    snapshot.flags = cpu_state.flags;

    conv_phase = CONV_IDLE;
    acc_status = ST_PASSIVE;
    acc_cycle  = 0;
    acc_wait   = 0;
    nmi_line   = false;
}

static void
xtce_wait_cpu(x86_cpu_t *cpu, int c, int bus)
{
    (void) cpu;
    xtce_wait(c, bus);
}

void
xtce_reset(UNUSED(int hard))
{
    int model;

    xtce_is_nec = cpu_is_nec;
    if (cpu_is_nec)
        model = is8086 ? XTCE_MODEL_V30 : XTCE_MODEL_V20;
    else
        model = is8086 ? XTCE_MODEL_8086 : XTCE_MODEL_8088;

    xtce_core_create(model);
    xtce_enabled = true;

    i808x_hook_prefetch_queue_cpu(cpu_cur, NULL, NULL, NULL, NULL, NULL, NULL, NULL, xtce_wait_cpu);

    io_extra = 0;
    if (machines[machine].cpu_io_cycles > 5)
        io_extra = machines[machine].cpu_io_cycles - 5;
    else if (!machines[machine].cpu_io_cycles &&
             ((strcmp(machine_get_internal_name(), "ibmps2_m25") == 0) ||
              (strcmp(machine_get_internal_name(), "ibmps2_m30") == 0) ||
              (strcmp(machine_get_internal_name(), "m240") == 0)))
        io_extra = 3;
    else if ((strcmp(machine_get_internal_name(), "m19") == 0) && (cpu_s->rspeed >= 7159092))
        /* Keeps the PIT test of the BIOS from falling into step with the PIT. */
        io_extra = 4;
    else if (!machines[machine].cpu_io_cycles && (machines[machine].flags & MACHINE_TURBO_XT_IO)) {
        /* Turbo XT I/O wait states above 4.77 MHz: 4 at 7.16 MHz, 6 at 9.54 MHz. */
        if (cpu_s->rspeed >= 9545456)
            io_extra = 5;
        else if (cpu_s->rspeed >= 7159092)
            io_extra = 3;
    }

    dma_state        = D_IDLE;
    dma_req          = false;
    dma_cb           = NULL;
    dma_opaque       = NULL;
    lock_pin         = false;
    passive_pin      = true;
    prev_passive_pin = true;
    last_non_dma_ready = true;

    rammask               = 0xfffff;
    use_custom_nmi_vector = 0x00;
    custom_nmi_vector     = 0x00000000;

    set_seg(&cpu_state.seg_cs, 0xffff);
    cpu_state.pc = 0;
    if (cpu_is_nec)
        cpu_state.flags |= MD_FLAG;

    force_reload = true;
    import_state();
}

void
execxtce(int32_t cycs)
{
    if (!xtce_enabled)
        xtce_reset(1);

    cpu_state._cycles += cycs;
    if (xtce_isa_base)
        isa_base = xtce_isa_base;
    else
        isa_base = (mem_size < 640) ? (int) (mem_size * 1024) : 0xa0000;
    import_state();

    while (cpu_state._cycles > 0) {
        /* A board may hold the CPU clock on a part that supports it. Keep
           continuous peripherals running; the CPU does not execute. */
        if (is80c88 && cpu_clock_gated && (cpu_clock_stop_query != NULL) && cpu_clock_stop_query()) {
            const int idle = (cpu_state._cycles > 64) ? 64 : cpu_state._cycles;

            cpu_state._cycles -= idle;
            tsc += (uint64_t) idle * ((uint64_t) xt_cpu_multi >> 32ULL);
            if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
                timer_process();
            continue;
        }

        cpu_state.oldpc = cpu_state.pc;

        const int ret = xtce_core_run_instruction();

        if (ret == XTCE_RUN_FATAL) {
            /* The core met something it cannot execute; let time pass. */
            xtce_log("XTCE: core fault at %04X:%04X\n", CS, cpu_state.pc);
            frozen_cycles(cpu_state._cycles > 0 ? cpu_state._cycles : 0);
            break;
        }

        /* NMI taken: the line is edge triggered and consumed by the core. */
        if (nmi_line && !xtce_core_nmi_pending() && !xtce_core_nmi_sampling()) {
            nmi_enable = 0;
            nmi        = 0;
            nmi_line   = false;
            xtce_core_set_nmi(0);
        }

        if (ret == XTCE_RUN_BUDGET) {
#ifdef ENABLE_XTCE_LOG
            static unsigned slices;

            if ((++slices % 20000) == 0) {
                xtce_regs_t r;

                xtce_core_get_regs(&r);
                xtce_log("XTCE: slice %u, last retired %04X:%04X, core IP=%04X CS=%04X halted=%d "
                         "AX=%04X SP=%04X FL=%04X nmi=%d/%d/%d reloads=%u ccyc=%llu cins=%llu acc=%d/%d/%d\n",
                         slices, CS, cpu_state.pc, r.ip, r.seg[1], xtce_core_halted(), r.r[0], r.r[4],
                         r.flags, nmi, nmi_enable, nmi_mask, dbg_reloads,
                         (unsigned long long) xtce_core_cycle_count(),
                         (unsigned long long) xtce_core_instruction_count(), acc_status, acc_cycle,
                         acc_wait);
            }
#endif
            break;
        }

        if (ret == 0xcf)
            nmi_enable = 1;

        export_state();
#ifdef ENABLE_XTCE_LOG
        {
            static uint32_t last_cs_ip = 0xffffffff;
            static uint32_t same_count;
            const uint32_t  cs_ip      = ((uint32_t) cpu_state.seg_cs.seg << 16) | cpu_state.pc;

            if (cs_ip != last_cs_ip) {
                last_cs_ip = cs_ip;
                same_count = 0;
            } else if ((++same_count & 0xffff) == 0x1000) {
                xtce_log("XTCE: stuck at %04X:%04X x%u op=%02X AX=%04X BX=%04X CX=%04X DX=%04X SP=%04X "
                         "FL=%04X nmi=%d/%d/%d cycles=%d\n",
                         CS, cpu_state.pc, same_count, ret, AX, BX, CX, DX, SP, cpu_state.flags, nmi,
                         nmi_enable, nmi_mask, cpu_state._cycles);
            }
        }
#endif
#ifdef USE_GDBSTUB
        if (gdbstub_instruction())
            return;
#endif
        if (DEBUGGER_INSTRUCTION())
            return;
    }
}

uint16_t
xtce_ip(void)
{
    return cpu_state.pc;
}

void
xtce_flush_prefetch(void)
{
    force_reload = true;
}

int
xtce_queue_peek(uint8_t *buf, int max)
{
    return xtce_core_queue_peek(buf, max);
}

void
xtce_set_ip(uint16_t new_ip)
{
    cpu_state.pc = new_ip;
    force_reload = true;
}

/* For the debugger: the 8080 state while the V20/V30 runs in 8080 mode. */
int
xtce_i8080_state(uint16_t *pc, uint16_t *sp, uint8_t *r, uint8_t *flags)
{
    if (!xtce_active() || !cpu_is_nec || (cpu_state.flags & MD_FLAG))
        return 0;

    if (pc)
        *pc = cpu_state.pc;
    if (sp)
        *sp = BP;
    if (r) {
        r[0] = AL;
        r[1] = CH;
        r[2] = CL;
        r[3] = DH;
        r[4] = DL;
        r[5] = BH;
        r[6] = BL;
    }
    if (flags)
        *flags = (cpu_state.flags & 0xd5) | 0x02;

    return 1;
}
