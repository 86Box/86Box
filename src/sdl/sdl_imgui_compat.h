/*
 * ImGui SDL backend selection for the SDL frontend's OSD glue.
 *
 * Includes the SDL2 or SDL3 variant of the ImGui platform backend (and,
 * without the GLES2 shader pipeline, of the SDL_Renderer backend), and maps
 * version-neutral names onto it:
 *
 *   ImGui_ImplSDLx_*         -> ImGui_ImplSDL2_* / ImGui_ImplSDL3_*
 *   ImGui_ImplSDLRendererX_* -> ImGui_ImplSDLRenderer2_* / ImGui_ImplSDLRenderer3_*
 *
 * C++ only. Only our glue (sdl_osd.cpp) includes this; the backend sources
 * themselves are built in the osd_backend target and never see it, nor
 * sdl_compat.h.
 */
#ifndef SDL_IMGUI_COMPAT_H
#define SDL_IMGUI_COMPAT_H

#ifndef __cplusplus
#    error "sdl_imgui_compat.h is C++ only"
#endif

#ifdef USE_SDL2_LIB
#    include "imgui_impl_sdl2.h"

#    define ImGui_ImplSDLx_InitForOpenGL      ImGui_ImplSDL2_InitForOpenGL
#    define ImGui_ImplSDLx_InitForSDLRenderer ImGui_ImplSDL2_InitForSDLRenderer
#    define ImGui_ImplSDLx_NewFrame           ImGui_ImplSDL2_NewFrame
#    define ImGui_ImplSDLx_ProcessEvent       ImGui_ImplSDL2_ProcessEvent
#    define ImGui_ImplSDLx_Shutdown           ImGui_ImplSDL2_Shutdown
#else
#    include "imgui_impl_sdl3.h"

#    define ImGui_ImplSDLx_InitForOpenGL      ImGui_ImplSDL3_InitForOpenGL
#    define ImGui_ImplSDLx_InitForSDLRenderer ImGui_ImplSDL3_InitForSDLRenderer
#    define ImGui_ImplSDLx_NewFrame           ImGui_ImplSDL3_NewFrame
#    define ImGui_ImplSDLx_ProcessEvent       ImGui_ImplSDL3_ProcessEvent
#    define ImGui_ImplSDLx_Shutdown           ImGui_ImplSDL3_Shutdown
#endif

/* The SDL_Renderer backend is only built without the shader pipeline. */
#ifndef USE_SDL_SHADER_PIPELINE
#    ifdef USE_SDL2_LIB
#        include "imgui_impl_sdlrenderer2.h"

#        define ImGui_ImplSDLRendererX_Init           ImGui_ImplSDLRenderer2_Init
#        define ImGui_ImplSDLRendererX_NewFrame       ImGui_ImplSDLRenderer2_NewFrame
#        define ImGui_ImplSDLRendererX_RenderDrawData ImGui_ImplSDLRenderer2_RenderDrawData
#        define ImGui_ImplSDLRendererX_Shutdown       ImGui_ImplSDLRenderer2_Shutdown
#    else
#        include "imgui_impl_sdlrenderer3.h"

#        define ImGui_ImplSDLRendererX_Init           ImGui_ImplSDLRenderer3_Init
#        define ImGui_ImplSDLRendererX_NewFrame       ImGui_ImplSDLRenderer3_NewFrame
#        define ImGui_ImplSDLRendererX_RenderDrawData ImGui_ImplSDLRenderer3_RenderDrawData
#        define ImGui_ImplSDLRendererX_Shutdown       ImGui_ImplSDLRenderer3_Shutdown
#    endif
#endif

#endif /* SDL_IMGUI_COMPAT_H */
