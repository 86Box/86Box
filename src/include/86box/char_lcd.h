/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the character LCD renderer.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2026 RichardG.
 */
#ifndef EMU_CHAR_LCD_H
#define EMU_CHAR_LCD_H

#include <stdint.h>

/* How the dots of a character are laid out and colored. Sizes are in pixels. */
typedef struct char_lcd_cell_t {
    int      cols;     /* dots across, up to 5 */
    int      rows;     /* dots down */
    int      dot_w;    /* size of a dot */
    int      dot_h;
    int      pitch_x;  /* distance from a dot to the next */
    int      pitch_y;
    int      lit_only; /* leave the unlit dots as they are in the buffer */
    uint32_t lit;
    uint32_t unlit;
} char_lcd_cell_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Character ROM A00 (Japanese) of the HD44780. Codes 0x00-0x1F and 0x80-0x9F are blank. */
extern const uint8_t hd44780_font_a00[256][8];

/* Draw a character with its top left dot at x, y of buf (stride in pixels).
   glyph has a byte per row of dots, with the leftmost one on bit 4. */
extern void char_lcd_draw(uint32_t *buf, int stride, int x, int y, const uint8_t *glyph,
                          const char_lcd_cell_t *cell);

#ifdef __cplusplus
}
#endif

#endif /* EMU_CHAR_LCD_H */
