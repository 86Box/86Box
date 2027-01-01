// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>

extern "C" {
#include "cpu.h"
#include <86box/mem.h>
#include "../../src/codegen/codegen.h"
}

TEST(CodegenReuse, RequiresExactlyTheConfiguredNumberOfEntries)
{
    codeblock_t block = {};
    block.runs_left = SMC_THRASH_RUN_MASK;
    for (unsigned entry = 0; entry < SMC_THRASH_MIN_RUNS; entry++) {
        ASSERT_NE(block.runs_left, 0);
        block.runs_left >>= 1;
    }
    EXPECT_EQ(block.runs_left, 0);
    for (unsigned entry = 0; entry < 256; entry++) {
        block.runs_left >>= 1;
        EXPECT_EQ(block.runs_left, 0);
    }
}

TEST(CodegenReuse, RestoredAndUnrolledBlocksKeepTheirExistingThresholds)
{
    codeblock_t restored = {};
    restored.runs_left >>= 1;
    EXPECT_EQ(restored.runs_left, 0);

    codeblock_t unrolled = {};
    unrolled.runs_left = 1;
    unrolled.runs_left >>= 1;
    EXPECT_EQ(unrolled.runs_left, 0);
}

/* The recompiler's loop: instructions of len bytes, the STI as number sti (from
   0) with prefixes. Returns how many follow the STI in its block. */
static int
instructions_behind_sti(int sti, int len, int prefixes, uint32_t max_size)
{
    int      end_after = 0; /* cpu_end_block_after_ins */
    int      end       = 0;
    int      ins       = 0;
    uint32_t size      = 0;

    while (!end) {
        const int is_sti = (ins == sti);

        size += is_sti ? (1 + prefixes) : len;
        ins++;
        if (is_sti)
            end_after = 2;
        end = codegen_block_full(ins, size, max_size, end_after == 2);
        if (end_after && !--end_after)
            end = 1;
    }
    return ins - 1 - sti;
}

TEST(CodegenBlock, NeverEndsRightBehindSti)
{
    for (int len = 1; len <= 15; len++) {
        for (int max_size : { 40, 103, 1000 }) {
            const int full = std::min(MAX_INSTRUCTION_COUNT, (max_size + len - 1) / len);

            for (int prefixes = 0; prefixes < 8; prefixes++) {
                for (int sti = 0; sti < full; sti++)
                    EXPECT_EQ(instructions_behind_sti(sti, len, prefixes, max_size), 1) << len << " " << max_size << " " << sti;
            }
            /* Without one it is as long as ever. */
            EXPECT_EQ(instructions_behind_sti(1000, len, 0, max_size), full - 1001);
        }
    }
}
