/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          TMS34010 instruction set, ported from MAME. TMS34020 opcodes
 *          are not decoded and run as on a TMS34010.
 *
 *          Literature: TMS34010 User's Guide, SPVU001A, 1988 (cited as
 *          "UG p. <printed> / PDF <page>").
 *
 * Authors: Alex Pasadyn, Zsolt Vasvari,
 *          skiretic
 *
 *          Parts based on code by Aaron Giles.
 *
 *          Copyright Alex Pasadyn, Zsolt Vasvari.
 *          Copyright 2026 skiretic.
 *
 *          This file is derived from MAME (src/devices/cpu/tms34010),
 *          which carries the following license:
 *
 *          Redistribution and use in source and binary forms, with or
 *          without modification, are permitted provided that the
 *          following conditions are met:
 *
 *          1. Redistributions of source code must retain the above
 *             copyright notice, this list of conditions and the following
 *             disclaimer.
 *
 *          2. Redistributions in binary form must reproduce the above
 *             copyright notice, this list of conditions and the following
 *             disclaimer in the documentation and/or other materials
 *             provided with the distribution.
 *
 *          3. Neither the name of the copyright holder nor the names of its
 *             contributors may be used to endorse or promote products
 *             derived from this software without specific prior written
 *             permission.
 *
 *          THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
 *          CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 *          INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 *          MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 *          DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
 *          CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 *          SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 *          LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF
 *          USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED
 *          AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 *          LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
 *          ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *          POSSIBILITY OF SUCH DAMAGE.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat_unused.h>
#include <86box/vid_tms34010.h>

#ifdef ENABLE_TMS34010_OPS_LOG
int tms34010_ops_do_log = ENABLE_TMS34010_OPS_LOG;

static void
tms34010_log(const char *fmt, ...)
{
    va_list ap;

    if (tms34010_ops_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tms34010_log(fmt, ...)
#endif

/* I/O registers */
#define IOREG(r)       (gsp->ioregs[r])
#define REG_DPYCTL     TMS34010_DPYCTL
#define REG_CONTROL    TMS34010_CONTROL
#define REG_INTPEND    TMS34010_INTPEND
#define REG_PSIZE      TMS34010_PSIZE
#define PBH()          (IOREG(REG_CONTROL) & 0x0100)
#define PBV()          (IOREG(REG_CONTROL) & 0x0200)
#define WINDOW_CHECKING() ((IOREG(REG_CONTROL) >> 6) & 0x03)

/* status register (UG p. 5-18 / PDF 85) */
#define STBIT_N   (1u << 31)
#define STBIT_C   (1 << 30)
#define STBIT_Z   (1 << 29)
#define STBIT_V   (1 << 28)
#define STBIT_P   (1 << 25)
#define STBIT_IE  (1 << 21)
#define STBIT_FE1 (1 << 11)
#define STBIT_FE0 (1 << 5)

#define N_FLAG()   (gsp->st & STBIT_N)
#define Z_FLAG()   (gsp->st & STBIT_Z)
#define C_FLAG()   (gsp->st & STBIT_C)
#define V_FLAG()   (gsp->st & STBIT_V)
#define P_FLAG()   (gsp->st & STBIT_P)
#define IE_FLAG()  (gsp->st & STBIT_IE)
#define FE0_FLAG() (gsp->st & STBIT_FE0)
#define FE1_FLAG() (gsp->st & STBIT_FE1)

/* register file: A0-A14 = regs[0..14], SP = regs[15], Bn = regs[30 - n] */
#define AREG(i)    (gsp->regs[i].reg)
#define AREG_XY(i) (gsp->regs[i].xy)
#define AREG_X(i)  (gsp->regs[i].xy.x)
#define AREG_Y(i)  (gsp->regs[i].xy.y)
#define BREG(i)    (gsp->regs[30 - (i)].reg)
#define BREG_XY(i) (gsp->regs[30 - (i)].xy)
#define BREG_X(i)  (gsp->regs[30 - (i)].xy.x)
#define BREG_Y(i)  (gsp->regs[30 - (i)].xy.y)
#define SP()       AREG(15)
#define FW(i)      ((gsp->st >> ((i) ? 6 : 0)) & 0x1f)
#define FWEX(i)    ((gsp->st >> ((i) ? 6 : 0)) & 0x3f)

/* opcode decode helpers */
#define SRCREG(O)     (((O) >> 5) & 0x0f)
#define DSTREG(O)     ((O) & 0x0f)
#define SKIP_WORD()   (gsp->pc += (2 << 3))
#define SKIP_LONG()   (gsp->pc += (4 << 3))
#define PARAM_K(O)    (((O) >> 5) & 0x1f)
#define PARAM_N(O)    ((O) & 0x1f)
#define PARAM_REL8(O) ((int8_t) (O))

/* Field size 0 in the status register means 32 bits (UG p. 5-18 /
   PDF 85). */
#define WFIELD0(a, b) tms34010_wfield(gsp, (a), (b), FW(0) ? FW(0) : 32)
#define WFIELD1(a, b) tms34010_wfield(gsp, (a), (b), FW(1) ? FW(1) : 32)
#define RFIELD0(a)    tms34010_rfield(gsp, (a), FW(0) ? FW(0) : 32, !!FE0_FLAG())
#define RFIELD1(a)    tms34010_rfield(gsp, (a), FW(1) ? FW(1) : 32, !!FE1_FLAG())
#define WPIXEL(a, b)  gsp->pixel_write(gsp, (a), (b))
#define RPIXEL(a)     gsp->pixel_read(gsp, (a))

/* implied operands, the B file (UG p. 5-5 / PDF 72) */
#define SADDR()    BREG(0)
#define SADDR_X()  BREG_X(0)
#define SADDR_Y()  BREG_Y(0)
#define SADDR_XY() BREG_XY(0)
#define SPTCH()    BREG(1)
#define DADDR()    BREG(2)
#define DADDR_X()  BREG_X(2)
#define DADDR_Y()  BREG_Y(2)
#define DADDR_XY() BREG_XY(2)
#define DPTCH()    BREG(3)
#define OFFSET()   BREG(4)
#define WSTART_X() BREG_X(5)
#define WSTART_Y() BREG_Y(5)
#define WEND_X()   BREG_X(6)
#define WEND_Y()   BREG_Y(6)
#define DYDX_X()   BREG_X(7)
#define DYDX_Y()   BREG_Y(7)
#define COLOR0()   BREG(8)
#define COLOR1()   BREG(9)
#define COUNT()    BREG(10)
#define INC1_X()   BREG_X(11)
#define INC1_Y()   BREG_Y(11)
#define INC2_X()   BREG_X(12)
#define INC2_Y()   BREG_Y(12)
#define PATTRN()   BREG(13)
#define TEMP()     BREG(14)

#define check_interrupt() tms34010_check_interrupt(gsp)
#define SET_ST(x)         do { gsp->st = (x); check_interrupt(); } while (0)
#define RESET_ST()        SET_ST(0x00000010)
#define PARAM_WORD()        param_word(gsp)
#define PARAM_LONG()        param_long(gsp)
#define PARAM_WORD_NO_INC() ((int16_t) tms34010_read_word(gsp, gsp->pc))
#define PARAM_LONG_NO_INC() param_long_no_inc(gsp)
#define RLONG(a)          tms34010_rfield(gsp, (a), 32, 0)
#define WLONG(a, b)       tms34010_wfield(gsp, (a), (b), 32)
#define RBYTE(a)          tms34010_rfield(gsp, (a), 8, 0)
#define WBYTE(a, b)       tms34010_wfield(gsp, (a), (b), 8)
#define PUSH(x)           push(gsp, (x))
#define POP()             pop(gsp)

static inline int16_t
param_word(tms34010_t *gsp)
{
    uint32_t pc = gsp->pc;

    gsp->pc += 2 << 3;
    return tms34010_read_word(gsp, pc);
}

static inline int32_t
param_long(tms34010_t *gsp)
{
    uint32_t pc = gsp->pc;
    uint32_t lo;

    gsp->pc += 4 << 3;
    lo = tms34010_read_word(gsp, pc);
    return lo | ((uint32_t) tms34010_read_word(gsp, pc + 16) << 16);
}

static inline int32_t
param_long_no_inc(tms34010_t *gsp)
{
    uint32_t lo = tms34010_read_word(gsp, gsp->pc);

    return lo | ((uint32_t) tms34010_read_word(gsp, gsp->pc + 16) << 16);
}

static inline void
push(tms34010_t *gsp, uint32_t data)
{
    SP() -= 0x20;
    WLONG(SP(), data);
}

static inline int32_t
pop(tms34010_t *gsp)
{
    int32_t ret = RLONG(SP());

    SP() += 0x20;
    return ret;
}

/* Window check for one PIXT or DRAV pixel at an XY address (UG 7.10.1-7.10.3,
   p. 7-26..7-27 / PDF 171-172). V is 1 for a pixel outside the window.
   Mode 1 never writes and requests the window violation interrupt for a
   pixel inside; mode 2 writes a pixel inside and requests the interrupt
   for one outside; mode 3 writes only inside. Returns whether to write. */
static int
window_pixel(tms34010_t *gsp, tms34010_xy_t xy)
{
    int inside = (xy.x >= WSTART_X()) && (xy.x <= WEND_X()) && (xy.y >= WSTART_Y()) && (xy.y <= WEND_Y());
    int mode   = WINDOW_CHECKING();

    gsp->st &= ~STBIT_V;
    if (!inside)
        gsp->st |= STBIT_V;

    if (((mode == 1) && inside) || ((mode == 2) && !inside)) {
        IOREG(REG_INTPEND) |= TMS34010_WV;
        check_interrupt();
        return 0;
    }
    return (mode != 1) && inside;
}

/***************************************************************************
    MISC MACROS
***************************************************************************/

/* Register arithmetic wraps at 32 bits; doing it unsigned keeps it defined
   in C. */
#define WADD(a, b) ((int32_t) ((uint32_t) (a) + (uint32_t) (b)))
#define WSUB(a, b) ((int32_t) ((uint32_t) (a) - (uint32_t) (b)))

#define ZEXTEND(val,width) if (width) (val) &= ((uint32_t)0xffffffff >> (32 - (width)))
#define SEXTEND(val,width) if (width) (val) = (int32_t)((uint32_t)(val) << (32 - (width))) >> (32 - (width))

#define SXYTOL(val)   ((((int16_t)(val).y * gsp->convsp) + (int32_t)((uint32_t)(int32_t)(int16_t)(val).x << gsp->pixelshift)) + OFFSET())
#define DXYTOL(val)   ((((int16_t)(val).y * gsp->convdp) + (int32_t)((uint32_t)(int32_t)(int16_t)(val).x << gsp->pixelshift)) + OFFSET())

#define COUNT_CYCLES(x)   gsp->icount -= x
#define COUNT_UNKNOWN_CYCLES(x) COUNT_CYCLES(x)

#define CORRECT_ODD_PC(x) do { if (gsp->pc & 0x0f) tms34010_log("%s to PC=%08X\n", x, gsp->pc); gsp->pc &= ~0x0f; } while (0)



/***************************************************************************
    FLAG HANDLING MACROS
***************************************************************************/

#define SIGN(val)           ((val) & 0x80000000)

#define CLR_Z()                gsp->st &= ~STBIT_Z
#define CLR_V()                gsp->st &= ~STBIT_V
#define CLR_C()                gsp->st &= ~STBIT_C
#define CLR_N()                gsp->st &= ~STBIT_N
#define CLR_NZ()               gsp->st &= ~(STBIT_N | STBIT_Z)
#define CLR_CZ()               gsp->st &= ~(STBIT_C | STBIT_Z)
#define CLR_ZV()               gsp->st &= ~(STBIT_Z | STBIT_V)
#define CLR_NZV()              gsp->st &= ~(STBIT_N | STBIT_Z | STBIT_V)
#define CLR_NCZ()              gsp->st &= ~(STBIT_N | STBIT_C | STBIT_Z)
#define CLR_NCZV()             gsp->st &= ~(STBIT_N | STBIT_C | STBIT_Z | STBIT_V)

#define SET_V_BIT_LO(val,bit) gsp->st |= ((val) << (28 - (bit))) & STBIT_V
#define SET_V_BIT_HI(val,bit) gsp->st |= ((val) >> ((bit) - 28)) & STBIT_V
#define SET_V_LOG(val)        gsp->st |= (val) << 28
#define SET_Z_BIT_LO(val,bit) gsp->st |= ((val) << (29 - (bit))) & STBIT_Z
#define SET_Z_BIT_HI(val,bit) gsp->st |= ((val) >> ((bit) - 29)) & STBIT_Z
#define SET_Z_LOG(val)        gsp->st |= (val) << 29
#define SET_C_BIT_LO(val,bit) gsp->st |= ((val) << (30 - (bit))) & STBIT_C
#define SET_C_BIT_HI(val,bit) gsp->st |= ((val) >> ((bit) - 30)) & STBIT_C
#define SET_C_LOG(val)        gsp->st |= (val) << 30
#define SET_N_BIT(val,bit)    gsp->st |= ((val) << (31 - (bit))) & STBIT_N
#define SET_N_LOG(val)        gsp->st |= (val) << 31

#define SET_Z_VAL(val)        SET_Z_LOG((val) == 0)
#define SET_N_VAL(val)        SET_N_BIT(val, 31)
#define SET_NZ_VAL(val)       SET_Z_VAL(val); SET_N_VAL(val)
#define SET_V_SUB(a,b,r)      SET_V_BIT_HI(((a) ^ (b)) & ((a) ^ (r)), 31)
#define SET_V_ADD(a,b,r)      SET_V_BIT_HI(~((a) ^ (b)) & ((a) ^ (r)), 31)
#define SET_C_SUB(a,b)        SET_C_LOG((uint32_t)(b) > (uint32_t)(a))
#define SET_C_ADD(a,b)        SET_C_LOG((uint32_t)~(a) < (uint32_t)(b))
#define SET_NZV_SUB(a,b,r)    SET_NZ_VAL(r); SET_V_SUB(a,b,r)
#define SET_NZCV_SUB(a,b,r)   SET_NZV_SUB(a,b,r); SET_C_SUB(a,b)
#define SET_NZCV_ADD(a,b,r)   SET_NZ_VAL(r); SET_V_ADD(a,b,r); SET_C_ADD(a,b)

static const uint8_t fw_inc[32] = { 32,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31 };


/***************************************************************************
    UNIMPLEMENTED INSTRUCTION
***************************************************************************/

static void unimpl(tms34010_t *gsp, uint16_t op)
{
    /* Not all illegal opcodes cause TRAP 30 exceptions on TMS34010, and some games only work because of this: */

    /* 9 Ball Shootout calls to FFDF7468, expecting it */
    /* to execute the next instruction from FFDF7470 */
    /* but the instruction at FFDF7460 is an 0x0001 */

    /* Super High Impact executes 0x0007 at various entry points */

    tms34010_log("TMS34010 reserved opcode %04Xh encountered at %08x\n", op, gsp->ppc);
    COUNT_CYCLES(1);
}

static void illop(tms34010_t *gsp, uint16_t op)
{
    PUSH(gsp->pc);
    PUSH(gsp->st);
    RESET_ST();
    gsp->pc = RLONG(0xfffffc20);
    COUNT_UNKNOWN_CYCLES(16);

}


/***************************************************************************
    X/Y OPERATIONS
***************************************************************************/

#define ADD_XY(R)                               \
{                                               \
    tms34010_xy_t  a =  R##REG_XY(SRCREG(op));                 \
    tms34010_xy_t *b = &R##REG_XY(DSTREG(op));                 \
    CLR_NCZV();                                  \
    b->x += a.x;                                \
    b->y += a.y;                                \
    SET_N_LOG(b->x == 0);                      \
    SET_C_BIT_LO(b->y, 15);                        \
    SET_Z_LOG(b->y == 0);                      \
    SET_V_BIT_LO(b->x, 15);                        \
    COUNT_CYCLES(1);                            \
}
static void add_xy_a(tms34010_t *gsp, uint16_t op) { ADD_XY(A); }
static void add_xy_b(tms34010_t *gsp, uint16_t op) { ADD_XY(B); }

#define SUB_XY(R)                               \
{                                               \
    tms34010_xy_t  a =  R##REG_XY(SRCREG(op));                 \
    tms34010_xy_t *b = &R##REG_XY(DSTREG(op));                 \
    CLR_NCZV();                                  \
    SET_N_LOG(a.x == b->x);                        \
    SET_C_LOG(a.y > b->y);                     \
    SET_Z_LOG(a.y == b->y);                        \
    SET_V_LOG(a.x > b->x);                     \
    b->x -= a.x;                                \
    b->y -= a.y;                                \
    COUNT_CYCLES(1);                            \
}
static void sub_xy_a(tms34010_t *gsp, uint16_t op) { SUB_XY(A); }
static void sub_xy_b(tms34010_t *gsp, uint16_t op) { SUB_XY(B); }

#define CMP_XY(R)                               \
{                                               \
    int16_t res;                                  \
    tms34010_xy_t a = R##REG_XY(DSTREG(op));                   \
    tms34010_xy_t b = R##REG_XY(SRCREG(op));                   \
    CLR_NCZV();                                  \
    res = a.x-b.x;                              \
    SET_N_LOG(res == 0);                       \
    SET_V_BIT_LO(res, 15);                     \
    res = a.y-b.y;                              \
    SET_Z_LOG(res == 0);                       \
    SET_C_BIT_LO(res, 15);                     \
    COUNT_CYCLES(1);                            \
}
static void cmp_xy_a(tms34010_t *gsp, uint16_t op) { CMP_XY(A); }
static void cmp_xy_b(tms34010_t *gsp, uint16_t op) { CMP_XY(B); }

#define CPW(R)                                  \
{                                               \
    int32_t res = 0;                              \
    int16_t x = R##REG_X(SRCREG(op));                 \
    int16_t y = R##REG_Y(SRCREG(op));                 \
                                                \
    CLR_V();                                     \
    res |= ((WSTART_X() > x) ? 0x20  : 0);       \
    res |= ((x > WEND_X())   ? 0x40  : 0);       \
    res |= ((WSTART_Y() > y) ? 0x80  : 0);       \
    res |= ((y > WEND_Y())   ? 0x100 : 0);       \
    R##REG(DSTREG(op)) = res;                       \
    SET_V_LOG(res != 0);                       \
    COUNT_CYCLES(1);                            \
}
static void cpw_a(tms34010_t *gsp, uint16_t op) { CPW(A); }
static void cpw_b(tms34010_t *gsp, uint16_t op) { CPW(B); }

/* TODO: Handle cycles properly, currently we assume power of two */
#define CVXYL(R)                                    \
{                                                   \
    R##REG(DSTREG(op)) = DXYTOL(R##REG_XY(SRCREG(op)));     \
    COUNT_CYCLES(3);                                \
}
static void cvxyl_a(tms34010_t *gsp, uint16_t op) { CVXYL(A); }
static void cvxyl_b(tms34010_t *gsp, uint16_t op) { CVXYL(B); }

#define MOVX(R)                                     \
{                                                   \
    R##REG(DSTREG(op)) = (R##REG(DSTREG(op)) & 0xffff0000) | (uint16_t)R##REG(SRCREG(op));    \
    COUNT_CYCLES(1);                                                                    \
}
static void movx_a(tms34010_t *gsp, uint16_t op) { MOVX(A); }
static void movx_b(tms34010_t *gsp, uint16_t op) { MOVX(B); }

#define MOVY(R)                                     \
{                                                   \
    R##REG(DSTREG(op)) = (R##REG(SRCREG(op)) & 0xffff0000) | (uint16_t)R##REG(DSTREG(op));    \
    COUNT_CYCLES(1);                                                                    \
}
static void movy_a(tms34010_t *gsp, uint16_t op) { MOVY(A); }
static void movy_b(tms34010_t *gsp, uint16_t op) { MOVY(B); }



/***************************************************************************
    PIXEL TRANSFER OPERATIONS
***************************************************************************/

#define PIXT_RI(R)                                  \
{                                                   \
    WPIXEL(R##REG(DSTREG(op)),R##REG(SRCREG(op)));  \
    COUNT_UNKNOWN_CYCLES(2);                        \
}
static void pixt_ri_a(tms34010_t *gsp, uint16_t op) { PIXT_RI(A); }
static void pixt_ri_b(tms34010_t *gsp, uint16_t op) { PIXT_RI(B); }

#define PIXT_RIXY(R)                                                                \
{                                                                                   \
    if (WINDOW_CHECKING() != 0)                                                      \
    {                                                                               \
        if (!window_pixel(gsp, R##REG_XY(DSTREG(op))))                              \
            goto skip;                                                              \
    }                                                                               \
    WPIXEL(DXYTOL(R##REG_XY(DSTREG(op))),R##REG(SRCREG(op)));                               \
skip:                                                                               \
    COUNT_UNKNOWN_CYCLES(4);                                                        \
}
static void pixt_rixy_a(tms34010_t *gsp, uint16_t op) { PIXT_RIXY(A); }
static void pixt_rixy_b(tms34010_t *gsp, uint16_t op) { PIXT_RIXY(B); }

#define PIXT_IR(R)                                  \
{                                                   \
    int32_t temp = RPIXEL(R##REG(SRCREG(op)));            \
    CLR_V();                                         \
    R##REG(DSTREG(op)) = temp;                          \
    SET_V_LOG(temp != 0);                          \
    COUNT_CYCLES(4);                                \
}
static void pixt_ir_a(tms34010_t *gsp, uint16_t op) { PIXT_IR(A); }
static void pixt_ir_b(tms34010_t *gsp, uint16_t op) { PIXT_IR(B); }

#define PIXT_II(R)                                  \
{                                                   \
    WPIXEL(R##REG(DSTREG(op)),RPIXEL(R##REG(SRCREG(op))));  \
    COUNT_UNKNOWN_CYCLES(4);                        \
}
static void pixt_ii_a(tms34010_t *gsp, uint16_t op) { PIXT_II(A); }
static void pixt_ii_b(tms34010_t *gsp, uint16_t op) { PIXT_II(B); }

#define PIXT_IXYR(R)                                \
{                                                   \
    int32_t temp = RPIXEL(SXYTOL(R##REG_XY(SRCREG(op)))); \
    CLR_V();                                         \
    R##REG(DSTREG(op)) = temp;                          \
    SET_V_LOG(temp != 0);                          \
    COUNT_CYCLES(6);                                \
}
static void pixt_ixyr_a(tms34010_t *gsp, uint16_t op) { PIXT_IXYR(A); }
static void pixt_ixyr_b(tms34010_t *gsp, uint16_t op) { PIXT_IXYR(B); }

#define PIXT_IXYIXY(R)                                                              \
{                                                                                   \
    if (WINDOW_CHECKING() != 0)                                                      \
    {                                                                               \
        if (!window_pixel(gsp, R##REG_XY(DSTREG(op))))                              \
            goto skip;                                                              \
    }                                                                               \
    WPIXEL(DXYTOL(R##REG_XY(DSTREG(op))),RPIXEL(SXYTOL(R##REG_XY(SRCREG(op)))));            \
skip:                                                                               \
    COUNT_UNKNOWN_CYCLES(7);                                                        \
}
static void pixt_ixyixy_a(tms34010_t *gsp, uint16_t op) { PIXT_IXYIXY(A); }
static void pixt_ixyixy_b(tms34010_t *gsp, uint16_t op) { PIXT_IXYIXY(B); }

#define DRAV(R)                                                                     \
{                                                                                   \
    if (WINDOW_CHECKING() != 0)                                                      \
    {                                                                               \
        if (!window_pixel(gsp, R##REG_XY(DSTREG(op))))                              \
            goto skip;                                                              \
    }                                                                               \
    WPIXEL(DXYTOL(R##REG_XY(DSTREG(op))),COLOR1());                                      \
skip:                                                                               \
    R##REG_X(DSTREG(op)) += R##REG_X(SRCREG(op));                                           \
    R##REG_Y(DSTREG(op)) += R##REG_Y(SRCREG(op));                                           \
    COUNT_UNKNOWN_CYCLES(4);                                                        \
}
static void drav_a(tms34010_t *gsp, uint16_t op) { DRAV(A); }
static void drav_b(tms34010_t *gsp, uint16_t op) { DRAV(B); }



/***************************************************************************
    ARITHMETIC OPERATIONS
***************************************************************************/

#define ABS_OP(R)                                              \
{                                                           \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t r = WSUB(0, *rd);                                      \
    CLR_NZV();                                               \
    if (r > 0) *rd = r;                                     \
    SET_NZ_VAL(r);                                         \
    SET_V_LOG(r == (int32_t)0x80000000);                     \
    COUNT_CYCLES(1);                                        \
}
static void abs_a(tms34010_t *gsp, uint16_t op) { ABS_OP(A); }
static void abs_b(tms34010_t *gsp, uint16_t op) { ABS_OP(B); }

#define ADD(R)                                              \
{                                                           \
    int32_t a = R##REG(SRCREG(op));                               \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t b = *rd;                                          \
    int32_t r = WADD(a, b);                                        \
    CLR_NCZV();                                              \
    *rd = r;                                                \
    SET_NZCV_ADD(a,b,r);                                    \
    COUNT_CYCLES(1);                                        \
}
static void add_a(tms34010_t *gsp, uint16_t op) { ADD(A); }
static void add_b(tms34010_t *gsp, uint16_t op) { ADD(B); }

/* The carry out counts the incoming C bit too (UG p. 12-37 / PDF 310). */
#define ADDC(R)                                             \
{                                                           \
    int32_t a = R##REG(SRCREG(op));                               \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t b = *rd;                                          \
    uint64_t sum = (uint64_t)(uint32_t)a + (uint32_t)b + (C_FLAG() ? 1 : 0); \
    int32_t r = (int32_t)(uint32_t)sum;                       \
    CLR_NCZV();                                              \
    *rd = r;                                                \
    SET_NZ_VAL(r); SET_V_ADD(a,b,r); SET_C_LOG((uint32_t)(sum >> 32)); \
    COUNT_CYCLES(1);                                        \
}
static void addc_a(tms34010_t *gsp, uint16_t op) { ADDC(A); }
static void addc_b(tms34010_t *gsp, uint16_t op) { ADDC(B); }

#define ADDI_W(R)                                           \
{                                                           \
    int32_t a = PARAM_WORD();                              \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t b = *rd;                                          \
    int32_t r = WADD(a, b);                                        \
    CLR_NCZV();                                              \
    *rd = r;                                                \
    SET_NZCV_ADD(a,b,r);                                    \
    COUNT_CYCLES(2);                                        \
}
static void addi_w_a(tms34010_t *gsp, uint16_t op) { ADDI_W(A); }
static void addi_w_b(tms34010_t *gsp, uint16_t op) { ADDI_W(B); }

#define ADDI_L(R)                                           \
{                                                           \
    int32_t a = PARAM_LONG();                              \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t b = *rd;                                          \
    int32_t r = WADD(a, b);                                        \
    CLR_NCZV();                                              \
    *rd = r;                                                \
    SET_NZCV_ADD(a,b,r);                                    \
    COUNT_CYCLES(3);                                        \
}
static void addi_l_a(tms34010_t *gsp, uint16_t op) { ADDI_L(A); }
static void addi_l_b(tms34010_t *gsp, uint16_t op) { ADDI_L(B); }

#define ADDK(R)                                             \
{                                                           \
    int32_t a = fw_inc[PARAM_K(op)];                              \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t b = *rd;                                          \
    int32_t r = WADD(a, b);                                        \
    CLR_NCZV();                                              \
    *rd = r;                                                \
    SET_NZCV_ADD(a,b,r);                                    \
    COUNT_CYCLES(1);                                        \
}
static void addk_a(tms34010_t *gsp, uint16_t op) { ADDK(A); }
static void addk_b(tms34010_t *gsp, uint16_t op) { ADDK(B); }

#define AND(R)                                              \
{                                                           \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    CLR_Z();                                                 \
    *rd &= R##REG(SRCREG(op));                                  \
    SET_Z_VAL(*rd);                                            \
    COUNT_CYCLES(1);                                        \
}
static void and_a(tms34010_t *gsp, uint16_t op) { AND(A); }
static void and_b(tms34010_t *gsp, uint16_t op) { AND(B); }

#define ANDI(R)                                             \
{                                                           \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    CLR_Z();                                                 \
    *rd &= ~PARAM_LONG();                                \
    SET_Z_VAL(*rd);                                            \
    COUNT_CYCLES(3);                                        \
}
static void andi_a(tms34010_t *gsp, uint16_t op) { ANDI(A); }
static void andi_b(tms34010_t *gsp, uint16_t op) { ANDI(B); }

#define ANDN(R)                                             \
{                                                           \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    CLR_Z();                                                 \
    *rd &= ~R##REG(SRCREG(op));                                 \
    SET_Z_VAL(*rd);                                            \
    COUNT_CYCLES(1);                                        \
}
static void andn_a(tms34010_t *gsp, uint16_t op) { ANDN(A); }
static void andn_b(tms34010_t *gsp, uint16_t op) { ANDN(B); }

#define BTST_K(R)                                           \
{                                                           \
    int bit = 31 - PARAM_K(op);                                 \
    CLR_Z();                                                 \
    if (bit <= 29)                                          \
        SET_Z_BIT_LO(~R##REG(DSTREG(op)), bit);                    \
    else                                                    \
        SET_Z_BIT_HI(~R##REG(DSTREG(op)), bit);                    \
    COUNT_CYCLES(1);                                        \
}
static void btst_k_a(tms34010_t *gsp, uint16_t op) { BTST_K(A); }
static void btst_k_b(tms34010_t *gsp, uint16_t op) { BTST_K(B); }

#define BTST_R(R)                                           \
{                                                           \
    int bit = R##REG(SRCREG(op)) & 0x1f;                        \
    CLR_Z();                                                 \
    if (bit <= 29)                                          \
        SET_Z_BIT_LO(~R##REG(DSTREG(op)), bit);                    \
    else                                                    \
        SET_Z_BIT_HI(~R##REG(DSTREG(op)), bit);                    \
    COUNT_CYCLES(2);                                        \
}
static void btst_r_a(tms34010_t *gsp, uint16_t op) { BTST_R(A); }
static void btst_r_b(tms34010_t *gsp, uint16_t op) { BTST_R(B); }

static void clrc(tms34010_t *gsp, uint16_t op)
{
    CLR_C();
    COUNT_CYCLES(1);
}

#define CMP(R)                                              \
{                                                           \
    int32_t *rs = &R##REG(SRCREG(op));                            \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t r = WSUB(*rd, *rs);                                    \
    CLR_NCZV();                                              \
    SET_NZCV_SUB(*rd,*rs,r);                                \
    COUNT_CYCLES(1);                                        \
}
static void cmp_a(tms34010_t *gsp, uint16_t op) { CMP(A); }
static void cmp_b(tms34010_t *gsp, uint16_t op) { CMP(B); }

#define CMPI_W(R)                                           \
{                                                           \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t t = (int16_t)~PARAM_WORD();                      \
    int32_t r = WSUB(*rd, t);                                      \
    CLR_NCZV();                                              \
    SET_NZCV_SUB(*rd,t,r);                                  \
    COUNT_CYCLES(2);                                        \
}
static void cmpi_w_a(tms34010_t *gsp, uint16_t op) { CMPI_W(A); }
static void cmpi_w_b(tms34010_t *gsp, uint16_t op) { CMPI_W(B); }

#define CMPI_L(R)                                           \
{                                                           \
    int32_t *rd = &R##REG(DSTREG(op));                            \
    int32_t t = ~PARAM_LONG();                             \
    int32_t r = WSUB(*rd, t);                                      \
    CLR_NCZV();                                              \
    SET_NZCV_SUB(*rd,t,r);                                  \
    COUNT_CYCLES(3);                                        \
}
static void cmpi_l_a(tms34010_t *gsp, uint16_t op) { CMPI_L(A); }
static void cmpi_l_b(tms34010_t *gsp, uint16_t op) { CMPI_L(B); }

static void dint(tms34010_t *gsp, uint16_t op)
{
    gsp->st &= ~STBIT_IE;
    COUNT_CYCLES(3);
}

/* A quotient that does not fit in 32 bits sets V and leaves the registers
   alone (UG p. 12-63..12-64 / PDF 336-337). Dividing the most negative
   value by -1 is such a case; it is caught before the host divide, which
   may trap on it. */
#define DIVS(R)                                             \
{                                                           \
    int32_t *rs  = &R##REG(SRCREG(op));                           \
    int32_t *rd1 = &R##REG(DSTREG(op));                           \
    CLR_NZV();                                               \
    if (!(DSTREG(op) & 1))                                      \
    {                                                       \
        if (!*rs)                                           \
        {                                                   \
            SET_V_LOG(1);                                  \
        }                                                   \
        else                                                \
        {                                                   \
            int32_t *rd2 = &R##REG(DSTREG(op)+1);                 \
            int64_t dividend = (int64_t)(((uint64_t)(uint32_t)*rd1 << 32) | (uint32_t)*rd2); \
            if ((*rs == -1) && (dividend == INT64_MIN))       \
            {                                               \
                SET_V_LOG(1);                              \
            }                                               \
            else                                            \
            {                                               \
                int64_t quotient = dividend / *rs;            \
                int32_t remainder = dividend % *rs;           \
                if ((int64_t)(int32_t)quotient != quotient) \
                {                                           \
                    SET_V_LOG(1);                          \
                }                                           \
                else                                        \
                {                                           \
                    *rd1 = quotient;                        \
                    *rd2 = remainder;                       \
                    SET_NZ_VAL(*rd1);                      \
                }                                           \
            }                                               \
        }                                                   \
        COUNT_CYCLES(40);                                   \
    }                                                       \
    else                                                    \
    {                                                       \
        if (!*rs || ((*rs == -1) && (*rd1 == INT32_MIN)))   \
        {                                                   \
            SET_V_LOG(1);                                  \
        }                                                   \
        else                                                \
        {                                                   \
            *rd1 /= *rs;                                    \
            SET_NZ_VAL(*rd1);                              \
        }                                                   \
        COUNT_CYCLES(39);                                   \
    }                                                       \
}
static void divs_a(tms34010_t *gsp, uint16_t op) { DIVS(A); }
static void divs_b(tms34010_t *gsp, uint16_t op) { DIVS(B); }

#define DIVU(R)                                             \
{                                                           \
    int32_t *rs  = &R##REG(SRCREG(op));                           \
    int32_t *rd1 = &R##REG(DSTREG(op));                           \
    CLR_ZV();                                                    \
    if (!(DSTREG(op) & 1))                                      \
    {                                                       \
        if (!*rs)                                           \
        {                                                   \
            SET_V_LOG(1);                                  \
        }                                                   \
        else                                                \
        {                                                   \
            int32_t *rd2 = &R##REG(DSTREG(op)+1);                 \
            uint64_t dividend  = ((uint64_t)*rd1 << 32) | (uint32_t)*rd2; \
            uint64_t quotient  = dividend / (uint32_t)*rs;      \
            uint32_t remainder = dividend % (uint32_t)*rs;      \
            if (quotient > 0xffffffff)                      \
            {                                               \
                SET_V_LOG(1);                              \
            }                                               \
            else                                            \
            {                                               \
                *rd1 = quotient;                            \
                *rd2 = remainder;                           \
                SET_Z_VAL(*rd1);                           \
            }                                               \
        }                                                   \
    }                                                       \
    else                                                    \
    {                                                       \
        if (!*rs)                                           \
        {                                                   \
            SET_V_LOG(1);                                  \
        }                                                   \
        else                                                \
        {                                                   \
            *rd1 = (uint32_t)*rd1 / (uint32_t)*rs;              \
            SET_Z_VAL(*rd1);                               \
        }                                                   \
    }                                                       \
    COUNT_CYCLES(37);                                       \
}
static void divu_a(tms34010_t *gsp, uint16_t op) { DIVU(A); }
static void divu_b(tms34010_t *gsp, uint16_t op) { DIVU(B); }

static void eint(tms34010_t *gsp, uint16_t op)
{
    gsp->st |= STBIT_IE;
    check_interrupt();
    COUNT_CYCLES(3);
}

#define EXGF(F,R)                                               \
{                                                               \
    uint8_t shift = F ? 6 : 0;                                    \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    uint32_t temp = (gsp->st >> shift) & 0x3f;                    \
    gsp->st &= ~(0x3f << shift);                                \
    gsp->st |= (*rd & 0x3f) << shift;                           \
    *rd = temp;                                                 \
    COUNT_CYCLES(1);                                            \
}
static void exgf0_a(tms34010_t *gsp, uint16_t op) { EXGF(0,A); }
static void exgf0_b(tms34010_t *gsp, uint16_t op) { EXGF(0,B); }
static void exgf1_a(tms34010_t *gsp, uint16_t op) { EXGF(1,A); }
static void exgf1_b(tms34010_t *gsp, uint16_t op) { EXGF(1,B); }

#define LMO(R)                                                  \
{                                                               \
    uint32_t res = 0;                                             \
    uint32_t rs  = R##REG(SRCREG(op));                                \
        int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_Z();                                                     \
    SET_Z_VAL(rs);                                             \
    if (rs)                                                     \
    {                                                           \
        while (!(rs & 0x80000000))                              \
        {                                                       \
            res++;                                              \
            rs <<= 1;                                           \
        }                                                       \
    }                                                           \
    *rd = res;                                                  \
    COUNT_CYCLES(1);                                            \
}
static void lmo_a(tms34010_t *gsp, uint16_t op) { LMO(A); }
static void lmo_b(tms34010_t *gsp, uint16_t op) { LMO(B); }

#define MMFM(R)                                                 \
{                                                               \
    int32_t i;                                                    \
    uint16_t l = (uint16_t) PARAM_WORD();                        \
    COUNT_CYCLES(3);                                            \
    {                                                           \
        int32_t rd = DSTREG(op);                                      \
        for (i = 15; i >= 0 ; i--)                              \
        {                                                       \
            if (l & 0x8000)                                     \
            {                                                   \
                R##REG(i) = RLONG(R##REG(rd));                 \
                R##REG(rd) = WADD(R##REG(rd), 0x20);                             \
                COUNT_CYCLES(4);                                \
            }                                                   \
            l <<= 1;                                            \
        }                                                       \
    }                                                           \
}
static void mmfm_a(tms34010_t *gsp, uint16_t op) { MMFM(A); }
static void mmfm_b(tms34010_t *gsp, uint16_t op) { MMFM(B); }

#define MMTM(R)                                                 \
{                                                               \
    uint32_t i;                                                   \
    uint16_t l = (uint16_t) PARAM_WORD();                        \
    COUNT_CYCLES(2);                                            \
    {                                                           \
        int32_t rd = DSTREG(op);                                      \
        for (i = 0; i  < 16; i++)                               \
        {                                                       \
            if (l & 0x8000)                                     \
            {                                                   \
                R##REG(rd) = WSUB(R##REG(rd), 0x20);                             \
                WLONG(R##REG(rd),R##REG(i));                   \
                COUNT_CYCLES(4);                                \
            }                                                   \
            l <<= 1;                                            \
        }                                                       \
    }                                                           \
}
static void mmtm_a(tms34010_t *gsp, uint16_t op) { MMTM(A); }
static void mmtm_b(tms34010_t *gsp, uint16_t op) { MMTM(B); }

#define MODS(R)                                                 \
{                                                               \
    int32_t *rs = &R##REG(SRCREG(op));                                \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_NZV();                                                   \
    if (*rs != 0)                                               \
    {                                                           \
        *rd = (*rs == -1) ? 0 : (*rd % *rs);                    \
        SET_NZ_VAL(*rd);                                       \
    }                                                           \
    else                                                        \
        SET_V_LOG(1);                                          \
    COUNT_CYCLES(40);                                           \
}
static void mods_a(tms34010_t *gsp, uint16_t op) { MODS(A); }
static void mods_b(tms34010_t *gsp, uint16_t op) { MODS(B); }

#define MODU(R)                                                 \
{                                                               \
    int32_t *rs = &R##REG(SRCREG(op));                                \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_ZV();                                                        \
    if (*rs != 0)                                               \
    {                                                           \
        *rd = (uint32_t)*rd % (uint32_t)*rs;                        \
        SET_Z_VAL(*rd);                                            \
    }                                                           \
    else                                                        \
        SET_V_LOG(1);                                          \
    COUNT_CYCLES(35);                                           \
}
static void modu_a(tms34010_t *gsp, uint16_t op) { MODU(A); }
static void modu_b(tms34010_t *gsp, uint16_t op) { MODU(B); }

#define MPYS(R)                                                 \
{                                                               \
    int32_t *rd1 = &R##REG(DSTREG(op));                               \
    int32_t m1 = R##REG(SRCREG(op));                                  \
    int64_t product;                                              \
                                                                \
    SEXTEND(m1, FW(1));                                         \
    CLR_NZ();                                                        \
    product = (int64_t) m1 * (int64_t) *rd1;                          \
    SET_Z_LOG(product == 0);                                   \
    SET_N_BIT(product >> 32, 31);                              \
                                                                \
    *rd1             = (int32_t)(product >> 32);                \
    R##REG(DSTREG(op)|1) = product & 0xffffffff;                \
                                                                \
    COUNT_CYCLES(20);                                           \
}
static void mpys_a(tms34010_t *gsp, uint16_t op) { MPYS(A); }
static void mpys_b(tms34010_t *gsp, uint16_t op) { MPYS(B); }

#define MPYU(R)                                                 \
{                                                               \
    int32_t *rd1 = &R##REG(DSTREG(op));                               \
    uint32_t m1 = R##REG(SRCREG(op));                                 \
    uint64_t product;                                             \
                                                                \
    ZEXTEND(m1, FW(1));                                         \
    CLR_Z();                                                     \
    product = (uint64_t) m1 * (uint32_t) *rd1;                     \
    SET_Z_LOG(product == 0);                                   \
                                                                \
    *rd1             = (int32_t)(product >> 32);                \
    R##REG(DSTREG(op)|1) = product & 0xffffffff;                \
                                                                \
    COUNT_CYCLES(21);                                           \
}
static void mpyu_a(tms34010_t *gsp, uint16_t op) { MPYU(A); }
static void mpyu_b(tms34010_t *gsp, uint16_t op) { MPYU(B); }

#define NEG(R)                                                  \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t r = WSUB(0, *rd);                                          \
    CLR_NCZV();                                                  \
    SET_NZCV_SUB(0,*rd,r);                                      \
    *rd = r;                                                    \
    COUNT_CYCLES(1);                                            \
}
static void neg_a(tms34010_t *gsp, uint16_t op) { NEG(A); }
static void neg_b(tms34010_t *gsp, uint16_t op) { NEG(B); }

/* The borrow out counts the incoming C bit too (UG p. 12-169 / PDF 442). */
#define NEGB(R)                                                 \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    uint32_t c = C_FLAG() ? 1 : 0;                                \
    int32_t t = WADD(*rd, c);                                          \
    int32_t r = WSUB(0, t);                                            \
    CLR_NCZV();                                                  \
    SET_NZ_VAL(r); SET_V_SUB(0,*rd,r);                    \
    SET_C_LOG(((uint64_t)(uint32_t)*rd + c) != 0);               \
    *rd = r;                                                    \
    COUNT_CYCLES(1);                                            \
}
static void negb_a(tms34010_t *gsp, uint16_t op) { NEGB(A); }
static void negb_b(tms34010_t *gsp, uint16_t op) { NEGB(B); }

static void nop(tms34010_t *gsp, uint16_t op)
{
    COUNT_CYCLES(1);
}

#define NOT(R)                                                  \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_Z();                                                     \
    *rd = ~(*rd);                                               \
    SET_Z_VAL(*rd);                                                \
    COUNT_CYCLES(1);                                            \
}
static void not_a(tms34010_t *gsp, uint16_t op) { NOT(A); }
static void not_b(tms34010_t *gsp, uint16_t op) { NOT(B); }

#define OR(R)                                                   \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_Z();                                                     \
    *rd |= R##REG(SRCREG(op));                                      \
    SET_Z_VAL(*rd);                                                \
    COUNT_CYCLES(1);                                            \
}
static void or_a(tms34010_t *gsp, uint16_t op) { OR(A); }
static void or_b(tms34010_t *gsp, uint16_t op) { OR(B); }

#define ORI(R)                                                  \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_Z();                                                     \
    *rd |= PARAM_LONG();                                     \
    SET_Z_VAL(*rd);                                                \
    COUNT_CYCLES(3);                                            \
}
static void ori_a(tms34010_t *gsp, uint16_t op) { ORI(A); }
static void ori_b(tms34010_t *gsp, uint16_t op) { ORI(B); }

static void setc(tms34010_t *gsp, uint16_t op)
{
    SET_C_LOG(1);
    COUNT_CYCLES(1);
}

#define SETF(F)                                                 \
{                                                               \
    uint8_t shift = F ? 6 : 0;                                    \
    gsp->st &= ~(0x3f << shift);                                \
    gsp->st |= (op & 0x3f) << shift;                        \
    COUNT_CYCLES(1+F);                                          \
}
static void setf0(tms34010_t *gsp, uint16_t op) { SETF(0); }
static void setf1(tms34010_t *gsp, uint16_t op) { SETF(1); }

#define SEXT(F,R)                                               \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_NZ();                                                        \
    SEXTEND(*rd,FW(F));                                         \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(3);                                            \
}
static void sext0_a(tms34010_t *gsp, uint16_t op) { SEXT(0,A); }
static void sext0_b(tms34010_t *gsp, uint16_t op) { SEXT(0,B); }
static void sext1_a(tms34010_t *gsp, uint16_t op) { SEXT(1,A); }
static void sext1_b(tms34010_t *gsp, uint16_t op) { SEXT(1,B); }

#define RL(R,K)                                                 \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    uint32_t res = *rd;                                            \
    int32_t k = (K);                                              \
    CLR_CZ();                                                        \
    if (k)                                                      \
    {                                                           \
        res<<=(k-1);                                            \
        SET_C_BIT_HI(res, 31);                                 \
        res<<=1;                                                \
        res |= (((uint32_t)*rd)>>((-k)&0x1f));                    \
        *rd = res;                                              \
    }                                                           \
    SET_Z_VAL(res);                                                \
    COUNT_CYCLES(1);                                            \
}
static void rl_k_a(tms34010_t *gsp, uint16_t op) { RL(A,PARAM_K(op)); }
static void rl_k_b(tms34010_t *gsp, uint16_t op) { RL(B,PARAM_K(op)); }
static void rl_r_a(tms34010_t *gsp, uint16_t op) { RL(A,AREG(SRCREG(op))&0x1f); }
static void rl_r_b(tms34010_t *gsp, uint16_t op) { RL(B,BREG(SRCREG(op))&0x1f); }

#define SLA(R,K)                                                \
{                                                               \
        int32_t *rd = &R##REG(DSTREG(op));                                \
    uint32_t res = *rd;                                           \
        int32_t k = K;                                                \
    CLR_NCZV();                                                  \
    if (k)                                                      \
    {                                                           \
        uint32_t mask = (0xffffffff<<(31-k))&0x7fffffff;          \
        uint32_t res2 = SIGN(res) ? res^mask : res;               \
        SET_V_LOG((res2 & mask) != 0);                         \
                                                                \
        res<<=(k-1);                                            \
        SET_C_BIT_HI(res, 31);                                 \
        res<<=1;                                                \
        *rd = res;                                              \
    }                                                           \
    SET_NZ_VAL(res);                                           \
    COUNT_CYCLES(3);                                            \
}
static void sla_k_a(tms34010_t *gsp, uint16_t op) { SLA(A,PARAM_K(op)); }
static void sla_k_b(tms34010_t *gsp, uint16_t op) { SLA(B,PARAM_K(op)); }
static void sla_r_a(tms34010_t *gsp, uint16_t op) { SLA(A,AREG(SRCREG(op))&0x1f); }
static void sla_r_b(tms34010_t *gsp, uint16_t op) { SLA(B,BREG(SRCREG(op))&0x1f); }

#define SLL(R,K)                                                \
{                                                               \
        int32_t *rd = &R##REG(DSTREG(op));                                \
    uint32_t res = *rd;                                           \
        int32_t k = K;                                                \
    CLR_CZ();                                                        \
    if (k)                                                      \
    {                                                           \
        res<<=(k-1);                                            \
        SET_C_BIT_HI(res, 31);                                 \
        res<<=1;                                                \
        *rd = res;                                              \
    }                                                           \
    SET_Z_VAL(res);                                                \
    COUNT_CYCLES(1);                                            \
}
static void sll_k_a(tms34010_t *gsp, uint16_t op) { SLL(A,PARAM_K(op)); }
static void sll_k_b(tms34010_t *gsp, uint16_t op) { SLL(B,PARAM_K(op)); }
static void sll_r_a(tms34010_t *gsp, uint16_t op) { SLL(A,AREG(SRCREG(op))&0x1f); }
static void sll_r_b(tms34010_t *gsp, uint16_t op) { SLL(B,BREG(SRCREG(op))&0x1f); }

#define SRA(R,K)                                                \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t res = *rd;                                            \
    int32_t k = (-(K)) & 0x1f;                                    \
    CLR_NCZ();                                                   \
    if (k)                                                      \
    {                                                           \
        res>>=(k-1);                                            \
        SET_C_BIT_LO(res, 0);                                  \
        res>>=1;                                                \
        *rd = res;                                              \
    }                                                           \
    SET_NZ_VAL(res);                                           \
    COUNT_CYCLES(1);                                            \
}
static void sra_k_a(tms34010_t *gsp, uint16_t op) { SRA(A,PARAM_K(op)); }
static void sra_k_b(tms34010_t *gsp, uint16_t op) { SRA(B,PARAM_K(op)); }
static void sra_r_a(tms34010_t *gsp, uint16_t op) { SRA(A,AREG(SRCREG(op))); }
static void sra_r_b(tms34010_t *gsp, uint16_t op) { SRA(B,BREG(SRCREG(op))); }

#define SRL(R,K)                                                \
{                                                               \
        int32_t *rd = &R##REG(DSTREG(op));                                \
    uint32_t res = *rd;                                           \
        int32_t k = (-(K)) & 0x1f;                                    \
    CLR_CZ();                                                        \
    if (k)                                                      \
    {                                                           \
        res>>=(k-1);                                            \
        SET_C_BIT_LO(res, 0);                                  \
        res>>=1;                                                \
        *rd = res;                                              \
    }                                                           \
    SET_Z_VAL(res);                                                \
    COUNT_CYCLES(1);                                            \
}
static void srl_k_a(tms34010_t *gsp, uint16_t op) { SRL(A,PARAM_K(op)); }
static void srl_k_b(tms34010_t *gsp, uint16_t op) { SRL(B,PARAM_K(op)); }
static void srl_r_a(tms34010_t *gsp, uint16_t op) { SRL(A,AREG(SRCREG(op))); }
static void srl_r_b(tms34010_t *gsp, uint16_t op) { SRL(B,BREG(SRCREG(op))); }

#define SUB(R)                                                  \
{                                                               \
    int32_t *rs = &R##REG(SRCREG(op));                                \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t r = WSUB(*rd, *rs);                                        \
    CLR_NCZV();                                                  \
    SET_NZCV_SUB(*rd,*rs,r);                                    \
    *rd = r;                                                    \
    COUNT_CYCLES(1);                                            \
}
static void sub_a(tms34010_t *gsp, uint16_t op) { SUB(A); }
static void sub_b(tms34010_t *gsp, uint16_t op) { SUB(B); }

/* The borrow out counts the incoming C bit too (UG p. 12-248 / PDF 521). */
#define SUBB(R)                                                 \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t t = R##REG(SRCREG(op));                                   \
    uint32_t c = C_FLAG() ? 1 : 0;                                \
    int32_t r = WSUB(WSUB(*rd, t), c);                                      \
    CLR_NCZV();                                                  \
    SET_NZ_VAL(r); SET_V_SUB(*rd,t,r);                          \
    SET_C_LOG(((uint64_t)(uint32_t)t + c) > (uint32_t)*rd);      \
    *rd = r;                                                    \
    COUNT_CYCLES(1);                                            \
}
static void subb_a(tms34010_t *gsp, uint16_t op) { SUBB(A); }
static void subb_b(tms34010_t *gsp, uint16_t op) { SUBB(B); }

#define SUBI_W(R)                                               \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t r;                                                    \
    int32_t t = ~PARAM_WORD();                                 \
    CLR_NCZV();                                                  \
    r = WSUB(*rd, t);                                                \
    SET_NZCV_SUB(*rd,t,r);                                      \
    *rd = r;                                                    \
    COUNT_CYCLES(2);                                            \
}
static void subi_w_a(tms34010_t *gsp, uint16_t op) { SUBI_W(A); }
static void subi_w_b(tms34010_t *gsp, uint16_t op) { SUBI_W(B); }

#define SUBI_L(R)                                               \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t t = ~PARAM_LONG();                                 \
    int32_t r = WSUB(*rd, t);                                          \
    CLR_NCZV();                                                  \
    SET_NZCV_SUB(*rd,t,r);                                      \
    *rd = r;                                                    \
    COUNT_CYCLES(3);                                            \
}
static void subi_l_a(tms34010_t *gsp, uint16_t op) { SUBI_L(A); }
static void subi_l_b(tms34010_t *gsp, uint16_t op) { SUBI_L(B); }

#define SUBK(R)                                                 \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t t = fw_inc[PARAM_K(op)];                                  \
    int32_t r = WSUB(*rd, t);                                          \
    CLR_NCZV();                                                  \
    SET_NZCV_SUB(*rd,t,r);                                      \
    *rd = r;                                                    \
    COUNT_CYCLES(1);                                            \
}
static void subk_a(tms34010_t *gsp, uint16_t op) { SUBK(A); }
static void subk_b(tms34010_t *gsp, uint16_t op) { SUBK(B); }

#define XOR(R)                                                  \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_Z();                                                     \
    *rd ^= R##REG(SRCREG(op));                                      \
    SET_Z_VAL(*rd);                                                \
    COUNT_CYCLES(1);                                            \
}
static void xor_a(tms34010_t *gsp, uint16_t op) { XOR(A); }
static void xor_b(tms34010_t *gsp, uint16_t op) { XOR(B); }

#define XORI(R)                                                 \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_Z();                                                     \
    *rd ^= PARAM_LONG();                                     \
    SET_Z_VAL(*rd);                                                \
    COUNT_CYCLES(3);                                            \
}
static void xori_a(tms34010_t *gsp, uint16_t op) { XORI(A); }
static void xori_b(tms34010_t *gsp, uint16_t op) { XORI(B); }

#define ZEXT(F,R)                                               \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_Z();                                                     \
    ZEXTEND(*rd,FW(F));                                         \
    SET_Z_VAL(*rd);                                                \
    COUNT_CYCLES(1);                                            \
}
static void zext0_a(tms34010_t *gsp, uint16_t op) { ZEXT(0,A); }
static void zext0_b(tms34010_t *gsp, uint16_t op) { ZEXT(0,B); }
static void zext1_a(tms34010_t *gsp, uint16_t op) { ZEXT(1,A); }
static void zext1_b(tms34010_t *gsp, uint16_t op) { ZEXT(1,B); }



/***************************************************************************
    MOVE INSTRUCTIONS
***************************************************************************/

#define MOVI_W(R)                                               \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_NZV();                                                   \
    *rd=PARAM_WORD();                                        \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(2);                                            \
}
static void movi_w_a(tms34010_t *gsp, uint16_t op) { MOVI_W(A); }
static void movi_w_b(tms34010_t *gsp, uint16_t op) { MOVI_W(B); }

#define MOVI_L(R)                                               \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_NZV();                                                   \
    *rd=PARAM_LONG();                                        \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(3);                                            \
}
static void movi_l_a(tms34010_t *gsp, uint16_t op) { MOVI_L(A); }
static void movi_l_b(tms34010_t *gsp, uint16_t op) { MOVI_L(B); }

#define MOVK(R)                                                 \
{                                                               \
    int32_t k = PARAM_K(op); if (!k) k = 32;                          \
    R##REG(DSTREG(op)) = k;                                         \
    COUNT_CYCLES(1);                                            \
}
static void movk_a(tms34010_t *gsp, uint16_t op) { MOVK(A); }
static void movk_b(tms34010_t *gsp, uint16_t op) { MOVK(B); }

#define MOVB_RN(R)                                              \
{                                                               \
    WBYTE(R##REG(DSTREG(op)),R##REG(SRCREG(op)));                      \
    COUNT_CYCLES(1);                                            \
}
static void movb_rn_a(tms34010_t *gsp, uint16_t op) { MOVB_RN(A); }
static void movb_rn_b(tms34010_t *gsp, uint16_t op) { MOVB_RN(B); }

#define MOVB_NR(R)                                              \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_NZV();                                                   \
    *rd = (int8_t)RBYTE(R##REG(SRCREG(op)));                     \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(3);                                            \
}
static void movb_nr_a(tms34010_t *gsp, uint16_t op) { MOVB_NR(A); }
static void movb_nr_b(tms34010_t *gsp, uint16_t op) { MOVB_NR(B); }

#define MOVB_NN(R)                                              \
{                                                               \
    WBYTE(R##REG(DSTREG(op)),(uint32_t)(uint8_t)RBYTE(R##REG(SRCREG(op))));\
    COUNT_CYCLES(3);                                            \
}
static void movb_nn_a(tms34010_t *gsp, uint16_t op) { MOVB_NN(A); }
static void movb_nn_b(tms34010_t *gsp, uint16_t op) { MOVB_NN(B); }

#define MOVB_R_NO(R)                                            \
{                                                               \
    int32_t o = PARAM_WORD();                                  \
    WBYTE(R##REG(DSTREG(op))+o,R##REG(SRCREG(op)));                        \
    COUNT_CYCLES(3);                                            \
}
static void movb_r_no_a(tms34010_t *gsp, uint16_t op) { MOVB_R_NO(A); }
static void movb_r_no_b(tms34010_t *gsp, uint16_t op) { MOVB_R_NO(B); }

#define MOVB_NO_R(R)                                            \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t o = PARAM_WORD();                                  \
    CLR_NZV();                                                   \
    *rd = (int8_t)RBYTE(R##REG(SRCREG(op))+o);                   \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(5);                                            \
}
static void movb_no_r_a(tms34010_t *gsp, uint16_t op) { MOVB_NO_R(A); }
static void movb_no_r_b(tms34010_t *gsp, uint16_t op) { MOVB_NO_R(B); }

#define MOVB_NO_NO(R)                                           \
{                                                               \
    int32_t o1 = PARAM_WORD();                                 \
    int32_t o2 = PARAM_WORD();                                 \
    WBYTE(R##REG(DSTREG(op))+o2,(uint32_t)(uint8_t)RBYTE(R##REG(SRCREG(op))+o1)); \
    COUNT_CYCLES(5);                                            \
}
static void movb_no_no_a(tms34010_t *gsp, uint16_t op) { MOVB_NO_NO(A); }
static void movb_no_no_b(tms34010_t *gsp, uint16_t op) { MOVB_NO_NO(B); }

#define MOVB_RA(R)                                              \
{                                                               \
    WBYTE(PARAM_LONG(),R##REG(DSTREG(op)));                     \
    COUNT_CYCLES(1);                                            \
}
static void movb_ra_a(tms34010_t *gsp, uint16_t op) { MOVB_RA(A); }
static void movb_ra_b(tms34010_t *gsp, uint16_t op) { MOVB_RA(B); }

#define MOVB_AR(R)                                              \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_NZV();                                                   \
    *rd = (int8_t)RBYTE(PARAM_LONG());                    \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(5);                                            \
}
static void movb_ar_a(tms34010_t *gsp, uint16_t op) { MOVB_AR(A); }
static void movb_ar_b(tms34010_t *gsp, uint16_t op) { MOVB_AR(B); }

static void movb_aa(tms34010_t *gsp, uint16_t op)
{
    uint32_t bitaddrs=PARAM_LONG();
    WBYTE(PARAM_LONG(),(uint32_t)(uint8_t)RBYTE(bitaddrs));
    COUNT_CYCLES(6);
}

#define MOVE_RR(RS,RD)                                          \
{                                                               \
    int32_t *rd = &RD##REG(DSTREG(op));                               \
    CLR_NZV();                                                   \
    *rd = RS##REG(SRCREG(op));                                      \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(1);                                            \
}
static void move_rr_a(tms34010_t *gsp, uint16_t op) { MOVE_RR(A,A); }
static void move_rr_b(tms34010_t *gsp, uint16_t op) { MOVE_RR(B,B); }
static void move_rr_ax(tms34010_t *gsp, uint16_t op) { MOVE_RR(A,B); }
static void move_rr_bx(tms34010_t *gsp, uint16_t op) { MOVE_RR(B,A); }

#define MOVE_RN(F,R)                                            \
{                                                               \
    WFIELD##F(R##REG(DSTREG(op)),R##REG(SRCREG(op)));                   \
    COUNT_CYCLES(1);                                            \
}
static void move0_rn_a(tms34010_t *gsp, uint16_t op) { MOVE_RN(0,A); }
static void move0_rn_b(tms34010_t *gsp, uint16_t op) { MOVE_RN(0,B); }
static void move1_rn_a(tms34010_t *gsp, uint16_t op) { MOVE_RN(1,A); }
static void move1_rn_b(tms34010_t *gsp, uint16_t op) { MOVE_RN(1,B); }

#define MOVE_R_DN(F,R)                                          \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    *rd-=fw_inc[FW(F)];                                         \
    WFIELD##F(*rd,R##REG(SRCREG(op)));                              \
    COUNT_CYCLES(2);                                            \
}
static void move0_r_dn_a(tms34010_t *gsp, uint16_t op) { MOVE_R_DN(0,A); }
static void move0_r_dn_b(tms34010_t *gsp, uint16_t op) { MOVE_R_DN(0,B); }
static void move1_r_dn_a(tms34010_t *gsp, uint16_t op) { MOVE_R_DN(1,A); }
static void move1_r_dn_b(tms34010_t *gsp, uint16_t op) { MOVE_R_DN(1,B); }

#define MOVE_R_NI(F,R)                                          \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    WFIELD##F(*rd,R##REG(SRCREG(op)));                              \
    *rd+=fw_inc[FW(F)];                                         \
    COUNT_CYCLES(1);                                            \
}
static void move0_r_ni_a(tms34010_t *gsp, uint16_t op) { MOVE_R_NI(0,A); }
static void move0_r_ni_b(tms34010_t *gsp, uint16_t op) { MOVE_R_NI(0,B); }
static void move1_r_ni_a(tms34010_t *gsp, uint16_t op) { MOVE_R_NI(1,A); }
static void move1_r_ni_b(tms34010_t *gsp, uint16_t op) { MOVE_R_NI(1,B); }

#define MOVE_NR(F,R)                                            \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_NZV();                                                   \
    *rd = RFIELD##F(R##REG(SRCREG(op)));                            \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(3);                                            \
}
static void move0_nr_a(tms34010_t *gsp, uint16_t op) { MOVE_NR(0,A); }
static void move0_nr_b(tms34010_t *gsp, uint16_t op) { MOVE_NR(0,B); }
static void move1_nr_a(tms34010_t *gsp, uint16_t op) { MOVE_NR(1,A); }
static void move1_nr_b(tms34010_t *gsp, uint16_t op) { MOVE_NR(1,B); }

#define MOVE_DN_R(F,R)                                          \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t *rs = &R##REG(SRCREG(op));                                \
    CLR_NZV();                                                   \
    *rs-=fw_inc[FW(F)];                                         \
    *rd = RFIELD##F(*rs);                                       \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(4);                                            \
}
static void move0_dn_r_a(tms34010_t *gsp, uint16_t op) { MOVE_DN_R(0,A); }
static void move0_dn_r_b(tms34010_t *gsp, uint16_t op) { MOVE_DN_R(0,B); }
static void move1_dn_r_a(tms34010_t *gsp, uint16_t op) { MOVE_DN_R(1,A); }
static void move1_dn_r_b(tms34010_t *gsp, uint16_t op) { MOVE_DN_R(1,B); }

#define MOVE_NI_R(F,R)                                          \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t *rs = &R##REG(SRCREG(op));                                \
    int32_t data = RFIELD##F(*rs);                                \
    CLR_NZV();                                                   \
    *rs+=fw_inc[FW(F)];                                         \
    *rd = data;                                                 \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(3);                                            \
}
static void move0_ni_r_a(tms34010_t *gsp, uint16_t op) { MOVE_NI_R(0,A); }
static void move0_ni_r_b(tms34010_t *gsp, uint16_t op) { MOVE_NI_R(0,B); }
static void move1_ni_r_a(tms34010_t *gsp, uint16_t op) { MOVE_NI_R(1,A); }
static void move1_ni_r_b(tms34010_t *gsp, uint16_t op) { MOVE_NI_R(1,B); }

#define MOVE_NN(F,R)                                            \
{                                                               \
    WFIELD##F(R##REG(DSTREG(op)),RFIELD##F(R##REG(SRCREG(op))));        \
    COUNT_CYCLES(3);                                            \
}
static void move0_nn_a(tms34010_t *gsp, uint16_t op) { MOVE_NN(0,A); }
static void move0_nn_b(tms34010_t *gsp, uint16_t op) { MOVE_NN(0,B); }
static void move1_nn_a(tms34010_t *gsp, uint16_t op) { MOVE_NN(1,A); }
static void move1_nn_b(tms34010_t *gsp, uint16_t op) { MOVE_NN(1,B); }

#define MOVE_DN_DN(F,R)                                         \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t *rs = &R##REG(SRCREG(op));                                \
    int32_t data;                                                 \
    *rs-=fw_inc[FW(F)];                                         \
    data = RFIELD##F(*rs);                                      \
    *rd-=fw_inc[FW(F)];                                         \
    WFIELD##F(*rd,data);                                        \
    COUNT_CYCLES(4);                                            \
}
static void move0_dn_dn_a(tms34010_t *gsp, uint16_t op) { MOVE_DN_DN(0,A); }
static void move0_dn_dn_b(tms34010_t *gsp, uint16_t op) { MOVE_DN_DN(0,B); }
static void move1_dn_dn_a(tms34010_t *gsp, uint16_t op) { MOVE_DN_DN(1,A); }
static void move1_dn_dn_b(tms34010_t *gsp, uint16_t op) { MOVE_DN_DN(1,B); }

#define MOVE_NI_NI(F,R)                                         \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t *rs = &R##REG(SRCREG(op));                                \
    int32_t data = RFIELD##F(*rs);                                \
    *rs+=fw_inc[FW(F)];                                         \
    WFIELD##F(*rd,data);                                        \
    *rd+=fw_inc[FW(F)];                                         \
    COUNT_CYCLES(4);                                            \
}
static void move0_ni_ni_a(tms34010_t *gsp, uint16_t op) { MOVE_NI_NI(0,A); }
static void move0_ni_ni_b(tms34010_t *gsp, uint16_t op) { MOVE_NI_NI(0,B); }
static void move1_ni_ni_a(tms34010_t *gsp, uint16_t op) { MOVE_NI_NI(1,A); }
static void move1_ni_ni_b(tms34010_t *gsp, uint16_t op) { MOVE_NI_NI(1,B); }

#define MOVE_R_NO(F,R)                                          \
{                                                               \
    int32_t o = PARAM_WORD();                                  \
    WFIELD##F(R##REG(DSTREG(op))+o,R##REG(SRCREG(op)));                 \
    COUNT_CYCLES(3);                                            \
}
static void move0_r_no_a(tms34010_t *gsp, uint16_t op) { MOVE_R_NO(0,A); }
static void move0_r_no_b(tms34010_t *gsp, uint16_t op) { MOVE_R_NO(0,B); }
static void move1_r_no_a(tms34010_t *gsp, uint16_t op) { MOVE_R_NO(1,A); }
static void move1_r_no_b(tms34010_t *gsp, uint16_t op) { MOVE_R_NO(1,B); }

#define MOVE_NO_R(F,R)                                          \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t o = PARAM_WORD();                                  \
    CLR_NZV();                                                   \
    *rd = RFIELD##F(R##REG(SRCREG(op))+o);                          \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(5);                                            \
}
static void move0_no_r_a(tms34010_t *gsp, uint16_t op) { MOVE_NO_R(0,A); }
static void move0_no_r_b(tms34010_t *gsp, uint16_t op) { MOVE_NO_R(0,B); }
static void move1_no_r_a(tms34010_t *gsp, uint16_t op) { MOVE_NO_R(1,A); }
static void move1_no_r_b(tms34010_t *gsp, uint16_t op) { MOVE_NO_R(1,B); }

#define MOVE_NO_NI(F,R)                                         \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t o = PARAM_WORD();                                  \
    int32_t data = RFIELD##F(R##REG(SRCREG(op))+o);                   \
    WFIELD##F(*rd,data);                                        \
    *rd+=fw_inc[FW(F)];                                         \
    COUNT_CYCLES(5);                                            \
}
static void move0_no_ni_a(tms34010_t *gsp, uint16_t op) { MOVE_NO_NI(0,A); }
static void move0_no_ni_b(tms34010_t *gsp, uint16_t op) { MOVE_NO_NI(0,B); }
static void move1_no_ni_a(tms34010_t *gsp, uint16_t op) { MOVE_NO_NI(1,A); }
static void move1_no_ni_b(tms34010_t *gsp, uint16_t op) { MOVE_NO_NI(1,B); }

#define MOVE_NO_NO(F,R)                                         \
{                                                               \
    int32_t o1 = PARAM_WORD();                                 \
    int32_t o2 = PARAM_WORD();                                 \
    int32_t data = RFIELD##F(R##REG(SRCREG(op))+o1);                  \
    WFIELD##F(R##REG(DSTREG(op))+o2,data);                          \
    COUNT_CYCLES(5);                                            \
}
static void move0_no_no_a(tms34010_t *gsp, uint16_t op) { MOVE_NO_NO(0,A); }
static void move0_no_no_b(tms34010_t *gsp, uint16_t op) { MOVE_NO_NO(0,B); }
static void move1_no_no_a(tms34010_t *gsp, uint16_t op) { MOVE_NO_NO(1,A); }
static void move1_no_no_b(tms34010_t *gsp, uint16_t op) { MOVE_NO_NO(1,B); }

#define MOVE_RA(F,R)                                            \
{                                                               \
    WFIELD##F(PARAM_LONG(),R##REG(DSTREG(op)));                  \
    COUNT_CYCLES(3);                                            \
}
static void move0_ra_a(tms34010_t *gsp, uint16_t op) { MOVE_RA(0,A); }
static void move0_ra_b(tms34010_t *gsp, uint16_t op) { MOVE_RA(0,B); }
static void move1_ra_a(tms34010_t *gsp, uint16_t op) { MOVE_RA(1,A); }
static void move1_ra_b(tms34010_t *gsp, uint16_t op) { MOVE_RA(1,B); }

#define MOVE_AR(F,R)                                            \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    CLR_NZV();                                                   \
    *rd = RFIELD##F(PARAM_LONG());                           \
    SET_NZ_VAL(*rd);                                           \
    COUNT_CYCLES(5);                                            \
}
static void move0_ar_a(tms34010_t *gsp, uint16_t op) { MOVE_AR(0,A); }
static void move0_ar_b(tms34010_t *gsp, uint16_t op) { MOVE_AR(0,B); }
static void move1_ar_a(tms34010_t *gsp, uint16_t op) { MOVE_AR(1,A); }
static void move1_ar_b(tms34010_t *gsp, uint16_t op) { MOVE_AR(1,B); }

#define MOVE_A_NI(F,R)                                          \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    WFIELD##F(*rd,RFIELD##F(PARAM_LONG()));                  \
    *rd+=fw_inc[FW(F)];                                         \
    COUNT_CYCLES(5);                                            \
}
static void move0_a_ni_a(tms34010_t *gsp, uint16_t op) { MOVE_A_NI(0,A); }
static void move0_a_ni_b(tms34010_t *gsp, uint16_t op) { MOVE_A_NI(0,B); }
static void move1_a_ni_a(tms34010_t *gsp, uint16_t op) { MOVE_A_NI(1,A); }
static void move1_a_ni_b(tms34010_t *gsp, uint16_t op) { MOVE_A_NI(1,B); }

#define MOVE_AA(F)                                              \
{                                                               \
    uint32_t bitaddrs=PARAM_LONG();                            \
    WFIELD##F(PARAM_LONG(),RFIELD##F(bitaddrs));             \
    COUNT_CYCLES(7);                                            \
}
static void move0_aa(tms34010_t *gsp, uint16_t op) { MOVE_AA(0); }
static void move1_aa(tms34010_t *gsp, uint16_t op) { MOVE_AA(1); }



/***************************************************************************
    PROGRAM CONTROL INSTRUCTIONS
***************************************************************************/

#define CALL(R)                                                 \
{                                                               \
    PUSH(gsp->pc);                                                 \
    gsp->pc = R##REG(DSTREG(op));                                       \
    CORRECT_ODD_PC("CALL");                                     \
    COUNT_CYCLES(3);                                            \
}
static void call_a(tms34010_t *gsp, uint16_t op) { CALL(A); }
static void call_b(tms34010_t *gsp, uint16_t op) { CALL(B); }

static void callr(tms34010_t *gsp, uint16_t op)
{
    PUSH(gsp->pc+0x10);
    gsp->pc += (PARAM_WORD_NO_INC()<<4)+0x10;
    COUNT_CYCLES(3);
}

static void calla(tms34010_t *gsp, uint16_t op)
{
    PUSH(gsp->pc+0x20);
    gsp->pc = PARAM_LONG_NO_INC();
    CORRECT_ODD_PC("CALLA");
    COUNT_CYCLES(4);
}

#define DSJ(R)                                                  \
{                                                               \
    if ((R##REG(DSTREG(op)) = WSUB(R##REG(DSTREG(op)), 1)))                                       \
    {                                                           \
        gsp->pc += (PARAM_WORD_NO_INC()<<4)+0x10;                    \
        COUNT_CYCLES(3);                                        \
    }                                                           \
    else                                                        \
    {                                                           \
        SKIP_WORD();                                             \
        COUNT_CYCLES(2);                                        \
    }                                                           \
}
static void dsj_a(tms34010_t *gsp, uint16_t op) { DSJ(A); }
static void dsj_b(tms34010_t *gsp, uint16_t op) { DSJ(B); }

#define DSJEQ(R)                                                \
{                                                               \
    if (Z_FLAG())                                                    \
    {                                                           \
        if ((R##REG(DSTREG(op)) = WSUB(R##REG(DSTREG(op)), 1)))                                   \
        {                                                       \
            gsp->pc += (PARAM_WORD_NO_INC()<<4)+0x10;                \
            COUNT_CYCLES(3);                                    \
        }                                                       \
        else                                                    \
        {                                                       \
            SKIP_WORD();                                         \
            COUNT_CYCLES(2);                                    \
        }                                                       \
    }                                                           \
    else                                                        \
    {                                                           \
        SKIP_WORD();                                             \
        COUNT_CYCLES(2);                                        \
    }                                                           \
}
static void dsjeq_a(tms34010_t *gsp, uint16_t op) { DSJEQ(A); }
static void dsjeq_b(tms34010_t *gsp, uint16_t op) { DSJEQ(B); }

#define DSJNE(R)                                                \
{                                                               \
    if (!Z_FLAG())                                               \
    {                                                           \
        if ((R##REG(DSTREG(op)) = WSUB(R##REG(DSTREG(op)), 1)))                                   \
        {                                                       \
            gsp->pc += (PARAM_WORD_NO_INC()<<4)+0x10;                \
            COUNT_CYCLES(3);                                    \
        }                                                       \
        else                                                    \
        {                                                       \
            SKIP_WORD();                                         \
            COUNT_CYCLES(2);                                    \
        }                                                       \
    }                                                           \
    else                                                        \
    {                                                           \
        SKIP_WORD();                                             \
        COUNT_CYCLES(2);                                        \
    }                                                           \
}
static void dsjne_a(tms34010_t *gsp, uint16_t op) { DSJNE(A); }
static void dsjne_b(tms34010_t *gsp, uint16_t op) { DSJNE(B); }

#define DSJS(R)                                                 \
{                                                               \
    if (op & 0x0400)                                        \
    {                                                           \
        if ((R##REG(DSTREG(op)) = WSUB(R##REG(DSTREG(op)), 1)))                                   \
        {                                                       \
            gsp->pc -= ((PARAM_K(op))<<4);                              \
            COUNT_CYCLES(2);                                    \
        }                                                       \
        else                                                    \
            COUNT_CYCLES(3);                                    \
    }                                                           \
    else                                                        \
    {                                                           \
        if ((R##REG(DSTREG(op)) = WSUB(R##REG(DSTREG(op)), 1)))                                   \
        {                                                       \
            gsp->pc += ((PARAM_K(op))<<4);                              \
            COUNT_CYCLES(2);                                    \
        }                                                       \
        else                                                    \
            COUNT_CYCLES(3);                                    \
    }                                                           \
}
static void dsjs_a(tms34010_t *gsp, uint16_t op) { DSJS(A); }
static void dsjs_b(tms34010_t *gsp, uint16_t op) { DSJS(B); }

static void emu(tms34010_t *gsp, uint16_t op)
{
    /* in RUN state, this instruction is a NOP */
    COUNT_CYCLES(6);
}

#define EXGPC(R)                                                \
{                                                               \
    int32_t *rd = &R##REG(DSTREG(op));                                \
    int32_t temppc = *rd;                                         \
    *rd = gsp->pc;                                                  \
    gsp->pc = temppc;                                               \
    CORRECT_ODD_PC("EXGPC");                                    \
    COUNT_CYCLES(2);                                            \
}
static void exgpc_a(tms34010_t *gsp, uint16_t op) { EXGPC(A); }
static void exgpc_b(tms34010_t *gsp, uint16_t op) { EXGPC(B); }

#define GETPC(R)                                                \
{                                                               \
    R##REG(DSTREG(op)) = gsp->pc;                                       \
    COUNT_CYCLES(1);                                            \
}
static void getpc_a(tms34010_t *gsp, uint16_t op) { GETPC(A); }
static void getpc_b(tms34010_t *gsp, uint16_t op) { GETPC(B); }

#define GETST(R)                                                \
{                                                               \
    R##REG(DSTREG(op)) = gsp->st;                               \
    COUNT_CYCLES(1);                                            \
}
static void getst_a(tms34010_t *gsp, uint16_t op) { GETST(A); }
static void getst_b(tms34010_t *gsp, uint16_t op) { GETST(B); }

#define j_xx_8(TAKE)                                            \
{                                                               \
    if (DSTREG(op))                                                 \
    {                                                           \
        if (TAKE)                                               \
        {                                                       \
            gsp->pc += (PARAM_REL8(op) << 4);                           \
            COUNT_CYCLES(2);                                    \
        }                                                       \
        else                                                    \
            COUNT_CYCLES(1);                                    \
    }                                                           \
    else                                                        \
    {                                                           \
        if (TAKE)                                               \
        {                                                       \
            gsp->pc = PARAM_LONG_NO_INC();                       \
            CORRECT_ODD_PC("J_XX_8");                           \
            COUNT_CYCLES(3);                                    \
        }                                                       \
        else                                                    \
        {                                                       \
            SKIP_LONG();                                         \
            COUNT_CYCLES(4);                                    \
        }                                                       \
    }                                                           \
}

#define j_xx_0(TAKE)                                            \
{                                                               \
    if (DSTREG(op))                                             \
    {                                                           \
        if (TAKE)                                               \
        {                                                       \
            gsp->pc += (PARAM_REL8(op) << 4);                           \
            COUNT_CYCLES(2);                                    \
        }                                                       \
        else                                                    \
            COUNT_CYCLES(1);                                    \
    }                                                           \
    else                                                        \
    {                                                           \
        if (TAKE)                                               \
        {                                                       \
            gsp->pc += (PARAM_WORD_NO_INC()<<4)+0x10;                \
            COUNT_CYCLES(3);                                    \
        }                                                       \
        else                                                    \
        {                                                       \
            SKIP_WORD();                                         \
            COUNT_CYCLES(2);                                    \
        }                                                       \
    }                                                           \
}

#define j_xx_x(TAKE)                                            \
{                                                               \
    if (TAKE)                                                   \
    {                                                           \
        gsp->pc += (PARAM_REL8(op) << 4);                               \
        COUNT_CYCLES(2);                                        \
    }                                                           \
    else                                                        \
        COUNT_CYCLES(1);                                        \
}

static void j_UC_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(1);
}
static void j_UC_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(1);
}
static void j_UC_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(1);
}
static void j_P_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(!N_FLAG() && !Z_FLAG());
}
static void j_P_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(!N_FLAG() && !Z_FLAG());
}
static void j_P_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(!N_FLAG() && !Z_FLAG());
}
static void j_LS_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(C_FLAG() || Z_FLAG());
}
static void j_LS_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(C_FLAG() || Z_FLAG());
}
static void j_LS_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(C_FLAG() || Z_FLAG());
}
static void j_HI_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(!C_FLAG() && !Z_FLAG());
}
static void j_HI_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(!C_FLAG() && !Z_FLAG());
}
static void j_HI_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(!C_FLAG() && !Z_FLAG());
}
static void j_LT_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0((N_FLAG() && !V_FLAG()) || (!N_FLAG() && V_FLAG()));
}
static void j_LT_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8((N_FLAG() && !V_FLAG()) || (!N_FLAG() && V_FLAG()));
}
static void j_LT_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x((N_FLAG() && !V_FLAG()) || (!N_FLAG() && V_FLAG()));
}
static void j_GE_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0((N_FLAG() && V_FLAG()) || (!N_FLAG() && !V_FLAG()));
}
static void j_GE_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8((N_FLAG() && V_FLAG()) || (!N_FLAG() && !V_FLAG()));
}
static void j_GE_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x((N_FLAG() && V_FLAG()) || (!N_FLAG() && !V_FLAG()));
}
static void j_LE_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0((N_FLAG() && !V_FLAG()) || (!N_FLAG() && V_FLAG()) || Z_FLAG());
}
static void j_LE_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8((N_FLAG() && !V_FLAG()) || (!N_FLAG() && V_FLAG()) || Z_FLAG());
}
static void j_LE_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x((N_FLAG() && !V_FLAG()) || (!N_FLAG() && V_FLAG()) || Z_FLAG());
}
static void j_GT_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0((N_FLAG() && V_FLAG() && !Z_FLAG()) || (!N_FLAG() && !V_FLAG() && !Z_FLAG()));
}
static void j_GT_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8((N_FLAG() && V_FLAG() && !Z_FLAG()) || (!N_FLAG() && !V_FLAG() && !Z_FLAG()));
}
static void j_GT_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x((N_FLAG() && V_FLAG() && !Z_FLAG()) || (!N_FLAG() && !V_FLAG() && !Z_FLAG()));
}
static void j_C_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(C_FLAG());
}
static void j_C_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(C_FLAG());
}
static void j_C_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(C_FLAG());
}
static void j_NC_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(!C_FLAG());
}
static void j_NC_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(!C_FLAG());
}
static void j_NC_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(!C_FLAG());
}
static void j_EQ_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(Z_FLAG());
}
static void j_EQ_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(Z_FLAG());
}
static void j_EQ_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(Z_FLAG());
}
static void j_NE_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(!Z_FLAG());
}
static void j_NE_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(!Z_FLAG());
}
static void j_NE_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(!Z_FLAG());
}
static void j_V_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(V_FLAG());
}
static void j_V_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(V_FLAG());
}
static void j_V_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(V_FLAG());
}
static void j_NV_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(!V_FLAG());
}
static void j_NV_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(!V_FLAG());
}
static void j_NV_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(!V_FLAG());
}
static void j_N_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(N_FLAG());
}
static void j_N_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(N_FLAG());
}
static void j_N_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(N_FLAG());
}
static void j_NN_0(tms34010_t *gsp, uint16_t op)
{
    j_xx_0(!N_FLAG());
}
static void j_NN_8(tms34010_t *gsp, uint16_t op)
{
    j_xx_8(!N_FLAG());
}
static void j_NN_x(tms34010_t *gsp, uint16_t op)
{
    j_xx_x(!N_FLAG());
}

#define JUMP(R)                                                 \
{                                                               \
    gsp->pc = R##REG(DSTREG(op));                                       \
    CORRECT_ODD_PC("JUMP");                                     \
    COUNT_CYCLES(2);                                            \
}
static void jump_a(tms34010_t *gsp, uint16_t op) { JUMP(A); }
static void jump_b(tms34010_t *gsp, uint16_t op) { JUMP(B); }

static void popst(tms34010_t *gsp, uint16_t op)
{
    SET_ST(POP());
    COUNT_CYCLES(8);
}

static void pushst(tms34010_t *gsp, uint16_t op)
{
    PUSH(gsp->st);
    COUNT_CYCLES(2);
}

#define PUTST(R)                                                \
{                                                               \
    SET_ST(R##REG(DSTREG(op)));                                \
    COUNT_CYCLES(3);                                            \
}
static void putst_a(tms34010_t *gsp, uint16_t op) { PUTST(A); }
static void putst_b(tms34010_t *gsp, uint16_t op) { PUTST(B); }

static void reti(tms34010_t *gsp, uint16_t op)
{
    int32_t st = POP();
    gsp->pc = POP();
    CORRECT_ODD_PC("RETI");
    SET_ST(st);
    COUNT_CYCLES(11);
}

static void rets(tms34010_t *gsp, uint16_t op)
{
    uint32_t offs;
    gsp->pc = POP();
    CORRECT_ODD_PC("RETS");
    offs = PARAM_N(op);
    if (offs)
    {
        SP()+=(offs<<4);
    }
    COUNT_CYCLES(7);
}

#define REV(R)                                                  \
{                                                               \
    R##REG(DSTREG(op)) = 0x0008;                                    \
    COUNT_CYCLES(1);                                            \
}
static void rev_a(tms34010_t *gsp, uint16_t op) { REV(A); }
static void rev_b(tms34010_t *gsp, uint16_t op) { REV(B); }

static void trap(tms34010_t *gsp, uint16_t op)
{
    uint32_t t = PARAM_N(op);
    if (t)
    {
        PUSH(gsp->pc);
        PUSH(gsp->st);
    }
    RESET_ST();
    gsp->pc = RLONG(0xffffffe0-(t<<5));
    CORRECT_ODD_PC("TRAP");
    COUNT_CYCLES(16);
}




/* The graphics instructions. */
#include "vid_tms34010_gfx.h"

static void (*const opcode_table[65536 >> 4])(tms34010_t *gsp, uint16_t op) =
{
    /* 0x0000 0x0010 0x0020 0x0030 ... 0x00f0 */
    unimpl,     unimpl,     rev_a,      rev_b,      unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0x0100 */
    emu,        unimpl,     exgpc_a,    exgpc_b,    getpc_a,    getpc_b,    jump_a,     jump_b,
    getst_a,    getst_b,    putst_a,    putst_b,    popst,      unimpl,     pushst,     unimpl,
    /* 0x0200 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x0300 */
    nop,        unimpl,     clrc,       unimpl,     movb_aa,    unimpl,     dint,       unimpl,
    abs_a,      abs_b,      neg_a,      neg_b,      negb_a,     negb_b,     not_a,      not_b,
    /* 0x0400 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x0500 */
    sext0_a,    sext0_b,    zext0_a,    zext0_b,    setf0,      setf0,      setf0,      setf0,
    move0_ra_a, move0_ra_b, move0_ar_a, move0_ar_b, move0_aa,   unimpl,     movb_ra_a,  movb_ra_b,
    /* 0x0600 */
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0x0700 */
    sext1_a,    sext1_b,    zext1_a,    zext1_b,    setf1,      setf1,      setf1,      setf1,
    move1_ra_a, move1_ra_b, move1_ar_a, move1_ar_b, move1_aa,   unimpl,     movb_ar_a,  movb_ar_b,
    /* 0x0800 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x0900 */
    trap,       trap,       call_a,     call_b,     reti,       unimpl,     rets,       rets,
    mmtm_a,     mmtm_b,     mmfm_a,     mmfm_b,     movi_w_a,   movi_w_b,   movi_l_a,   movi_l_b,
    /* 0x0a00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x0b00 */
    addi_w_a,   addi_w_b,   addi_l_a,   addi_l_b,   cmpi_w_a,   cmpi_w_b,   cmpi_l_a,   cmpi_l_b,
    andi_a,     andi_b,     ori_a,      ori_b,      xori_a,     xori_b,     subi_w_a,   subi_w_b,
    /* 0x0c00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x0d00 */
    subi_l_a,   subi_l_b,   unimpl,     callr,      unimpl,     calla,      eint,       unimpl,
    dsj_a,      dsj_b,      dsjeq_a,    dsjeq_b,    dsjne_a,    dsjne_b,    setc,       unimpl,
    /* 0x0e00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x0f00 */
    pixblt_l_l, unimpl,     pixblt_l_xy,unimpl,     pixblt_xy_l,unimpl,     pixblt_xy_xy,unimpl,
    pixblt_b_l, unimpl,     pixblt_b_xy,unimpl,     fill_l,     unimpl,     fill_xy,    unimpl,
    /* 0x1000 */
    addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,
    addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,
    /* 0x1100 */
    addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,
    addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,
    /* 0x1200 */
    addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,
    addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,
    /* 0x1300 */
    addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,
    addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,     addk_a,     addk_b,
    /* 0x1400 */
    subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,
    subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,
    /* 0x1500 */
    subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,
    subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,
    /* 0x1600 */
    subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,
    subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,
    /* 0x1700 */
    subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,
    subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,     subk_a,     subk_b,
    /* 0x1800 */
    movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,
    movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,
    /* 0x1900 */
    movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,
    movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,
    /* 0x1a00 */
    movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,
    movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,
    /* 0x1b00 */
    movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,
    movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,     movk_a,     movk_b,
    /* 0x1c00 */
    btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,
    btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,
    /* 0x1d00 */
    btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,
    btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,
    /* 0x1e00 */
    btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,
    btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,
    /* 0x1f00 */
    btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,
    btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,   btst_k_a,   btst_k_b,
    /* 0x2000 */
    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,
    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,
    /* 0x2100 */
    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,
    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,
    /* 0x2200 */
    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,
    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,
    /* 0x2300 */
    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,
    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,    sla_k_a,    sla_k_b,
    /* 0x2400 */
    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,
    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,
    /* 0x2500 */
    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,
    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,
    /* 0x2600 */
    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,
    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,
    /* 0x2700 */
    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,
    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,    sll_k_a,    sll_k_b,
    /* 0x2800 */
    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,
    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,
    /* 0x2900 */
    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,
    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,
    /* 0x2a00 */
    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,
    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,
    /* 0x2b00 */
    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,
    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,    sra_k_a,    sra_k_b,
    /* 0x2c00 */
    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,
    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,
    /* 0x2d00 */
    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,
    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,
    /* 0x2e00 */
    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,
    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,
    /* 0x2f00 */
    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,
    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,    srl_k_a,    srl_k_b,
    /* 0x3000 */
    rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,
    rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,
    /* 0x3100 */
    rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,
    rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,
    /* 0x3200 */
    rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,
    rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,
    /* 0x3300 */
    rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,
    rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,     rl_k_a,     rl_k_b,
    /* 0x3400 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x3500 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x3600 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x3700 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x3800 */
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    /* 0x3900 */
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    /* 0x3a00 */
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    /* 0x3b00 */
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    /* 0x3c00 */
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    /* 0x3d00 */
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    /* 0x3e00 */
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    /* 0x3f00 */
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,     dsjs_a,     dsjs_b,
    /* 0x4000 */
    add_a,      add_b,      add_a,      add_b,      add_a,      add_b,      add_a,      add_b,
    add_a,      add_b,      add_a,      add_b,      add_a,      add_b,      add_a,      add_b,
    /* 0x4100 */
    add_a,      add_b,      add_a,      add_b,      add_a,      add_b,      add_a,      add_b,
    add_a,      add_b,      add_a,      add_b,      add_a,      add_b,      add_a,      add_b,
    /* 0x4200 */
    addc_a,     addc_b,     addc_a,     addc_b,     addc_a,     addc_b,     addc_a,     addc_b,
    addc_a,     addc_b,     addc_a,     addc_b,     addc_a,     addc_b,     addc_a,     addc_b,
    /* 0x4300 */
    addc_a,     addc_b,     addc_a,     addc_b,     addc_a,     addc_b,     addc_a,     addc_b,
    addc_a,     addc_b,     addc_a,     addc_b,     addc_a,     addc_b,     addc_a,     addc_b,
    /* 0x4400 */
    sub_a,      sub_b,      sub_a,      sub_b,      sub_a,      sub_b,      sub_a,      sub_b,
    sub_a,      sub_b,      sub_a,      sub_b,      sub_a,      sub_b,      sub_a,      sub_b,
    /* 0x4500 */
    sub_a,      sub_b,      sub_a,      sub_b,      sub_a,      sub_b,      sub_a,      sub_b,
    sub_a,      sub_b,      sub_a,      sub_b,      sub_a,      sub_b,      sub_a,      sub_b,
    /* 0x4600 */
    subb_a,     subb_b,     subb_a,     subb_b,     subb_a,     subb_b,     subb_a,     subb_b,
    subb_a,     subb_b,     subb_a,     subb_b,     subb_a,     subb_b,     subb_a,     subb_b,
    /* 0x4700 */
    subb_a,     subb_b,     subb_a,     subb_b,     subb_a,     subb_b,     subb_a,     subb_b,
    subb_a,     subb_b,     subb_a,     subb_b,     subb_a,     subb_b,     subb_a,     subb_b,
    /* 0x4800 */
    cmp_a,      cmp_b,      cmp_a,      cmp_b,      cmp_a,      cmp_b,      cmp_a,      cmp_b,
    cmp_a,      cmp_b,      cmp_a,      cmp_b,      cmp_a,      cmp_b,      cmp_a,      cmp_b,
    /* 0x4900 */
    cmp_a,      cmp_b,      cmp_a,      cmp_b,      cmp_a,      cmp_b,      cmp_a,      cmp_b,
    cmp_a,      cmp_b,      cmp_a,      cmp_b,      cmp_a,      cmp_b,      cmp_a,      cmp_b,
    /* 0x4a00 */
    btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,
    btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,
    /* 0x4b00 */
    btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,
    btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,   btst_r_a,   btst_r_b,
    /* 0x4c00 */
    move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,
    move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,
    /* 0x4d00 */
    move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,
    move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,  move_rr_a,  move_rr_b,
    /* 0x4e00 */
    move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx,
    move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx,
    /* 0x4f00 */
    move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx,
    move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx, move_rr_ax, move_rr_bx,
    /* 0x5000 */
    and_a,      and_b,      and_a,      and_b,      and_a,      and_b,      and_a,      and_b,
    and_a,      and_b,      and_a,      and_b,      and_a,      and_b,      and_a,      and_b,
    /* 0x5100 */
    and_a,      and_b,      and_a,      and_b,      and_a,      and_b,      and_a,      and_b,
    and_a,      and_b,      and_a,      and_b,      and_a,      and_b,      and_a,      and_b,
    /* 0x5200 */
    andn_a,     andn_b,     andn_a,     andn_b,     andn_a,     andn_b,     andn_a,     andn_b,
    andn_a,     andn_b,     andn_a,     andn_b,     andn_a,     andn_b,     andn_a,     andn_b,
    /* 0x5300 */
    andn_a,     andn_b,     andn_a,     andn_b,     andn_a,     andn_b,     andn_a,     andn_b,
    andn_a,     andn_b,     andn_a,     andn_b,     andn_a,     andn_b,     andn_a,     andn_b,
    /* 0x5400 */
    or_a,       or_b,       or_a,       or_b,       or_a,       or_b,       or_a,       or_b,
    or_a,       or_b,       or_a,       or_b,       or_a,       or_b,       or_a,       or_b,
    /* 0x5500 */
    or_a,       or_b,       or_a,       or_b,       or_a,       or_b,       or_a,       or_b,
    or_a,       or_b,       or_a,       or_b,       or_a,       or_b,       or_a,       or_b,
    /* 0x5600 */
    xor_a,      xor_b,      xor_a,      xor_b,      xor_a,      xor_b,      xor_a,      xor_b,
    xor_a,      xor_b,      xor_a,      xor_b,      xor_a,      xor_b,      xor_a,      xor_b,
    /* 0x5700 */
    xor_a,      xor_b,      xor_a,      xor_b,      xor_a,      xor_b,      xor_a,      xor_b,
    xor_a,      xor_b,      xor_a,      xor_b,      xor_a,      xor_b,      xor_a,      xor_b,
    /* 0x5800 */
    divs_a,     divs_b,     divs_a,     divs_b,     divs_a,     divs_b,     divs_a,     divs_b,
    divs_a,     divs_b,     divs_a,     divs_b,     divs_a,     divs_b,     divs_a,     divs_b,
    /* 0x5900 */
    divs_a,     divs_b,     divs_a,     divs_b,     divs_a,     divs_b,     divs_a,     divs_b,
    divs_a,     divs_b,     divs_a,     divs_b,     divs_a,     divs_b,     divs_a,     divs_b,
    /* 0x5a00 */
    divu_a,     divu_b,     divu_a,     divu_b,     divu_a,     divu_b,     divu_a,     divu_b,
    divu_a,     divu_b,     divu_a,     divu_b,     divu_a,     divu_b,     divu_a,     divu_b,
    /* 0x5b00 */
    divu_a,     divu_b,     divu_a,     divu_b,     divu_a,     divu_b,     divu_a,     divu_b,
    divu_a,     divu_b,     divu_a,     divu_b,     divu_a,     divu_b,     divu_a,     divu_b,
    /* 0x5c00 */
    mpys_a,     mpys_b,     mpys_a,     mpys_b,     mpys_a,     mpys_b,     mpys_a,     mpys_b,
    mpys_a,     mpys_b,     mpys_a,     mpys_b,     mpys_a,     mpys_b,     mpys_a,     mpys_b,
    /* 0x5d00 */
    mpys_a,     mpys_b,     mpys_a,     mpys_b,     mpys_a,     mpys_b,     mpys_a,     mpys_b,
    mpys_a,     mpys_b,     mpys_a,     mpys_b,     mpys_a,     mpys_b,     mpys_a,     mpys_b,
    /* 0x5e00 */
    mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,
    mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,
    /* 0x5f00 */
    mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,
    mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,     mpyu_a,     mpyu_b,
    /* 0x6000 */
    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,
    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,
    /* 0x6100 */
    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,
    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,    sla_r_a,    sla_r_b,
    /* 0x6200 */
    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,
    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,
    /* 0x6300 */
    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,
    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,    sll_r_a,    sll_r_b,
    /* 0x6400 */
    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,
    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,
    /* 0x6500 */
    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,
    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,    sra_r_a,    sra_r_b,
    /* 0x6600 */
    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,
    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,
    /* 0x6700 */
    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,
    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,    srl_r_a,    srl_r_b,
    /* 0x6800 */
    rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,
    rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,
    /* 0x6900 */
    rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,
    rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,     rl_r_a,     rl_r_b,
    /* 0x6a00 */
    lmo_a,      lmo_b,      lmo_a,      lmo_b,      lmo_a,      lmo_b,      lmo_a,      lmo_b,
    lmo_a,      lmo_b,      lmo_a,      lmo_b,      lmo_a,      lmo_b,      lmo_a,      lmo_b,
    /* 0x6b00 */
    lmo_a,      lmo_b,      lmo_a,      lmo_b,      lmo_a,      lmo_b,      lmo_a,      lmo_b,
    lmo_a,      lmo_b,      lmo_a,      lmo_b,      lmo_a,      lmo_b,      lmo_a,      lmo_b,
    /* 0x6c00 */
    mods_a,     mods_b,     mods_a,     mods_b,     mods_a,     mods_b,     mods_a,     mods_b,
    mods_a,     mods_b,     mods_a,     mods_b,     mods_a,     mods_b,     mods_a,     mods_b,
    /* 0x6d00 */
    mods_a,     mods_b,     mods_a,     mods_b,     mods_a,     mods_b,     mods_a,     mods_b,
    mods_a,     mods_b,     mods_a,     mods_b,     mods_a,     mods_b,     mods_a,     mods_b,
    /* 0x6e00 */
    modu_a,     modu_b,     modu_a,     modu_b,     modu_a,     modu_b,     modu_a,     modu_b,
    modu_a,     modu_b,     modu_a,     modu_b,     modu_a,     modu_b,     modu_a,     modu_b,
    /* 0x6f00 */
    modu_a,     modu_b,     modu_a,     modu_b,     modu_a,     modu_b,     modu_a,     modu_b,
    modu_a,     modu_b,     modu_a,     modu_b,     modu_a,     modu_b,     modu_a,     modu_b,
    /* 0x7000 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7100 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7200 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7300 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7400 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7500 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7600 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7700 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7800 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7900 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7a00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7b00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7c00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7d00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7e00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x7f00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x8000 */
    move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b,
    move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b,
    /* 0x8100 */
    move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b,
    move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b, move0_rn_a, move0_rn_b,
    /* 0x8200 */
    move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b,
    move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b,
    /* 0x8300 */
    move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b,
    move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b, move1_rn_a, move1_rn_b,
    /* 0x8400 */
    move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b,
    move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b,
    /* 0x8500 */
    move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b,
    move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b, move0_nr_a, move0_nr_b,
    /* 0x8600 */
    move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b,
    move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b,
    /* 0x8700 */
    move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b,
    move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b, move1_nr_a, move1_nr_b,
    /* 0x8800 */
    move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b,
    move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b,
    /* 0x8900 */
    move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b,
    move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b, move0_nn_a, move0_nn_b,
    /* 0x8a00 */
    move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b,
    move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b,
    /* 0x8b00 */
    move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b,
    move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b, move1_nn_a, move1_nn_b,
    /* 0x8c00 */
    movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,
    movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,
    /* 0x8d00 */
    movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,
    movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,  movb_rn_a,  movb_rn_b,
    /* 0x8e00 */
    movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,
    movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,
    /* 0x8f00 */
    movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,
    movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,  movb_nr_a,  movb_nr_b,
    /* 0x9000 */
    move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,
    move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,
    /* 0x9100 */
    move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,
    move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,   move0_r_ni_a,   move0_r_ni_b,
    /* 0x9200 */
    move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,
    move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,
    /* 0x9300 */
    move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,
    move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,   move1_r_ni_a,   move1_r_ni_b,
    /* 0x9400 */
    move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,
    move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,
    /* 0x9500 */
    move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,
    move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,   move0_ni_r_a,   move0_ni_r_b,
    /* 0x9600 */
    move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,
    move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,
    /* 0x9700 */
    move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,
    move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,   move1_ni_r_a,   move1_ni_r_b,
    /* 0x9800 */
    move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,
    move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,
    /* 0x9900 */
    move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,
    move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,  move0_ni_ni_a,  move0_ni_ni_b,
    /* 0x9a00 */
    move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,
    move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,
    /* 0x9b00 */
    move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,
    move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,  move1_ni_ni_a,  move1_ni_ni_b,
    /* 0x9c00 */
    movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,
    movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,
    /* 0x9d00 */
    movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,
    movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,  movb_nn_a,  movb_nn_b,
    /* 0x9e00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0x9f00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xa000 */
    move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,
    move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,
    /* 0xa100 */
    move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,
    move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,   move0_r_dn_a,   move0_r_dn_b,
    /* 0xa200 */
    move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,
    move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,
    /* 0xa300 */
    move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,
    move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,   move1_r_dn_a,   move1_r_dn_b,
    /* 0xa400 */
    move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,
    move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,
    /* 0xa500 */
    move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,
    move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,   move0_dn_r_a,   move0_dn_r_b,
    /* 0xa600 */
    move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,
    move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,
    /* 0xa700 */
    move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,
    move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,   move1_dn_r_a,   move1_dn_r_b,
    /* 0xa800 */
    move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,
    move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,
    /* 0xa900 */
    move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,
    move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,  move0_dn_dn_a,  move0_dn_dn_b,
    /* 0xaa00 */
    move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,
    move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,
    /* 0xab00 */
    move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,
    move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,  move1_dn_dn_a,  move1_dn_dn_b,
    /* 0xac00 */
    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,
    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,
    /* 0xad00 */
    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,
    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,    movb_r_no_a,    movb_r_no_b,
    /* 0xae00 */
    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,
    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,
    /* 0xaf00 */
    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,
    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,    movb_no_r_a,    movb_no_r_b,
    /* 0xb000 */
    move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,
    move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,
    /* 0xb100 */
    move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,
    move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,   move0_r_no_a,   move0_r_no_b,
    /* 0xb200 */
    move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,
    move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,
    /* 0xb300 */
    move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,
    move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,   move1_r_no_a,   move1_r_no_b,
    /* 0xb400 */
    move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,
    move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,
    /* 0xb500 */
    move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,
    move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,   move0_no_r_a,   move0_no_r_b,
    /* 0xb600 */
    move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,
    move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,
    /* 0xb700 */
    move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,
    move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,   move1_no_r_a,   move1_no_r_b,
    /* 0xb800 */
    move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,
    move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,
    /* 0xb900 */
    move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,
    move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,  move0_no_no_a,  move0_no_no_b,
    /* 0xba00 */
    move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,
    move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,
    /* 0xbb00 */
    move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,
    move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,  move1_no_no_a,  move1_no_no_b,
    /* 0xbc00 */
    movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,
    movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,
    /* 0xbd00 */
    movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,
    movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,   movb_no_no_a,   movb_no_no_b,
    /* 0xbe00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xbf00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xc000 */
    j_UC_0,     j_UC_x,     j_UC_x,     j_UC_x,     j_UC_x,     j_UC_x,     j_UC_x,     j_UC_x,
    j_UC_8,     j_UC_x,     j_UC_x,     j_UC_x,     j_UC_x,     j_UC_x,     j_UC_x,     j_UC_x,
    /* 0xc100 */
    j_P_0,      j_P_x,      j_P_x,      j_P_x,      j_P_x,      j_P_x,      j_P_x,      j_P_x,
    j_P_8,      j_P_x,      j_P_x,      j_P_x,      j_P_x,      j_P_x,      j_P_x,      j_P_x,
    /* 0xc200 */
    j_LS_0,     j_LS_x,     j_LS_x,     j_LS_x,     j_LS_x,     j_LS_x,     j_LS_x,     j_LS_x,
    j_LS_8,     j_LS_x,     j_LS_x,     j_LS_x,     j_LS_x,     j_LS_x,     j_LS_x,     j_LS_x,
    /* 0xc300 */
    j_HI_0,     j_HI_x,     j_HI_x,     j_HI_x,     j_HI_x,     j_HI_x,     j_HI_x,     j_HI_x,
    j_HI_8,     j_HI_x,     j_HI_x,     j_HI_x,     j_HI_x,     j_HI_x,     j_HI_x,     j_HI_x,
    /* 0xc400 */
    j_LT_0,     j_LT_x,     j_LT_x,     j_LT_x,     j_LT_x,     j_LT_x,     j_LT_x,     j_LT_x,
    j_LT_8,     j_LT_x,     j_LT_x,     j_LT_x,     j_LT_x,     j_LT_x,     j_LT_x,     j_LT_x,
    /* 0xc500 */
    j_GE_0,     j_GE_x,     j_GE_x,     j_GE_x,     j_GE_x,     j_GE_x,     j_GE_x,     j_GE_x,
    j_GE_8,     j_GE_x,     j_GE_x,     j_GE_x,     j_GE_x,     j_GE_x,     j_GE_x,     j_GE_x,
    /* 0xc600 */
    j_LE_0,     j_LE_x,     j_LE_x,     j_LE_x,     j_LE_x,     j_LE_x,     j_LE_x,     j_LE_x,
    j_LE_8,     j_LE_x,     j_LE_x,     j_LE_x,     j_LE_x,     j_LE_x,     j_LE_x,     j_LE_x,
    /* 0xc700 */
    j_GT_0,     j_GT_x,     j_GT_x,     j_GT_x,     j_GT_x,     j_GT_x,     j_GT_x,     j_GT_x,
    j_GT_8,     j_GT_x,     j_GT_x,     j_GT_x,     j_GT_x,     j_GT_x,     j_GT_x,     j_GT_x,
    /* 0xc800 */
    j_C_0,      j_C_x,      j_C_x,      j_C_x,      j_C_x,      j_C_x,      j_C_x,      j_C_x,
    j_C_8,      j_C_x,      j_C_x,      j_C_x,      j_C_x,      j_C_x,      j_C_x,      j_C_x,
    /* 0xc900 */
    j_NC_0,     j_NC_x,     j_NC_x,     j_NC_x,     j_NC_x,     j_NC_x,     j_NC_x,     j_NC_x,
    j_NC_8,     j_NC_x,     j_NC_x,     j_NC_x,     j_NC_x,     j_NC_x,     j_NC_x,     j_NC_x,
    /* 0xca00 */
    j_EQ_0,     j_EQ_x,     j_EQ_x,     j_EQ_x,     j_EQ_x,     j_EQ_x,     j_EQ_x,     j_EQ_x,
    j_EQ_8,     j_EQ_x,     j_EQ_x,     j_EQ_x,     j_EQ_x,     j_EQ_x,     j_EQ_x,     j_EQ_x,
    /* 0xcb00 */
    j_NE_0,     j_NE_x,     j_NE_x,     j_NE_x,     j_NE_x,     j_NE_x,     j_NE_x,     j_NE_x,
    j_NE_8,     j_NE_x,     j_NE_x,     j_NE_x,     j_NE_x,     j_NE_x,     j_NE_x,     j_NE_x,
    /* 0xcc00 */
    j_V_0,      j_V_x,      j_V_x,      j_V_x,      j_V_x,      j_V_x,      j_V_x,      j_V_x,
    j_V_8,      j_V_x,      j_V_x,      j_V_x,      j_V_x,      j_V_x,      j_V_x,      j_V_x,
    /* 0xcd00 */
    j_NV_0,     j_NV_x,     j_NV_x,     j_NV_x,     j_NV_x,     j_NV_x,     j_NV_x,     j_NV_x,
    j_NV_8,     j_NV_x,     j_NV_x,     j_NV_x,     j_NV_x,     j_NV_x,     j_NV_x,     j_NV_x,
    /* 0xce00 */
    j_N_0,      j_N_x,      j_N_x,      j_N_x,      j_N_x,      j_N_x,      j_N_x,      j_N_x,
    j_N_8,      j_N_x,      j_N_x,      j_N_x,      j_N_x,      j_N_x,      j_N_x,      j_N_x,
    /* 0xcf00 */
    j_NN_0,     j_NN_x,     j_NN_x,     j_NN_x,     j_NN_x,     j_NN_x,     j_NN_x,     j_NN_x,
    j_NN_8,     j_NN_x,     j_NN_x,     j_NN_x,     j_NN_x,     j_NN_x,     j_NN_x,     j_NN_x,
    /* 0xd000 */
    move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,
    move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,
    /* 0xd100 */
    move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,
    move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,  move0_no_ni_a,  move0_no_ni_b,
    /* 0xd200 */
    move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,
    move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,
    /* 0xd300 */
    move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,
    move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,  move1_no_ni_a,  move1_no_ni_b,
    /* 0xd400 */
    move0_a_ni_a,move0_a_ni_b,unimpl,   unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0xd500 */
    exgf0_a,    exgf0_b,    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0xd600 */
    move1_a_ni_a,move1_a_ni_b,unimpl,   unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0xd700 */
    exgf1_a,    exgf1_b,    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0xd800 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xd900 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xda00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xdb00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xdc00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xdd00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xde00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xdf00 */
    unimpl,     line,       unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     line,       unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0xe000 */
    add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,
    add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,
    /* 0xe100 */
    add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,
    add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,   add_xy_a,   add_xy_b,
    /* 0xe200 */
    sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,
    sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,
    /* 0xe300 */
    sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,
    sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,   sub_xy_a,   sub_xy_b,
    /* 0xe400 */
    cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,
    cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,
    /* 0xe500 */
    cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,
    cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,   cmp_xy_a,   cmp_xy_b,
    /* 0xe600 */
    cpw_a,      cpw_b,      cpw_a,      cpw_b,      cpw_a,      cpw_b,      cpw_a,      cpw_b,
    cpw_a,      cpw_b,      cpw_a,      cpw_b,      cpw_a,      cpw_b,      cpw_a,      cpw_b,
    /* 0xe700 */
    cpw_a,      cpw_b,      cpw_a,      cpw_b,      cpw_a,      cpw_b,      cpw_a,      cpw_b,
    cpw_a,      cpw_b,      cpw_a,      cpw_b,      cpw_a,      cpw_b,      cpw_a,      cpw_b,
    /* 0xe800 */
    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,
    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,
    /* 0xe900 */
    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,
    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,    cvxyl_a,    cvxyl_b,
    /* 0xea00 */
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0xeb00 */
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,     unimpl,
    /* 0xec00 */
    movx_a,     movx_b,     movx_a,     movx_b,     movx_a,     movx_b,     movx_a,     movx_b,
    movx_a,     movx_b,     movx_a,     movx_b,     movx_a,     movx_b,     movx_a,     movx_b,
    /* 0xed00 */
    movx_a,     movx_b,     movx_a,     movx_b,     movx_a,     movx_b,     movx_a,     movx_b,
    movx_a,     movx_b,     movx_a,     movx_b,     movx_a,     movx_b,     movx_a,     movx_b,
    /* 0xee00 */
    movy_a,     movy_b,     movy_a,     movy_b,     movy_a,     movy_b,     movy_a,     movy_b,
    movy_a,     movy_b,     movy_a,     movy_b,     movy_a,     movy_b,     movy_a,     movy_b,
    /* 0xef00 */
    movy_a,     movy_b,     movy_a,     movy_b,     movy_a,     movy_b,     movy_a,     movy_b,
    movy_a,     movy_b,     movy_a,     movy_b,     movy_a,     movy_b,     movy_a,     movy_b,
    /* 0xf000 */
    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,
    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,
    /* 0xf100 */
    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,
    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,    pixt_rixy_a,    pixt_rixy_b,
    /* 0xf200 */
    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,
    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,
    /* 0xf300 */
    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,
    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,    pixt_ixyr_a,    pixt_ixyr_b,
    /* 0xf400 */
    pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,
    pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,
    /* 0xf500 */
    pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,
    pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,  pixt_ixyixy_a,  pixt_ixyixy_b,
    /* 0xf600 */
    drav_a,     drav_b,     drav_a,     drav_b,     drav_a,     drav_b,     drav_a,     drav_b,
    drav_a,     drav_b,     drav_a,     drav_b,     drav_a,     drav_b,     drav_a,     drav_b,
    /* 0xf700 */
    drav_a,     drav_b,     drav_a,     drav_b,     drav_a,     drav_b,     drav_a,     drav_b,
    drav_a,     drav_b,     drav_a,     drav_b,     drav_a,     drav_b,     drav_a,     drav_b,
    /* 0xf800 */
    pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,
    pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,
    /* 0xf900 */
    pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,
    pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,  pixt_ri_a,  pixt_ri_b,
    /* 0xfa00 */
    pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,
    pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,
    /* 0xfb00 */
    pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,
    pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,  pixt_ir_a,  pixt_ir_b,
    /* 0xfc00 */
    pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,
    pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,
    /* 0xfd00 */
    pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,
    pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,  pixt_ii_a,  pixt_ii_b,
    /* 0xfe00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    /* 0xff00 */
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop,
    illop,      illop,      illop,      illop,      illop,      illop,      illop,    illop
};

void
tms34010_execute_op(tms34010_t *gsp, uint16_t op)
{
    opcode_table[op >> 4](gsp, op);
}
