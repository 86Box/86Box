/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Roland synthesizer MIDI backend using the headless 88emu
 *          CLAP plugin, which emulates the MT-32/CM-32L family, the
 *          Sound Canvas line and the JV/XV GM modules from their ROMs.
 *
 *          One plugin library exposes every model as its own CLAP
 *          plugin; the model option picks one. The plugin looks for
 *          its ROMs in the folder named by EMU88_ROM_PATH, which is
 *          set from the ROM folder option before the plugin loads.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifdef _WIN32
#    include <windows.h>
#endif
#define HAVE_STDARG_H

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/midi.h>
#include <86box/thread.h>
#include <86box/sound.h>
#include <86box/plat_unused.h>
#include <86box/mem.h>
#include <86box/path.h>
#include <86box/rom.h>
#include <86box/ui.h>

#include "clap/clap_host.h"
#include "clap/clap_event_list.h"

#define EMU88_ID_PREFIX    "com.theusualsuspects.88emuclapheadless."
#define EMU88_SAMPLE_RATE  48000 /* The plugin resamples each model's own rate. */
#define RENDER_RATE        100
#define BUFFER_SEGMENTS    10

extern void al_set_midi(int freq, int buf_size);

typedef struct emu88_model_t {
    const char *id; /* plugin ID after EMU88_ID_PREFIX */
    const char *name;
} emu88_model_t;

/* The config stores the index, so only append to this table. */
static const emu88_model_t emu88_models[] = {
    { "sc55",       "SC-55"                    },
    { "sc55mkii",   "SC-55mkII"                },
    { "sc55st",     "SC-55st"                  },
    { "scc1a",      "SCC-1A"                   },
    { "cm300scc1",  "CM-300 / SCC-1"           },
    { "scb55",      "SCB-55"                   },
    { "rlp3237",    "RLP-3237"                 },
    { "sc155",      "SC-155"                   },
    { "sc155mkii",  "SC-155mkII"               },
    { "sc88",       "SC-88"                    },
    { "sc88vl",     "SC-88VL"                  },
    { "xpgsg800",   "XPGS / G-800"             },
    { "sc88pro",    "SC-88Pro"                 },
    { "sk88pro",    "SK-88Pro"                 },
    { "vegspro",    "VE-GS Pro"                },
    { "sc880",      "SC-880"                   },
    { "sc8820",     "SC-8820"                  },
    { "sc8850",     "SC-8850"                  },
    { "mt321x",     "MT-32 1.x (experimental)" },
    { "mt322x",     "MT-32 2.x"                },
    { "cm32l",      "CM-32L"                   },
    { "cm32ln",     "CM-32LN (experimental)"   },
    { "cm32p",      "CM-32P"                   },
    { "cm64",       "CM-64"                    },
    { "proe",       "PRO-E"                    },
    { "mv30",       "MV-30 (experimental)"     },
    { "nu10b",      "JV-1080 (GM mode)"        },
    { "nu20b",      "JV-2080 (GM mode)"        },
    { "miig5",      "XV-3080 (GM mode)"        },
};

#define NUM_MODELS (sizeof(emu88_models) / sizeof(emu88_models[0]))

typedef struct emu88_t {
    clap_host_instance_t *clap_inst;
    clap_event_list_t     events;
    uint32_t              port_count;
    uint16_t              midi_port;

    float   *buf_left;
    float   *buf_right;
    int16_t *out_buffer_int16;
    int      buf_size; /* interleaved stereo int16, all segments, in bytes */
    float    vol_ctrl;

    thread_t *thread_h;
    event_t  *event;
    event_t  *start_event;
    mutex_t  *midi_mutex;
    int       on;
} emu88_t;

static emu88_t emu88dev;

/* Calls fn for every 88emu plugin found where the Sound Canvas backend
   looks: the CLAP standard folders, CLAP_PATH and the plugins folder of
   each ROM path. Stops and returns 1 when fn does. */
static int
emu88_scan(int (*fn)(const clap_plugin_info_t *info, void *priv), void *priv)
{
    clap_plugin_info_t *infos = NULL;
    int                 count = 0;
    char                temp[1024];
    int                 ret   = 0;

    clap_host_enumerate_plugins(NULL, &infos, &count);
    for (int i = 0; !ret && (i < count); i++)
        if (!strncmp(infos[i].id, EMU88_ID_PREFIX, strlen(EMU88_ID_PREFIX)))
            ret = fn(&infos[i], priv);
    free(infos);

    for (rom_path_t *rom_path = &rom_paths; !ret && (rom_path != NULL); rom_path = rom_path->next) {
        path_append_filename(temp, rom_path->path, "plugins");
        infos = NULL;
        count = 0;
        /* This also rescans the standard folders, which matched nothing. */
        clap_host_enumerate_plugins(temp, &infos, &count);
        for (int i = 0; !ret && (i < count); i++)
            if (!strncmp(infos[i].id, EMU88_ID_PREFIX, strlen(EMU88_ID_PREFIX)))
                ret = fn(&infos[i], priv);
        free(infos);
    }

    return ret;
}

static int
emu88_found(UNUSED(const clap_plugin_info_t *info), UNUSED(void *priv))
{
    return 1;
}

typedef struct emu88_find_t {
    const char *id;
    char        lib_path[1024];
} emu88_find_t;

static int
emu88_match(const clap_plugin_info_t *info, void *priv)
{
    emu88_find_t *find = (emu88_find_t *) priv;

    if (strcmp(info->id, find->id))
        return 0;

    snprintf(find->lib_path, sizeof(find->lib_path), "%s", info->library_path);
    return 1;
}

static void
emu88_set_rom_path(const char *path)
{
    if (!path || !path[0])
        return;

    /* The plugin carries its own C runtime, which copies the environment
       when the library loads, so this has to happen before that. */
#ifdef _WIN32
    wchar_t wpath[1024];

    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, sizeof(wpath) / sizeof(wpath[0])) > 0)
        SetEnvironmentVariableW(L"EMU88_ROM_PATH", wpath);
#else
    setenv("EMU88_ROM_PATH", path, 1);
#endif
}

void
emu88_poll(void)
{
    thread_set_event(emu88dev.event);
}

static void
emu88_thread(void *param)
{
    emu88_t *data           = (emu88_t *) param;
    int      buf_pos        = 0;
    int      seg_bytes      = data->buf_size / BUFFER_SEGMENTS;
    int      frames_per_seg = seg_bytes / (2 * (int) sizeof(int16_t));

    thread_set_event(data->start_event);

    while (data->on) {
        thread_wait_event(data->event, -1);
        thread_reset_event(data->event);

        memset(data->buf_left, 0, (size_t) frames_per_seg * sizeof(float));
        memset(data->buf_right, 0, (size_t) frames_per_seg * sizeof(float));

        thread_wait_mutex(data->midi_mutex);
        clap_host_process(data->clap_inst, data->buf_left, data->buf_right, frames_per_seg, &data->events);
        thread_release_mutex(data->midi_mutex);

        int16_t *buf = (int16_t *) ((uint8_t *) data->out_buffer_int16 + buf_pos);

        for (int i = 0; i < frames_per_seg; i++) {
            double l = data->buf_left[i] * 32767.0 * data->vol_ctrl;
            double r = data->buf_right[i] * 32767.0 * data->vol_ctrl;

            /* Apply sound card MIDI volume and filters */
            if (filter_midi != NULL) {
                filter_midi(0, &l, filter_midi_p);
                filter_midi(1, &r, filter_midi_p);
            }

            buf[i * 2 + 0] = (int16_t) ((l > 32767.0) ? 32767.0 : ((l < -32768.0) ? -32768.0 : l));
            buf[i * 2 + 1] = (int16_t) ((r > 32767.0) ? 32767.0 : ((r < -32768.0) ? -32768.0 : r));
        }

        buf_pos += seg_bytes;
        if (buf_pos >= data->buf_size) {
            givealbuffer_midi(data->out_buffer_int16, data->buf_size / (int) sizeof(int16_t));
            buf_pos = 0;
        }
    }
}

void
emu88_msg(uint8_t *msg)
{
    uint8_t len;

    /* Roland serial port select (F5 NN, 1-based: 1 = Port A, 2 = Port B, ...). */
    if (msg[0] == 0xf5) {
        if ((msg[1] >= 1) && (msg[1] <= emu88dev.port_count))
            emu88dev.midi_port = (uint16_t) (msg[1] - 1);
        return;
    }

    len = MIDI_evt_len[msg[0]];
    if (!len)
        return;

    thread_wait_mutex(emu88dev.midi_mutex);
    clap_event_list_add_midi(&emu88dev.events, msg, len, 0, emu88dev.midi_port);
    thread_release_mutex(emu88dev.midi_mutex);
}

void
emu88_sysex(uint8_t *buf, unsigned int len)
{
    thread_wait_mutex(emu88dev.midi_mutex);
    clap_event_list_add_sysex(&emu88dev.events, buf, len, 0, emu88dev.midi_port);
    thread_release_mutex(emu88dev.midi_mutex);
}

static int
emu88_available(void)
{
    return emu88_scan(emu88_found, NULL);
}

static void
emu88_error(const char *model, const char *detail)
{
    char msg[4608];

    snprintf(msg, sizeof(msg), "The 88emu %s could not be started.\n\n%s", model, detail);
    ui_msgbox_header(MBX_ERROR, "88emu", msg);
}

static void *
emu88_init(UNUSED(const device_t *info))
{
    emu88_t      *data  = &emu88dev;
    emu88_find_t  find  = { 0 };
    char          id[256];
    midi_device_t *dev;
    int           model = device_get_config_int("model");

    memset(data, 0, sizeof(emu88_t));

    if ((model < 0) || (model >= (int) NUM_MODELS))
        model = 0;

    snprintf(id, sizeof(id), "%s%s", EMU88_ID_PREFIX, emu88_models[model].id);
    find.id = id;
    if (!emu88_scan(emu88_match, &find)) {
        emu88_error(emu88_models[model].name, "This version of the 88emu plugin does not offer this model.");
        return NULL;
    }

    emu88_set_rom_path(device_get_config_string("rom_path"));

    data->clap_inst = clap_host_load_plugin(find.lib_path, id);
    if (!data->clap_inst || !clap_host_activate(data->clap_inst, EMU88_SAMPLE_RATE)) {
        const char *err = clap_host_last_error();

        emu88_error(emu88_models[model].name, err[0] ? err : "The plugin did not load or start. Check the log for details.");
        if (data->clap_inst) {
            clap_host_destroy(data->clap_inst);
            data->clap_inst = NULL;
        }
        return NULL;
    }

    data->port_count = clap_host_note_input_port_count(data->clap_inst);
    data->midi_port  = 0;
    data->vol_ctrl   = device_get_config_int("output_gain") / 100.0f;

    clap_event_list_init(&data->events);

    int frames_per_seg     = EMU88_SAMPLE_RATE / RENDER_RATE;
    data->buf_left         = (float *) calloc((size_t) frames_per_seg, sizeof(float));
    data->buf_right        = (float *) calloc((size_t) frames_per_seg, sizeof(float));
    data->buf_size         = frames_per_seg * 2 * (int) sizeof(int16_t) * BUFFER_SEGMENTS;
    data->out_buffer_int16 = (int16_t *) calloc(1, (size_t) data->buf_size);

    al_set_midi(EMU88_SAMPLE_RATE, data->buf_size);

    dev              = (midi_device_t *) calloc(1, sizeof(midi_device_t));
    dev->play_msg    = emu88_msg;
    dev->play_sysex  = emu88_sysex;
    dev->poll        = emu88_poll;
    /* The plugin runs the real firmware, which needs the SysEx spacing a
       real module does. */
    dev->pace_sysex  = 1;
    dev->port_select = 1;

    midi_out_init(dev);

    data->on          = 1;
    data->midi_mutex  = thread_create_mutex();
    data->start_event = thread_create_event();
    data->event       = thread_create_event();
    data->thread_h    = thread_create(emu88_thread, data);

    thread_wait_event(data->start_event, -1);
    thread_reset_event(data->start_event);

    return dev;
}

static void
emu88_close(void *priv)
{
    emu88_t *data = &emu88dev;

    if (!priv)
        return;

    data->on = 0;
    thread_set_event(data->event);
    thread_wait(data->thread_h);
    thread_destroy_event(data->event);
    thread_destroy_event(data->start_event);
    thread_close_mutex(data->midi_mutex);

    clap_host_destroy(data->clap_inst);
    clap_event_list_free(&data->events);

    free(data->buf_left);
    free(data->buf_right);
    free(data->out_buffer_int16);

    memset(data, 0, sizeof(emu88_t));
}

static const device_config_t emu88_config[] = {
    // clang-format off
    {
        .name           = "model",
        .description    = "Model",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "SC-55",                    .value =  0 },
            { .description = "SC-55mkII",                .value =  1 },
            { .description = "SC-55st",                  .value =  2 },
            { .description = "SCC-1A",                   .value =  3 },
            { .description = "CM-300 / SCC-1",           .value =  4 },
            { .description = "SCB-55",                   .value =  5 },
            { .description = "RLP-3237",                 .value =  6 },
            { .description = "SC-155",                   .value =  7 },
            { .description = "SC-155mkII",               .value =  8 },
            { .description = "SC-88",                    .value =  9 },
            { .description = "SC-88VL",                  .value = 10 },
            { .description = "XPGS / G-800",             .value = 11 },
            { .description = "SC-88Pro",                 .value = 12 },
            { .description = "SK-88Pro",                 .value = 13 },
            { .description = "VE-GS Pro",                .value = 14 },
            { .description = "SC-880",                   .value = 15 },
            { .description = "SC-8820",                  .value = 16 },
            { .description = "SC-8850",                  .value = 17 },
            { .description = "MT-32 1.x (experimental)", .value = 18 },
            { .description = "MT-32 2.x",                .value = 19 },
            { .description = "CM-32L",                   .value = 20 },
            { .description = "CM-32LN (experimental)",   .value = 21 },
            { .description = "CM-32P",                   .value = 22 },
            { .description = "CM-64",                    .value = 23 },
            { .description = "PRO-E",                    .value = 24 },
            { .description = "MV-30 (experimental)",     .value = 25 },
            { .description = "JV-1080 (GM mode)",        .value = 26 },
            { .description = "JV-2080 (GM mode)",        .value = 27 },
            { .description = "XV-3080 (GM mode)",        .value = 28 },
            { .description = ""                                      }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "rom_path",
        .description    = "ROM folder",
        .type           = CONFIG_DIRNAME,
        .default_string = "",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "output_gain",
        .description    = "Output Gain",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 100,
        .file_filter    = NULL,
        .spinner        = {
            .min =   0,
            .max = 400
        },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t emu88_device = {
    .name          = "Roland synthesizers (88emu CLAP)",
    .internal_name = "88emu",
    .flags         = 0,
    .local         = 0,
    .init          = emu88_init,
    .close         = emu88_close,
    .reset         = NULL,
    .available     = emu88_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = emu88_config
};
