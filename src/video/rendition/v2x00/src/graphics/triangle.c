/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-039: SPEC §2.10 pp16-20.
 * Triangle hardware samples shadowed register state and launches in X2.
 * Triangle rasterization is not part of the RISC core.
 */
#include "internal.h"

static void shadow_write(rdv_risc *r, rdv_latch *l, unsigned index, uint32_t value) {
    static const unsigned diffuse[3] = {4u, 6u, 7u};
    static const unsigned specular[3] = {8u, 10u, 11u};
    static const unsigned diffuse_dx[3] = {20u, 22u, 23u};
    static const unsigned specular_dx[3] = {24u, 26u, 27u};
    static const unsigned diffuse_dy[3] = {36u, 38u, 39u};
    static const unsigned specular_dy[3] = {40u, 42u, 43u};
    unsigned i;

    l->graphics.triangle_registers[index] = value;
    l->graphics.triangle_shadow_valid |= UINT64_C(1) << index;
    if (index >= 4u && index <= 7u)
        l->graphics.triangle_shadow_iter_color &= (uint8_t)~(1u << (index - 4u));
    if (!(r->drawctl & 0x4000u))
        return;

    /* RDV-EVID-086: mono mode replicates writes within each RGB register
     * class. dR2/dx/etc form a separate specular class from diffuse RGB. */
    for (i = 0u; i < 3u; ++i) {
        if (index == diffuse[i]) {
            l->graphics.triangle_registers[diffuse[0]] = value;
            l->graphics.triangle_registers[diffuse[1]] = value;
            l->graphics.triangle_registers[diffuse[2]] = value;
            l->graphics.triangle_shadow_valid |=
                (UINT64_C(1) << diffuse[0]) | (UINT64_C(1) << diffuse[1]) | (UINT64_C(1) << diffuse[2]);
            l->graphics.triangle_shadow_iter_color &= (uint8_t)~0x0du;
            return;
        }
        if (index == specular[i]) {
            l->graphics.triangle_registers[specular[0]] = value;
            l->graphics.triangle_registers[specular[1]] = value;
            l->graphics.triangle_registers[specular[2]] = value;
            return;
        }
        if (index == diffuse_dx[i]) {
            l->graphics.triangle_registers[diffuse_dx[0]] = value;
            l->graphics.triangle_registers[diffuse_dx[1]] = value;
            l->graphics.triangle_registers[diffuse_dx[2]] = value;
            return;
        }
        if (index == specular_dx[i]) {
            l->graphics.triangle_registers[specular_dx[0]] = value;
            l->graphics.triangle_registers[specular_dx[1]] = value;
            l->graphics.triangle_registers[specular_dx[2]] = value;
            return;
        }
        if (index == diffuse_dy[i]) {
            l->graphics.triangle_registers[diffuse_dy[0]] = value;
            l->graphics.triangle_registers[diffuse_dy[1]] = value;
            l->graphics.triangle_registers[diffuse_dy[2]] = value;
            return;
        }
        if (index == specular_dy[i]) {
            l->graphics.triangle_registers[specular_dy[0]] = value;
            l->graphics.triangle_registers[specular_dy[1]] = value;
            l->graphics.triangle_registers[specular_dy[2]] = value;
            return;
        }
    }
}

rdv_result rdv_graphics_triangle_x1(rdv_risc *r, rdv_latch *l) {
    l->result = l->a + l->b;
    l->result_odd = l->a_odd + l->b_odd;
    /* RDV-EVID-086: the vector ADD precedes launch and may supply the
     * final shadowed parameter pair (SPEC table 2.10a). */
    if (l->dest_physical >= 128u && l->dest_physical < 176u)
        shadow_write(r, l, l->dest_physical - 128u, l->result);
    if (l->dest_odd_physical >= 128u && l->dest_odd_physical < 176u)
        shadow_write(r, l, l->dest_odd_physical - 128u, l->result_odd);
    return RDV_OK;
}
