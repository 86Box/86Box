/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Configuration file handler.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *          Overdoze,
 *          David Hrdlička, <hrdlickadavid@outlook.com>
 *          Jasmine Iwanek, <jriwanek@gmail.com>
 *          Marcos Alves
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2017-2019 Fred N. van Kempen.
 *          Copyright 2018-2019 David Hrdlička.
 *          Copyright 2021      Andreas J. Reichel.
 *          Copyright 2021-2026 Jasmine Iwanek.
 *          Copyright 2026      Marcos Alves.
 *
 * NOTE:    Forcing config files to be in Unicode encoding breaks
 *          it on Windows XP, and possibly also Vista. Use the
 *          -DANSI_CFG for use on these systems.
 */

#ifdef _WIN32
#    include <ws2tcpip.h>
#else
#    include <arpa/inet.h>
#endif
#if defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#    include <sys/types.h>
#    include <sys/socket.h>
#endif
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#ifdef PHYSICAL_STORAGE
#    include <86box/storage_physics.h>
#    include "storage/physical/physical_storage.h" /* before cpu.h defines cycles */
#endif
#include "cpu.h"
#include "pentium_stepping.h"
#include <86box/device.h>
#include <86box/ec1834.h>
#include <86box/timer.h>
#include <86box/cassette.h>
#include <86box/cartridge.h>
#include <86box/nvr.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/mcamem.h>
#include <86box/isamem.h>
#include <86box/isarom.h>
#include <86box/isartc.h>
#include <86box/pcmcia.h>
#include <86box/lpt.h>
#include <86box/serial.h>
#include <86box/hdd.h>
#include <86box/hdd_audio.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/fdd.h>
#include <86box/media.h>
#include <86box/fdd_tape.h>
#include <86box/fdd_audio.h>
#include <86box/fdc_ext.h>
#include <86box/gameport.h>
#include <86box/keyboard.h>
#include <86box/machine.h>
#include <86box/weitek.h>
#include <86box/mouse.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/fat_image.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/scsi.h>
#include <86box/scsi_aic7xxx.h>
#include <86box/scsi_device.h>
#include <86box/cdrom.h>
#include <86box/cdrom_interface.h>
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
#include <86box/sound.h>
#include <86box/snd_speaker.h>
#include "sound/snd_outputs.h"
#include <86box/midi.h>
#include <86box/snd_mpu401.h>
#include <86box/video.h>
#include <86box/vid_video_input.h>
#include <86box/fm_radio.h>
#include <86box/tv_station.h>
#include <86box/input_routing.h>
#include <86box/vid_capture.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/plat_dir.h>
#include <86box/ui.h>
#include <86box/snd_opl.h>
#include <86box/version.h>
#include <86box/plat_floppy_ioctl.h>
#include <86box/vfio.h>

#ifndef USE_SDL_UI
/* Deliberate to not make the 86box.h header kitchen-sink. */
#include <86box/qt_glsl.h>
extern char gl3_shader_file[MAX_USER_SHADERS][512];
extern char vk_shader_file[20][512];
#endif

static int      cx;
static int      cy;
static int      cw;
static int      ch;
static ini_t    config;
static ini_t    global;
static mutex_t *config_mutex = NULL;

#ifdef ENABLE_CONFIG_LOG
int config_do_log = ENABLE_CONFIG_LOG;

static void
config_log(const char *fmt, ...)
{
    va_list ap;

    if (config_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define config_log(fmt, ...)
#endif

int new_loaded = 0;
int kb_loaded  = 0;

/* Returns the section to load a setting moved out of the "Emulator" section
   from: the old section is only used when the new one does not have it. */
static ini_section_t
moved_setting_section(ini_section_t cat, const char *name)
{
    if (ini_has_entry(cat, name))
        return cat;

    return ini_find_section(global, "Emulator");
}

int expansion_mode = 0;
int expansion_labels = 1;

/* Load global configuration */
static void
load_global_general(void)
{
    ini_section_t cat = ini_find_section(global, "General");
    new_loaded |= (cat != NULL);

    char         *p;

    p = ini_section_get_string(moved_setting_section(cat, "language"), "language", NULL);
    if (p != NULL)
        lang_id = plat_language_code(p);
    else
        lang_id = plat_language_code(DEFAULT_LANGUAGE);

    color_scheme = ini_section_get_int(moved_setting_section(cat, "color_scheme"), "color_scheme", 0);

    expansion_labels = !!ini_section_get_int(cat, "expansion_labels", 1);
    expansion_mode = ini_section_get_int(cat, "expansion_mode", 0);
    if (expansion_mode < 0 || expansion_mode > 2)
        expansion_mode = 0;

    p = ini_section_get_string(cat, "ui_style", NULL);
    if (p != NULL)
        snprintf(ui_style, sizeof(ui_style), "%s", p);
    else
        ui_style[0] = '\0';
}

static void
load_ffmpeg_path(ini_section_t emulator)
{
    const char *path = ini_section_get_string(emulator, "video_input_ffmpeg", "");

    /* The INI reader skips empty values. A quoted empty string records an
       explicit return to PATH discovery and prevents reimport from other VMs. */
    snprintf(video_input_ffmpeg, sizeof(video_input_ffmpeg), "%s", strcmp(path, "\"\"") == 0 ? "" : path);
}

static void
load_global_emulator(void)
{
    ini_section_t cat = ini_find_section(global, "Emulator");
    new_loaded |= (cat != NULL);

    char         *p;

    open_dir_usr_path = ini_section_get_int(cat, "open_dir_usr_path", 0);

    do_auto_pause        = ini_section_get_int(cat, "do_auto_pause", 0);
    do_auto_dialog_pause = ini_section_get_int(cat, "do_auto_dialog_pause", 0);

    confirm_reset = ini_section_get_int(cat, "confirm_reset", 1);
    confirm_exit  = ini_section_get_int(cat, "confirm_exit", 1);
    confirm_save  = ini_section_get_int(cat, "confirm_save", 1);

    vmm_disabled = ini_section_get_int(cat, "vmm_disabled", 0);

    chd_precache_level = ini_section_get_int(cat, "chd_precache_level", 0);
    load_ffmpeg_path(cat);

    p = ini_section_get_string(cat, "vmm_path", NULL);
    if (p != NULL) {
        /* Convert relative paths to absolute in portable mode */
        if (portable_mode && !path_abs(p)) {
            path_append_filename(vmm_path_cfg, exe_path, p);
            path_normalize(vmm_path_cfg);
        } else {
            strncpy(vmm_path_cfg, p, sizeof(vmm_path_cfg) - 1);
        }
    } else {
        plat_get_vmm_dir(vmm_path_cfg, sizeof(vmm_path_cfg));
    }
}

static void
load_global_sound(void)
{
    ini_section_t cat = ini_find_section(global, "Sound");
    char         *p;

    p = ini_section_get_string(cat, "sound_backend", "");
    if (p[0] == '\0')
        sound_backend_current = sound_backend_get_default();
    else
        sound_backend_current = sound_backend_get_from_internal_name(p);

    p = ini_section_get_string(cat, "sound_output_device", "");
    strncpy(sound_output_device, p, sizeof(sound_output_device) - 1);
    sound_output_device[sizeof(sound_output_device) - 1] = '\0';

    p = ini_section_get_string(cat, "sound_resampler", "");
    strncpy(sound_resampler, p, sizeof(sound_resampler) - 1);
    sound_resampler[sizeof(sound_resampler) - 1] = '\0';
}

static void
load_global_input(void)
{
    ini_section_t cat = ini_find_section(global, "Input");
    new_loaded |= (cat != NULL);

    inhibit_multimedia_keys = ini_section_get_int(cat, "inhibit_multimedia_keys", 0);

    mouse_sensitivity = ini_section_get_double(cat, "mouse_sensitivity", 1.0);
    if (mouse_sensitivity < 0.1)
        mouse_sensitivity = 0.1;
    else if (mouse_sensitivity > 2.0)
        mouse_sensitivity = 2.0;
}

/* Load "Keybinds" section. */
static void
load_global_keybinds(void)
{
    ini_section_t cat = ini_find_section(global, "Keybinds");
    kb_loaded |= (cat != NULL);
    char         *p;
    char          temp[512];
    memset(temp, 0, sizeof(temp));

    /* Now load values from config */
    for (int x = 0; x < NUM_ACCELS; x++) {
        p = ini_section_get_string(cat, acc_keys[x].name, "default");
        /* Check if the binding was marked as cleared */
        if (strcmp(p, "none") == 0)
            acc_keys[x].seq[0] = '\0';
        /* If there's no binding in the file, use the default one: the file may
           be reloaded after another instance reset the binding. */
        else if (strcmp(p, "default") == 0) {
            strncpy(acc_keys[x].seq, def_acc_keys[x].seq, sizeof(acc_keys[x].seq) - 1);
            acc_keys[x].seq[sizeof(acc_keys[x].seq) - 1] = '\0';
        } else {
            /*
               It would be ideal to validate whether the user entered a
               valid combo at this point, but the Qt method for testing that is
               not available from C. Fortunately, if you feed Qt an invalid
               keysequence string it just assigns nothing, so this won't blow up.
               However, to improve the user experience, we should validate keys
               and erase any bad combos from config on mainwindow load.
             */
            strncpy(acc_keys[x].seq, p, sizeof(acc_keys[x].seq) - 1);
            acc_keys[x].seq[sizeof(acc_keys[x].seq) - 1] = '\0';
        }
    }
}

static void
load_global_manager(void)
{
    ini_section_t cat = ini_find_section(global, "Manager");
    new_loaded |= (cat != NULL);

    vmm_discord_presence = ini_section_get_int(cat, "discord_presence", 0);
    if ((vmm_discord_presence < 0) || (vmm_discord_presence > 3))
        vmm_discord_presence = 0;

    vmm_update_check    = ini_section_get_int(cat, "update_check", 1);
    vmm_regex_search    = ini_section_get_int(cat, "regex_search", 0);
    vmm_window_remember = ini_section_get_int(cat, "window_remember", 0);
    vmm_delete_to_trash = ini_section_get_int(cat, "delete_to_trash", 0);
}

static void
load_global_legacy(void)
{
    ini_section_t cat = ini_find_section(global, "");

    char         *p;

    p = ini_section_get_string(cat, "language", NULL);
    if (p != NULL)
        lang_id = plat_language_code(p);
    else
        lang_id = plat_language_code(DEFAULT_LANGUAGE);

    open_dir_usr_path = ini_section_get_int(cat, "open_dir_usr_path", 0);

    confirm_reset = ini_section_get_int(cat, "confirm_reset", 1);
    confirm_exit  = ini_section_get_int(cat, "confirm_exit", 1);
    confirm_save  = ini_section_get_int(cat, "confirm_save", 1);
    color_scheme  = ini_section_get_int(cat, "color_scheme", 0);

    inhibit_multimedia_keys = ini_section_get_int(cat, "inhibit_multimedia_keys", 0);

    mouse_sensitivity = ini_section_get_double(cat, "mouse_sensitivity", 1.0);
    if (mouse_sensitivity < 0.1)
        mouse_sensitivity = 0.1;
    else if (mouse_sensitivity > 2.0)
        mouse_sensitivity = 2.0;

    vmm_disabled = ini_section_get_int(cat, "vmm_disabled", 0);

    p = ini_section_get_string(cat, "vmm_path", NULL);
    if (p != NULL) {
        /* Convert relative paths to absolute in portable mode */
        if (portable_mode && !path_abs(p)) {
            path_append_filename(vmm_path_cfg, exe_path, p);
            path_normalize(vmm_path_cfg);
        } else {
            strncpy(vmm_path_cfg, p, sizeof(vmm_path_cfg) - 1);
        }
    } else {
        plat_get_vmm_dir(vmm_path_cfg, sizeof(vmm_path_cfg));
    }
}

static void
load_global(void)
{
    new_loaded = 0;
    kb_loaded  = 0;

    load_global_general();
    load_global_emulator();
    load_global_input();
    load_global_sound();

    load_global_keybinds();            /* Load shortcut keybinds */

    load_global_manager();

    if (!new_loaded)
        load_global_legacy();
}

/* Load scan code mappings. */
static void
load_scan_code_mappings(void)
{
    ini_section_t cat = ini_find_section(config, "Scan code mappings");
    char          temp[512];

    for (int c = 0; c < 768; c++) {
        sprintf(temp, "%03X", c);

        int mapping = ini_section_get_hex12(cat, temp, c);

        if (mapping == c)
            ini_section_delete_var(cat, temp);
        else
            scancode_config_map[c] = mapping;
    }
}

/* Load "General" section. */
static void
load_general(void)
{
    ini_section_t cat = ini_find_section(config, "General");
    char          temp[512];
    char         *p;

    vid_resize = ini_section_get_int(cat, "vid_resize", 0);
    if (vid_resize & ~3)
        vid_resize &= 3;

    memset(temp, '\0', sizeof(temp));
    p       = ini_section_get_string(cat, "vid_renderer", "default");
    vid_api = plat_vidapi(p);
    if (!strcmp(p, "default"))
        ini_section_delete_var(cat, "vid_api");

    video_fullscreen_scale = ini_section_get_int(cat, "video_fullscreen_scale", 1);

    video_filter_method = ini_section_get_int(cat, "video_filter_method", 1);

    force_43 = !!ini_section_get_int(cat, "force_43", 0);
    force_device_aspect = !force_43 && !!ini_section_get_int(cat, "force_device_aspect", 0);
    scale    = ini_section_get_int(cat, "scale", 1);
    if (scale > 9)
        scale = 9;
    dpi_scale = ini_section_get_int(cat, "dpi_scale", 1);

    enable_overscan  = !!ini_section_get_int(cat, "enable_overscan", 0);
    vid_cga_contrast = !!ini_section_get_int(cat, "vid_cga_contrast", 0);
    disable_doubling = !!ini_section_get_int(cat, "disable_doubling", 0);
    video_grayscale  = ini_section_get_int(cat, "video_grayscale", 0);
    video_graytype   = ini_section_get_int(cat, "video_graytype", 0);

    /* No longer configurable: always the default 1 ms frames. */
    force_10ms = 0;

    rctrl_is_lalt = ini_section_get_int(cat, "rctrl_is_lalt", 0);
    update_icons  = ini_section_get_int(cat, "update_icons", 1);
    usb_activity  = !!ini_section_get_int(cat, "usb_activity", 1);

    start_in_fullscreen |= ini_section_get_int(cat, "start_in_fullscreen", 0);

    window_remember = ini_section_get_int(cat, "window_remember", 0);

    if (!window_remember && !(vid_resize & 2))
        window_w = window_h = window_x = window_y = 0;

    if (vid_resize & 2) {
        p = ini_section_get_string(cat, "window_fixed_res", NULL);
        if (p == NULL)
            p = "120x120";
        sscanf(p, "%ix%i", &fixed_size_x, &fixed_size_y);
        if (fixed_size_x < 120)
            fixed_size_x = 120;
        if (fixed_size_x > 2048)
            fixed_size_x = 2048;
        if (fixed_size_y < 120)
            fixed_size_y = 120;
        if (fixed_size_y > 2048)
            fixed_size_y = 2048;
    } else {
        ini_section_delete_var(cat, "window_fixed_res");

        fixed_size_x = fixed_size_y = 120;
    }

    sound_gain = ini_section_get_int(cat, "sound_gain", 0);

    kbd_req_capture = ini_section_get_int(cat, "kbd_req_capture", 0);
    hide_status_bar = ini_section_get_int(cat, "hide_status_bar", 0);
    hide_tool_bar   = ini_section_get_int(cat, "hide_tool_bar", 0);
    sound_muted     = ini_section_get_int(cat, "sound_muted", 0);

    /* Discord integration has moved to the VM manager. */
    ini_section_delete_var(cat, "enable_discord");

    video_vk_device = ini_section_get_int(cat, "video_vk_device", 0);
    video_framerate = ini_section_get_int(cat, "video_gl_framerate", -1);
    video_vsync     = ini_section_get_int(cat, "video_gl_vsync", 0);

    video_gl_input_scale      = ini_section_get_double(cat, "video_gl_input_scale", 1.0);
    video_gl_input_scale_mode = ini_section_get_int(cat, "video_gl_input_scale_mode", FULLSCR_SCALE_FULL);

    window_remember = ini_section_get_int(cat, "window_remember", 0);
    if (window_remember) {
        p = ini_section_get_string(cat, "window_coordinates", NULL);
        if (p == NULL)
            p = "640, 480, 0, 0";
        sscanf(p, "%i, %i, %i, %i", &cw, &ch, &cx, &cy);
    } else {
        cw = ch = cx = cy = 0;
        ini_section_delete_var(cat, "window_coordinates");
    }

    force_constant_mouse = ini_section_get_int(cat, "force_constant_mouse", 0);
    pause_on_sleep        = !!ini_section_get_int(cat, "pause_on_sleep", 1);
    fdd_sounds_enabled = ini_section_get_int(cat, "fdd_sounds_enabled", 1);

    p = ini_section_get_string(cat, "uuid", NULL);
    if (p != NULL)
        strncpy(uuid, p, sizeof(uuid) - 1);
    else
        strncpy(uuid, "", sizeof(uuid) - 1);

    gdbstub_port = ini_section_get_int(cat, "gdbstub_port", 12345);
}

monitor_settings_t monitor_primary_settings;

typedef struct monitor_config_t {
    monitor_settings_t settings;
    int id;
    struct monitor_config_t *next;
} monitor_config_t;

/* Settings of a display that has a name of its own for them: they follow
   the display whatever number it gets. */
typedef struct monitor_named_config_t {
    monitor_settings_t settings;
    char *name;
    struct monitor_named_config_t *next;
} monitor_named_config_t;

static monitor_config_t       *monitor_configs;
static monitor_named_config_t *monitor_named_configs;

#define MONITOR_SECTION_PREFIX "Monitor "

static void
load_monitor(ini_section_t section, monitor_settings_t *settings)
{
    char fallback[64];
    snprintf(fallback, sizeof(fallback), "%d, %d, %d, %d", cx, cy, cw, ch);

    if (window_remember) {
        const char *coords = ini_section_get_string(section, "window_coordinates", fallback);
        sscanf(coords, "%d, %d, %d, %d", &settings->mon_window_x, &settings->mon_window_y,
               &settings->mon_window_w, &settings->mon_window_h);
        settings->mon_window_maximized = !!ini_section_get_int(section, "window_maximized", 0);
    }
    /* Whether a window is shown is not part of its remembered geometry. */
    settings->mon_window_hidden = !!ini_section_get_int(section, "window_hidden", 0);
}

monitor_settings_t *
config_get_monitor_settings(int id)
{
    if (id == 0)
        return &monitor_primary_settings;

    if (config_mutex)
        thread_wait_mutex(config_mutex);

    monitor_config_t **link = &monitor_configs;
    while (*link && (*link)->id < id)
        link = &(*link)->next;

    monitor_config_t *entry = *link;
    if (!entry || entry->id != id) {
        entry = calloc(1, sizeof(*entry));
        if (!entry)
            fatal("Unable to allocate monitor settings\n");
        entry->id = id;
        load_monitor(NULL, &entry->settings);
        entry->next = *link;
        *link = entry;
    }

    if (config_mutex)
        thread_release_mutex(config_mutex);
    return &entry->settings;
}

static monitor_named_config_t *
find_monitor_named(const char *name)
{
    for (monitor_named_config_t *entry = monitor_named_configs; entry; entry = entry->next) {
        if (!strcmp(entry->name, name))
            return entry;
    }

    return NULL;
}

monitor_settings_t *
config_get_monitor_settings_by_name(const char *name)
{
    if (!name || !name[0] || (name[0] == '#') || strchr(name, ']'))
        fatal("Invalid monitor settings name\n");

    if (config_mutex)
        thread_wait_mutex(config_mutex);

    monitor_named_config_t *entry = find_monitor_named(name);
    if (!entry) {
        entry = calloc(1, sizeof(*entry));
        if (!entry || !(entry->name = strdup(name)))
            fatal("Unable to allocate monitor settings\n");
        load_monitor(NULL, &entry->settings);
        /* Let a display seen for the first time start at its own size. */
        entry->settings.mon_window_w = 0;
        entry->settings.mon_window_h = 0;
        entry->next           = monitor_named_configs;
        monitor_named_configs = entry;
    }

    if (config_mutex)
        thread_release_mutex(config_mutex);
    return &entry->settings;
}

static void
load_monitor_section(const char *name, ini_section_t section)
{
    static const char prefix[] = "Monitor #";
    const char *number = name + sizeof(prefix) - 1;
    char *end;

    /* [Monitor <name>] for a display that names its settings. */
    if (!strncmp(name, MONITOR_SECTION_PREFIX, sizeof(MONITOR_SECTION_PREFIX) - 1)
        && (name[sizeof(MONITOR_SECTION_PREFIX) - 1] != '#') && name[sizeof(MONITOR_SECTION_PREFIX) - 1]) {
        load_monitor(section, config_get_monitor_settings_by_name(name + sizeof(MONITOR_SECTION_PREFIX) - 1));
        return;
    }

    if (strncmp(name, prefix, sizeof(prefix) - 1))
        return;
    if (*number < '1' || *number > '9')
        return;

    long display = strtol(number, &end, 10);
    if (*end || display <= 0 || display >= INT_MAX)
        return;

    load_monitor(section, config_get_monitor_settings((int) display - 1));
}

/* Load "Machine" section. */
#define CONFIG_UNSUPPORTED_SHOWN 5
/* What the configuration names that this build does not have: going on
   loads something else in its place (the first machine, or nothing for a
   card), and saving the configuration then loses what it named previously. */
static ui_unsupported_hardware_t config_unsupported_list[CONFIG_UNSUPPORTED_SHOWN + 1];
static int  config_unsupported_machine = 0;
static int  config_unsupported_count   = 0;

/* Keep the old machine name in the configuration until NVR migration succeeds. */
static int  machine_migration_pending = 0;
static int  machine_migration_target = -1;
static char machine_migration_from[128];

static void
config_unsupported(int kind, const char *name)
{
    if (config_unsupported_count <= CONFIG_UNSUPPORTED_SHOWN)
    {
        ui_unsupported_hardware_t *item = &config_unsupported_list[config_unsupported_count];
        item->kind = kind;
        snprintf(item->name, sizeof(item->name), "%s", name);
    }
    config_unsupported_count++;
}

/* A component read by name: 0 is its "none", and what a lookup gives for a
   name it does not know. */
static int
config_known(int id, int kind, const char *name)
{
    if ((id == 0) && (name != NULL) && (name[0] != '\0') && strcmp(name, "none") && strcmp(name, "internal"))
        config_unsupported(kind, name);

    return id;
}

/* Defer the warning and decision to the UI after collecting missing names. */
static int
config_ask_unsupported(void)
{
    if (config_unsupported_count == 0)
        return 1;

    return ui_confirm_unsupported_hardware(config_unsupported_list, config_unsupported_count, config_unsupported_machine);
}

static int
nvr_name_matches(const char *fn, const char *name)
{
    size_t len = strlen(name);

    return !strncmp(fn, name, len) && ((fn[len] == '.') || (fn[len] == '_'));
}

static int
nvr_name_matches_other_machine(const char *fn, const char *old_name)
{
    int i;

    for (i = 0; i < machine_count(); i++) {
        const char *name = machines[i].internal_name;

        if ((name == NULL) || !strcmp(name, old_name))
            continue;
        if (nvr_name_matches(fn, name))
            return 1;
    }

    return 0;
}

static int
nvr_copy_file(char *old_fn, char *new_fn)
{
    size_t  n;
    FILE    *f, *g;
    int     ok = 1;
    uint8_t buf[4096];

    f = nvr_fopen(old_fn, "rb");
    if (f == NULL)
        return -1;

    /* Overwrite any existing file with the new name. */
    g = nvr_fopen(new_fn, "wb");
    if (g == NULL) {
        fclose(f);
        return -1;
    }

    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (fwrite(buf, 1, n, g) != n) {
            ok = 0;
            break;
        }
    }
    if (ferror(f))
        ok = 0;

    fclose(f);
    if (fclose(g) != 0)
        ok = 0;

    if (!ok) {
        remove(nvr_path(new_fn));
        return -1;
    }

    /* Remove the legacy file after it has been copied successfully. */
    remove(nvr_path(old_fn));

    return 1;
}

static void
load_machine(void)
{
    ini_section_t cat = ini_find_section(config, "Machine");
    const char   *migrate_from = NULL;
    const char   *p;
    int           c;
    int           i;
    int           speed;
    double        multi;

    static const struct {
        const char *old;
        const char *new;
        const char *new_bios;
    } machine_migrations[] = {
        { .old = "tandy", .new = "tandy1000sx", .new_bios = NULL },
        { .old = "mr1217", .new = "325ax", .new_bios = "mr1217" },
        { .old = "deskpro386_05_1988", .new = "deskpro386", .new_bios = "deskpro386_05_1988" },
        { .old = "mr495", .new = "ami495", .new_bios = "mr495" },
        { .old = "403tg_d", .new = "403tg", .new_bios = "403tg_d" },
        { .old = "403tg_d_mr", .new = "403tg", .new_bios = "403tg_d_mr" },
        { .old = "aptiva510", .new = "pc330_6573", .new_bios = "aptiva510" },
        { .old = "ambradp60", .new = "batman", .new_bios = "ambradp60" },
        { .old = "dellxp60", .new = "batman", .new_bios = "dellxp60" },
        { .old = "586mc1", .new = "586is", .new_bios = NULL },
        { .old = "ambradp90", .new = "plato", .new_bios = "ambradp90" },
        { .old = "dellplato", .new = "plato", .new_bios = "dellplato" },
        { .old = "430nx", .new = "586ip", .new_bios = NULL },
        { .old = "p54tp4xe_mr", .new = "p54tp4xe", .new_bios = "p54tp4xe_mr" },
        { .old = "gw2katx", .new = "thor", .new_bios = "gw2katx" },
        { .old = "mrthor", .new = "thor", .new_bios = "mrthor" },
        { .old = "equium5200", .new = "cu430hx", .new_bios = "equium5200" },
        { .old = "infinia7200", .new = "tc430hx", .new_bios = "infinia7200" },
        { .old = "dellvenus", .new = "vs440fx", .new_bios = "dellvenus" },
        { .old = "gw2kvenus", .new = "vs440fx", .new_bios = "gw2kvenus" },
        { .old = "lgibmx7g", .new = "ms6119", .new_bios = "lgibmx7g" },
        { .old = "apas3", .new = "vim863s", .new_bios = NULL },
        { .old = "ibmps2_m80", .new = "ibmps2_m80_type2", .new_bios = NULL },
        { 0 }
    };

    machine_migration_pending = 0;

    p = ini_section_get_string(cat, "machine", NULL);
    if (p != NULL) {
        /* Migrate renamed machines. */
        for (i = 0; machine_migrations[i].old; i++) {
            if (!strcmp(p, machine_migrations[i].old)) {
                machine = machine_get_machine_from_internal_name(machine_migrations[i].new);
                if (machine != -1) {
                    migrate_from = p;
                    if (machine_migrations[i].new_bios)
                        ini_set_string(config, machine_get_device(machine)->name, "bios", machine_migrations[i].new_bios);
                }
                break;
            }
        }
        if (!migrate_from) {
            machine = machine_get_machine_from_internal_name(p);
            if (machine == -1) {
                /* A machine this build does not have: the first machine
                   takes its place. */
                config_unsupported(STRING_UNSUPPORTED_MACHINE, p);
                config_unsupported_machine = 1;
                machine = 0;
            }
        }
    } else {
        machine = 0;
    }

    if (machine >= machine_count())
        machine = machine_count() - 1;

    /* Copy NVR files when migrating a machine to a new NVR name. */
    if (migrate_from && strcmp(migrate_from, machine_get_nvr_name())) {
        const char *new_nvr = machine_get_nvr_name();
        size_t      old_len = strlen(migrate_from);
        int         new_extends_old;
        int         nvr_ok = 1;

        /* If the new name extends the old one with a delimiter, files
           already using the new name also match the old prefix. */
        new_extends_old = !strncmp(new_nvr, migrate_from, old_len) &&
                          ((new_nvr[old_len] == '.') || (new_nvr[old_len] == '_'));

        /* Iterate through NVR files. */
        DIR *dirp = opendir(nvr_path("."));
        if (dirp) {
            struct dirent *entry;
            while ((entry = readdir(dirp))) {
                char new_fn[512];

                /* Match both <name>.* (e.g. .nvr/.bin) and <name>_* (e.g.
                   _sec.nvr, _apc.nvr, _eisa.nvr, _modem_0.nvr). */
                if (!nvr_name_matches(entry->d_name, migrate_from))
                    continue;
                if (nvr_name_matches_other_machine(entry->d_name, migrate_from))
                    continue;
                if (new_extends_old && nvr_name_matches(entry->d_name, new_nvr))
                    continue;

                snprintf(new_fn, sizeof(new_fn), "%s%s", new_nvr, &entry->d_name[old_len]);
                if (nvr_copy_file(entry->d_name, new_fn) < 0)
                    nvr_ok = 0;
            }
            closedir(dirp);
        }

        if (!nvr_ok) {
            machine_migration_pending = 1;
            machine_migration_target  = machine;
            snprintf(machine_migration_from, sizeof(machine_migration_from), "%s", migrate_from);
        }
    }

    cpu_override             = ini_section_get_int(cat, "cpu_override", 0);
    cpu_override_interpreter = ini_section_get_int(cat, "cpu_override_interpreter", 0);
    cpu_legacy_808x          = ini_section_get_int(cat, "cpu_legacy_808x", 0);
    cpu_debug_regs_486       = !!ini_section_get_int(cat, "cpu_debug_regs_486", 0);
    weitek_fpu               = !!ini_section_get_int(cat, "weitek_fpu", 0);
    /* Migration */
    if (!weitek_fpu) {
        weitek_fpu           = !!ini_section_get_int(cat, "weitek_3167", 0);
        if (!weitek_fpu)
            weitek_fpu       = !!ini_section_get_int(cat, "weitek_4167", 0);
    }

    cpu_f                    = NULL;
    p                        = ini_section_get_string(cat, "cpu_family", NULL);
    if (p) {
        /* Migrate CPU family changes. */
        if ((machines[machine].init == machine_at_deskpro386_init) && !strcmp(p, "i386dx"))
            cpu_f = cpu_get_family("i386dx_deskpro386");
        else
            cpu_f = cpu_get_family(p);

        if (cpu_f && !cpu_family_is_eligible(cpu_f, machine)) /* only honor eligible families */
            cpu_f = NULL;
    }

    if (cpu_f) {
        speed = ini_section_get_int(cat, "cpu_speed", 0);
        multi = ini_section_get_double(cat, "cpu_multi", 0);

        /* Find the configured CPU. */
        cpu = 0;
        c   = 0;
        i   = 256;
        while (cpu_f->cpus[cpu].cpu_type) {
            if (cpu_is_eligible(cpu_f, cpu, machine)) {
                /* Skip ineligible CPUs. */
                if ((cpu_f->cpus[cpu].rspeed == speed) && (cpu_f->cpus[cpu].multi == multi))
                    /* Exact speed/multiplier match. */
                    break;
                else if ((cpu_f->cpus[cpu].rspeed >= speed) && (i == 256))
                    /* Closest speed match. */
                    i = cpu;
                c = cpu; /* store fastest eligible CPU */
            }
            cpu++;
        }
        if (!cpu_f->cpus[cpu].cpu_type)
            /* if no exact match was found, use closest matching faster CPU or fastest eligible CPU. */
            cpu = MIN(i, c);
    } else {
        /* Default, find first eligible family. */
        c = 0;
        while (!cpu_family_is_eligible(&cpu_families[c], machine)) {
            if (cpu_families[c++].package == 0) {
                /* End of list. */
                fatal("Configuration: No eligible CPU families for the selected machine\n");
                return;
            }
        }
        cpu_f = (cpu_family_t *) &cpu_families[c];

        /* Find first eligible CPU in that family. */
        cpu = 0;
        while (!cpu_is_eligible(cpu_f, cpu, machine)) {
            if (cpu_f->cpus[cpu++].cpu_type == 0) {
                /* End of list. */
                cpu = 0;
                break;
            }
        }
    }
    cpu_s = (CPU *) &cpu_f->cpus[cpu];

    cpu_stepping   = pentium_step_find(cpu_f, cpu_s, ini_section_get_string(cat, "cpu_stepping", NULL));
    cpu_waitstates = ini_section_get_int(cat, "cpu_waitstates", 0);

    p        = ini_section_get_string(cat, "fpu_type", "none");
    fpu_type = fpu_get_type(cpu_f, cpu, p);

    mem_size = ini_section_get_int(cat, "mem_size", 64);

    if (mem_size > machine_get_max_ram(machine))
        mem_size = machine_get_max_ram(machine);

    /* PC-98 factory RAM includes 640 KiB conventional memory.  In particular
       the RA must not inherit the generic 64 KiB default from an empty INI. */
    if (IS_ARCH(machine, MACHINE_PC98) && mem_size < machine_get_min_ram(machine))
        mem_size = machine_get_min_ram(machine);

    mem_ecc      = machine_has_flags_64(machine, MACHINE_ECC) && ini_section_get_int(cat, "mem_ecc", 0);
    mem_ecc_rate = ini_section_get_int(cat, "mem_ecc_rate", 0);

    cpu_use_dynarec = !!ini_section_get_int(cat, "cpu_use_dynarec", 0);
    fpu_softfloat = !!ini_section_get_int(cat, "fpu_softfloat", 0);
    if ((fpu_type != FPU_NONE) && machine_has_flags(machine, MACHINE_SOFTFLOAT_ONLY))
        fpu_softfloat = 1;
    /* A board with no coprocessor socket cannot take an external FPU. */
    if ((fpu_type != FPU_NONE) && (fpu_type != FPU_INTERNAL) &&
        machine_has_flags(machine, MACHINE_NO_FPU_SOCKET))
        fpu_type = FPU_NONE;

    p = ini_section_get_string(cat, "time_sync", NULL);
    if (p != NULL) {
        if (!strcmp(p, "disabled"))
            time_sync = TIME_SYNC_DISABLED;
        else if (!strcmp(p, "local"))
            time_sync = TIME_SYNC_ENABLED;
        else if (!strcmp(p, "utc") || !strcmp(p, "gmt"))
            time_sync = TIME_SYNC_ENABLED | TIME_SYNC_UTC;
        else
            time_sync = TIME_SYNC_ENABLED;
    } else
        time_sync = TIME_SYNC_ENABLED;

    time_offset_years = ini_section_get_int(cat, "time_offset_years", 0);
    time_fixed_year   = ini_section_get_int(cat, "time_fixed_year", 0);
    /* Prefer fixed year if both are present. */
    if (time_fixed_year != 0 && time_offset_years != 0)
        time_offset_years = 0;
    time_keep_date    = !!ini_section_get_int(cat, "time_keep_date", 0);

    pit_mode = ini_section_get_int(cat, "pit_mode", -1);

    cpu_dyn_accurate_fpu_env = ini_section_get_int(cat, "cpu_dyn_accurate_fpu_env", 0);
    /* No longer configurable: always linked. */
    cpu_dyn_block_link = 1;
}

/* Load "Video" section. */
static void
load_video(void)
{
    ini_section_t cat = ini_find_section(config, "Video");
    char         *p;
    int           free_p = 0;

    if (machine_has_flags(machine, MACHINE_VIDEO_ONLY)) {
        ini_section_delete_var(cat, "gfxcard");
        gfxcard[0] = VID_INTERNAL;
    } else {
        p = ini_section_get_string(cat, "gfxcard", NULL);
        if (p == NULL) {
            if (machine_has_flags(machine, MACHINE_VIDEO)) {
                p = (char *) malloc((strlen("internal") + 1) * sizeof(char));
                strcpy(p, "internal");
            } else {
                p = (char *) malloc((strlen("none") + 1) * sizeof(char));
                strcpy(p, "none");
            }
            free_p = 1;
        } else if (!strcmp(p, "c&t_69000")) {
            p = (char *) malloc((strlen("chips_69000") + 1) * sizeof(char));
            strcpy(p, "chips_69000");
            free_p = 1;
        } else if (!strcmp(p, "cl_gd5428_boca_isa")) {
            p = (char *) malloc((strlen("cl_gd5422_boca_isa") + 1) * sizeof(char));
            strcpy(p, "cl_gd5422_boca_isa");
            free_p = 1;
        }
        const device_t *gfx_dev = video_get_video_from_old_internal_name(p);
        if (gfx_dev == NULL) {
            if (!strcmp(p, "et4000ax_tc6058af")) {
                gfxcard[0] = video_get_video_from_internal_name("et4000ax");
                ini_section_t old  = ini_find_section(config, "Tseng Labs ET4000AX (TC6058AF) (ISA)");
                ini_section_t new  = ini_find_section(config, "Tseng Labs ET4000AX (ISA)");
                char *        bios = ini_section_get_string(old, "bios_ver", "v1_10");
                int           mem  = ini_section_get_int(old, "memory", 512);
                if (new == NULL)
                    new = ini_find_or_create_section(config, "Tseng Labs ET4000AX (ISA)");
                ini_section_set_string(new, "bios", bios);
                ini_section_set_int(new, "memory", mem);
                if (old != NULL) {
                    ini_section_delete_var(old, "bios_ver");
                    ini_section_delete_var(old, "memory");
                    ini_delete_section_if_empty(config, old);
                }
            } else if (!strcmp(p, "tgkorvga") || !strcmp(p, "et4000k_tg286_isa") || !strcmp(p, "kasan16vga")) {
                gfxcard[0] = video_get_video_from_internal_name("et4000ax");
                char *        on   = NULL;
                if (!strcmp(p, "tgkorvga"))
                    on = "TriGem Korean VGA (Tseng Labs ET4000AX Korean)";
                else if (!strcmp(p, "et4000k_tg286_isa"))
                    on = "TriGem Korean VGA (TriGem 286M)";
                else
                    on = "Kasan Hangulmadang-16 VGA (Tseng Labs ET4000AX Korean)";
                ini_section_t old  = ini_find_section(config, on);
                ini_section_t new  = ini_find_section(config, "Tseng Labs ET4000AX (ISA)");
                int           mem  = ini_section_get_int(old, "memory", 512);
                if (new == NULL)
                    new = ini_find_or_create_section(config, "Tseng Labs ET4000AX (ISA)");
                ini_section_set_string(new, "bios", p);
                ini_section_set_int(new, "memory", mem);
                if (old != NULL) {
                    ini_section_delete_var(old, "memory");
                    ini_delete_section_if_empty(config, old);
                }
            } else {
                gfxcard[0] = config_known(video_get_video_from_internal_name(p), STRING_UNSUPPORTED_VIDEO, p);
                if (!strcmp(p, "et4000ax")) {
                    ini_section_t new  = ini_find_section(config, "Tseng Labs ET4000AX (ISA)");
                    char *        bios = ini_section_get_string(new, "bios_ver", "v8_01");
                    if (strcmp(bios, "v8_01"))
                        ini_section_set_string(new, "bios", bios);
                    ini_section_delete_var(new, "bios_ver");
                }
            }
        } else {
            device_video_config_migrate(gfx_dev, p, 0);
            gfxcard[0] = video_get_video_from_internal_name((char *) gfx_dev->internal_name);
        }
        if (free_p) {
            free(p);
            p = NULL;
        }
    }

    if (video_get_primary_flags(machine, gfxcard[0]) == VIDEO_FLAG_TYPE_8514)
        ini_section_delete_var(cat, "8514a");

    if (video_get_primary_flags(machine, gfxcard[0]) == VIDEO_FLAG_TYPE_DA2)
        ini_section_delete_var(cat, "da2");

    voodoo_enabled                   = !!ini_section_get_int(cat, "voodoo", 0);
    powervr_enabled                  = !!ini_section_get_int(cat, "powervr", 0);
    ibm8514_standalone_enabled       = !!ini_section_get_int(cat, "8514a", 0);
    ibm8514_active                   = ibm8514_standalone_enabled;
    xga_standalone_enabled           = !!ini_section_get_int(cat, "xga", 0);
    xga_active                       = xga_standalone_enabled;
    da2_standalone_enabled           = !!ini_section_get_int(cat, "da2", 0);
    pc98_wab_enabled                = !!ini_section_get_int(cat, "pc98_wab", 0);
    show_second_monitors             = !!ini_section_get_int(cat, "show_second_monitors", 1);
    video_fullscreen_scale_maximized = !!ini_section_get_int(cat, "video_fullscreen_scale_maximized", 0);

    vid_cga_comp_brightness = ini_section_get_int(cat, "vid_cga_comp_brightness", 0);
    vid_cga_comp_sharpness  = ini_section_get_int(cat, "vid_cga_comp_sharpness", 0);
    vid_cga_comp_contrast   = ini_section_get_int(cat, "vid_cga_comp_contrast", 100);
    vid_cga_comp_hue        = ini_section_get_int(cat, "vid_cga_comp_hue", 0);
    vid_cga_comp_saturation = ini_section_get_int(cat, "vid_cga_comp_saturation", 100);

    for (int i = 1; i < GFXCARD_MAX; i++) {
        char key[32];
        snprintf(key, sizeof(key), "gfxcard_%d", i + 1);
        p = ini_section_get_string(cat, key, "none");
        const device_t *gfx_dev = video_get_video_from_old_internal_name(p);
        if (gfx_dev == NULL)
            gfxcard[i] = config_known(video_get_video_from_internal_name(p), STRING_UNSUPPORTED_VIDEO, p);
        else {
            device_video_config_migrate(gfx_dev, p, 0);
            gfxcard[i] = video_get_video_from_internal_name((char *) gfx_dev->internal_name);
        }
    }

    monitor_edid = ini_section_get_int(cat, "monitor_edid", 0);

    monitor_edid_path[0] = 0;
    strncpy(monitor_edid_path, ini_section_get_string(cat, "monitor_edid_path", (char*)""), sizeof(monitor_edid_path) - 1);
}

/* Load "Input Devices" section. */
static void
load_input_devices(void)
{
    ini_section_t cat = ini_find_section(config, "Input devices");
    char          temp[512];
    char          tmp2[32];
    char         *p;

    p = ini_section_get_string(cat, "keyboard_type", NULL);
    if (p != NULL)
        keyboard_type = config_known(keyboard_get_from_internal_name(p), STRING_UNSUPPORTED_KEYBOARD, p);
    else {
        /* A machine that comes with a keyboard of its own offers that one by
           default, whatever its bus might have suggested otherwise. */
        const device_t *kbd = machine_get_kbd_device(machine);

        if (kbd == &keyboard_pc_xt_device)
            keyboard_type = KEYBOARD_TYPE_PC_XT;
        else if (kbd == &keyboard_ps55_device)
            keyboard_type = KEYBOARD_TYPE_PS55;
        else if (kbd == &keyboard_ax_device)
            keyboard_type = KEYBOARD_TYPE_AX;
        else if (kbd == &keyboard_pc98_device)
            keyboard_type = KEYBOARD_TYPE_INTERNAL;
        else if (kbd == &keyboard_lk250_device)
            keyboard_type = KEYBOARD_TYPE_INTERNAL;
        else if (kbd == &keyboard_mindset_device)
            keyboard_type = KEYBOARD_TYPE_INTERNAL;
        else if (kbd == &keyboard_k7673_device)
            keyboard_type = KEYBOARD_TYPE_INTERNAL;
        else if (machine_has_bus(machine, MACHINE_BUS_PS2_PORTS))
            keyboard_type = KEYBOARD_TYPE_PS2;
        else if (machine_has_bus(machine, MACHINE_BUS_ISA16) ||
                 machine_has_bus(machine, MACHINE_BUS_PCI))
            keyboard_type = KEYBOARD_TYPE_AT;
        else
            keyboard_type = KEYBOARD_TYPE_PC_XT;
    }

    /* PC-98 keyboard layout configurations from before the host
       keyboard mapping moved to the keyboard device section. */
    if (machine_get_kbd_device(machine) == &keyboard_pc98_device) {
        const device_t *machine_dev = machine_get_device(machine);

        if (machine_dev != NULL) {
            const int val = config_get_int((char *) machine_dev->name,
                                           "host_keyboard_layout", -1);

            if (val >= 0) {
                if (config_get_string((char *) keyboard_pc98_device.name,
                                      "host_keyboard_layout", NULL) == NULL)
                    config_set_int((char *) keyboard_pc98_device.name,
                                   "host_keyboard_layout", val);
                config_delete_var((char *) machine_dev->name,
                                  "host_keyboard_layout");
            }
        }
    }

    p = ini_section_get_string(cat, "keyboard_repeat", NULL);
    keyboard_repeat_mode = ((p != NULL) && !strcmp(p, "host")) ? KEYBOARD_REPEAT_HOST : KEYBOARD_REPEAT_EMULATED;

    p = ini_section_get_string(cat, "mouse_type", NULL);
    if (p != NULL) {
        mouse_type = mouse_get_from_internal_name(p);

        // Migration.
        if (tablet_get_from_internal_name(p) && mouse_type == 0)
            ini_section_set_string(cat, "tablet_type", p);
        else
            config_known(mouse_type, STRING_UNSUPPORTED_MOUSE, p);
    } else
        mouse_type = 0;

    p = ini_section_get_string(cat, "tablet_type", NULL);
    if (p != NULL)
        tablet_type = config_known(tablet_get_from_internal_name(p), STRING_UNSUPPORTED_TABLET, p);
    else if (machine_get_tablet_device(machine) != NULL)
        tablet_type = TABLET_TYPE_INTERNAL;   /* machine supplies one */
    else
        tablet_type = 0;

    mouse_input_mode_initial = ini_section_get_int(cat, "mouse_input_mode_initial", 0);

    uint8_t joy_insn = 0;
    p = ini_section_get_string(cat, "joystick_type", NULL);
    if (p != NULL) {
        joystick_type[joy_insn] = joystick_get_from_internal_name(p);

        if (!joystick_type[joy_insn]) {
            /* Try to read an integer for backwards compatibility with old configs */
            if (!strcmp(p, "0"))
                /* Workaround for ini_section_get_int returning 0 on non-integer data */
                joystick_type[joy_insn] = joystick_get_from_internal_name("2axis_2button");
            else {
                int js = ini_section_get_int(cat, "joystick_type", 8);
                switch (js) {
                    case JS_TYPE_2AXIS_4BUTTON:
                        joystick_type[joy_insn] = joystick_get_from_internal_name("2axis_4button");
                        break;
                    case JS_TYPE_2AXIS_6BUTTON:
                        joystick_type[joy_insn] = joystick_get_from_internal_name("2axis_6button");
                        break;
                    case JS_TYPE_2AXIS_8BUTTON:
                        joystick_type[joy_insn] = joystick_get_from_internal_name("2axis_8button");
                        break;
                    case JS_TYPE_4AXIS_4BUTTON:
                        joystick_type[joy_insn] = joystick_get_from_internal_name("4axis_4button");
                        break;
                    case JS_TYPE_CH_FLIGHTSTICK_PRO:
                        joystick_type[joy_insn] = joystick_get_from_internal_name("ch_flightstick_pro");
                        break;
                    case JS_TYPE_SIDEWINDER_PAD:
                        joystick_type[joy_insn] = joystick_get_from_internal_name("sidewinder_pad");
                        break;
                    case JS_TYPE_THRUSTMASTER_FCS:
                        joystick_type[joy_insn] = joystick_get_from_internal_name("thrustmaster_fcs");
                        break;
                    default:
                        joystick_type[joy_insn] = JS_TYPE_NONE;
                        break;
                }
            }
        }
    } else
        joystick_type[joy_insn] = JS_TYPE_NONE;
    /* An old configuration's joystick is a number, and "none" when unknown. */
    if ((p != NULL) && (strspn(p, "0123456789") != strlen(p)))
        config_known(joystick_type[joy_insn], STRING_UNSUPPORTED_JOYSTICK, p);

    uint8_t gp = 0;

    for (int js = 0; js < MAX_JOYSTICKS; js++) {
        sprintf(temp, "joystick_%i_creative_model", js);
        p = ini_section_get_string(cat, temp, NULL);
        joystick_state[gp][js].creative_pad_model = CREATIVE_PAD_COBRA;
        if (p && !strcmp(p, "gamepad_i"))
            joystick_state[gp][js].creative_pad_model = CREATIVE_PAD_GAMEPAD_I;
        else if (p && strcmp(p, "cobra"))
            pclog("Unknown Creative gamepad model '%s' for joystick %i; using Cobra\n", p, js);
    }

    for (int js = 0; js < joystick_get_max_joysticks(joystick_type[joy_insn]); js++) {
        sprintf(temp, "joystick_%i_nr", js);
        joystick_state[gp][js].plat_joystick_nr = ini_section_get_int(cat, temp, 0);

        joystick_state[gp][js].axis_mapping_unset = 0;
        joystick_state[gp][js].axis_mapping_type  = joystick_type[joy_insn];
        if (joystick_state[gp][js].plat_joystick_nr) {
            // --- Load Axis Mappings ---
            for (int axis_nr = 0; axis_nr < joystick_get_axis_count(joystick_type[joy_insn]); axis_nr++) {
                sprintf(temp, "joystick_%i_axis_%i", js, axis_nr);
                if (ini_section_get_string(cat, temp, NULL) == NULL)
                    joystick_state[gp][js].axis_mapping_unset |= 1u << axis_nr;
                joystick_state[gp][js].axis_mapping[axis_nr] = ini_section_get_int(cat, temp, axis_nr);
            }

            // --- Load Button Mappings ---
            for (int button_nr = 0; button_nr < joystick_get_button_count(joystick_type[joy_insn]); button_nr++) {
                sprintf(temp, "joystick_%i_button_%i", js, button_nr);
                joystick_state[gp][js].button_mapping[button_nr] = ini_section_get_int(cat, temp, button_nr);
            }

            // --- Load POV (Hat Switch) Mappings ---
            for (int pov_nr = 0; pov_nr < joystick_get_pov_count(joystick_type[joy_insn]); pov_nr++) {
                sprintf(temp, "joystick_%i_pov_%i", js, pov_nr);
                sprintf(tmp2, "%i, %i", 0, 0);
                p                                             = ini_section_get_string(cat, temp, tmp2);
                joystick_state[gp][js].pov_mapping[pov_nr][0] = 0;
				joystick_state[gp][js].pov_mapping[pov_nr][1] = 0;
                sscanf(p, "%i, %i", &joystick_state[gp][js].pov_mapping[pov_nr][0],
                       &joystick_state[gp][js].pov_mapping[pov_nr][1]);
            }
        }
    }

    tablet_tool_type = !!ini_section_get_int(cat, "tablet_tool_type", 1);
}

/* Keep the original four-bit playback_slots independent of later sources. */
#define PLAYBACK_CARD_MASK ((1u << SOUND_CARD_MAX) - 1u)
#define PLAYBACK_SYSTEM_MASK (SOUND_PLAYBACK_ALL >> SOUND_CARD_MAX)
static const char *const playback_keys[SOUND_PLAYBACK_COUNT] = {
    "playback_card1", "playback_card2", "playback_card3", "playback_card4",
    [SOUND_PLAYBACK_SPEAKER] = "playback_speaker",
    [SOUND_PLAYBACK_CD]      = "playback_cd",
    [SOUND_PLAYBACK_FDD]     = "playback_fdd",
    [SOUND_PLAYBACK_HDD]     = "playback_hdd",
    [SOUND_PLAYBACK_MIDI]    = "playback_midi",
    [SOUND_PLAYBACK_OTHER]   = "playback_other"
};

static void
load_playback(ini_section_t cat)
{
    unsigned cards = ini_section_get_int(cat, "playback_slots", PLAYBACK_CARD_MASK);
    unsigned system_mask = ini_section_get_int(cat, "playback_system", PLAYBACK_SYSTEM_MASK);
    sound_playback_set_routes((cards & PLAYBACK_CARD_MASK) | ((system_mask & PLAYBACK_SYSTEM_MASK) << SOUND_CARD_MAX));
    for (int source = 0; source < SOUND_PLAYBACK_COUNT; ++source) {
        sound_output_list_t outputs;
        sound_outputs_load(cat, playback_keys[source], &outputs, 0);
        sound_playback_set_outputs(source, &outputs);
    }
}

#ifdef PHYSICAL_STORAGE
int         fan_cpu_rpm, fan_psu_rpm, fan_case_rpm, fan_control;
const char *fan_models[PS_FAN_COUNT];

static int
load_fan(ini_section_t cat, unsigned role, const char *model_key, const char *rpm_key)
{
    const char *id = ini_section_get_string(cat, model_key, NULL);
    const ps_fan_profile *model = ps_fan_profile_find(role, id);
    int rpm = ini_section_get_int(cat, rpm_key, model ? model->rpm : 0);
    if (rpm < 0 || rpm > FAN_RPM_MAX)
        rpm = 0;
    fan_models[role] = rpm && model ? model->id : NULL;
    return rpm;
}

static void
save_fan(ini_section_t cat, unsigned role, const char *model_key, const char *rpm_key, int rpm)
{
    if (rpm && fan_models[role])
        ini_section_set_string(cat, model_key, fan_models[role]);
    else
        ini_section_delete_var(cat, model_key);
    if (rpm)
        ini_section_set_int(cat, rpm_key, rpm);
    else
        ini_section_delete_var(cat, rpm_key);
}
#endif

/* Load "Sound" section. */
static void
load_sound(void)
{
    ini_section_t cat = ini_find_section(config, "Sound");
    char          temp[512];
    char         *p;
    load_playback(cat);

    /* Migrate the separate AWE64D models to the model setting of one card. */
    static const struct {
        const char *internal_name;
        int         model;
    } awe64d_models[] = {
        { "emu8008_ct4600", 0x0010 },
        { "emu8008_ct4650", 0x0030 },
        { "emu8008_ct4655", 0x0031 }
    };
    for (int i = 0; i < SOUND_CARD_MAX; i++) {
        if (i)
            sprintf(temp, "sndcard%i", i + 1);
        else
            strcpy(temp, "sndcard");
        p = ini_section_get_string(cat, temp, NULL);
        if (p == NULL)
            continue;
        for (int j = 0; j < (sizeof(awe64d_models) / sizeof(awe64d_models[0])); j++) {
            if (strcmp(p, awe64d_models[j].internal_name))
                continue;
            ini_section_set_string(cat, temp, "sb_awe64d");
            sprintf(temp, "Sound Blaster AWE64D #%i", i + 1);
            ini_section_set_int(ini_find_or_create_section(config, temp), "model", awe64d_models[j].model);
            break;
        }
    }

    p = ini_section_get_string(cat, "sndcard", NULL);
    if (p != NULL)
        sound_card_current[0] = config_known(sound_card_get_from_internal_name(p), STRING_UNSUPPORTED_SOUND, p);
    else
        sound_card_current[0] = 0;

    p = ini_section_get_string(cat, "sndcard2", NULL);
    if (p != NULL)
        sound_card_current[1] = config_known(sound_card_get_from_internal_name(p), STRING_UNSUPPORTED_SOUND, p);
    else
        sound_card_current[1] = 0;

    p = ini_section_get_string(cat, "sndcard3", NULL);
    if (p != NULL)
        sound_card_current[2] = config_known(sound_card_get_from_internal_name(p), STRING_UNSUPPORTED_SOUND, p);
    else
        sound_card_current[2] = 0;

    p = ini_section_get_string(cat, "sndcard4", NULL);
    if (p != NULL)
        sound_card_current[3] = config_known(sound_card_get_from_internal_name(p), STRING_UNSUPPORTED_SOUND, p);
    else
        sound_card_current[3] = 0;

    p = ini_section_get_string(cat, "midi_device", NULL);
    if (p != NULL)
        midi_output_device_current = config_known(midi_out_device_get_from_internal_name(p), STRING_UNSUPPORTED_MIDI_OUT, p);
    else
        midi_output_device_current = 0;

    p = ini_section_get_string(cat, "midi_in_device", NULL);
    if (p != NULL)
        midi_input_device_current = config_known(midi_in_device_get_from_internal_name(p), STRING_UNSUPPORTED_MIDI_IN, p);
    else
        midi_input_device_current = 0;

    mpu401_standalone_enable = !!ini_section_get_int(cat, "mpu401_standalone", 0);

    /* Backwards compatibility for standalone SSI-2001, CMS and GUS from v3.11 and older. */
    const char *legacy_cards[][2] = {
        {"ssi2001",      "ssi2001"},
        { "gameblaster", "cms"    },
        { "gus",         "gus"    }
    };
    for (int i = 0, j = 0; i < (sizeof(legacy_cards) / sizeof(legacy_cards[0])); i++) {
        if (ini_section_get_int(cat, legacy_cards[i][0], 0) == 1) {
            /* Migrate to the first available sound card slot. */
            for (; j < (sizeof(sound_card_current) / sizeof(sound_card_current[0])); j++) {
                if (!sound_card_current[j]) {
                    sound_card_current[j] = sound_card_get_from_internal_name(legacy_cards[i][1]);
                    break;
                }
            }
        }
    }

    /* Correct Aztech codec selection in old configs so the OPTi 930 AD1848 type isn't selected */
    for (int i = 0; i < (sizeof(sound_card_current) / sizeof(sound_card_current[0])); i++) {
        sprintf(temp, "Aztech Sound Galaxy Pro 16 AB (Washington) #%i", i + 1);
        ini_section_t c = ini_find_section(config, temp);
        if (c != NULL) {
            if (ini_section_get_int(c, "codec", 1) == 2)
                ini_section_set_int(c, "codec", 3);
        }
    }
    for (int i = 0; i < (sizeof(sound_card_current) / sizeof(sound_card_current[0])); i++) {
        sprintf(temp, "Aztech Sound Galaxy Nova 16 Extra (Clinton) #%i", i + 1);
        ini_section_t c = ini_find_section(config, temp);
        if (c != NULL) {
            if (ini_section_get_int(c, "codec", 1) == 2)
                ini_section_set_int(c, "codec", 3);
        }
    }


    ini_section_delete_var(cat, "sound_type");

    const char *spk = ini_section_get_string(cat, "speaker_profile", "default");
    speaker_profile = SPEAKER_DEFAULT;
    for (int i = 1; i < SPEAKER_PROFILE_COUNT; ++i)
        if (!strcmp(spk, speaker_profile_name(i))) {
            speaker_profile = i;
            break;
        }

#ifdef PHYSICAL_STORAGE
    storage_case_load(ini_section_get_string(cat, "storage_case", "bench"));
    const char *control = ini_section_get_string(cat, "cpu_fan_control", "auto");
    fan_control = !strcmp(control, "thermistor") ? FAN_THERMISTOR :
                  !strcmp(control, "motherboard") ? FAN_MOTHERBOARD :
                  !strcmp(control, "fixed") ? FAN_FIXED : FAN_AUTO;
    fan_cpu_rpm  = load_fan(cat, PS_FAN_CPU, "fan_cpu_model", "fan_cpu_rpm");
    fan_psu_rpm  = load_fan(cat, PS_FAN_PSU, "fan_psu_model", "fan_psu_rpm");
    fan_case_rpm = load_fan(cat, PS_FAN_CASE, "fan_case_model", "fan_case_rpm");
#endif
    p = ini_section_get_string(cat, "fm_driver", "nuked");
    if (!strcmp(p, "ymfm")) {
        fm_driver = FM_DRV_YMFM;
    } else {
        fm_driver = FM_DRV_NUKED;
    }

    p          = ini_section_get_string(cat, "cms_driver", "saasound");
    cms_legacy = !strcmp(p, "legacy");

    memset(sound_input_dev_name, '\0', sizeof(sound_input_dev_name));
    p = ini_section_get_string(cat, "sound_input_dev_name", "");
    if (strlen(p) > 511)
        fatal("Configuration: Length of sound_input_dev_name is more than 511\n");
    else
        strncpy(sound_input_dev_name, p, 511);

    sound_input_enabled = !!ini_section_get_int(cat, "sound_input_enabled", 0);

    /* The host rate follows the guest, this is only the rate sources start at and the most they run at. */
    sound_sample_rate = FREQ_48000;
    ini_section_delete_var(cat, "sound_sample_rate");

    sb_input_rate = ini_section_get_int(cat, "sound_input_rate", FREQ_44100);
    if (sb_input_rate != FREQ_44100 && sb_input_rate != FREQ_48000)
        sb_input_rate = FREQ_44100;

    fm_radio_load_ini(config);
}

/* Read the settings a modem stored with AT&W. Returns their size, 0 if there are none. */
static size_t
modem_profile_read(const char *fmt, int instance, uint8_t *buf, size_t size)
{
    char   fn[512];
    size_t len;
    FILE  *f;

    snprintf(fn, sizeof(fn), fmt, machine_get_internal_name(), instance);
    f = nvr_fopen(fn, "rb");
    if (f == NULL)
        return 0;

    len = fread(buf, 1, size, f);
    fclose(f);

    return len;
}

/* Migrate the old network card modem to the modem device of the COM port it was on. Both have the
   same configuration section and stored settings, but with the number of the network card on the
   former and the number of the COM port on the latter, so those have to move as well. */
static void
migrate_net_modem(void)
{
    static const char *const net_keys[] = { "card", "net_type", "host_device", "link" };

    ini_section_t net   = ini_find_section(config, "Network");
    ini_section_t ports;
    ini_t         old   = NULL;
    uint8_t       profile[NET_CARD_MAX][256];
    size_t        profile_len[NET_CARD_MAX] = { 0 };
    int           port[NET_CARD_MAX];         /* COM port to migrate to, -1 for none */
    int           is_modem[NET_CARD_MAX] = { 0 };
    int           used[SERIAL_MAX]       = { 0 }; /* the COM port has a modem in the end */
    char          temp[512];
    const char   *p;

    /* Take the old modems and their settings out before putting anything in its new place,
       as one modem's new number can be another one's old number. */
    for (int c = 0; c < NET_CARD_MAX; c++) {
        port[c] = -1;

        sprintf(temp, "net_%02i_card", c + 1);
        p = ini_section_get_string(net, temp, "none");
        if (c == 0) /* legacy configuration which supported only one NIC */
            p = ini_section_get_string(net, "net_card", (char *) p);
        if (strcmp(p, "modem"))
            continue;
        is_modem[c] = 1;

        if (old == NULL)
            old = ini_new();

        for (int i = 0; i < (sizeof(net_keys) / sizeof(net_keys[0])); i++) {
            sprintf(temp, "net_%02i_%s", c + 1, net_keys[i]);
            ini_section_delete_var(net, temp);
        }
        if (c == 0) {
            ini_section_delete_var(net, "net_card");
            ini_section_delete_var(net, "net_type");
            ini_section_delete_var(net, "net_host_device");
        }

        sprintf(temp, "%s #%i", char_modem_device.name, c + 1);
        ini_section_t sec = ini_find_section(config, temp);
        port[c]           = ini_section_get_int(sec, "port", 0);
        ini_copy_section(ini_find_or_create_section(old, temp), sec);

        /* The first modem got the port when more than one was set to it. */
        if ((port[c] < 0) || (port[c] >= (SERIAL_MAX - 1)) || used[port[c]]) {
            port[c] = -1;
            continue;
        }
        used[port[c]] = 1;

        profile_len[c] = modem_profile_read("%s_modem_%d.nvr", c + 1, profile[c], sizeof(profile[c]));
        if (profile_len[c] == 0)
            profile_len[c] = modem_profile_read("%s_net_modem_%d.nvr", c + 1, profile[c], sizeof(profile[c]));
    }

    if (old == NULL)
        return;

    /* These modems took their port over any device that was selected for it. */
    ports = ini_find_or_create_section(config, "Ports (COM & LPT)");
    for (int c = 0; c < (SERIAL_MAX - 1); c++) {
        sprintf(temp, "serial%d_device", c + 1);
        if (used[c]) {
            ini_section_set_string(ports, temp, char_modem_device.internal_name);
            sprintf(temp, "serial%d_passthrough_enabled", c + 1);
            ini_section_delete_var(ports, temp);
        } else
            used[c] = !strcmp(ini_section_get_string(ports, temp, "none"), char_modem_device.internal_name);
    }

    /* Clear the old numbers, unless they belong to a modem which was already on that COM port. */
    for (int c = 0; c < NET_CARD_MAX; c++) {
        if (!is_modem[c] || used[c])
            continue;

        sprintf(temp, "%s #%i", char_modem_device.name, c + 1);
        ini_section_t sec = ini_find_section(config, temp);
        ini_copy_section(sec, NULL);
        ini_delete_section_if_empty(config, sec);
    }

    for (int c = 0; c < NET_CARD_MAX; c++) {
        if (port[c] < 0)
            continue;

        sprintf(temp, "%s #%i", char_modem_device.name, c + 1);
        ini_section_t from = ini_find_section(old, temp);
        sprintf(temp, "%s #%i", char_modem_device.name, port[c] + 1);
        ini_section_t to = ini_find_or_create_section(config, temp);
        ini_copy_section(to, from);
        ini_section_delete_var(to, "port");
        ini_section_delete_var(to, "baudrate");
        ini_delete_section_if_empty(config, to);

        if (port[c] == c)
            continue;

        snprintf(temp, sizeof(temp), "%s_modem_%d.nvr", machine_get_internal_name(), port[c] + 1);
        if (profile_len[c] == 0) {
            /* Don't leave the settings of another modem that had this number. */
            if ((port[c] < NET_CARD_MAX) && is_modem[port[c]])
                remove(nvr_path(temp));
        } else {
            FILE *f = nvr_fopen(temp, "wb");
            if (f != NULL) {
                fwrite(profile[c], 1, profile_len[c], f);
                fclose(f);
            }
        }
    }

    ini_close(old);
}

/* Load "Network" section. */
static void
load_network(void)
{
    ini_section_t   cat       = ini_find_section(config, "Network");
    char         *  p;
    char            temp[512];
    uint16_t        c         = 0;
    uint16_t        min       = 0;
    netcard_conf_t *nc        = &net_cards_conf[c];

    /* Handle legacy configuration which supported only one NIC */
    p = ini_section_get_string(cat, "net_card", NULL);
    if (p != NULL) {
        const device_t *nc_dev = network_card_get_from_old_internal_name(p);
        if (nc_dev == NULL)
            nc->device_num = config_known(network_card_get_from_internal_name(p), STRING_UNSUPPORTED_NETWORK, p);
        else {
            device_video_config_migrate(nc_dev, p, 0);
            nc->device_num = network_card_get_from_internal_name((char *) nc_dev->internal_name);
        }

        p = ini_section_get_string(cat, "net_type", NULL);
        if (p != NULL) {
            if (!strcmp(p, "pcap") || !strcmp(p, "1"))
                nc->net_type = NET_TYPE_PCAP;
            else if (!strcmp(p, "slirp") || !strcmp(p, "2"))
                nc->net_type = NET_TYPE_SLIRP;
            else if (!strcmp(p, "vde") || !strcmp(p, "3"))
                nc->net_type = NET_TYPE_VDE;
            else if (!strcmp(p, "tap") || !strcmp(p, "4"))
                nc->net_type = NET_TYPE_TAP;
            else if (!strcmp(p, "nlswitch") || !strcmp(p, "nmswitch") || !strcmp(p, "5"))
                nc->net_type = NET_TYPE_NLSWITCH;
            else if (!strcmp(p, "nrswitch") || !strcmp(p, "6"))
                nc->net_type = NET_TYPE_NRSWITCH;
            else
                nc->net_type = NET_TYPE_NONE;
        } else
            nc->net_type = NET_TYPE_NONE;

        p = ini_section_get_string(cat, "net_host_device", NULL);
        if (p != NULL) {
            if (nc->net_type == NET_TYPE_PCAP) {
                if ((network_dev_to_id(p) == -1) || (network_ndev == 1)) {
                    if (network_ndev == 1)
                        ui_msgbox(MBX_ERROR, plat_get_string(STRING_PCAP_ERROR_NO_DEVICES));
                    else if (network_dev_to_id(p) == -1)
                        ui_msgbox(MBX_ERROR, plat_get_string(STRING_PCAP_ERROR_INVALID_DEVICE));
                    strcpy(nc->host_dev_name, "none");
                } else
                    strncpy(nc->host_dev_name, p, sizeof(nc->host_dev_name) - 1);
            } else
                strncpy(nc->host_dev_name, p, sizeof(nc->host_dev_name) - 1);
        } else
            strcpy(nc->host_dev_name, "none");

        min++;
    }

    ini_section_delete_var(cat, "net_card");
    ini_section_delete_var(cat, "net_type");
    ini_section_delete_var(cat, "net_host_device");

    for (c = min; c < NET_CARD_MAX; c++) {
        nc = &net_cards_conf[c];
        sprintf(temp, "net_%02i_card", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL)
            nc->device_num = config_known(network_card_get_from_internal_name(p), STRING_UNSUPPORTED_NETWORK, p);
        else
            nc->device_num = 0;

        sprintf(temp, "net_%02i_net_type", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL) {
            if (!strcmp(p, "pcap") || !strcmp(p, "1"))
                nc->net_type = NET_TYPE_PCAP;
            else if (!strcmp(p, "slirp") || !strcmp(p, "2"))
                nc->net_type = NET_TYPE_SLIRP;
            else if (!strcmp(p, "vde") || !strcmp(p, "3"))
                nc->net_type = NET_TYPE_VDE;
            else if (!strcmp(p, "tap") || !strcmp(p, "4"))
                nc->net_type = NET_TYPE_TAP;
            else if (!strcmp(p, "nlswitch") || !strcmp(p, "nmswitch") || !strcmp(p, "5"))
                nc->net_type = NET_TYPE_NLSWITCH;
            else if (!strcmp(p, "nrswitch") || !strcmp(p, "6"))
                nc->net_type = NET_TYPE_NRSWITCH;
            else
                nc->net_type = NET_TYPE_NONE;
        } else
            nc->net_type = NET_TYPE_NONE;
        sprintf(temp, "net_%02i_host_device", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL) {
            if (nc->net_type == NET_TYPE_PCAP) {
                if ((network_dev_to_id(p) == -1) || (network_ndev == 1)) {
                    if (network_ndev == 1)
                        ui_msgbox(MBX_ERROR, plat_get_string(STRING_PCAP_ERROR_NO_DEVICES));
                    else if (network_dev_to_id(p) == -1)
                        ui_msgbox(MBX_ERROR, plat_get_string(STRING_PCAP_ERROR_INVALID_DEVICE));
                    strcpy(nc->host_dev_name, "none");
                } else
                    strncpy(nc->host_dev_name, p, sizeof(nc->host_dev_name) - 1);
            } else
                strncpy(nc->host_dev_name, p, sizeof(nc->host_dev_name) - 1);
        } else
            strcpy(nc->host_dev_name, "none");

        if (nc->net_type == NET_TYPE_SLIRP) {
            sprintf(temp, "net_%02i_addr", c + 1);
            p = ini_section_get_string(cat, temp, "");
            if (p && *p) {
                struct in_addr addr;
                if (inet_pton(AF_INET, p, &addr)) {
                    uint8_t *bytes = (uint8_t *)&addr.s_addr;
                    bytes[3] = 0;
                    sprintf(nc->slirp_net, "%d.%d.%d.0", bytes[0], bytes[1], bytes[2]);
                } else {
                    nc->slirp_net[0] = '\0';
                }
            } else {
                nc->slirp_net[0] = '\0';
            }
        } else {
            nc->slirp_net[0] = '\0';
        }

        sprintf(temp, "net_%02i_slirp_8023_rx", c + 1);
        nc->slirp_8023_rx = (nc->net_type == NET_TYPE_SLIRP) && ini_section_get_int(cat, temp, 0);

        nc->slirp_tftp_path[0] = '\0';
        nc->slirp_bootfile[0]  = '\0';
        if (nc->net_type == NET_TYPE_SLIRP) {
            snprintf(temp, sizeof(temp), "net_%02i_tftp_path", c + 1);
            p = ini_section_get_string(cat, temp, "");
            snprintf(nc->slirp_tftp_path, sizeof(nc->slirp_tftp_path), "%s", p ? p : "");
            snprintf(temp, sizeof(temp), "net_%02i_bootfile", c + 1);
            p = ini_section_get_string(cat, temp, "");
            snprintf(nc->slirp_bootfile, sizeof(nc->slirp_bootfile), "%s", p ? p : "");
        }

        sprintf(temp, "net_%02i_secret", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        strncpy(nc->secret, p ? p : "", sizeof(nc->secret) - 1);
        nc->secret[sizeof(net_cards_conf[c].secret) - 1] = '\0';

        sprintf(temp, "net_%02i_promisc", c + 1);
        nc->promisc_mode = ini_section_get_int(cat, temp, 0);

        sprintf(temp, "net_%02i_nrs_host", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        strncpy(nc->nrs_hostname, p ? p : "", sizeof(nc->nrs_hostname) - 1);

        sprintf(temp, "net_%02i_link", c + 1);
        nc->link_state = ini_section_get_int(cat, temp,
                                             (NET_LINK_10_HD | NET_LINK_10_FD |
                                              NET_LINK_100_HD | NET_LINK_100_FD |
                                              NET_LINK_1000_HD | NET_LINK_1000_FD));
    }
}

/* Whether a COM port is enabled when the config doesn't say.  COM1 and COM2
 * are, except on a PC-98, where COM2 is a channel of an optional PC-9861K
 * expansion board and stays off until it is enabled.  On the PC-9821Xe10,
 * COM4 is the 2nd CCU on the mainboard, so it is on unless switched off;
 * switching it off also clears the board strap its firmware reports it from
 * (m_pc98.c). */
static int
serial_default_enabled(int c)
{
    if (c == 0)
        return 1;
    if (c == 1)
        return !machine_has_bus(machine, MACHINE_PC98);
    if (c == 3)
        return machine_has_bus(machine, MACHINE_PC98) && machine_pc98_com_available(machine, 3);

    return 0;
}

/* Load "Ports" section. */
static void
load_ports(void)
{
    ini_section_t cat = ini_find_section(config, "Ports (COM & LPT)");
    char         *p;
    char          temp[512];
    memset(temp, 0, sizeof(temp));

    int           has_jumpers = machine_has_jumpered_ecp_dma(machine, DMA_ANY);
    int           def_jumper  = machine_get_default_jumpered_ecp_dma(machine);

    jumpered_internal_ecp_dma = ini_section_get_int(cat, "jumpered_internal_ecp_dma", def_jumper);

    if (!has_jumpers || (jumpered_internal_ecp_dma == def_jumper))
        ini_section_delete_var(cat, "jumpered_internal_ecp_dma");
    else if (has_jumpers && !(machine_has_jumpered_ecp_dma(machine, jumpered_internal_ecp_dma))) {
        jumpered_internal_ecp_dma = def_jumper;
        ini_section_delete_var(cat, "jumpered_internal_ecp_dma");
    }

    int has_serial_board = 0;

    p = ini_section_get_string(cat, "serial_board", NULL);
    if (p != NULL) {
        serial_board_type = serial_board_get_from_internal_name(p);
        has_serial_board   = 1;
    } else
        serial_board_type = 0;

    for (int c = 0; c < (SERIAL_MAX - 1); c++) {
        sprintf(temp, "serial%d_enabled", c + 1);
        com_ports[c].enabled = !!ini_section_get_int(cat, temp, serial_default_enabled(c));

        /* Get old serial passthrough enable. */
        sprintf(temp, "serial%d_passthrough_enabled", c + 1);
        int old_enable = ini_section_get_int(cat, temp, 0);
        ini_section_delete_var(cat, temp);

        /* Migrate serial passthrough device settings. */
        sprintf(temp, "Serial Passthrough Device #%i", c + 1);
        ini_section_t cat2 = ini_find_section(config, temp);
        if (!cat2) {
            sprintf(temp, "Serial Passthrough #%i", c + 1); /* as of 8699 */
            cat2 = ini_find_section(config, temp);
        }
        int old_mode = ini_section_get_int(cat2, "mode", -1);
        if (old_mode >= 3) { /* passthrough (4 on 5.3 Windows due to enum mistake, 3 otherwise) */
            sprintf(temp, "Serial Passthrough (COM) #%i", c + 1);
            ini_rename_section(cat2, temp);
            ini_section_delete_var(cat2, "mode");
            p = ini_section_get_string(cat2, "host_serial_path", "");
            if (p[0])
                ini_section_set_string(cat2, "path", p);
            p = "serial_passthrough";
        } else { /* pipe/pty */
#ifdef _WIN32
            sprintf(temp, "Named Pipe (COM) #%i", c + 1);
            ini_rename_section(cat2, temp);
            if (old_enable || (old_mode >= 0) || cat2)
                ini_set_int(config, temp, "mode", (old_mode == 1) ? CHAR_PIPE_MODE_CLIENT : CHAR_PIPE_MODE_SERVER);
            p = ini_section_get_string(cat2, "named_pipe", (old_enable || (old_mode >= 0) || cat2) ? "\\\\.\\pipe\\86Box\\test" : ""); /* use old default path if there's any evidence of passthrough having been enabled */
            if (p[0])
                ini_set_string(config, temp, "path", p); /* create section if not present */
            p = "pipe";
#else
            sprintf(temp, "Virtual Console (COM) #%i", c + 1);
            ini_rename_section(cat2, temp);
            if (old_enable || (old_mode >= 0) || cat2)
                ini_set_int(config, temp, "mode", CHAR_STDIO_MODE_PTY);
            p = "stdio";
#endif
        }

        /* Clean up old serial passthrough device settings. */
        ini_section_delete_var(cat2, "host_serial_path");
        ini_section_delete_var(cat2, "named_pipe");
        ini_section_delete_var(cat2, "data_bits");
        ini_section_delete_var(cat2, "stop_bits");
        ini_section_delete_var(cat2, "baudrate");

        /* Migrate old serial passthrough enable. */
        sprintf(temp, "serial%d_device", c + 1);
        if (old_enable)
            ini_section_set_string(cat, temp, p);
        else
            p = ini_section_get_string(cat, temp, "none");
        com_ports[c].device = config_known(char_get_from_internal_name(p, DEVICE_COM), STRING_UNSUPPORTED_SERIAL, p);
    }

    /* PC-98 configurations from before the Serial Board option fitted the
       PC-9861K whenever COM2 or COM3 was enabled. */
    if (machine_has_bus(machine, MACHINE_PC98)) {
        const device_t *machine_dev = machine_get_device(machine);

        if (!has_serial_board && (com_ports[1].enabled || com_ports[2].enabled))
            serial_board_type = serial_board_get_from_internal_name("pc9861k");

        if (machine_dev != NULL) {
            static const char *const old_keys[] = {
                "pc9861k_ch2_irq", "pc9861k_ch2_baud",
                "pc9861k_ch3_irq", "pc9861k_ch3_baud"
            };
            static const char *const new_keys[] = {
                "ch2_irq", "ch2_baud", "ch3_irq", "ch3_baud"
            };

            for (int i = 0; i < 4; i++) {
                const int val = config_get_int((char *) machine_dev->name, (char *) old_keys[i], -1);

                if (val >= 0) {
                    if (config_get_string((char *) pc9861k_device.name, (char *) new_keys[i], NULL) == NULL)
                        config_set_int((char *) pc9861k_device.name, (char *) new_keys[i], val);
                    config_delete_var((char *) machine_dev->name, (char *) old_keys[i]);
                }
            }
        }
    }

    for (int c = 0; c < PARALLEL_MAX; c++) {
        sprintf(temp, "lpt%d_enabled", c + 1);
        lpt_ports[c].enabled = !!ini_section_get_int(cat, temp, (c == 0) ? 1 : 0);

        sprintf(temp, "lpt%d_device", c + 1);
        p = ini_section_get_string(cat, temp, "none");
        if (!strcmp(p, "plip")) {
            /* Migrate old separate LPT PLIP device. */
            int plip_num = network_card_get_from_internal_name(p);
            for (int d = 0; d < NET_CARD_MAX; d++) {
                if (net_cards_conf[d].device_num == plip_num) {
                    sprintf(temp, "%s #%i", plip_device.name, d + 1);
                    ini_set_int(config, temp, "port", c);
                    break;
                }
            }
            lpt_ports[c].device = 0;
        } else {
            lpt_ports[c].device = config_known(char_get_from_internal_name(!strcmp(p, "lpt_loopback") ? "loopback" : p, DEVICE_LPT),
                                               STRING_UNSUPPORTED_PARALLEL, p);
        }
    }

    p             = ini_section_get_string(cat, "usb_card", "none");
    usb_card_type = usb_card_get_from_internal_name(p);
    p             = ini_section_get_string(cat, "usb_hub", "none");
    usb_hub_type  = usb_hub_get_from_internal_name(p);
    p             = ini_section_get_string(cat, "usb_msd", "none");
    usb_msd_type  = usb_msd_get_from_internal_name(p);

    for (int i = 0; i < USB_SLOTS; i++) {
        sprintf(temp, "%s_connected", usb_slot_internal_name(i));
        usb_slot_want(i, !!ini_section_get_int(cat, temp, 1));
        sprintf(temp, "%s_port", usb_slot_internal_name(i));
        usb_slot_set_port(i, ini_section_get_string(cat, temp, ""));
    }

#if 0
// TODO: Load
    for (c = 0; c < GAMEPORT_MAX; c++) {
        sprintf(temp, "gameport%d_enabled", c + 1);
        game_ports[c].enabled = !!ini_section_get_int(cat, temp, (c == 0) ? 1 : 0);

        sprintf(temp, "gameport%d_device", c + 1);
        p                   = ini_section_get_string(cat, temp, "none");
        game_ports[c].device = config_known(gameport_get_from_internal_name(p), STRING_UNSUPPORTED_GAMEPORT, p);
    }

    for (uint8_t c = 0; c < GAMEPORT_MAX; c++) {
        sprintf(temp, "gameport%d_type", c);

        p              = ini_section_get_string(cat, temp, "none");
        gameport_type[c] = config_known(gameport_get_from_internal_name(p), STRING_UNSUPPORTED_GAMEPORT, p);

        if (!strcmp(p, "none"))
            ini_section_delete_var(cat, temp);
    }
#endif
}

static char *
memrmem(char *src, char *start, char *what)
{
    if ((src == NULL) || (what == NULL))
        return NULL;

    while (1) {
        if (memcmp(src, what, strlen(what)) == 0)
            return src;
        src--;
        if (src < start)
            return NULL;
    }
}

static int
load_image_file(char *dest, char *p, uint8_t *ui_wp)
{
    char *prefix = "";
    int   ret    = 0;
    char *slash  = NULL;
    char *above  = NULL;
    char *above2 = NULL;
    char *use    = NULL;

    if ((slash = memrmem(usr_path + strlen(usr_path) - 2, usr_path, "/")) != NULL) {
        slash++;
        above = (char *) calloc(1, slash - usr_path + 1);
        memcpy(above, usr_path, slash - usr_path);

        if ((slash = memrmem(above + strlen(above) - 2, above, "/")) != NULL) {
            slash++;
            above2 = (char *) calloc(1, slash - above + 1);
            memcpy(above2, above, slash - above);
        }
    }

    if (strstr(p, "wp://") == p) {
        p += 5;
        prefix = "wp://";
        if (ui_wp != NULL)
            *ui_wp = 1;
    } else if (strstr(p, "hsf://") == p) {
        p += 6;
        prefix = "hsf://";
    } else if (strstr(p, "udf://") == p) {
        p += 6;
        prefix = "udf://";
    } else if ((ui_wp != NULL) && *ui_wp)
        prefix = "wp://";

    if (strstr(p, "ioctl://") == p) {
        if (strlen(p) > (MAX_IMAGE_PATH_LEN - 11))
            ret = 1;
        else
            snprintf(dest, MAX_IMAGE_PATH_LEN, "%s", p);

        if (above2 != NULL)
            free(above2);

        if (above != NULL)
            free(above);

        return ret;
    }

    if (memcmp(p, "<exe_path>/", strlen("<exe_path>/")) == 0) {
        if ((strlen(prefix) + strlen(exe_path) + strlen(path_get_slash(exe_path)) + strlen(p + strlen("<exe_path>/"))) >
            (MAX_IMAGE_PATH_LEN - 11))
            ret = 1;
        else
            snprintf(dest, MAX_IMAGE_PATH_LEN, "%s%s%s%s", prefix, exe_path, path_get_slash(exe_path),
                     p + strlen("<exe_path>/"));
    } else if (memcmp(p, "../../", strlen("../../")) == 0) {
        use = (above2 == NULL) ? usr_path : above2;
        if ((strlen(prefix) + strlen(use) + strlen(path_get_slash(use)) + strlen(p + strlen("../../"))) >
            (MAX_IMAGE_PATH_LEN - 11))
            ret = 1;
        else
            snprintf(dest, MAX_IMAGE_PATH_LEN, "%s%s%s%s", prefix, use, path_get_slash(use), p + strlen("../../"));
    } else if (memcmp(p, "../", strlen("../")) == 0) {
        use = (above == NULL) ? usr_path : above;
        if ((strlen(prefix) + strlen(use) + strlen(path_get_slash(use)) + strlen(p + strlen("../"))) >
            (MAX_IMAGE_PATH_LEN - 11))
            ret = 1;
        else
            snprintf(dest, MAX_IMAGE_PATH_LEN, "%s%s%s%s", prefix, use, path_get_slash(use), p + strlen("../"));
    } else if (path_abs(p)) {
        if ((strlen(prefix) + strlen(p)) > (MAX_IMAGE_PATH_LEN - 11))
            ret = 1;
        else
            snprintf(dest, MAX_IMAGE_PATH_LEN, "%s%s", prefix, p);
    } else {
        if ((strlen(prefix) + strlen(usr_path) + strlen(path_get_slash(usr_path)) + strlen(p)) > (MAX_IMAGE_PATH_LEN - 11))
            ret = 1;
        else
            snprintf(dest, MAX_IMAGE_PATH_LEN, "%s%s%s%s", prefix, usr_path, path_get_slash(usr_path), p);
    }

    path_normalize(dest);

    if (above2 != NULL)
        free(above2);

    if (above != NULL)
        free(above);

    return ret;
}

/* Restores the playlist that the image of a drive is from; drive is "fdd" or "cdrom", as in the keys.
   Call it after the image itself was loaded. */
static void
load_playlist(ini_section_t cat, const char *drive, media_kind_t kind, int id)
{
    char  temp[512];
    char  fn[MAX_IMAGE_PATH_LEN] = { 0 };
    char *p;
    int   index;

    snprintf(temp, sizeof(temp), "%s_%02i_playlist_index", drive, id + 1);
    index = ini_section_get_int(cat, temp, 0);

    snprintf(temp, sizeof(temp), "%s_%02i_playlist", drive, id + 1);
    p = ini_section_get_string(cat, temp, "");
    if ((p[0] != 0x00) && load_image_file(fn, p, NULL))
        fn[0] = 0x00;

    media_set_playlist(kind, id, fn, index);
}

/* Load "USB flash drives" section: which image is in which USB port, and
   the recent images. A write-protected stick's image path carries the
   wp:// prefix, as removable media images do. */
static void
load_usb_flash_drives(void)
{
    ini_section_t cat = ini_find_section(config, "USB flash drives");
    char         *p;
    char         *port;
    char          temp[512];
    char          fn[MAX_IMAGE_PATH_LEN];
    uint8_t       wp;

    usb_flash_cfg_clear();

    for (int c = 0; c < USB_PORTS_MAX; c++) {
        sprintf(temp, "usb_flash_%02i_port", c + 1);
        port = ini_section_get_string(cat, temp, "");
        sprintf(temp, "usb_flash_%02i_fn", c + 1);
        p = ini_section_get_string(cat, temp, "");
        if ((port[0] == 0x00) || (p[0] == 0x00) || !strcmp(p, usr_path))
            continue;

        if (load_image_file(fn, p, NULL))
            fatal("Configuration: Length of usb_flash_%02i_fn is more than %i\n", c + 1, MAX_IMAGE_PATH_LEN - 1);

        wp = 0;
        if (strstr(fn, "wp://") == fn) {
            memmove(fn, fn + 5, strlen(fn + 5) + 1);
            wp = 1;
        }
        usb_flash_cfg_set(c, port, fn, wp);
    }

    for (int i = 0; i < MAX_PREV_IMAGES; i++) {
        sprintf(temp, "usb_flash_image_history_%02i", i + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p == NULL)
            continue;
        if (load_image_file(fn, p, NULL))
            fatal("Configuration: Length of usb_flash_image_history_%02i is more than %i\n", i + 1, MAX_IMAGE_PATH_LEN - 1);
        usb_flash_history_set(i, fn);
    }
}

/* Load "Storage Controllers" section. */
static void
load_storage_controllers(void)
{
    ini_section_t cat = ini_find_section(config, "Storage controllers");
    ini_section_t migration_cat;
    char         *p;
    char          temp[512];
    int           min = 0;

    for (int c = min; c < SCSI_CARD_MAX; c++) {
        sprintf(temp, "scsicard_%d", c + 1);

        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL) {
            /* The Adaptec AIC-7xxx cards that became models of one entry. */
            const char *aic = aic_config_migrate(p, c + 1);

            if (aic != NULL) {
                ini_section_set_string(cat, temp, aic);
                p = ini_section_get_string(cat, temp, NULL);
            }
            scsi_card_current[c] = config_known(scsi_card_get_from_internal_name(p), STRING_UNSUPPORTED_SCSI, p);
        } else
            scsi_card_current[c] = SCSI_CARD_NONE;
    }

    p = ini_section_get_string(cat, "fdc", NULL);
#if 1
    if (p != NULL)
        fdc_current[0] = config_known(fdc_card_get_from_internal_name(p), STRING_UNSUPPORTED_FDC, p);
    else
        fdc_current[0] = FDC_INTERNAL;
#else
    int free_p = 0;

    if (p == NULL) {
        if (machine_has_flags(machine, MACHINE_FDC)) {
            p = (char *) malloc((strlen("internal") + 1) * sizeof(char));
            strcpy(p, "internal");
        } else {
            p = (char *) malloc((strlen("none") + 1) * sizeof(char));
            strcpy(p, "none");
        }
        free_p = 1;
    }

    fdc_current[0] = fdc_card_get_from_internal_name(p);

    if (free_p) {
        free(p);
        p = NULL;
        free_p = 0;
    }
#endif

    for (int c = min; c < HDC_MAX; c++) {
        sprintf(temp, "hdc_%d", c + 1);

        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL) {
            /* The integrated ESDI controller became a planar device, so a config
               that picked this from the list now means the Internal controller. */
            const char *hdc_name = !strcmp(p, "esdi_integrated_mca") ? "internal" : p;

            hdc_current[c] = config_known(hdc_get_from_internal_name(hdc_name), STRING_UNSUPPORTED_HDC, hdc_name);
        } else
            hdc_current[c] = -1;
    }

    /* Backwards compatibility for single HDC and standalone tertiary/quaternary IDE from v4.2 and older. */
    const char *legacy_cards[] = { NULL, "ide_ter", "ide_qua" };
    p = ini_section_get_string(cat, "hdc", NULL);
    for (int i = !(p || machine_has_flags_64(machine, MACHINE_HDC)), j = 0; i < (sizeof(legacy_cards) / sizeof(legacy_cards[0])); i++) {
        if (!legacy_cards[i] || (ini_section_get_int(cat, legacy_cards[i], 0) == 1)) {
            /* Migrate to the first available HDC slot. */
            for (; j < (sizeof(hdc_current) / sizeof(hdc_current[0])); j++) {
                if (hdc_current[j] == -1) {
                    if (!legacy_cards[i]) {
                        if (!p) {
                            if ((j == 0) && machine_has_flags_64(machine, MACHINE_HDC))
                                hdc_current[j] = 1;
                            else
                                hdc_current[j] = 0;
                        } else if (!strcmp(p, "xtide_plus")) {
                            hdc_current[j] = hdc_get_from_internal_name("xtide");
                            sprintf(temp, "PC/XT XTIDE #%i", j + 1);
                            migration_cat = ini_find_or_create_section(config, temp);
                            ini_section_set_string(migration_cat, "bios", "xt_plus");
                        } else if (!strcmp(p, "xtide_at_386")) {
                            hdc_current[j] = hdc_get_from_internal_name("xtide_at");
                            sprintf(temp, "PC/AT XTIDE #%i", j + 1);
                            migration_cat = ini_find_or_create_section(config, temp);
                            ini_section_set_string(migration_cat, "bios", "at_386");
                        } else {
                            hdc_current[j] = config_known(hdc_get_from_internal_name(p), STRING_UNSUPPORTED_HDC, p);
                        }
                    } else {
                        hdc_current[j] = hdc_get_from_internal_name(legacy_cards[i]);
                    }
                    break;
                }
            }
        }
    }
    ini_section_delete_var(cat, "hdc");

    /* Apply the PC-98 card compatibility check after migrating legacy HDC keys. */
    for (int c = min; c < HDC_MAX; c++) {
        if (hdc_current[c] == -1) {
            if ((c == 0) && machine_has_flags_64(machine, MACHINE_HDC))
                hdc_current[c] = 1;
            else
                hdc_current[c] = 0;
        } else if (hdc_current[c] > HDC_INTERNAL && IS_ARCH(machine, MACHINE_PC98) &&
                   !device_is_valid(hdc_get_device(hdc_current[c]), machine))
            hdc_current[c] = HDC_NONE;
    }

    p = ini_section_get_string(cat, "cdrom_interface", NULL);
    if (p != NULL)
        cdrom_interface_current = config_known(cdrom_interface_get_from_internal_name(p), STRING_UNSUPPORTED_CDROM_INTERFACE, p);

    ide_turbo = !!ini_section_get_int(cat, "ide_turbo", 0);

    /* The floppy tape is configured from the Tape drives tab now; the old
       keys are stale and get cleaned up. */
    ini_section_delete_var(cat, "floppy_tape_enabled");
    ini_section_delete_var(cat, "floppy_tape_unit");
    ini_section_delete_var(cat, "floppy_tape_file");

    if (machine_has_bus(machine, MACHINE_BUS_CASSETTE))
        cassette_enable = !!ini_section_get_int(cat, "cassette_enabled", 0);
    else
        cassette_enable = 0;

    cassette_ui_writeprot = !!ini_section_get_int(cat, "cassette_writeprot", 0);
    ini_section_delete_var(cat, "cassette_writeprot");

    p = ini_section_get_string(cat, "cassette_file", "");

    if (!strcmp(p, usr_path))
        p[0] = 0x00;

    if (p[0] != 0x00) {
        if (load_image_file(cassette_fname, p, (uint8_t *) &cassette_ui_writeprot))
            fatal("Configuration: Length of cassette_file is more than 511\n");
    }

    p = ini_section_get_string(cat, "cassette_mode", "load");
    if (strlen(p) > 511)
        fatal("Configuration: Length of cassette_mode is more than 511\n");
    else
        strncpy(cassette_mode, p, 511);

    for (int i = 0; i < MAX_PREV_IMAGES; i++) {
        cassette_image_history[i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
        sprintf(temp, "cassette_image_history_%02i", i + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p) {
            if (load_image_file(cassette_image_history[i], p, NULL))
                fatal("Configuration: Length of cassette_image_history_%02i is more "
                      "than %i\n", i + 1, MAX_IMAGE_PATH_LEN - 1);
        }
    }
    cassette_pos          = ini_section_get_int(cat, "cassette_position", 0);
    if (!cassette_pos)
        ini_section_delete_var(cat, "cassette_position");
    cassette_srate        = ini_section_get_int(cat, "cassette_srate", 44100);
    if (cassette_srate == 44100)
        ini_section_delete_var(cat, "cassette_srate");
    cassette_append       = !!ini_section_get_int(cat, "cassette_append", 0);
    if (!cassette_append)
        ini_section_delete_var(cat, "cassette_append");
    cassette_pcm          = ini_section_get_int(cat, "cassette_pcm", 0);
    if (!cassette_pcm)
        ini_section_delete_var(cat, "cassette_pcm");

    if (!cassette_enable) {
        ini_section_delete_var(cat, "cassette_file");
        ini_section_delete_var(cat, "cassette_mode");
        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "cassette_image_history_%02i", i + 1);
            ini_section_delete_var(cat, temp);
        }
        ini_section_delete_var(cat, "cassette_position");
        ini_section_delete_var(cat, "cassette_srate");
        ini_section_delete_var(cat, "cassette_append");
        ini_section_delete_var(cat, "cassette_pcm");
        ini_section_delete_var(cat, "cassette_ui_writeprot");
    }

    for (int c = 0; c < CART_NUM; c++) {
        sprintf(temp, "cartridge_%02i_fn", c + 1);
        p = ini_section_get_string(cat, temp, "");

        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(cart_fns[c], p, NULL))
                fatal("Configuration: Length of cartridge_%02i_fn is more than 511\n", c + 1);
        }

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            cart_image_history[c][i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
            sprintf(temp, "cartridge_%02i_image_history_%02i", c + 1, i + 1);
            p = ini_section_get_string(cat, temp, NULL);
            if (p) {
                if (load_image_file(cart_image_history[c][i], p, NULL))
                    fatal("Configuration: Length of cartridge_%02i_image_history_%02i "
                          "is more than %i\n", c + 1, i + 1, MAX_IMAGE_PATH_LEN - 1);
            }
        }
    }
}

/* Load "Hard Disks" section. */
static void
load_hard_disks(void)
{
    ini_section_t cat = ini_find_section(config, "Hard disks");
    char          temp[512];
    char          tmp2[512];
    char          s[512];
    char         *p;
    uint32_t      max_spt;
    uint32_t      max_hpc;
    uint32_t      max_tracks;
    uint32_t      board = 0;
    uint32_t      dev = 0;

    hdd_audio_load_profiles();

    memset(temp, '\0', sizeof(temp));
    for (uint8_t c = 0; c < HDD_NUM; c++) {
        sprintf(temp, "hdd_%02i_parameters", c + 1);
        p = ini_section_get_string(cat, temp, "0, 0, 0, 0, none");
        sscanf(p, "%u, %u, %u, %i, %s",
               &hdd[c].spt, &hdd[c].hpc, &hdd[c].tracks, (int *) &hdd[c].wp, s);

        hdd[c].bus_type = hdd_string_to_bus(s, 0);
        memset(hdd[c].custom_vendor, 0, sizeof(hdd[c].custom_vendor));
        memset(hdd[c].custom_model, 0, sizeof(hdd[c].custom_model));
        memset(hdd[c].custom_version, 0, sizeof(hdd[c].custom_version));
        sprintf(temp, "hdd_%02i_vendor", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p)
            strncpy(hdd[c].custom_vendor, p, sizeof(hdd[c].custom_vendor) - 1);
        sprintf(temp, "hdd_%02i_model", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p)
            strncpy(hdd[c].custom_model, p, sizeof(hdd[c].custom_model) - 1);
        sprintf(temp, "hdd_%02i_revision", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p)
            strncpy(hdd[c].custom_version, p, sizeof(hdd[c].custom_version) - 1);
        switch (hdd[c].bus_type) {
            default:
            case HDD_BUS_DISABLED:
                max_spt = max_hpc = max_tracks = 0;
                break;

            case HDD_BUS_MFM:
                max_spt    = 26; /* 26 for RLL */
                max_hpc    = 15;
                max_tracks = 2047;
                break;

            case HDD_BUS_SASI:
                /* Host-image CHS only.  The PC-9801-27 wrapper
                 * supplies the guest-visible SASI geometry. */
                max_spt    = 255;
                max_hpc    = 255;
                max_tracks = 266305;
                break;

            case HDD_BUS_XTA:
                max_spt    = 63;
                max_hpc    = 16;
                max_tracks = 1023;
                break;

            case HDD_BUS_ESDI:
                max_spt    = 99;
                max_hpc    = 16;
                max_tracks = 266305;
                break;

            case HDD_BUS_IDE:
            case HDD_BUS_LPT:
                max_spt    = 255;
                max_hpc    = 255;
                max_tracks = 266305;
                break;

            case HDD_BUS_SCSI:
            case HDD_BUS_ATAPI:
                max_spt    = 255;
                max_hpc    = 255;
                max_tracks = 266305;
                break;
        }

        /* Cutting the geometry makes the disk smaller than configured, so say so. */
        if ((hdd[c].bus_type != HDD_BUS_DISABLED) &&
            ((hdd[c].spt > max_spt) || (hdd[c].hpc > max_hpc) || (hdd[c].tracks > max_tracks)))
            pclog("Hard disk %i: geometry %u/%u/%u (C/H/S) is over the %s limits and was cut to %u/%u/%u; "
                  "the disk is smaller than configured\n",
                  c + 1, hdd[c].tracks, hdd[c].hpc, hdd[c].spt, hdd_bus_to_string(hdd[c].bus_type, 0),
                  MIN(hdd[c].tracks, max_tracks), MIN(hdd[c].hpc, max_hpc), MIN(hdd[c].spt, max_spt));
        if (hdd[c].spt > max_spt)
            hdd[c].spt = max_spt;
        if (hdd[c].hpc > max_hpc)
            hdd[c].hpc = max_hpc;
        if (hdd[c].tracks > max_tracks)
            hdd[c].tracks = max_tracks;

        sprintf(temp, "hdd_%02i_speed", c + 1);
        switch (hdd[c].bus_type) {
            case HDD_BUS_IDE:
            case HDD_BUS_ESDI:
            case HDD_BUS_ATAPI:
            case HDD_BUS_SCSI:
            case HDD_BUS_LPT:
                sprintf(tmp2, "1997_5400rpm");
                break;
            default:
                sprintf(tmp2, "ramdisk");
                break;
        }
        p                   = ini_section_get_string(cat, temp, tmp2);
        hdd[c].speed_preset = hdd_preset_get_from_internal_name(p);

        /* Audio Profile */
        sprintf(temp, "hdd_%02i_audio", c + 1);
        p = ini_section_get_string(cat, temp, "none");
        hdd[c].audio_profile = hdd_audio_get_profile_by_internal_name(p);

        /* MFM/RLL */
        sprintf(temp, "hdd_%02i_mfm_channel", c + 1);
        if (hdd[c].bus_type == HDD_BUS_MFM)
            hdd[c].mfm_channel = !!ini_section_get_int(cat, temp, c & 1);
        else
            ini_section_delete_var(cat, temp);

        /* XTA */
        sprintf(temp, "hdd_%02i_xta_channel", c + 1);
        if (hdd[c].bus_type == HDD_BUS_XTA)
            hdd[c].xta_channel = !!ini_section_get_int(cat, temp, c & 1);
        else
            ini_section_delete_var(cat, temp);

        /* SASI */
        sprintf(temp, "hdd_%02i_sasi_channel", c + 1);
        if (hdd[c].bus_type == HDD_BUS_SASI)
            hdd[c].sasi_channel = !!ini_section_get_int(cat, temp, c & 1);
        else
            ini_section_delete_var(cat, temp);

        /* ESDI */
        sprintf(temp, "hdd_%02i_esdi_channel", c + 1);
        if (hdd[c].bus_type == HDD_BUS_ESDI)
            hdd[c].esdi_channel = !!ini_section_get_int(cat, temp, c & 1);
        else
            ini_section_delete_var(cat, temp);

        /* IDE */
        sprintf(temp, "hdd_%02i_ide_channel", c + 1);
        if ((hdd[c].bus_type == HDD_BUS_IDE) || (hdd[c].bus_type == HDD_BUS_ATAPI)) {
            sprintf(tmp2, "%u:%u", c >> 1, c & 1);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%u:%u", &board, &dev);
            if (board >= IDE_BUS_MAX)
                board = IDE_BUS_MAX - 1;
            dev &= 1;
            hdd[c].ide_channel = (board << 1) + dev;

            if (hdd[c].ide_channel >= IDE_DRIVES_MAX)
                hdd[c].ide_channel = IDE_DRIVES_MAX - 1;
        } else
            ini_section_delete_var(cat, temp);

        /* Parallel port */
        sprintf(temp, "hdd_%02i_lpt_port", c + 1);
        if (hdd[c].bus_type == HDD_BUS_LPT) {
            hdd[c].channel = ini_section_get_int(cat, temp, 0);
            if (hdd[c].channel >= PARALLEL_MAX)
                hdd[c].channel = PARALLEL_MAX - 1;
        } else
            ini_section_delete_var(cat, temp);
        sprintf(temp, "hdd_%02i_lpt_bridge", c + 1);
        if (hdd[c].bus_type == HDD_BUS_LPT) {
            p = ini_section_get_string(cat, temp, "on26");
            hdd[c].lpt_bridge = hdd_lpt_bridge_get_from_internal_name(p);
        } else
            ini_section_delete_var(cat, temp);

        /* SCSI */
        if (hdd[c].bus_type == HDD_BUS_SCSI) {
            sprintf(temp, "hdd_%02i_scsi_location", c + 1);
            sprintf(tmp2, "%01u:%02u", SCSI_BUS_MAX, c + 2);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%01u:%02u", &board, &dev);
            if (board >= SCSI_BUS_MAX) {
                /* Invalid bus - check legacy ID */
                sprintf(temp, "hdd_%02i_scsi_id", c + 1);
                hdd[c].scsi_id = ini_section_get_int(cat, temp, c + 2);

                if (hdd[c].scsi_id > 15)
                    hdd[c].scsi_id = 15;
            } else {
                board %= SCSI_BUS_MAX;
                dev &= 15;
                hdd[c].scsi_id = (board << 4) + dev;
            }
        } else {
            sprintf(temp, "hdd_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);
        }

        sprintf(temp, "hdd_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        memset(hdd[c].fn, 0x00, sizeof(hdd[c].fn));
        sprintf(temp, "hdd_%02i_fn", c + 1);
        p = ini_section_get_string(cat, temp, "");

        /*
         * NOTE:
         * When loading differencing VHDs, the absolute path is required.
         * So we should not convert absolute paths to relative. -sards
         */
        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(hdd[c].fn, p, NULL))
                fatal("Configuration: Length of hdd_%02i_fn is more than 511\n", c + 1);
        }

#if defined(ENABLE_CONFIG_LOG) && (ENABLE_CONFIG_LOG == 2)
        if (*p != '\0')
            config_log("HDD%d: %s\n", c, hdd[c].fn);
#endif

        sprintf(temp, "hdd_%02i_vhd_blocksize", c + 1);
        hdd[c].vhd_blocksize = ini_section_get_int(cat, temp, 0);

        sprintf(temp, "hdd_%02i_vhd_parent", c + 1);
        p = ini_section_get_string(cat, temp, "");
        strncpy(hdd[c].vhd_parent, p, sizeof(hdd[c].vhd_parent) - 1);

        /* QCOW2: an external data file the user allowed outside the image's
           directory, and whether writes are ordered on stable storage. */
        sprintf(temp, "hdd_%02i_qcow2_data_file", c + 1);
        p = ini_section_get_string(cat, temp, "");
        strncpy(hdd[c].qcow2_data_file, p, sizeof(hdd[c].qcow2_data_file) - 1);

        sprintf(temp, "hdd_%02i_safe_writes", c + 1);
        hdd[c].safe_writes = ini_section_get_int(cat, temp, 0) ? 1 : 0;

        sprintf(temp, "hdd_%02i_create_psflux", c + 1);
        const int legacy_create = ini_section_get_int(cat, temp, 0);
        sprintf(temp, "hdd_%02i_create_86d", c + 1);
        hdd[c].create_86d = (hdd[c].bus_type == HDD_BUS_MFM) &&
                            (ini_section_get_int(cat, temp, legacy_create) == 1);

        /* Raw device flag - when set, path is treated as block device */
        sprintf(temp, "hdd_%02i_raw_device", c + 1);
        hdd[c].raw_device = ini_section_get_int(cat, temp, 0) ? 1 : 0;

        /* If disk is empty or invalid, mark it for deletion. */
        if (!hdd_is_valid(c)) {
            sprintf(temp, "hdd_%02i_parameters", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_mfm_channel", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_xta_channel", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_sasi_channel", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_esdi_channel", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_lpt_port", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_lpt_bridge", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "hdd_%02i_fn", c + 1);
            ini_section_delete_var(cat, temp);
        }
    }
}

/* Load "Floppy and CD-ROM Drives" section. */
static void
load_floppy_and_cdrom_drives(void)
{
    ini_section_t cat = ini_find_section(config, "Floppy and CD-ROM drives");
    char          temp[512];
    char          tmp2[512];
    char         *p;
    char          s[512];
    unsigned int  board = 0;
    unsigned int  dev = 0;
    int           c;
    int           d;
    int           count = cdrom_get_type_count();

#ifndef DISABLE_FDD_AUDIO
    fdd_audio_load_profiles();
#endif

    memset(temp, 0x00, sizeof(temp));
    for (c = 0; c < FDD_NUM; c++) {
        fdd_drive_t *drv = &drives[c];
        sprintf(temp, "fdd_%02i_type", c + 1);

        p = ini_section_get_string(cat, temp, (c < 2) ? "525_2dd" : "none");
        if (!strcmp(p, "525_2hd_ps2"))
            d = fdd_get_from_internal_name("525_2hd");
        else if (!strcmp(p, "35_2hd_ps2"))
            d = fdd_get_from_internal_name("35_2hd");
        else if (!strcmp(p, "35_2hd_nec"))
            d = fdd_get_from_internal_name("35_2hd_3mode");
        else
            d = fdd_get_from_internal_name(p);
        fdd_set_type(&drives[c], d);
        if (fdd_get_type(&drives[c]) > 13)
            fdd_set_type(&drives[c], 13);

        sprintf(temp, "fdd_%02i_writeprot", c + 1);
        drv->read_only = !!ini_section_get_int(cat, temp, 0);
        if (drv->read_only == 0)
            ini_section_delete_var(cat, temp);

        sprintf(temp, "fdd_%02i_fn", c + 1);
        p = ini_section_get_string(cat, temp, "");

        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(drv->image_path, p, (uint8_t *) &drv->read_only))
                fatal("Configuration: Length of fdd_%02i_fn is more than 511\n", c + 1);
        }

#if defined(ENABLE_CONFIG_LOG) && (ENABLE_CONFIG_LOG == 2)
        if (*p != '\0')
            config_log("Floppy%d: %s\n", c, drv->image_path);
#endif

        sprintf(temp, "fdd_%02i_turbo", c + 1);
        fdd_set_turbo(&drives[c], !!ini_section_get_int(cat, temp, 0));
        sprintf(temp, "fdd_%02i_check_bpb", c + 1);
        fdd_set_check_bpb(&drives[c], !!ini_section_get_int(cat, temp, 1));

        /* Check whether each value is default, if yes, delete it so that only
           non-default values will later be saved. */
        if (fdd_get_type(&drives[c]) == ((c < 2) ? 2 : 0)) {
            sprintf(temp, "fdd_%02i_type", c + 1);
            ini_section_delete_var(cat, temp);
        }
        if (strlen(drv->image_path) == 0) {
            sprintf(temp, "fdd_%02i_fn", c + 1);
            ini_section_delete_var(cat, temp);
        }
        if (fdd_get_turbo(&drives[c]) == 0) {
            sprintf(temp, "fdd_%02i_turbo", c + 1);
            ini_section_delete_var(cat, temp);
        }
        if (fdd_get_check_bpb(&drives[c]) == 1) {
            sprintf(temp, "fdd_%02i_check_bpb", c + 1);
            ini_section_delete_var(cat, temp);
        }
        sprintf(temp, "fdd_%02i_audio", c + 1);
#ifndef DISABLE_FDD_AUDIO
        p = ini_section_get_string(cat, temp, "none");
        if (!strcmp(p, "panasonic"))
            d = fdd_audio_get_profile_by_internal_name("panasonic_ju4755_40t");
        else
            d = fdd_audio_get_profile_by_internal_name(p);
        fdd_set_audio_profile(&drives[c], d);
#else
        fdd_set_audio_profile(&drives[c], 0);
#endif

        sprintf(temp, "fdd_%02i_host_device", c + 1);
        p = ini_section_get_string(cat, temp, "");
        fdd_set_host_device(&drives[c], p);

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            drv->image_history[i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
            sprintf(temp, "fdd_%02i_image_history_%02i", c + 1, i + 1);
            p = ini_section_get_string(cat, temp, NULL);
            if (p) {
                if (load_image_file(drv->image_history[i], p, NULL))
                    fatal("Configuration: Length of fdd_%02i_image_history_%02i is more "
                          "than %i\n", c + 1, i + 1, MAX_IMAGE_PATH_LEN - 1);
            }
        }

        load_playlist(cat, "fdd", MEDIA_FLOPPY, c);
    }

    floppy_ioctl_set_buffering(ini_section_get_int(cat, "fdd_host_buffering", 1));

    memset(temp, 0x00, sizeof(temp));
    for (c = 0; c < CDROM_NUM; c++) {
        sprintf(temp, "cdrom_%02i_host_drive", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "cdrom_%02i_parameters", c + 1);
        d = 0;
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL)
            sscanf(p, "%01u, %s", &d, s);
        else if (c == 0)
            /* If this is the first drive, unmute the audio. */
            sscanf("1, none", "%01u, %s", &d, s);
        else
            sscanf("0, none", "%01u, %s", &d, s);
        cdrom[c].sound_on = d;
        cdrom[c].bus_type = hdd_string_to_bus(s, 1);

        sprintf(temp, "cdrom_%02i_speed", c + 1);
        cdrom[c].speed = ini_section_get_int(cat, temp, 8);

        sprintf(temp, "cdrom_%02i_dvd_speed", c + 1);
        cdrom[c].dvd_speed = ini_section_get_int(cat, temp, 2);

        sprintf(temp, "cdrom_%02i_hd_speed", c + 1);
        cdrom[c].hd_speed = ini_section_get_int(cat, temp, 1);

        sprintf(temp, "cdrom_%02i_restricted_capacity", c + 1);
        cdrom[c].restricted_capacity = ini_section_get_int(cat, temp, 1);

        sprintf(temp, "cdrom_%02i_no_check", c + 1);
        cdrom[c].no_check = ini_section_get_int(cat, temp, 0);

        sprintf(temp, "cdrom_%02i_type", c + 1);
        p = ini_section_get_string(cat, temp, cdrom[c].bus_type == CDROM_BUS_SONY ? "sony_cdu31a" :
                                       cdrom[c].bus_type == CDROM_BUS_CM100 ? "philips_cm100" :
                                       cdrom[c].bus_type == CDROM_BUS_PHILIPS ? "philips_cm205" :
                                       cdrom[c].bus_type == CDROM_BUS_HITACHI ? "hitachi_1503s" :
                                       cdrom[c].bus_type == CDROM_BUS_MKE ? "cr563" : "86cd");
        /* TODO: Configuration migration, remove when no longer needed. */
        int cdrom_type = cdrom_get_from_internal_name(!strcmp(p, "goldstar") ? "goldstar_r560b" : p);
        if (cdrom_type == -1) {
            cdrom_type = cdrom_get_from_name(p);
            if (cdrom_type == -1)
                cdrom_set_type(c, cdrom_get_from_internal_name("86cd"));
            else
                cdrom_set_type(c, cdrom_type);
        } else
            cdrom_set_type(c, cdrom_type);
        if (cdrom_get_type(c) >= count)
            cdrom_set_type(c, count - 1);
        if (!strcmp(p, "86cd"))
            ini_section_delete_var(cat, temp);

        /* Default values, needed for proper operation of the Settings dialog. */
        cdrom[c].mke_channel = cdrom[c].ide_channel = cdrom[c].scsi_device_id = c & 3;

        if (cdrom[c].bus_type == CDROM_BUS_MITSUMI) {
            /* Older configurations omitted the type and always reported D10. */
            if (cdrom_drive_types[cdrom_get_type(c)].bus_type != BUS_TYPE_MITSUMI)
                cdrom_set_type(c, cdrom_get_from_internal_name(CDROM_MITSUMI_DEFAULT));
            cdrom[c].speed = cdrom_get_speed(cdrom_get_type(c));
        } else if (cdrom[c].bus_type == CDROM_BUS_SONY) {
            if (cdrom_drive_types[cdrom_get_type(c)].bus_type != CDROM_BUS_SONY)
                cdrom_set_type(c, cdrom_get_from_internal_name("sony_cdu31a"));
            cdrom[c].speed = cdrom_get_speed(cdrom_get_type(c));
        } else if (cdrom[c].bus_type == CDROM_BUS_CM100) {
            cdrom_set_type(c, cdrom_get_from_internal_name("philips_cm100"));
            cdrom[c].speed = 1;
        } else if (cdrom[c].bus_type == CDROM_BUS_PHILIPS) {
            if (strcmp(cdrom_get_internal_name(cdrom[c].type), "philips_cm205ms"))
                cdrom_set_type(c, cdrom_get_from_internal_name("philips_cm205"));
            cdrom[c].speed = 1;
        } else if (cdrom[c].bus_type == CDROM_BUS_HITACHI) {
            cdrom_set_type(c, cdrom_get_from_internal_name("hitachi_1503s"));
            sprintf(temp, "cdrom_%02i_hitachi_channel", c + 1);
            cdrom[c].hitachi_channel = ini_section_get_int(cat, temp, c & 3) & 3;
        } else if (cdrom[c].bus_type == CDROM_BUS_MKE) {
            if (cdrom_drive_types[cdrom_get_type(c)].bus_type != BUS_TYPE_MKE)
                cdrom_set_type(c, cdrom_get_from_internal_name("cr563_075"));

            sprintf(temp, "cdrom_%02i_mke_channel", c + 1);
            cdrom[c].mke_channel = ini_section_get_int(cat, temp, c & 3);

            if (cdrom[c].mke_channel > 3)
                cdrom[c].mke_channel = 3;

        } else if (cdrom[c].bus_type == CDROM_BUS_ATAPI) {
            sprintf(temp, "cdrom_%02i_ide_channel", c + 1);
            sprintf(tmp2, "%u:%u", (c & 3) >> 1, (c & 3) & 1);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%u:%u", &board, &dev);
            if (board >= IDE_BUS_MAX)
                board = IDE_BUS_MAX - 1;
            dev &= 1;
            cdrom[c].ide_channel = (board << 1) + dev;

            if (cdrom[c].ide_channel >= IDE_DRIVES_MAX)
                cdrom[c].ide_channel = IDE_DRIVES_MAX - 1;
        } else if (cdrom[c].bus_type == CDROM_BUS_LPT) {
            sprintf(temp, "cdrom_%02i_lpt_port", c + 1);
            cdrom[c].res = ini_section_get_int(cat, temp, 0);

            if (cdrom[c].res >= PARALLEL_MAX)
                cdrom[c].res = PARALLEL_MAX - 1;

            /* The bridge: the BackPack unless the configuration names one. */
            sprintf(temp, "cdrom_%02i_lpt_bridge", c + 1);
            p = ini_section_get_string(cat, temp, NULL);
            cdrom[c].lpt_bridge = (p == NULL) ? HDD_LPT_BPCK : hdd_lpt_bridge_get_from_internal_name(p);
            if (!cdrom_lpt_bridge_valid(cdrom[c].lpt_bridge))
                cdrom[c].lpt_bridge = HDD_LPT_BPCK;
        } else if (cdrom[c].bus_type == CDROM_BUS_SCSI) {
            sprintf(temp, "cdrom_%02i_scsi_location", c + 1);
            sprintf(tmp2, "%01u:%02u", SCSI_BUS_MAX, c & 3);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%01u:%02u", &board, &dev);
            if (board >= SCSI_BUS_MAX) {
                /* Invalid bus - check legacy ID */
                sprintf(temp, "cdrom_%02i_scsi_id", c + 1);
                cdrom[c].scsi_device_id = ini_section_get_int(cat, temp, c & 3);

                if (cdrom[c].scsi_device_id > 15)
                    cdrom[c].scsi_device_id = 15;
            } else {
                board %= SCSI_BUS_MAX;
                dev &= 15;
                cdrom[c].scsi_device_id = (board << 4) + dev;
            }
        }

        if (cdrom[c].bus_type != CDROM_BUS_HITACHI) {
            sprintf(temp, "cdrom_%02i_hitachi_channel", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (cdrom[c].bus_type != CDROM_BUS_MKE) {
            sprintf(temp, "cdrom_%02i_mke_channel", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (cdrom[c].bus_type != CDROM_BUS_ATAPI) {
            sprintf(temp, "cdrom_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (cdrom[c].bus_type != CDROM_BUS_SCSI) {
            sprintf(temp, "cdrom_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);
        }

        sprintf(temp, "cdrom_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "cdrom_%02i_pd_one_lun", c + 1);
        cdrom[c].pd_one_lun = !!ini_section_get_int(cat, temp, 0);

        sprintf(temp, "cdrom_%02i_pd_lun_1f_quirk", c + 1);
        cdrom[c].pd_lun_1f_quirk = !!ini_section_get_int(cat, temp, 0);

        sprintf(temp, "cdrom_%02i_image_path", c + 1);
        p = ini_section_get_string(cat, temp, "");

        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(cdrom[c].image_path, p, NULL))
                fatal("Configuration: Length of cdrom_%02i_image_path is more than 511\n", c + 1);
        }

#if defined(ENABLE_CONFIG_LOG) && (ENABLE_CONFIG_LOG == 2)
        if (*p != '\0')
            config_log("CD-ROM%d: %s\n", c, cdrom[c].image_path);
#endif

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            cdrom[c].image_history[i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
            sprintf(temp, "cdrom_%02i_image_history_%02i", c + 1, i + 1);
            p = ini_section_get_string(cat, temp, NULL);
            if (p) {
                if (load_image_file(cdrom[c].image_history[i], p, NULL))
                    fatal("Configuration: Length of cdrom_%02i_image_history_%02i is more "
                          "than %i\n", c + 1, i + 1, MAX_IMAGE_PATH_LEN - 1);
            }
        }

        load_playlist(cat, "cdrom", MEDIA_CDROM, c);

        /* If the CD-ROM is disabled, delete all its variables. */
        if (cdrom[c].bus_type == CDROM_BUS_DISABLED) {
            sprintf(temp, "cdrom_%02i_parameters", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "cdrom_%02i_speed", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "cdrom_%02i_type", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "cdrom_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "cdrom_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "cdrom_%02i_image_path", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "cdrom_%02i_playlist", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "cdrom_%02i_playlist_index", c + 1);
            ini_section_delete_var(cat, temp);

            for (int i = 0; i < MAX_PREV_IMAGES; i++) {
                sprintf(temp, "cdrom_%02i_image_history_%02i", c + 1, i + 1);
                ini_section_delete_var(cat, temp);
            }
        }

        sprintf(temp, "cdrom_%02i_iso_path", c + 1);
        ini_section_delete_var(cat, temp);
    }
}

/* Load "Other Removable Devices" section. */
static void
load_other_removable_devices(void)
{
    ini_section_t cat = ini_find_section(config, "Other removable devices");
    char          temp[512];
    char          tmp2[512];
    char         *p;
    char          s[512];
    unsigned int  board = 0;
    unsigned int  dev = 0;
    int           c;
    int           legacy_zip_drives = 0;

    memset(temp, 0x00, sizeof(temp));
    for (c = 0; c < RDISK_NUM; c++) {
        sprintf(temp, "zip_%02i_parameters", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL) {
            sscanf(p, "%u, %s", &rdisk_drives[c].type, s);
            legacy_zip_drives++;
        } else
            sscanf("0, none", "%01u, %s", &rdisk_drives[c].type, s);
        rdisk_drives[c].type++;
        rdisk_drives[c].type = rdisk_type_from_config(rdisk_drives[c].type);
        rdisk_drives[c].bus_type = hdd_string_to_bus(s, 1);

        /* Default values, needed for proper operation of the Settings dialog. */
        rdisk_drives[c].ide_channel = rdisk_drives[c].scsi_device_id = c + 2;

        if (rdisk_drives[c].bus_type == RDISK_BUS_ATAPI) {
            sprintf(temp, "zip_%02i_ide_channel", c + 1);
            sprintf(tmp2, "%u:%u", (c + 2) >> 1, (c + 2) & 1);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%u:%u", &board, &dev);
            if (board >= IDE_BUS_MAX)
                board = IDE_BUS_MAX - 1;
            dev &= 1;
            rdisk_drives[c].ide_channel = (board << 1) + dev;

            if (rdisk_drives[c].ide_channel >= IDE_DRIVES_MAX)
                rdisk_drives[c].ide_channel = IDE_DRIVES_MAX - 1;
        } else if (rdisk_drives[c].bus_type == RDISK_BUS_SCSI) {
            sprintf(temp, "zip_%02i_scsi_location", c + 1);
            sprintf(tmp2, "%01u:%02u", SCSI_BUS_MAX, c + 2);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%01u:%02u", &board, &dev);
            if (board >= SCSI_BUS_MAX) {
                /* Invalid bus - check legacy ID */
                sprintf(temp, "zip_%02i_scsi_id", c + 1);
                rdisk_drives[c].scsi_device_id = ini_section_get_int(cat, temp, c + 2);

                if (rdisk_drives[c].scsi_device_id > 15)
                    rdisk_drives[c].scsi_device_id = 15;
            } else {
                board %= SCSI_BUS_MAX;
                dev &= 15;
                rdisk_drives[c].scsi_device_id = (board << 4) + dev;
            }
        }

        if (rdisk_drives[c].bus_type != RDISK_BUS_ATAPI) {
            sprintf(temp, "zip_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (rdisk_drives[c].bus_type != RDISK_BUS_SCSI) {
            sprintf(temp, "zip_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);
        }

        sprintf(temp, "zip_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "zip_%02i_image_path", c + 1);
        p = ini_section_get_string(cat, temp, "");

        sprintf(temp, "zip_%02i_writeprot", c + 1);
        rdisk_drives[c].read_only =  ini_section_get_int(cat, temp, 0);
        ini_section_delete_var(cat, temp);

        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(rdisk_drives[c].image_path, p, &(rdisk_drives[c].read_only)))
                fatal("Configuration: Length of zip_%02i_image_path is more than 511\n", c + 1);
        }

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            rdisk_drives[c].image_history[i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
            sprintf(temp, "zip_%02i_image_history_%02i", c + 1, i + 1);
            p = ini_section_get_string(cat, temp, NULL);
            if (p) {
                if (load_image_file(rdisk_drives[c].image_history[i], p, NULL))
                    fatal("Configuration: Length of zip_%02i_image_history_%02i is more than %i\n",
                          c + 1, i + 1, MAX_IMAGE_PATH_LEN - 1);
            }
        }

        sprintf(temp, "zip_%02i_parameters", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "zip_%02i_ide_channel", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "zip_%02i_scsi_location", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "zip_%02i_image_path", c + 1);
        ini_section_delete_var(cat, temp);

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "zip_%02i_image_history_%02i", c + 1, i + 1);
            ini_section_delete_var(cat, temp);
        }
    }

    if (legacy_zip_drives > 0)
        goto go_to_mo;

    memset(temp, 0x00, sizeof(temp));
    for (c = 0; c < RDISK_NUM; c++) {
        sprintf(temp, "rdisk_%02i_parameters", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL) {
            sscanf(p, "%u, %s", &rdisk_drives[c].type, s);
            legacy_zip_drives++;
        } else
            sscanf("0, none", "%01u, %s", &rdisk_drives[c].type, s);
        rdisk_drives[c].type = rdisk_type_from_config(rdisk_drives[c].type);
        rdisk_drives[c].bus_type = hdd_string_to_bus(s, 1);

        /* Default values, needed for proper operation of the Settings dialog. */
        rdisk_drives[c].ide_channel = rdisk_drives[c].scsi_device_id = c + 2;

        if ((rdisk_drives[c].bus_type == RDISK_BUS_ATAPI) || (rdisk_drives[c].bus_type == RDISK_BUS_IDE)) {
            sprintf(temp, "rdisk_%02i_ide_channel", c + 1);
            sprintf(tmp2, "%u:%u", (c + 2) >> 1, (c + 2) & 1);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%u:%u", &board, &dev);
            if (board >= IDE_BUS_MAX)
                board = IDE_BUS_MAX - 1;
            dev &= 1;
            rdisk_drives[c].ide_channel = (board << 1) + dev;

            if (rdisk_drives[c].ide_channel >= IDE_DRIVES_MAX)
                rdisk_drives[c].ide_channel = IDE_DRIVES_MAX - 1;
        } else if (rdisk_drives[c].bus_type == RDISK_BUS_LPT) {
            sprintf(temp, "rdisk_%02i_lpt_port", c + 1);
            rdisk_drives[c].res = ini_section_get_int(cat, temp, 0);

            if (rdisk_drives[c].res >= PARALLEL_MAX)
                rdisk_drives[c].res = PARALLEL_MAX - 1;

            /* The bridge: the EPAT unless the configuration names one; the
               ZIP drives have their own chip. */
            sprintf(temp, "rdisk_%02i_lpt_bridge", c + 1);
            p = ini_section_get_string(cat, temp, NULL);
            rdisk_drives[c].lpt_bridge = (p == NULL) ? HDD_LPT_EPAT : hdd_lpt_bridge_get_from_internal_name(p);
            if ((rdisk_drives[c].lpt_bridge >= HDD_LPT_BRIDGES) || (rdisk_drives[c].type == RDISK_TYPE_ZIP_100) ||
                (rdisk_drives[c].type == RDISK_TYPE_ZIP_100_PLUS) || (rdisk_drives[c].type == RDISK_TYPE_ZIP_250))
                rdisk_drives[c].lpt_bridge = HDD_LPT_EPAT;
        } else if (rdisk_drives[c].bus_type == RDISK_BUS_SCSI) {
            sprintf(temp, "rdisk_%02i_scsi_location", c + 1);
            sprintf(tmp2, "%01u:%02u", SCSI_BUS_MAX, c + 2);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%01u:%02u", &board, &dev);
            if (board >= SCSI_BUS_MAX) {
                /* Invalid bus - check legacy ID */
                sprintf(temp, "rdisk_%02i_scsi_id", c + 1);
                rdisk_drives[c].scsi_device_id = ini_section_get_int(cat, temp, c + 2);

                if (rdisk_drives[c].scsi_device_id > 15)
                    rdisk_drives[c].scsi_device_id = 15;
            } else {
                board %= SCSI_BUS_MAX;
                dev &= 15;
                rdisk_drives[c].scsi_device_id = (board << 4) + dev;
            }
        }

        if ((rdisk_drives[c].bus_type != RDISK_BUS_ATAPI) && (rdisk_drives[c].bus_type != RDISK_BUS_IDE)) {
            sprintf(temp, "rdisk_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (rdisk_drives[c].bus_type != RDISK_BUS_SCSI) {
            sprintf(temp, "rdisk_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (rdisk_drives[c].bus_type != RDISK_BUS_LPT) {
            sprintf(temp, "rdisk_%02i_lpt_port", c + 1);
            ini_section_delete_var(cat, temp);
        }

        sprintf(temp, "rdisk_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "rdisk_%02i_image_path", c + 1);
        p = ini_section_get_string(cat, temp, "");

        sprintf(temp, "rdisk_%02i_writeprot", c + 1);
        rdisk_drives[c].read_only =  ini_section_get_int(cat, temp, 0);
        ini_section_delete_var(cat, temp);

        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(rdisk_drives[c].image_path, p, &(rdisk_drives[c].read_only)))
                fatal("Configuration: Length of rdisk_%02i_image_path is more than 511\n", c + 1);
        }

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            /* The legacy zip_ loop above has already allocated these. */
            if (rdisk_drives[c].image_history[i] == NULL)
                rdisk_drives[c].image_history[i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
            sprintf(temp, "rdisk_%02i_image_history_%02i", c + 1, i + 1);
            p = ini_section_get_string(cat, temp, NULL);
            if (p) {
                if (load_image_file(rdisk_drives[c].image_history[i], p, NULL))
                    fatal("Configuration: Length of rdisk_%02i_image_history_%02i is more than %i\n",
                          c + 1, i + 1, MAX_IMAGE_PATH_LEN - 1);
            }
        }

        /* If the removable disk drive is disabled, delete all its variables. */
        if (rdisk_drives[c].bus_type == RDISK_BUS_DISABLED) {
            sprintf(temp, "rdisk_%02i_parameters", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "rdisk_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "rdisk_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "rdisk_%02i_image_path", c + 1);
            ini_section_delete_var(cat, temp);

            for (int i = 0; i < MAX_PREV_IMAGES; i++) {
                sprintf(temp, "rdisk_%02i_image_history_%02i", c + 1, i + 1);
                ini_section_delete_var(cat, temp);
            }
        }
    }

go_to_mo:
    memset(temp, 0x00, sizeof(temp));
    for (c = 0; c < MO_NUM; c++) {
        sprintf(temp, "mo_%02i_parameters", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL)
            sscanf(p, "%u, %s", &mo_drives[c].type, s);
        else
            sscanf("00, none", "%u, %s", &mo_drives[c].type, s);
        mo_drives[c].bus_type = hdd_string_to_bus(s, 1);

        /* Default values, needed for proper operation of the Settings dialog. */
        mo_drives[c].ide_channel = mo_drives[c].scsi_device_id = c + 2;

        if (mo_drives[c].bus_type == MO_BUS_ATAPI) {
            sprintf(temp, "mo_%02i_ide_channel", c + 1);
            sprintf(tmp2, "%u:%u", (c + 2) >> 1, (c + 2) & 1);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%u:%u", &board, &dev);
            if (board >= IDE_BUS_MAX)
                board = IDE_BUS_MAX - 1;
            dev &= 1;
            mo_drives[c].ide_channel = (board << 1) + dev;

            if (mo_drives[c].ide_channel >= IDE_DRIVES_MAX)
                mo_drives[c].ide_channel = IDE_DRIVES_MAX - 1;
        } else if (mo_drives[c].bus_type == MO_BUS_SCSI) {
            sprintf(temp, "mo_%02i_scsi_location", c + 1);
            sprintf(tmp2, "%01u:%02u", SCSI_BUS_MAX, c + 2);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%01u:%02u", &board, &dev);
            if (board >= SCSI_BUS_MAX) {
                /* Invalid bus - check legacy ID */
                sprintf(temp, "mo_%02i_scsi_id", c + 1);
                mo_drives[c].scsi_device_id = ini_section_get_int(cat, temp, c + 2);

                if (mo_drives[c].scsi_device_id > 15)
                    mo_drives[c].scsi_device_id = 15;
            } else {
                board %= SCSI_BUS_MAX;
                dev &= 15;
                mo_drives[c].scsi_device_id = (board << 4) + dev;
            }
        }

        if (mo_drives[c].bus_type != MO_BUS_ATAPI) {
            sprintf(temp, "mo_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (mo_drives[c].bus_type != MO_BUS_SCSI) {
            sprintf(temp, "mo_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);
        }

        sprintf(temp, "mo_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "mo_%02i_image_path", c + 1);
        p = ini_section_get_string(cat, temp, "");

        sprintf(temp, "mo_%02i_writeprot", c + 1);
        mo_drives[c].read_only = ini_section_get_int(cat, temp, 0);
        ini_section_delete_var(cat, temp);

        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(mo_drives[c].image_path, p, &(mo_drives[c].read_only)))
                fatal("Configuration: Length of mo_%02i_image_path is more than 511\n", c + 1);
        }

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            mo_drives[c].image_history[i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
            sprintf(temp, "mo_%02i_image_history_%02i", c + 1, i + 1);
            p = ini_section_get_string(cat, temp, NULL);
            if (p) {
                if (load_image_file(mo_drives[c].image_history[i], p, NULL))
                    fatal("Configuration: Length of mo_%02i_image_history_%02i is more than %i\n",
                          c + 1, i + 1, MAX_IMAGE_PATH_LEN - 1);
            }
        }

        /* If the MO drive is disabled, delete all its variables. */
        if (mo_drives[c].bus_type == MO_BUS_DISABLED) {
            sprintf(temp, "mo_%02i_parameters", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "mo_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "mo_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "mo_%02i_image_path", c + 1);
            ini_section_delete_var(cat, temp);

            for (int i = 0; i < MAX_PREV_IMAGES; i++) {
                sprintf(temp, "mo_%02i_image_history_%02i", c + 1, i + 1);
                ini_section_delete_var(cat, temp);
            }
        }
    }

    /* Tape drives. */
    memset(temp, 0x00, sizeof(temp));
    for (c = 0; c < TAPE_NUM; c++) {
        sprintf(temp, "tape_%02i_parameters", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL)
            sscanf(p, "%u, %s", &tape_drives[c].type, s);
        else
            sscanf("00, none", "%u, %s", &tape_drives[c].type, s);
        tape_drives[c].bus_type = hdd_string_to_bus(s, 1);

        sprintf(temp, "tape_%02i_medium_type", c + 1);
        tape_drives[c].medium_type = ini_section_get_int(cat, temp,
            (tape_drives[c].type < KNOWN_TAPE_DRIVE_TYPES) ?
            tape_drive_types[tape_drives[c].type].default_media : 0);
        if (tape_drives[c].medium_type >= KNOWN_TAPE_TYPES)
            tape_drives[c].medium_type = 0;

        /* Default values, needed for proper operation of the Settings dialog. */
        tape_drives[c].res = 0;

        if (tape_drives[c].bus_type == TAPE_BUS_FDC) {
            sprintf(temp, "tape_%02i_fdd_unit", c + 1);
            tape_drives[c].fdd_unit = ini_section_get_int(cat, temp, 0);
            if (tape_drives[c].fdd_unit >= FDD_NUM)
                tape_drives[c].fdd_unit = 0;
        } else if (tape_drives[c].bus_type == TAPE_BUS_LPT) {
            sprintf(temp, "tape_%02i_lpt_port", c + 1);
            tape_drives[c].lpt_port = ini_section_get_int(cat, temp, 0);
            if (tape_drives[c].lpt_port >= PARALLEL_MAX)
                tape_drives[c].lpt_port = 0;
        } else {
            tape_drives[c].scsi_device_id = c + 4;
        }

        if (tape_drives[c].bus_type == TAPE_BUS_ATAPI) {
            sprintf(temp, "tape_%02i_ide_channel", c + 1);
            sprintf(tmp2, "%u:%u", (c + 2) >> 1, (c + 2) & 1);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%u:%u", &board, &dev);
            if (board >= IDE_BUS_MAX)
                board = IDE_BUS_MAX - 1;
            dev &= 1;
            tape_drives[c].ide_channel = (board << 1) + dev;

            if (tape_drives[c].ide_channel >= IDE_DRIVES_MAX)
                tape_drives[c].ide_channel = IDE_DRIVES_MAX - 1;
        } else if (tape_drives[c].bus_type == TAPE_BUS_SCSI) {
            sprintf(temp, "tape_%02i_scsi_location", c + 1);
            sprintf(tmp2, "%01u:%02u", SCSI_BUS_MAX, c + 4);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%01u:%02u", &board, &dev);
            if (board >= SCSI_BUS_MAX) {
                /* Invalid bus - check legacy ID */
                sprintf(temp, "tape_%02i_scsi_id", c + 1);
                tape_drives[c].scsi_device_id = ini_section_get_int(cat, temp, c + 4);

                if (tape_drives[c].scsi_device_id > 15)
                    tape_drives[c].scsi_device_id = 15;
            } else {
                board %= SCSI_BUS_MAX;
                dev &= 15;
                tape_drives[c].scsi_device_id = (board << 4) + dev;
            }
        }

        if (tape_drives[c].bus_type != TAPE_BUS_ATAPI) {
            sprintf(temp, "tape_%02i_ide_channel", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (tape_drives[c].bus_type != TAPE_BUS_SCSI) {
            sprintf(temp, "tape_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);
        }

        sprintf(temp, "tape_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        if (tape_drives[c].bus_type != TAPE_BUS_FDC) {
            sprintf(temp, "tape_%02i_fdd_unit", c + 1);
            ini_section_delete_var(cat, temp);
        }

        if (tape_drives[c].bus_type != TAPE_BUS_LPT) {
            sprintf(temp, "tape_%02i_lpt_port", c + 1);
            ini_section_delete_var(cat, temp);
        }

        sprintf(temp, "tape_%02i_image_path", c + 1);
        p = ini_section_get_string(cat, temp, "");

        sprintf(temp, "tape_%02i_writeprot", c + 1);
        tape_drives[c].read_only = ini_section_get_int(cat, temp, 0);
        ini_section_delete_var(cat, temp);

        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(tape_drives[c].image_path, p, &(tape_drives[c].read_only)))
                fatal("Configuration: Length of tape_%02i_image_path is more than 511\n", c + 1);
        }

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            tape_drives[c].image_history[i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
            sprintf(temp, "tape_%02i_image_history_%02i", c + 1, i + 1);
            p = ini_section_get_string(cat, temp, NULL);
            if (p) {
                if (load_image_file(tape_drives[c].image_history[i], p, NULL))
                    fatal("Configuration: Length of tape_%02i_image_history_%02i is more than %i\n",
                          c + 1, i + 1, MAX_IMAGE_PATH_LEN - 1);
            }
        }

        /* If the tape drive is disabled, delete all its variables. */
        if (tape_drives[c].bus_type == TAPE_BUS_DISABLED) {
            sprintf(temp, "tape_%02i_parameters", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "tape_%02i_scsi_location", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "tape_%02i_image_path", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "tape_%02i_medium_type", c + 1);
            ini_section_delete_var(cat, temp);

            for (int i = 0; i < MAX_PREV_IMAGES; i++) {
                sprintf(temp, "tape_%02i_image_history_%02i", c + 1, i + 1);
                ini_section_delete_var(cat, temp);
            }
        }
    }
    /* MD DATA drives. */
    memset(temp, 0x00, sizeof(temp));
    for (c = 0; c < MD_NUM; c++) {
        sprintf(temp, "md_%02i_parameters", c + 1);
        p = ini_section_get_string(cat, temp, NULL);
        if (p != NULL)
            sscanf(p, "%u, %s", &md_drives[c].type, s);
        else
            sscanf("01, none", "%u, %s", &md_drives[c].type, s);
        md_drives[c].bus_type = (hdd_string_to_bus(s, 1) == HDD_BUS_SCSI) ? MD_BUS_SCSI : MD_BUS_DISABLED;

        if (md_drives[c].type >= KNOWN_MD_DRIVE_TYPES)
            md_drives[c].type = MD_TYPE_SONY_MDH10;

        /* Default values, needed for proper operation of the Settings dialog. */
        md_drives[c].scsi_device_id = c + 2;

        sprintf(temp, "md_%02i_scsi_location", c + 1);
        if (md_drives[c].bus_type == MD_BUS_SCSI) {
            sprintf(tmp2, "%01u:%02u", 0, c + 2);
            p = ini_section_get_string(cat, temp, tmp2);
            sscanf(p, "%01u:%02u", &board, &dev);
            board %= SCSI_BUS_MAX;
            dev &= 15;
            md_drives[c].scsi_device_id = (board << 4) + dev;
        } else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "md_%02i_image_path", c + 1);
        p = ini_section_get_string(cat, temp, "");

        if (!strcmp(p, usr_path))
            p[0] = 0x00;

        if (p[0] != 0x00) {
            if (load_image_file(md_drives[c].image_path, p, &(md_drives[c].read_only)))
                fatal("Configuration: Length of md_%02i_image_path is more than 511\n", c + 1);
        }

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            md_drives[c].image_history[i] = (char *) calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
            sprintf(temp, "md_%02i_image_history_%02i", c + 1, i + 1);
            p = ini_section_get_string(cat, temp, NULL);
            if (p) {
                if (load_image_file(md_drives[c].image_history[i], p, NULL))
                    fatal("Configuration: Length of md_%02i_image_history_%02i is more than %i\n",
                          c + 1, i + 1, MAX_IMAGE_PATH_LEN - 1);
            }
        }

        /* If the MD drive is disabled, delete all its variables. */
        if (md_drives[c].bus_type == MD_BUS_DISABLED) {
            sprintf(temp, "md_%02i_parameters", c + 1);
            ini_section_delete_var(cat, temp);

            sprintf(temp, "md_%02i_image_path", c + 1);
            ini_section_delete_var(cat, temp);

            for (int i = 0; i < MAX_PREV_IMAGES; i++) {
                sprintf(temp, "md_%02i_image_history_%02i", c + 1, i + 1);
                ini_section_delete_var(cat, temp);
            }
        }
    }
}

/* Keep the original key for the first capture slot, including existing VMs. */
static void
capture_card_config_key(char *key, size_t size, int slot)
{
    if (slot == 0)
        snprintf(key, size, "capture_card");
    else
        snprintf(key, size, "capture_card_%d", slot + 1);
}

/* Load "Other Peripherals" section. */
static void
load_other_peripherals(void)
{
    ini_section_t cat = ini_find_section(config, "Other peripherals");
    char         *p;
    char          temp[512];

    for (int slot = 0; slot < CAPTURE_CARD_MAX; ++slot) {
        char key[24];
        capture_card_config_key(key, sizeof(key), slot);
        capture_cards[slot] = capture_card_get_from_internal_name(ini_section_get_string(cat, key, "none"));
    }

    bugger_enabled         = !!ini_section_get_int(cat, "bugger_enabled", 0);
    postcard_enabled       = !!ini_section_get_int(cat, "postcard_enabled", 0);
    unittester_enabled     = !!ini_section_get_int(cat, "unittester_enabled", 0);
    novell_keycard_enabled = !!ini_section_get_int(cat, "novell_keycard_enabled", 0);
    softpower_enabled      = !!ini_section_get_int(cat, "softpower_enabled", 0);

    if (!bugger_enabled)
        ini_section_delete_var(cat, "bugger_enabled");

    if (!postcard_enabled)
        ini_section_delete_var(cat, "postcard_enabled");

    if (!unittester_enabled)
        ini_section_delete_var(cat, "unittester_enabled");

    if (!novell_keycard_enabled)
        ini_section_delete_var(cat, "novell_keycard_enabled");

    if (!softpower_enabled)
        ini_section_delete_var(cat, "softpower_enabled");

    // MCA RAM Boards
    for (uint8_t c = 0; c < MCAMEM_MAX; c++) {
        sprintf(temp, "mcamem%d_type", c);

        p              = ini_section_get_string(cat, temp, "none");
        mcamem_type[c] = config_known(mcamem_get_from_internal_name(p), STRING_UNSUPPORTED_MEMORY, p);

        if (!strcmp(p, "none"))
            ini_section_delete_var(cat, temp);
    }

    // ISA RAM Boards
    for (uint8_t c = 0; c < ISAMEM_MAX; c++) {
        sprintf(temp, "isamem%d_type", c);

        p              = ini_section_get_string(cat, temp, "none");
        isamem_type[c] = config_known(isamem_get_from_internal_name(p), STRING_UNSUPPORTED_MEMORY, p);

        if (!strcmp(p, "none"))
            ini_section_delete_var(cat, temp);
    }

    // ISA ROM Boards
    for (uint8_t c = 0; c < ISAROM_MAX; c++) {
        sprintf(temp, "isarom%d_type", c);

        p              = ini_section_get_string(cat, temp, "none");
        isarom_type[c] = config_known(isarom_get_from_internal_name(p), STRING_UNSUPPORTED_ROM, p);

        if (!strcmp(p, "none"))
            ini_section_delete_var(cat, temp);
    }

    /* Backwards compatibility for standalone LBA Enhancer from v4.2 and older. */
    if (ini_section_get_int(ini_find_section(config, "Storage controllers"), "lba_enhancer_enabled", 0) == 1) {
        /* Migrate to the first available ISA ROM slot. */
        for (uint8_t c = 0; c < ISAROM_MAX; c++) {
            if (!isarom_type[c]) {
                isarom_type[c] = isarom_get_from_internal_name("lba_enhancer");
                break;
            }
        }
    }

    p           = ini_section_get_string(cat, "isartc_type", "none");
    isartc_type = config_known(isartc_get_from_internal_name(p), STRING_UNSUPPORTED_RTC, p);

    if (!strcmp(p, "none"))
        ini_section_delete_var(cat, temp);

    /* The PC Card controller and the card in each socket. */
    {
        ini_section_t pc = ini_find_section(config, "PCMCIA");
        /* The PC Card bridge's internal name, or none; "1", from before
           there was a choice, is the CL-PD6722. */
        {
            const int   has_int = machine_get_pcmcia_device(machine) != NULL;
            const char *ctl     = ini_section_get_string(pc, "controller", has_int ? "internal" : "none");
            pcmcia_enabled         = strcmp(ctl, "none") && strcmp(ctl, "0");
            pcmcia_controller_type = pcmcia_enabled ? pcmcia_controller_get_from_internal_name(ctl) : 0;
            /* "internal" on a machine without its own controller: none. */
            if (pcmcia_enabled && pcmcia_controller_is_internal(pcmcia_controller_type) && !has_int)
                pcmcia_enabled = 0;
        }
        for (int s = 0; s < PCMCIA_SOCKETS; s++) {
            char key[32];
            sprintf(key, "socket_%c", 'a' + s);
            pcmcia_card_type[s] = pcmcia_card_get_from_internal_name(ini_section_get_string(pc, key, "none"));
            sprintf(key, "socket_%c_net_type", 'a' + s);
            const char *t      = ini_section_get_string(pc, key, "slirp");
            pcmcia_net_type[s] = !strcmp(t, "pcap") ? NET_TYPE_PCAP : (!strcmp(t, "none") ? NET_TYPE_NONE : NET_TYPE_SLIRP);
            sprintf(key, "socket_%c_net_host", 'a' + s);
            snprintf(pcmcia_net_host[s], sizeof(pcmcia_net_host[s]), "%s", ini_section_get_string(pc, key, ""));
            sprintf(key, "socket_%c_cf_wp", 'a' + s);
            const int wp = ini_section_get_int(pc, key, 0);
            sprintf(key, "socket_%c_cf_image", 'a' + s);
            const char *fn = ini_section_get_string(pc, key, "");
            if (pcmcia_card_is_cf(pcmcia_card_type[s]) && (strlen(fn) < MAX_IMAGE_PATH_LEN))
                pcmcia_cf_set_image(s, fn, wp);
            sprintf(key, "socket_%c_net_link", 'a' + s);
            net_cards_conf[NET_CARD_MAX + s].link_state = ini_section_get_int(pc, key,
                                                                              (NET_LINK_10_HD | NET_LINK_10_FD |
                                                                               NET_LINK_100_HD | NET_LINK_100_FD |
                                                                               NET_LINK_1000_HD | NET_LINK_1000_FD));
        }
        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            char key[32];
            sprintf(key, "cf_image_history_%02i", i + 1);
            const char *fn = ini_section_get_string(pc, key, "");
            if (strlen(fn) < MAX_IMAGE_PATH_LEN)
                pcmcia_cf_history_set(i, fn);
        }
    }

#ifdef USE_VFIO
    /* VFIO passthrough devices: a space-separated device list, with
       an optional custom ROM file for each device, which can be disabled. */
    ini_section_t vfio_cat = ini_find_section(config, "VFIO");
    char         *devices;
    char         *token;
    char         *strtok_save;
    int           c = 0;

    memset(vfio_device_conf, 0, sizeof(vfio_device_conf));
    devices = strdup(ini_section_get_string(vfio_cat, "devices", ""));
    for (token = strtok_r(devices, " ", &strtok_save); token && (c < VFIO_DEVICE_MAX);
         token = strtok_r(NULL, " ", &strtok_save)) {
        strncpy(vfio_device_conf[c].location, token, sizeof(vfio_device_conf[c].location) - 1);

        snprintf(temp, sizeof(temp), "%s_rom_fn", token);
        strncpy(vfio_device_conf[c].rom_fn, ini_section_get_string(vfio_cat, temp, ""),
                sizeof(vfio_device_conf[c].rom_fn) - 1);

        snprintf(temp, sizeof(temp), "%s_rom_enable", token);
        vfio_device_conf[c].rom_enable = !!ini_section_get_int(vfio_cat, temp, !!vfio_device_conf[c].rom_fn[0]);

        c++;
    }
    free(devices);
#endif
}

#ifndef USE_SDL_UI
/* Load OpenGL 3.0 renderer options. */
static void
load_gl3_shaders(void)
{
    ini_section_t cat = ini_find_section(config, "GL3 Shaders");
    char         *p;
    char          temp[512];
    int           i = 0, shaders = 0;
    memset(temp, 0, sizeof(temp));
    memset(gl3_shader_file, 0, sizeof(gl3_shader_file));

    shaders = ini_section_get_int(cat, "shaders", 0);
    if (shaders > MAX_USER_SHADERS)
        shaders = MAX_USER_SHADERS;

    if (shaders == 0) {
        ini_section_t general = ini_find_section(config, "General");
        if (general) {
            p = ini_section_get_string(general, "video_gl_shader", NULL);
            if (p) {
                if (strlen(p) > 511)
                    fatal("Configuration: Length of video_gl_shadr is more than 511\n");
                else
                    strncpy(gl3_shader_file[0], p, 511);
                ini_delete_var(config, general, "video_gl_shader");
                return;
            }
        }
    }

    for (i = 0; i < shaders; i++) {
        temp[0] = 0;
        snprintf(temp, 512, "shader%d", i);
        p = ini_section_get_string(cat, temp, "");
        if (p[0]) {
            strncpy(gl3_shader_file[i], p, 512);
        } else {
            gl3_shader_file[i][0] = 0;
            break;
        }
    }
}
/* Load Vulkan renderer options. */
static void
load_vk_shaders(void)
{
    ini_section_t cat = ini_find_section(config, "VK Shaders");
    char         *p;
    char          temp[512];
    int           i = 0, shaders = 0;
    memset(temp, 0, sizeof(temp));
    memset(vk_shader_file, 0, sizeof(vk_shader_file));

    shaders = ini_section_get_int(cat, "shaders", 0);
    if (shaders > MAX_USER_SHADERS)
        shaders = MAX_USER_SHADERS;

    if (shaders == 0) {
        ini_section_t general = ini_find_section(config, "General");
        if (general) {
            p = ini_section_get_string(general, "video_vk_shader", NULL);
            if (p) {
                if (strlen(p) > 511)
                    fatal("Configuration: Length of video_vk_shader is more than 511\n");
                else
                    strncpy(vk_shader_file[0], p, 511);
                ini_delete_var(config, general, "video_vk_shader");
                return;
            }
        }
    }

    for (i = 0; i < shaders; i++) {
        temp[0] = 0;
        snprintf(temp, 512, "shader%d", i);
        p = ini_section_get_string(cat, temp, "");
        if (p[0]) {
            strncpy(vk_shader_file[i], p, 512);
        } else {
            vk_shader_file[i][0] = 0;
            break;
        }
    }
}
#endif

/* Load "Keybinds" section. */
static void
load_keybinds(void)
{
    ini_section_t cat = ini_find_section(config, "Keybinds");
    char         *p;
    char          temp[512];
    memset(temp, 0, sizeof(temp));

    /* Now load values from config */
    for (int x = 0; x < NUM_ACCELS; x++) {
         p = ini_section_get_string(cat, acc_keys[x].name, "default");
         /* Check if the binding was marked as cleared */
         if (strcmp(p, "none") == 0)
             acc_keys[x].seq[0] = '\0';
         /* If there's no binding in the file, leave it alone. */
         else if (strcmp(p, "default") != 0) {
             /*
                It would be ideal to validate whether the user entered a
                valid combo at this point, but the Qt method for testing that is
                not available from C. Fortunately, if you feed Qt an invalid
                keysequence string it just assigns nothing, so this won't blow up.
                However, to improve the user experience, we should validate keys
                and erase any bad combos from config on mainwindow load.
              */
             strncpy(acc_keys[x].seq, p, sizeof(acc_keys[x].seq) - 1);
             acc_keys[x].seq[sizeof(acc_keys[x].seq) - 1] = '\0';
        }

        ini_section_delete_var(cat, acc_keys[x].name);
    }

    ini_delete_section_if_empty(config, cat);
}

void
config_load_global(void)
{
    config_log("Loading global config file '%s'...\n", global_cfg_path);

    /* The file may be reloaded, as another instance may have changed it. */
    ini_close(global);
    global = ini_read(global_cfg_path);

    if (global == NULL) {
        global = ini_new();

        config_log("Global config file not present or invalid!\n");
    }

    load_global();
}

static void
migrate_global_ffmpeg_path(const char *legacy_path)
{
    if (!legacy_path[0] || ini_has_entry(ini_find_section(global, "Emulator"), "video_input_ffmpeg"))
        return;

    /* Another instance may already have configured the path. Update just
       this entry in a fresh copy of the global settings. */
    ini_t         file = ini_read(global_cfg_path);
    ini_section_t emulator = ini_find_section(file, "Emulator");
    const char   *path = ini_section_get_string(emulator, "video_input_ffmpeg", NULL);

    if (!path) {
        if (!file)
            file = ini_new();
        emulator = ini_find_or_create_section(file, "Emulator");
        ini_section_set_string(emulator, "video_input_ffmpeg", legacy_path);
        ini_write(file, global_cfg_path);
        path = legacy_path;
    }

    ini_section_t global_emulator = ini_find_or_create_section(global, "Emulator");
    ini_section_set_string(global_emulator, "video_input_ffmpeg", path);
    load_ffmpeg_path(global_emulator);
    ini_close(file);
}

/* Load the specified or a default configuration file. */
/* Returns 0 when the user chose not to load the configuration. */
int
config_load(void)
{
    int           i;
    ini_section_t c;
    char          legacy_ffmpeg[sizeof(video_input_ffmpeg)] = "";

    config_unsupported_count   = 0;
    config_unsupported_machine = 0;

    config_log("Loading VM config file '%s'...\n", cfg_path);

    memset(hdd, 0, sizeof(hard_disk_t));
    memset(cdrom, 0, sizeof(cdrom_t) * CDROM_NUM);
#ifdef USE_IOCTL
    memset(cdrom_ioctl, 0, sizeof(cdrom_ioctl_t) * CDROM_NUM);
#endif
    memset(rdisk_drives, 0, sizeof(rdisk_drive_t));
    pcmcia_cf_config_init();

    for (int i = 0; i < 768; i++)
        scancode_config_map[i] = i;

    config = ini_read(cfg_path);

    if (config == NULL) {
        config = ini_new();
        load_playback(NULL);

        cpu_f = (cpu_family_t *) &cpu_families[0];
        cpu_stepping = 0;
        cpu   = 0;

        memset(capture_cards, 0, sizeof(capture_cards));
        kbd_req_capture      = 0;
        hide_status_bar      = 0;
        hide_tool_bar        = 0;
        scale                = 1;
        machine              = machine_get_machine_from_internal_name("ibmpc");
        dpi_scale            = 1;
        force_constant_mouse = 0;
        pause_on_sleep        = 1;

        cpu_override_interpreter = 0;
        cpu_legacy_808x          = 0;
        cpu_debug_regs_486       = 0;
        weitek_fpu               = 0;

        fpu_type               = fpu_get_type(cpu_f, cpu, "none");
        gfxcard[0]             = video_get_video_from_internal_name("cga");
        vid_api                = plat_vidapi("default");
        vid_resize             = 0;
        video_fullscreen_scale = 1;
        time_sync              = TIME_SYNC_ENABLED;

        keyboard_type          = KEYBOARD_TYPE_PC_XT;

        for (int i = 0; i < HDC_MAX; i++)
            hdc_current[i]         = hdc_get_from_internal_name("none");

        jumpered_internal_ecp_dma = -1;
        serial_board_type         = 0;

        com_ports[0].enabled = 1;
        com_ports[1].enabled = 1;
        for (i = 2; i < (SERIAL_MAX - 1); i++)
            com_ports[i].enabled = 0;

        lpt_ports[0].enabled = 1;

        for (i = 1; i < PARALLEL_MAX; i++)
            lpt_ports[i].enabled = 0;

        for (i = 0; i < FDD_NUM; i++) {
            if (i < 2)
                fdd_set_type(&drives[i], 2);
            else
                fdd_set_type(&drives[i], 0);

            fdd_set_turbo(&drives[i], 0);
            fdd_set_check_bpb(&drives[i], 1);
        }

        /* Unmute the CD audio on the first CD-ROM drive. */
        cdrom[0].sound_on = 1;
        mem_size          = 64;
        mem_ecc           = 0;
        mem_ecc_rate      = 0;
        isartc_type       = 0;
        for (i = 0; i < ISAROM_MAX; i++)
            isarom_type[i] = 0;
        for (i = 0; i < ISAMEM_MAX; i++)
            isamem_type[i] = 0;
        for (i = 0; i < MCAMEM_MAX; i++)
            mcamem_type[i] = 0;

        cassette_enable = 1;
        memset(cassette_fname, 0x00, sizeof(cassette_fname));
        memcpy(cassette_mode, "load", strlen("load") + 1);
        cassette_pos          = 0;
        cassette_srate        = 44100;
        cassette_append       = 0;
        cassette_pcm          = 0;
        cassette_ui_writeprot = 0;

        ide_turbo = 0;

        cpu_dyn_accurate_fpu_env = 0;
        cpu_dyn_block_link       = 1;

        gdbstub_port          = 12345;

        config_log("VM config file not present or invalid!\n");
    } else {
        load_general();                 /* General */
        load_monitor(NULL, &monitor_primary_settings);
        ini_visit_sections(config, load_monitor_section);
        load_scan_code_mappings();      /* Scan code mappings */
        load_machine();                 /* Machine */
        load_video();                   /* Video */
        load_input_devices();           /* Input devices */
        load_sound();                   /* Sound */
        migrate_net_modem();
        load_network();                 /* Network */
        load_ports();                   /* Ports (COM & LPT) */
        load_usb_flash_drives();        /* USB flash drives */
        load_storage_controllers();     /* Storage controllers */
        load_hard_disks();              /* Hard disks */
        load_floppy_and_cdrom_drives(); /* Floppy and CD-ROM drives */
        load_other_removable_devices(); /* Other removable devices */
        load_other_peripherals();       /* Other peripherals */
        const device_t *capture_device = NULL;
        if (machine_has_bus(machine, MACHINE_BUS_PCI) && capture_cards[0] != CAPTURE_CARD_NONE)
            capture_device = capture_card_get_device(capture_cards[0]);
        input_route_load(config);
        video_input_load_ini(config, machine, gfxcard, capture_device,
                             legacy_ffmpeg, sizeof(legacy_ffmpeg));
        tv_station_load_ini(config);
#ifndef USE_SDL_UI
        load_gl3_shaders();             /* GL3 Shaders */
        load_vk_shaders();              /* VK Shaders */
#endif
        if (!kb_loaded)
            load_keybinds();            /* Load shortcut keybinds */

        /* Migrate renamed device configurations. */
        c = ini_find_section(config, "MDA");
        if (c != NULL)
            ini_rename_section(c, "IBM MDA");
        c = ini_find_section(config, "CGA");
        if (c != NULL)
            ini_rename_section(c, "IBM CGA");
        c = ini_find_section(config, "EGA");
        if (c != NULL)
            ini_rename_section(c, "IBM EGA");
        c = ini_find_section(config, "3DFX Voodoo Graphics");
        if (c != NULL)
            ini_rename_section(c, "3Dfx Voodoo Graphics");
        c = ini_find_section(config, "3dfx Voodoo Banshee");
        if (c != NULL)
            ini_rename_section(c, "3Dfx Voodoo Banshee");
        c = ini_find_section(config, "NEC PC-9821 dual GDC + GRCG/EGC");
        if ((c != NULL) && (ini_find_section(config, "NEC PC-9821 dual GDC + GRCG/EGC/PEGC") == NULL))
            ini_rename_section(c, "NEC PC-9821 dual GDC + GRCG/EGC/PEGC");

        config_log("VM config loaded.\n\n");
    }

    /* Protecet concurrent config_save() calls from the emulation
       thread and UI thread. */
    if (config_mutex == NULL)
        config_mutex = thread_create_mutex();

    /* Mark the configuration as changed. */
    config_changed = 1;

    video_copy = (video_grayscale || invert_display) ? video_transform_copy : memcpy;

    if (!config_ask_unsupported())
        return 0;

    migrate_global_ffmpeg_path(legacy_ffmpeg);

    /* Move the key bindings taken from this configuration to the global one,
       one at a time, as another instance may have changed it since it was
       loaded. Without bindings in the global configuration, all were at their
       defaults, so the ones that are not came from here. */
    if (!kb_loaded) {
        for (int x = 0; x < NUM_ACCELS; x++) {
            if (strcmp(acc_keys[x].seq, def_acc_keys[x].seq) != 0)
                config_save_global_setting("Keybinds", acc_keys[x].name);
        }
    }

    return 1;
}

static void
save_global_general(void)
{
    ini_section_t cat = ini_find_or_create_section(global, "General");
    char          buffer[512] = { 0 };

    if (lang_id == plat_language_code(DEFAULT_LANGUAGE))
        ini_section_delete_var(cat, "language");
    else {
        plat_language_code_r(lang_id, buffer, 511);
        ini_section_set_string(cat, "language", buffer);
    }

    if (color_scheme)
        ini_section_set_int(cat, "color_scheme", color_scheme);
    else
        ini_section_delete_var(cat, "color_scheme");

    if (expansion_mode)
        ini_section_set_int(cat, "expansion_mode", expansion_mode);
    else
        ini_section_delete_var(cat, "expansion_mode");
    if (expansion_labels)
        ini_section_delete_var(cat, "expansion_labels");
    else
        ini_section_set_int(cat, "expansion_labels", 0);

    if (ui_style[0] != '\0')
        ini_section_set_string(cat, "ui_style", ui_style);
    else
        ini_section_delete_var(cat, "ui_style");

    ini_delete_section_if_empty(global, cat);
}

static void
save_global_emulator(void)
{
    ini_section_t cat = ini_find_or_create_section(global, "Emulator");

    /* These were moved to the "General" section. */
    ini_section_delete_var(cat, "language");
    ini_section_delete_var(cat, "color_scheme");

    if (open_dir_usr_path)
        ini_section_set_int(cat, "open_dir_usr_path", open_dir_usr_path);
    else
        ini_section_delete_var(cat, "open_dir_usr_path");

    if (do_auto_pause)
        ini_section_set_int(cat, "do_auto_pause", do_auto_pause);
    else
        ini_section_delete_var(cat, "do_auto_pause");

    if (do_auto_dialog_pause)
        ini_section_set_int(cat, "do_auto_dialog_pause", do_auto_dialog_pause);
    else
        ini_section_delete_var(cat, "do_auto_dialog_pause");

    if (confirm_reset != 1)
        ini_section_set_int(cat, "confirm_reset", confirm_reset);
    else
        ini_section_delete_var(cat, "confirm_reset");

    if (confirm_exit != 1)
        ini_section_set_int(cat, "confirm_exit", confirm_exit);
    else
        ini_section_delete_var(cat, "confirm_exit");

    if (confirm_save != 1)
        ini_section_set_int(cat, "confirm_save", confirm_save);
    else
        ini_section_delete_var(cat, "confirm_save");


    if (chd_precache_level)
        ini_section_set_int(cat, "chd_precache_level", chd_precache_level);
    else
        ini_section_delete_var(cat, "chd_precache_level");

    if (video_input_ffmpeg[0] || ini_has_entry(cat, "video_input_ffmpeg"))
        ini_section_set_string(cat, "video_input_ffmpeg", video_input_ffmpeg[0] ? video_input_ffmpeg : "\"\"");

    if (vmm_disabled != 0)
        ini_section_set_int(cat, "vmm_disabled", vmm_disabled);
    else
        ini_section_delete_var(cat, "vmm_disabled");

    if (vmm_path_cfg[0] != 0) {
        /* Save path as relative to the EXE path in portable mode */
        if (portable_mode && path_abs(vmm_path_cfg) && !strnicmp(vmm_path_cfg, exe_path, strlen(exe_path))) {
            ini_section_set_string(cat, "vmm_path", &vmm_path_cfg[strlen(exe_path)]);
        } else {
            ini_section_set_string(cat, "vmm_path", vmm_path_cfg);
        }
    } else {
        ini_section_delete_var(cat, "vmm_path");
    }

    ini_delete_section_if_empty(global, cat);
}

static void
save_global_sound(void)
{
    ini_section_t cat = ini_find_or_create_section(global, "Sound");

    if (sound_backend_current == sound_backend_get_default())
        ini_section_delete_var(cat, "sound_backend");
    else
        ini_section_set_string(cat, "sound_backend", sound_backend_get_internal_name(sound_backend_current));

    if (sound_output_device[0] == '\0')
        ini_section_delete_var(cat, "sound_output_device");
    else
        ini_section_set_string(cat, "sound_output_device", sound_output_device);

    if (sound_resampler[0] == '\0')
        ini_section_delete_var(cat, "sound_resampler");
    else
        ini_section_set_string(cat, "sound_resampler", sound_resampler);
}

static void
save_global_input(void)
{
    ini_section_t cat = ini_find_or_create_section(global, "Input");

    if (inhibit_multimedia_keys == 1)
        ini_section_set_int(cat, "inhibit_multimedia_keys", inhibit_multimedia_keys);
    else
        ini_section_delete_var(cat, "inhibit_multimedia_keys");

    if (mouse_sensitivity != 1.0)
        ini_section_set_double(cat, "mouse_sensitivity", mouse_sensitivity);
    else
        ini_section_delete_var(cat, "mouse_sensitivity");

    ini_delete_section_if_empty(global, cat);
}

/* Save "Keybinds" section. */
static void
save_global_keybinds(void)
{
    ini_section_t cat = ini_find_or_create_section(global, "Keybinds");

    for (int x = 0; x < NUM_ACCELS; x++) {
        /* Has accelerator been changed from default? */
        if (strcmp(def_acc_keys[x].seq, acc_keys[x].seq) == 0)
            ini_section_delete_var(cat, acc_keys[x].name);
        /* Check for a cleared binding to avoid saving it as an empty string */
        else if (acc_keys[x].seq[0] == '\0')
            ini_section_set_string(cat, acc_keys[x].name, "none");
        else
            ini_section_set_string(cat, acc_keys[x].name, acc_keys[x].seq);
    }

    ini_delete_section_if_empty(global, cat);
}

static void
save_global_manager(void)
{
    ini_section_t cat = ini_find_or_create_section(global, "Manager");

    if (vmm_discord_presence)
        ini_section_set_int(cat, "discord_presence", vmm_discord_presence);
    else
        ini_section_delete_var(cat, "discord_presence");

    if (vmm_update_check != 1)
        ini_section_set_int(cat, "update_check", vmm_update_check);
    else
        ini_section_delete_var(cat, "update_check");

    if (vmm_regex_search)
        ini_section_set_int(cat, "regex_search", vmm_regex_search);
    else
        ini_section_delete_var(cat, "regex_search");

    if (vmm_window_remember)
        ini_section_set_int(cat, "window_remember", vmm_window_remember);
    else
        ini_section_delete_var(cat, "window_remember");

    if (vmm_delete_to_trash)
        ini_section_set_int(cat, "delete_to_trash", vmm_delete_to_trash);
    else
        ini_section_delete_var(cat, "delete_to_trash");

    ini_delete_section_if_empty(global, cat);
}

/* Save global configuration */
static void
save_global(void)
{
    save_global_general();
    save_global_emulator();
    save_global_input();
    save_global_sound();

    save_global_keybinds();

    save_global_manager();
}

/* Save scan code mappings. */
static void
save_scan_code_mappings(void)
{
    ini_section_t cat = ini_find_section(config, "Scan code mappings");
    char          temp[512];

    for (int c = 0; c < 768; c++) {
        sprintf(temp, "%03X", c);

        if (scancode_config_map[c] == c)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_hex12(cat, temp, scancode_config_map[c]);
    }

    ini_delete_section_if_empty(config, cat);
}

/* Save "General" section. */
static void
save_general(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "General");
    char          temp[512];

    const char *va_name;

    ini_section_delete_var(cat, "force_10ms");

    ini_section_set_int(cat, "sound_muted", sound_muted);
    if (sound_muted == 0)
        ini_section_delete_var(cat, "sound_muted");

    ini_section_set_int(cat, "vid_resize", vid_resize);
    if (vid_resize == 0)
        ini_section_delete_var(cat, "vid_resize");

    va_name = plat_vidapi_name(vid_api);
    if (!strcmp(va_name, "default"))
        ini_section_delete_var(cat, "vid_renderer");
    else
        ini_section_set_string(cat, "vid_renderer", va_name);

    if (video_fullscreen_scale == 1)
        ini_section_delete_var(cat, "video_fullscreen_scale");
    else
        ini_section_set_int(cat, "video_fullscreen_scale", video_fullscreen_scale);

    if (video_filter_method == 1)
        ini_section_delete_var(cat, "video_filter_method");
    else
        ini_section_set_int(cat, "video_filter_method", video_filter_method);

    if (force_43 == 0)
        ini_section_delete_var(cat, "force_43");
    else
        ini_section_set_int(cat, "force_43", force_43);

    if (force_device_aspect == 0)
        ini_section_delete_var(cat, "force_device_aspect");
    else
        ini_section_set_int(cat, "force_device_aspect", force_device_aspect);

    if (scale == 1)
        ini_section_delete_var(cat, "scale");
    else
        ini_section_set_int(cat, "scale", scale);

    if (dpi_scale == 1)
        ini_section_delete_var(cat, "dpi_scale");
    else
        ini_section_set_int(cat, "dpi_scale", dpi_scale);

    if (enable_overscan == 0)
        ini_section_delete_var(cat, "enable_overscan");
    else
        ini_section_set_int(cat, "enable_overscan", enable_overscan);

    if (vid_cga_contrast == 0)
        ini_section_delete_var(cat, "vid_cga_contrast");
    else
        ini_section_set_int(cat, "vid_cga_contrast", vid_cga_contrast);

    if (disable_doubling == 0)
        ini_section_delete_var(cat, "disable_doubling");
    else
        ini_section_set_int(cat, "disable_doubling", disable_doubling);

    if (video_grayscale == 0)
        ini_section_delete_var(cat, "video_grayscale");
    else
        ini_section_set_int(cat, "video_grayscale", video_grayscale);

    if (video_graytype == 0)
        ini_section_delete_var(cat, "video_graytype");
    else
        ini_section_set_int(cat, "video_graytype", video_graytype);

    if (rctrl_is_lalt == 0)
        ini_section_delete_var(cat, "rctrl_is_lalt");
    else
        ini_section_set_int(cat, "rctrl_is_lalt", rctrl_is_lalt);

    if (update_icons == 1)
        ini_section_delete_var(cat, "update_icons");
    else
        ini_section_set_int(cat, "update_icons", update_icons);

    if (usb_activity == 1)
        ini_section_delete_var(cat, "usb_activity");
    else
        ini_section_set_int(cat, "usb_activity", usb_activity);

    if (window_remember)
        ini_section_set_int(cat, "window_remember", window_remember);
    else
        ini_section_delete_var(cat, "window_remember");

    if (video_fullscreen)
        ini_section_set_int(cat, "start_in_fullscreen", video_fullscreen);
    else
        ini_section_delete_var(cat, "start_in_fullscreen");

    if (vid_resize & 2) {
        sprintf(temp, "%ix%i", fixed_size_x, fixed_size_y);
        ini_section_set_string(cat, "window_fixed_res", temp);
    } else
        ini_section_delete_var(cat, "window_fixed_res");

    if (sound_gain != 0)
        ini_section_set_int(cat, "sound_gain", sound_gain);
    else
        ini_section_delete_var(cat, "sound_gain");

    if (kbd_req_capture != 0)
        ini_section_set_int(cat, "kbd_req_capture", kbd_req_capture);
    else
        ini_section_delete_var(cat, "kbd_req_capture");

    if (hide_status_bar != 0)
        ini_section_set_int(cat, "hide_status_bar", hide_status_bar);
    else
        ini_section_delete_var(cat, "hide_status_bar");

    if (hide_tool_bar != 0)
        ini_section_set_int(cat, "hide_tool_bar", hide_tool_bar);
    else
        ini_section_delete_var(cat, "hide_tool_bar");

    if (video_vk_device != 0)
        ini_section_set_int(cat, "video_vk_device", video_vk_device);
    else
        ini_section_delete_var(cat, "video_vk_device");

    if (video_framerate != -1)
        ini_section_set_int(cat, "video_gl_framerate", video_framerate);
    else
        ini_section_delete_var(cat, "video_gl_framerate");
    if (video_vsync != 0)
        ini_section_set_int(cat, "video_gl_vsync", video_vsync);
    else
        ini_section_delete_var(cat, "video_gl_vsync");

    if (video_gl_input_scale != 1.0) {
        ini_section_set_double(cat, "video_gl_input_scale", video_gl_input_scale);
    } else {
        ini_section_delete_var(cat, "video_gl_input_scale");
    }

    if (video_gl_input_scale_mode != FULLSCR_SCALE_FULL) {
        ini_section_set_int(cat, "video_gl_input_scale_mode", video_gl_input_scale_mode);
    } else {
        ini_section_delete_var(cat, "video_gl_input_scale_mode");
    }

    if (force_constant_mouse)
        ini_section_set_int(cat, "force_constant_mouse", force_constant_mouse);
    else
        ini_section_delete_var(cat, "force_constant_mouse");

    if (pause_on_sleep)
        ini_section_delete_var(cat, "pause_on_sleep");
    else
        ini_section_set_int(cat, "pause_on_sleep", pause_on_sleep);

    if (fdd_sounds_enabled == 1)
        ini_section_delete_var(cat, "fdd_sounds_enabled");
    else
        ini_section_set_int(cat, "fdd_sounds_enabled", fdd_sounds_enabled);

    char cpu_buf[128] = { 0 };
    plat_get_cpu_string(cpu_buf, 128);
    ini_section_set_string(cat, "host_cpu", cpu_buf);

    if (EMU_BUILD_NUM != 0)
        ini_section_set_int(cat, "emu_build_num", EMU_BUILD_NUM);
    else
        ini_section_delete_var(cat, "emu_build_num");

    ini_section_delete_var(cat, "emu_build_dynarec_type");

    if (strnlen(uuid, sizeof(uuid) - 1) > 0)
        ini_section_set_string(cat, "uuid", uuid);
    else
        ini_section_delete_var(cat, "uuid");

    if (gdbstub_port == 12345)
        ini_section_delete_var(cat, "gdbstub_port");
    else
        ini_section_set_int(cat, "gdbstub_port", gdbstub_port);

    ini_delete_section_if_empty(config, cat);
}

/* Save monitor section. */
static void
save_monitor_section(const char *name, const monitor_settings_t *ms)
{
    ini_section_t       cat;
    char                temp[512];

    cat = ini_find_or_create_section(config, name);

    if (window_remember) {
        sprintf(temp, "%i, %i, %i, %i", ms->mon_window_x, ms->mon_window_y,
                ms->mon_window_w, ms->mon_window_h);

        ini_section_set_string(cat, "window_coordinates", temp);
        if (ms->mon_window_maximized != 0)
            ini_section_set_int(cat, "window_maximized", ms->mon_window_maximized);
        else
            ini_section_delete_var(cat, "window_maximized");
    } else {
        ini_section_delete_var(cat, "window_coordinates");
        ini_section_delete_var(cat, "window_maximized");
    }

    if (ms->mon_window_hidden)
        ini_section_set_int(cat, "window_hidden", 1);
    else
        ini_section_delete_var(cat, "window_hidden");

    ini_delete_section_if_empty(config, cat);
}

static void
save_monitor(int monitor_index, const monitor_settings_t *ms)
{
    char name[sizeof("Monitor #") + 12];

    snprintf(name, sizeof(name), "Monitor #%i", monitor_index + 1);
    save_monitor_section(name, ms);
}

static void
save_monitor_named(const monitor_named_config_t *entry)
{
    char *name = malloc(sizeof(MONITOR_SECTION_PREFIX) + strlen(entry->name));

    if (!name)
        fatal("Unable to allocate a monitor section name\n");
    sprintf(name, MONITOR_SECTION_PREFIX "%s", entry->name);
    save_monitor_section(name, &entry->settings);
    free(name);
}

/* Save "Machine" section. */
static void
save_machine(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Machine");
    const char   *p;

    if (machine_migration_pending && (machine == machine_migration_target))
        p = machine_migration_from;
    else
        p = machine_get_internal_name();
    ini_section_set_string(cat, "machine", p);

    ini_section_set_string(cat, "cpu_family", cpu_f->internal_name);
    ini_section_set_uint(cat, "cpu_speed", cpu_f->cpus[cpu].rspeed);
    ini_section_set_double(cat, "cpu_multi", cpu_f->cpus[cpu].multi);
    const pentium_step_t *step = pentium_step_for(cpu_f, &cpu_f->cpus[cpu], cpu_stepping);
    if (step)
        ini_section_set_string(cat, "cpu_stepping", step->spec);
    else
        ini_section_delete_var(cat, "cpu_stepping");
    if (cpu_override)
        ini_section_set_int(cat, "cpu_override", cpu_override);
    else
        ini_section_delete_var(cat, "cpu_override");
    if (cpu_override_interpreter)
        ini_section_set_int(cat, "cpu_override_interpreter", cpu_override_interpreter);
    else
        ini_section_delete_var(cat, "cpu_override_interpreter");

    if (cpu_legacy_808x)
        ini_section_set_int(cat, "cpu_legacy_808x", cpu_legacy_808x);
    else
        ini_section_delete_var(cat, "cpu_legacy_808x");
    if (cpu_debug_regs_486)
        ini_section_set_int(cat, "cpu_debug_regs_486", cpu_debug_regs_486);
    else
        ini_section_delete_var(cat, "cpu_debug_regs_486");

    if (weitek_fpu)
        ini_section_set_int(cat, "weitek_fpu", weitek_fpu);
    else
        ini_section_delete_var(cat, "weitek_fpu");

    ini_section_delete_var(cat, "weitek_3167");
    ini_section_delete_var(cat, "weitek_4167");

    /* Downgrade compatibility with the previous CPU model system. */
    ini_section_delete_var(cat, "cpu_manufacturer");
    ini_section_delete_var(cat, "cpu");

    if (cpu_waitstates == 0)
        ini_section_delete_var(cat, "cpu_waitstates");
    else
        ini_section_set_int(cat, "cpu_waitstates", cpu_waitstates);

    if (fpu_type == 0)
        ini_section_delete_var(cat, "fpu_type");
    else
        ini_section_set_string(cat, "fpu_type", fpu_get_internal_name(cpu_f, cpu, fpu_type));

    /* Write the mem_size explicitly to the setttings in order to help managers
       to display it without having the actual machine table. */
    ini_section_set_int(cat, "mem_size", mem_size);

    if (mem_ecc == 0)
        ini_section_delete_var(cat, "mem_ecc");
    else
        ini_section_set_int(cat, "mem_ecc", mem_ecc);

    if (mem_ecc_rate == 0)
        ini_section_delete_var(cat, "mem_ecc_rate");
    else
        ini_section_set_int(cat, "mem_ecc_rate", mem_ecc_rate);

    ini_section_set_int(cat, "cpu_use_dynarec", cpu_use_dynarec);

    if (fpu_softfloat == 0)
        ini_section_delete_var(cat, "fpu_softfloat");
    else
        ini_section_set_int(cat, "fpu_softfloat", fpu_softfloat);

    if (time_sync & TIME_SYNC_ENABLED)
        if (time_sync & TIME_SYNC_UTC)
            ini_section_set_string(cat, "time_sync", "utc");
        else
            ini_section_delete_var(cat, "time_sync");
    else
        ini_section_set_string(cat, "time_sync", "disabled");

    /* At most one of the two year settings is written. Fixed year wins. */
    if (time_fixed_year != 0) {
        ini_section_set_int(cat, "time_fixed_year", time_fixed_year);
        ini_section_delete_var(cat, "time_offset_years");
    } else if (time_offset_years != 0) {
        ini_section_set_int(cat, "time_offset_years", time_offset_years);
        ini_section_delete_var(cat, "time_fixed_year");
    } else {
        ini_section_delete_var(cat, "time_offset_years");
        ini_section_delete_var(cat, "time_fixed_year");
    }

    if (time_keep_date)
        ini_section_set_int(cat, "time_keep_date", 1);
    else
        ini_section_delete_var(cat, "time_keep_date");

    if (pit_mode == -1)
        ini_section_delete_var(cat, "pit_mode");
    else
        ini_section_set_int(cat, "pit_mode", pit_mode);

    if (cpu_dyn_accurate_fpu_env == 0)
        ini_section_delete_var(cat, "cpu_dyn_accurate_fpu_env");
    else
        ini_section_set_int(cat, "cpu_dyn_accurate_fpu_env", cpu_dyn_accurate_fpu_env);

    ini_section_delete_var(cat, "cpu_dyn_block_link");

    ini_delete_section_if_empty(config, cat);
}

/* Save "Video" section. */
static void
save_video(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Video");

    ini_section_set_string(cat, "gfxcard",
                           video_get_internal_name(gfxcard[0]));

    if (monitor_edid)
        ini_section_set_int(cat, "monitor_edid", monitor_edid);
    else
        ini_section_delete_var(cat, "monitor_edid");

    if (monitor_edid_path[0])
        ini_section_set_string(cat, "monitor_edid_path", monitor_edid_path);
    else
        ini_section_delete_var(cat, "monitor_edid_path");

    if (vid_cga_comp_brightness)
        ini_section_set_int(cat, "vid_cga_comp_brightness", vid_cga_comp_brightness);
    else
        ini_section_delete_var(cat, "vid_cga_comp_brightness");

    if (vid_cga_comp_sharpness)
        ini_section_set_int(cat, "vid_cga_comp_sharpness", vid_cga_comp_sharpness);
    else
        ini_section_delete_var(cat, "vid_cga_comp_sharpness");

    if (vid_cga_comp_contrast != 100)
        ini_section_set_int(cat, "vid_cga_comp_contrast", vid_cga_comp_contrast);
    else
        ini_section_delete_var(cat, "vid_cga_comp_contrast");

    if (vid_cga_comp_hue)
        ini_section_set_int(cat, "vid_cga_comp_hue", vid_cga_comp_hue);
    else
        ini_section_delete_var(cat, "vid_cga_comp_hue");

    if (vid_cga_comp_saturation != 100)
        ini_section_set_int(cat, "vid_cga_comp_saturation", vid_cga_comp_saturation);
    else
        ini_section_delete_var(cat, "vid_cga_comp_saturation");

    if (powervr_enabled == 0)
        ini_section_delete_var(cat, "powervr");
    else
        ini_section_set_int(cat, "powervr", powervr_enabled);

    if (voodoo_enabled == 0)
        ini_section_delete_var(cat, "voodoo");
    else
        ini_section_set_int(cat, "voodoo", voodoo_enabled);

    if (ibm8514_standalone_enabled == 0)
        ini_section_delete_var(cat, "8514a");
    else
        ini_section_set_int(cat, "8514a", ibm8514_standalone_enabled);

    if (xga_standalone_enabled == 0)
        ini_section_delete_var(cat, "xga");
    else
        ini_section_set_int(cat, "xga", xga_standalone_enabled);

    if (da2_standalone_enabled == 0)
        ini_section_delete_var(cat, "da2");
    else
        ini_section_set_int(cat, "da2", da2_standalone_enabled);

    if (pc98_wab_enabled == 0)
        ini_section_delete_var(cat, "pc98_wab");
    else
        ini_section_set_int(cat, "pc98_wab", pc98_wab_enabled);

    for (int i = 1; i < GFXCARD_MAX; i++) {
        char key[32];
        snprintf(key, sizeof(key), "gfxcard_%d", i + 1);
        if (gfxcard[i] == VID_NONE)
            ini_section_delete_var(cat, key);
        else
            ini_section_set_string(cat, key, video_get_internal_name(gfxcard[i]));
    }

    if (show_second_monitors == 1)
        ini_section_delete_var(cat, "show_second_monitors");
    else
        ini_section_set_int(cat, "show_second_monitors", show_second_monitors);

    if (video_fullscreen_scale_maximized == 0)
        ini_section_delete_var(cat, "video_fullscreen_scale_maximized");
    else
        ini_section_set_int(cat, "video_fullscreen_scale_maximized", video_fullscreen_scale_maximized);

    ini_delete_section_if_empty(config, cat);
    video_input_save_ini(config);
    tv_station_save_ini(config);
    input_route_save(config);
}

/* Save "Input Devices" section. */
static void
save_input_devices(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Input devices");
    char          temp[512];
    char          tmp2[32];

    ini_section_set_string(cat, "keyboard_type", keyboard_get_internal_name(keyboard_type));

    if (keyboard_repeat_mode == KEYBOARD_REPEAT_HOST)
        ini_section_set_string(cat, "keyboard_repeat", "host");
    else
        ini_section_delete_var(cat, "keyboard_repeat");

    ini_section_set_string(cat, "mouse_type", mouse_get_internal_name(mouse_type));

    ini_section_set_string(cat, "tablet_type", tablet_get_internal_name(tablet_type));

    uint8_t joy_insn = 0;
    for (int js = 0; js < MAX_JOYSTICKS; js++) {
        sprintf(temp, "joystick_%i_creative_model", js);
        if ((joystick_type[joy_insn] == joystick_get_from_internal_name("creative_cobra")) &&
            (joystick_state[0][js].creative_pad_model == CREATIVE_PAD_GAMEPAD_I))
            ini_section_set_string(cat, temp, "gamepad_i");
        else
            ini_section_delete_var(cat, temp);
    }

    if (!joystick_type[joy_insn]) {
        ini_section_delete_var(cat, "joystick_type");

        for (int js = 0; js < MAX_PLAT_JOYSTICKS; js++) {
            sprintf(temp, "joystick_%i_nr", js);
            ini_section_delete_var(cat, temp);

            // --- Save Axis Mappings ---
            for (int axis_nr = 0; axis_nr < MAX_JOY_AXES; axis_nr++) {
                sprintf(temp, "joystick_%i_axis_%i", js, axis_nr);
                ini_section_delete_var(cat, temp);
            }

            // --- Save Button Mappings ---
            for (int button_nr = 0; button_nr < MAX_JOY_BUTTONS; button_nr++) {
                sprintf(temp, "joystick_%i_button_%i", js, button_nr);
                ini_section_delete_var(cat, temp);
            }

            // --- Save POV (Hat Switch) Mappings ---
            for (int pov_nr = 0; pov_nr < MAX_JOY_POVS; pov_nr++) {
                sprintf(temp, "joystick_%i_pov_%i", js, pov_nr);
                ini_section_delete_var(cat, temp);
            }
        }
    } else {
        uint8_t gp = 0;

        ini_section_set_string(cat, "joystick_type", joystick_get_internal_name(joystick_type[joy_insn]));

        for (int js = 0; js < joystick_get_max_joysticks(joystick_type[joy_insn]); js++) {
            sprintf(temp, "joystick_%i_nr", js);
            ini_section_set_int(cat, temp, joystick_state[gp][js].plat_joystick_nr);

            if (joystick_state[gp][js].plat_joystick_nr) {
                // --- Save Axis Mappings ---
                for (int axis_nr = 0; axis_nr < joystick_get_axis_count(joystick_type[joy_insn]); axis_nr++) {
                    sprintf(temp, "joystick_%i_axis_%i", js, axis_nr);
                    /* A mapping not yet picked (this slot's host pad is not
                       present) stays out of the file, so it is picked when
                       the pad is. */
                    if (joystick_state[gp][js].axis_mapping_unset & (1u << axis_nr))
                        ini_section_delete_var(cat, temp);
                    else
                        ini_section_set_int(cat, temp, joystick_state[gp][js].axis_mapping[axis_nr]);
                }

                // --- Save Button Mappings ---
                for (int button_nr = 0; button_nr < joystick_get_button_count(joystick_type[joy_insn]); button_nr++) {
                    sprintf(temp, "joystick_%i_button_%i", js, button_nr);
                    ini_section_set_int(cat, temp, joystick_state[gp][js].button_mapping[button_nr]);
                }

                // --- Save POV (Hat Switch) Mappings ---
                for (int pov_nr = 0; pov_nr < joystick_get_pov_count(joystick_type[joy_insn]); pov_nr++) {
                    sprintf(temp, "joystick_%i_pov_%i", js, pov_nr);
                    sprintf(tmp2, "%i, %i", joystick_state[gp][js].pov_mapping[pov_nr][0],
                                            joystick_state[gp][js].pov_mapping[pov_nr][1]);
                    ini_section_set_string(cat, temp, tmp2);
                }
            }
        }
    }

    if (tablet_tool_type != 1)
        ini_section_set_int(cat, "tablet_tool_type", tablet_tool_type);
    else
        ini_section_delete_var(cat, "tablet_tool_type");

    if (mouse_input_mode_initial != 0)
        ini_section_set_int(cat, "mouse_input_mode_initial", mouse_input_mode_initial);
    else
        ini_section_delete_var(cat, "mouse_input_mode_initial");

    ini_delete_section_if_empty(config, cat);
}

/* Save "Sound" section. */
static void
save_sound(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Sound");
    const unsigned routes = sound_playback_get_routes();
    if ((routes & PLAYBACK_CARD_MASK) == PLAYBACK_CARD_MASK)
        ini_section_delete_var(cat, "playback_slots");
    else
        ini_section_set_int(cat, "playback_slots", routes & PLAYBACK_CARD_MASK);
    if ((routes >> SOUND_CARD_MAX) == PLAYBACK_SYSTEM_MASK)
        ini_section_delete_var(cat, "playback_system");
    else
        ini_section_set_int(cat, "playback_system", routes >> SOUND_CARD_MAX);
    sound_source_save_routes();

    for (int source = 0; source < SOUND_PLAYBACK_COUNT; ++source)
        sound_outputs_save(cat, playback_keys[source], sound_playback_get_outputs(source), 0);

    if (sound_card_current[0] == 0)
        ini_section_delete_var(cat, "sndcard");
    else
        ini_section_set_string(cat, "sndcard", sound_card_get_internal_name(sound_card_current[0]));

    if (sound_card_current[1] == 0)
        ini_section_delete_var(cat, "sndcard2");
    else
        ini_section_set_string(cat, "sndcard2", sound_card_get_internal_name(sound_card_current[1]));

    if (sound_card_current[2] == 0)
        ini_section_delete_var(cat, "sndcard3");
    else
        ini_section_set_string(cat, "sndcard3", sound_card_get_internal_name(sound_card_current[2]));

    if (sound_card_current[3] == 0)
        ini_section_delete_var(cat, "sndcard4");
    else
        ini_section_set_string(cat, "sndcard4", sound_card_get_internal_name(sound_card_current[3]));

    if (!strcmp(midi_out_device_get_internal_name(midi_output_device_current), "none"))
        ini_section_delete_var(cat, "midi_device");
    else
        ini_section_set_string(cat, "midi_device", midi_out_device_get_internal_name(midi_output_device_current));

    if (!strcmp(midi_in_device_get_internal_name(midi_input_device_current), "none"))
        ini_section_delete_var(cat, "midi_in_device");
    else
        ini_section_set_string(cat, "midi_in_device", midi_in_device_get_internal_name(midi_input_device_current));

    if (mpu401_standalone_enable == 0)
        ini_section_delete_var(cat, "mpu401_standalone");
    else
        ini_section_set_int(cat, "mpu401_standalone", mpu401_standalone_enable);

    /* Downgrade compatibility for standalone SSI-2001, CMS and GUS from v3.11 and older. */
    const char *legacy_cards[][2] = {
        {"ssi2001",      "ssi2001"},
        { "gameblaster", "cms"    },
        { "gus",         "gus"    }
    };
    for (int i = 0; i < (sizeof(legacy_cards) / sizeof(legacy_cards[0])); i++) {
        int card_id = sound_card_get_from_internal_name(legacy_cards[i][1]);
        for (int j = 0; j < (sizeof(sound_card_current) / sizeof(sound_card_current[0])); j++) {
            if (sound_card_current[j] == card_id) {
                /* A special value of 2 still enables the cards on older versions,
                   but lets newer versions know that they've already been migrated. */
                ini_section_set_int(cat, legacy_cards[i][0], 2);
                card_id = 0; /* mark as found */
                break;
            }
        }
        if (card_id > 0) /* not found */
            ini_section_delete_var(cat, legacy_cards[i][0]);
    }

    ini_section_delete_var(cat, "sound_type");

    if (speaker_profile == SPEAKER_DEFAULT)
        ini_section_delete_var(cat, "speaker_profile");
    else
        ini_section_set_string(cat, "speaker_profile", speaker_profile_name(speaker_profile));

#ifdef PHYSICAL_STORAGE
    if (storage_case)
        ini_section_set_string(cat, "storage_case", storage_case_name(storage_case));
    else
        ini_section_delete_var(cat, "storage_case");
    if (fan_control == FAN_AUTO)
        ini_section_delete_var(cat, "cpu_fan_control");
    else
        ini_section_set_string(cat, "cpu_fan_control", fan_control == FAN_THERMISTOR ? "thermistor" :
                              fan_control == FAN_MOTHERBOARD ? "motherboard" : "fixed");
    save_fan(cat, PS_FAN_CPU, "fan_cpu_model", "fan_cpu_rpm", fan_cpu_rpm);
    save_fan(cat, PS_FAN_PSU, "fan_psu_model", "fan_psu_rpm", fan_psu_rpm);
    save_fan(cat, PS_FAN_CASE, "fan_case_model", "fan_case_rpm", fan_case_rpm);
#endif
    if (fm_driver == FM_DRV_NUKED)
        ini_section_delete_var(cat, "fm_driver");
    else
        ini_section_set_string(cat, "fm_driver", "ymfm");

    if (cms_legacy)
        ini_section_set_string(cat, "cms_driver", "legacy");
    else
        ini_section_delete_var(cat, "cms_driver");

    /* These were moved to the global configuration. */
    ini_section_delete_var(cat, "sound_backend");
    ini_section_delete_var(cat, "sound_output_device");

    if (sound_input_dev_name[0] == '\0')
        ini_section_delete_var(cat, "sound_input_dev_name");
    else
        ini_section_set_string(cat, "sound_input_dev_name", sound_input_dev_name);

    if (sound_input_enabled)
        ini_section_set_int(cat, "sound_input_enabled", sound_input_enabled);
    else
        ini_section_delete_var(cat, "sound_input_enabled");

    ini_section_delete_var(cat, "sound_sample_rate");

    if (sb_input_rate == FREQ_44100)
        ini_section_delete_var(cat, "sound_input_rate");
    else
        ini_section_set_int(cat, "sound_input_rate", sb_input_rate);

    ini_delete_section_if_empty(config, cat);

    fm_radio_save_ini(config);
}

/* Save "Network" section. */
static void
save_network(void)
{
    char            temp[512];
    ini_section_t   cat       = ini_find_or_create_section(config, "Network");
    netcard_conf_t *nc;

    ini_section_delete_var(cat, "net_type");
    ini_section_delete_var(cat, "net_host_device");
    ini_section_delete_var(cat, "net_card");

    for (uint8_t c = 0; c < NET_CARD_MAX; c++) {
        nc = &net_cards_conf[c];

        sprintf(temp, "net_%02i_card", c + 1);
        if (nc->device_num == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, network_card_get_internal_name(nc->device_num));

        sprintf(temp, "net_%02i_net_type", c + 1);
        switch(nc->net_type) {
            case NET_TYPE_NONE:
                ini_section_delete_var(cat, temp);
                break;
            case NET_TYPE_SLIRP:
                ini_section_set_string(cat, temp, "slirp");
                break;
            case NET_TYPE_PCAP:
                ini_section_set_string(cat, temp, "pcap");
                break;
            case NET_TYPE_VDE:
                ini_section_set_string(cat, temp, "vde");
                break;
            case NET_TYPE_TAP:
                ini_section_set_string(cat, temp, "tap");
                break;
            case NET_TYPE_NLSWITCH:
                ini_section_set_string(cat, temp, "nlswitch");
                break;
            case NET_TYPE_NRSWITCH:
                ini_section_set_string(cat, temp, "nrswitch");
                break;
            default:
                break;
        }

        sprintf(temp, "net_%02i_host_device", c + 1);
        if (nc->host_dev_name[0] != '\0') {
            if (!strcmp(nc->host_dev_name, "none"))
                ini_section_delete_var(cat, temp);
            else
                ini_section_set_string(cat, temp, nc->host_dev_name);
        } else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "net_%02i_link", c + 1);
        if (nc->link_state == (NET_LINK_10_HD | NET_LINK_10_FD |
                               NET_LINK_100_HD | NET_LINK_100_FD |
                               NET_LINK_1000_HD | NET_LINK_1000_FD))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, nc->link_state);

        if (nc->net_type == NET_TYPE_SLIRP && nc->slirp_net[0] != '\0') {
            sprintf(temp, "net_%02i_addr", c + 1);
            ini_section_set_string(cat, temp, nc->slirp_net);
        } else {
            sprintf(temp, "net_%02i_addr", c + 1);
            ini_section_delete_var(cat, temp);
        }

        sprintf(temp, "net_%02i_slirp_8023_rx", c + 1);
        if (nc->net_type == NET_TYPE_SLIRP && nc->slirp_8023_rx)
            ini_section_set_int(cat, temp, 1);
        else
            ini_section_delete_var(cat, temp);

        snprintf(temp, sizeof(temp), "net_%02i_tftp_path", c + 1);
        if (nc->net_type == NET_TYPE_SLIRP && nc->slirp_tftp_path[0] != '\0')
            ini_section_set_string(cat, temp, nc->slirp_tftp_path);
        else
            ini_section_delete_var(cat, temp);

        snprintf(temp, sizeof(temp), "net_%02i_bootfile", c + 1);
        if (nc->net_type == NET_TYPE_SLIRP && nc->slirp_tftp_path[0] != '\0' && nc->slirp_bootfile[0] != '\0')
            ini_section_set_string(cat, temp, nc->slirp_bootfile);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "net_%02i_secret", c + 1);
        if (nc->secret[0] == '\0')
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, net_cards_conf[c].secret);

        sprintf(temp, "net_%02i_promisc", c + 1);
        if (nc->promisc_mode == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, nc->promisc_mode);

        sprintf(temp, "net_%02i_nrs_host", c + 1);
        if (nc->nrs_hostname[0] == '\0')
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, net_cards_conf[c].nrs_hostname);
    }

    ini_delete_section_if_empty(config, cat);
}

/* Save "Ports" section. */
static void
save_ports(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Ports (COM & LPT)");
    char          temp[512];

    int           has_jumpers = machine_has_jumpered_ecp_dma(machine, DMA_ANY);
    int           def_jumper  = machine_get_default_jumpered_ecp_dma(machine);

    if (!has_jumpers || (jumpered_internal_ecp_dma == def_jumper))
        ini_section_delete_var(cat, "jumpered_internal_ecp_dma");
    else if (has_jumpers && !(machine_has_jumpered_ecp_dma(machine, jumpered_internal_ecp_dma))) {
        jumpered_internal_ecp_dma = def_jumper;
        ini_section_set_int(cat, "jumpered_internal_ecp_dma", jumpered_internal_ecp_dma);
    } else
        ini_section_set_int(cat, "jumpered_internal_ecp_dma", jumpered_internal_ecp_dma);

    if ((serial_board_type > 0) && (serial_board_type < serial_board_get_ndev()))
        ini_section_set_string(cat, "serial_board", serial_board_get_internal_name(serial_board_type));
    else if (machine_has_bus(machine, MACHINE_PC98) && (com_ports[1].enabled || com_ports[2].enabled))
        /* A missing key would make load_ports() fit a PC-9861K on the next boot. */
        ini_section_set_string(cat, "serial_board", "none");
    else
        ini_section_delete_var(cat, "serial_board");

    for (int c = 0; c < (SERIAL_MAX - 1); c++) {
        sprintf(temp, "serial%d_enabled", c + 1);
        if (com_ports[c].enabled == serial_default_enabled(c))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, com_ports[c].enabled);

        sprintf(temp, "serial%d_device", c + 1);
        if (com_ports[c].device == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, char_get_device(com_ports[c].device)->internal_name);
    }

    for (int c = 0; c < PARALLEL_MAX; c++) {
        sprintf(temp, "lpt%d_enabled", c + 1);
        int d = (c == 0) ? 1 : 0;
        if (lpt_ports[c].enabled == d)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, lpt_ports[c].enabled);

        sprintf(temp, "lpt%d_device", c + 1);
        if (lpt_ports[c].device == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, char_get_device(lpt_ports[c].device)->internal_name);
    }

    if (usb_card_type == 0)
        ini_section_delete_var(cat, "usb_card");
    else
        ini_section_set_string(cat, "usb_card", usb_card_get_internal_name(usb_card_type));

    if (usb_hub_type == 0)
        ini_section_delete_var(cat, "usb_hub");
    else
        ini_section_set_string(cat, "usb_hub", usb_hub_get_internal_name(usb_hub_type));

    if (usb_msd_type == 0)
        ini_section_delete_var(cat, "usb_msd");
    else
        ini_section_set_string(cat, "usb_msd", usb_msd_get_internal_name(usb_msd_type));

    /* Written only for a device the user unplugged, or moved to a port. */
    for (int i = 0; i < USB_SLOTS; i++) {
        char port[USB_PORT_LABEL];

        sprintf(temp, "%s_connected", usb_slot_internal_name(i));
        if (usb_slot_wanted(i))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, 0);

        sprintf(temp, "%s_port", usb_slot_internal_name(i));
        usb_slot_port(i, port);
        if (port[0] == '\0')
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, port);
    }

#if 0
// TODO: Save
    for (c = 0; c < GAMEPORT_MAX; c++) {
        sprintf(temp, "gameport%d_enabled", c + 1);
        d = (c == 0) ? 1 : 0;
        if (game_ports[c].enabled == d)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, game_ports[c].enabled);

        sprintf(temp, "gameport%d_device", c + 1);
        if (game_ports[c].device == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp,
                                   gameport_get_internal_name(game_ports[c].device));
    }

    for (uint8_t c = 0; c < GAMEPORT_MAX; c++) {
        sprintf(temp, "gameport%d_enabled", c);
        if (gameport_type[c] == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp,
                                   gameport_get_internal_name(gameport_type[c]));
    }
#endif

    ini_delete_section_if_empty(config, cat);
}

static void
save_image_file(char *cat, char *var, char *src)
{
    char  temp[2048] = { 0 };
    char *prefix     = "";
    char *slash      = NULL;
    char *above      = NULL;
    char *above2     = NULL;
    char *above3     = NULL;

    size_t len = strlen(usr_path);
    if ((len >= 2) && ((slash = memrmem(usr_path + len - 2, usr_path, "/")) != NULL)) {
        slash++;
        above = (char *) calloc(1, slash - usr_path + 1);
        memcpy(above, usr_path, slash - usr_path);

        len = strlen(above);
        if ((len >= 2) && ((slash = memrmem(above + len - 2, above, "/")) != NULL)) {
            slash++;
            above2 = (char *) calloc(1, slash - above + 1);
            memcpy(above2, above, slash - above);

            len = strlen(above2);
            if ((len >= 2) && ((slash = memrmem(above2 + len - 2, above2, "/")) != NULL)) {
                slash++;
                above3 = (char *) calloc(1, slash - above2 + 1);
                memcpy(above3, above2, slash - above2);
            }
        }
    }

    path_normalize(src);

    if (strstr(src, "wp://") == src) {
        src    += 5;
        prefix  = "wp://";
    } else if (strstr(src, "hsf://") == src) {
        src    += 6;
        prefix  = "hsf://";
    } else if (strstr(src, "udf://") == src) {
        src    += 6;
        prefix  = "udf://";
    }

    if (strstr(src, "ioctl://") == src)
        snprintf(temp, 2048, "%s", src);
    else if (!strnicmp(src, usr_path, strlen(usr_path)))
        snprintf(temp, 2048, "%s%s", prefix, &src[strlen(usr_path)]);
    /* Do not relativize to root. */
    else if ((above2 != NULL) && (above3 != NULL) && !strnicmp(src, above2, strlen(above2)))
        snprintf(temp, 2048, "%s../../%s", prefix, &src[strlen(above2)]);
    /* Do not relativize to root. */
    else if ((above != NULL) && (above2 != NULL) && !strnicmp(src, above, strlen(above)))
        snprintf(temp, 2048, "%s../%s", prefix, &src[strlen(above)]);
    else if (!strnicmp(src, exe_path, strlen(exe_path)))
        snprintf(temp, 2048, "%s<exe_path>/%s", prefix, &src[strlen(exe_path)]);
    else
        snprintf(temp, 2048, "%s%s", prefix, src);
    temp[2047] = 0x00;

    ini_section_set_string(cat, var, temp);

    if (above3 != NULL)
        free(above3);

    if (above2 != NULL)
        free(above2);

    if (above != NULL)
        free(above);
}

/* Saves the playlist that the image of a drive is from, with keys as for load_playlist(). */
static void
save_playlist(ini_section_t cat, const char *drive, media_kind_t kind, int id, int attached)
{
    char temp[512];
    char fn[MAX_IMAGE_PATH_LEN];
    int  index = 0;

    const int has_playlist = attached && media_get_playlist(kind, id, fn, sizeof(fn), &index);

    snprintf(temp, sizeof(temp), "%s_%02i_playlist", drive, id + 1);
    if (has_playlist)
        save_image_file(cat, temp, fn);
    else
        ini_section_delete_var(cat, temp);

    snprintf(temp, sizeof(temp), "%s_%02i_playlist_index", drive, id + 1);
    if (has_playlist)
        ini_section_set_int(cat, temp, index);
    else
        ini_section_delete_var(cat, temp);
}

/* Save "USB flash drives" section. */
static void
save_usb_flash_drives(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "USB flash drives");
    char          temp[512];
    char          label[USB_PORT_LABEL];
    char          fn[MAX_IMAGE_PATH_LEN];
    char          path[MAX_IMAGE_PATH_LEN + 8];
    uint8_t       wp;

    for (int c = 0; c < USB_PORTS_MAX; c++) {
        if (usb_flash_cfg_get(c, label, fn, &wp)) {
            sprintf(temp, "usb_flash_%02i_port", c + 1);
            ini_section_set_string(cat, temp, label);
            sprintf(temp, "usb_flash_%02i_fn", c + 1);
            snprintf(path, sizeof(path), "%s%s", wp ? "wp://" : "", fn);
            save_image_file(cat, temp, path);
        } else {
            sprintf(temp, "usb_flash_%02i_port", c + 1);
            ini_section_delete_var(cat, temp);
            sprintf(temp, "usb_flash_%02i_fn", c + 1);
            ini_section_delete_var(cat, temp);
        }
    }

    for (int i = 0; i < MAX_PREV_IMAGES; i++) {
        sprintf(temp, "usb_flash_image_history_%02i", i + 1);
        if (!usb_flash_history_get(i, path, sizeof(path)))
            ini_section_delete_var(cat, temp);
        else {
            save_image_file(cat, temp, path);
        }
    }

    ini_delete_section_if_empty(config, cat);
}

/* Save "Storage Controllers" section. */
static void
save_storage_controllers(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Storage controllers");
    char          temp[512];
    int           c;
    char          *def_hdc;

    ini_section_delete_var(cat, "scsicard");

    for (c = 0; c < SCSI_CARD_MAX; c++) {
        sprintf(temp, "scsicard_%d", c + 1);

        if ((scsi_card_current[c] == SCSI_CARD_NONE) ||
            ((c > 0) && (scsi_card_current[c] == SCSI_CARD_INTERNAL)))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp,
                                   scsi_card_get_internal_name(scsi_card_current[c]));
    }

    if (fdc_current[0] == FDC_INTERNAL)
        ini_section_delete_var(cat, "fdc");
    else
        ini_section_set_string(cat, "fdc",
                               fdc_card_get_internal_name(fdc_current[0]));

    ini_section_delete_var(cat, "hdc");

    for (c = 0; c < HDC_MAX; c++) {
        sprintf(temp, "hdc_%d", c + 1);

        if ((c == 0) && machine_has_flags_64(machine, MACHINE_HDC))
            def_hdc = "internal";
        else
            def_hdc = "none";

        if (!strcmp(hdc_get_internal_name(hdc_current[c]), def_hdc) || ((c > 0) && (hdc_current[c] == 1)))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp,
                                   hdc_get_internal_name(hdc_current[c]));
    }

    /* Downgrade compatibility for standalone tertiary/quaternary IDE from v4.2 and older. */
    const char *legacy_cards[] = { "ide_ter", "ide_qua" };
    for (int i = 0; i < (sizeof(legacy_cards) / sizeof(legacy_cards[0])); i++) {
        int card_id = hdc_get_from_internal_name(legacy_cards[i]);
        for (int j = 0; j < (sizeof(sound_card_current) / sizeof(sound_card_current[0])); j++) {
            if (hdc_current[j] == card_id) {
                /* A special value of 2 still enables the cards on older versions,
                   but lets newer versions know that they've already been migrated. */
                ini_section_set_int(cat, legacy_cards[i], 2);
                card_id = 0; /* mark as found */
                break;
            }
        }
        if (card_id > 0) /* not found */
            ini_section_delete_var(cat, legacy_cards[i]);
    }

    if (cdrom_interface_current == 0)
        ini_section_delete_var(cat, "cdrom_interface");
    else
        ini_section_set_string(cat, "cdrom_interface",
                               cdrom_interface_get_internal_name(cdrom_interface_current));

    if (ide_turbo == 0)
        ini_section_delete_var(cat, "ide_turbo");
    else
        ini_section_set_int(cat, "ide_turbo", ide_turbo);

    /* The floppy tape is configured from the Tape drives tab now. */
    ini_section_delete_var(cat, "floppy_tape_enabled");
    ini_section_delete_var(cat, "floppy_tape_unit");
    ini_section_delete_var(cat, "floppy_tape_file");

    if (cassette_enable == 0)
        ini_section_delete_var(cat, "cassette_enabled");
    else
        ini_section_set_int(cat, "cassette_enabled", cassette_enable);

    if (strlen(cassette_fname) == 0)
        ini_section_delete_var(cat, "cassette_file");
    else
        save_image_file(cat, "cassette_file", cassette_fname);

    if (!strcmp(cassette_mode, "load"))
        ini_section_delete_var(cat, "cassette_mode");
    else
        ini_section_set_string(cat, "cassette_mode", cassette_mode);

    for (int i = 0; i < MAX_PREV_IMAGES; i++) {
        sprintf(temp, "cassette_image_history_%02i", i + 1);
        if ((cassette_image_history[i] == 0) || strlen(cassette_image_history[i]) == 0)
            ini_section_delete_var(cat, temp);
        else
            save_image_file(cat, temp, cassette_image_history[i]);
    }

    if (cassette_pos == 0)
        ini_section_delete_var(cat, "cassette_position");
    else
        ini_section_set_int(cat, "cassette_position", cassette_pos);

    if (cassette_srate == 44100)
        ini_section_delete_var(cat, "cassette_srate");
    else
        ini_section_set_int(cat, "cassette_srate", cassette_srate);

    if (cassette_append == 0)
        ini_section_delete_var(cat, "cassette_append");
    else
        ini_section_set_int(cat, "cassette_append", cassette_append);

    if (cassette_pcm == 0)
        ini_section_delete_var(cat, "cassette_pcm");
    else
        ini_section_set_int(cat, "cassette_pcm", cassette_pcm);

    ini_section_delete_var(cat, "cassette_writeprot");

    for (c = 0; c < CART_NUM; c++) {
        sprintf(temp, "cartridge_%02i_fn", c + 1);

        if (strlen(cart_fns[c]) == 0)
            ini_section_delete_var(cat, temp);
        else
            save_image_file(cat, temp, cart_fns[c]);

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "cartridge_%02i_image_history_%02i", c + 1, i + 1);
            if ((cart_image_history[c][i] == 0) || strlen(cart_image_history[c][i]) == 0)
                ini_section_delete_var(cat, temp);
            else
                save_image_file(cat, temp, cart_image_history[c][i]);
        }
    }

    /* Downgrade compatibility for standalone LBA Enhancer from v4.2 and older. */
    int card_id = isarom_get_from_internal_name("lba_enhancer");
    for (c = 0; c < ISAROM_MAX; c++) {
        if (isarom_type[c] == card_id) {
            /* A special value of 2 still enables the cards on older versions,
               but lets newer versions know that they've already been migrated. */
            ini_section_set_int(cat, "lba_enhancer_enabled", 2);
            card_id = 0; /* mark as found */
            break;
        }
    }
    if (card_id > 0) /* not found */
        ini_section_delete_var(cat, "lba_enhancer_enabled");

    ini_delete_section_if_empty(config, cat);
}

/* Save "Other Peripherals" section. */
static void
save_other_peripherals(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Other peripherals");
    char          temp[512];

    for (int slot = 0; slot < CAPTURE_CARD_MAX; ++slot) {
        char key[24];
        capture_card_config_key(key, sizeof(key), slot);
        if (capture_cards[slot] == CAPTURE_CARD_NONE)
            ini_section_delete_var(cat, key);
        else
            ini_section_set_string(cat, key, capture_card_get_internal_name(capture_cards[slot]));
    }

    if (bugger_enabled == 0)
        ini_section_delete_var(cat, "bugger_enabled");
    else
        ini_section_set_int(cat, "bugger_enabled", bugger_enabled);

    if (postcard_enabled == 0)
        ini_section_delete_var(cat, "postcard_enabled");
    else
        ini_section_set_int(cat, "postcard_enabled", postcard_enabled);

    if (unittester_enabled == 0)
        ini_section_delete_var(cat, "unittester_enabled");
    else
        ini_section_set_int(cat, "unittester_enabled", unittester_enabled);

    if (novell_keycard_enabled == 0)
        ini_section_delete_var(cat, "novell_keycard_enabled");
    else
        ini_section_set_int(cat, "novell_keycard_enabled", novell_keycard_enabled);

    if (softpower_enabled == 0)
        ini_section_delete_var(cat, "softpower_enabled");
    else
        ini_section_set_int(cat, "softpower_enabled", softpower_enabled);

    // MCA RAM Boards
    for (uint8_t c = 0; c < MCAMEM_MAX; c++) {
        sprintf(temp, "mcamem%d_type", c);
        if (mcamem_type[c] == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp,
                                   mcamem_get_internal_name(mcamem_type[c]));
    }

    // ISA RAM Boards
    for (uint8_t c = 0; c < ISAMEM_MAX; c++) {
        sprintf(temp, "isamem%d_type", c);
        if (isamem_type[c] == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp,
                                   isamem_get_internal_name(isamem_type[c]));
    }

    // ISA ROM Boards
    for (uint8_t c = 0; c < ISAROM_MAX; c++) {
        sprintf(temp, "isarom%d_type", c);
        if (isarom_type[c] == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp,
                                   isarom_get_internal_name(isarom_type[c]));
    }

    if (isartc_type == 0)
        ini_section_delete_var(cat, "isartc_type");
    else
        ini_section_set_string(cat, "isartc_type",
                               isartc_get_internal_name(isartc_type));

    {
        ini_section_t pc = ini_find_or_create_section(config, "PCMCIA");
        if (pcmcia_enabled)
            ini_section_set_string(pc, "controller", (char *) pcmcia_controller_get_internal_name(pcmcia_controller_type));
        else if (machine_get_pcmcia_device(machine) != NULL)
            ini_section_set_string(pc, "controller", "none"); /* not the default here */
        else
            ini_section_delete_var(pc, "controller");
        for (int s = 0; s < PCMCIA_SOCKETS; s++) {
            char           key[32], key_type[32], key_host[32], key_link[32];
            const uint32_t link = net_cards_conf[NET_CARD_MAX + s].link_state;
            sprintf(key, "socket_%c", 'a' + s);
            sprintf(key_type, "socket_%c_net_type", 'a' + s);
            sprintf(key_host, "socket_%c_net_host", 'a' + s);
            sprintf(key_link, "socket_%c_net_link", 'a' + s);
            if (pcmcia_card_type[s] > 0)
                ini_section_set_string(pc, key, (char *) pcmcia_card_get_internal_name(pcmcia_card_type[s]));
            else
                ini_section_delete_var(pc, key);
            if (pcmcia_card_is_network(pcmcia_card_type[s])) {
                ini_section_set_string(pc, key_type, (pcmcia_net_type[s] == NET_TYPE_PCAP) ? "pcap" :
                                                     ((pcmcia_net_type[s] == NET_TYPE_NONE) ? "none" : "slirp"));
                if ((pcmcia_net_type[s] == NET_TYPE_PCAP) && pcmcia_net_host[s][0])
                    ini_section_set_string(pc, key_host, pcmcia_net_host[s]);
                else
                    ini_section_delete_var(pc, key_host);
                if (link == (NET_LINK_10_HD | NET_LINK_10_FD | NET_LINK_100_HD | NET_LINK_100_FD |
                             NET_LINK_1000_HD | NET_LINK_1000_FD))
                    ini_section_delete_var(pc, key_link);
                else
                    ini_section_set_int(pc, key_link, link);
            } else {
                ini_section_delete_var(pc, key_type);
                ini_section_delete_var(pc, key_host);
                ini_section_delete_var(pc, key_link);
            }
            char fn[MAX_IMAGE_PATH_LEN];
            int  wp;
            const int have_cf = pcmcia_card_is_cf(pcmcia_card_type[s]) &&
                                pcmcia_cf_get_image(s, fn, sizeof(fn), &wp);
            sprintf(key, "socket_%c_cf_image", 'a' + s);
            if (have_cf)
                ini_section_set_string(pc, key, fn);
            else
                ini_section_delete_var(pc, key);
            sprintf(key, "socket_%c_cf_wp", 'a' + s);
            if (have_cf && wp)
                ini_section_set_int(pc, key, 1);
            else
                ini_section_delete_var(pc, key);
        }
        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            char key[32], fn[MAX_IMAGE_PATH_LEN];
            sprintf(key, "cf_image_history_%02i", i + 1);
            if (pcmcia_cf_history_get(i, fn, sizeof(fn)))
                ini_section_set_string(pc, key, fn);
            else
                ini_section_delete_var(pc, key);
        }
        ini_delete_section_if_empty(config, pc);
    }

    ini_delete_section_if_empty(config, cat);

#ifdef USE_VFIO
    ini_section_t vfio_cat = ini_find_or_create_section(config, "VFIO");
    char          devices[VFIO_DEVICE_MAX * (sizeof(vfio_device_conf[0].location) + 1)];

    /* The ROM files of devices no longer passed through are kept, for
       when they are again. */
    devices[0] = '\0';
    for (uint8_t c = 0; (c < VFIO_DEVICE_MAX) && vfio_device_conf[c].location[0]; c++) {
        if (devices[0])
            strcat(devices, " ");
        strcat(devices, vfio_device_conf[c].location);

        config_save_vfio_rom(vfio_device_conf[c].location, vfio_device_conf[c].rom_fn, vfio_device_conf[c].rom_enable);
    }

    if (devices[0])
        ini_section_set_string(vfio_cat, "devices", devices);
    else
        ini_section_delete_var(vfio_cat, "devices");

    ini_delete_section_if_empty(config, vfio_cat);
#endif
}

#ifndef USE_SDL_UI
/* Save "GL3 Shaders" section. */
static void
save_gl3_shaders(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "GL3 Shaders");
    char          temp[512];
    int shaders = 0, i = 0;

    for (i = 0; i < MAX_USER_SHADERS; i++) {
        if (gl3_shader_file[i][0] == 0) {
            temp[0] = 0;
            snprintf(temp, 512, "shader%d", i);
            ini_section_delete_var(cat, temp);
            break;
        }
        shaders++;
    }

    ini_section_set_int(cat, "shaders", shaders);
    if (shaders == 0) {
        ini_section_delete_var(cat, "shaders");
    } else {
        for (i = 0; i < shaders; i++) {
            temp[0] = 0;
            snprintf(temp, 512, "shader%d", i);
            ini_section_set_string(cat, temp, gl3_shader_file[i]);
        }
    }

    ini_delete_section_if_empty(config, cat);
}

/* Save "VK Shaders" section. */
static void
save_vk_shaders(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "VK Shaders");
    char          temp[512];
    int shaders = 0, i = 0;

    for (i = 0; i < MAX_USER_SHADERS; i++) {
        if (vk_shader_file[i][0] == 0) {
            temp[0] = 0;
            snprintf(temp, 512, "shader%d", i);
            ini_section_delete_var(cat, temp);
            break;
        }
        shaders++;
    }

    ini_section_set_int(cat, "shaders", shaders);
    if (shaders == 0) {
        ini_section_delete_var(cat, "shaders");
    } else {
        for (i = 0; i < shaders; i++) {
            temp[0] = 0;
            snprintf(temp, 512, "shader%d", i);
            ini_section_set_string(cat, temp, vk_shader_file[i]);
        }
    }

    ini_delete_section_if_empty(config, cat);
}
#endif

/* Save "Hard Disks" section. */
static void
save_hard_disks(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Hard disks");
    char          temp[32];
    char          tmp2[512];
    char         *p;

    memset(temp, 0x00, sizeof(temp));
    for (uint8_t c = 0; c < HDD_NUM; c++) {
        sprintf(temp, "hdd_%02i_parameters", c + 1);
        if (hdd_is_valid(c)) {
            p = hdd_bus_to_string(hdd[c].bus_type, 0);
            sprintf(tmp2, "%u, %u, %u, %i, %s",
                    hdd[c].spt, hdd[c].hpc, hdd[c].tracks, hdd[c].wp, p);
            ini_section_set_string(cat, temp, tmp2);
        } else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_mfm_channel", c + 1);
        if (hdd_is_valid(c) && (hdd[c].bus_type == HDD_BUS_MFM))
            ini_section_set_int(cat, temp, hdd[c].mfm_channel);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_xta_channel", c + 1);
        if (hdd_is_valid(c) && (hdd[c].bus_type == HDD_BUS_XTA))
            ini_section_set_int(cat, temp, hdd[c].xta_channel);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_sasi_channel", c + 1);
        if (hdd_is_valid(c) && (hdd[c].bus_type == HDD_BUS_SASI))
            ini_section_set_int(cat, temp, hdd[c].sasi_channel);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_esdi_channel", c + 1);
        if (hdd_is_valid(c) && (hdd[c].bus_type == HDD_BUS_ESDI))
            ini_section_set_int(cat, temp, hdd[c].esdi_channel);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_ide_channel", c + 1);
        if (!hdd_is_valid(c) || ((hdd[c].bus_type != HDD_BUS_IDE) &&
            (hdd[c].bus_type != HDD_BUS_ATAPI)))
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%u:%u", hdd[c].ide_channel >> 1, hdd[c].ide_channel & 1);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "hdd_%02i_lpt_port", c + 1);
        if (!hdd_is_valid(c) || (hdd[c].bus_type != HDD_BUS_LPT))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, hdd[c].channel);

        sprintf(temp, "hdd_%02i_lpt_bridge", c + 1);
        if (!hdd_is_valid(c) || (hdd[c].bus_type != HDD_BUS_LPT))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, hdd_lpt_bridge_get_internal_name(hdd[c].lpt_bridge));

        sprintf(temp, "hdd_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_scsi_location", c + 1);
        if (hdd[c].bus_type != HDD_BUS_SCSI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%01u:%02u", hdd[c].scsi_id >> 4,
                    hdd[c].scsi_id & 15);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "hdd_%02i_fn", c + 1);
        if (hdd_is_valid(c) && (strlen(hdd[c].fn) != 0))
            save_image_file(cat, temp, hdd[c].fn);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_vhd_blocksize", c + 1);
        if (hdd_is_valid(c) && (hdd[c].vhd_blocksize > 0))
            ini_section_set_int(cat, temp, hdd[c].vhd_blocksize);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_vhd_parent", c + 1);
        if (hdd_is_valid(c) && hdd[c].vhd_parent[0]) {
            path_normalize(hdd[c].vhd_parent);
            ini_section_set_string(cat, temp, hdd[c].vhd_parent);
        } else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_qcow2_data_file", c + 1);
        if (hdd_is_valid(c) && hdd[c].qcow2_data_file[0]) {
            path_normalize(hdd[c].qcow2_data_file);
            ini_section_set_string(cat, temp, hdd[c].qcow2_data_file);
        } else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_create_psflux", c + 1);
        ini_section_delete_var(cat, temp);
        sprintf(temp, "hdd_%02i_create_86d", c + 1);
        if (hdd_is_valid(c) && hdd[c].bus_type == HDD_BUS_MFM && hdd[c].create_86d)
            ini_section_set_int(cat, temp, 1);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_safe_writes", c + 1);
        if (hdd_is_valid(c) && hdd[c].safe_writes)
            ini_section_set_int(cat, temp, 1);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_raw_device", c + 1);
        if (hdd_is_valid(c) && hdd[c].raw_device)
            ini_section_set_int(cat, temp, 1);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_speed", c + 1);
        if (!hdd_is_valid(c) ||
            ((hdd[c].bus_type != HDD_BUS_MFM) && (hdd[c].bus_type != HDD_BUS_XTA) &&
             (hdd[c].bus_type != HDD_BUS_ESDI) && (hdd[c].bus_type != HDD_BUS_IDE) &&
             (hdd[c].bus_type != HDD_BUS_SCSI) && (hdd[c].bus_type != HDD_BUS_ATAPI) &&
             (hdd[c].bus_type != HDD_BUS_LPT)))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, hdd_preset_get_internal_name(hdd[c].speed_preset));

        sprintf(temp, "hdd_%02i_vendor", c + 1);
        if ((hdd[c].bus_type == HDD_BUS_IDE || hdd[c].bus_type == HDD_BUS_ATAPI || hdd[c].bus_type == HDD_BUS_SCSI ||
             hdd[c].bus_type == HDD_BUS_LPT) &&
            hdd_preset_is_generic(hdd[c].speed_preset) && hdd[c].custom_vendor[0])
            ini_section_set_string(cat, temp, hdd[c].custom_vendor);
        else
            ini_section_delete_var(cat, temp);
        sprintf(temp, "hdd_%02i_model", c + 1);
        if ((hdd[c].bus_type == HDD_BUS_IDE || hdd[c].bus_type == HDD_BUS_ATAPI || hdd[c].bus_type == HDD_BUS_SCSI ||
             hdd[c].bus_type == HDD_BUS_LPT) &&
            hdd_preset_is_generic(hdd[c].speed_preset) && hdd[c].custom_model[0])
            ini_section_set_string(cat, temp, hdd[c].custom_model);
        else
            ini_section_delete_var(cat, temp);
        sprintf(temp, "hdd_%02i_revision", c + 1);
        if ((hdd[c].bus_type == HDD_BUS_IDE || hdd[c].bus_type == HDD_BUS_ATAPI || hdd[c].bus_type == HDD_BUS_SCSI ||
             hdd[c].bus_type == HDD_BUS_LPT) &&
            hdd_preset_is_generic(hdd[c].speed_preset) && hdd[c].custom_version[0])
            ini_section_set_string(cat, temp, hdd[c].custom_version);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "hdd_%02i_audio", c + 1);
        if (!hdd_is_valid(c) || hdd[c].audio_profile == 0) {
            ini_section_delete_var(cat, temp);
        } else {
            const char *internal_name = hdd_audio_get_profile_internal_name(hdd[c].audio_profile);
            if (internal_name && strcmp(internal_name, "none") != 0)
                ini_section_set_string(cat, temp, internal_name);
            else
                ini_section_delete_var(cat, temp);
        }
    }

    ini_delete_section_if_empty(config, cat);
}

/* Save "Floppy Drives" section. */
static void
save_floppy_and_cdrom_drives(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Floppy and CD-ROM drives");
    char          temp[512];
    char          tmp2[512];
    int           c;

    for (c = 0; c < FDD_NUM; c++) {
        fdd_drive_t *drv = &drives[c];
        sprintf(temp, "fdd_%02i_type", c + 1);
        if (fdd_get_type(&drives[c]) == ((c < 2) ? 2 : 0))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp,
                                   fdd_get_internal_name(fdd_get_type(&drives[c])));

        sprintf(temp, "fdd_%02i_fn", c + 1);
        if (strlen(drv->image_path) == 0 || strstr(drv->image_path, "ioctl://") != NULL) {
            ini_section_delete_var(cat, temp);

            drv->read_only = 0;

            sprintf(temp, "fdd_%02i_writeprot", c + 1);
            ini_section_delete_var(cat, temp);
        } else
            save_image_file(cat, temp, drv->image_path);

        sprintf(temp, "fdd_%02i_writeprot", c + 1);
        ini_section_delete_var(cat, temp);

        save_playlist(cat, "fdd", MEDIA_FLOPPY, c, 1);

        sprintf(temp, "fdd_%02i_turbo", c + 1);
        if (fdd_get_turbo(&drives[c]) == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, fdd_get_turbo(&drives[c]));

        sprintf(temp, "fdd_%02i_check_bpb", c + 1);
        if (fdd_get_check_bpb(&drives[c]) == 1)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, fdd_get_check_bpb(&drives[c]));

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "fdd_%02i_image_history_%02i", c + 1, i + 1);
            if ((drv->image_history[i] == 0) || strlen(drv->image_history[i]) == 0)
                ini_section_delete_var(cat, temp);
            else
                save_image_file(cat, temp, drv->image_history[i]);
        }

        sprintf(temp, "fdd_%02i_audio", c + 1);
#ifndef DISABLE_FDD_AUDIO
        int         prof          = fdd_get_audio_profile(&drives[c]);
        const char *internal_name = fdd_audio_get_profile_internal_name(prof);
        if (internal_name && strcmp(internal_name, "none") != 0) {
            ini_section_set_string(cat, temp, internal_name);
        } else {
            ini_section_delete_var(cat, temp);
        }
#else
        ini_section_delete_var(cat, temp);
#endif

        sprintf(temp, "fdd_%02i_host_device", c + 1);
        const char *host_dev = fdd_get_host_device(&drives[c]);
        if (host_dev && host_dev[0] != '\0')
            ini_section_set_string(cat, temp, host_dev);
        else
            ini_section_delete_var(cat, temp);
    }

    if (floppy_ioctl_get_buffering())
        ini_section_set_int(cat, "fdd_host_buffering", 1);
    else
        ini_section_delete_var(cat, "fdd_host_buffering");

    for (c = 0; c < CDROM_NUM; c++) {
        sprintf(temp, "cdrom_%02i_host_drive", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "cdrom_%02i_no_check", c + 1);
        if (cdrom[c].no_check)
            ini_section_set_int(cat, temp, cdrom[c].no_check);
        else
            ini_section_delete_var(cat, temp);

        sprintf(temp, "cdrom_%02i_speed", c + 1);
        if ((cdrom[c].bus_type == 0) || (cdrom[c].speed == 8))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, cdrom[c].speed);

        sprintf(temp, "cdrom_%02i_dvd_speed", c + 1);
        if ((cdrom[c].bus_type == 0) || (cdrom[c].dvd_speed == 2) ||
            (cdrom_get_dvd_speed(cdrom_get_type(c)) != -1))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, cdrom[c].dvd_speed);

        sprintf(temp, "cdrom_%02i_hd_speed", c + 1);
        if ((cdrom[c].bus_type == 0) || (cdrom[c].hd_speed == 1) ||
            (cdrom_get_hd_speed(cdrom_get_type(c)) != -1))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, cdrom[c].hd_speed);

        sprintf(temp, "cdrom_%02i_restricted_capacity", c + 1);
        if ((cdrom[c].bus_type == 0) || (cdrom[c].restricted_capacity == 1))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, cdrom[c].restricted_capacity);

        sprintf(temp, "cdrom_%02i_type", c + 1);
        char *tn = cdrom_get_internal_name(cdrom_get_type(c));
        if ((cdrom[c].bus_type == 0) || !strcmp(tn, "86cd"))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, tn);

        sprintf(temp, "cdrom_%02i_parameters", c + 1);
        if (cdrom[c].bus_type == 0)
            ini_section_delete_var(cat, temp);
        else {
            /* In case one wants an ATAPI drive on SCSI and vice-versa. */
            if ((cdrom[c].bus_type != CDROM_BUS_LPT) &&
                (cdrom_drive_types[cdrom_get_type(c)].bus_type != BUS_TYPE_BOTH) &&
                (cdrom_drive_types[cdrom_get_type(c)].bus_type != cdrom[c].bus_type))
                cdrom[c].bus_type = cdrom_drive_types[cdrom_get_type(c)].bus_type;

            sprintf(tmp2, "%u, %s", cdrom[c].sound_on,
                    hdd_bus_to_string(cdrom[c].bus_type, 1));
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "cdrom_%02i_hitachi_channel", c + 1);
        if (cdrom[c].bus_type != CDROM_BUS_HITACHI)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, cdrom[c].hitachi_channel);

        sprintf(temp, "cdrom_%02i_mke_channel", c + 1);
        if (cdrom[c].bus_type != CDROM_BUS_MKE)
            ini_section_delete_var(cat, temp);
        else {
            ini_section_set_int(cat, temp, cdrom[c].mke_channel);
        }

        sprintf(temp, "cdrom_%02i_ide_channel", c + 1);
        if (cdrom[c].bus_type != CDROM_BUS_ATAPI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%u:%u", cdrom[c].ide_channel >> 1,
                    cdrom[c].ide_channel & 1);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "cdrom_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "cdrom_%02i_scsi_location", c + 1);
        if (cdrom[c].bus_type != CDROM_BUS_SCSI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%01u:%02u", cdrom[c].scsi_device_id >> 4,
                    cdrom[c].scsi_device_id & 15);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "cdrom_%02i_lpt_port", c + 1);
        if (cdrom[c].bus_type != CDROM_BUS_LPT)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, cdrom[c].res);

        sprintf(temp, "cdrom_%02i_lpt_bridge", c + 1);
        if ((cdrom[c].bus_type != CDROM_BUS_LPT) || (cdrom[c].lpt_bridge == HDD_LPT_BPCK))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, hdd_lpt_bridge_get_internal_name(cdrom[c].lpt_bridge));

        sprintf(temp, "cdrom_%02i_pd_one_lun", c + 1);
        if ((cdrom[c].bus_type == 0) || !cdrom_is_pd(cdrom[c].type) || !cdrom[c].pd_one_lun)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, cdrom[c].pd_one_lun);

        sprintf(temp, "cdrom_%02i_pd_lun_1f_quirk", c + 1);
        if ((cdrom[c].bus_type == 0) || !cdrom_is_pd(cdrom[c].type) || !cdrom[c].pd_lun_1f_quirk)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, cdrom[c].pd_lun_1f_quirk);

        sprintf(temp, "cdrom_%02i_image_path", c + 1);
        if ((cdrom[c].bus_type == 0) || (strlen(cdrom[c].image_path) == 0))
            ini_section_delete_var(cat, temp);
        else
            save_image_file(cat, temp, cdrom[c].image_path);

        save_playlist(cat, "cdrom", MEDIA_CDROM, c, cdrom[c].bus_type != 0);

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "cdrom_%02i_image_history_%02i", c + 1, i + 1);
            if ((cdrom[c].image_history[i] == 0) || strlen(cdrom[c].image_history[i]) == 0)
                ini_section_delete_var(cat, temp);
            else
                save_image_file(cat, temp, cdrom[c].image_history[i]);
        }
    }

    ini_delete_section_if_empty(config, cat);
}

/* Save "Other Removable Devices" section. */
static void
save_other_removable_devices(void)
{
    ini_section_t cat = ini_find_or_create_section(config, "Other removable devices");
    char          temp[512];
    char          tmp2[512];
    int           c;

    for (c = 0; c < RDISK_NUM; c++) {
        sprintf(temp, "rdisk_%02i_parameters", c + 1);
        if (rdisk_drives[c].bus_type == 0) {
            ini_section_delete_var(cat, temp);
        } else {
            sprintf(tmp2, "%u, %s", rdisk_type_to_config(rdisk_drives[c].type),
                    hdd_bus_to_string(rdisk_drives[c].bus_type, 1));
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "rdisk_%02i_ide_channel", c + 1);
        if ((rdisk_drives[c].bus_type != RDISK_BUS_ATAPI) && (rdisk_drives[c].bus_type != RDISK_BUS_IDE))
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%u:%u", rdisk_drives[c].ide_channel >> 1,
                    rdisk_drives[c].ide_channel & 1);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "rdisk_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "rdisk_%02i_writeprot", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "rdisk_%02i_scsi_location", c + 1);
        if (rdisk_drives[c].bus_type != RDISK_BUS_SCSI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%01u:%02u", rdisk_drives[c].scsi_device_id >> 4,
                    rdisk_drives[c].scsi_device_id & 15);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "rdisk_%02i_lpt_port", c + 1);
        if (rdisk_drives[c].bus_type != RDISK_BUS_LPT)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, rdisk_drives[c].res);

        sprintf(temp, "rdisk_%02i_lpt_bridge", c + 1);
        if ((rdisk_drives[c].bus_type != RDISK_BUS_LPT) || (rdisk_drives[c].lpt_bridge == HDD_LPT_EPAT))
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_string(cat, temp, hdd_lpt_bridge_get_internal_name(rdisk_drives[c].lpt_bridge));

        sprintf(temp, "rdisk_%02i_image_path", c + 1);
        if ((rdisk_drives[c].bus_type == 0) || (strlen(rdisk_drives[c].image_path) == 0))
            ini_section_delete_var(cat, temp);
        else
            save_image_file(cat, temp, rdisk_drives[c].image_path);

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "rdisk_%02i_image_history_%02i", c + 1, i + 1);
            if ((rdisk_drives[c].image_history[i] == 0) || strlen(rdisk_drives[c].image_history[i]) == 0)
                ini_section_delete_var(cat, temp);
            else
                save_image_file(cat, temp, rdisk_drives[c].image_history[i]);
        }
    }

    for (c = 0; c < MO_NUM; c++) {
        sprintf(temp, "mo_%02i_parameters", c + 1);
        if (mo_drives[c].bus_type == 0) {
            ini_section_delete_var(cat, temp);
        } else {
            sprintf(tmp2, "%u, %s", mo_drives[c].type,
                    hdd_bus_to_string(mo_drives[c].bus_type, 1));
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "mo_%02i_ide_channel", c + 1);
        if (mo_drives[c].bus_type != MO_BUS_ATAPI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%u:%u", mo_drives[c].ide_channel >> 1,
                    mo_drives[c].ide_channel & 1);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "mo_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "mo_%02i_writeprot", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "mo_%02i_scsi_location", c + 1);
        if (mo_drives[c].bus_type != MO_BUS_SCSI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%01u:%02u", mo_drives[c].scsi_device_id >> 4,
                    mo_drives[c].scsi_device_id & 15);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "mo_%02i_image_path", c + 1);
        if ((mo_drives[c].bus_type == 0) || (strlen(mo_drives[c].image_path) == 0))
            ini_section_delete_var(cat, temp);
        else
            save_image_file(cat, temp, mo_drives[c].image_path);

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "mo_%02i_image_history_%02i", c + 1, i + 1);
            if ((mo_drives[c].image_history[i] == 0) || strlen(mo_drives[c].image_history[i]) == 0)
                ini_section_delete_var(cat, temp);
            else
                save_image_file(cat, temp, mo_drives[c].image_history[i]);
        }
    }

    for (c = 0; c < TAPE_NUM; c++) {
        sprintf(temp, "tape_%02i_parameters", c + 1);
        if (tape_drives[c].bus_type == 0) {
            ini_section_delete_var(cat, temp);
        } else {
            sprintf(tmp2, "%u, %s", tape_drives[c].type,
                    hdd_bus_to_string(tape_drives[c].bus_type, 1));
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "tape_%02i_ide_channel", c + 1);
        if (tape_drives[c].bus_type != TAPE_BUS_ATAPI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%u:%u", tape_drives[c].ide_channel >> 1,
                    tape_drives[c].ide_channel & 1);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "tape_%02i_scsi_id", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "tape_%02i_fdd_unit", c + 1);
        if (tape_drives[c].bus_type != TAPE_BUS_FDC)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, tape_drives[c].fdd_unit);

        sprintf(temp, "tape_%02i_lpt_port", c + 1);
        if (tape_drives[c].bus_type != TAPE_BUS_LPT)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, tape_drives[c].lpt_port);

        sprintf(temp, "tape_%02i_writeprot", c + 1);
        ini_section_delete_var(cat, temp);

        sprintf(temp, "tape_%02i_scsi_location", c + 1);
        if (tape_drives[c].bus_type != TAPE_BUS_SCSI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%01u:%02u", tape_drives[c].scsi_device_id >> 4,
                    tape_drives[c].scsi_device_id & 15);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "tape_%02i_image_path", c + 1);
        if ((tape_drives[c].bus_type == 0) || (strlen(tape_drives[c].image_path) == 0))
            ini_section_delete_var(cat, temp);
        else
            save_image_file(cat, temp, tape_drives[c].image_path);

        sprintf(temp, "tape_%02i_medium_type", c + 1);
        if (tape_drives[c].bus_type == 0)
            ini_section_delete_var(cat, temp);
        else
            ini_section_set_int(cat, temp, tape_drives[c].medium_type);

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "tape_%02i_image_history_%02i", c + 1, i + 1);
            if ((tape_drives[c].image_history[i] == 0) || strlen(tape_drives[c].image_history[i]) == 0)
                ini_section_delete_var(cat, temp);
            else
                save_image_file(cat, temp, tape_drives[c].image_history[i]);
        }
    }

    for (c = 0; c < MD_NUM; c++) {
        sprintf(temp, "md_%02i_parameters", c + 1);
        if (md_drives[c].bus_type == MD_BUS_DISABLED)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%u, %s", md_drives[c].type, hdd_bus_to_string(HDD_BUS_SCSI, 1));
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "md_%02i_scsi_location", c + 1);
        if (md_drives[c].bus_type != MD_BUS_SCSI)
            ini_section_delete_var(cat, temp);
        else {
            sprintf(tmp2, "%01u:%02u", md_drives[c].scsi_device_id >> 4, md_drives[c].scsi_device_id & 15);
            ini_section_set_string(cat, temp, tmp2);
        }

        sprintf(temp, "md_%02i_image_path", c + 1);
        if ((md_drives[c].bus_type == MD_BUS_DISABLED) || (strlen(md_drives[c].image_path) == 0))
            ini_section_delete_var(cat, temp);
        else
            save_image_file(cat, temp, md_drives[c].image_path);

        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            sprintf(temp, "md_%02i_image_history_%02i", c + 1, i + 1);
            if ((md_drives[c].image_history[i] == 0) || strlen(md_drives[c].image_history[i]) == 0)
                ini_section_delete_var(cat, temp);
            else
                save_image_file(cat, temp, md_drives[c].image_history[i]);
        }
    }

    ini_delete_section_if_empty(config, cat);
}

/*
   Save the global configuration, for the preferences and when the file was
   just loaded. Nothing else saves it as a whole, since another instance may
   have changed it since this one read it: a setting changed outside the
   preferences is saved on its own with config_save_global_setting().
 */
void
config_save_global(void)
{
    save_global();                  /* Global */

    ini_write(global, global_cfg_path);
}

/* Save one setting of the global configuration, keeping the rest of the
   file as it is. */
void
config_save_global_setting(const char *head, const char *name)
{
    ini_t file = ini_read(global_cfg_path);
    const char *p;

    if (file == NULL)
        file = ini_new();

    save_global();

    p = ini_get_string(global, head, name, NULL);
    if (p != NULL)
        ini_set_string(file, head, name, p);
    else {
        ini_delete_var(file, head, name);
        ini_delete_section_if_empty(file, ini_find_section(file, head));
    }

    ini_write(file, global_cfg_path);
    ini_close(file);
}

void
config_save(void)
{
    if (config_mutex)
        thread_wait_mutex(config_mutex);

    save_general();                 /* General */
    save_monitor(0, &monitor_primary_settings);
    for (monitor_config_t *entry = monitor_configs; entry; entry = entry->next)
        save_monitor(entry->id, &entry->settings);
    for (monitor_named_config_t *entry = monitor_named_configs; entry; entry = entry->next)
        save_monitor_named(entry);
    save_scan_code_mappings();      /* Scan code mappings */
    save_machine();                 /* Machine */
    save_video();                   /* Video */
    save_input_devices();           /* Input devices */
    save_sound();                   /* Sound */
    save_network();                 /* Network */
    save_ports();                   /* Ports (COM & LPT) */
    save_usb_flash_drives();        /* USB flash drives */
    save_storage_controllers();     /* Storage controllers */
    save_hard_disks();              /* Hard disks */
    save_floppy_and_cdrom_drives(); /* Floppy and CD-ROM drives */
    save_other_removable_devices(); /* Other removable devices */
    save_other_peripherals();       /* Other peripherals */
#ifndef USE_SDL_UI
    save_gl3_shaders();             /* GL3 Shaders */
    save_vk_shaders();              /* GL3 Shaders */
#endif

    ini_write(config, cfg_path);

    if (config_mutex)
        thread_release_mutex(config_mutex);
}

ini_t
config_get_ini(void)
{
    return config;
}

#ifdef USE_VFIO
/* Save the custom ROM of a VFIO device, passed through or not. It is
   enabled by default if there is a file. */
void
config_save_vfio_rom(const char *location, const char *rom_fn, int rom_enable)
{
    ini_section_t cat = ini_find_or_create_section(config, "VFIO");
    char          temp[512];

    snprintf(temp, sizeof(temp), "%.255s_rom_fn", location);
    if (rom_fn[0])
        ini_section_set_string(cat, temp, rom_fn);
    else
        ini_section_delete_var(cat, temp);

    snprintf(temp, sizeof(temp), "%.255s_rom_enable", location);
    if (!!rom_enable == !!rom_fn[0])
        ini_section_delete_var(cat, temp);
    else
        ini_section_set_int(cat, temp, !!rom_enable);
}
#endif
