/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The hotkeys from the settings (acc_keys) in the SDL frontend.
 *          Only used with the ImGui UI (SDL_UI).
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_HOTKEY_H
#define SDL_HOTKEY_H

#include "sdl_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Is this key event the press of the named hotkey? */
extern int sdl_hotkey_pressed(const SDL_Event *event, const char *name);

/* Keep the repeats and the release of the pressed key from the guest. */
extern void sdl_hotkey_hold(const SDL_Event *event);

/* The hotkey as text for a menu; NULL if it has none. */
extern const char *sdl_hotkey_text(const char *name);

/* Run the command of a hotkey. Returns 1 when the key event was one, or belongs
 * to one, and the guest must not get it. Event thread only. */
extern int sdl_hotkey_handle_event(const SDL_Event *event);

#ifdef __cplusplus
}
#endif

#endif /* SDL_HOTKEY_H */
