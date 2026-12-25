#ifndef UNIX_SDL_SHADER_H
#define UNIX_SDL_SHADER_H

#include "sdl_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Pick the OpenGL ES library. Call before initializing SDL. */
void sdl_shader_set_hints(void);
/* Request an OpenGL ES 2.0 context. Call after initializing SDL, but before
   creating the window: SDL sets the window up for the requested context. */
void sdl_shader_set_attributes(void);
int  sdl_shader_init(SDL_Window *win, const char *shader_path);
int  sdl_shader_init_passthrough(SDL_Window *win);
void sdl_shader_blit(SDL_Window *win, const void *pixels,
                     int src_w, int src_h,
                     int dst_x, int dst_y, int dst_w, int dst_h);
/* Clear the window, for presenting overlays with no emulator image. */
void sdl_shader_clear(SDL_Window *win);
/* Show what sdl_shader_blit() and the overlays drew. */
void sdl_shader_swap(SDL_Window *win);
void sdl_shader_close(void);
int  sdl_shader_active(void);

SDL_GLContext sdl_shader_get_context(void);

#ifdef __cplusplus
}
#endif

#endif
