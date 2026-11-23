/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-120: private reciprocal/perspective pipeline contract.
 */
#ifndef RDV_SOFTWARE_PERSPECTIVE_H
#define RDV_SOFTWARE_PERSPECTIVE_H

#include "rdv2x/software_graphics.h"

/* Research-compatible perspective correction. q is unsigned 0I.24F; uq and
 * vq are signed 16.16 Q-weighted numerators. Results are signed 16.16 U/V.
 * False means the selected profile cannot safely process these inputs. */
bool rdv_software_perspective_correct(rdv_software_graphics *, uint32_t q, uint32_t uq, uint32_t vq,
                                      uint32_t *u, uint32_t *v);

#endif
