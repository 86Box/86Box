/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-020: V2200 PCI identity and BAR apertures (Spec §5.1).
 * This isn't wired to 86Box's PCI dispatcher until Stage 2.
 * RDV-EVID-055: see Stage 2B source claim ledger.
 */
#include "rdv2x/pci.h"
#include <string.h>
rdv_result rdv_pci_identity_for(rdv_chip chip, rdv_pci_identity *out) {
    if (!out)
        return RDV_ERR_CONFIG;
    memset(out, 0, sizeof(*out));
    if (chip != RDV_CHIP_V2200 && chip != RDV_CHIP_V2100 && chip != RDV_CHIP_V1000)
        return RDV_ERR_UNIMPLEMENTED;
    out->vendor_id = 0x1163u;
    out->device_id = chip == RDV_CHIP_V1000 ? 0x0001u : 0x2000u;
    out->local_bar_bytes = 16u * 1024u * 1024u;
    out->rom_bar_bytes = (chip == RDV_CHIP_V1000 ? 32u : 128u) * 1024u;
    out->mmio_bar_bytes = chip == RDV_CHIP_V1000 ? 0u : 256u * 1024u;
    out->io_bar_bytes = 256u;
    return RDV_OK;
}
