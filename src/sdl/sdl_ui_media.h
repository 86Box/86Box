/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The Media menu of the SDL frontend: the removable drives and
 *          what goes into them, and the recent images of each.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_UI_MEDIA_H
#define SDL_UI_MEDIA_H

#ifdef __cplusplus
extern "C" {
#endif

/* Note what is in the drives; call before the machine starts. */
extern void sdl_ui_media_init(void);

/* A drive changed (UI_NOTIFY_MEDIA). Any thread. */
extern void sdl_ui_media_changed(void);

/* Add what was taken out of the drives to their recent images. Event thread
 * only. */
extern void sdl_ui_media_update(void);

/* Draw what is in the menu, inside the UI's ImGui frame. */
extern void sdl_ui_media_draw_menu(void);

#ifdef __cplusplus
}
#endif

#endif /* SDL_UI_MEDIA_H */
