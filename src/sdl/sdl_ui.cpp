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
#include <86box/config.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/plat.h>
#include <86box/video.h>

#include "sdl_imgui.h"
#include "sdl_render.h"
#include "sdl_ui.h"
#include "sdl_ui_menu.h"
#include "sdl_ui_modal.h"
#include "sdl_ui_sbar.h"

extern "C" {
extern SDL_Window *sdl_win;
extern SDL_Mutex  *mousemutex;
extern int         mouse_capture;
}

/* Bar heights, in window coordinates. The UI uses ImGui's default style and
   font. */
#define SDL_UI_MENU_BAR_H   22
#define SDL_UI_STATUS_BAR_H 24

/* At most one extra present per this many milliseconds. */
#define SDL_UI_REDRAW_INTERVAL 16

static ImGuiContext     *sdl_ui_ctx            = nullptr;
static bool              sdl_ui_fullscreen     = false;
static bool              sdl_ui_bar_pressed    = false;
static bool              sdl_ui_bar_hovered    = false;
static bool              sdl_ui_menu_opened    = false; /* as of the last frame */
static bool              sdl_ui_menu_keys[512];         /* pressed while a menu was open */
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
    /* sdl_ui_bar_pressed stays: the release is still not for the guest. */
    sdl_ui_bar_hovered = false;
    sdl_ui_menu_opened = false;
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
    sdl_ui_fullscreen     = !!fullscreen;
    fullscreen_ui_visible = 0;
    sdl_ui_request_redraw();
}

void
sdl_ui_toggle_fullscreen_ui(void)
{
    if (!sdl_ui_fullscreen)
        return;

    sdl_ui_close_menus();
    fullscreen_ui_visible = !fullscreen_ui_visible;
    plat_mouse_capture(!fullscreen_ui_visible);
    if (fullscreen_ui_visible) {
        /* The guest won't see its buttons being released. */
        SDL_LockMutex(mousemutex);
        mouse_set_buttons_ex(0);
        SDL_UnlockMutex(mousemutex);
    }
    sdl_ui_request_redraw();
}

int
sdl_ui_menu_bar_height(void)
{
    if (sdl_ui_fullscreen && !fullscreen_ui_visible)
        return 0;

    return SDL_UI_MENU_BAR_H;
}

int
sdl_ui_status_bar_height(void)
{
    if ((sdl_ui_fullscreen && !fullscreen_ui_visible) || hide_status_bar)
        return 0;

    return SDL_UI_STATUS_BAR_H;
}

void
sdl_ui_toggle_status_bar(void)
{
    const int before = sdl_ui_status_bar_height();

    hide_status_bar = !hide_status_bar;
    sdl_adjust_window_height(sdl_ui_status_bar_height() - before);
    sdl_ui_request_redraw();
    config_save();
}

void
sdl_ui_close_menus(void)
{
    if (!sdl_ui_menu_opened)
        return;

    sdl_ui_menu_opened = false;
    sdl_ui_menu_cancel();
    sdl_ui_reset_input();
    sdl_ui_request_redraw();
}

int
sdl_ui_menu_is_open(void)
{
    return sdl_ui_menu_opened;
}

/* Is the point, in window coordinates, on one of the bars? */
static bool
sdl_ui_on_bar(float y)
{
    int win_w = 0;
    int win_h = 0;

    SDL_GetWindowSize(sdl_win, &win_w, &win_h);
    return (y < (float) sdl_ui_menu_bar_height()) || (y >= (float) (win_h - sdl_ui_status_bar_height()));
}

/* The repeats and the release of a key pressed in a menu are the menu's even
   once it has closed, whoever has the keyboard now. */
static bool
sdl_ui_handle_held_key(const SDL_Event *event)
{
    const unsigned scancode = (unsigned) SDLCompat_GetKeyScancode(event);

    if ((scancode >= SDL_arraysize(sdl_ui_menu_keys)) || !sdl_ui_menu_keys[scancode])
        return false;
    if (SDLCompat_IsKeyDown(event) && event->key.repeat)
        return true;

    /* Pressed anew, its release must have been missed. */
    sdl_ui_menu_keys[scancode] = false;
    if (SDLCompat_IsKeyDown(event))
        return false;

    sdl_ui_feed_event(event);
    return true;
}

/* Keys go to an open menu. The guest gets the release of those it had seen
   pressed. */
static int
sdl_ui_handle_key(const SDL_Event *event)
{
    const unsigned scancode = (unsigned) SDLCompat_GetKeyScancode(event);

    if (scancode >= SDL_arraysize(sdl_ui_menu_keys))
        return sdl_ui_menu_opened;

    const bool down = SDLCompat_IsKeyDown(event);

    if (down && event->key.repeat)
        return sdl_ui_menu_opened;

    sdl_ui_menu_keys[scancode] = sdl_ui_menu_opened && down;
    if (sdl_ui_menu_opened)
        sdl_ui_feed_event(event);

    return down && sdl_ui_menu_opened;
}

int
sdl_ui_handle_event(const SDL_Event *event, int osd_open)
{
    const Uint32 type = SDLCompat_GetEventType(event);

    if (sdl_ui_modal_handle_event(event)) {
        /* It has the same context, so the release was seen there. */
        if ((type == SDL_EVENT_KEY_UP) && ((unsigned) SDLCompat_GetKeyScancode(event) < SDL_arraysize(sdl_ui_menu_keys)))
            sdl_ui_menu_keys[(unsigned) SDLCompat_GetKeyScancode(event)] = false;
        sdl_ui_bar_pressed = false;
        return 1;
    }

    if (((type == SDL_EVENT_KEY_DOWN) || (type == SDL_EVENT_KEY_UP)) && sdl_ui_handle_held_key(event))
        return 1;

    switch (type) {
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

        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_WHEEL:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
        case SDL_EVENT_TEXT_INPUT:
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

    switch (type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            return sdl_ui_handle_key(event);

        case SDL_EVENT_MOUSE_WHEEL:
        case SDL_EVENT_TEXT_INPUT:
            if (sdl_ui_menu_opened)
                sdl_ui_feed_event(event);
            return sdl_ui_menu_opened;

        case SDL_EVENT_MOUSE_MOTION:
            {
                /* The UI has to see the mouse leave its bars too. */
                const bool over = sdl_ui_menu_opened || sdl_ui_bar_pressed || sdl_ui_on_bar((float) event->motion.y);
                if (over || sdl_ui_bar_hovered)
                    sdl_ui_feed_event(event);
                sdl_ui_bar_hovered = over;
                return over;
            }

        default:
            break;
    }

    /* Clicks on the bars never capture the mouse or reach the guest, and
       neither does one that closes a menu. A button pressed there keeps its
       release, wherever that happens. */
    const bool ours = sdl_ui_menu_opened || sdl_ui_on_bar((float) event->button.y);
    if (SDLCompat_IsButtonDown(event)) {
        if (!ours)
            return 0;
        sdl_ui_bar_pressed = true;
    } else {
        if (!sdl_ui_bar_pressed && !ours)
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

    /* No bars in fullscreen unless asked for. */
    if ((sdl_ui_menu_bar_height() == 0) && (sdl_ui_status_bar_height() == 0) && !sdl_ui_modal_active()) {
        sdl_ui_close_menus();
        return;
    }

    if (!sdl_imgui_begin_frame(sdl_ui_ctx))
        return;
    sdl_ui_drawing = true;
    const bool opened = sdl_ui_menu_draw() && !sdl_ui_modal_active();
    if (opened && !sdl_ui_menu_opened) {
        /* The guest won't see its keys being released. */
        keyboard_all_up();
    } else if (!opened && sdl_ui_menu_opened) {
        /* What waited for the menu to close is done with the next frame. */
        sdl_ui_request_redraw();
    }
    sdl_ui_menu_opened = opened;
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

    /* A menu or a modal window is redrawn all the time, like the OSD. */
    if (!sdl_ui_redraw_pending && !sdl_ui_modal_active() && !sdl_ui_menu_opened)
        return 0;

    if ((Uint32) ((Uint32) SDL_GetTicks() - sdl_ui_last_present) < SDL_UI_REDRAW_INTERVAL)
        return 0;

    sdl_ui_redraw_pending = false;
    return 1;
}
