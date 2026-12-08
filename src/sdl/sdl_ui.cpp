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
 *          draws a status bar below the emulator image with what the window
 *          title used to show.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include "sdl_compat.h"

#include "imgui.h"

/* SDL header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>

#include "sdl_imgui.h"
#include "sdl_ui.h"

extern "C" {
extern SDL_Window *sdl_win;
extern int         mouse_capture;
}

/* Bar height, in window coordinates. The UI uses ImGui's default style and
   font. */
#define SDL_UI_STATUS_BAR_H   24
#define SDL_UI_STATUS_PAD_X   8.0f

/* At most one extra present per this many milliseconds. */
#define SDL_UI_REDRAW_INTERVAL 16

static ImGuiContext     *sdl_ui_ctx            = nullptr;
static bool              sdl_ui_fullscreen     = false;
static bool              sdl_ui_bar_pressed    = false;
static std::atomic<bool> sdl_ui_redraw_pending { false };
static Uint32            sdl_ui_last_present   = 0;

/* Set from the speed timer and the pausing thread, drawn on the event thread. */
static std::mutex        sdl_ui_status_mutex;
static char              sdl_ui_status_text[512] = { 0 };

void
sdl_ui_init(void)
{
    if (sdl_ui_ctx != nullptr)
        return;

    sdl_ui_ctx = sdl_imgui_create();
    if (sdl_ui_ctx == nullptr)
        return;

    sdl_ui_request_redraw();
}

void
sdl_ui_deinit(void)
{
    sdl_imgui_destroy(sdl_ui_ctx);
    sdl_ui_ctx         = nullptr;
    sdl_ui_bar_pressed = false;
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
    switch (SDLCompat_GetEventType(event)) {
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

    sdl_imgui_process_event(sdl_ui_ctx, event);
    sdl_ui_request_redraw();
    return 1;
}

static void
sdl_ui_draw_status_bar(void)
{
    const float bar_h = (float) sdl_ui_status_bar_height();
    if (bar_h <= 0.0f)
        return;

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 pos(0.0f, display.y - bar_h);

    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(ImVec2(display.x, bar_h));
    ImGui::Begin("##sdl_ui_status_bar", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                 | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing
                 | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus
                 | ImGuiWindowFlags_NoInputs);

    /* The same line the window title shows without the UI, as is. */
    char line[sizeof(sdl_ui_status_text)];
    {
        std::lock_guard<std::mutex> lock(sdl_ui_status_mutex);
        std::memcpy(line, sdl_ui_status_text, sizeof(line));
    }

    ImDrawList  *draw   = ImGui::GetWindowDrawList();
    const ImU32  text   = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32  border = ImGui::GetColorU32(ImGuiCol_Border);
    const float  text_y = pos.y + (bar_h - ImGui::GetFontSize()) * 0.5f;

    draw->AddLine(pos, ImVec2(display.x, pos.y), border);
    draw->PushClipRect(pos, ImVec2(display.x - SDL_UI_STATUS_PAD_X, display.y), true);
    draw->AddText(ImVec2(SDL_UI_STATUS_PAD_X, text_y), text, line);
    draw->PopClipRect();

    ImGui::End();
}

void
sdl_ui_present(void)
{
    sdl_ui_redraw_pending = false;
    sdl_ui_last_present   = (Uint32) SDL_GetTicks();

    if (sdl_ui_ctx == nullptr)
        return;

    /* Nothing to draw in fullscreen for now. */
    if (sdl_ui_status_bar_height() == 0)
        return;

    if (!sdl_imgui_begin_frame(sdl_ui_ctx))
        return;
    sdl_ui_draw_status_bar();
    sdl_imgui_end_frame(sdl_ui_ctx);
}

void
sdl_ui_set_status_text(const char *text)
{
    {
        std::lock_guard<std::mutex> lock(sdl_ui_status_mutex);
        std::snprintf(sdl_ui_status_text, sizeof(sdl_ui_status_text), "%s", text);
    }
    sdl_ui_request_redraw();
}

void
sdl_ui_request_redraw(void)
{
    sdl_ui_redraw_pending = true;
}

int
sdl_ui_redraw_due(void)
{
    if (!sdl_ui_redraw_pending)
        return 0;

    if ((Uint32) ((Uint32) SDL_GetTicks() - sdl_ui_last_present) < SDL_UI_REDRAW_INTERVAL)
        return 0;

    sdl_ui_redraw_pending = false;
    return 1;
}
