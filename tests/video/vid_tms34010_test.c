/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the TMS34010 core ported from MAME: known-answer rows
 *          from the examples of the TMS34010 User's Guide (SPVU001A, 1988,
 *          cited as "p. <printed> / PDF <page>"), rows for the behavior
 *          MAME leaves out (plane masking, window modes 1 and 2,
 *          interlaced timing, the display timing generator, undefined
 *          PSIZE values), a coverage gate over the operand forms used by
 *          the TIGA software, and a boot test of a TIGA graphics manager.
 *
 *          The boot test reads the graphics manager (TMS340 COFF) from the
 *          path in TMS34010_TIGAGM and is skipped when it is not set; no
 *          guest code is part of this file.
 *
 * Authors: skiretic
 *
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/vid_tms34010.h>

uint64_t tsc;
double   cpuclock = 33333333.0;

/* The core's slice timer: the stubs record it so rows can fire it. */
static pc_timer_t *slice;
void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }
void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start_timer ? TIMER_ENABLED : 0;
    slice           = timer;
}

/***************************************************************************
    Test board
***************************************************************************/

/* KAT board: 32 MB of flat memory covering GSP bit addresses 0-0FFFFFFFh;
   the upper address bits are ignored. */
#define KAT_BYTES (32u << 20)
static uint8_t *mem;

/* Boot board: 1 MB of VRAM at 0-7FFFFFh, aliased at 07800000h-07FFFFFFh
   (where the vectors at FFFFFC00h-FFFFFFFFh land when the board decodes
   27 address bits), board registers at 06000000h. */
static int      boot_mode;
static uint32_t wr_outside;
static uint32_t wr_board;
static uint32_t first_outside = 0xffffffff;

static uint16_t
board_read16(void *priv, uint32_t word_addr)
{
    uint32_t a = (word_addr << 4) & 0x0fffffff;

    (void) priv;
    if (!boot_mode)
        return *(uint16_t *) &mem[a >> 3];
    a &= 0x07ffffff;
    if (a >= 0x07800000)
        return *(uint16_t *) &mem[(a & 0x7fffff) >> 3];
    return 0xffff;
}

static void
board_write16(void *priv, uint32_t word_addr, uint16_t data, uint16_t mask)
{
    uint32_t a = (word_addr << 4) & 0x0fffffff;
    uint16_t *p;

    (void) priv;
    if (!boot_mode) {
        p  = (uint16_t *) &mem[a >> 3];
        *p = (*p & ~mask) | (data & mask);
        return;
    }
    a &= 0x07ffffff;
    if (a >= 0x07800000) {
        p  = (uint16_t *) &mem[(a & 0x7fffff) >> 3];
        *p = (*p & ~mask) | (data & mask);
    } else if ((a >> 24) == 6)
        wr_board++;
    else {
        if (!wr_outside)
            first_outside = word_addr << 4;
        wr_outside++;
    }
}

static tms34010_t g;

static void
fresh(void)
{
    memset(&g, 0, sizeof(g));
    g.read16  = board_read16;
    g.write16 = board_write16;
    if (boot_mode)
        tms34010_set_vram(&g, mem, 0, 1u << 20);
    else
        tms34010_set_vram(&g, mem, 0, KAT_BYTES);
    tms34010_init(&g, 7500000, boot_mode);
}

static void     w16(uint32_t a, uint16_t v) { tms34010_write_word(&g, a, v); }
static uint16_t r16(uint32_t a) { return tms34010_read_word(&g, a); }

/***************************************************************************
    Rows
***************************************************************************/

#define AREG(n) (g.regs[n].reg)
#define BREG(n) (g.regs[30 - (n)].reg)
#define CODE    0x00100000u

static const char *cur_group;
static const char *cur_form;
static const char *cur_text;
static const char *cur_cite;
static int         cur_fail;
static int         light_rows; /* skip the memory clear between rows */
static int         rows_total;
static int         rows_failed;
static FILE       *oplog;
static uint16_t    code_words[8];
static int         code_n;
static int         code_pos;

static int  group_rows[64];
static int  group_fail[64];
static const char *group_names[64];
static int  ngroups;

#define MAX_FORMS 512
static const char *forms_seen[MAX_FORMS];
static int         nforms_seen;

static void
note_form(const char *form)
{
    for (int i = 0; i < nforms_seen; i++)
        if (!strcmp(forms_seen[i], form))
            return;
    if (nforms_seen < MAX_FORMS)
        forms_seen[nforms_seen++] = form;
}

static void row_end(void);

static void
group(const char *name)
{
    if (cur_text)
        row_end();
    cur_group             = name;
    group_names[ngroups]  = name;
    group_rows[ngroups]   = 0;
    group_fail[ngroups++] = 0;
}

static void
row(const char *form, const char *text, const char *cite)
{
    if (cur_text)
        row_end();
    cur_form = form;
    cur_text = text;
    cur_cite = cite;
    cur_fail = 0;
    code_n   = 0;
    code_pos = 0;
    if (!light_rows)
        memset(mem, 0, boot_mode ? (1u << 20) : KAT_BYTES);
    fresh();
    g.pc = CODE;
    if (form)
        note_form(form);
}

static void
row_end(void)
{
    rows_total++;
    group_rows[ngroups - 1]++;
    if (cur_fail) {
        rows_failed++;
        group_fail[ngroups - 1]++;
        printf("FAIL  %-10s %-24s %s\n", cur_group, cur_text, cur_cite);
    }
    if (oplog && cur_form && code_n) {
        fprintf(oplog, "%s|%s|", cur_form, cur_text);
        for (int i = 0; i < code_n; i++)
            fprintf(oplog, "%04X ", code_words[i]);
        fprintf(oplog, "\n");
    }
    cur_text = NULL;
}

static void
fail(const char *fmt, ...)
{
    va_list ap;

    if (!cur_fail)
        printf("----  %s: %s (%s)\n", cur_group, cur_text, cur_cite);
    cur_fail = 1;
    va_start(ap, fmt);
    printf("      ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

/* Instruction words at CODE; the first instruction's words are logged for
   the coverage cross-check. */
static void
code(int n, ...)
{
    va_list ap;

    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        uint16_t w = (uint16_t) va_arg(ap, int);

        w16(CODE + 16 * code_pos++, w);
        if (code_n < 8)
            code_words[code_n++] = w;
    }
    va_end(ap);
}

static void
code_at(uint32_t a, uint16_t w)
{
    w16(a, w);
}

/* One instruction. */
static void
step(void)
{
    g.icount = 0;
    tms34010_execute(&g, 1);
}

/* Until the PC parks on a JRUC to itself placed after the code. */
static void
run_to(uint32_t stop)
{
    code_at(stop, 0xc0ff);
    for (int i = 0; i < 2000; i++) {
        g.icount = 0;
        tms34010_execute(&g, 1000);
        if (g.pc == stop)
            return;
    }
    fail("did not reach %08X, PC=%08X", stop, g.pc);
}

static void
chk(const char *what, uint32_t got, uint32_t exp)
{
    if (got != exp)
        fail("%s = %08X, expected %08X", what, got, exp);
}

#define CHK_A(n, v)  chk("A" #n, AREG(n), (v))
#define CHK_B(n, v)  chk("B" #n, BREG(n), (v))
#define CHK_PC(v)    chk("PC", g.pc, (v))
#define CHK_ST(v)    chk("ST", g.st, (v))
#define CHK_M(a, v)  chk("mem@" #a, r16(a), (v))
#define CHK_IO(r, v) chk("io " #r, g.ioregs[r], (v))

/* "NCZV" with 0, 1 or x. */
static void
chk_flags(const char *nczv)
{
    static const uint32_t bits[4] = { 0x80000000u, 0x40000000, 0x20000000, 0x10000000 };

    for (int i = 0; i < 4; i++) {
        if (nczv[i] == 'x')
            continue;
        if (!!(g.st & bits[i]) != (nczv[i] == '1'))
            fail("flags %c%c%c%c, expected %s", (g.st & bits[0]) ? '1' : '0', (g.st & bits[1]) ? '1' : '0',
                 (g.st & bits[2]) ? '1' : '0', (g.st & bits[3]) ? '1' : '0', nczv);
    }
}

#define ST_C  0x40000000u
#define ST_Z  0x20000000u
#define ST_V  0x10000000u
#define ST_P  0x02000000u
#define ST_IE 0x00200000u

/* I/O register write the way the GSP does it. */
static void
io(int reg, uint16_t v)
{
    tms34010_io_write(&g, reg, v, 0xffff);
}

/* Encodings, A file unless the register number has 16 added (B file). */
#define RR(b, s, d) ((b) | (((s) & 15) << 5) | ((d) & 0x1f))
#define R1(b, d)    ((b) | ((d) & 0x1f))
#define KR(b, k, d) ((b) | (((k) & 0x1f) << 5) | ((d) & 0x1f))
#define B_(n)       ((n) | 16)
#define LO(v)       ((uint16_t) (v))
#define HI(v)       ((uint16_t) ((uint32_t) (v) >> 16))
#define SETF_ST(fs0, fe0, fs1, fe1) (0x00000000u | ((fs0) & 0x1f) | ((fe0) << 5) | (((fs1) & 0x1f) << 6) | ((fe1) << 11))

/***************************************************************************
    Register-to-register rows
***************************************************************************/

typedef struct {
    const char *form;
    const char *text;
    const char *cite;
    uint16_t    w[5];
    int         nw;
    uint32_t    st;        /* ST before */
    int         r1, r2;    /* A registers set before (-1: none) */
    uint32_t    v1, v2;
    int         o1, o2;    /* A registers checked after (-1: none) */
    uint32_t    e1, e2;
    const char *nczv;      /* flags after, or NULL */
} alu_t;

#define C1 (0x00000010u | ST_C)
#define C0 0x00000010u

static const alu_t alu_rows[] = {
    /* ABS, p. 12-35 / PDF 308 */
    { "ABS R", "ABS A1", "p. 12-35 / PDF 308", { R1(0x0380, 1) }, 1, C0, 1, -1, 0x7fffffff, 0, 1, -1, 0x7fffffff, 0, "1x00" },
    { "ABS R", "ABS A1", "p. 12-35 / PDF 308", { R1(0x0380, 1) }, 1, C0, 1, -1, 0xffffffff, 0, 1, -1, 0x00000001, 0, "0x00" },
    { "ABS R", "ABS A1", "p. 12-35 / PDF 308", { R1(0x0380, 1) }, 1, C0, 1, -1, 0x80000000, 0, 1, -1, 0x80000000, 0, "1x01" },
    /* ADD, p. 12-36 / PDF 309 */
    { "ADD R,R", "ADD A1,A0", "p. 12-36 / PDF 309", { RR(0x4000, 1, 0) }, 1, C0, 1, 0, 0xffffffff, 0xffffffff, 0, -1, 0xfffffffe, 0, "1100" },
    { "ADD R,R", "ADD A1,A0", "p. 12-36 / PDF 309", { RR(0x4000, 1, 0) }, 1, C0, 1, 0, 0xffffffff, 0x80000000, 0, -1, 0x7fffffff, 0, "0101" },
    { "ADD R,R", "ADD A1,A0", "p. 12-36 / PDF 309", { RR(0x4000, 1, 0) }, 1, C0, 1, 0, 0x7fffffff, 0x00000001, 0, -1, 0x80000000, 0, "1001" },
    { "ADD R,R", "ADD B1,B0", "p. 12-36 / PDF 309", { RR(0x4000, 1, B_(0)) }, 1, C0, -1, -1, 0, 0, -1, -1, 0, 0, "0010" },
    /* ADDC, p. 12-37 / PDF 310 */
    { "ADDC R,R", "ADDC A1,A0", "p. 12-37 / PDF 310", { RR(0x4200, 1, 0) }, 1, C1, 1, 0, 0xffffffff, 0xffffffff, 0, -1, 0xffffffff, 0, "1100" },
    { "ADDC R,R", "ADDC A1,A0", "p. 12-37 / PDF 310", { RR(0x4200, 1, 0) }, 1, C1, 1, 0, 0x7fffffff, 0x00000001, 0, -1, 0x80000001, 0, "1001" },
    { "ADDC R,R", "ADDC A1,A0", "p. 12-37 / PDF 310", { RR(0x4200, 1, 0) }, 1, C1, 1, 0, 0x00000002, 0x00000002, 0, -1, 0x00000005, 0, "0000" },
    { "ADDC R,R", "ADDC A1,A0", "p. 12-37 / PDF 310", { RR(0x4200, 1, 0) }, 1, C0, 1, 0, 0xffffffff, 0x80000000, 0, -1, 0x7fffffff, 0, "0101" },
    /* C is the carry out of Rs + Rd + C (status bits, p. 12-37 / PDF 310) */
    { "ADDC R,R", "ADDC A1,A0 (carry in only)", "p. 12-37 / PDF 310", { RR(0x4200, 1, 0) }, 1, C1, 1, 0, 0xffffffff, 0x00000000, 0, -1, 0x00000000, 0, "0110" },
    /* ADDI, p. 12-38..12-39 / PDF 311-312 */
    { "ADDI n,R", "ADDI 1,A0", "p. 12-38 / PDF 311", { R1(0x0b00, 0), 1 }, 2, C0, 0, -1, 0xffffffff, 0, 0, -1, 0x00000000, 0, "0110" },
    { "ADDI n,R", "ADDI 32767,A0", "p. 12-38 / PDF 311", { R1(0x0b00, 0), 0x7fff }, 2, C0, 0, -1, 0x00000002, 0, 0, -1, 0x00008001, 0, "0000" },
    { "ADDI n,R", "ADDI 80000000h,A0", "p. 12-39 / PDF 312", { R1(0x0b20, 0), 0x0000, 0x8000 }, 3, C0, 0, -1, 0x7fffffff, 0, 0, -1, 0xffffffff, 0, "1000" },
    { "ADDI n,R", "ADDI 32768,A0", "p. 12-39 / PDF 312", { R1(0x0b20, 0), 0x8000, 0x0000 }, 3, C0, 0, -1, 0x7fffffff, 0, 0, -1, 0x80007fff, 0, "1001" },
    /* ADDK, p. 12-40 / PDF 313 */
    { "INC R", "ADDK 1,A0", "p. 12-40 / PDF 313", { KR(0x1000, 1, 0) }, 1, C0, 0, -1, 0xffffffff, 0, 0, -1, 0x00000000, 0, "0110" },
    { "INC R", "ADDK 1,A0", "p. 12-40 / PDF 313", { KR(0x1000, 1, 0) }, 1, C0, 0, -1, 0x7fffffff, 0, 0, -1, 0x80000000, 0, "1001" },
    { "ADDK n,R", "ADDK 32,A0", "p. 12-40 / PDF 313", { KR(0x1000, 0, 0) }, 1, C0, 0, -1, 0x80000000, 0, 0, -1, 0x80000020, 0, "1000" },
    /* ADDXY, p. 12-41 / PDF 314 */
    { "ADDXY R,R", "ADDXY A1,A0", "p. 12-41 / PDF 314", { RR(0xe000, 1, 0) }, 1, C0, 1, 0, 0x00000000, 0x00000000, 0, -1, 0x00000000, 0, "1010" },
    { "ADDXY R,R", "ADDXY A1,A0", "p. 12-41 / PDF 314", { RR(0xe000, 1, 0) }, 1, C0, 1, 0, 0x00000000, 0x00010001, 0, -1, 0x00010001, 0, "0000" },
    { "ADDXY R,R", "ADDXY A1,A0", "p. 12-41 / PDF 314", { RR(0xe000, 1, 0) }, 1, C0, 1, 0, 0x0000ffff, 0x00000001, 0, -1, 0x00000000, 0, "1010" },
    /* AND, p. 12-42 / PDF 315 */
    { "AND R,R", "AND A1,A0", "p. 12-42 / PDF 315", { RR(0x5000, 1, 0) }, 1, C0, 1, 0, 0xaaaaaaaa, 0x55555555, 0, -1, 0x00000000, 0, "xx1x" },
    { "AND R,R", "AND A1,A0", "p. 12-42 / PDF 315", { RR(0x5000, 1, 0) }, 1, C0, 1, 0, 0xffffffff, 0xaaaaaaaa, 0, -1, 0xaaaaaaaa, 0, "xx0x" },
    /* ANDI encodes the 1s complement of its immediate, p. 12-43 / PDF 316 */
    { "ANDI n,R", "ANDI 0AAAAAAAAh,A0", "p. 12-43 / PDF 316", { R1(0x0b80, 0), 0x5555, 0x5555 }, 3, C0, 0, -1, 0x55555555, 0, 0, -1, 0x00000000, 0, "xx1x" },
    { "ANDI n,R", "ANDI 0AAAAAAAAh,A0", "p. 12-43 / PDF 316", { R1(0x0b80, 0), 0x5555, 0x5555 }, 3, C0, 0, -1, 0xaaaaaaaa, 0, 0, -1, 0xaaaaaaaa, 0, "xx0x" },
    /* ANDN, p. 12-44 / PDF 317 */
    { "ANDN R,R", "ANDN A1,A0", "p. 12-44 / PDF 317", { RR(0x5200, 1, 0) }, 1, C0, 1, 0, 0xaaaaaaaa, 0x55555555, 0, -1, 0x55555555, 0, "xx0x" },
    { "ANDN R,R", "ANDN A1,A0", "p. 12-44 / PDF 317", { RR(0x5200, 1, 0) }, 1, C0, 1, 0, 0xaaaaaaaa, 0xaaaaaaaa, 0, -1, 0x00000000, 0, "xx1x" },
    /* BTST K encodes 31 - K, p. 12-46 / PDF 319 */
    { "BTST n,R", "BTST 0,A0", "p. 12-46 / PDF 319", { KR(0x1c00, 31 - 0, 0) }, 1, C0, 0, -1, 0x55555555, 0, -1, -1, 0, 0, "xx0x" },
    { "BTST n,R", "BTST 31,A0", "p. 12-46 / PDF 319", { KR(0x1c00, 31 - 31, 0) }, 1, C0, 0, -1, 0x55555555, 0, -1, -1, 0, 0, "xx1x" },
    { "BTST n,R", "BTST 15,A0", "p. 12-46 / PDF 319", { KR(0x1c00, 31 - 15, 0) }, 1, C0, 0, -1, 0xaaaaaaaa, 0, -1, -1, 0, 0, "xx0x" },
    /* BTST Rs,Rd, p. 12-47 / PDF 320 */
    { "BTST R,R", "BTST A1,A0", "p. 12-47 / PDF 320", { RR(0x4a00, 1, 0) }, 1, C0, 1, 0, 0x0000000f, 0x55555555, -1, -1, 0, 0, "xx1x" },
    { "BTST R,R", "BTST A1,A0", "p. 12-47 / PDF 320", { RR(0x4a00, 1, 0) }, 1, C0, 1, 0, 0x0000000f, 0xaaaaaaaa, -1, -1, 0, 0, "xx0x" },
    /* CLR = XOR Rd,Rd, p. 12-51 / PDF 324 */
    { "CLR R", "CLR A0", "p. 12-51 / PDF 324", { RR(0x5600, 0, 0) }, 1, C0, 0, -1, 0xaaaaaaaa, 0, 0, -1, 0x00000000, 0, "xx1x" },
    /* CMP, p. 12-53 / PDF 326 */
    { "CMP R,R", "CMP A1,A0", "p. 12-53 / PDF 326", { RR(0x4800, 1, 0) }, 1, C0, 1, 0, 0x00000001, 0x00000001, -1, -1, 0, 0, "0010" },
    { "CMP R,R", "CMP A1,A0", "p. 12-53 / PDF 326", { RR(0x4800, 1, 0) }, 1, C0, 1, 0, 0x00000001, 0x80000000, -1, -1, 0, 0, "0001" },
    { "CMP R,R", "CMP A1,A0", "p. 12-53 / PDF 326", { RR(0x4800, 1, 0) }, 1, C0, 1, 0, 0xffffffff, 0x7fffffff, -1, -1, 0, 0, "1101" },
    /* CMPI IW encodes the 1s complement, p. 12-54 / PDF 327 */
    { "CMPI n,R", "CMPI 1,A0", "p. 12-54 / PDF 327", { R1(0x0b40, 0), LO(~1u) }, 2, C0, 0, -1, 0x00000000, 0, -1, -1, 0, 0, "1100" },
    { "CMPI n,R", "CMPI 1,A0", "p. 12-54 / PDF 327", { R1(0x0b40, 0), LO(~1u) }, 2, C0, 0, -1, 0x80000000, 0, -1, -1, 0, 0, "0001" },
    { "CMPI n,R", "CMPI 8000h,A0,L", "p. 12-55 / PDF 328", { R1(0x0b60, 0), LO(~0x8000u), HI(~0x8000u) }, 3, C0, 0, -1, 0x00007fff, 0, -1, -1, 0, 0, "1100" },
    { "CMPI n,R", "CMPI 8000h,A0,L", "p. 12-55 / PDF 328", { R1(0x0b60, 0), LO(~0x8000u), HI(~0x8000u) }, 3, C0, 0, -1, 0x80007fff, 0, -1, -1, 0, 0, "0001" },
    /* CMPXY, p. 12-56 / PDF 329 */
    { "CMPXY R,R", "CMPXY A1,A0", "p. 12-56 / PDF 329", { RR(0xe400, 1, 0) }, 1, C0, 1, 0, 0x00090009, 0x00010001, -1, -1, 0, 0, "0101" },
    { "CMPXY R,R", "CMPXY A1,A0", "p. 12-56 / PDF 329", { RR(0xe400, 1, 0) }, 1, C0, 1, 0, 0x00090009, 0x00090009, -1, -1, 0, 0, "1010" },
    { "CMPXY R,R", "CMPXY A1,A0", "p. 12-56 / PDF 329", { RR(0xe400, 1, 0) }, 1, C0, 1, 0, 0x00090009, 0x00000010, -1, -1, 0, 0, "0100" },
    /* DEC = SUBK 1, p. 12-61 / PDF 334 */
    { "DEC R", "DEC A1", "p. 12-61 / PDF 334", { KR(0x1400, 1, 1) }, 1, C0, 1, -1, 0x00000000, 0, 1, -1, 0xffffffff, 0, "1100" },
    { "DEC R", "DEC A1", "p. 12-61 / PDF 334", { KR(0x1400, 1, 1) }, 1, C0, 1, -1, 0x80000000, 0, 1, -1, 0x7fffffff, 0, "0001" },
    /* DIVS, p. 12-64 / PDF 337 */
    { "DIVS R,R", "DIVS A2,A0", "p. 12-64 / PDF 337", { RR(0x5800, 2, 0) }, 1, C0, 0, 1, 0x12345678, 0x87654321, 0, 1, 0xd95bc60a, 0x15ca1dd7, "1x00" },
    /* DIVU, p. 12-66 / PDF 339 */
    { "DIVU R,R", "DIVU A2,A0", "p. 12-66 / PDF 339", { RR(0x5a00, 2, 0) }, 1, C0, 0, 1, 0x12345678, 0x87654321, 0, 1, 0x26a439f6, 0x15ca1dd7, "xx00" },
    /* INC = ADDK 1, p. 12-91 / PDF 364 */
    { "INC R", "INC A1", "p. 12-91 / PDF 364", { KR(0x1000, 1, 1) }, 1, C0, 1, -1, 0xffffffff, 0, 1, -1, 0x00000000, 0, "0110" },
    /* LMO, p. 12-108 / PDF 381 */
    { "LMO R,R", "LMO A0,A1", "p. 12-108 / PDF 381", { RR(0x6a00, 0, 1) }, 1, C0, 0, -1, 0x00000001, 0, 1, -1, 0x0000001f, 0, "xx0x" },
    { "LMO R,R", "LMO A0,A1", "p. 12-108 / PDF 381", { RR(0x6a00, 0, 1) }, 1, C0, 0, -1, 0x08000000, 0, 1, -1, 0x00000004, 0, "xx0x" },
    { "LMO R,R", "LMO A0,A1", "p. 12-108 / PDF 381", { RR(0x6a00, 0, 1) }, 1, C0, 0, -1, 0x00000000, 0, 1, -1, 0x00000000, 0, "xx1x" },
    /* MODS, p. 12-113 / PDF 386 */
    { "MODS R,R", "MODS A0,A1", "p. 12-113 / PDF 386", { RR(0x6c00, 0, 1) }, 1, C0, 0, 1, 0x00000004, 0x00000007, 1, -1, 0x00000003, 0, "0x00" },
    { "MODS R,R", "MODS A0,A1", "p. 12-113 / PDF 386", { RR(0x6c00, 0, 1) }, 1, C0, 0, 1, 0x00000000, 0xfffffff9, 1, -1, 0xfffffff9, 0, "0x01" },
    /* MODU, p. 12-114 / PDF 387 */
    { "MODU R,R", "MODU A0,A1", "p. 12-114 / PDF 387", { RR(0x6e00, 0, 1) }, 1, C0, 0, 1, 0x00000004, 0x00000008, 1, -1, 0x00000000, 0, "xx10" },
    { "MODU R,R", "MODU A0,A1", "p. 12-114 / PDF 387", { RR(0x6e00, 0, 1) }, 1, C0, 0, 1, 0x00000004, 0x00000007, 1, -1, 0x00000003, 0, "xx00" },
    /* MOVE Rs,Rd, p. 12-126 / PDF 399 */
    { "MOVE R,R", "MOVE A0,A1", "p. 12-126 / PDF 399", { RR(0x4c00, 0, 1) }, 1, C0, 0, -1, 0x0000ffff, 0, 1, -1, 0x0000ffff, 0, "0x00" },
    { "MOVE R,R", "MOVE A0,A1", "p. 12-126 / PDF 399", { RR(0x4c00, 0, 1) }, 1, C0, 0, -1, 0xffffffff, 0, 1, -1, 0xffffffff, 0, "1x00" },
    { "MOVE R,R", "MOVE A0,B1", "p. 12-126 / PDF 399", { RR(0x4e00, 0, 1) }, 1, C0, 0, -1, 0x00000000, 0, -1, -1, 0, 0, "0x10" },
    /* MOVI, p. 12-159..12-160 / PDF 432-433 */
    { "MOVI n,R", "MOVI -32768,A0", "p. 12-159 / PDF 432", { R1(0x09c0, 0), 0x8000 }, 2, C0, -1, -1, 0, 0, 0, -1, 0xffff8000, 0, "1x00" },
    { "MOVI n,R", "MOVI 0,A0", "p. 12-159 / PDF 432", { R1(0x09c0, 0), 0x0000 }, 2, C0, -1, -1, 0, 0, 0, -1, 0x00000000, 0, "0x10" },
    { "MOVI n,R", "MOVI -32769,A0", "p. 12-160 / PDF 433", { R1(0x09e0, 0), 0x7fff, 0xffff }, 3, C0, -1, -1, 0, 0, 0, -1, 0xffff7fff, 0, "1x00" },
    /* MOVK, p. 12-161 / PDF 434 */
    { "MOVK n,R", "MOVK 8,A0", "p. 12-161 / PDF 434", { KR(0x1800, 8, 0) }, 1, C0, -1, -1, 0, 0, 0, -1, 0x00000008, 0, NULL },
    { "MOVK n,R", "MOVK 32,A0", "p. 12-161 / PDF 434", { KR(0x1800, 0, 0) }, 1, C0, -1, -1, 0, 0, 0, -1, 0x00000020, 0, NULL },
    /* MOVX / MOVY, p. 12-162..12-163 / PDF 435-436 */
    { "MOVX R,R", "MOVX A0,A1", "p. 12-162 / PDF 435", { RR(0xec00, 0, 1) }, 1, C0, 0, 1, 0x12345678, 0x00000000, 1, -1, 0x00005678, 0, NULL },
    { "MOVX R,R", "MOVX A0,A1", "p. 12-162 / PDF 435", { RR(0xec00, 0, 1) }, 1, C0, 0, 1, 0x00000000, 0xffffffff, 1, -1, 0xffff0000, 0, NULL },
    { "MOVY R,R", "MOVY A0,A1", "p. 12-163 / PDF 436", { RR(0xee00, 0, 1) }, 1, C0, 0, 1, 0x12345678, 0x00000000, 1, -1, 0x12340000, 0, NULL },
    { "MOVY R,R", "MOVY A0,A1", "p. 12-163 / PDF 436", { RR(0xee00, 0, 1) }, 1, C0, 0, 1, 0x00000000, 0xffffffff, 1, -1, 0x0000ffff, 0, NULL },
    /* MPYS, p. 12-165 / PDF 438 (FS1 = 32) */
    { "MPYS R,R", "MPYS A1,A0", "p. 12-165 / PDF 438", { RR(0x5c00, 1, 0) }, 1, C0, 0, 1, 0x7fffffff, 0x7fffffff, 0, 1, 0x3fffffff, 0x00000001, "0x0x" },
    { "MPYS R,R", "MPYS A1,A0", "p. 12-165 / PDF 438", { RR(0x5c00, 1, 0) }, 1, C0, 0, 1, 0x7fffffff, 0xffffffff, 0, 1, 0xffffffff, 0x80000001, "1x0x" },
    /* MPYU, p. 12-167 / PDF 440 */
    { "MPYU R,R", "MPYU A1,A0", "p. 12-167 / PDF 440", { RR(0x5e00, 1, 0) }, 1, C0, 0, 1, 0xffff0000, 0x10001010, 0, 1, 0x1000000f, 0xeff00000, "xx0x" },
    { "MPYU R,R", "MPYU A1,A0 (FS1=16)", "p. 12-167 / PDF 440", { RR(0x5e00, 1, 0) }, 1, 0x00000410u, 0, 1, 0xffff0000, 0x10001010, 0, 1, 0x0000100f, 0xeff00000, "xx0x" },
    /* NEG, p. 12-168 / PDF 441 */
    { "NEG R", "NEG A0", "p. 12-168 / PDF 441", { R1(0x03a0, 0) }, 1, C0, 0, -1, 0x55555555, 0, 0, -1, 0xaaaaaaab, 0, "1100" },
    { "NEG R", "NEG A0", "p. 12-168 / PDF 441", { R1(0x03a0, 0) }, 1, C0, 0, -1, 0x80000000, 0, 0, -1, 0x80000000, 0, "1101" },
    { "NEG R", "NEG A0", "p. 12-168 / PDF 441", { R1(0x03a0, 0) }, 1, C0, 0, -1, 0x00000000, 0, 0, -1, 0x00000000, 0, "0010" },
    /* NEGB, p. 12-169 / PDF 442 */
    { "NEGB R", "NEGB A0", "p. 12-169 / PDF 442", { R1(0x03c0, 0) }, 1, C1, 0, -1, 0x00000000, 0, 0, -1, 0xffffffff, 0, "1100" },
    { "NEGB R", "NEGB A0", "p. 12-169 / PDF 442", { R1(0x03c0, 0) }, 1, C1, 0, -1, 0x55555555, 0, 0, -1, 0xaaaaaaaa, 0, "1100" },
    { "NEGB R", "NEGB A0", "p. 12-169 / PDF 442", { R1(0x03c0, 0) }, 1, C1, 0, -1, 0x7fffffff, 0, 0, -1, 0x80000000, 0, "1100" },
    { "NEGB R", "NEGB A0", "p. 12-169 / PDF 442", { R1(0x03c0, 0) }, 1, C1, 0, -1, 0x80000000, 0, 0, -1, 0x7fffffff, 0, "0100" },
    { "NEGB R", "NEGB A0", "p. 12-169 / PDF 442", { R1(0x03c0, 0) }, 1, C1, 0, -1, 0xffffffff, 0, 0, -1, 0x00000000, 0, "0110" },
    { "NEGB R", "NEGB A0", "p. 12-169 / PDF 442", { R1(0x03c0, 0) }, 1, C0, 0, -1, 0x80000000, 0, 0, -1, 0x80000000, 0, "1101" },
    /* NOT, p. 12-171 / PDF 444 */
    { "NOT R", "NOT A0", "p. 12-171 / PDF 444", { R1(0x03e0, 0) }, 1, C0, 0, -1, 0x55555555, 0, 0, -1, 0xaaaaaaaa, 0, "xx0x" },
    { "NOT R", "NOT A0", "p. 12-171 / PDF 444", { R1(0x03e0, 0) }, 1, C0, 0, -1, 0xffffffff, 0, 0, -1, 0x00000000, 0, "xx1x" },
    /* OR / ORI, p. 12-172..12-173 / PDF 445-446 */
    { "OR R,R", "OR A0,A1", "p. 12-172 / PDF 445", { RR(0x5400, 0, 1) }, 1, C0, 0, 1, 0x55555555, 0xaaaaaaaa, 1, -1, 0xffffffff, 0, "xx0x" },
    { "OR R,R", "OR A0,A1", "p. 12-172 / PDF 445", { RR(0x5400, 0, 1) }, 1, C0, 0, 1, 0x00000000, 0x00000000, 1, -1, 0x00000000, 0, "xx1x" },
    { "ORI n,R", "ORI 0AAAAAAAAh,A0", "p. 12-173 / PDF 446", { R1(0x0ba0, 0), 0xaaaa, 0xaaaa }, 3, C0, 0, -1, 0x55555555, 0, 0, -1, 0xffffffff, 0, "xx0x" },
    /* RL, p. 12-234..12-235 / PDF 507-508 */
    { "RL n,R", "RL 1,A1", "p. 12-234 / PDF 507", { KR(0x3000, 1, 1) }, 1, C0, 1, -1, 0xf0000000, 0, 1, -1, 0xe0000001, 0, "x10x" },
    /* (the table's RL 30 row shows C=1, against the rule on the same page
       that C is the final LSB; it is not used) */
    { "RL n,R", "RL 4,A1", "p. 12-234 / PDF 507", { KR(0x3000, 4, 1) }, 1, C0, 1, -1, 0xf0000000, 0, 1, -1, 0x0000000f, 0, "x10x" },
    { "RL n,R", "RL 0,A1", "p. 12-234 / PDF 507", { KR(0x3000, 0, 1) }, 1, C0, 1, -1, 0x0000000f, 0, 1, -1, 0x0000000f, 0, "x00x" },
    { "RL R,R", "RL A0,A1", "p. 12-235 / PDF 508", { RR(0x6800, 0, 1) }, 1, C0, 0, 1, 0x00000004, 0xf0000000, 1, -1, 0x0000000f, 0, "x10x" },
    { "RL R,R", "RL A0,A1", "p. 12-235 / PDF 508", { RR(0x6800, 0, 1) }, 1, C0, 0, 1, 0x0000001f, 0xf0000000, 1, -1, 0x78000000, 0, "x00x" },
    /* SEXT / ZEXT, p. 12-238 / PDF 511, p. 12-257 / PDF 530 */
    { "SEXT R,0", "SEXT A0,0 (FS0=16)", "p. 12-238 / PDF 511", { R1(0x0500, 0) }, 1, 0x00000010u, 0, -1, 0x00008000, 0, 0, -1, 0xffff8000, 0, "1x0x" },
    { "SEXT R,0", "SEXT A0,0 (FS0=15)", "p. 12-238 / PDF 511", { R1(0x0500, 0) }, 1, 0x0000000fu, 0, -1, 0x00008000, 0, 0, -1, 0x00000000, 0, "0x1x" },
    { "SEXT R,1", "SEXT A0,1 (FS1=17)", "p. 12-238 / PDF 511", { R1(0x0700, 0) }, 1, 0x00000450u, 0, -1, 0x00008000, 0, 0, -1, 0x00008000, 0, "0x0x" },
    { "SEXT R,1", "SEXT A0,1 (FS1=16)", "p. 12-238 / PDF 511", { R1(0x0700, 0) }, 1, 0x00000410u, 0, -1, 0x00008000, 0, 0, -1, 0xffff8000, 0, "1x0x" },
    { "ZEXT R,0", "ZEXT A0,0 (FS0=31)", "p. 12-257 / PDF 530", { R1(0x0520, 0) }, 1, 0x0000001fu, 0, -1, 0xffffffff, 0, 0, -1, 0x7fffffff, 0, "xx0x" },
    { "ZEXT R,0", "ZEXT A0,0 (FS0=32)", "p. 12-257 / PDF 530", { R1(0x0520, 0) }, 1, 0x00000000u, 0, -1, 0xffffffff, 0, 0, -1, 0xffffffff, 0, "xx0x" },
    { "ZEXT R,1", "ZEXT A0,1 (FS1=16)", "p. 12-257 / PDF 530", { R1(0x0720, 0) }, 1, 0x00000410u, 0, -1, 0xffff0000, 0, 0, -1, 0x00000000, 0, "xx1x" },
    /* SLA, p. 12-239..12-240 / PDF 512-513 */
    { "SLA n,R", "SLA 1,A1", "p. 12-239 / PDF 512", { KR(0x2000, 1, 1) }, 1, C0, 1, -1, 0xcccccccc, 0, 1, -1, 0x99999998, 0, "1100" },
    { "SLA n,R", "SLA 2,A1", "p. 12-239 / PDF 512", { KR(0x2000, 2, 1) }, 1, C0, 1, -1, 0x33333333, 0, 1, -1, 0xcccccccc, 0, "1001" },
    { "SLA n,R", "SLA 2,A1", "p. 12-239 / PDF 512", { KR(0x2000, 2, 1) }, 1, C0, 1, -1, 0xcccccccc, 0, 1, -1, 0x33333330, 0, "0101" },
    { "SLA R,R", "SLA A0,A1", "p. 12-240 / PDF 513", { RR(0x6000, 0, 1) }, 1, C0, 0, 1, 0x00000002, 0x33333333, 1, -1, 0xcccccccc, 0, "1001" },
    { "SLA R,R", "SLA A0,A1", "p. 12-240 / PDF 513", { RR(0x6000, 0, 1) }, 1, C0, 0, 1, 0x00000000, 0xcccccccc, 1, -1, 0xcccccccc, 0, "1000" },
    /* SLL, p. 12-241..12-242 / PDF 514-515 */
    { "SLL n,R", "SLL 1,A1", "p. 12-241 / PDF 514", { KR(0x2400, 1, 1) }, 1, C0, 1, -1, 0x88888888, 0, 1, -1, 0x11111110, 0, "x10x" },
    { "SLL n,R", "SLL 30,A1", "p. 12-241 / PDF 514", { KR(0x2400, 30, 1) }, 1, C0, 1, -1, 0xfffffffc, 0, 1, -1, 0x00000000, 0, "x11x" },
    { "SLL R,R", "SLL A0,A1", "p. 12-242 / PDF 515", { RR(0x6200, 0, 1) }, 1, C0, 0, 1, 0x00000004, 0x88888888, 1, -1, 0x88888880, 0, "x00x" },
    /* SRA encodes the 2s complement of K, p. 12-243 / PDF 516 */
    { "SRA n,R", "SRA 8,A1", "p. 12-243 / PDF 516", { KR(0x2800, -8, 1) }, 1, C0, 1, -1, 0x7fff0000, 0, 1, -1, 0x007fff00, 0, "000x" },
    { "SRA n,R", "SRA 8,A1", "p. 12-243 / PDF 516", { KR(0x2800, -8, 1) }, 1, C0, 1, -1, 0xffff0000, 0, 1, -1, 0xffffff00, 0, "100x" },
    { "SRA n,R", "SRA 30,A1", "p. 12-243 / PDF 516", { KR(0x2800, -30, 1) }, 1, C0, 1, -1, 0x7fff0000, 0, 1, -1, 0x00000001, 0, "010x" },
    { "SRA R,R", "SRA A0,A1", "p. 12-244 / PDF 517", { RR(0x6400, 0, 1) }, 1, C0, 0, 1, 0x0000001f, 0x7fff0000, 1, -1, 0x3fff8000, 0, "000x" },
    { "SRA R,R", "SRA A0,A1", "p. 12-244 / PDF 517", { RR(0x6400, 0, 1) }, 1, C0, 0, 1, 0x00000018, 0x7fff0000, 1, -1, 0x007fff00, 0, "000x" },
    /* SRL, p. 12-245..12-246 / PDF 518-519 */
    { "SRL n,R", "SRL 1,A1", "p. 12-245 / PDF 518", { KR(0x2c00, -1, 1) }, 1, C0, 1, -1, 0x7fffffff, 0, 1, -1, 0x3fffffff, 0, "x10x" },
    { "SRL n,R", "SRL 30,A1", "p. 12-245 / PDF 518", { KR(0x2c00, -30, 1) }, 1, C0, 1, -1, 0x7fff0000, 0, 1, -1, 0x00000001, 0, "x10x" },
    { "SRL R,R", "SRL A0,A1", "p. 12-246 / PDF 519", { RR(0x6600, 0, 1) }, 1, C0, 0, 1, 0x00000018, 0x7fff0000, 1, -1, 0x007fff00, 0, "x00x" },
    /* SUB, p. 12-247 / PDF 520 */
    { "SUB R,R", "SUB A1,A0", "p. 12-247 / PDF 520", { RR(0x4400, 1, 0) }, 1, C0, 1, 0, 0x00000002, 0x00000001, 0, -1, 0xffffffff, 0, "1100" },
    { "SUB R,R", "SUB A1,A0", "p. 12-247 / PDF 520", { RR(0x4400, 1, 0) }, 1, C0, 1, 0, 0x00000001, 0x80000000, 0, -1, 0x7fffffff, 0, "0001" },
    /* SUBB, p. 12-248 / PDF 521 */
    { "SUBB R,R", "SUBB A1,A0", "p. 12-248 / PDF 521", { RR(0x4600, 1, 0) }, 1, C1, 1, 0, 0x00000001, 0x00000002, 0, -1, 0x00000000, 0, "0010" },
    { "SUBB R,R", "SUBB A1,A0", "p. 12-248 / PDF 521", { RR(0x4600, 1, 0) }, 1, C1, 1, 0, 0x00000002, 0x00000002, 0, -1, 0xffffffff, 0, "1100" },
    { "SUBB R,R", "SUBB A1,A0", "p. 12-248 / PDF 521", { RR(0x4600, 1, 0) }, 1, C1, 1, 0, 0xfffffffe, 0xfffffffe, 0, -1, 0xffffffff, 0, "1100" },
    { "SUBB R,R", "SUBB A1,A0", "p. 12-248 / PDF 521", { RR(0x4600, 1, 0) }, 1, C1, 1, 0, 0x00000001, 0x80000001, 0, -1, 0x7fffffff, 0, "0001" },
    { "SUBB R,R", "SUBB A1,A0", "p. 12-248 / PDF 521", { RR(0x4600, 1, 0) }, 1, C0, 1, 0, 0xfffffffe, 0x7ffffffe, 0, -1, 0x80000000, 0, "1101" },
    /* SUBI encodes the 1s complement, p. 12-249..12-250 / PDF 522-523 */
    { "SUBI n,R", "SUBI 32767,A0", "p. 12-249 / PDF 522", { R1(0x0be0, 0), LO(~32767u) }, 2, C0, 0, -1, 0x00007ffe, 0, 0, -1, 0xffffffff, 0, "1100" },
    { "SUBI n,R", "SUBI 32767,A0", "p. 12-249 / PDF 522", { R1(0x0be0, 0), LO(~32767u) }, 2, C0, 0, -1, 0x80007ffe, 0, 0, -1, 0x7fffffff, 0, "0001" },
    { "SUBI n,R", "SUBI 32770,A0", "p. 12-250 / PDF 523", { R1(0x0d00, 0), LO(~32770u), HI(~32770u) }, 3, C0, 0, -1, 0x00008001, 0, 0, -1, 0xffffffff, 0, "1100" },
    /* SUBK, p. 12-251 / PDF 524 */
    { "SUBK n,R", "SUBK 9,A0", "p. 12-251 / PDF 524", { KR(0x1400, 9, 0) }, 1, C0, 0, -1, 0x00000009, 0, 0, -1, 0x00000000, 0, "0010" },
    { "SUBK n,R", "SUBK 32,A0", "p. 12-251 / PDF 524", { KR(0x1400, 0, 0) }, 1, C0, 0, -1, 0x00000009, 0, 0, -1, 0xffffffe9, 0, "1100" },
    { "DEC R", "SUBK 1,A0", "p. 12-251 / PDF 524", { KR(0x1400, 1, 0) }, 1, C0, 0, -1, 0x80000000, 0, 0, -1, 0x7fffffff, 0, "0001" },
    /* SUBXY, p. 12-252 / PDF 525 */
    /* the table's Before columns are A0, then A1 */
    { "SUBXY R,R", "SUBXY A1,A0", "p. 12-252 / PDF 525", { RR(0xe200, 1, 0) }, 1, C0, 0, 1, 0x00090009, 0x00010001, 0, -1, 0x00080008, 0, "0000" },
    { "SUBXY R,R", "SUBXY A1,A0", "p. 12-252 / PDF 525", { RR(0xe200, 1, 0) }, 1, C0, 0, 1, 0x00090009, 0x00090009, 0, -1, 0x00000000, 0, "1010" },
    { "SUBXY R,R", "SUBXY A1,A0", "p. 12-252 / PDF 525", { RR(0xe200, 1, 0) }, 1, C0, 0, 1, 0x00090009, 0x00000010, 0, -1, 0x0009fff9, 0, "0001" },
    /* XOR / XORI, p. 12-255..12-256 / PDF 528-529 */
    { "XOR R,R", "XOR A0,A1", "p. 12-255 / PDF 528", { RR(0x5600, 0, 1) }, 1, C0, 0, 1, 0xffffffff, 0xaaaaaaaa, 1, -1, 0x55555555, 0, "xx0x" },
    { "XORI n,R", "XORI 0FFFFFFFFh,A0", "p. 12-256 / PDF 529", { R1(0x0bc0, 0), 0xffff, 0xffff }, 3, C0, 0, -1, 0xffffffff, 0, 0, -1, 0x00000000, 0, "xx1x" },
    /* EXGF, p. 12-78 / PDF 351 */
    { "EXGF R,0", "EXGF A5,0", "p. 12-78 / PDF 351", { R1(0xd500, 5) }, 1, 0xf0000fffu, 5, -1, 0xffffffc0, 0, 5, -1, 0x0000003f, 0, NULL },
    { "EXGF R,1", "EXGF A5,1", "p. 12-78 / PDF 351", { R1(0xd700, 5) }, 1, 0xf0000fffu, 5, -1, 0xffffffc0, 0, 5, -1, 0x0000003f, 0, NULL },
    /* GETST, p. 12-90 / PDF 363 */
    { "GETST R", "GETST A1", "p. 12-90 / PDF 363", { R1(0x0180, 1) }, 1, 0x20200010u, -1, -1, 0, 0, 1, -1, 0x20200010, 0, NULL },
    /* REV, p. 12-233 / PDF 506 */
    { "REV R", "REV A1", "p. 12-233 / PDF 506", { R1(0x0020, 1) }, 1, C0, 1, -1, 0xffffffff, 0, 1, -1, 0x00000008, 0, NULL },
};

static void
run_alu_rows(void)
{
    group("ALU/shift/XY");
    for (size_t i = 0; i < sizeof(alu_rows) / sizeof(alu_rows[0]); i++) {
        const alu_t *r = &alu_rows[i];

        row(r->form, r->text, r->cite);
        for (int k = 0; k < r->nw; k++)
            code(1, r->w[k]);
        g.st = r->st;
        if (r->r1 >= 0)
            AREG(r->r1) = r->v1;
        if (r->r2 >= 0)
            AREG(r->r2) = r->v2;
        /* the divisor of the DIVS / DIVU examples */
        if (!strncmp(r->text, "DIVS", 4))
            AREG(2) = 0x87654321;
        if (!strncmp(r->text, "DIVU", 4))
            AREG(2) = 0x789abcdf;
        if (!strcmp(r->text, "ADD B1,B0") || !strcmp(r->text, "MOVE A0,B1"))
            BREG(0) = BREG(1) = 0;
        step();
        if (r->o1 >= 0)
            chk("Rd", AREG(r->o1), r->e1);
        if (r->o2 >= 0)
            chk("Rd+1", AREG(r->o2), r->e2);
        if (r->nczv)
            chk_flags(r->nczv);
        if (!strcmp(r->text, "MOVE A0,B1"))
            CHK_B(1, 0);
        if (!strncmp(r->text, "EXGF A5,0", 9))
            CHK_ST(0xf0000fc0);
        if (!strncmp(r->text, "EXGF A5,1", 9))
            CHK_ST(0xf000003f);
        chk("PC", g.pc, CODE + 16 * r->nw);
    }
}

/***************************************************************************
    Status, program control
***************************************************************************/

static void
run_control_rows(void)
{
    group("control");

    /* SETF, p. 12-237 / PDF 510 */
    row("SETF n,0,0", "SETF 16,0,0", "p. 12-237 / PDF 510");
    code(1, 0x0540 | 16);
    g.st = 0;
    step();
    CHK_ST(0x00000010);
    row("SETF n,1,0", "SETF 31,1,0", "p. 12-237 / PDF 510");
    code(1, 0x0540 | 0x20 | 31);
    g.st = 0;
    step();
    CHK_ST(0x0000003f);
    row("SETF n,0,1", "SETF 32,0,1", "p. 12-237 / PDF 510");
    code(1, 0x0740 | 0);
    g.st = 0xfff;
    step();
    CHK_ST(0x0000003f);
    row("SETF n,1,1", "SETF 8,1,1", "p. 12-237 / PDF 510");
    code(1, 0x0740 | 0x20 | 8);
    g.st = 0;
    step();
    CHK_ST(0x00000a00);

    /* CLRC / SETC, p. 12-52 / PDF 325, p. 12-236 / PDF 509 */
    row(NULL, "CLRC", "p. 12-52 / PDF 325");
    code(1, 0x0320);
    g.st = 0xf0000000;
    step();
    CHK_ST(0xb0000000);
    row(NULL, "SETC", "p. 12-236 / PDF 509");
    code(1, 0x0de0);
    g.st = 0xb0000010;
    step();
    CHK_ST(0xf0000010);

    /* DINT / EINT, p. 12-62 / PDF 335, p. 12-76 / PDF 349 */
    row("DINT", "DINT", "p. 12-62 / PDF 335");
    code(1, 0x0360);
    g.st = 0x00200010;
    step();
    CHK_ST(0x00000010);
    row("EINT", "EINT", "p. 12-76 / PDF 349");
    code(1, 0x0d60);
    g.st = 0x00000010;
    step();
    CHK_ST(0x00200010);

    /* NOP, p. 12-170 / PDF 443 */
    row("NOP", "NOP", "p. 12-170 / PDF 443");
    code(1, 0x0300);
    step();
    CHK_PC(CODE + 0x10);

    /* PUTST, p. 12-229 / PDF 502 */
    row("PUTST R", "PUTST A0", "p. 12-229 / PDF 502");
    code(1, R1(0x01a0, 0));
    AREG(0) = 0xc0000010;
    step();
    CHK_ST(0xc0000010);

    /* PUSHST / POPST, p. 12-228 / PDF 501, p. 12-227 / PDF 500 */
    row(NULL, "PUSHST", "p. 12-228 / PDF 501");
    code(1, 0x01e0);
    AREG(15) = 0x0ff00020;
    g.st     = 0xc0000010;
    step();
    CHK_A(15, 0x0ff00000);
    CHK_M(0x0ff00000, 0x0010);
    CHK_M(0x0ff00010, 0xc000);
    row(NULL, "POPST", "p. 12-227 / PDF 500");
    code(1, 0x01c0);
    w16(0x0ff00000, 0x0010);
    w16(0x0ff00010, 0xc000);
    AREG(15) = 0x0ff00000;
    step();
    CHK_A(15, 0x0ff00020);
    CHK_ST(0xc0000010);

    /* GETPC (encoding 0140h; not in the coverage list), p. 12-89 / PDF 362 */
    row(NULL, "GETPC A1", "p. 12-89 / PDF 362");
    code(1, R1(0x0140, 1));
    step();
    CHK_A(1, CODE + 0x10);

    /* EXGPC, p. 12-79 / PDF 352 */
    row("EXGPC R", "EXGPC A1", "p. 12-79 / PDF 352");
    code(1, R1(0x0120, 1));
    AREG(1) = 0x00001c10;
    step();
    CHK_A(1, CODE + 0x10);
    CHK_PC(0x00001c10);

    /* JUMP, p. 12-98 / PDF 371: the low four bits are dropped */
    row("JUMP R", "JUMP A1", "p. 12-98 / PDF 371");
    code(1, R1(0x0160, 1));
    AREG(1) = 0x00001ee5;
    step();
    CHK_PC(0x00001ee0);

    /* CALL, p. 12-48 / PDF 321 */
    row("CALL R", "CALL A0", "p. 12-48 / PDF 321");
    code(1, R1(0x0920, 0));
    AREG(0)  = 0x01234560;
    AREG(15) = 0x0f000020;
    step();
    CHK_PC(0x01234560);
    CHK_A(15, 0x0f000000);
    CHK_M(0x0f000000, LO(CODE + 0x10));
    CHK_M(0x0f000010, HI(CODE + 0x10));

    /* CALLA, p. 12-49 / PDF 322 */
    row("CALLA n", "CALLA 01234560h", "p. 12-49 / PDF 322");
    code(3, 0x0d5f, 0x4560, 0x0123);
    AREG(15) = 0x0f000020;
    step();
    CHK_PC(0x01234560);
    CHK_M(0x0f000000, LO(CODE + 0x30));
    CHK_M(0x0f000010, HI(CODE + 0x30));

    /* CALLR, p. 12-50 / PDF 323: displacement in words from the next
       instruction */
    row("CALLR n", "CALLR +7FFEh words", "p. 12-50 / PDF 323");
    code(2, 0x0d3f, 0x7ffe);
    AREG(15) = 0x0f000020;
    step();
    CHK_PC(CODE + 0x20 + 0x7ffe * 16);
    CHK_M(0x0f000000, LO(CODE + 0x20));

    /* RETS, p. 12-232 / PDF 505 */
    row("RETS", "RETS", "p. 12-232 / PDF 505");
    code(1, 0x0960);
    w16(0x0ff00000, 0xfff0);
    w16(0x0ff00010, 0x0001);
    AREG(15) = 0x0ff00000;
    step();
    CHK_PC(0x0001fff0);
    CHK_A(15, 0x0ff00020);
    row("RETS n", "RETS 2", "p. 12-232 / PDF 505");
    code(1, 0x0962);
    w16(0x0ff00000, 0xfff0);
    w16(0x0ff00010, 0x0001);
    AREG(15) = 0x0ff00000;
    step();
    CHK_PC(0x0001fff0);
    CHK_A(15, 0x0ff00040);

    /* RETI, p. 12-231 / PDF 504: ST is popped first, then PC */
    row("RETI", "RETI", "p. 12-231 / PDF 504");
    code(1, 0x0940);
    w16(0x0ccc0000, 0x0010);
    w16(0x0ccc0010, 0xc000);
    w16(0x0ccc0020, 0xfff0);
    w16(0x0ccc0030, 0x0044);
    AREG(15) = 0x0ccc0000;
    step();
    CHK_ST(0xc0000010);
    CHK_PC(0x0044fff0);
    CHK_A(15, 0x0ccc0040);

    /* TRAP 0 does not push (p. 12-254 / PDF 527); TRAP 30 is the ILLOP
       vector (p. 8-2 / PDF 179). */
    row(NULL, "TRAP 0", "p. 12-254 / PDF 527");
    code(1, 0x0900);
    w16(0x0fffffe0, 0x5550);
    w16(0x0ffffff0, 0x0055);
    AREG(15) = 0x0800000;
    step();
    CHK_PC(0x00555550);
    CHK_A(15, 0x0800000);
    CHK_ST(0x00000010);

    /* DSJ, DSJEQ, DSJS, p. 12-70 / PDF 343, p. 12-72 / PDF 345, p. 12-75 /
       PDF 348 */
    row("DSJ R,n", "DSJ A5 (taken)", "p. 12-70 / PDF 343");
    code(2, R1(0x0d80, 5), 0xfffe);
    AREG(5) = 9;
    step();
    CHK_A(5, 8);
    CHK_PC(CODE + 0x20 - 0x20);
    row("DSJ R,n", "DSJ A5 (not taken)", "p. 12-70 / PDF 343");
    code(2, R1(0x0d80, 5), 0xfffe);
    AREG(5) = 1;
    step();
    CHK_A(5, 0);
    CHK_PC(CODE + 0x20);
    row("DSJEQ R,n", "DSJEQ A5 (Z=1)", "p. 12-72 / PDF 345");
    code(2, R1(0x0da0, 5), 0x0010);
    AREG(5) = 9;
    g.st    = ST_Z | 0x10;
    step();
    CHK_A(5, 8);
    CHK_PC(CODE + 0x20 + 0x100);
    row("DSJEQ R,n", "DSJEQ A5 (Z=0)", "p. 12-72 / PDF 345");
    code(2, R1(0x0da0, 5), 0x0010);
    AREG(5) = 9;
    step();
    CHK_A(5, 9);
    CHK_PC(CODE + 0x20);
    row(NULL, "DSJNE A5 (Z=0)", "p. 12-74 / PDF 347");
    code(2, R1(0x0dc0, 5), 0x0010);
    AREG(5) = 9;
    step();
    CHK_A(5, 8);
    CHK_PC(CODE + 0x20 + 0x100);
    row("DSJS R,n", "DSJS A5 back 3", "p. 12-75 / PDF 348");
    code(1, KR(0x3800 | 0x0400, 3, 5));
    AREG(5) = 9;
    step();
    CHK_A(5, 8);
    CHK_PC(CODE + 0x10 - 0x30);
    row("DSJS R,n", "DSJS A5 forward 3", "p. 12-75 / PDF 348");
    code(1, KR(0x3800, 3, 5));
    AREG(5) = 0;
    step();
    CHK_A(5, 0xffffffff);
    CHK_PC(CODE + 0x10 + 0x30);

    /* JRcc with all 16 conditions, short and long forms, p. 12-94..12-97 /
       PDF 367-370; branch conditions p. 12-12 */
    {
        static const struct {
            const char *form;
            const char *ltext;
            const char *stext;
            int         cc;
            uint32_t    take;
            uint32_t    skip;
        } jr[16] = {
            { "JR n",   "JRUC long", "JRUC short", 0x0, 0x00000010, 0x00000010 },
            { "JRP n",  "JRP long",  "JRP short",  0x1, 0x00000010, 0x80000010 },
            { "JRLS n", "JRLS long", "JRLS short", 0x2, 0x40000010, 0x00000010 },
            { "JRHI n", "JRHI long", "JRHI short", 0x3, 0x00000010, 0x20000010 },
            { "JRLT n", "JRLT long", "JRLT short", 0x4, 0x10000010, 0x00000010 },
            { "JRGE n", "JRGE long", "JRGE short", 0x5, 0x90000010, 0x80000010 },
            { "JRLE n", "JRLE long", "JRLE short", 0x6, 0x20000010, 0x00000010 },
            { "JRGT n", "JRGT long", "JRGT short", 0x7, 0x00000010, 0x20000010 },
            { "JRC n",  "JRC long",  "JRC short",  0x8, 0x40000010, 0x00000010 },
            { "JRNC n", "JRNC long", "JRNC short", 0x9, 0x00000010, 0x40000010 },
            { "JREQ n", "JREQ long", "JREQ short", 0xa, 0x20000010, 0x00000010 },
            { "JRNE n", "JRNE long", "JRNE short", 0xb, 0x00000010, 0x20000010 },
            { "JRV n",  "JRV long",  "JRV short",  0xc, 0x10000010, 0x00000010 },
            { "JRNV n", "JRNV long", "JRNV short", 0xd, 0x00000010, 0x10000010 },
            { "JRN n",  "JRN long",  "JRN short",  0xe, 0x80000010, 0x00000010 },
            { "JRNN n", "JRNN long", "JRNN short", 0xf, 0x00000010, 0x80000010 },
        };

        for (int i = 0; i < 16; i++) {
            /* 8-bit relative: target = next + disp words (p. 12-94 /
               PDF 367) */
            row(jr[i].form, jr[i].stext, "p. 12-94 / PDF 367");
            code(1, 0xc000 | (jr[i].cc << 8) | 0x05);
            g.st = jr[i].take;
            step();
            CHK_PC(CODE + 0x10 + 0x50);
            if (jr[i].cc) {
                row(jr[i].form, jr[i].stext, "p. 12-94 / PDF 367");
                code(1, 0xc000 | (jr[i].cc << 8) | 0xfb);
                g.st = jr[i].skip;
                step();
                CHK_PC(CODE + 0x10);
            }
            /* 16-bit relative (p. 12-96 / PDF 369) */
            row(jr[i].form, jr[i].ltext, "p. 12-96 / PDF 369");
            code(2, 0xc000 | (jr[i].cc << 8), 0x0100);
            g.st = jr[i].take;
            step();
            CHK_PC(CODE + 0x20 + 0x1000);
            if (jr[i].cc) {
                row(jr[i].form, jr[i].ltext, "p. 12-96 / PDF 369");
                code(2, 0xc000 | (jr[i].cc << 8), 0x0100);
                g.st = jr[i].skip;
                step();
                CHK_PC(CODE + 0x20);
            }
        }
        /* JAcc, p. 12-92 / PDF 365 (absolute, low four bits dropped) */
        row(NULL, "JAUC 00ABCDE0h", "p. 12-92 / PDF 365");
        code(3, 0xc080, 0xcde0, 0x00ab);
        step();
        CHK_PC(0x00abcde0);
    }

    /* EMU is a no-op while running (p. 12-77 / PDF 350) */
    row(NULL, "EMU", "p. 12-77 / PDF 350");
    code(1, 0x0100);
    step();
    CHK_PC(CODE + 0x10);

    /* ILLOP: an illegal opcode traps through FFFFFC20h with the PC and ST
       pushed (p. 8-9 / PDF 186) */
    row(NULL, "ILLOP 0200h", "p. 8-9 / PDF 186");
    code(1, 0x0200);
    w16(0x0ffffc20, 0x1230);
    w16(0x0ffffc30, 0x0004);
    AREG(15) = 0x00800000;
    g.st     = 0x00200010;
    step();
    CHK_PC(0x00041230);
    CHK_A(15, 0x00800000 - 0x40);
    CHK_M(0x00800000 - 0x40, 0x0010);
    CHK_M(0x00800000 - 0x30, 0x0020);
    CHK_M(0x00800000 - 0x20, LO(CODE + 0x10));
}

/***************************************************************************
    MOVE / MOVB / MMTM / MMFM
***************************************************************************/

static void
mem_15500(uint16_t a, uint16_t b, uint16_t c)
{
    w16(0x15500, a);
    w16(0x15510, b);
    w16(0x15520, c);
}

static void
run_move_rows(void)
{
    group("MOVE/MOVB/MMxM");

    /* MOVE Rs,*Rd,F: sizes 5 to 32 at odd bit addresses, p. 12-127 /
       PDF 400. The 24-bit field at 1550Ch spans three words. */
    static const struct {
        int      f;
        uint32_t a1;
        uint32_t st;
        uint16_t e0, e1, e2;
    } mrn[] = {
        { 0, 0x00015500, 5, 0x001f, 0x0000, 0x0000 },
        { 1, 0x00015503, 8 << 6, 0x07f8, 0x0000, 0x0000 },
        { 0, 0x00015508, 13, 0xff00, 0x001f, 0x0000 },
        { 1, 0x0001550b, 16 << 6, 0xf800, 0x07ff, 0x0000 },
        { 0, 0x0001550d, 19, 0xe000, 0xffff, 0x0000 },
        { 1, 0x0001550c, 24 << 6, 0xf000, 0xffff, 0x000f },
        { 0, 0x00015512, 27, 0x0000, 0xfffc, 0x1fff },
        { 1, 0x00015510, 0 << 6, 0x0000, 0xffff, 0xffff },
    };
    for (size_t i = 0; i < sizeof(mrn) / sizeof(mrn[0]); i++) {
        row(mrn[i].f ? "MOVE R,*R,1" : "MOVE R,*R,0", "MOVE A0,*A1,F", "p. 12-127 / PDF 400");
        code(1, RR(0x8000 | (mrn[i].f << 9), 0, 1));
        AREG(0) = 0xffffffff;
        AREG(1) = mrn[i].a1;
        g.st    = mrn[i].st;
        step();
        CHK_M(0x15500, mrn[i].e0);
        CHK_M(0x15510, mrn[i].e1);
        CHK_M(0x15520, mrn[i].e2);
    }

    /* MOVE *Rs,Rd,F with sign extension, p. 12-136 / PDF 409 */
    static const struct {
        int      f;
        uint32_t st;
        uint32_t e;
        const char *nczv;
    } mnr[] = {
        { 1, (1 << 6) | (1 << 11), 0x00000000, "0x10" },
        { 0, 5, 0x00000010, "0x00" },
        { 1, (5 << 6) | (1 << 11), 0xfffffff0, "1x00" },
        { 0, 12 | (1 << 5), 0x00000770, "0x00" },
        { 0, 18, 0x00037770, "0x00" },
        { 1, (18 << 6) | (1 << 11), 0xffff7770, "1x00" },
        { 0, 27 | (1 << 5), 0xff777770, "1x00" },
        { 1, (27 << 6), 0x07777770, "0x00" },
        { 1, (31 << 6) | (1 << 11), 0xf7777770, "1x00" },
        { 0, 0, 0x77777770, "0x00" },
    };
    for (size_t i = 0; i < sizeof(mnr) / sizeof(mnr[0]); i++) {
        row(mnr[i].f ? "MOVE *R,R,1" : "MOVE *R,R,0", "MOVE *A0,A1,F", "p. 12-136 / PDF 409");
        code(1, RR(0x8400 | (mnr[i].f << 9), 0, 1));
        w16(0x15500, 0x7770);
        w16(0x15510, 0x7777);
        AREG(0) = 0x00015500;
        g.st    = mnr[i].st;
        step();
        CHK_A(1, mnr[i].e);
        chk_flags(mnr[i].nczv);
    }

    /* MOVE *Rs(offset),Rd,F, p. 12-148 / PDF 421 */
    static const struct {
        int      f;
        uint16_t off;
        uint32_t a0;
        uint32_t st;
        uint32_t e;
    } mor[] = {
        { 1, 0x0000, 0x00015530, (1 << 6) | (1 << 11), 0xffffffff },
        { 0, 0x0001, 0x0001552f, 5, 0x00000013 },
        { 0, 0x00ff, 0x00015435, 16 | (1 << 5), 0x00004333 },
        { 0, 0x0fff, 0x00014531, 19 | (1 << 5), 0xfffc3333 },
        { 1, 0x7fff, 0x0000d531, (22 << 6) | (1 << 11), 0x00043333 },
        { 1, 0xfff2, 0x00015540, (25 << 6), 0x01110ccc },
        { 0, 0x8000, 0x0001d530, 27 | (1 << 5), 0xfc443333 },
        { 1, 0xffe0, 0x00015558, (31 << 6) | (1 << 11), 0xd5444433 },
        { 0, 0xffec, 0x0001554d, 0, 0xaaa22219 },
        { 1, 0x0020, 0x00015520, 0, 0x55554444 },
    };
    for (size_t i = 0; i < sizeof(mor) / sizeof(mor[0]); i++) {
        row(mor[i].f ? "MOVE *R(n),R,1" : "MOVE *R(n),R,0", "MOVE *A0(n),A1,F", "p. 12-148 / PDF 421");
        code(2, RR(0xb400 | (mor[i].f << 9), 0, 1), mor[i].off);
        w16(0x15530, 0x3333);
        w16(0x15540, 0x4444);
        w16(0x15550, 0x5555);
        AREG(0) = mor[i].a0;
        g.st    = mor[i].st;
        step();
        CHK_A(1, mor[i].e);
        CHK_PC(CODE + 0x20);
    }

    /* MOVB Rs,*Rd, p. 12-115 / PDF 388 */
    static const struct {
        uint32_t a1;
        uint16_t e0, e1;
    } mbr[] = {
        { 0x5000, 0x00ef, 0x0000 }, { 0x5001, 0x01de, 0x0000 }, { 0x5009, 0xde00, 0x0001 }, { 0x500c, 0xf000, 0x000e },
    };
    for (size_t i = 0; i < 4; i++) {
        row("MOVB R,*R", "MOVB A0,*A1", "p. 12-115 / PDF 388");
        code(1, RR(0x8c00, 0, 1));
        AREG(0) = 0x89abcdef;
        AREG(1) = mbr[i].a1;
        step();
        CHK_M(0x5000, mbr[i].e0);
        CHK_M(0x5010, mbr[i].e1);
    }

    /* The remaining field and byte forms. Their pages give the data
       movement and address update rules checked here; the field and byte
       arithmetic is the one the rows above take from the UG tables. */
    row("MOVE R,*R+,0", "MOVE A0,*A1+,0", "p. 12-128 / PDF 401");
    code(1, RR(0x9000, 0, 1));
    AREG(0) = 0xffffffff;
    AREG(1) = 0x15503;
    g.st    = 8;
    step();
    CHK_M(0x15500, 0x07f8);
    CHK_A(1, 0x1550b);
    row("MOVE R,*R+,1", "MOVE A0,*A1+,1", "p. 12-128 / PDF 401");
    code(1, RR(0x9200, 0, 1));
    AREG(0) = 0xffffffff;
    AREG(1) = 0x1550c;
    g.st    = 24 << 6;
    step();
    CHK_M(0x15500, 0xf000);
    CHK_M(0x15510, 0xffff);
    CHK_M(0x15520, 0x000f);
    CHK_A(1, 0x15524);
    row("MOVE R,-*R,0", "MOVE A0,-*A1,0", "p. 12-130 / PDF 403");
    code(1, RR(0xa000, 0, 1));
    AREG(0) = 0xffffffff;
    AREG(1) = 0x1550b;
    g.st    = 8;
    step();
    CHK_M(0x15500, 0x07f8);
    CHK_A(1, 0x15503);
    row("MOVE R,-*R,1", "MOVE A0,-*A1,1", "p. 12-130 / PDF 403");
    code(1, RR(0xa200, 0, 1));
    AREG(0) = 0xffffffff;
    AREG(1) = 0x15530;
    g.st    = 0;
    step();
    CHK_M(0x15510, 0xffff);
    CHK_M(0x15520, 0xffff);
    CHK_A(1, 0x15510);
    row("MOVE R,*R(n),0", "MOVE A0,*A1(30h),0", "p. 12-132 / PDF 405");
    code(2, RR(0xb000, 0, 1), 0x0030);
    AREG(0) = 0xffffffff;
    AREG(1) = 0x15500;
    g.st    = 16;
    step();
    CHK_M(0x15530, 0xffff);
    CHK_A(1, 0x15500);
    row("MOVE R,*R(n),1", "MOVE A0,*A1(-8),1", "p. 12-132 / PDF 405");
    code(2, RR(0xb200, 0, 1), 0xfff8);
    AREG(0) = 0xffffffff;
    AREG(1) = 0x15548;
    g.st    = 16 << 6;
    step();
    CHK_M(0x15540, 0xffff);
    row("MOVE R,@n,0", "MOVE A0,@15500h,0", "p. 12-134 / PDF 407");
    code(3, R1(0x0580, 0), 0x5500, 0x0001);
    AREG(0) = 0x12345678;
    g.st    = 0;
    step();
    CHK_M(0x15500, 0x5678);
    CHK_M(0x15510, 0x1234);
    row("MOVE R,@n,1", "MOVE A0,@15504h,1", "p. 12-134 / PDF 407");
    code(3, R1(0x0780, 0), 0x5504, 0x0001);
    AREG(0) = 0xffffffff;
    g.st    = 8 << 6;
    step();
    CHK_M(0x15500, 0x0ff0);
    row("MOVE *R,*R,0", "MOVE *A0,*A1,0", "p. 12-138 / PDF 411");
    code(1, RR(0x8800, 0, 1));
    mem_15500(0xffff, 0xffff, 0xffff);
    AREG(0) = 0x15500;
    AREG(1) = 0x15534;
    g.st    = 8;
    step();
    CHK_M(0x15530, 0x0ff0);
    row("MOVE *R,*R,1", "MOVE *A0,*A1,1", "p. 12-138 / PDF 411");
    code(1, RR(0x8a00, 0, 1));
    mem_15500(0xffff, 0xffff, 0xffff);
    AREG(0) = 0x15500;
    AREG(1) = 0x15538;
    g.st    = 16 << 6;
    step();
    CHK_M(0x15530, 0xff00);
    CHK_M(0x15540, 0x00ff);
    row("MOVE *R+,R,0", "MOVE *A0+,A1,0", "p. 12-140 / PDF 413");
    code(1, RR(0x9400, 0, 1));
    w16(0x15500, 0x7770);
    w16(0x15510, 0x7777);
    AREG(0) = 0x15500;
    g.st    = 12;
    step();
    CHK_A(1, 0x770);
    CHK_A(0, 0x1550c);
    row("MOVE *R+,R,1", "MOVE *A0+,A1,1", "p. 12-140 / PDF 413");
    code(1, RR(0x9600, 0, 1));
    w16(0x15500, 0x7770);
    w16(0x15510, 0x7777);
    AREG(0) = 0x15500;
    g.st    = (5 << 6) | (1 << 11);
    step();
    CHK_A(1, 0xfffffff0);
    CHK_A(0, 0x15505);
    row("MOVE *R+,*R+,0", "MOVE *A0+,*A1+,0", "p. 12-142 / PDF 415");
    code(1, RR(0x9800, 0, 1));
    mem_15500(0xffff, 0xffff, 0xffff);
    AREG(0) = 0x15500;
    AREG(1) = 0x15530;
    g.st    = 16;
    step();
    CHK_M(0x15530, 0xffff);
    CHK_A(0, 0x15510);
    CHK_A(1, 0x15540);
    row("MOVE *R+,*R+,1", "MOVE *A0+,*A1+,1", "p. 12-142 / PDF 415");
    code(1, RR(0x9a00, 0, 1));
    mem_15500(0xffff, 0xffff, 0xffff);
    AREG(0) = 0x15500;
    AREG(1) = 0x15534;
    g.st    = 4 << 6;
    step();
    CHK_M(0x15530, 0x00f0);
    CHK_A(1, 0x15538);
    row("MOVE -*R,R,0", "MOVE -*A0,A1,0", "p. 12-144 / PDF 417");
    code(1, RR(0xa400, 0, 1));
    w16(0x15500, 0x7770);
    w16(0x15510, 0x7777);
    AREG(0) = 0x15520;
    g.st    = 16;
    step();
    CHK_A(1, 0x7777);
    CHK_A(0, 0x15510);
    row("MOVE -*R,R,1", "MOVE -*A0,A1,1", "p. 12-144 / PDF 417");
    code(1, RR(0xa600, 0, 1));
    w16(0x15500, 0x7770);
    w16(0x15510, 0x7777);
    AREG(0) = 0x15520;
    g.st    = 0;
    step();
    CHK_A(1, 0x77777770);
    CHK_A(0, 0x15500);
    row("MOVE -*R,-*R,0", "MOVE -*A0,-*A1,0", "p. 12-146 / PDF 419");
    code(1, RR(0xa800, 0, 1));
    mem_15500(0xffff, 0xffff, 0xffff);
    AREG(0) = 0x15530;
    AREG(1) = 0x15560;
    g.st    = 16;
    step();
    CHK_M(0x15550, 0xffff);
    CHK_A(0, 0x15520);
    CHK_A(1, 0x15550);
    row("MOVE -*R,-*R,1", "MOVE -*A0,-*A1,1", "p. 12-146 / PDF 419");
    code(1, RR(0xaa00, 0, 1));
    mem_15500(0xffff, 0xffff, 0xffff);
    AREG(0) = 0x15530;
    AREG(1) = 0x15560;
    g.st    = 0;
    step();
    CHK_M(0x15540, 0xffff);
    CHK_M(0x15550, 0xffff);
    CHK_A(1, 0x15540);
    row("MOVE *R(n),*R+,0", "MOVE *A0(30h),*A1+,0", "p. 12-150 / PDF 423");
    code(2, RR(0xd000, 0, 1), 0x0030);
    w16(0x15530, 0x3333);
    AREG(0) = 0x15500;
    AREG(1) = 0x15500;
    g.st    = 16;
    step();
    CHK_M(0x15500, 0x3333);
    CHK_A(1, 0x15510);
    row("MOVE *R(n),*R+,1", "MOVE *A0(40h),*A1+,1", "p. 12-150 / PDF 423");
    code(2, RR(0xd200, 0, 1), 0x0040);
    w16(0x15540, 0x4444);
    AREG(0) = 0x15500;
    AREG(1) = 0x15510;
    g.st    = 8 << 6;
    step();
    CHK_M(0x15510, 0x0044);
    CHK_A(1, 0x15518);
    row("MOVE *R(n),*R(n),0", "MOVE *A0(30h),*A1(10h),0", "p. 12-152 / PDF 425");
    code(3, RR(0xb800, 0, 1), 0x0030, 0x0010);
    w16(0x15530, 0x3333);
    AREG(0) = 0x15500;
    AREG(1) = 0x15500;
    g.st    = 16;
    step();
    CHK_M(0x15510, 0x3333);
    CHK_PC(CODE + 0x30);
    row("MOVE *R(n),*R(n),1", "MOVE *A0(30h),*A1(0),1", "p. 12-152 / PDF 425");
    code(3, RR(0xba00, 0, 1), 0x0030, 0x0000);
    w16(0x15530, 0x3333);
    w16(0x15540, 0x4444);
    AREG(0) = 0x15500;
    AREG(1) = 0x15500;
    g.st    = 0;
    step();
    CHK_M(0x15500, 0x3333);
    CHK_M(0x15510, 0x4444);
    row("MOVE @n,R,0", "MOVE @15500h,A1,0", "p. 12-154 / PDF 427");
    code(3, R1(0x05a0, 1), 0x5500, 0x0001);
    w16(0x15500, 0x7770);
    w16(0x15510, 0x7777);
    g.st = 18;
    step();
    CHK_A(1, 0x00037770);
    row("MOVE @n,R,1", "MOVE @15500h,A1,1", "p. 12-154 / PDF 427");
    code(3, R1(0x07a0, 1), 0x5500, 0x0001);
    w16(0x15500, 0x7770);
    w16(0x15510, 0x7777);
    g.st = (18 << 6) | (1 << 11);
    step();
    CHK_A(1, 0xffff7770);
    row("MOVE @n,*R+,0", "MOVE @15500h,*A1+,0", "p. 12-156 / PDF 429");
    code(3, R1(0xd400, 1), 0x5500, 0x0001);
    w16(0x15500, 0xffff);
    AREG(1) = 0x15530;
    g.st    = 16;
    step();
    CHK_M(0x15530, 0xffff);
    CHK_A(1, 0x15540);
    row("MOVE @n,*R+,1", "MOVE @15500h,*A1+,1", "p. 12-156 / PDF 429");
    code(3, R1(0xd600, 1), 0x5500, 0x0001);
    w16(0x15500, 0xffff);
    AREG(1) = 0x15534;
    g.st    = 4 << 6;
    step();
    CHK_M(0x15530, 0x00f0);
    CHK_A(1, 0x15538);
    row("MOVE @n,@n,0", "MOVE @15500h,@15530h,0", "p. 12-158 / PDF 431");
    code(5, 0x05c0, 0x5500, 0x0001, 0x5530, 0x0001);
    w16(0x15500, 0xffff);
    g.st = 16;
    step();
    CHK_M(0x15530, 0xffff);
    CHK_PC(CODE + 0x50);
    row("MOVE @n,@n,1", "MOVE @15500h,@15534h,1", "p. 12-158 / PDF 431");
    code(5, 0x07c0, 0x5500, 0x0001, 0x5534, 0x0001);
    w16(0x15500, 0xffff);
    g.st = 4 << 6;
    step();
    CHK_M(0x15530, 0x00f0);

    /* MOVB forms, p. 12-116..12-124 / PDF 389-397 */
    row("MOVB R,*R(n)", "MOVB A0,*A1(9)", "p. 12-116 / PDF 389");
    code(2, RR(0xac00, 0, 1), 0x0009);
    AREG(0) = 0x89abcdef;
    AREG(1) = 0x10000;
    step();
    CHK_M(0x10000, 0xde00);
    CHK_M(0x10010, 0x0001);
    row("MOVB R,@n", "MOVB A0,@5009h", "p. 12-117 / PDF 390");
    code(3, R1(0x05e0, 0), 0x5009, 0x0000);
    AREG(0) = 0x89abcdef;
    step();
    CHK_M(0x5000, 0xde00);
    CHK_M(0x5010, 0x0001);
    row("MOVB *R,R", "MOVB *A0,A1", "p. 12-118 / PDF 391");
    code(1, RR(0x8e00, 0, 1));
    w16(0x5000, 0x00ef);
    w16(0x5010, 0x89ab);
    AREG(0) = 0x5000;
    step();
    CHK_A(1, 0xffffffef);
    chk_flags("1x00");
    row("MOVB *R,*R", "MOVB *A0,*A1", "p. 12-119 / PDF 392");
    code(1, RR(0x9c00, 0, 1));
    w16(0x5000, 0xcdef);
    w16(0x5010, 0x89ab);
    AREG(0) = 0x5004;
    AREG(1) = 0x6000;
    step();
    CHK_M(0x6000, 0x00de);
    row("MOVB *R(n),R", "MOVB *A0(8),A1", "p. 12-120 / PDF 393");
    code(2, RR(0xae00, 0, 1), 0x0008);
    w16(0x10000, 0x00ef);
    w16(0x10010, 0x89ab);
    AREG(0) = 0x10000;
    step();
    CHK_A(1, 0x00000000);
    chk_flags("0x10");
    row("MOVB *R(n),*R(n)", "MOVB *A0(8),*A1(4)", "p. 12-122 / PDF 395");
    code(3, RR(0xbc00, 0, 1), 0x0008, 0x0004);
    w16(0x10000, 0xcdef);
    AREG(0) = 0x10000;
    AREG(1) = 0x11000;
    step();
    CHK_M(0x11000, 0x0cd0);
    row("MOVE @n,R", "MOVB @1000Ch,A1", "p. 12-123 / PDF 396");
    code(3, R1(0x07e0, 1), 0x000c, 0x0001);
    w16(0x10000, 0x00ef);
    w16(0x10010, 0x89ab);
    step();
    CHK_A(1, 0xffffffb0);
    row(NULL, "MOVB @10000h,@11008h", "p. 12-124 / PDF 397");
    code(5, 0x0340, 0x0000, 0x0001, 0x1008, 0x0001);
    w16(0x10000, 0xcdef);
    step();
    CHK_M(0x11000, 0xef00);

    /* MMTM / MMFM, p. 12-111..12-112 / PDF 384-385, p. 12-109 / PDF 382:
       the lowest-numbered register in the list lands at the highest
       address. */
    row("MMTM R,list", "MMTM A1,A0,A2", "p. 12-112 / PDF 385");
    code(2, R1(0x0980, 1), 0xa000);
    AREG(0) = 0x11111111;
    AREG(2) = 0x22222222;
    AREG(1) = 0x100000;
    step();
    CHK_A(1, 0x100000 - 0x40);
    CHK_M(0x100000 - 0x20, 0x1111);
    CHK_M(0x100000 - 0x40, 0x2222);
    row("MMFM R,list", "MMFM B0,B1,B2", "p. 12-110 / PDF 383");
    code(2, R1(0x09b0, 0), 0x0006); /* MMFM: mask bit n selects register n */
    w16(0x10000, 0x2222);
    w16(0x10010, 0x2222);
    w16(0x10020, 0x1111);
    w16(0x10030, 0x1111);
    BREG(0) = 0x10000;
    step();
    CHK_B(2, 0x22222222);
    CHK_B(1, 0x11111111);
    CHK_B(0, 0x10040);
}

/***************************************************************************
    Graphics
***************************************************************************/

static void
fill_example_mem(void)
{
    static const uint16_t d[8] = { 0x1100, 0x3322, 0x5544, 0x7766, 0x9988, 0xbbaa, 0xddcc, 0xffee };

    for (int i = 0; i < 8; i++) {
        w16(0x2000 + 16 * i, d[i]);
        w16(0x2080 + 16 * i, d[i]);
    }
}

static void
chk_line8(uint32_t a, const uint16_t *e)
{
    char what[32];

    for (int i = 0; i < 8; i++) {
        snprintf(what, sizeof(what), "mem@%05X", a + 16 * i);
        chk(what, r16(a + 16 * i), e[i]);
    }
}

static void
run_gfx_rows(void)
{
    group("graphics");

    /* FILL L, p. 12-82..12-83 / PDF 355-356 */
    {
        static const struct {
            const char *text;
            uint16_t    control;
            uint16_t    pmask;
            uint16_t    e[8];
        } f[] = {
            { "FILL L replace", 0x0000, 0x0000, { 0x1100, 0x3030, 0x3030, 0x3030, 0x3030, 0x3030, 0x3030, 0xff30 } },
            { "FILL L ~S AND D", 0x2c00, 0x0000, { 0x1100, 0x0302, 0x4544, 0x4746, 0x8988, 0x8b8a, 0xcdcc, 0xffce } },
            { "FILL L S AND D, T=1", 0x0420, 0x0000, { 0x1100, 0x3020, 0x1044, 0x3020, 0x1088, 0x3020, 0x10cc, 0xff20 } },
            { "FILL L PMASK=F0F0", 0x0000, 0xf0f0, { 0x1100, 0x3020, 0x5040, 0x7060, 0x9080, 0xb0a0, 0xd0c0, 0xffe0 } },
        };
        for (int i = 0; i < 4; i++) {
            row("FILL L", f[i].text, i < 3 ? "p. 12-82 / PDF 355" : "p. 12-83 / PDF 356");
            code(1, 0x0fc0);
            fill_example_mem();
            BREG(2) = 0x2010;
            BREG(3) = 0x80;
            BREG(7) = 0x0002000d;
            BREG(9) = 0x30303030;
            io(TMS34010_PSIZE, 8);
            io(TMS34010_CONTROL, f[i].control);
            io(TMS34010_PMASK, f[i].pmask);
            run_to(CODE + 0x10);
            chk_line8(0x2000, f[i].e);
            chk_line8(0x2080, f[i].e);
        }
    }

    /* PIXBLT B,L, p. 12-176..12-177 / PDF 449-450 */
    {
        static const uint16_t e1a[8] = { 0xfedc, 0xfedc, 0xba98, 0xfedc, 0xba98, 0xba98, 0xfedc, 0xfedc };
        static const uint16_t e1b[8] = { 0xfedc, 0xba98, 0xfedc, 0xfedc, 0xba98, 0xfedc, 0xfedc, 0xfedc };
        static const uint16_t e2a[8] = { 0x0123, 0x0123, 0x4567, 0x0123, 0x4567, 0x4567, 0x0123, 0x0123 };
        static const uint16_t e1c[8] = { 0xfedc, 0xfedc, 0xfedc, 0xba98, 0xba98, 0xba98, 0xba98, 0xfedc };

        for (int ex = 0; ex < 2; ex++) {
            row("PIXBLT B,L", ex ? "PIXBLT B,L D-S" : "PIXBLT B,L replace", "p. 12-177 / PDF 450");
            code(1, 0x0f80);
            w16(0x2030, 0x1234);
            w16(0x2130, 0x5678);
            for (uint32_t a = 0x33000; a < 0x35000; a += 16)
                w16(a, 0xffff);
            BREG(0) = 0x2030;
            BREG(1) = 0x100;
            BREG(2) = 0x33000;
            BREG(3) = 0x1000;
            BREG(7) = 0x00020010;
            BREG(8) = 0xfedcfedc;
            BREG(9) = 0xba98ba98;
            io(TMS34010_PSIZE, 0x10);
            io(TMS34010_CONTROL, ex ? 0x4800 : 0x0000);
            run_to(CODE + 0x10);
            chk_line8(0x33000, ex ? e2a : e1a);
            if (!ex) {
                chk_line8(0x33080, e1b);
                chk_line8(0x34000, e1c);
            }
        }
    }

    /* PIXBLT L,L, p. 12-190..12-192 / PDF 463-465 (x in the UG tables is
       filled with A here) */
    {
        static const struct {
            const char *text;
            const char *cite;
            uint16_t    control;
            uint16_t    pmask;
            uint16_t    e[4];
        } p[] = {
            { "PIXBLT L,L replace", "p. 12-191 / PDF 464", 0x0000, 0x0000, { 0x00aa, 0x1110, 0x2221, 0xa332 } },
            { "PIXBLT L,L D-S", "p. 12-191 / PDF 464", 0x4800, 0x0000, { 0xffaa, 0xeeef, 0xddde, 0xaccd } },
            { "PIXBLT L,L T=1", "p. 12-191 / PDF 464", 0x0020, 0x0000, { 0xffaa, 0x111f, 0x2221, 0xa332 } },
            { "PIXBLT L,L PMASK=8888", "p. 12-192 / PDF 465", 0x0000, 0x8888, { 0x88aa, 0x9998, 0xaaa9, 0xabba } },
        };
        for (int i = 0; i < 4; i++) {
            row("PIXBLT L,L", p[i].text, p[i].cite);
            code(1, 0x0f00);
            for (int r = 0; r < 2; r++) {
                uint32_t s = 0x2000 + r * 0x80;
                uint32_t d = 0x2200 + r * 0x80;

                w16(s, 0x0000);
                w16(s + 0x10, 0x1111);
                w16(s + 0x20, 0x2222);
                w16(s + 0x30, 0x0033);
                w16(d, 0xaaaa);
                w16(d + 0x10, 0xaaaa);
                w16(d + 0x20, 0xffaa);
                w16(d + 0x30, 0xffff);
                w16(d + 0x40, 0xffff);
                w16(d + 0x50, 0xafff);
                w16(d + 0x60, 0xaaaa);
            }
            BREG(0) = 0x2004;
            BREG(1) = 0x80;
            BREG(2) = 0x2228;
            BREG(3) = 0x80;
            BREG(4) = 0;
            BREG(7) = 0x0002000d;
            io(TMS34010_PSIZE, 4);
            io(TMS34010_CONTROL, p[i].control);
            io(TMS34010_PMASK, p[i].pmask);
            run_to(CODE + 0x10);
            for (int r = 0; r < 2; r++) {
                uint32_t d = 0x2200 + r * 0x80;

                chk("dst+20", r16(d + 0x20), p[i].e[0]);
                chk("dst+30", r16(d + 0x30), p[i].e[1]);
                chk("dst+40", r16(d + 0x40), p[i].e[2]);
                chk("dst+50", r16(d + 0x50), p[i].e[3]);
                chk("dst+10", r16(d + 0x10), 0xaaaa);
                chk("dst+60", r16(d + 0x60), 0xaaaa);
            }
        }
    }

    /* PIXT Rs,*Rd, p. 12-214 / PDF 487 */
    {
        static const struct {
            uint32_t a0, a1;
            uint16_t mem, psize, pp, t, pmask, e;
        } p[] = {
            { 0x0000ffff, 0x20500, 0x0000, 1, 0, 0, 0, 0x0001 },  { 0x0000ffff, 0x20500, 0x0000, 2, 0, 0, 0, 0x0003 },
            { 0x0000ffff, 0x20500, 0x0000, 4, 0, 0, 0, 0x000f },  { 0x0000ffff, 0x20500, 0x0000, 8, 0, 0, 0, 0x00ff },
            { 0x0000ffff, 0x20500, 0x0000, 16, 0, 0, 0, 0xffff }, { 0x00000006, 0x20508, 0x0000, 4, 0, 0, 0, 0x0600 },
            { 0x00000006, 0x20508, 0x0300, 4, 10, 0, 0, 0x0500 }, { 0x00000006, 0x20508, 0x0100, 4, 1, 0, 0, 0x0000 },
            { 0x00000006, 0x20508, 0x0100, 4, 1, 1, 0, 0x0100 },  { 0x00000006, 0x20508, 0x0000, 4, 0, 0, 0xaaaa, 0x0400 },
        };
        for (int i = 0; i < 10; i++) {
            row("PIXT R,*R", "PIXT A0,*A1", "p. 12-214 / PDF 487");
            code(1, RR(0xf800, 0, 1));
            w16(0x20500, p[i].mem);
            AREG(0) = p[i].a0;
            AREG(1) = p[i].a1;
            io(TMS34010_PSIZE, p[i].psize);
            io(TMS34010_CONTROL, (p[i].pp << 10) | (p[i].t << 5));
            io(TMS34010_PMASK, p[i].pmask);
            step();
            CHK_M(0x20500, p[i].e);
        }
    }

    /* PIXT *Rs,*Rd, p. 12-221 / PDF 494 */
    {
        static const struct {
            uint16_t mem, psize, e;
        } p[] = { { 0x000f, 1, 0x010f }, { 0x000f, 2, 0x030f }, { 0x000f, 4, 0x0f0f }, { 0x00ef, 8, 0xefef } };
        for (int i = 0; i < 4; i++) {
            row("PIXT *R,*R", "PIXT *A0,*A1", "p. 12-221 / PDF 494");
            code(1, RR(0xfc00, 0, 1));
            w16(0x20500, p[i].mem);
            AREG(0) = 0x20500;
            AREG(1) = 0x20508;
            io(TMS34010_PSIZE, p[i].psize);
            step();
            CHK_M(0x20500, p[i].e);
        }
    }

    /* PIXT *Rs,Rd, p. 12-219 / PDF 492: the pixel is zero-extended and the
       plane mask clears protected bits */
    row("PIXT *R,R", "PIXT *A0,A1", "p. 12-219 / PDF 492");
    code(1, RR(0xfa00, 0, 1));
    w16(0x20500, 0xffff);
    w16(0x20510, 0x3333);
    AREG(0) = 0x20508;
    io(TMS34010_PSIZE, 8);
    io(TMS34010_PMASK, 0x0f0f);
    step();
    CHK_A(1, 0x000000f0);
    chk_flags("xxx1");

    /* XY pixel forms with the setup of p. 12-217 / PDF 490: DPTCH 800h,
       CONVDP 14h, OFFSET 0, PSIZE 8 */
    row("PIXT R,*R,XY", "PIXT A0,*A1.XY", "p. 12-217 / PDF 490");
    code(1, RR(0xf000, 0, 1));
    BREG(3) = 0x800;
    io(TMS34010_CONVDP, 0x14);
    io(TMS34010_PSIZE, 8);
    AREG(0) = 0x5a;
    AREG(1) = 0x00030002; /* y=3, x=2 */
    step();
    CHK_M(3 * 0x800 + 0x10, 0x005a);
    row("PIXT *R,XY,R", "PIXT *A0.XY,A1", "p. 12-223 / PDF 496");
    code(1, RR(0xf200, 0, 1));
    io(TMS34010_CONVSP, 0x14);
    io(TMS34010_PSIZE, 8);
    w16(3 * 0x800 + 0x10, 0x5a00);
    AREG(0) = 0x00030003;
    step();
    CHK_A(1, 0x5a);
    row(NULL, "PIXT *A0.XY,*A1.XY", "p. 12-225 / PDF 498");
    code(1, RR(0xf400, 0, 1));
    io(TMS34010_CONVSP, 0x14);
    io(TMS34010_CONVDP, 0x14);
    io(TMS34010_PSIZE, 8);
    w16(3 * 0x800 + 0x10, 0x005a);
    AREG(0) = 0x00030002;
    AREG(1) = 0x00040005;
    step();
    CHK_M(4 * 0x800 + 0x20, 0x5a00);

    /* DRAV, p. 12-69 / PDF 342: DPTCH 200h, CONVDP 16h, OFFSET 10000h,
       COLOR1 FFFFFFFFh */
    row("DRAV R,R", "DRAV A1,A0", "p. 12-69 / PDF 342");
    code(1, RR(0xf600, 1, 0));
    BREG(3) = 0x200;
    BREG(4) = 0x10000;
    BREG(9) = 0xffffffff;
    io(TMS34010_CONVDP, 0x16);
    io(TMS34010_PSIZE, 8);
    AREG(0) = 0x00020004;
    AREG(1) = 0x00010001;
    step();
    CHK_M(0x10000 + 2 * 0x200 + 0x20, 0x00ff);
    CHK_A(0, 0x00030005);

    /* CVXYL, p. 12-60 / PDF 333 */
    {
        static const struct {
            uint32_t off;
            uint16_t psize;
            uint32_t e;
        } c[] = { { 0, 0x10, 0x00020300 }, { 0, 0x08, 0x00020180 }, { 0, 0x04, 0x00020000 + 0xc0 }, { 0x8000, 0x04, 0x00028000 + 0xc0 } };
        for (int i = 0; i < 4; i++) {
            row("CVXYL R,R", "CVXYL A0,A1", "p. 12-60 / PDF 333");
            code(1, RR(0xe800, 0, 1));
            AREG(0) = 0x00400030;
            BREG(4) = c[i].off;
            io(TMS34010_PSIZE, c[i].psize);
            io(TMS34010_CONVDP, 0x14);
            step();
            CHK_A(1, c[i].e);
        }
    }

    /* CPW, p. 12-58 / PDF 331: WSTART 5,5, WEND A,A; outcode bits 5-8 */
    {
        static const struct {
            uint32_t xy;
            uint32_t e;
        } c[] = { { 0x00070007, 0x000 }, { 0x00070002, 0x020 }, { 0x0007000c, 0x040 }, { 0x00020007, 0x080 }, { 0x000c0007, 0x100 } };
        for (int i = 0; i < 5; i++) {
            row("CPW R,R", "CPW A1,A0", "p. 12-58 / PDF 331");
            code(1, RR(0xe600, 1, 0));
            BREG(5) = 0x00050005;
            BREG(6) = 0x000a000a;
            AREG(1) = c[i].xy;
            step();
            CHK_A(0, c[i].e);
            chk_flags(c[i].e ? "xxx1" : "xxx0");
        }
    }

    /* LINE, p. 12-106 / PDF 379: from (3,52h) to (19h,55h), 23 pixels; DADDR
       ends at 0055001Ah */
    for (int alg = 0; alg < 2; alg++) {
        row(alg ? "LINE 1" : "LINE 0", alg ? "LINE 1" : "LINE 0", "p. 12-106 / PDF 379");
        code(1, alg ? 0xdf90 : 0xdf10);
        BREG(0)  = 0xfffffff1;
        BREG(2)  = 0x00520003;
        BREG(3)  = 0x800;
        BREG(4)  = 0x100;
        BREG(5)  = 0x00300003;
        BREG(6)  = 0x00550025;
        BREG(7)  = 0x00030016;
        BREG(9)  = 0x44444444;
        BREG(10) = 0x17;
        BREG(11) = 0x00010001;
        BREG(12) = 0x00000001;
        BREG(13) = 0xffffffff;
        io(TMS34010_CONVDP, 0x14); /* LMO of DPTCH 800h */
        io(TMS34010_PSIZE, 4);
        run_to(CODE + 0x10);
        CHK_B(2, 0x0055001a);
        CHK_B(10, 0);
        /* first pixel (3,52h) and last (19h,55h); the UG coordinates are
           hex */
        chk("pixel(3,52h)", (r16(0x100 + 0x52 * 0x800 + (3 * 4 & ~15)) >> ((3 * 4) & 15)) & 15, 4);
        chk("pixel(19h,55h)", (r16(0x100 + 0x55 * 0x800 + (0x19 * 4 & ~15)) >> ((0x19 * 4) & 15)) & 15, 4);
        chk("pixel(1Ah,55h)", (r16(0x100 + 0x55 * 0x800 + (0x1a * 4 & ~15)) >> ((0x1a * 4) & 15)) & 15, 0);
        chk("P", g.st & ST_P, 0);
    }

    /* FILL XY with clipping (W=3), p. 12-88 / PDF 361 setup of p. 12-86 /
       PDF 359 */
    row("FILL XY", "FILL XY W=3", "p. 12-88 / PDF 361");
    code(1, 0x0fe0);
    BREG(2) = 0x00520007;
    BREG(3) = 0x100;
    BREG(4) = 0x10000;
    BREG(5) = 0x0030000c;
    BREG(6) = 0x00530014;
    BREG(7) = 0x00030010;
    BREG(9) = 0x77777777;
    io(TMS34010_CONVDP, 0x17);
    io(TMS34010_PSIZE, 4);
    io(TMS34010_CONTROL, 0x00c0);
    run_to(CODE + 0x10);
    for (int y = 0x52; y <= 0x54; y++) {
        for (int x = 0x07; x < 0x17; x++) {
            uint32_t a   = 0x10000 + y * 0x100 + x * 4;
            int      pix = (r16(a & ~15) >> (a & 15)) & 15;
            int      in  = (x >= 0x0c) && (x <= 0x14) && (y <= 0x53);

            if (pix != (in ? 7 : 0))
                fail("pixel (%X,%X) = %X", x, y, pix);
        }
    }
    chk_flags("xxx1");

    /* PIXBLT L,XY and XY,XY and B,XY: one-row copies on the XY setups of
       p. 12-197 / PDF 470, p. 12-210 / PDF 483, p. 12-183 / PDF 456 */
    row("PIXBLT L,XY", "PIXBLT L,XY", "p. 12-197 / PDF 470");
    code(1, 0x0f20);
    w16(0x2000, 0x4321);
    BREG(0) = 0x2000;
    BREG(1) = 0x80;
    BREG(2) = 0x00020004;
    BREG(3) = 0x100;
    BREG(4) = 0;
    BREG(7) = 0x00010004;
    io(TMS34010_CONVDP, 0x17);
    io(TMS34010_PSIZE, 4);
    run_to(CODE + 0x10);
    CHK_M(0x200 + 0x10, 0x4321);
    row("PIXBLT XY,XY", "PIXBLT XY,XY", "p. 12-210 / PDF 483");
    code(1, 0x0f60);
    w16(0x200 + 0x10, 0x4321);
    BREG(0) = 0x00020004;
    BREG(1) = 0x100;
    BREG(2) = 0x00030000;
    BREG(3) = 0x100;
    BREG(4) = 0;
    BREG(7) = 0x00010004;
    io(TMS34010_CONVSP, 0x17);
    io(TMS34010_CONVDP, 0x17);
    io(TMS34010_PSIZE, 4);
    run_to(CODE + 0x10);
    CHK_M(0x300, 0x4321);
    row(NULL, "PIXBLT XY,L", "p. 12-203 / PDF 476");
    code(1, 0x0f40);
    w16(0x200 + 0x10, 0x4321);
    BREG(0) = 0x00020004;
    BREG(1) = 0x100;
    BREG(2) = 0x5000;
    BREG(3) = 0x100;
    BREG(7) = 0x00010004;
    io(TMS34010_CONVSP, 0x17);
    io(TMS34010_PSIZE, 4);
    run_to(CODE + 0x10);
    CHK_M(0x5000, 0x4321);
    row("PIXBLT B,XY", "PIXBLT B,XY", "p. 12-183 / PDF 456");
    code(1, 0x0fa0);
    w16(0x2010, 0x0005);
    BREG(0) = 0x2010;
    BREG(1) = 0x10;
    BREG(2) = 0x00010002;
    BREG(3) = 0x100;
    BREG(4) = 0;
    BREG(7) = 0x00010004;
    BREG(8) = 0x11111111;
    BREG(9) = 0x22222222;
    io(TMS34010_CONVDP, 0x17);
    io(TMS34010_PSIZE, 8);
    run_to(CODE + 0x10);
    CHK_M(0x100 + 0x10, 0x1122);
    CHK_M(0x100 + 0x20, 0x1122);

    /* An interrupted PIXBLT: the first pass sets P and backs the PC up to
       the opcode; it completes on later passes (p. 12-176 / PDF 449). */
    row(NULL, "PIXBLT L,L resumes (P flag)", "p. 12-176 / PDF 449");
    code(1, 0x0f00);
    BREG(0) = 0x2000;
    BREG(1) = 0x400;
    BREG(2) = 0x40000;
    BREG(3) = 0x400;
    BREG(7) = 0x00100040;
    io(TMS34010_PSIZE, 16);
    w16(0x2000, 0x1234);
    step();
    CHK_PC(CODE);
    chk("P", g.st & ST_P, ST_P);
    run_to(CODE + 0x10);
    chk("P", g.st & ST_P, 0);
    CHK_M(0x40000, 0x1234);
    CHK_B(2, 0x40000 + 0x10 * 0x400);

    /* PIXBLT and FILL change B10-B14 (p. 5-17 / PDF 84, Table 12-7 p. 12-28 /
       PDF 301). Their final values are not documented; COUNT left at 0 is
       modeled. B10 starts as the pointer a caller left there. */
    row(NULL, "FILL XY changes B10", "p. 12-28 / PDF 301");
    code(1, 0x0fe0);
    BREG(2)  = 0x00520007;
    BREG(3)  = 0x100;
    BREG(4)  = 0x10000;
    BREG(5)  = 0x0030000c;
    BREG(6)  = 0x00530014;
    BREG(7)  = 0x00030010;
    BREG(9)  = 0x77777777;
    BREG(10) = 0x00608110;
    io(TMS34010_CONVDP, 0x17);
    io(TMS34010_PSIZE, 4);
    io(TMS34010_CONTROL, 0x00c0);
    run_to(CODE + 0x10);
    CHK_B(10, 0);
    row(NULL, "PIXBLT XY,XY changes B10", "p. 12-28 / PDF 301");
    code(1, 0x0f60);
    w16(0x200 + 0x10, 0x4321);
    BREG(0)  = 0x00020004;
    BREG(1)  = 0x100;
    BREG(2)  = 0x00030000;
    BREG(3)  = 0x100;
    BREG(4)  = 0;
    BREG(7)  = 0x00010004;
    BREG(10) = 0x00608110;
    io(TMS34010_CONVSP, 0x17);
    io(TMS34010_CONVDP, 0x17);
    io(TMS34010_PSIZE, 4);
    run_to(CODE + 0x10);
    CHK_M(0x300, 0x4321);
    CHK_B(10, 0);
    row(NULL, "PIXBLT L,L resumed changes B10", "p. 12-28 / PDF 301");
    code(1, 0x0f00);
    BREG(0)  = 0x2000;
    BREG(1)  = 0x400;
    BREG(2)  = 0x40000;
    BREG(3)  = 0x400;
    BREG(7)  = 0x00100040;
    BREG(10) = 0x00608110;
    io(TMS34010_PSIZE, 16);
    w16(0x2000, 0x1234);
    step();
    chk("P", g.st & ST_P, ST_P);
    CHK_B(10, 0x00608110);
    run_to(CODE + 0x10);
    CHK_M(0x40000, 0x1234);
    CHK_B(10, 0);

    /* A FILL, then the p. 12-105 / PDF 378 setup, which loads only the low
       half of COUNT (MOVX B7,B10) and takes d = 2b - a from all of B10: the
       line (20h,60h)-(24h,61h), a = 4, b = 1, comes out as a + 1 = 5 pixels.
       B11-B13 and B0 are reloaded after the FILL, as the guest does. */
    row(NULL, "FILL then LINE 0 setup", "p. 12-105 / PDF 378");
    code(11, 0x0fc0,  /* FILL L           */
         0x4e42,      /* MOVE A2,B2       */
         0x4ee7,      /* MOVE A7,B7       */
         0x4f6b,      /* MOVE A11,B11     */
         0x4f8c,      /* MOVE A12,B12     */
         0x4fad,      /* MOVE A13,B13     */
         0x4e00,      /* MOVE A0,B0       */
         0xecfa,      /* MOVX B7,B10      */
         0x4550,      /* SUB  B10,B0      */
         0x103a,      /* INC  B10         */
         0xdf1a);     /* LINE 0           */
    BREG(2)  = 0x40000;
    BREG(3)  = 0x400;
    BREG(4)  = 0;
    BREG(5)  = 0;
    BREG(6)  = 0x007f007f;
    BREG(7)  = 0x00010004;
    BREG(9)  = 0xffffffff;
    BREG(10) = 0x00010000;
    AREG(0)  = 2;
    AREG(2)  = 0x00600020;
    AREG(7)  = 0x00010004;
    AREG(11) = 0x00010001;
    AREG(12) = 0x00000001;
    AREG(13) = 0xffffffff;
    io(TMS34010_CONVDP, 0x15);
    io(TMS34010_PSIZE, 8);
    io(TMS34010_CONTROL, 3 << 6);
    run_to(CODE + 0xb0);
    CHK_M(0x40000, 0xffff);
    CHK_B(2, 0x00610025);
    CHK_B(10, 0);
    {
        static const uint8_t px[][2] = { { 0x20, 0x60 }, { 0x21, 0x60 }, { 0x22, 0x61 }, { 0x23, 0x61 }, { 0x24, 0x61 } };
        int                  n       = 0;

        for (int y = 0; y < 0x80; y++) {
            for (int x = 0; x < 0x80; x += 2) {
                uint16_t w = r16(y * 0x400 + x * 8);

                n += ((w & 0xff) != 0) + ((w >> 8) != 0);
            }
        }
        chk("pixels written", n, 5);
        for (int i = 0; i < 5; i++)
            chk("pixel", (r16(px[i][1] * 0x400 + (px[i][0] & ~1) * 8) >> ((px[i][0] & 1) * 8)) & 0xff, 0xff);
    }
}

/***************************************************************************
    Pixel processing matrix, UG Tables 7-1 and 7-2 (p. 7-15 / PDF 160),
    transparency (p. 7-11 / PDF 156), plane mask (p. 7-12..7-14 /
    PDF 157-159), window modes (p. 7-25..7-27 / PDF 170-172)
***************************************************************************/

static uint32_t
ref_ppop(int pp, uint32_t s, uint32_t d, int bpp)
{
    uint32_t m = (bpp == 32) ? 0xffffffff : ((1u << bpp) - 1);

    switch (pp) {
        case 0: return s & m;
        case 1: return s & d & m;
        case 2: return s & ~d & m;
        case 3: return 0;
        case 4: return (s | ~d) & m;
        case 5: return ~(s ^ d) & m;
        case 6: return ~d & m;
        case 7: return ~(s | d) & m;
        case 8: return (s | d) & m;
        case 9: return d & m;
        case 10: return (s ^ d) & m;
        case 11: return ~s & d & m;
        case 12: return m;
        case 13: return (~s | d) & m;
        case 14: return ~(s & d) & m;
        case 15: return ~s & m;
        case 16: return (s + d) & m;
        case 17: return ((s + d) > m) ? m : (s + d);
        case 18: return (d - s) & m;
        case 19: return (d > s) ? (d - s) : 0;
        case 20: return (s > d) ? s : d;
        case 21: return (s < d) ? s : d;
        default: return 0;
    }
}

static int matrix_rows;

/* One PIXT Rs,*Rd.XY (register source) or FILL XY one pixel wide; both go
   through window checking, transparency, plane masking and pixel
   processing. */
static void
run_matrix(void)
{
    static const int     sizes[5]  = { 1, 2, 4, 8, 16 };
    static const uint16_t pmasks[3] = { 0x0000, 0xaaaa, 0x5555 };

    group("PPOP x PSIZE x T x W x PMASK");
    light_rows = 1;
    for (int si = 0; si < 5; si++) {
        int      bpp = sizes[si];
        uint32_t m   = (1u << bpp) - 1;

        for (int pp = 0; pp < 22; pp++) {
            if ((pp >= 16) && (bpp < 4))
                continue; /* arithmetic needs 4, 8 or 16 bits (p. 7-15) */
            for (int t = 0; t < 2; t++)
                for (int w = 0; w < 4; w++)
                    for (int pm = 0; pm < 3; pm++)
                        for (int inst = 0; inst < 2; inst++)
                            for (int inside = 0; inside < 2; inside++) {
                                uint32_t s     = (0x9b3d5e7u * (pp + 3) + bpp * 77 + pm) & m;
                                uint32_t d     = (0x2c6a1f9u * (pp + 5) + t * 13 + w) & m;
                                int      x     = inside ? 6 : 1;
                                uint32_t a     = 0x8000 + 3 * 0x400 + x * bpp;
                                uint32_t pmask = (pmasks[pm] >> (a & 15)) & m;
                                uint32_t rep   = 0;
                                uint32_t r;
                                uint32_t exp_pix;
                                int      write;
                                int      wv;

                                static char text[96];

                                snprintf(text, sizeof(text), "%s psize %d pp %d T %d W %d pmask %04X %s s %X d %X",
                                         inst ? "FILL XY 1x1" : "PIXT R,*R.XY", bpp, pp, t, w, pmasks[pm], inside ? "in" : "out", s, d);
                                row(NULL, text, "p. 7-15 / PDF 160");
                                code(1, inst ? 0x0fe0 : RR(0xf000, 0, 1));
                                BREG(3) = 0x400;
                                BREG(4) = 0x8000;
                                BREG(5) = 0x00020004;
                                BREG(6) = 0x0008000c;
                                /* FILL takes the pixel from its position in
                                   COLOR1, which holds the color replicated
                                   (p. 5-16 / PDF 83) */
                                for (int k = 0; k < 32; k += bpp)
                                    rep |= s << k;
                                BREG(9) = rep;
                                BREG(2) = (3 << 16) | x;
                                BREG(7) = 0x00010001;
                                AREG(0) = s;
                                AREG(1) = (3 << 16) | x;
                                io(TMS34010_CONVDP, 0x15);
                                io(TMS34010_PSIZE, bpp);
                                io(TMS34010_PMASK, pmasks[pm]);
                                io(TMS34010_CONTROL, (pp << 10) | (w << 6) | (t << 5));
                                w16(a & ~15, (uint16_t) (0xa5c3 & ~(m << (a & 15))) | (uint16_t) (d << (a & 15)));
                                if (inst)
                                    run_to(CODE + 0x10);
                                else
                                    step();

                                /* expected */
                                r     = ref_ppop(pp, s, d & ~pmask, bpp) & ~pmask;
                                write = !(t && !r);
                                wv    = 0;
                                if (w == 1) {
                                    wv    = inside;
                                    write = 0;
                                } else if (w == 2) {
                                    wv = !inside;
                                    if (!inside)
                                        write = 0;
                                } else if (w == 3 && !inside)
                                    write = 0;
                                exp_pix = write ? ((d & pmask) | r) : d;

                                chk("pixel", (r16(a & ~15) >> (a & 15)) & m, exp_pix);
                                chk("other bits", r16(a & ~15) & ~(m << (a & 15)) & 0xffff, 0xa5c3 & ~(m << (a & 15)) & 0xffff);
                                chk("WVP", !!(g.ioregs[TMS34010_INTPEND] & TMS34010_WV), wv);
                                if (w && !inst)
                                    chk("V", !!(g.st & ST_V), !inside);
                                matrix_rows++;
                            }
        }
    }
    light_rows = 0;
}

/***************************************************************************
    Window violation interrupt, LINE window modes, PIXBLT window mode 2
***************************************************************************/

static void
run_window_rows(void)
{
    group("window modes 1/2");

    /* W=2 PIXBLT: nothing is written when the array crosses the window, V
       is set and WVP is requested (p. 7-27 / PDF 172). */
    for (int crosses = 0; crosses < 2; crosses++) {
        row(NULL, crosses ? "FILL XY W=2 crossing" : "FILL XY W=2 inside", "p. 7-27 / PDF 172");
        code(1, 0x0fe0);
        BREG(2) = crosses ? 0x00020002 : 0x00030005;
        BREG(3) = 0x400;
        BREG(4) = 0;
        BREG(5) = 0x00030004;
        BREG(6) = 0x0008000c;
        BREG(7) = 0x00020004;
        BREG(9) = 0xffffffff;
        io(TMS34010_CONVDP, 0x15);
        io(TMS34010_PSIZE, 8);
        io(TMS34010_CONTROL, 0x0080);
        run_to(CODE + 0x10);
        chk("WVP", !!(g.ioregs[TMS34010_INTPEND] & TMS34010_WV), crosses);
        chk("V", !!(g.st & ST_V), crosses);
        chk("written", r16(3 * 0x400 + 0x20) != 0, !crosses);
        chk("pixel (2,2)", r16(2 * 0x400 + 0x10), 0);
    }

    /* W=1 FILL: no writes, WVP, DADDR/DYDX hold the intersection
       (p. 7-26 / PDF 171). */
    row(NULL, "FILL XY W=1", "p. 7-26 / PDF 171");
    code(1, 0x0fe0);
    BREG(2) = 0x00020002;
    BREG(3) = 0x400;
    BREG(5) = 0x00030004;
    BREG(6) = 0x0008000c;
    BREG(7) = 0x00040004;
    BREG(9) = 0xffffffff;
    io(TMS34010_CONVDP, 0x15);
    io(TMS34010_PSIZE, 8);
    io(TMS34010_CONTROL, 0x0040);
    run_to(CODE + 0x10);
    chk("WVP", !!(g.ioregs[TMS34010_INTPEND] & TMS34010_WV), 1);
    CHK_B(2, 0x00030004);
    CHK_B(7, 0x00030002);
    chk("V", !!(g.st & ST_V), 0);
    chk("written", r16(3 * 0x400 + 0x20), 0);

    /* LINE W=1: stops at the first pixel inside the window, writes
       nothing; LINE W=2: stops at the first pixel outside (p. 7-26..7-27 /
       PDF 171-172, p. 12-102 / PDF 375). The window violation interrupt is
       taken with the PC after the LINE. */
    for (int mode = 1; mode <= 2; mode++) {
        row(NULL, mode == 1 ? "LINE 0 W=1" : "LINE 0 W=2", "p. 7-26 / PDF 171");
        code(1, 0xdf10);
        BREG(0)  = 0xffffffff;
        BREG(2)  = 0x00050000;
        BREG(3)  = 0x400;
        BREG(4)  = 0;
        BREG(5)  = 0x00000003; /* x 3..8 */
        BREG(6)  = 0x00100008;
        BREG(7)  = 0x00000010;
        BREG(9)  = 0xffffffff;
        BREG(10) = 0x10;
        BREG(11) = 0x00010001;
        BREG(12) = 0x00000001;
        if (mode == 2)
            BREG(2) = 0x00050004; /* starts inside, leaves at x=9 */
        io(TMS34010_CONVDP, 0x15);
        io(TMS34010_PSIZE, 8);
        io(TMS34010_CONTROL, mode << 6);
        io(TMS34010_INTENB, TMS34010_WV);
        w16(0x0ffffe80, 0x0000);
        w16(0x0ffffe90, 0x0020);
        AREG(15) = 0x00400000;
        g.st     = 0x00200010;
        run_to(0x00200000);
        chk("WVP", !!(g.ioregs[TMS34010_INTPEND] & TMS34010_WV), 1);
        /* pushed PC follows the LINE */
        chk("pushed PC", r16(0x00400000 - 0x20), LO(CODE + 0x10));
        if (mode == 1) {
            CHK_B(2, 0x00050003);
            chk("pixels written", r16(5 * 0x400), 0);
        } else {
            CHK_B(2, 0x00050009);
            chk("pixel (8,5)", r16(5 * 0x400 + 0x40) & 0xff, 0xff);
            chk("pixel (9,5)", r16(5 * 0x400 + 0x40) >> 8, 0);
        }
    }

    /* LINE W=3 sets V from the last pixel (p. 7-27 / PDF 172). */
    row(NULL, "LINE 0 W=3", "p. 7-27 / PDF 172");
    code(1, 0xdf10);
    BREG(0)  = 0xffffffff;
    BREG(2)  = 0x00050004;
    BREG(3)  = 0x400;
    BREG(5)  = 0x00000003;
    BREG(6)  = 0x00100008;
    BREG(7)  = 0x00000010;
    BREG(9)  = 0xffffffff;
    BREG(10) = 0x08;
    BREG(11) = 0x00010001;
    BREG(12) = 0x00000001;
    io(TMS34010_CONVDP, 0x15);
    io(TMS34010_PSIZE, 8);
    io(TMS34010_CONTROL, 3 << 6);
    run_to(CODE + 0x10);
    chk("V", !!(g.st & ST_V), 1);
    chk("pixel (8,5)", r16(5 * 0x400 + 0x40) & 0xff, 0xff);
    chk("pixel (9,5)", r16(5 * 0x400 + 0x40) >> 8, 0);

    /* DRAV W=1 inside: no write, V=0, WVP (p. 7-26 / PDF 171). */
    row(NULL, "DRAV W=1 inside", "p. 7-26 / PDF 171");
    code(1, RR(0xf600, 1, 0));
    BREG(3) = 0x400;
    BREG(5) = 0x00000000;
    BREG(6) = 0x00100010;
    BREG(9) = 0xffffffff;
    io(TMS34010_CONVDP, 0x15);
    io(TMS34010_PSIZE, 8);
    io(TMS34010_CONTROL, 1 << 6);
    AREG(0) = 0x00020002;
    AREG(1) = 0x00010001;
    step();
    chk("WVP", !!(g.ioregs[TMS34010_INTPEND] & TMS34010_WV), 1);
    chk("V", !!(g.st & ST_V), 0);
    chk("written", r16(2 * 0x400 + 0x10), 0);
    CHK_A(0, 0x00030003);
}

/***************************************************************************
    Fields of 18 to 31 bits crossing two word boundaries, PSIZE, I/O
    register rules, interrupts, host interface
***************************************************************************/

static void
run_io_rows(void)
{
    group("I/O, interrupts, host");

    /* A 31-bit field at bit 15 covers three words (p. 4-4 / PDF 53;
       MOVE p. 12-127 / PDF 400). */
    row(NULL, "MOVE A0,*A1,0 (31 bits at bit 15)", "p. 12-127 / PDF 400");
    code(1, RR(0x8000, 0, 1));
    AREG(0) = 0x7fffffff;
    AREG(1) = 0x1550f;
    g.st    = 31;
    step();
    CHK_M(0x15500, 0x8000);
    CHK_M(0x15510, 0xffff);
    CHK_M(0x15520, 0x3fff);
    CHK_M(0x15530, 0x0000);

    /* PSIZE values other than 1, 2, 4, 8, 16 are undefined (p. 6-45 /
       PDF 138); the write is recorded. 20h is modeled as a 32-bit pixel
       and has its own rows. */
    row(NULL, "PSIZE = 18h", "p. 6-45 / PDF 138");
    io(TMS34010_PSIZE, 0x18);
    chk("undefined PSIZE writes", g.undefined_psize, 1);
    io(TMS34010_PSIZE, 0x08);
    chk("undefined PSIZE writes", g.undefined_psize, 1);

    /* INTPEND: WVP and DIP only clear, HIP is read-only (p. 6-40 /
       PDF 133). */
    row(NULL, "INTPEND write rules", "p. 6-40 / PDF 133");
    g.ioregs[TMS34010_INTPEND] = TMS34010_WV | TMS34010_DI;
    io(TMS34010_INTPEND, 0xffff & ~TMS34010_DI);
    CHK_IO(TMS34010_INTPEND, TMS34010_WV);
    io(TMS34010_INTPEND, TMS34010_HI);
    CHK_IO(TMS34010_INTPEND, 0);

    /* CONVSP/CONVDP: pitch = 2^(~n & 31) (p. 6-15..6-16 / PDF 108-109). */
    row(NULL, "CONVDP 14h", "p. 6-15 / PDF 108");
    io(TMS34010_CONVDP, 0x14);
    chk("convdp", g.convdp, 0x800);

    /* HSTCTLL: host and GSP rights (p. 6-36..6-37 / PDF 129-130). */
    row(NULL, "HSTCTLL rights", "p. 6-36 / PDF 129");
    tms34010_host_w(&g, TMS34010_HOST_CONTROL, 0x00ff, 0x00ff);
    chk("host sets MSGIN+INTIN only", g.ioregs[TMS34010_HSTCTLL], 0x000f);
    chk("HIP follows INTIN", !!(g.ioregs[TMS34010_INTPEND] & TMS34010_HI), 1);
    io(TMS34010_HSTCTLL, 0x00f0);
    chk("GSP sets MSGOUT+INTOUT, clears INTIN", g.ioregs[TMS34010_HSTCTLL], 0x00f7);
    chk("HIP follows INTIN", !!(g.ioregs[TMS34010_INTPEND] & TMS34010_HI), 0);
    tms34010_host_w(&g, TMS34010_HOST_CONTROL, 0x0000, 0x00ff);
    chk("host clears INTOUT, MSGIN", g.ioregs[TMS34010_HSTCTLL], 0x0070);

    /* Host data port with INCW / INCR (p. 6-34..6-35 / PDF 127-128). */
    row(NULL, "HSTDATA INCW/INCR", "p. 6-34 / PDF 127");
    tms34010_host_w(&g, TMS34010_HOST_CONTROL, 0x1800, 0xffff);
    tms34010_host_w(&g, TMS34010_HOST_ADDRESS_L, 0x5000, 0xffff);
    tms34010_host_w(&g, TMS34010_HOST_ADDRESS_H, 0x0000, 0xffff);
    tms34010_host_w(&g, TMS34010_HOST_DATA, 0x1111, 0xffff);
    tms34010_host_w(&g, TMS34010_HOST_DATA, 0x2222, 0xffff);
    CHK_M(0x5000, 0x1111);
    CHK_M(0x5010, 0x2222);
    tms34010_host_w(&g, TMS34010_HOST_ADDRESS_L, 0x5000, 0xffff);
    chk("read 1", tms34010_host_r(&g, TMS34010_HOST_DATA, 0xffff), 0x1111);
    chk("read 2", tms34010_host_r(&g, TMS34010_HOST_DATA, 0xffff), 0x2222);
    /* LBL = 0: a byte write to the low byte only latches (p. 6-34 /
       PDF 127) */
    tms34010_host_w(&g, TMS34010_HOST_ADDRESS_L, 0x5000, 0xffff);
    tms34010_host_w(&g, TMS34010_HOST_DATA, 0x0033, 0x00ff);
    CHK_M(0x5000, 0x1111);
    tms34010_host_w(&g, TMS34010_HOST_DATA, 0x4400, 0xff00);
    CHK_M(0x5000, 0x4433);
    chk("HSTADRL", g.ioregs[TMS34010_HSTADRL], 0x5010);

    /* HLT stops execution; NMI with NMIM=1 enters through FFFFFEE0h with
       nothing pushed (p. 6-32..6-35 / PDF 125-128). */
    row(NULL, "HLT, NMI with NMIM=1", "p. 6-33 / PDF 126");
    code(1, 0xc0ff);
    w16(0x0ffffee0, 0x0000);
    w16(0x0ffffef0, 0x0020);
    w16(0x00200000, 0xc0ff);
    AREG(15) = 0x00400000;
    tms34010_host_w(&g, TMS34010_HOST_CONTROL, 0x8000, 0xffff);
    g.icount = 0;
    tms34010_execute(&g, 100);
    CHK_PC(CODE);
    tms34010_host_w(&g, TMS34010_HOST_CONTROL, 0x0300, 0xffff);
    g.icount = 0;
    tms34010_execute(&g, 100);
    CHK_PC(0x00200000);
    CHK_A(15, 0x00400000);
    chk("NMI cleared", g.ioregs[TMS34010_HSTCTLH] & 0x0100, 0);
    row(NULL, "NMI with NMIM=0 pushes PC and ST", "p. 6-33 / PDF 126");
    code(1, 0xc0ff);
    w16(0x0ffffee0, 0x0000);
    w16(0x0ffffef0, 0x0020);
    w16(0x00200000, 0xc0ff);
    AREG(15) = 0x00400000;
    tms34010_host_w(&g, TMS34010_HOST_CONTROL, 0x0100, 0xffff);
    g.icount = 0;
    tms34010_execute(&g, 100);
    CHK_PC(0x00200000);
    CHK_A(15, 0x00400000 - 0x40);
    CHK_M(0x00400000 - 0x20, LO(CODE));

    /* Host interrupt through INTIN with HIE and IE set, vector FFFFFEC0h
       (p. 8-2 / PDF 179). */
    row(NULL, "HI interrupt", "p. 8-2 / PDF 179");
    code(1, 0xc0ff);
    w16(0x0ffffec0, 0x0000);
    w16(0x0ffffed0, 0x0030);
    w16(0x00300000, 0xc0ff);
    AREG(15) = 0x00400000;
    g.st     = 0x00200010;
    io(TMS34010_INTENB, TMS34010_HI);
    tms34010_host_w(&g, TMS34010_HOST_CONTROL, 0x0008, 0x00ff);
    g.icount = 0;
    tms34010_execute(&g, 100);
    CHK_PC(0x00300000);
}

/***************************************************************************
    Catch-up with the CPU's TSC, and the core's slice timer
***************************************************************************/

static void
run_sync_rows(void)
{
    uint64_t cpu_hz = 33333333;

    group("sync / slice timer");

    /* GSP states = TSC ticks * GSP clock / CPU clock: one emulated second
       at 7.5 M states/s (INCLK / 8, p. A-41 / PDF 612), run in 1 M-state
       chunks; an instruction may overrun by its own length. */
    row(NULL, "sync one second", "p. A-41 / PDF 612");
    code(1, 0xc0ff);
    tsc = 1000;
    g.last_tsc = tsc;
    tsc += cpu_hz;
    tms34010_sync(&g);
    if ((g.total_cycles < 7500000) || (g.total_cycles > 7500001))
        fail("states %llu, expected 7500000", (unsigned long long) g.total_cycles);
    CHK_PC(CODE);

    /* The fraction of a state left by each call is kept: 40 calls of 5 TSC
       ticks = 200 ticks = 45.0000045 states. */
    row(NULL, "sync remainder", "p. A-41 / PDF 612");
    code(1, 0x0300);
    for (int i = 0; i < 2; i++)
        code(1, 0x0300);
    code_at(CODE + 0x30, 0xc0ff);
    tsc = 5000;
    g.last_tsc = tsc;
    for (int i = 0; i < 40; i++) {
        tsc += 5;
        tms34010_sync(&g);
    }
    if ((g.total_cycles < 45) || (g.total_cycles > 46))
        fail("states %llu, expected 45", (unsigned long long) g.total_cycles);

    /* A halted GSP runs nothing (p. 6-35 / PDF 128). */
    row(NULL, "sync while halted", "p. 6-35 / PDF 128");
    code(1, 0xc0ff);
    io(TMS34010_HSTCTLH, 0x8000);
    tsc = 1000;
    g.last_tsc = tsc;
    tsc += cpu_hz;
    tms34010_sync(&g);
    chk("states", (uint32_t) g.total_cycles, 0);
    CHK_PC(CODE);

    /* The slice timer catches the GSP up every 100 us with no scan lines and
       no host access, so a host access later meets at most one slice of
       backlog. */
    row(NULL, "slice timer, VCLK stopped", "p. A-41 / PDF 612");
    code(1, 0xc0ff);
    tsc = 2000;
    g.last_tsc = tsc;
    if (!slice || (slice != &g.slice_timer) || !(slice->flags & TIMER_ENABLED))
        fail("slice timer not armed by tms34010_init");
    else {
        uint64_t period = (uint64_t) ((cpuclock / 10000.0) * 4294967296.0) >> 32;
        uint64_t before;

        for (int i = 0; i < 10000; i++) {
            tsc += period;
            slice->callback(slice->priv);
        }
        if ((g.total_cycles + 760) < 7500000)
            fail("states after one second of slices %llu", (unsigned long long) g.total_cycles);
        tsc += period - 1;
        before = g.total_cycles;
        (void) tms34010_host_r(&g, TMS34010_HOST_CONTROL, 0xffff);
        if ((g.total_cycles - before) > 752)
            fail("backlog at the host access %llu states", (unsigned long long) (g.total_cycles - before));
        tms34010_close(&g);
        chk("slice timer stopped by tms34010_close", slice->flags & TIMER_ENABLED, 0);
    }
    tsc = 0;
}

/***************************************************************************
    Display timing
***************************************************************************/

static void
set_timing(int interlaced)
{
    io(TMS34010_HESYNC, 10);
    io(TMS34010_HEBLNK, 20);
    io(TMS34010_HSBLNK, 90);
    io(TMS34010_HTOTAL, 99);
    io(TMS34010_VESYNC, 2);
    io(TMS34010_VEBLNK, 5);
    io(TMS34010_VSBLNK, 25);
    io(TMS34010_VTOTAL, 29);
    io(TMS34010_DPYSTRT, 0xfffc);
    io(TMS34010_DPYCTL, 0x8000 | 0x1000 | (interlaced ? 0 : 0x4000) | (0x10 << 2) | 0x2000);
}

static void
run_video_rows(void)
{
    tms34010_line_t l;

    group("display timing");

    /* Non-interlaced: VCOUNT 0..VTOTAL, DIP at VCOUNT=DPYINT with ENV,
       DPYADR loaded at VSBLNK and stepped by DUDATE on displayed lines
       (p. 9-6..9-13 / PDF 197-204, p. 6-17..6-24 / PDF 110-117). */
    row(NULL, "frame, DI, DPYADR", "p. 9-10 / PDF 201");
    set_timing(0);
    io(TMS34010_DPYINT, 7);
    {
        int di_line = -1;

        for (int i = 0; i < 60; i++) {
            uint16_t v = g.ioregs[TMS34010_VCOUNT];

            tms34010_video_line(&g, &l);
            if ((g.ioregs[TMS34010_INTPEND] & TMS34010_DI) && (di_line < 0))
                di_line = v;
            if (l.vclks != 100)
                fail("line length %u", l.vclks);
            /* DPYADR holds DPYSTRT from the first VSBLNK on */
            if ((i >= 30) && (v == 5) && (l.rowaddr != 0))
                fail("first displayed row %04X", l.rowaddr);
            if ((i >= 30) && (v == 6) && (l.rowaddr != (0x40 >> 4)))
                fail("second displayed row %04X", l.rowaddr);
        }
        chk("DI line", di_line, 7);
        chk("VCOUNT after 60 lines", g.ioregs[TMS34010_VCOUNT], 0);
    }

    /* ENV=0 inhibits DIP (p. 6-22 / PDF 115). */
    row(NULL, "ENV=0, no DI", "p. 6-22 / PDF 115");
    set_timing(0);
    io(TMS34010_DPYCTL, g.ioregs[TMS34010_DPYCTL] & ~0x8000);
    io(TMS34010_DPYINT, 7);
    for (int i = 0; i < 30; i++)
        tms34010_video_line(&g, &l);
    chk("DIP", g.ioregs[TMS34010_INTPEND] & TMS34010_DI, 0);

    /* Interlaced (NIL=0): two fields of VTOTAL + 1/2 lines, the even field
       first; DPYADR before the even field is stepped by half of DUDATE;
       DPYINT = VESYNC raises no DI in the odd field (p. 9-11..9-13 /
       PDF 202-204, p. 6-20 / PDF 113). */
    /* The odd field's VESYNC line runs from HTOTAL/2 to the end of the
       line (Figure 9-10, p. 9-12 / PDF 203): DPYINT = VESYNC gives a DI in
       the odd field only when HSBLNK lies in that half; with HSBLNK below
       HTOTAL/2 it does not (p. 9-13 / PDF 204). */
    for (int k = 0; k < 2; k++) {
        static const uint16_t hsblnk[2]  = { 40, 90 };
        static const int      odd_di[2]  = { 0, 2 };
        int                   di[2]      = { 0, 0 };
        uint16_t              start[2]   = { 0, 0 };
        int                   seen[2]    = { 0, 0 };

        row(NULL, k ? "interlaced fields, HSBLNK 90" : "interlaced fields, HSBLNK 40", "p. 9-12 / PDF 203");
        set_timing(1);
        io(TMS34010_HSBLNK, hsblnk[k]);
        io(TMS34010_DPYINT, 2);
        /* run into a steady state, then four fields of 30 line events */
        for (int i = 0; i < 70; i++)
            tms34010_video_line(&g, &l);
        while (!((g.field == 0) && (g.ioregs[TMS34010_VCOUNT] == 0)))
            tms34010_video_line(&g, &l);
        for (int i = 0; i < 4 * 30; i++) {
            uint16_t v     = g.ioregs[TMS34010_VCOUNT];
            int      field = g.field;

            g.ioregs[TMS34010_INTPEND] &= ~TMS34010_DI;
            tms34010_video_line(&g, &l);
            if (l.interlaced != 1)
                fail("interlaced flag");
            if (g.ioregs[TMS34010_INTPEND] & TMS34010_DI)
                di[field]++;
            if ((v == 5) && !seen[field]) {
                start[field] = l.rowaddr;
                seen[field]  = 1;
            }
        }
        chk("even field DI count (2 even fields)", di[0], 2);
        chk("odd field DI count (2 odd fields)", di[1], odd_di[k]);
        /* the even field starts half a DUDATE further on: DUDATE 40h in
           DPYADR, half = 20h = 2 rows (p. 6-20 / PDF 113) */
        chk("even/odd start row difference", (uint16_t) (start[0] - start[1]), 0x0002);
    }
    row(NULL, "interlaced half lines", "p. 9-11 / PDF 202");
    set_timing(1);
    {
        uint32_t total = 0;
        int      halfs = 0;

        for (int i = 0; i < 60 * 4; i++) {
            tms34010_video_line(&g, &l);
            total += l.vclks;
            if (l.vclks == 50)
                halfs++;
        }
        /* 4 frames of 2 * (VTOTAL + 1/2) lines = 4 * 59 lines of 100 VCLKs */
        chk("VCLKs over 4 frames", total, 4 * 59 * 100);
        chk("half lines over 4 frames", halfs, 8);
    }

    /* HCOUNT reads the position in the current line (p. 6-26 / PDF 119). */
    row(NULL, "HCOUNT", "p. 6-26 / PDF 119");
    set_timing(0);
    cpuclock = 30000000.0;
    tms34010_set_vclk(&g, 3000000);
    tsc = 1000000;
    tms34010_video_line(&g, &l);
    tsc += 500; /* 500 TSC = 50 VCLK at 30 MHz / 3 MHz */
    chk("HCOUNT", tms34010_io_read(&g, TMS34010_HCOUNT), 50);

    /* Read by the GSP during a catch-up, HCOUNT follows the GSP's own
       position, not the TSC the catch-up runs to. */
    row(NULL, "HCOUNT read inside a catch-up", "p. 6-26 / PDF 119");
    set_timing(0);
    code(3, R1(0x05a0, 0), 0x01c0, 0xc000); /* MOVE @C00001C0h,A0,0 */
    code_at(CODE + 0x30, 0xc0ff);
    g.st = 0x10;
    tms34010_set_vclk(&g, 3000000);
    tsc = 1000000;
    tms34010_video_line(&g, &l);
    g.last_tsc = tsc;
    tsc += 600; /* 60 VCLK */
    tms34010_sync(&g);
    if (AREG(0) > 2)
        fail("HCOUNT read by the GSP = %u, expected the start of the catch-up", AREG(0));
    tsc      = 0;
    cpuclock = 33333333.0;
}

/***************************************************************************
    Coverage gate: the operand forms of the TIGA software (TIGAGM,
    EXTPRIMS, HGSADI, WIN30), named as MAME's disassembler prints them.
***************************************************************************/

static const char *const guest_forms[] = {
    "ABS R", "ADD R,R", "ADDC R,R", "ADDI n,R", "ADDK n,R", "ADDXY R,R", "AND R,R", "ANDI n,R", "ANDN R,R",
    "BTST n,R", "CALL R", "CALLA n", "CALLR n", "CLR R", "CMP R,R", "CMPI n,R", "CMPXY R,R", "CPW R,R",
    "CVXYL R,R", "DEC R", "DINT", "DIVS R,R", "DIVU R,R", "DRAV R,R", "DSJ R,n", "DSJEQ R,n", "DSJS R,n", "EINT",
    "EXGF R,0", "EXGF R,1", "EXGPC R", "FILL XY", "FILL L", "GETST R", "INC R", "JR n", "JRC n", "JREQ n",
    "JRGE n", "JRGT n", "JRHI n", "JRLE n", "JRLS n", "JRLT n", "JRN n", "JRNC n", "JRNE n", "JRNN n", "JRNV n",
    "JRP n", "JRV n", "JUMP R", "LINE 0", "LINE 1", "LMO R,R", "MMFM R,list", "MMTM R,list", "MODS R,R",
    "MODU R,R", "MOVB R,*R", "MOVB *R(n),*R(n)", "MOVB R,*R(n)", "MOVB *R(n),R", "MOVB *R,*R", "MOVB *R,R",
    "MOVB R,@n", "MOVE R,R", "MOVE *R(n),R,1", "MOVE @n,R,1", "MOVE R,*R+,1", "MOVE *R(n),R,0", "MOVE R,@n,1",
    "MOVE R,-*R,1", "MOVE -*R,R,1", "MOVE @n,R,0", "MOVE R,*R(n),1", "MOVE R,@n,0", "MOVE *R,R,1",
    "MOVE *R+,R,0", "MOVE *R,R,0", "MOVE *R(n),*R+,1", "MOVE R,*R(n),0", "MOVE *R+,R,1", "MOVE @n,*R+,1",
    "MOVE R,*R,1", "MOVE *R(n),*R(n),1", "MOVE R,*R,0", "MOVE R,*R+,0", "MOVE *R+,*R+,1", "MOVE *R(n),*R(n),0",
    "MOVE *R+,*R+,0", "MOVE @n,@n,0", "MOVE *R,*R,1", "MOVE -*R,R,0", "MOVE R,-*R,0", "MOVE *R,*R,0",
    "MOVE @n,@n,1", "MOVE -*R,-*R,0", "MOVE *R(n),*R+,0", "MOVE @n,R", "MOVE -*R,-*R,1", "MOVE @n,*R+,0",
    "MOVI n,R", "MOVK n,R", "MOVX R,R", "MOVY R,R", "MPYS R,R", "MPYU R,R", "NEG R", "NEGB R", "NOP", "NOT R",
    "OR R,R", "ORI n,R", "PIXBLT B,XY", "PIXBLT L,L", "PIXBLT B,L", "PIXBLT L,XY", "PIXBLT XY,XY",
    "PIXT R,*R,XY", "PIXT *R,R", "PIXT *R,XY,R", "PIXT R,*R", "PUTST R", "RETI", "RETS n", "RETS", "REV R",
    "RL n,R", "RL R,R", "SETF n,0,0", "SETF n,1,0", "SETF n,0,1", "SETF n,1,1", "SEXT R,0", "SEXT R,1",
    "SLA n,R", "SLA R,R", "SLL n,R", "SLL R,R", "SRA n,R", "SRA R,R", "SRL n,R", "SRL R,R", "SUB R,R",
    "SUBB R,R", "SUBI n,R", "SUBK n,R", "SUBXY R,R", "XOR R,R", "XORI n,R", "ZEXT R,0", "ZEXT R,1",
};

static int
coverage_gate(void)
{
    int n       = sizeof(guest_forms) / sizeof(guest_forms[0]);
    int covered = 0;

    for (int i = 0; i < n; i++) {
        int found = 0;

        for (int j = 0; j < nforms_seen; j++)
            if (!strcmp(guest_forms[i], forms_seen[j]))
                found = 1;
        if (found)
            covered++;
        else
            printf("UNCOVERED  %s\n", guest_forms[i]);
    }
    printf("coverage gate: %d of %d guest operand forms have a row, %d uncovered\n", covered, n, n - covered);
    return covered == n;
}

/***************************************************************************
    Boot test: TIGA graphics manager on a stub host
***************************************************************************/

static uint16_t
rd_le16(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

static uint32_t
rd_le32(const uint8_t *p)
{
    return rd_le16(p) | ((uint32_t) rd_le16(p + 2) << 16);
}

static void
host_wr(int reg, uint16_t v)
{
    tms34010_host_w(&g, reg, v, 0xffff);
}

static void
host_addr(uint32_t a)
{
    host_wr(TMS34010_HOST_ADDRESS_L, LO(a));
    host_wr(TMS34010_HOST_ADDRESS_H, HI(a));
}

static uint16_t
msgout(void)
{
    return (tms34010_host_r(&g, TMS34010_HOST_CONTROL, 0xffff) >> 4) & 7;
}

static int illops;

/* Lets the GSP run for about the given number of machine states, one
   instruction at a time, counting ILLOP traps: an ILLOP pushes PC and ST
   and enters the vector at FFFFFC20h with ST = 10h (p. 8-9 / PDF 186). */
static void
gsp_run(int states)
{
    while (states > 0) {
        int32_t  sp  = g.regs[15].reg;
        uint32_t vec = tms34010_rfield(&g, 0xfffffc20, 32, 0) & ~15u;

        g.icount = 0;
        tms34010_execute(&g, 1);
        states -= 1 - g.icount;
        if ((g.pc == vec) && (g.st == 0x10) && (g.regs[15].reg == sp - 0x40))
            illops++;
        if (g.ioregs[TMS34010_HSTCTLH] & 0x8000)
            break;
    }
}

/* TMS340 COFF (Assembly Language Tools UG, SPVU004A, Appendix A): file
   header 20 bytes, optional header, 40-byte section headers; addresses and
   sizes in bits; relocation entries of 10 bytes (vaddr, symbol index,
   type). The loader adds the load base to every relocated 32-bit field and
   copies the sections, as TIGACD does through the host port. */
static int
boot_test(void)
{
    const char *path = getenv("TMS34010_TIGAGM");
    FILE       *f;
    uint8_t    *img;
    long        size;
    uint32_t    base  = 0x00600000;
    uint32_t    entry = 0;
    uint16_t    nsect;
    uint16_t    opthdr;
    int         relocs = 0;
    int         bad    = 0;

    if (!path) {
        printf("boot test: SKIP (TMS34010_TIGAGM not set)\n");
        return -1;
    }
    f = fopen(path, "rb");
    if (!f) {
        printf("boot test: cannot open %s\n", path);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    img = malloc(size);
    if (fread(img, 1, size, f) != (size_t) size) {
        fclose(f);
        free(img);
        return 0;
    }
    fclose(f);

    if (rd_le16(img) != 0x0090) {
        printf("boot test: not TMS340 COFF\n");
        free(img);
        return 0;
    }
    nsect  = rd_le16(img + 2);
    opthdr = rd_le16(img + 16);
    entry  = rd_le32(img + 20 + 16);

    boot_mode = 1;
    memset(mem, 0, 1u << 20);
    fresh();

    /* The pass criteria do not include DPYINT/INTENB: the graphics manager
       programs them from its set-mode command, which TIGACD sends after the
       handshake; after the handshake both are still 0. */

    /* TIGACD board prep and oem_init: INCR/INCW on, CONTROL RM/RR = 0Ch,
       then HSTCTL = DB00h (HLT, CF, INCR, INCW, NMIM, NMI), INTENB = 0,
       the OEM block pointer P = start + size - C0h at FFFFE000h, and at P
       a dword followed by the 20-byte OEM record of the mode (program
       memory start 00600000h, size 001FC000h, as in the plain GB1024
       mode tables). The first dword is start + 8 * the oem_init argument;
       the end of the loaded image is used for it here. */
    {
        static const uint16_t oem[10] = { 0x0001, 0x0001, 0x0000, 0x0060, 0xc000, 0x001f, 0x0000, 0x0000, 0x0000, 0x0060 };
        uint32_t              start   = 0x00600000;
        uint32_t              psize   = 0x001fc000;
        uint32_t              p       = start + psize - 0xc0;
        uint32_t              img_end = 0;

        for (int s = 0; s < nsect; s++) {
            const uint8_t *sh = img + 20 + opthdr + 40 * s;
            uint32_t       e  = rd_le32(sh + 12) + rd_le32(sh + 16);

            if (e > img_end)
                img_end = e;
        }
        host_wr(TMS34010_HOST_CONTROL, 0x1800);
        host_addr(0xc00000b0);
        host_wr(TMS34010_HOST_DATA, 0x000c);
        host_wr(TMS34010_HOST_CONTROL, 0xdb00);
        host_addr(0xc0000110);
        host_wr(TMS34010_HOST_DATA, 0);
        host_addr(0xffffe000);
        host_wr(TMS34010_HOST_DATA, LO(p));
        host_wr(TMS34010_HOST_DATA, HI(p));
        host_addr(p);
        host_wr(TMS34010_HOST_DATA, LO(start + img_end));
        host_wr(TMS34010_HOST_DATA, HI(start + img_end));
        for (int i = 0; i < 10; i++)
            host_wr(TMS34010_HOST_DATA, oem[i]);
    }

    /* sections, relocated to the program memory start */
    for (int s = 0; s < nsect; s++) {
        const uint8_t *sh     = img + 20 + opthdr + 40 * s;
        uint32_t       vaddr  = rd_le32(sh + 12);
        uint32_t       ssize  = rd_le32(sh + 16) / 8;
        uint32_t       raw    = rd_le32(sh + 20);
        uint32_t       relptr = rd_le32(sh + 24);
        uint16_t       nreloc = rd_le16(sh + 32);
        uint32_t       flags  = rd_le32(sh + 36);
        uint8_t       *buf;
        char           name[9];

        memcpy(name, sh, 8);
        name[8] = 0;
        if (!raw || (flags & 0x80))
            continue; /* BSS */
        buf = malloc(ssize + 4);
        memcpy(buf, img + raw, ssize);
        for (int r = 0; r < nreloc; r++) {
            const uint8_t *re   = img + relptr + 10 * r;
            uint32_t       off  = (rd_le32(re) - vaddr) / 8;
            uint16_t       type = rd_le16(re + 8);

            if (type == 0x19) {
                /* R_GSPPCR16, PC-relative: unchanged when every section
                   moves by the same amount (ALT p. A-9) */
                relocs++;
            } else if (type == 0x11) {
                /* R_RELLONG, 32-bit direct */
                uint32_t v = rd_le32(buf + off) + base;

                buf[off]     = v;
                buf[off + 1] = v >> 8;
                buf[off + 2] = v >> 16;
                buf[off + 3] = v >> 24;
                relocs++;
            } else
                bad++;
        }
        if (flags & 0x10) {
            /* .cinit (STYP_COPY): the loader runs the autoinit records
               itself (RAM model, ALT p. 9-38): a word count, a 32-bit
               address, then the words; a count of 0 ends the table. */
            uint32_t i = 0;

            while (i + 2 <= ssize) {
                uint16_t n = rd_le16(buf + i);

                if (!n)
                    break;
                host_addr(rd_le32(buf + i + 2));
                for (uint16_t k = 0; k < n; k++)
                    host_wr(TMS34010_HOST_DATA, rd_le16(buf + i + 6 + 2 * k));
                i += 6 + 2 * n;
            }
        } else {
            host_addr(base + vaddr);
            for (uint32_t i = 0; i < ssize; i += 2)
                host_wr(TMS34010_HOST_DATA, rd_le16(buf + i));
        }
        free(buf);
    }

    /* gsp_execute: entry to the NMI vector, then HSTCTL = (HSTCTL & 3FFFh)
       | 0300h */
    host_addr(0xfffffee0);
    host_wr(TMS34010_HOST_DATA, LO(base + entry));
    host_wr(TMS34010_HOST_DATA, HI(base + entry));
    host_wr(TMS34010_HOST_CONTROL, (tms34010_host_r(&g, TMS34010_HOST_CONTROL, 0xffff) & 0x3fff) | 0x0300);

    /* handshake: MSGIN 0, wait MSGOUT 3, MSGIN 3, wait 1, MSGIN 0, wait 0 */
    {
        static const uint16_t send[3] = { 0, 3, 0 };
        static const uint16_t want[3] = { 3, 1, 0 };
        int                   ok      = 1;

        for (int k = 0; k < 3 && ok; k++) {
            uint16_t c = tms34010_host_r(&g, TMS34010_HOST_CONTROL, 0xffff);
            int      t;

            host_wr(TMS34010_HOST_CONTROL, (c & 0xfff8 & ~0x0080) | send[k]);
            for (t = 0; t < 5000; t++) {
                gsp_run(15000); /* about 2 ms */
                if (msgout() == want[k])
                    break;
            }
            if (t == 5000) {
                printf("boot test: handshake step %d timed out (MSGOUT %u, PC %08X)\n", k, msgout(), g.pc);
                ok = 0;
            }
        }
        if (ok) {
            uint32_t pcs_lo = 0xffffffff;
            uint32_t pcs_hi = 0;
            int      in_loop;

            /* let the main loop idle */
            for (int t = 0; t < 2000; t++) {
                gsp_run(1000);
                if (g.pc < pcs_lo)
                    pcs_lo = g.pc;
                if (g.pc > pcs_hi)
                    pcs_hi = g.pc;
            }
            in_loop = (g.pc >= base + 0xac00) && (g.pc < base + 0xb2a0);
            printf("boot test: entry %08X, %d relocations (%d of unknown type), handshake done\n", base + entry, relocs, bad);
            printf("boot test: PC %08X (link %08X), idle PC range %08X-%08X, HSTADR %04X%04X\n", g.pc, g.pc - base,
                   pcs_lo - base, pcs_hi - base, g.ioregs[TMS34010_HSTADRH], g.ioregs[TMS34010_HSTADRL]);
            printf("boot test: INTENB %04X, DPYINT %04X, DPYCTL %04X\n", g.ioregs[TMS34010_INTENB], g.ioregs[TMS34010_DPYINT], g.ioregs[TMS34010_DPYCTL]);
            printf("boot test: ILLOP traps %d, GSP writes outside VRAM %u (first %08X), board register writes %u\n", illops,
                   wr_outside, first_outside, wr_board);
            free(img);
            boot_mode = 0;
            return in_loop && !wr_outside && !bad && (pcs_lo >= base + 0xac00) && (pcs_hi < base + 0xb2a0) && !illops;
        }
    }
    free(img);
    boot_mode = 0;
    return 0;
}

/***************************************************************************
    32-bit pixels
***************************************************************************/

/* PSIZE 20h is undefined on the TMS34010 (p. 6-45 / PDF 138); the core
   models it on the TMS34020's 32-bit pixel (TMS34020 UG p. 4-77 /
   PDF 170). DPTCH 400h, CONVDP 15h, OFFSET 0: pixel (x,y) sits at
   y * 400h + x * 20h, low word first. */
static void
w32(uint32_t a, uint32_t v)
{
    w16(a, LO(v));
    w16(a + 0x10, HI(v));
}

static uint32_t
r32(uint32_t a)
{
    return r16(a) | ((uint32_t) r16(a + 0x10) << 16);
}

#define PIX32(x, y) ((uint32_t) (y) * 0x400 + (uint32_t) (x) * 0x20)

static void
setup32(void)
{
    BREG(1) = 0x400;
    BREG(3) = 0x400;
    BREG(4) = 0;
    io(TMS34010_CONVSP, 0x15);
    io(TMS34010_CONVDP, 0x15);
    io(TMS34010_PSIZE, 0x20);
}

static void
run_psize32_rows(void)
{
    group("PSIZE 20h (modeled)");

    row(NULL, "CVXYL X=1 at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, RR(0xe800, 0, 1));
    setup32();
    AREG(0) = 0x00000001;
    step();
    CHK_A(1, 0x20);

    row(NULL, "CVXYL (3,2) at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, RR(0xe800, 0, 1));
    setup32();
    AREG(0) = 0x00020003;
    step();
    CHK_A(1, 0x860);

    row(NULL, "FILL XY 2x2 at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, 0x0fe0);
    setup32();
    BREG(2) = 0x00010001;
    BREG(7) = 0x00020002;
    BREG(9) = 0x12345678;
    run_to(CODE + 0x10);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            uint32_t e = ((x >= 1) && (x <= 2) && (y >= 1) && (y <= 2)) ? 0x12345678 : 0;

            if (r32(PIX32(x, y)) != e)
                fail("pixel (%d,%d) = %08X, expected %08X", x, y, r32(PIX32(x, y)), e);
        }
    CHK_B(2, 0x00030001);

    row(NULL, "FILL L 3 pixels at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, 0x0fc0);
    setup32();
    BREG(2) = 0x10000;
    BREG(7) = 0x00010003;
    BREG(9) = 0xcafef00d;
    run_to(CODE + 0x10);
    chk("pixel 0", r32(0x10000), 0xcafef00d);
    chk("pixel 1", r32(0x10020), 0xcafef00d);
    chk("pixel 2", r32(0x10040), 0xcafef00d);
    chk("pixel 3", r32(0x10060), 0);

    row(NULL, "FILL XY XOR + T at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, 0x0fe0);
    setup32();
    w32(PIX32(0, 1), 0x0f0f0f0f);
    BREG(2) = 0x00010000;
    BREG(7) = 0x00010002;
    BREG(9) = 0x0f0f0f0f;
    io(TMS34010_CONTROL, 0x2820);
    run_to(CODE + 0x10);
    chk("pixel (0,1), result 0 is transparent", r32(PIX32(0, 1)), 0x0f0f0f0f);
    chk("pixel (1,1)", r32(PIX32(1, 1)), 0x0f0f0f0f);

    row(NULL, "PIXBLT B,XY at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, 0x0fa0);
    setup32();
    w16(0x200010, 0x0005);
    BREG(0) = 0x200010;
    BREG(1) = 0x10;
    BREG(2) = 0x00010002;
    BREG(7) = 0x00010004;
    BREG(8) = 0x11111111;
    BREG(9) = 0xaabbccdd;
    run_to(CODE + 0x10);
    chk("pixel (2,1)", r32(PIX32(2, 1)), 0xaabbccdd);
    chk("pixel (3,1)", r32(PIX32(3, 1)), 0x11111111);
    chk("pixel (4,1)", r32(PIX32(4, 1)), 0xaabbccdd);
    chk("pixel (5,1)", r32(PIX32(5, 1)), 0x11111111);
    chk("pixel (6,1)", r32(PIX32(6, 1)), 0);

    row(NULL, "PIXBLT L,XY at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, 0x0f20);
    setup32();
    w32(0x200000, 0x01020304);
    w32(0x200020, 0x05060708);
    BREG(0) = 0x200000;
    BREG(1) = 0x80;
    BREG(2) = 0x00030001;
    BREG(7) = 0x00010002;
    run_to(CODE + 0x10);
    chk("pixel (1,3)", r32(PIX32(1, 3)), 0x01020304);
    chk("pixel (2,3)", r32(PIX32(2, 3)), 0x05060708);
    chk("pixel (3,3)", r32(PIX32(3, 3)), 0);

    /* PBH copies right to left, so an overlapping move one pixel right
       keeps every source pixel (p. 6-12..6-13 / PDF 105-106). */
    row(NULL, "PIXBLT XY,XY PBH at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, 0x0f60);
    setup32();
    w32(PIX32(0, 4), 0xa0a0a0a0);
    w32(PIX32(1, 4), 0xb1b1b1b1);
    w32(PIX32(2, 4), 0xc2c2c2c2);
    BREG(0) = 0x00040000;
    BREG(2) = 0x00040001;
    BREG(7) = 0x00010003;
    io(TMS34010_CONTROL, 0x0100);
    run_to(CODE + 0x10);
    chk("pixel (1,4)", r32(PIX32(1, 4)), 0xa0a0a0a0);
    chk("pixel (2,4)", r32(PIX32(2, 4)), 0xb1b1b1b1);
    chk("pixel (3,4)", r32(PIX32(3, 4)), 0xc2c2c2c2);

    row(NULL, "PIXT A0,*A1.XY PMASK at 32 bpp", "34020 UG p. 4-77 / PDF 170");
    code(1, RR(0xf000, 0, 1));
    setup32();
    w32(PIX32(2, 1), 0xffffffff);
    io(TMS34010_PMASK, 0x00ff);
    AREG(0) = 0x12345678;
    AREG(1) = 0x00010002;
    step();
    chk("pixel (2,1)", r32(PIX32(2, 1)), 0x12ff56ff);
    chk("pixel (1,1)", r32(PIX32(1, 1)), 0);
}

int
main(void)
{
    int gate;
    int boot;
    const char *log = getenv("TMS34010_TEST_OPLOG");

    mem = calloc(1, KAT_BYTES);
    if (log)
        oplog = fopen(log, "w");

    run_alu_rows();
    run_control_rows();
    run_move_rows();
    run_gfx_rows();
    run_psize32_rows();
    run_matrix();
    run_window_rows();
    run_io_rows();
    run_video_rows();
    run_sync_rows();
    if (cur_text)
        row_end();

    printf("\n%-34s %6s %6s\n", "group", "rows", "fail");
    for (int i = 0; i < ngroups; i++)
        printf("%-34s %6d %6d\n", group_names[i], group_rows[i], group_fail[i]);
    printf("%-34s %6d %6d\n", "total", rows_total, rows_failed);
    printf("pixel matrix rows: %d\n", matrix_rows);

    gate = coverage_gate();
    boot = boot_test();
    printf("boot test: %s\n", (boot < 0) ? "SKIP" : (boot ? "PASS" : "FAIL"));
    if (oplog)
        fclose(oplog);

    printf("RESULT: %s (%d rows, %d failed, coverage %s, boot %s)\n", (!rows_failed && gate && boot) ? "PASS" : "FAIL", rows_total,
           rows_failed, gate ? "complete" : "incomplete", (boot < 0) ? "skipped" : (boot ? "passed" : "failed"));
    return (!rows_failed && gate && boot) ? 0 : 1;
}
