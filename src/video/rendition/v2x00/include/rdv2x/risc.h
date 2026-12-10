/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-007..011: V2200 spec §2.12 p24, §2.2 p6, §2.5 p11.
 * Functional in-order, five-latch experimental model. Timing F2 (ordered),
 * not yet hardware-cycle-validated: see docs/validation.md.
 */
#ifndef RDV2X_RISC_H
#define RDV2X_RISC_H
#include "fifo.h"
#include "graphics.h"
#include "isa.h"
#include "memory.h"
#include "timing.h"
#include "rvux/profile.h"
/* RDV-EVID-026: explicit provenance is mandatory for research outputs.
 * No value in this enum implies the CPU has verified any ROM's silicon origin.
 */
typedef enum rdv_seed_origin {
    RDV_SEED_UNKNOWN = 0,
    RDV_SEED_HARDWARE_DUMP = 1,
    RDV_SEED_PATENT_CANDIDATE = 2,
    RDV_SEED_TEST_FIXTURE = 3
} rdv_seed_origin;
typedef enum rdv_stage_id {
    RDV_F = RVUX_FETCH, RDV_D = RVUX_DECODE, RDV_X1 = RVUX_EXECUTE,
    RDV_X2 = RVUX_MEMORY, RDV_W = RVUX_WRITEBACK
} rdv_stage_id;
typedef struct rdv_latch {
    /* RDV-EVID-084: speculative instruction fetch failures retire only
     * when the instruction reaches issue on the surviving control path. */
    rdv_result fetch_error;
    bool valid, executed, mem_done, writes_result, branch_taken;
    uint32_t pc, a, b, result, address, target;
    uint32_t next_pc; /* Architectural successor, including a preceding redirect. */
    uint32_t a_odd, b_odd, result_odd, c;
    uint32_t paired_raw; /* nonzero for a second scalar instruction in this latch */
    uint32_t seed_value, seed_index, scale_value, seg_value;
    uint32_t pixel_value, prefetch_address;
    uint8_t dest, dest_physical, dest_odd_physical, width, clip_bits, clip_count, pixel_index;
    uint8_t sort_index[3];
    bool writes_odd, writes_clip, writes_seg, writes_seed;
    bool pixel_write, prefetch_request;
    /* RDV-EVID-031/032: X2 transaction is scheduled once and is held
     * until ready; W must never retire twice while X2 is blocked. */
    bool memory_requested;
    uint64_t memory_ready_cycle;
    /* RDV-EVID-033: issue duration and result forwarding availability. */
    uint8_t extra_x1_launch_cycles;
    uint64_t result_ready_cycle, odd_result_ready_cycle;
    uint64_t stage_ready_cycle;
    uint64_t graphics_token;
    uint8_t graphics_write_count;
    bool writes_graphics_count;
    uint16_t graphics_count_value;
    bool graphics_submitted;
    bool has_graphics;
    bool fast_scalar;
    rdv_instruction ir;
    /* Fetch initializes the compact prefix. Graphics issue builds the packet
     * and multi-output arrays only for instructions that use them. */
    uint8_t graphics_write_physical[RDV_GRAPHICS_OPERANDS];
    uint32_t graphics_write_value[RDV_GRAPHICS_OPERANDS];
    rdv_graphics_packet graphics;
} rdv_latch;

struct rdv_risc;
/* Called once when the RISC faults. A NULL latch denotes an asynchronous
 * graphics failure. The callback observes the state before it can be reset. */
typedef void (*rdv_risc_fault_callback)(void *user, const struct rdv_risc *, const rdv_latch *);

typedef struct rdv_native_decode {
    rdv_instruction ir;
    bool fast_scalar;
} rdv_native_decode;

typedef struct rdv_risc {
    rdv_chip chip;
    rvux_profile profile;
    uint64_t profile_revision;
    bool custom_profile;
    bool custom_instruction_timing;
    bool custom_issue_rules;
    bool board_wrap_local;
    uint64_t resource_ready[RVUX_RESOURCE_COUNT];
    rdv_memory *memory;
    rdv_fifo input, output;
    uint32_t gpr[256];
    /* RDV-EVID-086: Triangle Engine's private shadow of a0-q15. The
     * architectural GPR array remains independent of DrawCtl mono copies. */
    uint32_t triangle_shadow[48];
    uint64_t triangle_shadow_valid;
    uint32_t triangle_shadow_iter_color;
    uint32_t seg, flag, clip, scale, seed, seed_index, riscintr, drawctl;
    uint32_t fetch_pc;
    /* External silicon table, never guessed or synthesized. 8192 BE-equivalent
       32-bit output words, indexed by the normalized 13-bit seed input. */
    const uint32_t *seed_rom;
    size_t seed_rom_count;
    rdv_seed_origin seed_origin;
    /* Optional hardware targets: no graphics engine is assumed to exist. */
    void *pixel_status_user;
    uint32_t (*pixel_status)(void *);
    void *pixel_user;
    rdv_result (*pixel_register_write)(void *, uint8_t, uint32_t);
    void *prefetch_user;
    rdv_result (*prefetch)(void *, uint32_t);
    rdv_graphics_interface graphics;
    rdv_graphics_pending graphics_fill;
    rdv_graphics_pending graphics_tri;
    rdv_graphics_pending graphics_draw;
    uint64_t graphics_submissions;
    uint32_t graphics_count;
    uint64_t last_drawctl_issued;
    uint64_t last_fill_issued;
    uint64_t last_count_issued;
    uint64_t last_triangle_issued;
    uint64_t register_written_issued[256];
    uint8_t register_written_valid[256];
    bool drawctl_issued_valid;
    bool fill_issued_valid;
    bool count_issued_valid;
    bool triangle_issued_valid;
    uint32_t last_prefetch_address;
    uint64_t prefetch_requests;
    /* Each stage owns one slot, recycled as instructions advance. */
    rdv_latch *stage[RDV_PIPELINE_DEPTH];
    rdv_latch stage_storage[RDV_PIPELINE_DEPTH];
    uint64_t cycles, retired, stalls, branches, issued;
    rdv_timing_counters timing_counters;
    void *timing_user;
    rdv_timing_callback timing_callback;
    bool fetch_request_active;
    uint32_t fetch_request_pc;
    uint64_t fetch_ready_cycle;
    /* RDV-EVID-034: branch delay slot survives late instruction fetch. */
    bool delay_slot_pending, branch_redirect_pending;
    /* RDV-EVID-091: held-drain NOP consumed the architectural slot, while
     * host DecodePC/StateData still address that paused decode location. */
    bool host_delay_slot_valid;
    uint32_t delay_slot_pc, delay_slot_next_pc, branch_redirect_target;
    uint64_t hazards_rejected;
    uint32_t timer_base;
    uint64_t timer_epoch_cycle;
    uint64_t special_written_issued[256];
    uint8_t special_written_valid[256];
    uint64_t seed_index_written_issued;
    bool seed_index_written_valid;
    /* RDV-EVID-089: hold blocks decode issue while older stages drain. */
    bool host_hold;
    bool halted, stopping, faulted, strict_hazards;
    bool strict_triangle_step;
    bool graphics_tick_only_when_busy;
    rdv_result last_error;
    uint32_t fault_pc, fault_ir;
    void *fault_user;
    rdv_risc_fault_callback fault_callback;
    void *log_user;
    void (*log)(void *user, const char *message);
    /* Host decode results only. The scheduled fetch still reads guest memory. */
    rdv_native_decode native_decode[64];
} rdv_risc;
static inline bool rdv_risc_hazard_enabled(const rdv_risc *r, unsigned rule) {
    return (r->profile.risc.hazard_overrides & rule) ?
               (r->profile.risc.hazard_rules & rule) != 0u : r->strict_hazards;
}

static inline unsigned rdv_risc_fifo_threshold(const rdv_risc *r, unsigned limit) {
    return (r->flag & (1u << 30)) || !limit || limit > r->output.limit ? r->output.limit : limit;
}

void rdv_risc_init(rdv_risc *r, rdv_chip chip, rdv_memory *mem);
/* Install a profile before starting the RISC, with an empty reset pipeline. */
rdv_result rdv_risc_set_profile(rdv_risc *r, const rvux_profile *profile);
/* Host starts firmware at a specified executable address. No fake reset ROM. */
void rdv_risc_host_start(rdv_risc *r, uint32_t address);
void rdv_risc_reset_held(rdv_risc *r);
/* Policy hook: external test/board memory controller provides additional
 * wait cycles for each request. NULL means ideal zero-wait memory. */
void rdv_risc_bind_timing(rdv_risc *r, void *user, rdv_timing_callback callback);
rdv_result rdv_risc_tick(rdv_risc *r);
uint64_t rdv_risc_run(rdv_risc *r, uint64_t max_cycles);
uint32_t rdv_risc_peek_reg(const rdv_risc *r, uint8_t index);
rdv_result rdv_risc_write_reg(rdv_risc *r, uint8_t index, uint32_t value);
void rdv_risc_write_gpr(rdv_risc *r, unsigned physical, uint32_t value);
void rdv_risc_triangle_shadow_write(rdv_risc *r, unsigned index, uint32_t value);
bool rdv_risc_triangle_shadow_read(const rdv_risc *r, unsigned index, uint32_t *value);
/* The 8192 ROM output words must come from a dump or a validated experiment.
 * Returns RDV_ERR_CONFIG when the caller provides any other table size.
 * Null unbinds the table. The pointer must outlive CPU execution. */
rdv_result rdv_risc_bind_seed_rom(rdv_risc *r, const uint32_t *table, size_t words);
rdv_result rdv_risc_bind_seed_rom_labeled(rdv_risc *r, const uint32_t *table, size_t words,
                                          rdv_seed_origin origin);
/* Callback is called once per SPR variant, after instruction issue.
 * If unset, the SPR instruction faults RDV_ERR_UNIMPLEMENTED. */
void rdv_risc_bind_pixel_registers(rdv_risc *r, void *user,
                                   rdv_result (*write)(void *, uint8_t, uint32_t));
/* Prefetch is a cache hint, not a demand load. With no memory controller
 * connected it is counted, but has no effect on subsequent access timing. */
/* Explicit read-only pixel status binding. Callback returns Flag bits16/17. */
void rdv_risc_bind_pixel_status(rdv_risc *r, void *user, uint32_t (*status)(void *));
void rdv_risc_bind_prefetch(rdv_risc *r, void *user, rdv_result (*request)(void *, uint32_t));
#endif
