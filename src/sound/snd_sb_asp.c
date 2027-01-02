/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Creative CT1748A Advanced Signal Processor emulation.
 *
 *          The CT1748A, also called the CSP, is an SGS-Thomson ST18932
 *          DSP core with its program memory in RAM. The ST18930 data
 *          sheet describes a close relative, but ALU codes 16 to 31 and
 *          several data paths differ; the behavior here was measured on
 *          the chips of a CT2230 and a CT1770. Complex mode has not been
 *          measured and is run as real mode; none of Creative's programs
 *          use it.
 *
 * Authors: Chris Healy, <cphealy@gmail.com>
 *
 *          Copyright 2027 Chris Healy.
 *
 *          Written with the help of AI (Anthropic's Claude).
 */
#include <stdint.h>
#include <string.h>

#include <86box/snd_sb_asp.h>

#define MODE_REAL 1
#define MODE_DBPR 2 /* Double precision: memory is accessed as 32-bit pairs. */

#define SIGN      0x80000000U

/* Control register, as read by store source 20. Bits 11 and 12 can be
   written, but have no known effect. */
#define ASP_CTL_BANK     0x0080 /* Selects the second A, B and T. */
#define ASP_CTL_Z_LOW    0x0100 /* Transfers use the low half of a register. */
#define ASP_CTL_M_SIGNED 0x0200
#define ASP_CTL_N_SIGNED 0x0400
#define ASP_CTL_MUL_IRQ  0x2000 /* Handlers can use the multiplier. */
#define ASP_CTL_MASK     0x3f80

enum {
    ALU_NOP  = 0,
    ALU_ADDS = 1,
    ALU_ADD  = 2,
    ALU_ADDC = 3,
    ALU_SUB  = 4,
    ALU_SBC  = 5,
    ALU_SUBR = 6,
    ALU_LSR  = 7,
    ALU_SBCR = 8,
    ALU_LCCR = 9,
    ALU_ADDX = 10,
    ALU_ASL  = 11,
    ALU_XOR  = 12,
    ALU_OR   = 13,
    ALU_AND  = 14,
    ALU_ASR  = 15,
    ALU_DECB = 16,
    ALU_RCE  = 17,
    ALU_RCR  = 18,
    ALU_CLR  = 19,
    ALU_TRA  = 20,
    ALU_TRB  = 21,
    ALU_COMB = 22,
    ALU_LSR2 = 23,
    ALU_COMA = 24,
    ALU_SHL8 = 25,
    ALU_SHR8 = 26,
    ALU_LSL  = 27,
    ALU_SET  = 28,
    ALU_SUBS = 29,
    ALU_NEGS = 30,
    ALU_EXP  = 31
};

/* Address update field: hold, +1, hold, -1. */
static const int8_t asp_steps[4] = { 0, 1, 0, -1 };

/* Pointers that each source and destination of an indirect operation uses. */
enum {
    USE_X0 = 1,
    USE_X1 = 2,
    USE_Y0 = 4,
    USE_Y1 = 8,
    USE_E0 = 16,
    USE_E1 = 32
};

static const uint8_t asp_l_use[8] = { USE_X0, USE_X1, USE_Y0, 0, 0, USE_E1, 0, 0 };
static const uint8_t asp_r_use[4] = { USE_X0, USE_E0, USE_Y0, USE_Y1 };
static const uint8_t asp_z_use[8] = { 0, 0, USE_Y0, USE_Y1, USE_E0, USE_E1, USE_X0, USE_X1 };

static inline uint32_t
up16(const uint32_t val)
{
    return val << 16;
}

static inline uint32_t
asr32(const uint32_t val, const int count)
{
    return (val & SIGN) ? ~(~val >> count) : (val >> count);
}

static inline uint8_t
asp_x0(const asp_t *asp)
{
    return asp->x_circ ? asp->x_cur : asp->x_low;
}

static inline uint8_t
asp_y0(const asp_t *asp)
{
    return asp->y_circ ? asp->y_cur : asp->y_low;
}

static inline void
asp_set_x0(asp_t *asp, const uint8_t val)
{
    if (asp->x_circ)
        asp->x_cur = val;
    else
        asp->x_low = val;
}

static inline void
asp_set_y0(asp_t *asp, const uint8_t val)
{
    if (asp->y_circ)
        asp->y_cur = val;
    else
        asp->y_low = val;
}

static inline uint16_t
asp_e0(const asp_t *asp)
{
    return asp->e_circ ? asp->e_cur : asp->e_low;
}

static inline void
asp_set_e0(asp_t *asp, const uint16_t val)
{
    if (asp->e_circ)
        asp->e_cur = val & 0xfff;
    else
        asp->e_low = val & 0xfff;
}

/* The limits are only compared for equality. */
static uint8_t
asp_step_x(const asp_t *asp, const uint8_t ptr, const int step, const int circ)
{
    if (circ && asp->x_circ) {
        if ((step > 0) && (ptr == asp->x1))
            return asp->x_low;
        if ((step < 0) && (ptr == asp->x_low))
            return asp->x1;
    }
    return (uint8_t) (ptr + step);
}

static uint8_t
asp_step_y(const asp_t *asp, const uint8_t ptr, const int step, const int circ)
{
    if (circ && asp->y_circ) {
        if ((step > 0) && (ptr == asp->y1))
            return asp->y_low;
        if ((step < 0) && (ptr == asp->y_low))
            return asp->y1;
    }
    return (ptr + step) & 0x7f;
}

static uint16_t
asp_step_e(const asp_t *asp, const uint16_t ptr, const int step, const int circ)
{
    if (circ && asp->e_circ) {
        if ((step > 0) && (ptr == asp->e1))
            return asp->e_low;
        if ((step < 0) && (ptr == asp->e_low))
            return asp->e1;
    }
    return (ptr + step) & 0xfff;
}

static inline uint16_t
asp_e_read(asp_t *asp, const uint16_t addr)
{
    if (addr & 0x800)
        return asp->port_read ? asp->port_read(asp->priv, addr) : 0;
    return asp->eram[addr & (ASP_ERAM_WORDS - 1)];
}

static inline void
asp_e_write(asp_t *asp, const uint16_t addr, const uint16_t val)
{
    if (addr & 0x800) {
        if (asp->port_write)
            asp->port_write(asp->priv, addr, val);
    } else
        asp->eram[addr & (ASP_ERAM_WORDS - 1)] = val;
}

/* X RAM repeats every 256 words, with the last 64 of them aliased. */
static inline uint16_t *
asp_x_word(asp_t *asp, const unsigned addr)
{
    return &asp->xram[(addr & 0xff) % ASP_XRAM_WORDS];
}

static inline uint16_t *
asp_y_word(asp_t *asp, const unsigned addr)
{
    return &asp->yram[addr & (ASP_YRAM_WORDS - 1)];
}

/* In double precision the low half is at the even address. */
static uint32_t
asp_load_x(asp_t *asp, const unsigned addr)
{
    if (asp->mode != MODE_DBPR)
        return up16(*asp_x_word(asp, addr));
    return up16(*asp_x_word(asp, addr | 1)) | *asp_x_word(asp, addr & ~1U);
}

static uint32_t
asp_load_y(asp_t *asp, const unsigned addr)
{
    if (asp->mode != MODE_DBPR)
        return up16(*asp_y_word(asp, addr));
    return up16(*asp_y_word(asp, addr | 1)) | *asp_y_word(asp, addr & ~1U);
}

static uint32_t
asp_load_e(asp_t *asp, const uint16_t addr)
{
    uint32_t ret;

    if (asp->mode != MODE_DBPR)
        return up16(asp_e_read(asp, addr));
    ret = up16(asp_e_read(asp, addr | 1));
    return ret | asp_e_read(asp, addr & 0xffe);
}

static void
asp_store_x(asp_t *asp, const unsigned addr, const uint32_t val)
{
    if (asp->mode != MODE_DBPR)
        *asp_x_word(asp, addr) = val >> 16;
    else {
        *asp_x_word(asp, addr & ~1U) = val & 0xffff;
        *asp_x_word(asp, addr | 1)   = val >> 16;
    }
}

static void
asp_store_y(asp_t *asp, const unsigned addr, const uint32_t val)
{
    if (asp->mode != MODE_DBPR)
        *asp_y_word(asp, addr) = val >> 16;
    else {
        *asp_y_word(asp, addr & ~1U) = val & 0xffff;
        *asp_y_word(asp, addr | 1)   = val >> 16;
    }
}

static void
asp_store_e(asp_t *asp, const uint16_t addr, const uint32_t val)
{
    if (asp->mode != MODE_DBPR)
        asp_e_write(asp, addr, val >> 16);
    else {
        asp_e_write(asp, addr & 0xffe, val & 0xffff);
        asp_e_write(asp, addr | 1, val >> 16);
    }
}

/* Pushing into a full FIFO is ignored, popping an empty one repeats a word. */
static void
asp_fifo_push(asp_t *asp, const uint32_t val)
{
    if (asp->fifo_used < 4) {
        asp->fifo[(asp->fifo_rp + asp->fifo_used) & 3] = val;
        asp->fifo_used++;
    }
}

static uint32_t
asp_fifo_pop(asp_t *asp)
{
    const uint32_t ret = asp->fifo[asp->fifo_rp];

    if (asp->fifo_used) {
        asp->fifo_rp = (asp->fifo_rp + 1) & 3;
        asp->fifo_used--;
    }
    return ret;
}

/* Outside of double precision, only the high half of T is loaded. */
static inline void
asp_load_t(asp_t *asp, const uint32_t val)
{
    asp->t = (asp->mode == MODE_DBPR) ? val : ((val & 0xffff0000) | (asp->t & 0xffff));
}

/* A 16-bit register drives both halves of the Z bus. */
static inline uint32_t
asp_dup16(const uint16_t val)
{
    return ((uint32_t) val << 16) | val;
}

/* The low half stays in T, but is only visible in double precision. */
static inline uint32_t
asp_read_t(const asp_t *asp)
{
    return (asp->mode == MODE_DBPR) ? asp->t : (asp->t & 0xffff0000);
}

static inline uint32_t
asp_read_t_z(const asp_t *asp)
{
    return (asp->mode == MODE_DBPR) ? asp->t : asp_dup16(asp->t >> 16);
}

/* The Z bus normally carries the high half of a register. */
static inline uint32_t
asp_z_half(const asp_t *asp, const uint32_t val)
{
    return ((asp->ctl & ASP_CTL_Z_LOW) && (asp->mode != MODE_DBPR)) ? (val << 16) : val;
}

/* L bus through a pointer. Code 3 is RIN and codes 6 and 7 the coefficient
   ROM of the ST18930, which the CT1748A does not appear to have. */
static uint32_t
asp_read_l(asp_t *asp, const int src)
{
    switch (src) {
        case 0:
            return asp_load_x(asp, asp_x0(asp));
        case 1:
            return asp_load_x(asp, asp->x1);
        case 2:
            return asp_load_y(asp, asp_y0(asp));
        case 4:
            return asp_read_t(asp);
        case 5:
            return asp_load_e(asp, asp->e1);
        default:
            return 0;
    }
}

/* L bus with a direct address, which replaces the pointer. */
static uint32_t
asp_read_l_direct(asp_t *asp, const int src, const uint16_t addr)
{
    switch (src) {
        case 0:
            return asp_load_x(asp, addr);
        case 2:
            return asp_load_y(asp, addr);
        case 4:
            return asp_read_t(asp);
        case 5:
            return asp_load_e(asp, addr);
        default:
            return 0xffffffff;
    }
}

static uint32_t
asp_read_r(asp_t *asp, const int src)
{
    switch (src) {
        case 0:
            return asp_load_x(asp, asp_x0(asp));
        case 1:
            return asp_load_e(asp, asp_e0(asp));
        case 2:
            return asp_load_y(asp, asp_y0(asp));
        default:
            return asp_load_y(asp, asp->y1);
    }
}

static void
asp_write_z(asp_t *asp, const int dst, const uint32_t val)
{
    switch (dst) {
        case 2:
            asp_store_y(asp, asp_y0(asp), val);
            break;
        case 3:
            asp_store_y(asp, asp->y1, val);
            break;
        case 4:
            asp_store_e(asp, asp_e0(asp), val);
            break;
        case 5:
            asp_store_e(asp, asp->e1, val);
            break;
        case 6:
            asp_store_x(asp, asp_x0(asp), val);
            break;
        case 7:
            asp_store_x(asp, asp->x1, val);
            break;
        default:
            break;
    }
}

static uint32_t
asp_add(const uint32_t x, const uint32_t y, const uint32_t carry, uint8_t *c, uint8_t *v)
{
    const uint64_t full = (uint64_t) x + y + carry;
    const uint32_t ret  = (uint32_t) full;

    *c = (full >> 32) & 1;
    *v = (~(x ^ y) & (x ^ ret)) >> 31;
    return ret;
}

static int
asp_exponent(const uint32_t val)
{
    uint32_t mag = (val & SIGN) ? ~val : val;
    int      ret = 0;

    while ((ret < 15) && !(mag & 0x40000000)) {
        mag <<= 1;
        ret++;
    }
    return ret;
}

/* Returns 0 if the operation has no result; flags and destination then keep
   their values. L is the first operand and R the second. */
static int
asp_alu(asp_t *asp, int op, const uint32_t l, const uint32_t r, uint32_t *result)
{
    uint32_t ret;
    uint8_t  c = 0;
    uint8_t  v = 0;

    if (op == ALU_RCE) {
        if ((asp->rc == ALU_RCE) || (asp->rc == ALU_RCR))
            return 0;
        op = asp->rc;
    }

    switch (op) {
        case ALU_NOP:
            return 0;
        case ALU_RCR: /* The operation is held bit-reversed. */
            asp->rc = 0;
            for (int i = 0; i < 5; i++) {
                if (l & (SIGN >> i))
                    asp->rc |= 1 << i;
            }
            asp->rc_to_b = (l >> 26) & 1;
            return 0;
        case ALU_LCCR:
            asp->cc_sr    = (l >> 31) & 1;
            asp->cc_si    = (l >> 30) & 1;
            asp->cc_cr    = (l >> 29) & 1;
            asp->cc_ci    = (l >> 28) & 1;
            asp->cc_z     = (l >> 27) & 1;
            asp->cc_ovf   = (l >> 26) & 1;
            asp->cc_movf  = (l >> 25) & 1;
            asp->cc_maovf = (l >> 24) & 1;
            return 0;

        case ALU_ADD:
        case ALU_ADDX:
            ret = asp_add(l, r, 0, &c, &v);
            break;
        case ALU_ADDC:
            ret = asp_add(l, r, asp->cc_cr, &c, &v);
            break;
        case ALU_ADDS:
            ret = asp_add(asr32(l, asp->bsc), r, 0, &c, &v);
            break;
        case ALU_SUB:
            ret = asp_add(l, ~r, 1, &c, &v);
            break;
        case ALU_SBC:
            ret = asp_add(l, ~r, asp->cc_cr, &c, &v);
            break;
        case ALU_SUBR:
            ret = asp_add(~l, r, 1, &c, &v);
            break;
        case ALU_SBCR:
            ret = asp_add(~l, r, asp->cc_cr, &c, &v);
            break;
        case ALU_SUBS:
            ret = asp_add(~asr32(l, asp->bsc), r, 1, &c, &v);
            break;
        case ALU_DECB:
            ret = asp_add(r, 0xffffffff, 0, &c, &v);
            break;

        case ALU_AND:
            ret = l & r;
            break;
        case ALU_OR:
            ret = l | r;
            break;
        case ALU_XOR:
            ret = l ^ r;
            break;
        case ALU_TRA:
            ret = l;
            break;
        case ALU_TRB:
            ret = r;
            break;
        case ALU_COMA:
            ret = ~l;
            break;
        case ALU_COMB:
            ret = ~r;
            break;
        case ALU_CLR:
            ret = 0;
            break;
        case ALU_SET:
            ret = 0xffffffff;
            break;
        case ALU_NEGS: /* Negate if the previous result was negative. */
            ret = asp->cc_sr ? (0U - r) : r;
            break;
        case ALU_EXP:
            ret = up16(asp_exponent(l));
            break;

        case ALU_ASR:
            ret = asr32(l, 1);
            c   = l & 1;
            break;
        case ALU_LSR:
        case ALU_LSR2:
            ret = l >> 1;
            c   = l & 1;
            break;
        case ALU_ASL:
            ret = l << 1;
            c   = l >> 31;
            if (asp->mode != MODE_DBPR)
                v = (l & SIGN) && !(ret & SIGN) && ret;
            break;
        case ALU_LSL:
            ret = l << 1;
            c   = l >> 31;
            break;
        case ALU_SHL8:
            ret = l << 8;
            c   = (l >> 24) & 1;
            break;
        default: /* ALU_SHR8 */
            ret = l >> 8;
            break;
    }

    /* Shifts are not saturated. */
    if (asp->sat && v && (op != ALU_ASL))
        ret = (ret & SIGN) ? 0x7fffffff : SIGN;

    asp->cc_z   = !ret;
    asp->cc_sr  = ret >> 31;
    asp->cc_cr  = c;
    asp->cc_ovf = v;
    asp->cc_movf |= v;
    asp->cc_maovf |= v | ((ret >> 31) ^ ((ret >> 30) & 1));
    asp->f  = ret;
    *result = ret;
    return 1;
}

static void
asp_load_mul(asp_t *asp, const int load_m, const int load_n, const uint32_t m, const uint32_t n)
{
    /* The inputs can be protected from interrupt handlers. */
    if ((!load_m && !load_n) || (asp->irq_vector && !(asp->ctl & ASP_CTL_MUL_IRQ)))
        return;
    if (load_m)
        asp->m = m >> 16;
    if (load_n)
        asp->n = n >> 16;
    asp->mul_valid[0] = 1;
    asp->mul_pipe[0]  = (uint32_t) ((int64_t) ((asp->ctl & ASP_CTL_M_SIGNED) ? (int16_t) asp->m : asp->m)
                                    * ((asp->ctl & ASP_CTL_N_SIGNED) ? (int16_t) asp->n : asp->n));
    /* Two signed factors are fractions. */
    if ((asp->ctl & (ASP_CTL_M_SIGNED | ASP_CTL_N_SIGNED)) == (ASP_CTL_M_SIGNED | ASP_CTL_N_SIGNED))
        asp->mul_pipe[0] = (asp->mul_pipe[0] == 0x40000000) ? 0x7ffffffe : (asp->mul_pipe[0] << 1);
}

static void
asp_store_result(asp_t *asp, const int to_a, const uint32_t val)
{
    if (to_a)
        asp->a = val;
    else
        asp_fifo_push(asp, val);
}

static uint16_t
asp_status(const asp_t *asp)
{
    return (asp->cc_sr << 15) | (asp->cc_si << 14) | (asp->cc_cr << 13) | (asp->cc_ci << 12) | (asp->cc_z << 11) | (asp->cc_ovf << 10) | (asp->cc_movf << 9) | (asp->cc_maovf << 8) | (!asp->fifo_used << 6) | (asp->sat << 5) | (asp->mode << 3) | (asp->x_circ << 2) | (asp->y_circ << 1) | asp->irq_enable;
}

/* Interrupt handlers use the second set of A, B and T. */
static void
asp_set_control(asp_t *asp, const uint16_t val)
{
    if ((asp->ctl ^ val) & ASP_CTL_BANK) {
        const uint32_t used[3] = { asp->a, asp->b, asp->t };

        asp->a = asp->bank[0];
        asp->b = asp->bank[1];
        asp->t = asp->bank[2];
        memcpy(asp->bank, used, sizeof(used));
    }
    asp->ctl = val;
}

/* The multiplier, mode and transfer settings as one register. */
static uint16_t
asp_control(const asp_t *asp)
{
    return 0xc006 | (!asp->fifo_used << 6) | asp->ctl | (asp->sat << 5) | (asp->mode << 3) | asp->irq_enable;
}

/* Operation with indirect addressing. */
static void
asp_exec_opin(asp_t *asp, const uint32_t op)
{
    const int r_src = (op >> 27) & 3;
    const int l_src = (op >> 24) & 7;
    const int alu   = (op >> 17) & 31;
    const int dst   = (op >> 15) & 3;
    const int z_dst = (op >> 1) & 7;
    const int scale = (asp->mode == MODE_DBPR) ? 2 : 1;
    const int dx    = asp_steps[(op >> 4) & 3] * scale;
    const int dy    = asp_steps[(op >> 6) & 3] * scale;
    const int de    = asp_steps[(op >> 8) & 3] * scale;
    uint32_t  z;
    uint32_t  l;
    uint32_t  r;
    uint32_t  result;
    int       to_b;

    /* The pointers used. X and Y have a single address each, so if both
       pointers are used, the second one applies to all accesses. (Doing that
       in E, or reading and writing it at once, garbles the data on the chip.
       No known program does.) */
    const int use = asp_l_use[l_src] | asp_r_use[r_src] | asp_z_use[z_dst];

    if ((use & (USE_X0 | USE_X1)) == (USE_X0 | USE_X1))
        asp_set_x0(asp, asp->x1);
    if ((use & (USE_Y0 | USE_Y1)) == (USE_Y0 | USE_Y1))
        asp_set_y0(asp, asp->y1);

    /* The Z bus is sampled before the ALU writes back, and what it stores is
       already seen by this instruction's own reads. */
    switch ((op >> 12) & 7) {
        case 0:
            z = asp->f;
            break;
        case 1:
            z = asp_fifo_pop(asp);
            break;
        case 2:
            z = asp->a;
            break;
        case 3:
            z = asp->b;
            break;
        case 4:
            z = asp_read_t_z(asp);
            break;
        case 5: /* Condition codes, as ALU_LCCR loads them. */
            z = asp_dup16((asp_status(asp) & 0xff00) | 0x7f);
            break;
        default:
            z = 0xffffffff;
            break;
    }
    z = asp_z_half(asp, z);
    asp_write_z(asp, z_dst, z);
    if (op & 1)
        asp_load_t(asp, z);

    /* The RC register replaces the accumulator as well. */
    to_b = (alu == ALU_RCE) ? asp->rc_to_b : (dst == 3);

    l = asp_read_l(asp, l_src);
    r = asp_read_r(asp, r_src);

    if (asp_alu(asp, alu, (op & 0x800000) ? asp->p : l,
                (op & 0x400000) ? (to_b ? asp->b : asp->a) : r, &result)) {
        if (dst == 1)
            asp_fifo_push(asp, result);
        else if (dst) {
            if (to_b)
                asp->b = result;
            else
                asp->a = result;
        }
    }

    if (op & 0x20000000)
        asp_load_t(asp, l);

    asp_load_mul(asp, op & 0x800, op & 0x400, l, r);

    /* A pointer steps only if it was used. */
    if (use & (USE_X0 | USE_X1)) {
        const uint8_t ptr = asp_step_x(asp, (use & USE_X1) ? asp->x1 : asp_x0(asp), dx, !(use & USE_X1));

        if (use & USE_X0)
            asp_set_x0(asp, ptr);
        if (use & USE_X1)
            asp->x1 = ptr;
    }
    if (use & (USE_Y0 | USE_Y1)) {
        const uint8_t ptr = asp_step_y(asp, (use & USE_Y1) ? asp->y1 : asp_y0(asp), dy, !(use & USE_Y1));

        if (use & USE_Y0)
            asp_set_y0(asp, ptr);
        if (use & USE_Y1)
            asp->y1 = ptr;
    }
    if (use & (USE_E0 | USE_E1)) {
        const uint16_t ptr = asp_step_e(asp, (use & USE_E1) ? asp->e1 : asp_e0(asp), de, !(use & USE_E1));

        if (use & USE_E0)
            asp_set_e0(asp, ptr);
        if (use & USE_E1)
            asp->e1 = ptr;
    }
}

/* Operation with direct addressing. */
static void
asp_exec_opdi(asp_t *asp, const uint32_t op)
{
    const int      r_src = (op >> 27) & 3;
    const int      l_src = (op >> 24) & 7;
    const uint16_t addr  = (op >> 4) & 0xfff;
    const int      z_dst = (op >> 1) & 7;
    const uint32_t z     = asp_z_half(asp, (op & 0x800000) ? asp_fifo_pop(asp) : asp->f);
    uint32_t       l;
    uint32_t       r;
    uint32_t       result;

    if (op & 1) { /* Load a pointer. */
        const uint16_t val = z >> 16;

        switch (z_dst) {
            case 0:
                asp_set_x0(asp, val & 0xff);
                break;
            case 1:
                asp->x1 = val & 0xff;
                break;
            case 2:
                asp_set_y0(asp, val & 0x7f);
                break;
            case 3:
                asp->y1 = val & 0x7f;
                break;
            case 4:
                asp_set_e0(asp, val);
                break;
            case 5:
                asp->e1 = val & 0xfff;
                break;
            default:
                break;
        }
    } else if ((z_dst >= 6) && (l_src == 0))
        asp_store_x(asp, addr, z);
    else if (((z_dst & 6) == 2) && (l_src == 2))
        asp_store_y(asp, addr, z);
    else if (((z_dst & 6) == 4) && (l_src == 5))
        asp_store_e(asp, addr, z);
    else
        asp_write_z(asp, z_dst, z);

    l = asp_read_l_direct(asp, l_src, addr);
    if (op & 0x400000)
        r = asp->a;
    else if ((r_src == 0) && (l_src == 0))
        r = asp_load_x(asp, addr);
    else
        r = asp_read_r(asp, r_src);

    if (asp_alu(asp, (op >> 17) & 31, l, r, &result))
        asp_store_result(asp, op & 0x10000, result);
}

/* Operation with an immediate operand, which also loads the multiplier. */
static void
asp_exec_opim(asp_t *asp, const uint32_t op)
{
    const uint32_t l   = asp_read_l(asp, (op >> 24) & 7);
    const uint32_t imm = up16(op & 0xffff);
    uint32_t       r   = imm;
    uint32_t       result;

    if (op & 0x400000)
        r = asp->a;
    else if (asp->mode == MODE_DBPR)
        r |= op & 0xffff;

    if (asp_alu(asp, (op >> 17) & 31, (op & 0x800000) ? asp->p : l, r, &result))
        asp_store_result(asp, op & 0x10000, result);

    asp_load_mul(asp, 1, 1, l, imm);
}

/* Barrel shifter. */
static void
asp_exec_shift(asp_t *asp, const uint32_t op)
{
    const uint32_t src   = (op & 0x800000) ? asp->p : asp_read_l_direct(asp, (op >> 24) & 7, (op >> 4) & 0xfff);
    const int      count = (op & 8) ? asp->bsc : (((op >> 17) & 15) | ((op & 4) << 2));
    uint32_t       ret   = src;
    uint8_t        c     = 0;

    if (count) {
        c = (src >> (count - 1)) & 1;
        switch ((op >> 21) & 3) {
            case 0:
                ret = asr32(src, count);
                break;
            case 1:
                ret = src << count;
                c   = (src >> (32 - count)) & 1;
                break;
            case 2:
                ret = src >> count;
                break;
            default:
                ret = (src >> count) | (src << (32 - count));
                break;
        }
    }

    asp->f      = ret;
    asp->cc_z   = !ret;
    asp->cc_sr  = ret >> 31;
    asp->cc_cr  = c;
    asp->cc_ovf = 0;
    asp->cc_maovf |= (ret >> 31) ^ ((ret >> 30) & 1);
    asp_store_result(asp, op & 0x10000, ret);
}

/* Save a register. Unused bits of the short ones read as ones. */
static void
asp_exec_svr(asp_t *asp, const uint32_t op)
{
    const int      src   = (op >> 22) & 31;
    const uint32_t addr  = (op >> 4) & 0x3ffff;
    const int      z_dst = (op >> 1) & 7;
    uint32_t       val;

    switch (src) {
        case 0:
            val = asp_dup16(0xff00 | asp_x0(asp));
            break;
        case 1:
            val = asp_dup16(0xff00 | asp->x1);
            break;
        case 2:
            val = asp_dup16(0xff80 | asp_y0(asp));
            break;
        case 3:
            val = asp_dup16(0xff80 | asp->y1);
            break;
        case 4:
            val = asp_dup16(0xf000 | asp_e0(asp));
            break;
        case 5:
            val = asp_dup16(0xf000 | asp->e1);
            break;
        case 8:
            val = asp_dup16(0xff36 | asp->amr);
            break;
        case 9:
            val = asp_dup16(asp->loop.repeat);
            break;
        case 10:
            val = asp->a;
            break;
        case 11:
            val = asp_fifo_pop(asp);
            break;
        case 12:
            val = asp->f;
            break;
        case 13:
            val = asp_dup16(asp_status(asp));
            break;
        case 14:
            val = asp->b;
            break;
        case 16:
            val = 0xffffffff;
            break;
        case 17:
            val = asp_dup16(0xffc0 | (asp->x_circ << 2) | (asp->y_circ << 1) | asp->e_circ);
            break;
        case 19:
            val = asp_dup16(0xffe0 | asp->bsc);
            break;
        case 20:
            val = asp_dup16(asp_control(asp));
            break;
        case 21:
            val = asp_dup16(asp->save[asp->save_pos]);
            break;
        case 23: /* Taken off the save stack. */
            val = asp_dup16(asp->save[asp->save_pos]);
            asp->save_pos ^= 1;
            break;
        case 24:
        case 25:
        case 26:
        case 27:
        case 28:
        case 29:
        case 30:
            val = asp_read_t_z(asp);
            break;
        default: /* Not identified. */
            val = 0;
            break;
    }

    val = asp_z_half(asp, val);

    switch ((addr & ASP_PORT_CONTROL) ? 0 : ((addr >> 13) & 7)) {
        case 1:
            {
                const uint8_t count = (val >> 16) & 31;

                /* With the limit on, the count can only be lowered. */
                if (!asp->bsc_limit || (count < asp->bsc))
                    asp->bsc = count;
                break;
            }
        case 5:
            asp_set_control(asp, (val >> 16) & ASP_CTL_MASK);
            asp->sat        = (val >> 21) & 1;
            asp->mode       = (val >> 19) & 3;
            asp->irq_enable = (val >> 16) & 1;
            break;
        case 6:
            asp->x_circ = (val >> 18) & 1;
            asp->y_circ = (val >> 17) & 1;
            asp->e_circ = (val >> 16) & 1;
            break;
        case 7: /* Put on the save stack, which is two words deep. */
            asp->save_pos ^= 1;
            asp->save[asp->save_pos] = val >> 16;
            break;
        default:
            break;
    }

    if (addr & ASP_PORT_CONTROL) {
        if (asp->port_write)
            asp->port_write(asp->priv, ASP_PORT_CONTROL, val >> 16);
    } else if (z_dst == 6)
        asp_store_x(asp, (addr & 0x1ff) % ASP_XRAM_WORDS, val);
    else if (z_dst == 2)
        asp_store_y(asp, addr, val);
    else if (z_dst == 4)
        asp_store_e(asp, addr & 0xfff, val);

    if (op & 1)
        asp_load_t(asp, val);
}

static int
asp_condition(asp_t *asp, const uint32_t op)
{
    const int cond = (op >> 23) & 15;
    int       ret;

    switch (cond) {
        case 0:
            ret = 1;
            break;
        case 5:
            ret = asp->cc_sr;
            break;
        case 6:
            ret = asp->cc_cr;
            break;
        case 7:
            ret = asp->cc_ovf;
            break;
        case 8:
            ret = asp->cc_z;
            break;
        case 9:
            ret = asp->cc_si;
            break;
        case 10:
            ret = asp->cc_ci;
            break;
        case 11: /* Memorized overflow, cleared by the test. */
            ret          = asp->cc_movf;
            asp->cc_movf = 0;
            break;
        case 1:
        case 2:
        case 3:
        case 4: /* BE6, BE4, BE5 and BE3: a waiting interrupt, 5 to 2. The test cancels it. */
            ret = (asp->irq_pending >> (6 - cond)) & 1;
            asp->irq_pending &= ~(1 << (6 - cond));
            break;
        default:
            ret = (asp->cond >> cond) & 1;
            break;
    }

    return (op & 0x08000000) ? ret : !ret;
}

static void
asp_push(asp_t *asp)
{
    asp->stack[1] = asp->stack[0];
    asp->stack[0] = asp->pc;
}

static void
asp_pop(asp_t *asp)
{
    asp->pc       = asp->stack[0];
    asp->stack[0] = asp->stack[1];
}

/* Branch. The program counter already points to the next instruction. */
static void
asp_exec_branch(asp_t *asp, const uint32_t op)
{
    const int taken    = asp_condition(asp, op);
    const int computed = op & 0x20000000;
    const int step     = asp_steps[(op >> 4) & 3];
    uint32_t  target;

    if (computed && (op & 0x80000)) { /* Return from interrupt. */
        if (taken) {
            asp_pop(asp);
            if (asp->irq_vector) {
                asp->irq_vector = 0;
                asp->loop       = asp->main_loop;
                asp->loop.setup = 1; /* This instruction is not counted. */
            }
        }
        return;
    }

    switch ((op >> 12) & 7) {
        case 1:
            target = asp->f;
            break;
        case 2:
            target = asp->a;
            break;
        case 3:
            target = asp->b;
            break;
        case 4:
            target = asp->t;
            break;
        default:
            target = 0;
            break;
    }

    if (taken && (op & 0x400000))
        asp_push(asp);
    if (step)
        asp_set_x0(asp, asp_step_x(asp, asp_x0(asp), step, 1));
    if (op & 1)
        asp_load_t(asp, asp->f);

    if (!taken)
        return;

    if (!computed) {
        if (op & 0x10000000)
            asp_pop(asp);
        else
            asp->pc = (op >> 6) & (ASP_PRAM_WORDS - 1);
        return;
    }

    asp->pc = (target >> 16) & (ASP_PRAM_WORDS - 1);
}

/* Set up a hardware loop. One that is already running is replaced, and its
   start is kept unless there is a delay. */
static void
asp_start_loop(asp_t *asp, const int delay, const int length, const int repeat)
{
    asp_loop_t *loop    = &asp->loop;
    int         running = loop->active && !loop->delay;

    if (running && (loop->left == 1)) {
        if (loop->repeat)
            asp->pc = loop->start;
        else
            running = 0;
    }

    loop->active = 1;
    loop->setup  = 1;
    loop->delay  = delay;
    loop->length = length;
    loop->left   = length;
    loop->repeat = repeat;
    if (!running && !delay)
        loop->start = asp->pc;
}

/* Count one instruction. */
static inline void
asp_step_loop(asp_t *asp)
{
    asp_loop_t *loop = &asp->loop;

    if (loop->setup)
        loop->setup = 0;
    else if (loop->delay) {
        if (!--loop->delay)
            loop->start = asp->pc;
    } else if (!--loop->left) {
        if (loop->repeat) {
            loop->repeat--;
            loop->left = loop->length;
            asp->pc    = loop->start;
        } else
            loop->active = 0;
    }
}

/* Load registers with constants, and set the modes. */
static void
asp_exec_ini(asp_t *asp, const uint32_t op)
{
    const int      j_dst = (op >> 27) & 7;
    const uint8_t  j     = (op >> 12) & 0x7f;
    const uint16_t k     = op & 0xfff;
    const uint8_t  x     = (k & 0x7f) | ((k >> 1) & 0x80);

    if ((op >> 22) & 3)
        asp->mode = (op >> 22) & 3;
    asp->sat = (op >> 21) & 1;

    switch (j_dst) {
        case 0:
            asp->amr = j;
            break;
        case 2:
            asp_set_y0(asp, j);
            asp->y_circ = (op >> 19) & 1;
            break;
        case 3:
            asp->y1     = j;
            asp->y_circ = (op >> 19) & 1;
            break;
        case 5:
            if (op & 0x20000)
                asp->irq_enable = (op >> 16) & 1;
            break;
        case 6:
            asp->fifo_used = 0;
            break;
        default:
            break;
    }

    switch ((op >> 24) & 7) {
        case 0:
            asp_set_x0(asp, x);
            asp->x_circ = (k >> 7) & 1;
            break;
        case 1:
            asp->x1     = x;
            asp->x_circ = (k >> 7) & 1;
            break;
        case 2:
            asp_start_loop(asp, (j_dst == 1) ? (j & 15) : 0, (((op >> 15) & 16) | ((k >> 8) & 15)) + 1, k & 0xff);
            break;
        case 4:
            asp_set_e0(asp, k);
            break;
        case 5:
            asp->e1 = k;
            break;
        default:
            break;
    }
}

/* Load control registers. Most have a field of new values and one that selects
   the bits to change. */
static void
asp_exec_ctrl(asp_t *asp, const uint32_t op)
{
    /* Where bits 0 to 5 of 6821 are in the register. */
    static const uint16_t bits[6] = { ASP_CTL_MUL_IRQ, 0x1000, 0x0800, ASP_CTL_N_SIGNED, ASP_CTL_M_SIGNED, ASP_CTL_BANK };
    const uint8_t         val     = op >> 8;
    const uint8_t         sel     = op;
    uint16_t              ctl;

    switch ((op >> 16) & 0x3ff) {
        case 0x20 ... 0x23:
            ctl = asp->ctl;
            for (int i = 0; i < 6; i++) {
                if (sel & (1 << i))
                    ctl = (ctl & ~bits[i]) | ((val & (1 << i)) ? bits[i] : 0);
            }
            if (sel & 0x40)
                asp->fifo_used = 0;
            if (sel & 0x80)
                asp->sat = val >> 7;
            if (op & 0x10000)
                ctl = (op & 0x20000) ? (ctl | ASP_CTL_Z_LOW) : (ctl & ~ASP_CTL_Z_LOW);
            asp_set_control(asp, ctl);
            break;
        case 0x40:
            if (op & 0x80)
                asp->bsc = (op >> 11) & 31;
            if (op & 0x40)
                asp->bsc_limit = (op >> 10) & 1;
            break;
        case 0x60:
            if (op & 1)
                asp->x_circ = (op >> 4) & 1;
            if (op & 2)
                asp->y_circ = (op >> 5) & 1;
            if (op & 0x400)
                asp->e_circ = (op >> 14) & 1;
            break;
        case 0x80 ... 0x8f: /* Interrupts, which also attach the ASP to the audio ports. */
            asp->irq_mask = (asp->irq_mask & ~sel) | (val & sel);
            if (sel)
                asp->audio_mode = (asp->irq_mask << 8) | 1;
            if (op & 0x20000)
                asp->irq_enable = (op >> 16) & 1;
            break;
        default:
            break;
    }
}

/* The interrupts that are waiting and enabled, as bits by vector. Bits 4 to 7
   of the mask are vectors 2 to 5. */
static inline uint8_t
asp_irq_ready(const asp_t *asp)
{
    return asp->irq_enable ? (asp->irq_pending & (asp->irq_mask >> 2)) : 0;
}

/* Execute one instruction and return the number of cycles it took. */
static inline int
asp_exec(asp_t *asp)
{
    const int count = (asp->mode == MODE_DBPR) ? 2 : 1;
    uint32_t  op;

    if (asp->irq_pending && !asp->irq_vector && asp_irq_ready(asp)) {
        const uint8_t ready  = asp_irq_ready(asp);
        int           vector = ASP_VEC_ADC;

        while (!(ready & (1 << vector)))
            vector++;
        asp->irq_pending &= ~(1 << vector);
        asp->irq_vector = vector;
        /* Frozen during the handler, which can use a loop of its own. */
        asp->main_loop   = asp->loop;
        asp->loop.active = 0;
        asp_push(asp);
        asp->pc = vector;
    }

    op      = asp->pram[asp->pc & (ASP_PRAM_WORDS - 1)];
    asp->pc = (asp->pc & (ASP_PRAM_WORDS - 1)) + 1;

    if (!asp->irq_vector || (asp->ctl & ASP_CTL_MUL_IRQ)) {
        if (asp->mul_valid[1])
            asp->p = asp->mul_pipe[1];
        asp->mul_pipe[1]  = asp->mul_pipe[0];
        asp->mul_valid[1] = asp->mul_valid[0];
        asp->mul_valid[0] = 0;
    }

    switch (op >> 27) {
        case 0x00 ... 0x07:
            if (op)
                asp_exec_opin(asp, op);
            break;
        case 0x08 ... 0x0b:
            asp_exec_opdi(asp, op);
            break;
        case 0x0c:
            asp_exec_svr(asp, op);
            break;
        case 0x0d:
            if (!(op & 0x04000000))
                asp_exec_ctrl(asp, op);
            break;
        case 0x0e:
            asp_exec_opim(asp, op);
            break;
        case 0x0f:
            asp_exec_shift(asp, op);
            break;
        case 0x10 ... 0x15:
            asp_exec_branch(asp, op);
            break;
        case 0x18 ... 0x1f:
            asp_exec_ini(asp, op);
            break;
        default:
            break;
    }

    if (asp->loop.active)
        asp_step_loop(asp);

    return count;
}

int
asp_step(asp_t *asp)
{
    return asp_exec(asp);
}

/* Programs wait for an interrupt with a jump to itself. Nothing changes until
   one comes, apart from a product still on its way through the multiplier. */
static int
asp_idle(const asp_t *asp)
{
    const uint32_t op = asp->pram[asp->pc & (ASP_PRAM_WORDS - 1)];

    return ((op & 0xffc00031) == 0x88000000) && (((op >> 6) & (ASP_PRAM_WORDS - 1)) == asp->pc) && !asp->loop.active
        && !asp->mul_valid[0] && !asp->mul_valid[1] && (asp->irq_vector || !asp_irq_ready(asp));
}

void
asp_run(asp_t *asp, int count)
{
    while (count > 0) {
        const uint16_t pc = asp->pc;

        count -= asp_exec(asp);
        if ((asp->pc == pc) && asp_idle(asp))
            break;
    }
}

/* A handler is not interrupted. Its own interrupt is lost in the meantime,
   others wait for it to return. */
void
asp_irq(asp_t *asp, const int vector)
{
    if (asp->irq_vector != vector)
        asp->irq_pending |= 1 << vector;
}

/* Programs are uploaded with the bits of each byte scrambled. */
void
asp_pram_write(asp_t *asp, const uint16_t addr, const uint8_t val)
{
    const uint16_t pos   = addr & (ASP_PRAM_BYTES - 1);
    const int      shift = (pos & 3) * 8;
    const uint32_t plain = ((val & 0xa0) >> 5) | ((val & 0x50) >> 3) | ((val & 0x0a) << 3) | ((val & 0x05) << 5);

    asp->pram_raw[pos]  = val;
    asp->pram[pos >> 2] = (asp->pram[pos >> 2] & ~(0xffU << shift)) | (plain << shift);
}

/* Start the program from the beginning. Registers and memory keep their
   values, which Creative's two-part programs rely on. */
void
asp_start(asp_t *asp)
{
    asp->pc          = ASP_VEC_RESET;
    asp->loop.active = 0;
    asp->irq_pending = 1 << ASP_VEC_HOST_READ; /* From the upload. */
    asp->irq_vector  = 0;
    asp->irq_mask    = 0;
    asp->irq_enable  = 0;
    asp->mode        = MODE_REAL;
    asp->sat         = 0;
    asp_set_control(asp, ASP_CTL_M_SIGNED | ASP_CTL_N_SIGNED);
    asp->x_circ = 0;
    asp->y_circ = 0;
    asp->e_circ = 0;
}

void
asp_init(asp_t *asp)
{
    memset(asp, 0, sizeof(asp_t));

    asp_start(asp);
    asp->rc   = ALU_EXP;
    asp->cond = (1 << ASP_COND_BS1) | (1 << ASP_COND_BS2) | (1 << ASP_COND_RDYOIN);
}
