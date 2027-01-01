/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          8018x integrated peripheral control block: the on-chip peripherals
 *          of the 80186/80188 that the CPU core in 808x.c does not provide.
 *          Relocation, the timers, DMA and the interrupt controller work;
 *          the controller leaves raising the interrupt to the board, the
 *          chip selects are stored only and the refresh unit is not modelled.
 *
 * Authors: WNT50
 *
 *          Copyright 2026 WNT50.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include "x86seg.h"
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/log.h>
#include <86box/io.h>
#include <86box/dma.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/i8018x.h>

#define I8018X_PCB_BASE_DEFAULT 0xFF00u
#define I8018X_PCB_SIZE         0x100u
#define I8018X_RELOC_OFF        0xFEu

/* Reset values per Intel 270788-001 section 5.1. */
#define I8018X_RELOC_RESET      0x20FFu /* RELO reads 0x20FF after RESET */
#define I8018X_UMCS_RESET       0xFFFBu /* UMCS reads 0xFFFB after RESET */

/* PCB register offsets (word). */
#define I8018X_ICU_BASE         0x20u
#define I8018X_ICU_END          0x3Fu
#define I8018X_TMR_COUNT(i)     (0x50u + ((i) * 8u)) /* T0 0x50 / T1 0x58 / T2 0x60 */
#define I8018X_TMR_MAXA(i)      (0x52u + ((i) * 8u))
#define I8018X_TMR_MAXB(i)      (0x54u + ((i) * 8u))
#define I8018X_TMR_CON(i)       (0x56u + ((i) * 8u))
#define I8018X_TMR_END          0x67u
#define I8018X_CS_BASE          0xA0u /* UMCS/LMCS/PACS/MMCS/MPCS, 0xA0-0xA9 */
#define I8018X_CS_END           0xA9u
#define I8018X_DMA0_BASE        0xC0u /* channel 0 descriptor, 0xC0-0xCE */
#define I8018X_DMA0_END         0xCEu
#define I8018X_DMA1_BASE        0xD0u /* channel 1 descriptor, 0xD0-0xDE */
#define I8018X_DMA1_END         0xDEu

/* Descriptor word indices from a channel base (270788-001 Figure 66):
   source pointer, destination pointer, transfer count, control word. Unlike the
   register offsets above these index regs[], so compare them against off / 2. */
#define I8018X_DMA_SRC_LO(i)    ((I8018X_DMA0_BASE + ((i) * 0x10u)) / 2)
#define I8018X_DMA_SRC_HI(i)    ((I8018X_DMA0_BASE + ((i) * 0x10u) + 2u) / 2)
#define I8018X_DMA_DST_LO(i)    ((I8018X_DMA0_BASE + ((i) * 0x10u) + 4u) / 2)
#define I8018X_DMA_DST_HI(i)    ((I8018X_DMA0_BASE + ((i) * 0x10u) + 6u) / 2)
#define I8018X_DMA_COUNT(i)     ((I8018X_DMA0_BASE + ((i) * 0x10u) + 8u) / 2)
#define I8018X_DMA_CTRL(i)      ((I8018X_DMA0_BASE + ((i) * 0x10u) + 10u) / 2)

/* DMA control word (270788-001 Figure 67). The source and destination fields
   are three separate bits each: M/IO selects memory, INC/DEC move the pointer
   after every transfer. INT raises the channel's interrupt request at the
   terminal count; W/B selects a word instead of a byte; SYN (bits 7-6)
   names the request source, and the unsynchronized encoding generates
   its own requests (section 8.7). */
#define I8018X_DMA_DST_MIO      0x8000u
#define I8018X_DMA_DST_DEC      0x4000u
#define I8018X_DMA_DST_INC      0x2000u
#define I8018X_DMA_SRC_MIO      0x1000u
#define I8018X_DMA_SRC_DEC      0x0800u
#define I8018X_DMA_SRC_INC      0x0400u
#define I8018X_DMA_TC           0x0200u
#define I8018X_DMA_INT          0x0100u
#define I8018X_DMA_SYN          0x00C0u /* 00 = none, 01 = source, 10 = destination, 11 = reserved */
#define I8018X_DMA_CHG          0x0004u /* write only; always reads back as 0 */
#define I8018X_DMA_ST           0x0002u
#define I8018X_DMA_BW           0x0001u /* 0 = byte, 1 = word */

/* Interrupt controller, master mode (270788-001 section 9.5, Figures 80-87). */
#define I8018X_ICU_EOI          0x22u /* End of Interrupt Register */
#define I8018X_ICU_POLL         0x24u /* Poll Register, not modelled */
#define I8018X_ICU_POLL_STATUS  0x26u /* Poll Status Register, not modelled */
#define I8018X_ICU_MASK         0x28u /* Interrupt Mask Register */
#define I8018X_ICU_PRIO_MASK    0x2Au /* Priority Mask Register */
#define I8018X_ICU_INSERVICE    0x2Cu /* In-Service Register */
#define I8018X_ICU_REQ          0x2Eu /* Interrupt Request Register */
#define I8018X_ICU_STATUS       0x30u /* Interrupt Controller Status Register */
#define I8018X_ICU_TMR_CON      0x32u /* control for all three timers at once */
#define I8018X_ICU_DMA_CON(i)   (0x34u + ((i) * 2u)) /* DMA0 at 34h, DMA1 at 36h */
#define I8018X_ICU_INT_CON(i)   (0x38u + ((i) * 2u)) /* INT0 at 38h .. INT3 at 3Eh */

/* One bit per source in the request, mask and in-service registers. Unlike
   slave mode these are not the interrupt types: the three timers share TMR
   and the four external inputs have bits of their own. */
#define I8018X_ICU_SRC_TMR      0x0001u
#define I8018X_ICU_SRC_DMA(i)   (0x0004u << (i))
#define I8018X_ICU_SRC_INT(i)   (0x0010u << (i))
#define I8018X_ICU_SRC_ALL      0x00FDu /* everything but bit 1, which is unused */

/* Control register (270788-001 Figure 81): PRL (bits 2-0) is the source's
   priority level, MSK (bit 3) gates it. Bit 4 is the LTM bit of the INT0-INT3
   registers: set, the input follows its level; clear, a LOW-to-HIGH transition
   latches the request. C (bit 5) turns INT0/INT1 into INT/INTA pairs; SFNM
   (bit 6) allows the same input to nest while it is in service. */
#define I8018X_ICU_CON_MSK      0x0008u
#define I8018X_ICU_CON_PRL      0x0007u
#define I8018X_ICU_CON_LTM      0x0010u
#define I8018X_ICU_CON_C        0x0020u
#define I8018X_ICU_CON_SFNM     0x0040u

/* Priority Mask Register (270788-001 Figure 84): the three PRM bits hold the
   lowest priority an interrupt may have and still be serviced, so all of them
   set (the reset value) leaves no level masked. */
#define I8018X_ICU_PRM_BITS     0x0007u

/* Status Register (270788-001 Figure 88): the DMA halt bit stops every DMA
   transfer until it is cleared again. Only the programmer's access to it
   is modelled, not the NMI that sets it and the IRET that clears it
   (section 9.5.2.10). */
#define I8018X_ICU_DHLT         0x8000u

/* EOI register: bit 15 asks for a non-specific acknowledgement, the low
   five bits name an interrupt type (Table 19) for a specific one. */
#define I8018X_ICU_EOI_NSPEC    0x8000u
#define I8018X_ICU_EOI_TYPE     0x001Fu

#define I8018X_ICU_SOURCES      9

/* Board sources a machine routes into the controller by way of the 8259, one
   entry per external input at most. */
#define I8018X_ICU_IRQ_MAP      4

struct i8018x_pcb_t {
    uint16_t base;        /* decoded I/O base currently registered */
    uint16_t reloc;       /* raw RELOC: A19-A8 base, M/IO, ET, slave/master */
    uint8_t  handler_set; /* whether our I/O handler is currently registered */
    uint16_t regs[I8018X_PCB_SIZE / 2];
    uint64_t tmr_base[3];   /* tsc when the timer last (re)started its count cycle */
    uint64_t tmr_src[3];    /* clock-source events already counted at that moment */
    uint64_t tmr_done[3];   /* maximum-count cycles completed so far */
    uint16_t tmr_req;       /* sticky timer request latches: bit i = timer i */
    uint16_t icu_ext;       /* external input levels, INT0-INT3 in bits 4-7 */
    uint16_t icu_latch;     /* edge-mode input requests, INT0-INT3 in bits 4-7 */
    uint16_t icu_dma;       /* DMA channel requests: DMA0 bit 2, DMA1 bit 3 */
    uint16_t icu_isr;       /* in-service register bits */
    uint32_t icu_dhlt;      /* CPU NMI/IRET events already applied to the halt bit */
    uint8_t  tmr_alt[3];    /* MAX COUNT register in use: 0 = A, 1 = B (ALT) */
    uint32_t tmr_ext_div[3];  /* CPU clocks per TIMERIN edge, 0 = pin not driven */
    int      dma_ch[2];       /* 86Box DMA channel the on-chip channel drives, -1 = unused */
    uint8_t  dma_drq[2];      /* request pin state, recorded only */
    uint8_t  dma_adv_pend[2]; /* pointer step owed to the read_only/advance pair */
    int8_t   pic_irq[I8018X_ICU_IRQ_MAP];  /* source 8259 IRQ line, -1 = unused */
    int8_t   pic_line[I8018X_ICU_IRQ_MAP]; /* destination ICU input 0-3 (INT0-INT3) */
    uint8_t  pic_hook;                     /* whether our 8259 line observer is in place */
    ext_ack_t ext_ack[2];                  /* cascade ack for INT0/INT1, NULL = internal */
    void     *ext_ack_priv[2];

    /* Standalone coprocessor attachment (DECtalk PC etc.). */
    struct x86_cpu_t *cpu;
    i8018x_pcb_bus_t  bus;
    uint8_t           standalone;
    uint32_t          tmr_ticks_per_event;
};

static inline uint64_t
i8018x_pcb_clock(const struct i8018x_pcb_t *dev)
{
    return (dev->bus.get_clock != NULL) ? dev->bus.get_clock(dev->bus.priv) : tsc;
}

static inline uint32_t
i8018x_pcb_dhlt_events(const struct i8018x_pcb_t *dev)
{
    return (dev->cpu != NULL) ? dev->cpu->_x808x.dhlt_events : cpu_dhlt_events;
}

static inline uint8_t
i8018x_pcb_dhlt_last_event(const struct i8018x_pcb_t *dev)
{
    return (dev->cpu != NULL) ? dev->cpu->_x808x.dhlt_last_event : cpu_dhlt_last_event;
}

static inline uint8_t
i8018x_pcb_mem_rb(const struct i8018x_pcb_t *dev, uint32_t addr)
{
    return (dev->bus.mem_readb != NULL) ? dev->bus.mem_readb(addr, dev->bus.priv) : mem_readb_phys(addr);
}

static inline uint16_t
i8018x_pcb_mem_rw(const struct i8018x_pcb_t *dev, uint32_t addr)
{
    return (dev->bus.mem_readw != NULL) ? dev->bus.mem_readw(addr, dev->bus.priv) : mem_readw_phys(addr);
}

static inline void
i8018x_pcb_mem_wb(const struct i8018x_pcb_t *dev, uint32_t addr, uint8_t val)
{
    if (dev->bus.mem_writeb != NULL)
        dev->bus.mem_writeb(addr, val, dev->bus.priv);
    else
        mem_writeb_phys(addr, val);
}

static inline void
i8018x_pcb_mem_ww(const struct i8018x_pcb_t *dev, uint32_t addr, uint16_t val)
{
    if (dev->bus.mem_writew != NULL)
        dev->bus.mem_writew(addr, val, dev->bus.priv);
    else
        mem_writew_phys(addr, val);
}

static inline uint8_t
i8018x_pcb_io_rb(const struct i8018x_pcb_t *dev, uint16_t port)
{
    return (dev->bus.inb != NULL) ? dev->bus.inb(port, dev->bus.priv) : inb(port);
}

static inline uint16_t
i8018x_pcb_io_rw(const struct i8018x_pcb_t *dev, uint16_t port)
{
    return (dev->bus.inw != NULL) ? dev->bus.inw(port, dev->bus.priv) : inw(port);
}

static inline void
i8018x_pcb_io_wb(const struct i8018x_pcb_t *dev, uint16_t port, uint8_t val)
{
    if (dev->bus.outb != NULL)
        dev->bus.outb(port, val, dev->bus.priv);
    else
        outb(port, val);
}

static inline void
i8018x_pcb_io_ww(const struct i8018x_pcb_t *dev, uint16_t port, uint16_t val)
{
    if (dev->bus.outw != NULL)
        dev->bus.outw(port, val, dev->bus.priv);
    else
        outw(port, val);
}

static uint8_t  i8018x_pcb_inb(uint16_t port, void *priv);
static uint16_t i8018x_pcb_inw(uint16_t port, void *priv);
static void     i8018x_pcb_outb(uint16_t port, uint8_t val, void *priv);
static void     i8018x_pcb_outw(uint16_t port, uint16_t val, void *priv);
static void     i8018x_pcb_dma_freerun(struct i8018x_pcb_t *dev, int slot);

/* Timer control register (270788-001 Figure 56). EN and INH work as a pair: a
   write reaches the ENable bit only when it sets the INHibit bit alongside it,
   and the INHibit bit itself is never stored (section 6.1). MC is the sticky
   "maximum count reached" flag; RIU, read only, names the maximum count
   register that is counting right now. */
#define I8018X_TMR_CON_EN      0x8000u
#define I8018X_TMR_CON_INH     0x4000u
#define I8018X_TMR_CON_INT     0x2000u
#define I8018X_TMR_CON_RIU     0x1000u
#define I8018X_TMR_CON_MC      0x0020u
#define I8018X_TMR_CON_P       0x0008u
#define I8018X_TMR_CON_EXT     0x0004u
#define I8018X_TMR_CON_ALT     0x0002u
#define I8018X_TMR_CON_CONT    0x0001u

/* The three timers count at one fourth of the CPU clock (270788-001 section
   6.2). 86Box advances tsc three times per CPU cycle here: pit.c:1868 sets
   xt_cpu_multi = 3, pit.c:1893-1894 clocks this 12 MHz part at 36 MHz, and
   808x.c:218 applies it as tsc += diff * (xt_cpu_multi >> 32). One CPU/4
   event is therefore 12 tsc. */
#define I8018X_TMR_TSC_PER_EVENT   12u

/* Maximum count of the register currently selected; ALT alternates between
   MAX COUNT register A and B on timers 0 and 1. */
static uint64_t
i8018x_pcb_tmr_max(struct i8018x_pcb_t *dev, int i)
{
    uint16_t reg = (dev->tmr_alt[i] && (i != 2)) ? I8018X_TMR_MAXB(i) : I8018X_TMR_MAXA(i);

    uint64_t m = (uint64_t) dev->regs[reg / 2];

    /* The count resets when it equals this register, so a period lasts the
       register value itself; only zero is special and stands for a full
       16-bit period (270788-001 section 6.1). */
    return m ? m : 0x10000u;
}

/* Clock events counted by a timer since it was last started. Timer 2
   always runs from the internal clock; timers 0 and 1 run from timer 2's
   maximum-count output when the Prescaler bit (bit 3) is set, or from their
   TIMERIN pin when the EXTernal bit (bit 2) is set (270788-001 section 6.3). */
static uint64_t
i8018x_pcb_tmr_events(struct i8018x_pcb_t *dev, int i)
{
    uint64_t src;
    uint64_t now   = i8018x_pcb_clock(dev);
    uint32_t tpe   = dev->tmr_ticks_per_event ? dev->tmr_ticks_per_event : I8018X_TMR_TSC_PER_EVENT;

    if ((i != 2) && (dev->regs[I8018X_TMR_CON(i) / 2] & I8018X_TMR_CON_EXT)) {
        /* Only TIMERIN edges advance the count, and nothing moves while no
           rate is driven into the pin.  tsc advances three times per CPU
           clock on the system core, hence the factor of three when using tsc. */
        uint32_t mul = (dev->bus.get_clock != NULL) ? 1u : 3u;
        src = dev->tmr_ext_div[i]
                  ? ((now - dev->tmr_base[i]) / ((uint64_t) dev->tmr_ext_div[i] * mul))
                  : 0u;
    } else if ((i != 2) && (dev->regs[I8018X_TMR_CON(i) / 2] & I8018X_TMR_CON_P))
        src = i8018x_pcb_tmr_events(dev, 2) / i8018x_pcb_tmr_max(dev, 2);
    else
        src = (now - dev->tmr_base[i]) / tpe;

    return src - dev->tmr_src[i];
}

/* (Re)start a timer's count cycle from the value in its count register. */
static void
i8018x_pcb_tmr_restart(struct i8018x_pcb_t *dev, int i)
{
    dev->tmr_base[i] = i8018x_pcb_clock(dev);
    dev->tmr_src[i]  = ((i != 2) && (dev->regs[I8018X_TMR_CON(i) / 2] & I8018X_TMR_CON_P))
                           ? (i8018x_pcb_tmr_events(dev, 2) / i8018x_pcb_tmr_max(dev, 2))
                           : 0u;
    dev->tmr_done[i] = 0;
    dev->tmr_alt[i]  = 0;
}

/* Advance the timers to the current tsc. A timer that reaches its maximum
   count sets its sticky MC bit, latches a request (when its interrupt is
   enabled) and, unless CONT is set, stops counting until the program
   enables it again. */
static void
i8018x_pcb_tmr_update(struct i8018x_pcb_t *dev)
{
    for (int i = 0; i < 3; i++) {
        uint16_t con = dev->regs[I8018X_TMR_CON(i) / 2];

        if (!(con & I8018X_TMR_CON_EN))
            continue;

        dev->tmr_alt[i] = (uint8_t) (((con & I8018X_TMR_CON_ALT) && (i != 2))
                                         ? (dev->tmr_done[i] & 1u)
                                         : 0u);

        uint64_t max = i8018x_pcb_tmr_max(dev, i);
        uint64_t cyc = i8018x_pcb_tmr_events(dev, i) / max;

        if (cyc <= dev->tmr_done[i])
            continue;

        dev->tmr_done[i] = cyc;

        /* MC reports the maximum count being reached whether or not the timer
           was asked to interrupt. */
        dev->regs[I8018X_TMR_CON(i) / 2] |= I8018X_TMR_CON_MC;

        if (con & I8018X_TMR_CON_INT)
            dev->tmr_req |= (uint16_t) (1u << i);

        if (!(con & I8018X_TMR_CON_CONT))
            dev->regs[I8018X_TMR_CON(i) / 2] &= (uint16_t) ~I8018X_TMR_CON_EN;
    }
}

/* A source's interrupt type (270788-001 Figure 80 / Table 19) and the bit it
   owns in the request, mask and in-service registers. The order of the table is
   also the default priority order, which settles ties between sources the guest
   has put at the same level (section 9.5.4.1). */
static const uint8_t i8018x_icu_type[I8018X_ICU_SOURCES] = {
    8,  18, 19,          /* timers 0-2 */
    10, 11,              /* DMA channels */
    12, 13, 14, 15       /* INT0-INT3 */
};

static const uint16_t i8018x_icu_src[I8018X_ICU_SOURCES] = {
    I8018X_ICU_SRC_TMR, I8018X_ICU_SRC_TMR, I8018X_ICU_SRC_TMR,
    I8018X_ICU_SRC_DMA(0), I8018X_ICU_SRC_DMA(1),
    I8018X_ICU_SRC_INT(0), I8018X_ICU_SRC_INT(1), I8018X_ICU_SRC_INT(2), I8018X_ICU_SRC_INT(3)
};

/* The controller the CPU core asks, since it has no way to be handed one: a
   board has at most one, and it is set up when the device comes up. The core
   tests this for null itself, so a machine without such a controller never
   pays for the call. */
struct i8018x_pcb_t *i8018x_pcb_current;
int i8018x_pcb_cascade;

/* Control register holding a source's MSK bit; master mode merges the three
   timers into one register, so they share theirs. */
static uint16_t
i8018x_pcb_icu_con(uint16_t bit)
{
    if (bit == I8018X_ICU_SRC_TMR)
        return I8018X_ICU_TMR_CON;

    for (int i = 0; i < 2; i++) {
        if (bit == I8018X_ICU_SRC_DMA(i))
            return I8018X_ICU_DMA_CON(i);
    }

    for (int i = 0; i < 4; i++) {
        if (bit == I8018X_ICU_SRC_INT(i))
            return I8018X_ICU_INT_CON(i);
    }

    return 0x00u;
}

/* Programmed priority level of a source, where 0 is the highest; the three
   timers share one control register, so they share their level too. */
static uint16_t
i8018x_pcb_icu_prio(struct i8018x_pcb_t *dev, uint16_t bit)
{
    return dev->regs[i8018x_pcb_icu_con(bit) / 2] & I8018X_ICU_CON_PRL;
}

/* Index of the highest priority source among those whose bit is set in
   `sources`, -1 when there is none. Lower programmed levels win; sources
   the guest left at the same level are settled by the table order above,
   the default priority scheme of section 9.5.4.1. */
static int
i8018x_pcb_icu_highest(struct i8018x_pcb_t *dev, uint16_t sources)
{
    int      best      = -1;
    uint16_t best_prio = 0;

    for (int i = 0; i < I8018X_ICU_SOURCES; i++) {
        if (!(sources & i8018x_icu_src[i]))
            continue;

        uint16_t prio = i8018x_pcb_icu_prio(dev, i8018x_icu_src[i]);

        if ((best < 0) || (prio < best_prio)) {
            best      = i;
            best_prio = prio;
        }
    }

    return best;
}

/* What the external inputs are asking for: the level each one holds in
   level-triggered mode, the arming transition in edge-triggered mode. */
static uint16_t
i8018x_pcb_icu_inputs(struct i8018x_pcb_t *dev)
{
    uint16_t req = 0x0000u;

    for (int i = 0; i < 4; i++) {
        uint16_t bit = I8018X_ICU_SRC_INT(i);

        req |= (dev->regs[I8018X_ICU_INT_CON(i) / 2] & I8018X_ICU_CON_LTM)
                   ? (uint16_t) (dev->icu_ext & bit)
                   : (uint16_t) (dev->icu_latch & bit);
    }

    return req;
}

/* Everything the sources are asking for right now: the timer latch, the
   external inputs and whatever the guest forced through the request
   register. */
static uint16_t
i8018x_pcb_icu_requests(struct i8018x_pcb_t *dev)
{
    uint16_t req = (uint16_t) (dev->regs[I8018X_ICU_REQ / 2] | i8018x_pcb_icu_inputs(dev) |
                               dev->icu_dma | (dev->tmr_req ? I8018X_ICU_SRC_TMR : 0x0000u));

    /* In cascade mode INT2/INT3 are INTA outputs, not interrupt inputs. */
    if (dev->regs[I8018X_ICU_INT_CON(0) / 2] & I8018X_ICU_CON_C)
        req &= (uint16_t) ~I8018X_ICU_SRC_INT(2);
    if (dev->regs[I8018X_ICU_INT_CON(1) / 2] & I8018X_ICU_CON_C)
        req &= (uint16_t) ~I8018X_ICU_SRC_INT(3);

    return req;
}

/* The controller halts DMA when it takes an NMI and releases it again when an
   IRET executes. The CPU core record both events, and the halt bit is brought
   up to date whenever the guest can see it or a transfer asks to happen
   (270788-001 section 9.5.2.10). */
static void
i8018x_pcb_dhlt_update(struct i8018x_pcb_t *dev)
{
    uint32_t events = i8018x_pcb_dhlt_events(dev);

    if (dev->icu_dhlt == events)
        return;

    dev->icu_dhlt = events;

    if (i8018x_pcb_dhlt_last_event(dev) == 1)
        dev->regs[I8018X_ICU_STATUS / 2] |= I8018X_ICU_DHLT;
    else
        dev->regs[I8018X_ICU_STATUS / 2] &= (uint16_t) ~I8018X_ICU_DHLT;
}

/* Index of the source that would be acknowledged right now: the highest
   priority one among those whose request is unmasked, above the priority
   mask's threshold and not being serviced already, -1 when there is none.
   The core asks this at every instruction boundary, so it must leave the
   controller's state alone; moving the winner into service is
   i8018x_pcb_icu_acknowledge()'s job. */
static int
i8018x_pcb_icu_peek(struct i8018x_pcb_t *pcb)
{
    i8018x_pcb_tmr_update(pcb);

    uint16_t pending = (uint16_t) (i8018x_pcb_icu_requests(pcb) &
                                   (uint16_t) ~pcb->regs[I8018X_ICU_MASK / 2] & I8018X_ICU_SRC_ALL);

    /* Interrupts are nestable only "subject to the states of their in-service
       bits" (270788-001 section 9.3.2): one that is not above everything
       already in service waits for its EOI, and the priority mask holds
       back whatever sits below the level it names (section 9.5.2.6). */
    int      top      = i8018x_pcb_icu_highest(pcb, pcb->icu_isr);
    uint16_t top_prio = (top < 0) ? 0xFFFFu : i8018x_pcb_icu_prio(pcb, i8018x_icu_src[top]);
    uint16_t servable = 0x0000u;

    for (int i = 0; i < I8018X_ICU_SOURCES; i++) {
        uint16_t bit  = i8018x_icu_src[i];
        uint16_t prio = i8018x_pcb_icu_prio(pcb, bit);
        int      sfnm = ((i == 5) || (i == 6)) &&
                        (pcb->regs[I8018X_ICU_INT_CON(i - 5) / 2] & I8018X_ICU_CON_SFNM);

        if (!(pending & bit))
            continue;
        if ((pcb->icu_isr & bit) && !sfnm)
            continue;
        if ((prio > (pcb->regs[I8018X_ICU_PRIO_MASK / 2] & I8018X_ICU_PRM_BITS)) ||
            (!sfnm && (prio >= top_prio)))
            continue;

        servable |= bit;
    }

    int i = i8018x_pcb_icu_highest(pcb, servable);

    if (i < 0)
        return -1;

    /* The three timers answered through the one bit they share, so the index
       picked above is whichever of them comes first; their own latches say
       which one actually asked. */
    if (i < 3) {
        for (int t = 0; t < 3; t++) {
            if (pcb->tmr_req & (1u << t)) {
                i = t;
                break;
            }
        }
    }

    return i;
}

/* Interrupt type of the source peeked above, 0 when there is none. That source
   moves into service so the guest's EOI has something to clear. */
int
i8018x_pcb_icu_acknowledge(struct i8018x_pcb_t *pcb)
{
    if (pcb == NULL)
        return 0;

    int i = i8018x_pcb_icu_peek(pcb);

    if (i < 0)
        return 0;

    pcb->icu_isr |= i8018x_icu_src[i];

    /* A source's request clears with the acknowledgement itself (270788-001
       section 9.5.2.4), and a timer's status bit with it (section 9.5.2.10).
       The DMA channels are entries 3 and 4 and the external inputs 5 to 8;
       a level-triggered input is back to following its pin at once, while
       an edge-triggered one waits for the next transition. */
    pcb->regs[I8018X_ICU_REQ / 2] &= (uint16_t) ~i8018x_icu_src[i];

    if (i < 3)
        pcb->tmr_req &= (uint16_t) ~(1u << i);
    else if (i < 5)
        pcb->icu_dma &= (uint16_t) ~I8018X_ICU_SRC_DMA(i - 3);
    else
        pcb->icu_latch &= (uint16_t) ~i8018x_icu_src[i];

    /* Cascade mode: the 8259 supplies the vector on the INTA pair. */
    if (((i == 5) || (i == 6)) &&
        (pcb->regs[I8018X_ICU_INT_CON(i - 5) / 2] & I8018X_ICU_CON_C) &&
        (pcb->ext_ack[i - 5] != NULL))
        return pcb->ext_ack[i - 5](pcb->ext_ack_priv[i - 5]);

    return i8018x_icu_type[i];
}

/* Whether a source is waiting to be serviced, for the core to ask at an
   instruction boundary. Advancing the timers to now is what a register read
   does as well; the request and in-service state stay untouched. */
int
i8018x_pcb_icu_pending(void)
{
    return (i8018x_pcb_current != NULL) && (i8018x_pcb_icu_peek(i8018x_pcb_current) >= 0);
}

/* Take the pending source in as the interrupt the core is about to vector and
   answer its type (270788-001 section 9.5.4.1). Returns 0 when the controller
   has nothing left to hand over, so the core never vectors on type 0, which
   Table 19 does not contain. */
int
i8018x_pcb_icu_take(int *type)
{
    int t;

    if (i8018x_pcb_current == NULL)
        return 0;

    t = i8018x_pcb_icu_acknowledge(i8018x_pcb_current);

    if (t == 0)
        return 0;

    *type = t;

    return 1;
}

/* Drive one of the external interrupt inputs from the board. In level-triggered
   mode the input asks for service while it is high; in edge-triggered mode it
   asks from the rising edge on (270788-001 sections 9.5.2.2 and 9.5.3.2). */
void
i8018x_pcb_icu_int(struct i8018x_pcb_t *pcb, int line, int level)
{
    if ((pcb == NULL) || (line < 0) || (line > 3))
        return;

    uint16_t bit    = I8018X_ICU_SRC_INT(line);
    int      rising = level && !(pcb->icu_ext & bit);
    int      edge   = !(pcb->regs[I8018X_ICU_INT_CON(line) / 2] & I8018X_ICU_CON_LTM);

    if (level)
        pcb->icu_ext |= bit;
    else
        pcb->icu_ext &= (uint16_t) ~bit;

    /* The edge stays latched until the acknowledge, so a pulse that ends
       before the vectoring starts is still serviced. */
    if (edge && rising)
        pcb->icu_latch |= bit;
}

/* Attach the external controller that answers an INT0/INT1 cascade ack. */
void
i8018x_pcb_set_ext_ack(struct i8018x_pcb_t *pcb, int line, ext_ack_t ack, void *priv)
{
    if ((pcb == NULL) || (line < 0) || (line > 1))
        return;

    pcb->ext_ack[line]      = ack;
    pcb->ext_ack_priv[line] = priv;

    if (!pcb->standalone && (pcb == i8018x_pcb_current))
        i8018x_pcb_cascade = (pcb->ext_ack[0] != NULL) || (pcb->ext_ack[1] != NULL);
}

/* Rate of the TIMERIN pin, in CPU clocks per edge. Only timers 0 and 1 have
   one; timer 2 has no external input (270788-001 section 6.3). */
void
i8018x_pcb_set_timer_input(struct i8018x_pcb_t *pcb, int tmr, uint32_t cpu_clocks_per_event)
{
    if ((pcb == NULL) || (tmr < 0) || (tmr > 1))
        return;

    pcb->tmr_ext_div[tmr] = cpu_clocks_per_event;
}

/* A board that hangs its sources on the machine's 8259 instead of on the
   controller's own inputs declares which line stands for which input, and
   this watches the 8259 for those lines. The observer is a single slot for
   the whole emulator, so only one device may hold it. */
static void
i8018x_pcb_pic_irq(uint16_t num, int set, void *priv)
{
    struct i8018x_pcb_t *dev = (struct i8018x_pcb_t *) priv;

    for (int i = 0; i < I8018X_ICU_IRQ_MAP; i++) {
        if ((dev->pic_irq[i] >= 0) && (num & (1u << dev->pic_irq[i])))
            i8018x_pcb_icu_int(dev, dev->pic_line[i], set);
    }
}

/* Declare that a source the board raises on 8259 line `pic_irq` reaches the
   controller as external input `line`, and take over the line observer for
   the first one. The line is the controller's alone, so it is pinned out
   of the 8259's delivery. */
void
i8018x_pcb_set_irq_map(struct i8018x_pcb_t *pcb, int pic_irq, int line)
{
    if ((pcb == NULL) || pcb->standalone || (pic_irq < 0) || (line < 0) || (line > 3))
        return;

    for (int i = 0; i < I8018X_ICU_IRQ_MAP; i++) {
        if (pcb->pic_irq[i] >= 0)
            continue;

        pcb->pic_irq[i]  = (int8_t) pic_irq;
        pcb->pic_line[i] = (int8_t) line;

        if (!pcb->pic_hook) {
            pic_set_irq_callback(i8018x_pcb_pic_irq, pcb);
            pcb->pic_hook = 1;
        }

        /* The line belongs to the on-chip controller, so the 8259 has to stay
           out of it however the guest programs its mask register. */
        pic_set_line_pinned(pic_irq, 1);

        return;
    }
}

/* The offsets this block decodes. io.c ANDs the value of every handler on a
   port, so an offset we do not claim has to leave the bus alone rather than
   return a stored zero, which would mask a device sharing the window. */
static int
i8018x_pcb_decoded(uint16_t off)
{
    if ((off >= I8018X_CS_BASE) && (off <= I8018X_CS_END))
        return 1;
    if ((off >= I8018X_ICU_BASE) && (off <= I8018X_ICU_END))
        return 1;
    if ((off >= I8018X_DMA0_BASE) && (off <= I8018X_DMA1_END))
        return 1;
    if ((off >= I8018X_TMR_COUNT(0)) && (off <= I8018X_TMR_END))
        return 1;

    return (off == I8018X_RELOC_OFF);
}

static uint16_t
i8018x_pcb_read_word(struct i8018x_pcb_t *dev, uint16_t off)
{
    if (off == I8018X_RELOC_OFF)
        return dev->reloc;

    /* The count registers free-run while their timer is enabled (270788-001
       section 6.1: the count resets to zero when it equals the maximum). */
    i8018x_pcb_tmr_update(dev);

    for (int i = 0; i < 3; i++) {
        if (off == I8018X_TMR_COUNT(i)) {
            if (dev->regs[I8018X_TMR_CON(i) / 2] & I8018X_TMR_CON_EN)
                return (uint16_t) (i8018x_pcb_tmr_events(dev, i) % i8018x_pcb_tmr_max(dev, i));
            return dev->regs[off / 2];
        }

        /* RIU names the maximum count register counting right now; timer 2 has
           neither a second one nor the bit (270788-001 Figure 56). */
        if ((off == I8018X_TMR_CON(i)) && (i != 2) && dev->tmr_alt[i])
            return (uint16_t) (dev->regs[off / 2] | I8018X_TMR_CON_RIU);
    }

    /* The request register shows every source that is asking, the in-service
       register the ones being serviced, and the status register holds the
       three timers individually in bits 0-2. */
    if (off == I8018X_ICU_REQ)
        return i8018x_pcb_icu_requests(dev);
    if (off == I8018X_ICU_INSERVICE)
        return dev->icu_isr;
    if (off == I8018X_ICU_STATUS) {
        i8018x_pcb_dhlt_update(dev);
        return (uint16_t) (dev->regs[off / 2] | (dev->tmr_req & 0x0007u));
    }

    /* CHG/NOCHG is write only (270788-001 section 8.2). */
    if (((off / 2) == I8018X_DMA_CTRL(0)) || ((off / 2) == I8018X_DMA_CTRL(1)))
        return (uint16_t) (dev->regs[off / 2] & ~I8018X_DMA_CHG);

    return i8018x_pcb_decoded(off) ? dev->regs[off / 2] : 0xFFFF;
}

static void
i8018x_pcb_write_word(struct i8018x_pcb_t *dev, uint16_t off, uint16_t val)
{
    if (off == I8018X_RELOC_OFF) {
        /* Manual 270788-001 section 5.1 / Figure 53: bits 11:0 are address
           bits A19:A8 of the new base, bit 12 selects memory (1) or I/O (0)
           space, bits 15:13 carry the ESC-trap and master/slave controls. */
        uint16_t new_base = (uint16_t) ((val & 0x0FFFu) << 8);

        dev->reloc        = val;
        dev->regs[off / 2] = val;

        /* Only the I/O-space PCB is modelled; a memory-space PCB is stored
           but left where it is. */
        if (!(val & 0x1000u) && (new_base != dev->base)) {
            if (!dev->standalone && dev->handler_set)
                io_removehandler(dev->base, I8018X_PCB_SIZE, i8018x_pcb_inb, i8018x_pcb_inw, NULL, i8018x_pcb_outb, i8018x_pcb_outw, NULL, dev);
            dev->base = new_base;
            if (!dev->standalone)
                io_sethandler(dev->base, I8018X_PCB_SIZE, i8018x_pcb_inb, i8018x_pcb_inw, NULL, i8018x_pcb_outb, i8018x_pcb_outw, NULL, dev);
        }
        return;
    }

    /* CHG/NOCHG gates the ST/STOP bit: a control word write that leaves
       it clear keeps the channel running as it was, and the bit itself is
       write only, always reading back as zero (270788-001 section 8.2). */
    if (((off / 2) == I8018X_DMA_CTRL(0)) || ((off / 2) == I8018X_DMA_CTRL(1))) {
        if (!(val & I8018X_DMA_CHG))
            val = (uint16_t) ((val & ~I8018X_DMA_ST) | (dev->regs[off / 2] & I8018X_DMA_ST));

        val &= (uint16_t) ~I8018X_DMA_CHG;
    }

    /* A timer control register keeps neither its INHibit bit, which is what
       lets a write reach the ENable bit at all, nor its read-only RIU bit
       (270788-001 section 6.1). */
    for (int i = 0; i < 3; i++) {
        if (off != I8018X_TMR_CON(i))
            continue;

        if (!(val & I8018X_TMR_CON_INH))
            val = (uint16_t) ((val & ~I8018X_TMR_CON_EN) | (dev->regs[off / 2] & I8018X_TMR_CON_EN));

        /* MC is writable: a control write with it clear is how software
           acknowledges the maximum count, which hardware never clears
           on its own (210451-002 page 25). */
        val &= (uint16_t) ~(I8018X_TMR_CON_INH | I8018X_TMR_CON_RIU);
        break;
    }

    uint16_t old_val = dev->regs[off / 2];

    dev->regs[off / 2] = val;

    /* A count or maximum-count write restarts the cycle from the new value.
       A control write restarts it only when it is the one that enables the
       timer: a write that leaves a running timer running must not reload it,
       or a caller that re-arms every pass while polling MC never sees a period
       complete. The request latch itself is only touched through the interrupt
       controller registers. */
    for (int i = 0; i < 3; i++) {
        int restart = 0;

        if ((off == I8018X_TMR_COUNT(i)) || (off == I8018X_TMR_MAXA(i)) ||
            (off == I8018X_TMR_MAXB(i)))
            restart = 1;
        else if ((off == I8018X_TMR_CON(i)) &&
                 !(old_val & I8018X_TMR_CON_EN) && (val & I8018X_TMR_CON_EN))
            restart = 1;

        if (restart)
            i8018x_pcb_tmr_restart(dev, i);
    }

    /* A control word that arms an unsynchronized channel starts it at once
       (270788-001 sections 8.2 and 8.7). */
    if ((((off / 2) == I8018X_DMA_CTRL(0)) || ((off / 2) == I8018X_DMA_CTRL(1))) &&
        (dev->regs[off / 2] & I8018X_DMA_ST))
        i8018x_pcb_dma_freerun(dev, ((off / 2) == I8018X_DMA_CTRL(0)) ? 0 : 1);

    /* Writing the status register sets or clears the individual timer request
       bits (270788-001 Figure 26) -- the ROM forces a request with 0x8001 and
       clears them again with 0x8000. */
    if (off == I8018X_ICU_STATUS) {
        dev->regs[off / 2] = (uint16_t) (val & ~0x0007u);
        dev->tmr_req       = (uint16_t) ((dev->tmr_req & ~0x0007u) | (val & 0x0007u));
    }

    /* The in-service register only holds source bits. */
    if (off == I8018X_ICU_INSERVICE) {
        dev->regs[off / 2] = 0x0000u;
        dev->icu_isr       = (uint16_t) (val & I8018X_ICU_SRC_ALL);
    }

    /* An EOI clears the source it names: bit 15 acknowledges the source in
       service with the highest priority, otherwise bits 4-0 carry its interrupt
       type (270788-001 Figure 87, Table 19). The register itself is write only
       (section 9.5.2.9), so a read hands back whatever the last write left
       here, which the manual does not define. */
    if (off == I8018X_ICU_EOI) {
        uint16_t clear = 0x0000u;

        if (val & I8018X_ICU_EOI_NSPEC) {
            int i = i8018x_pcb_icu_highest(dev, dev->icu_isr);

            clear = (i < 0) ? 0x0000u : i8018x_icu_src[i];
        } else {
            for (int i = 0; i < I8018X_ICU_SOURCES; i++) {
                if (i8018x_icu_type[i] == (val & I8018X_ICU_EOI_TYPE)) {
                    clear = i8018x_icu_src[i];
                    break;
                }
            }
        }

        dev->icu_isr &= (uint16_t) ~clear;
    }

    /* A source's mask bit sits in its control register as well as in the mask
       register, and a write to either one updates the other (270788-001 section
       9.5.2.5). The three timers share one control register, so their three
       entries here write the same bit with the same value. */
    if (off == I8018X_ICU_MASK) {
        for (int i = 0; i < I8018X_ICU_SOURCES; i++) {
            uint16_t con = i8018x_pcb_icu_con(i8018x_icu_src[i]);

            if (con == 0x00u)
                continue;

            if (val & i8018x_icu_src[i])
                dev->regs[con / 2] |= I8018X_ICU_CON_MSK;
            else
                dev->regs[con / 2] &= (uint16_t) ~I8018X_ICU_CON_MSK;
        }
    } else if ((off >= I8018X_ICU_TMR_CON) && (off <= I8018X_ICU_INT_CON(3))) {
        for (int i = 0; i < I8018X_ICU_SOURCES; i++) {
            if (i8018x_pcb_icu_con(i8018x_icu_src[i]) != off)
                continue;

            if (val & I8018X_ICU_CON_MSK)
                dev->regs[I8018X_ICU_MASK / 2] |= i8018x_icu_src[i];
            else
                dev->regs[I8018X_ICU_MASK / 2] &= (uint16_t) ~i8018x_icu_src[i];
        }
    }

    /* A zero written to a source's request bit cancels it (270788-001 section
       9.5.2.4), and manual has the guest cancel a DMA channel the same way. */
    if (off == I8018X_ICU_REQ) {
        if (!(val & I8018X_ICU_SRC_TMR))
            dev->tmr_req = 0;

        for (int i = 0; i < 2; i++) {
            if (!(val & I8018X_ICU_SRC_DMA(i)))
                dev->icu_dma &= (uint16_t) ~I8018X_ICU_SRC_DMA(i);
        }
    }
}

/* A byte access addresses the whole 16-bit register (270788-001 section
   5.2): an even address answers with the register's low byte, an odd one
   is undefined, which this leaves to the bus as an unclaimed offset. */
static uint8_t
i8018x_pcb_inb(uint16_t port, void *priv)
{
    struct i8018x_pcb_t *dev = (struct i8018x_pcb_t *) priv;
    uint16_t  off = (uint16_t) (port - dev->base);

    if (off & 1u)
        return 0xFFu;

    return (uint8_t) (i8018x_pcb_read_word(dev, off) & 0x00FFu);
}

static uint16_t
i8018x_pcb_inw(uint16_t port, void *priv)
{
    struct i8018x_pcb_t *dev = (struct i8018x_pcb_t *) priv;
    uint16_t  off = (uint16_t) ((port - dev->base) & 0xFEu);

    return i8018x_pcb_read_word(dev, off);
}

/* A byte write modifies every bit of the register it lands in; the byte it
   did not address reads as zero (270788-001 section 5.2). */
static void
i8018x_pcb_outb(uint16_t port, uint8_t val, void *priv)
{
    struct i8018x_pcb_t *dev = (struct i8018x_pcb_t *) priv;
    uint16_t  off = (uint16_t) (port - dev->base);

    i8018x_pcb_write_word(dev, (uint16_t) (off & 0xFEu), (uint16_t) ((off & 1u) ? (val << 8) : val));
}

static void
i8018x_pcb_outw(uint16_t port, uint16_t val, void *priv)
{
    i8018x_pcb_write_word((struct i8018x_pcb_t *) priv, (uint16_t) ((port - ((struct i8018x_pcb_t *) priv)->base) & 0xFEu), val);
}

/* The on-chip channels reach the rest of the emulator through the controller
   interface in dma.h, so a board only has to route its devices to the same
   channel numbers it hands over here. A transfer is fetch + deposit, but the
   slave on the other side performs the half it owns: dma_channel_write() is a
   deposit from the slave into memory, dma_channel_read() a fetch out of it. */
static int
i8018x_pcb_dma_slot(struct i8018x_pcb_t *dev, int channel)
{
    /* PCB channel driving an 86Box DMA channel, -1 when none does. */
    for (int i = 0; i < 2; i++) {
        if ((dev->dma_ch[i] >= 0) && (dev->dma_ch[i] == channel))
            return i;
    }

    return -1;
}

/* A channel transfers only while ST/STOP is set and the DMA halt bit is clear;
   the ROM sets the halt bit through the status register while it programs a
   descriptor and clears it again just before arming one (270788-001
   sections 8.2 and 9.5.2.10). */
static int
i8018x_pcb_dma_armed(struct i8018x_pcb_t *dev, int slot)
{
    i8018x_pcb_dhlt_update(dev);

    if (dev->regs[I8018X_ICU_STATUS / 2] & I8018X_ICU_DHLT)
        return 0;

    return !!(dev->regs[I8018X_DMA_CTRL(slot)] & I8018X_DMA_ST);
}

/* 20-bit pointer the channel transfers through. */
static uint32_t
i8018x_pcb_dma_ptr(struct i8018x_pcb_t *dev, int slot, int dst)
{
    uint16_t lo = (uint16_t) (dst ? I8018X_DMA_DST_LO(slot) : I8018X_DMA_SRC_LO(slot));
    uint16_t hi = (uint16_t) (dst ? I8018X_DMA_DST_HI(slot) : I8018X_DMA_SRC_HI(slot));

    /* The high half carries address bits A19-A16 only (270788-001
       section 8.2); the rest of that word is not implemented. */
    return ((uint32_t) dev->regs[lo] | (((uint32_t) dev->regs[hi] & 0x000Fu) << 16)) & 0x000FFFFFu;
}

/* Move one pointer on as its INC/DEC bits ask; all 20 bits are affected, and a
   word transfer moves it by two. The manual's third state, leaving the pointer
   alone, is what the ROM asks for with both bits set, to keep a channel on the
   FDC's port (section 8.2). */
static void
i8018x_pcb_dma_step_ptr(struct i8018x_pcb_t *dev, int slot, int dst)
{
    uint16_t ctrl = dev->regs[I8018X_DMA_CTRL(slot)];
    uint16_t inc  = dst ? I8018X_DMA_DST_INC : I8018X_DMA_SRC_INC;
    uint16_t dec  = dst ? I8018X_DMA_DST_DEC : I8018X_DMA_SRC_DEC;
    uint16_t lo   = (uint16_t) (dst ? I8018X_DMA_DST_LO(slot) : I8018X_DMA_SRC_LO(slot));
    uint16_t hi   = (uint16_t) (dst ? I8018X_DMA_DST_HI(slot) : I8018X_DMA_SRC_HI(slot));
    uint32_t ptr  = i8018x_pcb_dma_ptr(dev, slot, dst);
    uint32_t step = (ctrl & I8018X_DMA_BW) ? 2u : 1u;

    if ((ctrl & inc) && !(ctrl & dec))
        ptr += step;
    else if ((ctrl & dec) && !(ctrl & inc))
        ptr -= step;

    ptr &= 0x000FFFFFu;

    dev->regs[lo] = (uint16_t) (ptr & 0xFFFFu);
    dev->regs[hi] = (uint16_t) ((ptr >> 16) & 0x0Fu);
}

/* Drop the transfer count by one and answer whether this transfer ended the
   channel. The count stops the channel when it runs out and either TC is set
   or the channel is unsynchronized; with TC clear in a synchronized mode the
   count wraps to 0xFFFF and transfers continue. An interrupt needs both INT
   and TC (270788-001 section 8.2). A terminal count raises the channel's
   request in the interrupt controller; taking that request to the CPU is
   the board's business, the same as for the other sources. */
static int
i8018x_pcb_dma_count_down(struct i8018x_pcb_t *dev, int slot)
{
    uint16_t ctrl;

    dev->regs[I8018X_DMA_COUNT(slot)]--;

    if (dev->regs[I8018X_DMA_COUNT(slot)] != 0)
        return 0;

    ctrl = dev->regs[I8018X_DMA_CTRL(slot)];

    if (!(ctrl & I8018X_DMA_TC) && ((ctrl & I8018X_DMA_SYN) != 0x0000u))
        return 0;

    dev->regs[I8018X_DMA_CTRL(slot)] &= (uint16_t) ~I8018X_DMA_ST;

    /* A terminal count with INT set asks the interrupt controller
       for service (270788-001 Figure 67, section 8.2). */
    if ((ctrl & I8018X_DMA_INT) && (ctrl & I8018X_DMA_TC))
        dev->icu_dma |= I8018X_ICU_SRC_DMA(slot);

    return 1;
}

/* The 80186 has no transfer mode register, so a channel that is ours is always
   able to move data in either direction; this answers both the readable and the
   writable query. */
static int
i8018x_pcb_dma_readable(int channel, void *priv)
{
    return i8018x_pcb_dma_slot((struct i8018x_pcb_t *) priv, channel) >= 0;
}

static int
i8018x_pcb_dma_read_only(int channel, void *priv)
{
    struct i8018x_pcb_t *dev  = (struct i8018x_pcb_t *) priv;
    int           slot = i8018x_pcb_dma_slot(dev, channel);

    if ((slot < 0) || !i8018x_pcb_dma_armed(dev, slot))
        return DMA_NODATA;

    dev->dma_adv_pend[slot] = 1;

    return (dev->regs[I8018X_DMA_CTRL(slot)] & I8018X_DMA_BW)
               ? mem_readw_phys(i8018x_pcb_dma_ptr(dev, slot, 0))
               : mem_readb_phys(i8018x_pcb_dma_ptr(dev, slot, 0));
}

static int
i8018x_pcb_dma_advance(int channel, void *priv)
{
    struct i8018x_pcb_t *dev  = (struct i8018x_pcb_t *) priv;
    int           slot = i8018x_pcb_dma_slot(dev, channel);

    if ((slot < 0) || !dev->dma_adv_pend[slot])
        return 0;

    dev->dma_adv_pend[slot] = 0;
    i8018x_pcb_dma_step_ptr(dev, slot, 0);

    return i8018x_pcb_dma_count_down(dev, slot) ? DMA_OVER : 0;
}

static int
i8018x_pcb_dma_read(int channel, void *priv)
{
    struct i8018x_pcb_t *dev  = (struct i8018x_pcb_t *) priv;
    int           slot = i8018x_pcb_dma_slot(dev, channel);
    int           ret;

    if ((slot < 0) || !i8018x_pcb_dma_armed(dev, slot))
        return DMA_NODATA;

    ret = (dev->regs[I8018X_DMA_CTRL(slot)] & I8018X_DMA_BW)
              ? mem_readw_phys(i8018x_pcb_dma_ptr(dev, slot, 0))
              : mem_readb_phys(i8018x_pcb_dma_ptr(dev, slot, 0));
    i8018x_pcb_dma_step_ptr(dev, slot, 0);

    return ret | (i8018x_pcb_dma_count_down(dev, slot) ? DMA_OVER : 0);
}

static int
i8018x_pcb_dma_write(int channel, uint16_t val, void *priv)
{
    struct i8018x_pcb_t *dev  = (struct i8018x_pcb_t *) priv;
    int                  slot = i8018x_pcb_dma_slot(dev, channel);
    uint16_t             ctrl;
    uint32_t             src;

    if ((slot < 0) || !i8018x_pcb_dma_armed(dev, slot))
        return DMA_NODATA;

    ctrl = dev->regs[I8018X_DMA_CTRL(slot)];

    /* The fetch cycle reads whatever the source pointer addresses (270788-001
       section 8.4). With the source on the I/O bus the peripheral has already
       read its register and handed the byte over, so reading the port again
       here would drain a second byte out of it. */
    if (ctrl & I8018X_DMA_SRC_MIO) {
        src = i8018x_pcb_dma_ptr(dev, slot, 0);
        val = (ctrl & I8018X_DMA_BW) ? mem_readw_phys(src) : mem_readb_phys(src);
    }

    if (ctrl & I8018X_DMA_BW)
        mem_writew_phys(i8018x_pcb_dma_ptr(dev, slot, 1), val);
    else
        mem_writeb_phys(i8018x_pcb_dma_ptr(dev, slot, 1), (uint8_t) val);

    i8018x_pcb_dma_step_ptr(dev, slot, 1);

    return i8018x_pcb_dma_count_down(dev, slot) ? DMA_OVER : 0;
}

/* An unsynchronized channel generates its own requests and moves the whole
   block at once as soon as ST is set, keeping the bus to itself until the
   count runs out (270788-001 sections 8.2 and 8.7). Either side can be a
   port, which is then accessed like the CPU would: a board's data handlers
   only take part in the synchronized transfers they request. */
static void
i8018x_pcb_dma_freerun(struct i8018x_pcb_t *dev, int slot)
{
    uint16_t ctrl = dev->regs[I8018X_DMA_CTRL(slot)];

    if ((ctrl & I8018X_DMA_SYN) != 0x0000u)
        return;

    /* The count is 16 bits, so the guard only keeps a misprogrammed
       channel from holding the port write for good. */
    for (uint32_t guard = 0; guard < 0x10000u; guard++) {
        uint32_t src;
        uint32_t dst;
        uint16_t val;

        if (!i8018x_pcb_dma_armed(dev, slot))
            return;

        src = i8018x_pcb_dma_ptr(dev, slot, 0);
        dst = i8018x_pcb_dma_ptr(dev, slot, 1);

        if (ctrl & I8018X_DMA_BW) {
            val = (ctrl & I8018X_DMA_SRC_MIO) ? i8018x_pcb_mem_rw(dev, src) : i8018x_pcb_io_rw(dev, (uint16_t) src);
            if (ctrl & I8018X_DMA_DST_MIO)
                i8018x_pcb_mem_ww(dev, dst, val);
            else
                i8018x_pcb_io_ww(dev, (uint16_t) dst, val);
        } else {
            val = (ctrl & I8018X_DMA_SRC_MIO) ? i8018x_pcb_mem_rb(dev, src) : i8018x_pcb_io_rb(dev, (uint16_t) src);
            if (ctrl & I8018X_DMA_DST_MIO)
                i8018x_pcb_mem_wb(dev, dst, (uint8_t) val);
            else
                i8018x_pcb_io_wb(dev, (uint16_t) dst, (uint8_t) val);
        }

        i8018x_pcb_dma_step_ptr(dev, slot, 0);
        i8018x_pcb_dma_step_ptr(dev, slot, 1);

        if (i8018x_pcb_dma_count_down(dev, slot))
            return;
    }
}

static void
i8018x_pcb_dma_set_drq(int channel, int set, void *priv)
{
    struct i8018x_pcb_t *dev  = (struct i8018x_pcb_t *) priv;
    int           slot = i8018x_pcb_dma_slot(dev, channel);

    if (slot >= 0)
        dev->dma_drq[slot] = !!set;
}

static int
i8018x_pcb_dma_get_drq(int channel, void *priv)
{
    struct i8018x_pcb_t *dev  = (struct i8018x_pcb_t *) priv;
    int           slot = i8018x_pcb_dma_slot(dev, channel);

    return (slot >= 0) ? dev->dma_drq[slot] : 0;
}

/* The 80186 has no verify mode, so report the direction the descriptor moves
   memory: the slave's verify check looks for the all-zero mode. */
static int
i8018x_pcb_dma_mode(int channel, void *priv)
{
    struct i8018x_pcb_t *dev  = (struct i8018x_pcb_t *) priv;
    int           slot = i8018x_pcb_dma_slot(dev, channel);

    if (slot < 0)
        return 0x00;

    /* Destination in memory: the byte is deposited, otherwise it is fetched. */
    return (dev->regs[I8018X_DMA_CTRL(slot)] & I8018X_DMA_DST_MIO) ? 0x04 : 0x08;
}

/* set_service_handler stays out: with no request scheduling there is nothing
   that could ever call the handler back. */
static const dma_ctrl_t i8018x_pcb_dma_ops = {
    .channel_readable    = i8018x_pcb_dma_readable,
    .channel_writable    = i8018x_pcb_dma_readable,
    .channel_read_only   = i8018x_pcb_dma_read_only,
    .channel_advance     = i8018x_pcb_dma_advance,
    .channel_read        = i8018x_pcb_dma_read,
    .channel_write       = i8018x_pcb_dma_write,
    .set_service_handler = NULL,
    .set_drq             = i8018x_pcb_dma_set_drq,
    .get_drq             = i8018x_pcb_dma_get_drq,
    .mode                = i8018x_pcb_dma_mode
};

/* The board wires the two on-chip channels onto 86Box channel numbers (-1
   leaves one unused) and calls this once, after the device exists and after
   the machine's dma_core_init(), which drops every channel owner first. */
void
i8018x_pcb_set_dma_channels(struct i8018x_pcb_t *dev, int dma0_ch, int dma1_ch)
{
    if ((dev == NULL) || dev->standalone)
        return;

    dma_set_controller(NULL, NULL);

    dev->dma_ch[0] = dma0_ch;
    dev->dma_ch[1] = dma1_ch;

    /* An 8018x board has no separate 8237, so these are the machine's only DMA
       channels and the controller answers for the whole space. */
    dma_set_controller(&i8018x_pcb_dma_ops, dev);
}

static void
i8018x_pcb_reset(void *priv)
{
    struct i8018x_pcb_t *dev = (struct i8018x_pcb_t *) priv;

    if (dev->handler_set)
        io_removehandler(dev->base, I8018X_PCB_SIZE, i8018x_pcb_inb, i8018x_pcb_inw, NULL, i8018x_pcb_outb, i8018x_pcb_outw, NULL, dev);

    memset(dev->regs, 0x00, sizeof(dev->regs));
    dev->icu_latch = 0;
    dev->icu_ext = 0;
    dev->icu_dma = 0;
    dev->icu_isr = 0;
    dev->tmr_req = 0;

    /* An NMI or IRET from before the reset is not this register's business. */
    dev->icu_dhlt = i8018x_pcb_dhlt_events(dev);

    /* The 86Box channel numbers survive a reset: the controller keeps owning
       them until the device is closed. */
    memset(dev->dma_drq, 0x00, sizeof(dev->dma_drq));
    memset(dev->dma_adv_pend, 0x00, sizeof(dev->dma_adv_pend));

    for (int i = 0; i < 3; i++) {
        dev->tmr_base[i] = i8018x_pcb_clock(dev);
        dev->tmr_src[i]  = 0;
        dev->tmr_done[i] = 0;
        dev->tmr_alt[i]  = 0;
    }

    /* Reset values from 270788-001 section 5.3. */
    dev->regs[I8018X_CS_BASE / 2]   = I8018X_UMCS_RESET; /* UMCS */
    dev->reloc                      = I8018X_RELOC_RESET;
    dev->regs[I8018X_RELOC_OFF / 2] = dev->reloc;
    dev->base                       = I8018X_PCB_BASE_DEFAULT;

    /* Interrupt controller reset values (270788-001 section 5.3):
       every source comes up masked, at priority level 111, and the priority
       mask has all three of its bits set, which leaves no level masked. */
    for (uint16_t off = I8018X_ICU_TMR_CON; off <= I8018X_ICU_INT_CON(3); off += 2)
        dev->regs[off / 2] = I8018X_ICU_CON_PRL | I8018X_ICU_CON_MSK;

    dev->regs[I8018X_ICU_MASK / 2]      = I8018X_ICU_SRC_ALL;
    dev->regs[I8018X_ICU_PRIO_MASK / 2] = I8018X_ICU_PRM_BITS;

    if (!dev->standalone) {
        io_sethandler(dev->base, I8018X_PCB_SIZE, i8018x_pcb_inb, i8018x_pcb_inw, NULL, i8018x_pcb_outb, i8018x_pcb_outw, NULL, dev);
        dev->handler_set = 1;
    }
}

static void
i8018x_pcb_close(void *priv)
{
    struct i8018x_pcb_t *dev = (struct i8018x_pcb_t *) priv;

    if (dev->handler_set)
        io_removehandler(dev->base, I8018X_PCB_SIZE, i8018x_pcb_inb, i8018x_pcb_inw, NULL, i8018x_pcb_outb, i8018x_pcb_outw, NULL, dev);

    for (int i = 0; i < I8018X_ICU_IRQ_MAP; i++) {
        if (dev->pic_irq[i] >= 0)
            pic_set_line_pinned(dev->pic_irq[i], 0);
    }

    if (dev->pic_hook)
        pic_set_irq_callback(NULL, NULL);

    if (!dev->standalone)
        dma_set_controller(NULL, NULL);

    if (i8018x_pcb_current == dev) {
        i8018x_pcb_current = NULL;
        i8018x_pcb_cascade = 0;
    }

    free(dev);
}

struct i8018x_pcb_t *
i8018x_pcb_create_standalone(struct x86_cpu_t *cpu, const i8018x_pcb_bus_t *bus)
{
    struct i8018x_pcb_t *dev = (struct i8018x_pcb_t *) calloc(1, sizeof(struct i8018x_pcb_t));
    if (dev == NULL)
        return NULL;

    dev->standalone = 1;
    dev->cpu        = cpu;
    if (bus != NULL)
        dev->bus = *bus;
    dev->tmr_ticks_per_event = (bus != NULL && bus->clocks_per_tick)
                                   ? bus->clocks_per_tick
                                   : I8018X_TMR_TSC_PER_EVENT;
    dev->dma_ch[0] = dev->dma_ch[1] = -1;
    for (int i = 0; i < I8018X_ICU_IRQ_MAP; i++)
        dev->pic_irq[i] = dev->pic_line[i] = -1;

    i8018x_pcb_reset(dev);
    return dev;
}

void
i8018x_pcb_destroy_standalone(struct i8018x_pcb_t *pcb)
{
    if (pcb != NULL)
        free(pcb);
}

void
i8018x_pcb_reset_dev(struct i8018x_pcb_t *pcb)
{
    if (pcb != NULL)
        i8018x_pcb_reset(pcb);
}

uint8_t
i8018x_pcb_read_b(struct i8018x_pcb_t *pcb, uint16_t port)
{
    return (pcb != NULL) ? i8018x_pcb_inb(port, pcb) : 0xff;
}

uint16_t
i8018x_pcb_read_w(struct i8018x_pcb_t *pcb, uint16_t port)
{
    return (pcb != NULL) ? i8018x_pcb_inw(port, pcb) : 0xffff;
}

void
i8018x_pcb_write_b(struct i8018x_pcb_t *pcb, uint16_t port, uint8_t val)
{
    if (pcb != NULL)
        i8018x_pcb_outb(port, val, pcb);
}

void
i8018x_pcb_write_w(struct i8018x_pcb_t *pcb, uint16_t port, uint16_t val)
{
    if (pcb != NULL)
        i8018x_pcb_outw(port, val, pcb);
}

uint16_t
i8018x_pcb_get_base(const struct i8018x_pcb_t *pcb)
{
    return (pcb != NULL) ? pcb->base : 0;
}

int
i8018x_pcb_is_mem_mapped(const struct i8018x_pcb_t *pcb)
{
    return (pcb != NULL) ? !!(pcb->reloc & 0x1000u) : 0;
}

int
i8018x_pcb_icu_pending_dev(struct i8018x_pcb_t *pcb)
{
    return (pcb != NULL) && (i8018x_pcb_icu_peek(pcb) >= 0);
}

int
i8018x_pcb_icu_take_dev(struct i8018x_pcb_t *pcb, int *type)
{
    int t;

    if (pcb == NULL)
        return 0;

    t = i8018x_pcb_icu_acknowledge(pcb);
    if (t == 0)
        return 0;

    if (type != NULL)
        *type = t;
    return 1;
}

void
i8018x_pcb_dma_drq(struct i8018x_pcb_t *pcb, int ch, int level)
{
    if ((pcb == NULL) || (ch < 0) || (ch > 1))
        return;

    pcb->dma_drq[ch] = !!level;
    if (!level)
        return;

    uint16_t ctrl = pcb->regs[I8018X_DMA_CTRL(ch)];
    if (!(ctrl & I8018X_DMA_ST) || !i8018x_pcb_dma_armed(pcb, ch))
        return;

    uint32_t src = i8018x_pcb_dma_ptr(pcb, ch, 0);
    uint32_t dst = i8018x_pcb_dma_ptr(pcb, ch, 1);
    uint16_t val;

    if (ctrl & I8018X_DMA_BW) {
        val = (ctrl & I8018X_DMA_SRC_MIO) ? i8018x_pcb_mem_rw(pcb, src) : i8018x_pcb_io_rw(pcb, (uint16_t) src);
        if (ctrl & I8018X_DMA_DST_MIO)
            i8018x_pcb_mem_ww(pcb, dst, val);
        else
            i8018x_pcb_io_ww(pcb, (uint16_t) dst, val);
    } else {
        val = (ctrl & I8018X_DMA_SRC_MIO) ? i8018x_pcb_mem_rb(pcb, src) : i8018x_pcb_io_rb(pcb, (uint16_t) src);
        if (ctrl & I8018X_DMA_DST_MIO)
            i8018x_pcb_mem_wb(pcb, dst, (uint8_t) val);
        else
            i8018x_pcb_io_wb(pcb, (uint16_t) dst, (uint8_t) val);
    }

    i8018x_pcb_dma_step_ptr(pcb, ch, 0);
    i8018x_pcb_dma_step_ptr(pcb, ch, 1);
    i8018x_pcb_dma_count_down(pcb, ch);
}

static void *
i8018x_pcb_init(const device_t *info)
{
    struct i8018x_pcb_t *dev = (struct i8018x_pcb_t *) calloc(1, sizeof(struct i8018x_pcb_t));

    /* The board wires the channels and the interrupt lines up after this and a
       reset must not drop them, so they only start unclaimed here. */
    dev->dma_ch[0] = dev->dma_ch[1] = -1;

    for (int i = 0; i < I8018X_ICU_IRQ_MAP; i++)
        dev->pic_irq[i] = dev->pic_line[i] = -1;

    i8018x_pcb_reset(dev);

    /* The core asks the controller through i8018x_pcb_icu_pending() and
       i8018x_pcb_icu_take(), which have no argument to carry it. */
    i8018x_pcb_current = dev;
    i8018x_pcb_cascade = 0;

    return dev;
}

const device_t i8018x_pcb_device = {
    .name          = "Intel 8018x Integrated Peripheral Control Block",
    .internal_name = "i8018x_pcb",
    .flags         = 0,
    .local         = 0,
    .init          = i8018x_pcb_init,
    .close         = i8018x_pcb_close,
    .reset         = i8018x_pcb_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
