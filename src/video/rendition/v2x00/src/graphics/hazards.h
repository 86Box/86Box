/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-041 / RDV-EVID-043: audit corrections.
 * RDV-EVID-038: independently audited register and graphics dependency rules.
 * Internal, opcode-dependent Fill Engine register-use and hazard policy.
 * Source: V2200 spec Rev B, tables 2.11b/2.11c, page 23.
 * These are programming constraints, not a model of asynchronous hardware
 * register shadow-capture or an emulated exception mechanism.
 */
#ifndef RDV2X_GRAPHICS_HAZARDS_H
#define RDV2X_GRAPHICS_HAZARDS_H
#include <stdbool.h>
#include <stdint.h>
/* SPEC §2.8/2.9: parallel draw count is unsigned; parameterized draw
 * count is signed. An inactive draw must not alter parameters or render. */
bool rdv_graphics_draw_count_active(uint8_t opcode, uint32_t count);
unsigned rdv_graphics_fill_hazard_cycles(uint8_t opcode, unsigned reg_index, uint32_t pixel_format);
#endif
