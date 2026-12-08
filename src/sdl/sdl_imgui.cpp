/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Shared ImGui context and backend glue for the SDL frontend.
 *
 *          The SDL platform backend and both renderer backends keep their
 *          state in the current context's io.Backend*UserData, so several
 *          contexts can share one window as long as each is made current
 *          before it is used.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifdef USE_SDL_SHADER_PIPELINE
#    include <GLES2/gl2.h>
#endif
#include "sdl_compat.h"

#include "imgui.h"
#include "sdl_imgui_compat.h"
#ifdef USE_SDL_SHADER_PIPELINE
#    include "imgui_impl_opengl3.h"
#endif

#include "sdl_imgui.h"
#ifdef USE_SDL_SHADER_PIPELINE
#    include "sdl_shader.h"
#endif

extern "C" {
extern SDL_Window   *sdl_win;
extern SDL_Renderer *sdl_render;
}

static bool
sdl_imgui_backend_init(void)
{
#ifdef USE_SDL_SHADER_PIPELINE
    SDL_GLContext gl_ctx = sdl_shader_get_context();
    if (!gl_ctx)
        return false;

    SDL_GL_MakeCurrent(sdl_win, gl_ctx);

    if (!ImGui_ImplSDLx_InitForOpenGL(sdl_win, gl_ctx))
        return false;

    if (!ImGui_ImplOpenGL3_Init("#version 100")) {
        ImGui_ImplSDLx_Shutdown();
        return false;
    }
#else
    if (sdl_render == nullptr)
        return false;
    if (!ImGui_ImplSDLx_InitForSDLRenderer(sdl_win, sdl_render))
        return false;
    if (!ImGui_ImplSDLRendererX_Init(sdl_render)) {
        ImGui_ImplSDLx_Shutdown();
        return false;
    }
#endif

    return true;
}

static void
sdl_imgui_backend_shutdown(void)
{
#ifdef USE_SDL_SHADER_PIPELINE
    ImGui_ImplOpenGL3_Shutdown();
#else
    ImGui_ImplSDLRendererX_Shutdown();
#endif
    ImGui_ImplSDLx_Shutdown();
}

ImGuiContext *
sdl_imgui_create(void)
{
    IMGUI_CHECKVERSION();

    ImGuiContext *prev = ImGui::GetCurrentContext();
    ImGuiContext *ctx  = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);

    ImGuiIO &io = ImGui::GetIO();
    /* Leave the host cursor to the emulator; no layer sets it. */
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.IniFilename = nullptr; /* don't save layout */

    if (!sdl_imgui_backend_init()) {
        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(prev);
        return nullptr;
    }

    return ctx;
}

void
sdl_imgui_destroy(ImGuiContext *ctx)
{
    if (ctx == nullptr)
        return;

    ImGui::SetCurrentContext(ctx);
#ifdef USE_SDL_SHADER_PIPELINE
    SDL_GLContext gl_ctx = sdl_shader_get_context();
    if (gl_ctx)
        SDL_GL_MakeCurrent(sdl_win, gl_ctx);
#endif
    sdl_imgui_backend_shutdown();
    ImGui::DestroyContext(ctx);
}

void
sdl_imgui_select(ImGuiContext *ctx)
{
    ImGui::SetCurrentContext(ctx);
}

void
sdl_imgui_process_event(ImGuiContext *ctx, const SDL_Event *event)
{
    ImGui::SetCurrentContext(ctx);
    ImGui_ImplSDLx_ProcessEvent(event);
}

bool
sdl_imgui_begin_frame(ImGuiContext *ctx)
{
    ImGui::SetCurrentContext(ctx);

#ifdef USE_SDL_SHADER_PIPELINE
    SDL_GLContext gl_ctx = sdl_shader_get_context();
    if (!gl_ctx)
        return false;

    SDL_GL_MakeCurrent(sdl_win, gl_ctx);
    ImGui_ImplOpenGL3_NewFrame();
#else
    if (sdl_render == nullptr)
        return false;

    ImGui_ImplSDLRendererX_NewFrame();
#endif
    ImGui_ImplSDLx_NewFrame();
    ImGui::NewFrame();
    return true;
}

void
sdl_imgui_end_frame(ImGuiContext *ctx)
{
    ImGui::SetCurrentContext(ctx);
    ImGui::Render();
#ifdef USE_SDL_SHADER_PIPELINE
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
#else
    ImGui_ImplSDLRendererX_RenderDrawData(ImGui::GetDrawData(), sdl_render);
#endif
}
