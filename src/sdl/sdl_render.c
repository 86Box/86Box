#include "sdl_compat.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include <sys/param.h>
/* This #undef is needed because a SDL include header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/plat.h>
#include <86box/plat_dynld.h>
#include <86box/video.h>
#include <86box/mouse.h>
#include <86box/ui.h>
#include <86box/version.h>
#include <86box/ini.h>
#include <86box/config.h>

#include "sdl_render.h"
#include "sdl_osd.h"
#include "sdl_shader.h"
#ifdef USE_SDL_IMGUI_UI
#    include "sdl_hotkey.h"
#    include "sdl_ui.h"
#    include "sdl_ui_modal.h"
#    include "sdl_ui_sbar.h"
#endif
#include "cpu.h"

#define RENDERER_FULL_SCREEN 1
#define RENDERER_HARDWARE    2
#define RENDERER_OPENGL      4

typedef struct sdl_blit_params {
    int x;
    int y;
    int w;
    int h;
} sdl_blit_params;
extern sdl_blit_params params;
extern int             blitreq;

SDL_Window         *sdl_win     = NULL;
SDL_Renderer       *sdl_render  = NULL;
#ifndef USE_SDL_SHADER_PIPELINE
static SDL_Texture *sdl_tex     = NULL;
#endif
int                 sdl_w       = SCREEN_RES_X;
int                 sdl_h       = SCREEN_RES_Y;
static int          sdl_fs;
static int          sdl_flags   = -1;
static int          cur_w;
static int          cur_h;
static int          cur_wx      = 0;
static int          cur_wy      = 0;
static int          cur_ww      = 0;
static int          cur_wh      = 0;
static volatile int sdl_enabled = 1;
SDL_Mutex          *sdl_mutex   = NULL;
int                 mouse_capture;
int                 title_set         = 0;
int                 resize_pending    = 0;
int                 resize_w          = 0;
int                 resize_h          = 0;
static void        *pixeldata         = NULL;
static char         mouse_msg[3][300];


void sdl_reinit_texture(void);

static void
sdl_integer_scale(double *d, double *g)
{
    double ratio;

    if (*d > *g) {
        ratio = floor(*d / *g);
        *d    = *g * ratio;
    } else {
        ratio = ceil(*d / *g);
        *d    = *g / ratio;
    }
}

static void
sdl_get_output_size(int *w, int *h)
{
#ifdef USE_SDL_SHADER_PIPELINE
    SDL_GetWindowSizeInPixels(sdl_win, w, h);
#else
    if (sdl_render && SDL_GetCurrentRenderOutputSize(sdl_render, w, h))
        return;
    SDL_GetWindowSize(sdl_win, w, h);
#endif
}

static void
sdl_stretch(int *w, int *h, int *x, int *y)
{
    double hw;
    double gw;
    double hh;
    double gh;
    double dx;
    double dy;
    double dw;
    double dh;
    double gsr;
    double hsr;
    int    real_sdl_w;
    int    real_sdl_h;
    int    scale_mode;

    sdl_get_output_size(&real_sdl_w, &real_sdl_h);

    hw  = (double) real_sdl_w;
    hh  = (double) real_sdl_h;
    gw  = (double) *w;
    gh  = (double) *h;
    hsr = hw / hh;
    scale_mode = video_gl_input_scale_mode;

    switch (scale_mode) {
        case FULLSCR_SCALE_FULL:
        default:
            *w = real_sdl_w;
            *h = real_sdl_h;
            *x = 0;
            *y = 0;
            break;
        case FULLSCR_SCALE_43:
        case FULLSCR_SCALE_KEEPRATIO:
            if (scale_mode == FULLSCR_SCALE_43)
                gsr = 4.0 / 3.0;
            else
                gsr = gw / gh;
            if (gsr <= hsr) {
                dw = hh * gsr;
                dh = hh;
            } else {
                dw = hw;
                dh = hw / gsr;
            }
            dx = (hw - dw) / 2.0;
            dy = (hh - dh) / 2.0;
            *w = (int) dw;
            *h = (int) dh;
            *x = (int) dx;
            *y = (int) dy;
            break;
        case FULLSCR_SCALE_INT:
        case FULLSCR_SCALE_INT43:
            if (scale_mode == FULLSCR_SCALE_INT43)
                gsr = 4.0 / 3.0;
            else
                gsr = gw / gh;
            if (gsr <= hsr) {
                dw = hh * gsr;
                dh = hh;
            } else {
                dw = hw;
                dh = hw / gsr;
            }
            sdl_integer_scale(&dw, &gw);
            sdl_integer_scale(&dh, &gh);
            dx = (hw - dw) / 2.0;
            dy = (hh - dh) / 2.0;
            *w = (int) dw;
            *h = (int) dh;
            *x = (int) dx;
            *y = (int) dy;
            break;
    }
}

static int
sdl_blit_invalid(int x, int y, int w, int h)
{
    if (!sdl_enabled || (x < 0) || (y < 0) || (w <= 0) || (h <= 0) || (x > 2048 - w) || (y > 2048 - h))
        return 1;

#ifdef USE_SDL_SHADER_PIPELINE
    return !sdl_shader_active();
#else
    return (sdl_render == NULL) || (sdl_tex == NULL);
#endif
}

void
sdl_blit_shim(int x, int y, int w, int h, monitor_t *monitor)
{
    if (monitor != video_primary_monitor || sdl_blit_invalid(x, y, w, h)) {
        video_blit_complete_monitor(monitor);
        return;
    }

    params.x = x;
    params.y = y;
    params.w = w;
    params.h = h;

    for (int row = 0; row < h; ++row)
        video_copy(&(((uint8_t *) pixeldata)[row * 2048 * sizeof(uint32_t)]), &(monitor->target_buffer->line[y + row][x]), w * sizeof(uint32_t));

    if (monitor->mon_screenshots_raw)
        video_screenshot_monitor((uint32_t *) pixeldata, 0, 0, 2048, monitor);
    blitreq = 1;

    video_blit_complete_monitor(monitor);
}

void ui_window_title_real(void);

/* Resizing, going fullscreen and a device reset recreate the renderer and the
   ImGui contexts. They have to wait while a message box raised by the OSD
   as it was drawing is up, as the OSD goes on with its frame afterwards. */
int
sdl_can_reinit(void)
{
    return !osd_in_frame();
}

/* An open menu goes with its context, so the guest's new size waits for it. */
static int
sdl_can_resize(void)
{
#ifdef USE_SDL_IMGUI_UI
    if (sdl_ui_menu_is_open())
        return 0;
#endif
    return sdl_can_reinit();
}

/* Height in output pixels of the bars above and below the emulator image, and
   of the one above it alone. In fullscreen they cover the image instead. */
static int
sdl_ui_reserved_height(int output_h, int *top_px)
{
    *top_px = 0;
#ifdef USE_SDL_IMGUI_UI
    const int top_h  = sdl_fs ? 0 : sdl_ui_menu_bar_height();
    const int bars_h = sdl_fs ? 0 : (top_h + sdl_ui_status_bar_height());
    int       win_w  = 0;
    int       win_h  = 0;
    int       bars_px;

    if (bars_h == 0)
        return 0;

    /* The bars are sized in window coordinates; the output may be denser. */
    SDL_GetWindowSize(sdl_win, &win_w, &win_h);
    const double density = (win_h > 0) ? ((double) output_h / win_h) : 1.0;
    bars_px              = (int) lround(bars_h * density);
    if (bars_px >= output_h)
        return 0;

    *top_px = (int) lround(top_h * density);
    return bars_px;
#else
    (void) output_h;
    return 0;
#endif
}

#ifdef USE_SDL_IMGUI_UI
/* The window's height still has to change by this much. Event thread only. */
static int height_pending = 0;

/* The bars take up this much more or less of the window: keep the emulator
   image's size. Event thread only. */
void
sdl_adjust_window_height(int by)
{
    height_pending += by;
    sdl_apply_window_height();
}

/* In fullscreen or maximized it waits until the window has a size of its own
   again. Event thread only. */
void
sdl_apply_window_height(void)
{
    int w = 0;
    int h = 0;

    if ((height_pending == 0) || !sdl_enabled)
        return;

    SDL_LockMutex(sdl_mutex);
    if (!sdl_fs && !(SDL_GetWindowFlags(sdl_win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) {
        SDL_GetWindowSize(sdl_win, &w, &h);
        cur_wh += height_pending;
        SDL_SetWindowSize(sdl_win, w, h + height_pending);
        height_pending = 0;
    }
    SDL_UnlockMutex(sdl_mutex);
}
#endif

/* Draw the UI and the OSD over the emulator image. The OSD gets the whole
   output, bars included. */
static void
sdl_present_overlays(int image_w, int image_h, int bar_px)
{
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_present();
    /* A modal window may be on top of the OSD, or in the middle of its frame:
       leave the OSD out until it closes. */
    if (sdl_ui_modal_active()) {
        osd_reset_input();
        return;
    }
#endif
    osd_present(image_w, image_h + bar_px);
}

void
sdl_real_blit(SDLCompat_RenderRect *r_src)
{
    SDLCompat_RenderRect r_dst;
    int      winx;
    int      winy;
    int      bar_px;
    int      top_px;

    sdl_get_output_size(&winx, &winy);
    bar_px = sdl_ui_reserved_height(winy, &top_px);

    r_dst   = *r_src;
    r_dst.x = r_dst.y = 0;

    if (sdl_fs) {
        SDL_Rect r_dsti;
        r_dsti.x = r_dst.x;
        r_dsti.y = r_dst.y;
        r_dsti.w = r_dst.w;
        r_dsti.h = r_dst.h;
        sdl_stretch(&r_dsti.w, &r_dsti.h, &r_dsti.x, &r_dsti.y);
        r_dst.x = r_dsti.x;
        r_dst.y = r_dsti.y;
        r_dst.w = r_dsti.w;
        r_dst.h = r_dsti.h;
    } else {
        r_dst.w *= ((float) winx / (float) r_dst.w);
        r_dst.h *= ((float) (winy - bar_px) / (float) r_dst.h);
        r_dst.y = top_px;
    }

#ifdef USE_SDL_SHADER_PIPELINE
    if (!sdl_shader_active())
        return;
    sdl_shader_blit(sdl_win, pixeldata, r_src->w, r_src->h,
                    r_dst.x, r_dst.y, r_dst.w, r_dst.h);

    /* Overlays are drawn crisp on top of the shaded image, in the default
       framebuffer at full window resolution. */
    sdl_present_overlays(r_dst.w, r_dst.h, bar_px);

    sdl_shader_swap(sdl_win);
#else
    SDLCompat_RenderRect src_rect  = { 0, 0, r_src->w, r_src->h };
    SDL_Rect             src_recti = { 0, 0, r_src->w, r_src->h };

    if (sdl_render == NULL || sdl_tex == NULL)
        return;
    if (!SDLCompat_UpdateTexture(sdl_tex, &src_recti, pixeldata, 2048 * (int) sizeof(uint32_t)))
        return;

    SDL_SetRenderDrawColor(sdl_render, 0, 0, 0, 255);
    SDL_RenderClear(sdl_render);
    SDLCompat_RenderTexture(sdl_render, sdl_tex, &src_rect, &r_dst);

    sdl_present_overlays(r_dst.w, r_dst.h, bar_px);

    SDL_RenderPresent(sdl_render);
#endif
}

void
sdl_blit(int x, int y, int w, int h)
{
    SDLCompat_RenderRect r_src;

    if (sdl_blit_invalid(x, y, w, h)) {
        r_src.x = x;
        r_src.y = y;
        r_src.w = w;
        r_src.h = h;
        sdl_real_blit(&r_src);
        blitreq = 0;
        return;
    }

    SDL_LockMutex(sdl_mutex);

    if (resize_pending && sdl_can_resize()) {
        if (!video_fullscreen)
            sdl_resize(resize_w, resize_h);
        resize_pending = 0;
    }

    r_src.x = x;
    r_src.y = y;
    r_src.w = w;
    r_src.h = h;
    blitreq = 0;

    sdl_real_blit(&r_src);
    SDL_UnlockMutex(sdl_mutex);
}

#ifdef USE_SDL_IMGUI_UI
/* Present the UI with no guest frame to draw under it, as before the first
   one arrives: an empty background. */
static void
sdl_present_empty(void)
{
    int winx;
    int winy;
    int bar_px;
    int top_px;

    sdl_get_output_size(&winx, &winy);
    bar_px = sdl_ui_reserved_height(winy, &top_px);

#    ifdef USE_SDL_SHADER_PIPELINE
    if (!sdl_shader_active())
        return;
    sdl_shader_clear(sdl_win);
    sdl_present_overlays(winx, winy - bar_px, bar_px);
    sdl_shader_swap(sdl_win);
#    else
    if (sdl_render == NULL)
        return;

    SDL_SetRenderDrawColor(sdl_render, 0, 0, 0, 255);
    SDL_RenderClear(sdl_render);
    sdl_present_overlays(winx, winy - bar_px, bar_px);
    SDL_RenderPresent(sdl_render);
#    endif
}

/* Present again without a new guest frame, so the UI stays current while the
   machine is paused, including before its first frame: the last frame if
   there is one, otherwise an empty background. Event thread only. */
void
sdl_redraw(int x, int y, int w, int h)
{
    SDLCompat_RenderRect r_src;

    if (!sdl_enabled)
        return;

    SDL_LockMutex(sdl_mutex);

    /* The window gets its size, bars included, from the first resize. */
    if (resize_pending && sdl_can_resize()) {
        if (!video_fullscreen)
            sdl_resize(resize_w, resize_h);
        resize_pending = 0;
    }

    if (sdl_blit_invalid(x, y, w, h)) {
        sdl_present_empty();
    } else {
        r_src.x = x;
        r_src.y = y;
        r_src.w = w;
        r_src.h = h;
        sdl_real_blit(&r_src);
    }

    SDL_UnlockMutex(sdl_mutex);
}
#endif

static void
sdl_destroy_window(void)
{
    if (sdl_win != NULL) {
        if (window_remember) {
            SDL_GetWindowSize(sdl_win, &window_w, &window_h);
            if (strncasecmp(SDL_GetCurrentVideoDriver(), "wayland", 7) != 0) {
                SDL_GetWindowPosition(sdl_win, &window_x, &window_y);
            }
        }
        SDL_DestroyWindow(sdl_win);
        sdl_win = NULL;
    }
}

static void
sdl_destroy_texture(void)
{
#ifdef USE_SDL_SHADER_PIPELINE
    sdl_shader_close();
#else
    if (sdl_tex != NULL) {
        SDL_DestroyTexture(sdl_tex);
        sdl_tex = NULL;
    }
    if (sdl_render != NULL) {
        SDL_DestroyRenderer(sdl_render);
        sdl_render = NULL;
    }
#endif
}

void
sdl_close(void)
{
    if (sdl_mutex != NULL)
        SDL_LockMutex(sdl_mutex);

    /* Unregister our renderer! */
    video_setblit(NULL);

#ifdef USE_SDL_IMGUI_UI
    sdl_ui_modal_shutdown();
    sdl_ui_deinit();
#endif
    osd_deinit();

    if (sdl_enabled)
        sdl_enabled = 0;

    if (sdl_mutex != NULL) {
        SDL_DestroyMutex(sdl_mutex);
        sdl_mutex = NULL;
    }

    sdl_destroy_texture();
    sdl_destroy_window();

    if (pixeldata != NULL) {
        free(pixeldata);
        pixeldata = NULL;
    }

    /* Quit. */
    SDL_Quit();
    sdl_flags = -1;
}

void
sdl_enable(int enable)
{
    if (sdl_flags == -1)
        return;

    SDL_LockMutex(sdl_mutex);
    sdl_enabled = !!enable;

    if (enable == 1) {
        SDL_SetWindowSize(sdl_win, cur_ww, cur_wh);
        sdl_reinit_texture();
    }

    SDL_UnlockMutex(sdl_mutex);
}

void
sdl_reinit_texture(void)
{
#ifndef USE_SDL_SHADER_PIPELINE
    if (pixeldata == NULL)
        return;

#ifdef USE_SDL_IMGUI_UI
    sdl_ui_deinit();
#endif
    osd_deinit();

    sdl_destroy_texture();

    sdl_render = SDLCompat_CreateRenderer(sdl_win);

    if (sdl_render == NULL)
        return;

    SDLCompat_SetRenderScaleHint(video_filter_method);
    sdl_tex = SDL_CreateTexture(sdl_render, SDL_PIXELFORMAT_ARGB8888,
                                SDL_TEXTUREACCESS_STREAMING, 2048, 2048);
    if (sdl_tex == NULL) {
        sdl_destroy_texture();
        return;
    }

    SDLCompat_SetupTexture(sdl_tex, video_filter_method);

    osd_init();
#    ifdef USE_SDL_IMGUI_UI
    sdl_ui_init();
#    endif
#endif
}

void
sdl_set_fs(int fs)
{
    SDL_LockMutex(sdl_mutex);
#ifdef USE_SDL_SHADER_PIPELINE
    SDLCompat_SetWindowFullscreen(sdl_win, fs, true);
#else
    SDLCompat_SetWindowFullscreen(sdl_win, fs, false);
#endif

    if (fs) {
        SDL_SetWindowRelativeMouseMode(sdl_win, true);
        mouse_capture = 1;
    }

    sdl_fs = fs;
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_set_fullscreen(fs);
#endif

    if (fs)
        sdl_flags |= RENDERER_FULL_SCREEN;
    else
        sdl_flags &= ~RENDERER_FULL_SCREEN;

    sdl_reinit_texture();
    SDL_UnlockMutex(sdl_mutex);
}

void
sdl_resize(int x, int y)
{
    int ww = 0;
    int wh = 0;
    int wx = 0;
    int wy = 0;

    if (video_fullscreen & 2)
        return;

    if ((x == cur_w) && (y == cur_h))
        return;

    SDL_LockMutex(sdl_mutex);

    ww = x;
    wh = y;
#ifdef USE_SDL_IMGUI_UI
    /* Room for the bars above and below the emulator image. */
    wh += sdl_ui_menu_bar_height() + sdl_ui_status_bar_height();
    if (!(SDL_GetWindowFlags(sdl_win) & SDL_WINDOW_MAXIMIZED))
        height_pending = 0;
#endif

    cur_w = x;
    cur_h = y;

    cur_wx = wx;
    cur_wy = wy;
    cur_ww = ww;
    cur_wh = wh;

    SDL_SetWindowSize(sdl_win, cur_ww, cur_wh);
    sdl_get_output_size(&sdl_w, &sdl_h);

    sdl_reinit_texture();

    SDL_UnlockMutex(sdl_mutex);
}
void
sdl_reload(void)
{
    if (sdl_flags & RENDERER_HARDWARE) {
        SDL_LockMutex(sdl_mutex);
        sdl_reinit_texture();
        SDL_UnlockMutex(sdl_mutex);
    }
}

int
plat_vidapi(UNUSED(const char *api))
{
    return 0;
}

#ifdef USE_SDL_IMGUI_UI
/* As the Qt frontend: the VM's name, without a stray closing quote. */
static void
sdl_set_qt_title(void)
{
    char   name[sizeof(vm_name)];
    char   title[sizeof(vm_name) + 64];
    size_t len;

    snprintf(name, sizeof(name), "%s", vm_name);
    len = strlen(name);
    if ((len > 0) && ((name[len - 1] == '"') || (name[len - 1] == '\'')))
        name[len - 1] = '\0';

    snprintf(title, sizeof(title), "%s - %s %s", name, EMU_NAME, EMU_VERSION_FULL);
    SDL_SetWindowTitle(sdl_win, title);
}
#endif

static int
sdl_init_common(int flags)
{
    int         ver_major;
    int         ver_minor;
    int         ver_patch;
    int         use_window_pos;
    Uint32      window_flags = (vid_resize & 1 ? SDL_WINDOW_RESIZABLE : 0);

#ifdef USE_SDL_SHADER_PIPELINE
    window_flags |= SDL_WINDOW_OPENGL;
#endif

    /* Get and log the version of the DLL we are using. */
    SDLCompat_GetVersion(&ver_major, &ver_minor, &ver_patch);
    fprintf(stderr, "SDL: version %d.%d.%d\n", ver_major, ver_minor, ver_patch);

#ifdef USE_SDL_SHADER_PIPELINE
    sdl_shader_set_hints();
#endif

    /* Initialize the SDL system. */
    if (!SDLCompat_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL: initialization failed (%s)\n", SDL_GetError());
        return (0);
    }

    // Ensure mouse and touchpads behaves the same for us, dunno if these really do something
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "1");

    if (flags & RENDERER_HARDWARE) {
#ifdef USE_SDL_SHADER_PIPELINE
        if (flags & RENDERER_OPENGL) {
            SDL_SetHint(SDL_HINT_RENDER_DRIVER, SDL_COMPAT_RENDER_DRIVER_OPENGL);
        } else
#endif
            SDLCompat_SelectBestHWDriver();
    }

    /* Wayland doesn't let clients place their windows. */
    use_window_pos = (strncasecmp(SDL_GetCurrentVideoDriver(), "wayland", 7) != 0) && window_remember;

#ifdef USE_SDL_SHADER_PIPELINE
    sdl_shader_set_attributes();
#endif

    sdl_mutex = SDL_CreateMutex();
    sdl_win   = SDLCompat_CreateWindow("86Box",
                                         use_window_pos ? window_x : SDL_WINDOWPOS_CENTERED,
                                         use_window_pos ? window_y : SDL_WINDOWPOS_CENTERED,
                                         video_primary_monitor->mon_scrnsz_x, video_primary_monitor->mon_scrnsz_y, window_flags);
#ifdef USE_SDL_IMGUI_UI
    sdl_set_qt_title();
#endif
    sdl_set_fs(video_fullscreen);
    if (!(video_fullscreen & 1)) {
        if (vid_resize & 2)
            plat_resize(fixed_size_x, fixed_size_y, video_primary_monitor);
        else
            plat_resize(video_primary_monitor->mon_scrnsz_x, video_primary_monitor->mon_scrnsz_y, video_primary_monitor);
    }
    if ((vid_resize < 2) && window_remember) {
        SDL_SetWindowSize(sdl_win, window_w, window_h);
    }

    /* No-op on SDL2, which placed the window when creating it. */
    SDLCompat_PlaceWindow(sdl_win,
                            use_window_pos ? window_x : SDL_WINDOWPOS_CENTERED,
                            use_window_pos ? window_y : SDL_WINDOWPOS_CENTERED);

#ifdef USE_SDL_SHADER_PIPELINE
    {
        const char *sp = config_get_string("GL3 Shaders", "shader0", "");
        if (sp && sp[0])
            sdl_shader_init(sdl_win, sp);
        /* Always need a GL context. Passthrough if no shader loaded. */
        if (!sdl_shader_active())
            sdl_shader_init_passthrough(sdl_win);
    }
#endif

    osd_init();
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_init();
#endif

    /* Make sure we get a clean exit. */
    atexit(sdl_close);

    pixeldata = calloc(1, 2048 * 2048 * 4);
    sdl_reinit_texture();

    /* Register our renderer! */
    video_setblit(sdl_blit_shim);

    sdl_enabled = 1;

    return (1);
}

int
sdl_inits(void)
{
    return sdl_init_common(0);
}

int
sdl_inith(void)
{
    return sdl_init_common(RENDERER_HARDWARE);
}

int
sdl_initho(void)
{
    return sdl_init_common(RENDERER_HARDWARE | RENDERER_OPENGL);
}

int
sdl_pause(void)
{
    return 0;
}

void
plat_mouse_capture(int on)
{
    SDL_LockMutex(sdl_mutex);
    SDL_SetWindowRelativeMouseMode(sdl_win, on);

    mouse_capture = on;
    SDL_UnlockMutex(sdl_mutex);
}

void
plat_resize(int w, int h, UNUSED(monitor_t *monitor))
{
    SDL_LockMutex(sdl_mutex);
    resize_w       = w;
    resize_h       = h;
    resize_pending = 1;
    SDL_UnlockMutex(sdl_mutex);
}

void
update_mouse_msg(void)
{
    char        cpufamily[128];
    char       *cp;
    const int   release_buttons = mouse_get_release_buttons();
    const char *release_msg;
#ifdef USE_SDL_IMGUI_UI
    const char *keys = sdl_hotkey_text("release_mouse");
    char        release_text[112];
#endif

    if (release_buttons & MOUSE_RELEASE_MIDDLE)
        release_msg = "Press CTRL-SHIFT-G or middle button to release mouse";
    else if (release_buttons & MOUSE_RELEASE_THUMB)
        release_msg = "Press CTRL-SHIFT-G or side button to release mouse";
    else
        release_msg = "Press CTRL-SHIFT-G to release mouse";

#ifdef USE_SDL_IMGUI_UI
    /* The keys can be changed there. This becomes part of a format string. */
    if ((keys != NULL) && (strchr(keys, '%') != NULL))
        keys = NULL;
    snprintf(release_text, sizeof(release_text), "Press %s%s%s to release mouse", (keys != NULL) ? keys : "",
             ((keys != NULL) && release_buttons) ? " or " : "",
             (release_buttons & MOUSE_RELEASE_MIDDLE) ? "middle button" :
             (release_buttons & MOUSE_RELEASE_THUMB)  ? "side button" : "");
    release_msg = ((keys != NULL) || release_buttons) ? release_text : "Mouse captured";
#endif

    if (!cpu_override)
        strncpy(cpufamily, cpu_f->name, sizeof(cpufamily) - 1);
    else
        snprintf(cpufamily, sizeof(cpufamily), "[U] %s", cpu_f->name);

    cp = strchr(cpufamily, '(');
    if (cp) /* remove parentheses */
        *(cp - 1) = '\0';
    snprintf(mouse_msg[0], sizeof(mouse_msg[0]), "%s v%s - %%i%%%% - %s - %s/%s - %s",
             EMU_NAME, EMU_VERSION_FULL, machine_getname(machine), cpufamily, cpu_s->name,
             "Click to capture mouse");
    snprintf(mouse_msg[1], sizeof(mouse_msg[1]), "%s v%s - %%i%%%% - %s - %s/%s - %s",
             EMU_NAME, EMU_VERSION_FULL, machine_getname(machine), cpufamily, cpu_s->name,
             release_msg);
    snprintf(mouse_msg[2], sizeof(mouse_msg[2]), "%s v%s - %%i%%%% - %s - %s/%s",
             EMU_NAME, EMU_VERSION_FULL, machine_getname(machine), cpufamily, cpu_s->name);
}

char    sdl_win_title[512] = EMU_NAME;
SDL_Mutex *titlemtx           = NULL;

void
ui_window_title_real(void)
{
    SDL_SetWindowTitle(sdl_win, sdl_win_title);
    title_set = 0;
}
extern SDL_ThreadID eventthread;

/* Only activate threading path on macOS, otherwise it will softlock Xorg.
   Wayland doesn't seem to have this issue. */
char *
ui_window_title(char *str)
{
    if (!str)
        return sdl_win_title;
#ifdef USE_SDL_IMGUI_UI
    /* The status bar shows the speed instead, and the title stays as set by
       sdl_set_qt_title(). */
    memset(sdl_win_title, 0, sizeof(sdl_win_title));
    strncpy(sdl_win_title, str, sizeof(sdl_win_title) - 1);
#else
#    ifdef __APPLE__
    if (eventthread == SDL_GetCurrentThreadID())
#    endif
    {
        memset(sdl_win_title, 0, sizeof(sdl_win_title));
        strncpy(sdl_win_title, str, sizeof(sdl_win_title) - 1);
        ui_window_title_real();
        return str;
    }
#    ifdef __APPLE__
    memset(sdl_win_title, 0, sizeof(sdl_win_title));
    strncpy(sdl_win_title, str, sizeof(sdl_win_title) - 1);
    title_set = 1;
#    endif
#endif
    return str;
}

void
ui_emu_status(int speed_percent)
{
    int mouse_msg_idx = ((mouse_type == MOUSE_TYPE_NONE) || (mouse_input_mode >= 1)) ? 2 : !!mouse_capture;
    char temp[200];
    snprintf(temp, sizeof(temp), mouse_msg[mouse_msg_idx], speed_percent);
    ui_window_title(temp);
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_sbar_set_speed(speed_percent);
#endif
}

void
ui_init_monitor(UNUSED(monitor_t *monitor))
{
    /* No-op. */
}

void
ui_deinit_monitor(UNUSED(monitor_t *monitor))
{
    /* No-op. */
}

atomic_bool sdl_resize_pending;

void
plat_resize_request(UNUSED(int w), UNUSED(int h), monitor_t *monitor)
{
    if (monitor == video_primary_monitor)
        atomic_store(&sdl_resize_pending, 1);
}
