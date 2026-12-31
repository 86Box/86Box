/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          SDL2/SDL3 compatibility layer for the SDL frontend. Code in
 *          src/sdl is written against the SDL3 API and includes this
 *          header instead of <SDL3/SDL.h>; the ImGui backend sources
 *          must never include it.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef SDL_COMPAT_H
#define SDL_COMPAT_H

#ifndef __cplusplus
#    include <stdbool.h>
#endif

#ifdef USE_SDL2_LIB
#    include <SDL.h>
#    include <SDL_messagebox.h>
#else
#    include <SDL3/SDL.h>
#    include <SDL3/SDL_messagebox.h>
#endif

#ifdef USE_SDL2_LIB

/* ------------------------------------------------------------------ */
/*  SDL2: SDL3 names                                                   */
/* ------------------------------------------------------------------ */

typedef SDL_mutex SDL_Mutex;

/* SDL2's SDL_ThreadID is the function SDL3 calls SDL_GetCurrentThreadID, so
 * wrap it before taking the name for the type. */
static inline SDL_threadID
SDL_GetCurrentThreadID(void)
{
    return SDL_ThreadID();
}
#    define SDL_ThreadID SDL_threadID

static inline bool
SDL_SetCurrentThreadPriority(SDL_ThreadPriority priority)
{
    return SDL_SetThreadPriority(priority) == 0;
}

static inline bool
SDL_GL_DestroyContext(SDL_GLContext context)
{
    SDL_GL_DeleteContext(context);
    return true;
}

static inline bool
SDL_GetCurrentRenderOutputSize(SDL_Renderer *renderer, int *w, int *h)
{
    return SDL_GetRendererOutputSize(renderer, w, h) == 0;
}

/* SDL2 only has a global relative mouse mode; the window is ignored. */
static inline bool
SDL_SetWindowRelativeMouseMode(SDL_Window *window, bool enabled)
{
    (void) window;
    return SDL_SetRelativeMouseMode(enabled ? SDL_TRUE : SDL_FALSE) == 0;
}

/* SDL_GetWindowSizeInPixels appeared in SDL 2.26. Older versions fall back to
 * the GL drawable size, which is only right for OpenGL windows. */
#    if !SDL_VERSION_ATLEAST(2, 26, 0)
static inline void
SDL_GetWindowSizeInPixels(SDL_Window *window, int *w, int *h)
{
    SDL_GL_GetDrawableSize(window, w, h);
}
#    endif

/* Event types. */
#    define SDL_EVENT_QUIT                 SDL_QUIT
#    define SDL_EVENT_KEY_DOWN             SDL_KEYDOWN
#    define SDL_EVENT_KEY_UP               SDL_KEYUP
#    define SDL_EVENT_TEXT_EDITING         SDL_TEXTEDITING
#    define SDL_EVENT_TEXT_INPUT           SDL_TEXTINPUT
#    define SDL_EVENT_KEYMAP_CHANGED       SDL_KEYMAPCHANGED
#    define SDL_EVENT_MOUSE_MOTION         SDL_MOUSEMOTION
#    define SDL_EVENT_MOUSE_BUTTON_DOWN    SDL_MOUSEBUTTONDOWN
#    define SDL_EVENT_MOUSE_BUTTON_UP      SDL_MOUSEBUTTONUP
#    define SDL_EVENT_MOUSE_WHEEL          SDL_MOUSEWHEEL
#    define SDL_EVENT_FINGER_DOWN          SDL_FINGERDOWN
#    define SDL_EVENT_FINGER_UP            SDL_FINGERUP
#    define SDL_EVENT_FINGER_MOTION        SDL_FINGERMOTION
#    define SDL_EVENT_CLIPBOARD_UPDATE     SDL_CLIPBOARDUPDATE
#    define SDL_EVENT_DROP_FILE            SDL_DROPFILE
#    define SDL_EVENT_DROP_TEXT            SDL_DROPTEXT
#    define SDL_EVENT_DROP_BEGIN           SDL_DROPBEGIN
#    define SDL_EVENT_DROP_COMPLETE        SDL_DROPCOMPLETE
#    define SDL_EVENT_RENDER_TARGETS_RESET SDL_RENDER_TARGETS_RESET
#    define SDL_EVENT_RENDER_DEVICE_RESET  SDL_RENDER_DEVICE_RESET
#    define SDL_EVENT_USER                 SDL_USEREVENT

#    define SDL_KMOD_CTRL  KMOD_CTRL
#    define SDL_KMOD_SHIFT KMOD_SHIFT
#    define SDL_KMOD_ALT   KMOD_ALT
#    define SDL_KMOD_GUI   KMOD_GUI
#    define SDL_KMOD_NUM   KMOD_NUM

/*
 * SDL2 reports window events as one SDL_WINDOWEVENT type with a sub-event;
 * SDL3 gives each its own type. SDLCompat_GetEventType() translates them to
 * the values below, which lie above SDL2's 16-bit event type range so they
 * cannot clash with a real one. They only ever appear in what that function
 * returns, never in an SDL_Event, so the event itself can be handed on
 * (to ImGui, say) unchanged.
 */
#    define SDL_COMPAT_WINDOW_EVENT_BASE 0x10000u
#    define SDL_COMPAT_WINDOW_EVENT(ev)  (SDL_COMPAT_WINDOW_EVENT_BASE + (ev))

#    define SDL_EVENT_WINDOW_SHOWN              SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_SHOWN)
#    define SDL_EVENT_WINDOW_HIDDEN             SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_HIDDEN)
#    define SDL_EVENT_WINDOW_EXPOSED            SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_EXPOSED)
#    define SDL_EVENT_WINDOW_MOVED              SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_MOVED)
#    define SDL_EVENT_WINDOW_RESIZED            SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_RESIZED)
/* SDL2's SIZE_CHANGED is the closest match: it follows every size change. */
#    define SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_SIZE_CHANGED)
#    define SDL_EVENT_WINDOW_MINIMIZED          SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_MINIMIZED)
#    define SDL_EVENT_WINDOW_MAXIMIZED          SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_MAXIMIZED)
#    define SDL_EVENT_WINDOW_RESTORED           SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_RESTORED)
#    define SDL_EVENT_WINDOW_MOUSE_ENTER        SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_ENTER)
#    define SDL_EVENT_WINDOW_MOUSE_LEAVE        SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_LEAVE)
#    define SDL_EVENT_WINDOW_FOCUS_GAINED       SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_FOCUS_GAINED)
#    define SDL_EVENT_WINDOW_FOCUS_LOST         SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_FOCUS_LOST)
#    define SDL_EVENT_WINDOW_CLOSE_REQUESTED    SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_CLOSE)
#    define SDL_EVENT_WINDOW_HIT_TEST           SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_HIT_TEST)
#    define SDL_EVENT_WINDOW_ICCPROF_CHANGED    SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_ICCPROF_CHANGED)
#    define SDL_EVENT_WINDOW_DISPLAY_CHANGED    SDL_COMPAT_WINDOW_EVENT(SDL_WINDOWEVENT_DISPLAY_CHANGED)

/* Render driver names are capitalised differently. */
#    define SDL_COMPAT_RENDER_DRIVER_OPENGL "OpenGL"

/* The render rectangle type SDL_RenderTexture/SDL_RenderCopy take. */
typedef SDL_Rect SDLCompat_RenderRect;

#else /* SDL3 */

#    define SDL_COMPAT_RENDER_DRIVER_OPENGL "opengl"

typedef SDL_FRect SDLCompat_RenderRect;

#endif

/* ------------------------------------------------------------------ */
/*  Same name, different return convention: SDL3-style bool wrappers  */
/* ------------------------------------------------------------------ */

static inline bool
SDLCompat_Init(Uint32 flags)
{
#ifdef USE_SDL2_LIB
    return SDL_Init(flags) == 0;
#else
    return SDL_Init(flags);
#endif
}

/* True if the mutex was locked, false if it was busy (or on error). */
static inline bool
SDLCompat_TryLockMutex(SDL_Mutex *mutex)
{
#ifdef USE_SDL2_LIB
    return SDL_TryLockMutex(mutex) == 0;
#else
    return SDL_TryLockMutex(mutex);
#endif
}

static inline bool
SDLCompat_UpdateTexture(SDL_Texture *texture, const SDL_Rect *rect, const void *pixels, int pitch)
{
#ifdef USE_SDL2_LIB
    return SDL_UpdateTexture(texture, rect, pixels, pitch) == 0;
#else
    return SDL_UpdateTexture(texture, rect, pixels, pitch);
#endif
}

static inline bool
SDLCompat_ShowMessageBox(const SDL_MessageBoxData *data, int *button)
{
#ifdef USE_SDL2_LIB
    return SDL_ShowMessageBox(data, button) == 0;
#else
    return SDL_ShowMessageBox(data, button);
#endif
}

/* ------------------------------------------------------------------ */
/*  Events                                                             */
/* ------------------------------------------------------------------ */

/* The event's type, with SDL2 window events translated to the SDL3-style
 * SDL_EVENT_WINDOW_* values. The event itself is left untouched. */
static inline Uint32
SDLCompat_GetEventType(const SDL_Event *event)
{
#ifdef USE_SDL2_LIB
    if (event->type == SDL_WINDOWEVENT)
        return SDL_COMPAT_WINDOW_EVENT(event->window.event);
#endif
    return event->type;
}

static inline SDL_Scancode
SDLCompat_GetKeyScancode(const SDL_Event *event)
{
#ifdef USE_SDL2_LIB
    return event->key.keysym.scancode;
#else
    return event->key.scancode;
#endif
}

static inline SDL_Keycode
SDLCompat_GetKeycode(const SDL_Event *event)
{
#ifdef USE_SDL2_LIB
    return event->key.keysym.sym;
#else
    return event->key.key;
#endif
}

static inline SDL_Keymod
SDLCompat_GetKeyMod(const SDL_Event *event)
{
#ifdef USE_SDL2_LIB
    return (SDL_Keymod) event->key.keysym.mod;
#else
    return event->key.mod;
#endif
}

/* What the event's key gives with Shift. SDL2 can't tell, so a US layout is
 * assumed there; 0 for a key without a symbol of its own. */
static inline SDL_Keycode
SDLCompat_GetShiftedKeycode(const SDL_Event *event)
{
#ifdef USE_SDL2_LIB
    static const char keys[]    = "`1234567890-=[]\\;',./";
    static const char shifted[] = "~!@#$%^&*()_+{}|:\"<>?";
    const SDL_Keycode key       = event->key.keysym.sym;

    for (size_t i = 0; keys[i] != '\0'; i++) {
        if (key == (SDL_Keycode) keys[i])
            return (SDL_Keycode) shifted[i];
    }
    return 0;
#else
    return SDL_GetKeyFromScancode(event->key.scancode, SDL_KMOD_SHIFT, false);
#endif
}

static inline bool
SDLCompat_OpenURL(const char *url)
{
#ifdef USE_SDL2_LIB
    return SDL_OpenURL(url) == 0;
#else
    return SDL_OpenURL(url);
#endif
}

static inline bool
SDLCompat_IsKeyDown(const SDL_Event *event)
{
#ifdef USE_SDL2_LIB
    return event->key.state == SDL_PRESSED;
#else
    return event->key.down;
#endif
}

static inline bool
SDLCompat_IsButtonDown(const SDL_Event *event)
{
#ifdef USE_SDL2_LIB
    return event->button.state == SDL_PRESSED;
#else
    return event->button.down;
#endif
}

/* ------------------------------------------------------------------ */
/*  Timers                                                             */
/* ------------------------------------------------------------------ */

/* SDL3's timer callback signature; SDL2 gets a trampoline. */
typedef Uint32 (*SDLCompat_TimerCallback)(void *userdata, SDL_TimerID timer_id, Uint32 interval);

#ifdef USE_SDL2_LIB
typedef struct SDLCompat_Timer {
    SDLCompat_TimerCallback callback;
    void                   *userdata;
    SDL_TimerID             id;
} SDLCompat_Timer;

static inline Uint32 SDLCALL
SDLCompat_TimerTrampoline(Uint32 interval, void *param)
{
    SDLCompat_Timer *timer = (SDLCompat_Timer *) param;
    Uint32           next  = timer->callback(timer->userdata, timer->id, interval);

    /* Returning 0 cancels the timer, so its state is no longer needed. */
    if (next == 0)
        SDL_free(timer);
    return next;
}
#endif

/* Timers removed with SDL_RemoveTimer() leak a few bytes on SDL2. */
static inline SDL_TimerID
SDLCompat_AddTimer(Uint32 interval, SDLCompat_TimerCallback callback, void *userdata)
{
#ifdef USE_SDL2_LIB
    SDLCompat_Timer *timer = (SDLCompat_Timer *) SDL_malloc(sizeof(SDLCompat_Timer));

    if (timer == NULL)
        return 0;
    timer->callback = callback;
    timer->userdata = userdata;
    timer->id       = 0;
    timer->id       = SDL_AddTimer(interval, SDLCompat_TimerTrampoline, timer);
    if (timer->id == 0)
        SDL_free(timer);
    return timer->id;
#else
    return SDL_AddTimer(interval, callback, userdata);
#endif
}

/* ------------------------------------------------------------------ */
/*  Windows                                                            */
/* ------------------------------------------------------------------ */

static inline void
SDLCompat_GetVersion(int *major, int *minor, int *patch)
{
#ifdef USE_SDL2_LIB
    SDL_version ver;

    SDL_GetVersion(&ver);
    *major = ver.major;
    *minor = ver.minor;
    *patch = ver.patch;
#else
    const int ver = SDL_GetVersion();

    *major = SDL_VERSIONNUM_MAJOR(ver);
    *minor = SDL_VERSIONNUM_MINOR(ver);
    *patch = SDL_VERSIONNUM_MICRO(ver);
#endif
}

/*
 * SDL2 places a window when creating it; SDL3 creates it unplaced, and
 * SDLCompat_PlaceWindow() moves it once it has its final size. Call both:
 * each is a no-op on the version that does the work in the other.
 */
static inline SDL_Window *
SDLCompat_CreateWindow(const char *title, int x, int y, int w, int h, Uint64 flags)
{
#ifdef USE_SDL2_LIB
    return SDL_CreateWindow(title, x, y, w, h, (Uint32) flags);
#else
    (void) x;
    (void) y;
    return SDL_CreateWindow(title, w, h, (SDL_WindowFlags) flags);
#endif
}

static inline void
SDLCompat_PlaceWindow(SDL_Window *window, int x, int y)
{
#ifdef USE_SDL2_LIB
    (void) window;
    (void) x;
    (void) y;
#else
    SDL_SetWindowPosition(window, x, y);
#endif
}

/*
 * Enter or leave fullscreen. SDL2 picks the kind here: exclusive uses the
 * window's display mode, otherwise it is borderless at the desktop mode
 * (FULLSCREEN_DESKTOP). SDL3 takes that from the window's fullscreen mode
 * instead (SDLCompat_SetWindowFullscreenMode()), so ignores exclusive.
 */
static inline bool
SDLCompat_SetWindowFullscreen(SDL_Window *window, bool fullscreen, bool exclusive)
{
#ifdef USE_SDL2_LIB
    Uint32 flags = 0;

    if (fullscreen)
        flags = exclusive ? SDL_WINDOW_FULLSCREEN : SDL_WINDOW_FULLSCREEN_DESKTOP;
    return SDL_SetWindowFullscreen(window, flags) == 0;
#else
    (void) exclusive;
    return SDL_SetWindowFullscreen(window, fullscreen);
#endif
}

/* The desktop mode of the display the window is on (SDL2: falls back to
 * the first display if that can't be told). */
static inline bool
SDLCompat_GetWindowDesktopMode(SDL_Window *window, SDL_DisplayMode *mode)
{
#ifdef USE_SDL2_LIB
    int display = SDL_GetWindowDisplayIndex(window);

    if (display < 0)
        display = 0;
    return SDL_GetDesktopDisplayMode(display, mode) == 0;
#else
    const SDL_DisplayMode *dm = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window));

    if (dm == NULL)
        return false;
    *mode = *dm;
    return true;
#endif
}

/* The mode the window uses when exclusive fullscreen. Fails on SDL3 when it
 * has none, i.e. its fullscreen is borderless at the desktop mode. */
static inline bool
SDLCompat_GetWindowFullscreenMode(SDL_Window *window, SDL_DisplayMode *mode)
{
#ifdef USE_SDL2_LIB
    return SDL_GetWindowDisplayMode(window, mode) == 0;
#else
    const SDL_DisplayMode *dm = SDL_GetWindowFullscreenMode(window);

    if (dm == NULL)
        return false;
    *mode = *dm;
    return true;
#endif
}

static inline bool
SDLCompat_SetWindowFullscreenMode(SDL_Window *window, const SDL_DisplayMode *mode)
{
#ifdef USE_SDL2_LIB
    return SDL_SetWindowDisplayMode(window, mode) == 0;
#else
    return SDL_SetWindowFullscreenMode(window, mode);
#endif
}

/* Whether the window's fullscreen is (or would be) borderless at the desktop
 * mode. SDL2 checks the window's current state, SDL3 its fullscreen mode. */
static inline bool
SDLCompat_IsWindowFullscreenDesktop(SDL_Window *window)
{
#ifdef USE_SDL2_LIB
    return (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
#else
    return SDL_GetWindowFullscreenMode(window) == NULL;
#endif
}

/* ------------------------------------------------------------------ */
/*  Rendering                                                          */
/* ------------------------------------------------------------------ */

/* SDL2: prefer the first accelerated render driver. SDL3 already does. */
static inline void
SDLCompat_SelectBestHWDriver(void)
{
#ifdef USE_SDL2_LIB
    SDL_RendererInfo info;

    for (int i = 0; i < SDL_GetNumRenderDrivers(); ++i) {
        SDL_GetRenderDriverInfo(i, &info);
        if (info.flags & SDL_RENDERER_ACCELERATED) {
            SDL_SetHint(SDL_HINT_RENDER_DRIVER, info.name);
            return;
        }
    }
#endif
}

/* SDL2: an accelerated renderer, falling back to the software one. */
static inline SDL_Renderer *
SDLCompat_CreateRenderer(SDL_Window *window)
{
#ifdef USE_SDL2_LIB
    SDL_Renderer *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);

    if (renderer == NULL) {
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "");
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    }
    return renderer;
#else
    return SDL_CreateRenderer(window, NULL);
#endif
}

/* SDL3: no blending, and the scale filter. SDL2 leaves the texture as
 * created and takes the filter from SDLCompat_SetRenderScaleHint(). */
static inline void
SDLCompat_SetupTexture(SDL_Texture *texture, bool linear)
{
#ifdef USE_SDL2_LIB
    (void) texture;
    (void) linear;
#else
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
    SDL_SetTextureScaleMode(texture, linear ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
#endif
}

/* SDL2: the scale filter for textures created from now on. SDL3 has no such
 * hint and sets it per texture in SDLCompat_SetupTexture(). */
static inline void
SDLCompat_SetRenderScaleHint(bool linear)
{
#ifdef USE_SDL2_LIB
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, linear ? "1" : "0");
#else
    (void) linear;
#endif
}

static inline bool
SDLCompat_RenderTexture(SDL_Renderer *renderer, SDL_Texture *texture,
                        const SDLCompat_RenderRect *src, const SDLCompat_RenderRect *dst)
{
#ifdef USE_SDL2_LIB
    return SDL_RenderCopy(renderer, texture, src, dst) == 0;
#else
    return SDL_RenderTexture(renderer, texture, src, dst);
#endif
}

/* ------------------------------------------------------------------ */
/*  Message boxes                                                      */
/* ------------------------------------------------------------------ */

static inline void
SDLCompat_SetMessageBoxButtonID(SDL_MessageBoxButtonData *button, int id)
{
#ifdef USE_SDL2_LIB
    button->buttonid = id;
#else
    button->buttonID = id;
#endif
}

#endif /* SDL_COMPAT_H */
