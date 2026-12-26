/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Status indicators: the per-device state shown on the status
 *          bar, and the ui_sb_update_icon*() compatibility calls that
 *          set it from SB_* tags.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/fdd.h>
#include <86box/hdc.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/cartridge.h>
#include <86box/cassette.h>
#include <86box/cdrom.h>
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
#include <86box/hdd.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include <86box/indicator.h>

/* One mask of IND_* flags per indicator. */
static atomic_uint cassette_slot;
static atomic_uint cartridge_slots[CART_NUM];
static atomic_uint fdd_slots[FDD_NUM];
static atomic_uint cdrom_slots[CDROM_NUM];
static atomic_uint rdisk_slots[RDISK_NUM];
static atomic_uint mo_slots[MO_NUM];
static atomic_uint tape_slots[TAPE_NUM];
static atomic_uint md_slots[MD_NUM];
static atomic_uint hdd_slots[HDD_BUS_MAX];
static atomic_uint net_slots[NET_CONF_MAX];

/* The flags whose changes are announced. */
#define NOTIFIED (IND_EMPTY | IND_WRITE_PROTECT)

#define SLOT(arr) return ((index >= 0) && (index < (int) (sizeof(arr) / sizeof((arr)[0])))) ? &(arr)[index] : NULL

static atomic_uint *
slot(indicator_kind_t kind, int index)
{
    switch (kind) {
        case IND_CASSETTE:
            return (index == 0) ? &cassette_slot : NULL;
        case IND_CARTRIDGE:
            SLOT(cartridge_slots);
        case IND_FLOPPY:
            SLOT(fdd_slots);
        case IND_CDROM:
            SLOT(cdrom_slots);
        case IND_RDISK:
            SLOT(rdisk_slots);
        case IND_MO:
            SLOT(mo_slots);
        case IND_TAPE:
            SLOT(tape_slots);
        case IND_MD:
            SLOT(md_slots);
        case IND_HDD:
            SLOT(hdd_slots);
        case IND_NETWORK:
            SLOT(net_slots);
        default:
            return NULL;
    }
}

static void
slot_init(atomic_uint *s, bool empty, bool write_protect)
{
    atomic_store(s, (empty ? IND_EMPTY : 0) | (write_protect ? IND_WRITE_PROTECT : 0));
}

void
indicator_init(void)
{
    for (int i = 0; i < FDD_NUM; i++)
        slot_init(&fdd_slots[i], drives[i].image_path[0] == '\0', !!drives[i].writeprot);
    for (int i = 0; i < CDROM_NUM; i++)
        slot_init(&cdrom_slots[i], cdrom[i].image_path[0] == '\0', false);
    for (int i = 0; i < RDISK_NUM; i++)
        slot_init(&rdisk_slots[i], rdisk_drives[i].image_path[0] == '\0', !!rdisk_drives[i].read_only);
    for (int i = 0; i < MO_NUM; i++)
        slot_init(&mo_slots[i], mo_drives[i].image_path[0] == '\0', !!mo_drives[i].read_only);
    for (int i = 0; i < TAPE_NUM; i++)
        slot_init(&tape_slots[i], tape_drives[i].image_path[0] == '\0', !!tape_drives[i].read_only);
    for (int i = 0; i < MD_NUM; i++)
        slot_init(&md_slots[i], md_drives[i].image_path[0] == '\0', !!md_drives[i].read_only);
    for (int i = 0; i < CART_NUM; i++)
        slot_init(&cartridge_slots[i], cart_fns[i][0] == '\0', false);
    slot_init(&cassette_slot, cassette_fname[0] == '\0', !!cassette_ui_writeprot);
    for (int i = 0; i < HDD_BUS_MAX; i++)
        slot_init(&hdd_slots[i], false, false);
    for (int i = 0; i < NET_CONF_MAX; i++)
        slot_init(&net_slots[i], !network_is_connected(i), false);
}

void
indicator_set(indicator_kind_t kind, int index, uint32_t flags, int on)
{
    atomic_uint *s = slot(kind, index);

    if (!s)
        return;

    /* Access is reported on every I/O; skip the write when nothing changes. */
    const uint32_t want = on ? flags : 0;
    if ((atomic_load_explicit(s, memory_order_relaxed) & flags) == want)
        return;

    const uint32_t old = on ? atomic_fetch_or(s, flags) : atomic_fetch_and(s, ~flags);
    if ((old & flags & NOTIFIED) != (want & NOTIFIED))
        ui_notify(UI_NOTIFY_INDICATORS);
}

uint32_t
indicator_get(indicator_kind_t kind, int index)
{
    atomic_uint *s = slot(kind, index);

    return s ? atomic_load(s) : 0;
}

uint32_t
indicator_take(indicator_kind_t kind, int index, uint32_t flags)
{
    atomic_uint *s = slot(kind, index);

    if (!s)
        return 0;

    const uint32_t cur = atomic_load(s);
    if (!(cur & flags))
        return cur;

    const uint32_t old = atomic_fetch_and(s, ~flags);
    if (old & flags & NOTIFIED)
        ui_notify(UI_NOTIFY_INDICATORS);
    return old;
}

/* Compatibility with the SB_* tags (ui.h): the category is in the high bits,
   the index in the low byte. Each call only reaches the kinds it always has. */
static int
decode(int tag, uint32_t flag, int *index)
{
    const unsigned category = (unsigned) tag & ~SB_INDEX_MASK;
    uint32_t       allowed;
    int            kind;

    *index = tag & SB_INDEX_MASK;
    switch (category) {
        case SB_CASSETTE:
            *index  = 0;
            kind    = IND_CASSETTE;
            allowed = IND_EMPTY | IND_WRITE_PROTECT;
            break;
        case SB_CARTRIDGE:
            kind    = IND_CARTRIDGE;
            allowed = IND_EMPTY;
            break;
        case SB_FLOPPY:
            kind    = IND_FLOPPY;
            allowed = ~0u;
            break;
        case SB_CDROM:
            kind    = IND_CDROM;
            allowed = IND_EMPTY | IND_ACCESS;
            break;
        case SB_RDISK:
            kind    = IND_RDISK;
            allowed = ~0u;
            break;
        case SB_MO:
            kind    = IND_MO;
            allowed = ~0u;
            break;
        case SB_TAPE:
            kind    = IND_TAPE;
            allowed = ~0u;
            break;
        case SB_MD:
            kind    = IND_MD;
            allowed = ~0u;
            break;
        case SB_HDD:
            kind    = IND_HDD;
            allowed = IND_ACCESS;
            break;
        case SB_NETWORK:
            kind    = IND_NETWORK;
            allowed = IND_EMPTY | IND_ACCESS;
            break;
        default:
            return -1;
    }

    return (flag & allowed) ? kind : -1;
}

static void
sb_set(int tag, uint32_t flag, int on)
{
    int       index;
    const int kind = decode(tag, flag, &index);

    if (kind >= 0)
        indicator_set((indicator_kind_t) kind, index, flag, on);
}

void
ui_sb_update_icon(int tag, int active)
{
    sb_set(tag, IND_READ, active > 0);
}

void
ui_sb_update_icon_write(int tag, int write)
{
    sb_set(tag, IND_WRITE, write > 0);
}

void
ui_sb_update_icon_state(int tag, int state)
{
    sb_set(tag, IND_EMPTY, state > 0);
}

void
ui_sb_update_icon_wp(int tag, int state)
{
    sb_set(tag, IND_WRITE_PROTECT, state > 0);
}
