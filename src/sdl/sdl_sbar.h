/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Device icons of the SDL frontend's status bar: which devices
 *          get one, with which icon, and what each shows, following the
 *          Qt frontend's status bar, and the keyboard's lock lights.
 *          Event thread only.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_SBAR_H
#define SDL_SBAR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How often the access state is read, in milliseconds; a burst of access
 * shows for at least this long. */
#define SDL_SBAR_POLL_INTERVAL 75

/* Badges drawn over an icon, in the order they are drawn. */
enum {
    SDL_SBAR_BADGE_ACTIVE          = 1 << 0, /* read, full size */
    SDL_SBAR_BADGE_RECORD          = 1 << 1, /* half size, bottom right */
    SDL_SBAR_BADGE_PLAY            = 1 << 2, /* half size, bottom left */
    SDL_SBAR_BADGE_PAUSE           = 1 << 3, /* half size, bottom left */
    SDL_SBAR_BADGE_WRITE_PROTECTED = 1 << 4, /* full size */
    SDL_SBAR_BADGE_WRITE_ACTIVE    = 1 << 5, /* written, full size */
};

/* What one icon looks like now. */
typedef struct {
    int      icon;     /* sdl_icon_t */
    int      disabled; /* grayed: no medium, or no network link */
    uint32_t badges;   /* SDL_SBAR_BADGE_* */
} sdl_sbar_look_t;

/* Work out again which devices get an icon, from the configuration. Starts
 * with no activity shown; sdl_sbar_poll() reads the rest. */
extern void sdl_sbar_rebuild(void);

/* Read every icon's state. Returns 1 if any icon looks different. */
extern int sdl_sbar_poll(void);

/* The number of icons, and how the icon at position i looks, left to
 * right. */
extern int  sdl_sbar_count(void);
extern void sdl_sbar_get_look(int i, sdl_sbar_look_t *look);

/* Which device the icon at position i is for: an indicator_kind_t, whose first
 * values are those of media_kind_t, and its index. */
extern void sdl_sbar_get_device(int i, int *kind, int *index);

/* The keyboard's lock lights the machine has, left to right: Num, Caps,
 * Scroll and Kana Lock, like in Qt. Fills icons (sdl_icon_t) with each
 * one's on or off icon and returns how many. */
#define SDL_SBAR_MAX_LEDS 4
extern int sdl_sbar_get_leds(int icons[SDL_SBAR_MAX_LEDS]);

#ifdef __cplusplus
}
#endif

#endif /* SDL_SBAR_H */
