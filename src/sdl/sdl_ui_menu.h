/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The menu bar of the SDL frontend.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_UI_MENU_H
#define SDL_UI_MENU_H

#ifdef __cplusplus
extern "C" {
#endif

/* Draw the menu bar, inside the UI's ImGui frame. Returns 1 while a menu is
 * open. */
extern int sdl_ui_menu_draw(void);

/* Have the next frame close any open menu. */
extern void sdl_ui_menu_cancel(void);

/* Do what was picked from the menu, if anything; event thread only, outside of
 * a frame. */
extern void sdl_ui_menu_run_command(void);

#ifdef __cplusplus
}

#    include <functional>

/* Leave a menu item's work for sdl_ui_menu_run_command(): it may resize the
 * window, or wait for a modal, and the frame is still being drawn. */
extern void sdl_ui_menu_defer(std::function<void()> command);
#endif

#endif /* SDL_UI_MENU_H */
