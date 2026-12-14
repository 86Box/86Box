/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV2X: Rendition Vérité V2100/V2200 experimental reconstruction.
 * Evidence: RDV-EVID-000 (engineering infrastructure, not hardware fact).
 * This file contains no undocumented hardware default assumptions.
 */
#ifndef RDV2X_TYPES_H
#define RDV2X_TYPES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum rdv_chip {
    RDV_CHIP_V1000 = 0x1000,
    RDV_CHIP_V2100 = 0x2100,
    RDV_CHIP_V2200 = 0x2200
} rdv_chip;

typedef enum rdv_result {
    RDV_OK = 0,
    RDV_HALT,
    RDV_STALL_INPUT,
    RDV_STALL_OUTPUT,
    RDV_STALL_DEPENDENCY,
    RDV_ERR_UNIMPLEMENTED,
    RDV_ERR_UNDEFINED,
    RDV_ERR_MEMORY,
    RDV_ERR_ALIGNMENT,
    RDV_ERR_HAZARD,
    RDV_ERR_CONFIG,
    RDV_STALL_MEMORY
} rdv_result;

#define RDV_LOCAL_MAX (16u * 1024u * 1024u)
#define RDV_ROM_BYTES (128u * 1024u)
#define RDV_INPUT_FIFO_DEPTH 32u
#define RDV_OUTPUT_FIFO_DEPTH 8u
#define RDV_PIPELINE_DEPTH 5u
#endif
