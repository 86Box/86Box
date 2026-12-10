/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-088: ROM-view transform invariants and optional real BIOS vector.
 */
#include "rdv2x/board_bus.h"
#include "rdv2x/boot_rom.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_transform_contract(void) {
    uint8_t *source = (uint8_t *)malloc(32768u);
    uint8_t *view = (uint8_t *)malloc(RDV_ROM_BYTES);
    assert(source && view);
    for (size_t i = 0u; i < 32768u; ++i)
        source[i] = (uint8_t)(i * 37u + 11u);
    assert(rdv_boot_rom_expand_v2200(source, 32768u, view, RDV_ROM_BYTES) == RDV_OK);
    for (size_t i = 0u; i < RDV_ROM_BYTES; i += 4u) {
        const size_t src = i & 32767u;
        assert(view[i] == source[src + 3u]);
        assert(view[i + 1u] == source[src + 2u]);
        assert(view[i + 2u] == source[src + 1u]);
        assert(view[i + 3u] == source[src]);
    }
    assert(rdv_boot_rom_expand_v2200(source, 32767u, view, RDV_ROM_BYTES) == RDV_ERR_CONFIG);
    assert(rdv_boot_rom_expand_v2200(source, 32768u, view, RDV_ROM_BYTES - 4u) == RDV_ERR_CONFIG);
    free(view);
    free(source);
}

static void test_supplied_v2200_bios(const char *path) {
    FILE *file = fopen(path, "rb");
    uint8_t *source = (uint8_t *)malloc(32768u);
    uint8_t *view = (uint8_t *)malloc(RDV_ROM_BYTES);
    uint32_t checksum = 0u;
    assert(file && source && view);
    assert(fread(source, 1u, 32768u, file) == 32768u);
    assert(fgetc(file) == EOF);
    fclose(file);

    for (size_t i = 0u; i < 32768u; ++i)
        checksum += source[i];
    assert(source[0] == 0x55u && source[1] == 0xaau);
    assert(source[2] == 0x40u);
    assert((checksum & 0xffu) == 0u);

    /* The supplied image's reset vector, decoded as little-endian words,
     * jumps back to the bootstrap at file offset 0x7fc0. The transform makes
     * those words canonical BE at their inferred 128 KiB aperture addresses. */
    assert(rdv_boot_rom_expand_v2200(source, 32768u, view, RDV_ROM_BYTES) == RDV_OK);
    assert(memcmp(view + 0x1fff0u,
                  (const uint8_t[]){0x76u, 0xffu, 0x7fu, 0xc0u, 0x15u, 0xffu, 0xffu, 0x08u, 0x6fu,
                                    0xffu, 0x00u, 0xffu, 0x77u, 0xfeu, 0xffu, 0xfeu},
                  16u) == 0);
    assert(memcmp(view + 0x17fc0u,
                  (const uint8_t[]){0x00u, 0xfeu, 0xfeu, 0x70u, 0x45u, 0xfeu, 0xfeu, 0x04u, 0x76u,
                                    0xc8u, 0x11u, 0x63u, 0x77u, 0xc9u, 0x20u, 0x00u},
                  16u) == 0);
    assert(memcmp(view + 0x17fd0u,
                  (const uint8_t[]){0x15u, 0xcau, 0xc9u, 0xc8u, 0x7au, 0x00u, 0xcau, 0xfeu, 0x00u,
                                    0xfeu, 0xfeu, 0x04u, 0x77u, 0xccu, 0xffu, 0xffu},
                  16u) == 0);
    assert(memcmp(view + 0x17fe0u, (const uint8_t[]){0x7au, 0x00u, 0xccu, 0xfeu}, 4u) == 0);
    assert(memcmp(view + 0x17fe4u,
                  (const uint8_t[]){0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}, 12u) == 0);

    /* Run the supplied reset vector through the real board/RISC path. This
     * reaches the two documented PCI identity/control MMIO writes and then
     * continues in the ROM loop; it does not load or inject guest microcode. */
    {
        uint8_t *vram = (uint8_t *)calloc(1u, 2u * 1024u * 1024u);
        rdv_board_bus *board = (rdv_board_bus *)calloc(1u, sizeof(*board));
        rdv_fabric_profile profile = {0};
        uint32_t value = 0u;
        assert(vram && board);
        profile.line_bytes = 16u;
        profile.shared_line_bytes = 16u;
        profile.i_sets = 16u;
        profile.d_sets = 16u;
        profile.banks = 4u;
        profile.bank_bit = 4u;
        profile.row_bit = 12u;
        profile.mclk_numerator = 1u;
        profile.mclk_denominator = 1u;
        profile.hit_cycles = 1u;
        profile.row_hit_mclks = 2u;
        profile.row_miss_mclks = 4u;
        profile.precharge_mclks = 2u;
        profile.burst_mclks = 2u;
        assert(rdv_board_bus_init(board, RDV_CHIP_V2200, vram, 2u * 1024u * 1024u, view,
                                  RDV_ROM_BYTES, &profile) == RDV_OK);
        assert(rdv_board_native_write(board, 0x48u, 1u, 0u) == RDV_OK);
        for (unsigned i = 0u; i < 128u; ++i)
            assert(rdv_board_tick(board) == RDV_OK);
        assert(!board->device.risc.faulted);
        assert(board->device.risc.retired >= 16u);
        assert(board->pci_config[0x2cu] == 0x63u);
        assert(board->pci_config[0x2du] == 0x11u);
        assert(board->pci_config[0x2eu] == 0x00u);
        assert(board->pci_config[0x2fu] == 0x20u);
        assert((board->pci_config[0x06u] & 0x20u) != 0u);
        assert(rdv_memory_write(&board->device.mem, 0xffe00704u, 4u, 0u) == RDV_OK);
        assert((board->pci_config[0x06u] & 0x20u) == 0u);
        assert(rdv_memory_read(&board->device.mem, 0xffe00700u, 4u, &value) ==
               RDV_ERR_UNIMPLEMENTED);
        /* Real BIOS reset followed by repeated StepRISC must preserve
         * the pending jump's delay slot across every held boundary. */
        assert(rdv_board_native_write(board, 0x48u, 1u, 3u) == RDV_OK);
        assert(rdv_board_native_write(board, 0x48u, 1u, 2u) == RDV_OK);
        for (unsigned instruction = 0u; instruction < 40u; ++instruction) {
            assert(rdv_board_native_write(board, 0x48u, 1u, 6u) == RDV_OK);
            for (unsigned clock = 0u; clock < 100u && board->risc_step_active; ++clock) {
                rdv_result rc = rdv_board_tick(board);
                if (rc != RDV_OK)
                    fprintf(stderr,
                            "ROM step %u error=%u pc=%08x D=%08x delay=%u/%08x fetch=%08x\n",
                            instruction, (unsigned)rc, board->device.risc.fault_pc,
                            board->device.risc.stage[RDV_D]->pc,
                            (unsigned)board->device.risc.delay_slot_pending,
                            board->device.risc.delay_slot_pc, board->device.risc.fetch_pc);
                assert(rc == RDV_OK);
            }
            assert(!board->risc_step_active && board->risc_held);
            assert(board->device.risc.retired == instruction + 1u);
        }
        rdv_board_bus_destroy(board);
        free(board);
        free(vram);
    }
    free(view);
    free(source);
}

int main(int argc, char **argv) {
    test_transform_contract();
    if (argc > 1)
        test_supplied_v2200_bios(argv[1]);
    puts("V2200 RISC EPROM view: PASS");
    return 0;
}
