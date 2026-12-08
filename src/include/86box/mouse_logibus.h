/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Logitech-style bus mouse counters, read through an 8255 PPI.
 *
 *          The Logitech bus mouse and the PC-98 motherboard mouse share
 *          one design: two quadrature counters, latched and cleared by
 *          a rising edge on PC7, read a nibble at a time on PA3..0 as
 *          selected by PC6 (X/Y) and PC5 (low/high), with the buttons
 *          active low on PA7 (left), PA6 (middle) and PA5 (right). PC4
 *          inhibits the board's periodic interrupt. The board wraps
 *          this core in its own 8255 and interrupt glue.
 */
#ifndef EMU_MOUSE_LOGIBUS_H
#define EMU_MOUSE_LOGIBUS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Port C (control) bits. */
#define LOGIBUS_HOLD     0x80 /* rising edge latches and clears the counters */
#define LOGIBUS_SEL_Y    0x40 /* read Y instead of X */
#define LOGIBUS_SEL_HIGH 0x20 /* read the high nibble */
#define LOGIBUS_IRQ_OFF  0x10 /* inhibit the periodic interrupt */

typedef struct logibus_counter_t {
    uint8_t x;
    uint8_t y;
    uint8_t latched_x;
    uint8_t latched_y;
    uint8_t buttons; /* as mouse_get_buttons_ex(): bit 0 left, 1 right, 2 middle */
    uint8_t control; /* last port C value seen */
} logibus_counter_t;

extern void    logibus_counter_reset(logibus_counter_t *c, uint8_t control);
/* Add motion; the eight-bit counters wrap like the real ones. */
extern void    logibus_counter_motion(logibus_counter_t *c, int dx, int dy);
extern void    logibus_counter_set_buttons(logibus_counter_t *c, int buttons);
/* Range of motion each axis can still take without wrapping, as signed
   eight-bit counts, for boards that clamp rather than wrap. */
extern void    logibus_counter_room(const logibus_counter_t *c,
                                    int *min_x, int *max_x, int *min_y, int *max_y);
/* Port C write; returns 1 on the latching edge. */
extern int     logibus_counter_control(logibus_counter_t *c, uint8_t control);
/* Port A read. */
extern uint8_t logibus_counter_data(const logibus_counter_t *c);

#ifdef __cplusplus
}
#endif

#endif /*EMU_MOUSE_LOGIBUS_H*/
