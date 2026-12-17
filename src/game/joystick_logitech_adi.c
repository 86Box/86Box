/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Logitech ADI gameport protocol.
 *
 * Authors: Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2026 Jasmine Iwanek.
 *
 * Notes:   The ADI activation sequence, product IDs, and packet formats
 *          are based on the protocol supported by Linux's adi.c driver,
 *          cross-checked against Logitech's LDigital.VxD gameport bus
 *          driver.
 *
 *          Each lane (buttons 1/2 on port bits 4/5, buttons 3/4 on port
 *          bits 6/7) is a pair of lines; toggling the low line sends a 0
 *          bit and toggling the high line sends a 1 bit. A transfer starts
 *          with both lines high, drops both low, then moves to a marker
 *          state (lane A: low line high; lane B: low line high for a
 *          separate device, high line high when it carries the second half
 *          of a single device's packet), followed by the bits, MSB first.
 *          The device ID is sent low nibble first. The first reply after
 *          activation is the ID packet; later triggers return data packets.
 */
//#define ENABLE_ADI_LOG 1
#ifdef ENABLE_ADI_LOG
#include <stdarg.h>
#endif
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/gameport.h>
#include <86box/plat_unused.h>
#include <86box/timer.h>

#ifdef ENABLE_ADI_LOG
int adi_do_log = ENABLE_ADI_LOG;

static void
adi_log(const char *fmt, ...)
{
    va_list ap;

    if (adi_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define adi_log(fmt, ...)
#endif

#define ADI_INTERVAL_TIMEOUT_US 1000000
#define ADI_PACKET_TIMEOUT_US    200000
#define ADI_BIT_PERIOD_US            10
#define ADI_START_TICKS               2
#define ADI_GAP_COUNT                 8
#define ADI_ID_PACKET_BITS           66
#define ADI_MAX_PACKET_BITS         128
#define ADI_FLAG_HAT               0x04
#define ADI_FLAG_10BIT             0x08

typedef enum adi_profile_index {
    ADI_PROFILE_WINGMAN,
    ADI_PROFILE_EXTREME_3D,
    ADI_PROFILE_GAMEPAD,
    ADI_PROFILE_GAMEPAD_EXTREME,
    ADI_PROFILE_THUNDERPAD,
    ADI_PROFILE_SIDECAR,
    ADI_PROFILE_CYBERMAN_2,
    ADI_PROFILE_INTERCEPTOR,
    ADI_PROFILE_FORMULA
} adi_profile_index_t;

typedef struct adi_profile {
    const char *name;
    const char *internal_name;
    uint8_t     id;
    uint8_t     axis_count;
    uint8_t     button_count;
    uint8_t     pov_count;
    int8_t      pad_index;
} adi_profile;

typedef struct adi_data {
    pc_timer_t         interval_timer;
    pc_timer_t         packet_timer;
    pc_timer_t         reset_timer;
    const adi_profile *profile;
    uint128_t          packet[2];
    uint128_t          packet_mask[2];
    uint32_t           gaps[ADI_GAP_COUNT];
    uint8_t            gap_count;
    uint8_t            button_lines[2];
    uint8_t            packet_bits[2];
    uint8_t            start_ticks[2];
    uint8_t            marker_state[2];
    uint8_t            marker_pending[2];
    uint8_t            digital_mode;
    uint8_t            has_last_write;

    uint8_t gp; /* the game port it is on */
} adi_data;

static const adi_profile adi_profiles[] = {
    [ADI_PROFILE_WINGMAN]         = { "Logitech WingMan Extreme Digital", "logitech_wingman_extreme_digital", 0, 3, 6, 1, -1 },
    [ADI_PROFILE_EXTREME_3D]      = { "Logitech WingMan Extreme Digital 3D", "logitech_wingman_extreme_digital_3d", 7, 4, 7, 1, -1 },
    [ADI_PROFILE_GAMEPAD]         = { "Logitech WingMan GamePad", "logitech_wingman_gamepad", 6, 2, 7, 1, 0 },
    [ADI_PROFILE_GAMEPAD_EXTREME] = { "Logitech WingMan GamePad Extreme", "logitech_wingman_gamepad_extreme", 8, 2, 10, 1, -1 },
    [ADI_PROFILE_THUNDERPAD]      = { "Logitech ThunderPad Digital", "logitech_thunderpad_digital", 1, 2, 4, 1, 4 },
    [ADI_PROFILE_SIDECAR]         = { "Logitech SideCar", "logitech_sidecar", 2, 6, 8, 0, -1 },
    [ADI_PROFILE_CYBERMAN_2]      = { "Logitech CyberMan 2", "logitech_cyberman_2", 3, 6, 8, 0, -1 },
    [ADI_PROFILE_INTERCEPTOR]     = { "Logitech WingMan Interceptor", "logitech_wingman_interceptor", 4, 3, 25, 1, -1 },
    [ADI_PROFILE_FORMULA]         = { "Logitech WingMan Formula", "logitech_wingman_formula", 5, 4, 6, 0, -1 }
};

static void
adi_interval_timer_over(UNUSED(void *priv))
{
    //
}

static void
adi_packet_timer_over(void *priv)
{
    adi_data *adi = (adi_data *) priv;

    if (!adi->digital_mode)
        return;

    int packet_active = 0;
    for (uint8_t lane = 0; lane < 2; lane++) {
        if (adi->start_ticks[lane]) {
            adi->button_lines[lane] = 0;
            if (--adi->start_ticks[lane] == 0)
                adi->marker_pending[lane] = 1;
        } else if (adi->marker_pending[lane]) {
            adi->button_lines[lane] = adi->marker_state[lane];
            adi->marker_pending[lane] = 0;
        } else if (adi->packet_bits[lane]) {
            adi->button_lines[lane] ^= (adi->packet[lane] & adi->packet_mask[lane]) ? 2 : 1;
            adi->packet_bits[lane]--;
            adi->packet_mask[lane] = adi->packet_bits[lane] ? adi->packet_mask[lane] >> 1 : 0;
        }

        packet_active |= adi->start_ticks[lane] || adi->marker_pending[lane] || adi->packet_bits[lane];
    }

    if (packet_active)
        timer_advance_u64(&adi->packet_timer, TIMER_USEC * ADI_BIT_PERIOD_US);
}

static void
adi_reset_timer_over(void *priv)
{
    adi_data *adi = (adi_data *) priv;

    adi_log("ADI: packet timeout, leaving digital mode\n");
    adi->digital_mode = 0;
    adi->gap_count = 0;
    adi->has_last_write = 0;
    memset(adi->packet_bits, 0, sizeof(adi->packet_bits));
    memset(adi->start_ticks, 0, sizeof(adi->start_ticks));
    memset(adi->marker_pending, 0, sizeof(adi->marker_pending));
    timer_disable(&adi->packet_timer);
}

static void *
adi_init_profile(uint8_t gp, const adi_profile *profile)
{
    adi_data *adi = (adi_data *) calloc(1, sizeof(adi_data));

    adi->gp = gp;
    adi->profile = profile;
    timer_add(&adi->interval_timer, adi_interval_timer_over, adi, 0);
    timer_add(&adi->packet_timer, adi_packet_timer_over, adi, 0);
    timer_add(&adi->reset_timer, adi_reset_timer_over, adi, 0);

    return adi;
}

static void *
adi_init_wingman(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_WINGMAN]);
}


static void *
adi_init_extreme_3d(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_EXTREME_3D]);
}

static void *
adi_init_gamepad(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_GAMEPAD]);
}

static void *
adi_init_gamepad_extreme(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_GAMEPAD_EXTREME]);
}

static void *
adi_init_thunderpad(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_THUNDERPAD]);
}

static void *
adi_init_sidecar(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_SIDECAR]);
}

static void *
adi_init_cyberman_2(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_CYBERMAN_2]);
}

static void *
adi_init_interceptor(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_INTERCEPTOR]);
}

static void *
adi_init_formula(uint8_t gp)
{
    return adi_init_profile(gp, &adi_profiles[ADI_PROFILE_FORMULA]);
}

static void
adi_close(void *priv)
{
    adi_data *adi = (adi_data *) priv;

    timer_disable(&adi->interval_timer);
    timer_disable(&adi->packet_timer);
    timer_disable(&adi->reset_timer);
    free(adi);
}

static uint8_t
adi_read(void *priv)
{
    adi_data *adi = (adi_data *) priv;

    if (!JOYSTICK_PRESENT(adi->gp, 0) && !JOYSTICK_PRESENT(adi->gp, 1))
        return 0xff;

    if (adi->digital_mode)
        return (uint8_t) ((adi->button_lines[0] << 4) | (adi->button_lines[1] << 6));

    uint8_t result = 0xf0;
    for (uint8_t joystick = 0; joystick < 2; joystick++) {
        if (!JOYSTICK_PRESENT(adi->gp, joystick))
            continue;

        for (uint8_t button = 0; button < 2; button++) {
            if (joystick_state[adi->gp][joystick].button[button])
                result &= (uint8_t) ~(0x10 << (joystick * 2 + button));
        }
    }

    return result;
}

static int
adi_read_axis(void *priv, int axis)
{
    adi_data *adi = (adi_data *) priv;

    if ((axis < 0) || (axis >= 4) || !JOYSTICK_PRESENT(adi->gp,axis / 2))
        return AXIS_NOT_PRESENT;

    /* The bus driver waits for an axis line to rise after the trigger write
       before it starts capturing the button lines. */
    if (adi->digital_mode)
        return 0;

    return joystick_state[adi->gp][axis / 2].axis[axis % 2];
}

static void
adi_a0_over(UNUSED(void *priv))
{
    //
}

/* Fields are sent in the order they are appended, most significant bit first. */
static void
adi_append_bits(uint128_t *packet, uint8_t *packet_bits, uint64_t value, uint8_t count)
{
    if (*packet_bits + count > ADI_MAX_PACKET_BITS)
        return;

    *packet = (*packet << count) | (uint128_t) (value & (((uint64_t) 1 << count) - 1));
    *packet_bits += count;
}

/* The 8-bit device ID goes out low nibble first. */
static uint8_t
adi_wire_id(uint8_t id)
{
    return (uint8_t) (((id & 0x0f) << 4) | (id >> 4));
}

static uint8_t
adi_hat_direction(int angle)
{
    if (angle < 0)
        return 0;

    return (uint8_t) ((((angle + 22) % 360 + 22) / 45) % 8 + 1);
}

static uint8_t
adi_hat_buttons(int angle)
{
    uint8_t direction = adi_hat_direction(angle);
    uint8_t buttons   = 0;

    if ((direction == 7) || (direction == 8) || (direction == 1))
        buttons |= 1 << 3;
    if ((direction == 1) || (direction == 2) || (direction == 3))
        buttons |= 1 << 2;
    if ((direction == 3) || (direction == 4) || (direction == 5))
        buttons |= 1 << 1;
    if ((direction == 5) || (direction == 6) || (direction == 7))
        buttons |= 1;

    return buttons;
}

static uint16_t
adi_axis_to_10bit(int axis)
{
    if (axis < -32768)
        axis = -32768;
    else if (axis > 32767)
        axis = 32767;

    return (uint16_t) (((int64_t) (axis + 32768) * 1023) / 65535);
}

static uint8_t
adi_build_packet(adi_data *adi, uint8_t joystick, int send_id, uint128_t *packet)
{
    const adi_profile *profile    = adi->profile;
    const joystick_state_t *state = &joystick_state[adi->gp][joystick];
    uint8_t packet_bits           = 0;

    *packet = 0;

    if (send_id) {
        uint8_t flags = ADI_FLAG_10BIT;

        if (profile->pov_count && (profile->pad_index < 0))
            flags |= ADI_FLAG_HAT;

        adi_append_bits(packet, &packet_bits, ADI_ID_PACKET_BITS, 10);
        adi_append_bits(packet, &packet_bits, adi_wire_id(profile->id), 8);
        adi_append_bits(packet, &packet_bits, flags, 4);
        adi_append_bits(packet, &packet_bits,
                        8 + profile->axis_count * 10 + profile->button_count +
                            ((profile->pad_index >= 0) ? 4 : 0) +
                            ((profile->pad_index < 0) ? profile->pov_count * 4 : 0),
                        10);
        adi_append_bits(packet, &packet_bits, profile->axis_count, 4);
        adi_append_bits(packet, &packet_bits,
                        profile->button_count + ((profile->pad_index >= 0) ? 4 : 0), 6);
        adi_append_bits(packet, &packet_bits,
                        ((profile->pov_count && (profile->pad_index < 0)) ? 8 : 0), 6);
        adi_append_bits(packet, &packet_bits, 0, 6);
        adi_append_bits(packet, &packet_bits,
                        (profile->pad_index < 0 && profile->pov_count)
                            ? profile->pov_count - 1
                            : 0,
                        4);
        adi_append_bits(packet, &packet_bits, 0, 4);
        adi_append_bits(packet, &packet_bits, 0, 4);
    } else {
        adi_append_bits(packet, &packet_bits, adi_wire_id(profile->id), 8);

        for (uint8_t axis = 0; axis < profile->axis_count; axis++)
            adi_append_bits(packet, &packet_bits, adi_axis_to_10bit(state->axis[axis]), 10);

        for (uint8_t button = 0; button < profile->button_count; button++) {
            if (button == profile->pad_index)
                adi_append_bits(packet, &packet_bits, adi_hat_buttons(state->pov[0]), 4);

            adi_append_bits(packet, &packet_bits, !!state->button[button], 1);
        }

        if (profile->pad_index >= profile->button_count)
            adi_append_bits(packet, &packet_bits, adi_hat_buttons(state->pov[0]), 4);

        if (profile->pad_index < 0) {
            for (uint8_t pov = 0; pov < profile->pov_count; pov++)
                adi_append_bits(packet, &packet_bits, adi_hat_direction(state->pov[pov]), 4);
        }
    }

    return packet_bits;
}

static void
adi_queue_lane(adi_data *adi, uint8_t lane, uint128_t packet, uint8_t first_bit, uint8_t bit_count,
               uint8_t marker)
{
    adi->packet[lane] = packet;
    adi->packet_mask[lane] = bit_count ? (uint128_t) 1 << first_bit : 0;
    adi->packet_bits[lane] = bit_count;
    adi->marker_state[lane] = marker;
    adi->marker_pending[lane] = 0;
    adi->start_ticks[lane] = ADI_START_TICKS;
}

static void
adi_start_packets(adi_data *adi, int send_id)
{
    const int first_present  = JOYSTICK_PRESENT(adi->gp, 0);
    const int second_present = JOYSTICK_PRESENT(adi->gp, 1);

    memset(adi->packet_bits, 0, sizeof(adi->packet_bits));
    memset(adi->start_ticks, 0, sizeof(adi->start_ticks));
    memset(adi->marker_pending, 0, sizeof(adi->marker_pending));
    adi->button_lines[0] = adi->button_lines[1] = 3;

    if (first_present && second_present) {
        for (uint8_t joystick = 0; joystick < 2; joystick++) {
            uint128_t packet;
            uint8_t   packet_bits = adi_build_packet(adi, joystick, send_id, &packet);

            adi_queue_lane(adi, joystick, packet, packet_bits - 1, packet_bits, 1);
        }
    } else if (first_present) {
        uint128_t packet;
        uint8_t   packet_bits = adi_build_packet(adi, 0, send_id, &packet);
        uint8_t   first_lane_bits = (packet_bits + 1) / 2;
        uint8_t   second_lane_bits = packet_bits / 2;

        adi_queue_lane(adi, 0, packet, packet_bits - 1, first_lane_bits, 1);
        adi_queue_lane(adi, 1, packet, second_lane_bits - 1, second_lane_bits, 2);
    } else if (second_present) {
        uint128_t packet;
        uint8_t   packet_bits = adi_build_packet(adi, 1, send_id, &packet);

        adi_queue_lane(adi, 1, packet, packet_bits - 1, packet_bits, 1);
    } else
        return;

    timer_set_delay_u64(&adi->packet_timer, TIMER_USEC * ADI_BIT_PERIOD_US);
}

static int
adi_gap_is(uint32_t gap_us, uint32_t nominal_ms)
{
    return (gap_us + 1000 >= nominal_ms * 1000) && (gap_us <= nominal_ms * 1000 + 1500);
}

/*
   Gaps between the trigger writes, oldest first. Linux sends 4, 2, 3, 10, 6, 11,
   7, 9, 11 ms; Logitech's Win9x driver sends 2 and 3 ms, a pause of roughly 18
   ms, 6, 11, 7 and 9 ms, then a pause of about 10 ms before the ID request. The
   Windows 2000 driver (seen in a guest log) sends 2, 3, 1.4, 6, 11, 7 and 9 ms,
   then a pause of about 18.5 ms. The common core is matched, with the third and
   last gaps accepted as ranges.
 */
static int
adi_activation_matches(const uint32_t *gaps)
{
    return adi_gap_is(gaps[0], 2) && adi_gap_is(gaps[1], 3) &&
           (gaps[2] >= 1000) && (gaps[2] <= 40000) &&
           adi_gap_is(gaps[3], 6) && adi_gap_is(gaps[4], 11) &&
           adi_gap_is(gaps[5], 7) && adi_gap_is(gaps[6], 9) &&
           (gaps[7] >= 9000) && (gaps[7] <= 25000);
}

static int
adi_append_gap(adi_data *adi, uint32_t gap_us)
{
    if (adi->gap_count == ADI_GAP_COUNT) {
        memmove(adi->gaps, adi->gaps + 1, (ADI_GAP_COUNT - 1) * sizeof(adi->gaps[0]));
        adi->gap_count--;
    }

    adi->gaps[adi->gap_count++] = gap_us;

    if ((adi->gap_count == ADI_GAP_COUNT) && adi_activation_matches(adi->gaps)) {
        adi->gap_count = 0;
        return 1;
    }

    return 0;
}

static void
adi_write(void *priv)
{
    adi_data *adi       = (adi_data *) priv;
    int       activated = 0;

    if (adi->has_last_write) {
        uint64_t remaining = timer_get_remaining_us(&adi->interval_timer);
        uint64_t elapsed   = timer_is_enabled(&adi->interval_timer)
                                 ? ADI_INTERVAL_TIMEOUT_US - remaining
                                 : ADI_INTERVAL_TIMEOUT_US;

        activated = adi_append_gap(adi, (uint32_t) elapsed);
        if (!adi->digital_mode) {
            adi_log("ADI: write, gap %llu us (%d gaps held)%s\n", (unsigned long long) elapsed, adi->gap_count,
                    activated ? ", activation matched" : "");
        }
    }

    adi->has_last_write = 1;
    timer_set_delay_u64(&adi->interval_timer, TIMER_USEC * ADI_INTERVAL_TIMEOUT_US);

    /* The activation sequence is recognised in digital mode as well, so the
       driver can bring the device back after losing sync. */
    if (activated || adi->digital_mode) {
        adi_log("ADI: starting %s packet\n", activated ? "ID" : "data");
        adi->digital_mode = 1;
        timer_set_delay_u64(&adi->reset_timer, TIMER_USEC * ADI_PACKET_TIMEOUT_US);
        adi_start_packets(adi, activated);
    }
}

#define ADI_AXIS_NAMES { "X axis", "Y axis", "Z axis", "R axis", "U axis", "V axis" }
#define ADI_BUTTON_NAMES { "Button 1", "Button 2", "Button 3", "Button 4", "Button 5", "Button 6", \
                           "Button 7", "Button 8", "Button 9", "Button 10", "Button 11", "Button 12", \
                           "Button 13", "Button 14", "Button 15", "Button 16", "Button 17", "Button 18", \
                           "Button 19", "Button 20", "Button 21", "Button 22", "Button 23", "Button 24", \
                           "Button 25" }
#define ADI_POV_NAMES { "POV 1", "POV 2", "POV 3" }

const joystick_t joystick_logitech_wingman = {
    .name          = "Logitech WingMan Extreme Digital",
    .internal_name = "logitech_wingman_extreme_digital",
    .init          = adi_init_wingman,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 3,
    .button_count  = 6,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = ADI_AXIS_NAMES
};

const joystick_t joystick_logitech_wingman_extreme_3d = {
    .name          = "Logitech WingMan Extreme Digital 3D",
    .internal_name = "logitech_wingman_extreme_digital_3d",
    .init          = adi_init_extreme_3d,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 4,
    .button_count  = 7,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = ADI_AXIS_NAMES
};

const joystick_t joystick_logitech_wingman_gamepad = {
    .name          = "Logitech WingMan GamePad",
    .internal_name = "logitech_wingman_gamepad",
    .init          = adi_init_gamepad,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 2,
    .button_count  = 7,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = ADI_AXIS_NAMES
};

const joystick_t joystick_logitech_wingman_gamepad_extreme = {
    .name          = "Logitech WingMan GamePad Extreme",
    .internal_name = "logitech_wingman_gamepad_extreme",
    .init          = adi_init_gamepad_extreme,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 2,
    .button_count  = 10,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = ADI_AXIS_NAMES
};

const joystick_t joystick_logitech_thunderpad = {
    .name          = "Logitech ThunderPad Digital",
    .internal_name = "logitech_thunderpad_digital",
    .init          = adi_init_thunderpad,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 2,
    .button_count  = 4,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = ADI_AXIS_NAMES
};

const joystick_t joystick_logitech_sidecar = {
    .name          = "Logitech SideCar",
    .internal_name = "logitech_sidecar",
    .init          = adi_init_sidecar,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 6,
    .button_count  = 8,
    .pov_count     = 0,
    .max_joysticks = 2,
    .axis_names    = ADI_AXIS_NAMES
};

const joystick_t joystick_logitech_cyberman_2 = {
    .name          = "Logitech CyberMan 2",
    .internal_name = "logitech_cyberman_2",
    .init          = adi_init_cyberman_2,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 6,
    .button_count  = 8,
    .pov_count     = 0,
    .max_joysticks = 2,
    .axis_names    = ADI_AXIS_NAMES
};

const joystick_t joystick_logitech_wingman_interceptor = {
    .name          = "Logitech WingMan Interceptor",
    .internal_name = "logitech_wingman_interceptor",
    .init          = adi_init_interceptor,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 3,
    .button_count  = 25,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = ADI_AXIS_NAMES
};

const joystick_t joystick_logitech_wingman_formula = {
    .name          = "Logitech WingMan Formula",
    .internal_name = "logitech_wingman_formula",
    .init          = adi_init_formula,
    .close         = adi_close,
    .read          = adi_read,
    .write         = adi_write,
    .read_axis     = adi_read_axis,
    .a0_over       = adi_a0_over,
    .digital       = 1,
    .button_names  = ADI_BUTTON_NAMES,
    .pov_names     = ADI_POV_NAMES,
    .axis_count    = 4,
    .button_count  = 6,
    .pov_count     = 0,
    .max_joysticks = 2,
    .axis_names    = { "Wheel", "Gas", "Brake" }
};
