/* SDL glue for the shared OSD core. */
#include <algorithm>
#include <cmath>
#include "sdl_compat.h"

#include "imgui.h"

/* SDL header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/video.h>

#include "sdl_osd.h"
#include "sdl_imgui.h"
#include "osd_core.hpp"

/* ------------------------------------------------------------------ */
/*  Extern interface to SDL environment                                */
/* ------------------------------------------------------------------ */
extern "C" {
extern SDL_Window   *sdl_win;
extern SDL_Renderer *sdl_render;
extern char          sdl_win_title[512];
extern int           exit_event;
extern int           fullscreen_pending;
}

/* ------------------------------------------------------------------ */
/*  Glue state                                                         */
/* ------------------------------------------------------------------ */
static ImGuiContext *osd_ctx   = nullptr;
static bool osd_inited         = false;
static bool osd_visible        = false;
static bool pending_close      = false;
static bool mouse_was_captured = false;
static int  osd_font_pixel_size = 0;
static bool osd_drawing        = false;
static bool osd_input_stale    = false;

static void osd_set_scale(float scale)
{
    const int base_size  = osd_core_default_font_size();
    const float raster_scale = std::max(1.0f, scale);
    const int pixel_size = std::max(base_size, (int) std::lround((float) base_size * raster_scale));

    osd_core_set_layout_scale(scale);
    if (pixel_size == osd_font_pixel_size)
        return;

    osd_core_rebuild_default_font(pixel_size);
    osd_font_pixel_size = pixel_size;
}

/* ------------------------------------------------------------------ */
/*  Frontend actions exposed to the OSD core                           */
/* ------------------------------------------------------------------ */
static void sdl_osd_toggle_fullscreen(void)
{
    video_fullscreen   = video_fullscreen ? 0 : 1;
    fullscreen_pending = 1;
}

static void sdl_osd_request_exit(void)
{
    exit_event = 1;
}

static const osd_host_t sdl_osd_host = {
    sdl_osd_toggle_fullscreen,
    sdl_osd_request_exit
};

/* ------------------------------------------------------------------ */
/*  Public API: init / deinit                                          */
/* ------------------------------------------------------------------ */
void osd_init(void)
{
    if (osd_inited)
        return;

    osd_ctx = sdl_imgui_create();
    if (osd_ctx == nullptr)
        return;

    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    osd_set_scale(1.0f);
    osd_core_setup_style();
    osd_core_set_host(&sdl_osd_host);

    osd_core_install_log_hook();
    osd_inited = true;
}

void osd_deinit(void)
{
    if (!osd_inited)
        return;

    osd_core_remove_log_hook();
    sdl_imgui_destroy(osd_ctx);
    osd_ctx    = nullptr;
    osd_inited = false;
    osd_font_pixel_size = 0;
}

/* ------------------------------------------------------------------ */
/*  Public API: open / close                                           */
/* ------------------------------------------------------------------ */
int osd_open(SDL_Event event)
{
    (void)event;
    osd_visible = true;
    osd_core_set_title(sdl_win_title);
    osd_core_reset_to_menu();

    mouse_was_captured = mouse_capture;
    plat_mouse_capture(0);

    /* Prevent stale ESC from firing on re-open. */
    if (osd_inited) {
        sdl_imgui_select(osd_ctx);
        ImGui::GetIO().ClearInputKeys();
    }

    return 1;
}

int osd_close(SDL_Event event)
{
    (void)event;
    osd_visible = false;

    /* Restore mouse capture if it was active before OSD opened. */
    plat_mouse_capture(mouse_was_captured);
    mouse_was_captured = false;

    return 1;
}

int osd_take_pending_close(void)
{
    if (!pending_close)
        return 0;

    pending_close = false;

    /* osd_close() ignores the event; it only takes one to mirror osd_open(). */
    SDL_Event dummy {};
    osd_close(dummy);

    return 1;
}

/* ------------------------------------------------------------------ */
/*  Public API: event handling                                         */
/* ------------------------------------------------------------------ */
int osd_handle(SDL_Event event)
{
    if (!osd_visible || !osd_inited)
        return 0;

    /* Handle ESC manually so keyboard navigation stays predictable. */
    if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP)
        && SDLCompat_GetKeyScancode(&event) == SDL_SCANCODE_ESCAPE) {
        if (event.type == SDL_EVENT_KEY_UP) {
            if (osd_core_escape())
                return 0; /* close OSD entirely */
        }
        return 1; /* consume */
    }

    sdl_imgui_process_event(osd_ctx, &event);
    return 1; /* keep open */
}

/* ------------------------------------------------------------------ */
/*  Public API: present (called during blit)                           */
/* ------------------------------------------------------------------ */
void osd_present(int output_w, int output_h)
{
    if (!osd_inited)
        return;

    /* Keep rendering while the core still has an overlay to draw. */
    if (!osd_visible && !osd_core_needs_render())
        return;

#ifdef USE_SDL_SHADER_PIPELINE
    /* The OSD is drawn crisp at the window's full resolution, on top of the
     * already shaded emulator image. */
    int win_w = 0, win_h = 0;
    SDL_GetWindowSize(sdl_win, &win_w, &win_h);
    output_w = win_w;
    output_h = win_h;
#endif

    sdl_imgui_select(osd_ctx);
    osd_set_scale(osd_core_layout_scale_for_output(output_w, output_h));

    if (osd_input_stale) {
        osd_input_stale = false;
        ImGui::GetIO().ClearInputKeys();
        ImGui::GetIO().ClearInputMouse();
    }

    if (!sdl_imgui_begin_frame(osd_ctx))
        return;
    osd_drawing = true;
    if (osd_visible && !osd_core_build_ui())
        pending_close = true;
    osd_core_draw_indicators();
    osd_core_draw_message();
    osd_drawing = false;
    sdl_imgui_end_frame(osd_ctx);
}

int osd_in_frame(void)
{
    return osd_drawing;
}

void osd_reset_input(void)
{
    osd_input_stale = true;
}
