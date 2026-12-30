/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Modal windows of the SDL frontend's ImGui UI.
 *
 *          Any thread can ask for a modal; it joins a queue and its thread
 *          blocks until it is answered. The event thread shows the modals one
 *          at a time. When it asks for one itself, it runs passes of the
 *          event loop until that one is answered.
 *
 *          The machine is paused with RUN_PAUSE_DIALOG while the queue isn't
 *          empty. That never waits for the CPU thread, so it is safe from
 *          any thread, the CPU thread included.
 *
 *          A modal the UI turns out not to be able to show is handed back,
 *          and its thread shows a native one instead.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include "sdl_compat.h"

#include "imgui.h"
#include "imgui_internal.h"

/* SDL header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/ui.h>

#include "sdl_ui.h"
#include "sdl_ui_modal.h"
#include "osd_explorer.hpp"

/* A macro of windows.h, which the explorer includes. */
#undef MessageBox

extern "C" {
extern SDL_ThreadID eventthread;
extern SDL_Mutex   *mousemutex;
extern int          mouse_capture;
extern int          exit_event;
}

/* How long the event thread may take to show a modal that is next in line,
   in ms. It may be waiting for the very thread that asked, as when it parks
   the CPU thread to change a disk; then only a native box gets them out. */
#define SDL_UI_MODAL_TIMEOUT 2000

/* An open modal that has not been drawn for this many passes of the event
   loop, as well as for the time above, can't be drawn. */
#define SDL_UI_MODAL_MAX_PASSES 200

namespace {

enum class ModalState {
    Waiting,
    Answered,
    HandedBack /* can't be shown here */
};

/* A modal window. One is drawn on the event thread only, by draw(). */
struct Modal {
    virtual ~Modal() = default;

    /* Fill the popup. Returns true once the modal is answered, with the
       answer in result. */
    virtual bool draw() = 0;

    /* Does it have a size of its own that the user can change, and not just
       that of its contents? */
    virtual bool resizable() const { return false; }

    /* Can the current font show it? */
    virtual bool drawable() const { return true; }

    std::string title;
    int         result = 0; /* the safe answer until there is another */

    /* Guarded by modal_mutex. */
    ModalState state = ModalState::Waiting;
    bool       shown = false;

    /* Event thread only. */
    unsigned id      = 0;
    bool     checked = false;
};

struct MessageBox final : Modal {
    bool draw() override;
    bool drawable() const override;

    int         flags = 0;
    std::string message;
};

struct PathPicker final : Modal {
    bool draw() override;
    bool resizable() const override { return true; }

    OsdExplorer explorer;
    std::string path;
};

std::mutex                         modal_mutex;
std::condition_variable            modal_cond;
std::deque<std::shared_ptr<Modal>> modal_queue;
bool                               modal_enabled = false;
bool                               modal_closed  = false;

/* Event thread only. */
std::shared_ptr<Modal> modal_current;
bool                   modal_restore_capture = false;
unsigned               modal_last_id         = 0;
Uint32                 modal_last_draw       = 0;
int                    modal_undrawn_passes  = 0;

/* Keys and mouse buttons pressed while a modal was open. Their release and
   repeats are the modal's too, even once it has closed. */
bool   modal_keys[512];
Uint32 modal_buttons = 0;

/* Take a modal off the queue and wake up its thread. Called with modal_mutex
   held, so that pausing and resuming happen in the queue's order. */
void
modal_finish_locked(const std::shared_ptr<Modal> &modal, ModalState state)
{
    auto it = std::find(modal_queue.begin(), modal_queue.end(), modal);
    if (it == modal_queue.end())
        return;

    modal_queue.erase(it);
    modal->state = state;
    /* Quitting, the machine must not get going again. */
    if (modal_queue.empty() && !modal_closed)
        runctl_resume(RUN_PAUSE_DIALOG);
    modal_cond.notify_all();
}

void
modal_finish(const std::shared_ptr<Modal> &modal, ModalState state)
{
    std::lock_guard<std::mutex> lock(modal_mutex);
    modal_finish_locked(modal, state);
}

/* Wait on the event thread: keep the event loop going. */
void
modal_wait_here(const std::shared_ptr<Modal> &modal)
{
    /* This may be in the middle of an OSD frame. */
    ImGuiContext *prev = ImGui::GetCurrentContext();

    for (;;) {
        sdl_modal_loop_pass();

        std::lock_guard<std::mutex> lock(modal_mutex);
        if (exit_event)
            modal_finish_locked(modal, ModalState::Answered);
        if (modal->state != ModalState::Waiting)
            break;
    }

    sdl_ui_modal_update();
    ImGui::SetCurrentContext(prev);
}

/* Wait on any other thread. */
void
modal_wait(const std::shared_ptr<Modal> &modal)
{
    std::unique_lock<std::mutex> lock(modal_mutex);
    int                          waited = 0;

    while (modal->state == ModalState::Waiting) {
        const int step = 100;
        if (modal_cond.wait_for(lock, std::chrono::milliseconds(step)) != std::cv_status::timeout)
            continue;

        /* Only the time spent first in line counts. */
        if (modal->shown || modal_queue.front() != modal)
            waited = 0;
        else if ((waited += step) >= SDL_UI_MODAL_TIMEOUT)
            modal_finish_locked(modal, ModalState::HandedBack);
    }
}

/* Show a modal and wait for it. Returns false when it can't be shown. */
bool
modal_run(const std::shared_ptr<Modal> &modal)
{
    const bool here = SDL_GetCurrentThreadID() == eventthread;

    {
        std::lock_guard<std::mutex> lock(modal_mutex);

        if (modal_closed && !here) {
            /* A native box would only hold up quitting. */
            fprintf(stderr, "Quitting, not shown: %s\n", modal->title.c_str());
            return true;
        }
        if (modal_closed || !modal_enabled || (here && sdl_ui_in_frame()))
            return false;
        if (here && exit_event)
            return true;

        modal_queue.push_back(modal);
        if (modal_queue.size() == 1)
            runctl_pause(RUN_PAUSE_DIALOG);
    }

    if (here)
        modal_wait_here(modal);
    else
        modal_wait(modal);

    return modal->state == ModalState::Answered;
}

/* Does the font have all of the text's characters? */
bool
modal_font_has(const std::string &text)
{
    ImFont     *font = ImGui::GetFont();
    const char *p    = text.c_str();
    const char *end  = p + text.size();

    while (p < end) {
        unsigned int c = 0;
        p += std::max(ImTextCharFromUtf8(&c, p, end), 1);
        if ((c < 0x20) || (c == 0x7f))
            continue;
        if ((c > IM_UNICODE_CODEPOINT_MAX) || !font->IsGlyphInFont((ImWchar) c))
            return false;
    }

    return true;
}

bool
MessageBox::drawable() const
{
    return modal_font_has(title) && modal_font_has(message);
}

/* A filled circle, or a triangle for a warning, with a sign in it. */
void
msgbox_draw_icon(int flags, float size)
{
    ImDrawList  *draw = ImGui::GetWindowDrawList();
    const ImVec2 p    = ImGui::GetCursorScreenPos();
    const ImVec2 mid(p.x + size * 0.5f, p.y + size * 0.5f);
    const char  *sign = "i";
    ImU32        back = IM_COL32(40, 110, 200, 255);
    ImU32        fore = IM_COL32_WHITE;
    float        drop = 0.0f;

    if (flags & MBX_ERROR) {
        sign = "x";
        back = IM_COL32(200, 45, 45, 255);
    } else if (flags & MBX_WARNING) {
        sign = "!";
        back = IM_COL32(240, 190, 30, 255);
        fore = IM_COL32_BLACK;
        drop = size * 0.1f;
    } else if (flags & MBX_QUESTION_YN)
        sign = "?";

    if (drop > 0.0f)
        draw->AddTriangleFilled(ImVec2(mid.x, p.y), ImVec2(p.x + size, p.y + size), ImVec2(p.x, p.y + size), back);
    else
        draw->AddCircleFilled(mid, size * 0.5f, back);

    const float  font_size = size * 0.65f;
    const ImVec2 text      = ImGui::GetFont()->CalcTextSizeA(font_size, FLT_MAX, 0.0f, sign);
    draw->AddText(ImGui::GetFont(), font_size, ImVec2(mid.x - text.x * 0.5f, mid.y - text.y * 0.5f + drop), fore, sign);
    ImGui::Dummy(ImVec2(size, size));
}

bool
MessageBox::draw()
{
    const ImGuiStyle &style   = ImGui::GetStyle();
    const ImVec2      display = ImGui::GetIO().DisplaySize;
    const float       em      = ImGui::GetFontSize();
    const bool        yesno   = !!(flags & MBX_QUESTION_YN);
    const float       icon    = em * 2.5f;
    const float       gap     = em;
    const float       button  = em * 6.0f;
    const float       buttons = yesno ? (button * 2.0f + style.ItemSpacing.x) : button;

    /* Wrap long text, and let it scroll if it is still too tall. */
    const float max_w  = std::max(std::min(display.x - em * 4.0f, em * 44.0f) - icon - gap, em * 8.0f);
    const float max_h  = std::max(display.y - em * 10.0f, em * 3.0f);
    ImVec2      text   = ImGui::CalcTextSize(message.c_str(), nullptr, false, max_w);
    const bool  scroll = text.y > max_h;
    if (scroll)
        text = ImGui::CalcTextSize(message.c_str(), nullptr, false, max_w - style.ScrollbarSize);

    /* Room for the title and the buttons too. */
    const float title_w = std::min(ImGui::CalcTextSize(title.c_str()).x, max_w);
    const float width   = std::max(icon + gap + (scroll ? max_w : ceilf(text.x)), std::max(title_w, buttons));

    msgbox_draw_icon(flags, icon);
    ImGui::SameLine(0.0f, gap);
    if (scroll) {
        ImGui::BeginChild("##text", ImVec2(max_w, max_h), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
        ImGui::PushTextWrapPos(max_w - style.ScrollbarSize);
        ImGui::TextUnformatted(message.c_str());
        ImGui::PopTextWrapPos();

        /* The buttons have the keyboard focus; these keys do nothing there. */
        const float line = ImGui::GetTextLineHeightWithSpacing() * 2.0f;
        const float page = max_h - line;
        float       by   = 0.0f;
        by += ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? line : 0.0f;
        by -= ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? line : 0.0f;
        by += ImGui::IsKeyPressed(ImGuiKey_PageDown) ? page : 0.0f;
        by -= ImGui::IsKeyPressed(ImGuiKey_PageUp) ? page : 0.0f;
        if (by != 0.0f)
            ImGui::SetScrollY(std::max(ImGui::GetScrollY() + by, 0.0f));
        ImGui::EndChild();
    } else {
        ImGui::BeginGroup();
        if (text.y < icon)
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + floorf((icon - text.y) * 0.5f));
        /* A little more than measured, so rounding can't wrap it again. */
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ceilf(text.x) + 1.0f);
        ImGui::TextUnformatted(message.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
    }

    ImGui::Dummy(ImVec2(width, em * 0.5f));

    /* The buttons sit at the right; the default one gets the focus, and so
       Enter. */
    bool done = false;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + width - buttons);
    if (yesno) {
        if (ImGui::Button("Yes", ImVec2(button, 0.0f))) {
            result = 1;
            done   = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("No", ImVec2(button, 0.0f))) {
            result = 0;
            done   = true;
        }
    } else if (ImGui::Button("OK", ImVec2(button, 0.0f))) {
        result = 1;
        done   = true;
    }
    ImGui::SetItemDefaultFocus();

    /* Esc always gives the default answer; Enter does if a click took the
       focus off the buttons. */
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    if (!done && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (enter && !ImGui::IsAnyItemFocused()))) {
        result = yesno ? 0 : 1;
        done   = true;
    }

    return done;
}

bool
PathPicker::draw()
{
    const OsdExplorerResult picked = explorer.DrawContents();

    if (picked.type == OsdExplorerResultType::Accepted) {
        path   = picked.path;
        result = 1;
        return true;
    }

    return (picked.type == OsdExplorerResultType::Cancelled) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}

} // namespace

bool
sdl_ui_modal_pick_path(const OsdExplorerConfig &config, std::string *path)
{
    auto picker   = std::make_shared<PathPicker>();
    picker->title = config.title;
    picker->explorer.Open(config);

    if (!modal_run(picker) || !picker->result)
        return false;

    *path = picker->path;
    return true;
}

int
sdl_ui_modal_msgbox(int flags, const char *header, const char *message, int *result)
{
    /* After a fatal error nothing can be relied on: the caller may hold any
       lock, and it exits the process from its own thread right after. */
    if (flags & MBX_FATAL)
        return 0;

    auto box     = std::make_shared<MessageBox>();
    box->flags   = flags;
    box->title   = (header != nullptr) ? header : "";
    box->message = (message != nullptr) ? message : "";

    if (!modal_run(box))
        return 0;

    *result = box->result;
    return 1;
}

void
sdl_ui_modal_enable(void)
{
    std::lock_guard<std::mutex> lock(modal_mutex);
    modal_enabled = true;
}

int
sdl_ui_modal_shutdown(void)
{
    std::lock_guard<std::mutex> lock(modal_mutex);
    int                         count = 0;

    modal_closed = true;
    while (!modal_queue.empty()) {
        modal_finish_locked(modal_queue.front(), ModalState::Answered);
        count++;
    }

    return count;
}

void
sdl_ui_modal_update(void)
{
    const bool was_open = modal_current != nullptr;
    bool       changed  = false;

    {
        std::lock_guard<std::mutex> lock(modal_mutex);

        /* Recreating the renderer failed, or drawing on it does. */
        const bool stuck = was_open && (++modal_undrawn_passes > SDL_UI_MODAL_MAX_PASSES)
            && ((Uint32) ((Uint32) SDL_GetTicks() - modal_last_draw) > SDL_UI_MODAL_TIMEOUT);
        if (!sdl_ui_ready() || stuck) {
            modal_enabled = sdl_ui_ready();
            while (!modal_queue.empty())
                modal_finish_locked(modal_queue.front(), ModalState::HandedBack);
        }

        if (modal_current && (modal_current->state != ModalState::Waiting)) {
            modal_current.reset();
            changed = true;
        }
        if (!modal_current && !modal_queue.empty()) {
            modal_current        = modal_queue.front();
            modal_current->shown = true;
            modal_current->id    = ++modal_last_id;
            modal_last_draw      = (Uint32) SDL_GetTicks();
            modal_undrawn_passes = 0;
            changed              = true;
        }
    }

    if (changed) {
        sdl_ui_reset_input();
        sdl_ui_request_redraw();
    }

    if (modal_current) {
        if (!was_open) {
            keyboard_all_up();
            SDL_LockMutex(mousemutex);
            mouse_set_buttons_ex(0);
            SDL_UnlockMutex(mousemutex);
        }
        /* Going fullscreen captures the mouse again. */
        if (mouse_capture) {
            modal_restore_capture = true;
            plat_mouse_capture(0);
        }
    } else if (modal_restore_capture) {
        modal_restore_capture = false;
        plat_mouse_capture(1);
    }
}

int
sdl_ui_modal_active(void)
{
    return modal_current != nullptr;
}

int
sdl_ui_modal_handle_event(const SDL_Event *event)
{
    const bool active = modal_current != nullptr;

    switch (SDLCompat_GetEventType(event)) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            {
                const unsigned scancode = (unsigned) SDLCompat_GetKeyScancode(event);
                const bool     down     = SDLCompat_IsKeyDown(event);

                if (scancode >= SDL_arraysize(modal_keys))
                    return active;

                /* A key held since before the modal opened mustn't answer
                   it; ImGui does its own repeating. */
                if (down && event->key.repeat)
                    return active || modal_keys[scancode];

                const bool ours      = active || (!down && modal_keys[scancode]);
                modal_keys[scancode] = active && down;
                if (ours)
                    sdl_ui_feed_event(event);
                return ours;
            }

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            {
                const Uint32 mask = 1u << (event->button.button & 31);
                const bool   down = SDLCompat_IsButtonDown(event);
                const bool   ours = active || (!down && (modal_buttons & mask));

                if (active && down)
                    modal_buttons |= mask;
                else
                    modal_buttons &= ~mask;
                if (ours)
                    sdl_ui_feed_event(event);
                return ours;
            }

        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_WHEEL:
        case SDL_EVENT_TEXT_INPUT:
        case SDL_EVENT_TEXT_EDITING:
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_MOTION:
            if (active)
                sdl_ui_feed_event(event);
            return active;

        default:
            return 0;
    }
}

void
sdl_ui_modal_draw(void)
{
    /* Answering one keeps it around until the next update. */
    const std::shared_ptr<Modal> modal = modal_current;
    if (!modal)
        return;

    modal_last_draw      = (Uint32) SDL_GetTicks();
    modal_undrawn_passes = 0;

    {
        std::lock_guard<std::mutex> lock(modal_mutex);
        if (modal->state != ModalState::Waiting)
            return;
    }

    if (!modal->checked) {
        modal->checked = true;
        if (!modal->drawable()) {
            modal_finish(modal, ModalState::HandedBack);
            return;
        }
    }

    /* The context, and the popup with it, may be a new one after a resize. */
    const std::string name = modal->title + "###sdl_ui_modal" + std::to_string(modal->id);
    if (!ImGui::IsPopupOpen(name.c_str()))
        ImGui::OpenPopup(name.c_str());

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const bool   resizable = modal->resizable();
    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), resizable ? ImGuiCond_Appearing : ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    if (resizable) {
        const float em = ImGui::GetFontSize();
        ImGui::SetNextWindowSize(ImVec2(std::min(em * 44.0f, display.x * 0.95f), std::min(em * 30.0f, display.y * 0.95f)),
                                 ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(em * 20.0f, display.x), std::min(em * 14.0f, display.y)), display);
    }

    bool done = false;
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.0f, 0.0f, 0.0f, 0.55f));
    if (ImGui::BeginPopupModal(name.c_str(), nullptr,
                               (resizable ? ImGuiWindowFlags_NoCollapse
                                          : (ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove))
                               | ImGuiWindowFlags_NoSavedSettings)) {
        done = modal->draw();
        if (done)
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor();

    if (done)
        modal_finish(modal, ModalState::Answered);
}
