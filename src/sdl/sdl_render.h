#ifndef _UNIX_SDL_H
#define _UNIX_SDL_H

#include <86box/video.h>

#ifdef __cplusplus
extern "C" {
#endif

extern atomic_bool sdl_resize_pending;

extern void  sdl_close(void);
extern int   sdl_inits(void);
extern int   sdl_inith(void);
extern int   sdl_initho(void);
extern int   sdl_pause(void);
extern void  sdl_resize(int x, int y);
extern void  sdl_enable(int enable);
extern void  sdl_set_fs(int fs);
extern void  sdl_reload(void);
extern void  sdl_adjust_window_height(int by);
extern void  sdl_apply_window_height(void);
extern int   sdl_can_reinit(void);
#ifdef USE_SDL_IMGUI_UI
extern void  sdl_redraw(int x, int y, int w, int h);
#endif
extern char *ui_window_title(char *s);
extern void  ui_window_title_real(void);

#ifdef __cplusplus
}
#endif

#endif /*_UNIX_SDL_H*/
