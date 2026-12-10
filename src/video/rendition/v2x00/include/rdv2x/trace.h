/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000/007: deterministic pipeline inspection for trace comparison.
 */
#ifndef RDV2X_TRACE_H
#define RDV2X_TRACE_H
#include "risc.h"
size_t rdv_pipeline_format(const rdv_risc *r, char *dst, size_t len);
/* Deterministic cycle-readable scheduling telemetry, E0/F2 model output. */
size_t rdv_timing_format(const rdv_risc *r, char *dst, size_t len);
#endif
