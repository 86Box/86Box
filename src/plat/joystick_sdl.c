/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          SDL2 joystick interface.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Joakim L. Gilje, <jgilje@jgilje.net>
 *          Jasmine Iwanek, jriwanek@gmail.com>
 *
 *          Copyright 2017-2021 Sarah Walker.
 *          Copyright 2021 Joakim L. Gilje.
 *          Copyright 2021-2025 Jasmine Iwanek.
 */
#ifdef USE_SDL2_LIB
#include <SDL.h>
#define SDL_GetNumJoystickHats SDL_JoystickNumHats
#define SDL_GetNumJoystickButtons SDL_JoystickNumButtons
#define SDL_GetNumJoystickAxes SDL_JoystickNumAxes
#define SDL_CloseJoystick SDL_JoystickClose
#define SDL_UpdateJoysticks SDL_JoystickUpdate
#define SDL_GetJoystickAxis SDL_JoystickGetAxis
#define SDL_GetJoystickButton SDL_JoystickGetButton
#define SDL_GetJoystickHat SDL_JoystickGetHat
#define SDL_JoystickConnected SDL_JoystickGetAttached
#define SDL_GetJoystickID SDL_JoystickInstanceID
#define SDL_GetJoystickGUID SDL_JoystickGetGUID
#define SDL_INIT_GAMEPAD SDL_INIT_GAMECONTROLLER
typedef SDL_JoystickGUID joystick_sdl_guid_t;
/* SDL2's SDL_InitSubSystem() returns 0 on success, negative on failure. */
#define SDL_INITSUBSYSTEM_FAILED(ret) ((ret) != 0)
#else
#include <SDL3/SDL.h>
typedef SDL_GUID joystick_sdl_guid_t;
/* SDL3's SDL_InitSubSystem() returns bool: true on success, false on failure. */
#define SDL_INITSUBSYSTEM_FAILED(ret) (!(ret))
#endif

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define _USE_MATH_DEFINES
#include <math.h>
/* This #undef is needed because a SDL include header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/gameport.h>
#include <86box/plat_unused.h>

int                   joysticks_present = 0;
joystick_state_t      joystick_state[GAMEPORT_MAX][MAX_JOYSTICKS];
plat_joystick_state_t plat_joystick_state[MAX_PLAT_JOYSTICKS];
static SDL_Joystick  *sdl_joy[MAX_PLAT_JOYSTICKS];

/* A host pad that disconnects (a wireless pad going to sleep, a cable pulled)
   never comes back on its old SDL_Joystick handle: SDL gives a device that
   reappears a new instance ID, and an instance ID is never reused. So each
   slot remembers the GUID of the pad it was opened on, and a slot whose pad
   went away is reopened on the first unclaimed device whose GUID matches
   (see joystick_sdl_same_pad()). The GUID holds the bus, vendor, product,
   version and backend of the device, so the same pad (or an identical one)
   maps back to the slot the configuration points at. Because the match is
   by GUID alone, two identical pads that both drop may come back in
   swapped slots. */
static joystick_sdl_guid_t sdl_joy_guid[MAX_PLAT_JOYSTICKS];
static int      sdl_joy_gone[MAX_PLAT_JOYSTICKS];
static int      sdl_joy_any_gone;
static uint64_t sdl_joy_last_scan;

/* How often to look for a returning pad while a slot has lost its pad. */
#define SDL_JOY_RESCAN_MS 500

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

#ifdef ENABLE_JOYSTICK_SDL_LOG
int joystick_sdl_do_log = ENABLE_JOYSTICK_SDL_LOG;

static void
joystick_sdl_log(const char *fmt, ...)
{
    va_list ap;

    if (joystick_sdl_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define joystick_sdl_log(fmt, ...)
#endif

/* SDL's gamepad mapping for a device (SDL_GetGamepadMappingForID() in SDL3,
   SDL_GameControllerMappingForDeviceIndex() in SDL2): a string of
   "role:input" pairs, such as "lefttrigger:a2" for a pad on SDL's XInput
   backend, whose joystick axes come in the order LX, LY, LT, RX, RY, RT.
   NULL when SDL has no mapping for the device; the caller frees it with
   SDL_free(). */
static char *
joystick_sdl_mapping(UNUSED(int dev_index), UNUSED(SDL_JoystickID id))
{
#ifdef USE_SDL2_LIB
    return SDL_GameControllerMappingForDeviceIndex(dev_index);
#else
    return SDL_GetGamepadMappingForID(id);
#endif
}

/* Give each joystick axis the role SDL's mapping binds it to. The mapping
   grammar is the one SDL_AddGamepadMapping() describes in SDL_gamepad.h
   (SDL_GameControllerAddMapping() in SDL_gamecontroller.h for SDL2): after
   the GUID and name, comma-separated "output:input" pairs, where an input of
   "a<n>" is joystick axis n. Only a plain binding of a whole axis
   ("leftx:a0") counts; an inverted ("a0~") or half axis ("+a0") binding, or
   a role bound to a button ("lefttrigger:b6"), leaves no axis role. */
static void
joystick_sdl_set_axis_roles(int js, const char *mapping)
{
    static const struct {
        const char *name;
        int         role;
    } roles[] = {
        { ",leftx:a",        JOY_AXIS_ROLE_LEFT_X        },
        { ",lefty:a",        JOY_AXIS_ROLE_LEFT_Y        },
        { ",rightx:a",       JOY_AXIS_ROLE_RIGHT_X       },
        { ",righty:a",       JOY_AXIS_ROLE_RIGHT_Y       },
        { ",lefttrigger:a",  JOY_AXIS_ROLE_LEFT_TRIGGER  },
        { ",righttrigger:a", JOY_AXIS_ROLE_RIGHT_TRIGGER }
    };

    for (int axis_nr = 0; axis_nr < MAX_JOY_AXES; axis_nr++)
        plat_joystick_state[js].axis[axis_nr].role = JOY_AXIS_ROLE_NONE;

    if (!mapping)
        return;

    for (size_t i = 0; i < (sizeof(roles) / sizeof(roles[0])); i++) {
        const char *p = strstr(mapping, roles[i].name);
        char       *end;
        long        axis_nr;

        if (!p)
            continue;
        p += strlen(roles[i].name);
        axis_nr = strtol(p, &end, 10);
        if ((end != p) && ((*end == ',') || (*end == '\0')) && (axis_nr >= 0) && (axis_nr < plat_joystick_state[js].nr_axes))
            plat_joystick_state[js].axis[axis_nr].role = roles[i].role;
    }
}

static void
joystick_sdl_setup_slot(int js, int dev_index, SDL_JoystickID id)
{
    char *mapping;

    plat_joystick_state[js].nr_axes    = MIN(SDL_GetNumJoystickAxes(sdl_joy[js]), MAX_JOY_AXES);
    plat_joystick_state[js].nr_buttons = MIN(SDL_GetNumJoystickButtons(sdl_joy[js]), MAX_JOY_BUTTONS);
    plat_joystick_state[js].nr_povs    = MIN(SDL_GetNumJoystickHats(sdl_joy[js]), MAX_JOY_POVS);

    for (int axis_nr = 0; axis_nr < plat_joystick_state[js].nr_axes; axis_nr++) {
        snprintf(plat_joystick_state[js].axis[axis_nr].name, sizeof(plat_joystick_state[js].axis[axis_nr].name), "Axis %i", axis_nr);
        plat_joystick_state[js].axis[axis_nr].id = axis_nr;
    }
    for (int button_nr = 0; button_nr < plat_joystick_state[js].nr_buttons; button_nr++) {
        snprintf(plat_joystick_state[js].button[button_nr].name, sizeof(plat_joystick_state[js].button[button_nr].name), "Button %i", button_nr);
        plat_joystick_state[js].button[button_nr].id = button_nr;
    }
    for (int pov_nr = 0; pov_nr < plat_joystick_state[js].nr_povs; pov_nr++) {
        snprintf(plat_joystick_state[js].pov[pov_nr].name, sizeof(plat_joystick_state[js].pov[pov_nr].name), "POV %i", pov_nr);
        plat_joystick_state[js].pov[pov_nr].id = pov_nr;
    }

    /* On a reconnect this runs on the emulation thread while the settings
       dialog may read the roles from the UI thread. The roles are cleared
       and set again here, so a dialog opened at that moment can see no
       roles and offer identity as the default for that one opening; a
       mapping already saved is never touched. */
    mapping = joystick_sdl_mapping(dev_index, id);
    joystick_sdl_set_axis_roles(js, mapping);
    if (mapping)
        SDL_free(mapping);
}

/* The slot's pad is gone: drop the dead handle and report the slot as
   centered and released, the same as a slot with no pad, rather than leave
   the last values read before the disconnect latched in the guest. */
static void
joystick_sdl_slot_lost(int js)
{
    joystick_sdl_log("SDL joystick: slot %i (%s) disconnected\n", js + 1, plat_joystick_state[js].name);
    SDL_CloseJoystick(sdl_joy[js]);
    sdl_joy[js]      = NULL;
    sdl_joy_gone[js] = 1;
    sdl_joy_any_gone = 1;

    memset(plat_joystick_state[js].a, 0, sizeof(plat_joystick_state[js].a));
    memset(plat_joystick_state[js].b, 0, sizeof(plat_joystick_state[js].b));
    for (int pov_nr = 0; pov_nr < MAX_JOY_POVS; pov_nr++)
        plat_joystick_state[js].p[pov_nr] = SDL_HAT_CENTERED;
}

/* SDL's joystick GUID is 16 bytes, laid out as SDL_joystick.h describes it
   for SDL_GetJoystickGUIDInfo(): bus type in bytes 0-1, a CRC16 of the
   device name in bytes 2-3, vendor ID in bytes 4-5, product ID in bytes
   8-9, version in bytes 12-13 and the driver signature in bytes 14-15. SDL
   works the name out again each time the device connects, and the CRC does
   not always stay the same across a reconnect (seen with an Xbox 360 pad on
   the Windows XInput backend, every other byte equal). The CRC bytes are
   left out of the comparison for that reason. */
static int
joystick_sdl_same_pad(const joystick_sdl_guid_t *a, const joystick_sdl_guid_t *b)
{
    joystick_sdl_guid_t x = *a;
    joystick_sdl_guid_t y = *b;

    x.data[2] = x.data[3] = 0;
    y.data[2] = y.data[3] = 0;

    return !memcmp(&x, &y, sizeof(x));
}

static int
joystick_sdl_id_in_use(SDL_JoystickID id)
{
    for (int js = 0; js < joysticks_present; js++) {
        if (sdl_joy[js] && (SDL_GetJoystickID(sdl_joy[js]) == id))
            return 1;
    }
    return 0;
}

/* Give each slot that lost its pad the first device SDL lists with the same
   GUID that no other slot holds. SDL_UpdateJoysticks() has already run the
   backends' device detection, so a returning pad is in the list here. */
static void
joystick_sdl_rebind(void)
{
    int             n;
    int             still_gone = 0;
#ifdef USE_SDL2_LIB
    n = SDL_NumJoysticks();
#else
    SDL_JoystickID *ids = SDL_GetJoysticks(&n);

    if (!ids)
        return;
#endif

    for (int dev = 0; dev < n; dev++) {
#ifdef USE_SDL2_LIB
        SDL_JoystickID      id   = SDL_JoystickGetDeviceInstanceID(dev);
        joystick_sdl_guid_t guid = SDL_JoystickGetDeviceGUID(dev);
#else
        SDL_JoystickID      id   = ids[dev];
        joystick_sdl_guid_t guid = SDL_GetJoystickGUIDForID(id);
#endif

        if (joystick_sdl_id_in_use(id))
            continue;

        for (int js = 0; js < joysticks_present; js++) {
            if (!sdl_joy_gone[js] || !joystick_sdl_same_pad(&guid, &sdl_joy_guid[js]))
                continue;
#ifdef USE_SDL2_LIB
            sdl_joy[js] = SDL_JoystickOpen(dev);
#else
            sdl_joy[js] = SDL_OpenJoystick(id);
#endif
            if (sdl_joy[js]) {
                sdl_joy_gone[js] = 0;
                joystick_sdl_setup_slot(js, dev, id);
                joystick_sdl_log("SDL joystick: slot %i (%s) reconnected\n", js + 1, plat_joystick_state[js].name);
            }
            break;
        }
    }

#ifndef USE_SDL2_LIB
    SDL_free(ids);
#endif

    for (int js = 0; js < joysticks_present; js++)
        still_gone |= sdl_joy_gone[js];
    sdl_joy_any_gone = still_gone;
}

void
joystick_init(void)
{
#ifdef _WIN32
    /* This is needed for SDL's Windows raw input backend to work properly without SDL video. */
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
#endif

#ifdef __APPLE__
    if (SDL_INITSUBSYSTEM_FAILED(SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK)))
#else
    if (SDL_INITSUBSYSTEM_FAILED(SDL_InitSubSystem(SDL_INIT_JOYSTICK)))
#endif
        return;

    /* The gamepad subsystem only supplies the axis roles read from SDL's
       gamepad mappings. It is started on its own so that, should it fail,
       joysticks still work and every axis is left without a role. */
    (void) SDL_InitSubSystem(SDL_INIT_GAMEPAD);

#ifdef USE_SDL2_LIB
    joysticks_present = SDL_NumJoysticks();
#else
    joysticks_present = 0;

    /* SDL3's HIDAPI-based joystick backend enumerates devices on a background
     * thread; right after SDL_InitSubSystem() returns, that scan may not have
     * completed yet and SDL_GetJoysticks() can report zero devices even though
     * a controller is plugged in. Pump events for up to half a second to give
     * it a chance to finish before giving up. */
    SDL_JoystickID *ids = NULL;
    for (int wait_ms = 0; wait_ms < 500; wait_ms += 10) {
        SDL_PumpEvents();
        if (ids)
            SDL_free(ids);
        ids = SDL_GetJoysticks(&joysticks_present);
        if (joysticks_present > 0)
            break;
        SDL_Delay(10);
    }
#endif
    memset(sdl_joy, 0, sizeof(sdl_joy));
    memset(sdl_joy_guid, 0, sizeof(sdl_joy_guid));
    memset(sdl_joy_gone, 0, sizeof(sdl_joy_gone));
    sdl_joy_any_gone = 0;
    for (int js = 0; js < joysticks_present; js++) {
#ifdef USE_SDL2_LIB
        sdl_joy[js] = SDL_JoystickOpen(js);
#else
        sdl_joy[js] = SDL_OpenJoystick(ids[js]);
#endif

        if (sdl_joy[js]) {
#ifdef USE_SDL2_LIB
            strncpy(plat_joystick_state[js].name, SDL_JoystickNameForIndex(js), 64);
#else
            strncpy(plat_joystick_state[js].name, SDL_GetJoystickNameForID(ids[js]), 64);
#endif
            sdl_joy_guid[js] = SDL_GetJoystickGUID(sdl_joy[js]);
#ifdef USE_SDL2_LIB
            joystick_sdl_setup_slot(js, js, SDL_JoystickGetDeviceInstanceID(js));
#else
            joystick_sdl_setup_slot(js, js, ids[js]);
#endif
        }
    }
}

void
joystick_close(void)
{
    for (int js = 0; js < joysticks_present; js++) {
        if (sdl_joy[js])
            SDL_CloseJoystick(sdl_joy[js]);
    }
}

/* The value of host axis or hat direction `mapping` on host pad `joystick_nr`.
   A saved mapping can name an axis or hat the pad does not have (a
   configuration made with another pad, or a joystick type with more axes than
   the pad). Only the first nr_axes entries of axis[] and nr_povs entries of p[]
   are filled in, so such a mapping returns `absent`, the caller's value for "no
   host axis", instead of reading a leftover entry, and so does JOY_MAP_NONE.
   The caller passes the same value the no-pad path writes, so a missing axis
   reads the same as a missing pad. Any other negative mapping has bit 31 set
   and is taken by the POV_X test, so only the upper bound is checked. */
static int
joystick_get_axis(int joystick_nr, int mapping, int absent)
{
    if (mapping == JOY_MAP_NONE)
        return absent;
    if (mapping == JOY_MAP_TRIGGERS) {
        int value = absent;

        joystick_get_host_triggers(&plat_joystick_state[joystick_nr], &value);
        return value;
    }
    if ((mapping & (POV_X | POV_Y)) && ((mapping & 3) >= plat_joystick_state[joystick_nr].nr_povs))
        return absent;

    if (mapping & POV_X) {
        switch (plat_joystick_state[joystick_nr].p[mapping & 3]) {
            case SDL_HAT_LEFTUP:
            case SDL_HAT_LEFT:
            case SDL_HAT_LEFTDOWN:
                return -32767;

            case SDL_HAT_RIGHTUP:
            case SDL_HAT_RIGHT:
            case SDL_HAT_RIGHTDOWN:
                return 32767;

            default:
                return 0;
        }
    } else if (mapping & POV_Y) {
        switch (plat_joystick_state[joystick_nr].p[mapping & 3]) {
            case SDL_HAT_LEFTUP:
            case SDL_HAT_UP:
            case SDL_HAT_RIGHTUP:
                return -32767;

            case SDL_HAT_LEFTDOWN:
            case SDL_HAT_DOWN:
            case SDL_HAT_RIGHTDOWN:
                return 32767;

            default:
                return 0;
        }
    } else if (mapping >= plat_joystick_state[joystick_nr].nr_axes)
        return absent;
    else
        return plat_joystick_state[joystick_nr].a[plat_joystick_state[joystick_nr].axis[mapping].id];
}

void
joystick_process(uint8_t gp)
{
    if (!joystick_type[gp])
        return;

    SDL_UpdateJoysticks();

    for (int js = 0; js < joysticks_present; js++) {
        if (sdl_joy[js] && !SDL_JoystickConnected(sdl_joy[js]))
            joystick_sdl_slot_lost(js);
    }
    if (sdl_joy_any_gone && ((uint64_t) (SDL_GetTicks() - sdl_joy_last_scan) >= SDL_JOY_RESCAN_MS)) {
        sdl_joy_last_scan = SDL_GetTicks();
        joystick_sdl_rebind();
    }

    for (int js = 0; js < joysticks_present; js++) {
        if (!sdl_joy[js])
            continue;

        for (int axis_nr = 0; axis_nr < plat_joystick_state[js].nr_axes; axis_nr++)
            plat_joystick_state[js].a[axis_nr] = SDL_GetJoystickAxis(sdl_joy[js], axis_nr);

        for (int button_nr = 0; button_nr < plat_joystick_state[js].nr_buttons; button_nr++)
            plat_joystick_state[js].b[button_nr] = SDL_GetJoystickButton(sdl_joy[js], button_nr);

        for (int pov_nr = 0; pov_nr < plat_joystick_state[js].nr_povs; pov_nr++)
            plat_joystick_state[js].p[pov_nr] = SDL_GetJoystickHat(sdl_joy[js], pov_nr);

#if 0
        pclog("joystick %i - x=%i y=%i b[0]=%i b[1]=%i  %i\n", js,
              joystick_state[gp][js].x,
              joystick_state[gp][js].y,
              joystick_state[gp][js].b[0],
              joystick_state[gp][js].b[1],
              joysticks_present[gp]);
#endif
    }

    for (int js = 0; js < joystick_get_max_joysticks(joystick_type[gp]); js++) {
        /* Slots driven by the automation virtual joystick keep their own state. */
        if (joystick_state[gp][js].automation_present)
            continue;

        int plat_nr = joystick_state[gp][js].plat_joystick_nr;

        /* A configured host pad that is not open (gone since start, or never
           there) has no live state to map, so it reads the same as no pad. */
        if (plat_nr && (plat_nr <= MAX_PLAT_JOYSTICKS) && sdl_joy[plat_nr - 1]) {
            int joystick_nr = joystick_state[gp][js].plat_joystick_nr - 1;

            for (int axis_nr = 0; axis_nr < joystick_get_axis_count(joystick_type[gp]); axis_nr++)
                joystick_state[gp][js].axis[axis_nr] = joystick_get_axis(joystick_nr, joystick_state[gp][js].axis_mapping[axis_nr],
                                                                         joystick_get_axis_rest(joystick_type[gp], axis_nr));

            for (int button_nr = 0; button_nr < joystick_get_button_count(joystick_type[gp]); button_nr++)
                joystick_state[gp][js].button[button_nr] = joystick_get_host_button(&plat_joystick_state[joystick_nr],
                                                                                joystick_state[gp][js].button_mapping[button_nr]);

            for (int pov_nr = 0; pov_nr < joystick_get_pov_count(joystick_type[gp]); pov_nr++) {
                int    x         = joystick_get_axis(joystick_nr, joystick_state[gp][js].pov_mapping[pov_nr][0], 0);
                int    y         = joystick_get_axis(joystick_nr, joystick_state[gp][js].pov_mapping[pov_nr][1], 0);
                double angle     = (atan2((double) y, (double) x) * 360.0) / (2 * M_PI);
                double magnitude = sqrt((double) x * (double) x + (double) y * (double) y);

                if (magnitude < 16384)
                    joystick_state[gp][js].pov[pov_nr] = -1;
                else
                    joystick_state[gp][js].pov[pov_nr] = ((int) angle + 90 + 360) % 360;
            }
        } else {
            for (int axis_nr = 0; axis_nr < joystick_get_axis_count(joystick_type[gp]); axis_nr++)
                joystick_state[gp][js].axis[axis_nr] = joystick_get_axis_rest(joystick_type[gp], axis_nr);

            for (int button_nr = 0; button_nr < joystick_get_button_count(joystick_type[gp]); button_nr++)
                joystick_state[gp][js].button[button_nr] = 0;

            for (int pov_nr = 0; pov_nr < joystick_get_pov_count(joystick_type[gp]); pov_nr++)
                joystick_state[gp][js].pov[pov_nr] = -1;
        }
    }
}

#ifdef _WIN32
void
win_joystick_handle(UNUSED(void *raw))
{
    /* Nothing to be done here, atleast currently */
}
#endif
