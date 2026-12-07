/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulator status shown by the SDL frontend: the machine, the
 *          speed, the mouse hint and the pause state. Without the ImGui UI
 *          it goes into the window title; with it, into the status bar.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_STATUS_H
#define SDL_STATUS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sdl_status_t {
    char machine[128]; /* machine name */
    char cpu[192];     /* "family/speed", "[U] " prefixed when overridden */
    char hint[96];     /* mouse capture or release hint; empty when none */
    int  speed;        /* percent */
    int  paused;
} sdl_status_t;

/* Create the lock; call before the CPU thread and the speed timer start. The
 * lock lives until the process exits, as the timer may still fire then. */
extern void sdl_status_init(void);

/* Refresh the machine and CPU names; call after a hard reset. */
extern void sdl_status_update_machine(void);

/* Record a new speed sample and refresh the mouse hint. Any thread. */
extern void sdl_status_set_speed(int speed);

/* Record the run state. Any thread. */
extern void sdl_status_set_paused(int paused);

/* Copy the current status. Any thread. */
extern void sdl_status_get(sdl_status_t *out);

/* The status as one line, the way the window title has always shown it:
 * "86Box vX - speed% - machine - cpu[ - mouse hint][ - PAUSED]". Any thread. */
extern void sdl_status_format(char *buf, size_t size);

/* Set the window title: the Qt-style "VM - 86Box version" with the ImGui
 * UI, which shows the status line in its status bar instead; otherwise the
 * status line. */
extern void sdl_status_update_title(void);

#ifdef __cplusplus
}
#endif

#endif /* SDL_STATUS_H */
