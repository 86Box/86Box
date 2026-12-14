/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-035..039: software-contract tests for graphics instruction
 * marshalling and backpressure. NOT evidence of rendered pixel accuracy.
 */
#include "rdv2x/device.h"
#include "rdv2x/graphics.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define WORD(op, d, s2, s1)                                                                        \
    ((uint32_t)(op) << 24u | (uint32_t)(d) << 16u | (uint32_t)(s2) << 8u | (uint32_t)(s1))
#define HALT_WORD UINT32_C(0x6d000000)

typedef struct engine {
    uint64_t cycle;
    uint64_t next_token;
    uint64_t ready_at[64];
    unsigned submissions;
    unsigned polls;
    unsigned clock_calls;
    unsigned force_submit_stalls;
    rdv_graphics_packet packets[64];
} engine;

static rdv_result engine_submit(void *context, const rdv_graphics_packet *p, uint64_t *token) {
    engine *e = (engine *)context;
    uint64_t n;
    if (e->force_submit_stalls) {
        --e->force_submit_stalls;
        return RDV_STALL_DEPENDENCY;
    }
    assert(e->submissions < 64u);
    n = ++e->next_token;
    assert(n < 64u);
    *token = n;
    e->packets[e->submissions++] = *p;
    e->ready_at[n] = e->cycle + (p->kind == RDV_IC_STEP       ? 1u
                                 : p->kind == RDV_IC_FILL     ? 7u
                                 : p->kind == RDV_IC_TRIANGLE ? 9u
                                                              : 4u);
    return RDV_OK;
}

static rdv_result engine_poll(void *context, uint64_t token, bool *done) {
    engine *e = (engine *)context;
    assert(token > 0u && token <= e->next_token);
    ++e->polls;
    *done = e->cycle >= e->ready_at[token];
    return RDV_OK;
}

static rdv_result engine_clock(void *context, uint64_t cycle) {
    engine *e = (engine *)context;
    ++e->clock_calls;
    e->cycle = cycle;
    return RDV_OK;
}

static void set_engine(rdv_device *device, engine *e) {
    const rdv_graphics_interface sink = {e, engine_submit, engine_poll, engine_clock};
    rdv_risc_bind_graphics(&device->risc, &sink);
}

static void emit(rdv_device *device, unsigned offset, uint32_t word) {
    assert(rdv_memory_write(&device->mem, offset, 4u, word) == RDV_OK);
}

static void run(rdv_device *device) {
    unsigned n;
    rdv_risc_host_start(&device->risc, 0u);
    for (n = 0u; n < 200u && !device->risc.halted && !device->risc.faulted; ++n) {
        rdv_result rc = rdv_risc_tick(&device->risc);
        if (rc != RDV_OK && rc != RDV_STALL_DEPENDENCY && rc != RDV_STALL_MEMORY && rc != RDV_HALT)
            fprintf(stderr, "graphics program error=%u pc=%08x ir=%08x\n", (unsigned)rc,
                    device->risc.fault_pc, device->risc.fault_ir);
        assert(rc == RDV_OK || rc == RDV_STALL_DEPENDENCY || rc == RDV_STALL_MEMORY ||
               rc == RDV_HALT);
    }
    if (device->risc.faulted) {
        fprintf(stderr, "gfx: error=%u pc=%08x ir=%08x cycle=%llu\n",
                (unsigned)device->risc.last_error, (unsigned)device->risc.fault_pc,
                (unsigned)device->risc.fault_ir, (unsigned long long)device->risc.cycles);
    }
    assert(!device->risc.faulted && device->risc.halted);
}

static void test_all_opcode_dispatch_entries(void) {
    unsigned op, graphics = 0u, missing = 0u;
    for (op = 0u; op < 256u; ++op) {
        const rdv_opcode *info = rdv_opcode_info(op);
        if (info->cls == RDV_IC_STEP || info->cls == RDV_IC_DRAW || info->cls == RDV_IC_FILL ||
            info->cls == RDV_IC_TRIANGLE) {
            ++graphics;
            if (!info->implemented)
                ++missing;
        }
    }
    assert(graphics == 40u && missing == 0u);
}

static void test_step_count_and_single_draw(void) {
    uint8_t ram[4096] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    device.risc.gpr[128] = 3u << 16u; /* count from S2[31:16] */
    device.risc.gpr[130] = 2u;
    device.risc.gpr[160] = 30u;
    device.risc.gpr[161] = 40u;
    device.risc.gpr[176] = 3u;
    device.risc.gpr[177] = 4u;
    emit(&device, 0u, WORD(0xd7, 132, 128, 130)); /* step cnt */
    emit(&device, 4u, WORD(0x10, 136, 130, 130)); /* hazard separator */
    emit(&device, 8u, WORD(0xe0, 144, 160, 176)); /* drawp */
    emit(&device, 12u, HALT_WORD);
    run(&device);
    assert(device.risc.graphics_count == 3u);
    assert(device.risc.gpr[132] == (3u << 16u) + 2u);
    assert(device.risc.gpr[144] == 33u);
    assert(device.risc.gpr[145] == 44u);
    assert(e.submissions == 2u);
    assert(e.packets[0].kind == RDV_IC_STEP);
    assert(e.packets[1].kind == RDV_IC_DRAW);
    assert(e.packets[1].count == 3u);
    assert(e.packets[1].operand_count == 2u);
    assert(device.risc.graphics_submissions == 2u);
    assert(e.clock_calls > 0u);
}

static void test_fill_async_stalls_second_fill(void) {
    uint8_t ram[4096] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    device.risc.gpr[160] = 0x100u;
    device.risc.gpr[161] = 32u;
    device.risc.gpr[176] = 16u;
    device.risc.gpr[128] = 4u;
    emit(&device, 0u, WORD(0xe8, 144, 160, 176));
    emit(&device, 4u, WORD(0xe8, 148, 160, 176));
    emit(&device, 8u, HALT_WORD);
    run(&device);
    assert(e.submissions == 2u);
    assert(e.packets[0].kind == RDV_IC_FILL);
    assert(e.packets[0].base_address == 0x100u);
    assert(e.packets[0].length == 32u);
    assert(e.packets[0].fill_registers[0] == 4u);
    assert(e.packets[1].kind == RDV_IC_FILL);
    assert(device.risc.gpr[144] == 0x110u);
    assert(device.risc.gpr[148] == 0x110u);
    assert(e.polls > 0u);
    assert(device.risc.stalls > 0u);
}

static void test_triangle_shadow_write_barrier(void) {
    uint8_t ram[4096] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    assert(rdv_risc_write_reg(&device.risc, 40u, 0x0bu) == RDV_OK);
    device.risc.gpr[162] = 9u;
    device.risc.gpr[163] = 11u;
    device.risc.gpr[164] = 5u;
    device.risc.gpr[165] = 7u;
    emit(&device, 0u, WORD(0xfe, 160, 162, 164));
    emit(&device, 4u, WORD(0x76, 128, 0, 0x7c));
    emit(&device, 8u, HALT_WORD);
    run(&device);
    assert(e.submissions == 1u);
    assert(e.packets[0].kind == RDV_IC_TRIANGLE);
    assert(e.packets[0].drawctl == 0x0bu);
    assert(device.risc.gpr[160] == 14u);
    assert(device.risc.gpr[161] == 18u);
    assert(device.risc.gpr[128] == 124u);
    assert(device.risc.stalls > 0u);
}

static void test_retry_submission_exactly_once(void) {
    uint8_t ram[4096] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    e.force_submit_stalls = 3u;
    set_engine(&device, &e);
    device.risc.gpr[160] = 0x100u;
    device.risc.gpr[161] = 1u;
    device.risc.gpr[176] = 4u;
    emit(&device, 0u, WORD(0xe8, 144, 160, 176));
    emit(&device, 4u, HALT_WORD);
    run(&device);
    assert(e.force_submit_stalls == 0u);
    assert(e.submissions == 1u);
    assert(device.risc.graphics_submissions == 1u);
    assert(device.risc.gpr[144] == 0x104u);
}

/* Execute every graphics instruction through a real (test) engine boundary.
 * This tests dispatch and transport only, NOT hardware pixel correctness. */
static void test_every_graphics_opcode_reaches_engine(void) {
    static uint32_t seed_table[8192];
    unsigned opcode;
    for (opcode = 0u; opcode < 256u; ++opcode) {
        const rdv_opcode *descriptor = rdv_opcode_info(opcode);
        uint8_t ram[4096] = {0};
        rdv_device device;
        engine e = {0};
        rdv_result rc;
        if (descriptor->cls != RDV_IC_STEP && descriptor->cls != RDV_IC_DRAW &&
            descriptor->cls != RDV_IC_FILL && descriptor->cls != RDV_IC_TRIANGLE)
            continue;
        rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
        set_engine(&device, &e);
        device.risc.graphics_count = 1u; /* Draw is actually enabled. */
        device.risc.gpr[128] = 4u;
        device.risc.gpr[129] = 4u;
        device.risc.gpr[160] = 0x100u;
        device.risc.gpr[161] = 4u;
        device.risc.gpr[162] = 1u;
        device.risc.gpr[163] = 2u;
        device.risc.gpr[164] = 1u;
        device.risc.gpr[165] = 2u;
        device.risc.gpr[176] = 4u;
        device.risc.gpr[177] = 4u;
        device.risc.gpr[192] = 3u;
        device.risc.gpr[193] = 3u;
        if (descriptor->cls == RDV_IC_TRIANGLE)
            assert(rdv_risc_write_reg(&device.risc, 40u, 11u) == RDV_OK);
        rc = rdv_risc_bind_seed_rom_labeled(&device.risc, seed_table, 8192u, RDV_SEED_TEST_FIXTURE);
        assert(rc == RDV_OK);
        if (descriptor->cls == RDV_IC_FILL)
            emit(&device, 0u, WORD(opcode, 144u, 160u, 176u));
        else if (descriptor->cls == RDV_IC_DRAW)
            emit(&device, 0u, WORD(opcode, 144u, 160u, 176u));
        else if (descriptor->cls == RDV_IC_TRIANGLE)
            emit(&device, 0u, WORD(opcode, 160u, 162u, 164u));
        else if (opcode == 0xd4u) /* Table 2.6: scalar fog source must be odd. */
            emit(&device, 0u, WORD(opcode, 160u, 163u, 164u));
        else
            emit(&device, 0u, WORD(opcode, 160u, 162u, 164u));
        emit(&device, 4u, HALT_WORD);
        run(&device);
        assert(e.submissions == 1u);
        assert(e.packets[0].opcode == opcode);
        assert(device.risc.retired == 2u);
    }
}

static void test_illegal_graphics_modes_are_explicit(void) {
    uint8_t ram[256] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    assert(rdv_risc_write_reg(&device.risc, 40u, 11u) == RDV_OK);
    emit(&device, 0u, WORD(0xf0u, 144u, 160u, 176u));
    rdv_risc_host_start(&device.risc, 0u);
    (void)rdv_risc_run(&device.risc, 32u);
    assert(device.risc.faulted);
    assert(device.risc.last_error == RDV_ERR_HAZARD);
    assert(e.submissions == 0u);
}

static void test_seed_dependency_must_be_supplied(void) {
    uint8_t ram[256] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    emit(&device, 0u, WORD(0xd1u, 160u, 162u, 164u));
    rdv_risc_host_start(&device.risc, 0u);
    (void)rdv_risc_run(&device.risc, 40u);
    assert(device.risc.faulted);
    assert(device.risc.last_error == RDV_ERR_UNIMPLEMENTED);
    assert(e.submissions == 0u);
}

static void test_graphics_remains_live_after_cpu_halt(void) {
    uint8_t ram[4096] = {0};
    rdv_device device;
    engine e = {0};
    unsigned n;
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    device.risc.gpr[160] = 0x100u;
    device.risc.gpr[161] = 4u;
    device.risc.gpr[176] = 4u;
    emit(&device, 0u, WORD(0xe8u, 144u, 160u, 176u));
    emit(&device, 4u, HALT_WORD);
    run(&device);
    assert(device.risc.halted);
    assert(rdv_risc_graphics_busy(&device.risc));
    for (n = 0u; n < 12u && rdv_risc_graphics_busy(&device.risc); ++n)
        assert(rdv_risc_graphics_tick(&device.risc) == RDV_OK);
    assert(!rdv_risc_graphics_busy(&device.risc));
    assert(device.risc.halted);
    assert(e.submissions == 1u);
}

static void test_fill_hazard_a0(void) {
    uint8_t ram[512] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    device.risc.gpr[160] = 0x100u;
    device.risc.gpr[161] = 4u;
    device.risc.gpr[176] = 4u;
    emit(&device, 0u, WORD(0x76u, 128u, 0u, 1u));
    emit(&device, 4u, WORD(0xe8u, 144u, 160u, 176u));
    emit(&device, 8u, HALT_WORD);
    rdv_risc_host_start(&device.risc, 0u);
    (void)rdv_risc_run(&device.risc, 50u);
    assert(device.risc.faulted);
    assert(device.risc.last_error == RDV_ERR_HAZARD);
    assert(device.risc.fault_pc == 4u);
    assert(e.submissions == 0u);
}

static void test_triangle_fill_spacing(void) {
    uint8_t ram[512] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    assert(rdv_risc_write_reg(&device.risc, 40u, 11u) == RDV_OK);
    device.risc.gpr[160] = 0x100u;
    device.risc.gpr[161] = 4u;
    device.risc.gpr[162] = 1u;
    device.risc.gpr[163] = 2u;
    device.risc.gpr[164] = 1u;
    device.risc.gpr[165] = 2u;
    device.risc.gpr[176] = 4u;
    emit(&device, 0u, WORD(0xfeu, 160u, 162u, 164u));
    emit(&device, 4u, WORD(0xe8u, 144u, 160u, 176u));
    rdv_risc_host_start(&device.risc, 0u);
    (void)rdv_risc_run(&device.risc, 50u);
    assert(device.risc.faulted);
    assert(device.risc.last_error == RDV_ERR_HAZARD);
    assert(device.risc.fault_pc == 4u);
}

static void test_drawctl_transition_before_tri(void) {
    uint8_t ram[512] = {0};
    rdv_device device;
    engine e = {0};
    rdv_device_init(&device, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&device, &e);
    device.risc.gpr[162] = 9u;
    device.risc.gpr[163] = 11u;
    device.risc.gpr[164] = 5u;
    device.risc.gpr[165] = 7u;
    emit(&device, 0u, WORD(0x76u, 40u, 0u, 11u)); /* li drawctl, 11 */
    emit(&device, 4u, WORD(0xfeu, 160u, 162u, 164u));
    emit(&device, 8u, HALT_WORD);
    run(&device);
    assert(e.submissions == 1u);
    assert(e.packets[0].kind == RDV_IC_TRIANGLE);
    assert(e.packets[0].drawctl == 11u);
}

/* Audit 2026-11-19: all draw parameter pairs must observe issued writes,
 * not an old copy of the register file captured before X1 retires. */
static void test_audit_draw_packet_forwards_second_parameter(void) {
    uint8_t ram[4096] = {0};
    rdv_device d;
    engine e = {0};
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&d, &e);
    d.risc.graphics_count = 1u;
    d.risc.gpr[160] = 30u;
    d.risc.gpr[161] = 40u;
    d.risc.gpr[176] = 3u;
    d.risc.gpr[177] = 4u;
    emit(&d, 0u, WORD(0x76u, 161u, 0u, 100u));
    emit(&d, 4u, WORD(0xe0u, 144u, 160u, 176u));
    emit(&d, 8u, HALT_WORD);
    run(&d);
    assert(e.submissions == 1u);
    assert(e.packets[0].operands[1][1] == 100u);
    assert(d.risc.gpr[144] == 33u);
    assert(d.risc.gpr[145] == 104u);
}

/* Audit 2026-11-19: TABLE 2.11b restricts the hazards by opcode. A solid
 * fill never reads a8, whereas mbrush uses a8 for monochrome brush data. */
static void test_audit_fill_register_uses(void) {
    unsigned opcode;
    for (opcode = 0xe8u; opcode <= 0xe9u; opcode++) {
        uint8_t ram[4096] = {0};
        rdv_device d;
        engine e = {0};
        rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
        set_engine(&d, &e);
        d.risc.gpr[128] = 1u;
        d.risc.gpr[160] = 0x100u;
        d.risc.gpr[161] = 4u;
        d.risc.gpr[176] = 4u;
        emit(&d, 0u, WORD(0x76u, 136u, 0u, 100u));
        emit(&d, 4u, WORD(opcode, 144u, 160u, 176u));
        emit(&d, 8u, HALT_WORD);
        if (opcode == 0xe8u) {
            run(&d);
            assert(e.submissions == 1u);
        } else {
            rdv_risc_host_start(&d.risc, 0u);
            (void)rdv_risc_run(&d.risc, 50u);
            assert(d.risc.faulted && d.risc.last_error == RDV_ERR_HAZARD);
            assert(e.submissions == 0u);
        }
    }
}

/* Audit 2026-11-19: FIFO-consuming fills own the input FIFO through
 * completion. A younger CPU instruction must not pop the word earlier. */
static void test_audit_fifo_fill_shared_resource(void) {
    uint8_t ram[4096] = {0};
    rdv_device d;
    engine e = {0};
    unsigned n;
    uint64_t consumed_at = 0u;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    set_engine(&d, &e);
    d.risc.gpr[128] = 1u;
    d.risc.gpr[160] = 0x100u;
    d.risc.gpr[161] = 4u;
    d.risc.gpr[176] = 4u;
    assert(rdv_fifo_push(&d.risc.input, UINT32_C(0x12345678)));
    emit(&d, 0u, WORD(0xebu, 144u, 160u, 176u));
    emit(&d, 4u, WORD(0x10u, 180u, 33u, 0u));
    emit(&d, 8u, HALT_WORD);
    rdv_risc_host_start(&d.risc, 0u);
    for (n = 0u; n < 200u && !d.risc.halted && !d.risc.faulted; ++n) {
        rdv_result rc = rdv_risc_tick(&d.risc);
        assert(rc == RDV_OK || rc == RDV_STALL_DEPENDENCY || rc == RDV_STALL_MEMORY ||
               rc == RDV_HALT);
        if (d.risc.input.size == 0u && !consumed_at)
            consumed_at = d.risc.cycles;
    }
    assert(d.risc.halted && !d.risc.faulted);
    assert(e.submissions == 1u);
    assert(consumed_at >= e.ready_at[1]);
    assert(d.risc.gpr[180] == UINT32_C(0x12345678));
}

static void test_audit_draw_count_signedness_and_zero(void) {
    static const struct {
        uint8_t opcode;
        uint32_t count;
    } inactive[] = {
        {0xf0u, 0xffffu}, /* parameterized draw: signed -1 */
        {0xf1u, 0x8000u}, /* parameterized repeated draw: signed -32768 */
        {0xe0u, 0u},      /* parallel draw: unsigned zero */
        {0xe1u, 0u}       /* parallel repeated draw: unsigned zero */
    };
    unsigned i;
    for (i = 0u; i < sizeof(inactive) / sizeof(inactive[0]); i++) {
        uint8_t ram[4096] = {0};
        rdv_device d;
        engine e = {0};
        rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
        set_engine(&d, &e);
        d.risc.graphics_count = inactive[i].count;
        d.risc.gpr[160] = 30u;
        d.risc.gpr[161] = 40u;
        d.risc.gpr[176] = 3u;
        d.risc.gpr[177] = 4u;
        emit(&d, 0u, WORD(inactive[i].opcode, 144u, 160u, 176u));
        emit(&d, 4u, HALT_WORD);
        run(&d);
        assert(e.submissions == 0u);
        assert(d.risc.gpr[144] == 0u && d.risc.gpr[145] == 0u);
    }
}

int main(void) {
    test_audit_draw_packet_forwards_second_parameter();
    test_audit_draw_count_signedness_and_zero();
    test_audit_fill_register_uses();
    test_audit_fifo_fill_shared_resource();
    test_all_opcode_dispatch_entries();
    test_every_graphics_opcode_reaches_engine();
    test_illegal_graphics_modes_are_explicit();
    test_seed_dependency_must_be_supplied();
    test_step_count_and_single_draw();
    test_fill_async_stalls_second_fill();
    test_triangle_shadow_write_barrier();
    test_retry_submission_exactly_once();
    test_graphics_remains_live_after_cpu_halt();
    test_fill_hazard_a0();
    test_triangle_fill_spacing();
    test_drawctl_transition_before_tri();
    puts("RDV2X Stage 1B-4 graphics-dispatch tests passed");
    return 0;
}
