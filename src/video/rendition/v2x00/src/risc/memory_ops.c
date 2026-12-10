/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-022: V2200 SPEC §2.4 p10. Explicit byte-lane write patterns,
 * BE load/store semantics, vector register pairing, prefetch requests.
 * Cache hit/miss and two-cycle store occupancy are NOT modeled here.
 */
#include "memory_internal.h"

static rdv_result store_byte(rdv_memory *m, uint32_t addr, uint32_t byte) {
    return rdv_memory_write(m, addr, 1u, byte & 255u);
}
rdv_result rdv_memory_instruction(rdv_risc *r, rdv_latch *s) {
    rdv_result rc;
    unsigned op = s->ir.opcode;
    uint32_t value;
    if (s->mem_done)
        return RDV_OK;
    if (op == 0x73u || op == 0x75u) {
        r->last_prefetch_address = s->prefetch_address;
        r->prefetch_requests++;
        if (r->prefetch) {
            rc = r->prefetch(r->prefetch_user, s->prefetch_address);
            if (rc != RDV_OK)
                return rc;
        }
    }
    if (op == 0x4eu || op == 0x4fu || op == 0x5fu) {
        if (!r->pixel_register_write)
            return RDV_ERR_UNIMPLEMENTED;
        /* V2200 Rev B §2.10 p19 & §4 p28: Pixel Engine state writes are
         * in-order with respect to active Triangle and Draw commands; the
         * current triangle/draw must finish before RISC mutates shared
         * pixel state (e.g. Pattern/PatOffset, FGColor, Pick). */
        rc = rdv_graphics_poll(r, &r->graphics_tri);
        if (rc != RDV_OK)
            return rc;
        rc = rdv_graphics_poll(r, &r->graphics_draw);
        if (rc != RDV_OK)
            return rc;
        rc = r->pixel_register_write(r->pixel_user, s->pixel_index, s->pixel_value);
        if (rc != RDV_OK)
            return rc;
        /* V2200 Rev B §2.10 & §4.9: spr FGColor (19) / FGColorRGB (27) in
         * Triangle mode also initialize the Triangle Engine A/R/G/B start
         * accumulators (a4=R, a5=A, a6=G, a7=B in 16.16 fixed point). */
        if (s->pixel_index == 19u || s->pixel_index == 27u) {
            const uint64_t rgb = (UINT64_C(1) << 4u) | (UINT64_C(1) << 6u) | (UINT64_C(1) << 7u);
            const uint64_t alpha = s->pixel_index == 19u ? (UINT64_C(1) << 5u) : 0u;
            const uint32_t iter_clear = s->pixel_index == 19u ? 0x0fu : 0x0du;
            r->triangle_shadow_iter_color &= ~iter_clear;
            if ((r->drawctl & 15u) == 11u) {
                const uint32_t v = s->pixel_value;
                r->triangle_shadow[4u] = ((v >> 16u) & 255u) << 16u;
                r->triangle_shadow[6u] = ((v >> 8u) & 255u) << 16u;
                r->triangle_shadow[7u] = (v & 255u) << 16u;
                if (alpha)
                    r->triangle_shadow[5u] = ((v >> 24u) & 255u) << 16u;
                r->triangle_shadow_valid |= rgb | alpha;
            } else {
                /* A newer direct pixel color supersedes old triangle values. */
                r->triangle_shadow_valid &= ~(rgb | alpha);
            }
        }
    }
    if (s->ir.desc->cls == RDV_IC_LOAD) {
        if (op == 0x74u || op == 0x75u) {
            rc = rdv_memory_read(r->memory, s->address, 4u, &value);
            if (rc != RDV_OK)
                return rc;
            s->result = value;
            rc = rdv_memory_read(r->memory, s->address + 4u, 4u, &value);
            if (rc != RDV_OK)
                return rc;
            s->result_odd = value;
        } else if (s->width) {
            rc = rdv_memory_read(r->memory, s->address, s->width, &value);
            if (rc != RDV_OK)
                return rc;
            s->result = value;
        }
    } else if (s->ir.desc->cls == RDV_IC_STORE) {
        switch (op) {
        case 0x78:
        case 0x79:
        case 0x7a:
            rc = rdv_memory_write(r->memory, s->address, s->width, s->b);
            if (rc != RDV_OK)
                return rc;
            break;
        case 0x7c: /* sv: consecutive BE dwords */
            rc = rdv_memory_write(r->memory, s->address, 4u, s->b);
            if (rc != RDV_OK)
                return rc;
            rc = rdv_memory_write(r->memory, s->address + 4u, 4u, s->b_odd);
            if (rc != RDV_OK)
                return rc;
            break;
        case 0x7d:   /* sy: Y byte lanes 0,2,4,6 of an 8-byte block */
        case 0x7e:   /* scr: chroma RED byte lanes 1,5,9,13 */
        case 0x7f: { /* scb: chroma BLUE byte lanes 3,7,11,15 */
            unsigned k, base = (op == 0x7d) ? 0u : (op == 0x7e) ? 1u : 3u;
            unsigned stride = (op == 0x7d) ? 2u : 4u;
            for (k = 0; k < 4; k++) {
                uint32_t off = base + k * stride;
                rc = store_byte(r->memory, s->address + off, s->b >> (24u - 8u * k));
                if (rc != RDV_OK)
                    return rc;
            }
            break;
        }
        default:
            return RDV_ERR_UNIMPLEMENTED;
        }
    }
    s->mem_done = true;
    return RDV_OK;
}
