/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Define the various UI functions.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2017-2019 Fred N. van Kempen.
 */
#ifndef EMU_UI_H
#define EMU_UI_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Message Box functions. */
#define MBX_INFO        1
#define MBX_ERROR       2
#define MBX_QUESTION    3
#define MBX_QUESTION_YN 4 /* Yes and No: ui_msgbox*() returns 1 for Yes */
#define MBX_QUESTION_OK 8
#define MBX_QMARK       0x10
#define MBX_WARNING     0x20
#define MBX_FATAL       0x40

struct monitor_t;

extern int ui_msgbox(int flags, char *message);
extern int ui_msgbox_header(int flags, char *header, char *message);
/* Asks for the passphrase of an encrypted disk image; returns its length
   in bytes (not NUL-terminated), or -1 if the user cancels. Any thread. */
extern int ui_ask_passphrase(const char *image, char *buffer, size_t size);
/* Configuration loading supplies names and categories; the UI owns all text. */
typedef struct ui_unsupported_hardware_t {
    int  kind;
    char name[160];
} ui_unsupported_hardware_t;
extern int ui_confirm_unsupported_hardware(const ui_unsupported_hardware_t *items, int count, int machine_missing);

/* Block until poll(arg) reaches total, keeping the UI responsive with a
   progress display where the frontend has one. poll returns the
   current count and must be callable from any thread. Intended for long
   one-time device work (cold shader compile) that would otherwise
   freeze the event loop; the display only appears if the wait is still
   running after a short grace period. */
extern void ui_progress_wait(const char *message, int total,
                             int (*poll)(void *arg), void *arg);

/* Status Bar functions. */
#define SB_ICON_WIDTH 24
#define SB_CASSETTE   0x00
#define SB_CARTRIDGE  0x10
#define SB_FLOPPY     0x20
#define SB_CDROM      0x30
#define SB_RDISK      0x40
#define SB_MO         0x50
#define SB_TAPE       0x60
#define SB_HDD        0x70
#define SB_NETWORK    0x80
#define SB_SOUND      0x90
#define SB_TEXT       0xA0
#define SB_MD         0xB0

extern void  ui_emu_status(int speed_percent);

/* ui_notify() events; posted from any thread, handled on the UI thread. */
#define UI_NOTIFY_RUN_STATE  1 /* see runctl.h */
#define UI_NOTIFY_SPEED      2 /* runctl_speed() has a new value */
#define UI_NOTIFY_INDICATORS 3 /* an indicator's empty or write protect state changed; see indicator.h */
#define UI_NOTIFY_MEDIA      4 /* a removable drive changed; see media.h */
extern void  ui_notify(int what);
extern void  ui_hard_reset_completed(void);
extern void  ui_init_monitor(struct monitor_t *monitor);
extern void  ui_deinit_monitor(struct monitor_t *monitor);
extern void  ui_sb_set_ready(int ready);
extern void  ui_sb_update_panes(void);
extern void  ui_sb_update_text(void);
extern void  ui_sb_update_tip(int meaning);
extern void  ui_sb_update_icon(int tag, int active);
extern void  ui_sb_update_icon_write(int tag, int write);
extern void  ui_sb_update_icon_state(int tag, int state);
extern void  ui_sb_update_icon_wp(int tag, int state);
extern void  ui_sb_set_text(char *str);
extern void  ui_sb_bugui(char *str);
extern void  ui_sb_mt32lcd(char *str);

extern void     ui_update_force_interpreter(void);

#ifdef __cplusplus
}
#endif

#endif /*EMU_UI_H*/
