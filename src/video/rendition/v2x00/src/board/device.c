/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000: host-managed scaffold. Not a functioning PCI device yet.
 */
#include "rdv2x/device.h"
#include <string.h>
void rdv_device_init(rdv_device *dev, rdv_chip chip, uint8_t *vram, size_t bytes,
                     const uint8_t *rom, size_t rom_bytes) {
    memset(dev, 0, sizeof(*dev));
    dev->chip = chip;
    dev->mem.local = vram;
    dev->mem.local_bytes = bytes;
    dev->mem.rom = rom;
    dev->mem.rom_bytes = rom_bytes;
    /* Board strap configuration is unknown until explicitly supplied. */
    dev->vga_mode = false;
    rdv_risc_init(&dev->risc, chip, &dev->mem);
}

void rdv_device_set_display_straps(rdv_device *dev, unsigned display_mode) {
    /* RDV-EVID-010: V2200 spec §12 p61, XD[7:6] strap. */
    dev->display_mode_known = true;
    dev->vga_mode = (display_mode == 2u || display_mode == 3u);
}
