/* SPDX-License-Identifier: GPL-2.0-or-later
 * No-op ARM64 Unicorn emulator stubs for standalone native 86Box builds
 * (eliminates libunicorn / libcapstone runtime dependencies).
 */
#include "vrd_arm64_emu.h"

bool vrd_arm64_emu_exec_block(vrd_arm64_emu *emu, vrd_cpu *cpu, const vrd_block *blk) {
    (void)emu;
    (void)cpu;
    (void)blk;
    return false;
}

void vrd_arm64_emu_invalidate_tb(vrd_arm64_emu *emu, const uint8_t *code, size_t size) {
    (void)emu;
    (void)code;
    (void)size;
}
