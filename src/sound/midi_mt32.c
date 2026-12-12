#include <math.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/midi.h>
#include <86box/midi_lcd.h>
#include <86box/plat.h>
#include <86box/thread.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/ui.h>
#include <mt32emu/c_interface/c_interface.h>

#define MT32_OLD_CTRL_ROM "roms/sound/mt32/MT32_CONTROL.ROM"
#define MT32_OLD_PCM_ROM  "roms/sound/mt32/MT32_PCM.ROM"
#define MT32_NEW_CTRL_ROM "roms/sound/mt32_new/MT32_CONTROL.ROM"
#define MT32_NEW_PCM_ROM  "roms/sound/mt32_new/MT32_PCM.ROM"
#define CM32L_CTRL_ROM    "roms/sound/cm32l/CM32L_CONTROL.ROM"
#define CM32L_PCM_ROM     "roms/sound/cm32l/CM32L_PCM.ROM"
#define CM32LN_CTRL_ROM   "roms/sound/cm32ln/CM32LN_CONTROL.ROM"
#define CM32LN_PCM_ROM    "roms/sound/cm32ln/CM32LN_PCM.ROM"

extern void al_set_midi(int freq, int buf_size);

static mt32emu_report_handler_version get_mt32_report_handler_version(mt32emu_report_handler_i i);
static void                           display_mt32_message(void *instance_data, const char *message);
static void                           mt32_lcd_updated(void *instance_data);
static void                           mt32_led_updated(void *instance_data, mt32emu_boolean led_state);

static const mt32emu_report_handler_i_v1 handler_mt32_v1 = {
    /** Returns the actual interface version ID */
    get_mt32_report_handler_version, // mt32emu_report_handler_version (*getVersionID)(mt32emu_report_handler_i i);

    /** Callback for debug messages, in vprintf() format */
    NULL, // void (*printDebug)(void *instance_data, const char *fmt, va_list list);
    /** Callbacks for reporting errors */
    NULL, // void (*onErrorControlROM)(void *instance_data);
    NULL, // void (*onErrorPCMROM)(void *instance_data);
    /** Callback for reporting about displaying a new custom message on LCD */
    display_mt32_message, // void (*showLCDMessage)(void *instance_data, const char *message);
    /** Callback for reporting actual processing of a MIDI message */
    NULL, // void (*onMIDIMessagePlayed)(void *instance_data);
    /**
     * Callback for reporting an overflow of the input MIDI queue.
     * Returns MT32EMU_BOOL_TRUE if a recovery action was taken
     * and yet another attempt to enqueue the MIDI event is desired.
     */
    NULL, // mt32emu_boolean (*onMIDIQueueOverflow)(void *instance_data);
    /**
     * Callback invoked when a System Realtime MIDI message is detected in functions
     * mt32emu_parse_stream and mt32emu_play_short_message and the likes.
     */
    NULL, // void (*onMIDISystemRealtime)(void *instance_data, mt32emu_bit8u system_realtime);
    /** Callbacks for reporting system events */
    NULL, // void (*onDeviceReset)(void *instance_data);
    NULL, // void (*onDeviceReconfig)(void *instance_data);
    /** Callbacks for reporting changes of reverb settings */
    NULL, // void (*onNewReverbMode)(void *instance_data, mt32emu_bit8u mode);
    NULL, // void (*onNewReverbTime)(void *instance_data, mt32emu_bit8u time);
    NULL, // void (*onNewReverbLevel)(void *instance_data, mt32emu_bit8u level);
    /** Callbacks for reporting various information */
    NULL, // void (*onPolyStateChanged)(void *instance_data, mt32emu_bit8u part_num);
    NULL, // void (*onProgramChanged)(void *instance_data, mt32emu_bit8u part_num, const char *sound_group_name, const char *patch_name);
    /** Callback for reporting a change of the emulated LCD state */
    mt32_lcd_updated, // void (*onLCDStateUpdated)(void *instance_data);
    /** Callback for reporting a change of the MIDI MESSAGE LED */
    mt32_led_updated, // void (*onMidiMessageLEDStateUpdated)(void *instance_data, mt32emu_boolean led_state);
};

/** Alternate report handler for Roland CM-32L/CM-32LN */
static const mt32emu_report_handler_i_v1 handler_cm32l_v1 = {
    /** Returns the actual interface version ID */
    get_mt32_report_handler_version, // mt32emu_report_handler_version (*getVersionID)(mt32emu_report_handler_i i);

    /** Callback for debug messages, in vprintf() format */
    NULL, // void (*printDebug)(void *instance_data, const char *fmt, va_list list);
    /** Callbacks for reporting errors */
    NULL, // void (*onErrorControlROM)(void *instance_data);
    NULL, // void (*onErrorPCMROM)(void *instance_data);
    /** Callback for reporting about displaying a new custom message on LCD */
    NULL, // void (*showLCDMessage)(void *instance_data, const char *message);
    /** Callback for reporting actual processing of a MIDI message */
    NULL, // void (*onMIDIMessagePlayed)(void *instance_data);
    /**
     * Callback for reporting an overflow of the input MIDI queue.
     * Returns MT32EMU_BOOL_TRUE if a recovery action was taken
     * and yet another attempt to enqueue the MIDI event is desired.
     */
    NULL, // mt32emu_boolean (*onMIDIQueueOverflow)(void *instance_data);
    /**
     * Callback invoked when a System Realtime MIDI message is detected in functions
     * mt32emu_parse_stream and mt32emu_play_short_message and the likes.
     */
    NULL, // void (*onMIDISystemRealtime)(void *instance_data, mt32emu_bit8u system_realtime);
    /** Callbacks for reporting system events */
    NULL, // void (*onDeviceReset)(void *instance_data);
    NULL, // void (*onDeviceReconfig)(void *instance_data);
    /** Callbacks for reporting changes of reverb settings */
    NULL, // void (*onNewReverbMode)(void *instance_data, mt32emu_bit8u mode);
    NULL, // void (*onNewReverbTime)(void *instance_data, mt32emu_bit8u time);
    NULL, // void (*onNewReverbLevel)(void *instance_data, mt32emu_bit8u level);
    /** Callbacks for reporting various information */
    NULL, // void (*onPolyStateChanged)(void *instance_data, mt32emu_bit8u part_num);
    NULL, // void (*onProgramChanged)(void *instance_data, mt32emu_bit8u part_num, const char *sound_group_name, const char *patch_name);
    /** Callback for reporting a change of the emulated LCD state */
    mt32_lcd_updated, // void (*onLCDStateUpdated)(void *instance_data);
    /** Callback for reporting a change of the MIDI MESSAGE LED */
    mt32_led_updated, // void (*onMidiMessageLEDStateUpdated)(void *instance_data, mt32emu_boolean led_state);
};

static const mt32emu_report_handler_i handler_mt32  = { .v1 = &handler_mt32_v1 };
static const mt32emu_report_handler_i handler_cm32l = { .v1 = &handler_cm32l_v1 };

static mt32emu_context context         = NULL;
static int             roms_present[4] = { -1, -1, -1, -1 };

mt32emu_return_code
mt32_check(UNUSED(const char *func), mt32emu_return_code ret, mt32emu_return_code expected)
{
    if (ret != expected) {
        return 0;
    }
    return 1;
}

int
mt32_old_available(void)
{
    if (roms_present[0] < 0)
        roms_present[0] = (rom_present(MT32_OLD_CTRL_ROM) && rom_present(MT32_OLD_PCM_ROM));
    return roms_present[0];
}

int
mt32_new_available(void)
{
    if (roms_present[1] < 0)
        roms_present[1] = (rom_present(MT32_NEW_CTRL_ROM) && rom_present(MT32_NEW_PCM_ROM));
    return roms_present[1];
}

int
cm32l_available(void)
{
    if (roms_present[2] < 0)
        roms_present[2] = (rom_present(CM32L_CTRL_ROM) && rom_present(CM32L_PCM_ROM));
    return roms_present[2];
}

int
cm32ln_available(void)
{
    if (roms_present[3] < 0)
        roms_present[3] = (rom_present(CM32LN_CTRL_ROM) && rom_present(CM32LN_PCM_ROM));
    return roms_present[3];
}

static thread_t   *thread_h    = NULL;
static event_t    *event       = NULL;
static event_t    *start_event = NULL;
static atomic_int  mt32_on;
static atomic_uint render_requests;

/* Only the emulation thread advances the MIDI clock. */
static uint128_t poll_time;
static uint32_t  poll_sample;

#define RENDER_RATE     100
#define BUFFER_SEGMENTS 2 /* Two 10 ms renders per block, like the main audio stream. */

static uint32_t samplerate   = 44100;
static int      buf_size     = 0;
static int16_t *buffer_int16 = NULL;

static mt32emu_report_handler_version
get_mt32_report_handler_version(UNUSED(mt32emu_report_handler_i i))
{
    return MT32EMU_REPORT_HANDLER_VERSION_1;
}

static void
display_mt32_message(UNUSED(void *instance_data), const char *message)
{
    int   sz     = 0;
    char *ui_msg = NULL;

    sz     = snprintf(NULL, 0, "MT-32: %s", message);
    ui_msg = calloc(sz + 1, 1);
    if (ui_msg) {
        snprintf(ui_msg, sz + 1, "MT-32: %s", message);
        ui_sb_mt32lcd(ui_msg);
        free(ui_msg);
    }
}

/* Called from the render thread. munt calls it again only after the state was
   read, so read it here every time. */
static void
mt32_lcd_updated(UNUSED(void *instance_data))
{
    char text[21] = { 0 };
    int  led;

    led = mt32emu_get_display_state(context, text, MT32EMU_BOOL_FALSE);
    midi_lcd_set_mt32(text, led);
}

static void
mt32_led_updated(UNUSED(void *instance_data), mt32emu_boolean led_state)
{
    midi_lcd_set_mt32(NULL, led_state);
}

void
mt32_stream_int16(int16_t *stream, int len)
{
    if (context)
        mt32emu_render_bit16s(context, stream, len);
}

/* Munt timestamps are in internal 32 kHz samples. Events generated between
   polls belong to the next unrendered segment, even if the worker is late. */
static uint32_t
mt32_timestamp(void)
{
    const int128_t elapsed = (int128_t) (timer_get_now_u64() - poll_time);
    const uint64_t period  = TIMER_USEC * (1000000 / RENDER_RATE);

    if (elapsed <= 0 || !period)
        return poll_sample;
    if (elapsed >= period)
        return poll_sample + MT32EMU_SAMPLE_RATE / RENDER_RATE;
    return poll_sample + (uint32_t) (elapsed * (MT32EMU_SAMPLE_RATE / RENDER_RATE) / period);
}

void
mt32_poll(void)
{
    poll_time = timer_get_now_u64();
    poll_sample += MT32EMU_SAMPLE_RATE / RENDER_RATE;
    atomic_fetch_add(&render_requests, 1);
    thread_set_event(event);
}

static void
mt32_thread(UNUSED(void *param))
{
    int          buf_pos  = 0;
    int          bsize    = buf_size / BUFFER_SEGMENTS;
    unsigned int rendered = 0;
    int16_t     *buf16;

    thread_set_event(start_event);

    while (mt32_on) {
        /* Repeated wakeups can coalesce. Render once per poll so that the
           audio clock cannot fall behind the timestamps permanently. */
        if (rendered == atomic_load(&render_requests)) {
            thread_wait_event(event, -1);
            thread_reset_event(event);
            continue;
        }
        rendered++;

        buf16 = (int16_t *) ((uint8_t *) buffer_int16 + buf_pos);
        memset(buf16, 0, bsize);
        mt32_stream_int16(buf16, bsize / (2 * sizeof(int16_t)));

        /* Apply sound card MIDI volume and filters */
        if (filter_midi != NULL) {
            for (int i = 0; i < (bsize / sizeof(int16_t)); i += 2) {
                double dl = (double) buf16[i];
                double dr = (double) buf16[i + 1];
                filter_midi(0, &dl, filter_midi_p);
                filter_midi(1, &dr, filter_midi_p);
                buf16[i] = (int16_t) round(dl);
                buf16[i + 1] = (int16_t) round(dr);
            }
        }

        buf_pos += bsize;

        if (buf_pos >= buf_size) {
            givealbuffer_midi(buffer_int16, buf_size / sizeof(int16_t));
            buf_pos = 0;
        }
    }
}

void
mt32_msg(uint8_t *val)
{
    if (context) {
        uint32_t msg = val[0] | (val[1] << 8) | (val[2] << 16);
        mt32_check("mt32emu_play_msg_at", mt32emu_play_msg_at(context, msg, mt32_timestamp()), MT32EMU_RC_OK);
    }
}

void
mt32_sysex(uint8_t *data, unsigned int len)
{
    if (context)
        mt32_check("mt32emu_play_sysex_at", mt32emu_play_sysex_at(context, data, len, mt32_timestamp()), MT32EMU_RC_OK);
}

void *
mt32emu_init(char *control_rom, char *pcm_rom)
{
    midi_device_t *dev;
    char           fn[512];

    context = mt32emu_create_context(strstr(control_rom, "MT32_CONTROL.ROM") ? handler_mt32 : handler_cm32l, NULL);

    if (!rom_getfile(control_rom, fn, 512))
        return 0;
    if (!mt32_check("mt32emu_add_rom_file", mt32emu_add_rom_file(context, fn), MT32EMU_RC_ADDED_CONTROL_ROM))
        return 0;
    if (!rom_getfile(pcm_rom, fn, 512))
        return 0;
    if (!mt32_check("mt32emu_add_rom_file", mt32emu_add_rom_file(context, fn), MT32EMU_RC_ADDED_PCM_ROM))
        return 0;

    if (!mt32_check("mt32emu_open_synth", mt32emu_open_synth(context), MT32EMU_RC_OK))
        return 0;

    /* Keep the timing of the guest's MIDI events. Serialising a burst of
       controllers again in Munt can push a short note up against its Note Off. */
    mt32emu_set_midi_delay_mode(context, device_get_config_int("midi_delay")
                                             ? MT32EMU_MDM_DELAY_SHORT_MESSAGES_ONLY
                                             : MT32EMU_MDM_IMMEDIATE);

    /* The CM-32L and CM-32LN have no LCD, but munt emulates one for them as
       well, so show it for every model. */
    midi_lcd_set_type(MIDI_LCD_MT32);
    mt32_lcd_updated(NULL);

    samplerate = mt32emu_get_actual_stereo_output_samplerate(context);
    buf_size     = (samplerate / RENDER_RATE) * 2 * BUFFER_SEGMENTS * sizeof(int16_t);
    buffer_int16 = calloc(1, buf_size);

    mt32emu_set_output_gain(context, device_get_config_int("output_gain") / 100.0f);
    mt32emu_set_reverb_enabled(context, device_get_config_int("reverb"));
    mt32emu_set_reverb_output_gain(context, device_get_config_int("reverb_output_gain") / 100.0f);
    mt32emu_set_reversed_stereo_enabled(context, device_get_config_int("reversed_stereo"));
    mt32emu_set_nice_amp_ramp_enabled(context, device_get_config_int("nice_ramp"));

    /* The backend takes interleaved samples, as does givealbuffer_midi(). */
    al_set_midi(samplerate, buf_size / sizeof(int16_t));

    dev = calloc(1, sizeof(midi_device_t));

    dev->play_msg   = mt32_msg;
    dev->play_sysex = mt32_sysex;
    dev->poll       = mt32_poll;

    poll_time   = timer_get_now_u64();
    poll_sample = 0;
    atomic_store(&render_requests, 0);
    midi_out_init(dev);

    mt32_on = 1;

    start_event = thread_create_event();

    event    = thread_create_event();
    thread_h = thread_create(mt32_thread, 0);

    thread_wait_event(start_event, -1);
    thread_reset_event(start_event);

    return dev;
}

void *
mt32_old_init(UNUSED(const device_t *info))
{
    return mt32emu_init(MT32_OLD_CTRL_ROM, MT32_OLD_PCM_ROM);
}

void *
mt32_new_init(UNUSED(const device_t *info))
{
    return mt32emu_init(MT32_NEW_CTRL_ROM, MT32_NEW_PCM_ROM);
}

void *
cm32l_init(UNUSED(const device_t *info))
{
    return mt32emu_init(CM32L_CTRL_ROM, CM32L_PCM_ROM);
}

void *
cm32ln_init(UNUSED(const device_t *info))
{
    return mt32emu_init(CM32LN_CTRL_ROM, CM32LN_PCM_ROM);
}

void
mt32_close(void *priv)
{
    if (!priv)
        return;

    mt32_on = 0;
    thread_set_event(event);
    thread_wait(thread_h);
    thread_destroy_event(event);
    thread_destroy_event(start_event);

    event       = NULL;
    start_event = NULL;
    thread_h    = NULL;

    if (context) {
        mt32emu_close_synth(context);
        mt32emu_free_context(context);
    }
    context = NULL;

    midi_lcd_set_type(MIDI_LCD_NONE);
    ui_sb_mt32lcd("");

    if (buffer_int16)
        free(buffer_int16);
    buffer_int16 = NULL;
}

static const device_config_t mt32_config[] = {
  // clang-format off
    {
        .name           = "output_gain",
        .description    = "Output Gain",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 100,
        .file_filter    = NULL,
        .spinner        = {
            .min =   0,
            .max = 100
        },
        .selection      = { { 0 } }
    },
    {
        .name           = "reverb",
        .description    = "Reverb",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } }
    },
    {
        .name           = "reverb_output_gain",
        .description    = "Reverb Output Gain",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 100,
        .file_filter    = NULL,
        .spinner        = {
            .min = 0,
            .max = 100
        },
        .selection      = { { 0 } }
    },
    {
        .name           = "reversed_stereo",
        .description    = "Reversed stereo",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } }
    },
    {
        .name           = "nice_ramp",
        .description    = "Nice ramp",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } }
    },
    {
        .name           = "midi_delay",
        .description    = "Emulate MIDI cable delay",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t mt32_old_device = {
    .name          = "Roland MT-32 Emulation",
    .internal_name = "mt32",
    .flags         = 0,
    .local         = 0,
    .init          = mt32_old_init,
    .close         = mt32_close,
    .reset         = NULL,
    .available     = mt32_old_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = mt32_config
};

const device_t mt32_new_device = {
    .name          = "Roland MT-32 (New) Emulation",
    .internal_name = "mt32_new",
    .flags         = 0,
    .local         = 0,
    .init          = mt32_new_init,
    .close         = mt32_close,
    .reset         = NULL,
    .available     = mt32_new_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = mt32_config
};

const device_t cm32l_device = {
    .name          = "Roland CM-32L Emulation",
    .internal_name = "cm32l",
    .flags         = 0,
    .local         = 0,
    .init          = cm32l_init,
    .close         = mt32_close,
    .reset         = NULL,
    .available     = cm32l_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = mt32_config
};

const device_t cm32ln_device = {
    .name          = "Roland CM-32LN Emulation",
    .internal_name = "cm32ln",
    .flags         = 0,
    .local         = 0,
    .init          = cm32ln_init,
    .close         = mt32_close,
    .reset         = NULL,
    .available     = cm32ln_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = mt32_config
};
