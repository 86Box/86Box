/* SPDX-License-Identifier: GPL-2.0-or-later
 * Creative CT6240 flash and CGL 1.70 bootstrap regression.
 * The optional real fixture is external to this repository.
 */
#include "rdv2x/board_bus.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BOOTSTRAP_OFFSET = 0x10000, BOOTSTRAP_BYTES = 0x800, COPY_PC = 0x1000 };

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) | ((uint32_t)p[2] << 8u) | p[3];
}

static uint32_t le32(const uint8_t *p) {
    return ((uint32_t)p[3] << 24u) | ((uint32_t)p[2] << 16u) | ((uint32_t)p[1] << 8u) | p[0];
}

static void check_result(const rdv_board_bus *board, rdv_result rc) {
    if (rc != RDV_OK)
        fprintf(stderr, "board error=%u cycle=%" PRIu64 " fault_pc=%08" PRIx32
                " ir=%08" PRIx32 " fetch=%08" PRIx32 "\n", (unsigned)rc, board->clock,
                board->device.risc.fault_pc, board->device.risc.fault_ir,
                board->device.risc.fetch_pc);
    assert(rc == RDV_OK);
}

static void native_write(rdv_board_bus *b, unsigned offset, unsigned width, uint32_t value) {
    check_result(b, rdv_board_native_write(b, offset, width, value));
}

static uint32_t native_read(rdv_board_bus *b, unsigned offset, unsigned width) {
    uint32_t value;
    check_result(b, rdv_board_native_read(b, offset, width, &value));
    return value;
}

static void init_board(rdv_board_bus *b, rdv_chip chip, uint8_t *vram, size_t bytes) {
    rvux_profile profile;
    assert(rvux_profile_load(&profile, chip == RDV_CHIP_V1000 ? "v1000" : "v2200"));
    assert(rdv_board_bus_init_profile(b, chip, vram, bytes, NULL, 0u, &profile) == RDV_OK);
}

static void verify_map(const uint8_t *flash, uint8_t *vram, size_t bytes) {
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    uint32_t value;
    assert(b);
    init_board(b, RDV_CHIP_V2200, vram, bytes);
    assert(rdv_board_bind_creative_flash(b, flash, RDV_CREATIVE_FLASH_BYTES) == RDV_ERR_CONFIG);
    rdv_board_bus_destroy(b);

    init_board(b, RDV_CHIP_V1000, vram, bytes);
    rdv_memory *mem = &b->device.mem;
    assert(rdv_memory_fetch(mem, RDV_CREATIVE_FLASH_BASE, &value) == RDV_ERR_MEMORY);
    assert(rdv_board_bind_creative_flash(b, NULL, RDV_CREATIVE_FLASH_BYTES) == RDV_ERR_CONFIG);
    assert(rdv_board_bind_creative_flash(b, flash, RDV_CREATIVE_FLASH_BYTES - 1u) == RDV_ERR_CONFIG);
    assert(rdv_board_bind_creative_flash(b, flash, RDV_CREATIVE_FLASH_BYTES) == RDV_OK);
    assert(rdv_board_bind_creative_flash(b, flash, RDV_CREATIVE_FLASH_BYTES) == RDV_ERR_CONFIG);
    assert(rdv_memory_fetch(mem, RDV_CREATIVE_FLASH_BASE, &value) == RDV_OK && value == be32(flash));
    assert(rdv_memory_read(mem, RDV_CREATIVE_FLASH_BASE + 1u, 1u, &value) == RDV_OK && value == flash[1]);
    assert(rdv_memory_read(mem, RDV_CREATIVE_FLASH_BASE + 2u, 2u, &value) == RDV_OK &&
           value == (be32(flash) & 0xffffu));
    assert(rdv_memory_read_local(mem, RDV_CREATIVE_FLASH_BASE, 4u, &value) == RDV_ERR_MEMORY);
    assert(rdv_memory_write(mem, RDV_CREATIVE_FLASH_BASE, 4u, 0xffu) == RDV_ERR_MEMORY);
    assert(rdv_memory_fetch(mem, RDV_CREATIVE_FLASH_BASE, &value) == RDV_OK && value == be32(flash));
    assert(rdv_memory_read(mem, RDV_CREATIVE_FLASH_BASE - 1u, 1u, &value) == RDV_ERR_MEMORY);
    const uint32_t end = RDV_CREATIVE_FLASH_BASE + RDV_CREATIVE_FLASH_BYTES;
    assert(rdv_memory_read(mem, end - 4u, 4u, &value) == RDV_OK &&
           value == be32(flash + RDV_CREATIVE_FLASH_BYTES - 4u));
    assert(rdv_memory_read(mem, end - 1u, 2u, &value) == RDV_ERR_ALIGNMENT);
    assert(rdv_memory_fetch(mem, end, &value) == RDV_ERR_MEMORY);
    assert(rdv_memory_fetch(mem, 0xfffe0000u, &value) == RDV_ERR_MEMORY);
    assert(!b->risc_reset_armed);
    native_write(b, 0x48u, 1u, 3u); /* hold with SoftReset */
    native_write(b, 0x48u, 1u, 2u);
    assert(!b->risc_reset_armed);
    assert(rdv_memory_fetch(mem, RDV_CREATIVE_FLASH_BASE, &value) == RDV_OK && value == be32(flash));
    rdv_board_bus_destroy(b);
    free(b);
}

/* A RISC loop independently copies all 512 words. In the JIT run the load
 * must reach the native slow-memory helper, not a fixture-side VRAM copy. */
static void risc_copy(rdv_board_bus *b, uint32_t target, bool jit) {
    const uint32_t code[] = {
        0x7780fff1u,                         /* lui r128,0xfff1 */
        0x77810000u | (target >> 16u),       /* lui r129,target>>16 */
        0x76840000u | (target & 0xffffu),    /* li r132,target&0xffff */
        0x15818184u,                         /* or r129,r129,r132 */
        0x76820200u,                         /* li r130,512 */
        0x72830080u,                         /* loop: lw r131,0(r128) */
        0u,                                  /* load delay */
        0x7a008381u,                         /* sw 0(r129),r131 */
        0x00808004u,                         /* addi r128,r128,4 */
        0x00818104u,                         /* addi r129,r129,4 */
        0x01828201u,                         /* subi r130,r130,1 */
        0x61fff982u,                         /* bnez r130,loop */
        0u,                                  /* branch delay */
        0x6d000000u,                         /* halt */
    };
    for (unsigned i = 0u; i < sizeof(code) / sizeof(*code); ++i)
        assert(rdv_memory_write(&b->device.mem, COPY_PC + i * 4u, 4u, code[i]) == RDV_OK);
    rdv_risc_host_start(&b->device.risc, COPY_PC);
    native_write(b, 0x48u, 1u, 0u);
    check_result(b, rdv_board_run_clocks(b, 8192u));
    assert(b->device.risc.halted && !b->device.risc.faulted);
    if (jit) {
        rdv_board_jit_profile stats;
        assert(rdv_board_jit_get_profile(b, &stats) && stats.native_retired >= 512u);
    }
}

static void debug_step(rdv_board_bus *b, uint32_t word) {
    native_write(b, 0x60u, 1u, 128u);
    native_write(b, 0x64u, 4u, word);
    native_write(b, 0x48u, 1u, 6u);
    for (unsigned cycle = 0u; cycle < 128u && b->risc_step_active; ++cycle)
        check_result(b, rdv_board_tick(b));
    assert(b->risc_held && !b->risc_step_active && !(native_read(b, 0x48u, 1u) & 4u));
}

static void debug_register(rdv_board_bus *b, unsigned reg, uint32_t word) {
    const uint32_t d = (uint32_t)reg << 16u;
    const uint32_t s2 = (uint32_t)reg << 8u;
    debug_step(b, 0x77000000u | d | (word >> 16u));
    debug_step(b, 0x4b000000u | d | s2 | ((word >> 8u) & 0xffu));
    debug_step(b, d | s2 | (word & 0xffu));
}

/* The Creative x86 module uses these injected LW/MOV/SW instructions via
 * BAR1 StateIndex, StateData and StepRISC (VRITB170 at 0x17969 / 0x17a09). */
static void debug_copy(rdv_board_bus *b, uint32_t target) {
    for (unsigned offset = 0u; offset < BOOTSTRAP_BYTES; offset += 4u) {
        debug_register(b, 254u, RDV_CREATIVE_FLASH_BASE + BOOTSTRAP_OFFSET + offset);
        debug_step(b, 0x72fc00feu); /* lw r252,0(r254) */
        debug_step(b, 0u);
        debug_step(b, 0u);
        native_write(b, 0x64u, 4u, 0x100000fcu); /* expose the S1 operand */
        native_write(b, 0x60u, 1u, 130u);
        const uint32_t word = native_read(b, 0x64u, 4u);
        debug_register(b, 254u, target + offset);
        debug_register(b, 255u, word);
        debug_step(b, 0x7a00fffeu); /* sw 0(r254),r255 */
    }
}

static void feed_fifo(rdv_board_bus *b, const uint8_t *fifo, size_t bytes, bool jit) {
    for (size_t offset = 0u; offset < bytes; offset += 4u) {
        for (unsigned slice = 0u; !native_read(b, 0x40u, 1u); ++slice) {
            assert(slice < 64u);
            if (jit)
                check_result(b, rdv_board_run_clocks(b, 128u));
            else
                check_result(b, rdv_board_tick(b));
        }
        native_write(b, 0u, 4u, le32(fifo + offset));
    }
}

static void check_cgl_first_wait(rdv_board_bus *b, uint64_t before_entry) {
    rdv_risc *r = &b->device.risc;
    for (unsigned clock = 0u; clock < 1024u; ++clock) {
        check_result(b, rdv_board_tick(b));
        if (b->risc_tick_status == RDV_STALL_INPUT) {
            /* The supplied decoded payload initializes itself before reading
             * the first title command, in the slot of its dispatch branch. */
            assert(b->risc_input_stall_valid && r->input.size == 0u);
            assert(b->risc_input_stall_pc == 0x48cu && b->risc_input_stall_ir == 0x10802100u);
            printf("CGL first command wait at %08" PRIx32 " after %" PRIu64 " retired instructions\n",
                   b->risc_input_stall_pc, r->retired - before_entry);
            return;
        }
    }
    fprintf(stderr, "CGL did not reach command wait; fetch=%08" PRIx32 "\n", r->fetch_pc);
    abort();
}

static void run_cgl(rdv_board_bus *b, uint32_t boot, const uint8_t *fifo, size_t fifo_bytes,
                    const uint8_t *decoded, size_t decoded_bytes, bool jit) {
    rdv_risc *r = &b->device.risc;
    uint8_t *vram = b->device.mem.local;
    const uint32_t entry = le32(fifo);
    assert(decoded_bytes && !(decoded_bytes & 3u) && decoded_bytes + 16u == fifo_bytes);
    assert(decoded_bytes / 4u == le32(fifo + 4u) && decoded_bytes < boot &&
           entry < boot - decoded_bytes);
    assert(le32(fifo + fifo_bytes - 8u) == 0u && le32(fifo + fifo_bytes - 4u) == 0u);
    memset(vram + entry, 0x55, decoded_bytes + 4u);
    debug_step(b, 0x6c000000u | (boot >> 2u));
    debug_step(b, 0u);
    native_write(b, 0x48u, 1u, 0u);
    rdv_board_jit_profile before;
    if (jit)
        assert(rdv_board_jit_get_profile(b, &before));
    feed_fifo(b, fifo, fifo_bytes - 8u, jit);
    check_result(b, rdv_board_run_clocks(b, 2048u));
    assert(b->risc_tick_status == RDV_STALL_INPUT && r->input.size == 0u);
    if (jit) {
        rdv_board_jit_profile after;
        assert(rdv_board_jit_get_profile(b, &after));
        assert(after.native_retired - before.native_retired >= decoded_bytes / 4u);
    }
    for (size_t i = 0u; i < decoded_bytes; ++i) {
        if (vram[entry + i] != decoded[i]) {
            fprintf(stderr, "decoded VRAM mismatch at +0x%zx: %02x != %02x\n", i,
                    vram[entry + i], decoded[i]);
            abort();
        }
    }
    assert(be32(vram + entry + decoded_bytes) == 0x55555555u);
    assert(rdv_risc_write_reg(r, 240u, 0x13579bdfu) == RDV_OK);
    feed_fifo(b, fifo + fifo_bytes - 8u, 8u, false);
    for (unsigned clock = 0u; clock < 128u; ++clock) {
        const rdv_latch *writeback = r->stage[RDV_W];
        if (writeback->valid && writeback->pc == entry) {
            assert(writeback->ir.raw == be32(decoded));
            const uint64_t retired = r->retired;
            check_result(b, rdv_board_tick(b));
            assert(r->retired == retired + 1u && r->input.size == 0u);
            assert(rdv_risc_peek_reg(r, 240u) == 0u); /* fixture entry: ADDV r240,zero,zero */
            printf("CGL decoded %zu bytes and retired entry %08" PRIx32 " (%08" PRIx32 ")\n",
                   decoded_bytes, entry, be32(decoded));
            check_cgl_first_wait(b, retired);
            return;
        }
        check_result(b, rdv_board_tick(b));
    }
    fprintf(stderr, "CGL entry did not retire; fetch=%08" PRIx32 "\n", r->fetch_pc);
    abort();
}

static void run_board(const uint8_t *flash, unsigned memory_mb, bool use_debug_copy, bool jit,
                      const uint8_t *fifo, size_t fifo_bytes, const uint8_t *decoded, size_t decoded_bytes) {
    const size_t vram_bytes = (size_t)memory_mb << 20u;
    const uint32_t boot = (uint32_t)vram_bytes - BOOTSTRAP_BYTES;
    uint8_t *vram = calloc(1u, vram_bytes);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    assert(vram && b);
    init_board(b, RDV_CHIP_V1000, vram, vram_bytes);
    assert(rdv_board_bind_creative_flash(b, flash, RDV_CREATIVE_FLASH_BYTES) == RDV_OK);
    jit = jit && b->dynarec;
    if (jit)
        rdv_board_jit_bind_hardware_mode(b);
    else
        rdv_board_jit_disable(b);
    memset(vram + boot - 4u, 0xa5, 4u);
    if (use_debug_copy) {
        debug_copy(b, boot);
    } else {
        risc_copy(b, boot, jit);
        native_write(b, 0x48u, 1u, 2u);
    }
    assert(memcmp(vram + boot, flash + BOOTSTRAP_OFFSET, BOOTSTRAP_BYTES) == 0);
    assert(be32(vram + boot - 4u) == 0xa5a5a5a5u);
    printf("V1000 %u MiB %s%s copied %u bytes from FFF10000 to %08" PRIx32 "\n",
           memory_mb, use_debug_copy ? "BAR1 debug" : "RISC", jit ? "/JIT" : "",
           BOOTSTRAP_BYTES, boot);
    if (fifo)
        run_cgl(b, boot, fifo, fifo_bytes, decoded, decoded_bytes, jit);
    rdv_board_bus_destroy(b);
    free(b);
    free(vram);
}

static uint8_t *read_file(const char *path, size_t *bytes) {
    FILE *file = fopen(path, "rb");
    if (!file)
        perror(path);
    assert(file && fseek(file, 0, SEEK_END) == 0);
    const long length = ftell(file);
    assert(length > 0 && length <= 1024 * 1024 && fseek(file, 0, SEEK_SET) == 0);
    *bytes = (size_t)length;
    uint8_t *data = malloc(*bytes);
    assert(data && fread(data, 1u, *bytes, file) == *bytes);
    fclose(file);
    return data;
}

int main(int argc, char **argv) {
    size_t rom_bytes = RDV_CREATIVE_FLASH_BYTES, fifo_bytes = 0u, decoded_bytes = 0u;
    uint8_t *flash, *fifo = NULL, *decoded = NULL;
    if (argc == 1) {
        flash = malloc(rom_bytes);
        assert(flash);
        for (size_t i = 0u; i < rom_bytes; ++i)
            flash[i] = (uint8_t)(i * 13u + (i >> 4u) * 7u + (i >> 11u));
    } else if (argc == 4) {
        flash = read_file(argv[1], &rom_bytes);
        fifo = read_file(argv[2], &fifo_bytes);
        decoded = read_file(argv[3], &decoded_bytes);
    } else {
        fprintf(stderr, "usage: %s [CT6240_ROM HOST_FIFO_LE DECODED_VRAM]\n", argv[0]);
        return 2;
    }
    assert(rom_bytes == RDV_CREATIVE_FLASH_BYTES);
    uint8_t *vram = calloc(1u, 2u << 20u);
    assert(vram);
    verify_map(flash, vram, 2u << 20u);
    free(vram);
    run_board(flash, 2u, true, false, fifo, fifo_bytes, decoded, decoded_bytes);
    run_board(flash, 4u, false, true, fifo, fifo_bytes, decoded, decoded_bytes);
    free(decoded);
    free(fifo);
    free(flash);
    return 0;
}
