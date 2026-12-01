/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-084: HALT/no-slot squash and delayed fetch faults, Rev B 2.5.
 */
#include "rdv2x/pixel_registers.h"
#include "rdv2x/risc.h"
#include "rdv2x/software_graphics.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void run(rdv_risc *r) {
    unsigned n;
    for (n = 0u; n < 40u && !r->halted && !r->faulted; ++n)
        (void)rdv_risc_tick(r);
    assert(n < 40u);
}
static void shared_profiles(void) {
    uint8_t ram[64] = {0};
    rdv_memory memory = {.local = ram, .local_bytes = sizeof(ram)};
    rdv_risc risc;
    rvux_profile profile;
    assert(rvux_profile_load(&profile, "v1000"));
    rdv_risc_init(&risc, RDV_CHIP_V2200, &memory);
    assert(rdv_risc_set_profile(&risc, &profile) == RDV_OK);
    assert(memory.wrap_local);
    /* A relative jump in the first jump's slot uses 0x10 as its base,
     * executes the word at 0x10, and then jumps to 0x20. */
    assert(rdv_memory_write(&memory, 0x00u, 4u, 0x6c000004u) == RDV_OK);
    assert(rdv_memory_write(&memory, 0x04u, 4u, 0x68000004u) == RDV_OK);
    assert(rdv_memory_write(&memory, 0x08u, 4u, 0x6d000000u) == RDV_OK);
    assert(rdv_memory_write(&memory, 0x10u, 4u, 0x76801234u) == RDV_OK);
    assert(rdv_memory_write(&memory, 0x14u, 4u, 0x6d000000u) == RDV_OK);
    assert(rdv_memory_write(&memory, 0x20u, 4u, 0x76814321u) == RDV_OK);
    assert(rdv_memory_write(&memory, 0x24u, 4u, 0x6d000000u) == RDV_OK);
    rdv_risc_host_start(&risc, 0u);
    run(&risc);
    assert(risc.retired == 5u && risc.gpr[128] == 0x1234u && risc.gpr[129] == 0x4321u);
    uint64_t paired_cycles = 0u, single_cycles = 0u;
    for (unsigned option = 0u; option < 5u; ++option) {
        assert(rvux_profile_load(&profile, "v1000"));
        rdv_risc_reset_held(&risc);
        assert(rdv_memory_write(&memory, 0x00u, 4u, 0x76800001u) == RDV_OK);
        assert(rdv_memory_write(&memory, 0x04u, 4u, 0x76810002u) == RDV_OK);
        assert(rdv_memory_write(&memory, 0x08u, 4u, 0x10828081u) == RDV_OK);
        assert(rdv_memory_write(&memory, 0x0cu, 4u, 0x6d000000u) == RDV_OK);
        if (option == 0u)
            assert(rvux_profile_set(&profile, "issue-width", 2u));
        if (option == 2u) {
            assert(rvux_profile_set(&profile, "opcode.76.resources", RVUX_RESOURCE_ALU));
            assert(rvux_profile_set(&profile, "opcode.76.occupancy", 4u));
            assert(rvux_profile_set(&profile, "opcode.76.latency", 5u));
            assert(rvux_profile_set(&profile, "opcode.76.launch-clocks", 3u));
        }
        if (option == 3u)
            assert(rvux_profile_set(&profile, "opcode.76.legal", 0u));
        if (option == 4u) {
            assert(rvux_profile_set(&profile, "stage.fetch-extra", 1u));
            assert(rvux_profile_set(&profile, "stage.decode-extra", 1u));
            assert(rvux_profile_set(&profile, "stage.execute-extra", 1u));
            assert(rvux_profile_set(&profile, "stage.memory-extra", 1u));
            assert(rvux_profile_set(&profile, "stage.writeback-extra", 1u));
        }
        assert(rdv_risc_set_profile(&risc, &profile) == RDV_OK);
        rdv_risc_host_start(&risc, 0u);
        run(&risc);
        if (option == 3u) {
            assert(risc.faulted && risc.last_error == RDV_ERR_UNDEFINED && risc.fault_pc == 0u);
        } else {
            assert(risc.halted && risc.retired == 4u && risc.gpr[130] == 3u);
            if (option == 0u)
                paired_cycles = risc.cycles;
            else if (option == 1u)
                single_cycles = risc.cycles;
            else
                assert(risc.cycles > single_cycles);
        }
        assert(rdv_risc_set_profile(&risc, &profile) == RDV_STALL_DEPENDENCY);
    }
    assert(single_cycles == paired_cycles + 1u);
    rdv_risc_reset_held(&risc);
    assert(memory.wrap_local && risc.profile.risc.issue_width == 1u);
    assert(rvux_profile_load(&profile, "v2200"));
    assert(rdv_risc_set_profile(&risc, &profile) == RDV_OK);
    assert(!memory.wrap_local && !risc.custom_profile);
}
/* Table 2.6 restricts selected source parity, not scalar destinations to
 * general registers. The genuine V20002D startup uses step.z r0,r0,r0. */
static void scalar_step_registers(void) {
    const uint32_t legal[] = {0xd0000000u, 0xd0000103u, 0xd1000101u, 0xd2000001u, 0xd2000101u,
                              0xd3000001u, 0xd3000100u, 0xd4000100u, 0xd5000001u, 0xd5000100u,
                              0xd6000000u, 0xd6000100u, 0xd7000001u};
    const uint32_t illegal[] = {0xd0000001u, 0xd2000100u, 0xd4000000u, 0xd7000100u};
    static const uint32_t seed_fixture[8192] = {0};
    uint8_t ram[32] = {0};
    rdv_memory memory = {0};
    rdv_risc risc;
    rdv_software_graphics graphics;
    rdv_pixel_registers pixels;
    memory.local = ram;
    memory.local_bytes = sizeof(ram);
    for (unsigned i = 0u;
         i < sizeof(legal) / sizeof(legal[0]) + sizeof(illegal) / sizeof(illegal[0]); ++i) {
        const bool valid = i < sizeof(legal) / sizeof(legal[0]);
        const uint32_t word = valid ? legal[i] : illegal[i - sizeof(legal) / sizeof(legal[0])];
        rdv_graphics_interface api;
        rdv_risc_init(&risc, RDV_CHIP_V2200, &memory);
        rdv_software_graphics_init(&graphics, &risc, false);
        rdv_pixel_registers_init(&pixels, &memory);
        rdv_software_graphics_bind_pixels(&graphics, &pixels);
        api = rdv_software_graphics_interface(&graphics);
        rdv_risc_bind_graphics(&risc, &api);
        assert(rdv_risc_bind_seed_rom_labeled(&risc, seed_fixture, 8192u, RDV_SEED_TEST_FIXTURE) ==
               RDV_OK);
        assert(rdv_memory_write(&memory, 0u, 4u, word) == RDV_OK);
        assert(rdv_memory_write(&memory, 4u, 4u, 0x6d000000u) == RDV_OK);
        rdv_risc_host_start(&risc, 0u);
        run(&risc);
        if (valid) {
            if (risc.faulted || !risc.halted || risc.retired != 2u)
                fprintf(stderr, "scalar STEP %08x: error=%u pc=%08x retired=%llu\n", word,
                        (unsigned)risc.last_error, risc.fault_pc, (unsigned long long)risc.retired);
            assert(risc.halted && !risc.faulted && risc.retired == 2u);
        } else
            assert(risc.faulted && risc.last_error == RDV_ERR_ALIGNMENT && risc.fault_pc == 0u);
    }
}
int main(void) {
    uint8_t ram[32];
    rdv_memory memory;
    rdv_risc r;
    memset(&memory, 0, sizeof(memory));
    memset(ram, 0xa5, sizeof(ram));
    memory.local = ram;
    memory.local_bytes = sizeof(ram);
    rdv_risc_init(&r, RDV_CHIP_V2200, &memory);
    assert(rdv_memory_write(&memory, 0u, 4u, 0x6d000000u) == RDV_OK);
    rdv_risc_host_start(&r, 0u);
    run(&r);
    assert(r.halted && !r.faulted && r.retired == 1u);

    /* A younger FIFO read must not consume input after HALT executes. */
    assert(rdv_memory_write(&memory, 4u, 4u, 0x00802100u) == RDV_OK);
    rdv_risc_reset_held(&r);
    assert(rdv_fifo_push(&r.input, 0x12345678u));
    rdv_risc_host_start(&r, 0u);
    run(&r);
    assert(r.halted && !r.faulted && r.input.size == 1u && r.gpr[128] == 0u);

    /* HALT at the end of mapped VRAM speculatively fetches an invalid
     * address. That younger fault must be squashed, not reported early. */
    memory.local_bytes = 4u;
    rdv_risc_reset_held(&r);
    rdv_risc_host_start(&r, 0u);
    run(&r);
    assert(r.halted && !r.faulted && r.retired == 1u);

    /* A fetch fault on the executed path remains visible at its actual PC. */
    assert(rdv_memory_write(&memory, 0u, 4u, 0u) == RDV_OK);
    rdv_risc_reset_held(&r);
    rdv_risc_host_start(&r, 0u);
    run(&r);
    assert(r.faulted && r.last_error == RDV_ERR_MEMORY && r.fault_pc == 4u);
    /* The host hold NOP path must not weaken ordinary program hazards:
     * an actual JMP in another JMP's architectural delay slot is illegal. */
    memory.local_bytes = sizeof(ram);
    assert(rdv_memory_write(&memory, 0u, 4u, 0x6c000004u) == RDV_OK);
    assert(rdv_memory_write(&memory, 4u, 4u, 0x6c000008u) == RDV_OK);
    rdv_risc_reset_held(&r);
    rdv_risc_host_start(&r, 0u);
    run(&r);
    assert(r.faulted && r.last_error == RDV_ERR_HAZARD && r.fault_pc == 4u);
    /* Genuine UC startup uses GETPC followed by a PC+8 label to obtain
     * its relocation delta. GETPC links like JMPRL, without redirecting
     * or suppressing the immediately following instruction. */
    assert(rdv_memory_write(&memory, 0u, 4u, 0x6b800000u) == RDV_OK);
    assert(rdv_memory_write(&memory, 4u, 4u, 0x76810008u) == RDV_OK);
    assert(rdv_memory_write(&memory, 8u, 4u, 0x11828081u) == RDV_OK);
    assert(rdv_memory_write(&memory, 12u, 4u, 0x6d000000u) == RDV_OK);
    rdv_risc_reset_held(&r);
    rdv_risc_host_start(&r, 0u);
    run(&r);
    assert(r.halted && !r.faulted && r.gpr[128] == 8u && r.gpr[129] == 8u && r.gpr[130] == 0u);
    scalar_step_registers();
    shared_profiles();
    puts("HALT squash, precise fetch faults and scalar STEP register regressions passed");
    return 0;
}
