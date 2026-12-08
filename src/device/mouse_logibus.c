/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Logitech-style bus mouse counters, shared by the Logitech bus
 *          mouse and the PC-98 motherboard mouse.
 *
 *          The counters keep running while the guest reads the snapshot
 *          latched by the PC7 rising edge; without HOLD set, port A shows
 *          the running counter.
 */
#include <string.h>
#include <86box/mouse_logibus.h>

void
logibus_counter_reset(logibus_counter_t *c, uint8_t control)
{
    memset(c, 0, sizeof(*c));
    c->control = control;
}

void
logibus_counter_motion(logibus_counter_t *c, int dx, int dy)
{
    c->x = (uint8_t) (c->x + (uint8_t) dx);
    c->y = (uint8_t) (c->y + (uint8_t) dy);
}

void
logibus_counter_set_buttons(logibus_counter_t *c, int buttons)
{
    c->buttons = (uint8_t) (buttons & 7);
}

void
logibus_counter_room(const logibus_counter_t *c, int *min_x, int *max_x, int *min_y, int *max_y)
{
    const int x = (int8_t) c->x;
    const int y = (int8_t) c->y;

    *min_x = -128 - x;
    *max_x = 127 - x;
    *min_y = -128 - y;
    *max_y = 127 - y;
}

int
logibus_counter_control(logibus_counter_t *c, uint8_t control)
{
    const int latch = (control & LOGIBUS_HOLD) && !(c->control & LOGIBUS_HOLD);

    if (latch) {
        c->latched_x = c->x;
        c->latched_y = c->y;
        c->x = c->y = 0;
    }
    c->control = control;

    return latch;
}

uint8_t
logibus_counter_data(const logibus_counter_t *c)
{
    uint8_t counter;
    uint8_t ret = 0xe0;

    if (c->buttons & 1)
        ret &= (uint8_t) ~0x80; /* left */
    if (c->buttons & 4)
        ret &= (uint8_t) ~0x40; /* middle */
    if (c->buttons & 2)
        ret &= (uint8_t) ~0x20; /* right */

    if (c->control & LOGIBUS_SEL_Y)
        counter = (c->control & LOGIBUS_HOLD) ? c->latched_y : c->y;
    else
        counter = (c->control & LOGIBUS_HOLD) ? c->latched_x : c->x;
    if (c->control & LOGIBUS_SEL_HIGH)
        counter >>= 4;

    return ret | (counter & 0x0f);
}
