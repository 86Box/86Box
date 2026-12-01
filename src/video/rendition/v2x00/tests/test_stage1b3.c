/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-031/032/033: cycle scheduling and retirement tests.
 * Tests verify the SOFTWARE CONTRACT; no physical V2200 timing is asserted.
 */
#include "rdv2x/device.h"
#include "rdv2x/timing.h"
#include "rdv2x/trace.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define INS(op, d, s2, s1)                                                                         \
    (((uint32_t)(op) << 24) | ((uint32_t)(d) << 16) | ((uint32_t)(s2) << 8) | (uint32_t)(s1))
#define LI(d, imm) (((uint32_t)0x76 << 24) | ((uint32_t)(d) << 16) | (uint32_t)(imm))
#define HALT 0x6d000000u

typedef struct waits {
    unsigned fetch, read, write, prefetch;
    unsigned calls[4];
    uint64_t last_cycles[4];
} waits;
static rdv_result delay(void *arg, const rdv_timing_request *req, uint32_t *extra) {
    waits *w = (waits *)arg;
    assert(req->kind <= RDV_ACCESS_PREFETCH && req->bytes <= 16u);
    assert(w->calls[req->kind] == 0u || req->cycle >= w->last_cycles[req->kind]);
    w->calls[req->kind]++;
    w->last_cycles[req->kind] = req->cycle;
    switch (req->kind) {
    case RDV_ACCESS_INSTRUCTION:
        *extra = w->fetch;
        break;
    case RDV_ACCESS_READ:
        *extra = w->read;
        break;
    case RDV_ACCESS_WRITE:
        *extra = w->write;
        break;
    case RDV_ACCESS_PREFETCH:
        *extra = w->prefetch;
        break;
    }
    return RDV_OK;
}
static void emit(rdv_device *d, unsigned off, uint32_t word) {
    assert(rdv_memory_write(&d->mem, off, 4u, word) == RDV_OK);
}
static void init_load_program(rdv_device *d, uint8_t *ram, size_t size) {
    memset(ram, 0, size);
    rdv_device_init(d, RDV_CHIP_V2200, ram, size, NULL, 0);
    emit(d, 0, LI(128u, 0x100u));
    emit(d, 4, INS(0x72u, 129u, 0u, 128u));   /* lw r129,0(r128) */
    emit(d, 8, INS(0x10u, 130u, 129u, 129u)); /* add r130,r129,r129 */
    emit(d, 12, HALT);
    assert(rdv_memory_write(&d->mem, 0x100, 4u, 0x42u) == RDV_OK);
}
static void run_checked(rdv_device *d) {
    rdv_risc_host_start(&d->risc, 0u);
    (void)rdv_risc_run(&d->risc, 500u);
    if (d->risc.faulted)
        fprintf(stderr, "1B3 fault %d pc=%08X ir=%08X cycle=%llu\n", d->risc.last_error,
                d->risc.fault_pc, d->risc.fault_ir, (unsigned long long)d->risc.cycles);
    assert(!d->risc.faulted && d->risc.halted);
}
static void test_injected_memory_latency(void) {
    uint8_t ram0[512], ram1[512];
    rdv_device a, b;
    waits w = {0};
    init_load_program(&a, ram0, sizeof(ram0));
    init_load_program(&b, ram1, sizeof(ram1));
    run_checked(&a);
    w.read = 4u;
    rdv_risc_bind_timing(&b.risc, &w, delay);
    run_checked(&b);
    assert(a.risc.gpr[130] == 0x84u && b.risc.gpr[130] == 0x84u);
    assert(a.risc.retired == b.risc.retired);
    {
        char line[512];
        assert(rdv_timing_format(&b.risc, line, sizeof(line)) > 0u);
        assert(strstr(line, "issued=") && strstr(line, "fetch_wait="));
    }
    assert(b.risc.cycles == a.risc.cycles + 4u);
    assert(b.risc.timing_counters.data_wait_cycles == 4u);
    assert(w.calls[RDV_ACCESS_READ] == 1u);
    assert(b.risc.timing_counters.retired_once_checks == b.risc.retired);
}
static void test_fetch_request_does_not_repeat(void) {
    uint8_t ram[512];
    rdv_device d;
    waits w = {0};
    init_load_program(&d, ram, sizeof(ram));
    w.fetch = 2;
    rdv_risc_bind_timing(&d.risc, &w, delay);
    run_checked(&d);
    assert(d.risc.gpr[130] == 0x84u);
    assert(d.risc.timing_counters.fetch_wait_cycles == 2u * w.calls[RDV_ACCESS_INSTRUCTION]);
    assert(w.calls[RDV_ACCESS_INSTRUCTION] == d.risc.timing_counters.fetch_requests);
    assert(d.risc.cycles > d.risc.retired);
}
static void test_writeback_never_retires_twice(void) {
    uint8_t ram[512];
    rdv_device d;
    waits w = {0};
    uint64_t last_retired = 0;
    unsigned k, stalls_seen = 0;
    init_load_program(&d, ram, sizeof(ram));
    w.read = 5;
    rdv_risc_bind_timing(&d.risc, &w, delay);
    rdv_risc_host_start(&d.risc, 0);
    for (k = 0; k < 120u && !d.risc.halted && !d.risc.faulted; k++) {
        rdv_result rc = rdv_risc_tick(&d.risc);
        if (rc == RDV_STALL_MEMORY) {
            stalls_seen++;
            assert(d.risc.retired >= last_retired);
            assert(!d.risc.stage[RDV_W]->valid);
            assert(d.risc.stage[RDV_X2]->valid);
        }
        last_retired = d.risc.retired;
    }
    assert(!d.risc.faulted && d.risc.halted);
    assert(stalls_seen == 5u && d.risc.retired == 4u);
    assert(d.risc.timing_counters.retired_once_checks == 4u);
}
static void test_vector_multiply_launch_and_forward(void) {
    uint8_t ram[256] = {0};
    rdv_device d;
    unsigned k;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    d.risc.gpr[128] = 4;
    d.risc.gpr[129] = 7;
    d.risc.gpr[130] = 5;
    d.risc.gpr[131] = 9;
    emit(&d, 0, INS(0x28u, 132u, 128u, 130u)); /* mulv r132/r133 */
    emit(&d, 4, INS(0x10u, 134u, 133u, 132u)); /* consume both product lanes */
    emit(&d, 8, HALT);
    rdv_risc_host_start(&d.risc, 0);
    for (k = 0; k < 80 && !d.risc.halted && !d.risc.faulted; k++)
        (void)rdv_risc_tick(&d.risc);
    assert(!d.risc.faulted && d.risc.halted);
    assert(d.risc.gpr[132] == 20u && d.risc.gpr[133] == 63u);
    assert(d.risc.gpr[134] == 83u);
    assert(d.risc.timing_counters.vector_multiply_hold_cycles == 1u);
    assert(d.risc.timing_counters.multiply_dependency_cycles >= 1u);
}
static void test_scalar_multiply_interlock(void) {
    uint8_t ram[256] = {0};
    rdv_device d;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    d.risc.gpr[128] = 13;
    d.risc.gpr[129] = 3;
    emit(&d, 0, INS(0x18u, 130u, 128u, 129u));
    emit(&d, 4, INS(0x10u, 131u, 130u, 129u));
    emit(&d, 8, HALT);
    run_checked(&d);
    assert(d.risc.gpr[130] == 39u && d.risc.gpr[131] == 42u);
    assert(d.risc.timing_counters.multiply_dependency_cycles >= 1u);
}
static void test_paired_multiply_interlock(void) {
    for (unsigned steady = 0u; steady < 2u; ++steady) {
        uint8_t ram[256] = {0};
        rdv_device d;
        rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
        d.risc.strict_hazards = !steady;
        d.risc.gpr[128] = 13u;
        d.risc.gpr[129] = 3u;
        emit(&d, 0, LI(132u, 9u));
        emit(&d, 4, INS(0x18u, 133u, 128u, 129u));
        emit(&d, 8, INS(0x10u, 134u, 133u, 132u));
        emit(&d, 12, HALT);
        rdv_risc_host_start(&d.risc, 0u);
        (void)rdv_risc_run(&d.risc, 3u);
        assert(d.risc.issued == 2u && d.risc.stage[RDV_X1]->paired_raw != 0u);
        (void)rdv_risc_run(&d.risc, 100u);
        assert(!d.risc.faulted && d.risc.halted && d.risc.retired == 4u);
        assert(d.risc.gpr[132] == 9u && d.risc.gpr[133] == 39u && d.risc.gpr[134] == 48u);
        assert(d.risc.timing_counters.multiply_dependency_cycles == 1u);
    }
}
static void test_independent_scalar_addi_issue(void) {
    for (unsigned steady = 0u; steady < 2u; ++steady) {
        for (unsigned op = 0u; op <= 1u; ++op) {
            uint8_t ram[256] = {0};
            rdv_device d;
            rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
            d.risc.strict_hazards = !steady;
            emit(&d, 0u, INS(0x00u, 160u, 160u, 1u));
            emit(&d, 4u, INS(op, 161u, 161u, 3u));
            emit(&d, 8u, HALT);
            rdv_risc_host_start(&d.risc, 0u);
            (void)rdv_risc_run(&d.risc, 3u);
            assert(d.risc.issued == 1u && d.risc.stage[RDV_X1]->paired_raw == 0u);
            (void)rdv_risc_run(&d.risc, 100u);
            assert(!d.risc.faulted && d.risc.halted);
            assert(d.risc.gpr[160] == 1u && d.risc.gpr[161] == (op ? 0u - 3u : 3u));
        }
    }
}
static void test_fifo_output_wb_backpressure(void) {
    uint8_t ram[256] = {0};
    rdv_device d;
    unsigned k;
    uint64_t retired;
    uint32_t value;
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    emit(&d, 0, LI(33u, 0xa55au));
    emit(&d, 4, HALT);
    rdv_risc_host_start(&d.risc, 0u);
    for (k = 0; k < 20u; k++) {
        if (d.risc.stage[RDV_W]->valid)
            break;
        assert(rdv_risc_tick(&d.risc) == RDV_OK);
    }
    assert(d.risc.stage[RDV_W]->valid);
    retired = d.risc.retired;
    for (k = 0; k < RDV_OUTPUT_FIFO_DEPTH; k++)
        assert(rdv_fifo_push(&d.risc.output, k + 1u));
    assert(rdv_risc_tick(&d.risc) == RDV_STALL_OUTPUT);
    assert(d.risc.retired == retired && d.risc.stage[RDV_W]->valid);
    assert(d.risc.timing_counters.output_backpressure_cycles == 1u);
    assert(rdv_fifo_pop(&d.risc.output, &value));
    assert(rdv_risc_tick(&d.risc) == RDV_OK || d.risc.halted);
    assert(d.risc.retired == retired + 1u);
    assert(d.risc.output.size == RDV_OUTPUT_FIFO_DEPTH);
    for (k = 0; k < RDV_OUTPUT_FIFO_DEPTH - 1u; k++)
        assert(rdv_fifo_pop(&d.risc.output, &value));
    assert(rdv_fifo_pop(&d.risc.output, &value) && value == 0xa55au);
}
static void test_rejected_latency_is_explicit(void) {
    uint8_t ram[512];
    rdv_device d;
    waits w = {0};
    init_load_program(&d, ram, sizeof(ram));
    w.read = 1000001u;
    rdv_risc_bind_timing(&d.risc, &w, delay);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 80u);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_CONFIG);
    assert(d.risc.fault_pc == 4u);
}
static void test_hazard_counts_issued_not_idle_clocks(void) {
    uint8_t ram[256] = {0};
    rdv_device d;
    waits w = {0};
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    d.risc.gpr[130] = 1u;
    emit(&d, 0, INS(0x15u, 35u, 130u, 0u)); /* write seg */
    emit(&d, 4, INS(0x10u, 132u, 64u, 0u)); /* immediate indirect hazard */
    emit(&d, 8, HALT);
    w.fetch = 6u; /* six idle clocks do NOT constitute six instructions */
    rdv_risc_bind_timing(&d.risc, &w, delay);
    rdv_risc_host_start(&d.risc, 0);
    (void)rdv_risc_run(&d.risc, 180u);
    assert(d.risc.faulted && d.risc.last_error == RDV_ERR_HAZARD);
    assert(d.risc.issued == 1u);
    assert(d.risc.cycles > 12u);
}
static void test_delayed_fetch_branch_slot(void) {
    uint8_t ram[256] = {0};
    rdv_device d;
    waits w = {0};
    rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    emit(&d, 0, 0x68000002u);     /* rjmp (slot PC 4 + 8 = 12) */
    emit(&d, 4, LI(128u, 0x77u)); /* mandatory delay slot */
    emit(&d, 8, 0x97000000u);     /* invalid wrong-path instruction */
    emit(&d, 12, LI(129u, 0x55u));
    emit(&d, 16, HALT);
    w.fetch = 3u;
    rdv_risc_bind_timing(&d.risc, &w, delay);
    run_checked(&d);
    assert(d.risc.gpr[128] == 0x77u && d.risc.gpr[129] == 0x55u);
}
/* The branch slot must execute once whether the branch is taken or not,
 * and must remain the slot when fetch latency creates bubbles in F/D. */
static void test_branch_delay_with_fetch_bubbles_matrix(void) {
    unsigned latency, taken;
    for (latency = 0u; latency <= 7u; latency++)
        for (taken = 0u; taken <= 1u; taken++) {
            uint8_t ram[256] = {0};
            rdv_device d;
            waits w = {0};
            rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
            emit(&d, 0, LI(128u, taken));
            emit(&d, 4, 0x61000280u);        /* bnez r128: 8+8 = 16 */
            emit(&d, 8, LI(129u, 0x1234u));  /* mandatory delay slot */
            emit(&d, 12, LI(130u, 0x5555u)); /* only on untaken branch */
            emit(&d, 16, LI(131u, 0xaaaau));
            emit(&d, 20, HALT);
            w.fetch = latency;
            rdv_risc_bind_timing(&d.risc, &w, delay);
            run_checked(&d);
            assert(d.risc.gpr[129] == 0x1234u);
            assert(d.risc.gpr[130] == (taken ? 0u : 0x5555u));
            assert(d.risc.gpr[131] == 0xaaaau);
            assert(d.risc.retired == (taken ? 5u : 6u));
            assert(d.risc.branches == 1u);
        }
}
static void test_illegal_delayed_branch_after_late_fetch(void) {
    unsigned latency;
    for (latency = 0; latency < 8; latency++) {
        uint8_t ram[256] = {0};
        rdv_device d;
        waits w = {0};
        rdv_device_init(&d, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
        emit(&d, 0, 0x68000002u); /* rjmp target 12 */
        emit(&d, 4, 0x68000000u); /* illegal branch in slot */
        emit(&d, 8, 0x97000000u);
        emit(&d, 12, HALT);
        w.fetch = latency;
        rdv_risc_bind_timing(&d.risc, &w, delay);
        rdv_risc_host_start(&d.risc, 0);
        (void)rdv_risc_run(&d.risc, 200u);
        assert(d.risc.faulted && d.risc.last_error == RDV_ERR_HAZARD);
        assert(d.risc.fault_pc == 4u);
    }
}
int main(void) {
    test_injected_memory_latency();
    test_fetch_request_does_not_repeat();
    test_writeback_never_retires_twice();
    test_vector_multiply_launch_and_forward();
    test_scalar_multiply_interlock();
    test_paired_multiply_interlock();
    test_independent_scalar_addi_issue();
    test_fifo_output_wb_backpressure();
    test_rejected_latency_is_explicit();
    test_hazard_counts_issued_not_idle_clocks();
    test_delayed_fetch_branch_slot();
    test_branch_delay_with_fetch_bubbles_matrix();
    test_illegal_delayed_branch_after_late_fetch();
    puts("RDV2X Stage-1B-3 scheduling PASS (not hardware-calibrated)");
    return 0;
}
