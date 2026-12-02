/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-070: V2200 Rev B §7 pp51-52.
 * Cursor geometry and plane addressing are documented. The mappings of
 * two-colour highlight/X-Windows colour codes are provisional (E1/F2).
 */
#ifndef RDV2X_NATIVE_CURSOR_H
#define RDV2X_NATIVE_CURSOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct rdv_native_cursor {
    uint32_t base;
    uint8_t command0, command1, command2;
    uint8_t color[4][3];
    uint8_t write_index, read_index, write_component, read_component;
    uint8_t position[4];
    unsigned pending_x, pending_y, active_x, active_y;
    bool position_pending;
} rdv_native_cursor;

void rdv_native_cursor_init(rdv_native_cursor *cursor);
/* Registers b4,b5,b6,b7,b8,b9,bc..bf; byte-only as specified. */
bool rdv_native_cursor_write(rdv_native_cursor *cursor, unsigned reg, uint8_t value);
bool rdv_native_cursor_read(rdv_native_cursor *cursor, unsigned reg, uint8_t *value);
/* Latched position becomes active only at a new field/frame boundary. */
void rdv_native_cursor_begin_frame(rdv_native_cursor *cursor);
/* Overlays 64x64 two-plane cursor on an RGB scanline. */
bool rdv_native_cursor_compose(const rdv_native_cursor *cursor, const uint8_t *vram,
                               size_t vram_size, uint32_t screen_y, uint32_t *rgb, size_t width);

#endif
