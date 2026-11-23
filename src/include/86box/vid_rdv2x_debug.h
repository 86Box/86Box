/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VID_RDV2X_DEBUG_H
#define VID_RDV2X_DEBUG_H

#ifdef __cplusplus
extern "C" {
#endif

enum {
    RDV86_DEBUG_INTERPRET = 1u << 0,
    RDV86_DEBUG_CHAIN     = 1u << 1,
    RDV86_DEBUG_LOOPS     = 1u << 2,
    RDV86_DEBUG_FOLD      = 1u << 3,
    RDV86_DEBUG_MULTIPASS_Z = 1u << 4,
    RDV86_DEBUG_SHIFT     = 8u,
    RDV86_DEBUG_MAX_BLOCK = 64u,
    RDV86_DEBUG_DEFAULT   = RDV86_DEBUG_CHAIN | RDV86_DEBUG_LOOPS | RDV86_DEBUG_FOLD |
                            (RDV86_DEBUG_MAX_BLOCK << RDV86_DEBUG_SHIFT)
};

enum { RDV86_CLOCK_MIN_KHZ = 100, RDV86_CLOCK_MAX_KHZ = 2000000 };

/* Zero selects the guest clock. Values are output clocks, in kHz. */
typedef struct rdv86_debug_clocks {
    unsigned system_khz, memory_khz, pixel_khz;
} rdv86_debug_clocks;

rdv86_debug_clocks rdv86_debug_get_clocks(void);
void rdv86_debug_set_clocks(rdv86_debug_clocks clocks);

unsigned rdv86_debug_get_options(void);
void rdv86_debug_set_options(unsigned options);
void rdv86_debug_request_profile(void);

#ifdef __cplusplus
}
#endif
#endif
