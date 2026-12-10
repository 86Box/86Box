/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-008/013/014/030: Spec §2.2 pp6-7; §3.1-3.3 pp25-26.
 * Unverified phase details: RDV-EVID-009. See RDV-EVID-021/022. Side effect reads (FIFO pop)
 * are performed only after the issue stage has confirmed readiness.
 */
#include "rdv2x/risc.h"
#include "register_file_internal.h"
#include "../memory_controller/fabric_internal.h"
#include <string.h>
static const uint32_t constants[32] = {
    0,           0,        0x8000,      0x80000000u, 0xff000000u, 0x00ff0000u, 0xff00u, 0xff,
    0xffff0000u, 0xffff,   0xff00ff00u, 0x00ff00ffu, 0,           0xffffffffu, 0,       0x10000u,
    0xffffffffu, 0x10000u, 0x7fffffu,   0x02000000u, 0x00800000u, 0x20000u,    0xb000u, 0xb800u,
    0xc000u,     0xc800u,  0xd000u,     0xd800u,     0xe000u,     0xe800u,     0xf000u, 0xf800u};
unsigned rdv_physical_index(const rdv_risc *r, unsigned index) {
    if (index >= 64u && index <= 127u) {
        unsigned segment = (index >> 4u) & 3u;
        unsigned offset = (r->seg >> (segment * 4u)) & 7u;
        return 128u + (offset << 4u) + (index & 15u);
    }
    return index;
}
uint32_t rdv_risc_peek_reg(const rdv_risc *r, uint8_t index) {
    if (index < 32u)
        return constants[index];
    if (index == 33u || index == 32u || index == 40u || index == 41u) {
        uint32_t v = 0;
        (void)rdv_fifo_peek(&r->input, &v);
        if (index == 32u || index == 40u)
            v = (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
        return v;
    }
    if (index == 34u)
        return r->seed;
    if (index == 35u)
        return (r->seg | 0x8888u) | (r->seed_index << 19);
    if (index == 36u)
        return r->scale;
    if (index == 37u) {
        uint32_t v = r->flag;
        if (r->pixel_status)
            v = (v & ~0x30000u) | (r->pixel_status(r->pixel_status_user) & 0x30000u);
        /* Flag.PixelBusy is read-only live engine state, not a stored Flag
         * bit. Firmware uses it to synchronize fill/triangle/draw commands. */
        if (rdv_risc_graphics_busy(r))
            v |= (1u << 1);
        else
            v &= ~(1u << 1);
        if (r->input.size)
            v |= (1u << 31);
        else
            v &= ~(1u << 31);
        if (r->output.size < rdv_risc_fifo_threshold(r, r->profile.risc.output_flag_limit))
            v |= (1u << 2);
        else
            v &= ~(1u << 2);
        return v;
    }
    if (index == 38u || index == 46u)
        return index == 46u ? (r->clip & 0x3cu) : r->clip;
    if (index == 39u)
        return r->timer_base + (uint32_t)(r->cycles - r->timer_epoch_cycle);
    if (index == 47u) {
        /* V2200 Rev B §3.6 Table 3.6 p27: bit 31 (RISCIntr) is asserted when
         * any enabled RISC interrupt (bits 5:0 & bits 21:16) is active. */
        uint32_t v = r->riscintr & 0x003fc03fu;
        if ((v & (v >> 16u)) & 0x3fu)
            v |= 0x80000000u;
        return v;
    }
    if (index == 56u)
        return 0xfffff000u; /* msk12, Table 2.2b p7 */
    if (index == 57u)
        return 0xfffff800u; /* msk11, Table 2.2b p7 */
    if (index >= 64u)
        return r->gpr[rdv_physical_index(r, index)];
    return 0;
}
rdv_result rdv_risc_write_reg(rdv_risc *r, uint8_t index, uint32_t value) {
    /* V2200 Rev B Table 2.2b p7: writes to read-only constants (%0..%31,
     * %56 msk12, %57 msk11) and read-only special registers are ignored. */
    if (index < 32u || index == 32u || index == 34u || index == 36u || index == 38u ||
        index == 41u || index == 46u || index == 56u || index == 57u)
        return RDV_OK;
    if (index == 33u)
        return rdv_fifo_push(&r->output, value) ? RDV_OK : RDV_STALL_OUTPUT;
    if (index == 35u) {
        r->seg = value & 0x7777u;
        return RDV_OK;
    }
    if (index == 40u) {
        r->drawctl = value;
        return RDV_OK;
    } /* write-only alias */
    if (index == 37u) {
        /* SPEC §3.2 p25: preserve only architecturally writable fields. */
        /* RDV-EVID-089: SignalSys is set-only; host Intr W1C clears it. */
        const uint32_t old_flag = r->flag;
        r->flag = (old_flag & ~0x400000f8u) | (value & 0x400000f9u);
        if (((old_flag ^ r->flag) & 8u) && r->timing_callback == rdv_fabric_timing)
            rdv_fabric_sync_icache((rdv_fabric *)r->timing_user, !(r->flag & 8u));
        return RDV_OK;
    }
    if (index == 39u) {
        r->timer_base = value;
        r->timer_epoch_cycle = r->cycles;
        return RDV_OK;
    }
    if (index == 47u) {
        r->riscintr = (r->riscintr & ~0x003f0000u) | (value & 0x003f0000u);
        r->riscintr &= ~(value & 0x3fu);
        return RDV_OK;
    }
    if (index >= 64u) {
        rdv_risc_write_gpr(r, rdv_physical_index(r, index), value);
        return RDV_OK;
    }
    return r->strict_hazards ? RDV_ERR_UNIMPLEMENTED : RDV_OK;
}
void rdv_risc_triangle_shadow_write(rdv_risc *r, unsigned index, uint32_t value) {
    static const unsigned groups[6][3] = {{4u, 6u, 7u},    {8u, 10u, 11u},  {20u, 22u, 23u},
                                          {24u, 26u, 27u}, {36u, 38u, 39u}, {40u, 42u, 43u}};
    unsigned group, lane;
    if (index >= 48u || (r->drawctl & 15u) != 11u)
        return;
    r->triangle_shadow[index] = value;
    r->triangle_shadow_valid |= UINT64_C(1) << index;
    if (index >= 4u && index <= 7u)
        r->triangle_shadow_iter_color &= ~(1u << (index - 4u));
    if (!(r->drawctl & 0x4000u))
        return;
    for (group = 0u; group < 6u; group++) {
        for (lane = 0u; lane < 3u; lane++) {
            unsigned target = groups[group][lane];
            unsigned j;
            if (target != index)
                continue;
            for (j = 0u; j < 3u; j++) {
                unsigned replicated = groups[group][j];
                r->triangle_shadow[replicated] = value;
                r->triangle_shadow_valid |= UINT64_C(1) << replicated;
                if (replicated >= 4u && replicated <= 7u)
                    r->triangle_shadow_iter_color &= ~(1u << (replicated - 4u));
            }
            return;
        }
    }
}
bool rdv_risc_triangle_shadow_read(const rdv_risc *r, unsigned index, uint32_t *value) {
    if (!r || !value || index >= 48u || !(r->triangle_shadow_valid & (UINT64_C(1) << index)))
        return false;
    *value = r->triangle_shadow[index];
    return true;
}
void rdv_risc_write_gpr(rdv_risc *r, unsigned physical, uint32_t value) {
    if (physical >= 256u)
        return;
    r->gpr[physical] = value;
    if (physical >= 128u && physical < 176u)
        rdv_risc_triangle_shadow_write(r, physical - 128u, value);
}
void rdv_risc_reset_held(rdv_risc *r) {
    rdv_chip chip = r->chip;
    rvux_profile profile = r->profile;
    uint64_t profile_revision = r->profile_revision;
    bool custom_profile = r->custom_profile;
    bool custom_instruction_timing = r->custom_instruction_timing;
    bool custom_issue_rules = r->custom_issue_rules;
    bool board_wrap_local = r->board_wrap_local;
    rdv_memory *mem = r->memory;
    rdv_graphics_interface graphics = r->graphics;
    bool graphics_tick_only_when_busy = r->graphics_tick_only_when_busy;
    bool strict_triangle_step = r->strict_triangle_step;
    rdv_risc_fault_callback fault_callback = r->fault_callback;
    void *fault_user = r->fault_user;
    void (*log)(void *, const char *) = r->log;
    void *user = r->log_user;
    rdv_timing_callback timing_callback = r->timing_callback;
    void *timing_user = r->timing_user;
    const uint32_t *table = r->seed_rom;
    size_t table_words = r->seed_rom_count;
    rdv_seed_origin table_origin = r->seed_origin;
    void *pixel_user = r->pixel_user, *prefetch_user = r->prefetch_user;
    void *pixel_status_user = r->pixel_status_user;
    uint32_t (*pixel_status)(void *) = r->pixel_status;
    rdv_result (*pixel_write)(void *, uint8_t, uint32_t) = r->pixel_register_write;
    rdv_result (*prefetch)(void *, uint32_t) = r->prefetch;
    memset(r, 0, sizeof(*r));
    for (unsigned i = 0; i < RDV_PIPELINE_DEPTH; ++i)
        r->stage[i] = &r->stage_storage[i];
    r->chip = chip;
    r->profile = profile;
    r->profile_revision = profile_revision;
    r->custom_profile = custom_profile;
    r->custom_instruction_timing = custom_instruction_timing;
    r->custom_issue_rules = custom_issue_rules;
    r->board_wrap_local = board_wrap_local;
    r->memory = mem;
    r->seed_rom = table;
    r->seed_rom_count = table_words;
    r->seed_origin = table_origin;
    r->pixel_user = pixel_user;
    r->pixel_register_write = pixel_write;
    r->pixel_status_user = pixel_status_user;
    r->pixel_status = pixel_status;
    r->prefetch_user = prefetch_user;
    r->prefetch = prefetch;
    r->fault_callback = fault_callback;
    r->fault_user = fault_user;
    r->log = log;
    r->log_user = user;
    r->fetch_pc = 0xfffffff0u;
    r->graphics = graphics;
    r->graphics_tick_only_when_busy = graphics_tick_only_when_busy;
    r->timing_user = timing_user;
    r->timing_callback = timing_callback;
    r->strict_hazards = true;
    r->strict_triangle_step = strict_triangle_step;
    r->halted = true;
    r->flag = (1u << 3); /* SPEC §3.2: ICacheOff forced on reset. */
    if (r->timing_callback == rdv_fabric_timing)
        rdv_fabric_sync_icache((rdv_fabric *)r->timing_user, false);
    rdv_fifo_init(&r->input, profile.risc.input_fifo_words);
    rdv_fifo_init(&r->output, profile.risc.output_fifo_words);
}
void rdv_risc_init(rdv_risc *r, rdv_chip chip, rdv_memory *mem) {
    memset(r, 0, sizeof(*r));
    r->chip = chip;
    r->memory = mem;
    (void)rvux_profile_load(&r->profile, "v2200");
    if (chip == RDV_CHIP_V2100) {
        r->profile.risc.output_decode_limit = 0u;
        r->profile.risc.output_flag_limit = 0u;
    }
    rdv_risc_reset_held(r);
}
rdv_result rdv_risc_set_profile(rdv_risc *r, const rvux_profile *profile) {
    if (!r || !rvux_profile_valid(profile))
        return RDV_ERR_CONFIG;
    if (profile->local_addressing == RVUX_LOCAL_WRAP &&
        (!r->memory || !r->memory->local_bytes ||
         (r->memory->local_bytes & (r->memory->local_bytes - 1u))))
        return RDV_ERR_CONFIG;
    if (r->cycles || !r->halted || r->input.size || r->output.size)
        return RDV_STALL_DEPENDENCY;
    if (r->memory) {
        if (r->profile.local_addressing == RVUX_LOCAL_INHERIT)
            r->board_wrap_local = r->memory->wrap_local;
        r->memory->wrap_local = profile->local_addressing == RVUX_LOCAL_INHERIT ?
            r->board_wrap_local : profile->local_addressing == RVUX_LOCAL_WRAP;
    }
    r->profile = *profile;
    r->profile_revision++;
    r->custom_profile = !rvux_profile_is_default(profile);
    r->custom_instruction_timing = false;
    r->custom_issue_rules = false;
    for (unsigned i = 0; i < RVUX_OP_COUNT; ++i) {
        const rvux_operation *op = &profile->risc.opcode[i];
        r->custom_instruction_timing |= op->latency || op->odd_latency || op->launch_clocks ||
                                        op->resources;
        r->custom_issue_rules |= op->disabled || op->resources || profile->pixel.opcode[i].disabled;
    }
    rdv_fifo_init(&r->input, profile->risc.input_fifo_words);
    rdv_fifo_init(&r->output, profile->risc.output_fifo_words);
    return RDV_OK;
}
void rdv_risc_host_start(rdv_risc *r, uint32_t address) {
    size_t n;
    for (n = 0; n < RDV_PIPELINE_DEPTH; n++)
        memset(r->stage[n], 0, sizeof(*r->stage[n]));
    r->fetch_pc = address;
    r->halted = false;
    r->stopping = false;
    r->faulted = false;
    r->fault_pc = 0u;
    r->fault_ir = 0u;
    r->last_error = RDV_OK;
    r->fetch_request_active = false;
    r->delay_slot_pending = false;
    r->branch_redirect_pending = false;
    r->host_delay_slot_valid = false;
}

/* RDV-EVID-021/022: transport bindings are *not* undocumented hardware. */
rdv_result rdv_risc_bind_seed_rom(rdv_risc *r, const uint32_t *table, size_t words) {
    if (!r)
        return RDV_ERR_CONFIG;
    if (table && words != 8192u)
        return RDV_ERR_CONFIG;
    if (!table && words != 0u)
        return RDV_ERR_CONFIG;
    r->seed_rom = table;
    r->seed_rom_count = words;
    r->seed_origin = RDV_SEED_UNKNOWN;
    return RDV_OK;
}
void rdv_risc_bind_pixel_registers(rdv_risc *r, void *user,
                                   rdv_result (*write)(void *, uint8_t, uint32_t)) {
    if (!r)
        return;
    r->pixel_user = user;
    r->pixel_register_write = write;
}
void rdv_risc_bind_prefetch(rdv_risc *r, void *user, rdv_result (*request)(void *, uint32_t)) {
    if (!r)
        return;
    r->prefetch_user = user;
    r->prefetch = request;
}

/* RDV-EVID-026: provenance metadata is an API assertion, not independently
 * checked authenticity. Host is responsible for source-file verification. */
rdv_result rdv_risc_bind_seed_rom_labeled(rdv_risc *r, const uint32_t *table, size_t words,
                                          rdv_seed_origin origin) {
    rdv_result rc;
    if (origin < RDV_SEED_UNKNOWN || origin > RDV_SEED_TEST_FIXTURE)
        return RDV_ERR_CONFIG;
    if (table && origin == RDV_SEED_UNKNOWN)
        return RDV_ERR_CONFIG;
    rc = rdv_risc_bind_seed_rom(r, table, words);
    if (rc == RDV_OK)
        r->seed_origin = table ? origin : RDV_SEED_UNKNOWN;
    return rc;
}

void rdv_risc_bind_pixel_status(rdv_risc *r, void *user, uint32_t (*status)(void *)) {
    if (!r)
        return;
    r->pixel_status_user = user;
    r->pixel_status = status;
}
