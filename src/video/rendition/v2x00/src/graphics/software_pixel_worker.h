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
struct rdv_pixel_render_scratch;
typedef void (*rdv_pixel_work)(void *, unsigned begin, unsigned end);

/* The emulation thread owns submissions and waits for all submitted
 * ranges before reusing a lane or releasing the job's memory.
 * The optional seed table stays immutable for the lifetime of the worker. */
struct rdv_pixel_worker *rdv_pixel_worker_create(const uint32_t *seed_table, size_t seed_count);
/* Independent single lane for host scanout conversions. */
struct rdv_pixel_worker *rdv_pixel_worker_create_single(void);
bool rdv_pixel_worker_single_idle(struct rdv_pixel_worker *);
bool rdv_pixel_worker_seed_valid(const struct rdv_pixel_worker *, const uint32_t *seed_table);
struct rdv_pixel_render_scratch *rdv_pixel_render_scratch_create(void);
void rdv_pixel_render_scratch_destroy(struct rdv_pixel_render_scratch *);
struct rdv_pixel_render_scratch *rdv_pixel_worker_render_scratch(struct rdv_pixel_worker *);
void rdv_pixel_worker_destroy(struct rdv_pixel_worker *);
unsigned rdv_pixel_worker_helpers(const struct rdv_pixel_worker *);
void rdv_pixel_worker_submit(struct rdv_pixel_worker *, unsigned lane, rdv_pixel_work, void *,
                             unsigned begin, unsigned end);
void rdv_pixel_worker_wait(struct rdv_pixel_worker *, unsigned helpers);
uint64_t rdv_pixel_worker_batches(const struct rdv_pixel_worker *);

#ifdef __cplusplus
}
#endif
#endif
