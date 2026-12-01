/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-021: V2200 SPEC §2.3 pp8-9; §3.4-3.5 p26.
 * Internal execute functions: all observable updates retire in order.
 */
#ifndef RDV2X_SPECIAL_INTERNAL_H
#define RDV2X_SPECIAL_INTERNAL_H
#include "rdv2x/risc.h"
rdv_result rdv_special_alu_execute(rdv_risc *r, rdv_latch *s);
rdv_result rdv_x1_f2i(rdv_risc *r, rdv_latch *s);
rdv_result rdv_x1_seed(rdv_risc *r, rdv_latch *s);
rdv_result rdv_x1_sort(rdv_risc *r, rdv_latch *s);
#endif
