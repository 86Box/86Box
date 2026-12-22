/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Character LCD renderer, shared by the HD44780 LCD and the LCDs
 *          of the MIDI output devices.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2026 RichardG.
 */
#include <stdint.h>
#include <86box/char_lcd.h>

void
char_lcd_draw(uint32_t *buf, int stride, int x, int y, const uint8_t *glyph, const char_lcd_cell_t *cell)
{
    for (int row = 0; row < cell->rows; row++) {
        for (int col = 0; col < cell->cols; col++) {
            int       lit   = glyph[row] & (0x10 >> col);
            uint32_t  color = lit ? cell->lit : cell->unlit;
            uint32_t *p     = &buf[((y + (row * cell->pitch_y)) * stride) + x + (col * cell->pitch_x)];

            if (!lit && cell->lit_only)
                continue;

            for (int dy = 0; dy < cell->dot_h; dy++) {
                for (int dx = 0; dx < cell->dot_w; dx++)
                    p[dx] = color;
                p += stride;
            }
        }
    }
}
