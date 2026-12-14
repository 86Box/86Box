/* SPDX-License-Identifier: GPL-2.0-or-later
 * Evidence: RDV-EVID-000. Metadata system; no silicon behavior claimed.
 */
#ifndef RDV2X_EVIDENCE_H
#define RDV2X_EVIDENCE_H
#include "types.h"
/* Confidence is about epistemic support, NOT implementation completeness.
 * E0=unverified, E1=analogy, E2=primary-source documented,
 * E3=software trace corroborated, E4=physical hardware observed.
 * E5=independent physical replication. Distinguish confidence from fidelity.
 */
typedef enum rdv_confidence {
    RDV_E0_UNKNOWN = 0,
    RDV_E1_INFERRED = 1,
    RDV_E2_DOCUMENTED = 2,
    RDV_E3_SW_CORROBORATED = 3,
    RDV_E4_HW_OBSERVED = 4,
    RDV_E5_HW_REPLICATED = 5
} rdv_confidence;
typedef enum rdv_fidelity {
    RDV_F0_PLACEHOLDER = 0,
    RDV_F1_FUNCTIONAL = 1,
    RDV_F2_ORDERED = 2,
    RDV_F3_TIMED = 3,
    RDV_F4_HW_MATCHED = 4
} rdv_fidelity;
typedef struct rdv_claim {
    const char *id;
    const char *statement;
    const char *source;
    rdv_confidence confidence;
    rdv_fidelity fidelity;
    unsigned chips; /* bit 0: V2100; bit 1: V2200. */
} rdv_claim;
const rdv_claim *rdv_claims(size_t *count);
const rdv_claim *rdv_claim_by_id(const char *id);
#endif
