/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000: software regression vectors (NOT hardware validation).
 */
#include "rdv2x/device.h"
#include "rdv2x/dma.h"
#include "rdv2x/pci.h"
#include "rdv2x/trace.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void put_insn(rdv_device *d, unsigned off, uint32_t word) {
    assert(rdv_memory_write(&d->mem, off, 4u, word) == RDV_OK);
}
static void test_documented_decoding(void) {
    rdv_instruction i;
    const rdv_opcode *op;
    char b[100];
    size_t n = 0, j;
    const rdv_claim *claims = rdv_claims(&n);
    assert(claims && n >= 16u);
    for (j = 0; j < n; j++) {
        assert(claims[j].id && rdv_claim_by_id(claims[j].id));
        assert(claims[j].confidence <= RDV_E5_HW_REPLICATED);
        assert(claims[j].fidelity <= RDV_F4_HW_MATCHED);
    }
    assert(rdv_decode(0x76801234u, &i) == RDV_OK);
    assert(i.opcode == 0x76u && i.d == 128u && i.imm16 == 0x1234u);
    op = rdv_opcode_info(0xfeu);
    assert(op->cls == RDV_IC_TRIANGLE && op->implemented);
    assert(rdv_opcode_info(0x97u)->cls == RDV_IC_UNDEFINED);
    assert(rdv_disassemble(0x97800000u, b, sizeof(b)) > 0u);
    assert(strstr(b, "UNDEFINED") != NULL);
    assert(rdv_disassemble(0xfe000000u, b, sizeof(b)) > 0u);
    assert(strstr(b, "tri") != NULL);
}
static void test_memory_and_rom(void) {
    uint8_t ram[4096] = {0}, rom[RDV_ROM_BYTES] = {0};
    rdv_device d;
    uint32_t v = 0;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    assert(d.risc.halted); /* never automatically invent startup firmware */
    assert(rdv_memory_write(&d.mem, 0x100u, 4u, 0x12345678u) == RDV_OK);
    assert(ram[0x100] == 0x12 && ram[0x101] == 0x34);
    assert(rdv_memory_read(&d.mem, 0x100u, 4u, &v) == RDV_OK && v == 0x12345678u);
    assert(rdv_memory_write(&d.mem, 0x101u, 2u, 5u) == RDV_ERR_ALIGNMENT);
    assert(rdv_memory_read(&d.mem, 0xfffffff0u, 4u, &v) == RDV_ERR_MEMORY);
    rom[RDV_ROM_BYTES - 16] = 0x76;
    d.mem.rom = rom;
    d.mem.rom_bytes = sizeof(rom);
    assert(rdv_memory_read(&d.mem, 0xfffffff0u, 4u, &v) == RDV_OK);
    assert(v == 0x76000000u);
    assert(rdv_memory_write(&d.mem, 0xfffffff0u, 4u, 0u) == RDV_ERR_MEMORY);
}
static void test_pipeline_load_branch_slot(void) {
    uint8_t ram[4096] = {0};
    rdv_device d;
    unsigned k;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    put_insn(&d, 0, 0x76800005u);  /* li  r128, 5 */
    put_insn(&d, 4, 0x76810007u);  /* li  r129, 7 */
    put_insn(&d, 8, 0x10828081u);  /* add r130, r128, r129 */
    put_insn(&d, 12, 0x76830100u); /* li  r131, 0x100 */
    put_insn(&d, 16, 0x7a008283u); /* sw  0(r131), r130 */
    put_insn(&d, 20, 0x72840083u); /* lw  r132, 0(r131) */
    put_insn(&d, 24, 0x61000384u); /* bnez r132, PC+4+3*4 */
    put_insn(&d, 28, 0x76850055u); /* delay slot: li r133, 0x55 */
    put_insn(&d, 32, 0x97000000u); /* invalid speculative fetch MUST be flushed */
    put_insn(&d, 36, 0x7686beefu); /* MUST be skipped */
    put_insn(&d, 40, 0x768700aau); /* branch target */
    put_insn(&d, 44, 0x6d000000u); /* halt; no delay slot */
    rdv_risc_host_start(&d.risc, 0);
    for (k = 0; k < 100u && !d.risc.halted && !d.risc.faulted; k++) {
        rdv_result rc = rdv_risc_tick(&d.risc);
        assert(rc == RDV_OK || rc == RDV_STALL_DEPENDENCY || rc == RDV_HALT);
    }
    if (d.risc.faulted)
        fprintf(stderr, "fault=%d pc=%08x insn=%08x cycle=%llu\n", d.risc.last_error,
                d.risc.fault_pc, d.risc.fault_ir, (unsigned long long)d.risc.cycles);
    assert(!d.risc.faulted && d.risc.halted);
    assert(d.risc.gpr[130] == 12u);
    assert(d.risc.gpr[132] == 12u);
    assert(d.risc.gpr[133] == 0x55u);
    assert(d.risc.gpr[134] == 0u);
    assert(d.risc.gpr[135] == 0xaau);
    assert(d.risc.branches == 1u);
    assert(d.risc.cycles > d.risc.retired);
}
static void capture_fault(void *user, const rdv_risc *r, const rdv_latch *latch) {
    unsigned *count = user;
    assert(r->faulted && r->last_error != RDV_OK);
    assert(latch && latch->valid && latch->pc == r->fault_pc && latch->ir.raw == r->fault_ir);
    ++*count;
}

static void test_fifo_and_diagnostics(void) {
    uint8_t ram[256] = {0};
    rdv_device d;
    uint32_t value;
    unsigned k;
    unsigned faults = 0u;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    d.risc.fault_user = &faults;
    d.risc.fault_callback = capture_fault;
    for (k = 0; k < RDV_INPUT_FIFO_DEPTH; k++)
        assert(rdv_fifo_push(&d.risc.input, k));
    assert(!rdv_fifo_push(&d.risc.input, 123u));
    assert((rdv_risc_peek_reg(&d.risc, 37u) & (1u << 31)) != 0u);
    for (k = 0; k < RDV_INPUT_FIFO_DEPTH; k++) {
        assert(rdv_fifo_pop(&d.risc.input, &value) && value == k);
    }
    assert((rdv_risc_peek_reg(&d.risc, 37u) & (1u << 31)) == 0u);
    assert(!rdv_fifo_pop(&d.risc.input, &value));
    put_insn(&d, 0, 0xd0808284u); /* requires attached graphics backend */
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 12);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_UNIMPLEMENTED);
    assert(d.risc.fault_pc == 0u && d.risc.fault_ir == 0xd0808284u);
    assert(faults == 1u);
    assert(rdv_risc_tick(&d.risc) == RDV_ERR_UNIMPLEMENTED && faults == 1u);
    rdv_risc_reset_held(&d.risc);
    put_insn(&d, 0, 0x97000000u); /* unknown -> never silently NOP */
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 12);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_UNDEFINED);
    assert(faults == 2u);
}
static void test_indirect_registers(void) {
    uint8_t ram[64] = {0};
    rdv_device d;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    assert(rdv_risc_write_reg(&d.risc, 35u, 0x0003u) == RDV_OK);
    assert(rdv_risc_write_reg(&d.risc, 0x40u, 0xdeadbeefu) == RDV_OK);
    assert(d.risc.gpr[128 + 3 * 16] == 0xdeadbeefu);
    assert(rdv_risc_peek_reg(&d.risc, 0x40u) == 0xdeadbeefu);
    assert((rdv_risc_peek_reg(&d.risc, 35u) & 0x8888u) == 0x8888u);
    assert(rdv_risc_write_reg(&d.risc, 39u, 1000u) == RDV_OK);
    assert(rdv_risc_peek_reg(&d.risc, 39u) == 1000u);
    assert(rdv_risc_write_reg(&d.risc, 37u, 0xffffffffu) == RDV_OK);
    assert((d.risc.flag & 0x3fffff00u) == 0u);
}
typedef struct host_mem {
    uint32_t words[1026];
    unsigned reads;
} host_mem;
static rdv_result host_read(void *ctx, uint32_t address, uint32_t *out) {
    host_mem *m = (host_mem *)ctx;
    m->reads++;
    if ((address & 3u) || address >= sizeof(m->words))
        return RDV_ERR_MEMORY;
    *out = m->words[address / 4u];
    return RDV_OK;
}
static unsigned host_read_prefix(void *ctx, uint32_t address, uint32_t *out, unsigned count) {
    const host_mem *m = ctx;
    /* The last word is behind a handler and must use the single-word path. */
    unsigned copied = 0u;
    while (copied < count && address < 0x1000u) {
        out[copied++] = m->words[address / 4u];
        address += 4u;
    }
    return copied;
}

static void test_dma_plain_memory_burst(void) {
    rdv_dma dma;
    host_mem mem = {0};
    rdv_host_bus bus = {.user = &mem, .read_dword = host_read,
                        .bus_master_enabled = true, .read_dwords = host_read_prefix};
    uint32_t slots[4] = {0};
    mem.words[0x100u / 4u] = 0xff8u;
    mem.words[0x104u / 4u] = (3u << 2u) | 1u;
    mem.words[0xff8u / 4u] = 0x11223344u;
    mem.words[0xffcu / 4u] = 0xaabbccddu;
    mem.words[0x1000u / 4u] = 0x01234567u;
    mem.words[0x10cu / 4u] = 0x80000000u;
    assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
    assert(rdv_dma_read_burst(&dma, &bus, slots, 4u) == 0u);
    assert(rdv_dma_step_to_slot(&dma, &bus, slots) == RDV_OK && mem.reads == 2u);
    assert(rdv_dma_read_burst(&dma, &bus, slots, 4u) == 2u);
    assert(slots[0] == 0x44332211u && slots[1] == 0xddccbbaau && slots[2] == 0u);
    assert(dma.words_left == 1u && dma.data_address == 0x1000u &&
           rdv_dma_command_status(&dma) == 0x101u);
    assert(rdv_dma_read_burst(&dma, &bus, slots + 2u, 2u) == 0u && mem.reads == 2u);
    assert(rdv_dma_step_to_slot(&dma, &bus, slots + 2u) == RDV_OK && mem.reads == 3u);
    assert(slots[2] == 0x67452301u && dma.words_transferred == 3u &&
           rdv_dma_command_status(&dma) == 0x109u);
    assert(rdv_dma_step_to_slot(&dma, &bus, slots + 3u) == RDV_HALT);
    assert(dma.done && rdv_dma_command_status(&dma) == 0x108u);
}

static void test_dma_unaligned_burst(void) {
    host_mem mem = {0};
    rdv_host_bus bus = {.user = &mem, .read_dword = host_read,
                        .bus_master_enabled = true, .read_dwords = host_read_prefix,
                        .allow_unaligned_payload = true};
    for (unsigned i = 0u; i < 5u; ++i)
        mem.words[0xff4u / 4u + i] = UINT32_C(0x03020100) + i * UINT32_C(0x04040404);
    mem.words[0x10cu / 4u] = 0x80000000u;
    for (unsigned offset = 1u; offset < 4u; ++offset) {
        for (unsigned mode = 0u; mode < 4u; ++mode) {
            rdv_dma dma, reference;
            uint32_t slots[4] = {0};
            mem.words[0x100u / 4u] = 0xff4u + offset;
            mem.words[0x104u / 4u] = (4u << 2u) | mode;
            mem.reads = 0u;
            assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
            assert(rdv_dma_step_to_slot(&dma, &bus, slots) == RDV_OK);
            reference = dma;
            assert(rdv_dma_read_burst(&dma, &bus, slots, 4u) == 2u && mem.reads == 2u);
            assert(dma.words_left == 2u && dma.data_address == 0xffcu + offset);
            assert(rdv_dma_read_burst(&dma, &bus, slots + 2u, 2u) == 0u && mem.reads == 2u);
            assert(slots[2] == 0u && dma.words_left == 2u && dma.words_transferred == 2u);
            for (unsigned i = 0u; i < 4u; ++i) {
                uint32_t expected;
                if (i >= 2u)
                    assert(rdv_dma_step_to_slot(&dma, &bus, slots + i) == RDV_OK);
                assert(rdv_dma_step_to_slot(&reference, &bus, &expected) == RDV_OK);
                assert(slots[i] == expected);
            }
            assert(dma.words_transferred == reference.words_transferred &&
                   dma.data_address == reference.data_address && dma.command_ptr == reference.command_ptr);
            assert(rdv_dma_step_to_slot(&dma, &bus, slots) == RDV_HALT && dma.done);
        }
    }
}

static void test_dma_resumable(void) {
    rdv_dma dma;
    rdv_fifo fifo;
    rdv_host_bus bus = {0};
    rdv_pci_identity pci;
    host_mem mem = {{0}, 0};
    uint32_t x = 0;
    mem.words[0x100 / 4] = 0x200u;         /* source physical address */
    mem.words[0x104 / 4] = (2u << 2) | 1u; /* two words; reverse bytes */
    mem.words[0x108 / 4] = 0u;             /* next: terminate */
    mem.words[0x10c / 4] = 0x80000000u;    /* link bit */
    mem.words[0x200 / 4] = 0x11223344u;
    mem.words[0x204 / 4] = 0xaabbccddu;
    bus.user = &mem;
    bus.read_dword = host_read;
    bus.bus_master_enabled = false;
    bus.read_dwords = NULL;
    rdv_fifo_init(&fifo, RDV_INPUT_FIFO_DEPTH);
    assert(rdv_dma_start(&dma, 0x100) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_ERR_CONFIG);
    assert(!dma.done && dma.faulted && mem.reads == 0u);
    bus.bus_master_enabled = true;
    assert(rdv_dma_start(&dma, 0x100) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_OK); /* descriptor */
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_HALT);
    assert(dma.done && !dma.busy && !dma.faulted);
    assert(dma.words_transferred == 2u && dma.descriptors_consumed == 2u);
    assert(rdv_fifo_pop(&fifo, &x) && x == 0x44332211u);
    assert(rdv_fifo_pop(&fifo, &x) && x == 0xddccbbaau);
    assert(rdv_dma_swap_word(0x12345678u, 0u) == 0x12345678u);
    assert(rdv_dma_swap_word(0x12345678u, 1u) == 0x78563412u);
    assert(rdv_dma_swap_word(0x12345678u, 2u) == 0x34127856u);
    assert(rdv_dma_swap_word(0x12345678u, 3u) == 0x56781234u);
    assert(rdv_dma_start(&dma, 0x101) == RDV_ERR_ALIGNMENT);
    assert(rdv_pci_identity_for(RDV_CHIP_V2200, &pci) == RDV_OK);
    assert(pci.device_id == 0x2000u && pci.vendor_id == 0x1163u);
    assert(rdv_pci_identity_for(RDV_CHIP_V2100, &pci) == RDV_OK);
    assert(pci.vendor_id == 0x1163u && pci.device_id == 0x2000u);
}
static void test_dma_unaligned_payload(void) {
    rdv_dma dma;
    rdv_fifo fifo;
    host_mem mem = {0};
    rdv_host_bus bus = {.user = &mem, .read_dword = host_read, .bus_master_enabled = true};
    rdv_fifo_init(&fifo, 1u);

    /* Two halfword-swapped words, starting two bytes before a page boundary.
     * The bus callback only serves aligned words. */
    mem.words[0x100u / 4u] = 0x0ffeu;
    mem.words[0x104u / 4u] = (2u << 2u) | 3u;
    mem.words[0x10cu / 4u] = 0x80000000u;
    mem.words[0x0ffcu / 4u] = 0x03020100u;
    mem.words[0x1000u / 4u] = 0x07060504u;
    mem.words[0x1004u / 4u] = 0x0b0a0908u;
    assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_ERR_ALIGNMENT);
    assert(dma.faulted && !dma.done && fifo.size == 0u && mem.reads == 2u);
    bus.allow_unaligned_payload = true;
    mem.reads = 0u;
    assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
    uint32_t word;
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_STALL_INPUT && mem.reads == 4u);
    assert(rdv_fifo_pop(&fifo, &word) && word == 0x03020504u);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_OK);
    assert(rdv_fifo_pop(&fifo, &word) && word == 0x07060908u);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_HALT && dma.words_transferred == 2u);

    mem.words[0x100u / 4u] = 0x1006u; /* Second host read is outside the fixture. */
    mem.reads = 0u;
    assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_ERR_MEMORY);
    assert(dma.faulted && !dma.done && fifo.size == 0u && mem.reads == 4u);

    mem.words[0x100u / 4u] = UINT32_MAX - 1u;
    mem.reads = 0u;
    assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_ERR_MEMORY);
    assert(dma.faulted && !dma.done && fifo.size == 0u && mem.reads == 2u);

    /* Linked command lists retain their eight-byte alignment requirement. */
    mem.words[0x100u / 4u] = 0x10cu;
    mem.words[0x104u / 4u] = 0x80000000u;
    assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
    assert(rdv_dma_step(&dma, &bus, &fifo) == RDV_ERR_ALIGNMENT);
}
static void test_dma_legacy_terminator(void) {
    rdv_dma dma;
    uint32_t out = 0u;
    host_mem mem = {0};
    rdv_host_bus bus = {.user = &mem, .read_dword = host_read, .bus_master_enabled = true,
                        .allow_zero_terminator = true};
    mem.words[0] = 0x12345678u;
    mem.words[0x10cu / 4u] = 4u; /* One data word at physical address zero. */
    mem.words[0x114u / 4u] = 0x80000000u;
    assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
    assert(rdv_dma_step_to_slot(&dma, &bus, &out) == RDV_HALT && dma.done);
    bus.allow_zero_terminator = false;
    assert(rdv_dma_start(&dma, 0x100u) == RDV_OK);
    assert(rdv_dma_step_to_slot(&dma, &bus, &out) == RDV_OK && dma.command_ptr == 0x108u);
    assert(rdv_dma_step_to_slot(&dma, &bus, &out) == RDV_OK && dma.descriptor_loaded);
    assert(rdv_dma_step_to_slot(&dma, &bus, &out) == RDV_OK && out == 0x12345678u);
    assert(rdv_dma_step_to_slot(&dma, &bus, &out) == RDV_HALT && dma.done);
}
static void test_trace_and_no_fake_rom(void) {
    uint8_t mem[64] = {0};
    rdv_device dev;
    char text[300];
    rdv_device_init(&dev, RDV_CHIP_V2200, mem, sizeof(mem), NULL, 0);
    assert(!dev.display_mode_known && !dev.vga_mode);
    rdv_device_set_display_straps(&dev, 2u);
    assert(dev.display_mode_known && dev.vga_mode);
    assert(rdv_pipeline_format(&dev.risc, text, sizeof(text)) != 0u);
    assert(strstr(text, "X1:") != NULL);
    /* host starts RISC with genuine code only, NEVER a fake bootstrap */
    assert(dev.risc.halted);
}
static void test_vector_scalar_pairs(void) {
    uint8_t ram[256] = {0};
    rdv_device d;
    unsigned k;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    put_insn(&d, 0, 0x76800005u);  /* r128 = 5 */
    put_insn(&d, 4, 0x76810007u);  /* r129 = 7 */
    put_insn(&d, 8, 0x7682000bu);  /* r130 = 11 */
    put_insn(&d, 12, 0x7683000du); /* r131 = 13 */
    put_insn(&d, 16, 0x20848082u); /* addv r132:r133,r128:r129,r130:r131 */
    put_insn(&d, 20, 0x30868082u); /* addvs r134:r135,r128:r129,r130 */
    put_insn(&d, 24, 0x6d000000u);
    rdv_risc_host_start(&d.risc, 0);
    for (k = 0; k < 80u && !d.risc.halted && !d.risc.faulted; k++)
        (void)rdv_risc_tick(&d.risc);
    assert(d.risc.halted && !d.risc.faulted);
    assert(d.risc.gpr[132] == 16u && d.risc.gpr[133] == 20u);
    assert(d.risc.gpr[134] == 16u && d.risc.gpr[135] == 18u);
}
int main(void) {
    test_documented_decoding();
    test_memory_and_rom();
    test_pipeline_load_branch_slot();
    test_fifo_and_diagnostics();
    test_indirect_registers();
    test_dma_resumable();
    test_dma_plain_memory_burst();
    test_dma_unaligned_payload();
    test_dma_unaligned_burst();
    test_dma_legacy_terminator();
    test_vector_scalar_pairs();
    test_trace_and_no_fake_rom();
    puts("RDV2X Stage-1 tests PASS (software-only; not silicon validated)");
    return 0;
}
