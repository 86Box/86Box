/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Status indicators: the per-device state shown on the status
 *          bar (medium present, write protection, read and write
 *          access).
 *
 *          The core owns the state; devices set it from any thread and
 *          frontends only read it. A change of IND_EMPTY or
 *          IND_WRITE_PROTECT is announced with
 *          ui_notify(UI_NOTIFY_INDICATORS); frontends react on their UI
 *          thread and read the state with indicator_get(). Access
 *          (IND_READ, IND_WRITE) is not announced: it changes far too
 *          often, so frontends poll it on a timer, and may clear it with
 *          indicator_take() once shown to make a short burst visible.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef EMU_INDICATOR_H
#define EMU_INDICATOR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief What an indicator belongs to.
 *
 * Together with an index, identifies one indicator. The index is the drive
 * or slot number, except as noted.
 */
typedef enum {
    IND_CASSETTE = 0, /**< Cassette; index 0 only. */
    IND_CARTRIDGE,    /**< Cartridge slot. */
    IND_FLOPPY,       /**< Floppy drive. */
    IND_CDROM,        /**< CD-ROM drive. */
    IND_RDISK,        /**< Removable disk drive. */
    IND_MO,           /**< Magneto-optical drive. */
    IND_TAPE,         /**< Tape drive. */
    IND_MD,           /**< MD DATA (MiniDisc) drive. */
    IND_HDD,          /**< Hard disks, one indicator per bus; the index is an HDD_BUS_* value. */
    IND_NETWORK,      /**< Network card. */
    IND_KIND_MAX
} indicator_kind_t;

/**
 * @brief The state of one indicator, as a mask of these flags.
 */
typedef enum {
    IND_EMPTY         = 1 << 0, /**< No medium inserted, or network link down. */
    IND_WRITE_PROTECT = 1 << 1, /**< Medium is write protected. */
    IND_READ          = 1 << 2, /**< Read since last cleared. */
    IND_WRITE         = 1 << 3, /**< Written since last cleared. */
} indicator_flag_t;

/** @brief Both access flags, IND_READ and IND_WRITE. */
#define IND_ACCESS (IND_READ | IND_WRITE)

/**
 * @brief Takes the initial state of every indicator from the devices.
 *
 * Called once at startup, after the configuration is loaded. Sets
 * IND_EMPTY and IND_WRITE_PROTECT from the configured media and clears
 * access. Doesn't notify.
 */
extern void indicator_init(void);

/**
 * @brief Sets or clears flags of one indicator.
 *
 * Any thread. If IND_EMPTY or IND_WRITE_PROTECT changes, posts
 * ui_notify(UI_NOTIFY_INDICATORS).
 *
 * @param kind   What the indicator belongs to.
 * @param index  Which one of that kind; out of range is ignored.
 * @param flags  The indicator_flag_t flags to change.
 * @param on     Nonzero to set the flags, zero to clear them.
 */
extern void indicator_set(indicator_kind_t kind, int index, uint32_t flags, int on);

/**
 * @brief Reads the state of one indicator.
 *
 * Any thread.
 *
 * @param kind   What the indicator belongs to.
 * @param index  Which one of that kind.
 * @return The mask of indicator_flag_t flags; 0 if index is out of range.
 */
extern uint32_t indicator_get(indicator_kind_t kind, int index);

/**
 * @brief Clears flags of one indicator and returns its previous state.
 *
 * Any thread. Reading and clearing happen in one atomic step, so a
 * frontend can clear access it has shown without losing access set
 * meanwhile. Notifies like indicator_set().
 *
 * @param kind   What the indicator belongs to.
 * @param index  Which one of that kind.
 * @param flags  The indicator_flag_t flags to clear, usually IND_ACCESS.
 * @return The mask as it was before clearing; 0 if index is out of range.
 */
extern uint32_t indicator_take(indicator_kind_t kind, int index, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /*EMU_INDICATOR_H*/
