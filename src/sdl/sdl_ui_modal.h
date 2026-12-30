/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Modal windows of the SDL frontend's ImGui UI: shows one at a
 *          time over the dimmed emulator image, in the order they were
 *          asked for. For now these are the message boxes.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_UI_MODAL_H
#define SDL_UI_MODAL_H

#include "sdl_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Show a message box and wait for the answer; any thread. Takes the MBX_*
 * flags. Returns 1 with the answer in result: 1 for OK and Yes, 0 for No
 * and for a box dropped because the emulator is quitting. Returns 0 when the
 * box can't be shown here and the caller must use a native one. */
extern int sdl_ui_modal_msgbox(int flags, const char *header, const char *message, int *result);

/* The rest is for the UI layer and the event loop, on the event thread. */

/* The UI can draw from now on, so modals can be asked for. */
extern void sdl_ui_modal_enable(void);

/* Answer everything that waits with the safe answer, and take no more
 * modals. Returns how many were waiting. */
extern int sdl_ui_modal_shutdown(void);

/* Open the next modal or finish closing the last one; call on every pass of
 * the event loop. Keeps the guest's keys, buttons and mouse capture released
 * while one is open. */
extern void sdl_ui_modal_update(void);

/* Is a modal open? Changes only in sdl_ui_modal_update(). */
extern int sdl_ui_modal_active(void);

/* Look at an event before anything else does. Returns 1 when it is a modal's
 * and must go no further. */
extern int sdl_ui_modal_handle_event(const SDL_Event *event);

/* Draw the open modal, inside the UI's ImGui frame. */
extern void sdl_ui_modal_draw(void);

/* In sdl_main.c: one pass of the event loop, for a modal that was asked for on
 * the event thread itself. */
extern void sdl_modal_loop_pass(void);

#ifdef __cplusplus
}

#    include <string>

struct OsdExplorerConfig;

/* Let the user pick a file or a folder and wait for it; event thread only,
 * outside of an ImGui frame. Returns false when nothing was picked. */
extern bool sdl_ui_modal_pick_path(const OsdExplorerConfig &config, std::string *path);
#endif

#endif /* SDL_UI_MODAL_H */
