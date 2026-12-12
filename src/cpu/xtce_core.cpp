/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Wrapper around the XTCE-Blue Intel 8088/8086 and NEC V20/V30
 *          cores (MIT licensed, Copyright (C) 2026 Daniel Balsom; see
 *          xtce/LICENSE), exposing them to the C code of 86Box.
 *
 * Authors: Copilot, for the 86Box project.
 *
 *          Copyright 2026 The 86Box contributors.
 */
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>

#include "xtce_core.h"
#include "xtce/intel/GeneratedCpu.h"
#include "xtce/nec/GeneratedCpu.h"

namespace {

using IntelCpu = marty::intel::GeneratedCpu;
using NecCpu   = marty::nec::GeneratedCpu;

constexpr uint16_t intel_fixed_flags = 0xf002;

std::unique_ptr<IntelCpu> intel_cpu;
std::unique_ptr<NecCpu>   nec_cpu;
int                       core_model  = -1;
bool                      core_is_nec = false;

/* Pin-level bus glue shared by both cores. The device model lives in
   xtce_86box.c; this class only forwards the signals to it. */
struct IntelHost {
    uint32_t   address = 0;
    unsigned   width   = 1;
    BusStatus  status  = BusStatus::Passive;

    void startAccess(uint32_t a, BusStatus s, unsigned w) {
        address = a;
        status  = s;
        width   = w;
        xtce_bus_start_access(a, static_cast<int>(s), w);
    }
    bool ready() { return xtce_bus_ready() != 0; }
    void driveWriteData(uint16_t v) { xtce_bus_drive_write(v); }
    uint16_t read() { return xtce_bus_read(); }
    void write(uint16_t v) { xtce_bus_write(v); }
    void tick() { xtce_bus_tick(); }
    bool interruptPending() { return xtce_bus_interrupt_pending() != 0; }
    void setLock(bool v) { xtce_bus_set_lock(v); }
    void setPassiveOrHalt(bool v) { xtce_bus_set_passive_or_halt(v); }
};

struct NecHost {
    void tick() { xtce_bus_tick(); }
    bool ready() { return xtce_bus_ready() != 0; }
    bool interruptPending() { return xtce_bus_interrupt_pending() != 0; }
    void setLock(bool v) { xtce_bus_set_lock(v); }
    void setPassiveOrHalt(bool v) { xtce_bus_set_passive_or_halt(v); }
    void driveWriteData(uint16_t v) { xtce_bus_drive_write(v); }
    void startAccess(uint32_t a, unsigned bytes, bool fetch, bool io, bool write, bool acknowledge) {
        const BusStatus status = acknowledge ? BusStatus::InterruptAcknowledge
            : fetch                          ? BusStatus::InstructionFetch
            : io                             ? (write ? BusStatus::IoWrite : BusStatus::IoRead)
                                             : (write ? BusStatus::MemoryWrite : BusStatus::MemoryRead);
        xtce_bus_start_access(a, static_cast<int>(status), bytes);
    }
    uint16_t read(uint32_t, unsigned, bool, bool, uint64_t) { return xtce_bus_read(); }
    void write(uint32_t, uint16_t v, unsigned, bool, uint64_t) { xtce_bus_write(v); }
    uint16_t acknowledge() { return xtce_bus_acknowledge(); }
};

IntelHost intel_host;
NecHost   nec_host;

/* Retiring-opcode tracking for the Intel core, which counts an instruction when it starts. */
int intel_current_opcode = -1;

void
esc_hook(void *, uint8_t opcode, uint8_t modrm, uint16_t ea, uint8_t segment)
{
    uint16_t sel = 0;

    if (core_is_nec)
        sel = nec_cpu->r[segment & 3];
    else
        sel = intel_cpu->sr(segment & 3);

    xtce_glue_esc(opcode, modrm, ea, static_cast<uint32_t>(sel) << 4);
}

void
install_hook()
{
    if (core_is_nec)
        nec_cpu->setEscHook(esc_hook, nullptr);
    else {
        intel_cpu->setEscHook(esc_hook, nullptr);
        /* TEST is high while the 8087 is busy: the emulated one never is. */
        intel_cpu->setTestPin(false);
    }
}

} // namespace

extern "C" {

void
xtce_core_create(int model)
{
    intel_cpu.reset();
    nec_cpu.reset();
    core_model  = model;
    core_is_nec = (model == XTCE_MODEL_V20) || (model == XTCE_MODEL_V30);

    switch (model) {
        default:
        case XTCE_MODEL_8088:
            intel_cpu = std::make_unique<IntelCpu>(IntelCpu::Model::Intel8088);
            break;
        case XTCE_MODEL_8086:
            intel_cpu = std::make_unique<IntelCpu>(IntelCpu::Model::Intel8086);
            break;
        case XTCE_MODEL_V20:
            nec_cpu = std::make_unique<NecCpu>(NecCpu::Model::V20);
            break;
        case XTCE_MODEL_V30:
            nec_cpu = std::make_unique<NecCpu>(NecCpu::Model::V30);
            break;
    }
    intel_current_opcode = -1;
    install_hook();
}

void
xtce_core_reset(void)
{
    if (core_is_nec)
        nec_cpu->reset();
    else
        intel_cpu->reset();
    intel_current_opcode = -1;
    install_hook();
}

void
xtce_core_clock(void)
{
    if (core_is_nec)
        nec_cpu->clockFast(nec_host);
    else
        intel_cpu->clock(intel_host);
}

/* Clocks the core until an instruction retires or the host budget is used up. */
int
xtce_core_run_instruction(void)
{
    try {
        if (core_is_nec) {
            const uint64_t start = nec_cpu->instructionCount();

            nec_cpu->beginRun();
            while (xtce_glue_budget() > 0) {
                nec_cpu->clockFast(nec_host);
                if (nec_cpu->instructionCount() != start)
                    return nec_cpu->opcode;
            }
        } else {
            const uint64_t start = intel_cpu->instructionCount();

            intel_cpu->beginRun();
            while (xtce_glue_budget() > 0) {
                intel_cpu->clock(intel_host);
                if (intel_cpu->instructionCount() != start) {
                    const int retired    = intel_current_opcode;
                    intel_current_opcode = intel_cpu->currentOpcode();
                    return retired >= 0 ? retired : 0x90;
                }
            }
        }
    } catch (const std::exception &) {
        return XTCE_RUN_FATAL;
    }

    return XTCE_RUN_BUDGET;
}

int
xtce_core_halted(void)
{
    return core_is_nec ? nec_cpu->halted() : intel_cpu->halted();
}

void
xtce_core_get_regs(xtce_regs_t *regs)
{
    if (core_is_nec) {
        for (int i = 0; i < 8; i++)
            regs->r[i] = nec_cpu->r[NecCpu::AX + i];
        for (int i = 0; i < 4; i++)
            regs->seg[i] = nec_cpu->r[i];
        regs->ip    = nec_cpu->nextInstructionPointer();
        regs->flags = nec_cpu->r[NecCpu::FLAGS];
    } else {
        for (int i = 0; i < 8; i++)
            regs->r[i] = intel_cpu->rw(i);
        for (int i = 0; i < 4; i++)
            regs->seg[i] = intel_cpu->sr(i);
        regs->ip    = intel_cpu->instructionPointer();
        regs->flags = intel_cpu->flags();
    }
}

/* Rebuilds the core at an instruction boundary from an architectural state,
   leaving an empty prefetch queue; used for resets, debugger edits and loads. */
void
xtce_core_load_regs(const xtce_regs_t *regs)
{
    if (core_is_nec) {
        nec_cpu->reset();
        for (int i = 0; i < 8; i++)
            nec_cpu->r[NecCpu::AX + i] = regs->r[i];
        for (int i = 0; i < 4; i++)
            nec_cpu->r[i] = regs->seg[i];
        nec_cpu->r[NecCpu::IP]    = regs->ip;
        nec_cpu->r[NecCpu::FLAGS] = (regs->flags & (NecCpu::ALU_FLAGS | NecCpu::CONTROL_FLAGS | NecCpu::MF)) | NecCpu::FIXED_FLAGS;
        nec_cpu->installQueue(nullptr, 0);
    } else {
        intel_cpu->reset();
        for (int i = 0; i < 8; i++)
            intel_cpu->rw(i) = regs->r[i];
        for (int i = 0; i < 4; i++)
            intel_cpu->sr(i) = regs->seg[i];
        intel_cpu->pc()    = regs->ip;
        intel_cpu->flags() = regs->flags | intel_fixed_flags;
    }
    intel_current_opcode = -1;
    install_hook();
}

void
xtce_core_set_nmi(int level)
{
    if (core_is_nec)
        nec_cpu->setNmiLine(level != 0);
    else
        intel_cpu->setNmiLine(level != 0);
}

uint64_t
xtce_core_cycle_count(void)
{
    return core_is_nec ? 0 : intel_cpu->cycleCount();
}

uint64_t
xtce_core_instruction_count(void)
{
    return core_is_nec ? nec_cpu->instructionCount() : intel_cpu->instructionCount();
}

int
xtce_core_nmi_pending(void)
{
    return core_is_nec ? nec_cpu->nmiPending() : intel_cpu->nmiPending();
}

/* True while an asserted NMI has not yet been latched by the core, so it is
   not mistaken for one the core has already taken. */
int
xtce_core_nmi_sampling(void)
{
    return core_is_nec ? 0 : intel_cpu->nmiSampling();
}

int
xtce_core_in_vector_fetch(void)
{
    return core_is_nec ? nec_cpu->inVectorAccess() : intel_cpu->inInterrupt();
}

int
xtce_core_queue_peek(uint8_t *buf, int max)
{
    int n = 0;

    if (core_is_nec) {
        for (size_t i = 0; (i < nec_cpu->queueSize()) && (n < max); i++)
            buf[n++] = nec_cpu->queueByte(i);
    } else {
        for (size_t i = 0; (i < intel_cpu->queue.size()) && (n < max); i++)
            buf[n++] = intel_cpu->queue[i];
    }

    return n;
}

int
xtce_core_native_mode(void)
{
    return core_is_nec ? nec_cpu->nativeMode() : 1;
}

} // extern "C"
