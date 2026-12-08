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

/* Axes switch on at 18000 and off at 14000, so a stick resting near the
 * threshold doesn't flutter. */
#define PC98_JOY_AXIS_ON  18000
#define PC98_JOY_AXIS_OFF 14000

static inline uint8_t
pc98_sound_joystick_axis(int value, uint8_t old, uint8_t negative, uint8_t positive)
{
    if (old & negative) {
        if (value <= -PC98_JOY_AXIS_OFF)
            return negative;
        if (value >= PC98_JOY_AXIS_ON)
            return positive;
        return 0;
    }

    if (old & positive) {
        if (value >= PC98_JOY_AXIS_OFF)
            return positive;
        if (value <= -PC98_JOY_AXIS_ON)
            return negative;
        return 0;
    }

    if (value <= -PC98_JOY_AXIS_ON)
        return negative;
    if (value >= PC98_JOY_AXIS_ON)
        return positive;
    return 0;
}

/* Returns the active-low direction/button lines of one stick. *axis_state
 * holds the hysteresis state and belongs to the caller. */
static inline uint8_t
pc98_sound_joystick(unsigned slot, uint8_t *axis_state)
{
    const joystick_state_t *js    = pc98_sound_joystick_state(slot);
    uint8_t                 value = 0x3fu;
    uint8_t                 axis  = 0;

    if (js) {
        const int y = joystick_get_axis_count(joystick_type[0]) > 1 ? js->axis[1] : 0;
        axis = pc98_sound_joystick_axis(y, *axis_state & 0x03u, 0x01u, 0x02u);
        axis |= pc98_sound_joystick_axis(js->axis[0], *axis_state & 0x0cu, 0x04u, 0x08u);

        if (axis & 0x01u)
            value &= (uint8_t) ~0x01u; /* up */
        if (axis & 0x02u)
            value &= (uint8_t) ~0x02u; /* down */
        if (axis & 0x04u)
            value &= (uint8_t) ~0x04u; /* left */
        if (axis & 0x08u)
            value &= (uint8_t) ~0x08u; /* right */
        if (js->button[0])
            value &= (uint8_t) ~0x10u; /* button 1 */
        if (joystick_get_button_count(joystick_type[0]) > 1 && js->button[1])
            value &= (uint8_t) ~0x20u; /* button 2 */

        /* POV hats often have no useful X/Y axes; use the first mapped hat
         * as another digital source, with the same octants as 86Box's other
         * joystick devices. */
        if ((joystick_get_pov_count(joystick_type[0]) > 0) && (js->pov[0] >= 0)) {
            const int pov = js->pov[0];
            if (pov > 315 || pov < 45)
                value &= (uint8_t) ~0x01u;
            if (pov >= 45 && pov < 135)
                value &= (uint8_t) ~0x08u;
            if (pov >= 135 && pov < 225)
                value &= (uint8_t) ~0x02u;
            if (pov >= 225 && pov < 315)
                value &= (uint8_t) ~0x04u;
        }
    }
    *axis_state = axis;

    /* A mapped axis and hat can disagree. A digital stick cannot assert
     * opposite directions at once, and some games read that pair as Pause. */
    if (!(value & 0x03u))
        value |= 0x03u;
    if (!(value & 0x0cu))
        value |= 0x0cu;

    return value;
}

#endif
