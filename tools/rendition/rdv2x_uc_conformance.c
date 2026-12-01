/* SPDX-License-Identifier: GPL-2.0-or-later
 * Bounded, external-image RISC trace tool for genuine V2200 ELF32 BE UC files.
 * This loader is not part of the device's guest-visible upload/start path.
 */
#include "rdv2x/pixel_registers.h"
#include "rdv2x/risc.h"
#include "rdv2x/software_graphics.h"
#include "rdv2x_uc_elf.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct trace_counts {
    uint64_t retired;
    uint64_t opcode[256];
} trace_counts;

static void capture_trace(void *user, const char *message) {
    trace_counts *counts = (trace_counts *)user;
    unsigned long long cycle;
    unsigned pc, instruction;
    if (sscanf(message, "RDV2X RETIRE cycle=%llu pc=%x ir=%x",
               &cycle, &pc, &instruction) == 3) {
        (void)cycle;
        (void)pc;
        counts->retired++;
        counts->opcode[instruction >> 24u]++;
    }
}

static rdv_result wait_for_graphics(void *user, bool conditional) {
    rdv_software_graphics *graphics = (rdv_software_graphics *)user;
    (void)conditional; /* Conservative serialized software-engine policy. */
    if (!graphics || !graphics->risc) return RDV_ERR_CONFIG;
    return rdv_risc_graphics_busy(graphics->risc) ?
           RDV_STALL_DEPENDENCY : RDV_OK;
}

static uint32_t pixel_status(void *user) {
    const rdv_pixel_registers *pixels = (const rdv_pixel_registers *)user;
    return (pixels->pick_valid ? 0x00010000u : 0u) |
           (pixels->pick_hit ? 0x00020000u : 0u);
}

static const char *result_name(rdv_result result) {
    switch (result) {
    case RDV_OK: return "OK";
    case RDV_HALT: return "HALT";
    case RDV_STALL_INPUT: return "STALL_INPUT";
    case RDV_STALL_OUTPUT: return "STALL_OUTPUT";
    case RDV_STALL_DEPENDENCY: return "STALL_DEPENDENCY";
    case RDV_ERR_UNIMPLEMENTED: return "ERR_UNIMPLEMENTED";
    case RDV_ERR_UNDEFINED: return "ERR_UNDEFINED";
    case RDV_ERR_MEMORY: return "ERR_MEMORY";
    case RDV_ERR_ALIGNMENT: return "ERR_ALIGNMENT";
    case RDV_ERR_HAZARD: return "ERR_HAZARD";
    case RDV_ERR_CONFIG: return "ERR_CONFIG";
    case RDV_STALL_MEMORY: return "STALL_MEMORY";
    default: return "UNKNOWN";
    }
}

static int read_file(const char *path, uint8_t **bytes, size_t *size) {
    FILE *file;
    long length;
    uint8_t *buffer;
    size_t got;
    file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "cannot open %s: %s\n", path, strerror(errno));
        return 0;
    }
    if (fseek(file, 0L, SEEK_END) != 0 || (length = ftell(file)) <= 0L ||
        fseek(file, 0L, SEEK_SET) != 0) {
        fprintf(stderr, "cannot size %s\n", path);
        fclose(file);
        return 0;
    }
    buffer = (uint8_t *)malloc((size_t)length);
    if (!buffer) {
        fprintf(stderr, "out of memory reading %s\n", path);
        fclose(file);
        return 0;
    }
    got = fread(buffer, 1u, (size_t)length, file);
    fclose(file);
    if (got != (size_t)length) {
        fprintf(stderr, "short read from %s\n", path);
        free(buffer);
        return 0;
    }
    *bytes = buffer;
    *size = got;
    return 1;
}

static int parse_cycle_limit(const char *text, uint64_t *cycles) {
    char *end = NULL;
    unsigned long long parsed;
    errno = 0;
    parsed = strtoull(text, &end, 10);
    if (errno != 0 || !end || *end != '\0' || parsed == 0u) return 0;
    *cycles = (uint64_t)parsed;
    return 1;
}

int main(int argc, char **argv) {
    const char *path;
    uint64_t max_cycles = UINT64_C(100000);
    uint8_t *image = NULL;
    size_t image_bytes = 0u;
    uint8_t *local = NULL;
    rdv_uc_image_info image_info;
    rdv_memory memory;
    rdv_risc risc;
    rdv_pixel_registers pixels;
    rdv_software_graphics software_graphics;
    trace_counts counts;
    rdv_result stop = RDV_OK;
    uint64_t elapsed = 0u;
    uint64_t input_stalls = 0u, output_stalls = 0u;
    rdv_result last_tick = RDV_OK;
    bool cycle_limit = true;
    size_t i;

    if (argc != 2 && argc != 4) {
        fprintf(stderr, "usage: rdv2x_uc_conformance IMAGE.uc [--cycles N]\n");
        return 2;
    }
    path = argv[1];
    if (argc == 4 && (strcmp(argv[2], "--cycles") != 0 ||
                      !parse_cycle_limit(argv[3], &max_cycles))) {
        fprintf(stderr, "invalid cycle limit\n");
        return 2;
    }
    if (!read_file(path, &image, &image_bytes)) return 2;
    local = (uint8_t *)calloc(RDV_LOCAL_MAX, 1u);
    if (!local) {
        fprintf(stderr, "cannot allocate 16 MiB V2200 local-memory map\n");
        free(image);
        return 2;
    }
    memset(&image_info, 0, sizeof(image_info));
    stop = rdv_uc_elf32_be_load(image, image_bytes, local, RDV_LOCAL_MAX,
                                &image_info);
    if (stop != RDV_OK) {
        fprintf(stderr, "ELF validation/load failed: %s\n", result_name(stop));
        free(local);
        free(image);
        return 2;
    }

    memset(&memory, 0, sizeof(memory));
    memory.local = local;
    memory.local_bytes = RDV_LOCAL_MAX;
    memset(&counts, 0, sizeof(counts));
    rdv_risc_init(&risc, RDV_CHIP_V2200, &memory);
    risc.log_user = &counts;
    risc.log = capture_trace;
    rdv_pixel_registers_init(&pixels, &memory);
    rdv_software_graphics_init(&software_graphics, &risc, false);
    rdv_software_graphics_bind_pixels(&software_graphics, &pixels);
    rdv_pixel_registers_bind_sync(&pixels, &software_graphics, wait_for_graphics);
    rdv_risc_bind_pixel_registers(&risc, &pixels, rdv_pixel_registers_write);
    rdv_risc_bind_pixel_status(&risc, &pixels, pixel_status);
    {
        rdv_graphics_interface graphics_interface =
            rdv_software_graphics_interface(&software_graphics);
        rdv_risc_bind_graphics(&risc, &graphics_interface);
    }

    printf("image=%s\n", path);
    printf("elf_type=0x%04x machine=0x%04x flags=0x%08" PRIx32 "\n",
           (unsigned)image_info.type, (unsigned)image_info.machine,
           image_info.flags);
    printf("sha256=%s bytes=%zu entry=0x%08" PRIx32 " load_segments=%u\n",
           image_info.sha256, image_bytes, image_info.entry,
           (unsigned)image_info.load_segment_count);
    for (i = 0u; i < image_info.load_segment_count; ++i) {
        const rdv_uc_segment_info *segment = &image_info.segments[i];
        printf("segment[%zu] address=0x%08" PRIx32 " file=%" PRIu32
               " memory=%" PRIu32 " flags=0x%08" PRIx32 "\n",
               i, segment->address, segment->file_bytes,
               segment->memory_bytes, segment->flags);
    }
    printf("loader=PT_LOAD+p_vaddr+BSS-zero; seed_rom=unbound; pixel_spr=spec-state;");
    printf(" graphics_engine=software-partial; timing=one-pixel/tick-inferred;");
    printf(" max_cycles=%" PRIu64 "\n", max_cycles);

    rdv_risc_host_start(&risc, image_info.entry);
    for (elapsed = 0u; elapsed < max_cycles; ++elapsed) {
        rdv_result rc = rdv_risc_tick(&risc);
        last_tick = rc;
        if (rc == RDV_STALL_INPUT) ++input_stalls;
        if (rc == RDV_STALL_OUTPUT) ++output_stalls;
        if (rc == RDV_OK || rc == RDV_STALL_INPUT || rc == RDV_STALL_OUTPUT ||
            rc == RDV_STALL_DEPENDENCY || rc == RDV_STALL_MEMORY)
            continue;
        stop = rc;
        cycle_limit = false;
        break;
    }
    if (cycle_limit) stop = RDV_OK;

    printf("stop=%s elapsed_cycles=%" PRIu64 " retired=%" PRIu64
           " seedsr_retired=%" PRIu64 " spr_retired={4e:%" PRIu64
           ",4f:%" PRIu64 ",5f:%" PRIu64 "}\n",
           cycle_limit ? "CYCLE_LIMIT" : result_name(stop),
           cycle_limit ? max_cycles : elapsed + 1u, counts.retired,
           counts.opcode[0x42u] + counts.opcode[0x53u],
           counts.opcode[0x4eu], counts.opcode[0x4fu], counts.opcode[0x5fu]);
    printf("fault_pc=0x%08" PRIx32 " fault_ir=0x%08" PRIx32
           " fault_opcode=0x%02" PRIx32 " fault_state=%s\n",
           risc.fault_pc, risc.fault_ir, risc.fault_ir >> 24u,
           risc.faulted ? result_name(risc.last_error) : "none");
    printf("last_tick=%s input_stalls=%" PRIu64 " output_stalls=%" PRIu64
           " input_words=%u output_words=%u graphics_busy=%u\n",
           result_name(last_tick), input_stalls, output_stalls,
           risc.input.size, risc.output.size, (unsigned)rdv_risc_graphics_busy(&risc));
    if (risc.stage[RDV_D]->valid)
        printf("decode_pc=0x%08" PRIx32 " decode_ir=0x%08" PRIx32 "\n",
               risc.stage[RDV_D]->pc, risc.stage[RDV_D]->ir.raw);
    if (risc.faulted) {
        rdv_instruction fault_instruction;
        char disassembly[128];
        if (rdv_decode(risc.fault_ir, &fault_instruction) == RDV_OK) {
            (void)rdv_disassemble(risc.fault_ir, disassembly, sizeof(disassembly));
            printf("fault_decode=%s D=0x%02x S2=0x%02x S1=0x%02x "
                   "D_value=0x%08" PRIx32 " S2_value=0x%08" PRIx32
                   " S1_value=0x%08" PRIx32 "\n",
                   disassembly, (unsigned)fault_instruction.d,
                   (unsigned)fault_instruction.s2, (unsigned)fault_instruction.s1,
                   rdv_risc_peek_reg(&risc, fault_instruction.d),
                   rdv_risc_peek_reg(&risc, fault_instruction.s2),
                   rdv_risc_peek_reg(&risc, fault_instruction.s1));
        }
    }
    for (i = 0u; i < RDV_PIXEL_REGISTER_COUNT; ++i)
        if (pixels.write_count[i] != 0u)
            printf("pixel_spr[%zu]=%" PRIu64 " value=0x%08" PRIx32 " known=0x%08" PRIx32 "\n",
                   i, pixels.write_count[i], pixels.words[i], pixels.known_bits[i]);
    free(local);
    free(image);
    return risc.faulted ? 1 : 0; /* A bounded wait is not full driver conformance. */
}
