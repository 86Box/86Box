/* Digital active-low joystick lines shared by OPN C-BUS boards. */
#ifndef SND_PC98_JOYSTICK_H
#define SND_PC98_JOYSTICK_H

/* Slot count and mappings come from Settings > Input devices. A disabled
 * joystick type must stay idle even if a previous mapping is still cached. */
static inline const joystick_state_t *
pc98_sound_joystick_state(unsigned slot)
{
    if (slot >= (unsigned) joystick_get_max_joysticks(joystick_type[0]) || !JOYSTICK_PRESENT(0, slot))
        return NULL;
    return &joystick_state[0][slot];
}

static inline uint8_t
pc98_sound_joystick(unsigned slot)
{
    const joystick_state_t *js = pc98_sound_joystick_state(slot);
    uint8_t value = 0x3fu;
    if (js) {
        const int y = joystick_get_axis_count(joystick_type[0]) > 1 ? js->axis[1] : 0;
        if (y < -16384)
            value &= ~0x01u;
        if (y > 16384)
            value &= ~0x02u;
        if (js->axis[0] < -16384)
            value &= ~0x04u;
        if (js->axis[0] > 16384)
            value &= ~0x08u;
        if (js->button[0])
            value &= ~0x10u;
        if (joystick_get_button_count(joystick_type[0]) > 1 && js->button[1])
            value &= ~0x20u;
    }
    return value;
}

#endif
