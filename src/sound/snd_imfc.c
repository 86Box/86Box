/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          IBM Music Feature Card (IMFC) Tier 4 low-level emulation.
 *
 * Verified hardware constants (IBM PC Music Feature TRM & MAME ibm_mfc.cpp):
 *   Firmware ROM : xc215 c 0.bin (32,768 bytes, CRC32 28c58a4f,
 *                  SHA-1 e7edf28d20e6c146e3144526c89cd6beea64663b)
 *   Z80 CPU      : 11.8 MHz / 2 = 5.9 MHz (IM 1 -> 0x0038)
 *   YM2164 (OPP) : 4.0 MHz (native sample rate = 62,500 Hz)
 *   uPD71051     : TxC/RxC = 4.0 MHz / 8 = 500 kHz (31,250 baud at 16x)
 *   Intel 8253   : CH0 CLK = 500 kHz, CH2 CLK = 2.0 MHz, CH1 CLK = OUT2,
 *                  GATE0/1/2 tied HIGH
 *   Z80 memory   : 0x0000-0x7FFF ROM (32 KiB, read-only)
 *                  0x8000-0xFFFF SRAM (32 KiB, read/write)
 *   Z80 I/O      : 0x00 YM2164 addr (W), 0x01 YM2164 data/status (R/W)
 *                  0x10 uPD71051 data (R/W), 0x11 uPD71051 status/ctrl (R/W)
 *                  0x20-0x23 PIU_IMF uPD71055 (R/W)
 *   Z80 INT      : YM2164 IRQ | PIU_IMF INTR_A | PIU_IMF INTR_B | MIDI RxRDY
 *                  (TxRDY is NOT wired to Z80 INT)
 *   Host I/O     : base+0..3 PIU_PC uPD71055
 *                  base+4..7 Intel 8253
 *                  base+8..B TCR (W: TAC, TBC, TAE, TBE, EXT8, -, TMSK, IBE)
 *                  base+C..F TSR (R: TAS, TBS, -, -, -, -, -, TCS)
 *   DSR polarity : TCR.EXT8 drives uPD71051 active-low /DSR, so
 *                  i8251_set_dsr(usart, !(tcr & TCR_EXT8))
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/midi.h>
#include <86box/pc98_ppi8255.h>
#include <86box/pic.h>
#include <86box/pit_exact.h>
#include <86box/rom.h>
#include <86box/serial.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/plat_unused.h>

#include "snd_imfc_opp.h"
#include "z80/z80_wrap.h"

extern int  isa_cycles;
extern void update_tsc(void);

#define IMFC_ROM_SIZE      32768
#define IMFC_RAM_SIZE      32768
#define IMFC_ROM_PATH      "roms/sound/ibm_mfc/xc215 c 0.bin"
#define IMFC_ROM_PATH_ALT  "roms/sound/ibm_mfc/xc215c0.bin"

#define IMFC_Z80_CLOCK     5900000.0
#define IMFC_YM_CLOCK      4000000U
#define IMFC_USART_CLOCK   500000.0
#define IMFC_PIT_FAST_HZ   2000000.0 /* CH2 clock; CH0 = CH2 / 4 (500 kHz) */
#define IMFC_Z80_SYNC_US   250.0

#define TCR_TAC            0x01u
#define TCR_TBC            0x02u
#define TCR_TAE            0x04u
#define TCR_TBE            0x08u
#define TCR_EXT8           0x10u
#define TCR_TMSK           0x40u
#define TCR_IBE            0x80u

#define TSR_TAS            0x01u
#define TSR_TBS            0x02u
#define TSR_TCS            0x80u

enum {
    Z80_IRQ_YM = 0,
    Z80_IRQ_RXRDY,
    Z80_IRQ_TXRDY,
    Z80_IRQ_MIDI_RXRDY
};

#define IMFC_MIDI_RX_SIZE  256

typedef struct imfc_t {
    uint16_t       base;
    int            irq;
    int            receive_input;

    uint8_t        rom[IMFC_ROM_SIZE];
    uint8_t        ram[IMFC_RAM_SIZE];

    z80_cpu_t     *cpu;
    imfc_opp_t    *opp;
    pc98_ppi8255_t piu_pc;
    pc98_ppi8255_t piu_imf;
    pitx_device_t  pit;
    void          *usart;
    void          *snd_src;

    uint8_t        pc_port_c;
    uint8_t        imf_port_c;
    int            in_reset;

    uint8_t        tcr;
    uint8_t        timer_a_q;
    uint8_t        timer_b_q;
    uint8_t        prev_out0;
    uint8_t        prev_out1;
    uint8_t        prev_out2;
    int            pc_irq_asserted;
    uint8_t        z80_irq_state;

    uint64_t       z80_tsc;
    double         z80_cycles;
    int            z80_in_sync;
    pc_timer_t     z80_timer;

    uint64_t       pit_tsc;
    double         pit_ticks_frac;
    uint8_t        pit_c0_phase;
    pc_timer_t     pit_timer;

    midi_t         midi_tx_stream;
    serial_backend_t midi_be;
    uint8_t        midi_rx_queue[IMFC_MIDI_RX_SIZE];
    uint32_t       midi_rx_r;
    uint32_t       midi_rx_w;
    uint32_t       midi_rx_used;
    int            midi_rx_sysex;
    pc_timer_t     midi_rx_timer;
} imfc_t;

/* ------------------------------------------------------------------ */
/* Exact lazy 8253 advance & next-event calculation (2 MHz base tick) */
/* ------------------------------------------------------------------ */

static inline uint32_t
pitx_reload_val(const pitx_channel_t *c)
{
    return c->count_register ? c->count_register : 0x10000u;
}

static inline void
pitx_sync_latch(pitx_channel_t *c)
{
    if (!c->count_latched)
        c->output_latch = (c->counting_element == 0x10000u) ? 0u : (uint16_t) c->counting_element;
}

/* Maximum number of safe single-channel ticks that can be collapsed in O(1)
   without crossing any output edge or state transition. Returns 0 if the next
   tick must run through pitx_tick_channel(). */
static uint64_t
pitx_fast_skip_count(const pitx_channel_t *c, uint64_t limit)
{
    if (limit <= 1 || c->bcd || !c->gate || c->state != PITX_COUNTING)
        return 0;

    const uint32_t ce = c->counting_element;
    if (ce < 2u || ce > 0x10000u)
        return 0;

    uint64_t safe = 0;
    switch (c->mode) {
        case 0u:
            /* Hits 0 after `ce` ticks. */
            safe = (uint64_t) (ce - 1u);
            break;
        case 2u:
            /* Hits 1 (OUT falls) after `ce - 1` ticks. */
            if (ce > 2u)
                safe = (uint64_t) (ce - 2u);
            break;
        case 3u:
            if ((c->count_register & 1u) && (ce & 1u))
                return 0; /* odd 8253 step (-1 or -3) */
            if (ce >= 4u)
                safe = (uint64_t) ((ce / 2u) - 1u);
            break;
        case 4u:
            /* Hits 0 (OUT strobe low) after `ce` ticks. */
            safe = (uint64_t) (ce - 1u);
            break;
        default:
            return 0;
    }

    return (safe < limit) ? safe : limit;
}

static void
pitx_fast_skip_apply(pitx_channel_t *c, uint64_t n)
{
    if (n == 0)
        return;

    if (c->mode == 3u)
        c->counting_element -= (uint32_t) (n * 2u);
    else
        c->counting_element -= (uint32_t) n;

    c->clocks += n;
    pitx_sync_latch(c);
}

/* Number of ticks until the next output transition of channel `c`, or 0 if
   unknown/inactive (caller should fall back to 1 or ignore). */
static uint64_t
pitx_ticks_to_edge(const pitx_channel_t *c)
{
    if (c->bcd || !c->gate)
        return 0;

    if (c->state == PITX_LOAD_NEXT || c->state == PITX_RELOAD_NEXT || c->state == PITX_STROBE_RECOVER)
        return 1;

    if (c->state != PITX_COUNTING)
        return 0;

    const uint32_t ce = c->counting_element;
    switch (c->mode) {
        case 0u:
            if (c->output)
                return 0; /* already high; stays high until reprogrammed */
            return (ce == 0u || ce == 0x10000u) ? 0x10000u : ce;
        case 2u:
            if (ce >= 2u && ce <= 0x10000u)
                return ce - 1u;
            return 1;
        case 3u:
            if ((c->count_register & 1u) && (ce & 1u))
                return 1;
            if (ce >= 2u && ce <= 0x10000u)
                return ce / 2u;
            return 1;
        case 4u:
            return (ce == 0u || ce == 0x10000u) ? 0x10000u : ce;
        default:
            return 1;
    }
}

/* Exact ticks for one falling edge of OUT2 when CH2 is in steady periodic
   Mode 2 or Mode 3 (binary, gate high, reload >= 2). Returns 0 if not in a
   simple periodic state. */
static uint32_t
pitx_c2_period_if_steady(const pitx_channel_t *c2)
{
    if (c2->bcd || !c2->gate || c2->state != PITX_COUNTING)
        return 0;

    const uint32_t reload = pitx_reload_val(c2);
    if (reload < 2u)
        return 0;

    if (c2->mode == 2u)
        return reload;
    if (c2->mode == 3u)
        return reload; /* One high half + one low half = reload clocks per falling edge. */

    return 0;
}

static void
pitx_advance_single_ch(pitx_device_t *pit, unsigned ch, uint64_t ticks,
                       uint8_t *prev_out, void (*on_rise)(void *), void *priv)
{
    pitx_channel_t *c = &pit->channel[ch];
    while (ticks > 0) {
        const uint64_t skip = pitx_fast_skip_count(c, ticks);
        if (skip > 0) {
            pitx_fast_skip_apply(c, skip);
            ticks -= skip;
            continue;
        }
        pitx_tick_channel(pit, ch);
        ticks--;
        const uint8_t out = c->output ? 1u : 0u;
        if (!(*prev_out) && out && on_rise)
            on_rise(priv);
        *prev_out = out;
    }
}

void
imfc_pit_advance_ticks(pitx_device_t *pit, uint8_t *c0_phase,
                       uint8_t *prev_out0, uint8_t *prev_out1, uint8_t *prev_out2,
                       uint64_t ticks_2mhz,
                       void (*on_out0_rise)(void *), void (*on_out1_rise)(void *),
                       void *priv)
{
    if (ticks_2mhz == 0)
        return;

    /* Counter 0 runs at 500 kHz = 2 MHz / 4. */
    const uint64_t total_c0 = (uint64_t) (*c0_phase) + ticks_2mhz;
    const uint64_t c0_ticks = total_c0 >> 2;
    *c0_phase               = (uint8_t) (total_c0 & 3u);
    if (c0_ticks > 0)
        pitx_advance_single_ch(pit, 0u, c0_ticks, prev_out0, on_out0_rise, priv);

    /* Counter 2 runs at 2 MHz; falling edge of OUT2 clocks Counter 1. */
    pitx_channel_t *c2 = &pit->channel[2];
    pitx_channel_t *c1 = &pit->channel[1];
    uint64_t        rem = ticks_2mhz;

    while (rem > 0) {
        /* If CH2 is at a steady periodic phase and CH1 can skip multiple
           clocks safely, jump whole CH2 periods in O(1). */
        const uint32_t period = pitx_c2_period_if_steady(c2);
        if (period >= 2u && rem >= period) {
            const uint64_t full_periods = rem / period;
            const uint64_t c1_skip      = pitx_fast_skip_count(c1, full_periods);
            if (c1_skip > 0) {
                pitx_fast_skip_apply(c1, c1_skip);
                c2->clocks += c1_skip * period;
                rem -= c1_skip * period;
                continue;
            }
            /* If CH1 is idle/waiting, fast-skip CH2 whole periods too. */
            if (c1->state == PITX_WAIT_COUNT || c1->state == PITX_WAIT_GATE ||
                c1->state == PITX_DONE || (c1->mode == 0u && c1->output)) {
                c2->clocks += full_periods * period;
                rem -= full_periods * period;
                continue;
            }
        }

        const uint64_t skip2 = pitx_fast_skip_count(c2, rem);
        if (skip2 > 0) {
            pitx_fast_skip_apply(c2, skip2);
            rem -= skip2;
            continue;
        }

        pitx_tick_channel(pit, 2u);
        rem--;
        const uint8_t out2 = c2->output ? 1u : 0u;
        if (*prev_out2 && !out2) {
            pitx_tick_channel(pit, 1u);
            const uint8_t out1 = c1->output ? 1u : 0u;
            if (!(*prev_out1) && out1 && on_out1_rise)
                on_out1_rise(priv);
            *prev_out1 = out1;
        }
        *prev_out2 = out2;
    }
}

/* ------------------------------------------------------------------ */
/* Interrupt & TCR/TSR helpers                                        */
/* ------------------------------------------------------------------ */

static int
imfc_tcs(const imfc_t *dev)
{
    return (dev->timer_a_q || dev->timer_b_q || dev->piu_pc.intr_a || dev->piu_pc.intr_b) ? 1 : 0;
}

static void
imfc_update_pc_irq(imfc_t *dev)
{
    const int active = ((dev->tcr & TCR_IBE) && (dev->tcr & TCR_TMSK) && imfc_tcs(dev)) ? 1 : 0;
    if (active != dev->pc_irq_asserted) {
        dev->pc_irq_asserted = active;
        if (active)
            picint(1 << dev->irq);
        else
            picintc(1 << dev->irq);
    }
}

static void
imfc_set_z80_irq(imfc_t *dev, int src, int level)
{
    const uint8_t bit = (uint8_t) (1u << src);
    if (level)
        dev->z80_irq_state |= bit;
    else
        dev->z80_irq_state &= (uint8_t) ~bit;

    if (dev->cpu != NULL)
        z80_cpu_set_irq(dev->cpu, dev->z80_irq_state != 0);
}

static void
imfc_on_out0_rise(void *priv)
{
    imfc_t *dev = (imfc_t *) priv;
    if (dev->tcr & TCR_TAE) {
        dev->timer_a_q = 1;
        imfc_update_pc_irq(dev);
    }
}

static void
imfc_on_out1_rise(void *priv)
{
    imfc_t *dev = (imfc_t *) priv;
    if (dev->tcr & TCR_TBE) {
        dev->timer_b_q = 1;
        imfc_update_pc_irq(dev);
    }
}

static void
imfc_pit_sync(imfc_t *dev)
{
    const uint64_t now     = tsc;
    const uint64_t elapsed = now - dev->pit_tsc;
    dev->pit_tsc           = now;
    if (!elapsed)
        return;

    dev->pit_ticks_frac += (double) elapsed * 4294967296.0 * (IMFC_PIT_FAST_HZ / 1000000.0) / (double) TIMER_USEC;
    if (dev->pit_ticks_frac >= 1.0) {
        const uint64_t ticks = (uint64_t) dev->pit_ticks_frac;
        dev->pit_ticks_frac -= (double) ticks;
        imfc_pit_advance_ticks(&dev->pit, &dev->pit_c0_phase,
                               &dev->prev_out0, &dev->prev_out1, &dev->prev_out2,
                               ticks, imfc_on_out0_rise, imfc_on_out1_rise, dev);
    }
}

static void
imfc_pit_schedule(imfc_t *dev)
{
    uint64_t best = 0;

    if (dev->tcr & TCR_TAE) {
        const uint64_t c0_edge = pitx_ticks_to_edge(&dev->pit.channel[0]);
        if (c0_edge > 0) {
            const uint64_t t2 = (c0_edge * 4u) - (uint64_t) dev->pit_c0_phase;
            if (best == 0 || t2 < best)
                best = t2;
        }
    }

    if (dev->tcr & TCR_TBE) {
        const pitx_channel_t *c2 = &dev->pit.channel[2];
        const pitx_channel_t *c1 = &dev->pit.channel[1];
        const uint64_t        c1_edge = pitx_ticks_to_edge(c1);
        const uint32_t        c2_per  = pitx_c2_period_if_steady(c2);
        if (c1_edge > 0 && c2_per > 0) {
            /* Approximate to the next CH2 edge first, or full periods if CH1
               has > 1 tick left; over-scheduling is never harmful as
               imfc_pit_sync advances exact ticks. */
            const uint64_t c2_edge = pitx_ticks_to_edge(c2);
            uint64_t       t2      = c2_edge;
            if (c1_edge > 1u && c2_per >= 2u) {
                const uint64_t est = (c1_edge - 1u) * (uint64_t) c2_per;
                if (est > t2)
                    t2 = est;
            }
            if (t2 > 0 && (best == 0 || t2 < best))
                best = t2;
        } else if (c1_edge > 0 && c2->state == PITX_COUNTING && c2->gate) {
            const uint64_t c2_edge = pitx_ticks_to_edge(c2);
            if (c2_edge > 0 && (best == 0 || c2_edge < best))
                best = c2_edge;
        }
    }

    if (best > 0) {
        double us = (double) best * (1000000.0 / IMFC_PIT_FAST_HZ);
        if (us < 0.5)
            us = 0.5;
        timer_on_auto(&dev->pit_timer, us);
    } else {
        timer_disable(&dev->pit_timer);
    }
}

static void
imfc_pit_timer_cb(void *priv)
{
    imfc_t *dev = (imfc_t *) priv;
    imfc_pit_sync(dev);
    imfc_pit_schedule(dev);
}

/* ------------------------------------------------------------------ */
/* Z80 clock synchronization                                          */
/* ------------------------------------------------------------------ */

static void
imfc_z80_sync(imfc_t *dev)
{
    if (dev->cpu == NULL || dev->z80_in_sync)
        return;

    const uint64_t now     = tsc;
    const uint64_t elapsed = now - dev->z80_tsc;
    dev->z80_tsc           = now;
    if (!elapsed)
        return;

    dev->z80_cycles += (double) elapsed * 4294967296.0 * (IMFC_Z80_CLOCK / 1000000.0) / (double) TIMER_USEC;
    if (dev->z80_cycles >= 1.0) {
        dev->z80_in_sync = 1;
        const int run    = (int) dev->z80_cycles;
        dev->z80_cycles -= (double) z80_cpu_execute(dev->cpu, run);
        dev->z80_in_sync = 0;
    }
}

static void
imfc_z80_sync_io(imfc_t *dev)
{
    sub_cycles(isa_cycles * 8);
#ifdef USE_DYNAREC
    if (cpu_use_dynarec)
        update_tsc();
#endif
    imfc_z80_sync(dev);
    imfc_pit_sync(dev);
}

static void
imfc_z80_timer_cb(void *priv)
{
    imfc_t *dev = (imfc_t *) priv;
    imfc_z80_sync(dev);
    timer_advance_u64(&dev->z80_timer, (uint64_t) (IMFC_Z80_SYNC_US * TIMER_USEC));
}

/* ------------------------------------------------------------------ */
/* Cross-wired PIU_PC <-> PIU_IMF callbacks                           */
/* ------------------------------------------------------------------ */

static uint8_t
imfc_piu_pc_in_cb(void *opaque, unsigned port)
{
    const imfc_t *dev = (const imfc_t *) opaque;
    if (port == 0)
        return dev->piu_imf.latch[0];
    if (port == 2) {
        return (uint8_t) (((dev->imf_port_c & 0x20u) ? 0x80u : 0u) |
                          ((dev->imf_port_c & 0x10u) ? 0x40u : 0u));
    }
    return 0xffu;
}

static void
imfc_piu_pc_out_cb(void *opaque, unsigned port, uint8_t value)
{
    imfc_t *dev = (imfc_t *) opaque;
    if (dev->in_reset || port != 2)
        return;

    const uint8_t prev = dev->pc_port_c;
    dev->pc_port_c     = value;

    /* PC Port B /OBF (PC1) -> Z80 Port B /STB (PC2) */
    if ((value ^ prev) & 0x02u)
        pc98_ppi8255_strobe_b(&dev->piu_imf, (value & 0x02u) != 0);

    /* PC Port A IBF (PC5) -> Z80 Port A /ACK (PC6, inverted) */
    if ((value ^ prev) & 0x20u)
        pc98_ppi8255_ack_a(&dev->piu_imf, (value & 0x20u) == 0);
}

static void
imfc_piu_pc_intr_cb(void *opaque, UNUSED(unsigned group), UNUSED(int level))
{
    imfc_t *dev = (imfc_t *) opaque;
    if (!dev->in_reset)
        imfc_update_pc_irq(dev);
}

static uint8_t
imfc_piu_imf_in_cb(void *opaque, unsigned port)
{
    const imfc_t *dev = (const imfc_t *) opaque;
    if (port == 1)
        return dev->piu_pc.latch[1];
    return 0xffu;
}

static void
imfc_piu_imf_out_cb(void *opaque, unsigned port, uint8_t value)
{
    imfc_t *dev = (imfc_t *) opaque;
    if (dev->in_reset || port != 2)
        return;

    const uint8_t prev = dev->imf_port_c;
    dev->imf_port_c    = value;

    /* Z80 Port A /OBF (PC7) -> PC Port A /STB (PC4) */
    if ((value ^ prev) & 0x80u)
        pc98_ppi8255_strobe_a(&dev->piu_pc, (value & 0x80u) != 0);

    /* Z80 Port B IBF (PC1) -> PC Port B /ACK (PC2, inverted) */
    if ((value ^ prev) & 0x02u)
        pc98_ppi8255_ack_b(&dev->piu_pc, (value & 0x02u) == 0);
}

static void
imfc_piu_imf_intr_cb(void *opaque, unsigned group, int level)
{
    imfc_t *dev = (imfc_t *) opaque;
    if (dev->in_reset)
        return;
    imfc_set_z80_irq(dev, group ? Z80_IRQ_RXRDY : Z80_IRQ_TXRDY, level);
}

/* ------------------------------------------------------------------ */
/* YM2164 & uPD71051 callbacks                                        */
/* ------------------------------------------------------------------ */

static void
imfc_ym_irq_cb(void *priv, int level)
{
    imfc_t *dev = (imfc_t *) priv;
    imfc_set_z80_irq(dev, Z80_IRQ_YM, level);
}

static void
imfc_midi_rxrdy_cb(void *opaque, int level)
{
    imfc_t *dev = (imfc_t *) opaque;
    /* Only RxRDY is wired to Z80 INT; TxRDY must NOT be connected. */
    imfc_set_z80_irq(dev, Z80_IRQ_MIDI_RXRDY, level);
}

static void
imfc_midi_tx_byte(void *priv, uint8_t val)
{
    imfc_t *dev = (imfc_t *) priv;
    midi_stream_write(&dev->midi_tx_stream, val);
}

static void
imfc_midi_rx_tick(void *priv)
{
    imfc_t *dev = (imfc_t *) priv;
    if (dev->midi_rx_used > 0) {
        const uint8_t b = dev->midi_rx_queue[dev->midi_rx_r];
        dev->midi_rx_r  = (dev->midi_rx_r + 1u) & (IMFC_MIDI_RX_SIZE - 1u);
        dev->midi_rx_used--;
        i8251_receive(dev->usart, b, 0, 0);
        imfc_z80_sync(dev);
    }
    if (dev->midi_rx_used > 0)
        timer_advance_u64(&dev->midi_rx_timer, MIDI_BYTE_US * TIMER_USEC);
    else
        timer_disable(&dev->midi_rx_timer);
}

static void
imfc_midi_rx_arm(imfc_t *dev)
{
    if (!timer_is_enabled(&dev->midi_rx_timer))
        timer_set_delay_u64(&dev->midi_rx_timer, MIDI_BYTE_US * TIMER_USEC);
}

static void
imfc_input_msg(void *priv, uint8_t *msg, uint32_t len)
{
    imfc_t *dev = (imfc_t *) priv;
    if (dev->midi_rx_sysex || len == 0 || (IMFC_MIDI_RX_SIZE - dev->midi_rx_used) < len)
        return;

    for (uint32_t i = 0; i < len; i++) {
        dev->midi_rx_queue[dev->midi_rx_w] = msg[i];
        dev->midi_rx_w                     = (dev->midi_rx_w + 1u) & (IMFC_MIDI_RX_SIZE - 1u);
        dev->midi_rx_used++;
    }
    imfc_midi_rx_arm(dev);
}

static int
imfc_input_sysex(void *priv, uint8_t *buffer, uint32_t len, int abort)
{
    imfc_t *dev = (imfc_t *) priv;
    if (abort) {
        dev->midi_rx_sysex = 0;
        return 0;
    }
    uint32_t i;
    for (i = 0; i < len; i++) {
        if (dev->midi_rx_used >= IMFC_MIDI_RX_SIZE) {
            dev->midi_rx_sysex = 1;
            imfc_midi_rx_arm(dev);
            return (int) (len - i);
        }
        dev->midi_rx_queue[dev->midi_rx_w] = buffer[i];
        dev->midi_rx_w                     = (dev->midi_rx_w + 1u) & (IMFC_MIDI_RX_SIZE - 1u);
        dev->midi_rx_used++;
    }
    dev->midi_rx_sysex = 0;
    if (dev->midi_rx_used > 0)
        imfc_midi_rx_arm(dev);
    return 0;
}

static int
imfc_input_remain(void *priv)
{
    const imfc_t *dev = (const imfc_t *) priv;
    return (int) (IMFC_MIDI_RX_SIZE - dev->midi_rx_used);
}

/* ------------------------------------------------------------------ */
/* Z80 bus callbacks                                                  */
/* ------------------------------------------------------------------ */

static uint8_t
imfc_z80_read_mem(void *priv, uint16_t addr)
{
    const imfc_t *dev = (const imfc_t *) priv;
    if (addr < IMFC_ROM_SIZE)
        return dev->rom[addr];
    return dev->ram[addr - IMFC_ROM_SIZE];
}

static void
imfc_z80_write_mem(void *priv, uint16_t addr, uint8_t val)
{
    imfc_t *dev = (imfc_t *) priv;
    if (addr >= IMFC_ROM_SIZE)
        dev->ram[addr - IMFC_ROM_SIZE] = val;
}

static uint8_t
imfc_z80_read_io(void *priv, uint16_t port)
{
    imfc_t *dev = (imfc_t *) priv;
    switch (port & 0xffu) {
        case 0x01:
            return imfc_opp_read(dev->opp, 1u);
        case 0x10:
            return i8251_read_ctl(dev->usart, 0);
        case 0x11:
            return i8251_read_ctl(dev->usart, 1);
        case 0x20:
        case 0x21:
        case 0x22:
        case 0x23:
            return pc98_ppi8255_read(&dev->piu_imf, port & 3u);
        default:
            return 0xffu;
    }
}

static void
imfc_z80_write_io(void *priv, uint16_t port, uint8_t val)
{
    imfc_t *dev = (imfc_t *) priv;
    switch (port & 0xffu) {
        case 0x00:
            imfc_opp_write(dev->opp, 0u, val);
            break;
        case 0x01:
            imfc_opp_write(dev->opp, 1u, val);
            break;
        case 0x10:
            i8251_write_ctl(dev->usart, 0, val);
            break;
        case 0x11:
            i8251_write_ctl(dev->usart, 1, val);
            break;
        case 0x20:
        case 0x21:
        case 0x22:
        case 0x23:
            pc98_ppi8255_write(&dev->piu_imf, port & 3u, val);
            break;
        default:
            break;
    }
}

static uint8_t
imfc_z80_int_ack(UNUSED(void *priv))
{
    return 0xffu;
}

/* ------------------------------------------------------------------ */
/* Host ISA I/O handlers                                              */
/* ------------------------------------------------------------------ */

static uint8_t
imfc_read(uint16_t port, void *priv)
{
    imfc_t        *dev = (imfc_t *) priv;
    const uint16_t off = port & 0x0fu;

    imfc_z80_sync_io(dev);

    switch (off) {
        case 0x0:
        case 0x1:
        case 0x2:
        case 0x3:
            return pc98_ppi8255_read(&dev->piu_pc, off);
        case 0x4:
        case 0x5:
        case 0x6:
            return pitx_data_read(&dev->pit, off - 4u);
        case 0xc:
        case 0xd:
        case 0xe:
        case 0xf:
            return (uint8_t) ((dev->timer_a_q ? TSR_TAS : 0u) |
                              (dev->timer_b_q ? TSR_TBS : 0u) |
                              (imfc_tcs(dev) ? TSR_TCS : 0u));
        default:
            return 0xffu;
    }
}

static void
imfc_write(uint16_t port, uint8_t val, void *priv)
{
    imfc_t        *dev = (imfc_t *) priv;
    const uint16_t off = port & 0x0fu;

    imfc_z80_sync_io(dev);

    switch (off) {
        case 0x0:
        case 0x1:
        case 0x2:
        case 0x3:
            pc98_ppi8255_write(&dev->piu_pc, off, val);
            break;
        case 0x4:
        case 0x5:
        case 0x6:
            pitx_data_write(&dev->pit, off - 4u, val);
            imfc_pit_schedule(dev);
            break;
        case 0x7:
            pitx_control_write(&dev->pit, val);
            dev->prev_out0 = pitx_get_output(&dev->pit, 0u) ? 1u : 0u;
            dev->prev_out1 = pitx_get_output(&dev->pit, 1u) ? 1u : 0u;
            dev->prev_out2 = pitx_get_output(&dev->pit, 2u) ? 1u : 0u;
            imfc_pit_schedule(dev);
            break;
        case 0x8:
        case 0x9:
        case 0xa:
        case 0xb:
            dev->tcr = val;
            if (!(val & TCR_TAC))
                dev->timer_a_q = 0;
            if (!(val & TCR_TBC))
                dev->timer_b_q = 0;
            /* TCR.EXT8 drives uPD71051 active-low /DSR. */
            i8251_set_dsr(dev->usart, !(val & TCR_EXT8));
            imfc_update_pc_irq(dev);
            imfc_pit_schedule(dev);
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Audio mixer callback                                               */
/* ------------------------------------------------------------------ */

static void
imfc_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    imfc_t *dev = (imfc_t *) priv;
    imfc_z80_sync(dev);
    imfc_opp_generate(dev->opp, buffer, len);
}

/* ------------------------------------------------------------------ */
/* Device lifecycle                                                   */
/* ------------------------------------------------------------------ */

static int
imfc_load_rom(uint8_t *dst)
{
    static const char *const paths[] = { IMFC_ROM_PATH, IMFC_ROM_PATH_ALT };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        FILE *fp = rom_fopen(paths[i], "rb");
        if (fp == NULL)
            continue;
        const size_t n = fread(dst, 1, IMFC_ROM_SIZE, fp);
        int extra = fgetc(fp);
        fclose(fp);
        if (n == IMFC_ROM_SIZE && extra == EOF)
            return 1;
        pclog("IMFC: invalid ROM size in '%s' (%u bytes, expected %u)\n",
              paths[i], (unsigned) n, (unsigned) IMFC_ROM_SIZE);
    }
    return 0;
}

static int
imfc_available(void)
{
    return rom_present(IMFC_ROM_PATH) || rom_present(IMFC_ROM_PATH_ALT);
}

static void
imfc_reset(void *priv)
{
    imfc_t *dev = (imfc_t *) priv;

    dev->in_reset = 1;
    timer_disable(&dev->pit_timer);
    timer_disable(&dev->midi_rx_timer);

    dev->tcr       = 0;
    dev->timer_a_q = 0;
    dev->timer_b_q = 0;
    dev->pc_irq_asserted = 0;
    picintc(1 << dev->irq);

    dev->z80_irq_state = 0;
    z80_cpu_reset(dev->cpu);
    imfc_opp_reset(dev->opp);

    pitx_reset(&dev->pit, PITX_8253);
    pitx_set_gate(&dev->pit, 0u, true);
    pitx_set_gate(&dev->pit, 1u, true);
    pitx_set_gate(&dev->pit, 2u, true);
    dev->prev_out0      = 0;
    dev->prev_out1      = 0;
    dev->prev_out2      = 0;
    dev->pit_c0_phase   = 0;
    dev->pit_ticks_frac = 0.0;
    dev->pit_tsc        = tsc;

    i8251_reset_chip(dev->usart);
    i8251_set_clock(dev->usart, IMFC_USART_CLOCK);
    i8251_set_dsr(dev->usart, 1); /* TCR.EXT8 = 0 -> /DSR asserted -> status bit 7 = 1 */

    pc98_ppi8255_reset(&dev->piu_pc);
    pc98_ppi8255_reset(&dev->piu_imf);
    dev->pc_port_c  = 0x02u;
    dev->imf_port_c = 0x80u;

    dev->midi_rx_r     = 0;
    dev->midi_rx_w     = 0;
    dev->midi_rx_used  = 0;
    dev->midi_rx_sysex = 0;
    memset(&dev->midi_tx_stream, 0, sizeof(dev->midi_tx_stream));

    dev->z80_tsc    = tsc;
    dev->z80_cycles = 0.0;
    dev->in_reset   = 0;
}

static void *
imfc_init(const device_t *info)
{
    (void) info;

    imfc_t *dev = (imfc_t *) calloc(1, sizeof(imfc_t));
    if (dev == NULL)
        return NULL;

    if (!imfc_load_rom(dev->rom)) {
        pclog("IMFC: firmware ROM not found (%s)\n", IMFC_ROM_PATH);
        free(dev);
        return NULL;
    }

    dev->base          = device_get_config_hex16("base");
    dev->irq           = device_get_config_int("irq");
    dev->receive_input = device_get_config_int("receive_input");

    const z80_callbacks_t z80_cb = {
        .read_mem  = imfc_z80_read_mem,
        .write_mem = imfc_z80_write_mem,
        .read_io   = imfc_z80_read_io,
        .write_io  = imfc_z80_write_io,
        .int_ack   = imfc_z80_int_ack,
        .priv      = dev
    };
    dev->cpu = z80_cpu_create(&z80_cb);
    dev->opp = imfc_opp_create(IMFC_YM_CLOCK, imfc_ym_irq_cb, dev);
    dev->usart = i8251_create();

    if (dev->cpu == NULL || dev->opp == NULL || dev->usart == NULL) {
        pclog("IMFC: failed to initialize device cores\n");
        z80_cpu_destroy(dev->cpu);
        imfc_opp_destroy(dev->opp);
        i8251_destroy(dev->usart);
        free(dev);
        return NULL;
    }

    pc98_ppi8255_init(&dev->piu_pc, dev, imfc_piu_pc_in_cb, imfc_piu_pc_out_cb, imfc_piu_pc_intr_cb);
    pc98_ppi8255_init(&dev->piu_imf, dev, imfc_piu_imf_in_cb, imfc_piu_imf_out_cb, imfc_piu_imf_intr_cb);

    dev->midi_be.write_byte = imfc_midi_tx_byte;
    dev->midi_be.priv       = dev;
    serial_endpoint_t *ep   = i8251_endpoint(dev->usart);
    if (ep != NULL)
        ep->be = &dev->midi_be;
    i8251_set_status_callbacks(dev->usart, dev, imfc_midi_rxrdy_cb, NULL, NULL);

    timer_add(&dev->z80_timer, imfc_z80_timer_cb, dev, 0);
    timer_add(&dev->pit_timer, imfc_pit_timer_cb, dev, 0);
    timer_add(&dev->midi_rx_timer, imfc_midi_rx_tick, dev, 0);

    imfc_reset(dev);

    dev->snd_src = sound_source_add_stream(I_NORMAL, imfc_get_buffer, dev);
    if (dev->snd_src != NULL)
        imfc_opp_set_clock(dev->opp, sound_source_get_pos_ptr(dev->snd_src));

    if (dev->receive_input)
        midi_in_handler(1, imfc_input_msg, imfc_input_sysex, imfc_input_remain, dev);

    io_sethandler(dev->base, 0x10,
                  imfc_read, NULL, NULL,
                  imfc_write, NULL, NULL,
                  dev);

    timer_set_delay_u64(&dev->z80_timer, (uint64_t) (IMFC_Z80_SYNC_US * TIMER_USEC));

    return dev;
}

static void
imfc_close(void *priv)
{
    imfc_t *dev = (imfc_t *) priv;
    if (dev == NULL)
        return;

    timer_disable(&dev->z80_timer);
    timer_disable(&dev->pit_timer);
    timer_disable(&dev->midi_rx_timer);

    if (dev->receive_input)
        midi_in_handler(0, imfc_input_msg, imfc_input_sysex, imfc_input_remain, dev);

    io_removehandler(dev->base, 0x10,
                     imfc_read, NULL, NULL,
                     imfc_write, NULL, NULL,
                     dev);

    if (dev->snd_src != NULL) {
        sound_source_remove(dev->snd_src);
        dev->snd_src = NULL;
    }

    if (dev->pc_irq_asserted) {
        picintc(1 << dev->irq);
        dev->pc_irq_asserted = 0;
    }

    z80_cpu_destroy(dev->cpu);
    imfc_opp_destroy(dev->opp);
    i8251_destroy(dev->usart);
    free(dev);
}

static const device_config_t imfc_config[] = {
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x2A20,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0x2A00", .value = 0x2A00 },
            { .description = "0x2A10", .value = 0x2A10 },
            { .description = "0x2A20", .value = 0x2A20 },
            { .description = "0x2A30", .value = 0x2A30 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 3,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 2", .value = 2 },
            { .description = "IRQ 3", .value = 3 },
            { .description = "IRQ 4", .value = 4 },
            { .description = "IRQ 5", .value = 5 },
            { .description = "IRQ 6", .value = 6 },
            { .description = "IRQ 7", .value = 7 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "receive_input",
        .description    = "Receive MIDI input",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t imfc_device = {
    .name          = "IBM Music Feature Card",
    .internal_name = "imfc",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = imfc_init,
    .close         = imfc_close,
    .reset         = imfc_reset,
    .available     = imfc_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = imfc_config
};
