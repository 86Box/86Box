/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- the branch prediction tags across an
 *          unrolled loop's replayed pass.
 *
 *          When the recompiler unrolls a loop, codegen_accumulate.c runs
 *          the loop's instructions through the timing model a second time
 *          to price the copies. It saves the model's kept state at the
 *          block's start, saves it again at the block's end, loads the
 *          start state for the replay and puts the end state back after
 *          it. The K5 keeps its branch prediction tags across blocks, so
 *          the replay has to start from the tags the first pass started
 *          from, and the next block has to see the tags the first pass
 *          left, not the replay's.
 *
 *          This drives that protocol through the model's own save and load
 *          hooks, exactly as codegen_accumulate.c does (none when the hooks
 *          are NULL). A block before the loop leaves a taken JMP's tag in a
 *          16-byte half; the loop block's own JMP sits in the same half, so
 *          its first pass finds the other branch's tag and mispredicts. A
 *          replay that started from the tags the first pass left would find
 *          its own and predict it. The replay must cost what the first pass
 *          cost, and the block after it what it costs with no replay.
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

int codegen_block_cycles = 0;

/* cpu.c is not linked into these tests; real mode. */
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

extern codegen_timing_t codegen_timing_k5;
extern void             codegen_timing_k5_predictor_reset(void);
extern int              k5_model_1_2;

#define BLOCK_BASE 0x1000

/* Two JMP short $+8 (EB 06) in one 16-byte half, at its start and four
   bytes on, each landing on an INC AX. The block before the loop is the
   second JMP, the loop block the first. */
#define LOOP_JMP  BLOCK_BASE
#define OTHER_JMP (BLOCK_BASE + 4)

static uint8_t image[0x2000];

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

/* One pass of the block whose JMP is at `at`, the INC AX it lands on
   behind it, timed from block start as the recompiler times it. */
static int
pass(uint32_t at)
{
    const codegen_timing_t *t = &codegen_timing_k5;

    codegen_block_cycles = 0;
    t->block_start();
    t->start();
    t->opcode(image[at], read32(at + 1), 0, at + 1);
    t->start();
    t->opcode(image[at + 8], read32(at + 9), 0, at + 9);
    t->block_end();
    return codegen_block_cycles;
}

static codegen_timing_state_t block_start_state;
static codegen_timing_state_t block_end_state;

int
main(void)
{
    const codegen_timing_t *t      = &codegen_timing_k5;
    int                     failed = 0;

    memset(image, 0x90, sizeof(image));
    image[LOOP_JMP]      = 0xeb;
    image[LOOP_JMP + 1]  = 0x06;
    image[OTHER_JMP]     = 0xeb;
    image[OTHER_JMP + 1] = 0x06;
    image[LOOP_JMP + 8]  = 0x40;
    image[OTHER_JMP + 8] = 0x40;

    printf("AMD-K5 branch tags across an unrolled loop's replayed pass\n");
    printf("hooks: save %s, load %s\n\n", t->save ? "set" : "NULL", t->load ? "set" : "NULL");

    for (int gen = 0; gen < 2; gen++) {
        int first;
        int replay;
        int next;
        int next_ref;

        k5_model_1_2 = gen;

        /* The reference: the block before, the loop block, the next block
           (the loop block again), no replay. */
        codegen_timing_k5_predictor_reset();
        (void) pass(OTHER_JMP);
        (void) pass(LOOP_JMP);
        next_ref = pass(LOOP_JMP);

        /* The same with the replay after the loop block's first pass, as
           codegen_accumulate.c runs it. */
        codegen_timing_k5_predictor_reset();
        (void) pass(OTHER_JMP);
        if (t->save)
            t->save(&block_start_state);
        first = pass(LOOP_JMP);
        if (t->save) {
            t->save(&block_end_state);
            t->load(&block_start_state);
        }
        replay = pass(LOOP_JMP);
        if (t->load)
            t->load(&block_end_state);
        next = pass(LOOP_JMP);

        printf("%s: first pass %i, replay %i, next block %i (no replay: %i)\n",
               gen ? "5k86 " : "SSA/5", first, replay, next, next_ref);
        if (replay != first) {
            printf("  FAIL: the replay did not start from the first pass's tags\n");
            failed++;
        }
        if (next != next_ref) {
            printf("  FAIL: the next block saw the replay's tags, not the first pass's\n");
            failed++;
        }
    }

    if (!failed)
        printf("\nPASS -- the replay prices a fresh pass and leaves the tags as the block left them.\n");

    return failed ? 1 : 0;
}
