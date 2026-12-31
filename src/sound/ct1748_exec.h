/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef SOUND_CT1748_EXEC_H
#define SOUND_CT1748_EXEC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Standalone untimed executor for the measured CT1748/CT3990 diagnostic
 * subset.  It reproduces the observable state machine of
 * tools/ct1748_diagnostic_subset.py (ObservedSubset), including measured signed
 * 16.16 A-feedback additions and sampled foreground operand replacement.
 * Complete pipeline timing, circular/external memory,
 * audio and a clock model remain outside this diagnostic executor.
 *
 * The opaque handle is created from decoded words or encoded program RAM bytes.
 * Return convention: the execution and host-access functions return 0 on
 * success and nonzero on failure; an execution failure is sticky and the
 * original reason remains available through ct1748_exec_error(). */

void *ct1748_exec_create(const uint32_t *words, size_t count, uint8_t data,
                         uint8_t command, uint8_t inactive_sources);

/* Create from 4..2048 encoded program RAM bytes, with a four-byte-aligned length.
 * The caller strips packet checksum/program-ID trailers and container metadata.
 * Each byte uses the measured input-wire permutation; groups of four form
 * little-endian instruction words. The input address may be unaligned. A private
 * decoded copy is retained, so the caller can release or change the input after
 * creation. Returns NULL for invalid input or allocation failure. */
void *ct1748_exec_create_encoded(const uint8_t *code, size_t bytes, uint8_t data,
                                 uint8_t command, uint8_t inactive_sources);
void  ct1748_exec_destroy(void *exec);

/* Run until the full machine state repeats or a taken-in-place branch
 * becomes the next instruction.  limit is the instruction budget for this
 * call (0 fails with an instruction-limit error, as in Python range(limit)). */
int ct1748_exec_run(void *exec, unsigned limit);

/* Execute at most budget instructions and write the completed count to executed.
 * Budget exhaustion is successful and preserves the state for the next call.
 * A taken-in-place foreground branch counts once and ends the call early.
 * Repeated multi-instruction loops consume the budget. A zero budget is a no-op
 * on a healthy handle. Both pointers are required; rejected instructions are
 * excluded from the count. Existing sticky failures remain failures. This is
 * an instruction budget, with no assigned clock duration or host-event timing. */
int ct1748_exec_advance(void *exec, unsigned budget, unsigned *executed);

/* Begin an exchange at the same stable boundary as host_exchange(), without
 * executing instructions. An enabled command source enters vector 4; otherwise
 * the latest data/command bytes are retained as one coalesced pending event.
 * A handler already in progress is rejected with the existing nested error. */
int ct1748_exec_begin_host_exchange(void *exec, uint8_t data, uint8_t command);

/* Capture the old output latch and begin its vector-5 event without executing
 * instructions. A masked source becomes pending. On success, value is written
 * immediately; advance() can subsequently resume the handler in bounded slices.
 * Both pointers are required, and a read during a handler remains unsupported. */
int ct1748_exec_begin_host_read(void *exec, uint8_t *value);

/* Query whether a measured host-event handler still owns the return address.
 * Writes 0 or 1 to active on success. Pending masked events alone are inactive.
 * Both pointers are required; sticky failures return an error without writing. */
int ct1748_exec_handler_active(void *exec, int *active);

/* Inject one host data/command exchange at a stable boundary.  If the
 * command interrupt is enabled and unmasked, vector 4 is serviced and its
 * handler run is bounded by limit.  Masked writes coalesce into one pending
 * event while retaining the latest data and command bytes.  The measured
 * vector-5 return sequence can consume that event. */
int ct1748_exec_host_exchange(void *exec, uint8_t data, uint8_t command,
                              unsigned limit);

/* Return the old output latch, then service vector 5 if it is enabled and
 * unmasked; the handler run is bounded by limit. */
int ct1748_exec_host_read(void *exec, uint8_t *value, unsigned limit);

/* Inspect the raw output latch without triggering vector 5.  Fails if the
 * latch has not been written yet. */
int ct1748_exec_peek_output(void *exec, uint8_t *value);

/* Data-only mailbox write; does not change the command latch or events. */
void ct1748_exec_set_data(void *exec, uint8_t data);

/* Human-readable reason for the latched failure, or an empty string. */
const char *ct1748_exec_error(void *exec);

/* Current instruction address. */
unsigned ct1748_exec_pc(void *exec);

#ifdef __cplusplus
}
#endif

#endif /* SOUND_CT1748_EXEC_H */
