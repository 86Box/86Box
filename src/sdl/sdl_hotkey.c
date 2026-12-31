/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The hotkeys from the settings (acc_keys) in the SDL frontend.
 *          They are stored the way Qt writes key sequences, like
 *          "Ctrl+Alt+PgUp".
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "sdl_compat.h"

/* SDL header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/keyboard.h>
#include <86box/plat.h>
#include <86box/video.h>

#include "sdl_cmd.h"
#include "sdl_hotkey.h"
#include "sdl_ui.h"

extern int  mouse_capture;
extern void sdl_open_osd(void);

#define HOTKEY_CTRL  1
#define HOTKEY_SHIFT 2
#define HOTKEY_ALT   4
#define HOTKEY_META  8

static const struct {
    const char *name;
    int         mod;
} hotkey_mods[] = {
#ifdef __APPLE__
    /* Qt calls the Command key Ctrl there, and the Control key Meta. */
    { "Ctrl+",  HOTKEY_META  },
    { "Meta+",  HOTKEY_CTRL  },
#else
    { "Ctrl+",  HOTKEY_CTRL  },
    { "Meta+",  HOTKEY_META  },
#endif
    { "Shift+", HOTKEY_SHIFT },
    { "Alt+",   HOTKEY_ALT   },
    { "Num+",   0            } /* on the keypad: any such key will do */
};

/* Qt's names. */
static const struct {
    const char *name;
    SDL_Keycode key;
} hotkey_names[] = {
    { "Esc",        SDLK_ESCAPE       },
    { "Tab",        SDLK_TAB          },
    { "Backtab",    SDLK_TAB          },
    { "Backspace",  SDLK_BACKSPACE    },
    { "Return",     SDLK_RETURN       },
    { "Enter",      SDLK_KP_ENTER     },
    { "Ins",        SDLK_INSERT       },
    { "Del",        SDLK_DELETE       },
    { "Pause",      SDLK_PAUSE        },
    { "Print",      SDLK_PRINTSCREEN  },
    { "Home",       SDLK_HOME         },
    { "End",        SDLK_END          },
    { "Left",       SDLK_LEFT         },
    { "Up",         SDLK_UP           },
    { "Right",      SDLK_RIGHT        },
    { "Down",       SDLK_DOWN         },
    { "PgUp",       SDLK_PAGEUP       },
    { "PgDown",     SDLK_PAGEDOWN     },
    { "CapsLock",   SDLK_CAPSLOCK     },
    { "NumLock",    SDLK_NUMLOCKCLEAR },
    { "ScrollLock", SDLK_SCROLLLOCK   },
    { "Menu",       SDLK_APPLICATION  },
    { "Space",      SDLK_SPACE        }
};

/* Keys whose press ran a hotkey: their repeats and release are not for the
   guest either. */
static uint8_t hotkey_held[512];

/* Take a sequence apart. Returns 0 when there is none, or it is one that can't
   be used here, like several keys one after another. */
static int
hotkey_parse(const char *seq, int *mods, SDL_Keycode *key)
{
    *mods = 0;

    for (size_t i = 0; i < SDL_arraysize(hotkey_mods); i++) {
        const size_t len = strlen(hotkey_mods[i].name);

        if (strncmp(seq, hotkey_mods[i].name, len) == 0) {
            *mods |= hotkey_mods[i].mod;
            seq += len;
            i = (size_t) -1; /* from the first one again */
        }
    }

    /* Letters are upper case here, but lower case in SDL. */
    if ((seq[0] > ' ') && (seq[0] <= '~') && (seq[1] == '\0')) {
        *key = (SDL_Keycode) (((seq[0] >= 'A') && (seq[0] <= 'Z')) ? (seq[0] - 'A' + 'a') : seq[0]);
        return 1;
    }

    if (seq[0] == 'F') {
        char      *end;
        const long n = strtol(seq + 1, &end, 10);

        if ((*end == '\0') && (n >= 1) && (n <= 12)) {
            *key = (SDL_Keycode) (SDLK_F1 + (n - 1));
            return 1;
        }
        if ((*end == '\0') && (n >= 13) && (n <= 24)) {
            *key = (SDL_Keycode) (SDLK_F13 + (n - 13));
            return 1;
        }
    }

    for (size_t i = 0; i < SDL_arraysize(hotkey_names); i++) {
        if (strcmp(seq, hotkey_names[i].name) == 0) {
            *key = hotkey_names[i].key;
            return 1;
        }
    }

    return 0;
}

static const char *
hotkey_sequence(const char *name)
{
    const int i = FindAccelerator(name);

    return (i >= 0) ? acc_keys[i].seq : "";
}

/* The key as Qt has it: that of the keypad depends on Num Lock, and letters
   are Latin whatever the layout. */
static SDL_Keycode
hotkey_event_key(const SDL_Event *event)
{
    const SDL_Keycode  key      = SDLCompat_GetKeycode(event);
    const SDL_Scancode scancode = SDLCompat_GetKeyScancode(event);
#ifdef __APPLE__
    const int          num      = 1;
#else
    const int          num      = !!(SDLCompat_GetKeyMod(event) & SDL_KMOD_NUM);
#endif

    switch (key) {
        case SDLK_KP_0:
            return num ? '0' : SDLK_INSERT;
        case SDLK_KP_1:
            return num ? '1' : SDLK_END;
        case SDLK_KP_2:
            return num ? '2' : SDLK_DOWN;
        case SDLK_KP_3:
            return num ? '3' : SDLK_PAGEDOWN;
        case SDLK_KP_4:
            return num ? '4' : SDLK_LEFT;
        case SDLK_KP_5:
            return num ? '5' : key;
        case SDLK_KP_6:
            return num ? '6' : SDLK_RIGHT;
        case SDLK_KP_7:
            return num ? '7' : SDLK_HOME;
        case SDLK_KP_8:
            return num ? '8' : SDLK_UP;
        case SDLK_KP_9:
            return num ? '9' : SDLK_PAGEUP;
        case SDLK_KP_PERIOD:
            return num ? '.' : SDLK_DELETE;
        case SDLK_KP_PLUS:
            return '+';
        case SDLK_KP_MINUS:
            return '-';
        case SDLK_KP_MULTIPLY:
            return '*';
        case SDLK_KP_DIVIDE:
            return '/';
        default:
            break;
    }

    if ((key >= 0x80) && (key < 0x110000) && (scancode >= SDL_SCANCODE_A) && (scancode <= SDL_SCANCODE_Z))
        return (SDL_Keycode) ('a' + (scancode - SDL_SCANCODE_A));

    return key;
}

int
sdl_hotkey_pressed(const SDL_Event *event, const char *name)
{
    const SDL_Keymod state = SDLCompat_GetKeyMod(event);
    SDL_Keycode      key;
    int              mods;
    int              held = 0;

    if ((SDLCompat_GetEventType(event) != SDL_EVENT_KEY_DOWN) || event->key.repeat
        || !hotkey_parse(hotkey_sequence(name), &mods, &key))
        return 0;

    if (state & SDL_KMOD_CTRL)
        held |= HOTKEY_CTRL;
    if (state & SDL_KMOD_SHIFT)
        held |= HOTKEY_SHIFT;
    if (state & SDL_KMOD_ALT)
        held |= HOTKEY_ALT;
    if (state & SDL_KMOD_GUI)
        held |= HOTKEY_META;

    if ((held == mods) && (hotkey_event_key(event) == key))
        return 1;

    /* For a symbol typed with Shift Qt has that symbol, and depending on the
       platform Shift as well. */
    return (held & HOTKEY_SHIFT) && ((held | HOTKEY_SHIFT) == (mods | HOTKEY_SHIFT))
        && (key > SDLK_SPACE) && (key <= '~') && !((key >= 'a') && (key <= 'z'))
        && (SDLCompat_GetShiftedKeycode(event) == key);
}

void
sdl_hotkey_hold(const SDL_Event *event)
{
    const unsigned scancode = (unsigned) SDLCompat_GetKeyScancode(event);

    if (scancode < SDL_arraysize(hotkey_held))
        hotkey_held[scancode] = 1;
}

const char *
sdl_hotkey_text(const char *name)
{
    const char *seq = hotkey_sequence(name);
    SDL_Keycode key;
    int         mods;

    if (!hotkey_parse(seq, &mods, &key))
        return NULL;

#ifdef __APPLE__
    /* Name the keys as they are on the keyboard. */
    static _Thread_local char text[128];
    size_t                    len = 0;

    text[0] = '\0';
    while (*seq != '\0') {
        if (strncmp(seq, "Ctrl+", 5) == 0) {
            len += snprintf(text + len, sizeof(text) - len, "Cmd+");
            seq += 5;
        } else if (strncmp(seq, "Meta+", 5) == 0) {
            len += snprintf(text + len, sizeof(text) - len, "Ctrl+");
            seq += 5;
        } else
            len += snprintf(text + len, sizeof(text) - len, "%c", *seq++);
        if (len >= sizeof(text) - 1)
            break;
    }
    return text;
#else
    return seq;
#endif
}

/* Release the guest's keys. Another key pressed in between keeps the guest from
   taking the modifiers for a command of their own: Alt opens a menu bar, and
   Ctrl+Shift changes the input language in Windows. F13 does nothing itself. */
static void
hotkey_release_keys(void)
{
    if (keyboard_get_shift() && (machine_has_bus(machine, MACHINE_AT) > 0) && !(machine_has_bus(machine, MACHINE_PC98) > 0)) {
        keyboard_input(1, 0x64);
        keyboard_input(0, 0x64);
    }
    keyboard_all_up();
}

static void
hotkey_toggle_pause(void)
{
    (void) sdl_cmd_toggle_pause();
}

static void
hotkey_toggle_fast_forward(void)
{
    (void) sdl_cmd_toggle_fast_forward();
}

static void
hotkey_hard_reset(void)
{
    sdl_cmd_hard_reset(0);
}

static void
hotkey_release_mouse(void)
{
    plat_mouse_capture(0);
}

static const struct {
    const char *name;
    void (*run)(void);
} hotkey_commands[] = {
    { "send_ctrl_alt_del",    pc_send_cad                 },
    { "send_ctrl_alt_esc",    pc_send_cae                 },
    { "fullscreen",           sdl_cmd_toggle_fullscreen   },
    { "toggle_ui_fullscreen", sdl_ui_toggle_fullscreen_ui },
    { "raw_screenshot",       sdl_cmd_take_raw_screenshot },
    { "fast_forward",         hotkey_toggle_fast_forward  },
    { "release_mouse",        hotkey_release_mouse        },
    { "hard_reset",           hotkey_hard_reset           },
    { "pause",                hotkey_toggle_pause         },
    { "mute",                 sdl_cmd_toggle_mute         },
    { "toggle_osd",           sdl_open_osd                },
    { "exit",                 sdl_cmd_ask_exit            }
};

int
sdl_hotkey_handle_event(const SDL_Event *event)
{
    const Uint32 type = SDLCompat_GetEventType(event);

    if ((type != SDL_EVENT_KEY_DOWN) && (type != SDL_EVENT_KEY_UP))
        return 0;

    const unsigned scancode = (unsigned) SDLCompat_GetKeyScancode(event);
    if (scancode >= SDL_arraysize(hotkey_held))
        return 0;

    if (type == SDL_EVENT_KEY_UP) {
        const int held        = hotkey_held[scancode];
        hotkey_held[scancode] = 0;
        return held;
    }
    if (event->key.repeat)
        return hotkey_held[scancode];

    /* The release of its last press may have gone elsewhere. */
    hotkey_held[scancode] = 0;

    for (size_t i = 0; i < SDL_arraysize(hotkey_commands); i++) {
        if (!sdl_hotkey_pressed(event, hotkey_commands[i].name))
            continue;
        /* With nothing to release, the keys are the guest's; in fullscreen
           the mouse stays captured. */
        if ((hotkey_commands[i].run == hotkey_release_mouse) && (!mouse_capture || video_fullscreen))
            continue;
        /* There is nothing to show or hide in a window either. */
        if ((hotkey_commands[i].run == sdl_ui_toggle_fullscreen_ui) && !video_fullscreen)
            continue;

        hotkey_held[scancode] = 1;
        hotkey_release_keys();
        hotkey_commands[i].run();
        return 1;
    }

    return 0;
}
