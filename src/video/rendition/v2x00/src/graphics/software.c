/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-037/082/085/086: V2200 Rev B sections 2.6-2.11.
 * Integer fill semantics, Table 2.11d launch delays, and optional shared
 * DRAM timing at burst granularity.
 */
#include "rdv2x/pixel_registers.h"
#include "rdv2x/memory_fabric.h"
#include "rdv2x/seed_rom.h"
#include "rdv2x/software_graphics.h"
#include "software_internal.h"
#include <string.h>

void rdv_software_graphics_reset(rdv_software_graphics *e) {
    rdv_risc *r = e->risc;
    struct rdv_pixel_registers *pixels = e->pixel_state;
    rdv_fabric *fabric = e->fabric;
    bool sgram = e->sgram;
    const uint64_t memory_bytes_per_clock = e->memory_bytes_per_clock;
    const unsigned memory_clock_divisor = e->memory_clock_divisor;
    rdv_perspective_profile perspective_profile = e->perspective_profile;
    const bool multipass_depth_tolerance = e->multipass_depth_tolerance;
    memset(e, 0, sizeof(*e));
    e->risc = r;
    e->pixel_state = pixels;
    e->fabric = fabric;
    e->sgram = sgram;
    e->memory_bytes_per_clock = memory_bytes_per_clock;
    e->memory_clock_divisor = memory_clock_divisor;
    e->perspective_profile = perspective_profile;
    e->multipass_depth_tolerance = multipass_depth_tolerance;
}
void rdv_software_graphics_apply_hardware_defaults(rdv_software_graphics *e) {
    if (!e)
        return;
    e->shadow[3] = 1u << 24u;     /* PX_Q = 1.0 in 0.24 fixed point */
    e->shadow[8] = 255u << 16u;   /* PX_F = 255.0 (no fog) */
    e->shadow_valid = 0x7ffu;
    e->uv_mask[0] = 0x7ffu;
    e->uv_mask[1] = 0x7ffu;
    e->uv_mask_valid = 3u;
}
void rdv_software_graphics_bind_pixels(rdv_software_graphics *e,
                                       struct rdv_pixel_registers *pixels) {
    if (e && !e->active) {
        e->pixel_state = pixels;
        e->scalar_modes_valid = false;
        e->scalar_modes_generation = 0u;
    }
}
void rdv_software_graphics_init(rdv_software_graphics *e, rdv_risc *r, bool sgram) {
    memset(e, 0, sizeof(*e));
    e->risc = r;
    e->sgram = sgram;
    e->perspective_profile = RDV_PERSPECTIVE_SEED_ROM;
}
rdv_result rdv_software_graphics_set_perspective_profile(rdv_software_graphics *e,
                                                         rdv_perspective_profile profile) {
    if (!e)
        return RDV_ERR_CONFIG;
    switch (profile) {
    case RDV_PERSPECTIVE_SEED_ROM:
    case RDV_PERSPECTIVE_PATENT_CANDIDATE:
    case RDV_PERSPECTIVE_MATH_REFERENCE:
    case RDV_PERSPECTIVE_DISABLED:
        break;
    default:
        return RDV_ERR_CONFIG;
    }
    if (e->active)
        return RDV_STALL_DEPENDENCY;
    e->perspective_profile = profile;
    return RDV_OK;
}
rdv_result rdv_software_graphics_enable_research_profile(rdv_software_graphics *e,
                                                         rdv_perspective_profile profile,
                                                         uint32_t *seed_storage,
                                                         size_t seed_capacity) {
    rdv_result rc;
    if (!e || !e->risc)
        return RDV_ERR_CONFIG;
    if (e->active)
        return RDV_STALL_DEPENDENCY;
    if (profile == RDV_PERSPECTIVE_MATH_REFERENCE)
        return rdv_software_graphics_set_perspective_profile(e, profile);
    if (profile != RDV_PERSPECTIVE_PATENT_CANDIDATE)
        return RDV_ERR_CONFIG;
    if (e->risc->seed_rom && e->risc->seed_rom_count == RDV_SEED_ROM_WORDS &&
        e->risc->seed_origin != RDV_SEED_PATENT_CANDIDATE)
        return rdv_software_graphics_set_perspective_profile(e, RDV_PERSPECTIVE_SEED_ROM);
    if (!e->risc->seed_rom || e->risc->seed_origin != RDV_SEED_PATENT_CANDIDATE) {
        if (!seed_storage || seed_capacity < RDV_SEED_ROM_WORDS)
            return RDV_ERR_CONFIG;
        rc = rdv_risc_bind_seed_rom_candidate(e->risc, seed_storage, seed_capacity, 15u);
        if (rc != RDV_OK)
            return rc;
    }
    return rdv_software_graphics_set_perspective_profile(e, RDV_PERSPECTIVE_PATENT_CANDIDATE);
}
static bool cbrush_startup_can_be_skipped(const rdv_software_graphics *,
                                          const rdv_graphics_packet *, unsigned);
static void remember_cbrush(rdv_software_graphics *, const rdv_graphics_packet *);
static rdv_result submit_command(void *user, const rdv_graphics_packet *p, uint64_t *token) {
    rdv_software_graphics *e = user;
    unsigned bpp, offset, max_offset;
    uint64_t end;
    if (!e || !e->risc || !e->risc->memory || !p || !token)
        return RDV_ERR_CONFIG;
    if (e->active)
        return RDV_STALL_DEPENDENCY;
    if (p->kind == RDV_IC_STEP || p->kind == RDV_IC_DRAW || p->kind == RDV_IC_TRIANGLE) {
        rdv_result rc = rdv_software_draw_submit(e, p, token);
        if (rc == RDV_OK) {
            e->span_startup_remaining = 0u;
            e->span_bytes_per_pixel = 0u;
            e->span_bus_credit = 0u;
            e->span_batch_clocks = e->span_batch_pixels = 0u;
            if (e->active && e->pixel_state && e->pixel_state->permissive_hardware) {
                if (rdv_is_parameterized_span(e)) {
                    e->span_startup_remaining = rdv_rdraw_setup_clocks(e);
                    e->span_bytes_per_pixel = rdv_software_rdraw_bus_bytes(e);
                } else if (p->kind == RDV_IC_TRIANGLE && rdv_is_area_triangle(p)) {
                    e->span_startup_remaining = RDV_TRIANGLE_SETUP_CLOCKS;
                }
            }
            if (e->perspective_profile == RDV_PERSPECTIVE_PATENT_CANDIDATE && e->risc->seed_rom &&
                e->risc->seed_rom_count == RDV_SEED_ROM_WORDS &&
                e->risc->seed_origin != RDV_SEED_PATENT_CANDIDATE)
                e->perspective_profile = RDV_PERSPECTIVE_SEED_ROM;
            /* Snapshot the table binding and selected arithmetic at accept
             * time. Rebinding later cannot alter an in-flight draw packet. */
            e->active_perspective_profile = e->perspective_profile;
            e->active_seed_rom = e->risc->seed_rom;
            e->active_seed_rom_count = e->risc->seed_rom_count;
            e->active_seed_origin = e->risc->seed_origin;
        }
        return rc;
    }
    if (p->kind != RDV_IC_FILL || p->opcode < 0xe7u || p->opcode > 0xefu)
        return RDV_ERR_UNIMPLEMENTED;
    if (!p->length && e->pixel_state && e->pixel_state->permissive_hardware) {
        if (e->next_token == UINT64_MAX)
            return RDV_ERR_CONFIG;
        e->packet = *p;
        e->position = 0u;
        e->active_token = ++e->next_token;
        e->completed_token = e->active_token;
        e->active = false;
        *token = e->active_token;
        return RDV_OK;
    }
    bpp = p->fill_registers[0] & 7u;
    if (bpp != 1u && bpp != 2u && bpp != 4u)
        return RDV_ERR_CONFIG;
    if (p->base_address & (bpp - 1u))
        return RDV_ERR_ALIGNMENT;
    if (!p->length || p->length > (p->opcode == 0xeau ? 255u : 1984u))
        return RDV_ERR_CONFIG;
    if ((p->opcode == 0xedu && bpp == 4u) || (p->opcode == 0xeeu && bpp != 1u))
        return RDV_ERR_CONFIG;
    offset = p->opcode == 0xe8u ? 0u : p->fill_registers[3];
    max_offset = p->opcode == 0xeau   ? 63u
                 : p->opcode == 0xecu ? 7u
                 : p->opcode == 0xedu ? 15u
                 : p->opcode == 0xefu ? 4u / bpp - 1u
                                      : 31u;
    if (offset > max_offset) {
        if (e->pixel_state && e->pixel_state->permissive_hardware)
            offset &= max_offset;
        else
            return RDV_ERR_CONFIG;
    }
    /* mblt has eight fixed source words, no implicit source register wrap. */
    if (p->opcode == 0xeau && (uint64_t)offset + p->length > 256u)
        return RDV_ERR_CONFIG;
    end = (uint64_t)p->base_address + (uint64_t)p->length * bpp;
    if (!e->risc->memory->local || end > RDV_LOCAL_MAX ||
        (end > e->risc->memory->local_bytes && !e->risc->memory->permissive_unpopulated))
        return RDV_ERR_MEMORY;
    if (e->next_token == UINT64_MAX)
        return RDV_ERR_CONFIG;
    e->packet = *p;
    e->packet.fill_registers[3] = offset;
    e->position = 0u;
    e->source_word = e->source_remaining = 0u;
    e->source_skip = offset;
    /* V2200 SPEC Rev B, Table 2.11d. Preserve the cbrush setup signature and
     * register-write generations across fills so its documented fast-reissue
     * case can elide startup work without treating a same-value register
     * write as unchanged setup. */
    e->fill_startup_remaining = 0u;
    e->fill_clock_phase = 0u;
    e->fill_batch_pixels = 0u;
    if (p->opcode >= 0xecu && p->opcode <= 0xeeu) {
        if (!cbrush_startup_can_be_skipped(e, p, bpp)) {
            if (p->opcode == 0xecu)
                e->fill_startup_remaining = bpp == 1u ? 1u : bpp == 2u ? 3u : 7u;
            else if (p->opcode == 0xedu)
                e->fill_startup_remaining = bpp == 1u ? 3u : 7u;
            else
                e->fill_startup_remaining = 7u;
        }
        remember_cbrush(e, p);
    } else {
        e->previous_fill_was_cbrush = false;
    }
    if (p->opcode == 0xeau)
        e->fill_startup_remaining = (p->length + offset + 31u) / 32u;
    e->bytes_per_pixel = bpp;
    e->active_token = ++e->next_token;
    e->active = true;
    *token = e->active_token;
    return RDV_OK;
}
static rdv_result submit(void *user, const rdv_graphics_packet *p, uint64_t *token) {
    rdv_software_graphics *e = user;
    if (!e || !e->risc || !p)
        return RDV_ERR_CONFIG;
    const rvux_pixel_operation *op = &e->risc->profile.pixel.opcode[p->opcode];
    if (op->disabled)
        return RDV_ERR_UNIMPLEMENTED;
    const rdv_result rc = submit_command(user, p, token);
    if (rc == RDV_OK) {
        e->profile_startup_wait = op->startup_wait;
        e->profile_beat_wait = 0u;
    }
    return rc;
}
/* Not "poll": with link-time optimization (the Optimized build type), Apple's
   linker bound the network backends' calls to poll(2) to this static
   function of the same name, so net_null and net_slirp threads never slept
   or saw their events, spinning, hanging on close and crashing. */
static rdv_result software_poll(void *user, uint64_t token, bool *complete) {
    rdv_software_graphics *e = user;
    if (!e || !complete || !token || token > e->next_token)
        return RDV_ERR_CONFIG;
    *complete = token <= e->completed_token;
    return RDV_OK;
}
static bool fifo_item(rdv_software_graphics *e, unsigned bits, uint32_t *value) {
    if (!e->source_remaining) {
        if (!rdv_fifo_pop(&e->risc->input, &e->source_word))
            return false;
        e->source_remaining = 32u / bits;
    }
    *value = bits == 32u ? e->source_word : e->source_word >> (32u - bits);
    if (bits != 32u)
        e->source_word <<= bits;
    --e->source_remaining;
    return true;
}
static unsigned cbrush_words(uint8_t opcode, unsigned bpp) {
    if (opcode == 0xecu)
        return 2u * bpp;
    if (opcode == 0xedu)
        return 4u * bpp;
    return 8u;
}
static uint32_t cbrush_register_value(const rdv_graphics_packet *p, unsigned index) {
    if (index == 0u)
        return p->fill_registers[0];
    if (index == 1u)
        return p->fill_registers[3];
    return p->fill_registers[6u + index];
}
static uint64_t cbrush_register_write_issued(const rdv_risc *r, unsigned index) {
    unsigned physical = index == 0u ? 128u : index == 1u ? 131u : 128u + index + 6u;
    return r->register_written_issued[physical];
}
static bool cbrush_startup_can_be_skipped(const rdv_software_graphics *e,
                                          const rdv_graphics_packet *p, unsigned bpp) {
    unsigned words, i;
    if (!e->previous_fill_was_cbrush)
        return false;
    words = cbrush_words(p->opcode, bpp);
    for (i = 0u; i < 2u + words; ++i) {
        if (cbrush_register_value(p, i) != e->previous_cbrush_registers[i] ||
            cbrush_register_write_issued(e->risc, i) != e->previous_cbrush_write_issued[i])
            return false;
    }
    return true;
}
static void remember_cbrush(rdv_software_graphics *e, const rdv_graphics_packet *p) {
    unsigned i;
    e->previous_fill_was_cbrush = true;
    for (i = 0u; i < 10u; ++i) {
        e->previous_cbrush_registers[i] = cbrush_register_value(p, i);
        e->previous_cbrush_write_issued[i] = cbrush_register_write_issued(e->risc, i);
    }
}
/* RDV-EVID-213: the Fill Engine's color word is aligned to VRAM byte lanes.
 * §2.11 asks the guest to replicate a uniform subword color across those lanes.
 * The Win9x D3D driver clears RGB565 using two packed pixels in byte-fill mode. */
static inline uint32_t solid_fill_lane(uint32_t color, uint32_t address, unsigned bpp) {
    return color >> ((4u - bpp - (address & 3u)) * 8u);
}

static inline bool solid_fill_full_mask(const rdv_software_graphics *e, uint32_t mask) {
    return e->sgram ? mask == UINT32_MAX : (mask & 0x01010101u) == 0x01010101u;
}

static void store_solid_fill(uint8_t *dst, uint32_t address, unsigned bytes, uint32_t color) {
    const uint8_t lanes[] = {
        (uint8_t)(color >> 24u), (uint8_t)(color >> 16u), (uint8_t)(color >> 8u), (uint8_t)color
    };
    const unsigned lane = address & 3u;
    if (lane) {
        const unsigned head = bytes < 4u - lane ? bytes : 4u - lane;
        memcpy(dst, lanes + lane, head);
        dst += head;
        bytes -= head;
    }
    rdv_software_solid_span(dst, 4u, bytes / 4u, color);
    if (bytes & 3u)
        memcpy(dst + (bytes & ~3u), lanes, bytes & 3u);
}

static bool sgram_solid_block_fill(const rdv_software_graphics *e, const rdv_graphics_packet *p) {
    return e->sgram && p->kind == RDV_IC_FILL && p->opcode == 0xe8u &&
           p->fill_registers[1] == UINT32_MAX && e->fabric && e->fabric->cfg.sgram_block_fill;
}

uint64_t rdv_software_fill_memory_ready(const rdv_software_graphics *e, const rdv_graphics_packet *p,
                                        uint32_t address, unsigned pixels, uint64_t start) {
    const uint64_t bytes = (uint64_t)pixels * e->bytes_per_pixel;
    const uint32_t mask = p->fill_registers[1];
    const uint32_t enabled = mask & (e->sgram ? UINT32_MAX : 0x01010101u);
    uint64_t ready = start;
    if (!enabled || !bytes)
        return ready;
    if (sgram_solid_block_fill(e, p)) {
        (void)rdv_fabric_reserve_sgram_fill(e->fabric, address, bytes, ready, &ready);
        return ready;
    }
    /* SGRAM bit masks can require an old value. SDRAM uses byte enables. */
    if (e->sgram && mask != UINT32_MAX)
        (void)rdv_fabric_reserve_graphics(e->fabric, RDV_MASTER_FILL, address, 0u, bytes, ready, &ready);
    (void)rdv_fabric_reserve_graphics(e->fabric, RDV_MASTER_FILL, address, 0u, bytes, ready, &ready);
    return ready;
}

static rdv_result tick_one(void *user, uint64_t cycle, unsigned fill_pixel_budget) {
    rdv_software_graphics *e = user;
    const rdv_graphics_packet *p;
    uint32_t address, value = 0u, old, mask = 0u, index, word, bit, full_mask;
    unsigned bits, i, shift;
    bool write = true;
    rdv_result rc;
    if (!e || !e->risc)
        return RDV_ERR_CONFIG;
    if (!e->active)
        return RDV_OK;
    if (e->fill_startup_remaining) {
        --e->fill_startup_remaining;
        return RDV_OK;
    }
    p = &e->packet;
    if (p->kind != RDV_IC_FILL) {
        unsigned budget = 1u;
        if (p->kind == RDV_IC_TRIANGLE && e->pixel_state && e->pixel_state->permissive_hardware &&
            rdv_is_area_triangle(p))
            return rdv_software_triangle_clock(e, cycle);
        if (e->span_startup_remaining) {
            --e->span_startup_remaining;
            return RDV_OK;
        }
        uint64_t rate = e->memory_bytes_per_clock;
        uint64_t cost = rdv_rdraw_scaled_pixel_bytes(e, e->span_bytes_per_pixel);
        if (e->fabric && e->fabric->cfg.pixel_burst_bytes && rdv_is_parameterized_span(e)) {
            if (!e->span_batch_pixels && e->draw_remaining) {
                e->span_batch_pixels = e->draw_remaining;
                e->span_batch_clocks = rdv_software_rdraw_clocks(e, e->span_batch_pixels, cycle);
            }
            rate = e->span_batch_pixels;
            cost = e->span_batch_clocks;
        }
        if (rate && cost > rate) {
            e->span_bus_credit += rate;
            if (e->span_bus_credit < cost)
                return RDV_OK;
            e->span_bus_credit -= cost;
        }
        if (e->pixel_state && e->pixel_state->permissive_hardware && p->kind != RDV_IC_STEP &&
            !rdv_is_parameterized_span(e) &&
            (e->blend_en || (p->kind == RDV_IC_TRIANGLE && e->zmode && e->zwrite))) {
            /* RDV-EVID-212: other draw types retain approximate pacing. */
            e->pixel_clock_wait = !e->pixel_clock_wait;
            if (e->pixel_clock_wait)
                return RDV_OK;
        }
        if (p->kind == RDV_IC_DRAW && e->parallel) {
            /* SPEC 2.8: one aligned 32-bit destination block per span
             * clock in the ideal no-contention case. Edge blocks contain
             * fewer pixels. Memory/bus contention is still uncalibrated. */
            budget = rdv_parallel_pixels_to_boundary(rdv_parallel_word_lanes(e->bytes_per_pixel),
                                                     e->draw_values[0], e->x_negative);
        }
        if (p->kind == RDV_IC_TRIANGLE)
            return rdv_software_triangle_burst(e, budget);
        if (p->kind == RDV_IC_DRAW && budget > 1u)
            return rdv_software_draw_burst(e, budget);
        for (unsigned pixel = 0u; pixel < budget && e->active; ++pixel) {
            rc = rdv_software_draw_tick(e);
            if (rc != RDV_OK)
                return rc;
        }
        return RDV_OK;
    }
    address = p->base_address + e->position * e->bytes_per_pixel;
    /* A solid fill can write one fully enabled local-memory word without
     * decoding individual pixel masks. The caller only permits grouping
     * when all lanes fit in this clock. */
    /* RDV-EVID-210: coalesce stores without enlarging this clock's budget. */
    if (p->opcode == 0xe8u) {
        const unsigned lanes = 4u / e->bytes_per_pixel;
        const unsigned remaining = p->length - e->position;
        if ((address & 3u) == 0u && remaining >= lanes && fill_pixel_budget >= lanes &&
            solid_fill_full_mask(e, p->fill_registers[1])) {
            rc = rdv_memory_write(e->risc->memory, address, 4u, p->fill_registers[2]);
            if (rc != RDV_OK)
                return rc;
            e->position += lanes;
            if (e->position == p->length) {
                e->active = false;
                e->completed_token = e->active_token;
            }
            return RDV_OK;
        }
    }
    bits = e->bytes_per_pixel * 8u;
    full_mask = bits == 32u ? UINT32_MAX : (1u << bits) - 1u;
    index = e->position + (p->opcode == 0xe8u ? 0u : p->fill_registers[3]);
    switch (p->opcode) {
    case 0xe8u:
        value = solid_fill_lane(p->fill_registers[2], address, e->bytes_per_pixel);
        break;
    case 0xe9u:
    case 0xeau:
        word = p->fill_registers[8u + (p->opcode == 0xe9u ? 0u : index / 32u)];
        write = ((word >> (31u - (index & 31u))) & 1u) != 0u;
        value = p->fill_registers[2];
        break;
    case 0xecu:
    case 0xedu:
    case 0xeeu:
        index %= p->opcode == 0xecu ? 8u : p->opcode == 0xedu ? 16u : 32u;
        word = p->fill_registers[8u + index / (32u / bits)];
        value = word >> (32u - bits - (index % (32u / bits)) * bits);
        break;
    case 0xe7u:
    case 0xebu:
    case 0xefu:
        while (e->source_skip) {
            if (!fifo_item(e, p->opcode == 0xefu ? bits : 1u, &bit))
                return RDV_OK;
            --e->source_skip;
        }
        if (!fifo_item(e, p->opcode == 0xefu ? bits : 1u, &value))
            return RDV_OK;
        if (p->opcode == 0xefu) {
            if ((p->fill_registers[0] & 0x80u) && value == (p->fill_registers[2] & full_mask))
                write = false;
        } else {
            write = value != 0u || p->opcode == 0xe7u;
            value = p->fill_registers[value ? 2u : 8u];
        }
        break;
    default:
        return RDV_ERR_UNIMPLEMENTED;
    }
    /* Replicated color/mask words use physical big-endian byte lanes.
     * SDRAM byte enable is the low bit of each corresponding mask byte. */
    for (i = 0u; i < e->bytes_per_pixel; ++i) {
        shift = (3u - ((address + i) & 3u)) * 8u;
        word = (p->fill_registers[1] >> shift) & 255u;
        mask = (mask << 8u) | (e->sgram ? word : (word & 1u) ? 255u : 0u);
    }
    if (write && mask) {
        /* A fully enabled pixel does not need a destination read. Apart from
         * avoiding needless memory traffic, this is important for fills over
         * CPU-cache-backed memory: all actual writes still go through the
         * observer path below, while a write-only fill never consults a stale
         * CPU cache line. SGRAM's per-bit masks and SDRAM's byte enables both
         * arrive here as a native pixel mask. */
        if (mask == full_mask) {
            old = value;
        } else {
            rc = rdv_memory_read_local(e->risc->memory, address, e->bytes_per_pixel, &old);
            if (rc != RDV_OK)
                return rc;
        }
        rc = rdv_memory_write(e->risc->memory, address, e->bytes_per_pixel,
                              (old & ~mask) | (value & mask));
        if (rc != RDV_OK)
            return rc;
    }
    if (++e->position == p->length) {
        e->active = false;
        e->completed_token = e->active_token;
    }
    return RDV_OK;
}

static unsigned fill_burst_pixels(const rdv_software_graphics *e, uint32_t address) {
    const unsigned burst = e->fabric->cfg.pixel_burst_bytes;
    const unsigned pixels = (burst - (address & (burst - 1u))) / e->bytes_per_pixel;
    const unsigned remaining = e->packet.length - e->position;
    return pixels < remaining ? pixels : remaining;
}

static void reserve_fill_batch(rdv_software_graphics *e, uint32_t address, unsigned pixels,
                               uint64_t cycle) {
    e->fill_batch_pixels = pixels;
    e->fill_ready_cycle = rdv_software_fill_memory_ready(e, &e->packet, address, pixels, cycle);
}

/* A DRAM burst becomes visible on its completion clock. Only its stores may
 * be combined, and only when nothing observes individual local writes. */
static bool store_ready_solid_fill(rdv_software_graphics *e, unsigned budget) {
    const rdv_graphics_packet *p = &e->packet;
    const rdv_memory *m = e->risc->memory;
    const unsigned pixels_left = p->length - e->position;
    const unsigned pixels = budget < pixels_left ? budget : pixels_left;
    const unsigned bytes = pixels * e->bytes_per_pixel;
    const uint32_t address = p->base_address + e->position * e->bytes_per_pixel;
    const uint64_t end = (uint64_t)address + bytes;
    if (bytes < 8u || !m || !m->local || end > m->local_bytes || end > RDV_LOCAL_MAX ||
        (m->mmio_alias_base && address < (uint64_t)m->mmio_alias_base + 0xffdu &&
         end > m->mmio_alias_base) || m->write_watch || rdv_memory_write_observed(m, address, bytes))
        return false;
    store_solid_fill(m->local + address, address, bytes, p->fill_registers[2]);
    e->position += pixels;
    if (e->position == p->length) {
        e->active = false;
        e->completed_token = e->active_token;
    }
    return true;
}

static rdv_result tick(void *user, uint64_t cycle) {
    rdv_software_graphics *e = user;
    unsigned budget = 1u, consumed = 0u;
    bool chain_block_write = false;
    if (!e || !e->risc)
        return RDV_ERR_CONFIG;
    if (e->active && e->risc->custom_profile) {
        if (e->profile_startup_wait) {
            --e->profile_startup_wait;
            return RDV_OK;
        }
        if (e->profile_beat_wait) {
            --e->profile_beat_wait;
            return RDV_OK;
        }
        const unsigned clocks = e->risc->profile.pixel.opcode[e->packet.opcode].beat_clocks;
        e->profile_beat_wait = clocks ? clocks - 1u : 0u;
    }
    if (e->active && e->packet.kind == RDV_IC_FILL && !e->fill_startup_remaining) {
        const rdv_graphics_packet *p = &e->packet;
        if (e->fabric && e->fabric->cfg.pixel_burst_bytes) {
            chain_block_write = sgram_solid_block_fill(e, p);
            if (!e->fill_batch_pixels) {
                const unsigned bpp = e->bytes_per_pixel;
                const uint32_t address = p->base_address + e->position * bpp;
                budget = fill_burst_pixels(e, address);
                if (p->opcode == 0xe7u || p->opcode == 0xebu || p->opcode == 0xefu) {
                    const unsigned per_word = p->opcode == 0xefu ? 4u / bpp : 32u;
                    const unsigned items = e->source_remaining + e->risc->input.size * per_word;
                    if (items <= e->source_skip)
                        return tick_one(e, cycle, 1u);
                    if (budget > items - e->source_skip)
                        budget = items - e->source_skip;
                }
                reserve_fill_batch(e, address, budget, cycle);
            }
            if (cycle < e->fill_ready_cycle)
                return RDV_OK;
            budget = e->fill_batch_pixels;
            e->fill_batch_pixels = 0u;
        } else if (e->bytes_per_pixel && e->memory_bytes_per_clock) {
            const uint64_t pixel_cost =
                (uint64_t)e->bytes_per_pixel * (e->memory_clock_divisor ? e->memory_clock_divisor : 1u);
            const uint64_t credit = e->fill_clock_phase + e->memory_bytes_per_clock;
            const uint64_t pixels = credit / pixel_cost;
            e->fill_clock_phase = credit % pixel_cost;
            budget = pixels < p->length ? (unsigned)pixels : p->length;
        }
        if (p->opcode == 0xe8u && solid_fill_full_mask(e, p->fill_registers[1]) &&
            store_ready_solid_fill(e, budget))
            consumed = budget;
    }
    while (consumed < budget) {
        uint32_t position = e->position;
        rdv_result rc = tick_one(e, cycle, budget - consumed);
        if (rc != RDV_OK)
            return rc;
        if (!e->active || e->position == position)
            break; /* Startup, an empty FIFO, or non-fill work. */
        consumed += e->position - position;
    }
    /* A completed block write can hand the bus directly to the next
     * block. The next data still appears only at its own completion. */
    if (chain_block_write && e->active) {
        const uint32_t address = e->packet.base_address + e->position * e->bytes_per_pixel;
        reserve_fill_batch(e, address, fill_burst_pixels(e, address), cycle);
    }
    return RDV_OK;
}

static inline unsigned consume_wait(unsigned *wait, unsigned budget) {
    const unsigned clocks = *wait < budget ? *wait : budget;
    *wait -= clocks;
    return clocks;
}

unsigned rdv_software_graphics_consume_draw_wait(rdv_software_graphics *e, unsigned budget) {
    if (!budget || !e || !e->risc || !e->active || !rdv_is_parameterized_span(e))
        return 0u;
    const rdv_risc *r = e->risc;
    if (r->chip != RDV_CHIP_V1000 || r->graphics.user != e || r->graphics.tick != tick ||
        r->graphics.poll != software_poll || r->graphics_fill.valid || r->graphics_tri.valid ||
        !r->graphics_draw.valid || r->graphics_draw.token != e->active_token ||
        e->active_token <= e->completed_token || e->active_token > e->next_token)
        return 0u;

    /* Each of these waits returns before any render or fabric operation.
     * Polling the still-pending draw token cannot change state. */
    unsigned clocks = 0u;
    if (r->custom_profile) {
        clocks = consume_wait(&e->profile_startup_wait, budget);
        clocks += consume_wait(&e->profile_beat_wait, budget - clocks);
    }
    if (clocks == budget || !e->span_startup_remaining || e->fill_startup_remaining)
        return clocks;

    const unsigned beat = r->custom_profile ? r->profile.pixel.opcode[e->packet.opcode].beat_clocks : 0u;
    if (beat <= 1u)
        return clocks + consume_wait(&e->span_startup_remaining, budget - clocks);

    /* tick() starts a new beat before tick_one() decrements span setup.
     * A partial beat consumes its first setup clock and leaves the rest. */
    const uint64_t setup_clocks = (uint64_t)e->span_startup_remaining * beat;
    const unsigned remaining = budget - clocks;
    const unsigned setup = setup_clocks < remaining ? (unsigned)setup_clocks : remaining;
    const unsigned partial = setup % beat;
    e->span_startup_remaining -= setup / beat + (partial != 0u);
    e->profile_beat_wait = partial ? beat - partial : 0u;
    return clocks + setup;
}

static inline void fill_write_pixel_be(uint8_t *dst, unsigned bpp, uint32_t val, uint32_t mask,
                                       uint32_t full_mask) {
    if (!mask)
        return;
    if (mask == full_mask) {
        if (bpp == 1u) {
            dst[0] = (uint8_t)val;
        } else if (bpp == 2u) {
            dst[0] = (uint8_t)(val >> 8u);
            dst[1] = (uint8_t)val;
        } else {
            dst[0] = (uint8_t)(val >> 24u);
            dst[1] = (uint8_t)(val >> 16u);
            dst[2] = (uint8_t)(val >> 8u);
            dst[3] = (uint8_t)val;
        }
    } else {
        uint32_t old;
        if (bpp == 1u) {
            old = dst[0];
            dst[0] = (uint8_t)((old & ~mask) | (val & mask));
        } else if (bpp == 2u) {
            old = ((uint32_t)dst[0] << 8u) | dst[1];
            uint32_t res = (old & ~mask) | (val & mask);
            dst[0] = (uint8_t)(res >> 8u);
            dst[1] = (uint8_t)res;
        } else {
            old = ((uint32_t)dst[0] << 24u) | ((uint32_t)dst[1] << 16u) |
                  ((uint32_t)dst[2] << 8u) | dst[3];
            uint32_t res = (old & ~mask) | (val & mask);
            dst[0] = (uint8_t)(res >> 24u);
            dst[1] = (uint8_t)(res >> 16u);
            dst[2] = (uint8_t)(res >> 8u);
            dst[3] = (uint8_t)res;
        }
    }
}

static inline uint32_t fast_fill_pop_word(uint32_t *fifo_data, uint32_t *fifo_head,
                                          uint32_t *fifo_size, uint32_t fifo_mask,
                                          rdv_fast_fill_refill_fn refill, void *refill_user) {
    if (!*fifo_size && refill)
        refill(refill_user);
    if (!*fifo_size)
        return 0u;
    const uint32_t w = fifo_data[(*fifo_head) & fifo_mask];
    *fifo_head = (*fifo_head + 1u) & fifo_mask;
    (*fifo_size)--;
    return w;
}

rdv_result rdv_software_graphics_fast_fill(rdv_software_graphics *e, const rdv_graphics_packet *p,
                                           uint32_t *fifo_data, uint32_t *fifo_head,
                                           uint32_t *fifo_size, uint32_t fifo_mask,
                                           uint32_t total_fifo_avail,
                                           rdv_fast_fill_refill_fn refill, void *refill_user,
                                           unsigned *pixels_out) {
    if (pixels_out)
        *pixels_out = 0u;
    if (!e || !e->risc || !e->risc->memory || !e->risc->memory->local || !p || e->active)
        return RDV_ERR_CONFIG;
    if (p->kind != RDV_IC_FILL || p->opcode < 0xe7u || p->opcode > 0xefu)
        return RDV_ERR_UNIMPLEMENTED;
    if (!p->length) {
        if (e->pixel_state && e->pixel_state->permissive_hardware) {
            e->packet = *p;
            e->position = 0u;
            e->active_token = ++e->next_token;
            e->completed_token = e->active_token;
            e->active = false;
            return RDV_OK;
        }
        return RDV_ERR_CONFIG;
    }

    const unsigned bpp = p->fill_registers[0] & 7u;
    if (bpp != 1u && bpp != 2u && bpp != 4u)
        return RDV_ERR_CONFIG;
    if (p->base_address & (bpp - 1u))
        return RDV_ERR_ALIGNMENT;
    if (p->length > (p->opcode == 0xeau ? 255u : 1984u))
        return RDV_ERR_CONFIG;
    if ((p->opcode == 0xedu && bpp == 4u) || (p->opcode == 0xeeu && bpp != 1u))
        return RDV_ERR_CONFIG;
    unsigned offset = p->opcode == 0xe8u ? 0u : p->fill_registers[3];
    const unsigned max_offset = p->opcode == 0xeau   ? 63u
                                : p->opcode == 0xecu ? 7u
                                : p->opcode == 0xedu ? 15u
                                : p->opcode == 0xefu ? 4u / bpp - 1u
                                                     : 31u;
    if (offset > max_offset) {
        if (e->pixel_state && e->pixel_state->permissive_hardware)
            offset &= max_offset;
        else
            return RDV_ERR_CONFIG;
    }
    if (p->opcode == 0xeau && (uint64_t)offset + p->length > 256u)
        return RDV_ERR_CONFIG;
    const uint64_t end = (uint64_t)p->base_address + (uint64_t)p->length * bpp;
    rdv_memory *m = e->risc->memory;
    if (end > m->local_bytes || end > RDV_LOCAL_MAX)
        return RDV_ERR_MEMORY;

    /* For FIFO-consuming fills, require all needed FIFO words to be present now
     * (either in the 32-word hardware FIFO or staged in host_fifo via refill);
     * otherwise return RDV_STALL_INPUT with zero side effects for accurate fallback. */
    const bool uses_fifo = (p->opcode == 0xe7u || p->opcode == 0xebu || p->opcode == 0xefu);
    if (uses_fifo) {
        if (!fifo_data || !fifo_head || !fifo_size)
            return RDV_STALL_INPUT;
        unsigned needed_words;
        if (p->opcode == 0xefu) {
            const unsigned per_word = 4u / bpp;
            needed_words = (offset + p->length + per_word - 1u) / per_word;
        } else {
            needed_words = (offset + p->length + 31u) / 32u;
        }
        const uint32_t avail = (refill && total_fifo_avail > *fifo_size) ? total_fifo_avail : *fifo_size;
        if (avail < needed_words)
            return RDV_STALL_INPUT;
    }

    uint8_t *dst = m->local + p->base_address;
    const unsigned bits = bpp * 8u;
    const uint32_t full_mask = bits == 32u ? UINT32_MAX : (1u << bits) - 1u;
    const uint32_t raw_mask_reg = p->fill_registers[1];
    uint8_t byte_mask[4];
    for (unsigned i = 0u; i < 4u; ++i) {
        const uint8_t bm = (uint8_t)(raw_mask_reg >> ((3u - i) * 8u));
        byte_mask[i] = e->sgram ? bm : (bm & 1u) ? 255u : 0u;
    }
    const bool all_full = (byte_mask[0] == 255u && byte_mask[1] == 255u &&
                           byte_mask[2] == 255u && byte_mask[3] == 255u);
    uint32_t lane_mask[4];
    for (unsigned lane = 0u; lane < 4u; lane += bpp) {
        uint32_t mk = 0u;
        for (unsigned k = 0u; k < bpp; ++k)
            mk = (mk << 8u) | byte_mask[(lane + k) & 3u];
        lane_mask[lane] = mk;
    }

    const uint32_t fg = p->fill_registers[2];
    const uint32_t bg = p->fill_registers[8];
    const uint32_t len = p->length;

    switch (p->opcode) {
    case 0xe8u: { /* solid fill */
        if (all_full) {
            store_solid_fill(dst, p->base_address, len * bpp, fg);
            break;
        }
        for (uint32_t pos = 0u; pos < len; ++pos) {
            const uint32_t address = p->base_address + pos * bpp;
            fill_write_pixel_be(dst + pos * bpp, bpp, solid_fill_lane(fg, address, bpp),
                                lane_mask[address & 3u], full_mask);
        }
        break;
    }
    case 0xe9u: /* mbrush */
    case 0xeau: /* mblt */ {
        uint32_t pos = 0u;
        while (pos < len) {
            const uint32_t idx = pos + offset;
            const uint32_t word = p->fill_registers[8u + (p->opcode == 0xe9u ? 0u : idx >> 5u)];
            const unsigned bit_off = idx & 31u;
            uint32_t chunk = 32u - bit_off;
            if (chunk > len - pos)
                chunk = len - pos;
            if (word == 0u) {
                pos += chunk;
                continue;
            }
            if (word == 0xffffffffu && all_full) {
                rdv_software_solid_span(dst + pos * bpp, bpp, chunk, fg);
                pos += chunk;
                continue;
            }
            uint32_t shifted = word << bit_off;
            for (uint32_t k = 0u; k < chunk; ++k) {
                if (shifted & 0x80000000u) {
                    const uint32_t a = p->base_address + (pos + k) * bpp;
                    fill_write_pixel_be(dst + (pos + k) * bpp, bpp, fg,
                                        all_full ? full_mask : lane_mask[a & 3u], full_mask);
                }
                shifted <<= 1u;
            }
            pos += chunk;
        }
        break;
    }
    case 0xecu: /* cbrush8 */
    case 0xedu: /* cbrush16 */
    case 0xeeu: /* cbrush32 */ {
        const unsigned pat_len = p->opcode == 0xecu ? 8u : p->opcode == 0xedu ? 16u : 32u;
        const unsigned per_word = 32u / bits;
        uint32_t pat[32];
        for (unsigned k = 0u; k < pat_len; ++k) {
            const uint32_t w = p->fill_registers[8u + k / per_word];
            pat[k] = (w >> (32u - bits - (k % per_word) * bits)) & full_mask;
        }
        const unsigned pat_mask = pat_len - 1u;
        for (uint32_t pos = 0u; pos < len; ++pos) {
            const uint32_t val = pat[(pos + offset) & pat_mask];
            const uint32_t a = p->base_address + pos * bpp;
            fill_write_pixel_be(dst + pos * bpp, bpp, val,
                                all_full ? full_mask : lane_mask[a & 3u], full_mask);
        }
        break;
    }
    case 0xe7u: /* mbltfo (opaque mono FIFO blit) */
    case 0xebu: /* mbltf (transparent mono FIFO blit) */ {
        const bool opaque = (p->opcode == 0xe7u);
        uint32_t cur_word = 0u;
        unsigned bits_left = 0u;
        unsigned skip = offset;
        uint32_t pos = 0u;
        if (skip) {
            cur_word = fast_fill_pop_word(fifo_data, fifo_head, fifo_size, fifo_mask, refill,
                                          refill_user);
            cur_word <<= skip;
            bits_left = 32u - skip;
        }
        while (pos < len) {
            if (!bits_left) {
                cur_word = fast_fill_pop_word(fifo_data, fifo_head, fifo_size, fifo_mask, refill,
                                              refill_user);
                bits_left = 32u;
            }
            uint32_t chunk = bits_left < (len - pos) ? bits_left : (len - pos);
            if (cur_word == 0u && !opaque) {
                pos += chunk;
                bits_left -= chunk;
                continue;
            }
            if (cur_word == 0u && opaque && all_full && chunk == bits_left) {
                rdv_software_solid_span(dst + pos * bpp, bpp, chunk, bg);
                pos += chunk;
                bits_left = 0u;
                continue;
            }
            if (cur_word == 0xffffffffu && all_full && chunk == bits_left) {
                rdv_software_solid_span(dst + pos * bpp, bpp, chunk, fg);
                pos += chunk;
                bits_left = 0u;
                continue;
            }
            for (uint32_t k = 0u; k < chunk; ++k) {
                const bool one = (cur_word & 0x80000000u) != 0u;
                cur_word <<= 1u;
                if (one || opaque) {
                    const uint32_t a = p->base_address + (pos + k) * bpp;
                    fill_write_pixel_be(dst + (pos + k) * bpp, bpp, one ? fg : bg,
                                        all_full ? full_mask : lane_mask[a & 3u], full_mask);
                }
            }
            pos += chunk;
            bits_left -= chunk;
        }
        break;
    }
    case 0xefu: /* cbltf (color FIFO blit) */ {
        const bool chroma = (p->fill_registers[0] & 0x80u) != 0u;
        const uint32_t key = fg & full_mask;
        const unsigned per_word = 4u / bpp;
        uint32_t cur_word = 0u;
        unsigned rem = 0u;
        if (offset) {
            cur_word = fast_fill_pop_word(fifo_data, fifo_head, fifo_size, fifo_mask, refill,
                                          refill_user);
            if (bits < 32u)
                cur_word <<= (offset * bits);
            rem = per_word - offset;
        }
        if (!chroma && all_full && !rem) {
            /* Ultra-fast aligned whole-word FIFO -> BE VRAM copy */
            uint32_t pos = 0u;
            while (pos + per_word <= len) {
                uint32_t w = fast_fill_pop_word(fifo_data, fifo_head, fifo_size, fifo_mask, refill,
                                                refill_user);
                uint32_t be = ((w & 0xffu) << 24u) | ((w & 0xff00u) << 8u) |
                              ((w >> 8u) & 0xff00u) | (w >> 24u);
                memcpy(dst + pos * bpp, &be, 4u);
                pos += per_word;
            }
            if (pos < len) {
                cur_word = fast_fill_pop_word(fifo_data, fifo_head, fifo_size, fifo_mask, refill,
                                              refill_user);
                for (; pos < len; ++pos) {
                    const uint32_t val = (bits == 32u) ? cur_word : (cur_word >> (32u - bits));
                    if (bits != 32u)
                        cur_word <<= bits;
                    fill_write_pixel_be(dst + pos * bpp, bpp, val, full_mask, full_mask);
                }
            }
        } else {
            for (uint32_t pos = 0u; pos < len; ++pos) {
                if (!rem) {
                    cur_word = fast_fill_pop_word(fifo_data, fifo_head, fifo_size, fifo_mask,
                                                  refill, refill_user);
                    rem = per_word;
                }
                const uint32_t val = (bits == 32u) ? cur_word : (cur_word >> (32u - bits));
                if (bits != 32u)
                    cur_word <<= bits;
                --rem;
                if (chroma && val == key)
                    continue;
                const uint32_t a = p->base_address + pos * bpp;
                fill_write_pixel_be(dst + pos * bpp, bpp, val,
                                    all_full ? full_mask : lane_mask[a & 3u], full_mask);
            }
        }
        break;
    }
    default:
        return RDV_ERR_UNIMPLEMENTED;
    }

    if (rdv_memory_write_observed(m, p->base_address, len * bpp))
        m->write_observer(m->write_observer_user, p->base_address, len * bpp);
    if (m->write_watch)
        m->write_watch(m->write_watch_user, p->base_address, len * bpp);

    if (p->opcode >= 0xecu && p->opcode <= 0xeeu)
        remember_cbrush(e, p);
    else
        e->previous_fill_was_cbrush = false;

    e->packet = *p;
    e->position = len;
    e->bytes_per_pixel = bpp;
    e->active_token = ++e->next_token;
    e->completed_token = e->active_token;
    e->active = false;
    if (pixels_out)
        *pixels_out = len;
    return RDV_OK;
}

rdv_graphics_interface rdv_software_graphics_interface(rdv_software_graphics *e) {
    rdv_graphics_interface result = {e, submit, software_poll, tick};
    return result;
}
