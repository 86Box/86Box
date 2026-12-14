/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- against the six disks that ran on
 *          physical AMD-K5 hardware.
 *
 *          This test covers what the other K5 tests cannot reach. The
 *          throughput test scores the model against the
 *          InstLatx64 dumps, which hold register forms only and no
 *          microcoded instruction at all; the table 2-2 and branch tests
 *          score it against what AMD printed. The forms a model built from
 *          the tables is furthest wrong on -- the string operations, the
 *          segment and stack microcode, ENTER -- appear in none of those
 *          sources.
 *          They were measured directly on 2026-08-30, and this test
 *          is how that measurement reaches the model.
 *
 *          Every silicon figure this test scores against was measured by
 *          onethirdxcubed, who ran all six disks on their AMD-K5 PR133.
 *
 *          The method is the disk harness's own, run against the model
 *          instead of against silicon. Each row assembles its group into a
 *          buffer twice, at 8 copies and at 72, charges both through the
 *          model, and reports the difference over 64. The disk did that so
 *          that its RDTSC bracket, its call and its register set-up would
 *          cancel exactly rather than be estimated; here it cancels the
 *          block's start-up ramp for the same reason and by the same
 *          arithmetic. Nothing else about the group changes between the two
 *          legs.
 *
 *          Every expected figure comes from k5_silicon_forms.h, which is
 *          generated from the result files in src/cpu/tests/k5/silicon and
 *          recomputes each one from that row's own raw counts. The byte
 *          sequences below are the disks' own templates (disks 1 and 4),
 *          which are real 16-bit source assembled by nasm; a
 *          group here that does not encode what that source assembles is
 *          scoring the model against a measurement of something else. Disk
 *          5's encoders are in k5_silicon_disk5.c, and the vocabulary both
 *          files build groups out of is in k5_silicon_groups.h.
 *
 *          Runs headless. No VM, no hardware.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"
#include "codegen_timing_k5_defs.h"

int codegen_block_cycles = 0;

/* The mode the model selects its protected-mode templates on. cpu.c is not
   linked into these tests, so the emulator's own definition is not there to
   read and this stands in for it. Real mode unless a row sets it. */
uint16_t cpu_cur_status = 0;

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

extern void codegen_timing_k5_block_start(void);
extern void codegen_timing_k5_block_end(void);
extern void codegen_timing_k5_start(void);
extern void codegen_timing_k5_prefix(uint8_t prefix, uint32_t fetchdat);
extern void codegen_timing_k5_opcode(uint8_t opcode, uint32_t fetchdat, int op_32, uint32_t op_pc);
extern void codegen_timing_k5_branch_outcome(int taken);
extern void codegen_timing_k5_predictor_reset(void);

/* Zero times an SSA/5 (CPUID model 0), one a 5k86 (models 1, 2 and 3). The
   two generations are not one part -- the dumps split FMUL two to one -- so
   every instrument here says which one it is measuring. */
extern int k5_model_1_2;

extern int k5_undocumented_charges;
extern int k5_silicon_charges;
extern int k5_station_overflows;

/* ------------------------------------------------------------------ */
/* The expected values                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    /* The instruction column of the result file, stripped. The join to the
       encoder table below is a string compare, and a name in one and not the
       other is a hard error rather than a silently unscored row. */
    const char *name;
    /* The row's own parameter column: an ENTER nesting level, a frame size. */
    int         param;
    /* The row's divisor. 4 where the template holds four copies of one
       instruction and the figure is per instruction, 1 where it is a pair or
       a block and the figure is the whole group. */
    int         ins;
    double      silicon;
    /* Non-zero for a row printed and not scored, and why. 1, HARNESS: the
       row measures the harness rather than the part -- ENTER's four levels
       that sit off an otherwise exactly linear ramp are an alignment effect
       of the disk's generated code, and a model that
       reproduced them would be reproducing the instrument. 2, VALUE: the row
       measures an operand-value shortcut -- the exact-square FSQRT, the
       all-ones divide -- that a model with no operand values cannot take,
       on the same footing as the throughput test's operand-value rows.
       3, CACHE: the row stores into a 32-byte line the disk's data cache
       did not hold, and a write miss on the part is an external write per
       4 bytes at retirement; the emulator has no data cache to
       miss in, so the model carries the row's cached twin instead. */
    int         artifact;
    /* The code segment the disk measured the row in. Disk 1 ran in 16-bit
       real mode and disk 3 transliterated the same engine into 32-bit
       protected mode, so operand and address size differ before a single
       prefix byte does -- and several rows exist in one mode and not the
       other. */
    int         mode;
    /* Non-zero for a row replayed as ONE block holding ONE instruction, its
       figure the block's whole cost and its expected value the slope of a
       sweep: REP CMPS ends the emulator's block after every iteration and
       re-enters it, so that is the shape an iteration is charged in.
       The 8-vs-72 difference cannot produce a re-entering loop's cost. */
    int         block;
} k5_silicon_form_t;

#include "k5_silicon_groups.h"
#include "k5_silicon_forms.h"

#define NR_FORMS ((int) (sizeof(silicon_forms) / sizeof(silicon_forms[0])))

/* ------------------------------------------------------------------ */
/* Groups                                                              */
/* ------------------------------------------------------------------ */

void
add_insn(k5_group_t *g, int nr_prefixes, int len, ...)
{
    k5_insn_t *insn;
    va_list    ap;

    if (g->nr_insns == MAX_GROUP_INSNS)
        fatal("add_insn: group is longer than %i instructions\n", MAX_GROUP_INSNS);
    if (len > MAX_INSN_BYTES)
        fatal("add_insn: instruction is longer than %i bytes\n", MAX_INSN_BYTES);

    insn              = &g->insn[g->nr_insns++];
    insn->len         = (uint8_t) len;
    insn->nr_prefixes = (uint8_t) nr_prefixes;
    insn->x87         = 0;

    va_start(ap, len);
    for (int c = 0; c < len; c++)
        insn->byte[c] = (uint8_t) va_arg(ap, int);
    va_end(ap);
}

/* An x87 instruction: the D8..DF escape and then the ModR/M byte and anything
   after it. The escape is the prefix and the ModR/M is what the model is
   handed as an opcode. */
void
add_x87(k5_group_t *g, int len, ...)
{
    k5_insn_t *insn;
    va_list    ap;

    if (g->nr_insns == MAX_GROUP_INSNS)
        fatal("add_x87: group is longer than %i instructions\n", MAX_GROUP_INSNS);
    if (len > MAX_INSN_BYTES)
        fatal("add_x87: instruction is longer than %i bytes\n", MAX_INSN_BYTES);

    insn              = &g->insn[g->nr_insns++];
    insn->len         = (uint8_t) len;
    insn->nr_prefixes = 1;
    insn->x87         = 1;

    va_start(ap, len);
    for (int c = 0; c < len; c++)
        insn->byte[c] = (uint8_t) va_arg(ap, int);
    va_end(ap);
}

/* Operand and address size of the code segment, before any prefix: both 16 in
   a real-mode segment and both 32 in the disk-3 one. 86Box carries operand
   size in 0x100 and address size in 0x200. */
#define MODE_OP_32(mode) ((mode) == MODE_PROT32 ? 0x300 : 0x000)

/* -- section 1, the anchors ---------------------------------------- */

/* Four NOPs. `t_nop`. */
static void
build_nop(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I1(g, 0x90);
}

/* `add eax, esi` four times into the same register. `t_add_lat`. */
static void
build_add_chain(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I66_2(g, 0x01, 0xf0);
}

/* `add eax/ebx/ecx/edx, esi`. `t_add_thr`. */
static void
build_add_indep(k5_group_t *g, int param)
{
    static const uint8_t modrm[4] = { 0xf0, 0xf3, 0xf1, 0xf2 };

    (void) param;
    for (int c = 0; c < 4; c++)
        I66_2(g, 0x01, modrm[c]);
}

/* `mov eax/ebx/ecx/edx, esi`. `t_mov_rr`. */
static void
build_mov_rr(k5_group_t *g, int param)
{
    static const uint8_t modrm[4] = { 0xf0, 0xf3, 0xf1, 0xf2 };

    (void) param;
    for (int c = 0; c < 4; c++)
        I66_2(g, 0x89, modrm[c]);
}

/* `imul eax, esi` four times into the same register. `t_imul_lat`. */
static void
build_imul_chain(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I66_0F_2(g, 0xaf, 0xc6);
}

/* `xchg eax, ebx` four times. `t_xchg`. */
static void
build_xchg(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I66_1(g, 0x93);
}

/* -- section 4, the string operations without REP ------------------ */

static void
build_str4(k5_group_t *g, uint8_t opcode)
{
    for (int c = 0; c < 4; c++)
        I1(g, opcode);
}

static void build_movsb(k5_group_t *g, int p) { (void) p; build_str4(g, 0xa4); }
static void build_stosb(k5_group_t *g, int p) { (void) p; build_str4(g, 0xaa); }
static void build_lodsb(k5_group_t *g, int p) { (void) p; build_str4(g, 0xac); }
static void build_scasb(k5_group_t *g, int p) { (void) p; build_str4(g, 0xae); }
static void build_cmpsb(k5_group_t *g, int p) { (void) p; build_str4(g, 0xa6); }

/* `repe cmpsb`, one instruction, replayed as one block: the shape the
   emulator charges every iteration in. */
static void build_rep_cmpsb(k5_group_t *g, int p) { (void) p; add_insn(g, 1, 2, 0xf3, 0xa6); }

/* `movsd`, which in 16-bit code is A5 behind an operand-size prefix. */
static void
build_movsd(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I66_1(g, 0xa5);
}

/* -- section 5, ENTER, LEAVE and the stack block moves -------------- */

/* `enter 0, lvl` then `leave`. The level is the third immediate byte of the
   ENTER encoding and reaches the model inside fetchdat, which is what lets a
   model give ENTER a shape rather than a constant. `t_enter`. */
static void
build_enter_level(k5_group_t *g, int param)
{
    add_insn(g, 0, 4, 0xc8, 0x00, 0x00, param & 0xff);
    I1(g, 0xc9);
}

/* `enter sz, 0` then `leave`, sz being the frame size in the two immediate
   bytes. Silicon reads the same figure at every size, so this row is the
   control that says the ramp above belongs to the level and not to the
   frame. */
static void
build_enter_size(k5_group_t *g, int param)
{
    add_insn(g, 0, 4, 0xc8, param & 0xff, (param >> 8) & 0xff, 0x00);
    I1(g, 0xc9);
}

/* `push bp` / `mov bp, sp` / `leave`. `t_leave`. */
static void
build_leave(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x55);
    I2(g, 0x89, 0xe5);
    I1(g, 0xc9);
}

/* The same three instructions with `pop bp` where LEAVE was, which is the
   control that isolates LEAVE: everything else in the group is identical.
   `t_leaveb`. */
static void
build_leave_setup(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x55);
    I2(g, 0x89, 0xe5);
    I1(g, 0x5d);
}

/* `push ax` / `pop ax`. `t_pushpop`. */
static void
build_push_pop_r16(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x50);
    I1(g, 0x58);
}

static void
build_pusha(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x60);
    I1(g, 0x61);
}

static void
build_pushad(k5_group_t *g, int param)
{
    (void) param;
    I66_1(g, 0x60);
    I66_1(g, 0x61);
}

/* `pusha` / `add sp, 16`, which prices PUSHA against the pair above. */
static void
build_pusha_only(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x60);
    I3(g, 0x83, 0xc4, 0x10);
}

/* `sub sp, 16` / `popa`. */
static void
build_popa_only(k5_group_t *g, int param)
{
    (void) param;
    I3(g, 0x83, 0xec, 0x10);
    I1(g, 0x61);
}

static void
build_pushf(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x9c);
    I1(g, 0x9d);
}

static void
build_pushfd(k5_group_t *g, int param)
{
    (void) param;
    I66_1(g, 0x9c);
    I66_1(g, 0x9d);
}

/* `push word [GEN + 20]` / `add sp, 2`. FF /6 is the memory push. */
static void
build_push_mem(k5_group_t *g, int param)
{
    (void) param;
    I4(g, 0xff, MEM16(6), DISP16_LO, DISP16_HI);
    I3(g, 0x83, 0xc4, 0x02);
}

/* `sub sp, 2` / `pop word [GEN + 20]`. 8F /0 is the memory pop. */
static void
build_pop_mem(k5_group_t *g, int param)
{
    (void) param;
    I3(g, 0x83, 0xec, 0x02);
    I4(g, 0x8f, MEM16(0), DISP16_LO, DISP16_HI);
}

/* -- section 6, the segment loads ---------------------------------- */

/* `mov es, di` and `mov ds, di`, four copies. 8E /r with the segment in the
   reg field: ES is 0, DS is 3. */
static void
build_mov_seg(k5_group_t *g, uint8_t sreg)
{
    for (int c = 0; c < 4; c++)
        I2(g, 0x8e, (uint8_t) (0xc7 | (sreg << 3)));
}

static void build_mov_es(k5_group_t *g, int p) { (void) p; build_mov_seg(g, 0); }
static void build_mov_ds(k5_group_t *g, int p) { (void) p; build_mov_seg(g, 3); }

/* `push es` / `pop es`. */
static void
build_push_pop_es(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x06);
    I1(g, 0x07);
}

/* `les bx, [mfar]` and its three siblings, four copies each. LES and LDS are
   one-byte opcodes; LFS and LSS are 0F B4 and 0F B2. */
static void
build_lxs(k5_group_t *g, int two_byte, uint8_t opcode)
{
    for (int c = 0; c < 4; c++) {
        if (two_byte)
            I0F_4(g, opcode, MEM16(3), DISP16_LO, DISP16_HI);
        else
            I4(g, opcode, MEM16(3), DISP16_LO, DISP16_HI);
    }
}

static void build_les(k5_group_t *g, int p) { (void) p; build_lxs(g, 0, 0xc4); }
static void build_lds(k5_group_t *g, int p) { (void) p; build_lxs(g, 0, 0xc5); }
static void build_lfs(k5_group_t *g, int p) { (void) p; build_lxs(g, 1, 0xb4); }
static void build_lss(k5_group_t *g, int p) { (void) p; build_lxs(g, 1, 0xb2); }

static void
build_xlat(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I1(g, 0xd7);
}

/* `bound ax, [mbound]`, four copies. 62 /r. */
static void
build_bound(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I4(g, 0x62, MEM16(0), DISP16_LO, DISP16_HI);
}

/* -- section 7, the MROM entry penalty ------------------------------ */

static void
build_mrom_fastpath(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I1(g, 0x90);
}

static void
build_mrom_micro(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 2; c++) {
        I4(g, 0xff, MEM16(6), DISP16_LO, DISP16_HI);
        I4(g, 0x8f, MEM16(0), DISP16_LO, DISP16_HI);
    }
}

static void
build_mrom_fmfm(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x90);
    I4(g, 0xff, MEM16(6), DISP16_LO, DISP16_HI);
    I1(g, 0x90);
    I4(g, 0x8f, MEM16(0), DISP16_LO, DISP16_HI);
}

static void
build_mrom_mfmf(k5_group_t *g, int param)
{
    (void) param;
    I4(g, 0xff, MEM16(6), DISP16_LO, DISP16_HI);
    I1(g, 0x90);
    I4(g, 0x8f, MEM16(0), DISP16_LO, DISP16_HI);
    I1(g, 0x90);
}

/* -- disk 3, 32-bit protected mode --------------------------------- */

/* The second engine's anchors. Native 32-bit code, so a 32-bit operand needs
   no prefix at all -- which is the whole point of disk 3's section 2, and
   makes these rows a check on the mode plumbing as well as on the model. */
static void
build_nop32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I1(g, 0x90);
}

static void
build_add_chain32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I2(g, 0x01, 0xf0);
}

static void
build_add_indep32(k5_group_t *g, int param)
{
    static const uint8_t modrm[4] = { 0xf0, 0xf3, 0xf1, 0xf2 };

    (void) param;
    for (int c = 0; c < 4; c++)
        I2(g, 0x01, modrm[c]);
}

static void
build_mov_rr32(k5_group_t *g, int param)
{
    static const uint8_t modrm[4] = { 0xf0, 0xf3, 0xf1, 0xf2 };

    (void) param;
    for (int c = 0; c < 4; c++)
        I2(g, 0x89, modrm[c]);
}

static void
build_imul_chain32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x0f, 0xaf, 0xc6);
}

/* `shld eax, ebx, 3`. */
static void
build_shld32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 4, 0x0f, 0xa4, 0xd8, 0x03);
}

/* `mov <sreg>, ax`, four copies. 8E /r takes a 16-bit source whatever the
   segment's default size, so there is no prefix here either. */
static void
build_mov_seg32(k5_group_t *g, uint8_t sreg)
{
    for (int c = 0; c < 4; c++)
        I2(g, 0x8e, (uint8_t) (0xc0 | (sreg << 3)));
}

static void build_mov_es32(k5_group_t *g, int p) { (void) p; build_mov_seg32(g, 0); }
static void build_mov_ds32(k5_group_t *g, int p) { (void) p; build_mov_seg32(g, 3); }
static void build_mov_fs32(k5_group_t *g, int p) { (void) p; build_mov_seg32(g, 4); }
static void build_mov_gs32(k5_group_t *g, int p) { (void) p; build_mov_seg32(g, 5); }

/* `l?s ebx, [far48]`, four copies, at a 32-bit absolute address. */
static void
build_lxs32(k5_group_t *g, int two_byte, uint8_t opcode)
{
    for (int c = 0; c < 4; c++) {
        if (two_byte)
            add_insn(g, 1, 7, 0x0f, opcode, MEM32(3),
                     DISP32_0, DISP32_1, DISP32_2, DISP32_3);
        else
            add_insn(g, 0, 6, opcode, MEM32(3),
                     DISP32_0, DISP32_1, DISP32_2, DISP32_3);
    }
}

static void build_les32(k5_group_t *g, int p) { (void) p; build_lxs32(g, 0, 0xc4); }
static void build_lds32(k5_group_t *g, int p) { (void) p; build_lxs32(g, 0, 0xc5); }
static void build_lfs32(k5_group_t *g, int p) { (void) p; build_lxs32(g, 1, 0xb4); }
static void build_lgs32(k5_group_t *g, int p) { (void) p; build_lxs32(g, 1, 0xb5); }
static void build_lss32(k5_group_t *g, int p) { (void) p; build_lxs32(g, 1, 0xb2); }

/* `lar eax, ecx` and `lsl eax, ecx`: 0F 02 and 0F 03, /r. */
static void
build_lar32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x0f, 0x02, 0xc1);
}

static void
build_lsl32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x0f, 0x03, 0xc1);
}

/* `verr cx` and `verw cx`: 0F 00 /4 and 0F 00 /5. */
static void
build_verr32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x0f, 0x00, 0xe1);
}

static void
build_verw32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x0f, 0x00, 0xe9);
}

/* `arpl ax, cx`: 63 /r, the r/m field being the destination. */
static void
build_arpl32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I2(g, 0x63, 0xc8);
}

/* `mov eax, cr0`: 0F 20 /r. */
static void
build_mov_cr032(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x0f, 0x20, 0xc0);
}

/* -- disk 4, the floating-point harness ---------------------------- */

/* The escape bytes, and the ModR/M reg field each register form fixes. Every
   byte below is the x86 opcode map's, checked against the disk's own source,
   which is real nasm input. */
#define ESC_D8 0xd8
#define ESC_D9 0xd9
#define ESC_DA 0xda
#define ESC_DB 0xdb
#define ESC_DC 0xdc
#define ESC_DD 0xdd
#define ESC_DE 0xde
#define ESC_DF 0xdf

/* Four copies of one register-form x87 instruction. */
static void
build_x87_4(k5_group_t *g, uint8_t esc, uint8_t modrm)
{
    for (int c = 0; c < 4; c++)
        X2(g, esc, modrm);
}

/* Four copies of one memory-form x87 instruction. */
static void
build_x87_m4(k5_group_t *g, uint8_t esc, int ext)
{
    for (int c = 0; c < 4; c++)
        XM(g, esc, ext);
}

/* Section 0, the anchors: forms table 2-3 does document. */
static void b_fadd_lat(k5_group_t *g, int p)  { (void) p; build_x87_4(g, ESC_D8, 0xc1); }
/* `fadd st1, st0` then st2, st3 and st4 -- four disjoint destinations, so
   nothing in the group waits on anything. Rotating one destination would make
   it a chain wearing four names. */
static void
b_fadd_thr(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        X2(g, ESC_DC, (uint8_t) (0xc1 + c));
}
static void b_fmul_lat(k5_group_t *g, int p)  { (void) p; build_x87_4(g, ESC_D8, 0xc9); }
static void b_fsub_lat(k5_group_t *g, int p)  { (void) p; build_x87_4(g, ESC_D8, 0xe1); }
static void b_fxch(k5_group_t *g, int p)      { (void) p; build_x87_4(g, ESC_D9, 0xc9); }
static void b_fabs(k5_group_t *g, int p)      { (void) p; build_x87_4(g, ESC_D9, 0xe1); }
static void b_ftst(k5_group_t *g, int p)      { (void) p; build_x87_4(g, ESC_D9, 0xe4); }
static void b_fcom_i(k5_group_t *g, int p)    { (void) p; build_x87_4(g, ESC_D8, 0xd1); }
static void b_fnop(k5_group_t *g, int p)      { (void) p; build_x87_4(g, ESC_D9, 0xd0); }
static void b_fxam(k5_group_t *g, int p)      { (void) p; build_x87_4(g, ESC_D9, 0xe5); }

/* FWAIT is 9B, an opcode of its own and not an escape. */
static void
b_fwait(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I1(g, 0x9b);
}

static void b_fadd_m32(k5_group_t *g, int p) { (void) p; build_x87_m4(g, ESC_D8, 0); }
static void b_fadd_m64(k5_group_t *g, int p) { (void) p; build_x87_m4(g, ESC_DC, 0); }
static void b_fmul_m32(k5_group_t *g, int p) { (void) p; build_x87_m4(g, ESC_D8, 1); }
static void b_fmul_m64(k5_group_t *g, int p) { (void) p; build_x87_m4(g, ESC_DC, 1); }

/* `fld st1` then `fstp st0`, which leaves the stack where it started. */
static void
b_fld_st(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, 0xc1);
    X2(g, ESC_DD, 0xd8);
}

/* `fld <size> [m]` then `fstp <size> [m]`. Section 1's and section 5's
   load-store control, which stores to MEMORY -- 22.50 cycles for the 64-bit
   pair against 4.00 for the section 0 row below, which pops to the stack. */
static void
build_ld_st(k5_group_t *g, uint8_t ld_esc, int ld_ext, uint8_t st_esc, int st_ext, int ld_sym, int st_sym)
{
    XMS(g, ld_esc, ld_ext, ld_sym);
    XMS(g, st_esc, st_ext, st_sym);
}

static void b_ldst32(k5_group_t *g, int p) { (void) p; build_ld_st(g, ESC_D9, 0, ESC_D9, 3, FD_A, FD_DST); }
static void b_ldst64(k5_group_t *g, int p) { (void) p; build_ld_st(g, ESC_DD, 0, ESC_DD, 3, FQ_A, FQ_DST); }

/* `fld <size> [m]` then `fstp st0`, which pops without touching memory. This
   is section 0's row and it is a different measurement from the one above. */
static void
build_ld_pop(k5_group_t *g, uint8_t ld_esc, int ld_ext)
{
    XM(g, ld_esc, ld_ext);
    X2(g, ESC_DD, 0xd8);
}

static void b_ldpop32(k5_group_t *g, int p) { (void) p; build_ld_pop(g, ESC_D9, 0); }
static void b_ldpop64(k5_group_t *g, int p) { (void) p; build_ld_pop(g, ESC_DD, 0); }
static void b_ldpop80(k5_group_t *g, int p) { (void) p; build_ld_pop(g, ESC_DB, 5); }

/* Section 1, the divide. The periodic chain alternates FDIV and FDIVR so that
   the stack returns to its starting value every four instructions and no
   operand along the way is trivial. */
static void
b_divchain(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, 0xf1); /* fdiv  st0, st1 */
    X2(g, ESC_D8, 0xf9); /* fdivr st0, st1 */
    X2(g, ESC_D8, 0xf1);
    X2(g, ESC_D8, 0xf9);
}

/* `fld qword [m]` then `fdivp st1, st0`, which pops back to neutral. */
static void
b_divp(k5_group_t *g, int param)
{
    (void) param;
    XM(g, ESC_DD, 0);
    X2(g, ESC_DE, 0xf9);
}

/* Load, divide by a memory operand, store. */
static void
build_div_ldst(k5_group_t *g, uint8_t ld_esc, uint8_t div_esc, uint8_t st_esc, int width_ext,
               int ld_sym, int div_sym, int st_sym)
{
    XMS(g, ld_esc, width_ext, ld_sym);
    XMS(g, div_esc, 6, div_sym);
    XMS(g, st_esc, 3, st_sym);
}

static void b_divld32(k5_group_t *g, int p) { (void) p; build_div_ldst(g, ESC_D9, ESC_D8, ESC_D9, 0, FD_A, FD_C, FD_DST); }
static void b_divld64(k5_group_t *g, int p) { (void) p; build_div_ldst(g, ESC_DD, ESC_DC, ESC_DD, 0, FQ_A, FQ_C, FQ_DST); }

/* FIDIV takes a 32-bit integer divisor: DA /6. The load and the store are the
   64-bit float pair, as the disk's template has them. */
static void
b_idiv32(k5_group_t *g, int param)
{
    (void) param;
    XMS(g, ESC_DD, 0, FQ_BIG);
    XMS(g, ESC_DA, 6, FI_B);
    XMS(g, ESC_DD, 3, FQ_DST);
}

/* Load, FSQRT, store; the operand is the row's. */
static void
build_sqrtld(k5_group_t *g, int sym)
{
    XMS(g, ESC_DD, 0, sym);
    X2(g, ESC_D9, 0xfa);
    XMS(g, ESC_DD, 3, FQ_DST);
}

static void b_sqrtld(k5_group_t *g, int p)    { (void) p; build_sqrtld(g, FQ_SQ); }
static void b_sqrt_two(k5_group_t *g, int p)  { (void) p; build_sqrtld(g, FQ_TWO); }
static void b_sqrt_pi(k5_group_t *g, int p)   { (void) p; build_sqrtld(g, FQ_PI); }
static void b_sqrt_big(k5_group_t *g, int p)  { (void) p; build_sqrtld(g, FQ_BIG); }

/* Section 3, float to int and back. */
static void
b_fist32(k5_group_t *g, int param)
{
    (void) param;
    XMS(g, ESC_DD, 0, FQ_PI);    /* fld qword [m]  */
    XMS(g, ESC_DB, 2, FI_DST);   /* fist dword [m] */
    X2(g, ESC_DD, 0xd8);         /* fstp st0       */
}

static void
build_fistp(k5_group_t *g, uint8_t esc, int ext, int st_sym)
{
    XMS(g, ESC_DD, 0, FQ_PI);
    XMS(g, esc, ext, st_sym);
}

static void b_fistp32(k5_group_t *g, int p) { (void) p; build_fistp(g, ESC_DB, 3, FI_DST); }
static void b_fistp16(k5_group_t *g, int p) { (void) p; build_fistp(g, ESC_DF, 3, FW_DST); }
static void b_fistp64(k5_group_t *g, int p) { (void) p; build_fistp(g, ESC_DF, 7, FQ_DST); }

/* `fild <size> [m]` then `fstp st0`, which pops without touching memory. */
static void
build_fild(k5_group_t *g, uint8_t esc, int ext)
{
    XM(g, esc, ext);
    X2(g, ESC_DD, 0xd8);
}

static void b_fild16(k5_group_t *g, int p) { (void) p; build_fild(g, ESC_DF, 0); }
static void b_fild32(k5_group_t *g, int p) { (void) p; build_fild(g, ESC_DB, 0); }
static void b_fild64(k5_group_t *g, int p) { (void) p; build_fild(g, ESC_DF, 5); }

/* The float-to-int idiom a renderer emits: load, store as an integer, read it
   back with an ordinary move. */
static void
build_ftol(k5_group_t *g, int ld_sym)
{
    XMS(g, ESC_D9, 0, FD_PI);
    XMS(g, ESC_DB, 3, FI_DST);
    /* `mov eax, [m]`, which in a 16-bit segment carries an operand-size
       prefix: the 66h is a prefix and A1 is the opcode, not the other way
       round. */
    add_insn(g, 1, 4, 0x66, 0xa1, SYM_LO(ld_sym), SYM_HI(ld_sym));
}

static void b_ftol(k5_group_t *g, int p)       { (void) p; build_ftol(g, FI_DST); }
static void b_ftol_other(k5_group_t *g, int p) { (void) p; build_ftol(g, FI_A); }

static void b_fst32(k5_group_t *g, int p) { (void) p; build_x87_m4(g, ESC_D9, 2); }
static void b_fst64(k5_group_t *g, int p) { (void) p; build_x87_m4(g, ESC_DD, 2); }

/* `fld st0` then `fstp tword [m]`. */
static void
b_fstp80(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, 0xc0);
    XM(g, ESC_DB, 7);
}

/* Section 4, the control and status words. */
static void b_fldcw(k5_group_t *g, int p)   { (void) p; build_x87_m4(g, ESC_D9, 5); }
static void b_fnstcw(k5_group_t *g, int p)  { (void) p; build_x87_m4(g, ESC_D9, 7); }
static void b_fnstsw_m(k5_group_t *g, int p) { (void) p; build_x87_m4(g, ESC_DD, 7); }
static void b_fnstsw_ax(k5_group_t *g, int p) { (void) p; build_x87_4(g, ESC_DF, 0xe0); }
static void b_fnclex(k5_group_t *g, int p)  { (void) p; build_x87_4(g, ESC_DB, 0xe2); }
static void b_fninit(k5_group_t *g, int p)  { (void) p; build_x87_4(g, ESC_DB, 0xe3); }
static void b_ffree(k5_group_t *g, int p)   { (void) p; build_x87_4(g, ESC_DD, 0xc7); }
static void b_fincstp(k5_group_t *g, int p) { (void) p; build_x87_4(g, ESC_D9, 0xf7); }
static void b_fdecstp(k5_group_t *g, int p) { (void) p; build_x87_4(g, ESC_D9, 0xf6); }

/* FINCSTP and FDECSTP in equal numbers, so the stack pointer ends where it
   began. Disk 1 measured the two separately at 13.00 and 2.00. */
static void
b_incdec(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, 0xf7);
    X2(g, ESC_D9, 0xf6);
    X2(g, ESC_D9, 0xf7);
    X2(g, ESC_D9, 0xf6);
}

/* The compare-and-branch idiom in full: `fcom st1`, `fnstsw ax`, `sahf`. */
static void
b_cmpbr(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, 0xd1);
    X2(g, ESC_DF, 0xe0);
    I1(g, 0x9e);
}

/* Section 5, the transcendentals. Every one is load, operate, store, against
   the 64-bit load/store control; anything that pushes gets a matching pop. */
static void
build_trans(k5_group_t *g, uint8_t modrm, int nr_loads, int nr_stores, int ld_sym1, int ld_sym2)
{
    if (nr_loads > 0)
        XMS(g, ESC_DD, 0, ld_sym1);
    if (nr_loads > 1)
        XMS(g, ESC_DD, 0, ld_sym2);
    X2(g, ESC_D9, modrm);
    for (int c = 0; c < nr_stores; c++)
        XMS(g, ESC_DD, 3, FQ_DST);
}

/* The operand rows -- (0.01), (1e5), (.999) -- load from other symbols, but
   every one of them is hundreds of cycles long and no load sits near a
   store, so the relation cannot matter; they take the base row's operand. */
static void b_f2xm1(k5_group_t *g, int p)   { (void) p; build_trans(g, 0xf0, 1, 1, FQ_SMALL, 0); }
static void b_fyl2x(k5_group_t *g, int p)   { (void) p; build_trans(g, 0xf1, 2, 1, FQ_A, FQ_C); }
static void b_fyl2xp1(k5_group_t *g, int p) { (void) p; build_trans(g, 0xf9, 2, 1, FQ_A, FQ_SMALL); }
static void b_fpatan(k5_group_t *g, int p)  { (void) p; build_trans(g, 0xf3, 2, 1, FQ_A, FQ_C); }
static void b_fptan(k5_group_t *g, int p)   { (void) p; build_trans(g, 0xf2, 1, 2, FQ_SMALL, 0); }
static void b_fsin(k5_group_t *g, int p)    { (void) p; build_trans(g, 0xfe, 1, 1, FQ_SMALL, 0); }
static void b_fcos(k5_group_t *g, int p)    { (void) p; build_trans(g, 0xff, 1, 1, FQ_SMALL, 0); }
static void b_fsincos(k5_group_t *g, int p) { (void) p; build_trans(g, 0xfb, 1, 2, FQ_SMALL, 0); }
static void b_fprem(k5_group_t *g, int p)   { (void) p; build_trans(g, 0xf8, 1, 1, FQ_BIG, 0); }
static void b_fprem1(k5_group_t *g, int p)  { (void) p; build_trans(g, 0xf5, 1, 1, FQ_BIG, 0); }
static void b_frndint(k5_group_t *g, int p) { (void) p; build_trans(g, 0xfc, 1, 1, FQ_PI, 0); }
static void b_fscale(k5_group_t *g, int p)  { (void) p; build_trans(g, 0xfd, 1, 1, FQ_PI, 0); }
static void b_fxtract(k5_group_t *g, int p) { (void) p; build_trans(g, 0xf4, 1, 2, FQ_PI, 0); }

/* Section 6, the constant loads: one constant, then `fstp st0`. */
static void
build_const(k5_group_t *g, uint8_t modrm)
{
    X2(g, ESC_D9, modrm);
    X2(g, ESC_DD, 0xd8);
}

static void b_fld1(k5_group_t *g, int p)   { (void) p; build_const(g, 0xe8); }
static void b_fldl2t(k5_group_t *g, int p) { (void) p; build_const(g, 0xe9); }
static void b_fldl2e(k5_group_t *g, int p) { (void) p; build_const(g, 0xea); }
static void b_fldpi(k5_group_t *g, int p)  { (void) p; build_const(g, 0xeb); }
static void b_fldlg2(k5_group_t *g, int p) { (void) p; build_const(g, 0xec); }
static void b_fldln2(k5_group_t *g, int p) { (void) p; build_const(g, 0xed); }
static void b_fldz(k5_group_t *g, int p)   { (void) p; build_const(g, 0xee); }

/* Section 7, the whole state. FNSAVE is DD /6 and FRSTOR DD /4; FNSTENV is
   D9 /6 and FLDENV D9 /4. */
static void
b_savrst(k5_group_t *g, int param)
{
    (void) param;
    XM(g, ESC_DD, 6);
    XM(g, ESC_DD, 4);
}

static void
b_envldenv(k5_group_t *g, int param)
{
    (void) param;
    XM(g, ESC_D9, 6);
    XM(g, ESC_D9, 4);
}

/* Section 8: an FADD or FMUL chain with an FXCH after each, against the same
   chain without one. */
static void
build_chain_fxch(k5_group_t *g, uint8_t modrm)
{
    for (int c = 0; c < 2; c++) {
        X2(g, ESC_D8, modrm);
        X2(g, ESC_D9, 0xc9);
    }
}

static void b_fadd_fxch(k5_group_t *g, int p) { (void) p; build_chain_fxch(g, 0xc1); }
static void b_fmul_fxch(k5_group_t *g, int p) { (void) p; build_chain_fxch(g, 0xc9); }

/* `invlpg [fs:edi]`, four copies: a segment override, the 0F escape, opcode
   01 and ModR/M /7. */
static void
build_invlpg32(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 2, 4, 0x64, 0x0f, 0x01, 0x3f);
}

/* `mov eax, cr3` then `mov cr3, eax`, which flushes the whole TLB. */
static void
build_cr3_flush(k5_group_t *g, int param)
{
    (void) param;
    add_insn(g, 1, 3, 0x0f, 0x20, 0xd8);
    add_insn(g, 1, 3, 0x0f, 0x22, 0xd8);
}

/* ------------------------------------------------------------------ */
/* The join                                                            */
/* ------------------------------------------------------------------ */

static const k5_builder_t builders[] = {
    { "NOP",                    MODE_REAL16, build_nop              },
    { "ADD r32,r32 chain",      MODE_REAL16, build_add_chain        },
    { "ADD r32,r32 indep",      MODE_REAL16, build_add_indep        },
    { "MOV r32,r32",            MODE_REAL16, build_mov_rr           },
    { "IMUL r32,r32 chain",     MODE_REAL16, build_imul_chain       },
    { "XCHG r32,r32",           MODE_REAL16, build_xchg             },

    { "MOVSB (no REP)",         MODE_REAL16, build_movsb            },
    { "STOSB (no REP)",         MODE_REAL16, build_stosb            },
    { "LODSB (no REP)",         MODE_REAL16, build_lodsb            },
    { "SCASB (no REP)",         MODE_REAL16, build_scasb            },
    { "CMPSB (no REP)",         MODE_REAL16, build_cmpsb            },
    { "MOVSD (no REP)",         MODE_REAL16, build_movsd            },
    { "REPE CMPSB per iteration", MODE_REAL16, build_rep_cmpsb      },

    { "ENTER 0,lvl + LEAVE",    MODE_REAL16, build_enter_level      },
    { "ENTER sz,0 + LEAVE",     MODE_REAL16, build_enter_size       },
    { "LEAVE (+2 setup)",       MODE_REAL16, build_leave            },
    { "setup only",             MODE_REAL16, build_leave_setup      },
    { "PUSH r16 + POP r16",     MODE_REAL16, build_push_pop_r16     },
    { "PUSHA + POPA",           MODE_REAL16, build_pusha            },
    { "PUSHAD + POPAD",         MODE_REAL16, build_pushad           },
    { "PUSHA + ADD SP",         MODE_REAL16, build_pusha_only       },
    { "SUB SP + POPA",          MODE_REAL16, build_popa_only        },
    { "PUSHF + POPF",           MODE_REAL16, build_pushf            },
    { "PUSHFD + POPFD",         MODE_REAL16, build_pushfd           },
    { "PUSH mem + ADD SP",      MODE_REAL16, build_push_mem         },
    { "SUB SP + POP mem",       MODE_REAL16, build_pop_mem          },

    { "MOV ES,r16",             MODE_REAL16, build_mov_es           },
    { "MOV DS,r16",             MODE_REAL16, build_mov_ds           },
    { "PUSH ES + POP ES",       MODE_REAL16, build_push_pop_es      },
    { "LES r16,mem",            MODE_REAL16, build_les              },
    { "LDS r16,mem",            MODE_REAL16, build_lds              },
    { "LFS r16,mem",            MODE_REAL16, build_lfs              },
    { "LSS r16,mem",            MODE_REAL16, build_lss              },
    { "XLAT",                   MODE_REAL16, build_xlat             },
    { "BOUND r16,mem",          MODE_REAL16, build_bound            },

    { "4 fastpath (NOP)",       MODE_REAL16, build_mrom_fastpath    },
    { "4 microcoded PUSH/POP",  MODE_REAL16, build_mrom_micro       },
    { "interleaved F,M,F,M",    MODE_REAL16, build_mrom_fmfm        },
    { "interleaved M,F,M,F",    MODE_REAL16, build_mrom_mfmf        },

    { "NOP",                    MODE_PROT32, build_nop32            },
    { "ADD r32,r32 chain",      MODE_PROT32, build_add_chain32      },
    { "ADD r32,r32 indep",      MODE_PROT32, build_add_indep32      },
    { "MOV r32,r32",            MODE_PROT32, build_mov_rr32         },
    { "IMUL r32,r32 chain",     MODE_PROT32, build_imul_chain32     },
    { "SHLD r32,r32,imm",       MODE_PROT32, build_shld32           },

    { "mov es,sel",             MODE_PROT32, build_mov_es32         },
    { "mov ds,sel",             MODE_PROT32, build_mov_ds32         },
    { "mov fs,sel",             MODE_PROT32, build_mov_fs32         },
    { "mov gs,sel",             MODE_PROT32, build_mov_gs32         },
    { "push es + pop es",       MODE_PROT32, build_push_pop_es      },
    { "les ebx,m48",            MODE_PROT32, build_les32            },
    { "lds ebx,m48",            MODE_PROT32, build_lds32            },
    { "lfs ebx,m48",            MODE_PROT32, build_lfs32            },
    { "lgs ebx,m48",            MODE_PROT32, build_lgs32            },
    { "lss ebx,m48",            MODE_PROT32, build_lss32            },
    { "lar eax,sel",            MODE_PROT32, build_lar32            },
    { "lsl eax,sel",            MODE_PROT32, build_lsl32            },
    { "verr sel",               MODE_PROT32, build_verr32           },
    { "verw sel",               MODE_PROT32, build_verw32           },
    { "arpl ax,cx",             MODE_PROT32, build_arpl32           },
    { "mov eax,cr0",            MODE_PROT32, build_mov_cr032        },
    { "invlpg",                 MODE_PROT32, build_invlpg32         },
    { "mov cr3,eax (flush)",    MODE_PROT32, build_cr3_flush        },

    { "FADD st0,st1 chain",     MODE_REAL16, b_fadd_lat             },
    { "FADD st(i),st0 ind",     MODE_REAL16, b_fadd_thr             },
    { "FMUL st0,st1 chain",     MODE_REAL16, b_fmul_lat             },
    { "FSUB st0,st1 chain",     MODE_REAL16, b_fsub_lat             },
    { "FXCH st1",               MODE_REAL16, b_fxch                 },
    { "FABS",                   MODE_REAL16, b_fabs                 },
    { "FTST",                   MODE_REAL16, b_ftst                 },
    { "FCOM st1",               MODE_REAL16, b_fcom_i               },
    { "FNOP",                   MODE_REAL16, b_fnop                 },
    { "FWAIT",                  MODE_REAL16, b_fwait                },
    { "FADD real_32",           MODE_REAL16, b_fadd_m32             },
    { "FADD real_64",           MODE_REAL16, b_fadd_m64             },
    { "FMUL real_32",           MODE_REAL16, b_fmul_m32             },
    { "FMUL real_64",           MODE_REAL16, b_fmul_m64             },
    { "FLD st1 + FSTP",         MODE_REAL16, b_fld_st               },
    { "FLD real_32 + FSTP",     MODE_REAL16, b_ldpop32              },
    { "FLD real_64 + FSTP",     MODE_REAL16, b_ldpop64              },
    { "FLD real_80 + FSTP",     MODE_REAL16, b_ldpop80              },

    { "FDIV/FDIVR periodic",    MODE_REAL16, b_divchain             },
    { "FLD + FDIVP",            MODE_REAL16, b_divp                 },
    { "FDIV real_64 +ld/st",    MODE_REAL16, b_divld64              },
    { "ld/st only (64)",        MODE_REAL16, b_ldst64               },
    { "FDIV real_32 +ld/st",    MODE_REAL16, b_divld32              },
    { "ld/st only (32)",        MODE_REAL16, b_ldst32               },
    { "FIDIV int_32 +ld/st",    MODE_REAL16, b_idiv32               },
    { "FSQRT +ld/st",           MODE_REAL16, b_sqrtld               },

    { "FIST int_32",            MODE_REAL16, b_fist32               },
    { "FLD + FISTP int_32",     MODE_REAL16, b_fistp32              },
    { "FLD + FISTP int_16",     MODE_REAL16, b_fistp16              },
    { "FLD + FISTP int_64",     MODE_REAL16, b_fistp64              },
    { "FILD int_16 + FSTP",     MODE_REAL16, b_fild16               },
    { "FILD int_32 + FSTP",     MODE_REAL16, b_fild32               },
    { "FILD int_64 + FSTP",     MODE_REAL16, b_fild64               },
    { "ftol: FLD/FISTP/MOV",    MODE_REAL16, b_ftol                 },
    { "FST real_32",            MODE_REAL16, b_fst32                },
    { "FST real_64",            MODE_REAL16, b_fst64                },
    { "FLD + FSTP real_80",     MODE_REAL16, b_fstp80               },

    /* Disk 6 re-measures disk 4's and disk 5's templates
       character for character under other preambles and at a second
       scratch address; a row named differently there is the same bytes.
       The preamble is outside the differenced cost and is not replayed. */
    { "ld/st only, div nocw",   MODE_REAL16, b_ldst64               },
    { "ld/st only, gen+FLDCW",  MODE_REAL16, b_ldst64               },
    { "ld/st only, FNSAVE",     MODE_REAL16, b_ldst64               },
    { "FIDIV int_32, nocw",     MODE_REAL16, b_idiv32               },
    /* Disk 7's renamed and operand rows, the same bytes as the rows above. */
    { "FIDIV int_32, rd",       MODE_REAL16, b_idiv32               },
    { "FSQRT +ld/st, rd",       MODE_REAL16, b_sqrtld               },
    { "FSQRT +ld/st (2.0)",     MODE_REAL16, b_sqrt_two             },
    { "FSQRT +ld/st (pi)",      MODE_REAL16, b_sqrt_pi              },
    { "FSQRT +ld/st (1e8)",     MODE_REAL16, b_sqrt_big             },
    { "F2XM1 +ld/st (0.01)",    MODE_REAL16, b_f2xm1                },
    { "F2XM1 +ld/st (.999)",    MODE_REAL16, b_f2xm1                },
    { "FYL2X +ld/st (0.01)",    MODE_REAL16, b_fyl2x                },
    { "FYL2X +ld/st (1e5)",     MODE_REAL16, b_fyl2x                },
    { "FPATAN +ld/st (0.01)",   MODE_REAL16, b_fpatan               },
    { "FPATAN +ld/st (1e5)",    MODE_REAL16, b_fpatan               },
    { "FPTAN +ld/st (0.01)",    MODE_REAL16, b_fptan                },
    { "FPTAN +ld/st (1e5)",     MODE_REAL16, b_fptan                },
    { "FSIN +ld/st (0.01)",     MODE_REAL16, b_fsin                 },
    { "FSIN +ld/st (1e5)",      MODE_REAL16, b_fsin                 },
    { "FCOS +ld/st (0.01)",     MODE_REAL16, b_fcos                 },
    { "FCOS +ld/st (1e5)",      MODE_REAL16, b_fcos                 },
    { "FLD/FISTP/MOV other",    MODE_REAL16, b_ftol_other           },
    { "PUSH mem@off + ADD SP",  MODE_REAL16, build_push_mem         },
    { "SUB SP + POP mem @off",  MODE_REAL16, build_pop_mem          },
    { "PUSH mem + ADD SP @20",  MODE_REAL16, build_push_mem         },
    { "SUB SP + POP mem @20",   MODE_REAL16, build_pop_mem          },
    { "4 mcode PUSH/POP @20",   MODE_REAL16, build_mrom_micro       },

    { "FLDCW",                  MODE_REAL16, b_fldcw                },
    { "FNSTCW m16",             MODE_REAL16, b_fnstcw               },
    { "FNSTSW AX",              MODE_REAL16, b_fnstsw_ax            },
    { "FNSTSW m16",             MODE_REAL16, b_fnstsw_m             },
    { "FCOM+FNSTSW+SAHF",       MODE_REAL16, b_cmpbr                },
    { "FNCLEX",                 MODE_REAL16, b_fnclex               },
    { "FNINIT",                 MODE_REAL16, b_fninit               },
    { "FFREE st7",              MODE_REAL16, b_ffree                },
    { "FINCSTP",                MODE_REAL16, b_fincstp              },
    { "FDECSTP",                MODE_REAL16, b_fdecstp              },
    { "FINCSTP+FDECSTP",        MODE_REAL16, b_incdec               },

    { "F2XM1 +ld/st",           MODE_REAL16, b_f2xm1                },
    { "FYL2X +ld/st",           MODE_REAL16, b_fyl2x                },
    { "FYL2XP1 +ld/st",         MODE_REAL16, b_fyl2xp1              },
    { "FPATAN +ld/st",          MODE_REAL16, b_fpatan               },
    { "FPTAN +ld/st",           MODE_REAL16, b_fptan                },
    { "FSIN +ld/st",            MODE_REAL16, b_fsin                 },
    { "FCOS +ld/st",            MODE_REAL16, b_fcos                 },
    { "FSINCOS +ld/st",         MODE_REAL16, b_fsincos              },
    { "FPREM +ld/st",           MODE_REAL16, b_fprem                },
    { "FPREM1 +ld/st",          MODE_REAL16, b_fprem1               },
    { "FRNDINT +ld/st",         MODE_REAL16, b_frndint              },
    { "FSCALE +ld/st",          MODE_REAL16, b_fscale               },
    { "FXTRACT +ld/st",         MODE_REAL16, b_fxtract              },
    { "FXAM",                   MODE_REAL16, b_fxam                 },

    { "FLD1 + FSTP",            MODE_REAL16, b_fld1                 },
    { "FLDZ + FSTP",            MODE_REAL16, b_fldz                 },
    { "FLDPI + FSTP",           MODE_REAL16, b_fldpi                },
    { "FLDL2E + FSTP",          MODE_REAL16, b_fldl2e               },
    { "FLDL2T + FSTP",          MODE_REAL16, b_fldl2t               },
    { "FLDLG2 + FSTP",          MODE_REAL16, b_fldlg2               },
    { "FLDLN2 + FSTP",          MODE_REAL16, b_fldln2               },

    { "FNSAVE + FRSTOR",        MODE_REAL16, b_savrst               },
    { "FNSTENV + FLDENV",       MODE_REAL16, b_envldenv             },

    { "FADD chain, no FXCH",    MODE_REAL16, b_fadd_lat             },
    { "FADD chain + FXCH",      MODE_REAL16, b_fadd_fxch            },
    { "FMUL chain + FXCH",      MODE_REAL16, b_fmul_fxch            },
};

#define NR_BUILDERS ((int) (sizeof(builders) / sizeof(builders[0])))

static k5_build_t
find_builder(const char *name, int mode)
{
    for (int c = 0; c < NR_BUILDERS; c++) {
        if ((builders[c].mode == mode) && !strcmp(builders[c].name, name))
            return builders[c].build;
    }
    /* Disk 5's encoders live in their own translation unit: it brought a
       hundred and nineteen forms none of the earlier disks measured, and
       putting them here would have made one file of everything. */
    for (int c = 0; c < k5_disk5_nr_builders; c++) {
        if ((k5_disk5_builders[c].mode == mode)
            && !strcmp(k5_disk5_builders[c].name, name))
            return k5_disk5_builders[c].build;
    }
    for (int c = 0; c < k5_disk7_nr_builders; c++) {
        if ((k5_disk7_builders[c].mode == mode)
            && !strcmp(k5_disk7_builders[c].name, name))
            return k5_disk7_builders[c].build;
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Running one row                                                     */
/* ------------------------------------------------------------------ */

/* The two unroll counts the disk harness differences between. Both legs are
   here for the same reason they are on the disk. */
#define UNROLL_LOW  8
#define UNROLL_HIGH 72

#define BLOCK_BASE  0x1000
#define MAX_IMAGE   (BLOCK_BASE + (UNROLL_HIGH * MAX_GROUP_INSNS * MAX_INSN_BYTES) + 16)

static uint8_t image[MAX_IMAGE];

/* Where each emitted instruction's opcode byte sits, and its prefixes. */
/* Three prefixes is the deepest any template goes: disk 5's dot-product body
   has `imul r32, [base + index*4]` in a 16-bit segment, which is 66h, 67h and
   the 0F escape before the opcode byte. */
static struct {
    uint32_t opcode_at;
    int      nr_prefixes;
    uint8_t  prefix[4];
    int      op_32;
    int      x87;
    int      cond;
    int      taken;
} emitted[UNROLL_HIGH * MAX_GROUP_INSNS];

/* The casts are load-bearing: image is uint8_t, each byte promotes to int, and
   a top byte over 0x7f shifted 24 places overflows a signed int. Undefined,
   and the optimizer does act on it at -O3. */
static uint32_t
read32(uint32_t addr)
{
    return image[addr] | ((uint32_t) image[addr + 1] << 8) | ((uint32_t) image[addr + 2] << 16)
        | ((uint32_t) image[addr + 3] << 24);
}

/* The K5 model reads an operand byte past fetchdat's bytes from the code, as
   it does in the emulator: here from the image (cs, in cpu_state, is 0). */
cpu_state_t cpu_state;

uint8_t
codegen_peekb(uint32_t addr)
{
    return (addr < sizeof(image)) ? image[addr] : 0;
}

/* Charge `copies` copies of the group through the model and return the total.

   The disk ran in a 16-bit real-mode code segment, so operand and address
   size are both 16 unless an instruction carries a prefix that says
   otherwise. 86Box's op_32 carries operand size in 0x100 and address size in
   0x200, and it is computed here from the prefix bytes rather than typed, so
   a group that gains or loses a 66h cannot end up describing itself wrongly
   to the model. Disk 5's dot-product body is the only place a 67h appears. */
static int
charge(const k5_group_t *g, int copies, int mode)
{
    uint32_t addr    = BLOCK_BASE;
    int      nr_emit = 0;

    /* The row's own mode column, not a per-row constant: disk 3 ran through a
       real GDT and three of its segment forms cost different cycles there
       than the same forms cost on disk 1. The model reads the mode off
       cpu_cur_status, which in the emulator is part of the word a recompiled
       block must match for the block to be reused. */
    cpu_cur_status = (mode == MODE_PROT32)
        ? (CPU_STATUS_PMODE | CPU_STATUS_USE32 | CPU_STATUS_STACK32)
        : 0;

    memset(image, 0x90, sizeof(image));

    for (int c = 0; c < copies; c++) {
        for (int i = 0; i < g->nr_insns; i++) {
            const k5_insn_t *insn  = &g->insn[i];
            int              op_32 = MODE_OP_32(mode);

            emitted[nr_emit].nr_prefixes = insn->nr_prefixes;
            /* A size prefix TOGGLES the segment's default, it does not set
               it: 66h in a 32-bit segment selects 16-bit operands. Computed
               from the bytes rather than written per row, so a group that
               gains or loses a prefix cannot end up describing itself
               wrongly to the model. */
            for (int p = 0; p < insn->nr_prefixes; p++) {
                emitted[nr_emit].prefix[p] = insn->byte[p];
                if (insn->byte[p] == 0x66)
                    op_32 ^= 0x100;
                if (insn->byte[p] == 0x67)
                    op_32 ^= 0x200;
            }
            emitted[nr_emit].opcode_at = addr + insn->nr_prefixes;
            emitted[nr_emit].op_32     = op_32;
            emitted[nr_emit].x87       = insn->x87;
            emitted[nr_emit].cond      = insn->cond;
            emitted[nr_emit].taken     = insn->taken;

            for (int b = 0; b < insn->len; b++)
                image[addr + b] = insn->byte[b];
            addr += insn->len + insn->gap;
            nr_emit++;
        }
    }

    codegen_block_cycles = 0;
    /* Every row is laid at the same addresses, so the branch tags one row
       leaves would read as that row's branches sharing the next row's
       halves. */
    codegen_timing_k5_predictor_reset();
    codegen_timing_k5_block_start();

    for (int c = 0; c < nr_emit; c++) {
        uint32_t at = emitted[c].opcode_at;

        codegen_timing_k5_start();

        for (int p = 0; p < emitted[c].nr_prefixes; p++)
            codegen_timing_k5_prefix(emitted[c].prefix[p], read32(at));

        codegen_timing_k5_opcode(image[at], read32(at + (emitted[c].x87 ? 0 : 1)),
                                 emitted[c].op_32, at + 1);
        if (emitted[c].cond)
            codegen_timing_k5_branch_outcome(emitted[c].taken);
    }

    codegen_timing_k5_block_end();

    return codegen_block_cycles;
}

/* The row's figure, by the disk's own two-point difference over 64 groups,
   divided by the row's own instruction count. */
static double
measure(const k5_silicon_form_t *form, k5_build_t build)
{
    k5_group_t g;
    int        low;
    int        high;

    memset(&g, 0, sizeof(g));
    build(&g, form->param);
    if (!g.nr_insns)
        fatal("measure: %s built an empty group\n", form->name);

    /* A re-entered iteration: one block, one copy, the whole block's cost. */
    if (form->block)
        return (double) charge(&g, 1, form->mode) / (double) form->ins;

    low  = charge(&g, UNROLL_LOW, form->mode);
    high = charge(&g, UNROLL_HIGH, form->mode);

    if (high <= low)
        fatal("measure: %s charged %i at %i copies and %i at %i -- the "
              "difference is not positive, so the row is not a measurement\n",
              form->name, low, UNROLL_LOW, high, UNROLL_HIGH);

    return (double) (high - low) / (double) (UNROLL_HIGH - UNROLL_LOW)
           / (double) form->ins;
}

/* ------------------------------------------------------------------ */
/* Comparison                                                          */
/* ------------------------------------------------------------------ */

/* Half a cycle. That is defensible here where the throughput test's one
   cycle is not: these figures are exact two-point differences of integer
   counts on the part, reproducing their printed value to within 0.01. There
   is no benchmark-harness quantisation to absorb. */
#define TOLERANCE 0.5

int
main(void)
{
    int within   = 0;
    int outside  = 0;
    int undoc    = 0;
    int artifact = 0;
    int value    = 0;
    int cache    = 0;

    /* All six disks ran on one part, onethirdxcubed's AMD-K5 PR133, reading
       CPUID.1 EAX 00000514, which is a model 1. So this instrument can never arbitrate a
       generation split -- it can only score one side of one. */
    k5_model_1_2 = 1;

    printf("AMD-K5 PR133 silicon against the model\n");
    printf("Groups replayed from the disk harness's own templates, differenced between\n");
    printf("%i and %i copies exactly as the disk did it. Expected values are recomputed\n",
           UNROLL_LOW, UNROLL_HIGH);
    printf("from the disks' raw counts in src/cpu/tests/k5/silicon by gen_silicon_forms.py.\n");
    printf("A row marked UNDOC reached the undocumented placeholder somewhere in\n");
    printf("its group, so its figure is a default and not a decomposition. A row marked\n");
    printf("HARNESS measures the disk's own code alignment rather than the part,\n");
    printf("a row marked VALUE measures an operand-value shortcut the model has no operand\n");
    printf("values to take, and a row marked CACHE stores into a line the disk's data cache\n");
    printf("did not hold, which the emulator's has no way not to; all three are\n");
    printf("printed without being scored either way.\n\n");
    printf("%-24s %4s %5s  %8s %8s   %s\n", "row", "mode", "param", "silicon", "model", "");
    printf("--------------------------------------------------------------------------------\n");

    for (int i = 0; i < NR_FORMS; i++) {
        const k5_silicon_form_t *form  = &silicon_forms[i];
        k5_build_t               build = find_builder(form->name, form->mode);
        double                   model;
        double                   d;
        const char              *why = "ok";
        int                      before;

        if (!build)
            fatal("no encoder for row \"%s\" -- k5_silicon_forms.h and the "
                  "builder table have to name the same rows, or a row is "
                  "silently unscored\n", form->name);

        before = k5_undocumented_charges;
        model  = measure(form, build);

        if (k5_undocumented_charges != before) {
            why = "UNDOC";
            undoc++;
        }

        d = model - form->silicon;
        if (form->artifact == 2) {
            value++;
            if (why[0] == 'o')
                why = "VALUE";
        } else if (form->artifact == 3) {
            cache++;
            if (why[0] == 'o')
                why = "CACHE";
        } else if (form->artifact) {
            artifact++;
            if (why[0] == 'o')
                why = "HARNESS";
        } else if ((d > TOLERANCE) || (d < -TOLERANCE)) {
            outside++;
            if (why[0] == 'o')
                why = "OUTSIDE";
        } else if (why[0] == 'o')
            within++;

        printf("%-24s %4s %5i  %8.2f %8.2f   %-8s", form->name,
               (form->mode == MODE_PROT32) ? "pm32" : "rm16", form->param,
               form->silicon, model, why);
        if (why[0] != 'o')
            printf(" %+.2f", d);
        printf("\n");
    }

    printf("--------------------------------------------------------------------------------\n");
    printf("%i of %i rows land within %.2f cycles of the part; %i do not.\n",
           within, NR_FORMS, (double) TOLERANCE, outside);
    printf("%i row(s) reached the undocumented placeholder, so their figure is a default\n"
           "and says nothing about a decomposition. %i row(s) measure the harness rather\n"
           "than the part, %i row(s) measure an operand value the model does not carry and\n"
           "%i row(s) store into a line the disk's data cache did not hold; none of the\n"
           "three kinds is scored either way.\n", undoc, artifact, value, cache);

    for (int c = 0; c < NR_BUILDERS + k5_disk5_nr_builders + k5_disk7_nr_builders; c++) {
        const k5_builder_t *b = (c < NR_BUILDERS)
                                    ? &builders[c]
                                    : (c < NR_BUILDERS + k5_disk5_nr_builders)
                                        ? &k5_disk5_builders[c - NR_BUILDERS]
                                        : &k5_disk7_builders[c - NR_BUILDERS - k5_disk5_nr_builders];
        int                 used = 0;

        for (int i = 0; i < NR_FORMS; i++) {
            if ((silicon_forms[i].mode == b->mode)
                && !strcmp(silicon_forms[i].name, b->name))
                used = 1;
        }
        if (!used)
            fatal("encoder \"%s\" scores no row -- either the generator's "
                  "selector list dropped it or it was never in the file\n",
                  b->name);
    }

    if (k5_station_overflows) {
        printf("\nFAIL -- %i dispatch(es) into a full reservation station (TRM 2.2.3).\n",
               k5_station_overflows);
        return 1;
    }

    return outside ? 1 : 0;
}
