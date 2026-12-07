/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulator status shown by the SDL frontend.
 *
 *          The speed arrives on the SDL timer thread and the run state on
 *          whichever thread paused, so the record is kept under a lock;
 *          only the event thread draws it.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include "sdl_compat.h"

#include <stdio.h>
#include <string.h>
/* This #undef is needed because a SDL include header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/machine.h>
#include <86box/mouse.h>
#include <86box/ui.h>
#include <86box/version.h>
#include "cpu.h"

#include "sdl_render.h"
#include "sdl_status.h"
#ifdef USE_SDL_IMGUI_UI
#    include "sdl_ui.h"
#endif

extern int mouse_capture;

static SDL_Mutex   *sdl_status_mutex = NULL;
static sdl_status_t sdl_status       = { 0 };

static void
sdl_status_lock(void)
{
    if (sdl_status_mutex != NULL)
        SDL_LockMutex(sdl_status_mutex);
}

static void
sdl_status_unlock(void)
{
    if (sdl_status_mutex != NULL)
        SDL_UnlockMutex(sdl_status_mutex);
}

void
sdl_status_init(void)
{
    if (sdl_status_mutex == NULL)
        sdl_status_mutex = SDL_CreateMutex();
}

/* The mouse hint depends on the capture state, so it is rebuilt with every
   speed sample, as the title was. */
static const char *
sdl_status_mouse_hint(void)
{
    if ((mouse_type == MOUSE_TYPE_NONE) || (mouse_input_mode >= 1))
        return "";

    if (!mouse_capture)
        return "Click to capture mouse";

    const int release_buttons = mouse_get_release_buttons();
    if (release_buttons & MOUSE_RELEASE_MIDDLE)
        return "Press CTRL-SHIFT-G or middle button to release mouse";
    if (release_buttons & MOUSE_RELEASE_THUMB)
        return "Press CTRL-SHIFT-G or side button to release mouse";
    return "Press CTRL-SHIFT-G to release mouse";
}

/* Without the ImGui UI the title carries the whole status. */
static void
sdl_status_changed(void)
{
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_request_redraw();
#else
    sdl_status_update_title();
#endif
}

void
sdl_status_update_machine(void)
{
    char  family[128];
    char *cp;

    if (!cpu_override)
        snprintf(family, sizeof(family), "%s", cpu_f->name);
    else
        snprintf(family, sizeof(family), "[U] %s", cpu_f->name);

    /* Drop the parenthesised part, and the space before it. */
    cp = strchr(family, '(');
    if (cp != NULL) {
        if ((cp > family) && (cp[-1] == ' '))
            cp--;
        *cp = '\0';
    }

    sdl_status_lock();
    snprintf(sdl_status.machine, sizeof(sdl_status.machine), "%s", machine_getname(machine));
    snprintf(sdl_status.cpu, sizeof(sdl_status.cpu), "%s/%s", family, cpu_s->name);
    /* So the hint shows before the first speed sample, as while paused. */
    snprintf(sdl_status.hint, sizeof(sdl_status.hint), "%s", sdl_status_mouse_hint());
    sdl_status_unlock();

#ifdef USE_SDL_IMGUI_UI
    sdl_status_update_title();
#endif
    sdl_status_changed();
}

void
sdl_status_set_speed(int speed)
{
    sdl_status_lock();
    sdl_status.speed = speed;
    snprintf(sdl_status.hint, sizeof(sdl_status.hint), "%s", sdl_status_mouse_hint());
    sdl_status_unlock();

    sdl_status_changed();
}

void
sdl_status_set_paused(int paused)
{
    sdl_status_lock();
    const int changed  = (sdl_status.paused != !!paused);
    sdl_status.paused  = !!paused;
    sdl_status_unlock();

    if (changed)
        sdl_status_changed();
}

void
sdl_status_get(sdl_status_t *out)
{
    sdl_status_lock();
    *out = sdl_status;
    sdl_status_unlock();
}

void
sdl_status_format(char *buf, size_t size)
{
    sdl_status_t st;

    sdl_status_get(&st);
    snprintf(buf, size, "%s v%s - %i%% - %s - %s%s%s%s",
             EMU_NAME, EMU_VERSION_FULL, st.speed, st.machine, st.cpu,
             st.hint[0] ? " - " : "", st.hint,
             st.paused ? " - PAUSED" : "");
}

void
sdl_status_update_title(void)
{
    char title[512];

#ifdef USE_SDL_IMGUI_UI
    /* As the Qt frontend: the VM's name, without a stray closing quote. */
    char   name[sizeof(vm_name)];
    size_t len;

    snprintf(name, sizeof(name), "%s", vm_name);
    len = strlen(name);
    if ((len > 0) && ((name[len - 1] == '"') || (name[len - 1] == '\'')))
        name[len - 1] = '\0';

    snprintf(title, sizeof(title), "%s - %s %s", name, EMU_NAME, EMU_VERSION_FULL);
#else
    sdl_status_format(title, sizeof(title));
#endif

    ui_window_title(title);
}
