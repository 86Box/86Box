/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-085: V2200 Rev B sections 2.6-2.9 and 4.3-4.9.
 * RDV-EVID-086: section 2.10 hardware-register DDA coverage.
 * Functional integer renderer. This primitive handles one pixel; the wrapper
 * batches documented ideal parallel words. Other scheduling remains inferred.
 * Perspective, filtered/triangle textures, fog and AA primitives reject.
 * Fractional normalized arithmetic uses an explicit reconstruction policy,
 * described below; it is not a claim of silicon-exact product rounding.
 */
#include "rdv2x/pixel_registers.h"
#include "rdv2x/memory_fabric.h"
#include "rdv2x/seed_rom.h"
#include "internal.h"
#include "software_internal.h"
#ifdef RDV2X_THREADED_PIXELS
#include "software_pixel_batch.h"
#endif
#include <string.h>

enum { PX_X, PX_Y, PX_Z, PX_Q, PX_R, PX_A, PX_G, PX_B, PX_F, PX_U, PX_V, PX_I, PX_NONE = 255 };
static uint32_t component(uint32_t fixed) {
    int64_t v = (int32_t)fixed;
    if (v < 0)
        return 0u;
    if (v >= 255 * 65536)
        return 255u;
    return (uint32_t)v >> 16u;
}
static void finish_command(rdv_software_graphics *e) {
    e->active = false;
    e->completed_token = e->active_token;
}
static void color_shadow(rdv_software_graphics *e, unsigned field, uint32_t value) {
    rdv_pixel_registers *s = e->pixel_state;
    unsigned shift;
    uint32_t mask;
    if (!s)
        return;
    if (field == PX_R)
        shift = 16u;
    else if (field == PX_A)
        shift = 24u;
    else if (field == PX_G)
        shift = 8u;
    else if (field == PX_B)
        shift = 0u;
    else
        return;
    mask = 255u << shift;
    s->words[19] = (s->words[19] & ~mask) | (component(value) << shift);
    s->known_bits[19] |= mask;
    s->generation++;
    e->foreground_argb = true;
}
static unsigned texture_shadow_field(const rdv_software_graphics *e, unsigned field) {
    if ((field == PX_U || field == PX_V) && (e->pixel[1] & 0x400u))
        return field == PX_U ? PX_V : PX_U;
    return field;
}

static void capture_uv_mask(rdv_software_graphics *e, unsigned field) {
    const rdv_pixel_registers *s = e->pixel_state;
    unsigned coordinate = field == PX_U ? 0u : 1u;
    unsigned shift = coordinate * 16u;
    unsigned bit = 1u << coordinate;
    if (!s) {
        e->uv_mask_valid = (uint8_t)(e->uv_mask_valid & ~bit);
        return;
    }
    e->uv_mask[coordinate] = (e->pixel[2] >> shift) & 2047u;
    if ((s->known_bits[2] & (2047u << shift)) == (2047u << shift) && (s->known_bits[1] & 1024u))
        e->uv_mask_valid = (uint8_t)(e->uv_mask_valid | bit);
    else
        e->uv_mask_valid = (uint8_t)(e->uv_mask_valid & ~bit);
}
static void set_shadow(rdv_software_graphics *e, unsigned field, uint32_t value, uint32_t delta) {
    if (field == PX_NONE)
        return;
    field = texture_shadow_field(e, field);
    e->shadow[field] = value;
    e->shadow_valid |= 1u << field;
    if (field == PX_Z)
        e->z_overflow = ((value & 0xf8000000u) != 0u) && ((e->pixel[1] & 0x1000u) != 0u);
    if (field == PX_U || field == PX_V)
        capture_uv_mask(e, field);
    if (field == PX_X)
        e->x_negative = (delta >> 31u) != 0u;
    if (field == PX_U)
        e->u_negative = (delta >> 31u) != 0u;
    if (field == PX_V)
        e->v_negative = (delta >> 31u) != 0u;
    color_shadow(e, field, value);
}
static unsigned step_field(uint8_t opcode, unsigned odd, bool permissive) {
    static const uint8_t fields[8][2] = {{PX_X, PX_Y}, {PX_Q, PX_NONE},   {PX_R, PX_V},
                                         {PX_R, PX_U}, {PX_NONE, PX_F},   {PX_G, PX_B},
                                         {PX_Z, PX_A}, {PX_NONE, PX_NONE}};
    if (opcode == 0xd1u)
        return PX_Q;
    if (permissive && opcode == 0xd4u)
        return PX_F;
    return fields[opcode - 0xd0u][odd];
}
static rdv_result validate_step(const rdv_software_graphics *e, const rdv_graphics_packet *p) {
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    if (p->opcode < 0xd0u || p->opcode > 0xdfu || !rdv_graphics_step_mode_valid(e->risc, p))
        return RDV_ERR_CONFIG;
    if (p->opcode >= 0xd8u && ((p->source2 | p->source1 | p->destination) & 1u))
        return RDV_ERR_ALIGNMENT;
    if (!permissive &&
        ((p->opcode == 0xd4u && !(p->source2 & 1u)) || (p->opcode == 0xd7u && (p->source2 & 1u)) ||
         (p->opcode == 0xd0u && !(p->source2 & 1u) && (p->source1 & 1u)) ||
         (p->opcode == 0xd2u && (p->source2 & 1u) && !(p->source1 & 1u))))
        return RDV_ERR_ALIGNMENT;
    return RDV_OK;
}
static uint64_t shadow_field_triangle_bit(unsigned field) {
    switch (field) {
    case PX_Z: return UINT64_C(1) << 2u;
    case PX_Q: return UINT64_C(1) << 3u;
    case PX_R: return UINT64_C(1) << 4u;
    case PX_A: return UINT64_C(1) << 5u;
    case PX_G: return UINT64_C(1) << 6u;
    case PX_B: return UINT64_C(1) << 7u;
    case PX_F: return UINT64_C(1) << 9u;
    case PX_U: return UINT64_C(1) << 12u;
    case PX_V: return UINT64_C(1) << 13u;
    default: return 0u;
    }
}
uint64_t rdv_software_step_triangle_clear_mask(const rdv_software_graphics *e, uint8_t opcode,
                                               uint8_t s2) {
    const bool permissive = e && e->pixel_state && e->pixel_state->permissive_hardware;
    unsigned fields[2], n = 1u, i;
    uint64_t clear_mask = 0u;
    if (opcode < 0xd0u || opcode > 0xdfu)
        return 0u;
    if (opcode < 0xd8u) {
        fields[0] = step_field(opcode, s2 & 1u, permissive);
    } else {
        static const uint8_t vector[8][2] = {{PX_X, PX_Y}, {PX_Q, PX_U},      {PX_R, PX_V},
                                             {PX_R, PX_V}, {PX_Z, PX_V},      {PX_G, PX_B},
                                             {PX_Z, PX_A}, {PX_NONE, PX_NONE}};
        fields[0] = vector[opcode - 0xd8u][0];
        fields[1] = vector[opcode - 0xd8u][1];
        n = 2u;
    }
    for (i = 0u; i < n; ++i) {
        unsigned f = e ? texture_shadow_field(e, fields[i]) : fields[i];
        clear_mask |= shadow_field_triangle_bit(f);
        if (i == 0u && ((opcode == 0xd3u && !(s2 & 1u)) || opcode == 0xdbu)) {
            clear_mask |= shadow_field_triangle_bit(PX_G) | shadow_field_triangle_bit(PX_B);
        }
    }
    return clear_mask;
}
static rdv_result apply_step(rdv_software_graphics *e, const rdv_graphics_packet *p) {
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    unsigned fields[2], n = 1u, i;
    if (p->opcode < 0xd0u || p->opcode > 0xdfu)
        return RDV_ERR_CONFIG;
    if (p->opcode < 0xd8u)
        fields[0] = step_field(p->opcode, p->source2 & 1u, permissive);
    else {
        static const uint8_t vector[8][2] = {{PX_X, PX_Y}, {PX_Q, PX_U},      {PX_R, PX_V},
                                             {PX_R, PX_V}, {PX_Z, PX_V},      {PX_G, PX_B},
                                             {PX_Z, PX_A}, {PX_NONE, PX_NONE}};
        fields[0] = vector[p->opcode - 0xd8u][0];
        fields[1] = vector[p->opcode - 0xd8u][1];
        n = 2u;
    }
    if (!permissive &&
        ((p->opcode == 0xd4u && !(p->source2 & 1u)) || (p->opcode == 0xd7u && (p->source2 & 1u))))
        return RDV_ERR_ALIGNMENT;
    for (i = 0u; i < n; ++i) {
        unsigned f = fields[i];
        set_shadow(e, f, p->operands[1][i], p->operands[2][i]);
        if ((p->opcode == 0xd3u && !(p->source2 & 1u)) || p->opcode == 0xdbu) {
            if (i == 0u) {
                set_shadow(e, PX_G, p->operands[1][i], 0u);
                set_shadow(e, PX_B, p->operands[1][i], 0u);
            }
        }
    }
    if (e->risc) {
        const uint64_t clear_mask =
            rdv_software_step_triangle_clear_mask(e, p->opcode, p->source2);
        e->risc->triangle_shadow_valid &= ~clear_mask;
        e->risc->triangle_shadow_iter_color &= ~(uint32_t)((clear_mask >> 4u) & 0x0fu);
    }
    return RDV_OK;
}
/* Each table is the documented DrawCtl mapping, not a host vertex format. */
static void parameter_fields(const rdv_graphics_packet *p, uint8_t fields[10]) {
    static const uint8_t pair1[16][2] = {
        {PX_X, PX_NONE}, {PX_Q, PX_NONE}, {PX_X, PX_Y}, {PX_Q, PX_Y},
        {PX_X, PX_U},    {PX_Q, PX_U},    {PX_X, PX_R}, {PX_Q, PX_R},
        {PX_X, PX_A},    {PX_Q, PX_A},    {PX_Z, PX_X}, {PX_NONE, PX_NONE},
        {PX_X, PX_F},    {PX_Q, PX_F},    {PX_Y, PX_U}, {PX_Q, PX_U}};
    static const uint8_t pair2[32][2] = {
        {PX_G, PX_B},    {PX_Z, PX_A},    {PX_Z, PX_NONE}, {PX_NONE, PX_F}, {PX_Z, PX_F},
        {PX_NONE, PX_NONE}, {PX_R, PX_F}, {PX_R, PX_A},    {PX_X, PX_V},    {PX_Y, PX_V},
        {PX_R, PX_V},    {PX_NONE, PX_V}, {PX_I, PX_V},    {PX_Z, PX_V},    {PX_A, PX_V},
        {PX_Z, PX_U},    {PX_G, PX_B},    {PX_Z, PX_A},    {PX_Z, PX_NONE}, {PX_NONE, PX_F},
        {PX_Z, PX_F},    {PX_F, PX_V},    {PX_R, PX_F},    {PX_R, PX_A},    {PX_R, PX_NONE},
        {PX_Z, PX_R},    {PX_NONE, PX_A}, {PX_F, PX_A},    {PX_I, PX_NONE}, {PX_Z, PX_I},
        {PX_I, PX_A},    {PX_I, PX_F}};
    static const uint8_t pair3[16][2] = {
        {PX_G, PX_B},    {PX_Z, PX_A},       {PX_Z, PX_NONE}, {PX_NONE, PX_F},
        {PX_Z, PX_F},    {PX_NONE, PX_NONE}, {PX_R, PX_F},    {PX_R, PX_A},
        {PX_R, PX_NONE}, {PX_Z, PX_R},       {PX_NONE, PX_A}, {PX_F, PX_A},
        {PX_I, PX_NONE}, {PX_Z, PX_I},       {PX_I, PX_A},    {PX_I, PX_F}};
    unsigned a = p->drawctl & 15u, b = (p->drawctl >> 4u) & 31u;
    unsigned c = (p->drawctl >> 9u) & 15u, d = (p->drawctl >> 13u) & 7u;
    memcpy(fields, pair1[a], 2u);
    memcpy(fields + 2, pair2[b], 2u);
    memcpy(fields + 4, pair3[c], 2u);
    memcpy(fields + 6, pair3[d], 2u);
    fields[8] = PX_G;
    fields[9] = PX_B;
}
static bool source_format_valid(unsigned format) {
    return rdv_software_format_bytes(format) != 0u || (format >= 8u && format <= 10u) || format == 13u;
}

static unsigned timed_texel_bytes(const rdv_software_graphics *e) {
    if (!e->src_func)
        return 0u;
    if (e->src_fmt >= 8u && e->src_fmt <= 10u)
        return 1u; /* Up to one byte per indexed fetch. */
    return e->src_fmt == 13u ? 4u : rdv_software_format_bytes(e->src_fmt);
}

static bool timed_color_read(const rdv_software_graphics *e) {
    const uint32_t mask = e->pixel[7] & e->full_mask;
    return mask && !e->dst_rd_disable && (e->read_dst_base || mask != e->full_mask);
}

unsigned rdv_software_rdraw_bus_bytes(const rdv_software_graphics *e) {
    if (e->all_scissored)
        return 0u;
    unsigned bytes = timed_texel_bytes(e) * (e->src_filter ? 4u : 1u);
    if (e->zmode != 7u)
        bytes += 2u * ((e->zmode != 0u) + e->zwrite);
    if (e->pixel[7] & e->full_mask)
        bytes += e->bytes_per_pixel * (1u + timed_color_read(e));
    return bytes;
}

/* Explicit reconstruction policy where RevB specifies normalized equations
 * without product precision: sum exact integer products, then round once to
 * nearest /255 (ties are impossible for an odd denominator). Not silicon
 * validated. This policy also defines Decal/Modulate texture quantization. */
/* Table 4.4 p33: blend factors 0..11 and 15 (BlendAddSignedSrc/Dst) are defined;
 * values 12..14 are reserved/undefined. */
static bool blend_factor_supported(unsigned factor) {
    return factor <= 11u || factor == 15u;
}
static bool known(const rdv_pixel_registers *s, unsigned index, uint32_t mask) {
    return s->permissive_hardware || (s->known_bits[index] & mask) == mask;
}
static uint32_t draw_stride_bytes(uint32_t stride, unsigned shift) {
    static const uint16_t first[8] = {0u, 256u, 512u, 1024u, 4u, 768u, 576u, 1152u};
    static const uint16_t second[8] = {0u, 16u, 32u, 64u, 128u, 1024u, 2048u, 4096u};
    return (uint32_t)first[(stride >> shift) & 7u] + second[(stride >> (shift + 4u)) & 7u];
}
static int32_t scissor_min(uint32_t value, const rvux_pixel_config *cfg) {
    const uint32_t sign = 1u << (cfg->scissor_min_bits - 1u);
    const uint32_t field = (value >> 16u) & (sign * 2u - 1u);
    return cfg->scissor_min_signed && (field & sign) ?
               (int32_t)field - (int32_t)(sign * 2u) : (int32_t)field;
}

static int32_t scissor_end(uint32_t value, const rvux_pixel_config *cfg, bool cap) {
    const uint32_t end = value & ((1u << cfg->scissor_max_bits) - 1u);
    return (int32_t)(cap && cfg->coordinate_limit && end > cfg->coordinate_limit ?
                        cfg->coordinate_limit : end);
}

static rdv_result validate_pixel(rdv_software_graphics *e) {
    const rdv_pixel_registers *s = e->pixel_state;
    const rvux_pixel_config *cfg = &e->risc->profile.pixel;
    const bool permissive = s && s->permissive_hardware;
    uint32_t sm = e->pixel[1], dm = e->pixel[5];
    if (e->parallel) {
        const uint32_t operations = cfg->parallel_operations;
        if (!(operations & RVUX_PARALLEL_BLEND))
            dm &= ~0x80000u;
        if (!(operations & RVUX_PARALLEL_FOG))
            dm &= ~0x200000u;
        if (!(operations & RVUX_PARALLEL_YUV))
            dm &= ~0x40000u;
        if (!(operations & RVUX_PARALLEL_DEPTH)) {
            dm &= ~0x17000u;
            sm &= ~0x1000u;
        }
        if (!(operations & RVUX_PARALLEL_ALPHA_TEST))
            dm &= ~0x2000000u;
    }
    const uint32_t scissor_fields = (((1u << cfg->scissor_min_bits) - 1u) << 16u) |
                                     ((1u << cfg->scissor_max_bits) - 1u);
    unsigned fmt, source_function;
    e->native_point_copy = false;
    if (!s)
        return RDV_ERR_UNIMPLEMENTED;
    /* RDV-EVID-093: a known empty window proves every pixel invisible.
     * This does not supply defaults for unknown source/destination modes.
     * Parameterized iteration and pattern offset still have architectural
     * effects; parallel lane budgeting needs a real destination format. */
    if (e->packet.kind == RDV_IC_DRAW && !e->parallel && known(s, 14u, scissor_fields) &&
        known(s, 15u, scissor_fields) &&
        (scissor_min(e->pixel[14], cfg) >= scissor_end(e->pixel[14], cfg, false) ||
         scissor_min(e->pixel[15], cfg) >= scissor_end(e->pixel[15], cfg, false))) {
        if (!known(s, 12u, 0x1001fu) || ((e->pixel[12] & 0x10000u) && !known(s, 13u, 31u)))
            return RDV_ERR_UNIMPLEMENTED;
        e->all_scissored = true;
        e->bytes_per_pixel = 0u;
        return RDV_OK;
    }
    if (!permissive &&
        (!known(s, 1u, 0x3feffu) || !known(s, 3u, 0x7700u) || !known(s, 4u, UINT32_MAX) ||
         !known(s, 5u, 0x3fd7fffu) || !known(s, 6u, 15u) || !known(s, 7u, UINT32_MAX) ||
         !known(s, 12u, 0x3001fu) || !known(s, 14u, scissor_fields) ||
         !known(s, 15u, scissor_fields)))
        return RDV_ERR_UNIMPLEMENTED;
    /* Fractional products use the declared nearest-/255 reconstruction
     * policy. Unsupported saturation/signed-add factor semantics reject. */
    source_function = (e->pixel[1] >> 4u) & 7u;
    if (source_function == 0u) {
        /* §4.14 p36: ChromaKey is illegal when SrcFunc == 0. Other texture-only
         * SrcMode bits (SrcFilter, SwapUV, SrcBGR, UClamp, VClamp, etc.) have
         * no effect when texturing is disabled. */
        if (!permissive && (e->pixel[1] & (0x800u | ~0x3feffu)))
            return RDV_ERR_UNIMPLEMENTED;
        if (!known(s, 19u, UINT32_MAX))
            return RDV_ERR_UNIMPLEMENTED;
    } else if (source_function <= 3u) {
        /* Affine/perspective direct-color, 4-bit indexed, or YUV source. U/V
         * masks are captured when coordinates arrive, per SPEC §4.2. */
        unsigned source_format = e->pixel[1] & 15u;
        if (!source_format)
            source_format = e->pixel[6] & 15u;
        if (e->parallel) {
            /* Parallel source lanes are copied in native destination format
             * with optional ChromaKey (§4.14 pp36-37). */
            if (!permissive &&
                (source_function != 1u || (e->pixel[1] & ~0x800u) != 0x10u ||
                 !source_format_valid(e->pixel[6] & 15u) || e->uv_mask_valid != 3u ||
                 e->uv_mask[0] != 2047u || e->uv_mask[1] != 2047u))
                return RDV_ERR_UNIMPLEMENTED;
        } else if ((!permissive && (e->pixel[1] & ~0x3feffu)) ||
                   !source_format_valid(source_format)) {
            if (!permissive)
                return RDV_ERR_UNIMPLEMENTED;
            e->pixel[1] &= ~0x70u;
            source_function = 0u;
        }
        if (source_function != 0u) {
            if (!known(s, 0u, UINT32_MAX) || !known(s, 3u, 0x77u))
                return RDV_ERR_UNIMPLEMENTED;
            if (!permissive && source_format >= 8u && source_format <= 10u) {
                unsigned i;
                for (i = 32u; i <= 39u; ++i)
                    if (!known(s, i, UINT32_MAX))
                        return RDV_ERR_UNIMPLEMENTED;
            }
            if (e->packet.kind == RDV_IC_TRIANGLE && e->uv_mask_valid != 3u)
                return RDV_ERR_UNIMPLEMENTED;
            /* §4.14 p36-37: ChromaKey is valid for direct-color, parallel, and
             * YUV (13) formats; only 4-bit indexed (8..10) is unsupported. */
            if ((e->pixel[1] & 0x800u) &&
                (!source_format || (!permissive && source_format >= 8u && source_format <= 10u) ||
                 !known(s, 23u, UINT32_MAX) || !known(s, 26u, UINT32_MAX)))
                return RDV_ERR_UNIMPLEMENTED;
            if (!permissive && (e->pixel[1] & 0x4000u) && !(e->pixel[1] & 0x800u))
                return RDV_ERR_CONFIG;
            if (source_function != 1u && !known(s, 19u, UINT32_MAX))
                return RDV_ERR_UNIMPLEMENTED;
        }
    } else if (!permissive)
        return RDV_ERR_UNIMPLEMENTED;
    if (!permissive && (e->pixel[5] & ~0x03fd7fffu))
        return RDV_ERR_UNIMPLEMENTED;
    if (!permissive && (e->pixel[5] & 0x80000u)) {
        unsigned src = (e->pixel[5] >> 4u) & 15u, dst = (e->pixel[5] >> 8u) & 15u;
        if (!blend_factor_supported(src) || !blend_factor_supported(dst))
            return RDV_ERR_UNIMPLEMENTED;
    }
    if ((e->pixel[5] & 0x800000u) && !permissive &&
        (!s->dst_color_valid || !known(s, 22u, UINT32_MAX)))
        return RDV_ERR_UNIMPLEMENTED;
    if ((e->pixel[5] & 0x2000000u) && !known(s, 29u, 255u))
        return RDV_ERR_UNIMPLEMENTED;
    if ((e->pixel[5] & 0x200000u) &&
        (!known(s, 21u, 0x00ffffffu) ||
         (e->packet.kind == RDV_IC_TRIANGLE
              ? (!(e->packet.drawctl & 0x800u) && !(e->shadow_valid & (1u << PX_F)))
              : !(e->shadow_valid & (1u << PX_F)))))
        return RDV_ERR_UNIMPLEMENTED;
    /* §4.15 p37: YUV2RGB converts any source color using FogColor and YUVContrast. */
    if ((e->pixel[5] & 0x40000u) && (!known(s, 21u, 0x00ffffffu) || !known(s, 24u, 255u)))
        return RDV_ERR_UNIMPLEMENTED;
    /* §4.1 p30: SpecularEn applies to Triangle Engine primitives; the
     * constant SpecColor is only needed without interpolated specular RGB. */
    if ((e->pixel[1] & 0x20000u) && e->packet.kind == RDV_IC_TRIANGLE &&
        !(e->packet.drawctl & 0x400u) && !known(s, 30u, 0x00ffffffu))
        return RDV_ERR_UNIMPLEMENTED;
    if (!permissive && (e->pixel[5] & 0x40000u) && (e->pixel[5] & (0x80000u | 0x200000u)))
        return RDV_ERR_CONFIG;
    if ((dm & 0x17000u) && (!known(s, 16u, UINT32_MAX) || !known(s, 3u, 0x770000u)))
        return RDV_ERR_UNIMPLEMENTED;
    if ((sm & 0x1000u) && e->packet.kind != RDV_IC_TRIANGLE &&
        !(e->shadow_valid & (1u << PX_Z)))
        return RDV_ERR_UNIMPLEMENTED;
    if (!permissive && e->parallel && (e->pixel[5] & 0x01000000u) && (e->pixel[6] & 15u) != 12u)
        return RDV_ERR_UNIMPLEMENTED;
    if (e->pixel[4] & 3u) {
        if (!permissive)
            return RDV_ERR_ALIGNMENT;
        e->pixel[4] &= ~3u;
    }
    fmt = e->pixel[6] & 15u;
    e->bytes_per_pixel = rdv_software_format_bytes(fmt);
    if (!e->bytes_per_pixel) {
        if (!permissive)
            return RDV_ERR_CONFIG;
        e->all_scissored = true;
        return RDV_OK;
    }
    if (!permissive && e->parallel && (e->pixel[5] & 0x02997000u))
        return RDV_ERR_UNIMPLEMENTED;
    if ((e->pixel[5] & 0x100000u) && !known(s, 17u, 0x33u))
        return RDV_ERR_UNIMPLEMENTED;
    if ((e->pixel[12] & 0x10000u) && (!known(s, 8u, UINT32_MAX) || !known(s, 13u, 31u) ||
                                      ((e->pixel[12] & 0x20000u) && !known(s, 20u, UINT32_MAX))))
        return RDV_ERR_UNIMPLEMENTED;
    e->src_stride = draw_stride_bytes(e->pixel[3], 0u);
    e->dst_stride = draw_stride_bytes(e->pixel[3], 8u);
    e->z_stride = draw_stride_bytes(e->pixel[3], 16u);
    {
        const unsigned sf = sm & 15u;
        const size_t lb = e->risc && e->risc->memory ? e->risc->memory->local_bytes : 0u;
        e->scissor_x0 = scissor_min(e->pixel[14], cfg);
        e->scissor_x1 = scissor_end(e->pixel[14], cfg, true);
        e->scissor_y0 = scissor_min(e->pixel[15], cfg);
        e->scissor_y1 = scissor_end(e->pixel[15], cfg, true);
        e->src_fmt = (uint8_t)(sf ? sf : fmt);
        e->src_func = (uint8_t)((sm >> 4u) & 7u);
        e->dst_fmt = (uint8_t)fmt;
        e->zmode = (uint8_t)((dm >> 12u) & 7u);
        e->rop_mode = (uint8_t)(dm & 15u);
        e->pat_en = (e->pixel[12] & 0x10000u) != 0u;
        e->zwrite = (dm & 0x10000u) != 0u;
        e->yuv_en = (dm & 0x40000u) != 0u;
        e->blend_en = (dm & 0x80000u) != 0u;
        e->dither_en = (dm & 0x100000u) != 0u;
        e->fog_en = (dm & 0x200000u) != 0u;
        e->dst_nopad = (dm & 0x400000u) != 0u;
        e->dst_rd_disable = (dm & 0x800000u) != 0u;
        e->dst_bgr = (dm & 0x1000000u) != 0u;
        e->alpha_test_en = (dm & 0x2000000u) != 0u;
        e->src_filter = (sm & 0x80u) != 0u;
        e->src_nopad = (sm & 0x200u) != 0u;
        e->swap_uv = e->packet.kind == RDV_IC_TRIANGLE && (sm & 0x400u) != 0u;
        e->chroma_en = (sm & 0x800u) != 0u;
        e->z_scissor_en = (sm & 0x1000u) != 0u;
        e->src_bgr = (sm & 0x2000u) != 0u;
        e->u_clamp = (sm & 0x8000u) != 0u;
        e->v_clamp = (sm & 0x10000u) != 0u;
        e->spec_en = (sm & 0x20000u) != 0u && e->packet.kind == RDV_IC_TRIANGLE;
        e->persp_en = (e->packet.kind == RDV_IC_TRIANGLE && (e->packet.drawctl & 0x20u)) ||
                      (e->packet.kind == RDV_IC_DRAW && !e->parallel && (e->packet.drawctl & 1u));
        /* Successive passes may triangulate the same surface differently.
         * The resulting depth gradients can straddle a 16-bit Z boundary.
         * The compatibility tolerance applies only to perspective textured triangles
         * with the read-only DstColor × SrcColor blend and a LEQUAL comparison. */
        if (e->multipass_depth_tolerance && e->packet.kind == RDV_IC_TRIANGLE &&
            (e->packet.triangle_registers[32] & 0xeu) == 0u &&
            (e->packet.drawctl & 0x30u) == 0x30u && e->src_func && e->blend_en &&
            !e->zwrite && !e->dst_rd_disable && e->zmode == 3u &&
            ((dm >> 4u) & 255u) == 0x60u)
            e->zmode = RDV_Z_LEQUAL_PLUS_ONE;
        e->full_mask =
            e->bytes_per_pixel == 4u ? UINT32_MAX : (1u << (e->bytes_per_pixel * 8u)) - 1u;
        e->local_pow2 = e->risc && e->risc->memory && e->risc->memory->local && lb >= 16u &&
                        (lb & (lb - 1u)) == 0u;
        e->local_mask = e->local_pow2 ? (uint32_t)(lb - 1u) : 0u;
        e->need_dst_base =
            (e->rop_mode != 0u && e->rop_mode != 3u && e->rop_mode != 12u && e->rop_mode != 15u) ||
            (e->blend_en &&
             (((dm >> 4u) & 15u) == 0u || ((dm >> 4u) & 15u) == 1u || ((dm >> 4u) & 15u) == 4u ||
              ((dm >> 4u) & 15u) == 5u || ((dm >> 4u) & 15u) == 8u || ((dm >> 4u) & 15u) == 9u ||
              ((dm >> 8u) & 15u) != 6u));
        e->read_dst_base = e->need_dst_base && !e->dst_rd_disable;
        e->early_z_safe = !e->parallel && !e->alpha_test_en && e->zmode != 0u && e->zmode != 7u &&
                          permissive && e->local_pow2;
        /* Same-format point copies round-trip the native color exactly.
         * With SrcNoPad the dither add stays below the quantization step. */
        e->native_point_copy = !rdv_has_custom_pixel_timing(e) && permissive && e->local_pow2 &&
                               e->packet.kind == RDV_IC_DRAW &&
                               !e->parallel && e->src_func == 1u && e->src_fmt == e->dst_fmt &&
                               !e->src_filter && !e->persp_en && !e->u_clamp && !e->v_clamp &&
                               (!e->chroma_en || !(sm & 0x4000u)) &&
                               e->src_bgr == e->dst_bgr && !e->pat_en &&
                               !e->zmode && !e->zwrite && !e->yuv_en &&
                               !e->fog_en && !e->blend_en && e->rop_mode == 12u &&
                               (!e->dither_en || e->src_nopad || fmt == 2u || fmt == 3u || fmt == 12u) &&
                               e->pixel[7] == UINT32_MAX;
    }
    return RDV_OK;
}
static int32_t ceil_fixed(uint32_t word) {
    int64_t v = (int32_t)word;
    return (int32_t)(v >= 0 ? (v + 65535) / 65536 : v / 65536);
}
static int32_t floor_fixed(uint32_t word) {
    int64_t v = (int32_t)word;
    return (int32_t)(v >= 0 ? v / 65536 : -((-v + 65535) / 65536));
}

static bool reuse_scalar_modes(const rdv_software_graphics *e, const rdv_graphics_packet *p) {
    if (!e->scalar_modes_valid || e->packet.kind != p->kind || e->packet.opcode != p->opcode ||
        e->packet.drawctl != p->drawctl || !e->risc || !e->risc->memory || !e->pixel_state)
        return false;
    if (p->kind == RDV_IC_TRIANGLE) {
        if (e->multipass_depth_tolerance != e->scalar_modes_multipass)
            return false;
        if (e->multipass_depth_tolerance &&
            ((e->packet.triangle_registers[32] & 0xeu) != (p->triangle_registers[32] & 0xeu)))
            return false;
        if (e->fog_en && !(p->drawctl & 0x800u) && !(e->shadow_valid & (1u << PX_F)))
            return false;
    } else if (p->kind == RDV_IC_DRAW) {
        if (e->fog_en && !(e->shadow_valid & (1u << PX_F)))
            return false;
        if (e->z_scissor_en && !(e->shadow_valid & (1u << PX_Z)))
            return false;
    } else {
        return false;
    }
    const rdv_memory *m = e->risc->memory;
    if (!m->local || m->local_bytes != (uint64_t)e->local_mask + 1u)
        return false;
    if (e->scalar_modes_generation && e->pixel_state->generation == e->scalar_modes_generation)
        return true;
    const uint32_t *current = e->pixel_state->words;
    /* A source-format change is caught in the common register block.
     * Only indexed draws consume the eight palette SPRs that follow it. */
#if defined(__x86_64__) || defined(_M_X64)
    __m128i changed = _mm_setzero_si128();
    for (unsigned i = 0u; i < RDV_PIXEL_TEX4_PALETTE_FIRST; i += 4u) {
        const __m128i old = _mm_loadu_si128((const __m128i *)(const void *)(e->pixel + i));
        const __m128i now = _mm_loadu_si128((const __m128i *)(const void *)(current + i));
        changed = _mm_or_si128(changed, _mm_xor_si128(old, now));
    }
    if (_mm_movemask_epi8(_mm_cmpeq_epi32(changed, _mm_setzero_si128())) != 0xffff)
        return false;
#else
    if (memcmp(e->pixel, current, RDV_PIXEL_TEX4_PALETTE_FIRST * sizeof(*current)) != 0)
        return false;
#endif
    return e->src_fmt < 8u || e->src_fmt > 10u ||
           memcmp(e->pixel + RDV_PIXEL_TEX4_PALETTE_FIRST,
                  current + RDV_PIXEL_TEX4_PALETTE_FIRST, 8u * sizeof(*current)) == 0;
}

static inline void begin_draw(rdv_software_graphics *dst, const rdv_graphics_packet *p) {
    if (dst->pixel_state) {
        if (dst->foreground_write_count != dst->pixel_state->write_count[19] ||
            dst->foreground_rgb_write_count != dst->pixel_state->write_count[27])
            dst->foreground_argb = false;
        dst->foreground_write_count = dst->pixel_state->write_count[19];
        dst->foreground_rgb_write_count = dst->pixel_state->write_count[27];
    }
    if (p != &dst->packet)
        dst->packet = *p;
    dst->draw_writes_z = p->kind == RDV_IC_TRIANGLE;
    dst->position = 0u;
    dst->pixel_clock_wait = false;
    dst->parallel = p->kind == RDV_IC_DRAW && p->opcode < 0xf0u;
    /* Rev B §4.9 defines single-pixel FGColor as ARGB8888 independently of
     * destination format; parallel draws retain their packed native lanes.
     * MonoSourceBlt also confirms converted 8888 FG/BG before scalar line and
     * triangle operations. Snapshot this interpretation per packet. */
    dst->foreground_snapshot_argb =
        !dst->parallel && (p->kind == RDV_IC_DRAW || p->kind == RDV_IC_TRIANGLE);
    dst->resetting = p->opcode == 0xe4u || p->opcode == 0xe5u;
    dst->all_scissored = false;
    dst->q_pipelined = false;
    dst->next_q = 0u;
}

static inline void load_draw_shadows(rdv_software_graphics *e) {
    memcpy(e->draw_values, e->shadow, sizeof(e->shadow));
    memset(e->draw_values + 11u, 0, 4u * sizeof(e->draw_values[0]));
    memset(e->draw_delta, 0, sizeof(e->draw_delta));
}

static inline void save_draw_origin(rdv_software_graphics *e) {
    e->initial_x = e->draw_values[PX_X];
    e->initial_y = e->draw_values[PX_Y];
    e->initial_q = e->draw_values[PX_Q];
    e->initial_u = e->draw_values[PX_U];
    e->initial_v = e->draw_values[PX_V];
}

static rdv_result submit_draw(rdv_software_graphics *dst, const rdv_graphics_packet *p,
                              uint64_t *token, bool in_place) {
    rdv_result rc;
    unsigned i;
    uint8_t fields[10];
    const bool cacheable_modes =
        in_place && (p->kind == RDV_IC_TRIANGLE || (p->kind == RDV_IC_DRAW && p->opcode >= 0xf0u));
    const bool reuse_modes = cacheable_modes && reuse_scalar_modes(dst, p);
    dst->scalar_modes_valid = false;
    begin_draw(dst, p);
    {
        if (dst->pixel_state) {
            /* SrcMask and SwapUV take effect when a coordinate reaches the engine. */
            if (!reuse_modes) {
                memcpy(dst->pixel, dst->pixel_state->words, 40u * sizeof(dst->pixel[0]));
                dst->span_palette_valid = false;
            }
            if (((dst->pixel[1] >> 4u) & 7u) != 0u) {
                if (p->kind == RDV_IC_TRIANGLE) {
                    capture_uv_mask(dst, PX_U);
                    capture_uv_mask(dst, PX_V);
                } else if (dst->parallel) {
                    /* Live 2D BitBlt microcode changes SrcMask without re-stepping V. */
                    if (in_place)
                        capture_uv_mask(dst, PX_V);
                    if (in_place || !dst->resetting)
                        capture_uv_mask(dst, PX_U);
                    if (!dst->resetting)
                        dst->shadow_valid |= 1u << PX_U;
                } else if (in_place && p->parameter_pairs == 1u && p->drawctl == 4u &&
                           ((dst->pixel[1] == 0x12u && (dst->pixel[6] & 15u) == 2u &&
                             dst->pixel[2] == 0xffu) ||
                            (dst->pixel[1] >= 0x18u && dst->pixel[1] <= 0x1au &&
                             dst->pixel[2] == 0xfu))) {
                    /* BltDIB4/8 sends X/U for a single indexed row without re-stepping V. */
                    capture_uv_mask(dst, PX_V);
                }
            }
        }
        if (!reuse_modes) {
            rc = validate_pixel(dst);
            if (rc != RDV_OK)
                return rc;
        } else if (p->kind == RDV_IC_TRIANGLE && dst->src_func && dst->uv_mask_valid != 3u) {
            return RDV_ERR_UNIMPLEMENTED;
        }
        if (p->kind == RDV_IC_DRAW) {
            if ((p->drawctl & 15u) == 11u)
                return RDV_ERR_CONFIG;
            if (dst->parallel && p->opcode != 0xe0u && p->opcode != 0xe1u && p->opcode != 0xe4u &&
                p->opcode != 0xe5u)
                return RDV_ERR_CONFIG;
            if (!dst->parallel) {
                unsigned pairs;
                switch (p->opcode) {
                case 0xf0u:
                case 0xf1u:
                    pairs = 1u;
                    break;
                case 0xf2u:
                case 0xf3u:
                    pairs = 2u;
                    break;
                case 0xf8u:
                case 0xf9u:
                    pairs = 3u;
                    break;
                case 0xfau:
                case 0xfbu:
                    pairs = 4u;
                    break;
                case 0xfcu:
                case 0xfdu:
                    pairs = 5u;
                    break;
                default:
                    return RDV_ERR_CONFIG;
                }
                if (p->parameter_pairs != pairs)
                    return RDV_ERR_CONFIG;
                /* Rev B §2.9: pair1=14 is legal vertical Y/U iteration.
                 * Odd pair1 values iterate Q; these demand at least two
                 * pairs and a preceding step q to prime the pixel pipe. */
                if ((p->drawctl & 1u) && (pairs < 2u || !(dst->shadow_valid & (1u << PX_Q))))
                    return RDV_ERR_CONFIG;
                if (!in_place && ((pairs >= 2u && ((p->drawctl >> 4u) & 31u) < 8u) ||
                                  (pairs >= 3u && ((p->drawctl >> 9u) & 15u) == 5u) ||
                                  (pairs >= 4u && ((p->drawctl >> 13u) & 7u) == 5u)))
                    return RDV_ERR_CONFIG;
            }
            dst->initial_count = p->count & 65535u;
            dst->draw_remaining = p->repeated ? dst->initial_count : 1u;
            if (!dst->initial_count || (!dst->parallel && dst->initial_count >= 32768u))
                dst->draw_remaining = 0u;
            load_draw_shadows(dst);
            if (dst->parallel) {
                if ((dst->shadow_valid & 3u) != 3u)
                    return RDV_ERR_UNIMPLEMENTED;
                if (((dst->pixel[1] >> 4u) & 7u) != 0u &&
                    ((dst->shadow_valid & ((1u << PX_U) | (1u << PX_V))) !=
                         ((1u << PX_U) | (1u << PX_V)) ||
                     dst->uv_mask_valid != 3u))
                    return RDV_ERR_UNIMPLEMENTED;
                if (!in_place && (dst->pixel[12] & 0x10000u) &&
                    (dst->x_negative || (dst->pixel[12] & 31u) + 1u < 8u / dst->bytes_per_pixel))
                    return RDV_ERR_UNIMPLEMENTED;
                if (!dst->resetting) {
                    dst->draw_values[PX_U] = p->operands[1][1];
                    dst->draw_delta[PX_U] = p->operands[2][1];
                }
                if (dst->resetting)
                    dst->draw_values[PX_Y] = p->operands[1][1];
                dst->draw_delta[PX_X] = dst->x_negative ? 0xffff0000u : 65536u;
                if (!p->repeated && dst->draw_remaining) {
                    unsigned n = rdv_parallel_pixels_to_boundary(
                        rdv_parallel_word_lanes(dst->bytes_per_pixel), dst->draw_values[PX_X],
                        dst->x_negative);
                    dst->draw_remaining = n < dst->initial_count ? n : dst->initial_count;
                }
            } else {
                uint32_t present = dst->shadow_valid;
                uint32_t explicit_fields = 0u;
                unsigned p1 = p->drawctl & 15u;
                dst->draw_iterates_color = false;
                if (p->parameter_pairs == 1u && p1 == 4u) {
                    /* Table 2.9c: X/U, with SwapUV applied as U arrives. */
                    const unsigned uv = texture_shadow_field(dst, PX_U);
                    dst->draw_fields[0] = PX_X;
                    dst->draw_fields[1] = PX_U;
                    dst->draw_values[PX_X] = p->operands[1][0];
                    dst->draw_delta[PX_X] = p->operands[2][0];
                    dst->draw_values[uv] = p->operands[1][1];
                    dst->draw_delta[uv] = p->operands[2][1];
                    capture_uv_mask(dst, uv);
                    present |= (1u << PX_X) | (1u << uv);
                } else {
                    parameter_fields(p, fields);
                    memcpy(dst->draw_fields, fields, sizeof(dst->draw_fields));
                    for (i = 0u; i < p->parameter_pairs * 2u; ++i) {
                        unsigned f = texture_shadow_field(dst, fields[i]);
                        if (f == PX_NONE)
                            continue;
                        if (f == PX_I || f == PX_R || f == PX_A || f == PX_G || f == PX_B)
                            dst->draw_iterates_color = true;
                        if (f == PX_I) {
                            unsigned channels[3] = {PX_R, PX_G, PX_B}, j;
                            for (j = 0u; j < 3u; ++j) {
                                unsigned ch = channels[j];
                                dst->draw_values[ch] = p->operands[1][i];
                                dst->draw_delta[ch] = p->operands[2][i];
                                present |= 1u << ch;
                                explicit_fields |= 1u << ch;
                            }
                        } else if (f == PX_Q && (p1 & 1u)) {
                            /* §2.9 p14: odd pair1 delivers the NEXT pixel's Q while
                             * pixel 0 draws using the previously primed shadow Q. */
                            dst->q_pipelined = true;
                            dst->next_q = p->operands[1][i];
                            dst->draw_delta[PX_Q] = p->operands[2][i];
                            present |= 1u << PX_Q;
                            explicit_fields |= 1u << PX_Q;
                        } else {
                            if (f == PX_U || f == PX_V)
                                capture_uv_mask(dst, f);
                            if (f == PX_Z)
                                dst->draw_writes_z = true;
                            dst->draw_values[f] = p->operands[1][i];
                            dst->draw_delta[f] = p->operands[2][i];
                            present |= 1u << f;
                            explicit_fields |= 1u << f;
                        }
                    }
                    /* Table 2.9c p15: odd pair1 values implicitly step XShadow
                     * (X for pair1 = 1,3,5,7,9,13; Y for pair1 = 15) by +-1
                     * according to XDir unless explicitly iterated in another pair. */
                    if (p1 & 1u) {
                        unsigned xshadow = (p1 == 15u) ? PX_Y : PX_X;
                        if (!(explicit_fields & (1u << xshadow)))
                            dst->draw_delta[xshadow] = dst->x_negative ? 0xffff0000u : 65536u;
                    }
                }
                if ((present & 3u) != 3u)
                    return RDV_ERR_UNIMPLEMENTED;
                dst->shadow_valid = present;
            }
            if (!dst->all_scissored && (dst->pixel[5] & 0x17000u) &&
                !(dst->shadow_valid & (1u << PX_Z)))
                return RDV_ERR_UNIMPLEMENTED;
            if (!dst->all_scissored && ((dst->pixel[1] >> 4u) & 7u) != 0u &&
                ((dst->shadow_valid & ((1u << PX_U) | (1u << PX_V))) !=
                     ((1u << PX_U) | (1u << PX_V)) ||
                 dst->uv_mask_valid != 3u))
                return RDV_ERR_UNIMPLEMENTED;
            save_draw_origin(dst);
        } else {
            static const unsigned color_shifts[] = {16u, 24u, 8u, 0u};
            uint32_t dx = p->triangle_registers[32];
            unsigned primitive = (dx >> 1u) & 7u;
            bool edge_walk = primitive == 0u || primitive == 1u || primitive == 5u;
            bool decreasing = edge_walk && (dx & 1u) != 0u;
            if (p->opcode != 0xfeu)
                return RDV_ERR_CONFIG;
            if ((p->drawctl & 15u) != 11u)
                return RDV_ERR_CONFIG;
            if (!in_place && ((p->drawctl & ~0x5ffbu) || (dx & ~0x8000002fu)))
                return RDV_ERR_UNIMPLEMENTED;
            /* Rev B §2.10: the triangle setup can write R, A, G and B
             * directly to their shadow registers even with iteration off. */
            dst->tri_base_color = rdv_software_foreground(dst, dst->pixel[19]);
            if (p->triangle_shadow_tracked && (p->triangle_shadow_valid & 0xf0u)) {
                for (unsigned channel = 0; channel < 4u; ++channel) {
                    unsigned reg = 4u + channel;
                    unsigned shift = color_shifts[channel];
                    if ((p->triangle_shadow_valid & (UINT64_C(1) << reg)) &&
                        !(p->triangle_shadow_iter_color & (1u << channel)))
                        dst->tri_base_color = (dst->tri_base_color & ~(255u << shift)) |
                                              (component(p->triangle_registers[reg]) << shift);
                }
            }
            if (primitive == 4u || primitive > 5u) {
                if (!in_place)
                    return RDV_ERR_UNIMPLEMENTED;
                dst->tri_y = 0;
                dst->tri_end_y = 0;
                dst->tri_span = false;
            } else if (edge_walk) {
                /* Table 2.10e-f: increasing walks [ceil(YTop), ceil(YBot));
                 * decreasing walks downward from floor(YTop) toward floor(YBot).
                 * Empty/zero-height intervals complete cleanly with 0 pixels. */
                if (decreasing) {
                    dst->tri_y = floor_fixed(p->triangle_registers[1]);
                    dst->tri_end_y = floor_fixed(p->triangle_registers[33]);
                } else {
                    dst->tri_y = ceil_fixed(p->triangle_registers[1]);
                    dst->tri_end_y = ceil_fixed(p->triangle_registers[33]);
                }
                if (in_place) {
                    /* Scissor-clip near-plane / huge-coordinate polygons cleanly on live hardware
                     * so shallow-slope 3D triangles never hard-fault the RISC. */
                    if (!dst->pat_en) {
                        const bool swap = (dx & 32u) != 0u || (p->drawctl & 0x1000u) != 0u;
                        const int32_t cy0 = swap ? dst->scissor_x0 : dst->scissor_y0;
                        const int32_t cy1 = swap ? dst->scissor_x1 : dst->scissor_y1;
                        if (decreasing) {
                            if (dst->tri_y >= cy1)
                                dst->tri_y = cy1 - 1;
                            if (dst->tri_end_y < cy0 - 1)
                                dst->tri_end_y = cy0 - 1;
                        } else {
                            if (dst->tri_y < cy0)
                                dst->tri_y = cy0;
                            if (dst->tri_end_y > cy1)
                                dst->tri_end_y = cy1;
                        }
                    }
                } else if ((int64_t)dst->tri_y - dst->tri_end_y > 65536 ||
                           (int64_t)dst->tri_end_y - dst->tri_y > 65536) {
                    return RDV_ERR_CONFIG;
                }
                dst->tri_span = false;
            } else {
                /* Table 2.10f: span and dot do not use YBot (q1). */
                dst->tri_y = ceil_fixed(p->triangle_registers[1]);
                dst->tri_end_y = dst->tri_y;
                dst->tri_span = false;
            }
        }
    }
    /* Reuse decoded scalar/triangle pixel modes across consecutive draws
     * whenever pixel SPR generation (or full SPR contents) and shadow
     * preconditions match. */
    dst->scalar_modes_valid = cacheable_modes && !dst->all_scissored && dst->local_pow2;
    dst->scalar_modes_multipass = dst->multipass_depth_tolerance;
    dst->scalar_modes_generation =
        (dst->scalar_modes_valid && dst->pixel_state) ? dst->pixel_state->generation : 0u;
    dst->active_token = ++dst->next_token;
    dst->active = true;
    *token = dst->active_token;
    return RDV_OK;
}

/* Strict submission is transactional. Keep its snapshot off the live draw path. */
static __attribute__((noinline)) rdv_result submit_draw_strict(
    rdv_software_graphics *e, const rdv_graphics_packet *p, uint64_t *token) {
    rdv_software_graphics scratch = *e;
    const rdv_result rc = submit_draw(&scratch, p, token, false);
    if (rc == RDV_OK)
        *e = scratch;
    return rc;
}

rdv_result rdv_software_draw_submit(rdv_software_graphics *e, const rdv_graphics_packet *p,
                                    uint64_t *token) {
    if (e->next_token == UINT64_MAX)
        return RDV_ERR_CONFIG;
    if (p->kind == RDV_IC_STEP) {
        if (!e->pixel_state)
            return RDV_ERR_UNIMPLEMENTED;
        const rdv_result rc = validate_step(e, p);
        if (rc != RDV_OK)
            return rc;
        if (e->foreground_write_count != e->pixel_state->write_count[19] ||
            e->foreground_rgb_write_count != e->pixel_state->write_count[27])
            e->foreground_argb = false;
        e->foreground_write_count = e->pixel_state->write_count[19];
        e->foreground_rgb_write_count = e->pixel_state->write_count[27];
        e->pixel[1] = e->pixel_state->words[1];
        e->pixel[2] = e->pixel_state->words[2];
        e->packet = *p;
        e->position = 0u;
        e->parallel = false;
        e->foreground_snapshot_argb = false;
        e->resetting = false;
        e->all_scissored = false;
        e->q_pipelined = false;
        e->next_q = 0u;
        e->active_token = ++e->next_token;
        e->active = true;
        *token = e->active_token;
        return RDV_OK;
    }
    if (e->pixel_state && e->pixel_state->permissive_hardware)
        return submit_draw(e, p, token, true);
    return submit_draw_strict(e, p, token);
}

static uint32_t draw_color(const rdv_software_graphics *e) {
    uint32_t color = rdv_software_foreground(e, e->pixel[19]);
    unsigned i;
    if (e->parallel || !e->draw_iterates_color)
        return color;
    for (i = 0u; i < e->packet.parameter_pairs * 2u; ++i) {
        unsigned f = e->draw_fields[i], shift;
        if (f == PX_I) {
            uint32_t intensity = component(e->draw_values[PX_R]);
            color = (color & 0xff000000u) | intensity * 0x010101u;
            continue;
        }
        if (f == PX_R)
            shift = 16u;
        else if (f == PX_A)
            shift = 24u;
        else if (f == PX_G)
            shift = 8u;
        else if (f == PX_B)
            shift = 0u;
        else
            continue;
        color = (color & ~(255u << shift)) | (component(e->draw_values[f]) << shift);
    }
    return color;
}
static inline int32_t fixed_floor_s32(uint32_t value) {
    return (int32_t)((value >> 16u) | ((value & 0x80000000u) ? 0xffff0000u : 0u));
}

static unsigned span_memory_clocks(const rdv_software_graphics *e, rdv_fabric_master master,
                                    int32_t x, int32_t y, uint32_t q, uint32_t u, uint32_t v,
                                    unsigned pixels, uint64_t start) {
    if (!pixels || e->all_scissored || !e->fabric || !e->fabric->cfg.pixel_burst_bytes)
        return 0u;
    const uint32_t wrap = e->local_pow2 && e->risc->memory->wrap_local ? e->local_mask : 0u;
    const unsigned texel = timed_texel_bytes(e);
    uint64_t ready = start;
    if (texel) {
        /* RDV-EVID-221: separate pixel streams. Estimate the footprint of
         * each texture row from its first texel and tap count. */
        uint32_t texture[2];
        rdv_software_texture_timing_rows(e, q, u, v, texture);
        const uint64_t bytes = (uint64_t)pixels * texel * (e->src_filter ? 2u : 1u);
        (void)rdv_fabric_reserve_graphics(e->fabric, master, texture[0], wrap, bytes, ready, &ready);
        if (e->src_filter)
            (void)rdv_fabric_reserve_graphics(e->fabric, master, texture[1], wrap, bytes, ready, &ready);
    }
    if (e->zmode != 7u && (e->zmode || e->zwrite)) {
        const uint32_t address = e->pixel[16] + (uint32_t)y * e->z_stride + (uint32_t)x * 2u;
        const uint64_t bytes = (uint64_t)pixels * 2u;
        if (e->zmode)
            (void)rdv_fabric_reserve_graphics(e->fabric, master, address, wrap, bytes, ready, &ready);
        if (e->zwrite)
            (void)rdv_fabric_reserve_graphics(e->fabric, master, address, wrap, bytes, ready, &ready);
    }
    if (e->pixel[7] & e->full_mask) {
        const uint32_t address =
            e->pixel[4] + (uint32_t)y * e->dst_stride + (uint32_t)x * e->bytes_per_pixel;
        const uint64_t bytes = (uint64_t)pixels * e->bytes_per_pixel;
        if (timed_color_read(e))
            (void)rdv_fabric_reserve_graphics(e->fabric, master, address, wrap, bytes, ready, &ready);
        (void)rdv_fabric_reserve_graphics(e->fabric, master, address, wrap, bytes, ready, &ready);
    }
    return ready - start > UINT32_MAX ? UINT32_MAX : (unsigned)(ready - start);
}

unsigned rdv_software_rdraw_clocks(const rdv_software_graphics *e, unsigned pixels, uint64_t start) {
    if (e->fabric && e->fabric->cfg.pixel_burst_bytes) {
        int32_t x = fixed_floor_s32(e->initial_x);
        const int32_t y = fixed_floor_s32(e->initial_y);
        unsigned visible = pixels, skipped = 0u;
        const int32_t step = (int32_t)e->draw_delta[PX_X];
        if (!e->draw_delta[PX_Y] && (step == 65536 || step == -65536)) {
            const int64_t left = step < 0 ? (int64_t)x - pixels + 1 : x;
            const int64_t right = left + pixels;
            const int64_t first = left > e->scissor_x0 ? left : e->scissor_x0;
            const int64_t last = right < e->scissor_x1 ? right : e->scissor_x1;
            if (first >= last || y < e->scissor_y0 || y >= e->scissor_y1)
                return pixels;
            skipped = (unsigned)(step > 0 ? first - left : right - last);
            visible = (unsigned)(last - first);
            x = (int32_t)first;
        }
        const unsigned clocks = span_memory_clocks(
            e, RDV_MASTER_PIXEL, x, y, e->initial_q + skipped * e->draw_delta[PX_Q],
            e->initial_u + skipped * e->draw_delta[PX_U], e->initial_v + skipped * e->draw_delta[PX_V],
            visible, start);
        return clocks > pixels ? clocks : pixels;
    }
    const uint64_t per_pixel = rdv_rdraw_scaled_pixel_bytes(e, rdv_software_rdraw_bus_bytes(e));
    const uint64_t rate = e->memory_bytes_per_clock;
    if (!rate || per_pixel <= rate)
        return pixels;
    const uint64_t cost = (uint64_t)pixels * per_pixel;
    const uint64_t clocks = cost / rate + (cost % rate != 0u);
    return clocks > UINT32_MAX ? UINT32_MAX : (unsigned)clocks;
}

unsigned rdv_software_triangle_span_clocks(const rdv_software_graphics *e, bool backwards,
                                           uint64_t start, unsigned *pixels) {
    const bool swap = (e->packet.triangle_registers[32] & 32u) || (e->packet.drawctl & 0x1000u);
    const int32_t left = backwards ? e->tri_end_x + 1 : e->tri_x;
    const int32_t right = backwards ? e->tri_x + 1 : e->tri_end_x;
    *pixels = (unsigned)(right - left);
    const unsigned clocks = span_memory_clocks(
        e, RDV_MASTER_TRIANGLE, swap ? e->tri_y : left, swap ? left : e->tri_y,
        e->tri_val[1], e->tri_val[2], e->tri_val[3], *pixels, start);
    return clocks > *pixels ? clocks : *pixels;
}

static void finish_draw(rdv_software_graphics *e) {
    e->risc->graphics_count = e->resetting ? e->initial_count : e->initial_count - e->position;
    memcpy(e->shadow, e->draw_values, sizeof(e->shadow));
    if (e->draw_writes_z) {
        /* Iteration has advanced past the last Z sent to the engine. */
        e->shadow[PX_Z] -= e->draw_delta[PX_Z];
        e->z_overflow = ((e->shadow[PX_Z] & 0xf8000000u) != 0u) && (e->pixel[1] & 0x1000u);
    }
    if (e->resetting)
        e->shadow[PX_X] = e->initial_x;
    finish_command(e);
}

rdv_result rdv_software_draw_tick(rdv_software_graphics *e) {
    const rdv_graphics_packet *p = &e->packet;
    rdv_result rc;
    unsigned i;
    if (p->kind == RDV_IC_STEP) {
        rc = apply_step(e, p);
        if (rc == RDV_OK)
            finish_command(e);
        return rc;
    }
    if (p->kind == RDV_IC_TRIANGLE)
        return rdv_software_triangle_tick(e);
    if (!e->draw_remaining) {
        finish_command(e);
        return RDV_OK;
    }
    if (!e->parallel && e->draw_iterates_color && e->draw_remaining == 1u) {
        for (i = 0u; i < p->parameter_pairs * 2u; ++i) {
            unsigned field = e->draw_fields[i];
            if (field == PX_I) {
                color_shadow(e, PX_R, e->draw_values[PX_R]);
                color_shadow(e, PX_G, e->draw_values[PX_G]);
                color_shadow(e, PX_B, e->draw_values[PX_B]);
            } else if (field != PX_NONE)
                color_shadow(e, field, e->draw_values[field]);
        }
    }
    if (e->all_scissored) {
        /* Offset advances even for scissored pixels (SPEC4.7). Avoid all
         * source/destination work, including unestablished format state. */
        if (e->pixel[12] & 0x10000u) {
            unsigned off = e->pixel[13] & 31u;
            e->pixel[13] = off == (e->pixel[12] & 31u) ? 0u : off + 1u;
            e->pixel_state->words[13] = e->pixel[13];
            e->pixel_state->generation++;
        }
        rc = RDV_OK;
    } else
        rc = rdv_software_pixel(e, fixed_floor_s32(e->draw_values[PX_X]),
                                fixed_floor_s32(e->draw_values[PX_Y]), draw_color(e));
    if (rc != RDV_OK)
        return rc;
    ++e->position;
    --e->draw_remaining;
    for (i = 0u; i < 11u; ++i) {
        /* Parallel U is the span's source origin; the span engine advances
         * individual lanes internally. Accumulating its direction sentinel
         * here would corrupt the architectural shadow after a repeated draw. */
        if (i == PX_Q && e->q_pipelined) {
            e->draw_values[PX_Q] = e->next_q;
            e->next_q += e->draw_delta[PX_Q];
        } else if (!e->parallel || i != PX_U)
            e->draw_values[i] += e->draw_delta[i];
    }
    if (!e->draw_remaining)
        finish_draw(e);
    return RDV_OK;
}
static inline uint64_t rdv565_vram_limit(const rdv_software_graphics *e) {
    return e->risc->memory->local_bytes < RDV_LOCAL_MAX
               ? e->risc->memory->local_bytes : RDV_LOCAL_MAX;
}

static bool try_rdraw1_copy565(rdv_software_graphics *e, unsigned max_pixels) {
    if (!e->native_point_copy || e->dst_fmt != 4u || e->packet.opcode != 0xf1u || !e->packet.repeated ||
        e->packet.drawctl != 4u || e->all_scissored || (e->pixel[1] & 0x400u) ||
        e->risc->memory->write_watch)
        return false;
    /* The existing opaque span can coalesce its write notification. */
    if (!e->chroma_en && e->risc->memory->write_observer && !e->risc->memory->observer_min_addr)
        return false;
    const uint32_t dx = e->draw_delta[PX_X], du = e->draw_delta[PX_U];
    if (dx != 65536u && dx != 0xffff0000u)
        return false;
    const unsigned chunk = e->draw_remaining < max_pixels ? e->draw_remaining : max_pixels;
    if (!chunk)
        return false;

    const int32_t x = fixed_floor_s32(e->draw_values[PX_X]);
    const int32_t y = fixed_floor_s32(e->draw_values[PX_Y]);
    const bool forwards = dx == 65536u;
    const int32_t end = forwards ? x + (int32_t)chunk - 1 : x - (int32_t)chunk + 1;
    if (end < INT16_MIN || end > INT16_MAX)
        return false; /* The fixed-point X counter would wrap inside this span. */

    if (!e->z_overflow && y >= e->scissor_y0 && y < e->scissor_y1) {
        int32_t first = forwards ? e->scissor_x0 - x : x - e->scissor_x1 + 1;
        int32_t last = forwards ? e->scissor_x1 - x : x - e->scissor_x0 + 1;
        if (first < 0)
            first = 0;
        if (last > (int32_t)chunk)
            last = (int32_t)chunk;
        if (first < last) {
            const uint32_t v = (e->draw_values[PX_V] >> 16u) & e->uv_mask[1];
            const uint64_t source_row = (uint64_t)e->pixel[0] + (uint64_t)v * e->src_stride;
            const uint64_t dest_row = (uint64_t)e->pixel[4] + (uint64_t)(uint32_t)y * e->dst_stride;
            const int32_t start = forwards ? x + first : x - first;
            if (e->risc->memory->wrap_local) {
                if ((source_row | dest_row) & 1u)
                    return false; /* A word may straddle the VRAM boundary. */
            } else {
                const unsigned right = (unsigned)(forwards ? x + last : start + 1);
                const uint64_t source_end = source_row + ((uint64_t)e->uv_mask[0] + 1u) * 2u;
                const uint64_t dest_end = dest_row + (uint64_t)right * 2u;
                const uint64_t limit = rdv565_vram_limit(e);
                if (source_end > limit || dest_end > limit)
                    return false;
            }
            rdv_software_pixel_span_copy565(
                e, (uint32_t)source_row, (uint32_t)dest_row + (uint32_t)start * 2u,
                forwards ? 2u : 0xfffffffeu,
                e->draw_values[PX_U] + (uint32_t)first * du, du, (unsigned)(last - first));
        }
    }

    e->draw_values[PX_X] += dx * chunk;
    e->draw_values[PX_U] += du * chunk;
    e->position += chunk;
    e->draw_remaining -= chunk;
    if (!e->draw_remaining)
        finish_draw(e);
    return true;
}

static rdv_result draw_burst(rdv_software_graphics *e, unsigned max_pixels,
                             struct rdv_pixel_worker *worker) {
#ifndef RDV2X_THREADED_PIXELS
    (void)worker;
#endif
    if (rdv_has_custom_pixel_timing(e)) {
        for (unsigned pixel = 0u; pixel < max_pixels && e->active; ++pixel) {
            const rdv_result rc = rdv_software_draw_tick(e);
            if (rc != RDV_OK)
                return rc;
        }
        return RDV_OK;
    }
    if (try_rdraw1_copy565(e, max_pixels))
        return RDV_OK;
    /* Fast span path for parallel 2D solid fills and direct BitBlts (Win95 GDI /
     * vQuake console & HUD) with pre-clipped scissor bounds and bulk 64-bit / memmove loops. */
    if (e->parallel && e->draw_remaining && !e->all_scissored && !e->pat_en && !e->zmode &&
        !e->zwrite && !e->blend_en && !e->alpha_test_en && !e->chroma_en && !e->dst_rd_disable &&
        !e->z_scissor_en && !e->z_overflow && !e->dst_bgr && e->rop_mode == 12u && e->pixel[7] == UINT32_MAX &&
        e->local_pow2 && (e->src_func == 0u || e->src_func == 1u) &&
        (!e->src_func || !e->risc->profile.pixel.parallel_explicit_source_width ||
         e->src_fmt == e->dst_fmt) &&
        e->pixel_state && e->pixel_state->permissive_hardware) {
        rdv_memory *m = e->risc->memory;
        uint8_t *local = m->local;
        const uint32_t local_mask = e->local_mask;
        const unsigned bpp = e->bytes_per_pixel;
        const unsigned chunk = e->draw_remaining < max_pixels ? e->draw_remaining : max_pixels;
        const int32_t y = fixed_floor_s32(e->draw_values[PX_Y]);
        const int32_t x = fixed_floor_s32(e->draw_values[PX_X]);
        const int32_t x_step = e->x_negative ? -1 : 1;
        const bool blit = e->src_func == 1u;
        const uint32_t fg_word = e->pixel[19];
        const uint32_t dst_row_base = e->pixel[4] + (uint32_t)y * e->dst_stride;
        const uint32_t src_row_base =
            blit ? e->pixel[0] + ((e->draw_values[PX_V] >> 16u) & e->uv_mask[1]) * e->src_stride
                 : 0u;
        const uint32_t u0_base = e->draw_values[PX_U] >> 16u;
        const uint32_t umask = e->uv_mask[0];
        uint32_t lo = UINT32_MAX, hi = 0u;
        bool any_hit = false;

        if (y >= e->scissor_y0 && y < e->scissor_y1) {
            /* Compute clipped k range [k0, k1) once outside pixel loop! */
            int64_t k0 = 0, k1 = (int64_t)chunk;
            if (x_step > 0) {
                if (x < e->scissor_x0)
                    k0 = (int64_t)e->scissor_x0 - x;
                if (x + k1 > e->scissor_x1)
                    k1 = (int64_t)e->scissor_x1 - x;
            } else {
                if (x >= e->scissor_x1)
                    k0 = (int64_t)x - (e->scissor_x1 - 1);
                if (x - (k1 - 1) < e->scissor_x0)
                    k1 = (int64_t)x - e->scissor_x0 + 1;
            }
            if (k0 < k1) {
                const uint32_t n = (uint32_t)(k1 - k0);
                const int32_t x0 = x + (int32_t)k0 * x_step;
                const int32_t x_last = x + (int32_t)(k1 - 1) * x_step;
                const int32_t x_lo = x0 < x_last ? x0 : x_last;
                const int32_t x_hi = x0 < x_last ? x_last : x0;
                if (!m->wrap_local) {
                    const uint64_t d_lo = (uint64_t)e->pixel[4] + (uint64_t)(uint32_t)y * e->dst_stride +
                                          (uint64_t)(uint32_t)x_lo * bpp;
                    const uint64_t d_hi = (uint64_t)e->pixel[4] + (uint64_t)(uint32_t)y * e->dst_stride +
                                          (uint64_t)(uint32_t)x_hi * bpp + bpp;
                    bool ok = (y >= 0 && x_lo >= 0 && d_lo < m->local_bytes && d_hi <= m->local_bytes);
                    if (ok && blit) {
                        const uint64_t s_row =
                            (uint64_t)e->pixel[0] +
                            (uint64_t)((e->draw_values[PX_V] >> 16u) & e->uv_mask[1]) * e->src_stride;
                        const uint64_t s_max = s_row + (uint64_t)(umask + 1u) * bpp;
                        if (s_row >= m->local_bytes || s_max > m->local_bytes) {
                            /* Check exact span source bounds */
                            const uint32_t su_a =
                                (uint32_t)((int64_t)u0_base + (int64_t)(e->position + (uint32_t)k0) * x_step) &
                                umask;
                            const uint32_t su_b =
                                (uint32_t)((int64_t)u0_base + (int64_t)(e->position + (uint32_t)(k1 - 1)) * x_step) &
                                umask;
                            const uint32_t su_hi = su_a > su_b ? su_a : su_b;
                            ok = (s_row + (uint64_t)su_hi * bpp + bpp <= m->local_bytes) &&
                                 ((x_step > 0 ? su_a + n <= umask + 1u : su_a + 1u >= n));
                        }
                    }
                    if (!ok) {
                        for (unsigned pixel = 0u; pixel < chunk && e->active; ++pixel) {
                            rdv_result prc = rdv_software_draw_tick(e);
                            if (prc != RDV_OK)
                                return prc;
                        }
                        return RDV_OK;
                    }
                }
                const uint32_t d0 = (dst_row_base + (uint32_t)x0 * bpp) & local_mask;
                const uint32_t span_bytes = n * bpp;
                const bool dst_linear = (x_step > 0) && ((uint64_t)d0 + span_bytes <= local_mask + 1u);
                any_hit = true;
                if (!blit && dst_linear &&
                    ((bpp == 1u && (fg_word == (fg_word & 0xffu) * 0x01010101u)) ||
                     (bpp == 2u && ((fg_word & 0xffffu) == (fg_word >> 16u))) || bpp == 4u)) {
                    uint8_t *dp = local + d0;
                    if (bpp == 1u) {
                        memset(dp, (int)(fg_word & 255u), n);
                    } else if (bpp == 2u) {
                        const uint8_t b0 = (uint8_t)(fg_word >> 8u), b1 = (uint8_t)fg_word;
                        if (b0 == b1) {
                            memset(dp, (int)b0, span_bytes);
                        } else {
                            uint16_t w16 = (uint16_t)((uint16_t)b0 | ((uint16_t)b1 << 8u));
                            uint64_t q64 = (uint64_t)w16;
                            q64 |= q64 << 16u;
                            q64 |= q64 << 32u;
                            uint32_t i = 0u;
                            for (; i + 4u <= n; i += 4u)
                                memcpy(dp + i * 2u, &q64, 8u);
                            for (; i < n; ++i) {
                                dp[i * 2u] = b0;
                                dp[i * 2u + 1u] = b1;
                            }
                        }
                    } else {
                        uint32_t w32 = ((fg_word & 0xffu) << 24u) | ((fg_word & 0xff00u) << 8u) |
                                       ((fg_word >> 8u) & 0xff00u) | (fg_word >> 24u);
                        uint64_t q64 = (uint64_t)w32 | ((uint64_t)w32 << 32u);
                        uint32_t i = 0u;
                        for (; i + 2u <= n; i += 2u)
                            memcpy(dp + i * 4u, &q64, 8u);
                        if (i < n)
                            memcpy(dp + i * 4u, &w32, 4u);
                    }
                    lo = d0;
                    hi = d0 + span_bytes - bpp;
                } else if (blit && dst_linear &&
                           (((u0_base + e->position + (uint32_t)k0) & umask) + n <= umask + 1u)) {
                    const uint32_t su0 = (u0_base + e->position + (uint32_t)k0) & umask;
                    const uint32_t s0 = (src_row_base + su0 * bpp) & local_mask;
                    if ((uint64_t)s0 + span_bytes <= local_mask + 1u) {
                        memmove(local + d0, local + s0, span_bytes);
                        lo = d0;
                        hi = d0 + span_bytes - bpp;
                        goto parallel_done;
                    }
                    goto parallel_scalar;
                } else {
                parallel_scalar:
                    for (uint32_t k = (uint32_t)k0; k < (uint32_t)k1; ++k) {
                        const int32_t cx = x + (int32_t)k * x_step;
                        const uint32_t daddr = (dst_row_base + (uint32_t)cx * bpp) & local_mask;
                        if (blit) {
                            const uint32_t su =
                                (uint32_t)((int64_t)u0_base + (int64_t)(e->position + k) * x_step) &
                                umask;
                            const uint32_t saddr = (src_row_base + su * bpp) & local_mask;
                            if (bpp == 2u) {
                                local[daddr] = local[saddr];
                                local[daddr + 1u] = local[saddr + 1u];
                            } else if (bpp == 4u) {
                                memcpy(local + daddr, local + saddr, 4u);
                            } else {
                                local[daddr] = local[saddr];
                            }
                        } else {
                            const unsigned shift = (4u - bpp - (daddr & 3u)) * 8u;
                            const uint32_t px = fg_word >> shift;
                            if (bpp == 2u) {
                                local[daddr] = (uint8_t)(px >> 8u);
                                local[daddr + 1u] = (uint8_t)px;
                            } else if (bpp == 4u) {
                                local[daddr] = (uint8_t)(px >> 24u);
                                local[daddr + 1u] = (uint8_t)(px >> 16u);
                                local[daddr + 2u] = (uint8_t)(px >> 8u);
                                local[daddr + 3u] = (uint8_t)px;
                            } else {
                                local[daddr] = (uint8_t)px;
                            }
                        }
                        if (daddr < lo)
                            lo = daddr;
                        if (daddr > hi)
                            hi = daddr;
                    }
                }
            }
        }
    parallel_done:
        if (any_hit) {
            if (!e->pixel_state->pick_hit)
                rdv_pixel_registers_set_pick_hit(e->pixel_state, true);
            if (m->write_observer || m->write_watch) {
                const uint64_t span = (uint64_t)(hi - lo) + bpp;
                const unsigned len = span > 0x01000000u ? 0x01000000u : (unsigned)span;
                if (rdv_memory_write_observed(m, lo, len))
                    m->write_observer(m->write_observer_user, lo, len);
                if (m->write_watch)
                    m->write_watch(m->write_watch_user, lo, len);
            }
        }
        e->position += chunk;
        e->draw_remaining -= chunk;
        e->draw_values[PX_X] += e->draw_delta[PX_X] * chunk;
        if (!e->draw_remaining)
            finish_draw(e);
        return RDV_OK;
    }

    /* Fast span path for non-parallel horizontal rdraw1..rdraw5 spans (Speedy3D/VQuake/RRedline)!
     * Also handles q_pipelined odd-pair1 perspective spans by ticking pixel 0 (shadow Q)
     * first, then running the remaining linearly-stepped Q pixels through span_fast.
     * With a full plane mask, disabling destination reads only affects draws
     * that use the destination for blending or a raster operation. */
    if (!e->parallel && e->draw_remaining > 1u && !e->all_scissored && !e->pat_en && !e->yuv_en &&
        !e->spec_en && (!e->dst_rd_disable || !e->need_dst_base) && e->rop_mode == 12u &&
        e->pixel[7] == UINT32_MAX && e->local_pow2 && e->pixel_state &&
        e->pixel_state->permissive_hardware && e->zmode != 7u &&
        !e->risc->memory->write_watch &&
        (e->draw_writes_z || !e->z_overflow) && e->draw_delta[PX_Y] == 0u &&
        (e->draw_delta[PX_X] == 65536u || e->draw_delta[PX_X] == 0xffff0000u) &&
        (e->src_func == 0u || e->src_fmt <= 6u || (e->src_fmt >= 8u && e->src_fmt <= 10u) ||
         e->src_fmt == 12u) && rdv_span_texture_bounded(e)) {
        const bool persp_table_ok =
            !e->persp_en ||
            ((e->active_perspective_profile == RDV_PERSPECTIVE_PATENT_CANDIDATE ||
              (e->active_perspective_profile == RDV_PERSPECTIVE_SEED_ROM &&
               e->active_seed_origin != RDV_SEED_PATENT_CANDIDATE)) &&
             e->active_seed_rom && e->active_seed_rom_count == RDV_SEED_ROM_WORDS);
        bool iter_i = false, iter_r = false, iter_g = false, iter_b = false;
        bool iter_a = false, iter_f = false;
        for (unsigned i = 0u; i < e->packet.parameter_pairs * 2u; ++i) {
            const unsigned f = e->draw_fields[i];
            if (f == PX_I)
                iter_i = true;
            else if (f == PX_R)
                iter_r = true;
            else if (f == PX_G)
                iter_g = true;
            else if (f == PX_B)
                iter_b = true;
            else if (f == PX_A)
                iter_a = true;
            else if (f == PX_F)
                iter_f = true;
        }
        const bool partial_rgb =
            !iter_i && (iter_r || iter_g || iter_b) && !(iter_r && iter_g && iter_b);
        const bool iter_d = iter_i || (iter_r && iter_g && iter_b);
        if (persp_table_ok && !partial_rgb) {
            if (e->q_pipelined && e->position == 0u) {
                /* Pixel 0 consumes shadow Q and advances draw_values[PX_Q] = next_q. */
                rdv_result rc0 = rdv_software_draw_tick(e);
                if (rc0 != RDV_OK || !e->active || max_pixels <= 1u)
                    return rc0;
                --max_pixels;
            }
            const unsigned chunk = e->draw_remaining < max_pixels ? e->draw_remaining : max_pixels;
            const int32_t y = fixed_floor_s32(e->draw_values[PX_Y]);
            const int32_t x = fixed_floor_s32(e->draw_values[PX_X]);
            const int32_t x_step = (e->draw_delta[PX_X] == 65536u) ? 1 : -1;
            if (y >= e->scissor_y0 && y < e->scissor_y1) {
                int64_t k0 = 0, k1 = (int64_t)chunk;
                if (x_step > 0) {
                    if (x < e->scissor_x0)
                        k0 = (int64_t)e->scissor_x0 - x;
                    if (x + k1 > e->scissor_x1)
                        k1 = (int64_t)e->scissor_x1 - x;
                } else {
                    if (x >= e->scissor_x1)
                        k0 = (int64_t)x - (e->scissor_x1 - 1);
                    if (x - (k1 - 1) < e->scissor_x0)
                        k1 = (int64_t)x - e->scissor_x0 + 1;
                }
                if (k0 < k1) {
                    const uint32_t skip = (uint32_t)k0;
                    rdv_span_args sa;
                    sa.x = x + (int32_t)k0 * x_step;
                    sa.y = y;
                    sa.x_step = x_step;
                    sa.count = (unsigned)(k1 - k0);
                    sa.base_color = rdv_software_foreground(e, e->pixel[19]);
                    sa.iter_d = iter_d;
                    sa.iter_a = iter_a;
                    sa.iter_f = iter_f;
                    sa.z = e->draw_values[PX_Z] + e->draw_delta[PX_Z] * skip;
                    sa.q = e->draw_values[PX_Q] + e->draw_delta[PX_Q] * skip;
                    sa.u = e->draw_values[PX_U] + e->draw_delta[PX_U] * skip;
                    sa.v = e->draw_values[PX_V] + e->draw_delta[PX_V] * skip;
                    sa.dz = e->draw_delta[PX_Z];
                    sa.dq = e->draw_delta[PX_Q];
                    sa.du = e->draw_delta[PX_U];
                    sa.dv = e->draw_delta[PX_V];
                    sa.cr = (int64_t)(int32_t)e->draw_values[PX_R] +
                            (int64_t)(int32_t)e->draw_delta[PX_R] * (int64_t)skip;
                    sa.ca = (int64_t)(int32_t)e->draw_values[PX_A] +
                            (int64_t)(int32_t)e->draw_delta[PX_A] * (int64_t)skip;
                    sa.cg = (int64_t)(int32_t)e->draw_values[PX_G] +
                            (int64_t)(int32_t)e->draw_delta[PX_G] * (int64_t)skip;
                    sa.cb = (int64_t)(int32_t)e->draw_values[PX_B] +
                            (int64_t)(int32_t)e->draw_delta[PX_B] * (int64_t)skip;
                    sa.cf = (int64_t)(int32_t)e->draw_values[PX_F] +
                            (int64_t)(int32_t)e->draw_delta[PX_F] * (int64_t)skip;
                    sa.dcr = (int32_t)e->draw_delta[PX_R];
                    sa.dca = (int32_t)e->draw_delta[PX_A];
                    sa.dcg = (int32_t)e->draw_delta[PX_G];
                    sa.dcb = (int32_t)e->draw_delta[PX_B];
                    sa.dcf = (int32_t)e->draw_delta[PX_F];
#ifdef RDV2X_THREADED_PIXELS
                    if (!worker || sa.count < RDV_PIXEL_DRAW_MIN_PIXELS ||
                        !rdv_pixel_batch_draw_span(e, &sa, worker))
#endif
                    {
                        rdv_result rc = rdv_software_pixel_span_fast(e, &sa);
                        if (rc != RDV_OK)
                            return rc;
                    }
                }
            }
            /* Update final pixel color shadow if this chunk reaches the last pixel */
            if (e->draw_iterates_color && chunk == e->draw_remaining) {
                const uint32_t last = chunk - 1u;
                for (unsigned i = 0u; i < e->packet.parameter_pairs * 2u; ++i) {
                    const unsigned f = e->draw_fields[i];
                    if (f == PX_I) {
                        const uint32_t val = e->draw_values[PX_R] + e->draw_delta[PX_R] * last;
                        color_shadow(e, PX_R, val);
                        color_shadow(e, PX_G, val);
                        color_shadow(e, PX_B, val);
                    } else if (f != PX_NONE) {
                        color_shadow(e, f, e->draw_values[f] + e->draw_delta[f] * last);
                    }
                }
            }
            e->position += chunk;
            e->draw_remaining -= chunk;
            for (unsigned i = 0u; i < 11u; ++i)
                e->draw_values[i] += e->draw_delta[i] * chunk;
            if (e->q_pipelined)
                e->next_q += e->draw_delta[PX_Q] * chunk;
            if (!e->draw_remaining)
                finish_draw(e);
            return RDV_OK;
        }
    }

    for (unsigned pixel = 0u; pixel < max_pixels && e->active; ++pixel) {
        rdv_result rc = rdv_software_draw_tick(e);
        if (rc != RDV_OK)
            return rc;
    }
    return RDV_OK;
}

rdv_result rdv_software_draw_burst(rdv_software_graphics *e, unsigned max_pixels) {
    return draw_burst(e, max_pixels, NULL);
}

rdv_result rdv_software_graphics_fast_step(rdv_software_graphics *e, uint8_t opcode, uint8_t s2,
                                           uint32_t a, uint32_t b, uint32_t a_odd, uint32_t b_odd) {
    if (!e || !e->pixel_state || e->active || opcode < 0xd0u || opcode > 0xdfu)
        return RDV_ERR_CONFIG;
    if (!e->scalar_modes_valid || !e->scalar_modes_generation ||
        e->pixel_state->generation != e->scalar_modes_generation) {
        if (e->foreground_write_count != e->pixel_state->write_count[19] ||
            e->foreground_rgb_write_count != e->pixel_state->write_count[27])
            e->foreground_argb = false;
        e->foreground_write_count = e->pixel_state->write_count[19];
        e->foreground_rgb_write_count = e->pixel_state->write_count[27];
        if (e->pixel[1] != e->pixel_state->words[1] || e->pixel[2] != e->pixel_state->words[2])
            e->scalar_modes_valid = false;
        e->pixel[1] = e->pixel_state->words[1];
        e->pixel[2] = e->pixel_state->words[2];
    }

    const bool permissive = e->pixel_state->permissive_hardware;
    unsigned fields[2], n = 1u;
    uint32_t vals[2] = {a, a_odd};
    uint32_t dirs[2] = {b, b_odd};
    if (opcode < 0xd8u) {
        fields[0] = step_field(opcode, s2 & 1u, permissive);
    } else {
        static const uint8_t vector[8][2] = {{PX_X, PX_Y}, {PX_Q, PX_U}, {PX_R, PX_V},
                                             {PX_R, PX_V}, {PX_Z, PX_V}, {PX_G, PX_B},
                                             {PX_Z, PX_A}, {PX_NONE, PX_NONE}};
        fields[0] = vector[opcode - 0xd8u][0];
        fields[1] = vector[opcode - 0xd8u][1];
        n = 2u;
    }
    for (unsigned i = 0u; i < n; ++i) {
        const unsigned f = fields[i];
        set_shadow(e, f, vals[i], dirs[i]);
        if (((opcode == 0xd3u && !(s2 & 1u)) || opcode == 0xdbu) && i == 0u) {
            set_shadow(e, PX_G, vals[0], 0u);
            set_shadow(e, PX_B, vals[0], 0u);
        }
    }
    e->active_token = ++e->next_token;
    e->completed_token = e->active_token;
    return RDV_OK;
}

static inline void latch_draw_perspective(rdv_software_graphics *e) {
    if (e->perspective_profile == RDV_PERSPECTIVE_PATENT_CANDIDATE && e->risc->seed_rom &&
        e->risc->seed_rom_count == RDV_SEED_ROM_WORDS &&
        e->risc->seed_origin != RDV_SEED_PATENT_CANDIDATE)
        e->perspective_profile = RDV_PERSPECTIVE_SEED_ROM;
    e->active_perspective_profile = e->perspective_profile;
    e->active_seed_rom = e->risc->seed_rom;
    e->active_seed_rom_count = e->risc->seed_rom_count;
    e->active_seed_origin = e->risc->seed_origin;
}

static inline bool exec_draw1_copy565_core(rdv_software_graphics *e, uint32_t count_reg,
                                           uint32_t start_x, uint32_t start_u,
                                           uint32_t dx, uint32_t du) {
    const unsigned count = count_reg & 65535u;
    const unsigned fixed_fields = (1u << PX_Y) | (1u << PX_V);
    if (!count || count >= 32768u || (e->pixel[1] & 0x400u) ||
        (e->shadow_valid & fixed_fields) != fixed_fields || !(e->uv_mask_valid & 2u) ||
        !(e->pixel_state->known_bits[1] & 0x400u) ||
        (e->pixel_state->known_bits[2] & 2047u) != 2047u)
        return false;

    const uint32_t u_mask = e->pixel[2] & 2047u;
    const int32_t x = fixed_floor_s32(start_x), y = fixed_floor_s32(e->shadow[PX_Y]);
    const bool visible = x >= e->scissor_x0 && x < e->scissor_x1 && y >= e->scissor_y0 &&
                         y < e->scissor_y1 && !e->z_overflow;
    uint32_t src = 0u, dst = 0u;
    if (visible) {
        const uint32_t u = (start_u >> 16u) & u_mask;
        const uint32_t v = (e->shadow[PX_V] >> 16u) & e->uv_mask[1];
        uint64_t source = (uint64_t)e->pixel[0] + (uint64_t)v * e->src_stride + u * 2u;
        uint64_t dest = (uint64_t)e->pixel[4] + (uint64_t)(uint32_t)y * e->dst_stride +
                        (uint64_t)(uint32_t)x * 2u;
        if (e->risc->memory->wrap_local) {
            source &= e->local_mask;
            dest &= e->local_mask;
        }
        const uint64_t limit = rdv565_vram_limit(e);
        if (source + 2u > limit || dest + 2u > limit)
            return false;
        src = (uint32_t)source;
        dst = (uint32_t)dest;
    }

    if (visible)
        rdv_software_pixel_copy565(e, src, dst);

    e->shadow[PX_X] = start_x + dx;
    e->shadow[PX_U] = start_u + du;
    e->shadow_valid |= (1u << PX_X) | (1u << PX_U);
    e->uv_mask[0] = u_mask;
    e->uv_mask_valid |= 1u;
    e->risc->graphics_count = count - 1u;
    e->active_token = ++e->next_token;
    e->completed_token = e->active_token;
    return true;
}

bool rdv_software_graphics_fast_draw1_copy565(rdv_software_graphics *e, uint32_t count_reg,
                                              uint32_t start_x, uint32_t start_u,
                                              uint32_t dx, uint32_t du) {
    if (!e->native_point_copy || e->dst_fmt != 4u || !e->scalar_modes_valid ||
        !e->scalar_modes_generation || e->packet.kind != RDV_IC_DRAW ||
        e->packet.opcode != 0xf0u || e->packet.drawctl != 4u ||
        !e->pixel_state || e->pixel_state->generation != e->scalar_modes_generation ||
        e->next_token == UINT64_MAX || !e->risc || !e->risc->memory ||
        !e->risc->memory->local || e->risc->memory->local_bytes != (uint64_t)e->local_mask + 1u)
        return false;
    return exec_draw1_copy565_core(e, count_reg, start_x, start_u, dx, du);
}

/* DrawCtl 4 supplies X/U. The previous accepted draw is the render-state
 * guard, while Y, V, operands and masks come from the live V2200 shadows.
 * This fixed-layout kernel is compiled with the host C compiler. */
static bool try_draw1_copy565(rdv_software_graphics *e, const rdv_graphics_packet *p) {
    if (!e->native_point_copy || e->dst_fmt != 4u || p->opcode != 0xf0u ||
        p->kind != RDV_IC_DRAW || p->drawctl != 4u || p->parameter_pairs != 1u || p->repeated ||
        !e->pixel_state || !e->pixel_state->permissive_hardware || e->next_token == UINT64_MAX ||
        !reuse_scalar_modes(e, p))
        return false;

    if (!exec_draw1_copy565_core(e, p->count, p->operands[1][0], p->operands[1][1],
                                 p->operands[2][0], p->operands[2][1]))
        return false;
    memcpy(e->draw_values, e->shadow, sizeof(e->shadow));
    if (e->foreground_write_count != e->pixel_state->write_count[19] ||
        e->foreground_rgb_write_count != e->pixel_state->write_count[27])
        e->foreground_argb = false;
    e->foreground_write_count = e->pixel_state->write_count[19];
    e->foreground_rgb_write_count = e->pixel_state->write_count[27];
    if (p != &e->packet)
        e->packet = *p;
    e->scalar_modes_generation = e->pixel_state->generation;
    return true;
}

static rdv_result fast_draw(rdv_software_graphics *e, const rdv_graphics_packet *p,
                            unsigned *pixels_out, struct rdv_pixel_worker *worker) {
    uint64_t tok = 0u;
    if (pixels_out)
        *pixels_out = 0u;
    if (!e || !e->risc || !p || e->active)
        return RDV_ERR_CONFIG;
    if (try_draw1_copy565(e, p)) {
        if (pixels_out)
            *pixels_out = 1u;
        return RDV_OK;
    }
    rdv_result rc = rdv_software_draw_submit(e, p, &tok);
    if (rc != RDV_OK)
        return rc;
    latch_draw_perspective(e);

    const unsigned total = e->draw_remaining;
    while (e->active) {
        rc = !e->parallel && e->packet.kind == RDV_IC_DRAW && e->draw_remaining <= 1u
                 ? rdv_software_draw_tick(e)
                 : draw_burst(e, 65536u, worker);
        if (rc != RDV_OK) {
            e->active = false;
            return rc;
        }
    }
    if (pixels_out)
        *pixels_out = total;
    return RDV_OK;
}
rdv_result rdv_software_graphics_fast_draw(rdv_software_graphics *e, const rdv_graphics_packet *p,
                                           unsigned *pixels) {
    return fast_draw(e, p, pixels, NULL);
}

#ifdef RDV2X_THREADED_PIXELS
rdv_result rdv_software_fast_draw_threaded(rdv_software_graphics *e, const rdv_graphics_packet *p,
                                          unsigned *pixels, struct rdv_pixel_worker *worker) {
    return fast_draw(e, p, pixels, worker);
}
#endif

/* V2200 Rev B §10 Table 10 p56: StateData readback for Pixel/Draw shadow
 * registers (indices 112..125 and 131..133). */
bool rdv_software_graphics_read_state(const rdv_software_graphics *e, uint8_t state_index,
                                      uint32_t *out) {
    if (!e || !out)
        return false;
    const rvux_pixel_config *cfg = e->risc ? &e->risc->profile.pixel : NULL;
    if (cfg && cfg->x_direction_state_index && state_index == cfg->x_direction_state_index) {
        *out = e->x_negative ? 0x80000000u : 0u;
        return true;
    }
    switch (state_index) {
    case 112u: /* X (b31:b16) */
        *out = e->shadow[PX_X] & 0xffff0000u;
        return true;
    case 113u: /* Y (b31:b16) */
        *out = e->shadow[PX_Y] & 0xffff0000u;
        return true;
    case 114u: { /* Z (b27 = ZOvf, b26:b11 = Z) — §4.1 Table 4.1 p30 */
        const uint32_t z = e->shadow[PX_Z];
        const bool overflow = e->z_overflow ||
                              (cfg && cfg->z_readback_sign_sets_overflow && (z >> 31u));
        *out = (overflow ? 0x08000000u : 0u) | (z & 0x07fff800u);
        return true;
    }
    case 117u: /* F (b23:b16) */
        *out = e->shadow[PX_F] & 0x00ff0000u;
        return true;
    case 119u: /* U (b26:b16 = U, b15:b8 = UFrac) */
        *out = e->shadow[PX_U] & 0x07ffff00u;
        return true;
    case 121u: /* V (b26:b16 = V, b15:b8 = VFrac) */
        *out = e->shadow[PX_V] & 0x07ffff00u;
        return true;
    case 123u: /* UDir (b31) */
        *out = e->u_negative ? 0x80000000u : 0u;
        return true;
    case 125u: /* VDir (b31) */
        *out = e->v_negative ? 0x80000000u : 0u;
        return true;
    case 131u: /* DrawCtl (b15:b0) */
        *out = e->risc ? (e->risc->drawctl & 0xffffu) : 0u;
        return true;
    case 132u: /* XShadow (b31:b16 = X, b0 = XDir) */
        *out = (e->shadow[PX_X] & 0xffff0000u) | (e->x_negative ? 1u : 0u);
        return true;
    case 133u: /* Count (b31:b16) */
        *out = e->risc ? ((e->risc->graphics_count & 0xffffu) << 16u) : 0u;
        return true;
    default:
        return false;
    }
}
