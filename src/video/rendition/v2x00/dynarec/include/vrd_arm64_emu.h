/* SPDX-License-Identifier: GPL-2.0-or-later
 * Unicorn QEMU ARM64 (AArch64) Execution Harness + Capstone Disassembler
 * for live validation of the ARM64 JIT backend (including block chaining & SMC).
 */
#ifndef VRD_ARM64_EMU_H
#define VRD_ARM64_EMU_H

#include "vrd_jit.h"
#include "vrd_types.h"

/* Fixed virtual addresses for Unicorn ARM64 sentinel helper stubs and stack */
#define VRD_A64_STUB_BASE   UINT64_C(0x70000000)
#define VRD_A64_STUB_STRIDE 16u
#define VRD_A64_RET_SENTINEL UINT64_C(0x7000F000)

typedef struct vrd_arm64_emu vrd_arm64_emu;

vrd_arm64_emu *vrd_arm64_emu_create(vrd_jit *jit, vrd_cpu *cpu);
void           vrd_arm64_emu_destroy(vrd_arm64_emu *emu);
bool           vrd_arm64_emu_exec_block(vrd_arm64_emu *emu, vrd_cpu *cpu, const vrd_block *blk);
void           vrd_arm64_emu_invalidate_tb(vrd_arm64_emu *emu, const uint8_t *code, size_t size);

/* Disassemble generated x86-64 or ARM64 block via Capstone for inspection */
void           vrd_disasm_block(vrd_arch arch, const uint8_t *code, size_t size, uint64_t base_addr);

#endif
