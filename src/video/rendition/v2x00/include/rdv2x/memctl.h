/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-052: V2200 Rev B §5.13, p44 (documented bitfield decoder).
 * No guess about actual bank/row address wiring or V2100 speed bins.
 */
#ifndef RDV2X_MEMCTL_H
#define RDV2X_MEMCTL_H
#include "types.h"
typedef enum rdv_ram_type { RDV_RAM_SDRAM = 0, RDV_RAM_SGRAM = 1 } rdv_ram_type;
typedef struct rdv_memctl_decoded {
    uint32_t raw_memctl, raw_memdiag;
    rdv_ram_type ram_type;
    uint8_t speed_code, memsize_cs1_code, bank_count_per_chip, swizzle_mode;
    uint8_t user_straps;
    unsigned fitted_megabytes;
    unsigned memory_speed_khz;
    unsigned refresh_period_mclks;
    bool latency_three, refresh_hold_blank, nonvideo_hold_blank;
    bool refresh_disabled, diag_stop_refresh, slow_ras, fast_precharge;
    bool pin_geometry_ambiguous;
} rdv_memctl_decoded;
rdv_result rdv_memctl_decode(uint32_t memctl, uint32_t memdiag, unsigned fitted_mb,
                             rdv_memctl_decoded *out);
#endif
