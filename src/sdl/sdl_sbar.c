/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Device icons of the SDL frontend's status bar.
 *
 *          Which devices get an icon, and the icon each gets, follow the
 *          Qt frontend's status bar (qt_machinestatus.cpp), as do the
 *          badges an icon shows for its state. The state comes from the
 *          core's indicators (indicator.h): access is read on a timer,
 *          and cleared once read for the kinds Qt clears, so a short
 *          burst shows for a whole interval.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <stdint.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/hdd.h>
#include <86box/hdc.h>
#include <86box/cartridge.h>
#include <86box/cassette.h>
#include <86box/cdrom.h>
#include <86box/cdrom_interface.h>
#include <86box/cdrom_mke.h>
#include <86box/fdd.h>
#include <86box/lpt.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
#include <86box/machine.h>
#include <86box/network.h>
#include <86box/pcmcia.h>
#include <86box/plat.h>
#include <86box/indicator.h>
#include <86box/keyboard.h>

#include "sdl_icons.h"
#include "sdl_sbar.h"

extern volatile int fdcinited;

/* What an icon can show, like Qt's StateEmpty, StateActive and
   StateEmptyActive. */
typedef enum {
    SDL_SBAR_STYLE_EMPTY,       /* grayed without a medium; no activity */
    SDL_SBAR_STYLE_ACTIVE,      /* activity only */
    SDL_SBAR_STYLE_EMPTY_ACTIVE /* both, and write protection */
} sdl_sbar_style_t;

typedef struct {
    indicator_kind_t kind;
    int              index;
    sdl_icon_t       icon;
    sdl_sbar_style_t style;
    int              latched; /* access is cleared once read */

    /* As last read. */
    uint32_t flags;
    int      play;
    int      pause;
    int      record;
} sdl_sbar_pane_t;

#define SDL_SBAR_MAX_PANES (1 + CART_NUM + FDD_NUM + CDROM_NUM + RDISK_NUM + MO_NUM + TAPE_NUM + MD_NUM \
                            + NET_CONF_MAX + HDD_BUS_MAX)

static sdl_sbar_pane_t sdl_sbar_panes[SDL_SBAR_MAX_PANES];
static int             sdl_sbar_npanes = 0;

/* Which lock lights show, and their state as last read. */
static int     sdl_sbar_has_locks = 0;
static int     sdl_sbar_has_kana  = 0;
static uint8_t sdl_sbar_leds[SDL_SBAR_MAX_LEDS];

static void
sdl_sbar_add(indicator_kind_t kind, int index, sdl_icon_t icon, sdl_sbar_style_t style, int latched)
{
    sdl_sbar_pane_t *p;

    if (sdl_sbar_npanes >= SDL_SBAR_MAX_PANES)
        return;

    p = &sdl_sbar_panes[sdl_sbar_npanes++];
    memset(p, 0, sizeof(*p));
    p->kind    = kind;
    p->index   = index;
    p->icon    = icon;
    p->style   = style;
    p->latched = latched;
}

static int
sdl_sbar_has_ide(void)
{
    return (machine_has_flags(machine, MACHINE_IDE_QUAD) > 0) || other_ide_present;
}

static int
sdl_sbar_has_scsi(void)
{
    return (machine_has_flags(machine, MACHINE_SCSI) > 0) || other_scsi_present;
}

/* Any SCSI bus at all: the machine's, a SCSI card's, or a SCSI PC Card's. */
static int
sdl_sbar_has_any_scsi(void)
{
    if (sdl_sbar_has_scsi())
        return 1;
    for (int i = 0; i < SCSI_CARD_MAX; i++) {
        if (scsi_card_current[i] != 0)
            return 1;
    }
    if (pcmcia_controller_type != PCMCIA_CONTROLLER_NONE) {
        for (int s = 0; s < pcmcia_socket_count(); s++) {
            if (pcmcia_card_is_scsi(pcmcia_card_type[s]))
                return 1;
        }
    }
    return 0;
}

static int
sdl_sbar_hdc_is(const char *prefix)
{
    const char *name = hdc_get_internal_name(hdc_current[0]);

    return (name != NULL) && !strncmp(name, prefix, strlen(prefix));
}

/* An ATAPI drive needs an IDE bus, the machine's or a controller's. */
static int
sdl_sbar_has_atapi(void)
{
    return sdl_sbar_has_ide() || sdl_sbar_hdc_is("ide") || sdl_sbar_hdc_is("xtide") || sdl_sbar_hdc_is("mcide");
}

static int
sdl_sbar_hdd_count(int bus)
{
    int c = 0;

    for (int i = 0; i < HDD_NUM; i++) {
        if (hdd[i].bus_type == bus)
            c++;
    }
    return c;
}

static sdl_icon_t
sdl_sbar_cdrom_icon(int type)
{
    if (cdrom_is_bd(type))
        return SDL_ICON_bdrom;
    if (cdrom_is_hd_dvd(type))
        return SDL_ICON_hd_dvdrom;
    if (cdrom_is_dvdram(type))
        return SDL_ICON_dvdram;
    if (cdrom_is_dvd(type))
        return SDL_ICON_dvdrom;
    if (cdrom_is_pd(type))
        return SDL_ICON_pd;
    if (cdrom_is_cdrw(type))
        return SDL_ICON_cdrw;
    if (cdrom_is_cdr(type))
        return SDL_ICON_cdr;
    return SDL_ICON_cdrom;
}

static sdl_icon_t
sdl_sbar_rdisk_icon(int type)
{
    if ((type == RDISK_TYPE_ZIP_100) || (type == RDISK_TYPE_ZIP_250))
        return SDL_ICON_zip;
    if ((type == RDISK_TYPE_JAZ_1GB) || (type == RDISK_TYPE_JAZ_2GB))
        return SDL_ICON_jaz;
    if ((type == RDISK_TYPE_SYJET_1_5GB) || (type == RDISK_TYPE_SPARQ_1GB))
        return SDL_ICON_syquest;
    return SDL_ICON_rdisk;
}

/* A CD-ROM drive on a proprietary bus needs its interface card, except for
   a Mitsumi drive in the Tandy VIS or behind a parallel port pod. */
static int
sdl_sbar_cdrom_shown(int i)
{
    const int bus = cdrom[i].bus_type;

    if (bus == 0)
        return 0;
    if ((bus == CDROM_BUS_ATAPI) && !sdl_sbar_has_atapi())
        return 0;
    if ((bus == CDROM_BUS_SCSI) && !sdl_sbar_has_any_scsi())
        return 0;
    if (((bus == CDROM_BUS_SONY) || (bus == CDROM_BUS_CM100) || (bus == CDROM_BUS_PHILIPS) || (bus == CDROM_BUS_HITACHI)
         || (bus == CDROM_BUS_MITSUMI) || (bus == CDROM_BUS_MKE))
        && (cdrom_interface_current == 0)
        && !cdrom_interface_has_owner(i)
        && !((bus == CDROM_BUS_MITSUMI) && (machines[machine].init == machine_at_tandy_vis_init))
        && !((bus == CDROM_BUS_MITSUMI) && (cdrom[i].priv != NULL)))
        return 0;
    return 1;
}

/* Like Qt's MainWindow::hasKanaLock(). */
static int
sdl_sbar_kana_shown(void)
{
    if (machine_get_kbd_device(machine) == &keyboard_ax_device)
        return 1;

    return machine_has_bus(machine, MACHINE_BUS_PS2_PORTS | MACHINE_BUS_AT_KBD) && (keyboard_type == KEYBOARD_TYPE_AX);
}

void
sdl_sbar_rebuild(void)
{
    bus_owner_t sasi_owner;

    sdl_sbar_npanes = 0;

    /* Lock lights, like Qt's: an AT or PS/2 keyboard has them. */
    sdl_sbar_has_locks = machine_has_bus(machine, MACHINE_BUS_PS2_PORTS | MACHINE_BUS_AT_KBD);
    sdl_sbar_has_kana  = sdl_sbar_kana_shown();
    memset(sdl_sbar_leds, 0, sizeof(sdl_sbar_leds));

    if (cassette_enable)
        sdl_sbar_add(IND_CASSETTE, 0, SDL_ICON_cassette, SDL_SBAR_STYLE_EMPTY_ACTIVE, 0);

    if (machine_has_cartridge(machine)) {
        for (int i = 0; i < CART_NUM; i++)
            sdl_sbar_add(IND_CARTRIDGE, i, SDL_ICON_cartridge, SDL_SBAR_STYLE_EMPTY, 0);
    }

    if (fdcinited) {
        for (int i = 0; i < FDD_NUM; i++) {
            if (fdd_get_type(&drives[i]) != 0)
                sdl_sbar_add(IND_FLOPPY, i, fdd_is_525(&drives[i]) ? SDL_ICON_floppy_525 : SDL_ICON_floppy_35,
                             SDL_SBAR_STYLE_EMPTY_ACTIVE, 0);
        }
    }

    for (int i = 0; i < CDROM_NUM; i++) {
        if (sdl_sbar_cdrom_shown(i))
            sdl_sbar_add(IND_CDROM, i, sdl_sbar_cdrom_icon(cdrom[i].type), SDL_SBAR_STYLE_EMPTY_ACTIVE, 1);
    }

    for (int i = 0; i < RDISK_NUM; i++) {
        const int bus = rdisk_drives[i].bus_type;

        if ((bus == 0) || (((bus == RDISK_BUS_ATAPI) || (bus == RDISK_BUS_IDE)) && !sdl_sbar_has_atapi())
            || ((bus == RDISK_BUS_SCSI) && !sdl_sbar_has_any_scsi()))
            continue;
        sdl_sbar_add(IND_RDISK, i, sdl_sbar_rdisk_icon(rdisk_drives[i].type), SDL_SBAR_STYLE_EMPTY_ACTIVE, 1);
    }

    for (int i = 0; i < MO_NUM; i++) {
        const int bus = mo_drives[i].bus_type;

        if ((bus == 0) || ((bus == MO_BUS_ATAPI) && !sdl_sbar_has_atapi())
            || ((bus == MO_BUS_SCSI) && !sdl_sbar_has_any_scsi()))
            continue;
        sdl_sbar_add(IND_MO, i, SDL_ICON_mo, SDL_SBAR_STYLE_EMPTY_ACTIVE, 1);
    }

    for (int i = 0; i < TAPE_NUM; i++) {
        const int bus = tape_drives[i].bus_type;

        /* A parallel port tape needs the port it sits on. */
        if ((bus == 0) || ((bus == TAPE_BUS_ATAPI) && !sdl_sbar_has_atapi())
            || ((bus == TAPE_BUS_SCSI) && !sdl_sbar_has_any_scsi())
            || ((bus == TAPE_BUS_LPT) && !lpt_ports[tape_drives[i].lpt_port].enabled))
            continue;
        sdl_sbar_add(IND_TAPE, i, SDL_ICON_tape, SDL_SBAR_STYLE_EMPTY_ACTIVE, 1);
    }

    for (int i = 0; i < MD_NUM; i++) {
        if ((md_drives[i].bus_type == MD_BUS_SCSI) && sdl_sbar_has_any_scsi())
            sdl_sbar_add(IND_MD, i, SDL_ICON_md, SDL_SBAR_STYLE_EMPTY_ACTIVE, 1);
    }

    for (int i = 0; i < NET_CARD_MAX; i++) {
        if (network_dev_available(i))
            sdl_sbar_add(IND_NETWORK, i, SDL_ICON_network, SDL_SBAR_STYLE_EMPTY_ACTIVE, 0);
    }
    /* A PC Card network card: its socket's link, after the four cards. */
    for (int s = 0; s < pcmcia_socket_count(); s++) {
        if ((pcmcia_controller_type != PCMCIA_CONTROLLER_NONE) && pcmcia_card_is_network(pcmcia_card_type[s]))
            sdl_sbar_add(IND_NETWORK, NET_CARD_MAX + s, SDL_ICON_network, SDL_SBAR_STYLE_EMPTY_ACTIVE, 0);
    }

    /* One hard disk icon per bus that has disks and a controller. */
    if (((machine_has_flags(machine, MACHINE_MFM) > 0) || sdl_sbar_hdc_is("st506")) && sdl_sbar_hdd_count(HDD_BUS_MFM))
        sdl_sbar_add(IND_HDD, HDD_BUS_MFM, SDL_ICON_hard_disk, SDL_SBAR_STYLE_ACTIVE, 1);
    if (sdl_sbar_hdd_count(HDD_BUS_SASI) && hdc_plan(&sasi_owner, HDD_BUS_SASI, machine, hdc_current))
        sdl_sbar_add(IND_HDD, HDD_BUS_SASI, SDL_ICON_hard_disk, SDL_SBAR_STYLE_ACTIVE, 1);
    if (((machine_has_flags(machine, MACHINE_ESDI) > 0) || sdl_sbar_hdc_is("esdi")) && sdl_sbar_hdd_count(HDD_BUS_ESDI))
        sdl_sbar_add(IND_HDD, HDD_BUS_ESDI, SDL_ICON_hard_disk, SDL_SBAR_STYLE_ACTIVE, 1);
    if (((machine_has_flags(machine, MACHINE_XTA) > 0) || sdl_sbar_hdc_is("xta")) && sdl_sbar_hdd_count(HDD_BUS_XTA))
        sdl_sbar_add(IND_HDD, HDD_BUS_XTA, SDL_ICON_hard_disk, SDL_SBAR_STYLE_ACTIVE, 1);
    if (sdl_sbar_has_atapi() || sdl_sbar_hdc_is("jride")) {
        if (sdl_sbar_hdd_count(HDD_BUS_IDE))
            sdl_sbar_add(IND_HDD, HDD_BUS_IDE, SDL_ICON_hard_disk, SDL_SBAR_STYLE_ACTIVE, 1);
        if (sdl_sbar_hdd_count(HDD_BUS_ATAPI))
            sdl_sbar_add(IND_HDD, HDD_BUS_ATAPI, SDL_ICON_hard_disk, SDL_SBAR_STYLE_ACTIVE, 1);
    }
    if (sdl_sbar_has_any_scsi() && sdl_sbar_hdd_count(HDD_BUS_SCSI))
        sdl_sbar_add(IND_HDD, HDD_BUS_SCSI, SDL_ICON_hard_disk, SDL_SBAR_STYLE_ACTIVE, 1);
}

void
sdl_sbar_get_device(int i, int *kind, int *index)
{
    *kind  = sdl_sbar_panes[i].kind;
    *index = sdl_sbar_panes[i].index;
}

int
sdl_sbar_poll(void)
{
    int     changed = 0;
    uint8_t leds[SDL_SBAR_MAX_LEDS];

    /* Num, Caps, Scroll, Kana: the order they show in. */
    keyboard_get_states(&leds[1], &leds[0], &leds[2], &leds[3]);
    if (memcmp(leds, sdl_sbar_leds, sizeof(leds)) != 0) {
        memcpy(sdl_sbar_leds, leds, sizeof(leds));
        changed = 1;
    }

    for (int i = 0; i < sdl_sbar_npanes; i++) {
        sdl_sbar_pane_t *p      = &sdl_sbar_panes[i];
        uint32_t         flags  = indicator_get(p->kind, p->index) & (IND_EMPTY | IND_WRITE_PROTECT);
        int              play   = 0;
        int              pause  = 0;
        int              record = p->record;

        /* Access shows only with the icons' updates on, like in Qt, and
           is only cleared when it shows. */
        if (update_icons && (p->style != SDL_SBAR_STYLE_EMPTY)) {
            if (p->latched)
                flags |= indicator_take(p->kind, p->index, IND_ACCESS) & IND_ACCESS;
            else
                flags |= indicator_get(p->kind, p->index) & IND_ACCESS;
        }

        /* A cassette always shows whether it plays or records; a CD-ROM
           drive whether it plays audio, with the updates on. */
        if ((p->kind == IND_CASSETTE) && (cassette != NULL)) {
            record = !!cassette->save;
            play   = !cassette->save;
        } else if ((p->kind == IND_CDROM) && update_icons) {
            play  = cdrom_is_playing(p->index);
            pause = cdrom_is_paused(p->index);
        }

        if ((flags != p->flags) || (play != p->play) || (pause != p->pause) || (record != p->record))
            changed = 1;
        p->flags  = flags;
        p->play   = play;
        p->pause  = pause;
        p->record = record;
    }

    return changed;
}

int
sdl_sbar_get_leds(int icons[SDL_SBAR_MAX_LEDS])
{
    static const sdl_icon_t on[SDL_SBAR_MAX_LEDS]  = { SDL_ICON_num_lock_on, SDL_ICON_caps_lock_on,
                                                       SDL_ICON_scroll_lock_on, SDL_ICON_kana_lock_on };
    static const sdl_icon_t off[SDL_SBAR_MAX_LEDS] = { SDL_ICON_num_lock_off, SDL_ICON_caps_lock_off,
                                                       SDL_ICON_scroll_lock_off, SDL_ICON_kana_lock_off };
    int n = 0;

    for (int i = 0; i < SDL_SBAR_MAX_LEDS; i++) {
        if ((i < 3) ? !sdl_sbar_has_locks : !sdl_sbar_has_kana)
            continue;
        icons[n++] = sdl_sbar_leds[i] ? on[i] : off[i];
    }

    return n;
}

int
sdl_sbar_count(void)
{
    return sdl_sbar_npanes;
}

void
sdl_sbar_get_look(int i, sdl_sbar_look_t *look)
{
    const sdl_sbar_pane_t *p;
    int                    empty;
    int                    wp;
    int                    active;
    int                    write;
    uint32_t               b = 0;

    memset(look, 0, sizeof(*look));
    if ((i < 0) || (i >= sdl_sbar_npanes))
        return;

    p      = &sdl_sbar_panes[i];
    empty  = !!(p->flags & IND_EMPTY);
    wp     = !!(p->flags & IND_WRITE_PROTECT);
    active = !!(p->flags & IND_READ);
    write  = !!(p->flags & IND_WRITE);

    look->icon = p->icon;

    switch (p->style) {
        case SDL_SBAR_STYLE_EMPTY:
            look->disabled = empty;
            break;

        case SDL_SBAR_STYLE_ACTIVE:
            b |= active ? SDL_SBAR_BADGE_ACTIVE : 0;
            b |= write ? SDL_SBAR_BADGE_WRITE_ACTIVE : 0;
            break;

        case SDL_SBAR_STYLE_EMPTY_ACTIVE:
            /* The same choice as Qt's StateEmptyActive::refresh(). */
            if (empty) {
                look->disabled = 1;
                b |= active ? SDL_SBAR_BADGE_ACTIVE : 0;
                b |= write ? SDL_SBAR_BADGE_WRITE_ACTIVE : 0;
            } else if (wp && !(p->play || p->pause)) {
                b |= SDL_SBAR_BADGE_WRITE_PROTECTED;
                b |= active ? SDL_SBAR_BADGE_ACTIVE : 0;
            } else if (active && write && !wp)
                b |= SDL_SBAR_BADGE_ACTIVE | SDL_SBAR_BADGE_WRITE_ACTIVE;
            else if (p->record && !active && !wp) {
                b |= SDL_SBAR_BADGE_RECORD;
                b |= write ? SDL_SBAR_BADGE_WRITE_ACTIVE : 0;
            } else if ((p->play || p->pause) && !write) {
                b |= p->play ? SDL_SBAR_BADGE_PLAY : SDL_SBAR_BADGE_PAUSE;
                b |= active ? SDL_SBAR_BADGE_ACTIVE : 0;
            } else if (write)
                b |= SDL_SBAR_BADGE_WRITE_ACTIVE;
            else if (active)
                b |= SDL_SBAR_BADGE_ACTIVE;
            break;
    }

    look->badges = b;
}
