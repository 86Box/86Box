/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-020: V2200 spec §5.1 pp39-40. PCI identity sizes.
 * V2100 IDs/revisions NOT assumed equivalent without hardware captures.
 */
#ifndef RDV2X_PCI_H
#define RDV2X_PCI_H
#include "types.h"
typedef struct rdv_pci_identity {
    uint16_t vendor_id, device_id;
    uint32_t local_bar_bytes, rom_bar_bytes, mmio_bar_bytes;
    uint16_t io_bar_bytes;
} rdv_pci_identity;
rdv_result rdv_pci_identity_for(rdv_chip chip, rdv_pci_identity *out);
#endif
