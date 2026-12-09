#ifndef EMU_NVRAM4690_H
#define EMU_NVRAM4690_H

/*
 * IBM 4690 POS "Controller NVRAM" PCI card.
 *
 * Dual-function PCI device, vendor 0x1014 (IBM):
 *   Function 0  device 0x0295  NVRAM controller  (I/O 16 B + 1 K + 128 K)
 *   Function 1  device 0x0297  16550 SIO serial  (no BARs)
 *
 * The OS IPL (ADXILI4L) looks for vendor 0x1014 / device 0x0295 on the PCI
 * bus; without it the boot faults with "W502" (NVRAM device not found).
 */

extern const device_t nvram4690_device;

#endif /* EMU_NVRAM4690_H */
