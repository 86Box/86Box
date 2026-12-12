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
 *          draws a status bar below the emulator image with the devices'
 *          icons at its left, like the Qt frontend's, and the keyboard's
 *          emulation speed, the guest's refresh rate and the keyboard's lock
 *          lights at its right. The bar takes no input.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "sdl_compat.h"

#include "imgui.h"

/* SDL header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/video.h>

#include "sdl_icons.h"
#include "sdl_imgui.h"
#include "sdl_sbar.h"
#include "sdl_ui.h"

extern "C" {
extern SDL_Window *sdl_win;
extern int         mouse_capture;
}

/* Bar height, in window coordinates. The UI uses ImGui's default style and
   font. */
#define SDL_UI_STATUS_BAR_H   24
#define SDL_UI_STATUS_PAD_X   8.0f
#define SDL_UI_ICON_SIZE      16.0f
#define SDL_UI_ICON_GAP       6.0f

/* At most one extra present per this many milliseconds. */
#define SDL_UI_REDRAW_INTERVAL 16

static ImGuiContext     *sdl_ui_ctx            = nullptr;
static bool              sdl_ui_fullscreen     = false;
static bool              sdl_ui_bar_pressed    = false;
static std::atomic<bool> sdl_ui_redraw_pending { false };
static Uint32            sdl_ui_last_present   = 0;

/* Set from the speed timer, drawn on the event thread; -1 until known. */
static std::atomic<int>  sdl_ui_speed { -1 };

/* Set from any thread; the icons are worked out and read on the event
   thread. */
static std::atomic<bool> sdl_ui_panes_dirty { true };
static std::atomic<bool> sdl_ui_poll_now { false };
static Uint32            sdl_ui_last_poll = 0;

/* The refresh rate is read once a second, like in Qt. */
#define SDL_UI_HZ_INTERVAL 1000
static Uint32            sdl_ui_last_hz   = 0;
static char              sdl_ui_hz_text[64] = { 0 };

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
    /* The icons live in the context's atlas. */
    sdl_icons_unload();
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

/* Bring the icons up to date: work them out again after a configuration
   change, and read their state when it was announced or on a timer. Asks
   for a redraw when they look different. Event thread only. */
static void
sdl_ui_poll_indicators(void)
{
    const Uint32 now = (Uint32) SDL_GetTicks();
    bool         changed = false;

    if (sdl_ui_ctx == nullptr)
        return;

    if (sdl_ui_panes_dirty.exchange(false)) {
        sdl_sbar_rebuild();
        sdl_ui_poll_now = true;
        changed         = true;
    }

    /* Hidden, the bar shows nothing; latched access waits for it. */
    if (sdl_ui_status_bar_height() == 0)
        return;

    if (sdl_ui_poll_now.exchange(false) || ((Uint32) (now - sdl_ui_last_poll) >= SDL_SBAR_POLL_INTERVAL)) {
        sdl_ui_last_poll = now;
        changed          = sdl_sbar_poll() || changed;
    }

    if ((Uint32) (now - sdl_ui_last_hz) >= SDL_UI_HZ_INTERVAL) {
        char hz[sizeof(sdl_ui_hz_text)];

        sdl_ui_last_hz = now;
        const monitor_t *mon = video_primary_monitor;
        if ((mon == nullptr) || mon->mon_hide_refresh_rate)
            hz[0] = '\0';
        else if (mon->mon_dpms)
            std::snprintf(hz, sizeof(hz), "Monitor in sleep mode");
        else
            std::snprintf(hz, sizeof(hz), "%d Hz%s", mon->mon_actualrenderedframes.load(),
                          mon->mon_interlace ? "i" : "");
        if (std::strcmp(hz, sdl_ui_hz_text) != 0) {
            std::memcpy(sdl_ui_hz_text, hz, sizeof(hz));
            changed = true;
        }
    }

    if (changed)
        sdl_ui_request_redraw();
}

/* Draw one icon with its badges into the square at p0, size wide. */
static void
sdl_ui_draw_icon(ImDrawList *draw, const sdl_sbar_look_t &look, ImVec2 p0, float size)
{
    const ImVec2 p1(p0.x + size, p0.y + size);
    const float  half = size * 0.5f;
    const ImVec2 mid(p0.x + half, p0.y + half);

    sdl_icons_draw(draw, (sdl_icon_t) look.icon, look.disabled ? SDL_ICON_DISABLED : SDL_ICON_NORMAL, p0, p1);

    if (look.badges & SDL_SBAR_BADGE_ACTIVE)
        sdl_icons_draw(draw, SDL_ICON_active, SDL_ICON_NORMAL, p0, p1);
    if (look.badges & SDL_SBAR_BADGE_RECORD)
        sdl_icons_draw(draw, SDL_ICON_record, SDL_ICON_NORMAL, mid, p1);
    if (look.badges & (SDL_SBAR_BADGE_PLAY | SDL_SBAR_BADGE_PAUSE))
        sdl_icons_draw(draw, (look.badges & SDL_SBAR_BADGE_PLAY) ? SDL_ICON_run : SDL_ICON_pause, SDL_ICON_NORMAL,
                       ImVec2(p0.x, mid.y), ImVec2(mid.x, p1.y));
    if (look.badges & SDL_SBAR_BADGE_WRITE_PROTECTED)
        sdl_icons_draw(draw, SDL_ICON_write_protected, SDL_ICON_NORMAL, p0, p1);
    if (look.badges & SDL_SBAR_BADGE_WRITE_ACTIVE)
        sdl_icons_draw(draw, SDL_ICON_write_active, SDL_ICON_NORMAL, p0, p1);
}

/* Width of a row of count icons. */
static float
sdl_ui_icons_width(int count)
{
    return (count > 0) ? (count * SDL_UI_ICON_SIZE + (count - 1) * SDL_UI_ICON_GAP) : 0.0f;
}

/* Draw the device icons from left on. Returns where they end. */
static float
sdl_ui_draw_icons(ImDrawList *draw, float scale, float left, float top, float bar_h)
{
    const int count = sdl_sbar_count();

    if (count == 0)
        return left;

    const float width = sdl_ui_icons_width(count);
    /* Each icon on whole output pixels, so the bitmaps are not resampled
       at a fractional scale. */
    const float x0 = floorf(left * scale) / scale;
    const float y  = floorf((top + (bar_h - SDL_UI_ICON_SIZE) * 0.5f) * scale) / scale;

    for (int i = 0; i < count; i++) {
        sdl_sbar_look_t look;
        const float     x = floorf((x0 + i * (SDL_UI_ICON_SIZE + SDL_UI_ICON_GAP)) * scale) / scale;

        sdl_sbar_get_look(i, &look);
        sdl_ui_draw_icon(draw, look, ImVec2(x, y), SDL_UI_ICON_SIZE);
    }

    return x0 + width;
}

/* Draw str ending at right if it does not go past left. Returns where the
   next item to its left ends. */
static float
sdl_ui_draw_text_right(ImDrawList *draw, const char *str, float right, float left, float y, ImU32 color)
{
    const float x = right - ImGui::CalcTextSize(str).x;

    if (x < left)
        return right;

    draw->AddText(ImVec2(x, y), color, str);
    return x - SDL_UI_STATUS_PAD_X;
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

    ImDrawList  *draw   = ImGui::GetWindowDrawList();
    const ImU32  text   = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32  border = ImGui::GetColorU32(ImGuiCol_Border);
    const float  text_y = pos.y + (bar_h - ImGui::GetFontSize()) * 0.5f;

    draw->AddLine(pos, ImVec2(display.x, pos.y), border);

    /* The bitmaps closest to the icons' size in output pixels; the
       disabled look is made against the bar's own color. */
    const ImGuiIO &io       = ImGui::GetIO();
    const float    scale    = (io.DisplayFramebufferScale.y > 0.0f) ? io.DisplayFramebufferScale.y : 1.0f;
    const bool     icons_ok = sdl_icons_load((int) (SDL_UI_ICON_SIZE * scale + 0.5f),
                                             ImGui::GetColorU32(ImGuiCol_WindowBg));

    float left = SDL_UI_STATUS_PAD_X;
    if (icons_ok)
        left = sdl_ui_draw_icons(draw, scale, left, pos.y, bar_h) + SDL_UI_STATUS_PAD_X;

    /* At the right, from the edge in: the lock lights, the refresh rate
       and, past a separator, the speed. Each is left out if it would run into what is left of
       it. */
    float right = display.x - SDL_UI_STATUS_PAD_X;

    int       leds[SDL_SBAR_MAX_LEDS];
    const int nleds = icons_ok ? sdl_sbar_get_leds(leds) : 0;
    if ((nleds > 0) && (right - sdl_ui_icons_width(nleds) >= left)) {
        const float x0 = floorf((right - sdl_ui_icons_width(nleds)) * scale) / scale;
        const float y  = floorf((pos.y + (bar_h - SDL_UI_ICON_SIZE) * 0.5f) * scale) / scale;
        for (int i = 0; i < nleds; i++) {
            const float x = floorf((x0 + i * (SDL_UI_ICON_SIZE + SDL_UI_ICON_GAP)) * scale) / scale;
            sdl_icons_draw(draw, (sdl_icon_t) leds[i], SDL_ICON_NORMAL, ImVec2(x, y),
                           ImVec2(x + SDL_UI_ICON_SIZE, y + SDL_UI_ICON_SIZE));
        }
        right = x0 - SDL_UI_STATUS_PAD_X;
    }

    /* The event thread writes it too, but not while this draws. */
    const float hz_right = right;
    if (sdl_ui_hz_text[0] != '\0')
        right = sdl_ui_draw_text_right(draw, sdl_ui_hz_text, right, left, text_y, text);

    const int speed = sdl_ui_speed.load();
    if (speed >= 0) {
        char line[16];
        std::snprintf(line, sizeof(line), "%d%%", speed);

        /* A separator between the two, if the refresh rate showed. */
        float       speed_right = right;
        const float sep_x       = floorf(right * scale) / scale + 0.5f / scale;
        if (right != hz_right)
            speed_right = right - SDL_UI_STATUS_PAD_X;
        const float before = speed_right;
        speed_right        = sdl_ui_draw_text_right(draw, line, speed_right, left, text_y, text);
        if ((speed_right != before) && (right != hz_right))
            draw->AddLine(ImVec2(sep_x, pos.y + 5.0f), ImVec2(sep_x, pos.y + bar_h - 4.0f), border);
    }

    ImGui::End();
}

void
sdl_ui_present(void)
{
    /* A guest frame shows the icons as they are now too. */
    sdl_ui_poll_indicators();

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
sdl_ui_set_speed(int percent)
{
    if (sdl_ui_speed.exchange(percent) != percent)
        sdl_ui_request_redraw();
}

void
sdl_ui_request_redraw(void)
{
    sdl_ui_redraw_pending = true;
}

void
sdl_ui_update_panes(void)
{
    sdl_ui_panes_dirty = true;
    sdl_ui_request_redraw();
}

void
sdl_ui_indicators_changed(void)
{
    sdl_ui_poll_now = true;
    sdl_ui_request_redraw();
}

int
sdl_ui_redraw_due(void)
{
    /* No guest frame may come to show new access. */
    sdl_ui_poll_indicators();

    if (!sdl_ui_redraw_pending)
        return 0;

    if ((Uint32) ((Uint32) SDL_GetTicks() - sdl_ui_last_present) < SDL_UI_REDRAW_INTERVAL)
        return 0;

    sdl_ui_redraw_pending = false;
    return 1;
}
