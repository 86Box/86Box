/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Adaptec's AIC-7xxx SCSI controllers: the AIC-7770 on the EISA
 *          AHA-274x, the AIC-7870 on the AHA-2940 and 2940W, the AIC-7880
 *          as the chip on a motherboard and as the AHA-2940 Ultra, Ultra
 *          as the AHA-2940UW cards, the AIC-7890 as the AHA-2940U2W and
 *          as the chip on a motherboard, and the AIC-7896 as the
 *          dual-channel AHA-3940U2W/3950U2x and as the chip on a
 *          motherboard.
 *
 * Authors: Michael Pratte, <mpratte@makefox.group>
 *
 *          Copyright 2026 Michael Pratte.
 */
#ifndef SCSI_AIC7XXX_H
#define SCSI_AIC7XXX_H

extern const device_t aic7880_pci_device;
extern const device_t aic7890_pci_device;
extern const device_t aic7896_pci_device;
extern const device_t aha274x_device;
extern const device_t aha2940_pci_device;
extern const device_t aha2940u_pci_device;
extern const device_t aha2944uw_pci_device;
extern const device_t aha2940u2w_pci_device;
extern const device_t aha3950u2_pci_device;

/* A card entry from before the models became options: the internal name it
   is now, with its settings moved over (or NULL for any other name). */
extern const char *aic_config_migrate(const char *internal_name, int slot);

#endif /*SCSI_AIC7XXX_H*/
