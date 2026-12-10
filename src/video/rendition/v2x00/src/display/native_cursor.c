/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-070: Cursor register and bit-plane layout from V2200 §7.
 * RDV-EVID-071: Two-colour cursor operations are software hypotheses until
 * checked against the original integrated DAC or software traces.
 */
#include "native_scanout.h"
#include <string.h>

void rdv_native_cursor_init(rdv_native_cursor *c) {
    if (c)
        memset(c, 0, sizeof(*c));
}

bool rdv_native_cursor_write(rdv_native_cursor *c, unsigned reg, uint8_t value) {
    if (!c)
        return false;
    switch (reg) {
    case 0xb4u:
        c->write_index = value & 3u;
        c->write_component = 0;
        return true;
    case 0xb5u:
        c->color[c->write_index][c->write_component] = value;
        c->write_component++;
        if (c->write_component == 3u) {
            c->write_component = 0;
            c->write_index = (uint8_t)((c->write_index + 1u) & 3u);
        }
        return true;
    case 0xb6u:
        c->command0 = value;
        return true;
    case 0xb7u:
        c->read_index = value & 3u;
        c->read_component = 0;
        return true;
    case 0xb8u:
        c->command1 = value;
        return true;
    case 0xb9u:
        c->command2 = value;
        return true;
    case 0xbcu:
    case 0xbdu:
    case 0xbeu:
    case 0xbfu:
        c->position[reg - 0xbcu] = value;
        if (reg == 0xbfu) {
            c->pending_x = c->position[0] | ((unsigned)(c->position[1] & 15u) << 8);
            c->pending_y = c->position[2] | ((unsigned)(c->position[3] & 15u) << 8);
            c->position_pending = true;
        }
        return true;
    default:
        return false;
    }
}

bool rdv_native_cursor_read(rdv_native_cursor *c, unsigned reg, uint8_t *value) {
    if (!c || !value)
        return false;
    switch (reg) {
    case 0xb4u:
        *value = c->write_index;
        break;
    case 0xb5u:
        *value = c->color[c->read_index][c->read_component];
        c->read_component++;
        if (c->read_component == 3u) {
            c->read_component = 0u;
            c->read_index = (uint8_t)((c->read_index + 1u) & 3u);
        }
        break;
    case 0xb6u:
        *value = c->command0;
        break;
    case 0xb7u:
        *value = c->read_index;
        break;
    case 0xb8u:
        *value = c->command1;
        break;
    case 0xb9u:
        *value = c->command2;
        break;
    case 0xbcu:
    case 0xbdu:
    case 0xbeu:
    case 0xbfu:
        *value = c->position[reg - 0xbcu];
        break;
    default:
        return false;
    }
    return true;
}

void rdv_native_cursor_begin_frame(rdv_native_cursor *c) {
    if (c && c->position_pending) {
        c->active_x = c->pending_x;
        c->active_y = c->pending_y;
        c->position_pending = false;
    }
}

static uint32_t cursor_rgb(const rdv_native_cursor *c, unsigned index) {
    uint32_t color[3];
    for (unsigned j = 0; j != 3; ++j) {
        const unsigned value = c->color[index & 3u][j];
        color[j] = (c->command0 & 2u) ? value : ((value & 63u) * 255u + 31u) / 63u;
    }
    return (color[0] << 16) | (color[1] << 8) | color[2];
}

const uint8_t *rdv_native_cursor_source_row(const rdv_native_cursor *c, const uint8_t *vram,
                                            size_t vram_size, uint32_t screen_y) {
    if (!c || !vram || !(c->command2 & 3u) || !c->active_x || !c->active_y)
        return NULL;
    /* (1,1) places bottom-right cursor pixel at (0,0). */
    const int64_t yy = (int64_t)screen_y - ((int64_t)c->active_y - 64);
    if (yy < 0 || yy >= 64 || (size_t)c->base > vram_size ||
        1024u > vram_size - (size_t)c->base)
        return NULL;
    return vram + c->base + (size_t)(63 - yy) * 16u;
}

void rdv_native_cursor_compose_row(const rdv_native_cursor *c, const uint8_t *row,
                                  uint32_t *rgb, size_t width) {
    const unsigned mode = c->command2 & 3u;
    const size_t first = c->active_x < 64u ? 0u : c->active_x - 64u;
    const size_t end = width < c->active_x ? width : c->active_x;
    for (size_t x = first; x < end; ++x) {
        const size_t xx = x + 64u - c->active_x;
        const size_t byte = xx >> 3u;
        const uint8_t mask = (uint8_t)(0x80u >> (xx & 7u));
        const unsigned code = ((row[byte] & mask) ? 1u : 0u) |
                              ((row[8u + byte] & mask) ? 2u : 0u);
        if (mode == 1u) {
            if (code)
                rgb[x] = cursor_rgb(c, code);
        } else if (mode == 2u) {
            /* Integrated-DAC 2-colour highlight mode: inferred from the
             * related BT485 implementation in 86Box, not a V2200 LUT dump. */
            if (code == 0u)
                rgb[x] = cursor_rgb(c, 1u);
            else if (code == 1u)
                rgb[x] = cursor_rgb(c, 2u);
            else if (code == 3u)
                rgb[x] ^= 0x00ffffffu;
        } else if (mode == 3u) {
            /* X-Windows two-colour convention, same limited provenance. */
            if (code == 2u)
                rgb[x] = cursor_rgb(c, 1u);
            else if (code == 3u)
                rgb[x] = cursor_rgb(c, 2u);
        }
    }
}

bool rdv_native_cursor_compose(const rdv_native_cursor *c, const uint8_t *vram, size_t vram_size,
                               uint32_t screen_y, uint32_t *rgb, size_t width) {
    const uint8_t *row = rdv_native_cursor_source_row(c, vram, vram_size, screen_y);
    if (!rgb || !row)
        return false;
    rdv_native_cursor_compose_row(c, row, rgb, width);
    return true;
}
