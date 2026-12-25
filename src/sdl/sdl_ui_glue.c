#include "sdl_compat.h"

#include <stdarg.h>
#include <stdio.h>

#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include <86box/version.h>

#include "sdl_osd.h"
#ifdef USE_SDL_IMGUI_UI
#    include "sdl_ui_modal.h"
#    include "sdl_ui_sbar.h"
#endif

int
ui_msgbox(int flags, char *message)
{
    return ui_msgbox_header(flags, NULL, message);
}

void
ui_progress_wait(UNUSED(const char *message), int total, int (*poll)(void *arg), void *arg)
{
    while (poll(arg) < total)
        SDL_Delay(50);
}

int
ui_msgbox_header(int flags, char *header, char *message)
{
    SDL_MessageBoxData       msgdata;
    SDL_MessageBoxButtonData msgbtn;

    if (!header) {
        if (flags & MBX_FATAL)
            header = "Fatal error";
        else if (flags & MBX_ERROR)
            header = "Error";
        else
            header = EMU_NAME;
    }

#ifdef USE_SDL_IMGUI_UI
    /* A native box is for when the UI can't show one: before it is set up,
       after it is gone, and for a fatal error. */
    int result = 0;
    if (sdl_ui_modal_msgbox(flags, header, message, &result))
        return result;
#endif

    SDLCompat_SetMessageBoxButtonID(&msgbtn, 1);
    msgbtn.text     = "OK";
    msgbtn.flags    = 0;
    memset(&msgdata, 0, sizeof(SDL_MessageBoxData));
    msgdata.numbuttons = 1;
    msgdata.buttons    = &msgbtn;

    /* Yes returns 1, No 0, as the default. */
    SDL_MessageBoxButtonData yesno[2];
    if (flags & MBX_QUESTION_YN) {
        memset(yesno, 0, sizeof(yesno));
        SDLCompat_SetMessageBoxButtonID(&yesno[0], 0);
        SDLCompat_SetMessageBoxButtonID(&yesno[1], 1);
        yesno[0].text      = "No";
        yesno[0].flags     = SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
        yesno[1].text      = "Yes";
        msgdata.numbuttons = 2;
        msgdata.buttons    = yesno;
    }
    int msgflags       = 0;
    if ((flags & MBX_ERROR) || (flags & MBX_FATAL))
        msgflags |= SDL_MESSAGEBOX_ERROR;
    else if (flags & MBX_WARNING)
        msgflags |= SDL_MESSAGEBOX_WARNING;
    else
        msgflags |= SDL_MESSAGEBOX_INFORMATION;
    msgdata.flags   = msgflags;
    int button      = 0;
    msgdata.title   = header;
    msgdata.message = message;
    SDLCompat_ShowMessageBox(&msgdata, &button);
    return button;
}

/* snprintf returns the length it would have written, even when truncated. */
static void
ui_msg_append(char *message, size_t size, size_t *len, const char *format, ...)
{
    va_list args;
    int     written;

    if (*len >= size - 1)
        return;

    va_start(args, format);
    written = vsnprintf(message + *len, size - *len, format, args);
    va_end(args);

    if (written > 0)
        *len = ((size_t) written < size - *len) ? *len + written : size - 1;
}

int
ui_confirm_unsupported_hardware(const ui_unsupported_hardware_t *items, int count, int machine_missing)
{
    char   message[2048];
    size_t len = 0;

    if (count <= 0)
        return 1;

    message[0] = '\0';
    ui_msg_append(message, sizeof(message), &len, "%s\n\n", plat_get_string(STRING_UNSUPPORTED_TEXT));
    /* Show six names in full; for larger lists show five and the remainder. */
    const int listed = count <= 6 ? count : 5;
    for (int i = 0; i < listed; i++) {
        ui_msg_append(message, sizeof(message), &len, plat_get_string(items[i].kind), items[i].name);
        ui_msg_append(message, sizeof(message), &len, "\n");
    }
    if (count > listed) {
        ui_msg_append(message, sizeof(message), &len, plat_get_string(STRING_UNSUPPORTED_OTHERS), count - listed);
        ui_msg_append(message, sizeof(message), &len, "\n");
    }

    const int explanation = !machine_missing ? STRING_UNSUPPORTED_REMOVE :
                            count > 1 ? STRING_UNSUPPORTED_REPLACE_REMOVE : STRING_UNSUPPORTED_REPLACE;
    ui_msg_append(message, sizeof(message), &len, "\n%s\n\n%s", plat_get_string(explanation),
                  plat_get_string(STRING_UNSUPPORTED_CONTINUE));

    return ui_msgbox_header(MBX_WARNING | MBX_QUESTION_YN, plat_get_string(STRING_UNSUPPORTED_TITLE), message) == 1;
}

void
ui_sb_update_tip(UNUSED(int arg))
{
    /* No-op. */
}

void
ui_sb_update_panes(void)
{
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_sbar_update_panes();
#endif
}

void
ui_sb_update_text(void)
{
    /* No-op. */
}

void
ui_sb_set_text(UNUSED(char *wstr))
{
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_sbar_set_text(SDL_UI_SBAR_TEXT_STATUS, wstr);
#endif
}

void
ui_sb_bugui(UNUSED(char *str))
{
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_sbar_set_text(SDL_UI_SBAR_TEXT_BUGUI, str);
#endif
}

void
ui_sb_set_ready(UNUSED(int ready))
{
#ifdef USE_SDL_IMGUI_UI
    /* As in Qt: not ready clears the debug and status texts. */
    if (ready == 0) {
        sdl_ui_sbar_set_text(SDL_UI_SBAR_TEXT_BUGUI, NULL);
        sdl_ui_sbar_set_text(SDL_UI_SBAR_TEXT_STATUS, NULL);
    }
#endif
}

void
ui_sb_mt32lcd(UNUSED(char *str))
{
#ifdef USE_SDL_IMGUI_UI
    sdl_ui_sbar_set_text(SDL_UI_SBAR_TEXT_MT32LCD, str);
#endif
}

extern void update_mouse_msg(void);
void
ui_hard_reset_completed(void)
{
    update_mouse_msg();
}

void
ui_update_force_interpreter(void)
{
    /* No-op. */
}
