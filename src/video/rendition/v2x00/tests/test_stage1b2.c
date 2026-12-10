/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-027..030: Stage 1B-2 hazard/alias/swap tests.
 * These test source-specified semantics, NOT physical-silicon timings.
 */
#include "rdv2x/device.h"
#include "rdv2x/seed_rom.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define INS(op, d, s2, s1)                                                                         \
    (((uint32_t)(op) << 24) | ((uint32_t)(d) << 16) | ((uint32_t)(s2) << 8) | (uint32_t)(s1))
#define LI(d, imm) (((uint32_t)0x76 << 24) | ((uint32_t)(d) << 16) | (uint32_t)(imm))
#define HALT 0x6d000000u
static void emit(rdv_device *d, unsigned *offset, uint32_t word) {
    assert(rdv_memory_write(&d->mem, *offset, 4u, word) == RDV_OK);
    *offset += 4u;
}
static void finish(rdv_device *d) {
    rdv_risc_host_start(&d->risc, 0);
    (void)rdv_risc_run(&d->risc, 180);
    if (d->risc.faulted)
        fprintf(stderr, "1B2 fault=%d pc=%08x ir=%08x\n", d->risc.last_error, d->risc.fault_pc,
                d->risc.fault_ir);
    assert(d->risc.halted && !d->risc.faulted);
}
static void test_forbidden_indirect_after_seg(void) {
    uint8_t memory[256] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    d.risc.gpr[130] = 2u;
    emit(&d, &p, INS(0x15u, 35u, 130u, 0u)); /* or seg, %130, zero */
    emit(&d, &p, INS(0x10u, 132u, 64u, 0u)); /* uses indirect seg immediately */
    emit(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 30);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_HAZARD);
    assert(d.risc.hazards_rejected >= 1u);
}
static void test_seg_three_bubbles_and_indirect_vectors(void) {
    uint8_t memory[512] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    d.risc.gpr[130] = 2u; /* Seg0 -> base %160 */
    d.risc.gpr[160] = 3u;
    d.risc.gpr[161] = 5u;
    d.risc.gpr[128] = 10u;
    d.risc.gpr[129] = 12u;
    emit(&d, &p, INS(0x15u, 35u, 130u, 0u));
    emit(&d, &p, INS(0x10u, 200u, 0u, 0u)); /* 3 truly independent bubbles */
    emit(&d, &p, INS(0x10u, 201u, 0u, 0u));
    emit(&d, &p, INS(0x10u, 202u, 0u, 0u));
    emit(&d, &p, INS(0x20u, 64u, 64u, 128u)); /* addv %64:%65, %64:%65, %128:%129 */
    emit(&d, &p, HALT);
    finish(&d);
    assert(d.risc.gpr[160] == 13u && d.risc.gpr[161] == 17u);
    assert(d.risc.gpr[128] == 10u && d.risc.gpr[129] == 12u);
}
static void test_resolve_destination_at_issue(void) {
    uint8_t memory[128] = {0};
    rdv_device d;
    unsigned p = 0, j;
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    emit(&d, &p, LI(64u, 0x1234u));
    emit(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    for (j = 0; j < 8u; j++) {
        (void)rdv_risc_tick(&d.risc);
        if (d.risc.stage[RDV_X1]->valid)
            break;
    }
    assert(d.risc.stage[RDV_X1]->valid && d.risc.stage[RDV_X1]->dest_physical == 128u);
    /* Host diagnostic mutation between issue and retirement. */
    assert(rdv_risc_write_reg(&d.risc, 35u, 1u) == RDV_OK);
    (void)rdv_risc_run(&d.risc, 40);
    assert(d.risc.halted && !d.risc.faulted);
    assert(d.risc.gpr[128] == 0x1234u && d.risc.gpr[144] == 0u);
}
static void test_swfifo_vector_one_pop(void) {
    uint8_t memory[128] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    assert(rdv_fifo_push(&d.risc.input, 0x11223344u));
    emit(&d, &p, INS(0x20u, 128u, 32u, 0u)); /* addv r128/r129, swfifo/fifo, zero */
    emit(&d, &p, HALT);
    finish(&d);
    assert(d.risc.gpr[128] == 0x44332211u);
    assert(d.risc.gpr[129] == 0x11223344u);
    assert(d.risc.input.size == 0u);
}
static void test_clip_one_bubble_and_no_bubble(void) {
    uint8_t memory[256] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    d.risc.gpr[130] = 6u;
    d.risc.gpr[131] = 3u;
    emit(&d, &p, INS(0x1eu, 0u, 130u, 131u)); /* clip records 1 */
    emit(&d, &p, INS(0x15u, 132u, 38u, 0u));  /* immediate clip read: hazard */
    emit(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 40);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_HAZARD);
    rdv_risc_reset_held(&d.risc);
    d.risc.gpr[130] = 6u;
    d.risc.gpr[131] = 3u;
    p = 0;
    emit(&d, &p, INS(0x1eu, 0u, 130u, 131u));
    emit(&d, &p, INS(0x10u, 200u, 0u, 0u));
    emit(&d, &p, INS(0x15u, 132u, 38u, 0u));
    emit(&d, &p, HALT);
    finish(&d);
    assert(d.risc.gpr[132] == 4u);
}
static void test_seed_index_scale_hazards_and_forward(void) {
    uint8_t memory[256] = {0};
    rdv_device d;
    unsigned p = 0;
    uint32_t *table = (uint32_t *)calloc(8192u, sizeof(*table));
    assert(table);
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    assert(rdv_risc_bind_seed_rom(&d.risc, table, 8192u) == RDV_OK);
    table[4096] = 0x60000000u;
    d.risc.gpr[130] = 8u;
    emit(&d, &p, INS(0x42u, 131u, 130u, 0u)); /* seedsr: writes seed/scale/index */
    emit(&d, &p, INS(0x15u, 132u, 36u, 0u));  /* immediately scale -> violation */
    emit(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 40);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_HAZARD);
    rdv_risc_reset_held(&d.risc);
    d.risc.gpr[130] = 8u;
    p = 0;
    emit(&d, &p, INS(0x42u, 131u, 130u, 0u));
    emit(&d, &p, INS(0x10u, 200u, 0u, 0u));
    emit(&d, &p, INS(0x15u, 132u, 36u, 0u)); /* scale available after 1 gap */
    emit(&d, &p, INS(0x15u, 133u, 34u, 0u)); /* seed after 2 gaps */
    emit(&d, &p, HALT);
    finish(&d);
    assert(d.risc.gpr[132] == 4u);
    assert(d.risc.gpr[133] == 0x60000000u);
    rdv_risc_bind_seed_rom(&d.risc, NULL, 0u);
    free(table);
}
static void test_fifooutforce_status(void) {
    uint8_t mem[64] = {0};
    rdv_device d;
    unsigned i;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    for (i = 0; i < 6u; i++)
        assert(rdv_fifo_push(&d.risc.output, i));
    assert(!(rdv_risc_peek_reg(&d.risc, 37u) & 4u));
    assert(rdv_risc_write_reg(&d.risc, 37u, 1u << 30) == RDV_OK);
    assert(rdv_risc_peek_reg(&d.risc, 37u) & 4u);
    for (i = 0; i < 2u; i++)
        assert(rdv_fifo_push(&d.risc.output, i));
    assert(!(rdv_risc_peek_reg(&d.risc, 37u) & 4u));
}
static void test_forbid_branch_in_delay_slot(void) {
    uint8_t memory[128] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    emit(&d, &p, 0x68000001u); /* rjmp */
    emit(&d, &p, 0x68000001u); /* illegal branch in delay slot */
    emit(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 40);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_HAZARD);
}

static void test_nonpop_vector_fifo(void) {
    uint8_t memory[128] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    assert(rdv_fifo_push(&d.risc.input, 0x12345678u));
    emit(&d, &p, INS(0x20u, 128u, 40u, 0u)); /* npswfifo / npfifo */
    emit(&d, &p, HALT);
    finish(&d);
    assert(d.risc.gpr[128] == 0x78563412u);
    assert(d.risc.gpr[129] == 0x12345678u);
    assert(d.risc.input.size == 1u);
}
static void test_flag_three_bubbles(void) {
    uint8_t memory[256] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, memory, sizeof(memory), NULL, 0);
    d.risc.gpr[130] = 0x80u;
    emit(&d, &p, INS(0x15u, 37u, 130u, 0u));
    emit(&d, &p, INS(0x15u, 131u, 37u, 0u)); /* one cannot read immediately */
    emit(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 40);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_HAZARD);
    rdv_risc_reset_held(&d.risc);
    d.risc.gpr[130] = 0x80u;
    p = 0;
    emit(&d, &p, INS(0x15u, 37u, 130u, 0u));
    emit(&d, &p, INS(0x10u, 200u, 0u, 0u));
    emit(&d, &p, INS(0x10u, 201u, 0u, 0u));
    emit(&d, &p, INS(0x10u, 202u, 0u, 0u));
    emit(&d, &p, INS(0x15u, 131u, 37u, 0u));
    emit(&d, &p, HALT);
    finish(&d);
    assert((d.risc.gpr[131] & 0x80u) == 0x80u);
}
static void test_seed_index_and_rom_provenance(void) {
    uint8_t mem[256] = {0};
    rdv_device d;
    unsigned p = 0;
    uint32_t *table = (uint32_t *)calloc(RDV_SEED_ROM_WORDS, sizeof(uint32_t));
    uint32_t *parsed = (uint32_t *)calloc(RDV_SEED_ROM_WORDS, sizeof(uint32_t));
    uint8_t *raw = (uint8_t *)calloc(RDV_SEED_ROM_IMAGE_BYTES, 1);
    assert(table && parsed && raw);
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    table[4096] = 0x70000000u;
    assert(rdv_seed_rom_encode_be(table, RDV_SEED_ROM_WORDS, raw, RDV_SEED_ROM_IMAGE_BYTES) ==
           RDV_OK);
    assert(rdv_seed_rom_decode_be(raw, RDV_SEED_ROM_IMAGE_BYTES, parsed, RDV_SEED_ROM_WORDS) ==
           RDV_OK);
    assert(parsed[4096] == 0x70000000u);
    assert(rdv_seed_rom_decode_be(raw, 5u, parsed, RDV_SEED_ROM_WORDS) == RDV_ERR_CONFIG);
    assert(rdv_risc_bind_seed_rom_labeled(&d.risc, parsed, RDV_SEED_ROM_WORDS, RDV_SEED_UNKNOWN) ==
           RDV_ERR_CONFIG);
    assert(rdv_risc_bind_seed_rom_labeled(&d.risc, parsed, RDV_SEED_ROM_WORDS,
                                          RDV_SEED_PATENT_CANDIDATE) == RDV_OK);
    assert(d.risc.seed_origin == RDV_SEED_PATENT_CANDIDATE);
    rdv_risc_reset_held(&d.risc);
    assert(d.risc.seed_origin == RDV_SEED_PATENT_CANDIDATE);
    d.risc.gpr[130] = 8u;
    emit(&d, &p, INS(0x42u, 131u, 130u, 0u));
    emit(&d, &p, INS(0x10u, 200u, 0u, 0u));
    emit(&d, &p, INS(0x15u, 134u, 35u, 0u)); /* index in high 13 bits of seg */
    emit(&d, &p, HALT);
    finish(&d);
    assert(d.risc.gpr[134] == 0x80008888u);
    assert(d.risc.seed_origin == RDV_SEED_PATENT_CANDIDATE);
    assert(rdv_risc_bind_seed_rom_labeled(&d.risc, NULL, 0u, RDV_SEED_UNKNOWN) == RDV_OK);
    assert(rdv_risc_bind_v2200_seed_rom(&d.risc, parsed, RDV_SEED_ROM_WORDS) == RDV_OK);
    assert(d.risc.seed_origin == RDV_SEED_HARDWARE_DUMP);
    const uint32_t inputs[] = {0u, 1u, 0x80080000u, UINT32_MAX};
    const uint32_t indexes[] = {0x1000u, 0x1000u, 0x1001u, 0x1fffu};
    const uint32_t scales[] = {0u, 1u, 32u, 32u};
    const uint32_t seeds[] = {0x7fea0000u, 0x7fea0000u, 0x7fe40000u, 0x40000000u};
    for (unsigned i = 0u; i < sizeof(inputs) / sizeof(*inputs); ++i) {
        uint32_t word, index, scale;
        assert(rdv_seed_rom_lookup(&d.risc, inputs[i], &word, &index, &scale) == RDV_OK);
        assert(word == seeds[i] && index == indexes[i] && scale == scales[i]);
    }
    free(table);
    free(parsed);
    free(raw);
}
static void test_reboot_execution_without_reset(void) {
    uint8_t mem[128] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    emit(&d, &p, LI(128u, 3u));
    emit(&d, &p, HALT);
    finish(&d);
    assert(d.risc.gpr[128] == 3u);
    p = 0;
    emit(&d, &p, LI(128u, 7u));
    emit(&d, &p, HALT);
    finish(&d);
    assert(d.risc.gpr[128] == 7u);
}

static void test_empty_nonpopping_fifo_stalls(void) {
    uint8_t mem[128] = {0};
    rdv_device d;
    unsigned p = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    emit(&d, &p, INS(0x15u, 128u, 41u, 0u)); /* read npfifo */
    emit(&d, &p, HALT);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 20);
    assert(!d.risc.faulted && !d.risc.halted && d.risc.stalls > 0u);
    assert(d.risc.gpr[128] == 0u);
    assert(rdv_fifo_push(&d.risc.input, 0xabcdef09u));
    (void)rdv_risc_run(&d.risc, 40);
    assert(d.risc.halted && !d.risc.faulted);
    assert(d.risc.gpr[128] == 0xabcdef09u);
    assert(d.risc.input.size == 1u);
}

int main(void) {
    test_forbidden_indirect_after_seg();
    test_seg_three_bubbles_and_indirect_vectors();
    test_resolve_destination_at_issue();
    test_swfifo_vector_one_pop();
    test_clip_one_bubble_and_no_bubble();
    test_seed_index_scale_hazards_and_forward();
    test_fifooutforce_status();
    test_forbid_branch_in_delay_slot();
    test_nonpop_vector_fifo();
    test_empty_nonpopping_fifo_stalls();
    test_flag_three_bubbles();
    test_seed_index_and_rom_provenance();
    test_reboot_execution_without_reset();
    puts("RDV2X Stage 1B-2 special registers and forwarding PASS");
    return 0;
}
