/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef SOUND_CT1748_H
#define SOUND_CT1748_H

#include <stdint.h>

typedef struct ct1748_t ct1748_t;

/* CT1748 host memory interface only. The signal processor is not executed. */
ct1748_t *ct1748_create(void);
void      ct1748_destroy(ct1748_t *csp);
uint8_t   ct1748_read(ct1748_t *csp, uint8_t addr);
void      ct1748_write(ct1748_t *csp, uint8_t addr, uint8_t data);

#endif
