/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-052: decode documented MemCtl/MemDiag fields without invented
 * DRAM address wiring. Clock rates are nominal codebook entries only.
 */
#include "rdv2x/memctl.h"
#include <string.h>
rdv_result rdv_memctl_decode(uint32_t ctl, uint32_t diag, unsigned mb, rdv_memctl_decoded *out) {
    static const unsigned speed_khz[4] = {66667u, 83333u, 100000u, 125000u};
    unsigned cs1;
    if (!out || (mb != 2u && mb != 4u && mb != 8u && mb != 16u))
        return RDV_ERR_CONFIG;
    cs1 = (ctl >> 5u) & 7u;
    /* §5.13 table 5.13b only lists CS1=0,2,3,4; other values are
     * intentionally refused rather than misreported as a known layout. */
    if (cs1 != 0u && cs1 != 2u && cs1 != 3u && cs1 != 4u)
        return RDV_ERR_CONFIG;
    memset(out, 0, sizeof(*out));
    out->raw_memctl = ctl;
    out->raw_memdiag = diag;
    out->ram_type = (ctl & 1u) ? RDV_RAM_SGRAM : RDV_RAM_SDRAM;
    out->latency_three = !!(ctl & 2u);
    out->user_straps = (uint8_t)((ctl >> 2u) & 7u);
    out->memsize_cs1_code = (uint8_t)cs1;
    out->bank_count_per_chip = (ctl & 256u) ? 4u : 2u;
    out->speed_code = (uint8_t)((ctl >> 9u) & 3u);
    out->memory_speed_khz = speed_khz[out->speed_code];
    out->swizzle_mode = (uint8_t)((ctl >> 11u) & 3u);
    out->refresh_hold_blank = !!(ctl & (1u << 13u));
    out->nonvideo_hold_blank = !!(ctl & (1u << 14u));
    out->refresh_disabled = !!(ctl & (1u << 15u));
    out->refresh_period_mclks = (((ctl >> 16u) & 0xffu) * 32u) + 31u;
    out->diag_stop_refresh = !!(diag & (1u << 11u));
    out->slow_ras = !!(diag & (1u << 9u));
    out->fast_precharge = !!(diag & (1u << 10u));
    out->fitted_megabytes = mb;
    /* CS1=0 permits four documented memory capacities: topology
     * cannot be derived from that field without board wiring details. */
    out->pin_geometry_ambiguous = (cs1 == 0u || out->bank_count_per_chip == 4u);
    return RDV_OK;
}
