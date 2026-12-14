/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-027: register-file 4-bank segmented alias translation.
 */
#ifndef RDV2X_REGISTER_FILE_INTERNAL_H
#define RDV2X_REGISTER_FILE_INTERNAL_H
#include "rdv2x/risc.h"
unsigned rdv_physical_index(const rdv_risc *r, unsigned index);
static inline unsigned rdv_physical_index_fast(const rdv_risc *r, unsigned index) {
    return rdv_resolve_register(r->seg, index);
}
#endif
