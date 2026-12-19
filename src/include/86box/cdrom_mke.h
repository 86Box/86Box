/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Panasonic/MKE CD-ROM emulation for the ISA bus.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Cacodemon345
 *
 *          Copyright 2022-2025 Miran Grca.
 *          Copyright 2025      Cacodemon345.
 */
#ifndef CDROM_MKE_H
#define CDROM_MKE_H

extern const device_t mke_cdrom_device;
extern const device_t mke_cdrom_noncreative_device;
/* An MKE interface built into another device. flags bit 0 is Sound Blaster
   mode, bit 1 selects the word-wide data port, and bit 2 selects the CT2720
   PC-98 address layout (register number in the high byte, low byte from base). */
extern void *mke_init_embedded(uint8_t flags, uint16_t base);
extern void  mke_close(void *priv);
/* Nonzero while a CT2720-style embedded MKE interface is active. */
extern int   mke_embedded_interface_active(void);
extern const device_t teac_cdrom_device;
extern const device_t teac_cdrom_16bit_device;

#endif /*CDROM_MKE_H*/
