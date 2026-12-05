/* Digital active-low joystick lines shared by OPN C-BUS boards. */
#ifndef SND_PC98_JOYSTICK_H
#define SND_PC98_JOYSTICK_H

static inline uint8_t
pc98_sound_joystick(unsigned slot)
{
    uint8_t value = 0x3fu;
    if (JOYSTICK_PRESENT(0, slot)) {
        const joystick_state_t *js = &joystick_state[0][slot];
        if (js->axis[1] < -16384)
            value &= ~0x01u;
        if (js->axis[1] > 16384)
            value &= ~0x02u;
        if (js->axis[0] < -16384)
            value &= ~0x04u;
        if (js->axis[0] > 16384)
            value &= ~0x08u;
        if (js->button[0])
            value &= ~0x10u;
        if (js->button[1])
            value &= ~0x20u;
    }
    return value;
}

#endif
