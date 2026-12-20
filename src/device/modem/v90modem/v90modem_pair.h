/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Back-to-back v90modem pair engine running on a separate worker
 *          thread to synthesize real handshake audio for serial modems.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2026 RichardG.
 */
#ifndef V90MODEM_PAIR_H
#define V90MODEM_PAIR_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Start a back-to-back v90modem handshake on the background worker thread.
 *   mode:  v90modem modulation name ("v21", "v22-1200", "v22", "v32", "v32bis",
 *          "v34", "k56", "x2", "v90", "v92").
 *   law:   0 = u-law, 1 = A-law.
 *   v8bis: enable V.8bis negotiation before V.8 where applicable.
 *   quick: V.92 Quick Connect (short Phase 1 and Phase 2) instead of the full startup.
 *   max_down, max_up: highest rates in bit/s towards and from the caller, 0 for no limit.
 *          The call must be able to connect within them.
 * Returns a non-zero session generation ID, or 0 if the worker thread could
 * not be started. The audio stops 500 ms after both peers report CONNECT. */
uint32_t v90m_pair_start(const char *mode, int law, bool v8bis, bool quick,
                         int max_down, int max_up);

/* Stop the active session (if gen == 0 or matches the active session). */
void     v90m_pair_stop(uint32_t gen);

/* Non-blocking pop of one 8 kHz stereo sample pair (caller, answerer).
 * Returns true if a frame was available, false on underrun/inactive. */
bool     v90m_pair_pop_sample(uint32_t gen, int16_t *caller_out, int16_t *answerer_out);

/* Query playback-aligned session status (non-blocking).
 *   *connected_out: true once playback reaches the real CONNECT sample (CD).
 *   *finished_out:  true once all audio for the session has been played.
 *   *rate_out:      negotiated downstream rate (bps), or 0 if not yet connected.
 * Returns false once the session was stopped or superseded by another start. */
bool     v90m_pair_status(uint32_t gen, bool *connected_out, bool *finished_out, int *rate_out);

/* Shut down the background worker thread and release engine instances. */
void     v90m_pair_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* V90MODEM_PAIR_H */
