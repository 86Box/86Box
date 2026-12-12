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
#include <mutex>
#include <string>
#include <vector>
#include "sdl_compat.h"

#include "imgui.h"
#include "imgui_internal.h"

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

/* The message texts, set from any thread, drawn on the event thread. */
static std::mutex        sdl_ui_text_mutex;
static std::string       sdl_ui_texts[SDL_UI_TEXT_COUNT];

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
        const monitor_t *mon    = video_primary_monitor;
        const int        frames = (mon != nullptr) ? mon->mon_actualrenderedframes.load() : 0;
        if ((mon == nullptr) || mon->mon_hide_refresh_rate)
            hz[0] = '\0';
        else if (mon->mon_dpms)
            std::snprintf(hz, sizeof(hz), "Monitor in sleep mode");
        else if (frames == 0) /* no frames, like before the BIOS sets the video up */
            std::snprintf(hz, sizeof(hz), "No signal");
        else
            std::snprintf(hz, sizeof(hz), "%d Hz%s", frames, mon->mon_interlace ? "i" : "");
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

/* The bar is one line of ImGui items. The window's padding centers the line,
   as tall as an icon, in the bar; the frame padding makes text, after
   AlignTextToFramePadding(), sit on it like the icons. */

/* An icon as an item of its own, under id, so it can be hovered and clicked
   once the bar takes input. Returns true when it was clicked. */
static bool
sdl_ui_icon_item(const char *id, const sdl_sbar_look_t &look)
{
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(SDL_UI_ICON_SIZE, SDL_UI_ICON_SIZE));
    sdl_ui_draw_icon(ImGui::GetWindowDrawList(), look, ImGui::GetItemRectMin(), SDL_UI_ICON_SIZE);
    return clicked;
}

/* A row of icons under id, the item spacing apart. */
static void
sdl_ui_icon_row(const char *id, const sdl_sbar_look_t *looks, int count)
{
    ImGui::PushID(id);
    for (int i = 0; i < count; i++) {
        if (i > 0)
            ImGui::SameLine();
        ImGui::PushID(i);
        (void) sdl_ui_icon_item("##icon", looks[i]);
        ImGui::PopID();
    }
    ImGui::PopID();
}

/* Thickness of ImGui's own separator. */
static float
sdl_ui_separator_size(void)
{
    return ImMax(ImGui::GetStyle().SeparatorSize, 1.0f);
}

/* ImGui's own vertical separator, as in a menu bar: on the same line as
   what came before, as tall as the line. */
static void
sdl_ui_separator(void)
{
    ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical, sdl_ui_separator_size());
}

/* The message as Qt shows it: the MT-32 LCD over everything, else the
   debug text, like the POST code, and the status text side by side. */
static std::string
sdl_ui_message(void)
{
    std::lock_guard<std::mutex> lock(sdl_ui_text_mutex);
    const std::string &lcd    = sdl_ui_texts[SDL_UI_TEXT_MT32LCD];
    const std::string &bugui  = sdl_ui_texts[SDL_UI_TEXT_BUGUI];
    const std::string &status = sdl_ui_texts[SDL_UI_TEXT_STATUS];

    if (!lcd.empty())
        return lcd;
    if (bugui.empty())
        return status;
    if (status.empty())
        return bugui;
    return bugui + "    " + status;
}

/* Width of a row of count icons. */
static float
sdl_ui_icons_width(int count)
{
    return (count > 0) ? (count * SDL_UI_ICON_SIZE + (count - 1) * SDL_UI_ICON_GAP) : 0.0f;
}

static void
sdl_ui_draw_status_bar(void)
{
    const float bar_h = (float) sdl_ui_status_bar_height();
    if (bar_h <= 0.0f)
        return;

    const ImGuiIO &io      = ImGui::GetIO();
    const ImVec2   display = io.DisplaySize;
    const ImVec2   pos(0.0f, display.y - bar_h);
    const float    pad     = SDL_UI_STATUS_PAD_X;

    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(ImVec2(display.x, bar_h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, floorf((bar_h - SDL_UI_ICON_SIZE) * 0.5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##sdl_ui_status_bar", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                 | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing
                 | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus
                 | ImGuiWindowFlags_NoInputs);
    ImGui::PopStyleVar(3);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(SDL_UI_ICON_GAP, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(ImGui::GetStyle().FramePadding.x,
                               floorf((SDL_UI_ICON_SIZE - ImGui::GetFontSize()) * 0.5f)));

    ImGui::GetWindowDrawList()->AddLine(pos, ImVec2(display.x, pos.y), ImGui::GetColorU32(ImGuiCol_Border));

    /* The bitmaps closest to the icons' size in output pixels; the
       disabled look is made against the bar's own color. */
    const float scale    = (io.DisplayFramebufferScale.y > 0.0f) ? io.DisplayFramebufferScale.y : 1.0f;
    const bool  icons_ok = sdl_icons_load((int) (SDL_UI_ICON_SIZE * scale + 0.5f),
                                          ImGui::GetColorU32(ImGuiCol_WindowBg));

    std::vector<sdl_sbar_look_t> devs(icons_ok ? sdl_sbar_count() : 0);
    const int                    ndevs = (int) devs.size();
    for (int i = 0; i < ndevs; i++)
        sdl_sbar_get_look(i, &devs[i]);

    int             leds[SDL_SBAR_MAX_LEDS];
    sdl_sbar_look_t led_looks[SDL_SBAR_MAX_LEDS];
    const int       nleds = icons_ok ? sdl_sbar_get_leds(leds) : 0;
    for (int i = 0; i < nleds; i++)
        led_looks[i] = { leds[i], 0, 0 };

    /* The event thread writes it too, but not while this draws. */
    const char *hz = sdl_ui_hz_text;
    char        speed[16] = { 0 };
    if (sdl_ui_speed.load() >= 0)
        std::snprintf(speed, sizeof(speed), "%d%%", sdl_ui_speed.load());

    /* What fits, worked out first: ImGui lays a line out as it goes. At the
       left the device icons and a separator; at the right, from the edge in,
       the lock lights, the refresh rate and the speed, each with a separator
       in front of it, left out with all further in once they no longer fit.
       The message gets what is left. */
    enum { SEG_LEDS, SEG_HZ, SEG_SPEED, SEG_COUNT };

    const float sep    = sdl_ui_separator_size();
    const float avail  = ImGui::GetContentRegionAvail().x;
    const float left_w = (ndevs > 0) ? (sdl_ui_icons_width(ndevs) + pad + sep + pad) : 0.0f;

    const bool  present[SEG_COUNT] = { nleds > 0, hz[0] != '\0', speed[0] != '\0' };
    const float width[SEG_COUNT]   = { sdl_ui_icons_width(nleds), ImGui::CalcTextSize(hz).x,
                                       ImGui::CalcTextSize(speed).x };
    bool        shown[SEG_COUNT]   = { false, false, false };
    float       right_w            = 0.0f;
    for (int k = 0; k < SEG_COUNT; k++) {
        if (!present[k])
            continue;
        const float w = sep + pad + width[k] + ((right_w > 0.0f) ? pad : 0.0f);
        if (left_w + right_w + w > avail)
            break;
        shown[k] = true;
        right_w += w;
    }
    const float message_w = avail - left_w - right_w - ((right_w > 0.0f) ? pad : 0.0f);

    /* Text on the line sits like the icons. */
    ImGui::AlignTextToFramePadding();

    if (ndevs > 0) {
        sdl_ui_icon_row("dev", devs.data(), ndevs);
        ImGui::SameLine(0.0f, pad);
        sdl_ui_separator();
    }

    /* Hovered, the whole message shows as a tooltip once the bar takes
       input, if it had to be cut off. */
    const std::string message = sdl_ui_message();
    if (!message.empty() && (message_w >= 1.0f)) {
        if (ndevs > 0)
            ImGui::SameLine(0.0f, pad);
        ImGui::TextAligned(0.0f, message_w, "%s", message.c_str());
    }

    bool first = true;
    for (int k = SEG_COUNT - 1; k >= 0; k--) {
        if (!shown[k])
            continue;

        if (first)
            ImGui::SameLine(ImGui::GetWindowWidth() - pad - right_w);
        else
            ImGui::SameLine(0.0f, pad);
        first = false;
        sdl_ui_separator();
        ImGui::SameLine(0.0f, pad);
        if (k == SEG_LEDS)
            sdl_ui_icon_row("led", led_looks, nleds);
        else
            ImGui::TextUnformatted((k == SEG_HZ) ? hz : speed);
    }

    ImGui::PopStyleVar(2);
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
sdl_ui_set_text(sdl_ui_text_t which, const char *str)
{
    if ((which < 0) || (which >= SDL_UI_TEXT_COUNT))
        return;

    {
        std::lock_guard<std::mutex> lock(sdl_ui_text_mutex);
        const char *s = (str != nullptr) ? str : "";
        if (sdl_ui_texts[which] == s)
            return;
        sdl_ui_texts[which] = s;
    }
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
