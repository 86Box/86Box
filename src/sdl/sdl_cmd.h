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
#ifndef SDL_CMD_H
#define SDL_CMD_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* These can be called from any thread. The toggles return 0, and do nothing,
 * while automation or the debugger is in control. */
extern int  sdl_cmd_toggle_pause(void);
extern int  sdl_cmd_toggle_fast_forward(void);
extern void sdl_cmd_toggle_fullscreen(void);
extern void sdl_cmd_toggle_mute(void);
extern void sdl_cmd_take_raw_screenshot(void);
extern void sdl_cmd_power_button(void);
extern void sdl_cmd_exit(void);

/* Exit, after asking the user unless that is turned off. Event thread only,
   outside of an ImGui frame. */
extern void sdl_cmd_ask_exit(void);

/* Hard reset, on a PC-98 into its setup menu if setup is set, after asking the
 * user if the settings say so. Event thread only, outside of an ImGui frame. */
extern void sdl_cmd_hard_reset(int setup);

/* What the View menu changes; saved to the configuration. Event thread only,
 * outside of an ImGui frame. */
extern void sdl_cmd_set_scale(int new_scale);
extern void sdl_cmd_set_filter_method(int method);
extern void sdl_cmd_toggle_force_43(void);
extern void sdl_cmd_toggle_force_device_aspect(void);

/* Show a message box and wait for it; event thread only, outside of an ImGui
 * frame. */
extern void sdl_cmd_show_message(int flags, const char *header, const char *message);

/* Version, authors and license. */
extern void sdl_cmd_about_text(char *buf, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* SDL_CMD_H */
