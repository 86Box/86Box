/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Status bar of the SDL frontend's ImGui UI: what it shows and
 *          drawing it. Which devices get an icon and how they look is
 *          worked out in sdl_sbar.c.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_UI_SBAR_H
#define SDL_UI_SBAR_H

#ifdef __cplusplus
extern "C" {
#endif

/* The emulation speed in percent, shown at the right of the status bar. Any
 * thread. */
extern void sdl_ui_sbar_set_speed(int percent);

/* The texts the status bar shows as its message, after the device icons;
 * see ui_sb_set_text(), ui_sb_bugui() and ui_sb_mt32lcd(). NULL or "" clears
 * one. Any thread. */
typedef enum {
    SDL_UI_SBAR_TEXT_STATUS,
    SDL_UI_SBAR_TEXT_BUGUI,
    SDL_UI_SBAR_TEXT_MT32LCD,
    SDL_UI_SBAR_TEXT_COUNT
} sdl_ui_sbar_text_t;
extern void sdl_ui_sbar_set_text(sdl_ui_sbar_text_t which, const char *str);

/* The configuration changed: work out again which devices get an icon on the
 * status bar. Any thread. */
extern void sdl_ui_sbar_update_panes(void);

/* An indicator's empty or write protect state changed; see indicator.h. Any
 * thread. */
extern void sdl_ui_sbar_indicators_changed(void);

/* For sdl_ui.cpp, with the UI context current or about to go away. Event
 * thread only. */

/* Bring the icons and the refresh rate up to date; asks for a redraw when
 * the bar looks different. */
extern void sdl_ui_sbar_poll(void);

/* Draw the bar, inside the UI's frame. */
extern void sdl_ui_sbar_draw(void);

/* Let go of what lives in the context, before it is destroyed. */
extern void sdl_ui_sbar_deinit(void);

#ifdef __cplusplus
}
#endif

#endif /* SDL_UI_SBAR_H */
