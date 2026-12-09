/*
 * 86Box experimental NEC PC-9801 series main framework.
 *
 * VERY IMPORTANT FOR CONTRIBUTERS:
 * This is deliberately a PC-98 motherboard, not an AT with ports moved around.
 * The low I/O decoder follows the PC-9801 split-byte bus: 8259 and 8237 share
 * 00h-1fh on opposite byte lanes, the two 8255s and two 8251s are interleaved,
 * and the PIT lives on odd ports while the display/GRCG registers occupy the
 * even ports in the same 70h-7fh window.
 */
#ifndef EMU_M_PC98_H
#define EMU_M_PC98_H

#include <stdint.h>
#include <86box/device.h>
#include <86box/pc98_rom.h>

enum {
    PC98_FLOPPY_DENSITY_AUTO = 0,
    PC98_FLOPPY_DENSITY_HD,
    PC98_FLOPPY_DENSITY_DD
};

/* Key mapping enum */
enum {
    PC98_HOST_KEYS_NATIVE,
    PC98_HOST_KEYS_US_PC98,
    PC98_HOST_KEYS_US_PLAMO
};

void   *pc98_mb_init(const device_t *info);
void    pc98_mb_close(void *priv);
void    pc98_mb_reset(void *priv);
void    pc98_mb_speed_changed(void *priv);
uint8_t pc98_mb_sdip(const void *priv, unsigned index);

#endif /*EMU_M_PC98_H*/
