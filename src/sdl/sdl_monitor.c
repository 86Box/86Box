#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>

#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/plat_dynld.h>
#include <86box/cdrom.h>
#include <86box/media.h>
#include <86box/version.h>
#include <86box/video.h>

#include "sdl_monitor.h"

#if ENABLE_READLINE
static char *(*f_readline)(const char *)          = NULL;
static int (*f_add_history)(const char *)         = NULL;
static void (*f_rl_callback_handler_remove)(void) = NULL;

static void *libedit_handle       = NULL;
static dllimp_t libedit_imports[] = {
    // clang-format off
    { "readline",                   &f_readline },
    { "add_history",                &f_add_history },
    { "rl_callback_handler_remove", &f_rl_callback_handler_remove },
    { NULL, NULL }
    // clang-format on
};
#endif

extern int exit_event, fullscreen_pending;

void
monitor_init(void)
{
#if ENABLE_READLINE
    libedit_handle = dynld_module(LIBEDIT_LIBRARY, libedit_imports);

    if (!libedit_handle) {
        f_readline                   = NULL;
        f_add_history                = NULL;
        f_rl_callback_handler_remove = NULL;

        fprintf(stderr, "sdl_monitor: couldn't load " LIBEDIT_LIBRARY ", line editing will be limited.\n");
    }
#endif
}

void
monitor_close(void)
{
#if ENABLE_READLINE
    if (f_rl_callback_handler_remove)
        f_rl_callback_handler_remove();
#endif
}

/* Says why a media command did nothing. */
static void
monitor_media_result(media_result_t ret)
{
    switch (ret) {
        case MEDIA_OK:
            break;
        case MEDIA_ERR_INVALID:
            printf("No such drive.\n");
            break;
        case MEDIA_ERR_NO_DEVICE:
            printf("The drive is not attached.\n");
            break;
        case MEDIA_ERR_FOLDER:
            printf("Could not build an image from the folder or archive.\n");
            break;
        case MEDIA_ERR_LOAD:
            printf("Could not load the image.\n");
            break;
        case MEDIA_ERR_NO_ADJACENT:
            printf("There is no next or previous image.\n");
            break;
        case MEDIA_ERR_PLAYLIST:
            printf("Could not read the playlist, or it lists no images.\n");
            break;
        default:
            printf("The operation failed.\n");
            break;
    }
}

static bool
monitor_process_media_command(uint8_t *id, char *fn, uint8_t *wp, char **xargv, int cmdargc)
{
    bool err = false;

    *id = atoi(xargv[1]);

    if (xargv[2][0] == '\'' || xargv[2][0] == '"') {
        for (int curarg = 2; curarg < cmdargc; curarg++) {
            if (strlen(fn) + strlen(xargv[curarg]) >= PATH_MAX) {
                err = true;
                fprintf(stderr, "Path name too long.\n");
            }

            strcat(fn, xargv[curarg] + (xargv[curarg][0] == '\'' || xargv[curarg][0] == '"'));

            if (fn[strlen(fn) - 1] == '\'' || fn[strlen(fn) - 1] == '"') {
                if (curarg + 1 < cmdargc && wp)
                    *wp = atoi(xargv[curarg + 1]);
                break;
            }

            strcat(fn, " ");
        }
    } else {
        if (strlen(xargv[2]) < PATH_MAX) {
            strcpy(fn, xargv[2]);
            if (wp) *wp = atoi(xargv[3]);
        } else {
            fprintf(stderr, "Path name too long.\n");
            err = true;
        }
    }

    if (fn[strlen(fn) - 1] == '\'' || fn[strlen(fn) - 1] == '"')
        fn[strlen(fn) - 1] = '\0';

    return err;
}

// From musl.
static char *
local_strsep(char **str, const char *sep)
{
    char *s = *str;
    char *end;

    if (!s)
        return NULL;
    end = s + strcspn(s, sep);
    if (*end)
        *end++ = 0;
    else
        end = 0;
    *str = end;

    return s;
}

void
monitor_execute_line(char *line)
{
    if (line) {
        char *xargv[512];
        int   cmdargc = 0;
        char *linecpy, *linespn;

        linecpy = linespn                 = strdup(line);
        linecpy[strcspn(linecpy, "\r\n")] = 0;

        if (!linecpy) {
            return;
        }

#if ENABLE_READLINE
        if (f_add_history)
            f_add_history(linecpy);
#endif

        memset(xargv, 0, sizeof(xargv));
        while (1) {
            xargv[cmdargc++] = local_strsep(&linespn, " ");
            if (xargv[cmdargc - 1] == NULL || cmdargc >= 512)
                break;
        }
        cmdargc--;
        if (strncasecmp(xargv[0], "help", 4) == 0) {
            printf(
                "fddload <id> <filename> <wp> - Load floppy disk image into drive <id>.\n"
                "cdload <id> <filename> - Load CD-ROM image into drive <id>.\n"
                "rdiskload <id> <filename> <wp> - Load removable disk image into removable disk drive <id>.\n"
                "cartload <id> <filename> <wp> - Load cartridge image into cartridge drive <id>.\n"
                "moload <id> <filename> <wp> - Load MO image into MO drive <id>.\n\n"
                "tapeload <id> <filename> <wp> - Load tape image into tape drive <id>.\n\n"
                "fddeject <id> - eject disk from floppy drive <id>.\n"
                "cdeject <id> - eject disc from CD-ROM drive <id>.\n"
                "rdiskeject <id> - eject removable disk image from removable disk drive <id>.\n"
                "carteject <id> - eject cartridge from drive <id>.\n"
                "moeject <id> - eject image from MO drive <id>.\n\n"
                "tapeeject <id> - eject image from tape drive <id>.\n\n"
                "hardreset - hard reset the emulated system.\n"
                "pause - pause the the emulated system.\n"
                "fastfwd - toggle fast forward.\n"
                "screenshot - save a screenshot.\n"
                "fullscreen - toggle fullscreen.\n"
                "version - print version and license information.\n"
                "exit - exit " EMU_NAME ".\n");
        } else if (strncasecmp(xargv[0], "exit", 4) == 0) {
            exit_event = 1;
        } else if (strncasecmp(xargv[0], "version", 7) == 0) {
#ifndef EMU_GIT_HASH
#    define EMU_GIT_HASH "0000000"
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#    define ARCH_STR "arm64"
#elif defined(__loongarch_lp64)
#    define ARCH_STR "loongarch64"
#elif defined(__x86_64) || defined(__x86_64__) || defined(__amd64) || defined(_M_X64)
#    define ARCH_STR "x86_64"
#else
#    define ARCH_STR "unknown arch"
#endif

#ifdef USE_DYNAREC
#    define DYNAREC_STR ""
#else
#    define DYNAREC_STR ", no dynarec"
#endif

            printf(
                "%s v%s [%s] [%s%s]\n\n"
                "An emulator of old computers\n"
                "Authors: Miran Grča (OBattler), RichardG867, Jasmine Iwanek, TC1995, coldbrewed, Teemu Korhonen (Manaatti), "
                "Joakim L. Gilje, Adrien Moulin (elyosh), Daniel Balsom (gloriouscow), Cacodemon345, Fred N. van Kempen (waltje), "
                "Tiseno100, reenigne, and others.\n"
                "With previous core contributions from Sarah Walker, leilei, JohnElliott, greatpsycho, and others.\n\n"
                "Released under the GNU General Public License version 2 or later. See LICENSE for more information.\n",
                EMU_NAME, EMU_VERSION_FULL, EMU_GIT_HASH, ARCH_STR, DYNAREC_STR);
        } else if (strncasecmp(xargv[0], "fullscreen", 10) == 0) {
            video_fullscreen   = video_fullscreen ? 0 : 1;
            fullscreen_pending = 1;
        } else if (strncasecmp(xargv[0], "screenshot", 10) == 0) {
            startblit();
            ++video_primary_monitor->mon_screenshots_raw;
            endblit();
            device_force_redraw();
        } else if (strncasecmp(xargv[0], "pause", 5) == 0) {
            run_status_t st;
            runctl_status(&st);
            if (!runctl_can_toggle_pause(&st))
                printf("Pause is controlled by automation or the debugger.\n");
            else {
                runctl_toggle_pause();
                printf("%s", dopause ? "Paused.\n" : "Unpaused.\n");
            }
        } else if (strncasecmp(xargv[0], "fastfwd", 7) == 0) {
            run_status_t st;
            runctl_status(&st);
            if (!runctl_can_toggle_fast_forward(&st))
                printf("Fast forward is controlled by automation.\n");
            else {
                runctl_toggle_fast_forward();
                printf("%s", (runctl_mode() == RUN_MODE_FAST) ? "Fast forward on.\n" : "Fast forward off.\n");
            }
        } else if (strncasecmp(xargv[0], "hardreset", 9) == 0) {
            pc_reset_hard();
        } else if (strncasecmp(xargv[0], "cdload", 6) == 0 && cmdargc >= 3) {
            uint8_t id;
            bool    err = false;
            char    fn[PATH_MAX];

            if (!xargv[2] || !xargv[1]) {
                free(linecpy);
                return;
            }
            err =  monitor_process_media_command(&id, fn, NULL, xargv, cmdargc);
            if (!err) {

                if (fn[strlen(fn) - 1] == '\''
                    || fn[strlen(fn) - 1] == '"')
                    fn[strlen(fn) - 1] = '\0';
                printf("Inserting disc into CD-ROM drive %hhu: %s\n", id, fn);
                monitor_media_result(media_mount(MEDIA_CDROM, id, fn, 0, NULL));
            }
        } else if (strncasecmp(xargv[0], "fddeject", 8) == 0 && cmdargc >= 2) {
            monitor_media_result(media_eject(MEDIA_FLOPPY, atoi(xargv[1])));
        } else if (strncasecmp(xargv[0], "cdeject", 7) == 0 && cmdargc >= 2) {
            monitor_media_result(media_eject(MEDIA_CDROM, atoi(xargv[1])));
        } else if (strncasecmp(xargv[0], "moeject", 7) == 0 && cmdargc >= 2) {
            monitor_media_result(media_eject(MEDIA_MO, atoi(xargv[1])));
        } else if (strncasecmp(xargv[0], "carteject", 9) == 0 && cmdargc >= 2) {
            monitor_media_result(media_eject(MEDIA_CARTRIDGE, atoi(xargv[1])));
        } else if (strncasecmp(xargv[0], "rdiskeject", 10) == 0 && cmdargc >= 2) {
            monitor_media_result(media_eject(MEDIA_RDISK, atoi(xargv[1])));
        } else if (strncasecmp(xargv[0], "tapeeject", 9) == 0 && cmdargc >= 2) {
            monitor_media_result(media_eject(MEDIA_TAPE, atoi(xargv[1])));
        } else if (strncasecmp(xargv[0], "fddload", 7) == 0 && cmdargc >= 4) {
            uint8_t id;
            uint8_t wp;
            bool    err = false;
            char    fn[PATH_MAX];

            memset(fn, 0, sizeof(fn));

            if (!xargv[2] || !xargv[1]) {
                free(linecpy);
                return;
            }
            err = monitor_process_media_command(&id, fn, &wp, xargv, cmdargc);
            if (!err) {
                if (fn[strlen(fn) - 1] == '\''
                    || fn[strlen(fn) - 1] == '"')
                    fn[strlen(fn) - 1] = '\0';
                printf("Inserting disk into floppy drive %c: %s\n", id + 'A', fn);
                monitor_media_result(media_mount(MEDIA_FLOPPY, id, fn, wp, NULL));
            }
        } else if (strncasecmp(xargv[0], "moload", 6) == 0 && cmdargc >= 4) {
            uint8_t id;
            uint8_t wp;
            bool    err = false;
            char    fn[PATH_MAX];

            memset(fn, 0, sizeof(fn));

            if (!xargv[2] || !xargv[1]) {
                free(linecpy);
                return;
            }
            err = monitor_process_media_command(&id, fn, &wp, xargv, cmdargc);
            if (!err) {
                if (fn[strlen(fn) - 1] == '\''
                    || fn[strlen(fn) - 1] == '"')
                    fn[strlen(fn) - 1] = '\0';
                printf("Inserting into mo drive %hhu: %s\n", id, fn);
                monitor_media_result(media_mount(MEDIA_MO, id, fn, wp, NULL));
            }
        } else if (strncasecmp(xargv[0], "cartload", 8) == 0 && cmdargc >= 4) {
            uint8_t id;
            uint8_t wp;
            bool    err = false;
            char    fn[PATH_MAX];

            memset(fn, 0, sizeof(fn));

            if (!xargv[2] || !xargv[1]) {
                free(linecpy);
                return;
            }
            err = monitor_process_media_command(&id, fn, &wp, xargv, cmdargc);
            if (!err) {
                if (fn[strlen(fn) - 1] == '\''
                    || fn[strlen(fn) - 1] == '"')
                    fn[strlen(fn) - 1] = '\0';
                printf("Inserting tape into cartridge holder %hhu: %s\n", id, fn);
                monitor_media_result(media_mount(MEDIA_CARTRIDGE, id, fn, wp, NULL));
            }
        } else if (strncasecmp(xargv[0], "rdiskload", 9) == 0 && cmdargc >= 4) {
            uint8_t id;
            uint8_t wp;
            bool    err = false;
            char    fn[PATH_MAX];

            memset(fn, 0, sizeof(fn));

            if (!xargv[2] || !xargv[1]) {
                free(linecpy);
                return;
            }
            err = monitor_process_media_command(&id, fn, &wp, xargv, cmdargc);
            if (!err) {
                if (fn[strlen(fn) - 1] == '\''
                    || fn[strlen(fn) - 1] == '"')
                    fn[strlen(fn) - 1] = '\0';
                printf("Inserting disk into removable disk drive %c: %s\n", id + 'A', fn);
                monitor_media_result(media_mount(MEDIA_RDISK, id, fn, wp, NULL));
            }
        } else if (strncasecmp(xargv[0], "tapeload", 8) == 0 && cmdargc >= 4) {
            uint8_t id;
            uint8_t wp;
            bool    err = false;
            char    fn[PATH_MAX];

            memset(fn, 0, sizeof(fn));

            if (!xargv[2] || !xargv[1]) {
                free(linecpy);
                return;
            }
            err = monitor_process_media_command(&id, fn, &wp, xargv, cmdargc);
            if (!err) {
                if (fn[strlen(fn) - 1] == '\''
                    || fn[strlen(fn) - 1] == '"')
                    fn[strlen(fn) - 1] = '\0';
                printf("Inserting disk into tape drive %c: %s\n", id + 'A', fn);
                monitor_media_result(media_mount(MEDIA_TAPE, id, fn, wp, NULL));
            }
        }
        free(linecpy);
    }
}

void
monitor_thread(UNUSED(void *param))
{
#if !defined(USE_CLI)
    if (isatty(fileno(stdin)) && isatty(fileno(stdout))) {
        char  *line = NULL;

        printf(EMU_NAME " monitor console.\n");
        while (!exit_event) {
            if (feof(stdin))
                break;

#    ifdef ENABLE_READLINE
            if (f_readline) {
                line = f_readline("(" EMU_NAME ") ");
                monitor_execute_line(line);
                free(line);
            } else {
#    endif
                char tmp[1024] = { 0 };

                printf("(" EMU_NAME ") ");
                line = fgets(tmp, sizeof(tmp), stdin);

                monitor_execute_line(line);
#    ifdef ENABLE_READLINE
            }
#    endif
            line = NULL;
        }
    }
#endif
}
