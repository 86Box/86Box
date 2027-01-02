/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Operand bytes a timing model prices by their value.
 *
 *          A block rewritten again and again (CODEBLOCK_NO_IMMEDIATES)
 *          reads its displacements and immediates from RAM as it runs and
 *          does not count them as code, so a rewrite of one keeps the
 *          compiled block -- and the charge the timing model gave it from
 *          the bytes it was compiled from. The AMD-K5 prices memory
 *          accesses by their address (one tells two apart by displacement)
 *          and the stack by ADD/SUB SP,imm and RET imm16, so on the K5 those
 *          bytes must stay code: their rewrite compiles the block again.
 *
 *          The first half asks the timing models which fetchdat bytes they
 *          priced. The second compiles A1 (MOV EAX,moffs) from
 *          codegen_ops_mov.c into a rewritten-again block after the model
 *          has seen it, the way the recompiler does, and records which
 *          bytes it marks as code: the moffs on the K5, nothing on the 486.
 *          The emitted uops must be the same for both.
 *
 *          The recompiler hands the model three bytes of fetchdat (two after
 *          0F), and the K5 reads a displacement, moffs or immediate reaching
 *          past them from the code. The third half charges runs of such
 *          instructions with fetchdat as codegen.c fills it and with all
 *          four bytes: the charges must agree. Per form, the code bytes the
 *          model reads are exactly the priced ones past what fetchdat
 *          holds. A NO_IMMEDIATES block marks
 *          the priced bytes past fetchdat's four as code, on the block's
 *          page and across into the next.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include "codegen_ops_mov.c"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codegen_reg.h"

/* What the handler and the IR helpers reach outside codegen_ops_mov.c. */
cpu_state_t    cpu_state;
x86seg        *op_ea_seg;
uint16_t       cpu_cur_status;
int            codegen_block_cycles;
int            codegen_page2_walked;
int            codegen_fetch_walk_off;
uint32_t       pccache;
uint8_t       *pccache2;
uint64_t       dirty_ir_regs[2];
uint64_t       ireg_permanent_mask[2];
uint64_t       reg_touched[(IREG_COUNT + 63) / 64];
uint8_t        reg_last_version[IREG_COUNT];
reg_version_t  reg_version[IREG_COUNT][256];
uint16_t       reg_dead_list;
ir_reg_t       invalid_ir_reg;
uint8_t        codegen_op_priced;
uint32_t       codegen_op_priced_pc;
int            codegen_flat_ds;
int            codegen_flat_es;
int            codegen_flat_ss;
int            codegen_wide_ds;
int            codegen_wide_ss;
int            codegen_v86_64k;
uint8_t        codegen_fpu_tag_empty;
uint8_t        codegen_fpu_tag_valid;
void          *codegen_gpf_rout;
void          *codegen_ss_rout;
int            cpu_block_end;
unsigned int   cpu_bus_timestamp_users;
int            max_version_refcount;
int            codegen_reg_in_place;
int            mem_a20_reset_line;
int            mem_a20_reset_line_fetch;
int            timing_rr, timing_mr, timing_rm, timing_mm, timing_bnt, timing_int, timing_lock;

/* The 486 model reads the CPU type at block start; drive it as a 486. */
static CPU     harness_cpu = { .cpu_type = CPU_i486DX };
CPU           *cpu_s       = &harness_cpu;

int
cpu_has_feature(int feature)
{
    (void) feature;
    return 0;
}

int
codegen_addr_bound(ir_data_t *ir, int addr_reg, uint32_t *bound, int *is_const)
{
    (void) ir;
    (void) addr_reg;
    *bound    = 0;
    *is_const = 0;
    return 0;
}

int
codegen_exit_cycles(int held)
{
    (void) held;
    return 0;
}

void
codegen_record_exit(int pos, int held)
{
    (void) pos;
    (void) held;
}

uint8_t
readmembl_nh(uint32_t addr)
{
    (void) addr;
    return 0;
}

uint16_t
readmemwl_nh(uint32_t addr)
{
    (void) addr;
    return 0;
}

uint32_t
readmemll_nh(uint32_t addr)
{
    (void) addr;
    return 0;
}

/* The page-crossing loads: never reached, the instruction sits mid-page. */
void
LOAD_IMMEDIATE_FROM_RAM_16_unaligned(codeblock_t *block, ir_data_t *ir, int dest_reg, uint32_t addr)
{
    (void) block;
    (void) ir;
    (void) dest_reg;
    (void) addr;
    abort();
}

void
LOAD_IMMEDIATE_FROM_RAM_32_unaligned(codeblock_t *block, ir_data_t *ir, int dest_reg, uint32_t addr)
{
    (void) block;
    (void) ir;
    (void) dest_reg;
    (void) addr;
    abort();
}

int
reg_is_native_size(ir_reg_t ir_reg)
{
    (void) ir_reg;
    return 1;
}

void
codegen_check_seg_read(codeblock_t *block, ir_data_t *ir, x86seg *seg)
{
    (void) block;
    (void) ir;
    (void) seg;
}

void
codegen_fetch_walk(uint32_t addr)
{
    (void) addr;
}

uint8_t *
getpccache(uint32_t a)
{
    (void) a;
    return NULL;
}

/* What the rest of codegen_ops_mov.c reaches in a Release or Debug build.
   Of its handlers only ropMOV_EAX_abs runs, so none of this is touched; it
   is defined so that the link does not depend on the linker dropping the
   others. */
int      op_ssegs;
int      codegen_flags_changed;
int      codegen_mov_ss_pair_valid;
uint32_t codegen_mov_ss_pair_pc;

void
codegen_accumulate_flush(ir_data_t *ir)
{
    (void) ir;
    abort();
}

void
codegen_check_seg_write(codeblock_t *block, ir_data_t *ir, x86seg *seg)
{
    (void) block;
    (void) ir;
    (void) seg;
    abort();
}

x86seg *
codegen_generate_ea(ir_data_t *ir, x86seg *seg, uint32_t fetchdat, int ssegs, uint32_t *op_pc, uint32_t op_32, int stack_offset)
{
    (void) ir;
    (void) seg;
    (void) fetchdat;
    (void) ssegs;
    (void) op_pc;
    (void) op_32;
    (void) stack_offset;
    abort();
}

int
codegen_instruction_room(void)
{
    abort();
}

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

/* The bytes marked as code, as codegen_block.c would fold them into the
   block's page masks. */
static uint32_t marked_start[16];
static int      marked_len[16];
static int      nr_marked;

void
codegen_mark_code_present_multibyte(codeblock_t *block, uint32_t start_pc, int len)
{
    (void) block;
    if (nr_marked < 16) {
        marked_start[nr_marked] = start_pc;
        marked_len[nr_marked]   = len;
    }
    nr_marked++;
}

extern void codegen_timing_k5_block_start(void);
extern void codegen_timing_k5_start(void);
extern void codegen_timing_k5_prefix(uint8_t prefix, uint32_t fetchdat);
extern void codegen_timing_k5_opcode(uint8_t opcode, uint32_t fetchdat, int op_32, uint32_t op_pc);
extern void codegen_timing_k5_predictor_reset(void);

#define BLOCK_PC 0x1000

static uint8_t image[0x2000];

static uint32_t
read32(uint32_t addr)
{
    return image[addr] | ((uint32_t) image[addr + 1] << 8) | ((uint32_t) image[addr + 2] << 16) | ((uint32_t) image[addr + 3] << 24);
}

/* The K5 model reads an operand byte past fetchdat's bytes from the code, as
   it does in the emulator: here from the image (cs is 0). The addresses are
   kept for the check of which bytes it reads. */
static uint32_t peeked[16];
static int      nr_peeked;

uint8_t
codegen_peekb(uint32_t addr)
{
    if (nr_peeked < 16)
        peeked[nr_peeked] = addr;
    nr_peeked++;
    return (addr < sizeof(image)) ? image[addr] : 0;
}

typedef struct {
    const char *name;
    uint8_t     prefix; /* 0, 0x0f or an x87 escape */
    uint8_t     opcode;
    uint8_t     operand[4]; /* fetchdat */
    int         op_32;
    uint8_t     k5; /* the bytes the K5 prices */
} form_t;

/* Real mode, 16-bit operands and addresses unless op_32 says otherwise. */
static const form_t forms[] = {
    { "FISTP m32 [4f90]",        0xdb, 0xdb, { 0x1e, 0x90, 0x4f, 0x66 }, 0x000, 0x6 },
    { "MOV EAX,[4f68] (66 a1)",  0,    0xa1, { 0x68, 0x4f, 0x90, 0x90 }, 0x100, 0x3 },
    { "MOV EBX,[51a4] (66 8b)",  0,    0x8b, { 0x1e, 0xa4, 0x51, 0x90 }, 0x100, 0x6 },
    { "MOV AX,[BX+12]",          0,    0x8b, { 0x47, 0x12, 0x90, 0x90 }, 0x000, 0x2 },
    { "MOV EAX,[ESI+12345678]",  0,    0x8b, { 0x86, 0x78, 0x56, 0x34 }, 0x300, 0x1e },
    { "MOV EAX,[ESP+EBX*4+8]",   0,    0x8b, { 0x44, 0x9c, 0x08, 0x90 }, 0x300, 0x4 },
    { "MOV EAX,[12345678] (a1)", 0,    0xa1, { 0x78, 0x56, 0x34, 0x12 }, 0x300, 0xf },
    { "ADD SP,8 (83 c4)",        0,    0x83, { 0xc4, 0x08, 0x90, 0x90 }, 0x000, 0x2 },
    { "SUB ESP,100 (81 ec)",     0,    0x81, { 0xec, 0x00, 0x01, 0x00 }, 0x300, 0x1e },
    { "MOV EAX,[ESI+EBX+12345678]", 0, 0x8b, { 0x84, 0x1e, 0x78, 0x56 }, 0x300, 0x3c },
    { "RET 8 (c2)",              0,    0xc2, { 0x08, 0x00, 0x90, 0x90 }, 0x000, 0x3 },
    { "MOV AX,1234 (b8)",        0,    0xb8, { 0x34, 0x12, 0x90, 0x90 }, 0x000, 0x0 },
    { "ADD AX,BX (01 d8)",       0,    0x01, { 0xd8, 0x90, 0x90, 0x90 }, 0x000, 0x0 },
    { "ADD BX,8 (83 c3)",        0,    0x83, { 0xc3, 0x08, 0x90, 0x90 }, 0x000, 0x0 },
};

static const struct {
    const char       *name;
    codegen_timing_t *timing;
    int               k5;
} models[] = {
    { "AMD-K5",  &codegen_timing_k5,      1 },
    { "486",     &codegen_timing_486,     0 },
    { "Pentium", &codegen_timing_pentium, 0 },
};

/* The bytes the model reported for one instruction, as codegen.c takes them. */
static uint8_t
priced(const codegen_timing_t *t, const form_t *f)
{
    uint32_t fetchdat = f->operand[0] | ((uint32_t) f->operand[1] << 8) | ((uint32_t) f->operand[2] << 16) | ((uint32_t) f->operand[3] << 24);
    /* fetchdat's first byte: the ModR/M after an escape, the byte at op_pc
       otherwise. The K5 reads the bytes past fetchdat from here. */
    uint32_t at = ((f->prefix >= 0xd8) && (f->prefix <= 0xdf)) ? BLOCK_PC : (BLOCK_PC + 1);

    memset(&image[BLOCK_PC - 8], 0, 24);
    memcpy(&image[at], f->operand, 4);

    t->block_start();
    t->start();
    if (f->prefix)
        t->prefix(f->prefix, fetchdat);
    codegen_timing_priced = 0;
    t->opcode(f->opcode, fetchdat, f->op_32, BLOCK_PC + 1);
    t->block_end();
    return codegen_timing_priced;
}

static ir_data_t   ir;
static codeblock_t block;

/* Compile 66 A1 68 4F at BLOCK_PC into a block that reads its immediates
   from RAM, after the model has seen it. Returns how many marked byte runs
   cover the moffs, and leaves the uops in ir. */
static int
compile_a1(const codegen_timing_t *t)
{
    const uint32_t op_pc = BLOCK_PC + 2;
    int            cover = 0;

    image[BLOCK_PC]     = 0x66;
    image[BLOCK_PC + 1] = 0xa1;
    image[BLOCK_PC + 2] = 0x68;
    image[BLOCK_PC + 3] = 0x4f;
    pccache  = BLOCK_PC >> 12;
    pccache2 = image;

    memset(&ir, 0, sizeof(ir));
    memset(&block, 0, sizeof(block));
    memset(reg_last_version, 0, sizeof(reg_last_version));
    memset(reg_version, 0, sizeof(reg_version));
    memset(reg_touched, 0, sizeof(reg_touched));
    memset(dirty_ir_regs, 0, sizeof(dirty_ir_regs));
    reg_dead_list = 0;
    block.pc    = BLOCK_PC;
    block.flags = CODEBLOCK_BYTE_MASK | CODEBLOCK_NO_IMMEDIATES;
    nr_marked   = 0;
    op_ea_seg   = &cpu_state.seg_ds;

    t->block_start();
    t->start();
    t->prefix(0x66, read32(op_pc - 1));
    /* As codegen.c: cleared, the hook, then the copy the helpers read. */
    codegen_timing_priced = 0;
    t->opcode(0xa1, read32(op_pc), 0x100, op_pc);
    codegen_op_priced    = codegen_timing_priced;
    codegen_op_priced_pc = op_pc;
    t->block_end();

    ropMOV_EAX_abs(&block, &ir, 0xa1, read32(op_pc), 0x100, op_pc);

    for (int c = 0; (c < nr_marked) && (c < 16); c++) {
        if ((marked_start[c] <= op_pc) && ((marked_start[c] + marked_len[c]) >= (op_pc + 2)))
            cover++;
    }
    return cover;
}

/* One instruction: its prefixes (an escape included), then the opcode. */
typedef struct {
    int     nr_prefixes;
    uint8_t byte[12];
    int     len;
    int     x87;
} insn_t;

/* Charge a run of instructions laid from `base` through the K5, in a 16-bit
   real-mode segment, fetchdat as the headless instruments hand it (four
   bytes) or as codegen.c does (three, two after 0F). */
static int
charge_k5(const insn_t *s, int n, uint32_t base, int as_codegen)
{
    uint32_t addr = base;

    memset(image, 0x90, sizeof(image));
    for (int i = 0; i < n; i++) {
        memcpy(&image[addr], s[i].byte, s[i].len);
        addr += s[i].len;
    }

    codegen_block_cycles = 0;
    codegen_timing_k5_predictor_reset();
    codegen_timing_k5.block_start();
    addr = base;
    for (int i = 0; i < n; i++) {
        const uint32_t at    = addr + s[i].nr_prefixes;
        int            op_32 = 0;
        uint32_t       fetchdat;

        codegen_timing_k5.start();
        for (int p = 0; p < s[i].nr_prefixes; p++) {
            if (s[i].byte[p] == 0x66)
                op_32 ^= 0x100;
            if (s[i].byte[p] == 0x67)
                op_32 ^= 0x200;
            codegen_timing_k5.prefix(s[i].byte[p], read32(addr + p + 1));
        }
        fetchdat = read32(at + (s[i].x87 ? 0 : 1));
        if (as_codegen)
            fetchdat &= (s[i].nr_prefixes && (s[i].byte[s[i].nr_prefixes - 1] == 0x0f)) ? 0xffff : 0xffffff;
        codegen_timing_k5.opcode(image[at], fetchdat, op_32, at + 1);
        addr += s[i].len;
    }
    codegen_timing_k5.block_end();
    return codegen_block_cycles;
}

/* Twelve copies of an FPU load, a store to [ESI+EBX+hi00h] and a load of
   [ESI+EBX+2000h]: hi = 20h is the same dword and 21h another. The byte that
   tells them apart is the fourth after the ModR/M, past what codegen.c hands
   over. */
static int
run_pair(const char *name, int which, uint8_t hi, uint32_t base, int *full_out)
{
    insn_t s[40];
    int    n = 0;
    int    full;
    int    cg;

    /* FLD m32; FSTP m80 (which 0) or FISTP m32 (1); MOV EAX */
    for (int k = 0; k < 12; k++) {
        s[n++] = (insn_t) { 1, { 0xd9, 0x06, 0x00, 0x30 }, 4, 1 };
        s[n++] = (insn_t) { 2, { 0x67, 0xdb, which ? 0x9c : 0xbc, 0x1e, 0x00, hi, 0x00, 0x00 }, 8, 1 };
        s[n++] = (insn_t) { 2, { 0x66, 0x67, 0x8b, 0x84, 0x1e, 0x00, 0x20, 0x00, 0x00 }, 9, 0 };
    }
    full = charge_k5(s, n, base, 0);
    cg   = charge_k5(s, n, base, 1);
    printf("%-46s hi=%02x: all four bytes %4i, as codegen.c hands them %4i%s\n", name, hi, full, cg,
           (full == cg) ? "" : "   MISMATCH");
    *full_out = full;
    return full != cg;
}

/* A NO_IMMEDIATES block reading a SIB disp32 (fetchdat bytes 2-5) from RAM.
   Returns 1 when the bytes the K5 priced are marked as code. */
static int
mark_disp32(uint32_t fetch_pc, uint8_t priced_bits)
{
    int cover = 0;

    memset(&block, 0, sizeof(block));
    block.pc             = BLOCK_PC;
    block.flags          = CODEBLOCK_NO_IMMEDIATES;
    nr_marked            = 0;
    codegen_op_priced    = priced_bits;
    codegen_op_priced_pc = fetch_pc;
    /* The page-crossing load marks its bytes whatever was priced, and its
       walk is the recompiler's own; not what is checked here */
    codegen_page2_walked = 1;
    (void) immediate_off_first_page(&block, fetch_pc + 2, 4);
    codegen_page2_walked = 0;
    for (int c = 0; (c < nr_marked) && (c < 16); c++) {
        if ((marked_start[c] <= (fetch_pc + 2)) && ((marked_start[c] + marked_len[c]) >= (fetch_pc + 6)))
            cover = 1;
    }
    codegen_op_priced = 0;
    return cover;
}

/* Which code bytes the K5 reads for one instruction laid at BLOCK_PC, fed as
   codegen.c feeds it, against the operand bytes it should read: those it
   prices past fetchdat's three bytes (two after 0F; from the ModR/M after an
   escape). first is counted from the instruction's first byte. */
typedef struct {
    const char *name;
    int         nr_prefixes;
    uint8_t     byte[13];
    int         len;
    uint8_t     priced;
    int         first;
    int         count;
} peek_form_t;

static const peek_form_t peek_forms[] = {
    { "MOV EAX,[ESI+EBX+d32]",       2, { 0x66, 0x67, 0x8b, 0x84, 0x1e, 0x11, 0x22, 0x33, 0x44 }, 9, 0x3c, 6, 3 },
    { "MOV EAX,[ESI+d32]",           2, { 0x66, 0x67, 0x8b, 0x86, 0x11, 0x22, 0x33, 0x44 }, 8, 0x1e, 6, 2 },
    { "MOV EAX,[d32]",               2, { 0x66, 0x67, 0x8b, 0x05, 0x11, 0x22, 0x33, 0x44 }, 8, 0x1e, 6, 2 },
    { "MOV EAX,[d32] by SIB",        2, { 0x66, 0x67, 0x8b, 0x04, 0x25, 0x11, 0x22, 0x33, 0x44 }, 9, 0x3c, 6, 3 },
    { "MOV EAX,[ESI+EBX+d8]",        2, { 0x66, 0x67, 0x8b, 0x44, 0x1e, 0x11 }, 6, 0x04, 0, 0 },
    { "MOVZX (0F) [ESI+EBX+d32]",    3, { 0x66, 0x67, 0x0f, 0xb6, 0x84, 0x1e, 0x11, 0x22, 0x33, 0x44 }, 10, 0x3c, 6, 4 },
    { "MOVZX (0F) [ESI+d32]",        3, { 0x66, 0x67, 0x0f, 0xb6, 0x86, 0x11, 0x22, 0x33, 0x44 }, 9, 0x1e, 6, 3 },
    { "MOVZX (0F) [ESI+EBX+d8]",     3, { 0x66, 0x67, 0x0f, 0xb6, 0x44, 0x1e, 0x11 }, 7, 0x04, 6, 1 },
    { "MOVZX (0F) [BP+d16]",         1, { 0x0f, 0xb6, 0x86, 0x11, 0x22 }, 5, 0x06, 4, 1 },
    { "FISTP m32 [ESI+EBX+d32]",     2, { 0x67, 0xdb, 0x9c, 0x1e, 0x11, 0x22, 0x33, 0x44 }, 8, 0x3c, 5, 3 },
    { "FLD m64 [ESI+d32]",           2, { 0x67, 0xdd, 0x86, 0x11, 0x22, 0x33, 0x44 }, 7, 0x1e, 5, 2 },
    { "FLD m32 [d16]",               1, { 0xd9, 0x06, 0x11, 0x22 }, 4, 0x06, 0, 0 },
    { "MOV AX,[moffs32]",            1, { 0x67, 0xa1, 0x11, 0x22, 0x33, 0x44 }, 6, 0x0f, 5, 1 },
    { "MOV [moffs16],AX",            0, { 0xa3, 0x11, 0x22 }, 3, 0x03, 0, 0 },
    { "SUB ESP,imm32",               1, { 0x66, 0x81, 0xec, 0x11, 0x22, 0x33, 0x44 }, 7, 0x1e, 5, 2 },
    { "ADD ESP,imm32",               1, { 0x66, 0x81, 0xc4, 0x11, 0x22, 0x33, 0x44 }, 7, 0x1e, 5, 2 },
    { "ADD EBX,imm32",               1, { 0x66, 0x81, 0xc3, 0x11, 0x22, 0x33, 0x44 }, 7, 0x00, 0, 0 },
    { "OR ESP,imm32",                1, { 0x66, 0x81, 0xcc, 0x11, 0x22, 0x33, 0x44 }, 7, 0x00, 0, 0 },
    { "MOV dword [SI+d16],imm32",    1, { 0x66, 0xc7, 0x84, 0x1e, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 }, 10, 0x06, 0, 0 },
    { "MOV dword [ESI+EBX+d32],imm32", 2, { 0x66, 0x67, 0xc7, 0x84, 0x1e, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 }, 13, 0x3c, 6, 3 },
    { "RET 8",                       0, { 0xc2, 0x08, 0x00 }, 3, 0x03, 0, 0 },
};

static int
check_peeks(const peek_form_t *f)
{
    const uint32_t at    = BLOCK_PC + f->nr_prefixes;
    int            op_32 = 0;
    int            esc   = 0;
    int            is_0f = 0;
    int            bad;
    uint32_t       fetchdat;

    memset(image, 0x90, sizeof(image));
    memcpy(&image[BLOCK_PC], f->byte, f->len);
    for (int p = 0; p < f->nr_prefixes; p++) {
        if (f->byte[p] == 0x66)
            op_32 ^= 0x100;
        if (f->byte[p] == 0x67)
            op_32 ^= 0x200;
        esc   = (f->byte[p] >= 0xd8) && (f->byte[p] <= 0xdf);
        is_0f = (f->byte[p] == 0x0f);
    }
    codegen_timing_k5_predictor_reset();
    codegen_timing_k5.block_start();
    codegen_timing_k5.start();
    for (int p = 0; p < f->nr_prefixes; p++)
        codegen_timing_k5.prefix(f->byte[p], read32(BLOCK_PC + p + 1));
    fetchdat = read32(at + (esc ? 0 : 1)) & (is_0f ? 0xffff : 0xffffff);
    nr_peeked = 0;
    codegen_timing_k5.opcode(image[at], fetchdat, op_32, at + 1);
    codegen_timing_k5.block_end();

    bad = (codegen_timing_priced != f->priced) || (nr_peeked != f->count);
    printf("%-32s priced %02x, reads", f->name, codegen_timing_priced);
    for (int c = 0; (c < nr_peeked) && (c < 16); c++) {
        printf(" +%u", peeked[c] - BLOCK_PC);
        if ((peeked[c] - BLOCK_PC) != (uint32_t) (f->first + c))
            bad = 1;
    }
    if (!nr_peeked)
        printf(" nothing");
    printf("%s\n", bad ? "   MISMATCH" : "");
    return bad;
}

int
main(void)
{
    int failed = 0;

    printf("%-26s", "form");
    for (size_t m = 0; m < sizeof(models) / sizeof(models[0]); m++)
        printf(" %8s", models[m].name);
    printf("   want(K5)\n");
    for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); i++) {
        int bad = 0;

        printf("%-26s", forms[i].name);
        for (size_t m = 0; m < sizeof(models) / sizeof(models[0]); m++) {
            const uint8_t got  = priced(models[m].timing, &forms[i]);
            const uint8_t want = models[m].k5 ? forms[i].k5 : 0;

            printf(" %8x", got);
            if (got != want)
                bad = 1;
        }
        printf("   %x%s\n", forms[i].k5, bad ? "   MISMATCH" : "");
        failed += bad;
    }

    {
        int            cover_k5, cover_486, wr_k5;
        static uop_t   uops_k5[UOP_NR_MAX];

        cover_k5 = compile_a1(&codegen_timing_k5);
        wr_k5    = ir.wr_pos;
        memcpy(uops_k5, ir.uops, sizeof(uops_k5));
        cover_486 = compile_a1(&codegen_timing_486);

        printf("66 a1 68 4f, NO_IMMEDIATES block: moffs marked as code -- K5 %s, 486 %s; %i uops, %s\n",
               cover_k5 ? "yes" : "no", cover_486 ? "yes" : "no", wr_k5,
               ((wr_k5 == ir.wr_pos) && !memcmp(uops_k5, ir.uops, sizeof(uops_k5))) ? "identical" : "DIFFER");
        if (!cover_k5 || cover_486)
            failed++;
        if (!wr_k5 || (wr_k5 != ir.wr_pos) || memcmp(uops_k5, ir.uops, sizeof(uops_k5)))
            failed++;
    }

    {
        static const char *const names[] = {
            "FLD; FSTP m80 [ESI+EBX+hi00h]; MOV",
            "FLD; FISTP m32 [ESI+EBX+hi00h]; MOV",
        };
        int full20;
        int full21;

        for (int w = 0; w < 2; w++) {
            failed += run_pair(names[w], w, 0x20, BLOCK_PC, &full20);
            failed += run_pair(names[w], w, 0x21, BLOCK_PC, &full21);
            /* The ftol pair reads the stored dword or another one */
            if ((w == 1) && (full20 == full21)) {
                printf("  hi=20 and hi=21 charged alike: MISMATCH\n");
                failed++;
            }
        }
        /* The same run with the operand bytes crossing a page: the first
           FISTP's displacement straddles BLOCK_PC (a 4 KB boundary), its
           byte hi the last of the page */
        failed += run_pair("FISTP pair, displacement across a page", 1, 0x21, BLOCK_PC - 10, &full21);
    }

    for (size_t i = 0; i < sizeof(peek_forms) / sizeof(peek_forms[0]); i++)
        failed += check_peeks(&peek_forms[i]);

    {
        /* SIB disp32 priced as fetchdat bytes 2-5: marked on the block's page
           and when it runs into the next one */
        const int mid   = mark_disp32(BLOCK_PC + 0x100, 0x3c);
        const int high  = mark_disp32(BLOCK_PC + 0x100, 0x30);
        const int cross = mark_disp32(BLOCK_PC + 0xffc, 0x3c);
        const int none  = mark_disp32(BLOCK_PC + 0x100, 0x00);

        printf("NO_IMMEDIATES SIB disp32 marked as code: bytes 2-5 %s, bytes 4-5 only %s, across the page %s, unpriced %s\n",
               mid ? "yes" : "no", high ? "yes" : "no", cross ? "yes" : "no", none ? "yes" : "no");
        if (!mid || !high || !cross || none)
            failed++;
    }

    printf("%s\n", failed ? "FAIL" : "PASS -- the K5's priced operand bytes stay code; no other model's do.");
    return failed ? 1 : 0;
}
