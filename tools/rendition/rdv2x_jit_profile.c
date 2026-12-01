/* SPDX-License-Identifier: GPL-2.0-or-later
 * Deterministic Native VÃ©ritÃ© RISC throughput and code-cache workloads.
 */
#include "vrd_jit.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

enum {
    PROFILE_VRAM_BYTES = 1u << 20,
    PROFILE_CODE_START = 0x1000u,
    PROFILE_DATA_ADDR = 0x80000u,
    PROFILE_ITERATIONS = 30000000u,
    PROFILE_RESIDENT_BLOCKS = 2048u,
    PROFILE_CHECKS = 60000u
};

static void write_word(uint8_t *vram, uint32_t addr, uint32_t value) {
    for (unsigned i = 0u; i < 4u; ++i)
        vram[addr + i] = (uint8_t)(value >> (24u - 8u * i));
}

static uint32_t rrr(unsigned op, unsigned d, unsigned s2, unsigned s1) {
    return (op << 24u) | (d << 16u) | (s2 << 8u) | s1;
}

static double monotonic_seconds(void) {
#ifdef _WIN32
    LARGE_INTEGER count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    return (double)count.QuadPart / (double)frequency.QuadPart;
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec * 1e-9;
#endif
}

enum loop_workload { ALU_LOOP, STORE_LOOP, POLL_LOOP, CONVERT_LOOP, PRESSURE_LOOP };

static bool run_loop(vrd_jit *jit, uint8_t *vram, enum loop_workload workload) {
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, PROFILE_VRAM_BYTES, NULL);
    cpu.pc = PROFILE_CODE_START;
    cpu.gpr[182] = PROFILE_ITERATIONS;
    cpu.riscintr = 0x00044004u;
    cpu.scale = 1u;
    cpu.gpr[186] = workload == STORE_LOOP ? PROFILE_DATA_ADDR : 7u;
    cpu.gpr[187] = 3u;
    cpu.gpr[189] = 0xbfc00000u; /* -1.5 as guest single-precision bits */
    cpu.gpr[190] = 2u;

    unsigned insns = 0u;
    uint32_t program[7];
    if (workload == POLL_LOOP) {
        program[insns++] = rrr(0x10u, 180u, 180u, 36u); /* add with Scale */
        program[insns++] = rrr(0x10u, 184u, 47u, 0u);   /* read RISCIntr */
    } else {
        program[insns++] = rrr(0x00u, 180u, 180u, 1u);
    }
    if (workload == CONVERT_LOOP) {
        program[insns++] = rrr(0x0fu, 184u, 189u, 0u);
        program[insns++] = rrr(0x1fu, 185u, 189u, 190u);
    } else if (workload == PRESSURE_LOOP) {
        program[insns - 1u] = rrr(0x10u, 180u, 180u, 36u);
        program[insns++] = rrr(0x20u, 184u, 186u, 0u);
        program[insns++] = rrr(0x10u, 188u, 188u, 185u);
    }
    program[insns++] = rrr(0x01u, 182u, 182u, 1u); /* subi */
    if (workload == STORE_LOOP)
        program[insns++] = rrr(0x7au, 0u, 180u, 186u);
    const uint16_t relative_words = (uint16_t)-(int)(insns + 1u);
    program[insns++] = (0x61u << 24) | ((uint32_t)relative_words << 8) | 182u;
    program[insns++] = rrr(0x10u, 0u, 0u, 0u);
    program[insns] = 0x6d000000u;
    for (unsigned i = 0u; i <= insns; ++i)
        write_word(vram, PROFILE_CODE_START + i * 4u, program[i]);

    vrd_jit_flush_all(jit, &cpu);
    const uint64_t bytes_before = jit->stats.bytes_emitted;
    const double start = monotonic_seconds();
    vrd_exit_reason exit_reason;
    do {
        exit_reason = vrd_jit_run(jit, &cpu, 4096);
    } while (exit_reason == VRD_EXIT_BUDGET && cpu.retired <= (uint64_t)PROFILE_ITERATIONS * insns);
    const double elapsed = monotonic_seconds() - start;
    const char *name = workload == STORE_LOOP ? "store-loop" :
                       workload == POLL_LOOP ? "special-register-loop" :
                       workload == CONVERT_LOOP ? "float-conversion-loop" :
                       workload == PRESSURE_LOOP ? "register-pressure-loop" : "alu-loop";
    if (exit_reason != VRD_EXIT_HALT || cpu.retired != (uint64_t)PROFILE_ITERATIONS * insns + 1u ||
        cpu.gpr[180] != PROFILE_ITERATIONS || cpu.gpr[182] != 0u || elapsed <= 0.0 ||
        (workload == POLL_LOOP && cpu.gpr[184] != 0x80044004u) ||
        (workload == CONVERT_LOOP && (cpu.gpr[184] != UINT32_MAX - 1u ||
                                      cpu.gpr[185] != UINT32_MAX - 5u)) ||
        (workload == PRESSURE_LOOP && (cpu.gpr[184] != 7u || cpu.gpr[185] != 3u ||
                                       cpu.gpr[188] != PROFILE_ITERATIONS * 3u))) {
        fprintf(stderr, "%s: exit %u, PC %08" PRIx32 ", retired %" PRIu64
                        ", r180/r182/r184/r185/r188 %" PRIu32 "/%" PRIu32 "/%" PRIu32
                        "/%" PRIu32 "/%" PRIu32 "\n",
                name, (unsigned)exit_reason, cpu.pc, cpu.retired, cpu.gpr[180], cpu.gpr[182],
                cpu.gpr[184], cpu.gpr[185], cpu.gpr[188]);
        return false;
    }
    printf("%s,%" PRIu64 ",%.6f,%.3f,%" PRIu64 "\n", name,
           cpu.retired, elapsed, cpu.retired / elapsed / 1e6, jit->stats.bytes_emitted - bytes_before);
    return true;
}

static bool run_code_watch(vrd_jit *jit, uint8_t *vram) {
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, PROFILE_VRAM_BYTES, NULL);
    vrd_jit_flush_all(jit, &cpu);
    const uint32_t page_bytes = 1u << VRD_SMC_PAGE_SHIFT;
    for (uint32_t i = 0u; i < PROFILE_RESIDENT_BLOCKS; ++i) {
        const uint32_t address = PROFILE_CODE_START + i * page_bytes;
        write_word(vram, address, 0x6d000000u);
        if (!vrd_jit_compile(jit, &cpu, address))
            return false;
    }
    const uint64_t invalidated_before = jit->stats.blocks_invalidated;
    const double start = monotonic_seconds();
    for (uint32_t i = 0u; i < PROFILE_CHECKS; ++i) {
        const uint32_t address = PROFILE_CODE_START + (i % PROFILE_RESIDENT_BLOCKS) * page_bytes;
        /* Same watched page, outside the four bytes actually translated. */
        vrd_jit_invalidate_range(jit, &cpu, address + 4u, 4u);
    }
    const double elapsed = monotonic_seconds() - start;
    if (jit->stats.blocks_invalidated != invalidated_before)
        return false;
    printf("smc-nonoverlap,%u,%.6f,%.3f,0\n", PROFILE_CHECKS, elapsed,
           elapsed > 0.0 ? PROFILE_CHECKS / elapsed / 1e6 : 0.0);
    return true;
}

int main(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
    const vrd_arch arch = VRD_ARCH_ARM64;
#elif defined(__x86_64__) || defined(_M_X64)
    const vrd_arch arch = VRD_ARCH_X86_64;
#else
    fputs("No native backend for this host.\n", stderr);
    return EXIT_FAILURE;
#endif
    uint8_t *vram = calloc(1u, PROFILE_VRAM_BYTES);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    if (!vram || !jit || !vrd_jit_init(jit, arch, 0u)) {
        free(jit);
        free(vram);
        return EXIT_FAILURE;
    }
    puts("workload,operations,seconds,million_operations_per_second,emitted_bytes");
    const bool success = run_loop(jit, vram, ALU_LOOP) && run_loop(jit, vram, STORE_LOOP) &&
                         run_loop(jit, vram, POLL_LOOP) && run_loop(jit, vram, CONVERT_LOOP) &&
                         run_loop(jit, vram, PRESSURE_LOOP) && run_code_watch(jit, vram);
    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    return success ? EXIT_SUCCESS : EXIT_FAILURE;
}
