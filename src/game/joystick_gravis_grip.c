/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Gravis GrIP gameport protocol.
 *
 * Authors: Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2024-2026 Jasmine Iwanek.
 *
 * Notes:   - Like the Creative pads these free-run: GrIP devices transmit
 *            continuously and nothing is ever written to the port.
 *          - The GamePad Pro clocks 24 bits on line 0, with data on line 1
 *            valid at each falling edge.
 *          - The other models send four 20-bit chunks, MSB first, clocked on
 *            both edges of line 0. A chunk is a 2-bit number, 14 bits of
 *            payload and a 4-bit check. The transmitter follows each chunk
 *            with two data-only transitions while the clock remains low.
 *          - The NT driver identifies models from chunk 2 payload bits 4-7:
 *            0xf is BlackHawk, 0xc or 0xe is Dual Control, and values with
 *            bits 6-7 not both set are Xterminator Digital. 0xd selects
 *            NT type 0x14, the Eliminator Precision Pro (047D:3905).
 *          - The Precision Pro's four axes, POV and ten buttons match the
 *            driver's type 0x14 report path and INF metadata. Which payload
 *            field is twist and which is throttle, and the individual button
 *            masks, are not established; it reuses the Dual Control layout.
 *          - The GamePad Pro marker and control-bit positions match the NT
 *            driver's separate 24-sample parser. Manual VM testing by the
 *            user reports no GamePad Pro issues.
 *          - The four-chunk framing, check nibble, and model classification
 *            were cross-checked against Gravis' Windows NT driver.
 *          - The bit rates are estimates inside those timeouts, and Linux's
 *            limits of 200us per clock on the GamePad Pro and 64us per edge
 *            on the others.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/gameport.h>
#include <86box/plat_unused.h>

typedef enum grip_mode {
    GRIP_MODE_GPP = 1,
    GRIP_MODE_BD,
    GRIP_MODE_XT,
    GRIP_MODE_DC,
    GRIP_MODE_PP
} grip_mode_t;

/* Button indices as presented in the UI, in .button_names order. */
typedef enum grip_gpp_button {
    GRIP_GPP_YELLOW,
    GRIP_GPP_GREEN,
    GRIP_GPP_RED,
    GRIP_GPP_BLUE,
    GRIP_GPP_L1,
    GRIP_GPP_L2,
    GRIP_GPP_R1,
    GRIP_GPP_R2,
    GRIP_GPP_START,
    GRIP_GPP_SELECT
} grip_gpp_button_t;

typedef enum grip_bd_button {
    GRIP_BD_TRIGGER,
    GRIP_BD_TOP,
    GRIP_BD_THUMB,
    GRIP_BD_THUMB2,
    GRIP_BD_BASE
} grip_bd_button_t;

#define GRIP_GPP_LENGTH 24
#define GRIP_XT_CHUNK_LENGTH 20
#define GRIP_XT_CHUNKS 4
#define GRIP_XT_DELIMITER_LENGTH 2

/* Time per edge. These are estimates, see the notes above. */
#define GRIP_GPP_EDGE_USEC 40
#define GRIP_XT_EDGE_USEC  20

#define GRIP_GPP_FRAME_EDGES (GRIP_GPP_LENGTH * 2)
#define GRIP_XT_FRAME_EDGES  ((GRIP_XT_CHUNK_LENGTH + GRIP_XT_DELIMITER_LENGTH) * GRIP_XT_CHUNKS)

typedef struct grip_data {
    grip_mode_t mode;
    uint64_t    last_tsc;
    uint32_t    frame[MAX_JOYSTICKS][GRIP_XT_CHUNKS];
    uint8_t     lines[MAX_JOYSTICKS];
    uint8_t     bit_pos[MAX_JOYSTICKS];
    uint8_t     chunk[MAX_JOYSTICKS];
    uint8_t     delimiter[MAX_JOYSTICKS];
    uint8_t     started[MAX_JOYSTICKS];

    uint8_t gp; /* the game port it is on */
} grip_data;

static int
grip_axis6(int value)
{
    return ((value + 32768) * 63) / 65535;
}

static unsigned
grip_hat_bits(int angle, unsigned offset)
{
    unsigned bits = 0;

    if (angle < 0)
        return 0;

    angle %= 360;

    /* Each direction covers 135 degrees, so that diagonals set two bits. */
    if ((angle > 22) && (angle < 158))
        bits |= 2;
    else if ((angle > 202) && (angle < 338))
        bits |= 1;

    if ((angle > 112) && (angle < 248))
        bits |= 4;
    else if ((angle < 68) || (angle > 292))
        bits |= 8;

    return bits << offset;
}

static uint32_t
grip_gpp_data(const joystick_state_t *state)
{
    uint32_t data = 0x7c0000;
    static const uint8_t button_bits[] = { 0, 1, 2, 3, 5, 6, 7, 8, 10, 11 };
    /* Wire bit -> UI button */
    static const grip_gpp_button_t buttons[] = {
        GRIP_GPP_SELECT, GRIP_GPP_START, GRIP_GPP_R2, GRIP_GPP_BLUE, GRIP_GPP_L2,
        GRIP_GPP_GREEN, GRIP_GPP_YELLOW, GRIP_GPP_RED, GRIP_GPP_L1, GRIP_GPP_R1
    };

    for (uint8_t i = 0; i < 10; i++)
        if (state->button[buttons[i]])
            data |= 1U << button_bits[i];

    /* The two can't be down at once: Start overrides Select. */
    if (data & (1U << 1))
        data &= ~1U;

    if (state->axis[0] < -8192)
        data |= 1U << 16;
    else if (state->axis[0] > 8192)
        data |= 1U << 15;

    if (state->axis[1] < -8192)
        data |= 1U << 12;
    else if (state->axis[1] > 8192)
        data |= 1U << 13;

    return data;
}

static uint16_t
grip_build_payload(const joystick_state_t *state, grip_mode_t mode, int chunk)
{
    uint16_t data   = 0;
    int      axis_x = 0;
    int      axis_y = 0;

    switch (chunk) {
        case 0:
            axis_x = grip_axis6(state->axis[0]);
            axis_y = grip_axis6(state->axis[1]);
            if (mode != GRIP_MODE_DC)
                axis_y = 63 - axis_y;
            data = (uint16_t) ((axis_x << 2) | (axis_y << 8));
            break;

        case 1:
            if (mode == GRIP_MODE_XT || mode == GRIP_MODE_DC || mode == GRIP_MODE_PP) {
                data = (uint16_t) ((grip_axis6(state->axis[2]) << 2) |
                                   (grip_axis6(state->axis[3]) << 8));
            }
            break;

        case 2:
            data = (uint16_t) grip_hat_bits(state->pov[0], 0);
            if (mode != GRIP_MODE_PP)
                data |= (uint16_t) (grip_axis6(state->axis[mode == GRIP_MODE_BD ? 2 : 4]) << 8);
            if (mode == GRIP_MODE_XT)
                data |= (uint16_t) grip_hat_bits(state->pov[1], 4);
            else if (mode == GRIP_MODE_BD)
                data |= 0x00f0;
            else if (mode == GRIP_MODE_DC)
                data |= 0x00c0;
            else if (mode == GRIP_MODE_PP)
                data |= 0x00d0;
            break;

        case 3: {
            int button_count = mode == GRIP_MODE_BD ? 5 : mode == GRIP_MODE_XT ? 11 : mode == GRIP_MODE_PP ? 10 : 9;
            int first_bit = mode == GRIP_MODE_BD ? 4 : 3;
            /* BlackHawk wire bit -> UI button */
            static const grip_bd_button_t bd_buttons[] = {
                GRIP_BD_THUMB, GRIP_BD_THUMB2, GRIP_BD_TRIGGER, GRIP_BD_TOP, GRIP_BD_BASE
            };

            /* Retain the existing chunk-3 bit; model ID is in chunk 2. */
            if (mode != GRIP_MODE_BD)
                data |= 1;
            for (int i = 0; i < button_count; i++)
                if (state->button[mode == GRIP_MODE_BD ? (int) bd_buttons[i] : i])
                    data |= (uint16_t) (1U << (first_bit + i));
            break;
        }
    }

    return data;
}

static uint32_t
grip_make_xt_chunk(const joystick_state_t *state, grip_mode_t mode, int chunk)
{
    uint32_t payload = grip_build_payload(state, mode, chunk) & 0x3fff;
    uint32_t packet  = ((uint32_t) chunk << 18) | (payload << 4);

    for (uint32_t crc_bits = 0; crc_bits < 16; crc_bits++) {
        uint32_t candidate = packet | crc_bits;
        uint32_t crc = candidate ^ (candidate >> 7) ^ (candidate >> 14);
        uint32_t check = 0x25cb9e70U >> ((crc >> 2) & 0x1c);

        if (!((crc ^ check) & 0xf))
            return candidate;
    }

    return packet;
}

static void
grip_prepare_frame(grip_data *grip, int slot)
{
    const joystick_state_t *state = &joystick_state[grip->gp][slot];

    if (grip->mode == GRIP_MODE_GPP) {
        grip->frame[slot][0] = grip_gpp_data(state);
        return;
    }

    for (int chunk = 0; chunk < GRIP_XT_CHUNKS; chunk++)
        grip->frame[slot][chunk] = grip_make_xt_chunk(state, grip->mode, chunk);
}

static void *
grip_init_mode(uint8_t gp, grip_mode_t mode)
{
    grip_data *grip = calloc(1, sizeof(*grip));

    if (grip) {
        grip->gp       = gp;
        grip->mode     = mode;
        grip->last_tsc = tsc;
    }

    return grip;
}

static void *
grip_init_gpp(uint8_t gp)
{
    return grip_init_mode(gp,GRIP_MODE_GPP);
}

static void *
grip_init_bd(uint8_t gp)
{
    return grip_init_mode(gp, GRIP_MODE_BD);
}

static void *
grip_init_xt(uint8_t gp)
{
    return grip_init_mode(gp, GRIP_MODE_XT);
}

static void *
grip_init_dc(uint8_t gp)
{
    return grip_init_mode(gp, GRIP_MODE_DC);
}

static void *
grip_init_pp(uint8_t gp)
{
    return grip_init_mode(gp, GRIP_MODE_PP);
}

static void
grip_close(void *priv)
{
    free(priv);
}

static void
grip_restart(grip_data *grip, int slot)
{
    grip->lines[slot]     = (grip->mode == GRIP_MODE_GPP) ? 3 : 0;
    grip->bit_pos[slot]   = 0;
    grip->chunk[slot]     = 0;
    grip->delimiter[slot] = 0;

    grip_prepare_frame(grip, slot);
}

static void
grip_edge(grip_data *grip, int slot)
{
    if (grip->mode == GRIP_MODE_GPP) {
        uint8_t clock = !(grip->lines[slot] & 1);
        uint8_t bit   = (uint8_t) ((grip->frame[slot][0] >> grip->bit_pos[slot]) & 1);

        if (!clock && (++grip->bit_pos[slot] == GRIP_GPP_LENGTH)) {
            grip->bit_pos[slot] = 0;
            grip_prepare_frame(grip, slot);
        }

        grip->lines[slot] = (uint8_t) ((bit << 1) | clock);
    } else if (grip->delimiter[slot]) {
        grip->lines[slot] ^= 2;

        if (++grip->delimiter[slot] > GRIP_XT_DELIMITER_LENGTH) {
            grip->delimiter[slot] = 0;
            grip->bit_pos[slot]   = 0;

            if (++grip->chunk[slot] == GRIP_XT_CHUNKS) {
                grip->chunk[slot] = 0;
                grip_prepare_frame(grip, slot);
            }
        }
    } else {
        uint8_t clock = !(grip->lines[slot] & 1);
        uint8_t bit   = (uint8_t) ((grip->frame[slot][grip->chunk[slot]] >>
                                  (GRIP_XT_CHUNK_LENGTH - 1 - grip->bit_pos[slot])) & 1);

        grip->lines[slot] = (uint8_t) ((bit << 1) | clock);

        if (++grip->bit_pos[slot] == GRIP_XT_CHUNK_LENGTH)
            grip->delimiter[slot] = 1;
    }
}

/* Bring the free-running transmitters up to the current time. Working this out
   on read rather than from a timer avoids a constant event for an idle device. */
static void
grip_clock(grip_data *grip)
{
    int      gpp         = (grip->mode == GRIP_MODE_GPP);
    int      frame_edges = gpp ? GRIP_GPP_FRAME_EDGES : GRIP_XT_FRAME_EDGES;
    uint64_t period      = (TIMER_USEC * (gpp ? GRIP_GPP_EDGE_USEC : GRIP_XT_EDGE_USEC)) >> 32;
    uint64_t edges;

    if (!period)
        period = 1;

    edges = (tsc - grip->last_tsc) / period;
    grip->last_tsc += edges * period;

    for (int slot = 0; slot < joystick_gravis_gamepad_pro.max_joysticks; slot++) {
        uint64_t left = edges;

        if (!JOYSTICK_PRESENT(grip->gp, slot)) {
            grip->started[slot] = 0;
            continue;
        }

        if (!grip->started[slot]) {
            grip_restart(grip, slot);
            grip->started[slot] = 1;
            left                = 0;
        } else if (left >= (uint64_t) frame_edges) {
            /* Nobody was listening; only the current frame can be seen. */
            left %= frame_edges;
            grip_restart(grip, slot);
        }

        while (left--)
            grip_edge(grip, slot);
    }
}

static uint8_t
grip_read(void *priv)
{
    grip_data *grip      = priv;
    uint8_t    ret       = 0xf0;
    int        connected = 0;

    grip_clock(grip);

    for (int slot = 0; slot < joystick_gravis_gamepad_pro.max_joysticks; slot++) {
        uint8_t shift = (uint8_t) (4 + (slot * 2));

        if (!grip->started[slot])
            continue;

        connected = 1;

        if (!(grip->lines[slot] & 1))
            ret &= (uint8_t) ~(1U << shift);
        if (!(grip->lines[slot] & 2))
            ret &= (uint8_t) ~(1U << (shift + 1));
    }

    return connected ? ret : 0xff;
}

static void
grip_write(UNUSED(void *priv))
{
    //
}

static int
grip_read_axis(UNUSED(void *priv), UNUSED(int axis))
{
    return AXIS_NOT_PRESENT;
}

/* The rudder/pedals are an analog device on the gameport's third axis line,
   beside the digital pad stream. */
static int
grip_read_axis_rudder(UNUSED(void *priv), int axis)
{
    grip_data *grip = priv;

    if ((axis != 2) || !JOYSTICK_PRESENT(grip->gp, 0))
        return AXIS_NOT_PRESENT;

    return joystick_state[grip->gp][0].axis[2];
}

static void
grip_a0_over(UNUSED(void *priv))
{
    //
}

const joystick_t joystick_gravis_gamepad_pro = {
    .name          = "Gravis GamePad Pro",
    .internal_name = "gravis_gamepad_pro",
    .init          = grip_init_gpp,
    .close         = grip_close,
    .read          = grip_read,
    .write         = grip_write,
    .read_axis     = grip_read_axis,
    .a0_over       = grip_a0_over,
    .digital       = 1,
    .axis_count    = 2,
    .button_count  = 10,
    .pov_count     = 0,
    .max_joysticks = 2,
    .axis_names    = { "D-pad X", "D-pad Y" },
    .button_names  = { "Yellow", "Green", "Red", "Blue", "L1", "L2", "R1", "R2", "Start", "Select" },
    .pov_names     = { NULL }
};

const joystick_t joystick_gravis_gamepad_pro_rudder = {
    .name          = "Gravis GamePad Pro with Rudder/Pedals",
    .internal_name = "gravis_gamepad_pro_rudder",
    .init          = grip_init_gpp,
    .close         = grip_close,
    .read          = grip_read,
    .write         = grip_write,
    .read_axis     = grip_read_axis_rudder,
    .a0_over       = grip_a0_over,
    .digital       = 1,
    .axis_count    = 3,
    .button_count  = 10,
    .pov_count     = 0,
    .max_joysticks = 2,
    .axis_names    = { "D-pad X", "D-pad Y", "Rudder" },
    .button_names  = { "Yellow", "Green", "Red", "Blue", "L1", "L2", "R1", "R2", "Start", "Select" },
    .pov_names     = { NULL }
};

const joystick_t joystick_gravis_blackhawk_digital = {
    .name          = "Gravis Blackhawk Digital",
    .internal_name = "gravis_blackhawk_digital",
    .init          = grip_init_bd,
    .close         = grip_close,
    .read          = grip_read,
    .write         = grip_write,
    .read_axis     = grip_read_axis,
    .a0_over       = grip_a0_over,
    .digital       = 1,
    .axis_count    = 3,
    .button_count  = 5,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = { "X axis", "Y axis", "Throttle" },
    .button_names  = { "Trigger", "Top", "Thumb", "Thumb 2", "Base" },
    .pov_names     = { "POV" }
};

const joystick_t joystick_gravis_xterminator_digital = {
    .name          = "Gravis Xterminator Digital",
    .internal_name = "gravis_xterminator_digital",
    .init          = grip_init_xt,
    .close         = grip_close,
    .read          = grip_read,
    .write         = grip_write,
    .read_axis     = grip_read_axis,
    .a0_over       = grip_a0_over,
    .digital       = 1,
    .axis_count    = 5,
    .button_count  = 11,
    .pov_count     = 2,
    .max_joysticks = 2,
    .axis_names    = { "X axis", "Y axis", "Brake", "Gas", "Throttle" },
    .button_names  = { "Trigger", "Thumb", "A", "B", "C", "X", "Y", "Z", "Select", "Start", "Mode" },
    .pov_names     = { "POV 1", "POV 2" }
};

const joystick_t joystick_gravis_xterminator_dualcontrol = {
    .name          = "Gravis Xterminator DualControl",
    .internal_name = "gravis_xterminator_dualcontrol",
    .init          = grip_init_dc,
    .close         = grip_close,
    .read          = grip_read,
    .write         = grip_write,
    .read_axis     = grip_read_axis,
    .a0_over       = grip_a0_over,
    .digital       = 1,
    .axis_count    = 5,
    .button_count  = 9,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = { "X axis", "Y axis", "RX axis", "RY axis", "Throttle" },
    .button_names  = { "Trigger", "Thumb", "Top", "Top 2", "Base", "Base 2", "Base 3", "Base 4", "Base 5" },
    .pov_names     = { "POV" }
};

const joystick_t joystick_gravis_eliminator_precision_pro = {
    .name          = "Gravis Eliminator Precision Pro",
    .internal_name = "gravis_eliminator_precision_pro",
    .init          = grip_init_pp,
    .close         = grip_close,
    .read          = grip_read,
    .write         = grip_write,
    .read_axis     = grip_read_axis,
    .a0_over       = grip_a0_over,
    .digital       = 1,
    .axis_count    = 4,
    .button_count  = 10,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = { "X axis", "Y axis", "Z axis (twist)", "Throttle" },
    .button_names  = { "Trigger", "Thumb", "Thumb 2", "Thumb 3", "Thumb 4", "Base", "Base 2", "Precision", "Wheel up", "Wheel down" },
    .pov_names     = { "POV" }
};
