/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ImGui UI layer of the SDL frontend: its own ImGui context, the
 *          bars around the emulator image and redrawing them when no guest
 *          frame is coming. Built with the SDL_UI option (USE_SDL_IMGUI_UI).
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

/* The bars are only shown in windowed mode. */
extern void sdl_ui_set_fullscreen(int fullscreen);

/* Height in window coordinates reserved below the emulator image for the
 * status bar; 0 when it is hidden. */
extern int sdl_ui_status_bar_height(void);

/* Look at an event before the emulator does. Returns 1 when the UI consumed
 * it. With the OSD open the UI takes no input. Event thread only. */
extern int sdl_ui_handle_event(const SDL_Event *event, int osd_open);

/* Draw the UI over the whole window, after the emulator image and before
 * the OSD. Event thread only. */
extern void sdl_ui_present(void);

/* The emulation speed in percent, shown at the right of the status bar. Any
 * thread. */
extern void sdl_ui_set_speed(int percent);

/* The texts the status bar shows as its message, after the device icons;
 * see ui_sb_set_text(), ui_sb_bugui() and ui_sb_mt32lcd(). NULL or "" clears
 * one. Any thread. */
typedef enum {
    SDL_UI_TEXT_STATUS,
    SDL_UI_TEXT_BUGUI,
    SDL_UI_TEXT_MT32LCD,
    SDL_UI_TEXT_COUNT
} sdl_ui_text_t;
extern void sdl_ui_set_text(sdl_ui_text_t which, const char *str);

/* Ask for the UI to be drawn again even if no guest frame comes. Any thread. */
extern void sdl_ui_request_redraw(void);

/* The configuration changed: work out again which devices get an icon on the
 * status bar. Any thread. */
extern void sdl_ui_update_panes(void);

/* An indicator's empty or write protect state changed; see indicator.h. Any
 * thread. */
extern void sdl_ui_indicators_changed(void);

/* True when the event loop should present the last frame again so the UI
 * is up to date. Rate limited; takes the request. Event thread only. */
extern int sdl_ui_redraw_due(void);

#ifdef __cplusplus
}
#endif

#endif /* SDL_UI_H */
