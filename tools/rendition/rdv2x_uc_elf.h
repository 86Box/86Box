/* SPDX-License-Identifier: GPL-2.0-or-later
 * Strict loader for external V2200 ELF32 big-endian microcode samples.
 * Test/tool API only; never used by the production board upload path.
 */
#ifndef RDV2X_UC_ELF_H
#define RDV2X_UC_ELF_H

#include "rdv2x/types.h"

#define RDV_UC_ELF_MACHINE 0x3d32u
#define RDV_UC_MAX_LOAD_SEGMENTS 32u

typedef struct rdv_uc_segment_info {
    uint32_t address;
    uint32_t file_bytes;
    uint32_t memory_bytes;
    uint32_t flags;
} rdv_uc_segment_info;

typedef struct rdv_uc_image_info {
    uint16_t type;
    uint16_t machine;
    uint16_t program_header_count;
    uint16_t load_segment_count;
    uint32_t entry;
    uint32_t flags;
    size_t file_bytes_loaded;
    size_t bss_bytes_zeroed;
    char sha256[65];
    rdv_uc_segment_info segments[RDV_UC_MAX_LOAD_SEGMENTS];
} rdv_uc_image_info;

/* Load PT_LOAD segments at p_vaddr after validating ELF class/data/version,
 * ET_EXEC, V2200 machine id, file/memory bounds, alignment, no-MMU address
 * mapping (p_vaddr == p_paddr), non-overlap, and executable entry coverage.
 * BSS is zero-filled; gaps outside PT_LOADs are left untouched. */
rdv_result rdv_uc_elf32_be_load(const uint8_t *image, size_t image_bytes,
                                uint8_t *local_memory, size_t local_bytes,
                                rdv_uc_image_info *info);

/* Stable SHA-256 used to preserve the exact external input identity. */
rdv_result rdv_uc_sha256_hex(const uint8_t *data, size_t size, char hex[65]);

#endif
