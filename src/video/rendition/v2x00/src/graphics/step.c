/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-035/038: V2200 SPEC §2.6 pp12, §3.5 p26.
 * Step is scalar/vector ADD plus explicit engine shadow update packet.
 * The q step requires an externally bound seed ROM: no fabricated values.
 */
#include "internal.h"
#include "rdv2x/seed_rom.h"

rdv_result rdv_graphics_step_x1(rdv_risc *r, rdv_latch *l) {
    uint8_t opcode = l->ir.opcode;

    if (opcode == 0xd1u || opcode == 0xd9u) {
        uint32_t scale, index;
        rdv_result rc = rdv_seed_rom_lookup(r, l->a, &l->seed_value, &index, &scale);
        if (rc != RDV_OK)
            return rc;
        l->seed_index = index;
        l->scale_value = scale;
        l->writes_seed = true;
    }

    /* Cnt is taken from the high half of the even S2 operand. */
    if (opcode == 0xd7u || opcode == 0xdfu) {
        l->writes_graphics_count = true;
        l->graphics_count_value = (uint16_t)(l->a >> 16u);
    }
    l->result = l->a + l->b;
    if (opcode >= 0xd8u)
        l->result_odd = l->a_odd + l->b_odd;
    return RDV_OK;
}
