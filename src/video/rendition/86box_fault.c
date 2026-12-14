/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "86box_fault.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <86box/86box.h>
#include <86box/path.h>
#include <86box/plat.h>

static const char *const stage_names[] = { "F", "D", "X1", "X2", "W" };

static const char *
result_name(rdv_result result)
{
    switch (result) {
        case RDV_OK:               return "ok";
        case RDV_HALT:             return "halt";
        case RDV_STALL_INPUT:      return "input-stall";
        case RDV_STALL_OUTPUT:     return "output-stall";
        case RDV_STALL_DEPENDENCY: return "dependency-stall";
        case RDV_ERR_UNIMPLEMENTED: return "unimplemented";
        case RDV_ERR_UNDEFINED:    return "undefined";
        case RDV_ERR_MEMORY:       return "memory";
        case RDV_ERR_ALIGNMENT:    return "alignment";
        case RDV_ERR_HAZARD:       return "hazard";
        case RDV_ERR_CONFIG:       return "configuration";
        case RDV_STALL_MEMORY:     return "memory-stall";
    }
    return "unknown";
}

static void
fault_log(FILE *file, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void
fault_log(FILE *file, const char *format, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, format);
    const int written = vsnprintf(line, sizeof(line), format, ap);
    va_end(ap);
    if (written < 0)
        return;
    if (file)
        fputs(line, file);
    always_log("%s", line);
}

static void
log_packet(FILE *file, const rdv_graphics_packet *p)
{
    fault_log(file, "RDV2X FAULT PACKET: pc=%08" PRIx32 " ir=%08" PRIx32
             " kind=%u opcode=%02x drawctl=%08" PRIx32 " count=%" PRIu32
             " operands=%u pairs=%u repeated=%u\n",
             p->pc, p->instruction, (unsigned)p->kind, (unsigned)p->opcode, p->drawctl,
             p->count, (unsigned)p->operand_count, (unsigned)p->parameter_pairs, (unsigned)p->repeated);
    for (unsigned i = 0; i < p->operand_count && i < RDV_GRAPHICS_OPERANDS; ++i)
        fault_log(file, "RDV2X FAULT OPERAND: index=%u D=%08" PRIx32 " S2=%08" PRIx32
                 " S1=%08" PRIx32 " physical=%u,%u,%u\n",
                 i, p->operands[0][i], p->operands[1][i], p->operands[2][i],
                 (unsigned)p->physical[0][i], (unsigned)p->physical[1][i],
                 (unsigned)p->physical[2][i]);
}

static void
log_core_fault(const rdv_board_bus *board, rdv_result error, bool risc_fault, const rdv_latch *fault)
{
    const rdv_risc *r = &board->device.risc;
    const rdv_dma *dma = &board->dma;
    const rdv_software_graphics *g = &board->software_graphics;
    const char *stage = risc_fault ? "graphics" : "board";
    const uint32_t pc = risc_fault ? r->fault_pc : r->fetch_pc;
    const uint32_t ir = risc_fault ? r->fault_ir : 0u;
    const bool ir_available = fault && fault->fetch_error == RDV_OK;
    const bool pixel_write = fault && fault->pixel_write;
    char instruction[96] = "unavailable";
    char path[sizeof(usr_path) + sizeof("verite-fault.log") + 1u];

    /* A GUI launch may have no console. Keep a copy with the VM files. */
    path_append_filename(path, usr_path, "verite-fault.log");
    FILE *file = plat_fopen(path, "a");
    if (fault) {
        stage = "unknown";
        for (unsigned i = 0; i < RDV_PIPELINE_DEPTH; ++i)
            if (r->stage[i] == fault)
                stage = stage_names[i];
        if (ir_available)
            rdv_disassemble(ir, instruction, sizeof(instruction));
    }

    fault_log(file, "RDV2X CORE FAULT: chip=V%04x result=%s(%d) stage=%s clock=%" PRIu64
             " cycle=%" PRIu64 " pc=%08" PRIx32 " ir=%08" PRIx32 " instruction=\"%s\"\n",
             (unsigned)board->device.chip, result_name(error), (int)error, stage,
             board->clock, r->cycles, pc, ir, instruction);
    fault_log(file, "RDV2X FAULT RISC: fetch_pc=%08" PRIx32 " issued=%" PRIu64
             " retired=%" PRIu64 " stalls=%" PRIu64 " branches=%" PRIu64 " hazards=%" PRIu64
             " halted=%u stopping=%u held=%u step=%u dynarec_enabled=%u dynarec_fallback=%u\n",
             r->fetch_pc, r->issued, r->retired, r->stalls, r->branches, r->hazards_rejected,
             (unsigned)r->halted, (unsigned)r->stopping, (unsigned)r->host_hold,
             (unsigned)board->risc_step_active, (unsigned)(board->dynarec && !board->dynarec_force_interpreter),
             (unsigned)board->dynarec_fallback_active);
    fault_log(file, "RDV2X FAULT CONTROL: flag=%08" PRIx32 " seg=%08" PRIx32
             " clip=%08" PRIx32 " scale=%08" PRIx32 " seed=%08" PRIx32 " seed_index=%04" PRIx32
             " drawctl=%08" PRIx32 " graphics_count=%" PRIu32 " riscintr=%08" PRIx32
             " debug=%02x irq=%04x irq_enable=%04x vram=%" PRIu64 " wrap=%u\n",
             r->flag, r->seg, r->clip, r->scale, r->seed, r->seed_index, r->drawctl,
             r->graphics_count, r->riscintr, (unsigned)board->native[0x48],
             (unsigned)board->interrupt_status, (unsigned)board->interrupt_enable,
             (uint64_t)board->device.mem.local_bytes, (unsigned)board->device.mem.wrap_local);
    fault_log(file, "RDV2X FAULT FLOW: delay_slot=%u slot_pc=%08" PRIx32
             " slot_next=%08" PRIx32 " redirect=%u target=%08" PRIx32
             " fetch_pending=%u request_pc=%08" PRIx32 " fetch_ready_cycle=%" PRIu64 "\n",
             (unsigned)r->delay_slot_pending, r->delay_slot_pc, r->delay_slot_next_pc,
             (unsigned)r->branch_redirect_pending, r->branch_redirect_target,
             (unsigned)r->fetch_request_active, r->fetch_request_pc, r->fetch_ready_cycle);
    fault_log(file, "RDV2X FAULT DMA/FIFO: input=%u/%u output=%u/%u host_pending=%" PRIu64
             " staged=%" PRIu64 " drained=%" PRIu64 " busy=%u done=%u fault=%u error=%s"
             " descriptor=%08" PRIx32 " address=%08" PRIx32 " loaded=%u"
             " words_left=%" PRIu32 " transferred=%" PRIu64 "\n",
             r->input.size, r->input.limit, r->output.size, r->output.limit,
             (uint64_t)rdv_board_host_fifo_pending(board), board->host_fifo_staged, board->host_fifo_drained,
             (unsigned)dma->busy, (unsigned)dma->done, (unsigned)dma->faulted, result_name(dma->error),
             dma->command_ptr, dma->data_address, (unsigned)dma->descriptor_loaded,
             dma->words_left, dma->words_transferred);
    for (unsigned i = 0; i < RDV_PIPELINE_DEPTH; ++i) {
        const rdv_latch *l = r->stage[i];
        if (!l->valid) {
            fault_log(file, "RDV2X FAULT PIPE: %s empty\n", stage_names[i]);
            continue;
        }
        fault_log(file, "RDV2X FAULT PIPE: %s%s pc=%08" PRIx32 " ir=%08" PRIx32
                 " paired_ir=%08" PRIx32 " fetch=%s executed=%u mem_done=%u"
                 " a=%08" PRIx32 " b=%08" PRIx32 " result=%08" PRIx32 " dst=%u"
                 " address=%08" PRIx32 " width=%u memory_requested=%u memory_ready_cycle=%" PRIu64 "\n",
                 stage_names[i], l == fault ? "*" : "", l->pc, l->ir.raw, l->paired_raw,
                 result_name(l->fetch_error), (unsigned)l->executed, (unsigned)l->mem_done,
                 l->a, l->b, l->result, (unsigned)l->dest_physical, l->address, (unsigned)l->width,
                 (unsigned)l->memory_requested, l->memory_ready_cycle);
    }
    for (unsigned i = 128u; i < 256u; i += 8u)
        fault_log(file, "RDV2X FAULT GPR: r%u=%08" PRIx32 " %08" PRIx32 " %08" PRIx32
                 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 "\n",
                 i, r->gpr[i], r->gpr[i + 1u], r->gpr[i + 2u], r->gpr[i + 3u],
                 r->gpr[i + 4u], r->gpr[i + 5u], r->gpr[i + 6u], r->gpr[i + 7u]);
    if (g->active) {
        fault_log(file, "RDV2X CORE FAULT GRAPHICS: token=%" PRIu64 " completed=%" PRIu64
                 " position=%u remaining=%u source_bits=%u xy=%d,%d span=%u\n",
                 g->active_token, g->completed_token, g->position, g->draw_remaining,
                 g->source_remaining, g->tri_x, g->tri_y, (unsigned)g->tri_span);
        log_packet(file, &g->packet);
    }
    if (fault && fault->has_graphics)
        log_packet(file, &fault->graphics);
    if (pixel_write)
        fault_log(file, "RDV2X FAULT SPR: index=%u value=%08" PRIx32 "\n",
                 (unsigned)fault->pixel_index, fault->pixel_value);
    if (g->active || pixel_write || (fault && fault->has_graphics)) {
        const rdv_pixel_registers *pixel = &board->pixel_state;
        for (unsigned i = 0; i < RDV_PIXEL_REGISTER_COUNT; ++i)
            if (pixel->known_bits[i])
                fault_log(file, "RDV2X FAULT PIXEL: index=%u value=%08" PRIx32
                         " known=%08" PRIx32 " writes=%" PRIu64 "\n",
                         i, pixel->words[i], pixel->known_bits[i], pixel->write_count[i]);
        for (unsigned i = 0; i < 11u; ++i)
            if (g->shadow_valid & (1u << i))
                fault_log(file, "RDV2X FAULT SHADOW: index=%u value=%08" PRIx32 "\n", i, g->shadow[i]);
    }
    fault_log(file, "RDV2X END CORE FAULT\n");
    if (file)
        fclose(file);
}

void
rdv86_log_risc_fault(void *user, const rdv_risc *risc, const rdv_latch *latch)
{
    log_core_fault(user, risc->last_error, true, latch);
}

void
rdv86_log_board_fault(const rdv_board_bus *board, rdv_result error)
{
    log_core_fault(board, error, false, NULL);
}
