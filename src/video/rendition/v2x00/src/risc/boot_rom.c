/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-088: software view hypothesis for the supplied V2200 EPROM.
 * The mapping is inferred from a plausible RISC reset vector in V2200.BIN;
 * silicon byte-lane and chip-select behavior has not been measured.
 */
#include "rdv2x/boot_rom.h"

static bool power_of_two(size_t n) {
    return n != 0u && (n & (n - 1u)) == 0u;
}

rdv_result rdv_boot_rom_expand_v2200(const uint8_t *source, size_t source_bytes, uint8_t *view,
                                     size_t view_bytes) {
    if (!source || !view || !power_of_two(source_bytes) || source_bytes < 4u ||
        source_bytes > RDV_ROM_BYTES || (source_bytes & 3u) != 0u || view_bytes != RDV_ROM_BYTES ||
        (RDV_ROM_BYTES % source_bytes) != 0u)
        return RDV_ERR_CONFIG;

    for (size_t offset = 0u; offset < RDV_ROM_BYTES; offset += 4u) {
        const size_t source_offset = offset & (source_bytes - 1u);
        view[offset] = source[source_offset + 3u];
        view[offset + 1u] = source[source_offset + 2u];
        view[offset + 2u] = source[source_offset + 1u];
        view[offset + 3u] = source[source_offset];
    }
    return RDV_OK;
}
