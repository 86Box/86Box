/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The menu bar of the SDL frontend.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <utility>

#include "sdl_compat.h"
#include "imgui.h"
#include "imgui_internal.h"

/* SDL header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/machine.h>
#include "cpu.h"
}
#include <86box/config.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/ui.h>
#include <86box/version.h>
#include <86box/video.h>

#include "sdl_cmd.h"
#include "sdl_hotkey.h"
#include "sdl_ui.h"
#include "sdl_ui_media.h"
#include "sdl_ui_menu.h"

extern "C" void sdl_open_osd(void);

static std::function<void()> menu_command;
static bool                  menu_cancelled = false;
static bool                  menu_was_open  = false;

void
sdl_ui_menu_defer(std::function<void()> command)
{
    menu_command = std::move(command);
}

void
sdl_ui_menu_run_command(void)
{
    if (!menu_command)
        return;

    /* It may run the event loop, for a modal. */
    const std::function<void()> command = std::move(menu_command);
    menu_command                        = nullptr;
    command();
    sdl_ui_request_redraw();
}

void
sdl_ui_menu_cancel(void)
{
    menu_cancelled = true;
}

/* An item that runs a command, with the hotkey that does the same. */
static void
menu_item(const char *label, const char *hotkey, std::function<void()> command, bool checked = false, bool enabled = true)
{
    if (ImGui::MenuItem(label, (hotkey != nullptr) ? sdl_hotkey_text(hotkey) : nullptr, checked, enabled))
        sdl_ui_menu_defer(std::move(command));
}

static void
menu_draw_action(void)
{
    run_status_t st;
    runctl_status(&st);

    menu_item("Keyboard requires capture", nullptr, [] {
        kbd_req_capture ^= 1;
        config_save();
    }, kbd_req_capture != 0);
    menu_item("Update mouse every CPU frame", nullptr, [] {
        force_constant_mouse ^= 1;
        mouse_update_sample_rate();
        config_save();
    }, force_constant_mouse > 0);

    ImGui::Separator();
    menu_item(dopause ? "Resume" : "Pause", "pause", [] { (void) sdl_cmd_toggle_pause(); }, false,
              runctl_can_toggle_pause(&st) != 0);
    menu_item("Fast forward", "fast_forward", [] { (void) sdl_cmd_toggle_fast_forward(); }, st.mode == RUN_MODE_FAST,
              runctl_can_toggle_fast_forward(&st) != 0);
    if (cpu_turbo_button_available())
        menu_item("Turbo", nullptr, [] { cpu_turbo_button_set(!cpu_turbo_button_get()); }, cpu_turbo_button_get() != 0);

    ImGui::Separator();
    menu_item("Hard reset", "hard_reset", [] { sdl_cmd_hard_reset(0); });
    if (machine_pc98_has_setup_menu(machine))
        menu_item("Hard reset into Setup (hold HELP)", nullptr, [] { sdl_cmd_hard_reset(1); });
    menu_item("Ctrl+Alt+Del", "send_ctrl_alt_del", pc_send_cad);
    menu_item("Ctrl+Alt+Esc", "send_ctrl_alt_esc", pc_send_cae);
    if (machine_has_bus(machine, MACHINE_PC98) > 0)
        menu_item("Send underscore", nullptr, pc_send_underscore);

    ImGui::Separator();
    const int power_button = machine_power_button_type();
    menu_item((power_button == POWER_BUTTON_CONVERTIBLE_SUSPEND) ? "Suspend" : "ACPI shutdown", nullptr, sdl_cmd_power_button,
              false, power_button >= 0);
    menu_item("Exit", "exit", sdl_cmd_ask_exit);
}

static void
menu_draw_view(void)
{
    static const char *const scales[] = { "0.5x", "1x", "1.5x", "2x", "3x", "4x", "5x", "6x", "7x", "8x" };

    menu_item("Fullscreen", "fullscreen", sdl_cmd_toggle_fullscreen, video_fullscreen != 0);
    if (video_fullscreen)
        menu_item("Hide UI", "toggle_ui_fullscreen", sdl_ui_toggle_fullscreen_ui);
    menu_item("Toggle on-screen display", "toggle_osd", sdl_open_osd);

    ImGui::Separator();
    menu_item("Hide status bar", nullptr, sdl_ui_toggle_status_bar, hide_status_bar != 0);

    ImGui::Separator();
    /* The window has a size of its own otherwise. */
    if (ImGui::BeginMenu("Window scale factor", vid_resize == 0)) {
        for (int i = 0; i < IM_ARRAYSIZE(scales); i++)
            menu_item(scales[i], nullptr, [i] { sdl_cmd_set_scale(i); }, scale == i);
        ImGui::EndMenu();
    }
#ifndef USE_SDL_SHADER_PIPELINE
    if (ImGui::BeginMenu("Filter method")) {
        menu_item("Nearest", nullptr, [] { sdl_cmd_set_filter_method(0); }, video_filter_method == 0);
        menu_item("Linear", nullptr, [] { sdl_cmd_set_filter_method(1); }, video_filter_method == 1);
        ImGui::EndMenu();
    }
#endif
    menu_item("Force 4:3 display ratio", nullptr, sdl_cmd_toggle_force_43, force_43 > 0);

    const int aspect_x = video_primary_monitor->mon_device_aspect_x;
    const int aspect_y = video_primary_monitor->mon_device_aspect_y;
    if ((aspect_x > 0) && (aspect_y > 0)) {
        char text[64];

        std::snprintf(text, sizeof(text), "Force %d:%d display ratio###machine_ratio", aspect_x, aspect_y);
        menu_item(text, nullptr, sdl_cmd_toggle_force_device_aspect, force_device_aspect > 0);
    }
}

static void
menu_draw_tools(void)
{
    menu_item("Take raw screenshot", "raw_screenshot", sdl_cmd_take_raw_screenshot);

    ImGui::Separator();
    menu_item("Mute", "mute", sdl_cmd_toggle_mute, sound_muted != 0);

    ImGui::Separator();
    menu_item("Update status bar icons", nullptr, [] {
        update_icons ^= 1;
        config_save();
    }, update_icons != 0);
}

static void
menu_draw_help(void)
{
    menu_item("Documentation...", nullptr, [] {
        if (!SDLCompat_OpenURL(EMU_DOCS_URL))
            sdl_cmd_show_message(MBX_ERROR, "Unable to open the documentation", EMU_DOCS_URL);
    });
    menu_item("About 86Box...", nullptr, [] {
        char text[1024];

        sdl_cmd_about_text(text, sizeof(text));
        sdl_cmd_show_message(MBX_INFO, "About " EMU_NAME, text);
    });
}

int
sdl_ui_menu_draw(void)
{
    static const struct {
        const char *label;
        void (*draw)(void);
    } menus[] = {
        { "Action", menu_draw_action       },
        { "View",   menu_draw_view         },
        { "Media",  sdl_ui_media_draw_menu },
        { "Tools",  menu_draw_tools        },
        { "Help",   menu_draw_help         }
    };

    if (menu_cancelled) {
        menu_cancelled = false;
        ImGui::ClosePopupsOverWindow(nullptr, false);
    }

    const float bar_h = (float) sdl_ui_menu_bar_height();
    if (bar_h <= 0.0f)
        return 0;

    bool        open    = false;
    const float padding = std::max((bar_h - ImGui::GetFontSize()) * 0.5f, 0.0f);
    /* Submenus can cover their parents. */
    ImVec4 popup_bg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
    popup_bg.w      = 1.0f;
    ImGui::PushStyleColor(ImGuiCol_PopupBg, popup_bg);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, padding));
    if (ImGui::BeginMainMenuBar()) {
        for (const auto &menu : menus) {
            if (ImGui::BeginMenu(menu.label)) {
                open = true;
                menu.draw();
                ImGui::EndMenu();
            }
        }
        ImGui::EndMainMenuBar();
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    /* The keyboard is the guest's again; don't leave an item selected. */
    if (menu_was_open && !open)
        ImGui::FocusWindow(nullptr);
    menu_was_open = open;

    return open;
}
