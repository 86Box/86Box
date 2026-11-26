/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-013: V2200 spec §3.1; word FIFO structure documented.
 */
#include "rdv2x/fifo.h"
#include <string.h>
void rdv_fifo_init(rdv_fifo *f, unsigned capacity) {
    memset(f, 0, sizeof(*f));
    f->limit = (uint8_t)(capacity <= RDV_INPUT_FIFO_DEPTH ? capacity : RDV_INPUT_FIFO_DEPTH);
}
bool rdv_fifo_push(rdv_fifo *f, uint32_t value) {
    if (!f->limit || f->size >= f->limit)
        return false;
    f->data[f->tail] = value;
    if (++f->tail == f->limit)
        f->tail = 0u;
    f->size++;
    return true;
}
bool rdv_fifo_pop(rdv_fifo *f, uint32_t *value) {
    if (!f->size)
        return false;
    if (value)
        *value = f->data[f->head];
    if (++f->head == f->limit)
        f->head = 0u;
    f->size--;
    return true;
}
bool rdv_fifo_peek(const rdv_fifo *f, uint32_t *value) {
    if (!f->size)
        return false;
    if (value)
        *value = f->data[f->head];
    return true;
}
