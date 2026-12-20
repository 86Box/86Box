#include "../../src/game/joystick_cobra.c"
#undef NDEBUG
#include <assert.h>

joystick_state_t joystick_state[GAMEPORT_MAX][MAX_JOYSTICKS];
uint64_t tsc;
uint64_t TIMER_USEC;

/* USB descriptors share this source file; this harness tests only gameport pads. */
const device_t gamepad_cobra2_usb_device = { 0 };
const device_t gamepad_cobra2_usb_2_device = { 0 };

void *
joystick_usb_init(UNUSED(uint8_t gp))
{
    assert(0 && "unexpected USB callback in gameport test");
    return NULL;
}

void
joystick_usb_close(UNUSED(void *priv))
{
    assert(0 && "unexpected USB callback in gameport test");
}

uint8_t
joystick_usb_read(UNUSED(void *priv))
{
    assert(0 && "unexpected USB callback in gameport test");
    return 0xff;
}

void
joystick_usb_write(UNUSED(void *priv))
{
    assert(0 && "unexpected USB callback in gameport test");
}

int
joystick_usb_read_axis(UNUSED(void *priv), UNUSED(int axis))
{
    assert(0 && "unexpected USB callback in gameport test");
    return AXIS_NOT_PRESENT;
}

void
joystick_usb_a0_over(UNUSED(void *priv))
{
    assert(0 && "unexpected USB callback in gameport test");
}

static void
check_buttons(void)
{
    static const int wire_bits[] = { 12, 13, 14, 9, 10, 11, 5, 6, 7, 8, 15, 16 };

    for (int model = 0; model < 2; model++) {
        cobra_data *cobra = model ? cobra_init_cobra(0) : cobra_init_gamepad(0);
        assert(cobra);
        for (int button = 0; button < 12; button++) {
            joystick_state[0][0].button[button] = 1;
            assert(cobra_pad_data(cobra, 0) ==
                   ((model || button < 10) ? (1U << wire_bits[button]) : 0));
            joystick_state[0][0].button[button] = 0;
        }
        cobra_close(cobra);
    }
}

static uint32_t
read_pad(const cobra_pair_t *pair, int offset, int groups)
{
    uint32_t data = 0;

    for (int group = 0; group < groups; group++) {
        assert(pair->bits[offset++] == 1);
        for (int bit = 0; bit < COBRA_GROUP_DATA; bit++)
            data |= (uint32_t) pair->bits[offset++] << (group * COBRA_GROUP_DATA + bit);
    }

    return data;
}

int
main(void)
{
    check_buttons();

    cobra_data *cobra = cobra_init_cobra(1);
    cobra_pair_t *pair;
    joystick_state_t *host = &joystick_state[1][0];
    joystick_state_t *chained = &joystick_state[1][2];

    assert(cobra);
    pair = &cobra->pair[0];
    host->plat_joystick_nr = 1;
    host->axis[0] = -32767;
    host->button[COBRA_BUTTON_TR2] = 1;
    chained->plat_joystick_nr = 1;
    chained->creative_pad_model = CREATIVE_PAD_GAMEPAD_I;
    chained->axis[1] = -32767;
    chained->button[COBRA_BUTTON_C] = 1;
    chained->button[COBRA_BUTTON_TR2] = 1;

    cobra_build_frame(cobra, 0);
    assert(pair->length == COBRA_SYNC_BITS + 8 * 6);
    assert(read_pad(pair, 6, 5) == (COBRA_DATA_CHAIN | COBRA_DATA_LEFT | (1U << 16)));
    assert(read_pad(pair, 36, 3) == (COBRA_DATA_UP | (1U << 14)));

    chained->creative_pad_model = CREATIVE_PAD_COBRA;
    cobra_build_frame(cobra, 0);
    assert(pair->length == COBRA_SYNC_BITS + 10 * 6);
    assert(read_pad(pair, 36, 5) == (COBRA_DATA_UP | (1U << 14) | (1U << 16)));

    host->creative_pad_model = CREATIVE_PAD_GAMEPAD_I;
    cobra_build_frame(cobra, 0);
    assert(pair->length == COBRA_SYNC_BITS + 3 * 6);
    assert(read_pad(pair, 6, 3) == COBRA_DATA_LEFT);

    joystick_state[1][1].plat_joystick_nr = 1;
    joystick_state[1][3].plat_joystick_nr = 1;
    joystick_state[1][3].creative_pad_model = CREATIVE_PAD_GAMEPAD_I;
    joystick_state[1][3].button[COBRA_BUTTON_START] = 1;
    cobra_build_frame(cobra, 1);
    assert(cobra->pair[1].length == COBRA_SYNC_BITS + 8 * 6);
    assert(read_pad(&cobra->pair[1], 6, 5) == COBRA_DATA_CHAIN);
    assert(read_pad(&cobra->pair[1], 36, 3) == (1U << COBRA_DATA_BUTTON));

    joystick_state[1][1].creative_pad_model = CREATIVE_PAD_GAMEPAD_I;
    cobra_build_frame(cobra, 1);
    assert(cobra->pair[1].length == COBRA_SYNC_BITS + 3 * 6);
    cobra_close(cobra);

    cobra = cobra_init_gamepad(1);
    assert(cobra);
    host->creative_pad_model = CREATIVE_PAD_COBRA;
    cobra_build_frame(cobra, 0);
    assert(cobra->pair[0].length == COBRA_SYNC_BITS + 3 * 6);
    assert(read_pad(&cobra->pair[0], 6, 3) == COBRA_DATA_LEFT);
    cobra_close(cobra);
    return 0;
}
