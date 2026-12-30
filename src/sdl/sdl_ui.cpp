/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ImGui UI layer of the SDL frontend.
 *
 *          The UI has its own ImGui context, separate from the OSD's, so
 *          the two keep their own fonts, styles and input state. For now it
 *          draws a status bar below the emulator image, see sdl_ui_sbar.cpp,
 *          and modal windows over everything, see sdl_ui_modal.cpp.
 *          This file looks after the context, the bar's place in the window,
 *          the input meant for it and redrawing it when no guest frame
 *          comes.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <atomic>
#include "sdl_compat.h"

#include "imgui.h"

/* SDL header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>

#include "sdl_imgui.h"
#include "sdl_ui.h"
#include "sdl_ui_modal.h"
#include "sdl_ui_sbar.h"

extern "C" {
extern SDL_Window *sdl_win;
extern int         mouse_capture;
}

/* Bar height, in window coordinates. The UI uses ImGui's default style and
   font. */
#define SDL_UI_STATUS_BAR_H 24

/* At most one extra present per this many milliseconds. */
#define SDL_UI_REDRAW_INTERVAL 16

static ImGuiContext     *sdl_ui_ctx            = nullptr;
static bool              sdl_ui_fullscreen     = false;
static bool              sdl_ui_bar_pressed    = false;
static bool              sdl_ui_drawing        = false;
static std::atomic<bool> sdl_ui_redraw_pending { false };
static Uint32            sdl_ui_last_present   = 0;

void
sdl_ui_init(void)
{
    if (sdl_ui_ctx != nullptr)
        return;

    sdl_ui_ctx = sdl_imgui_create();
    if (sdl_ui_ctx == nullptr)
        return;

    /* Modal windows can be used with the keyboard alone. */
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigNavCursorVisibleAlways = true;

    sdl_ui_modal_enable();
    sdl_ui_request_redraw();
}

void
sdl_ui_deinit(void)
{
    sdl_ui_sbar_deinit();
    sdl_imgui_destroy(sdl_ui_ctx);
    sdl_ui_ctx         = nullptr;
    sdl_ui_bar_pressed = false;
}

int
sdl_ui_ready(void)
{
    return sdl_ui_ctx != nullptr;
}

int
sdl_ui_in_frame(void)
{
    return sdl_ui_drawing;
}

void
sdl_ui_feed_event(const SDL_Event *event)
{
    if (sdl_ui_ctx == nullptr)
        return;

    sdl_imgui_process_event(sdl_ui_ctx, event);
    sdl_ui_request_redraw();
}

void
sdl_ui_reset_input(void)
{
    if (sdl_ui_ctx == nullptr)
        return;

    sdl_imgui_select(sdl_ui_ctx);
    ImGuiIO &io = ImGui::GetIO();
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ClearInputMouse();
}

void
sdl_ui_set_fullscreen(int fullscreen)
{
    sdl_ui_fullscreen = !!fullscreen;
    sdl_ui_request_redraw();
}

int
sdl_ui_status_bar_height(void)
{
    if (sdl_ui_fullscreen || hide_status_bar)
        return 0;

    return SDL_UI_STATUS_BAR_H;
}

/* Is the point, in window coordinates, on the status bar? */
static bool
sdl_ui_on_status_bar(float y)
{
    const int bar_h = sdl_ui_status_bar_height();
    int       win_w = 0;
    int       win_h = 0;

    if (bar_h == 0)
        return false;

    SDL_GetWindowSize(sdl_win, &win_w, &win_h);
    return y >= (float) (win_h - bar_h);
}

int
sdl_ui_handle_event(const SDL_Event *event, int osd_open)
{
    if (sdl_ui_modal_handle_event(event)) {
        sdl_ui_bar_pressed = false;
        return 1;
    }

    switch (SDLCompat_GetEventType(event)) {
        /* Keep the context's idea of the focus and the mouse right. */
        case SDL_EVENT_WINDOW_MOUSE_ENTER:
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            sdl_ui_feed_event(event);
            return 0;

        /* Paused, no guest frame would repaint the window. */
        case SDL_EVENT_WINDOW_SHOWN:
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_MAXIMIZED:
        case SDL_EVENT_WINDOW_RESTORED:
            sdl_ui_request_redraw();
            return 0;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            break;

        default:
            return 0;
    }

    if (osd_open || (sdl_ui_ctx == nullptr)) {
        sdl_ui_bar_pressed = false;
        return 0;
    }

    /* A captured mouse belongs to the guest. */
    if (mouse_capture)
        return 0;

    /* Clicks on the bar never capture the mouse or reach the guest. A button
       pressed on the bar keeps its release, wherever that happens. */
    const bool down = SDLCompat_IsButtonDown(event);
    if (down) {
        if (!sdl_ui_on_status_bar((float) event->button.y))
            return 0;
        sdl_ui_bar_pressed = true;
    } else {
        if (!sdl_ui_bar_pressed && !sdl_ui_on_status_bar((float) event->button.y))
            return 0;
        sdl_ui_bar_pressed = false;
    }

    sdl_ui_feed_event(event);
    return 1;
}

void
sdl_ui_present(void)
{
    /* A guest frame shows the icons as they are now too. */
    if (sdl_ui_ctx != nullptr)
        sdl_ui_sbar_poll();

    sdl_ui_redraw_pending = false;
    sdl_ui_last_present   = (Uint32) SDL_GetTicks();

    if (sdl_ui_ctx == nullptr)
        return;

    /* No bar in fullscreen, or when it is hidden. */
    if ((sdl_ui_status_bar_height() == 0) && !sdl_ui_modal_active())
        return;

    if (!sdl_imgui_begin_frame(sdl_ui_ctx))
        return;
    sdl_ui_drawing = true;
    sdl_ui_sbar_draw();
    sdl_ui_modal_draw();
    sdl_ui_drawing = false;
    sdl_imgui_end_frame(sdl_ui_ctx);
}

void
sdl_ui_request_redraw(void)
{
    sdl_ui_redraw_pending = true;
}

int
sdl_ui_redraw_due(void)
{
    /* No guest frame may come to show new access. */
    if (sdl_ui_ctx != nullptr)
        sdl_ui_sbar_poll();

    /* A modal window is redrawn all the time, like the OSD. */
    if (!sdl_ui_redraw_pending && !sdl_ui_modal_active())
        return 0;

    if ((Uint32) ((Uint32) SDL_GetTicks() - sdl_ui_last_present) < SDL_UI_REDRAW_INTERVAL)
        return 0;

    sdl_ui_redraw_pending = false;
    return 1;
}
