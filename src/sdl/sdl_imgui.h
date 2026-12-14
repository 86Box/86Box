/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Shared ImGui context and backend glue for the SDL frontend's
 *          ImGui layers (the OSD and the UI), for both the SDL_Renderer
 *          and the GLES2 shader pipeline (C++ only).
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_IMGUI_H
#define SDL_IMGUI_H

#ifndef __cplusplus
#    error "sdl_imgui.h is C++ only"
#endif

#include "sdl_compat.h"

struct ImGuiContext;

/* Create a context with the platform and renderer backends set up on the
 * current window and renderer (or GL context). The new context is left
 * current so the caller can configure it. Returns nullptr on failure. */
ImGuiContext *sdl_imgui_create(void);

/* Shut the backends down and destroy the context. */
void sdl_imgui_destroy(ImGuiContext *ctx);

/* Make the context current. Every entry point into an ImGui layer selects
 * its own context first, since several share the process. */
void sdl_imgui_select(ImGuiContext *ctx);

/* Feed an SDL event to the context's platform backend. */
void sdl_imgui_process_event(ImGuiContext *ctx, const SDL_Event *event);

/* Start a frame: select the context, make the GL context current where
 * needed, and run the backends' and ImGui's NewFrame. Returns false when the
 * renderer is gone and nothing may be drawn. */
bool sdl_imgui_begin_frame(ImGuiContext *ctx);

/* Finish the frame started by sdl_imgui_begin_frame() and draw it into the
 * current back buffer. */
void sdl_imgui_end_frame(ImGuiContext *ctx);

#endif /* SDL_IMGUI_H */
