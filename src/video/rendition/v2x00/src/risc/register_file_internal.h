/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-027: register-file 4-bank segmented alias translation.
 */
#ifndef RDV2X_REGISTER_FILE_INTERNAL_H
#define RDV2X_REGISTER_FILE_INTERNAL_H
#include "rdv2x/risc.h"
unsigned rdv_physical_index(const rdv_risc *r, unsigned index);
static inline unsigned rdv_physical_index_fast(const rdv_risc *r, unsigned index) {
    if (index >= 128u || index < 64u)
        return index;
    return 128u + (((r->seg >> (((index >> 4u) & 3u) * 4u)) & 7u) << 4u) + (index & 15u);
}
#endif
