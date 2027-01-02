#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>

#include "sdl_compat.h"

#ifdef _WIN32
#    include <windows.h>
#endif

#include <86box/fs_name.h>
#include <86box/86box.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/version.h>
#include <86box/video.h>
#include <86box/video_record.h>
#include <86box/ui.h>

#include "sdl_monitor.h"
#include "sdl_render.h"
#include "sdl_osd.h"
#ifdef USE_SDL_IMGUI_UI
#    include "sdl_hotkey.h"
#    include "sdl_ui.h"
#    include "sdl_ui_media.h"
#    include "sdl_ui_menu.h"
#    include "sdl_ui_modal.h"
#endif

extern SDL_Window         *sdl_win;

int             rctrl_is_lalt;
int             update_icons;
int             usb_activity = 1;
int             kbd_req_capture;
int             hide_status_bar;
int             hide_tool_bar;
int             fixed_size_x = 640;
int             fixed_size_y = 480;
extern int      title_set;
extern char     sdl_win_title[512];
SDL_Mutex      *blitmtx;
SDL_ThreadID    eventthread;
int      exit_event         = 0;
int      fullscreen_pending = 0;

// Two keys to be pressed together to open the OSD, variables to make them configurable in future
static uint16_t osd_open_first_key = SDL_SCANCODE_RCTRL;
static uint16_t osd_open_second_key = SDL_SCANCODE_F11;

static const uint16_t sdl_to_xt[0x200] = {
    [SDL_SCANCODE_ESCAPE]       = 0x01,
    [SDL_SCANCODE_1]            = 0x02,
    [SDL_SCANCODE_2]            = 0x03,
    [SDL_SCANCODE_3]            = 0x04,
    [SDL_SCANCODE_4]            = 0x05,
    [SDL_SCANCODE_5]            = 0x06,
    [SDL_SCANCODE_6]            = 0x07,
    [SDL_SCANCODE_7]            = 0x08,
    [SDL_SCANCODE_8]            = 0x09,
    [SDL_SCANCODE_9]            = 0x0A,
    [SDL_SCANCODE_0]            = 0x0B,
    [SDL_SCANCODE_MINUS]        = 0x0C,
    [SDL_SCANCODE_EQUALS]       = 0x0D,
    [SDL_SCANCODE_BACKSPACE]    = 0x0E,
    [SDL_SCANCODE_TAB]          = 0x0F,
    [SDL_SCANCODE_Q]            = 0x10,
    [SDL_SCANCODE_W]            = 0x11,
    [SDL_SCANCODE_E]            = 0x12,
    [SDL_SCANCODE_R]            = 0x13,
    [SDL_SCANCODE_T]            = 0x14,
    [SDL_SCANCODE_Y]            = 0x15,
    [SDL_SCANCODE_U]            = 0x16,
    [SDL_SCANCODE_I]            = 0x17,
    [SDL_SCANCODE_O]            = 0x18,
    [SDL_SCANCODE_P]            = 0x19,
    [SDL_SCANCODE_LEFTBRACKET]  = 0x1A,
    [SDL_SCANCODE_RIGHTBRACKET] = 0x1B,
    [SDL_SCANCODE_RETURN]       = 0x1C,
    [SDL_SCANCODE_LCTRL]        = 0x1D,
    [SDL_SCANCODE_A]            = 0x1E,
    [SDL_SCANCODE_S]            = 0x1F,
    [SDL_SCANCODE_D]            = 0x20,
    [SDL_SCANCODE_F]            = 0x21,
    [SDL_SCANCODE_G]            = 0x22,
    [SDL_SCANCODE_H]            = 0x23,
    [SDL_SCANCODE_J]            = 0x24,
    [SDL_SCANCODE_K]            = 0x25,
    [SDL_SCANCODE_L]            = 0x26,
    [SDL_SCANCODE_SEMICOLON]    = 0x27,
    [SDL_SCANCODE_APOSTROPHE]   = 0x28,
    [SDL_SCANCODE_GRAVE]        = 0x29,
    [SDL_SCANCODE_LSHIFT]       = 0x2A,
    [SDL_SCANCODE_BACKSLASH]    = 0x2B,
    [SDL_SCANCODE_Z]            = 0x2C,
    [SDL_SCANCODE_X]            = 0x2D,
    [SDL_SCANCODE_C]            = 0x2E,
    [SDL_SCANCODE_V]            = 0x2F,
    [SDL_SCANCODE_B]            = 0x30,
    [SDL_SCANCODE_N]            = 0x31,
    [SDL_SCANCODE_M]            = 0x32,
    [SDL_SCANCODE_COMMA]        = 0x33,
    [SDL_SCANCODE_PERIOD]       = 0x34,
    [SDL_SCANCODE_SLASH]        = 0x35,
    [SDL_SCANCODE_RSHIFT]       = 0x36,
    [SDL_SCANCODE_KP_MULTIPLY]  = 0x37,
    [SDL_SCANCODE_LALT]         = 0x38,
    [SDL_SCANCODE_SPACE]        = 0x39,
    [SDL_SCANCODE_CAPSLOCK]     = 0x3A,
    [SDL_SCANCODE_F1]           = 0x3B,
    [SDL_SCANCODE_F2]           = 0x3C,
    [SDL_SCANCODE_F3]           = 0x3D,
    [SDL_SCANCODE_F4]           = 0x3E,
    [SDL_SCANCODE_F5]           = 0x3F,
    [SDL_SCANCODE_F6]           = 0x40,
    [SDL_SCANCODE_F7]           = 0x41,
    [SDL_SCANCODE_F8]           = 0x42,
    [SDL_SCANCODE_F9]           = 0x43,
    [SDL_SCANCODE_F10]          = 0x44,
    [SDL_SCANCODE_NUMLOCKCLEAR] = 0x45,
    [SDL_SCANCODE_SCROLLLOCK]   = 0x46,
    [SDL_SCANCODE_HOME]         = 0x147,
    [SDL_SCANCODE_UP]           = 0x148,
    [SDL_SCANCODE_PAGEUP]       = 0x149,
    [SDL_SCANCODE_KP_MINUS]     = 0x4A,
    [SDL_SCANCODE_LEFT]         = 0x14B,
    [SDL_SCANCODE_KP_5]         = 0x4C,
    [SDL_SCANCODE_RIGHT]        = 0x14D,
    [SDL_SCANCODE_KP_PLUS]      = 0x4E,
    [SDL_SCANCODE_END]          = 0x14F,
    [SDL_SCANCODE_DOWN]         = 0x150,
    [SDL_SCANCODE_PAGEDOWN]     = 0x151,
    [SDL_SCANCODE_INSERT]       = 0x152,
    [SDL_SCANCODE_DELETE]       = 0x153,
    [SDL_SCANCODE_F11]          = 0x57,
    [SDL_SCANCODE_F12]          = 0x58,

    [SDL_SCANCODE_KP_ENTER]  = 0x11c,
    [SDL_SCANCODE_RCTRL]     = 0x11d,
    [SDL_SCANCODE_KP_DIVIDE] = 0x135,
    [SDL_SCANCODE_RALT]      = 0x138,
    [SDL_SCANCODE_KP_9]      = 0x49,
    [SDL_SCANCODE_KP_8]      = 0x48,
    [SDL_SCANCODE_KP_7]      = 0x47,
    [SDL_SCANCODE_KP_6]      = 0x4D,
    [SDL_SCANCODE_KP_4]      = 0x4B,
    [SDL_SCANCODE_KP_3]      = 0x51,
    [SDL_SCANCODE_KP_2]      = 0x50,
    [SDL_SCANCODE_KP_1]      = 0x4F,
    [SDL_SCANCODE_KP_0]      = 0x52,
    [SDL_SCANCODE_KP_PERIOD] = 0x53,

    [SDL_SCANCODE_LGUI]        = 0x15B,
    [SDL_SCANCODE_RGUI]        = 0x15C,
    [SDL_SCANCODE_APPLICATION] = 0x15D,
    [SDL_SCANCODE_PRINTSCREEN] = 0x137
};

typedef struct sdl_blit_params {
    int x;
    int y;
    int w;
    int h;
} sdl_blit_params;

sdl_blit_params params  = { 0, 0, 0, 0 };
int             blitreq = 0;

volatile int cpu_thread_run = 1;

/* SDL resizes from the CPU thread, between passes of the pacing loop. */
static void
main_thread_pass(void)
{
    /* If needed, handle a screen resize. */
    if (!video_fullscreen && !is_quit && atomic_exchange(&sdl_resize_pending, 0)) {

        if (vid_resize & 2)
            plat_resize(fixed_size_x, fixed_size_y, video_primary_monitor);
        else
            plat_resize(video_primary_monitor->mon_scrnsz_x, video_primary_monitor->mon_scrnsz_y, video_primary_monitor);

    }
}

void
main_thread(UNUSED(void *param))
{
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    runctl_thread_run_loop(main_thread_pass);
}

void
do_start(void)
{
    /* We have not stopped yet. */
    is_quit = 0;

    /* Initialize the high-precision timer. */
    timer_freq = SDL_GetPerformanceFrequency();

    /* Start the emulator, really. */
    runctl_thread_starting();
    thread_detach(thread_create(main_thread, NULL));
}

void
do_stop(void)
{
    if (SDL_GetCurrentThreadID() != eventthread) {
        exit_event = 1;
        return;
    }
#ifdef USE_SDL_IMGUI_UI
    /* A thread waiting for a message box's answer may hold the blit mutex. */
    const int waiting = sdl_ui_modal_shutdown();
#endif
    if (blitreq) {
        blitreq = 0;
        video_blit_complete_monitor(video_primary_monitor);
    }

    video_record_stop(0);

    while (!SDLCompat_TryLockMutex(blitmtx)) {
        if (blitreq) {
            blitreq = 0;
            video_blit_complete_monitor(video_primary_monitor);
        }
    }
    startblit();

    is_quit = 1;

#ifdef USE_SDL_IMGUI_UI
    /* The CPU thread may just have been let go in the middle of setting up
       the machine: give it a moment to get out of it before that goes away. */
    for (int i = 0; waiting && (i < 2000) && (runctl_state() != RUN_STOPPED); i++)
        SDL_Delay(1);
#endif

    sdl_close();

    pc_close(NULL);
}


extern void sdl_blit(int x, int y, int w, int h);

typedef struct mouseinputdata {
    int deltax;
    int deltay;
    int deltaz;
    int mousebuttons;
} mouseinputdata;

SDL_Mutex *mousemutex;
int        real_sdl_w;
int        real_sdl_h;

uint32_t
timer_speed_tick(UNUSED(void *param), UNUSED(SDL_TimerID timerID), uint32_t interval)
{
    pc_speed_tick();
    return interval;
}

/* Convert an SDL button number to a mouse_get_buttons_ex() mask. */
static int
sdl_mouse_buttonmask(uint8_t button)
{
    int ret;

    switch (button) {
        case SDL_BUTTON_LEFT:
            ret = 1;
            break;
        case SDL_BUTTON_RIGHT:
            ret = 2;
            break;
        case SDL_BUTTON_MIDDLE:
            ret = 4;
            break;
        case SDL_BUTTON_X1:
            ret = 8;
            break;
        case SDL_BUTTON_X2:
            ret = 16;
            break;
        default:
            ret = 0;
            break;
    }

    return ret;
}

static int mouse_inside          = 0;
static int osd_first_key_pressed = 0;
static int flag_osd_open         = 0;
#ifdef USE_SDL_IMGUI_UI
static int reinit_pending        = 0; /* a device reset came while sdl_can_reinit() said no */
#endif

/* In fullscreen the guest has the mouse, unless the UI is shown there. */
static int
guest_has_mouse(void)
{
    return mouse_capture || (video_fullscreen && !fullscreen_ui_visible);
}

/* Event thread only. */
void
sdl_open_osd(void)
{
    SDL_Event dummy = { 0 };

    if (flag_osd_open)
        return;
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_close_menus();
#endif
    /* osd_open() ignores the event. */
    flag_osd_open = osd_open(dummy);
}

/* Look for the keys that open the OSD; they work with a menu open too.
   Returns 1 when this event was the last one of them. */
static int
handle_osd_keys(const SDL_Event *event)
{
    const Uint32 type = SDLCompat_GetEventType(event);

    if ((type != SDL_EVENT_KEY_DOWN) && (type != SDL_EVENT_KEY_UP))
        return 0;

    const SDL_Scancode scancode = SDLCompat_GetKeyScancode(event);

    if (scancode == osd_open_first_key) {
        osd_first_key_pressed = (type == SDL_EVENT_KEY_DOWN);
    } else if (osd_first_key_pressed && (type == SDL_EVENT_KEY_DOWN) && (scancode == osd_open_second_key)) {
        // open OSD!
        sdl_open_osd();

        // we can assume alt-gr has been released, tell this also to the virtual machine
        osd_first_key_pressed = 0;
        keyboard_input(0, sdl_to_xt[osd_open_first_key]);
        return 1;
    } else {
        // invalidate osd_first_key_pressed is something happens between its keydown and keydown for G
        osd_first_key_pressed = 0;
    }

    return 0;
}

/* Present a new guest frame, or a changed UI. */
static void
sdl_update_window(void)
{
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_modal_update();
    /* The OSD's first key may be released while the box has the keyboard. */
    if (sdl_ui_modal_active())
        osd_first_key_pressed = 0;
    if (reinit_pending && sdl_can_reinit()) {
        extern void sdl_reinit_texture(void);

        reinit_pending = 0;
        sdl_reinit_texture();
    }
#endif
    if (blitreq)
        sdl_blit(params.x, params.y, params.w, params.h);
#ifdef USE_SDL_IMGUI_UI
    /* No guest frame is coming while paused, maybe not even a first
       one: present again so the UI stays current. */
    else if (sdl_ui_redraw_due())
        sdl_redraw(params.x, params.y, params.w, params.h);
#endif
}

static void
sdl_update_fullscreen(void)
{
    if (title_set) {
        ui_window_title_real();
    }
    if (!sdl_can_reinit())
        return;
#ifndef USE_SDL_IMGUI_UI
    /* With the UI, a hotkey from the settings does this. */
    if (video_fullscreen && keyboard_isfsexit()) {
        sdl_set_fs(0);
        video_fullscreen = 0;
    }
#endif
    if (fullscreen_pending) {
        sdl_set_fs(video_fullscreen);
        fullscreen_pending = 0;
    }
}

#ifdef USE_SDL_IMGUI_UI
/* The event loop while a modal window asked for on this thread is open. The
   window takes all input, and quitting is left to main(). */
void
sdl_modal_loop_pass(void)
{
    SDL_Event event;

    if (SDL_WaitEventTimeout(&event, 1)) {
        do {
            if (sdl_ui_handle_event(&event, 0))
                continue;
            switch (SDLCompat_GetEventType(&event)) {
                case SDL_EVENT_QUIT:
                    exit_event = 1;
                    break;
                case SDL_EVENT_RENDER_DEVICE_RESET:
                case SDL_EVENT_RENDER_TARGETS_RESET:
                    reinit_pending = 1;
                    break;
                case SDL_EVENT_WINDOW_MOUSE_ENTER:
                    mouse_inside = 1;
                    break;
                case SDL_EVENT_WINDOW_MOUSE_LEAVE:
                    mouse_inside = 0;
                    break;
                default:
                    break;
            }
        } while (SDL_PollEvent(&event));
    }

    sdl_update_window();
    sdl_update_fullscreen();
}
#endif

extern int gfxcard[GFXCARD_MAX];
int
main(int argc, char **argv)
{
    SDL_Event event;
    int       ret = 0;

    fs_codepage_init();
    SDL_Init(0);
    ret = pc_init(argc, argv);
    if (ret == 0)
        return 0;
    if (!pc_init_roms()) {
        ui_msgbox_header(MBX_FATAL, "No ROMs found.", EMU_NAME " could not find any usable ROM images.\n\nPlease download a ROM set and extract it into the \"roms\" directory.");
        SDL_Quit();
        return 6;
    }
    if (!pc_init_modules())
        return 0;

    for (uint8_t i = 1; i < GFXCARD_MAX; i++)
        gfxcard[i]  = 0;
    eventthread = SDL_GetCurrentThreadID();
    blitmtx     = SDL_CreateMutex();
    if (!blitmtx) {
        fprintf(stderr, "Failed to create blit mutex: %s", SDL_GetError());
        return -1;
    }

    monitor_init();

    mousemutex = SDL_CreateMutex();

    if (start_in_fullscreen)
        video_fullscreen = 1;

    sdl_initho();

#ifdef USE_SDL_IMGUI_UI
    sdl_ui_media_init();
#endif

    /* Fire up the machine. */
    pc_reset_hard_init();

    /* Initialize the rendering window, or fullscreen. */
    do_start();

#ifndef USE_CLI
    thread_detach(thread_create(monitor_thread, NULL));
#endif

    SDLCompat_AddTimer(RUNCTL_SPEED_TICK_MS, timer_speed_tick, NULL);
    while (!is_quit)
    {
        if (!SDL_WaitEventTimeout(&event, 1))
            goto check_flags;
        do {
#ifdef USE_SDL_IMGUI_UI
            if (!flag_osd_open && !sdl_ui_modal_active() && handle_osd_keys(&event))
                continue;
            /* Window events reach the UI too; clicks on its bars stop here. */
            if (sdl_ui_handle_event(&event, flag_osd_open))
                continue;
            /* The hotkey that opened the OSD closes it again. */
            if (flag_osd_open && sdl_hotkey_pressed(&event, "toggle_osd")) {
                sdl_hotkey_hold(&event);
                flag_osd_open = 0;
                osd_close(event);
                continue;
            }
            /* The rest of a hotkey must not get to the OSD either. */
            if ((!flag_osd_open || (event.type == SDL_EVENT_KEY_UP) || ((event.type == SDL_EVENT_KEY_DOWN) && event.key.repeat))
                && sdl_hotkey_handle_event(&event))
                continue;
#else
            if (!flag_osd_open && handle_osd_keys(&event))
                continue;
#endif
            if (flag_osd_open == 1)
            {
                // route almost everything to the OSD
                switch (SDLCompat_GetEventType(&event))
                {
                    case SDL_EVENT_QUIT:
                    {
                        exit_event = 1;
                        break;
                    }
                    case SDL_EVENT_RENDER_DEVICE_RESET:
                    case SDL_EVENT_RENDER_TARGETS_RESET:
                    {
                        extern void sdl_reinit_texture(void);

                        printf("reinit tex\n");
                        sdl_reinit_texture();
                        break;
                    }
                    case SDL_EVENT_WINDOW_MOUSE_ENTER:
                        mouse_inside = 1;
                        break;
                    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
                        mouse_inside = 0;
                        break;
                    
                    default:
                    {
                        // route everything else
                        flag_osd_open = osd_handle(event);

                        if (flag_osd_open == 0)
                        {
                            // close it
                            osd_close(event);
                        }

                        break;
                    }
                }
            }
            else
            {
                switch (SDLCompat_GetEventType(&event))
                {
                    case SDL_EVENT_QUIT:
                        exit_event = 1;
                        break;
                    case SDL_EVENT_MOUSE_WHEEL:
                        {
                            if (guest_has_mouse()) {
                                if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
                                    event.wheel.x *= -1;
                                    event.wheel.y *= -1;
                                }
                                SDL_LockMutex(mousemutex);
                                mouse_set_z(event.wheel.y);
                                SDL_UnlockMutex(mousemutex);
                            }
                            break;
                        }
                    case SDL_EVENT_MOUSE_MOTION:
                        {
                            if (guest_has_mouse()) {
                                SDL_LockMutex(mousemutex);
                                mouse_scale(event.motion.xrel, event.motion.yrel);
                                SDL_UnlockMutex(mousemutex);
                            }
                            break;
                        }
                    /* Touch events */
                    case SDL_EVENT_FINGER_DOWN:
                        {
                            // Trap these but ignore them for now
                            break;
                        }
                    case SDL_EVENT_FINGER_UP:
                        {
                            // Trap these but ignore them for now
                            break;
                        }
                    case SDL_EVENT_FINGER_MOTION:
                        {
                            // See SDL_TouchFingerEvent
                            if (guest_has_mouse()) {
                                SDL_LockMutex(mousemutex);

                                // Real multiplier is the window size
                                int w, h;
                                SDL_GetWindowSize(sdl_win, &w, &h);

                                mouse_scale((int)(event.tfinger.dx * w), (int)(event.tfinger.dy * h));
                                SDL_UnlockMutex(mousemutex);
                            }
                            break;
                        }

                    case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    case SDL_EVENT_MOUSE_BUTTON_UP:
                        {
#ifdef USE_SDL_IMGUI_UI
                            /* A click is only one on the image when it began there, and
                               without the guest having the mouse. */
                            static int click_began = 0;
                            const int  clicked     = click_began;

                            if (event.button.button == SDL_BUTTON_LEFT)
                                click_began = SDLCompat_IsButtonDown(&event) && !guest_has_mouse();
#else
                            const int clicked = 1;
#endif
                            if ((event.button.button == SDL_BUTTON_LEFT)
                                && !guest_has_mouse()
                                && !SDLCompat_IsButtonDown(&event)
                                && clicked
                                && mouse_inside) {
#ifdef USE_SDL_IMGUI_UI
                                if (video_fullscreen)
                                    sdl_ui_toggle_fullscreen_ui();
                                else
#endif
                                    plat_mouse_capture(1);
                                break;
                            }
                            if (mouse_capture && (sdl_mouse_buttonmask(event.button.button) & mouse_get_release_buttons()) && !video_fullscreen) {
                                plat_mouse_capture(0);
                                break;
                            }
                            if (guest_has_mouse()) {
                                int buttonmask = sdl_mouse_buttonmask(event.button.button);

                                if (buttonmask == 0)
                                    printf("Unknown mouse button %d\n", event.button.button);
                                SDL_LockMutex(mousemutex);
                                if (SDLCompat_IsButtonDown(&event))
                                    mouse_set_buttons_ex(mouse_get_buttons_ex() | buttonmask);
                                else
                                    mouse_set_buttons_ex(mouse_get_buttons_ex() & ~buttonmask);
                                SDL_UnlockMutex(mousemutex);
                            }
                            break;
                        }
                    case SDL_EVENT_RENDER_DEVICE_RESET:
                    case SDL_EVENT_RENDER_TARGETS_RESET:
                        {
                            extern void sdl_reinit_texture(void);

                            sdl_reinit_texture();
                            break;
                        }
                    case SDL_EVENT_KEY_DOWN:
                    case SDL_EVENT_KEY_UP:
                        {
                            uint16_t           xtkey    = 0;
                            const SDL_Scancode scancode = SDLCompat_GetKeyScancode(&event);

                            switch (scancode) {
                                default:
                                    xtkey = sdl_to_xt[scancode];
                                    break;
                            }
                            const int key_down = SDLCompat_IsKeyDown(&event);
#ifndef USE_SDL_IMGUI_UI
                            /* With the UI, a hotkey from the settings does this. */
                            if (key_down && (keyboard_get_shift() & 0x11) && (keyboard_get_shift() & 0x22) && (xtkey == 0x22) && mouse_capture) {
                                /* Prevent an Alt-based shortcut from looking like a standalone
                                 * Alt press to the guest when the held modifiers are released. */
                                keyboard_input(0, xtkey);
                                keyboard_all_up();
                                plat_mouse_capture(0);
                                break;
                            }
#endif
#ifdef USE_SDL_IMGUI_UI
                            if (key_down && kbd_req_capture && !guest_has_mouse())
                                break;
#endif
                            keyboard_input(key_down, xtkey);
                            break;
                        }
                    case SDL_EVENT_WINDOW_MOUSE_ENTER:
                        mouse_inside = 1;
                        break;
                    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
                        mouse_inside = 0;
                        break;
                    default:
                    {
                        // printf("Unhandled SDL event: %d\n", event.type);
                        break;
                    }
                }
            }
        } while (SDL_PollEvent(&event));

check_flags:
        sdl_update_window();
#ifdef USE_SDL_IMGUI_UI
        sdl_ui_media_update();
        /* What was picked from a menu can't run in the middle of the frame. */
        sdl_ui_menu_run_command();
        sdl_apply_window_height();
#endif
        /* Drawing the OSD can ask it to close -- posting a message does -- so
         * finish that here instead of waiting for the next input event. */
        if (flag_osd_open && osd_take_pending_close())
            flag_osd_open = 0;
        sdl_update_fullscreen();
        if (exit_event) {
#ifdef USE_SDL_IMGUI_UI
            /* Quitting from a message box about an image that was just mounted. */
            sdl_ui_media_update();
#endif
            break;
        }
    }

    /* Also when the CPU thread ended the loop by stopping on its own, as it
       does when the machine powers off: the devices still have to close, as
       some save their contents only then. */
    do_stop();

    printf("\n");
    SDL_DestroyMutex(blitmtx);
    SDL_DestroyMutex(mousemutex);
    SDL_Quit();
    monitor_close();
    return 0;
}

#ifdef _WIN32
int WINAPI
WinMain(UNUSED(HINSTANCE instance), UNUSED(HINSTANCE previous), UNUSED(LPSTR command_line), UNUSED(int show))
{
    return main(__argc, __argv); // :')
}
#endif

void
startblit(void)
{
    SDL_LockMutex(blitmtx);
}

void
endblit(void)
{
    SDL_UnlockMutex(blitmtx);
}
