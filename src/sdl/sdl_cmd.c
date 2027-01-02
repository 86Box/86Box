/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          What the user can tell the SDL frontend to do, shared by the
 *          menu bar, the hotkeys and the monitor console.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/ui.h>
#include <86box/version.h>
#include <86box/video.h>

#include "sdl_render.h"
#include "sdl_cmd.h"

extern int exit_event;
extern int fullscreen_pending;

int
sdl_cmd_toggle_pause(void)
{
    run_status_t st;

    runctl_status(&st);
    if (!runctl_can_toggle_pause(&st))
        return 0;

    runctl_toggle_pause();
    return 1;
}

int
sdl_cmd_toggle_fast_forward(void)
{
    run_status_t st;

    runctl_status(&st);
    if (!runctl_can_toggle_fast_forward(&st))
        return 0;

    runctl_toggle_fast_forward();
    return 1;
}

void
sdl_cmd_toggle_fullscreen(void)
{
    video_fullscreen   = video_fullscreen ? 0 : 1;
    fullscreen_pending = 1;
}

void
sdl_cmd_toggle_mute(void)
{
    sound_muted ^= 1;
    config_save();
}

void
sdl_cmd_take_raw_screenshot(void)
{
    startblit();
    if (video_primary_monitor->flags & VIDEO_MONITOR_SCREENSHOT)
        ++video_primary_monitor->mon_screenshots_raw;
    endblit();
    device_force_redraw();
}

static void
sdl_cmd_press_power_button(UNUSED(void *arg))
{
    machine_power_button_press();
}

void
sdl_cmd_power_button(void)
{
    /* Not waiting for it: the CPU thread may be waiting for this one. */
    runctl_call(sdl_cmd_press_power_button, NULL);
}

void
sdl_cmd_exit(void)
{
    exit_event = 1;
}

void
sdl_cmd_ask_exit(void)
{
    if (confirm_exit && confirm_exit_cmdl
        && (ui_msgbox_header(MBX_QUESTION_YN, EMU_NAME, "Are you sure you want to exit " EMU_NAME "?") != 1))
        return;

    sdl_cmd_exit();
}

void
sdl_cmd_hard_reset(int setup)
{
    if (confirm_reset
        && (ui_msgbox_header(MBX_QUESTION_YN, EMU_NAME,
                             "Are you sure you want to hard reset the emulated machine?") != 1))
        return;

    config_changed = 2;
    if (setup)
        machine_pc98_hard_reset_setup();
    else
        pc_reset_hard();
}

/* The size of the image is worked out differently now. */
static void
sdl_cmd_resize_image(void)
{
    config_save();
    reset_screen_size();
    device_force_redraw();
    video_force_resize_set_monitor(1, video_primary_monitor);
}

void
sdl_cmd_set_scale(int new_scale)
{
    scale = new_scale;
    sdl_cmd_resize_image();
}

void
sdl_cmd_set_filter_method(int method)
{
    video_filter_method = method;
    sdl_reload();
    config_save();
}

void
sdl_cmd_toggle_force_43(void)
{
    startblit();
    force_43 = !force_43;
    if (force_43)
        force_device_aspect = 0;
    endblit();
    sdl_cmd_resize_image();
}

void
sdl_cmd_toggle_force_device_aspect(void)
{
    startblit();
    force_device_aspect = !force_device_aspect;
    if (force_device_aspect)
        force_43 = 0;
    endblit();
    sdl_cmd_resize_image();
}

void
sdl_cmd_show_message(int flags, const char *header, const char *message)
{
    (void) ui_msgbox_header(flags, (char *) header, (char *) message);
}

void
sdl_cmd_about_text(char *buf, size_t size)
{
#ifndef EMU_GIT_HASH
#    define EMU_GIT_HASH "0000000"
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#    define ARCH_STR "arm64"
#elif defined(__loongarch_lp64)
#    define ARCH_STR "loongarch64"
#elif defined(__x86_64) || defined(__x86_64__) || defined(__amd64) || defined(_M_X64)
#    define ARCH_STR "x86_64"
#else
#    define ARCH_STR "unknown arch"
#endif

#ifdef USE_DYNAREC
#    define DYNAREC_STR ""
#else
#    define DYNAREC_STR ", no dynarec"
#endif

    snprintf(buf, size,
             "%s v%s [%s] [%s%s]\n\n"
             "An emulator of old computers\n"
             "Authors: Miran Grča (OBattler), RichardG867, Jasmine Iwanek, TC1995, coldbrewed, Teemu Korhonen (Manaatti), "
             "Joakim L. Gilje, Adrien Moulin (elyosh), Daniel Balsom (gloriouscow), Cacodemon345, Fred N. van Kempen (waltje), "
             "Tiseno100, reenigne, and others.\n"
             "With previous core contributions from Sarah Walker, leilei, JohnElliott, greatpsycho, and others.\n\n"
             "Released under the GNU General Public License version 2 or later. See LICENSE for more information.",
             EMU_NAME, EMU_VERSION_FULL, EMU_GIT_HASH, ARCH_STR, DYNAREC_STR);
}
