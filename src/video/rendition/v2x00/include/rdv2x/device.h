/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000 / Foundation API only. No registered 86Box device yet.
 */
#ifndef RDV2X_DEVICE_H
#define RDV2X_DEVICE_H
#include "risc.h"
typedef struct rdv_device {
    rdv_chip chip;
    rdv_memory mem;
    rdv_risc risc;
    uint8_t revision;
    uint8_t pci_command;
    bool vga_mode;
    bool display_mode_known;
    /* Stage 2: PCI, DMA, VGA, DAC and CRTC bridge are separate components. */
} rdv_device;
void rdv_device_set_display_straps(rdv_device *dev, unsigned display_mode);
void rdv_device_init(rdv_device *dev, rdv_chip chip, uint8_t *vram, size_t bytes,
                     const uint8_t *rom, size_t rom_bytes);
#endif
