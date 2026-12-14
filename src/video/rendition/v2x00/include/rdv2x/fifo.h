/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-013; V2200 spec §3.1 p25: 32 input, 8 output entries.
 */
#ifndef RDV2X_FIFO_H
#define RDV2X_FIFO_H
#include "types.h"
typedef struct rdv_fifo {
    uint32_t data[RDV_INPUT_FIFO_DEPTH];
    uint8_t head, tail, size, limit;
} rdv_fifo;
void rdv_fifo_init(rdv_fifo *f, unsigned capacity);
bool rdv_fifo_push(rdv_fifo *f, uint32_t value);
bool rdv_fifo_pop(rdv_fifo *f, uint32_t *value);
bool rdv_fifo_peek(const rdv_fifo *f, uint32_t *value);
#endif
