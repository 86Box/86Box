/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common cartridge slot state and media interface.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2021 Miran Grca.
 */
#include <wchar.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/machine.h>
#include <86box/cartridge.h>
#include <86box/fat_image.h>
#include <86box/media.h>
#include <86box/runctl.h>

#ifdef ENABLE_CART_MEDIA_LOG
int cart_media_do_log = ENABLE_CART_MEDIA_LOG;

static void
cart_media_log(const char *fmt, ...)
{
    va_list ap;

    if (cart_media_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cart_media_log(fmt, ...)
#endif

char  cart_fns[CART_NUM][MAX_IMAGE_PATH_LEN];
char *cart_image_history[CART_NUM][CART_IMAGE_HISTORY];

static const cart_backend_t *
cart_current_backend(void)
{
    return machine_is_mindset(machine) ? &cart_mindset_backend : &cart_pcjr_backend;
}

static void
cart_load_error(int drive, const char *fn)
{
    cart_media_log("Cartridge: could not load '%s'\n", fn);
    memset(cart_fns[drive], 0, sizeof(cart_fns[drive]));
    ui_sb_update_icon_state(SB_CARTRIDGE | drive, 1);
}

static void
cart_load_common(int drive, const char *fn, uint8_t hard_reset)
{
    const cart_backend_t *backend = cart_current_backend();

    if (drive < 0 || drive >= CART_NUM || !fn || !fn[0])
        return;

    cart_media_log("Cartridge: loading drive %d with '%s'\n", drive, fn);

    if (strlen(fn) >= sizeof(cart_fns[drive])) {
        backend->close(drive);
        cart_load_error(drive, fn);
    } else if (backend->load(drive, fn))
        memmove(cart_fns[drive], fn, strlen(fn) + 1);
    else
        cart_load_error(drive, fn);

    /* Inserting or removing a cartridge resets both PCjr and JX. */
    if (!hard_reset)
        resetx86();
}

void
cart_load(int drive, char *fn)
{
    cart_load_common(drive, fn, 0);
}

void
cart_close(int drive)
{
    if (drive < 0 || drive >= CART_NUM)
        return;

    cart_media_log("Cartridge: closing drive %d\n", drive);

    cart_current_backend()->close(drive);
    cart_fns[drive][0] = 0;
    ui_sb_update_icon_state(SB_CARTRIDGE | drive, 1);
    resetx86();
}

int
cartridge_mount(const uint8_t id, const char *path, UNUSED(int wp), int *left_out)
{
    char fn[MAX_IMAGE_PATH_LEN];

    if (left_out)
        *left_out = 0;

    if ((path == NULL) || (path[0] == 0x00)) {
        cartridge_eject(id);
        return FAT_IMAGE_OK;
    }

    /* path may be cart_fns[id], which cart_close() clears. */
    snprintf(fn, sizeof(fn), "%s", path);

    /* Changing a cartridge frees the ROM and resets the CPU. */
    runctl_sync_pause();
    cart_close(id);
    cart_load(id, fn);
    runctl_sync_resume();

    media_changed(MEDIA_CARTRIDGE, id);

    return FAT_IMAGE_OK;
}

void
cartridge_eject(const uint8_t id)
{
    runctl_sync_pause();
    cart_close(id);
    runctl_sync_resume();

    media_changed(MEDIA_CARTRIDGE, id);
}

static int
cartridge_media_is_present(UNUSED(const uint8_t id))
{
    return machine_has_cartridge(machine) != 0;
}

static int
cartridge_media_is_empty(const uint8_t id)
{
    return cart_fns[id][0] == 0x00;
}

static const char *
cartridge_media_get_path(const uint8_t id)
{
    return cart_fns[id];
}

const media_ops_t cartridge_media_ops = {
    .count              = CART_NUM,
    .is_empty           = cartridge_media_is_empty,
    .is_write_protected = NULL,
    .is_present         = cartridge_media_is_present,
    .get_path           = cartridge_media_get_path,
    .mount              = cartridge_mount,
    .eject              = cartridge_eject,
    .reload             = NULL,
};

void
cart_reset(void)
{
    const cart_backend_t *backend = cart_current_backend();

    backend->reset();

    if (!machine_has_cartridge(machine))
        return;

    backend->attach();

    for (int i = 0; i < CART_NUM; i++)
        cart_load_common(i, cart_fns[i], 1);
}

int
cart_read_resource(uint32_t address, uint8_t *value)
{
    return cart_current_backend()->read_resource(address, value);
}
