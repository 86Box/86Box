/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Portable Intel 8031/8052 microcontroller core, a C
 *          rewrite of the MAME MCS-51 core.
 *
 * License: BSD-3-Clause
 * Copyright holders (MAME): Steve Ellenoff, Manuel Abadia, Couriersud
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "mcs51.h"

#define BIT(v, b) (((v) >> (b)) & 1)

/* Interrupt vectors. */
#define V_IE0  0x003
#define V_TF0  0x00b
#define V_IE1  0x013
#define V_TF1  0x01b
#define V_RITI 0x023

/* PSW bits. */
#define PSW_CY 7
#define PSW_AC 6
#define PSW_OV 2

/* IE bits. */
#define IE_A 7

/* TCON bits. */
#define TCON_TF1 7
#define TCON_TR1 6
#define TCON_TF0 5
#define TCON_TR0 4
#define TCON_IE1 3
#define TCON_IT1 2
#define TCON_IE0 1
#define TCON_IT0 0

/* SCON bits. */
#define SCON_SM0 7
#define SCON_SM1 6
#define SCON_SM2 5
#define SCON_REN 4
#define SCON_TB8 3
#define SCON_RB8 2
#define SCON_TI  1
#define SCON_RI  0

/* TMOD bits. */
#define TMOD_GATE1 7
#define TMOD_CT1   6
#define TMOD_M1_1  5
#define TMOD_M1_0  4
#define TMOD_GATE0 3
#define TMOD_CT0   2
#define TMOD_M0_1  1
#define TMOD_M0_0  0

/* PCON bits. */
#define PCON_SMOD 7
#define PCON_IDL  0

/* Serial port bit states. */
enum {
    SIO_IDLE,
    SIO_START_LE,
    SIO_START,
    SIO_DATA0,
    SIO_DATA1,
    SIO_DATA2,
    SIO_DATA3,
    SIO_DATA4,
    SIO_DATA5,
    SIO_DATA6,
    SIO_DATA7,
    SIO_DATA8,
    SIO_STOP
};

struct mcs51_t {
    mcs51_callbacks_t cb;

    uint16_t ppc;
    uint16_t pc;
    uint8_t  rwm; /* Read-modify-write: port reads return the latch. */
    int      inst_cycles;
    uint32_t last_line_state;
    int      t0_cnt;
    int      t1_cnt;
    int      cur_irq_prio;
    uint8_t  irq_active;
    uint8_t  irq_prio[8];
    uint16_t irq_delayed;
    uint8_t  forced_inputs[4];
    uint8_t  last_op;
    uint8_t  last_bit;
    int      icount;

    struct {
        uint8_t data_out;
        uint8_t data_in;
        uint8_t txbit;
        uint8_t txd;
        uint8_t rxbit;
        uint8_t rxb8;
        int     smod_div;
        int     rx_clk;
        int     tx_clk;
    } uart;

    uint16_t dptr;
    uint8_t  acc, psw, b, sp, pcon, tcon, tmod, scon, sbuf, ie, ip;
    uint8_t  p0, p1, p2, p3;
    uint8_t  tl0, tl1, th0, th1;
    uint8_t  is_8052;
    uint8_t  t2con;
    uint16_t t2, rcap2;
    uint8_t  iram[256];
};

static const uint8_t mcs51_cycles[256] = {
    1, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 2, 4, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 1, 2, 4, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    2, 2, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 1, 1, 1, 2, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2,
    2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1
};

/* Even parity of each byte value (PSW.P). */
static uint8_t parity_value[256];

static void
parity_init(void)
{
    static int done = 0;

    if (done)
        return;

    for (int i = 0; i < 256; i++) {
        int v = i;
        v ^= v >> 4;
        v ^= v >> 2;
        v ^= v >> 1;
        parity_value[i] = v & 1;
    }
    done = 1;
}

/* ------------------------------------------------------------------------- */
/* Flag helpers                                                              */
/* ------------------------------------------------------------------------- */

static inline void
set_bit(uint8_t *reg, int bit, int state)
{
    if (state)
        *reg |= (uint8_t) (1u << bit);
    else
        *reg &= (uint8_t) ~(1u << bit);
}

#define SET_CY(c, s)  set_bit(&(c)->psw, PSW_CY, (s))
#define SET_AC(c, s)  set_bit(&(c)->psw, PSW_AC, (s))
#define SET_OV(c, s)  set_bit(&(c)->psw, PSW_OV, (s))
#define SET_TF1(c, s) set_bit(&(c)->tcon, TCON_TF1, (s))
#define SET_TF0(c, s) set_bit(&(c)->tcon, TCON_TF0, (s))
#define SET_IE1(c, s) set_bit(&(c)->tcon, TCON_IE1, (s))
#define SET_IE0(c, s) set_bit(&(c)->tcon, TCON_IE0, (s))
#define SET_RB8(c, s) set_bit(&(c)->scon, SCON_RB8, (s))
#define SET_TI(c, s)  set_bit(&(c)->scon, SCON_TI, (s))
#define SET_RI(c, s)  set_bit(&(c)->scon, SCON_RI, (s))

#define CY(c) BIT((c)->psw, PSW_CY)

/* ------------------------------------------------------------------------- */
/* Bus access                                                                */
/* ------------------------------------------------------------------------- */

static inline uint8_t
prog_r(const mcs51_t *c, uint16_t addr)
{
    return c->cb.read_code ? c->cb.read_code(c->cb.priv, addr) : 0xff;
}

static inline uint8_t
fetch(mcs51_t *c)
{
    return prog_r(c, c->pc++);
}

static inline uint8_t
xdata_r(const mcs51_t *c, uint16_t addr)
{
    return c->cb.read_xdata ? c->cb.read_xdata(c->cb.priv, addr) : 0xff;
}

static inline void
xdata_w(const mcs51_t *c, uint16_t addr, uint8_t val)
{
    if (c->cb.write_xdata)
        c->cb.write_xdata(c->cb.priv, addr, val);
}

static inline uint8_t
port_in(const mcs51_t *c, int port)
{
    return c->cb.read_port ? c->cb.read_port(c->cb.priv, port) : 0xff;
}

static inline void
port_out(const mcs51_t *c, int port, uint8_t val)
{
    if (c->cb.write_port)
        c->cb.write_port(c->cb.priv, port, val);
}

/* Upper indirect RAM is distinct from the SFRs on an 8052. */
static inline uint8_t
iram_r(const mcs51_t *c, uint8_t addr)
{
    return c->iram[addr & (c->is_8052 ? 0xff : 0x7f)];
}

static inline void
iram_w(mcs51_t *c, uint8_t addr, uint8_t val)
{
    c->iram[addr & (c->is_8052 ? 0xff : 0x7f)] = val;
}

static inline uint8_t
r_reg(const mcs51_t *c, uint8_t r)
{
    return c->iram[r | (c->psw & 0x18)];
}

static inline void
set_reg(mcs51_t *c, uint8_t r, uint8_t v)
{
    c->iram[r | (c->psw & 0x18)] = v;
}

static inline void
acc_w(mcs51_t *c, uint8_t val)
{
    c->acc = val;
    c->psw = (c->psw & 0xfe) | parity_value[val];
}

static void
update_irq_prio(mcs51_t *c)
{
    for (int i = 0; i < 8; i++)
        c->irq_prio[i] = (c->ip >> i) & 1;
}

static uint8_t
sfr_r(mcs51_t *c, uint8_t r)
{
    switch (r) {
        case 0x80:
            return c->rwm ? c->p0 : ((c->p0 | c->forced_inputs[0]) & port_in(c, 0));
        case 0x81:
            return c->sp;
        case 0x82:
            return c->dptr & 0xff;
        case 0x83:
            return (c->dptr >> 8) & 0xff;
        case 0x87:
            return c->pcon;
        case 0x88:
            return c->tcon;
        case 0x89:
            return c->tmod;
        case 0x8a:
            return c->tl0;
        case 0x8b:
            return c->tl1;
        case 0x8c:
            return c->th0;
        case 0x8d:
            return c->th1;
        case 0x90:
            return c->rwm ? c->p1 : ((c->p1 | c->forced_inputs[1]) & port_in(c, 1));
        case 0x98:
            return c->scon;
        case 0x99:
            return c->sbuf;
        case 0xa0:
            return c->rwm ? c->p2 : ((c->p2 | c->forced_inputs[2]) & port_in(c, 2));
        case 0xa8:
            return c->ie;
        case 0xb0:
            if (c->rwm)
                return c->p3;
            return (c->p3 | c->forced_inputs[3]) & port_in(c, 3)
                & ~(BIT(c->last_line_state, MCS51_INT0_LINE) ? 0x04 : 0)
                & ~(BIT(c->last_line_state, MCS51_INT1_LINE) ? 0x08 : 0)
                & ~(BIT(c->last_line_state, MCS51_T0_LINE) ? 0x10 : 0)
                & ~(BIT(c->last_line_state, MCS51_T1_LINE) ? 0x20 : 0);
        case 0xb8:
            return c->ip;
        case 0xc8:
            return c->is_8052 ? c->t2con : 0xff;
        case 0xca:
        case 0xcb:
            return c->is_8052 ? (c->rcap2 >> ((r & 1) * 8)) : 0xff;
        case 0xcc:
        case 0xcd:
            return c->is_8052 ? (c->t2 >> ((r & 1) * 8)) : 0xff;
        case 0xd0:
            return c->psw;
        case 0xe0:
            return c->acc;
        case 0xf0:
            return c->b;
        default:
            return 0xff;
    }
}

static void
sfr_w(mcs51_t *c, uint8_t r, uint8_t val)
{
    switch (r) {
        case 0x80:
            c->p0 = val;
            port_out(c, 0, c->p0);
            break;
        case 0x81:
            c->sp = val;
            break;
        case 0x82:
            c->dptr = (c->dptr & 0xff00) | val;
            break;
        case 0x83:
            c->dptr = (c->dptr & 0x00ff) | (val << 8);
            break;
        case 0x87:
            c->pcon = val;
            break;
        case 0x88:
            c->tcon = val;
            break;
        case 0x89:
            c->tmod = val;
            break;
        case 0x8a:
            c->tl0 = val;
            break;
        case 0x8b:
            c->tl1 = val;
            break;
        case 0x8c:
            c->th0 = val;
            break;
        case 0x8d:
            c->th1 = val;
            break;
        case 0x90:
            c->p1 = val;
            port_out(c, 1, c->p1);
            break;
        case 0x98:
            c->scon = val;
            if ((c->scon & 0xc0) == 0)
                c->uart.rxbit = SIO_IDLE;
            break;
        case 0x99:
            c->uart.data_out = val;
            c->uart.txbit    = SIO_START;
            break;
        case 0xa0:
            c->p2 = val;
            port_out(c, 2, c->p2);
            break;
        case 0xa8:
            c->ie          = val;
            c->irq_delayed = 0xffff;
            break;
        case 0xb0:
            c->p3 = val;
            port_out(c, 3, c->uart.txd ? c->p3 : (c->p3 & ~0x02));
            break;
        case 0xb8:
            c->ip = val;
            update_irq_prio(c);
            c->irq_delayed = 0xffff;
            break;
        case 0xd0:
            c->psw = val;
            break;
        case 0xc8:
            if (c->is_8052)
                c->t2con = val;
            break;
        case 0xca:
        case 0xcb:
            if (c->is_8052)
                c->rcap2 = (c->rcap2 & ~(0xff << ((r & 1) * 8))) | (val << ((r & 1) * 8));
            break;
        case 0xcc:
        case 0xcd:
            if (c->is_8052)
                c->t2 = (c->t2 & ~(0xff << ((r & 1) * 8))) | (val << ((r & 1) * 8));
            break;
        case 0xe0:
            acc_w(c, val);
            break;
        case 0xf0:
            c->b = val;
            break;
        default:
            break;
    }
}

static inline uint8_t
read_direct(mcs51_t *c, uint8_t r)
{
    return (r < 0x80) ? iram_r(c, r) : sfr_r(c, r);
}

static inline void
write_direct(mcs51_t *c, uint8_t r, uint8_t val)
{
    if (r < 0x80)
        iram_w(c, r, val);
    else
        sfr_w(c, r, val);
}

/* Bit addresses 00-7F map to IRAM 20-2F, 80-FF to the bit-addressable SFRs. */
static inline uint8_t
bit_word(uint8_t offset)
{
    return (offset < 0x80) ? (((offset & 0x78) >> 3) + 0x20) : ((offset & 0x78) + 0x80);
}

static uint8_t
bit_address_r(mcs51_t *c, uint8_t offset)
{
    const uint8_t word = bit_word(offset);
    const int     pos  = offset & 7;

    c->last_bit = offset;

    if (offset < 0x80)
        return (iram_r(c, word) >> pos) & 1;
    return (sfr_r(c, word) >> pos) & 1;
}

static void
bit_address_w(mcs51_t *c, uint8_t offset, uint8_t bit)
{
    const uint8_t word = bit_word(offset);
    const int     pos  = offset & 7;
    const uint8_t mask = (uint8_t) ~(1u << pos);
    const uint8_t set  = (uint8_t) ((bit & 1) << pos);

    if (offset < 0x80)
        iram_w(c, word, (iram_r(c, word) & mask) | set);
    else
        sfr_w(c, word, (sfr_r(c, word) & mask) | set);
}

/* MOVX @Ri uses P2 as the high address byte. */
static inline uint16_t
external_ram_iaddr_8(const mcs51_t *c, uint8_t offset)
{
    return offset | (c->p2 << 8);
}

/* ------------------------------------------------------------------------- */
/* Stack                                                                     */
/* ------------------------------------------------------------------------- */

static inline void
push_pc(mcs51_t *c)
{
    iram_w(c, ++c->sp, c->pc & 0xff);
    iram_w(c, ++c->sp, c->pc >> 8);
}

static inline void
pop_pc(mcs51_t *c)
{
    c->pc = iram_r(c, c->sp--) << 8;
    c->pc |= iram_r(c, c->sp--);
}

/* ------------------------------------------------------------------------- */
/* Arithmetic                                                                */
/* ------------------------------------------------------------------------- */

static void
do_add_flags(mcs51_t *c, uint8_t a, uint8_t data, uint8_t cy)
{
    uint16_t      result  = a + data + cy;
    const int16_t result1 = (int8_t) a + (int8_t) data + cy;

    c->psw = (c->psw & 0x7f) | ((result & 0x100) >> 1);
    result = (a & 0x0f) + (data & 0x0f) + cy;
    SET_AC(c, (result & 0x10) >> 4);
    SET_OV(c, (result1 < -128) || (result1 > 127));
}

static void
do_sub_flags(mcs51_t *c, uint8_t a, uint8_t data, uint8_t cy)
{
    uint16_t      result  = a - (data + cy);
    const int16_t result1 = (int8_t) a - (int8_t) data - cy;

    c->psw = (c->psw & 0x7f) | ((result & 0x100) >> 1);
    result = (a & 0x0f) - ((data & 0x0f) + cy);
    SET_AC(c, (result & 0x10) >> 4);
    SET_OV(c, (result1 < -128) || (result1 > 127));
}

static inline void
op_add(mcs51_t *c, uint8_t data, uint8_t cy)
{
    const uint8_t result = c->acc + data + cy;

    do_add_flags(c, c->acc, data, cy);
    acc_w(c, result);
}

static inline void
op_subb(mcs51_t *c, uint8_t data)
{
    const uint8_t cy     = CY(c);
    const uint8_t result = c->acc - data - cy;

    do_sub_flags(c, c->acc, data, cy);
    acc_w(c, result);
}

static inline void
rel_jump(mcs51_t *c, int8_t rel, int cond)
{
    if (cond)
        c->pc = (uint16_t) (c->pc + rel);
}

static inline void
op_cjne(mcs51_t *c, uint8_t src, uint8_t data, int8_t rel)
{
    rel_jump(c, rel, src != data);
    SET_CY(c, src < data);
}

static void
op_da_a(mcs51_t *c)
{
    uint16_t new_acc = c->acc;

    if (BIT(c->psw, PSW_AC) || ((new_acc & 0x0f) > 0x09))
        new_acc += 0x06;
    if (CY(c) || ((new_acc & 0xf0) > 0x90) || (new_acc & ~0xff))
        new_acc += 0x60;
    acc_w(c, new_acc & 0xff);
    if (new_acc & ~0xff)
        c->psw |= 0x80;
}

static void
op_div_ab(mcs51_t *c)
{
    if (c->b == 0) {
        /* Results are undefined; leave A and B as they are. */
        SET_OV(c, 1);
    } else {
        const uint8_t q = c->acc / c->b;
        const uint8_t r = c->acc % c->b;

        acc_w(c, q);
        c->b = r;
        SET_OV(c, 0);
    }
    c->psw &= 0x7f;
}

static void
op_mul_ab(mcs51_t *c)
{
    const uint16_t result = c->acc * c->b;

    c->b = (uint8_t) (result >> 8);
    acc_w(c, (uint8_t) result);
    SET_OV(c, result > 0xff);
    c->psw &= 0x7f;
}

/* ------------------------------------------------------------------------- */
/* Interrupts, timers and serial port                                        */
/* ------------------------------------------------------------------------- */

static void
clear_current_irq(mcs51_t *c)
{
    if (c->cur_irq_prio >= 0)
        c->irq_active &= ~(1u << c->cur_irq_prio);

    if (c->irq_active & 4)
        c->cur_irq_prio = 2;
    else if (c->irq_active & 2)
        c->cur_irq_prio = 1;
    else if (c->irq_active & 1)
        c->cur_irq_prio = 0;
    else
        c->cur_irq_prio = -1;
}

static void
transmit(mcs51_t *c, int state)
{
    if (c->uart.txd != state) {
        c->uart.txd = (uint8_t) state;
        if (BIT(c->p3, 1))
            port_out(c, 3, state ? c->p3 : (c->p3 & ~0x02));
    }
}

static void
transmit_receive(mcs51_t *c, int source)
{
    const int mode = (BIT(c->scon, SCON_SM0) << 1) | BIT(c->scon, SCON_SM1);

    if (source == 1)
        c->uart.smod_div = BIT(c->pcon, PCON_SMOD) ? 0 : ((c->uart.smod_div + 1) & 1);

    switch (mode) {
        case 0:
            /* Shift register mode, clocked every machine cycle. */
            if (source == 0) {
                switch (c->uart.txbit) {
                    case SIO_START:
                        c->uart.txbit = SIO_DATA0;
                        break;
                    case SIO_DATA0:
                    case SIO_DATA1:
                    case SIO_DATA2:
                    case SIO_DATA3:
                    case SIO_DATA4:
                    case SIO_DATA5:
                    case SIO_DATA6:
                    case SIO_DATA7:
                        transmit(c, BIT(c->uart.data_out, c->uart.txbit - SIO_DATA0));
                        if (c->uart.txbit == SIO_DATA7)
                            c->uart.txbit = SIO_STOP;
                        else
                            c->uart.txbit++;
                        break;
                    case SIO_STOP:
                        SET_TI(c, 1);
                        if (c->cb.serial_tx)
                            c->cb.serial_tx(c->cb.priv, c->uart.data_out);
                        c->uart.txbit = SIO_IDLE;
                        break;
                    default:
                        break;
                }
            }
            return;
        case 1:
        case 3:
            /* Clocked by timer 1 overflow. */
            if (source == 1) {
                c->uart.tx_clk += !(c->is_8052 && BIT(c->t2con, 4)) && !c->uart.smod_div;
                c->uart.rx_clk += !(c->is_8052 && BIT(c->t2con, 5)) && !c->uart.smod_div;
            } else if ((source == 2) && c->is_8052) {
                c->uart.tx_clk += BIT(c->t2con, 4);
                c->uart.rx_clk += BIT(c->t2con, 5);
            }
            break;
        case 2:
            if (source == 0) {
                c->uart.tx_clk += BIT(c->pcon, PCON_SMOD) ? 2 : 1;
                c->uart.rx_clk += BIT(c->pcon, PCON_SMOD) ? 2 : 1;
            }
            break;
    }

    if (c->uart.tx_clk >= 16) {
        c->uart.tx_clk &= 0x0f;
        switch (c->uart.txbit) {
            case SIO_IDLE:
                transmit(c, 1);
                break;
            case SIO_START:
                transmit(c, 0);
                c->uart.txbit = SIO_DATA0;
                break;
            case SIO_DATA0:
            case SIO_DATA1:
            case SIO_DATA2:
            case SIO_DATA3:
            case SIO_DATA4:
            case SIO_DATA5:
            case SIO_DATA6:
            case SIO_DATA7:
                transmit(c, BIT(c->uart.data_out, c->uart.txbit - SIO_DATA0));
                if ((mode == 1) && (c->uart.txbit == SIO_DATA7))
                    c->uart.txbit = SIO_STOP;
                else
                    c->uart.txbit++;
                break;
            case SIO_DATA8:
                transmit(c, BIT(c->scon, SCON_TB8));
                c->uart.txbit = SIO_STOP;
                break;
            case SIO_STOP:
                transmit(c, 1);
                SET_TI(c, 1);
                if (c->cb.serial_tx)
                    c->cb.serial_tx(c->cb.priv, c->uart.data_out);
                c->uart.txbit = SIO_IDLE;
                break;
            default:
                break;
        }
    }

    if ((c->uart.rx_clk >= 16) || (c->uart.rxbit < SIO_START)) {
        c->uart.rx_clk &= 0x0f;
        if (BIT(c->scon, SCON_REN)) {
            const int data = BIT(port_in(c, 3), 0);

            switch (c->uart.rxbit) {
                case SIO_IDLE:
                    if (data)
                        c->uart.rxbit = SIO_START_LE;
                    break;
                case SIO_START_LE:
                    if (!data) {
                        c->uart.rxbit  = SIO_START;
                        c->uart.rx_clk = 8;
                    }
                    break;
                case SIO_START:
                    if (!data) {
                        c->uart.data_in = 0;
                        c->uart.rxbit   = SIO_DATA0;
                    } else
                        c->uart.rxbit = SIO_START_LE;
                    break;
                case SIO_DATA0:
                case SIO_DATA1:
                case SIO_DATA2:
                case SIO_DATA3:
                case SIO_DATA4:
                case SIO_DATA5:
                case SIO_DATA6:
                case SIO_DATA7:
                    if (data)
                        c->uart.data_in |= 1u << (c->uart.rxbit - SIO_DATA0);
                    if ((mode == 1) && (c->uart.rxbit == SIO_DATA7))
                        c->uart.rxbit = SIO_STOP;
                    else
                        c->uart.rxbit++;
                    break;
                case SIO_DATA8:
                    c->uart.rxb8  = (uint8_t) data;
                    c->uart.rxbit = SIO_STOP;
                    break;
                case SIO_STOP:
                    if (!BIT(c->scon, SCON_RI)) {
                        switch (mode) {
                            case 1:
                                c->sbuf = c->uart.data_in;
                                if (!BIT(c->scon, SCON_SM2)) {
                                    SET_RB8(c, data);
                                    SET_RI(c, 1);
                                } else if (data)
                                    SET_RI(c, 1);
                                break;
                            case 2:
                            case 3:
                                c->sbuf = c->uart.data_in;
                                SET_RB8(c, c->uart.rxb8);
                                if (!BIT(c->scon, SCON_SM2) || BIT(c->scon, SCON_RB8))
                                    SET_RI(c, 1);
                                break;
                            default:
                                break;
                        }
                    }
                    c->uart.rxbit = data ? SIO_START_LE : SIO_IDLE;
                    break;
                default:
                    break;
            }
        }
    }
}

/* Advance a timer in modes 0-2 by delta counts; returns nonzero on overflow. */
static uint32_t
timer_count(uint8_t mode, uint8_t *th, uint8_t *tl, uint32_t delta)
{
    uint32_t count;
    uint32_t overflow = 0;

    switch (mode) {
        case 0: /* 13-bit */
            count    = ((*th << 5) | (*tl & 0x1f)) + delta;
            overflow = count & 0xffffe000;
            *th      = (count >> 5) & 0xff;
            *tl      = count & 0x1f;
            break;
        case 1: /* 16-bit */
            count    = ((*th << 8) | *tl) + delta;
            overflow = count & 0xffff0000;
            *th      = (count >> 8) & 0xff;
            *tl      = count & 0xff;
            break;
        case 2: /* 8-bit auto-reload */
            count    = *tl + delta;
            overflow = count & 0xffffff00;
            if (overflow)
                count += *th;
            *tl = count & 0xff;
            break;
        default:
            break;
    }

    return overflow;
}

static void
update_timer_t0(mcs51_t *c, int cycles)
{
    const uint8_t mode = (BIT(c->tmod, TMOD_M0_1) << 1) | BIT(c->tmod, TMOD_M0_0);

    if (BIT(c->tcon, TCON_TR0)) {
        uint32_t delta = BIT(c->tmod, TMOD_CT0) ? (uint32_t) c->t0_cnt : (uint32_t) cycles;
        uint32_t overflow;

        c->t0_cnt = 0;
        if (BIT(c->tmod, TMOD_GATE0) && BIT(c->last_line_state, MCS51_INT0_LINE))
            delta = 0;

        if (mode == 3) {
            /* Split mode: TL0 is an 8-bit timer controlled by TR0. */
            const uint32_t count = c->tl0 + delta;
            overflow             = count & 0xffffff00;
            c->tl0               = count & 0xff;
        } else
            overflow = timer_count(mode, &c->th0, &c->tl0, delta);

        if (overflow)
            SET_TF0(c, 1);
    }

    /* Split mode: TH0 is an 8-bit timer controlled by TR1, flags TF1. */
    if ((mode == 3) && BIT(c->tcon, TCON_TR1)) {
        const uint32_t count = c->th0 + (uint32_t) cycles;

        c->th0 = count & 0xff;
        if (count & 0xffffff00)
            SET_TF1(c, 1);
    }
}

static void
update_timer_t1(mcs51_t *c, int cycles)
{
    const uint8_t mode   = (BIT(c->tmod, TMOD_M1_1) << 1) | BIT(c->tmod, TMOD_M1_0);
    const uint8_t mode_0 = (BIT(c->tmod, TMOD_M0_1) << 1) | BIT(c->tmod, TMOD_M0_0);

    if (mode_0 != 3) {
        if (BIT(c->tcon, TCON_TR1)) {
            uint32_t delta = BIT(c->tmod, TMOD_CT1) ? (uint32_t) c->t1_cnt : (uint32_t) cycles;

            c->t1_cnt = 0;
            if (BIT(c->tmod, TMOD_GATE1) && BIT(c->last_line_state, MCS51_INT1_LINE))
                delta = 0;

            if (timer_count(mode, &c->th1, &c->tl1, delta)) {
                SET_TF1(c, 1);
                transmit_receive(c, 1);
            }
        }
    } else {
        /* Timer 0 in split mode: timer 1 runs free and only clocks the UART. */
        c->t1_cnt = 0;
        if (timer_count(mode, &c->th1, &c->tl1, (uint32_t) cycles))
            transmit_receive(c, 1);
    }
}

/* 8052 Timer 2, following MAME's i8052_device (BSD-3-Clause). */
static void
increment_timer_t2(mcs51_t *c, uint32_t delta)
{
    const int baud = c->t2con & 0x30;
    uint32_t count = c->t2 + delta;

    while (count > 0xffff) {
        count -= 0x10000;
        if (baud)
            transmit_receive(c, 2);
        else
            c->t2con |= 0x80;
        if (baud || !(c->t2con & 1))
            count += c->rcap2;
    }
    c->t2 = count;
}

static uint16_t
pending_irq_flags(const mcs51_t *c, uint16_t int_mask)
{
    const uint16_t ints = BIT(c->tcon, TCON_IE0)
        | (BIT(c->tcon, TCON_TF0) << 1)
        | (BIT(c->tcon, TCON_IE1) << 2)
        | (BIT(c->tcon, TCON_TF1) << 3)
        | ((BIT(c->scon, SCON_RI) | BIT(c->scon, SCON_TI)) << 4)
        | ((c->is_8052 && (c->t2con & 0xc0)) ? 0x20 : 0);

    return ints & int_mask;
}

static void
check_irqs(mcs51_t *c)
{
    uint16_t ints             = pending_irq_flags(c, BIT(c->ie, IE_A) ? c->ie : 0);
    int      source           = 0;
    int      priority_request = -1;
    uint8_t  int_vec;

    ints &= ~c->irq_delayed;
    c->irq_delayed = 0;
    if (!ints)
        return;

    for (int i = 0; i < (c->is_8052 ? 6 : 5); i++) {
        if (!BIT(ints, i))
            continue;
        if (c->irq_prio[i] > priority_request) {
            priority_request = c->irq_prio[i];
            source           = i;
        }
    }
    if (priority_request < 0)
        return;
    if (c->irq_active && (priority_request <= c->cur_irq_prio))
        return;

    int_vec = (uint8_t) ((source << 3) | 3);

    /* JB INT0/INT1 taken by its own interrupt: skip past the JB. */
    if ((int_vec == V_IE0) && (c->last_op == 0x20) && (c->last_bit == 0xb2))
        c->pc = c->ppc + 3;
    else if ((int_vec == V_IE1) && (c->last_op == 0x20) && (c->last_bit == 0xb3))
        c->pc = c->ppc + 3;

    (void) prog_r(c, c->pc);
    push_pc(c);
    c->pc           = int_vec;
    c->cur_irq_prio = priority_request;
    c->irq_active |= (uint8_t) (1u << priority_request);

    switch (int_vec) {
        case V_IE0:
            if (BIT(c->tcon, TCON_IT0))
                SET_IE0(c, 0);
            break;
        case V_TF0:
            SET_TF0(c, 0);
            break;
        case V_IE1:
            if (BIT(c->tcon, TCON_IT1))
                SET_IE1(c, 0);
            break;
        case V_TF1:
            SET_TF1(c, 0);
            break;
        default:
            break;
    }

    c->inst_cycles += 2;
}

static void
burn_cycles(mcs51_t *c, int cycles)
{
    while (cycles--) {
        const uint16_t before = cycles ? 0 : pending_irq_flags(c, 0xffff);

        c->icount--;
        if (c->cb.tick_cycle)
            c->cb.tick_cycle(c->cb.priv);
        update_timer_t0(c, 1);
        update_timer_t1(c, 1);
        if (c->is_8052 && ((c->t2con & 6) == 4))
            increment_timer_t2(c, (c->t2con & 0x30) ? 6 : 1);
        transmit_receive(c, 0);

        /* Interrupts raised in the last cycle of an instruction are not
           serviced until after the next one. */
        if (!cycles)
            c->irq_delayed |= pending_irq_flags(c, 0xffff) & ~before;
    }
}

/* ------------------------------------------------------------------------- */
/* Instruction decoder                                                       */
/* ------------------------------------------------------------------------- */

static void
execute_op(mcs51_t *c, uint8_t op)
{
    const uint8_t rn = op & 7;          /* R0-R7 */
    const uint8_t ri = r_reg(c, op & 1); /* @R0/@R1 address */
    uint8_t       addr;
    uint8_t       data;
    uint8_t       hi;
    int8_t        rel;

    c->last_op = op;

    /* AJMP / ACALL: aaa0 0001 / aaa1 0001 */
    if ((op & 0x0f) == 0x01) {
        addr = fetch(c);
        if (op & 0x10)
            push_pc(c);
        c->pc = (c->pc & 0xf800) | ((op & 0xe0) << 3) | addr;
        return;
    }

    switch (op) {
        case 0x00: /* NOP */
            break;
        case 0x02: /* LJMP addr16 */
            hi    = fetch(c);
            addr  = fetch(c);
            c->pc = (hi << 8) | addr;
            break;
        case 0x03: /* RR A */
            acc_w(c, (c->acc >> 1) | ((c->acc & 1) << 7));
            break;
        case 0x04: /* INC A */
            acc_w(c, c->acc + 1);
            break;
        case 0x05: /* INC direct */
            c->rwm = 1;
            addr   = fetch(c);
            write_direct(c, addr, read_direct(c, addr) + 1);
            c->rwm = 0;
            break;
        case 0x06:
        case 0x07: /* INC @Ri */
            iram_w(c, ri, iram_r(c, ri) + 1);
            break;
        case 0x08 ... 0x0f: /* INC Rn */
            set_reg(c, rn, r_reg(c, rn) + 1);
            break;

        case 0x10: /* JBC bit, rel */
            c->rwm = 1;
            addr   = fetch(c);
            rel    = (int8_t) fetch(c);
            if (bit_address_r(c, addr)) {
                c->pc = (uint16_t) (c->pc + rel);
                bit_address_w(c, addr, 0);
            }
            c->rwm = 0;
            break;
        case 0x12: /* LCALL addr16 */
            hi   = fetch(c);
            addr = fetch(c);
            push_pc(c);
            c->pc = (hi << 8) | addr;
            break;
        case 0x13: /* RRC A */
            data = c->acc & 1;
            acc_w(c, (c->acc >> 1) | (CY(c) << 7));
            SET_CY(c, data);
            break;
        case 0x14: /* DEC A */
            acc_w(c, c->acc - 1);
            break;
        case 0x15: /* DEC direct */
            c->rwm = 1;
            addr   = fetch(c);
            write_direct(c, addr, read_direct(c, addr) - 1);
            c->rwm = 0;
            break;
        case 0x16:
        case 0x17: /* DEC @Ri */
            iram_w(c, ri, iram_r(c, ri) - 1);
            break;
        case 0x18 ... 0x1f: /* DEC Rn */
            set_reg(c, rn, r_reg(c, rn) - 1);
            break;

        case 0x20: /* JB bit, rel */
            addr = fetch(c);
            rel  = (int8_t) fetch(c);
            rel_jump(c, rel, bit_address_r(c, addr));
            break;
        case 0x22: /* RET */
            pop_pc(c);
            break;
        case 0x23: /* RL A */
            acc_w(c, (c->acc << 1) | (c->acc >> 7));
            break;
        case 0x24: /* ADD A, #imm */
            op_add(c, fetch(c), 0);
            break;
        case 0x25: /* ADD A, direct */
            op_add(c, read_direct(c, fetch(c)), 0);
            break;
        case 0x26:
        case 0x27: /* ADD A, @Ri */
            op_add(c, iram_r(c, ri), 0);
            break;
        case 0x28 ... 0x2f: /* ADD A, Rn */
            op_add(c, r_reg(c, rn), 0);
            break;

        case 0x30: /* JNB bit, rel */
            addr = fetch(c);
            rel  = (int8_t) fetch(c);
            rel_jump(c, rel, !bit_address_r(c, addr));
            break;
        case 0x32: /* RETI */
            pop_pc(c);
            clear_current_irq(c);
            c->irq_delayed = 0xffff;
            break;
        case 0x33: /* RLC A */
            data = c->acc >> 7;
            acc_w(c, (c->acc << 1) | CY(c));
            SET_CY(c, data);
            break;
        case 0x34: /* ADDC A, #imm */
            op_add(c, fetch(c), CY(c));
            break;
        case 0x35: /* ADDC A, direct */
            op_add(c, read_direct(c, fetch(c)), CY(c));
            break;
        case 0x36:
        case 0x37: /* ADDC A, @Ri */
            op_add(c, iram_r(c, ri), CY(c));
            break;
        case 0x38 ... 0x3f: /* ADDC A, Rn */
            op_add(c, r_reg(c, rn), CY(c));
            break;

        case 0x40: /* JC rel */
            rel = (int8_t) fetch(c);
            rel_jump(c, rel, CY(c));
            break;
        case 0x42: /* ORL direct, A */
            c->rwm = 1;
            addr   = fetch(c);
            write_direct(c, addr, read_direct(c, addr) | c->acc);
            c->rwm = 0;
            break;
        case 0x43: /* ORL direct, #imm */
            c->rwm = 1;
            addr   = fetch(c);
            data   = fetch(c);
            write_direct(c, addr, read_direct(c, addr) | data);
            c->rwm = 0;
            break;
        case 0x44: /* ORL A, #imm */
            acc_w(c, c->acc | fetch(c));
            break;
        case 0x45: /* ORL A, direct */
            acc_w(c, c->acc | read_direct(c, fetch(c)));
            break;
        case 0x46:
        case 0x47: /* ORL A, @Ri */
            acc_w(c, c->acc | iram_r(c, ri));
            break;
        case 0x48 ... 0x4f: /* ORL A, Rn */
            acc_w(c, c->acc | r_reg(c, rn));
            break;

        case 0x50: /* JNC rel */
            rel = (int8_t) fetch(c);
            rel_jump(c, rel, !CY(c));
            break;
        case 0x52: /* ANL direct, A */
            c->rwm = 1;
            addr   = fetch(c);
            write_direct(c, addr, read_direct(c, addr) & c->acc);
            c->rwm = 0;
            break;
        case 0x53: /* ANL direct, #imm */
            c->rwm = 1;
            addr   = fetch(c);
            data   = fetch(c);
            write_direct(c, addr, read_direct(c, addr) & data);
            c->rwm = 0;
            break;
        case 0x54: /* ANL A, #imm */
            acc_w(c, c->acc & fetch(c));
            break;
        case 0x55: /* ANL A, direct */
            acc_w(c, c->acc & read_direct(c, fetch(c)));
            break;
        case 0x56:
        case 0x57: /* ANL A, @Ri */
            acc_w(c, c->acc & iram_r(c, ri));
            break;
        case 0x58 ... 0x5f: /* ANL A, Rn */
            acc_w(c, c->acc & r_reg(c, rn));
            break;

        case 0x60: /* JZ rel */
            rel = (int8_t) fetch(c);
            rel_jump(c, rel, c->acc == 0);
            break;
        case 0x62: /* XRL direct, A */
            c->rwm = 1;
            addr   = fetch(c);
            write_direct(c, addr, read_direct(c, addr) ^ c->acc);
            c->rwm = 0;
            break;
        case 0x63: /* XRL direct, #imm */
            c->rwm = 1;
            addr   = fetch(c);
            data   = fetch(c);
            write_direct(c, addr, read_direct(c, addr) ^ data);
            c->rwm = 0;
            break;
        case 0x64: /* XRL A, #imm */
            acc_w(c, c->acc ^ fetch(c));
            break;
        case 0x65: /* XRL A, direct */
            acc_w(c, c->acc ^ read_direct(c, fetch(c)));
            break;
        case 0x66:
        case 0x67: /* XRL A, @Ri */
            acc_w(c, c->acc ^ iram_r(c, ri));
            break;
        case 0x68 ... 0x6f: /* XRL A, Rn */
            acc_w(c, c->acc ^ r_reg(c, rn));
            break;

        case 0x70: /* JNZ rel */
            rel = (int8_t) fetch(c);
            rel_jump(c, rel, c->acc != 0);
            break;
        case 0x72: /* ORL C, bit */
            c->psw |= bit_address_r(c, fetch(c)) << 7;
            break;
        case 0x73: /* JMP @A+DPTR */
            c->pc = c->acc + c->dptr;
            break;
        case 0x74: /* MOV A, #imm */
            acc_w(c, fetch(c));
            break;
        case 0x75: /* MOV direct, #imm */
            addr = fetch(c);
            write_direct(c, addr, fetch(c));
            break;
        case 0x76:
        case 0x77: /* MOV @Ri, #imm */
            iram_w(c, ri, fetch(c));
            break;
        case 0x78 ... 0x7f: /* MOV Rn, #imm */
            set_reg(c, rn, fetch(c));
            break;

        case 0x80: /* SJMP rel */
            rel = (int8_t) fetch(c);
            rel_jump(c, rel, 1);
            break;
        case 0x82: /* ANL C, bit */
            c->psw &= (bit_address_r(c, fetch(c)) << 7) | 0x7f;
            break;
        case 0x83: /* MOVC A, @A+PC */
            acc_w(c, prog_r(c, c->acc + c->pc));
            break;
        case 0x84: /* DIV AB */
            op_div_ab(c);
            break;
        case 0x85: /* MOV direct, direct (source first) */
            addr = fetch(c);
            data = fetch(c);
            write_direct(c, data, read_direct(c, addr));
            break;
        case 0x86:
        case 0x87: /* MOV direct, @Ri */
            write_direct(c, fetch(c), iram_r(c, ri));
            break;
        case 0x88 ... 0x8f: /* MOV direct, Rn */
            write_direct(c, fetch(c), r_reg(c, rn));
            break;

        case 0x90: /* MOV DPTR, #imm16 */
            hi      = fetch(c);
            c->dptr = (hi << 8) | fetch(c);
            break;
        case 0x92: /* MOV bit, C */
            c->rwm = 1;
            bit_address_w(c, fetch(c), CY(c));
            c->rwm = 0;
            break;
        case 0x93: /* MOVC A, @A+DPTR */
            acc_w(c, prog_r(c, c->acc + c->dptr));
            break;
        case 0x94: /* SUBB A, #imm */
            op_subb(c, fetch(c));
            break;
        case 0x95: /* SUBB A, direct */
            op_subb(c, read_direct(c, fetch(c)));
            break;
        case 0x96:
        case 0x97: /* SUBB A, @Ri */
            op_subb(c, iram_r(c, ri));
            break;
        case 0x98 ... 0x9f: /* SUBB A, Rn */
            op_subb(c, r_reg(c, rn));
            break;

        case 0xa0: /* ORL C, /bit */
            c->psw |= (~bit_address_r(c, fetch(c)) & 1) << 7;
            break;
        case 0xa2: /* MOV C, bit */
            SET_CY(c, bit_address_r(c, fetch(c)));
            break;
        case 0xa3: /* INC DPTR */
            c->dptr++;
            break;
        case 0xa4: /* MUL AB */
            op_mul_ab(c);
            break;
        case 0xa5: /* reserved */
            break;
        case 0xa6:
        case 0xa7: /* MOV @Ri, direct */
            iram_w(c, ri, read_direct(c, fetch(c)));
            break;
        case 0xa8 ... 0xaf: /* MOV Rn, direct */
            set_reg(c, rn, read_direct(c, fetch(c)));
            break;

        case 0xb0: /* ANL C, /bit */
            c->psw &= ((~bit_address_r(c, fetch(c)) & 1) << 7) | 0x7f;
            break;
        case 0xb2: /* CPL bit */
            c->rwm = 1;
            addr   = fetch(c);
            bit_address_w(c, addr, ~bit_address_r(c, addr) & 1);
            c->rwm = 0;
            break;
        case 0xb3: /* CPL C */
            c->psw ^= 0x80;
            break;
        case 0xb4: /* CJNE A, #imm, rel */
            data = fetch(c);
            rel  = (int8_t) fetch(c);
            op_cjne(c, c->acc, data, rel);
            break;
        case 0xb5: /* CJNE A, direct, rel */
            addr = fetch(c);
            rel  = (int8_t) fetch(c);
            op_cjne(c, c->acc, read_direct(c, addr), rel);
            break;
        case 0xb6:
        case 0xb7: /* CJNE @Ri, #imm, rel */
            data = fetch(c);
            rel  = (int8_t) fetch(c);
            op_cjne(c, iram_r(c, ri), data, rel);
            break;
        case 0xb8 ... 0xbf: /* CJNE Rn, #imm, rel */
            data = fetch(c);
            rel  = (int8_t) fetch(c);
            op_cjne(c, r_reg(c, rn), data, rel);
            break;

        case 0xc0: /* PUSH direct */
            addr = fetch(c);
            c->sp++;
            iram_w(c, c->sp, read_direct(c, addr));
            break;
        case 0xc2: /* CLR bit */
            c->rwm = 1;
            bit_address_w(c, fetch(c), 0);
            c->rwm = 0;
            break;
        case 0xc3: /* CLR C */
            c->psw &= 0x7f;
            break;
        case 0xc4: /* SWAP A */
            acc_w(c, (c->acc << 4) | (c->acc >> 4));
            break;
        case 0xc5: /* XCH A, direct */
            addr = fetch(c);
            data = c->acc;
            acc_w(c, read_direct(c, addr));
            write_direct(c, addr, data);
            break;
        case 0xc6:
        case 0xc7: /* XCH A, @Ri */
            data = c->acc;
            acc_w(c, iram_r(c, ri));
            iram_w(c, ri, data);
            break;
        case 0xc8 ... 0xcf: /* XCH A, Rn */
            data = c->acc;
            acc_w(c, r_reg(c, rn));
            set_reg(c, rn, data);
            break;

        case 0xd0: /* POP direct */
            write_direct(c, fetch(c), iram_r(c, c->sp));
            c->sp--;
            break;
        case 0xd2: /* SETB bit */
            c->rwm = 1;
            bit_address_w(c, fetch(c), 1);
            c->rwm = 0;
            break;
        case 0xd3: /* SETB C */
            c->psw |= 0x80;
            break;
        case 0xd4: /* DA A */
            op_da_a(c);
            break;
        case 0xd5: /* DJNZ direct, rel */
            c->rwm = 1;
            addr   = fetch(c);
            rel    = (int8_t) fetch(c);
            data   = read_direct(c, addr) - 1;
            write_direct(c, addr, data);
            rel_jump(c, rel, data != 0);
            c->rwm = 0;
            break;
        case 0xd6:
        case 0xd7: /* XCHD A, @Ri */
            data = iram_r(c, ri);
            hi   = c->acc;
            acc_w(c, (hi & 0xf0) | (data & 0x0f));
            iram_w(c, ri, (data & 0xf0) | (hi & 0x0f));
            break;
        case 0xd8 ... 0xdf: /* DJNZ Rn, rel */
            rel = (int8_t) fetch(c);
            set_reg(c, rn, r_reg(c, rn) - 1);
            rel_jump(c, rel, r_reg(c, rn) != 0);
            break;

        case 0xe0: /* MOVX A, @DPTR */
            acc_w(c, xdata_r(c, c->dptr));
            break;
        case 0xe2:
        case 0xe3: /* MOVX A, @Ri */
            acc_w(c, xdata_r(c, external_ram_iaddr_8(c, ri)));
            break;
        case 0xe4: /* CLR A */
            acc_w(c, 0);
            break;
        case 0xe5: /* MOV A, direct */
            acc_w(c, read_direct(c, fetch(c)));
            break;
        case 0xe6:
        case 0xe7: /* MOV A, @Ri */
            acc_w(c, iram_r(c, ri));
            break;
        case 0xe8 ... 0xef: /* MOV A, Rn */
            acc_w(c, r_reg(c, rn));
            break;

        case 0xf0: /* MOVX @DPTR, A */
            xdata_w(c, c->dptr, c->acc);
            break;
        case 0xf2:
        case 0xf3: /* MOVX @Ri, A */
            xdata_w(c, external_ram_iaddr_8(c, ri), c->acc);
            break;
        case 0xf4: /* CPL A */
            acc_w(c, ~c->acc);
            break;
        case 0xf5: /* MOV direct, A */
            write_direct(c, fetch(c), c->acc);
            break;
        case 0xf6:
        case 0xf7: /* MOV @Ri, A */
            iram_w(c, ri, c->acc);
            break;
        case 0xf8 ... 0xff: /* MOV Rn, A */
            set_reg(c, rn, c->acc);
            break;

        default:
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Public interface                                                          */
/* ------------------------------------------------------------------------- */

void
mcs51_reset(mcs51_t *c)
{
    if (!c)
        return;

    c->last_line_state = 0;
    c->t0_cnt          = 0;
    c->t1_cnt          = 0;
    c->irq_active      = 0;
    c->cur_irq_prio    = -1;
    c->last_op         = 0;
    c->last_bit        = 0;
    c->irq_delayed     = 0;
    c->inst_cycles     = 0;
    memset(c->irq_prio, 0, sizeof(c->irq_prio));
    memset(c->iram, 0, sizeof(c->iram));

    c->rwm  = 0;
    c->ppc  = 0;
    c->pc   = 0;
    c->sp   = 7;
    c->psw  = 0;
    c->acc  = 0;
    c->dptr = 0;
    c->b    = 0;
    c->ip   = 0;
    c->ie   = 0;
    c->scon = 0;
    c->sbuf = 0;
    c->tcon = 0;
    c->tmod = 0;
    c->pcon = 0;
    c->th1  = 0;
    c->th0  = 0;
    c->tl1  = 0;
    c->tl0  = 0;
    c->t2con = 0;
    c->t2 = c->rcap2 = 0;

    memset(&c->uart, 0, sizeof(c->uart));
    c->uart.txbit = SIO_IDLE;
    c->uart.txd   = 1;
    c->uart.rxbit = SIO_IDLE;

    sfr_w(c, 0xb0, 0xff);
    sfr_w(c, 0xa0, 0xff);
    sfr_w(c, 0x90, 0xff);
    sfr_w(c, 0x80, 0xff);
    update_irq_prio(c);
}

void
mcs51_reset_keep_ram(mcs51_t *c)
{
    uint8_t ram[256];
    memcpy(ram, c->iram, sizeof(ram));
    mcs51_reset(c);
    memcpy(c->iram, ram, sizeof(ram));
}

mcs51_t *
mcs51_create(const mcs51_callbacks_t *cb)
{
    mcs51_t *c = (mcs51_t *) calloc(1, sizeof(mcs51_t));

    if (!c)
        return NULL;

    parity_init();

    if (cb)
        c->cb = *cb;
    c->p0 = c->p1 = c->p2 = c->p3 = 0xff;
    mcs51_reset(c);

    return c;
}

void
mcs51_destroy(mcs51_t *c)
{
    free(c);
}

mcs51_t *
mcs51_create_8052(const mcs51_callbacks_t *cb)
{
    mcs51_t *c = mcs51_create(cb);

    if (c)
        c->is_8052 = 1;
    return c;
}

int
mcs51_execute(mcs51_t *c, int cycles)
{
    if (!c)
        return 0;

    c->icount = cycles;
    do {
        check_irqs(c);
        if (!BIT(c->pcon, PCON_IDL)) {
            uint8_t op;

            c->ppc     = c->pc;
            op         = fetch(c);
            c->last_op = op;
            c->inst_cycles += mcs51_cycles[op];
            execute_op(c, op);
        } else
            c->inst_cycles++;

        burn_cycles(c, c->inst_cycles);
        c->inst_cycles = 0;
    } while (c->icount > 0);

    return cycles - c->icount;
}

void
mcs51_set_irq_line(mcs51_t *c, int line, int state)
{
    uint32_t new_state;
    uint32_t tr_state;

    if (!c)
        return;

    new_state          = (c->last_line_state & ~(1u << line)) | ((state ? 1u : 0u) << line);
    tr_state           = ~c->last_line_state & new_state;
    c->last_line_state = new_state;

    switch (line) {
        case MCS51_INT0_LINE:
            if (state) {
                if (!BIT(c->tcon, TCON_IT0) || BIT(tr_state, MCS51_INT0_LINE))
                    SET_IE0(c, 1);
            } else if (!BIT(c->tcon, TCON_IT0))
                SET_IE0(c, 0);
            break;
        case MCS51_INT1_LINE:
            if (state) {
                if (!BIT(c->tcon, TCON_IT1) || BIT(tr_state, MCS51_INT1_LINE))
                    SET_IE1(c, 1);
            } else if (!BIT(c->tcon, TCON_IT1))
                SET_IE1(c, 0);
            break;
        case MCS51_T0_LINE:
            if (BIT(tr_state, MCS51_T0_LINE) && BIT(c->tcon, TCON_TR0))
                c->t0_cnt++;
            break;
        case MCS51_T1_LINE:
            if (BIT(tr_state, MCS51_T1_LINE) && BIT(c->tcon, TCON_TR1))
                c->t1_cnt++;
            break;
        case MCS51_T2_LINE:
            if (c->is_8052 && BIT(tr_state, MCS51_T2_LINE) && ((c->t2con & 6) == 6))
                increment_timer_t2(c, 1);
            break;
        case MCS51_T2EX_LINE:
            if (c->is_8052 && BIT(tr_state, MCS51_T2EX_LINE) && (c->t2con & 8)) {
                c->t2con |= 0x40;
                if (!(c->t2con & 0x30)) {
                    if (c->t2con & 1)
                        c->rcap2 = c->t2;
                    else
                        c->t2 = c->rcap2;
                }
            }
            break;
        default:
            break;
    }
}
