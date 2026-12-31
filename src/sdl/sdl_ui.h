/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ImGui UI layer of the SDL frontend: its own ImGui context, the
 *          bars around the emulator image, the modal windows over it and
 *          redrawing them when no guest frame is coming. Built with the
 *          SDL_UI option (USE_SDL_IMGUI_UI).
 *          What the status bar shows is set through sdl_ui_sbar.h; message
 *          boxes are asked for through sdl_ui_modal.h.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_UI_H
#define SDL_UI_H

#include "sdl_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Set up and tear down the context; follows the renderer's lifetime, like
 * osd_init() and osd_deinit(). */
extern void sdl_ui_init(void);
extern void sdl_ui_deinit(void);

/* Is there a context to draw with? Is it in the middle of a frame? Event
 * thread only. */
extern int sdl_ui_ready(void);
extern int sdl_ui_in_frame(void);

/* In fullscreen the bars are hidden until they are asked for, and then cover
 * the emulator image; the guest doesn't have the mouse meanwhile. */
extern void sdl_ui_set_fullscreen(int fullscreen);
extern void sdl_ui_toggle_fullscreen_ui(void);

/* Heights in window coordinates of the menu bar above and the status bar
 * below the emulator image; 0 when hidden. */
extern int sdl_ui_menu_bar_height(void);
extern int sdl_ui_status_bar_height(void);

/* Show or hide the status bar. Event thread only, outside of a frame. */
extern void sdl_ui_toggle_status_bar(void);

/* Close any open menu. Event thread only, outside of a frame. */
extern void sdl_ui_close_menus(void);

/* Was a menu open as of the last frame? Event thread only. */
extern int sdl_ui_menu_is_open(void);

/* Look at an event before the emulator does. Returns 1 when the UI consumed
 * it. With the OSD open only a modal window takes input. Event thread only. */
extern int sdl_ui_handle_event(const SDL_Event *event, int osd_open);

/* Hand the context an event, or drop all input it has seen so far. Event
 * thread only. */
extern void sdl_ui_feed_event(const SDL_Event *event);
extern void sdl_ui_reset_input(void);

/* Draw the UI over the whole window, after the emulator image and before
 * the OSD. Event thread only. */
extern void sdl_ui_present(void);

/* Ask for the UI to be drawn again even if no guest frame comes. Any thread. */
extern void sdl_ui_request_redraw(void);

/* True when the event loop should present the last frame again so the UI
 * is up to date. Rate limited; takes the request. Event thread only. */
extern int sdl_ui_redraw_due(void);

#ifdef __cplusplus
}
#endif

#endif /* SDL_UI_H */
