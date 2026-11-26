/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: host execution of otherwise independent triangle scanlines.
 */
#ifndef RDV_SOFTWARE_PIXEL_WORKER_H
#define RDV_SOFTWARE_PIXEL_WORKER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rdv_pixel_worker;
typedef void (*rdv_pixel_work)(void *, unsigned begin, unsigned end);

/* The emulation thread owns this worker. Jobs are synchronous to that caller.
 * The optional seed table must remain immutable until the worker is destroyed. */
struct rdv_pixel_worker *rdv_pixel_worker_create(const uint32_t *seed_table, size_t seed_count);
bool rdv_pixel_worker_seed_valid(const struct rdv_pixel_worker *, const uint32_t *seed_table);
void rdv_pixel_worker_destroy(struct rdv_pixel_worker *);
void rdv_pixel_worker_run(struct rdv_pixel_worker *, rdv_pixel_work, void *, unsigned split,
                          unsigned rows);
uint64_t rdv_pixel_worker_batches(const struct rdv_pixel_worker *);

#ifdef __cplusplus
}
#endif
#endif
